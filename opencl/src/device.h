// EN: device.h - isolated backend probing (--probe-backend), physical device deduplication
// EN: across CUDA/OpenCL/CPU, stable backend-independent device keys, scoring/sorting and
// EN: backend selection policy (--backend auto|cuda|opencl|cpu).
// RU: device.h - изолированный опрос бэкендов (--probe-backend), дедупликация физических
// RU: устройств между CUDA/OpenCL/CPU, стабильные независимые от бэкенда ключи устройств,
// RU: сортировка по приоритету и политика выбора бэкенда (--backend auto|cuda|opencl|cpu).
#ifndef SV_DEVICE_H
#define SV_DEVICE_H

#include <stddef.h>
#include <stdint.h>

#include "backend.h"

enum {
    MAX_PHYS_DEVICES = 32,
    MAX_DEV_BACKENDS = 4
};

typedef struct {
    int available;
    int crashed;
    char error[256];
    int n_devices;
    BackendDeviceDesc devices[MAX_PHYS_DEVICES];
} ProbeStatus;

typedef struct {
    ProbeStatus cuda;
    ProbeStatus opencl;
    ProbeStatus cpu;
} ProbeReport;

typedef struct {
    char device_key[512];
    char lock_file[64];
    DeviceKind kind;
    uint32_t vendor_id;
    uint64_t global_mem;
    uint32_t compute_units;
    int flags;
    int has_uuid;
    uint8_t uuid[16];
    int has_pci;
    uint32_t pci_domain, pci_bus, pci_device, pci_function;
    char name[256];
    char runtime_ver[128];
    char driver_ver[128];
    int recommended_score;
    char warning[64];
    int n_backends;
    BackendDeviceDesc backends[MAX_DEV_BACKENDS];
} PhysicalDevice;

// EN: Maps backend names ("cuda", "opencl", "cpu", "auto") to BackendKind.
// EN: Returns BACKEND_NONE for "auto", -1 for unrecognized names.
// RU: Преобразует имя бэкенда ("cuda", "opencl", "cpu", "auto") в BackendKind.
// RU: Возвращает BACKEND_NONE для "auto", -1 для неизвестных имён.
int device_parse_backend(const char *s);
const char *device_backend_name(BackendKind kind);
const char *device_kind_name(DeviceKind kind);
const ComputeBackend *device_backend_by_kind(BackendKind kind);

// EN: Computes the canonical backend-independent device key (uuid:, pci:, cpu:host, fallback:).
// RU: Вычисляет канонический ключ устройства без имени бэкенда (uuid:, pci:, cpu:host, fallback:).
int device_compute_key(const BackendDeviceDesc *d, int fallback_index, char *out, size_t cap);

// EN: Deduplicates raw BackendDeviceDesc entries across backends by UUID/PCI/key, drops
// EN: OpenCL CPU duplicates, orders each device's backends by static preference (NVIDIA:
// EN: cuda > opencl; AMD/Intel: opencl; Host CPU: cpu), and sorts dGPU -> iGPU -> CPU.
// EN: Exported for deterministic unit tests in --selftest-det.
// RU: Дедуплицирует сырые записи BackendDeviceDesc между бэкендами по UUID/PCI/ключу,
// RU: отсеивает дубли OpenCL CPU, сортирует бэкенды каждого устройства по приоритету
// RU: (NVIDIA: cuda > opencl; AMD/Intel: opencl; Host CPU: cpu) и упорядочивает
// RU: dGPU -> iGPU -> CPU. Экспортировано для тестов в --selftest-det.
int device_dedup_and_sort(const BackendDeviceDesc *raw, int n_raw,
                          PhysicalDevice *out, int max);

// EN: Runs the isolated in-process probe for ONE backend (`--probe-backend <name> [--json]`).
// EN: Never spawns children, never takes gpulock, never writes files. Returns process exit code.
// RU: Выполняет изолированную проверку ОДНОГО бэкенда (`--probe-backend <name> [--json]`).
// RU: Не порождает детей, не берёт gpulock и не создаёт файлы. Возвращает код выхода.
int device_cmd_probe_backend(const char *backend_name, int json_out);

// EN: Probes cuda and opencl in parallel child processes (12 s timeout each), probes native
// EN: cpu locally, and returns the deduplicated/sorted physical device list.
// RU: Опрашивает cuda и opencl в параллельных дочерних процессах (таймаут 12 с каждый),
// RU: нативный cpu — локально, и возвращает дедуплицированный список физических устройств.
int device_enumerate_all(PhysicalDevice *out, int max, ProbeReport *probes);

#include "json.h"

// EN: Appends the serialized devices[] JSON array body (including surrounding brackets) to jb.
// EN: Shared by --list-devices --json and --probe-env --json so the schema cannot drift.
// RU: Добавляет сериализованный JSON-массив devices[] (включая скобки) в jb.
// RU: Общий для --list-devices --json и --probe-env --json, чтобы формат не расходился.
void device_append_list_json(JsonBuf *jb, const PhysicalDevice *devs, int n);

// EN: Prints --list-devices --json (v1, strictly additive fields + top-level "probes").
// RU: Печатает --list-devices --json (v1, только аддитивные поля + верхнеуровневый "probes").
void device_list_json(const PhysicalDevice *devs, int n, const ProbeReport *probes);

// EN: Resolves an in-process BackendDeviceDesc (with a live native_handle) for the given
// EN: PhysicalDevice and backend kind AFTER the child probe confirmed the backend is safe
// EN: and AFTER gpulock is held. Returns 1 on match, 0 otherwise.
// RU: Получает живой BackendDeviceDesc (с валидным native_handle) в текущем процессе для
// RU: заданного PhysicalDevice и бэкенда ПОСЛЕ подтверждения дочерним probe и ПОСЛЕ
// RU: захвата gpulock. Возвращает 1 при совпадении, иначе 0.
int device_resolve_live_desc(const PhysicalDevice *pd, BackendKind kind,
                             BackendDeviceDesc *out);

// EN: Returns the index of the preferred backend entry inside pd->backends[], or -1 if the
// EN: requested backend is not available on this physical device.
// RU: Возвращает индекс бэкенда в pd->backends[], или -1, если запрошенный бэкенд недоступен.
int device_find_backend(const PhysicalDevice *pd, BackendKind requested);

// EN: Selects a single physical device index when --devices is not used.
// EN: When !set_device and req_backend != BACKEND_NONE, picks the first device supporting
// EN: req_backend (working for cpu, opencl and cuda on hybrid hosts). When !set_device,
// EN: req_backend == BACKEND_NONE and no_cpu_fallback != 0, skips Host CPU if any GPU exists.
// EN: Returns 0 on success (writing *chosen_out), -1 on usage_error, -2 on gpu_error,
// EN: writing a localized diagnostic into err (if provided). Exported for --selftest-det.
// RU: Выбирает индекс одного физического устройства при запуске без --devices.
// RU: Если !set_device и req_backend != BACKEND_NONE, выбирает первое устройство с поддержкой
// RU: req_backend (работает для cpu, opencl и cuda на гибридных системах). Если !set_device,
// RU: req_backend == BACKEND_NONE и no_cpu_fallback != 0, пропускает Host CPU при наличии GPU.
// RU: Возвращает 0 при успехе (*chosen_out), -1 при usage_error, -2 при gpu_error,
// RU: записывая локализованную диагностику в err. Экспортировано для --selftest-det.
int device_select_default(const PhysicalDevice *devs, int n,
                          int opt_device, int set_device,
                          BackendKind req_backend, int no_cpu_fallback,
                          int *chosen_out, char *err, size_t err_cap);

// EN: Returns the ProbeStatus pointer inside `probes` for `kind`, or NULL.
// RU: Возвращает указатель на ProbeStatus внутри `probes` для `kind`, или NULL.
const ProbeStatus *device_probe_status(const ProbeReport *probes, BackendKind kind);

// EN: Parses --devices SPEC (0,1 | 0,cpu | all-dgpu | all-gpu | all) against devs[0..n-1].
// EN: Writes deduplicated physical device indices into out_idx[0..max-1] and returns the count.
// EN: Returns -1 on syntax error, out-of-range index, duplicate device/key, or empty match,
// EN: writing a diagnostic message into err (if provided). Exported for --selftest-det.
// RU: Разбирает --devices SPEC (0,1 | 0,cpu | all-dgpu | all-gpu | all) по devs[0..n-1].
// RU: Записывает уникальные индексы физических устройств в out_idx[0..max-1] и возвращает число.
// RU: Возвращает -1 при ошибке синтаксиса, неверном индексе, дубликате устройства/ключа или
// RU: пустом выборе, записывая сообщение в err (если задан). Экспортировано для --selftest-det.
int device_select_spec(const PhysicalDevice *devs, int n, const char *spec,
                       int *out_idx, int max, char *err, size_t err_cap);

// EN: Parses a JSON payload returned by `--probe-backend` into ProbeStatus. Exported for
// EN: deterministic unit tests in --selftest-det.
// RU: Разбирает JSON-ответ `--probe-backend` в ProbeStatus. Экспортировано для тестов.
int device_parse_probe_json(const char *json, BackendKind kind, ProbeStatus *out);

#endif
