// EN: platform.c - OS portability layer (see platform.h): diagnostics, time, CSPRNG, filesystem,
// EN: threads and signal handling. Every #ifdef _WIN32 fork of the program lives here.
// RU: platform.c - слой переносимости ОС (см. platform.h): диагностика, время, CSPRNG, файловая
// RU: система, потоки и обработка сигналов. Все ветки #ifdef _WIN32 живут здесь.
#include "sv.h"
#include "platform.h"
#include "i18n.h"

#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <aclapi.h>
#include <bcrypt.h>
#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <sys/stat.h>
#else
#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif
#ifdef __linux__
#include <dirent.h>
#include <sched.h>
#include <sys/random.h>
#include <sys/syscall.h>
#endif
#ifdef _WIN32
static void restrict_to_current_user(const char *path); // EN: defined below | RU: определена ниже
#endif

static void (*fatal_hook)(const char *reason, const char *message);
static volatile int fatal_in_progress;
static __thread int in_fatal_hook;

void set_fatal_hook(void (*fn)(const char *reason, const char *message)) {
    fatal_hook = fn;
}

// EN: If vsnprintf truncated inside a multi-byte UTF-8 sequence, drop the incomplete trailing
// EN: sequence so the status.json message remains valid UTF-8.
// RU: Если vsnprintf оборвал многобайтовую последовательность UTF-8, отбрасываем неполный
// RU: хвост, чтобы message в status.json оставался корректным UTF-8.
static void trim_utf8_tail(char *s, size_t cap) {
    size_t len = strlen(s);
    if (len == 0 || len + 1 < cap) return;
    size_t i = len;
    while (i > 0 && ((unsigned char)s[i - 1] & 0xC0) == 0x80) i--;
    if (i > 0) {
        unsigned char lead = (unsigned char)s[i - 1];
        size_t expected = 1;
        if ((lead & 0xE0) == 0xC0) expected = 2;
        else if ((lead & 0xF0) == 0xE0) expected = 3;
        else if ((lead & 0xF8) == 0xF0) expected = 4;
        if (len - (i - 1) < expected) s[i - 1] = 0;
    }
}

static __attribute__((noreturn)) void die_v(const char *reason, const char *fmt, va_list ap) {
    va_list ap2;
    va_copy(ap2, ap);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    fflush(stderr);
    // EN: same-thread recursion inside the fatal hook exits immediately without re-entering
    // EN: the hook or exit() atexit handlers.
    // RU: рекурсия в том же потоке внутри фатального хука сразу завершает процесс, не входя
    // RU: повторно в хук и обработчики atexit.
    if (in_fatal_hook) {
        va_end(ap2);
        _Exit(1);
    }
    char msg[512];
    msg[0] = 0;
    if (vsnprintf(msg, sizeof msg, fmt, ap2) < 0) msg[0] = 0;
    va_end(ap2);
    trim_utf8_tail(msg, sizeof msg);
    // EN: serialize concurrent cross-thread die(): the first thread runs the fatal hook (if
    // EN: any) and calls exit(1); a racing thread waits briefly so it does not kill the
    // EN: process mid-write or invoke exit() concurrently (C11 UB), then falls back to _Exit(1).
    // RU: сериализуем одновременный die() из разных потоков: первый поток выполняет фатальный
    // RU: хук (если задан) и вызывает exit(1); конкурирующий поток немного ждёт, чтобы не убить
    // RU: процесс посреди записи и не вызвать exit() конкурентно (C11 UB), затем _Exit(1).
    if (__sync_lock_test_and_set(&fatal_in_progress, 1) == 0) {
        void (*hook)(const char *, const char *) = fatal_hook;
        if (hook) {
            in_fatal_hook = 1;
            hook(reason ? reason : "internal_error", msg);
        }
        exit(1);
    }
    for (int i = 0; i < 200; i++) sleep_ms(10);
    _Exit(1);
}

__attribute__((noreturn)) void die(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    die_v("internal_error", fmt, ap);
}

__attribute__((noreturn)) void die_reason(const char *reason, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    die_v(reason, fmt, ap);
}

double now_sec(void) {
#ifdef _WIN32
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + t.tv_nsec / 1e9;
#endif
}

void sleep_ms(int ms) {
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
#endif
}

void clock_str(char *buf, size_t n) {
    time_t t = time(NULL);
    struct tm tmv;
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    strftime(buf, n, "%H:%M:%S", &tmv);
}

void fmt_wait(double sec, char *buf, size_t n) {
    // EN: Unit suffixes are the only localized part of a wait estimate; the number formatting stays
    // EN: the same so that "~2.1 h" and "~2.1 ч" carry identical precision.
    // RU: Из оценки ожидания переводятся только единицы; формат чисел остаётся прежним, чтобы
    // RU: "~2.1 h" и "~2.1 ч" имели одинаковую точность.
    if (!(sec > 0)) snprintf(buf, n, tr("0 s", "0 с"));
    else if (sec < 90) snprintf(buf, n, tr("%.0f s", "%.0f с"), sec);
    else if (sec < 5400) snprintf(buf, n, tr("%.0f min", "%.0f мин"), sec / 60);
    else if (sec < 172800) snprintf(buf, n, tr("%.1f h", "%.1f ч"), sec / 3600);
    else if (sec < 315576000) snprintf(buf, n, tr("%.1f days", "%.1f дн"), sec / 86400);
    else snprintf(buf, n, tr("%.3g years", "%.3g лет"), sec / 31557600);
}

void ts_name(char *buf, size_t n) {
    time_t t = time(NULL);
    struct tm tmv;
#ifdef _WIN32
    gmtime_s(&tmv, &t);
#else
    gmtime_r(&t, &tmv);
#endif
    strftime(buf, n, "%Y%m%d-%H%M%S", &tmv);
}

void ts_iso(char *buf, size_t n) {
    time_t t = time(NULL);
    struct tm tmv;
#ifdef _WIN32
    gmtime_s(&tmv, &t);
#else
    gmtime_r(&t, &tmv);
#endif
    strftime(buf, n, "%Y-%m-%dT%H:%M:%SZ", &tmv);
}

void random_bytes(uint8_t *p, size_t n) {
#if defined(_WIN32)
    while (n) {
        ULONG c = n > 0x10000000 ? 0x10000000 : (ULONG)n;
        if (BCryptGenRandom(NULL, p, c, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) die(tr("BCryptGenRandom failed", "BCryptGenRandom завершился ошибкой"));
        p += c;
        n -= c;
    }
#elif defined(__linux__)
    while (n) {
        ssize_t r = getrandom(p, n > 33554431 ? 33554431 : n, 0);
        if (r < 0) {
            if (errno == EINTR) continue;
            die(tr("getrandom failed", "getrandom завершился ошибкой"));
        }
        p += r;
        n -= (size_t)r;
    }
#else
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f) die_reason("io_error", tr("cannot open /dev/urandom", "не удалось открыть /dev/urandom"));
    while (n) {
        size_t r = fread(p, 1, n, f);
        if (r == 0) { fclose(f); die_reason("io_error", tr("cannot read /dev/urandom", "не удалось прочитать /dev/urandom")); }
        p += r;
        n -= r;
    }
    fclose(f);
#endif
}

int process_id(void) {
#ifdef _WIN32
    return (int)_getpid();
#else
    return (int)getpid();
#endif
}

void proc_start_token(char *out, size_t n) {
#ifdef _WIN32
    FILETIME create, ex, kernel, user;
    // EN: separate outputs: aliasing one FILETIME for all four would leave the user time
    // EN: instead of the creation time
    // RU: отдельные выходы: один FILETIME на все четыре параметра оставил бы пользовательское
    // RU: время вместо времени создания
    if (!GetProcessTimes(GetCurrentProcess(), &create, &ex, &kernel, &user)) {
        snprintf(out, n, "0");
        return;
    }
    snprintf(out, n, "%llu", (unsigned long long)(((unsigned long long)create.dwHighDateTime << 32) | create.dwLowDateTime));
#else
    // EN: boot id first: it keeps a matching PID/starttime pair from a previous boot
    // EN: from being accepted (docs/ui.md section 2.1)
    // RU: сначала boot id: он не даёт принять совпавшую пару PID/starttime из прошлой
    // RU: загрузки (docs/ui.md раздел 2.1)
    char boot[64] = "";
    FILE *bf = fopen("/proc/sys/kernel/random/boot_id", "r");
    if (bf) {
        size_t bl = fread(boot, 1, sizeof boot - 1, bf);
        fclose(bf);
        while (bl && (boot[bl - 1] == '\n' || boot[bl - 1] == '\r')) boot[--bl] = 0;
        boot[bl] = 0;
    }
    // EN: field 22 (starttime) of /proc/self/stat: parse after the last ')' because the
    // EN: command name may contain spaces and parentheses
    // RU: поле 22 (starttime) /proc/self/stat: разбираем после последней ')', потому что имя
    // RU: команды может содержать пробелы и скобки
    unsigned long long starttick = 0;
    FILE *f = fopen("/proc/self/stat", "r");
    if (f) {
        char line[4096];
        size_t ll = fread(line, 1, sizeof line - 1, f);
        fclose(f);
        line[ll] = 0;
        const char *p = strrchr(line, ')');
        if (p) { // EN: the next token is field 3, so starttime is the 20th token after ')'
                 // RU: следующий токен - поле 3, поэтому starttime - 20-й токен после ')'
            int field = 0;
            const char *s = p + 1;
            while (*s && field < 20) {
                while (*s == ' ') s++;
                if (!*s) break;
                const char *tok = s;
                while (*s && *s != ' ') s++;
                field++;
                if (field == 20) starttick = strtoull(tok, NULL, 10);
            }
        }
    }
    snprintf(out, n, "%s:%llu", boot, starttick);
#endif
}

int cpu_count(void) {
#ifdef _WIN32
    // EN: GetActiveProcessorCount(ALL_PROCESSOR_GROUPS) sees >64 logical CPUs on multi-group
    // EN: Windows hosts (Threadripper/EPYC), falling back to GetSystemInfo on older runtimes.
    // RU: GetActiveProcessorCount(ALL_PROCESSOR_GROUPS) видит >64 потоков на многогрупповых
    // RU: системах Windows, с откатом на GetSystemInfo при отсутствии символа.
    typedef DWORD (WINAPI *pfn_GetActiveProcessorCount)(WORD);
    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    if (k32) {
        pfn_GetActiveProcessorCount fn =
            (pfn_GetActiveProcessorCount)(void *)GetProcAddress(k32, "GetActiveProcessorCount");
        if (fn) {
            DWORD n = fn(0xFFFFu); // ALL_PROCESSOR_GROUPS
            if (n > 1024u) n = 1024u;
            if (n > 0u) return (int)n;
        }
    }
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    DWORD dn = si.dwNumberOfProcessors;
    if (dn > 1024u) dn = 1024u;
    return dn > 0u ? (int)dn : 4;
#else
    long c = sysconf(_SC_NPROCESSORS_ONLN);
    int n = (c <= 0) ? 4 : (c > 1024 ? 1024 : (int)c);
#ifdef __linux__
    cpu_set_t set;
    CPU_ZERO(&set);
    if (sched_getaffinity(0, sizeof set, &set) == 0) {
        int ac = CPU_COUNT(&set);
        if (ac > 0 && ac < n) n = ac;
    }
#endif
    return n < 1 ? 1 : (n > 1024 ? 1024 : n);
#endif
}

int exe_path(char *out, size_t n) {
    if (!out || n == 0) return -1;
    out[0] = 0;
    char p[4096] = {0};
#if defined(_WIN32)
    // EN: resolve from the wide executable path and convert to UTF-8: GetModuleFileNameA
    // EN: would replace non-ASCII characters with the ANSI stand-ins before any validation,
    // EN: and the GPU lock namespace must be built from the true path (docs/ui.md 1.2).
    // RU: определяем из широкого пути к исполняемому файлу и переводим в UTF-8:
    // RU: GetModuleFileNameA подменил бы не-ASCII символы ANSI-заместителями ещё до любых
    // RU: проверок, а пространство GPU-блокировок обязано строиться по настоящему пути
    // RU: (docs/ui.md 1.2).
    wchar_t wp[2048];
    DWORD wn = GetModuleFileNameW(NULL, wp, (DWORD)(sizeof wp / sizeof *wp));
    if (wn > 0 && wn < sizeof wp / sizeof *wp) {
        int m = WideCharToMultiByte(CP_UTF8, 0, wp, -1, p, (int)sizeof p, NULL, NULL);
        if (m <= 0) p[0] = 0;
    } else {
        p[0] = 0; // EN: truncation or failure: stay empty, the ASCII check fails closed
                  // RU: усечение или сбой: оставляем пустым, ASCII-проверка закроет запуск
    }
    for (char *t = p; *t; t++)
        if (*t == (char)92) *t = '/'; /* EN: 92 = backslash | RU: 92 = обратная косая черта */
#else
    ssize_t r = readlink("/proc/self/exe", p, sizeof p - 1);
    if (r <= 0 || (size_t)r >= sizeof p - 1) p[0] = 0;
    else p[r] = 0;
#endif
    if (!p[0]) return -1;
    int w = snprintf(out, n, "%s", p);
    if (w <= 0 || (size_t)w >= n) {
        out[0] = 0;
        return -1;
    }
    return 0;
}

void exe_dir(char *out, size_t n) {
    char p[4096] = {0};
    if (exe_path(p, sizeof p) != 0) {
#if defined(_WIN32)
        p[0] = 0;
#else
        strcpy(p, "./x");
#endif
    }
    char *s = strrchr(p, PATH_SEP);
    if (s) *s = 0; else strcpy(p, ".");
    snprintf(out, n, "%s", p);
}

void make_dir(const char *dir) {
#ifdef _WIN32
    // EN: restrict only a directory this call actually created (the POSIX mkdir already uses 0700)
    // RU: ограничиваем только каталог, созданный этим вызовом (POSIX mkdir уже использует 0700)
    if (CreateDirectoryA(dir, NULL)) restrict_to_current_user(dir);
#else
    mkdir(dir, 0700);
#endif
}

int dir_exists(const char *dir) {
#ifdef _WIN32
    DWORD a = GetFileAttributesA(dir);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
#else
    struct stat st;
    return stat(dir, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

void mkdir_p(const char *dir) {
    char tmp[4096];
    if (snprintf(tmp, sizeof tmp, "%s", dir) >= (int)sizeof tmp) return;
    for (char *s = tmp + 1; *s; s++) {
#ifdef _WIN32
        if (*s != '/' && *s != '\\') continue;
#else
        if (*s != PATH_SEP) continue;
#endif
        char save = *s;
        *s = 0;
        if (tmp[0]) make_dir(tmp);
        *s = save;
    }
    make_dir(tmp);
}

#ifdef _WIN32
// EN: Best-effort "owner-only" ACL for a freshly created secret file or job directory: replace
// EN: the inherited DACL with a single grant to this process's user, protected so that parent
// EN: inheritance cannot leak the access back in. The POSIX side enforces 0600/0700 at creation;
// EN: this gives Windows the same guarantee as far as NTFS allows. Failures are ignored on
// EN: purpose: on FAT or unusual setups the path simply keeps its default ACL, like before.
// RU: Best-effort ACL "только владелец" для свежесозданного секретного файла или папки задания:
// RU: заменяем унаследованный DACL единственным разрешением для пользователя процесса, защищённо
// RU: (protected), чтобы наследование от родителей не вернуло доступ. POSIX обеспечивает 0600/0700
// RU: при создании; это даёт Windows ту же гарантию, насколько позволяет NTFS. Сбои игнорируются
// RU: намеренно: на FAT или необычных конфигурациях путь просто сохраняет ACL по умолчанию.
static void restrict_to_current_user(const char *path) {
    HANDLE tok = NULL;
    DWORD len = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return;
    GetTokenInformation(tok, TokenUser, NULL, 0, &len);
    if (!len) { CloseHandle(tok); return; }
    TOKEN_USER *tu = malloc(len);
    DWORD got = 0;
    BOOL ok = tu && GetTokenInformation(tok, TokenUser, tu, len, &got);
    CloseHandle(tok);
    if (!ok) { free(tu); return; }
    EXPLICIT_ACCESSA ea;
    ZeroMemory(&ea, sizeof ea);
    ea.grfAccessPermissions = GENERIC_ALL;
    ea.grfAccessMode = GRANT_ACCESS;
    ea.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
    ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea.Trustee.TrusteeType = TRUSTEE_IS_USER;
    ea.Trustee.ptstrName = (LPSTR)tu->User.Sid;
    PACL dacl = NULL;
    if (SetEntriesInAclA(1, &ea, NULL, &dacl) == ERROR_SUCCESS) {
        SetNamedSecurityInfoA((char *)path, SE_FILE_OBJECT,
                              DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                              NULL, NULL, dacl, NULL);
        LocalFree(dacl);
    }
    free(tu);
}
// EN: Owner-only SECURITY_ATTRIBUTES applied at file creation time so secrets never exist with
// EN: inherited permissive ACLs (no TOCTOU window) and handles are never inherited by children.
// RU: Owner-only SECURITY_ATTRIBUTES, применяемые в момент создания файла, чтобы секреты никогда
// RU: не существовали с унаследованными широкими ACL (без окна TOCTOU), а хэндлы не наследовались.
typedef struct {
    SECURITY_ATTRIBUTES sa;
    SECURITY_DESCRIPTOR sd;
    PACL dacl;
    TOKEN_USER *tu;
} OwnerSecAttr;

static void owner_sec_init(OwnerSecAttr *o) {
    memset(o, 0, sizeof *o);
    o->sa.nLength = sizeof o->sa;
    o->sa.bInheritHandle = FALSE;
    HANDLE tok = NULL;
    DWORD len = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return;
    GetTokenInformation(tok, TokenUser, NULL, 0, &len);
    if (!len) { CloseHandle(tok); return; }
    o->tu = malloc(len);
    DWORD got = 0;
    BOOL ok = o->tu && GetTokenInformation(tok, TokenUser, o->tu, len, &got);
    CloseHandle(tok);
    if (!ok) { free(o->tu); o->tu = NULL; return; }
    EXPLICIT_ACCESSA ea;
    ZeroMemory(&ea, sizeof ea);
    ea.grfAccessPermissions = GENERIC_ALL;
    ea.grfAccessMode = GRANT_ACCESS;
    ea.grfInheritance = NO_INHERITANCE;
    ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea.Trustee.TrusteeType = TRUSTEE_IS_USER;
    ea.Trustee.ptstrName = (LPSTR)o->tu->User.Sid;
    if (SetEntriesInAclA(1, &ea, NULL, &o->dacl) != ERROR_SUCCESS) {
        free(o->tu);
        o->tu = NULL;
        return;
    }
    if (!InitializeSecurityDescriptor(&o->sd, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorDacl(&o->sd, TRUE, o->dacl, FALSE)) {
        LocalFree(o->dacl);
        o->dacl = NULL;
        free(o->tu);
        o->tu = NULL;
        return;
    }
    (void)SetSecurityDescriptorControl(&o->sd, SE_DACL_PROTECTED, SE_DACL_PROTECTED);
    o->sa.lpSecurityDescriptor = &o->sd;
}

static void owner_sec_free(OwnerSecAttr *o) {
    if (o->dacl) LocalFree(o->dacl);
    free(o->tu);
    memset(o, 0, sizeof *o);
}

static int win_write_all(HANDLE h, const uint8_t *data, size_t len) {
    size_t off = 0;
    while (off < len) {
        DWORD chunk = (DWORD)(len - off > 65536 ? 65536 : len - off);
        DWORD w = 0;
        if (!WriteFile(h, data + off, chunk, &w, NULL) || w == 0) return -1;
        off += (size_t)w;
    }
    return 0;
}
#endif

int platform_path_is_local(const char *path) {
    if (!path || !path[0]) return 0;
    for (const unsigned char *p = (const unsigned char *)path; *p; p++)
        if (*p < 0x20 || *p >= 0x7F) return 0;
    if ((path[0] == '\\' || path[0] == '/') && (path[1] == '\\' || path[1] == '/')) return 0;
#ifdef _WIN32
    char buf[4096];
    DWORD ret = GetFullPathNameA(path, sizeof buf, buf, NULL);
    if (ret == 0 || ret >= sizeof buf) return 0;
    if (strlen(buf) != (size_t)ret) return 0;
    unsigned char c0 = (unsigned char)buf[0];
    if (!((c0 >= 'A' && c0 <= 'Z') || (c0 >= 'a' && c0 <= 'z'))) return 0;
    if (buf[1] != ':' || buf[2] != '\\') return 0;
    for (const unsigned char *p = (const unsigned char *)buf; *p; p++)
        if (*p < 0x20 || *p >= 0x7F) return 0;
    char drive[4] = {buf[0], ':', '\\', 0};
    UINT dtype = GetDriveTypeA(drive);
    if (dtype == DRIVE_REMOTE || dtype == DRIVE_UNKNOWN || dtype == DRIVE_NO_ROOT_DIR) return 0;
#endif
    return 1;
}

int read_regular_file(const char *path, size_t max_bytes, uint8_t **out_data, size_t *out_len) {
    if (out_data) *out_data = NULL;
    if (out_len) *out_len = 0;
    if (!path || !path[0] || !out_data || !out_len) return -1;
#ifdef _WIN32
    SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, FALSE};
    HANDLE h = CreateFileA(path, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return -1;
    if (GetFileType(h) != FILE_TYPE_DISK) { CloseHandle(h); return -2; }
    LARGE_INTEGER fsz;
    if (!GetFileSizeEx(h, &fsz) || fsz.QuadPart < 0 || (uint64_t)fsz.QuadPart > (uint64_t)max_bytes) {
        CloseHandle(h);
        return -2;
    }
    size_t len = (size_t)fsz.QuadPart;
    uint8_t *buf = malloc(len ? len : 1);
    if (!buf) { CloseHandle(h); return -3; }
    size_t off = 0;
    while (off < len) {
        DWORD chunk = (DWORD)(len - off > 65536 ? 65536 : len - off);
        DWORD rd = 0;
        if (!ReadFile(h, buf + off, chunk, &rd, NULL) || rd == 0) {
            CloseHandle(h);
            memset(buf, 0, off);
            free(buf);
            return -3;
        }
        off += (size_t)rd;
    }
    CloseHandle(h);
    *out_data = buf;
    *out_len = len;
    return 0;
#else
    int fd;
    do {
        fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 ||
        (uint64_t)st.st_size > (uint64_t)max_bytes) {
        close(fd);
        return -2;
    }
    size_t len = (size_t)st.st_size;
    uint8_t *buf = malloc(len ? len : 1);
    if (!buf) { close(fd); return -3; }
    size_t off = 0;
    while (off < len) {
        ssize_t r = read(fd, buf + off, len - off);
        if (r < 0) {
            if (errno == EINTR) continue;
            close(fd);
            memset(buf, 0, off);
            free(buf);
            return -3;
        }
        if (r == 0) {
            close(fd);
            memset(buf, 0, off);
            free(buf);
            return -3;
        }
        off += (size_t)r;
    }
    close(fd);
    *out_data = buf;
    *out_len = len;
    return 0;
#endif
}

FILE *fopen_new_secret(const char *path) {
    if (!path || !path[0]) return NULL;
#ifdef _WIN32
    OwnerSecAttr osa;
    owner_sec_init(&osa);
    // EN: First try CREATE_NEW (owner-only DACL from creation on NTFS, works on FAT/exFAT too).
    // EN: Only if the file already exists, reopen with WRITE_DAC + FILE_FLAG_OPEN_REPARSE_POINT,
    // EN: verify it is a real disk file (no reparse point), enforce owner-only DACL, and truncate.
    // RU: Сначала пробуем CREATE_NEW (owner-only DACL с создания на NTFS, работает и на FAT/exFAT).
    // RU: Только если файл уже существует, переоткрываем с WRITE_DAC + FILE_FLAG_OPEN_REPARSE_POINT,
    // RU: проверяем обычный дисковый файл (без reparse point), применяем owner-only DACL и обрезаем.
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, &osa.sa, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE && GetLastError() == ERROR_FILE_EXISTS) {
        DWORD open_err = 0;
        h = CreateFileA(path, GENERIC_WRITE | WRITE_DAC, 0, &osa.sa, OPEN_EXISTING,
                        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (h == INVALID_HANDLE_VALUE) {
            open_err = GetLastError();
            // EN: Only fall back without WRITE_DAC on filesystems that do not support ACLs.
            // EN: ERROR_ACCESS_DENIED (e.g. another user's pre-created file) fails closed.
            // RU: Откатываемся без WRITE_DAC только на ФС без поддержки ACL.
            // RU: ERROR_ACCESS_DENIED (например чужой файл) отклоняется fail-closed.
            if (open_err == ERROR_INVALID_FUNCTION || open_err == ERROR_NOT_SUPPORTED) {
                h = CreateFileA(path, GENERIC_WRITE, 0, &osa.sa, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
            }
        } else if (osa.dacl) {
            DWORD sres = SetSecurityInfo(h, SE_FILE_OBJECT,
                                         DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                         NULL, NULL, osa.dacl, NULL);
            if (sres != ERROR_SUCCESS &&
                sres != ERROR_INVALID_FUNCTION && sres != ERROR_NOT_SUPPORTED) {
                CloseHandle(h);
                h = INVALID_HANDLE_VALUE;
            }
        }
        if (h != INVALID_HANDLE_VALUE) {
            BY_HANDLE_FILE_INFORMATION bhfi;
            LARGE_INTEGER zero = {0};
            if (GetFileType(h) != FILE_TYPE_DISK ||
                !GetFileInformationByHandle(h, &bhfi) ||
                (bhfi.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) != 0 ||
                !SetFilePointerEx(h, zero, NULL, FILE_BEGIN) ||
                !SetEndOfFile(h)) {
                CloseHandle(h);
                h = INVALID_HANDLE_VALUE;
            }
        }
    }
    owner_sec_free(&osa);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    int fd = _open_osfhandle((intptr_t)h, _O_WRONLY | _O_TEXT);
    if (fd < 0) { CloseHandle(h); return NULL; }
    FILE *fp = _fdopen(fd, "w");
    if (!fp) { _close(fd); return NULL; }
    return fp;
#else
    int fd;
    do {
        fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != geteuid()) {
        close(fd);
        return NULL;
    }
    (void)fchmod(fd, 0600);
    FILE *fp = fdopen(fd, "w");
    if (!fp) { close(fd); return NULL; }
    return fp;
#endif
}

int write_new_secret(const char *path, const uint8_t *data, size_t len) {
#ifdef _WIN32
    OwnerSecAttr osa;
    owner_sec_init(&osa);
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, &osa.sa, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    owner_sec_free(&osa);
    if (h == INVALID_HANDLE_VALUE) return -1;
    int ok = (win_write_all(h, data, len) == 0);
    if (ok && !FlushFileBuffers(h)) ok = 0;
    if (!CloseHandle(h)) ok = 0;
    return ok ? 0 : -1;
#else
    int fd;
    do {
        fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) return -1;
    int ok = 1;
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, data + off, len - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            ok = 0;
            break;
        }
        if (w == 0) { ok = 0; break; }
        off += (size_t)w;
    }
    if (ok) {
        while (fsync(fd) != 0) {
            if (errno == EINTR) continue;
            ok = 0;
            break;
        }
    }
    if (close(fd) != 0) ok = 0;
    return ok ? 0 : -1;
#endif
}

int write_file_replace(const char *path, const uint8_t *data, size_t len, int durable) {
    // EN: the pid suffix keeps two concurrent writers (including two processes) from sharing one
    // EN: temporary file (docs/ui.md section 3, plan section 6.1)
    // RU: суффикс с pid не даёт двум параллельным писателям (в том числе двум процессам) делить
    // RU: один временный файл (docs/ui.md раздел 3, план раздел 6.1)
    char tmp[4096 + 32];
    if (snprintf(tmp, sizeof tmp, "%s.tmp.%d", path, process_id()) >= (int)sizeof tmp) return -1;
#ifdef _WIN32
    OwnerSecAttr osa;
    owner_sec_init(&osa);
    (void)DeleteFileA(tmp); // EN: clear any stale leftover temp file before CREATE_NEW | RU: убираем остаточный tmp до CREATE_NEW
    HANDLE h = CreateFileA(tmp, GENERIC_WRITE, 0, &osa.sa, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    owner_sec_free(&osa);
    if (h == INVALID_HANDLE_VALUE) return -1;
    if (win_write_all(h, data, len) != 0) { CloseHandle(h); DeleteFileA(tmp); return -1; }
    if (durable && !FlushFileBuffers(h)) { CloseHandle(h); DeleteFileA(tmp); return -1; }
    if (!CloseHandle(h)) { DeleteFileA(tmp); return -1; }
    // EN: an antivirus, an indexer or an open viewer can hold the target for a moment: five retries
    // EN: with growing delays before giving up; on any other error, or after the last one, remove the
    // EN: temporary file and report failure - the previous <path> stays intact either way
    // RU: антивирус, индексатор или открытый просмотрщик могут удерживать файл: пять повторов с
    // RU: растущими паузами перед сдачей; при любой другой ошибке или после последней удаляем
    // RU: временный файл и сообщаем об отказе - прежний <path> в обоих случаях не тронут
    for (int attempt = 0;; attempt++) {
        if (MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING)) return 0;
        DWORD err = GetLastError();
        if (attempt >= 5 || (err != ERROR_ACCESS_DENIED && err != ERROR_SHARING_VIOLATION)) break;
        Sleep(10 << attempt); // EN: 10/20/40/80/160 ms | RU: 10/20/40/80/160 мс
    }
    DeleteFileA(tmp);
    return -1;
#else
    (void)unlink(tmp);
    int fd;
    do {
        fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) return -1;
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, data + off, len - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            close(fd);
            unlink(tmp);
            return -1;
        }
        if (w == 0) { close(fd); unlink(tmp); return -1; }
        off += (size_t)w;
    }
    (void)fchmod(fd, 0600);
    if (durable) {
        while (fsync(fd) != 0) {
            if (errno == EINTR) continue;
            close(fd);
            unlink(tmp);
            return -1;
        }
    }
    if (close(fd) != 0) { unlink(tmp); return -1; }
    if (rename(tmp, path) != 0) { unlink(tmp); return -1; }
#endif
    return 0;
}

int write_file_atomic(const char *path, const uint8_t *data, size_t len) {
    return write_file_replace(path, data, len, 1);
}

int unique_path(char *out, size_t n, const char *dir, const char *name) {
    if (!out || n == 0 || !dir || !name) return -1;
    out[0] = 0;
    for (int k = 0; k <= 100000; k++) {
        int w = !k ? snprintf(out, n, "%s%c%s", dir, PATH_SEP, name)
                   : snprintf(out, n, "%s%c%s-%d", dir, PATH_SEP, name, k);
        if (w < 0 || (size_t)w >= n) {
            out[0] = 0;
            return -1;
        }
#ifdef _WIN32
        if (GetFileAttributesA(out) == INVALID_FILE_ATTRIBUTES) {
            DWORD e = GetLastError();
            if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) return 0;
        }
#else
        struct stat st;
        if (lstat(out, &st) != 0 && errno == ENOENT) return 0;
#endif
    }
    out[0] = 0;
    return -1;
}

int parse_u64(const char *s, uint64_t *out) {
    if (!s || (unsigned char)*s < '0' || (unsigned char)*s > '9') return -1;
    errno = 0;
    char *e;
    unsigned long long v = strtoull(s, &e, 10);
    if (errno || *e || e == s) return -1;
    *out = (uint64_t)v;
    return 0;
}

int add_ovf_u64(uint64_t a, uint64_t b, uint64_t *r) {
    uint64_t s = a + b;
    if (s < a) return -1; // overflow
    *r = s;
    return 0;
}

// ---------------------------------------------------------------- threads

typedef struct { void (*fn)(void *, int, int); void *ctx; int tid, nt; } TArg;
#ifdef _WIN32
static unsigned __stdcall thunk(void *p) { TArg *a = (TArg *)p; a->fn(a->ctx, a->tid, a->nt); return 0; }
#else
static void *thunk(void *p) { TArg *a = (TArg *)p; a->fn(a->ctx, a->tid, a->nt); return NULL; }
#endif

#ifdef GV_LOCK_DEBUG
static __thread unsigned gv_held_locks;
static __thread int gv_fatal_depth;

void gv_lock_enter_fatal(void) { gv_fatal_depth++; }
void gv_lock_leave_fatal(void) { if (gv_fatal_depth > 0) gv_fatal_depth--; }
unsigned gv_lock_held_mask(void) { return gv_held_locks; }
#endif

void mutex_init(mutex_t *m) {
#ifdef GV_LOCK_DEBUG
    m->lock_id = GV_LOCK_ANON;
#ifdef _WIN32
    InitializeCriticalSection(&m->cs);
#else
    pthread_mutex_init(&m->pm, NULL);
#endif
#else
#ifdef _WIN32
    InitializeCriticalSection(m);
#else
    pthread_mutex_init(m, NULL);
#endif
#endif
}

#ifdef GV_LOCK_DEBUG
void mutex_tag(mutex_t *m, int lock_id) {
    m->lock_id = lock_id;
}
#endif

void mutex_lock(mutex_t *m) {
#ifdef GV_LOCK_DEBUG
    if (!gv_lock_order_ok(gv_held_locks, m->lock_id, gv_fatal_depth > 0)) {
        fprintf(stderr, "GV_LOCK_DEBUG: lock order violation acquiring %s (held=0x%x, fatal=%d)\n",
                gv_lock_name(m->lock_id), gv_held_locks, gv_fatal_depth);
        fflush(stderr);
        abort();
    }
#ifdef _WIN32
    EnterCriticalSection(&m->cs);
#else
    pthread_mutex_lock(&m->pm);
#endif
    if (m->lock_id >= 0 && m->lock_id <= GV_LOCK_SCHED)
        gv_held_locks |= (1u << (unsigned)m->lock_id);
#else
#ifdef _WIN32
    EnterCriticalSection(m);
#else
    pthread_mutex_lock(m);
#endif
#endif
}

void mutex_unlock(mutex_t *m) {
#ifdef GV_LOCK_DEBUG
    if (m->lock_id >= 0 && m->lock_id <= GV_LOCK_SCHED) {
        unsigned bit = 1u << (unsigned)m->lock_id;
        if (!(gv_held_locks & bit)) {
            fprintf(stderr, "GV_LOCK_DEBUG: unlocking %s not held by this thread (held=0x%x)\n",
                    gv_lock_name(m->lock_id), gv_held_locks);
            fflush(stderr);
            abort();
        }
        gv_held_locks &= ~bit;
    }
#ifdef _WIN32
    LeaveCriticalSection(&m->cs);
#else
    pthread_mutex_unlock(&m->pm);
#endif
#else
#ifdef _WIN32
    LeaveCriticalSection(m);
#else
    pthread_mutex_unlock(m);
#endif
#endif
}

void mutex_destroy(mutex_t *m) {
#ifdef GV_LOCK_DEBUG
#ifdef _WIN32
    DeleteCriticalSection(&m->cs);
#else
    pthread_mutex_destroy(&m->pm);
#endif
#else
#ifdef _WIN32
    DeleteCriticalSection(m);
#else
    pthread_mutex_destroy(m);
#endif
#endif
}

void cond_init(cond_t *c) {
#ifdef _WIN32
    InitializeConditionVariable(c);
#else
    c->monotonic = 0;
#if defined(_POSIX_MONOTONIC_CLOCK) && _POSIX_MONOTONIC_CLOCK >= 0
    pthread_condattr_t attr;
    if (pthread_condattr_init(&attr) == 0) {
        if (pthread_condattr_setclock(&attr, CLOCK_MONOTONIC) == 0 &&
            pthread_cond_init(&c->cv, &attr) == 0) {
            c->monotonic = 1;
        }
        pthread_condattr_destroy(&attr);
    }
#endif
    if (!c->monotonic) pthread_cond_init(&c->cv, NULL);
#endif
}

void cond_destroy(cond_t *c) {
#ifdef _WIN32
    (void)c;
#else
    pthread_cond_destroy(&c->cv);
#endif
}

void cond_wait(cond_t *c, mutex_t *m) {
#ifdef GV_LOCK_DEBUG
    unsigned saved = 0;
    if (m->lock_id >= 0 && m->lock_id <= GV_LOCK_SCHED) {
        unsigned bit = 1u << (unsigned)m->lock_id;
        if (!(gv_held_locks & bit)) {
            fprintf(stderr, "GV_LOCK_DEBUG: cond_wait on %s not held (held=0x%x)\n",
                    gv_lock_name(m->lock_id), gv_held_locks);
            fflush(stderr);
            abort();
        }
        saved = bit;
        gv_held_locks &= ~bit;
    }
#ifdef _WIN32
    SleepConditionVariableCS(c, &m->cs, INFINITE);
#else
    pthread_cond_wait(&c->cv, &m->pm);
#endif
    gv_held_locks |= saved;
#else
#ifdef _WIN32
    SleepConditionVariableCS(c, m, INFINITE);
#else
    pthread_cond_wait(&c->cv, m);
#endif
#endif
}

void cond_wait_ms(cond_t *c, mutex_t *m, int ms) {
    if (ms < 0) ms = 0;
#ifdef GV_LOCK_DEBUG
    unsigned saved = 0;
    if (m->lock_id >= 0 && m->lock_id <= GV_LOCK_SCHED) {
        unsigned bit = 1u << (unsigned)m->lock_id;
        if (!(gv_held_locks & bit)) {
            fprintf(stderr, "GV_LOCK_DEBUG: cond_wait_ms on %s not held (held=0x%x)\n",
                    gv_lock_name(m->lock_id), gv_held_locks);
            fflush(stderr);
            abort();
        }
        saved = bit;
        gv_held_locks &= ~bit;
    }
#ifdef _WIN32
    SleepConditionVariableCS(c, &m->cs, (DWORD)ms);
#else
    struct timespec ts;
    clock_gettime(c->monotonic ? CLOCK_MONOTONIC : CLOCK_REALTIME, &ts);
    ts.tv_sec += ms / 1000;
    ts.tv_nsec += (long)(ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
    pthread_cond_timedwait(&c->cv, &m->pm, &ts);
#endif
    gv_held_locks |= saved;
#else
#ifdef _WIN32
    SleepConditionVariableCS(c, m, (DWORD)ms);
#else
    struct timespec ts;
    clock_gettime(c->monotonic ? CLOCK_MONOTONIC : CLOCK_REALTIME, &ts);
    ts.tv_sec += ms / 1000;
    ts.tv_nsec += (long)(ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) { ts.tv_sec++; ts.tv_nsec -= 1000000000L; }
    pthread_cond_timedwait(&c->cv, m, &ts);
#endif
#endif
}

void cond_signal(cond_t *c) {
#ifdef _WIN32
    WakeConditionVariable(c);
#else
    pthread_cond_signal(&c->cv);
#endif
}

void cond_broadcast(cond_t *c) {
#ifdef _WIN32
    WakeAllConditionVariable(c);
#else
    pthread_cond_broadcast(&c->cv);
#endif
}

static volatile int g_proc_priority = PRIO_NORMAL;

static unsigned char prio_fold(unsigned char c) {
    return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + ('a' - 'A')) : c;
}

static int prio_eq(const char *s, const char *lit) {
    if (!s || !lit) return 0;
    while (*s && *lit) {
        if (prio_fold((unsigned char)*s++) != (unsigned char)*lit++) return 0;
    }
    return *s == 0 && *lit == 0;
}

int platform_parse_priority(const char *s) {
    if (prio_eq(s, "below"))  return PRIO_BELOW;
    if (prio_eq(s, "normal")) return PRIO_NORMAL;
    if (prio_eq(s, "above"))  return PRIO_ABOVE;
    if (prio_eq(s, "high"))   return PRIO_HIGH;
    return -1;
}

const char *platform_priority_name(int level) {
    switch (level) {
        case PRIO_BELOW:  return "below";
        case PRIO_ABOVE:  return "above";
        case PRIO_HIGH:   return "high";
        case PRIO_NORMAL:
        default:          return "normal";
    }
}

#ifdef __linux__
// EN: Leaf-locked registry of low-priority worker TIDs so live process priority changes
// EN: over /proc/self/task never accidentally boost CPU workers above nice 10.
// RU: Листовой реестр TID низкоприоритетных воркеров, чтобы живая смена приоритета процесса
// RU: через /proc/self/task случайно не поднимала CPU-воркеры выше nice 10.
static pthread_mutex_t g_low_tid_lock = PTHREAD_MUTEX_INITIALIZER;
static long g_low_tids[1088];
static int g_n_low_tids;

static void linux_low_tid_add(long tid) {
    if (tid <= 0) return;
    pthread_mutex_lock(&g_low_tid_lock);
    for (int i = 0; i < g_n_low_tids; i++)
        if (g_low_tids[i] == tid) { pthread_mutex_unlock(&g_low_tid_lock); return; }
    if (g_n_low_tids < (int)(sizeof g_low_tids / sizeof g_low_tids[0]))
        g_low_tids[g_n_low_tids++] = tid;
    pthread_mutex_unlock(&g_low_tid_lock);
}

static void linux_low_tid_remove(long tid) {
    if (tid <= 0) return;
    pthread_mutex_lock(&g_low_tid_lock);
    for (int i = 0; i < g_n_low_tids; i++) {
        if (g_low_tids[i] == tid) {
            g_low_tids[i] = g_low_tids[--g_n_low_tids];
            break;
        }
    }
    pthread_mutex_unlock(&g_low_tid_lock);
}

static int linux_is_low_tid(long tid) {
    int found = 0;
    pthread_mutex_lock(&g_low_tid_lock);
    for (int i = 0; i < g_n_low_tids; i++)
        if (g_low_tids[i] == tid) { found = 1; break; }
    pthread_mutex_unlock(&g_low_tid_lock);
    return found;
}
#endif

int platform_set_process_priority(int level) {
    if (level < PRIO_BELOW || level > PRIO_HIGH) return -1;
#ifdef _WIN32
    DWORD cls = NORMAL_PRIORITY_CLASS;
    switch (level) {
        case PRIO_BELOW:  cls = BELOW_NORMAL_PRIORITY_CLASS; break;
        case PRIO_NORMAL: cls = NORMAL_PRIORITY_CLASS;       break;
        case PRIO_ABOVE:  cls = ABOVE_NORMAL_PRIORITY_CLASS; break;
        case PRIO_HIGH:   cls = HIGH_PRIORITY_CLASS;         break;
        default:          return -1;
    }
    if (!SetPriorityClass(GetCurrentProcess(), cls)) return -1;
    __atomic_store_n(&g_proc_priority, level, __ATOMIC_RELAXED);
    return 0;
#else
    int nice_val = 0;
    switch (level) {
        case PRIO_BELOW:  nice_val = 10;  break;
        case PRIO_NORMAL: nice_val = 0;   break;
        case PRIO_ABOVE:  nice_val = -5;  break;
        case PRIO_HIGH:   nice_val = -10; break;
        default:          return -1;
    }
    errno = 0;
    if (setpriority(PRIO_PROCESS, 0, nice_val) != 0) {
        if (errno == EPERM || errno == EACCES) return -2;
        return -1;
    }
    __atomic_store_n(&g_proc_priority, level, __ATOMIC_RELAXED);
#ifdef __linux__
    // EN: On Linux/NPTL setpriority(PRIO_PROCESS, 0, ...) only updates the calling thread;
    // EN: propagate to all non-low-priority worker TIDs in /proc/self/task.
    // RU: В Linux/NPTL setpriority(PRIO_PROCESS, 0, ...) меняет только вызывающий поток;
    // RU: распространяем на все не-низкоприоритетные TID в /proc/self/task.
    DIR *d = opendir("/proc/self/task");
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (de->d_name[0] < '0' || de->d_name[0] > '9') continue;
            char *endp = NULL;
            long tid = strtol(de->d_name, &endp, 10);
            if (!endp || *endp != 0 || tid <= 0) continue;
            if (linux_is_low_tid(tid)) continue;
            (void)setpriority(PRIO_PROCESS, (id_t)tid, nice_val);
        }
        closedir(d);
    }
#endif
    return 0;
#endif
}

static __thread int g_is_low_prio_thread;

void platform_sync_low_thread_priority(int *last_proc_prio) {
    if (!g_is_low_prio_thread) return;
    int cur = __atomic_load_n(&g_proc_priority, __ATOMIC_RELAXED);
    if (last_proc_prio && *last_proc_prio == cur) return;
    if (last_proc_prio) *last_proc_prio = cur;
#ifdef _WIN32
    // EN: Under HIGH_PRIORITY_CLASS (base 13), THREAD_PRIORITY_LOWEST (-2 -> 11) still preempts
    // EN: normal interactive desktop threads (8-10); use THREAD_PRIORITY_IDLE (base 1) at high.
    // RU: При HIGH_PRIORITY_CLASS (база 13) THREAD_PRIORITY_LOWEST (-2 -> 11) всё ещё вытесняет
    // RU: интерактивные потоки ОС/браузера (8-10); для high используем THREAD_PRIORITY_IDLE (1).
    int tprio = THREAD_PRIORITY_BELOW_NORMAL;
    if (cur >= PRIO_HIGH)       tprio = THREAD_PRIORITY_IDLE;
    else if (cur >= PRIO_ABOVE) tprio = THREAD_PRIORITY_LOWEST;
    SetThreadPriority(GetCurrentThread(), tprio);
#elif defined(__linux__)
    long tid = syscall(SYS_gettid);
    if (tid > 0) (void)setpriority(PRIO_PROCESS, (id_t)tid, 10);
#endif
}

typedef struct {
    void (*fn)(void *);
    void *arg;
    int low_priority;
} RawThreadArg;

#ifdef _WIN32
static unsigned __stdcall raw_thread_thunk(void *p) {
    RawThreadArg a = *(RawThreadArg *)p;
    free(p);
    if (a.low_priority) {
        g_is_low_prio_thread = 1;
        platform_sync_low_thread_priority(NULL);
    }
    a.fn(a.arg);
    return 0;
}
#else
static void *raw_thread_thunk(void *p) {
    RawThreadArg a = *(RawThreadArg *)p;
    free(p);
#ifdef __linux__
    long tid = a.low_priority ? syscall(SYS_gettid) : 0;
    if (a.low_priority) linux_low_tid_add(tid);
#endif
    if (a.low_priority) {
        g_is_low_prio_thread = 1;
        platform_sync_low_thread_priority(NULL);
    }
    a.fn(a.arg);
#ifdef __linux__
    if (a.low_priority) linux_low_tid_remove(tid);
#endif
    return NULL;
}
#endif

int thread_start(thread_t *t, void (*fn)(void *), void *arg, int low_priority) {
    if (!t || !fn) return -1;
    memset(t, 0, sizeof *t);
    RawThreadArg *ra = malloc(sizeof *ra);
    if (!ra) return -1;
    ra->fn = fn;
    ra->arg = arg;
    ra->low_priority = low_priority;
#ifdef _WIN32
    t->h = (HANDLE)_beginthreadex(NULL, 0, raw_thread_thunk, ra, 0, NULL);
    if (!t->h) { free(ra); return -1; }
#else
    if (pthread_create(&t->h, NULL, raw_thread_thunk, ra) != 0) { free(ra); return -1; }
    t->active = 1;
#endif
    return 0;
}

void thread_join(thread_t *t) {
    if (!t) return;
#ifdef _WIN32
    if (t->h) {
        WaitForSingleObject(t->h, INFINITE);
        CloseHandle(t->h);
        t->h = NULL;
    }
#else
    if (t->active) {
        pthread_join(t->h, NULL);
        t->active = 0;
    }
#endif
}

void parallel(int nt, void (*fn)(void *, int, int), void *ctx) {
    if (nt <= 1) { fn(ctx, 0, 1); return; }
    TArg *args = calloc((size_t)nt, sizeof *args);
#ifdef _WIN32
    HANDLE *h = calloc((size_t)nt, sizeof *h);
#else
    pthread_t *h = calloc((size_t)nt, sizeof *h);
#endif
    if (!args || !h) die(tr("out of memory", "не хватает памяти"));
    for (int i = 0; i < nt; i++) {
        args[i] = (TArg){fn, ctx, i, nt};
#ifdef _WIN32
        h[i] = (HANDLE)_beginthreadex(NULL, 0, thunk, &args[i], 0, NULL);
        if (!h[i]) die(tr("thread start failed", "не удалось запустить поток"));
#else
        if (pthread_create(&h[i], NULL, thunk, &args[i]) != 0) die(tr("thread start failed", "не удалось запустить поток"));
#endif
    }
    for (int i = 0; i < nt; i++) {
#ifdef _WIN32
        WaitForSingleObject(h[i], INFINITE);
        CloseHandle(h[i]);
#else
        pthread_join(h[i], NULL);
#endif
    }
    free(args);
    free(h);
}

// ---------------------------------------------------------------- child process I/O (no shell)

#ifdef _WIN32
// EN: Quotes one argument for the Windows CreateProcessW command-line parser (handles spaces,
// EN: embedded quotes, backslashes before quotes or at the end, and empty arguments).
// RU: Экранирует один аргумент для разборщика командной строки CreateProcessW Windows (обрабатывает
// RU: пробелы, встроенные кавычки, обратные слеши перед кавычками или в конце и пустые аргументы).
static int win_quote_arg(const char *arg, char *out, size_t cap) {
    size_t o = 0;
    if (cap < 3) return 0;
    out[o++] = '"';
    for (size_t i = 0; arg[i];) {
        if (arg[i] == '\\') {
            size_t run = 0;
            while (arg[i + run] == '\\') run++;
            int quote_next = arg[i + run] == '"' || arg[i + run] == 0;
            size_t need = run * (quote_next ? 2 : 1);
            if (o + need + 2 > cap) return 0;
            for (size_t k = 0; k < need; k++) out[o++] = '\\';
            i += run;
        } else if (arg[i] == '"') {
            if (o + 4 > cap) return 0; // EN: '\"' + closing '"' + NUL | RU: '\"' + закрывающая '"' + NUL
            out[o++] = '\\';
            out[o++] = '"';
            i++;
        } else {
            if (o + 3 > cap) return 0; // EN: char + closing '"' + NUL | RU: символ + закрывающая '"' + NUL
            out[o++] = arg[i++];
        }
    }
    out[o++] = '"';
    out[o] = 0;
    return 1;
}

int run_child_io(const char *prog_path, const char *const *argv,
                 const void *stdin_data, size_t stdin_len,
                 char *out_buf, size_t out_cap, size_t *out_len,
                 int timeout_ms, int *exit_code) {
    if (out_buf && out_cap > 0) out_buf[0] = 0;
    if (out_len) *out_len = 0;
    if (exit_code) *exit_code = -1;
    if (!prog_path || !prog_path[0]) return -1;
    if (stdin_len > 0 && (!stdin_data || stdin_len > 4096)) return -1;

    char exe_win[4096];
    int el = snprintf(exe_win, sizeof exe_win, "%s", prog_path);
    if (el <= 0 || (size_t)el >= sizeof exe_win) return -1;
    for (char *p = exe_win; *p; p++)
        if (*p == '/') *p = '\\';

    char cmdline[16384];
    size_t co = 0;
    const char *default_argv[2] = {exe_win, NULL};
    const char *const *av = (argv && argv[0]) ? argv : default_argv;
    for (size_t i = 0; av[i]; i++) {
        if (i > 0) {
            if (co + 2 > sizeof cmdline) return -1;
            cmdline[co++] = ' ';
        }
        const char *arg = (i == 0 && av == argv && strcmp(av[0], prog_path) == 0) ? exe_win : av[i];
        char q[4400];
        if (!win_quote_arg(arg, q, sizeof q)) return -1;
        size_t ql = strlen(q);
        if (co + ql + 1 > sizeof cmdline) return -1;
        memcpy(cmdline + co, q, ql);
        co += ql;
    }
    cmdline[co] = 0;

    // EN: Create pipes non-inheritable first, then explicitly mark only the child ends
    // EN: inheritable (closes any inheritance window during concurrent CreateProcess calls).
    // EN: Use an 8 KiB buffer for stdin so a max 4096-byte write never blocks before timeout.
    // RU: Сначала создаём каналы ненаследуемыми, затем явно помечаем наследуемыми только
    // RU: дочерние концы (убираем окно наследования при параллельных CreateProcess).
    // RU: Буфер 8 КиБ для stdin гарантирует, что запись до 4096 байт не заблокируется.
    HANDLE in_rd = NULL, in_wr = NULL, out_rd = NULL, out_wr = NULL, nul_h = INVALID_HANDLE_VALUE;
    if (!CreatePipe(&in_rd, &in_wr, NULL, 8192)) return -1;
    if (!SetHandleInformation(in_rd, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT) ||
        !CreatePipe(&out_rd, &out_wr, NULL, 0)) {
        CloseHandle(in_rd); CloseHandle(in_wr);
        return -1;
    }
    if (!SetHandleInformation(out_wr, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT)) {
        CloseHandle(in_rd); CloseHandle(in_wr);
        CloseHandle(out_rd); CloseHandle(out_wr);
        return -1;
    }
    SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, TRUE};
    nul_h = CreateFileA("NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
    if (nul_h == INVALID_HANDLE_VALUE) {
        CloseHandle(in_rd); CloseHandle(in_wr);
        CloseHandle(out_rd); CloseHandle(out_wr);
        return -1;
    }

    // EN: Explicit handle-inheritance whitelist so no GPU lock handle can ever leak into the child.
    // EN: Convert UTF-8 path and command line to UTF-16 and use CreateProcessW so non-ASCII
    // EN: installation paths on Windows spawn child probes and verifiers cleanly.
    // RU: Явный белый список наследуемых хэндлов, чтобы ни один хэндл GPU-блокировки не утёк в
    // RU: дочерний процесс. Переводим UTF-8 в UTF-16 и вызываем CreateProcessW, чтобы не-ASCII
    // RU: пути установки в Windows корректно запускали дочерние пробы и верификатор.
    WCHAR exe_w[4096];
    int exe_wn = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, exe_win, -1, exe_w,
                                     (int)(sizeof exe_w / sizeof exe_w[0]));
    int cmd_wn = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, cmdline, -1, NULL, 0);
    WCHAR *cmd_w = (exe_wn > 0 && cmd_wn > 0) ? (WCHAR *)malloc((size_t)cmd_wn * sizeof(WCHAR)) : NULL;
    if (!cmd_w || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, cmdline, -1, cmd_w, cmd_wn) <= 0) {
        free(cmd_w);
        CloseHandle(in_rd); CloseHandle(in_wr);
        CloseHandle(out_rd); CloseHandle(out_wr);
        CloseHandle(nul_h);
        return -1;
    }

    HANDLE inherit_list[3] = {in_rd, out_wr, nul_h};
    SIZE_T attr_sz = 0;
    InitializeProcThreadAttributeList(NULL, 1, 0, &attr_sz);
    LPPROC_THREAD_ATTRIBUTE_LIST attr_list = attr_sz ? (LPPROC_THREAD_ATTRIBUTE_LIST)malloc(attr_sz) : NULL;
    int attr_inited = 0, started = 0;
    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof pi);

    if (attr_list && InitializeProcThreadAttributeList(attr_list, 1, 0, &attr_sz)) {
        attr_inited = 1;
        if (UpdateProcThreadAttribute(attr_list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                      inherit_list, sizeof inherit_list, NULL, NULL)) {
            STARTUPINFOEXW siex;
            memset(&siex, 0, sizeof siex);
            siex.StartupInfo.cb = sizeof siex;
            siex.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
            siex.StartupInfo.hStdInput = in_rd;
            siex.StartupInfo.hStdOutput = out_wr;
            siex.StartupInfo.hStdError = nul_h;
            siex.lpAttributeList = attr_list;
            started = CreateProcessW(exe_w, cmd_w, NULL, NULL, TRUE,
                                     CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
                                     NULL, NULL, &siex.StartupInfo, &pi);
        }
    }
    free(cmd_w);
    if (attr_inited) DeleteProcThreadAttributeList(attr_list);
    free(attr_list);
    CloseHandle(in_rd);
    CloseHandle(out_wr);
    CloseHandle(nul_h);
    if (!started) {
        CloseHandle(in_wr);
        CloseHandle(out_rd);
        return -1;
    }
    CloseHandle(pi.hThread);

    int write_ok = 1;
    if (stdin_data && stdin_len > 0) {
        const uint8_t *p = (const uint8_t *)stdin_data;
        size_t off = 0;
        while (off < stdin_len) {
            DWORD chunk = (stdin_len - off > 65536) ? 65536 : (DWORD)(stdin_len - off);
            DWORD written = 0;
            if (!WriteFile(in_wr, p + off, chunk, &written, NULL) || written == 0) {
                write_ok = 0;
                break;
            }
            off += (size_t)written;
        }
    }
    CloseHandle(in_wr);

    size_t total = 0;
    char drain[512];
    int read_ok = 1;
    int timed_out = 0;
    if (timeout_ms <= 0) {
        for (;;) {
            DWORD got = 0;
            size_t room = (out_buf && out_cap > 1 && total < out_cap - 1) ? (out_cap - 1 - total) : 0;
            BOOL ok = room > 0 ? ReadFile(out_rd, out_buf + total, (DWORD)(room > 65536 ? 65536 : room), &got, NULL)
                               : ReadFile(out_rd, drain, (DWORD)sizeof drain, &got, NULL);
            if (!ok) {
                if (GetLastError() != ERROR_BROKEN_PIPE) read_ok = 0;
                break;
            }
            if (got == 0) break;
            if (room > 0) total += (size_t)got;
        }
        WaitForSingleObject(pi.hProcess, INFINITE);
    } else {
        double deadline = now_sec() + (double)timeout_ms / 1000.0;
        for (;;) {
            double rem_sec = deadline - now_sec();
            if (rem_sec <= 0.0) {
                timed_out = 1;
                TerminateProcess(pi.hProcess, 124);
                WaitForSingleObject(pi.hProcess, 2000);
                break;
            }
            DWORD avail = 0;
            if (!PeekNamedPipe(out_rd, NULL, 0, NULL, &avail, NULL)) {
                if (GetLastError() != ERROR_BROKEN_PIPE) read_ok = 0;
                break;
            }
            if (avail > 0) {
                DWORD got = 0;
                size_t room = (out_buf && out_cap > 1 && total < out_cap - 1) ? (out_cap - 1 - total) : 0;
                DWORD want = room > 0 ? (DWORD)(room < avail ? room : avail) : (DWORD)(sizeof drain < avail ? sizeof drain : avail);
                if (want > 65536) want = 65536;
                BOOL ok = room > 0 ? ReadFile(out_rd, out_buf + total, want, &got, NULL)
                                   : ReadFile(out_rd, drain, want, &got, NULL);
                if (!ok) {
                    if (GetLastError() != ERROR_BROKEN_PIPE) read_ok = 0;
                    break;
                }
                if (got == 0) break;
                if (room > 0) total += (size_t)got;
                continue;
            }
            DWORD slice = rem_sec * 1000.0 < 10.0 ? (DWORD)(rem_sec * 1000.0 + 1.0) : 10;
            DWORD w = WaitForSingleObject(pi.hProcess, slice);
            if (w == WAIT_OBJECT_0) {
                // EN: child exited; check PeekNamedPipe first so an already-finished empty
                // EN: pipe succeeds cleanly, while unread data past deadline reports timeout.
                // RU: дочерний процесс завершился; сначала PeekNamedPipe, чтобы пустой канал
                // RU: завершился чисто, а непрочитанные данные после deadline дали таймаут.
                for (;;) {
                    DWORD rem = 0, got = 0;
                    if (!PeekNamedPipe(out_rd, NULL, 0, NULL, &rem, NULL)) {
                        if (GetLastError() != ERROR_BROKEN_PIPE) read_ok = 0;
                        break;
                    }
                    if (rem == 0) break;
                    if (now_sec() >= deadline) {
                        timed_out = 1;
                        break;
                    }
                    size_t room = (out_buf && out_cap > 1 && total < out_cap - 1) ? (out_cap - 1 - total) : 0;
                    DWORD want = room > 0 ? (DWORD)(room < rem ? room : rem) : (DWORD)(sizeof drain < rem ? sizeof drain : rem);
                    if (want > 65536) want = 65536;
                    BOOL ok = room > 0 ? ReadFile(out_rd, out_buf + total, want, &got, NULL)
                                       : ReadFile(out_rd, drain, want, &got, NULL);
                    if (!ok) {
                        if (GetLastError() != ERROR_BROKEN_PIPE) read_ok = 0;
                        break;
                    }
                    if (got == 0) break;
                    if (room > 0) total += (size_t)got;
                }
                break;
            }
        }
        if (!timed_out) {
            double rem = deadline - now_sec();
            DWORD wait_ms = rem > 0.0 ? (DWORD)(rem * 1000.0 + 1.0) : 0;
            if (WaitForSingleObject(pi.hProcess, wait_ms) != WAIT_OBJECT_0) {
                timed_out = 1;
                TerminateProcess(pi.hProcess, 124);
                WaitForSingleObject(pi.hProcess, 2000);
            }
        }
    }

    DWORD code = (DWORD)-1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(out_rd);
    CloseHandle(pi.hProcess);
    if (out_buf && out_cap > 0) out_buf[total] = 0;
    if (out_len) *out_len = total;
    if (exit_code) *exit_code = (int)code;
    if (timed_out) return -2;
    return (write_ok && read_ok) ? 0 : -1;
}
#else
// EN: Moves fd above STDERR_FILENO with FD_CLOEXEC so posix_spawn dup2 targets (0, 1, 2) never
// EN: alias the source descriptors even if the caller started with closed stdio.
// RU: Переносит fd выше STDERR_FILENO с FD_CLOEXEC, чтобы цели dup2 в posix_spawn (0, 1, 2)
// RU: никогда не совпадали с исходными дескрипторами, даже если у процесса закрыт stdio.
static int ensure_cloexec_hi(int fd) {
    if (fd < 0) return -1;
    if (fd < 3) {
        int hi = fcntl(fd, F_DUPFD_CLOEXEC, 3);
        close(fd);
        return hi;
    }
    if (fcntl(fd, F_SETFD, FD_CLOEXEC) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static pthread_once_t sigpipe_once = PTHREAD_ONCE_INIT;

static void ignore_sigpipe_once(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = SIG_IGN;
    sigaction(SIGPIPE, &sa, NULL);
}

static int make_cloexec_pipe(int fds[2]) {
#ifdef __linux__
    if (pipe2(fds, O_CLOEXEC) != 0) return -1;
#else
    if (pipe(fds) != 0) return -1;
#endif
    fds[0] = ensure_cloexec_hi(fds[0]);
    fds[1] = ensure_cloexec_hi(fds[1]);
    if (fds[0] < 0 || fds[1] < 0) {
        if (fds[0] >= 0) close(fds[0]);
        if (fds[1] >= 0) close(fds[1]);
        fds[0] = fds[1] = -1;
        return -1;
    }
    return 0;
}

int run_child_io(const char *prog_path, const char *const *argv,
                 const void *stdin_data, size_t stdin_len,
                 char *out_buf, size_t out_cap, size_t *out_len,
                 int timeout_ms, int *exit_code) {
    if (out_buf && out_cap > 0) out_buf[0] = 0;
    if (out_len) *out_len = 0;
    if (exit_code) *exit_code = -1;
    if (!prog_path || !prog_path[0]) return -1;
    if (stdin_len > 0 && (!stdin_data || stdin_len > 4096)) return -1;

    // EN: Ignore SIGPIPE once (thread-safe) so an early-exiting child yields EPIPE instead of
    // EN: terminating us; the child gets SIG_DFL back via POSIX_SPAWN_SETSIGDEF below.
    // RU: Игнорируем SIGPIPE один раз (потокобезопасно), чтобы ранний выход дочернего процесса
    // RU: давал EPIPE вместо убийства процесса; дочернему процессу возвращаем SIG_DFL ниже.
    pthread_once(&sigpipe_once, ignore_sigpipe_once);

    int in_pipe[2] = {-1, -1}, out_pipe[2] = {-1, -1}, devnull = -1;
    if (make_cloexec_pipe(in_pipe) != 0) return -1;
    if (make_cloexec_pipe(out_pipe) != 0) {
        close(in_pipe[0]); close(in_pipe[1]);
        return -1;
    }
    devnull = ensure_cloexec_hi(open("/dev/null", O_WRONLY | O_CLOEXEC));
    if (devnull < 0) {
        close(in_pipe[0]); close(in_pipe[1]);
        close(out_pipe[0]); close(out_pipe[1]);
        return -1;
    }

    posix_spawn_file_actions_t fa;
    posix_spawnattr_t attr;
    if (posix_spawn_file_actions_init(&fa) != 0) {
        close(in_pipe[0]); close(in_pipe[1]);
        close(out_pipe[0]); close(out_pipe[1]);
        close(devnull);
        return -1;
    }
    if (posix_spawnattr_init(&attr) != 0) {
        posix_spawn_file_actions_destroy(&fa);
        close(in_pipe[0]); close(in_pipe[1]);
        close(out_pipe[0]); close(out_pipe[1]);
        close(devnull);
        return -1;
    }
    sigset_t sigdef;
    sigemptyset(&sigdef);
    sigaddset(&sigdef, SIGPIPE);
    int attr_err = posix_spawnattr_setsigdefault(&attr, &sigdef) ||
                   posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGDEF);
    int fa_err = posix_spawn_file_actions_adddup2(&fa, in_pipe[0], STDIN_FILENO) ||
                 posix_spawn_file_actions_adddup2(&fa, out_pipe[1], STDOUT_FILENO) ||
                 posix_spawn_file_actions_adddup2(&fa, devnull, STDERR_FILENO);

    char *default_argv[2] = {(char *)prog_path, NULL};
    char *const *av = (argv && argv[0]) ? (char *const *)argv : default_argv;
    pid_t pid = -1;
    int sp_rc = (fa_err || attr_err) ? -1 : posix_spawn(&pid, prog_path, &fa, &attr, av, environ);
    posix_spawnattr_destroy(&attr);
    posix_spawn_file_actions_destroy(&fa);
    close(in_pipe[0]);
    close(out_pipe[1]);
    close(devnull);
    if (sp_rc != 0) {
        close(in_pipe[1]);
        close(out_pipe[0]);
        return -1;
    }

    int write_ok = 1;
    if (stdin_data && stdin_len > 0) {
        const uint8_t *p = (const uint8_t *)stdin_data;
        size_t off = 0;
        while (off < stdin_len) {
            ssize_t w = write(in_pipe[1], p + off, stdin_len - off);
            if (w < 0) {
                if (errno == EINTR) continue;
                write_ok = 0;
                break;
            }
            if (w == 0) { write_ok = 0; break; }
            off += (size_t)w;
        }
    }
    close(in_pipe[1]);

    size_t total = 0;
    char drain[512];
    int read_ok = 1;
    int timed_out = 0;
    double deadline = timeout_ms > 0 ? (now_sec() + (double)timeout_ms / 1000.0) : 0.0;
    for (;;) {
        if (timeout_ms > 0) {
            double rem = deadline - now_sec();
            if (rem <= 0.0) { timed_out = 1; break; }
            double rem_ms = rem * 1000.0;
            int ms = rem_ms >= (double)INT_MAX ? INT_MAX : (rem_ms < 1.0 ? 1 : (int)rem_ms);
            struct pollfd pfd = {out_pipe[0], POLLIN, 0};
            int pr = poll(&pfd, 1, ms);
            if (pr == 0) { timed_out = 1; break; }
            if (pr < 0) {
                if (errno == EINTR) continue;
                read_ok = 0;
                break;
            }
        }
        size_t room = (out_buf && out_cap > 1 && total < out_cap - 1) ? (out_cap - 1 - total) : 0;
        ssize_t r = room > 0 ? read(out_pipe[0], out_buf + total, room)
                             : read(out_pipe[0], drain, sizeof drain);
        if (r < 0) {
            if (errno == EINTR) continue;
            read_ok = 0;
            break;
        }
        if (r == 0) break;
        if (room > 0) total += (size_t)r;
    }
    close(out_pipe[0]);

    int st = 0;
    int reaped = 0;
    if (timed_out) {
        kill(pid, SIGKILL);
        for (;;) {
            pid_t wr = waitpid(pid, &st, 0);
            if (wr == pid) { reaped = 1; break; }
            if (wr < 0 && errno == EINTR) continue;
            break;
        }
    } else if (timeout_ms > 0) {
        for (;;) {
            pid_t wr = waitpid(pid, &st, WNOHANG);
            if (wr == pid) { reaped = 1; break; }
            if (wr < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (now_sec() >= deadline) {
                timed_out = 1;
                kill(pid, SIGKILL);
                for (;;) {
                    pid_t wr2 = waitpid(pid, &st, 0);
                    if (wr2 == pid) { reaped = 1; break; }
                    if (wr2 < 0 && errno == EINTR) continue;
                    break;
                }
                break;
            }
            sleep_ms(10);
        }
    } else {
        for (;;) {
            pid_t wr = waitpid(pid, &st, 0);
            if (wr == pid) { reaped = 1; break; }
            if (wr < 0 && errno == EINTR) continue;
            break;
        }
    }

    if (out_buf && out_cap > 0) out_buf[total] = 0;
    if (out_len) *out_len = total;
    if (exit_code && reaped) {
        if (WIFEXITED(st)) *exit_code = WEXITSTATUS(st);
        else if (WIFSIGNALED(st)) *exit_code = 128 + WTERMSIG(st);
        else *exit_code = -1;
    }
    if (timed_out) return -2;
    return (write_ok && read_ok && reaped) ? 0 : -1;
}
#endif

// ---------------------------------------------------------------- dynamic libraries

dynlib_t dynlib_open(const char *name) {
    if (!name || !name[0]) return NULL;
#ifdef _WIN32
#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800
#endif
    // EN: Bare system library names (e.g. "OpenCL.dll", "nvcuda.dll") load strictly from
    // EN: System32 to prevent CWD / application-directory DLL hijacking (CWE-427).
    // RU: Голые имена системных библиотек (например "OpenCL.dll", "nvcuda.dll") загружаются
    // RU: строго из System32 для защиты от DLL hijacking через CWD/каталог бинарника (CWE-427).
    if (!strchr(name, '\\') && !strchr(name, '/') && !strchr(name, ':')) {
        return (dynlib_t)LoadLibraryExA(name, NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    }
    return (dynlib_t)LoadLibraryA(name);
#else
    return (dynlib_t)dlopen(name, RTLD_LAZY | RTLD_LOCAL);
#endif
}

void *dynlib_sym(dynlib_t lib, const char *symbol) {
    if (!lib || !symbol || !symbol[0]) return NULL;
#ifdef _WIN32
    return (void *)(uintptr_t)GetProcAddress((HMODULE)lib, symbol);
#else
    return dlsym(lib, symbol);
#endif
}

void dynlib_close(dynlib_t lib) {
    if (!lib) return;
#ifdef _WIN32
    FreeLibrary((HMODULE)lib);
#else
    dlclose(lib);
#endif
}

// ---------------------------------------------------------------- signals: Ctrl+C and console close

volatile sig_atomic_t g_stop; // EN: 1 = Ctrl+C-ish (graceful), 2 = console close / shutdown
                              // RU: 1 = подобие Ctrl+C (мягко), 2 = закрытие консоли / выключение
volatile sig_atomic_t g_ctrl_stop; // EN: 1 = stop requested via --control file
                                   // RU: 1 = запрос остановки через файл --control
volatile int g_finished;      // EN: stop files written (guarded by finish_lock)
                              // RU: stop-файлы записаны (под finish_lock)

// EN: The console-close handler calls this to save state from its own thread; main wires it to
// EN: save_all_and_report(). NULL until then: no handler is installed before main sets it, so the
// EN: hook is always in place whenever the handler can fire.
// RU: Обработчик закрытия консоли вызывает это, чтобы сохранить состояние из своего потока; main
// RU: подключает сюда save_all_and_report(). До этого NULL: обработчик не устанавливается раньше,
// RU: поэтому хук всегда на месте, когда обработчик может сработать.
static void (*emergency_save)(const char *why, int closing);

void set_emergency_save(void (*fn)(const char *why, int closing)) {
    emergency_save = fn;
}

static void on_posix_signal(int sig) {
    // EN: SIGINT/SIGTERM: the main loop saves state at the next batch boundary and exits.
    // EN: SIGHUP (terminal gone): treat like a close, the loop may not get another chance to print.
    // RU: SIGINT/SIGTERM: главный цикл сохраняет состояние на следующей границе пакета и выходит.
    // RU: SIGHUP (терминал пропал): считаем закрытием, у цикла может не быть шанса напечатать ещё раз.
#ifdef SIGHUP
    g_stop = sig == SIGHUP ? 2 : 1;
#else
    (void)sig;
    g_stop = 1;
#endif
}

#ifdef _WIN32
static BOOL WINAPI win_ctrl_handler(DWORD ev) {
    if (ev == CTRL_C_EVENT || ev == CTRL_BREAK_EVENT) { g_stop = 1; return TRUE; } // EN: graceful stop
                                                                                   // RU: мягкая остановка
    // EN: Close/logoff/shutdown: Windows kills the process soon after the handler returns. Give the
    // EN: main loop a moment to finish its batch and save; if it does not make it, save here (the
    // EN: save path uses only mutexes, plain buffers and raw I/O, which is safe in this thread).
    // RU: Закрытие/выход из системы/выключение: Windows убивает процесс вскоре после возврата из
    // RU: обработчика. Даём главному циклу время завершить пакет и сохранить; если не успевает,
    // RU: сохраняем здесь (путь сохранения использует только мьютексы, обычные буферы и сырой I/O,
    // RU: что безопасно в этом потоке).
    g_stop = 2;
    for (int i = 0; i < 40 && !g_finished; i++) Sleep(80);
    if (!g_finished && emergency_save)
        emergency_save(ev == CTRL_CLOSE_EVENT ? tr("console closed", "окно консоли закрыто")
                                              : tr("session ended by system", "сессия завершена системой"), 1);
    return FALSE;
}
#endif

void install_signal_handlers(void) {
#ifdef _WIN32
    SetConsoleCtrlHandler(win_ctrl_handler, TRUE);
    signal(SIGINT, on_posix_signal);
    signal(SIGTERM, on_posix_signal);
#else
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_posix_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
#endif
}
