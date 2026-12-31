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
static int ctrl_parse_cmd(const unsigned char *buf, size_t n, long long size, int *out_power) {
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
    if (tlen == 4 &&
        ctrl_fold(buf[start]) == 's' && ctrl_fold(buf[start + 1]) == 't' &&
        ctrl_fold(buf[start + 2]) == 'o' && ctrl_fold(buf[start + 3]) == 'p') {
        return CONTROL_CMD_STOP;
    }
    if (tlen == 5 &&
        ctrl_fold(buf[start]) == 'p' && ctrl_fold(buf[start + 1]) == 'o' &&
        ctrl_fold(buf[start + 2]) == 'w' && ctrl_fold(buf[start + 3]) == 'e' &&
        ctrl_fold(buf[start + 4]) == 'r') {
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
        if (out_power) *out_power = val;
        return CONTROL_CMD_POWER;
    }
    return CONTROL_CMD_NONE;
}

int control_init(const char *path) {
    // EN: reset-first (V1 policy): every call begins by discarding the previous configuration,
    // EN: so after any failed re-init control_poll() returns 0 and can never act on the old path.
    // RU: reset-first (политика V1): каждый вызов начинает со сброса прежней конфигурации,
    // RU: поэтому после любой неудачной переинициализации control_poll() возвращает 0 и никогда
    // RU: не действует по старому пути.
    control_path[0] = 0;
    control_inited = 0;
    if (!path || !path[0]) return 0; // EN: no path: the module stays uninitialized | RU: без пути модуль остаётся неинициализированным
#ifdef _WIN32
    // EN: V1 policy: the double-backslash prefix covers UNC (\\server\share), the device
    // EN: namespace (\\.\) and the extended-length namespace (\\?\); all are fail-closed.
    // RU: Политика V1: префикс из двух обратных слэшей покрывает UNC (\\server\share),
    // RU: device-namespace (\\.\) и extended-length namespace (\\?\); все - fail-closed.
    if (path[0] == '\\' && path[1] == '\\') return -1;
    char buf[4096];
    // EN: GetFullPathNameA is a pure string resolution against the process CWD (OS semantics,
    // EN: no I/O); a long input returns the required size and the buffer must not be read.
    // EN: Observed ANSI behavior (documented for the audit, selftest block 13): a resolution
    // EN: beyond MAX_PATH fails with ERROR_FILENAME_EXCED_RANGE (206) and ret == 0, so the
    // EN: ret >= 4096 capacity branch below is defensive; on POSIX the equivalent strlen >= 4096
    // EN: check is reachable.
    // RU: GetFullPathNameA - чистое строковое разрешение относительно CWD процесса (семантика ОС,
    // RU: без I/O); длинный вход возвращает требуемый размер, и буфер читать нельзя.
    // RU: Наблюдаемое поведение ANSI (задокументировано для аудита, блок 13 selftest):
    // RU: разрешение длиннее MAX_PATH падает с ERROR_FILENAME_EXCED_RANGE (206) и ret == 0,
    // RU: поэтому ветка ёмкости ret >= 4096 ниже - защитная; на POSIX эквивалентная проверка
    // RU: strlen >= 4096 достижима.
    DWORD ret = GetFullPathNameA(path, 4096, buf, NULL);
    if (ret == 0) return -1;
    if (ret >= 4096) return -1; // EN: insufficient capacity: a truncated buffer is never read | RU: недостаточная ёмкость: усечённый буфер не читается
    size_t len = strlen(buf);
    if (len != (size_t)ret) return -1; // EN: the resolution must be NUL-terminated exactly at ret | RU: разрешение обязано завершиться NUL ровно на ret
    // EN: V1 policy: only local drive-letter paths (X:\ form). Single-backslash-rooted and
    // EN: drive-relative inputs normalize to this form; anything else is rejected.
    // RU: Политика V1: только локальные drive-letter пути (форма X:\). Входы с корнем из одного
    // RU: обратного слэша и drive-relative нормализуются к этой форме; остальное отклоняется.
    unsigned char c0 = (unsigned char)buf[0];
    if (!((c0 >= 'A' && c0 <= 'Z') || (c0 >= 'a' && c0 <= 'z'))) return -1;
    if (buf[1] != ':' || buf[2] != '\\') return -1;
    // EN: docs/ui.md section 7.1: the file APIs are ANSI entry points, so the path C opens must
    // EN: be ASCII in v1 (kept on both platforms: the control path is a UI-supplied path and the
    // EN: UI already requires ASCII user paths).
    // RU: docs/ui.md раздел 7.1: файловые API - ANSI-точки входа, поэтому путь, который C
    // RU: открывает, в v1 должен быть ASCII (сохранено на обеих платформах: путь control
    // RU: приходит от UI, а UI уже требует ASCII для пользовательских путей).
    if (!gpulock_path_ascii(buf)) return -1;
    if (len >= 4096) return -1; // EN: explicit capacity policy (redundant with len == ret < 4096) | RU: явная политика ёмкости (избыточно при len == ret < 4096)
    // EN: V1 policy: the drive must be local. GetDriveTypeA is called only here, never in the
    // EN: polling path; REMOVABLE/CDROM/RAMDISK are accepted beside FIXED.
    // RU: Политика V1: диск должен быть локальным. GetDriveTypeA вызывается только здесь, никогда
    // RU: в пути опроса; REMOVABLE/CDROM/RAMDISK принимаются наряду с FIXED.
    char drive[4] = {buf[0], ':', '\\', 0};
    UINT dtype = GetDriveTypeA(drive);
    if (dtype == DRIVE_REMOTE || dtype == DRIVE_UNKNOWN || dtype == DRIVE_NO_ROOT_DIR) return -1;
    memcpy(control_path, buf, len + 1);
    control_inited = 1;
    return 1;
#else
    // EN: POSIX branch: there is no drive-letter namespace and no I/O-free normalization API
    // EN: (realpath() touches the filesystem and resolves symlinks), so the path is stored as
    // EN: given; a relative path keeps the OS CWD semantics and is resolved at every poll open.
    // EN: The ASCII rule (docs/ui.md section 7.1, kept in v1 for UI-supplied paths) and the
    // EN: 4096-byte capacity policy apply as on Windows.
    // RU: POSIX-ветка: namespace drive-букв нет, а API нормализации без I/O не существует
    // RU: (realpath() трогает файловую систему и проходит symlinks), поэтому путь хранится как
    // RU: есть; относительный путь сохраняет CWD-семантику ОС и разрешается при каждом открытии
    // RU: в poll. ASCII-правило (docs/ui.md раздел 7.1, сохранено в v1 для путей от UI) и
    // RU: политика ёмкости 4096 байт действуют как на Windows.
    if (!gpulock_path_ascii(path)) return -1;
    size_t len = strlen(path);
    if (len >= 4096) return -1;
    memcpy(control_path, path, len + 1);
    control_inited = 1;
    return 1;
#endif
}

int control_poll_cmd(int *out_power) {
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
    return ctrl_parse_cmd(buf, n, size, out_power);
}

int control_poll(void) {
    return control_poll_cmd(NULL) == CONTROL_CMD_STOP ? 1 : 0;
}
