// EN: backend.h - ComputeBackend abstraction layer (BAL) vtable and backend-independent device
// EN: descriptor. Upper layers (search, selftest, status, hits, main) talk to compute devices
// EN: strictly through this interface without including <CL/cl.h> or touching backend globals.
// RU: backend.h - таблица виртуальных методов слоя абстракции бэкендов (BAL) ComputeBackend и
// RU: независимое от бэкенда описание устройства. Верхние слои (search, selftest, status, hits,
// RU: main) работают с вычислительными устройствами строго через этот интерфейс без <CL/cl.h> и
// RU: глобальных переменных конкретных бэкендов.
#ifndef SV_BACKEND_H
#define SV_BACKEND_H

#include <signal.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    BACKEND_NONE   = 0,
    BACKEND_CUDA   = 1,
    BACKEND_OPENCL = 2,
    BACKEND_CPU    = 3
} BackendKind;

typedef enum {
    DEV_TYPE_DGPU = 0,
    DEV_TYPE_IGPU = 1,
    DEV_TYPE_CPU  = 2
} DeviceKind;

typedef enum {
    SALT_KIND_MNEMONIC    = 0,
    SALT_KIND_TON_VERSION = 1,
    SALT_KIND_TON_DEFAULT = 2
} SaltKind;

enum {
    DEV_FLAG_INTEGRATED = 1, // EN: integrated / unified memory | RU: встроенный / единая память
    DEV_FLAG_LOW_CU     = 2, // EN: low-CU iGPU warning | RU: предупреждение о малом числе CU iGPU
    DEV_FLAG_STRONG_CPU = 4  // EN: native CPU with AVX2/AVX-512F SIMD | RU: нативный CPU с AVX2/AVX-512F SIMD
};

typedef struct {
    BackendKind backend;
    DeviceKind  kind;
    uint32_t    vendor_id;     // EN: 0x10DE NVIDIA, 0x1002 AMD, 0x8086 Intel, 0 CPU
                               // RU: 0x10DE NVIDIA, 0x1002 AMD, 0x8086 Intel, 0 CPU
    uint64_t    global_mem;
    uint64_t    max_alloc;     // EN: max single allocation (CL_DEVICE_MAX_MEM_ALLOC_SIZE / VRAM)
                               // RU: макс. размер одного буфера (CL_DEVICE_MAX_MEM_ALLOC_SIZE / VRAM)
    uint32_t    compute_units; // EN: SM / CU / logical cores | RU: SM / CU / логические ядра
    int         has_uuid;
    uint8_t     uuid[16];
    int         has_pci;
    uint32_t    pci_domain, pci_bus, pci_device, pci_function;
    int         backend_ordinal;
    char        name[256];
    char        runtime_ver[128]; // EN: e.g. "OpenCL 3.0", "CUDA 12.6", "CPU AVX2 (16 threads)"
                                  // RU: например "OpenCL 3.0", "CUDA 12.6", "CPU AVX2 (16 потоков)"
    char        driver_ver[128];
    void       *native_handle; // EN: opaque backend handle (NOTE: NULL is valid for CUDA ordinal 0!)
                               // RU: непрозрачный хэндл бэкенда (ВАЖНО: NULL валиден для CUDA device 0!)
    int         flags; // EN: bitmask of DEV_FLAG_* | RU: битовая маска DEV_FLAG_*
} BackendDeviceDesc;

typedef struct ComputeContext ComputeContext;
typedef struct ComputeJob     ComputeJob;

typedef struct {
    BackendKind kind;
    const char *name; // EN: "cuda", "opencl", "cpu"
                      // RU: "cuda", "opencl", "cpu"
    int  (*probe)(char *diag, size_t diag_cap);
    int  (*enumerate)(BackendDeviceDesc *out, int max);
    ComputeContext *(*ctx_create)(const BackendDeviceDesc *dev, int compute_threads,
                                  char *err, size_t err_cap);
    void (*ctx_destroy)(ComputeContext *ctx);
    // EN: Submits PBKDF2 over n key blocks; with slip10 != 0 also SLIP-10 (host_out = 4 words/thread),
    // EN: otherwise host_out = the first out_words words of the PBKDF2 output. With host_pub != NULL
    // EN: also derives the Ed25519 public key (from SLIP-10 output, or words 24..27 of PBKDF2 state).
    // RU: Отправляет PBKDF2 по n блокам ключей; при slip10 != 0 также SLIP-10 (host_out = 4 слова/поток),
    // RU: иначе host_out = первые out_words слов вывода PBKDF2. При host_pub != NULL также вычисляет
    // RU: публичный ключ Ed25519 (из вывода SLIP-10 или из слов 24..27 состояния PBKDF2).
    int  (*job_submit)(ComputeContext *ctx, ComputeJob **out_job,
                       const uint64_t *keys, uint32_t n, SaltKind salt,
                       uint32_t iters, int slip10, uint32_t out_words,
                       uint64_t *host_out, uint8_t *host_pub);
    int  (*job_wait)(ComputeContext *ctx, ComputeJob *job, double *iter_time_out);
    // EN: Releases job resources. Mandatory contract: if job_wait() was not called (or failed)
    // EN: for a submitted async job, job_release() MUST synchronize the device/event before
    // EN: returning so the caller can safely free host_out / host_pub / keys without DMA UAF.
    // RU: Освобождает ресурсы задания. Обязательный контракт: если job_wait() не вызывался (или
    // RU: упал) для отправленного асинхронного задания, job_release() ОБЯЗАН дождаться
    // RU: завершения устройства/события до возврата, чтобы избежать DMA Use-After-Free.
    void (*job_release)(ComputeContext *ctx, ComputeJob *job);
    // EN: Optional cooperative cancellation pointer checked by long-running backends (CPU SIMD).
    // RU: Необязательный указатель флага отмены для длинных бэкендов (CPU SIMD).
    void (*set_cancel)(ComputeContext *ctx, const volatile sig_atomic_t *cancel);
    int  (*selftest_edpub)(ComputeContext *ctx, const uint64_t seed_words[4], uint8_t pub_out[32]);
    void (*tune_chunk)(ComputeContext *ctx, uint32_t iters, uint32_t n, double loop_time);
    void (*get_tuning)(const ComputeContext *ctx, uint32_t *chunk_iters, double *iter_cost, double *last_iter_time);
    void (*set_chunk_iters)(ComputeContext *ctx, uint32_t chunk_iters);
    void (*batch_bounds)(const ComputeContext *ctx, int mode, uint32_t *init_n, uint32_t *max_n);
} ComputeBackend;

#define GV_JOB_CANCELLED (-2)

// EN: Computes safe GPU batch bounds (init_n, max_n) capped by total VRAM (25% budget across
// EN: double-buffered 896 B/item slots) and max single allocation (d_state = 256 B/item),
// EN: rounded down to a power of two within [4096, 1<<20]. Exported for --selftest-det.
// RU: Вычисляет безопасные границы пакета GPU (init_n, max_n) с ограничением по общей VRAM
// RU: (бюджет 25% под двойной буфер 896 Б/элемент) и макс. буферу (d_state = 256 Б/элемент),
// RU: с округлением вниз до степени двойки в [4096, 1<<20]. Экспортировано для --selftest-det.
void backend_gpu_batch_bounds(uint64_t global_mem, uint64_t max_alloc,
                              uint32_t *init_n, uint32_t *max_n);

// EN: Built-in backends (implemented in backend_cuda.c, backend_opencl.c and backend_cpu.c).
// RU: Встроенные бэкенды (реализованы в backend_cuda.c, backend_opencl.c и backend_cpu.c).
extern const ComputeBackend g_backend_cuda;
extern const ComputeBackend g_backend_opencl;
extern const ComputeBackend g_backend_cpu;

#endif
