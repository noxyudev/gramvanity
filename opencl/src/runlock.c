// EN: runlock.c - the diagnostic <job>/run.lock snapshot writer (see runlock.h). The contract is
// EN: docs/ui.md section 2 (PR 1 item 6 / Stage 6): a small JSON snapshot of the real search,
// EN: written atomically after the GPU lock is held and the job folder exists, for every real
// EN: search regardless of --run-lock; v:1, pid and device as numbers, proc_start and the other
// EN: 64-bit values as decimal strings, "control":null (the control mechanism is wired in a
// EN: later stage). It NEVER contains a phrase, a key or any other private data - the field set
// EN: below is closed. The writer is write_file_replace with durable=0 and the per-process
// EN: temporary name run.lock.tmp.<pid>; a failed write warns once and never changes the module
// EN: state, so a previously written snapshot stays the cleanup target.
// EN: Leaf module: it depends only on platform.h (process_id, proc_start_token,
// EN: write_file_replace), status.h (status_run - only for the run id), json.h (JsonBuf),
// EN: options.h (opt) and sv.h (MODE_NAME). No mutexes: runlock_init writes from the main
// EN: thread before the search, runlock_remove runs inside the bodies serialized by
// EN: finish_lock + g_finished (including the Windows console-close callback context,
// EN: platform.c:541-546) - see runlock.h for the full threading note.
// RU: runlock.c - писатель диагностического snapshot <job>/run.lock (см. runlock.h). Контракт -
// RU: docs/ui.md раздел 2 (пункт 6 PR 1 / Stage 6): небольшой JSON-snapshot реального поиска,
// RU: атомарно записываемый после захвата GPU-блокировки и создания папки задания, для каждого
// RU: реального поиска независимо от --run-lock; v:1, pid и device - числа, proc_start и прочие
// RU: 64-битные значения - десятичные строки, "control":null (механизм control врезается
// RU: отдельным этапом). Он НИКОГДА не содержит фразу, ключ или иные приватные данные -
// RU: набор полей ниже закрыт. Писатель - write_file_replace с durable=0 и временным именем
// RU: run.lock.tmp.<pid> на процесс; неудачная запись предупреждает один раз и никогда не
// RU: меняет состояние модуля, поэтому ранее записанный snapshot остаётся целью cleanup.
// RU: Листовой модуль: зависит только от platform.h (process_id, proc_start_token,
// RU: write_file_replace), status.h (status_run - только для run-id), json.h (JsonBuf),
// RU: options.h (opt) и sv.h (MODE_NAME). Без мьютексов: runlock_init пишет из главного потока
// RU: до поиска, runlock_remove выполняется внутри тел, сериализованных finish_lock +
// RU: g_finished (включая callback-контекст закрытия консоли Windows, platform.c:541-546) -
// RU: полная запись о потоках в runlock.h.
#include "sv.h"
#include "platform.h"
#include "i18n.h"
#include "options.h"
#include "addresses.h"
#include "gpulock.h" // EN: gpulock_path_ascii (docs/ui.md section 7.1) | RU: gpulock_path_ascii (docs/ui.md раздел 7.1)
#include "status.h" // EN: status_run() - ONLY for the run id | RU: status_run() - ТОЛЬКО для run-id
#include "json.h"
#include "runlock.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <io.h> // EN: _unlink (platform.c precedent) | RU: _unlink (прецедент platform.c)
#else
#include <unistd.h> // EN: unlink | RU: unlink
#endif

// EN: Module state: the cleanup path of the last successfully written snapshot plus the flag.
// EN: No internal mutexes (see runlock.h): init writes before the search from the main thread,
// EN: remove runs inside save_all_and_report() under finish_lock before g_finished = 1.
// RU: Состояние модуля: cleanup-путь последнего успешно записанного snapshot плюс флаг.
// RU: Без внутренних мьютексов (см. runlock.h): init пишет до поиска из главного потока,
// RU: remove выполняется внутри save_all_and_report() под finish_lock до g_finished = 1.
static char rl_path[4096];
static int rl_written;
static char rl_backend[32];
static char rl_runtime[128];
static RunLockDevice rl_devs[RUNLOCK_DEVICES_MAX];
static int rl_n_devs;

void runlock_set_backend(const char *backend_name, const char *runtime_ver) {
    snprintf(rl_backend, sizeof rl_backend, "%s", backend_name ? backend_name : "");
    snprintf(rl_runtime, sizeof rl_runtime, "%s", runtime_ver ? runtime_ver : "");
}

void runlock_set_devices(const RunLockDevice *devs, int n) {
    if (!devs || n <= 0) { rl_n_devs = 0; return; }
    if (n > RUNLOCK_DEVICES_MAX) n = RUNLOCK_DEVICES_MAX;
    memcpy(rl_devs, devs, (size_t)n * sizeof(RunLockDevice));
    rl_n_devs = n;
}

#ifdef _WIN32
#define RL_UNLINK(p) _unlink(p)
#else
#define RL_UNLINK(p) unlink(p)
#endif

// EN: Unix epoch seconds as a double. Wall clock on purpose, the same precedent as the status
// EN: module (status.c epoch_sec): the monotonic clock is for internal measurements only.
// RU: Секунды Unix epoch как double. Специально настенные часы, тот же прецедент, что и в
// RU: модуле статуса (status.c epoch_sec): монотонные часы - только для внутренних измерений.
static double rl_epoch_sec(void) {
#ifdef _WIN32
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    unsigned long long t = ((unsigned long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    if (t < 116444736000000000ULL) return 0.0;
    return (double)(t - 116444736000000000ULL) / 1e7; // EN: 100 ns since 1601 -> epoch | RU: 100 нс от 1601 -> epoch
#else
    struct timespec ts = {0};
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) return 0.0;
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
#endif
}

int runlock_init(const char *job_dir, const char *gpu_name, const char *device_key) {
    // EN: NULL/empty arguments: refuse with one warning, the state is unchanged (a previously
    // EN: written snapshot remains the cleanup target).
    // RU: NULL/пустые аргументы: отказ с одним предупреждением, состояние не меняется
    // RU: (ранее записанный snapshot остаётся целью cleanup).
    if (!job_dir || !job_dir[0] || !gpu_name || !gpu_name[0] || !device_key || !device_key[0]) {
        fprintf(stderr, "%s\n",
                tr("run.lock: init is missing an argument - the snapshot is not written",
                   "run.lock: init не получил аргумент - snapshot не записан"));
        fflush(stderr);
        return 0;
    }
    if (!gpulock_path_ascii(job_dir)) {
        fprintf(stderr,
                tr("run.lock: non-ASCII job path - the snapshot is not written: %s\n",
                   "run.lock: не-ASCII путь задания - snapshot не записан: %s\n"),
                job_dir);
        fflush(stderr);
        return 0;
    }
    char path[4096];
    int nw = snprintf(path, sizeof path, "%s%c%s", job_dir, PATH_SEP, "run.lock");
    if (nw < 0 || (size_t)nw >= sizeof path) {
        fprintf(stderr,
                tr("run.lock: path too long - the snapshot is not written: %s\n",
                   "run.lock: слишком длинный путь - snapshot не записан: %s\n"),
                job_dir);
        fflush(stderr);
        return 0;
    }

    // EN: The JSON document. Field set is closed (never a phrase/key/"words"); pid and device
    // EN: are numbers, proc_start and the other 64-bit values are decimal strings,
    // EN: "control":null until the control mechanism is wired (a later stage).
    // RU: JSON-документ. Набор полей закрыт (никогда фраза/ключ/"words"); pid и device - числа,
    // RU: proc_start и прочие 64-битные значения - десятичные строки, "control":null до врезки
    // RU: механизма control (отдельный этап).
    char proc_token[128];
    proc_start_token(proc_token, sizeof proc_token);
    JsonBuf jb;
    jb_init(&jb);
    jb_printf(&jb, "{\"v\":1,\"pid\":%d,\"proc_start\":", process_id());
    jb_string(&jb, proc_token);
    jb_printf(&jb, ",\"run\":");
    jb_string(&jb, status_run()); // EN: lazy run id, generated on the first call (status.c) |
                                  // RU: ленивый run-id, генерируется при первом вызове (status.c)
    jb_printf(&jb, ",\"started\":%.3f", rl_epoch_sec());
    jb_printf(&jb, ",\"mode\":");
    jb_string(&jb, MODE_NAME[opt.mode]);
    jb_printf(&jb, ",\"form\":\"%s\",\"net\":\"%s\",\"device\":%d,\"device_key\":",
              form_id(), opt.testnet ? "testnet" : "mainnet", opt.device);
    jb_string(&jb, device_key);
    jb_printf(&jb, ",\"gpu\":");
    jb_string(&jb, gpu_name);
    if (rl_backend[0]) {
        jb_printf(&jb, ",\"backend\":");
        jb_string(&jb, rl_backend);
    }
    if (rl_runtime[0]) {
        jb_printf(&jb, ",\"runtime\":");
        jb_string(&jb, rl_runtime);
    }
    if (rl_n_devs > 0) {
        jb_printf(&jb, ",\"devices\":[");
        for (int i = 0; i < rl_n_devs; i++) {
            const RunLockDevice *d = &rl_devs[i];
            jb_printf(&jb, "%s{\"index\":%d,\"device_key\":", i ? "," : "", d->index);
            jb_string(&jb, d->device_key);
            jb_printf(&jb, ",\"type\":");
            jb_string(&jb, d->type);
            jb_printf(&jb, ",\"backend\":");
            jb_string(&jb, d->backend);
            jb_printf(&jb, ",\"name\":");
            jb_string(&jb, d->name);
            jb_printf(&jb, ",\"runtime\":");
            jb_string(&jb, d->runtime);
            jb_printf(&jb, "}");
        }
        jb_printf(&jb, "]");
    }
    jb_printf(&jb, ",\"job_dir\":");
    jb_string(&jb, job_dir);
    jb_printf(&jb, ",\"control\":");
    if (opt.set_control && opt.control_path[0]) jb_string(&jb, opt.control_path);
    else jb_printf(&jb, "null");
    jb_printf(&jb, "}");
    if (!jb_ok(&jb)) {
        fprintf(stderr, "%s\n",
                tr("run.lock: cannot build the snapshot (out of memory) - it is not written",
                   "run.lock: не удалось собрать snapshot (нехватка памяти) - он не записан"));
        fflush(stderr);
        jb_free(&jb);
        return 0;
    }

    // EN: durable=0 per the contract (docs/ui.md section 2): the snapshot is diagnostic, no
    // EN: fsync. The temporary name run.lock.tmp.<pid> is built inside write_file_replace.
    // RU: durable=0 по контракту (docs/ui.md раздел 2): snapshot диагностический, без fsync.
    // RU: Временное имя run.lock.tmp.<pid> строится внутри write_file_replace.
    const char *text = jb_text(&jb);
    int rc = write_file_replace(path, (const uint8_t *)text, strlen(text), 0);
    jb_free(&jb);
    if (rc != 0) {
        // EN: one warning, the state is unchanged: the previously written snapshot (if any)
        // EN: stays on disk and remains the cleanup target.
        // RU: одно предупреждение, состояние не меняется: ранее записанный snapshot (если был)
        // RU: остаётся на диске и остаётся целью cleanup.
        fprintf(stderr,
                tr("run.lock: write FAILED: %s (the snapshot is diagnostic; the search continues)\n",
                   "run.lock: запись НЕ УДАЛАСЬ: %s (snapshot диагностический; поиск продолжается)\n"),
                path);
        fflush(stderr);
        return 0;
    }
    // EN: success: the new path becomes the cleanup target (a repeated call with another
    // EN: job_dir does NOT delete the old file - the caller's responsibility, runlock.h).
    // RU: успех: новый путь становится целью cleanup (повторный вызов с другим job_dir НЕ
    // RU: удаляет старый файл - ответственность вызывающего, runlock.h).
    snprintf(rl_path, sizeof rl_path, "%s", path);
    rl_written = 1;
    return 1;
}

void runlock_remove(int silent) {
    if (!rl_written) return; // EN: silent no-op (bench/dump, pre-init) | RU: тихий no-op (bench/dump, до init)
    if (RL_UNLINK(rl_path) == 0) {
        rl_path[0] = 0;
        rl_written = 0;
        return;
    }
    if (errno == ENOENT) { // EN: already absent (ERROR_FILE_NOT_FOUND) counts as removed |
                           // RU: уже отсутствует (ERROR_FILE_NOT_FOUND) считается удалённым
        rl_path[0] = 0;
        rl_written = 0;
        return;
    }
    // EN: the removal failed: one warning (unless silent), written STAYS 1 - the file is on disk
    // EN: and remains the target of a retry; this is never presented as a successful removal.
    // RU: удаление не удалось: одно предупреждение (если не silent), written СОХРАНЯЕТСЯ - файл
    // RU: на диске и остаётся целью повторного удаления; это ни в каком виде не выдаётся за успех.
    if (!silent) {
        fprintf(stderr,
                tr("run.lock: remove FAILED: %s (the stale snapshot stays on disk as a trace)\n",
                   "run.lock: удаление НЕ УДАЛОСЬ: %s (устаревший snapshot остаётся на диске как след)\n"),
                rl_path);
        fflush(stderr);
    }
}

int runlock_written(void) {
    return rl_written;
}
