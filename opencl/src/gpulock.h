// EN: gpulock.h - the mandatory per-device OS exclusivity for every GPU mode: enumeration
// EN: without a context, the stable device identity key, the exclusive lock file under
// EN: <app_root>/data/locks/ and the diagnostic owner metadata. The contract is docs/ui.md
// EN: sections 1.1-1.3; docs/architecture.md "GPU exclusion and the initialization boundary".
// RU: gpulock.h - обязательная исключительность GPU на уровне ОС для каждого GPU-режима:
// RU: перечисление без контекста, стабильный ключ идентичности устройства, файл блокировки
// RU: под <app_root>/data/locks/ и диагностические метаданные владельца. Контракт -
// RU: docs/ui.md разделы 1.1-1.3; docs/architecture.md "GPU exclusion and the initialization
// RU: boundary".
#ifndef SV_GPULOCK_H
#define SV_GPULOCK_H

#include <stddef.h>

// EN: One enumerated OpenCL GPU: the platform-independent facts needed for --list-devices,
// EN: the device key and the lock. Enumeration never creates a context.
// RU: Один перечисленный GPU OpenCL: платформонезависимые факты, нужные для --list-devices,
// RU: ключа устройства и блокировки. Перечисление никогда не создаёт контекст.
typedef struct {
    void *id;              // EN: cl_device_id, kept opaque here | RU: cl_device_id, здесь непрозрачный
    char name[256];        // EN: CL_DEVICE_NAME | RU: CL_DEVICE_NAME
    char version[128];     // EN: CL_DEVICE_VERSION | RU: CL_DEVICE_VERSION
    unsigned compute_units; // EN: CL_DEVICE_MAX_COMPUTE_UNITS | RU: CL_DEVICE_MAX_COMPUTE_UNITS
} GpuDeviceInfo;

// EN: Lists the OpenCL GPUs without creating a context or touching any file. Returns the
// EN: device count (at most max). This is the only OpenCL call allowed before the lock.
// RU: Перечисляет GPU OpenCL без создания контекста и без обращения к файлам. Возвращает
// RU: число устройств (не более max). Единственный вызов OpenCL, допустимый до блокировки.
int gpu_enumerate(GpuDeviceInfo *out, int max);

// EN: Prints the enumerated devices as JSON v1 to stdout (docs/ui.md section 4.2):
// EN: {"v":1,"devices":[{"index":0,"name":"...","version":"...","compute_units":N,
// EN: "device_key":"...","lock_file":"gpu-....lock"}]}. No GPU lock, no context, no data/.
// RU: Печатает перечисленные устройства в формате JSON v1 в stdout (docs/ui.md раздел 4.2):
// RU: {"v":1,"devices":[{"index":0,"name":"...","version":"...","compute_units":N,
// RU: "device_key":"...","lock_file":"gpu-....lock"}]}. Без блокировки, контекста и data/.
void gpu_list_json(const GpuDeviceInfo *devs, int n);

// EN: Canonical device key text per docs/ui.md section 1.2: "uuid:<32 hex>",
// EN: "pci:<domain4>:<bus2>:<device2>.<function1>" or
// EN: "fallback:<vendor>:<global_mem>:<index>:<name>". Writes at most cap bytes including
// EN: the NUL; returns 0 on success, -1 when the buffer is too small.
// RU: Канонический текст ключа устройства по docs/ui.md раздел 1.2: "uuid:<32 hex>",
// RU: "pci:<domain4>:<bus2>:<device2>.<function1>" или
// RU: "fallback:<vendor>:<global_mem>:<index>:<name>". Пишет не более cap байт вместе с NUL;
// RU: возвращает 0 при успехе, -1, если буфер мал.
int gpu_device_key(const GpuDeviceInfo *info, int index, char *out, size_t cap);

// EN: The lock filename for a canonical device key: "gpu-" + first 16 bytes of
// EN: SHA-256("gramvanity-gpu-lock-v1\n" + key) in lower-case hex + ".lock" (32 hex chars).
// RU: Имя lock-файла для канонического ключа: "gpu-" + первые 16 байт
// RU: SHA-256("gramvanity-gpu-lock-v1\n" + ключ) строчными hex + ".lock" (32 hex-символа).
void gpu_lock_filename(const char *device_key, char *out, size_t cap);

// EN: 1 when the path is non-empty and pure ASCII (docs/ui.md section 7.1); 0 otherwise.
// EN: Exposed for the deterministic self-test.
// RU: 1, если путь непустой и целиком ASCII (docs/ui.md раздел 7.1); иначе 0.
// RU: Экспортировано для детерминированного self-test.
int gpulock_path_ascii(const char *path);

// EN: Formats the versioned owner-metadata line "<json>\t<sha256-of-json>\n" (at most cap
// EN: bytes including the NUL). 0 on success, -1 when the buffer is too small.
// RU: Форматирует версионную строку метаданных владельца "<json>\t<sha256-json>\n"
// RU: (не более cap байт вместе с NUL). 0 при успехе, -1, если буфер мал.
int gpulock_metadata_line(const char *json_text, char *out, size_t cap);

// EN: Reads and verifies the owner metadata from a lock file (bounded 4 KiB from byte 1,
// EN: up to the first newline, split at the last tab, SHA-256 over the JSON bytes). Returns
// EN: 1 and fills *out only for a complete line with a valid checksum, 0 otherwise
// EN: ("owner metadata unavailable").
// RU: Читает и проверяет метаданные владельца из lock-файла (до 4 КиБ с байта 1, до первого
// RU: перевода строки, разрез по последнему табу, SHA-256 по байтам JSON). Возвращает 1 и
// RU: заполняет *out только для полной строки с верной суммой, иначе 0 ("owner metadata
// RU: unavailable").
int gpulock_read_metadata(const char *path, char *out, size_t cap);

// EN: An acquired lock. The handle/fd is the only state; closing it releases the lock, so
// EN: this struct never holds anything that needs explicit unlocking.
// RU: Захваченная блокировка. Хэндл/дескриптор - единственное состояние; его закрытие
// RU: снимает блокировку, поэтому явного unlock у структуры нет.
typedef struct {
    long long handle; // EN: Windows: HANDLE; POSIX: fd | RU: Windows: HANDLE; POSIX: fd
} GpuLock;

// EN: One target device passed to gpulock_acquire_many().
// RU: Одно целевое устройство для gpulock_acquire_many().
typedef struct {
    const char *device_key;
    int device_index;
    const char *device_name;
} GpuLockTarget;

// EN: Computes the lexicographical acquisition order over targets[] by device_key (prevents
// EN: AB-BA deadlocks between concurrent processes requesting [0,1] and [1,0]). Returns 0 on
// EN: success, -1 on invalid arguments or duplicate device_key. Exported for --selftest-det.
// RU: Вычисляет лексикографический порядок захвата targets[] по device_key (исключает deadlock
// RU: между параллельными процессами [0,1] и [1,0]). 0 при успехе, -1 при дубликате или ошибке.
int gpulock_order_targets(const GpuLockTarget *targets, int count, int *order_out);

// EN: Acquires non-blocking exclusive OS locks for all targets atomically (all-or-nothing) in
// EN: sorted device_key order. Rejects duplicate keys upfront. On ANY failure releases every
// EN: lock acquired in this call, sets all locks[i].handle = -1 and returns -1. On success
// EN: locks[i] and lock_paths[i] correspond to targets[i] (the caller's original order).
// RU: Атомарно (всё или ничего) берёт неблокирующие исключительные OS-блокировки для всех целей
// RU: в отсортированном порядке device_key. Отклоняет дубликаты ключей заранее. При ЛЮБОМ сбое
// RU: освобождает все уже взятые блокировки, ставит locks[i].handle = -1 и возвращает -1. При
// RU: успехе locks[i] и lock_paths[i] соответствуют исходному порядку targets[i].
int gpulock_acquire_many(const char *root_dir, const GpuLockTarget *targets, int count,
                         GpuLock *locks, char (*lock_paths)[4096]);

// EN: Takes the non-blocking exclusive GPU lock: validates the root and lock path as ASCII
// EN: (fail-closed), creates data/locks/ if needed, opens gpu-<hash>.lock, takes the OS lock
// EN: on byte 0 and writes the owner metadata line. On success returns 0 and fills lock and
// EN: lock_path. On failure returns -1 and the caller must exit 1: the reason is printed
// EN: here (busy: device, name, path and owner metadata marked "may be stale"; any other
// EN: error: the failing path and the OS error) and no artifact must be created afterwards.
// RU: Берёт неблокирующую исключительную GPU-блокировку: проверяет root и путь lock-файла на
// RU: ASCII (fail-closed), при необходимости создаёт data/locks/, открывает gpu-<hash>.lock,
// RU: берёт блокировку ОС на байт 0 и пишет строку метаданных владельца. При успехе
// RU: возвращает 0 и заполняет lock и lock_path. При отказе возвращает -1 *и вызывающий
// RU: обязан завершиться с кодом 1*: причина напечатана здесь (занято: устройство, имя, путь
// RU: и метаданные владельца с пометкой "может быть устаревшим"; любая иная ошибка: путь и
// RU: ошибка ОС), и после этого никакие артефакты создаваться не должны.
int gpulock_acquire(const char *root_dir, const char *device_key, int device_index,
                    const char *device_name, GpuLock *lock, char *lock_path, size_t lock_path_cap);

// EN: Releases the lock by closing the handle/fd. The CLI holds the lock for the whole
// EN: process lifetime, so normal runs are released by exit(); this is for tests and for a
// EN: graceful release if a future caller needs one. Never deletes the file.
// RU: Снимает блокировку закрытием хэндла/дескриптора. CLI держит блокировку весь срок жизни
// RU: процесса, поэтому обычные запуски снимают её выходом; функция нужна тестам и
// RU: возможному будущему явному освобождению. Файл никогда не удаляется.
void gpulock_release(GpuLock *lock);

#endif
