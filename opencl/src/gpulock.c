// EN: gpulock.c - the mandatory per-device OS exclusivity for every GPU mode (see gpulock.h).
// EN: Enumeration is the only pre-lock OpenCL work; the lock is an exclusive non-blocking OS
// EN: lock on byte 0 of <app_root>/data/locks/gpu-<hash>.lock, the handle is never inherited
// EN: by the verifier child, the file is never deleted or renamed, and the diagnostic owner
// EN: metadata (one checksummed line at byte 1) never changes the busy decision. Any failure
// EN: other than "busy" is fail-closed: the caller exits 1 and runs unlocked never.
// RU: gpulock.c - обязательная исключительность GPU на уровне ОС для каждого GPU-режима
// RU: (см. gpulock.h). Перечисление - единственная работа с OpenCL до блокировки; сама
// RU: блокировка - исключительный неблокирующий лок ОС на байт 0 файла
// RU: <app_root>/data/locks/gpu-<hash>.lock, хэндл никогда не наследуется верификатором,
// RU: файл никогда не удаляется и не переименовывается, а диагностические метаданные
// RU: владельца (одна строка с контрольной суммой с байта 1) никогда не влияют на решение
// RU: о занятости. Любая ошибка, кроме "занято", - fail-closed: вызывающий завершается
// RU: с кодом 1, и разблокированный запуск невозможен.
#include "sv.h"
#include "platform.h"
#include "i18n.h"
#include "options.h"
#include "json.h"
#include "ocl_loader.h"
#include "gpulock.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <stdint.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

#include "sha256.h"

// ---------------------------------------------------------------- enumeration

// EN: Lists the OpenCL GPUs (platform by platform, CL_DEVICE_TYPE_GPU) without a context.
// RU: Перечисляет GPU OpenCL (платформа за платформой, CL_DEVICE_TYPE_GPU) без контекста.
int gpu_enumerate(GpuDeviceInfo *out, int max) {
    if (!ocl_load(NULL, 0)) return 0;
    cl_platform_id plats[16];
    cl_uint np = 0;
    if (g_cl.clGetPlatformIDs(16, plats, &np) != CL_SUCCESS) return 0;
    cl_device_id devs[64];
    int n = 0;
    for (cl_uint p = 0; p < np && n < max; p++) {
        cl_uint nd = 0;
        // EN: cap the query by the caller's room AND by the free space in the local devs[64]
        // EN: (n slots are already filled), so devs + n can never run past the array
        // RU: ограничиваем запрос и местом вызывающего, и свободным местом локального devs[64]
        // RU: (n слотов уже заполнены), чтобы devs + n никогда не вышел за границы массива
        int room = max - n < 64 - n ? max - n : 64 - n;
        if (room <= 0) break;
        if (g_cl.clGetDeviceIDs(plats[p], CL_DEVICE_TYPE_GPU, (cl_uint)room, devs + n, &nd) != CL_SUCCESS) continue;
        for (cl_uint d = 0; d < nd && n < max; d++, n++) {
            GpuDeviceInfo *info = &out[n];
            memset(info, 0, sizeof *info);
            info->id = devs[n];
            g_cl.clGetDeviceInfo(devs[n], CL_DEVICE_NAME, sizeof info->name, info->name, NULL);
            g_cl.clGetDeviceInfo(devs[n], CL_DEVICE_VERSION, sizeof info->version, info->version, NULL);
            g_cl.clGetDeviceInfo(devs[n], CL_DEVICE_MAX_COMPUTE_UNITS, sizeof info->compute_units,
                                 &info->compute_units, NULL);
        }
    }
    return n;
}

// ---------------------------------------------------------------- device key

// EN: True when the extension name is present in the CL_DEVICE_EXTENSIONS string.
// RU: Истинно, когда имя расширения есть в строке CL_DEVICE_EXTENSIONS.
static int has_extension(cl_device_id dev, const char *name) {
    char exts[8192] = {0};
    if (g_cl.clGetDeviceInfo(dev, CL_DEVICE_EXTENSIONS, sizeof exts - 1, exts, NULL) != CL_SUCCESS) return 0;
    size_t nl = strlen(name);
    const char *p = exts;
    while ((p = strstr(p, name)) != NULL) {
        // EN: match a whole token: the neighbor characters must be spaces or boundaries
        // RU: совпадение должно быть целым токеном: соседние символы - пробелы или границы
        char before = p == exts ? ' ' : p[-1];
        char after = p[nl];
        if ((before == ' ' || before == 0) && (after == ' ' || after == 0)) return 1;
        p += nl;
    }
    return 0;
}

// EN: Non-zero when the 16 device-UUID bytes are usable: the query succeeded and at least
// EN: one byte is set (an all-zero record is a broken driver answer and falls through).
// RU: Не нуль, когда 16 байт UUID устройства пригодны: запрос успешен и хотя бы один байт
// RU: установлен (всё-нулевой ответ - сломанный драйвер, идём к следующей форме).
static int device_uuid(cl_device_id dev, uint8_t uuid[16]) {
    if (!has_extension(dev, "cl_khr_device_uuid")) return 0;
    memset(uuid, 0, 16);
    if (g_cl.clGetDeviceInfo(dev, CL_DEVICE_UUID_KHR, 16, uuid, NULL) != CL_SUCCESS) return 0;
    int nonzero = 0;
    for (int k = 0; k < 16; k++) nonzero |= uuid[k];
    return nonzero;
}

// EN: True when the PCI bus info record is usable: the query succeeded and the four fields
// EN: are not all zero.
// RU: Истинно, когда запись PCI bus info пригодна: запрос успешен и четыре поля не все нули.
static int device_pci(cl_device_id dev, cl_device_pci_bus_info_khr *pci) {
    if (!has_extension(dev, "cl_khr_pci_bus_info")) return 0;
    memset(pci, 0, sizeof *pci);
    if (g_cl.clGetDeviceInfo(dev, CL_DEVICE_PCI_BUS_INFO_KHR, sizeof *pci, pci, NULL) != CL_SUCCESS) return 0;
    return pci->pci_domain || pci->pci_bus || pci->pci_device || pci->pci_function;
}

int gpu_device_key(const GpuDeviceInfo *info, int index, char *out, size_t cap) {
    if (!info || !out || cap == 0) return -1;
    cl_device_id dev = (cl_device_id)info->id;
    int can_query = dev != NULL && ocl_load(NULL, 0);
    uint8_t uuid[16];
    if (can_query && device_uuid(dev, uuid)) {
        // EN: the uuid form needs 5 + 32 hex + NUL bytes; check before any write, so a short
        // EN: buffer is rejected without touching out (the identity form never depends on cap)
        // RU: форма uuid требует 5 + 32 hex + NUL байт; проверяем до любой записи, чтобы малый
        // RU: буфер отклонялся без записи в out (форма идентичности не зависит от cap)
        if (cap < 5 + 32 + 1) return -1;
        static const char hexd[] = "0123456789abcdef";
        size_t o = 0;
        memcpy(out, "uuid:", 5);
        o = 5;
        for (int k = 0; k < 16; k++) {
            out[o++] = hexd[uuid[k] >> 4];
            out[o++] = hexd[uuid[k] & 15];
        }
        out[o] = 0;
        return 0;
    }
    cl_device_pci_bus_info_khr pci;
    if (can_query && device_pci(dev, &pci)) {
        // EN: lspci-style fields; the example in docs/ui.md is pci:0000:01:00.0
        // RU: поля в стиле lspci; пример в docs/ui.md - pci:0000:01:00.0
        int w = snprintf(out, cap, "pci:%04x:%02x:%02x.%x", pci.pci_domain, pci.pci_bus,
                         pci.pci_device, pci.pci_function);
        if (w < 0 || (size_t)w >= cap) return -1;
        return 0;
    }
    cl_uint vendor = 0;
    cl_ulong gmem = 0;
    if (can_query) {
        g_cl.clGetDeviceInfo(dev, CL_DEVICE_VENDOR_ID, sizeof vendor, &vendor, NULL);
        g_cl.clGetDeviceInfo(dev, CL_DEVICE_GLOBAL_MEM_SIZE, sizeof gmem, &gmem, NULL);
    }
    // EN: the device name is last, so its colons and spaces are unambiguous
    // RU: имя устройства последнее, поэтому его двоеточия и пробелы однозначны
    int w = snprintf(out, cap, "fallback:%u:%llu:%d:%s", vendor, (unsigned long long)gmem, index,
                     info->name);
    if (w < 0 || (size_t)w >= cap) return -1;
    return 0;
}

void gpu_lock_filename(const char *device_key, char *out, size_t cap) {
    // EN: the fixed prefix separates this hash space from every other SHA-256 use
    // RU: фиксированный префикс отделяет это хеш-пространство от прочих использований SHA-256
    static const char prefix[] = "gramvanity-gpu-lock-v1\n";
    uint8_t h[32];
    size_t plen = sizeof prefix - 1;
    size_t klen = strlen(device_key);
    uint8_t *msg = malloc(plen + klen);
    if (!msg) die(tr("out of memory", "не хватает памяти"));
    memcpy(msg, prefix, plen);
    memcpy(msg + plen, device_key, klen);
    sha256(msg, plen + klen, h);
    free(msg);
    char hex[33];
    static const char hexd[] = "0123456789abcdef";
    for (int k = 0; k < 16; k++) {
        hex[2 * k] = hexd[h[k] >> 4];
        hex[2 * k + 1] = hexd[h[k] & 15];
    }
    hex[32] = 0;
    snprintf(out, cap, "gpu-%s.lock", hex);
}

void gpu_list_json(const GpuDeviceInfo *devs, int n) {
    JsonBuf jb;
    jb_init(&jb);
    jb_printf(&jb, "{\"v\":1,\"devices\":[");
    for (int i = 0; i < n; i++) {
        char devkey[512];
        if (gpu_device_key(&devs[i], i, devkey, sizeof devkey)) {
            jb_free(&jb);
            die_reason("gpu_error", tr("cannot derive the device identity key for GPU %d",
                                       "не удалось вычислить ключ идентичности GPU %d"), i);
        }
        char lock_file[64];
        gpu_lock_filename(devkey, lock_file, sizeof lock_file);
        jb_printf(&jb, "%s{\"index\":%d,\"name\":", i ? "," : "", i);
        jb_string(&jb, devs[i].name);
        jb_printf(&jb, ",\"version\":");
        jb_string(&jb, devs[i].version);
        jb_printf(&jb, ",\"compute_units\":%u,\"device_key\":", devs[i].compute_units);
        jb_string(&jb, devkey);
        jb_printf(&jb, ",\"lock_file\":");
        jb_string(&jb, lock_file);
        jb_printf(&jb, "}");
    }
    jb_printf(&jb, "]}");
    if (!jb_ok(&jb)) {
        jb_free(&jb);
        die(tr("out of memory", "не хватает памяти"));
    }
    printf("%s\n", jb_text(&jb));
    jb_free(&jb);
}

// ---------------------------------------------------------------- ASCII paths

// EN: docs/ui.md section 7.1: every path C opens on Windows must be ASCII in v1, because the
// EN: file APIs are ANSI entry points. The application root and the lock path are validated
// EN: here, fail-closed, before data/locks/ is created or the lock file is opened.
// RU: docs/ui.md раздел 7.1: любой путь, который C открывает на Windows, в v1 должен быть
// RU: ASCII, потому что файловые API - ANSI-точки входа. Корень приложения и путь lock-файла
// RU: проверяются здесь, fail-closed, до создания data/locks/ и открытия lock-файла.
int gpulock_path_ascii(const char *path) {
    if (!path || !path[0]) return 0;
    for (const unsigned char *p = (const unsigned char *)path; *p; p++)
        if (*p >= 0x80) return 0;
    return 1;
}

// ---------------------------------------------------------------- owner metadata

// EN: Formats the versioned diagnostic record: one UTF-8 line "<json>\t<sha256-of-json>\n".
// EN: The checksum covers the exact JSON bytes, so a torn or edited line is rejected.
// RU: Форматирует версионированную диагностическую запись: одна строка UTF-8
// RU: "<json>\t<sha256-json>\n". Сумма покрывает точные байты JSON, поэтому обрезанная или
// RU: правленная строка отбрасывается.
int gpulock_metadata_line(const char *json_text, char *out, size_t cap) {
    uint8_t h[32];
    sha256((const uint8_t *)json_text, strlen(json_text), h);
    char hex[65];
    static const char hexd[] = "0123456789abcdef";
    for (int k = 0; k < 32; k++) {
        hex[2 * k] = hexd[h[k] >> 4];
        hex[2 * k + 1] = hexd[h[k] & 15];
    }
    hex[64] = 0;
    int w = snprintf(out, cap, "%s\t%s\n", json_text, hex);
    return w < 0 || (size_t)w >= cap ? -1 : 0;
}

// EN: Reads and verifies the owner metadata: bounded 4 KiB read from byte 1, up to the first
// EN: newline, split at the last tab, checksum over the JSON bytes. Returns 1 and fills *out
// EN: (NUL-terminated, at most cap-1 bytes) only for a complete line with a valid checksum;
// EN: anything else - missing, empty, partial, mixed, broken checksum - returns 0 and never
// EN: changes the busy decision.
// RU: Читает и проверяет метаданные владельца: чтение до 4 КиБ с байта 1, до первого перевода
// RU: строки, разрез по последнему табу, сумма по байтам JSON. Возвращает 1 и заполняет *out
// RU: (NUL-терминировано, не более cap-1 байт) только для полной строки с верной суммой;
// RU: всё остальное - отсутствие, пустота, обрыв, каша, битая сумма - возвращает 0 и никогда
// RU: не влияет на решение о занятости.
int gpulock_read_metadata(const char *path, char *out, size_t cap) {
    if (!path || !out || cap == 0) return 0;
    out[0] = 0;
    char buf[4096];
    size_t got = 0;
#ifdef _WIN32
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    LARGE_INTEGER off;
    off.QuadPart = 1;
    if (!SetFilePointerEx(h, off, NULL, FILE_BEGIN)) { CloseHandle(h); return 0; }
    DWORD rd = 0;
    if (!ReadFile(h, buf, sizeof buf, &rd, NULL)) { CloseHandle(h); return 0; }
    CloseHandle(h);
    got = rd;
#else
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    ssize_t r = pread(fd, buf, sizeof buf, 1);
    close(fd);
    if (r <= 0) return 0;
    got = (size_t)r;
#endif
    // EN: the record is everything up to the first newline; a missing newline means the
    // EN: writer was killed mid-write (or the file is foreign) - unavailable
    // RU: запись - всё до первого перевода строки; его отсутствие значит, что писателя убили
    // RU: посреди записи (или это чужой файл) - недоступно
    char *nl = memchr(buf, '\n', got);
    if (!nl) return 0;
    size_t line_len = (size_t)(nl - buf);
    char *tab = NULL;
    for (size_t k = 0; k < line_len; k++)
        if (buf[k] == '\t') tab = &buf[k];
    if (!tab || tab == buf) return 0; // EN: no tab, or empty JSON | RU: нет таба или пустой JSON
    size_t json_len = (size_t)(tab - buf);
    size_t hex_len = line_len - json_len - 1;
    if (hex_len != 64) return 0;
    uint8_t dig[32];
    sha256((const uint8_t *)buf, json_len, dig);
    static const char hexd[] = "0123456789abcdef";
    for (int k = 0; k < 32; k++) {
        char hi = hexd[dig[k] >> 4], lo = hexd[dig[k] & 15];
        if (tab[1 + 2 * k] != hi || tab[2 + 2 * k] != lo) return 0;
    }
    if (json_len + 1 > cap) json_len = cap - 1;
    memcpy(out, buf, json_len);
    out[json_len] = 0;
    return 1;
}

// ---------------------------------------------------------------- acquire

// EN: Prints the busy error: the selected device, the GPU name, the lock path and the owner
// EN: metadata (always labelled "may be stale" - the previous owner's record can survive its
// EN: crash). Exit code 1 is the caller's job.
// RU: Печатает ошибку занятости: выбранное устройство, имя GPU, путь lock-файла и метаданные
// RU: владельца (всегда с пометкой "может быть устаревшим" - запись прежнего владельца
// RU: способна пережить его падение). Код выхода 1 - забота вызывающего.
static void print_busy(int device_index, const char *device_name, const char *lock_path) {
    fprintf(stderr, tr("GPU %d (%s) is busy: another gramvanity process holds the lock for this device\n",
                       "GPU %d (%s) занят: другой процесс gramvanity держит блокировку этого устройства\n"),
            device_index, device_name);
    fprintf(stderr, "  lock file: %s\n", lock_path);
    char meta[2048];
    if (gpulock_read_metadata(lock_path, meta, sizeof meta)) {
        fprintf(stderr, "  %s: %s\n", tr("last recorded owner (may be stale)",
                                         "последний записанный владелец (может быть устаревшим)"), meta);
    } else {
        fprintf(stderr, "  owner metadata unavailable\n");
    }
}

int gpulock_acquire(const char *root_dir, const char *device_key, int device_index,
                    const char *device_name, GpuLock *lock, char *lock_path, size_t lock_path_cap) {
    char fname[64];
    gpu_lock_filename(device_key, fname, sizeof fname);
    int w = snprintf(lock_path, lock_path_cap, "%s%cdata%clocks%c%s", root_dir, PATH_SEP, PATH_SEP,
                     PATH_SEP, fname);
    if (w < 0 || (size_t)w >= lock_path_cap) {
        fprintf(stderr, "gpu lock: path too long for device %d\n", device_index);
        return -1;
    }
    // EN: fail-closed before any filesystem side effect: two different UTF-8 paths could be
    // EN: remapped to the same or different ANSI paths and break the lock namespace
    // RU: fail-closed до любого побочного эффекта в файловой системе: два разных пути UTF-8
    // RU: могут перемапиться в один или разные ANSI-пути и сломать пространство блокировок
    if (!gpulock_path_ascii(root_dir) || !gpulock_path_ascii(lock_path)) {
        fprintf(stderr, tr("non-ASCII path is not supported in v1: %s\n",
                           "путь с не-ASCII символами не поддерживается в v1: %s\n"), lock_path);
        return -1;
    }
    char dir[4096];
    snprintf(dir, sizeof dir, "%s%cdata%clocks", root_dir, PATH_SEP, PATH_SEP);
    mkdir_p(dir);
    if (!dir_exists(dir)) {
        fprintf(stderr, tr("cannot create %s\n", "не удалось создать %s\n"), dir);
        return -1;
    }
#ifdef _WIN32
    // EN: NULL SECURITY_ATTRIBUTES keeps the handle non-inheritable (the verifier is spawned
    // EN: with bInheritHandles=TRUE); FILE_SHARE_READ | FILE_SHARE_WRITE without
    // EN: FILE_SHARE_DELETE stops another process from deleting the file while it is open.
    // RU: NULL SECURITY_ATTRIBUTES оставляет хэндл ненаследуемым (верификатор запускается с
    // RU: bInheritHandles=TRUE); FILE_SHARE_READ | FILE_SHARE_WRITE без FILE_SHARE_DELETE
    // RU: не даёт другому процессу удалить файл, пока он открыт.
    HANDLE h = CreateFileA(lock_path, GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        fprintf(stderr, tr("cannot open %s: error %lu\n", "не удалось открыть %s: ошибка %lu\n"),
                lock_path, GetLastError());
        return -1;
    }
    SetHandleInformation(h, HANDLE_FLAG_INHERIT, 0); // EN: defense in depth | RU: защита в глубину
    OVERLAPPED ov;
    memset(&ov, 0, sizeof ov);
    if (!LockFileEx(h, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &ov)) {
        DWORD e = GetLastError();
        CloseHandle(h);
        if (e == ERROR_LOCK_VIOLATION) print_busy(device_index, device_name, lock_path);
        else fprintf(stderr, tr("cannot lock %s: error %lu\n", "не удалось заблокировать %s: ошибка %lu\n"),
                     lock_path, e);
        return -1;
    }
    lock->handle = (long long)(intptr_t)h;
#else
    int fd = open(lock_path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) {
        fprintf(stderr, tr("cannot open %s: %s\n", "не удалось открыть %s: %s\n"), lock_path,
                strerror(errno));
        return -1;
    }
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        int e = errno;
        close(fd);
        if (e == EWOULDBLOCK) print_busy(device_index, device_name, lock_path);
        else fprintf(stderr, tr("cannot lock %s: %s\n", "не удалось заблокировать %s: %s\n"),
                     lock_path, strerror(e));
        return -1;
    }
    lock->handle = fd;
#endif
    // EN: the OS lock is held: overwrite the diagnostic record in place, at byte 1, in one
    // EN: call, without truncating the file. A failure warns once and does not abort.
    // RU: блокировка ОС захвачена: перезаписываем диагностическую запись на месте, с байта 1,
    // RU: одним вызовом, без усечения файла. Отказ - одно предупреждение, не прерывание.
    JsonBuf jb;
    jb_init(&jb);
    char proc_start[128];
    proc_start_token(proc_start, sizeof proc_start);
    jb_printf(&jb, "{\"v\":1,\"pid\":%d,\"proc_start\":", process_id());
    jb_string(&jb, proc_start);
    jb_printf(&jb, ",\"device\":%d,\"gpu\":", device_index);
    jb_string(&jb, device_name);
    jb_printf(&jb, ",\"key\":");
    jb_string(&jb, device_key);
    jb_printf(&jb, "}");
    char meta[4096];
    const char *json = jb_text(&jb);
    int written = 0;
    if (jb_ok(&jb) && gpulock_metadata_line(json, meta, sizeof meta) == 0) {
        size_t len = strlen(meta);
#ifdef _WIN32
        // EN: the OVERLAPPED carries the offset: with lpOverlapped != NULL WriteFile ignores
        // EN: the file pointer, so a zeroed OVERLAPPED would write at byte 0
        // RU: смещение передаётся в OVERLAPPED: при lpOverlapped != NULL WriteFile игнорирует
        // RU: позицию файла, поэтому обнулённый OVERLAPPED писал бы с байта 0
        OVERLAPPED wov;
        memset(&wov, 0, sizeof wov);
        wov.Offset = 1;
        wov.OffsetHigh = 0;
        DWORD wr = 0;
        written = WriteFile((HANDLE)(intptr_t)lock->handle, meta, (DWORD)len, &wr, &wov) && wr == len;
#else
        ssize_t wr = pwrite(fd, meta, len, 1);
        written = wr >= 0 && (size_t)wr == len;
#endif
    }
    jb_free(&jb);
    if (!written)
        fprintf(stderr, tr("warning: cannot write the GPU lock metadata (the lock itself is held)\n",
                           "предупреждение: не удалось записать метаданные GPU-блокировки (сама блокировка захвачена)\n"));
    return 0;
}

void gpulock_release(GpuLock *lock) {
    if (!lock || lock->handle < 0) return;
#ifdef _WIN32
    CloseHandle((HANDLE)(intptr_t)lock->handle);
#else
    close(lock->handle);
#endif
    lock->handle = -1;
}

int gpulock_order_targets(const GpuLockTarget *targets, int count, int *order_out) {
    if (!targets || !order_out || count <= 0) return -1;
    for (int i = 0; i < count; i++) {
        if (!targets[i].device_key || !targets[i].device_key[0]) return -1;
        order_out[i] = i;
    }
    // EN: Simple insertion sort (count <= MAX_PHYS_DEVICES == 32).
    // RU: Простая сортировка вставками (count <= MAX_PHYS_DEVICES == 32).
    for (int i = 1; i < count; i++) {
        int cur = order_out[i];
        int j = i - 1;
        while (j >= 0 && strcmp(targets[order_out[j]].device_key, targets[cur].device_key) > 0) {
            order_out[j + 1] = order_out[j];
            j--;
        }
        order_out[j + 1] = cur;
    }
    for (int i = 1; i < count; i++) {
        if (strcmp(targets[order_out[i - 1]].device_key, targets[order_out[i]].device_key) == 0)
            return -1;
    }
    return 0;
}

int gpulock_acquire_many(const char *root_dir, const GpuLockTarget *targets, int count,
                         GpuLock *locks, char (*lock_paths)[4096]) {
    if (!root_dir || !targets || !locks || !lock_paths || count <= 0 || count > 64)
        return -1;
    for (int i = 0; i < count; i++) {
        locks[i].handle = -1;
        lock_paths[i][0] = 0;
    }
    int order[64];
    if (gpulock_order_targets(targets, count, order) != 0) {
        fprintf(stderr, tr("gpu lock: invalid or duplicate device key in selection\n",
                           "блокировка GPU: неверный или дублирующийся ключ устройства в выборе\n"));
        return -1;
    }
    for (int k = 0; k < count; k++) {
        int idx = order[k];
        if (gpulock_acquire(root_dir, targets[idx].device_key, targets[idx].device_index,
                            targets[idx].device_name ? targets[idx].device_name : "",
                            &locks[idx], lock_paths[idx], sizeof lock_paths[idx]) != 0) {
            for (int r = k - 1; r >= 0; r--) {
                gpulock_release(&locks[order[r]]);
                lock_paths[order[r]][0] = 0;
            }
            return -1;
        }
    }
    return 0;
}
