// EN: control.c - the stop-control file reader (see control.h). The contract is docs/ui.md
// EN: section 5 (PR 1 item 5 / Stage 5); the module is dormant here - production wiring lands
// EN: with Stage 8. The UI writes "stop" atomically (temporary file plus replace, docs/ui.md
// EN: section 5 step 1); C only reads, never creates or deletes, and every read-side anomaly
// EN: (open/type/attribute/read error) maps to 0 silently, without blocking: an absent or
// EN: unreadable file means "no stop", never an error report (docs/ui.md section 5 step 2 and
// EN: plan invariant 4). The documented "stat" is implemented, per the owner-approved
// EN: interpretation, as a type/size check BY THE OPEN descriptor/handle (fstat on POSIX;
// EN: GetFileInformationByHandleEx/GetFileSizeEx on Windows) - a path-stat before open would
// EN: reintegrate a TOCTOU window (the object could be swapped between the stat and the open)
// EN: and is rejected.
// EN: V1 path policy (owner-approved): control_init normalizes the argument with
// EN: GetFullPathNameA (pure string resolution, OS CWD semantics, no I/O) and accepts only a
// EN: local drive-letter path on a local drive (GetDriveTypeA in {FIXED, REMOVABLE, CDROM,
// EN: RAMDISK}); UNC, device-namespace prefixes, DRIVE_REMOTE, DRIVE_UNKNOWN and
// EN: DRIVE_NO_ROOT_DIR are rejected fail-closed at init. GetDriveTypeA is called ONLY in
// EN: control_init, never in the polling path. Documented limits of that policy: DRIVE_FIXED
// EN: does not prove physically local storage; intermediate reparse points (junctions, mount
// EN: points, symlinks inside the path components) are followed transitively by the OS when
// EN: the final component is opened - a documented residual risk; a DOS-device alias redirect
// EN: (DefineDosDeviceA, winbase.h:2228) is outside the scope of local materials and is a
// EN: residual risk (it can give CreateFile side effects before the GetFileType filter); no
// EN: absolute latency guarantee is claimed for exotic filesystems.
// RU: control.c - читатель файла остановки (см. control.h). Контракт - docs/ui.md раздел 5
// RU: (пункт 5 PR 1 / Stage 5); здесь модуль спящий - врезка в производство появится в Stage 8.
// RU: UI пишет "stop" атомарно (временный файл плюс замена, docs/ui.md раздел 5, шаг 1); C
// RU: только читает, никогда не создаёт и не удаляет, и любая аномалия read-side (ошибка
// RU: open/типа/атрибутов/чтения) переводится в 0 молча, без блокировки: отсутствующий или
// RU: нечитаемый файл значит "нет остановки", а не сообщение об ошибке (docs/ui.md раздел 5,
// RU: шаг 2 и инвариант 4 плана). Документированный "stat" реализуется, по утверждённой
// RU: владельцем интерпретации, как проверка типа/размера ПО ОТКРЫТОМУ дескриптору/хэндлу
// RU: (fstat на POSIX; GetFileInformationByHandleEx/GetFileSizeEx на Windows) - path-stat
// RU: перед open вернул бы окно TOCTOU (объект могли подменить между stat и открытием) и
// RU: отвергнут.
// RU: Политика путей V1 (утверждена владельцем): control_init нормализует аргумент через
// RU: GetFullPathNameA (чистое строковое разрешение, CWD-семантика ОС, без I/O) и принимает
// RU: только локальный drive-letter путь на локальном диске (GetDriveTypeA в {FIXED, REMOVABLE,
// RU: CDROM, RAMDISK}); UNC, префиксы device-namespace, DRIVE_REMOTE, DRIVE_UNKNOWN и
// RU: DRIVE_NO_ROOT_DIR отклоняются fail-closed на init. GetDriveTypeA вызывается ТОЛЬКО в
// RU: control_init, никогда в пути опроса. Документированные границы политики: DRIVE_FIXED не
// RU: доказывает физически локальное хранилище; промежуточные reparse points (junction,
// RU: mount-point, symlink внутри компонентов пути) ОС транзитивно проходит при открытии
// RU: конечного компонента - документированный остаточный риск; переадресация DOS-device alias
// RU: (DefineDosDeviceA, winbase.h:2228) вне объёма локальных материалов и остаточный риск (она
// RU: может дать побочные эффекты CreateFile до фильтра GetFileType); абсолютная гарантия
// RU: отсутствия задержек на экзотических ФС не заявляется.
#include "sv.h"
#include "platform.h" // EN: windows.h arrives transitively on Windows | RU: windows.h транзитивно на Windows
#include "gpulock.h"  // EN: gpulock_path_ascii (docs/ui.md section 7.1) | RU: gpulock_path_ascii (docs/ui.md раздел 7.1)
#include "control.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <errno.h>
#include <fcntl.h>    // EN: O_NONBLOCK/O_CLOEXEC/O_NOFOLLOW (gpulock.c:30 precedent) | RU: O_NONBLOCK/O_CLOEXEC/O_NOFOLLOW (прецедент gpulock.c:30)
#include <unistd.h>
#include <sys/stat.h> // EN: fstat, S_ISREG | RU: fstat, S_ISREG
#endif

// EN: Module state: the normalized path plus the initialized flag. No mutexes: per the Stage 5
// EN: design the module is owned by control.c, written once by control_init before the search
// EN: and read by control_poll from the main search loop only (Stage 8 wiring), like the
// EN: status-module state that only the main loop thread touches.
// RU: Состояние модуля: нормализованный путь плюс флаг инициализации. Без мьютексов: по дизайну
// RU: Stage 5 модуль принадлежит control.c, control_init пишет его до поиска, control_poll
// RU: читает только из главного поискового цикла (врезка Stage 8), как и состояние модуля
// RU: статуса, которое трогает только главный поток.
static char control_path[4096];
static int control_inited;
static char targets_file_path[4096];
static int targets_file_inited;

// EN: ASCII fold A-Z -> a-z without tolower()/locale: the token comparison must not depend on
// EN: the C locale (docs/ui.md section 5 says "one word, case-insensitive" about ASCII bytes).
// RU: ASCII-свёртка A-Z -> a-z без tolower()/locale: сравнение токена не должно зависеть от
// RU: локали C (docs/ui.md раздел 5 говорит "одно слово, без учёта регистра" про ASCII-байты).
static unsigned char ctrl_fold(unsigned char c) {
    return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + ('a' - 'A')) : c;
}

// EN: Token parse shared by both platforms. buf holds the n bytes of the single read; size is
// EN: the file size captured BY THE SAME OPEN descriptor/handle before the read (so the pair
// EN: (n, size) describes one object; the writer's atomic replace never lets a reader see a
// EN: torn mix, docs/ui.md section 5 step 1).
// EN: Rules (docs/ui.md section 5 step 2, plan invariant 4):
// EN: - skip leading ' ', '\t', '\r', '\n';
// EN: - the token runs to the next whitespace separator or to the end of the read data;
// EN: - a separator inside the read data -> the token is complete;
// EN: - a token ending at the end of the read data is complete only when n == size (the whole
// EN:   file was read; n < 64 means a trustworthy EOF; n == 64 with size == 64 likewise);
// EN: - n != size at the token end -> the token may continue past the read -> partial -> 0
// EN:   (this defensively covers a pure short read with size > n; n == 64 with size > 64 is
// EN:   the documented incomplete case);
// EN: - a complete token equals "stop" case-insensitively (exactly 4 bytes) -> 1, otherwise 0.
// EN: Never reads more than CONTROL_READ_MAX bytes (the caller guarantees it), never performs a
// EN: second read, never treats n < 64 as EOF by itself - only the n == size comparison does.
// RU: Разбор токена, общий для обеих платформ. buf содержит n байт единственного чтения; size -
// RU: размер файла, снятый ПО ТОМУ ЖЕ ОТКРЫТОМУ дескриптору/хэндлу до чтения (пара (n, size)
// RU: описывает один объект; атомарная замена у писателя никогда не даёт читателю рваную смесь,
// RU: docs/ui.md раздел 5, шаг 1).
// RU: Правила (docs/ui.md раздел 5, шаг 2, инвариант 4 плана):
// RU: - пропустить ведущие ' ', '\t', '\r', '\n';
// RU: - токен идёт до следующего пробельного разделителя или до конца прочитанных данных;
// RU: - разделитель внутри прочитанных данных -> токен полный;
// RU: - токен, закончившийся в конце прочитанных данных, полный только при n == size (прочитан
// RU:   весь файл; n < 64 означает достоверный EOF; n == 64 при size == 64 тоже);
// RU: - n != size в конце токена -> токен может продолжаться за пределами чтения -> неполный
// RU:   -> 0 (это защитно покрывает чистое короткое чтение при size > n; n == 64 при size > 64 -
// RU:   документированный неполный случай);
// RU: - полный токен равен "stop" без учёта регистра (ровно 4 байта) -> 1, иначе 0.
// RU: Никогда не читает больше CONTROL_READ_MAX байт (гарантирует вызывающий), не делает
// RU: второго чтения, не считает n < 64 сам по себе EOF - только сравнение n == size.
static int ctrl_token_eq(const unsigned char *buf, size_t start, size_t len, const char *lit) {
    size_t i = 0;
    while (lit[i]) {
        if (i >= len || ctrl_fold(buf[start + i]) != (unsigned char)lit[i]) return 0;
        i++;
    }
    return i == len;
}

static int ctrl_parse_ex(const unsigned char *buf, size_t n, long long size, ControlCmd *out) {
    if (out) memset(out, 0, sizeof *out);
    size_t i = 0;
    while (i < n && (buf[i] == ' ' || buf[i] == '\t' || buf[i] == '\r' || buf[i] == '\n')) i++;
    if (i == n) return CONTROL_CMD_NONE;
    size_t start = i;
    while (i < n && buf[i] != ' ' && buf[i] != '\t' && buf[i] != '\r' && buf[i] != '\n') i++;
    int complete = i < n;
    if (!complete) {
        if ((long long)n != size) return CONTROL_CMD_NONE;
    }
    size_t tlen = i - start;
    if (ctrl_token_eq(buf, start, tlen, "stop")) {
        if (out) out->kind = CONTROL_CMD_STOP;
        return CONTROL_CMD_STOP;
    }
    if (ctrl_token_eq(buf, start, tlen, "power")) {
        while (i < n && (buf[i] == ' ' || buf[i] == '\t')) i++;
        if (i == n) return CONTROL_CMD_NONE;
        size_t vstart = i;
        int val = 0;
        while (i < n && buf[i] >= '0' && buf[i] <= '9') {
            if (val < 1000) val = val * 10 + (int)(buf[i] - '0');
            i++;
        }
        if (i == vstart) return CONTROL_CMD_NONE;
        if (i < n) {
            if (buf[i] != ' ' && buf[i] != '\t' && buf[i] != '\r' && buf[i] != '\n')
                return CONTROL_CMD_NONE;
        } else if ((long long)n != size) {
            return CONTROL_CMD_NONE;
        }
        if (val < 1 || val > 100) return CONTROL_CMD_NONE;
        if (out) {
            out->kind = CONTROL_CMD_POWER;
            out->power = val;
        }
        return CONTROL_CMD_POWER;
    }
    if (ctrl_token_eq(buf, start, tlen, "priority")) {
        while (i < n && (buf[i] == ' ' || buf[i] == '\t')) i++;
        if (i == n) return CONTROL_CMD_NONE;
        size_t vstart = i;
        while (i < n && buf[i] != ' ' && buf[i] != '\t' && buf[i] != '\r' && buf[i] != '\n') i++;
        if (i == n && (long long)n != size) return CONTROL_CMD_NONE;
        size_t vlen = i - vstart;
        int prio = -1;
        if (ctrl_token_eq(buf, vstart, vlen, "below"))       prio = PRIO_BELOW;
        else if (ctrl_token_eq(buf, vstart, vlen, "normal")) prio = PRIO_NORMAL;
        else if (ctrl_token_eq(buf, vstart, vlen, "above"))  prio = PRIO_ABOVE;
        else if (ctrl_token_eq(buf, vstart, vlen, "high"))   prio = PRIO_HIGH;
        if (prio < 0) return CONTROL_CMD_NONE;
        if (out) {
            out->kind = CONTROL_CMD_PRIORITY;
            out->priority = prio;
        }
        return CONTROL_CMD_PRIORITY;
    }
    if (ctrl_token_eq(buf, start, tlen, "reload")) {
        while (i < n && (buf[i] == ' ' || buf[i] == '\t')) i++;
        if (i == n) return CONTROL_CMD_NONE;
        size_t vstart = i;
        uint64_t seq = 0;
        while (i < n && buf[i] >= '0' && buf[i] <= '9') {
            uint64_t d = (uint64_t)(buf[i] - '0');
            if (seq > (UINT64_MAX - d) / 10u) return CONTROL_CMD_NONE;
            seq = seq * 10u + d;
            i++;
        }
        if (i == vstart || seq == 0) return CONTROL_CMD_NONE;
        if (i < n) {
            if (buf[i] != ' ' && buf[i] != '\t' && buf[i] != '\r' && buf[i] != '\n')
                return CONTROL_CMD_NONE;
        } else if ((long long)n != size) {
            return CONTROL_CMD_NONE;
        }
        if (out) {
            out->kind = CONTROL_CMD_RELOAD_TARGETS;
            out->reload_seq = seq;
        }
        return CONTROL_CMD_RELOAD_TARGETS;
    }
    return CONTROL_CMD_NONE;
}

static int control_validate_local_path(const char *path, char out[4096]) {
    if (!path || !path[0]) return 0;
    if (!gpulock_path_ascii(path)) return -1;
    if ((path[0] == '\\' || path[0] == '/') && (path[1] == '\\' || path[1] == '/')) return -1;
#ifdef _WIN32
    char buf[4096];
    DWORD ret = GetFullPathNameA(path, 4096, buf, NULL);
    if (ret == 0 || ret >= 4096) return -1;
    size_t len = strlen(buf);
    if (len != (size_t)ret) return -1;
    unsigned char c0 = (unsigned char)buf[0];
    if (!((c0 >= 'A' && c0 <= 'Z') || (c0 >= 'a' && c0 <= 'z'))) return -1;
    if (buf[1] != ':' || buf[2] != '\\') return -1;
    if (!gpulock_path_ascii(buf)) return -1;
    if (len >= 4096) return -1;
    char drive[4] = {buf[0], ':', '\\', 0};
    UINT dtype = GetDriveTypeA(drive);
    if (dtype == DRIVE_REMOTE || dtype == DRIVE_UNKNOWN || dtype == DRIVE_NO_ROOT_DIR) return -1;
    memcpy(out, buf, len + 1);
    return 1;
#else
    size_t len = strlen(path);
    if (len >= 4096) return -1;
    memcpy(out, path, len + 1);
    return 1;
#endif
}

int control_init(const char *path) {
    control_path[0] = 0;
    control_inited = 0;
    int rc = control_validate_local_path(path, control_path);
    if (rc == 1) control_inited = 1;
    else control_path[0] = 0;
    return rc;
}

int control_targets_init(const char *path) {
    targets_file_path[0] = 0;
    targets_file_inited = 0;
    int rc = control_validate_local_path(path, targets_file_path);
    if (rc == 1) targets_file_inited = 1;
    else targets_file_path[0] = 0;
    return rc;
}

int control_targets_read(char **out_buf, size_t *out_len, size_t max_bytes,
                         char *err, size_t err_cap) {
    if (out_buf) *out_buf = NULL;
    if (out_len) *out_len = 0;
    if (err && err_cap) err[0] = 0;
    if (!targets_file_inited || !targets_file_path[0]) {
        if (err && err_cap) snprintf(err, err_cap, "targets file not configured");
        return -1;
    }
    if (max_bytes == 0 || max_bytes > CONTROL_TARGETS_MAX_BYTES)
        max_bytes = CONTROL_TARGETS_MAX_BYTES;
    const char *path = targets_file_path;
#ifdef _WIN32
    DWORD att = GetFileAttributesA(path);
    if (att == INVALID_FILE_ATTRIBUTES || (att & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
        if (err && err_cap) snprintf(err, err_cap, "targets file missing or invalid");
        return -1;
    }
    HANDLE h = CreateFileA(path, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
                           NULL);
    if (h == INVALID_HANDLE_VALUE) {
        if (err && err_cap) snprintf(err, err_cap, "cannot open targets file");
        return -1;
    }
    FILE_ATTRIBUTE_TAG_INFO tag;
    memset(&tag, 0, sizeof tag);
    if (!GetFileInformationByHandleEx(h, FileAttributeTagInfo, &tag, sizeof tag) ||
        (tag.FileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS)) ||
        GetFileType(h) != FILE_TYPE_DISK) {
        CloseHandle(h);
        if (err && err_cap) snprintf(err, err_cap, "targets file rejected by type check");
        return -1;
    }
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart <= 0 || (uint64_t)sz.QuadPart > (uint64_t)max_bytes) {
        CloseHandle(h);
        if (err && err_cap) snprintf(err, err_cap, "targets file empty or exceeds size limit");
        return -1;
    }
    size_t want = (size_t)sz.QuadPart;
    char *buf = malloc(want + 1);
    if (!buf) {
        CloseHandle(h);
        if (err && err_cap) snprintf(err, err_cap, "out of memory");
        return -1;
    }
    size_t got = 0;
    while (got < want) {
        DWORD rd = 0;
        DWORD chunk = (want - got > 65536u) ? 65536u : (DWORD)(want - got);
        if (!ReadFile(h, buf + got, chunk, &rd, NULL)) {
            free(buf);
            CloseHandle(h);
            if (err && err_cap) snprintf(err, err_cap, "targets file read failed");
            return -1;
        }
        if (rd == 0) break;
        got += rd;
    }
    CloseHandle(h);
    if (got != want) {
        free(buf);
        if (err && err_cap) snprintf(err, err_cap, "targets file truncated during read");
        return -1;
    }
    buf[got] = 0;
    if (out_buf) *out_buf = buf; else free(buf);
    if (out_len) *out_len = got;
    return 0;
#else
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        if (err && err_cap) snprintf(err, err_cap, "cannot open targets file");
        return -1;
    }
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        if (err && err_cap) snprintf(err, err_cap, "targets file rejected by type check");
        return -1;
    }
    if (st.st_size <= 0 || (uint64_t)st.st_size > (uint64_t)max_bytes) {
        close(fd);
        if (err && err_cap) snprintf(err, err_cap, "targets file empty or exceeds size limit");
        return -1;
    }
    size_t want = (size_t)st.st_size;
    char *buf = malloc(want + 1);
    if (!buf) {
        close(fd);
        if (err && err_cap) snprintf(err, err_cap, "out of memory");
        return -1;
    }
    size_t got = 0;
    while (got < want) {
        ssize_t r = read(fd, buf + got, want - got);
        if (r < 0) {
            if (errno == EINTR) continue;
            free(buf);
            close(fd);
            if (err && err_cap) snprintf(err, err_cap, "targets file read failed");
            return -1;
        }
        if (r == 0) break;
        got += (size_t)r;
    }
    close(fd);
    if (got != want) {
        free(buf);
        if (err && err_cap) snprintf(err, err_cap, "targets file truncated during read");
        return -1;
    }
    buf[got] = 0;
    if (out_buf) *out_buf = buf; else free(buf);
    if (out_len) *out_len = got;
    return 0;
#endif
}

int control_poll_ex(ControlCmd *out) {
    if (out) memset(out, 0, sizeof *out);
    if (!control_inited) return CONTROL_CMD_NONE; // EN: never initialized, or the last init failed: no cmd | RU: не инициализирован, или последняя init не удалась: команды нет
    const char *path = control_path; // EN: the poll uses ONLY the saved normalized path | RU: poll использует ТОЛЬКО сохранённый нормализованный путь
    unsigned char buf[CONTROL_READ_MAX];
    long long size = -1;
    size_t n = 0;
#ifdef _WIN32
    // EN: Layer 1: dynamic pre-filter of the FINAL component by path (directories and reparse
    // EN: points are rejected before an open attempt; INVALID = absent or inaccessible -> no
    // EN: stop, silently). This is a cheap guard, not the authoritative type check.
    // RU: Слой 1: динамический пре-фильтр КОНЕЧНОГО компонента по пути (каталоги и reparse points
    // RU: отклоняются до попытки открытия; INVALID = отсутствует или недоступен -> остановки нет,
    // RU: молча). Это дешёвая защита, а не авторитетная проверка типа.
    DWORD att = GetFileAttributesA(path);
    if (att == INVALID_FILE_ATTRIBUTES) return 0;
    if (att & FILE_ATTRIBUTE_DIRECTORY) return 0;
    if (att & FILE_ATTRIBUTE_REPARSE_POINT) return 0;
    // EN: Layer 2: open the final component WITHOUT following its own reparse (documented
    // EN: Symbolic Link Behavior: FILE_FLAG_OPEN_REPARSE_POINT opens the link itself, and layer
    // EN: 3 then rejects it by the handle); a directory cannot be opened without
    // EN: FILE_FLAG_BACKUP_SEMANTICS and fails here. Full sharing: the reader must not hold the
    // EN: file against the writer's atomic replace or the UI's later delete.
    // RU: Слой 2: открыть конечный компонент БЕЗ прохода по его собственному reparse
    // RU: (документированное Symbolic Link Behavior: FILE_FLAG_OPEN_REPARSE_POINT открывает саму
    // RU: ссылку, и слой 3 затем отклоняет её по хэндлу); каталог без FILE_FLAG_BACKUP_SEMANTICS
    // RU: не открывается и падает здесь. Полное разделение: читатель не должен держать файл
    // RU: против атомарной замены писателя или позднего удаления со стороны UI.
    HANDLE h = CreateFileA(path, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
                           NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    // EN: Layer 3: the authoritative type check BY THE OPEN HANDLE (owner-approved
    // EN: interpretation of the documented "stat"; no path-stat between open and read). A
    // EN: reparse point (the final component really was a link), an offline file and a file
    // EN: that would trigger a recall-on-data-access are all rejected before reading: no
    // EN: unexpected storage latencies on the polling path.
    // RU: Слой 3: авторитетная проверка типа ПО ОТКРЫТОМУ ХЭНДЛУ (утверждённая владельцем
    // RU: интерпретация документированного "stat"; path-stat между open и read отсутствует).
    // RU: Reparse point (конечный компонент на самом деле ссылка), offline-файл и файл,
    // RU: который вызвал бы recall-on-data-access, отклоняются до чтения: на пути опроса нет
    // RU: неожиданных задержек хранилища.
    FILE_ATTRIBUTE_TAG_INFO tag;
    memset(&tag, 0, sizeof tag);
    if (!GetFileInformationByHandleEx(h, FileAttributeTagInfo, &tag, sizeof tag)) {
        CloseHandle(h);
        return 0;
    }
    if (tag.FileAttributes &
        (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS)) {
        CloseHandle(h);
        return 0;
    }
    // EN: Layer 4: an extra filter for non-disk objects (pipes, character devices). It does NOT
    // EN: protect against open side effects of a redirected DOS-device alias (documented
    // EN: residual risk); it only narrows the accepted classes.
    // RU: Слой 4: дополнительный фильтр не-дисковых объектов (pipe, символьные устройства). Он
    // RU: НЕ защищает от побочных эффектов открытия переадресованного DOS-device alias
    // RU: (документированный остаточный риск); он только сужает принимаемые классы.
    if (GetFileType(h) != FILE_TYPE_DISK) {
        CloseHandle(h);
        return 0;
    }
    // EN: Layer 5: the size BY THE HANDLE, before the read - the (n, size) pair describes one
    // EN: kernel object.
    // RU: Слой 5: размер ПО ХЭНДЛУ до чтения - пара (n, size) описывает один объект ядра.
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(h, &sz)) {
        CloseHandle(h);
        return 0;
    }
    size = sz.QuadPart;
    // EN: Layer 6: exactly ONE read of at most CONTROL_READ_MAX bytes; an error or zero bytes
    // EN: (an empty file carries no token) is a silent 0.
    // RU: Слой 6: ровно ОДНО чтение не более CONTROL_READ_MAX байт; ошибка или ноль байт (в
    // RU: пустом файле нет токена) - молчаливый 0.
    DWORD rd = 0;
    if (!ReadFile(h, buf, CONTROL_READ_MAX, &rd, NULL) || rd == 0) {
        CloseHandle(h);
        return 0;
    }
    n = rd;
    CloseHandle(h);
#else
    // EN: POSIX class matrix of the single open (the poll accepts only a regular file):
    // EN: - FIFO: O_NONBLOCK makes the read-only open return immediately (POSIX guarantee for
    // EN:   FIFOs), fstat then rejects it before any read - no blocking;
    // EN: - directory: open(O_RDONLY) may succeed on Linux, fstat rejects it before any read;
    // EN: - symlink: O_NOFOLLOW makes the open itself fail with ELOOP - the target is never
    // EN:   opened through the link;
    // EN: - character/block device: driver-dependent open side effects cannot be excluded
    // EN:   within this scope (fstat still rejects the object before any read); creating one
    // EN:   requires root, which is outside the threat model;
    // EN: - regular file: fstat by the descriptor, then exactly one read of at most 64 bytes.
    // EN: Every open/fstat/read failure (ENOENT included) is a silent 0.
    // RU: Классовая матрица единственного открытия POSIX (poll принимает только обычный файл):
    // RU: - FIFO: O_NONBLOCK делает read-only открытие мгновенным (POSIX-гарантия для FIFO),
    // RU:   затем fstat отклоняет объект до любого чтения - без блокировки;
    // RU: - каталог: open(O_RDONLY) на Linux может удаться, fstat отклоняет его до чтения;
    // RU: - symlink: O_NOFOLLOW приводит к провалу самого открытия с ELOOP - цель никогда не
    // RU:   открывается через ссылку;
    // RU: - символьное/блочное устройство: зависящие от драйвера побочные эффекты открытия
    // RU:   нельзя исключить в этом объёме (fstat всё равно отклоняет объект до чтения);
    // RU:   создание требует root - вне угрозной модели;
    // RU: - обычный файл: fstat по дескриптору, затем ровно одно чтение не более 64 байт.
    // RU: Любая ошибка open/fstat/read (включая ENOENT) - молчаливый 0.
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return 0; // EN: ENOENT or any error (ELOOP: a symlink is not opened at all) | RU: ENOENT или любая ошибка (ELOOP: symlink не открывается вовсе)
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd); // EN: FIFO/directory/device rejected before any read | RU: FIFO/каталог/устройство отклонены до любого чтения
        return 0;
    }
    size = (long long)st.st_size;
    ssize_t r = read(fd, buf, CONTROL_READ_MAX); // EN: exactly one read <= 64 | RU: ровно одно чтение <= 64
    close(fd);
    if (r <= 0) return 0; // EN: error or empty file | RU: ошибка или пустой файл
    n = (size_t)r;
#endif
    return ctrl_parse_ex(buf, n, size, out);
}

int control_poll_cmd(int *out_power) {
    ControlCmd cmd;
    int rc = control_poll_ex(&cmd);
    if (rc == CONTROL_CMD_POWER && out_power) *out_power = cmd.power;
    return rc;
}

int control_poll(void) {
    return control_poll_cmd(NULL) == CONTROL_CMD_STOP ? 1 : 0;
}
