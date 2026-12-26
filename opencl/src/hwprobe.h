// EN: hwprobe.h - CPU-only hardware & runtime environment probe (--probe-env --json).
// EN: Detects PCI GPUs directly via OS APIs (even without OpenCL/CUDA drivers), CPU SIMD
// EN: capabilities, OpenCL ICD registrations, isolated backend probe results, w5addr status,
// EN: and structured missing_deps[] recommendations. Never takes gpulock, never writes files,
// EN: and never touches secrets.
// RU: hwprobe.h - CPU-проверка железа и окружения рантаймов (--probe-env --json).
// RU: Находит PCI GPU напрямую через ОС (даже без драйверов OpenCL/CUDA), возможности CPU SIMD,
// RU: регистрации OpenCL ICD, результаты изолированных probe бэкендов, статус w5addr и
// RU: структурированные рекомендации missing_deps[]. Не берёт gpulock, не пишет файлы и
// RU: никогда не касается секретов.
#ifndef SV_HWPROBE_H
#define SV_HWPROBE_H

#include <stddef.h>
#include <stdint.h>

enum {
    HWPROBE_MAX_PCI_GPUS = 16,
    HWPROBE_MAX_DEPS     = 16
};

typedef struct {
    uint32_t vendor_id;      // 0x10DE NVIDIA, 0x1002 AMD, 0x8086 Intel, 0x1414 Microsoft basic
    uint32_t device_id;
    char     vendor[32];     // "nvidia" | "amd" | "intel" | "microsoft" | "unknown"
    char     name[256];
    char     pci_slot[64];   // e.g. "0000:01:00.0" (Linux) or "PCI\\VEN_..." (Windows)
    int      is_basic_adapter;
} HwPciGpu;

typedef struct {
    char code[64];
    char severity[16]; // "info" | "warn" | "error"
    char pkg_apt[128];
    char pkg_dnf[128];
    char pkg_pacman[128];
    char pkg_zypper[128];
    char url[256];
    char command[256];
    char summary[256];
} HwMissingDep;

// EN: Parses a Windows DeviceID ("PCI\\VEN_10DE&DEV_2705...") into vendor/device IDs.
// EN: Exported for deterministic unit tests in --selftest-det. Returns 1 on match, 0 otherwise.
// RU: Разбирает Windows DeviceID ("PCI\\VEN_10DE&DEV_2705...") в vendor/device ID.
// RU: Экспортировано для детерминированных тестов в --selftest-det. 1 при успехе, иначе 0.
int hwprobe_parse_win_pci_id(const char *dev_id, uint32_t *vendor_out, uint32_t *device_out);

// EN: Maps a PCI vendor ID to a lowercase vendor string ("nvidia", "amd", "intel", ...).
// RU: Преобразует PCI vendor ID в строчное имя вендора ("nvidia", "amd", "intel", ...).
const char *hwprobe_vendor_name(uint32_t vendor_id);

// EN: Evaluates detected PCI GPUs + runtime probe statuses + w5addr/ICD/DRI flags and fills
// EN: structured missing_deps[]. Exported for deterministic unit tests in --selftest-det.
// RU: По найденным PCI GPU, статусам probe и флагам w5addr/ICD/DRI формирует missing_deps[].
// RU: Экспортировано для детерминированных тестов в --selftest-det.
int hwprobe_build_missing_deps_ex(const HwPciGpu *gpus, int n_gpus,
                                  int cuda_avail, int cuda_crashed,
                                  int ocl_avail, int ocl_crashed,
                                  int ocl_has_nv, int ocl_has_amd, int ocl_has_intel,
                                  int icd_count, int dri_eacces,
                                  int w5addr_ok, int is_linux,
                                  HwMissingDep *out, int max);
int hwprobe_build_missing_deps(const HwPciGpu *gpus, int n_gpus,
                               int cuda_avail, int cuda_crashed,
                               int ocl_avail, int ocl_crashed,
                               int icd_count, int dri_eacces,
                               int w5addr_ok, int is_linux,
                               HwMissingDep *out, int max);

// EN: Runs the full environment probe and prints JSON v1 (or human text) to stdout.
// EN: Returns process exit code (0 on success).
// RU: Выполняет полную проверку окружения и печатает JSON v1 (или текст) в stdout.
// RU: Возвращает код выхода процесса (0 при успехе).
int hwprobe_cmd(int json_out);

#endif
