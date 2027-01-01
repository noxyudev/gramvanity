// EN: platform.h - OS portability layer: diagnostics, time, CSPRNG, filesystem, threads, signals.
// EN: Every #ifdef _WIN32 fork of the program lives in platform.c; the rest of the code stays
// EN: platform-neutral.
// RU: platform.h - слой переносимости ОС: диагностика, время, CSPRNG, файловая система, потоки,
// RU: сигналы. Все ветки #ifdef _WIN32 живут в platform.c; остальной код не зависит от платформы.
#ifndef SV_PLATFORM_H
#define SV_PLATFORM_H

#ifdef _WIN32
#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0600
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#endif

#include <signal.h> // sig_atomic_t
#include <stddef.h> // size_t
#include <stdint.h> // uint8_t, uint64_t
#include <stdio.h>  // FILE

#include "lockdbg.h"

#ifdef _WIN32
#include <windows.h> // mutex_t = CRITICAL_SECTION
#ifdef GV_LOCK_DEBUG
typedef struct { CRITICAL_SECTION cs; int lock_id; } mutex_t;
#else
typedef CRITICAL_SECTION mutex_t;
#endif
#else
#include <pthread.h>
#ifdef GV_LOCK_DEBUG
typedef struct { pthread_mutex_t pm; int lock_id; } mutex_t;
#else
typedef pthread_mutex_t mutex_t;
#endif
#endif

void die(const char *fmt, ...) __attribute__((noreturn));
// EN: Fatal error with an explicit status.json reason ("gpu_error", "io_error", "usage_error"
// EN: or "internal_error"). Identical stderr output and exit code 1 to die(); passes the
// EN: reason and formatted message to the registered fatal hook (if any) before exit(1).
// RU: Фатальная ошибка с явной причиной для status.json ("gpu_error", "io_error", "usage_error"
// RU: или "internal_error"). Вывод в stderr и код 1 идентичны die(); передаёт причину и
// RU: отформатированное сообщение зарегистрированному фатальному хуку (если есть) до exit(1).
void die_reason(const char *reason, const char *fmt, ...) __attribute__((noreturn));
// EN: Registers the fatal-status hook called by die()/die_reason() after printing to stderr
// EN: and before exit(1). Registered only after a successful status_init(), keeping platform.c
// EN: free of status.h (docs/ui.md section 3). Pass NULL to clear.
// RU: Регистрирует фатальный хук статуса, вызываемый из die()/die_reason() после печати в
// RU: stderr и до exit(1). Регистрируется только после успешного status_init(), оставляя
// RU: platform.c независимым от status.h (docs/ui.md раздел 3). NULL снимает хук.
void set_fatal_hook(void (*fn)(const char *reason, const char *message));
double now_sec(void);
void sleep_ms(int ms);
void clock_str(char *buf, size_t n);
// EN: Human-readable duration for the wait estimate: "42 s", "52 min", "3.5 h", "2.1 days", "4.2 years".
// RU: Читаемая длительность для оценки ожидания: "42 s", "52 min", "3.5 h", "2.1 days", "4.2 years".
void fmt_wait(double sec, char *buf, size_t n);
// EN: UTC timestamp for file names: 20261012-153045
// RU: метка времени UTC для имён файлов: 20261012-153045
void ts_name(char *buf, size_t n);
// EN: UTC timestamp for file contents: 2026-10-12T15:30:45Z
// RU: метка времени UTC для содержимого файлов: 2026-10-12T15:30:45Z
void ts_iso(char *buf, size_t n);
// EN: Cryptographically secure randomness from the operating system.
// RU: Криптостойкая случайность от операционной системы.
void random_bytes(uint8_t *p, size_t n);
// EN: The OS process id, for temp file names that cannot collide between two concurrent runs.
// RU: Идентификатор процесса ОС - для имён временных файлов, которые не столкнутся у двух
// RU: параллельных запусков.
int process_id(void);
// EN: Opaque process-creation token of the current process, as a string: Windows - the
// EN: GetProcessTimes creation FILETIME (100 ns units since 1601); Linux -
// EN: "<boot_id>:<starttime>" from /proc/<pid>/stat (field 22, parsed after the last ')').
// EN: Diagnostics only (lock metadata, run.lock): it never proves liveness by itself.
// RU: Непрозрачный токен создания текущего процесса в виде строки: Windows - FILETIME
// RU: создания из GetProcessTimes (100 нс от 1601 года); Linux -
// RU: "<boot_id>:<starttime>" из /proc/<pid>/stat (поле 22, разбор после последней ')').
// RU: Только диагностика (метаданные lock-файла, run.lock): сама по себе живость не доказывает.
void proc_start_token(char *out, size_t n);
int cpu_count(void);
// EN: Path to the running executable (normalized to '/' separators) and its containing directory.
// RU: Путь к текущему исполняемому файлу (нормализованный к разделителю '/') и его каталог.
int exe_path(char *out, size_t n);
// EN: Directory that contains the executable (the tool lives in <root>/opencl/).
// RU: Каталог, содержащий исполняемый файл (инструмент лежит в <root>/opencl/).
void exe_dir(char *out, size_t n);
void make_dir(const char *dir);
int dir_exists(const char *dir);
// EN: Creates a directory and any missing parents (best effort; a failure is reported by the first write).
// RU: Создаёт каталог и все недостающие родительские (по возможности; о сбое сообщит первая запись).
void mkdir_p(const char *dir);
// EN: Creates a new file with owner-only permissions and writes text into it (raw I/O, no stdio
// EN: buffers, so it is safe to call from the Windows console-control handler).
// RU: Создаёт новый файл с правами только для владельца и пишет в него текст (сырой I/O без буферов
// RU: stdio, поэтому безопасно из обработчика консоли Windows).
int write_new_secret(const char *path, const uint8_t *data, size_t len);
// EN: Opens a file for writing secrets (e.g. --dump) with owner-only permissions from creation,
// EN: non-inheritable handle/O_CLOEXEC and O_NOFOLLOW on POSIX.
// RU: Открывает файл для записи секретов (например --dump) с правами только для владельца с
// RU: момента создания, без наследования дескриптора/O_CLOEXEC и с O_NOFOLLOW на POSIX.
FILE *fopen_new_secret(const char *path);
// EN: Returns 1 if path resolves to a safe local filesystem path (not UNC/network/non-ASCII on
// EN: Windows, ASCII on POSIX); 0 otherwise.
// RU: Возвращает 1, если path разрешается в безопасный локальный путь ФС (не UNC/сетевой/не-ASCII
// RU: на Windows, ASCII на POSIX); иначе 0.
int platform_path_is_local(const char *path);
// EN: Reads a regular file up to max_bytes without blocking on FIFOs/devices and with
// EN: non-inheritable handle / O_CLOEXEC. Returns 0 on success, -1 on open error, -2 if not a
// EN: regular file or larger than max_bytes, -3 on read/allocation error.
// RU: Читает обычный файл размером до max_bytes без блокировки на FIFO/устройствах и с
// RU: ненаследуемым дескриптором / O_CLOEXEC. Возвращает 0 при успехе, -1 при ошибке открытия,
// RU: -2 если файл не обычный или больше max_bytes, -3 при ошибке чтения/памяти.
int read_regular_file(const char *path, size_t max_bytes, uint8_t **out_data, size_t *out_len);
// EN: Atomic write via a per-process temporary file: writes <path>.tmp.<pid>, then replaces <path>.
// EN: durable=1 additionally flushes to disk (fflush level: _commit/fsync) before the replace, for
// EN: checkpoints, hit and stop reports; durable=0 skips the flush for the frequent best-effort
// EN: writes (status.json, and run.lock later). On Windows the replace retries five times with
// EN: 10/20/40/80/160 ms delays when the target is held by an antivirus, an indexer or an open
// EN: viewer (ERROR_ACCESS_DENIED / ERROR_SHARING_VIOLATION); POSIX rename needs no retry. When all
// EN: attempts fail, the temporary file is removed and the previous <path> stays intact.
// RU: Атомарная запись через временный файл конкретного процесса: пишет <path>.tmp.<pid>, затем
// RU: заменяет <path>. durable=1 дополнительно сбрасывает на диск (_commit/fsync) перед заменой -
// RU: для checkpoint, hit- и stop-отчётов; durable=0 без сброса, для частых best-effort записей
// RU: (status.json, позже run.lock). На Windows замена при занятом цели-файле (антивирус,
// RU: индексатор, открытый просмотрщик; ERROR_ACCESS_DENIED / ERROR_SHARING_VIOLATION) повторяется
// RU: пять раз с паузами 10/20/40/80/160 мс; POSIX rename в повторах не нуждается. После всех
// RU: попыток временный файл удаляется, прежний <path> остаётся нетронутым.
int write_file_replace(const char *path, const uint8_t *data, size_t len, int durable);
// EN: Atomic durable write (durable=1 above). Used for checkpoints, so a crash or Ctrl+C in the
// EN: middle of a save can never leave a half-written state file.
// RU: Атомарная надёжная запись (durable=1 выше). Используется для checkpoint, чтобы сбой или
// RU: Ctrl+C посреди сохранения не оставили недописанный файл состояния.
int write_file_atomic(const char *path, const uint8_t *data, size_t len);
// EN: dir/name, made unique with a -2, -3 ... suffix if the file already exists.
// EN: Returns 0 on success, -1 on truncation or exhaustion (never calls die()).
// RU: dir/name, уникализируется суффиксом -2, -3 ... если файл уже существует.
// RU: Возвращает 0 при успехе, -1 при усечении или исчерпании попыток (никогда не вызывает die()).
int unique_path(char *out, size_t n, const char *dir, const char *name);
int parse_u64(const char *s, uint64_t *out);
int add_ovf_u64(uint64_t a, uint64_t b, uint64_t *r);

void mutex_init(mutex_t *m);
void mutex_destroy(mutex_t *m);
#ifdef GV_LOCK_DEBUG
void mutex_tag(mutex_t *m, int lock_id);
#else
#define mutex_tag(m, id) ((void)0)
#endif
void mutex_lock(mutex_t *m);
void mutex_unlock(mutex_t *m);

// EN: Portable condition variable and joinable thread helpers (keep #ifdef _WIN32 inside platform.c).
// RU: Переносимые условная переменная и joinable-поток (#ifdef _WIN32 только в platform.c).
#ifdef _WIN32
typedef CONDITION_VARIABLE cond_t;
typedef struct { HANDLE h; } thread_t;
#else
typedef struct { pthread_cond_t cv; int monotonic; } cond_t;
typedef struct { pthread_t h; int active; } thread_t;
#endif
void cond_init(cond_t *c);
void cond_destroy(cond_t *c);
void cond_wait(cond_t *c, mutex_t *m);
void cond_wait_ms(cond_t *c, mutex_t *m, int ms);
void cond_signal(cond_t *c);
void cond_broadcast(cond_t *c);
// EN: Portable OS process priority levels (never exposes REALTIME).
// RU: Переносимые уровни приоритета процесса ОС (REALTIME никогда не используется).
enum {
    PRIO_BELOW  = 0,
    PRIO_NORMAL = 1,
    PRIO_ABOVE  = 2,
    PRIO_HIGH   = 3
};

int platform_parse_priority(const char *s);
const char *platform_priority_name(int level);
// EN: Sets the OS process scheduling priority. Returns 0 on success, -2 on permission denied
// EN: (e.g. unprivileged negative nice on POSIX), or -1 on other error.
// RU: Устанавливает приоритет процесса ОС. Возвращает 0 при успехе, -2 при нехватке прав
// RU: (например, отрицательный nice без root на POSIX) или -1 при другой ошибке.
int platform_set_process_priority(int level);
// EN: Re-applies the low-priority CPU-worker thread guard whenever the process priority changes
// EN: live over --control. Uses a single relaxed atomic load when unchanged.
// RU: Повторно применяет защиту пониженного приоритета потоков CPU-воркера при живой смене
// RU: приоритета процесса через --control. Без изменений выполняется одно relaxed atomic чтение.
void platform_sync_low_thread_priority(int *last_proc_prio);

int thread_start(thread_t *t, void (*fn)(void *), void *arg, int low_priority);
void thread_join(thread_t *t);

// EN: Runs fn(ctx, tid, nt) on nt threads and waits for all of them.
// RU: Запускает fn(ctx, tid, nt) в nt потоках и ждёт их все.
void parallel(int nt, void (*fn)(void *, int, int), void *ctx);

// EN: Spawns an executable directly (no shell, no MSYS2 bash, no fork() on POSIX): optionally
// EN: feeds stdin_data (must fit within the OS pipe buffer, <= 4096 bytes), reads stdout into
// EN: out_buf (up to out_cap - 1 bytes, NUL-terminated; excess stdout is drained), redirects
// EN: stderr to NUL / /dev/null, and waits for exit (timeout_ms <= 0 waits indefinitely; > 0
// EN: terminates the child on timeout). Only the three stdio handles/fds reach the child
// EN: (PROC_THREAD_ATTRIBUTE_HANDLE_LIST on Windows, posix_spawn + FD_CLOEXEC on POSIX), so
// EN: OS GPU locks are never inherited. Returns 0 on normal completion (*exit_code set if
// EN: non-NULL), -1 on spawn/I/O error, -2 on timeout.
// RU: Запускает исполняемый файл напрямую (без shell, без bash MSYS2, без fork() на POSIX):
// RU: при наличии stdin_data подаёт его в stdin (должно помещаться в буфер канала ОС, <= 4096 байт),
// RU: читает stdout в out_buf (до out_cap - 1 байт с NUL; избыток дочитывается), направляет
// RU: stderr в NUL / /dev/null и ждёт завершения (timeout_ms <= 0 — без ограничения; > 0
// RU: завершает дочерний процесс по таймауту). Дочерний процесс получает только три stdio-хэндла/fd
// RU: (PROC_THREAD_ATTRIBUTE_HANDLE_LIST на Windows, posix_spawn + FD_CLOEXEC на POSIX), поэтому
// RU: OS-блокировки GPU никогда не наследуются. Возвращает 0 при обычном завершении (*exit_code
// RU: заполняется, если не NULL), -1 при ошибке запуска/ввода-вывода, -2 при таймауте.
int run_child_io(const char *prog_path, const char *const *argv,
                 const void *stdin_data, size_t stdin_len,
                 char *out_buf, size_t out_cap, size_t *out_len,
                 int timeout_ms, int *exit_code);

// EN: Dynamic library loading (LoadLibraryA/GetProcAddress on Windows; dlopen/dlsym on POSIX).
// RU: Динамическая загрузка библиотек (LoadLibraryA/GetProcAddress на Windows; dlopen/dlsym на POSIX).
typedef void *dynlib_t;
dynlib_t dynlib_open(const char *name);
void *dynlib_sym(dynlib_t lib, const char *symbol);
void dynlib_close(dynlib_t lib);

// EN: Stop flags. g_stop: 1 = Ctrl+C-ish (graceful), 2 = console close / shutdown.
// RU: Флаги остановки. g_stop: 1 = подобие Ctrl+C (мягко), 2 = закрытие консоли / выключение.
extern volatile sig_atomic_t g_stop;
// EN: Stop requested through the --control file (set by main/monitor, polled by long CPU batches).
// RU: Запрос остановки через файл --control (ставится main/монитором, проверяется длинными CPU-пакетами).
extern volatile sig_atomic_t g_ctrl_stop;
// EN: stop files written (guarded by finish_lock); volatile: the Windows console-close handler
// EN: polls it from its own thread while the main thread writes it.
// RU: stop-файлы записаны (под finish_lock); volatile: обработчик закрытия консоли Windows
// RU: опрашивает её из своего потока, пока главный поток пишет.
extern volatile int g_finished;
void install_signal_handlers(void);
// EN: The Windows console-close handler must save state from its own thread; main wires this hook to
// EN: save_all_and_report() once the paths are known, keeping platform.c free of higher layers.
// RU: Обработчик закрытия консоли Windows должен сохранять состояние из своего потока; main
// RU: подключает сюда save_all_and_report(), когда пути известны, и platform.c не знает о верхних слоях.
void set_emergency_save(void (*fn)(const char *why, int closing));

#endif
