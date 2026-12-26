// EN: runlock.h - the diagnostic <job>/run.lock snapshot (docs/ui.md section 2, PR 1 item 6 /
// EN: Stage 6). For every real search C writes a small JSON snapshot after the GPU lock is held
// EN: and the job folder exists, regardless of --run-lock: v, pid, proc_start, run, started,
// EN: mode, form, net, device, device_key, gpu, job_dir and "control":null (the control
// EN: mechanism itself is wired in a later stage). The snapshot NEVER contains a phrase, a key
// EN: or any other private data; it is diagnostic only - a stale snapshot is harmless and is
// EN: never proof that the PID is alive or that the GPU is free (the OS lock in data/locks/ is
// EN: the only exclusion mechanism). The writer is write_file_replace(..., durable=0) with the
// EN: per-process temporary name run.lock.tmp.<pid>; a failed write prints one warning and does
// EN: not stop the search. On a clean exit (completed or stopped) the snapshot is removed; a
// EN: failed exit (die()) or a hard kill leaves the file as a trace.
// RU: runlock.h - диагностический snapshot <job>/run.lock (docs/ui.md раздел 2, пункт 6 PR 1 /
// RU: Stage 6). Для каждого реального поиска C пишет небольшой JSON-snapshot после захвата
// RU: GPU-блокировки и создания папки задания, независимо от --run-lock: v, pid, proc_start,
// RU: run, started, mode, form, net, device, device_key, gpu, job_dir и "control":null (сам
// RU: механизм control врезается отдельным этапом). Snapshot НИКОГДА не содержит фразу, ключ
// RU: или иные приватные данные; он только диагностический - устаревший snapshot безвреден и
// RU: не доказывает ни живость PID, ни свободность GPU (единственный механизм исключения -
// RU: блокировка ОС в data/locks/). Писатель - write_file_replace(..., durable=0) с временным
// RU: именем run.lock.tmp.<pid> на процесс; неудачная запись печатает одно предупреждение и
// RU: не останавливает поиск. При чистом выходе (completed или stopped) snapshot удаляется;
// RU: аварийный выход (die()) или жёсткое убийство оставляют файл как след.
#ifndef SV_RUNLOCK_H
#define SV_RUNLOCK_H

// EN: Writes the snapshot to <job_dir>/run.lock. Returns 1 on success, 0 on any refusal
// EN: (the module state is unchanged in every 0 case):
// EN:   NULL/empty job_dir, gpu_name or device_key -> one warning, no write;
// EN:   non-ASCII job_dir on Windows (docs/ui.md section 7.1) -> one warning, no write;
// EN:   a job_dir that does not fit the 4096-byte path buffer -> one warning, no write;
// EN:   a failed write_file_replace -> one warning, no write (a previously written snapshot
// EN:   stays on disk and remains the cleanup target).
// EN: Production calls this exactly ONCE per real search, from the main thread, after the GPU
// EN: lock and the job folder exist and before the signal handlers are installed (the snapshot
// EN: precedes install_signal_handlers). A second call is a selftest/defensive scenario only:
// EN: with the same job_dir it atomically replaces the snapshot with fresh field values and
// EN: keeps written=1; with a different job_dir the NEW path becomes the cleanup target and the
// EN: OLD file is NOT deleted automatically - removing it is the caller's responsibility.
// EN: The run identifier comes from status_run() (its only sanctioned use here): the same run
// EN: id must appear in run.lock and status.json.
// RU: Пишет snapshot в <job_dir>/run.lock. Возвращает 1 при успехе, 0 при любом отказе
// RU: (состояние модуля во всех случаях 0 не меняется):
// RU:   NULL/пустой job_dir, gpu_name или device_key -> одно предупреждение, без записи;
// RU:   не-ASCII job_dir на Windows (docs/ui.md раздел 7.1) -> одно предупреждение, без записи;
// RU:   job_dir, не помещающийся в 4096-байтный буфер пути -> одно предупреждение, без записи;
// RU:   неудачная запись write_file_replace -> одно предупреждение, без записи (ранее
// RU:   записанный snapshot остаётся на диске и остаётся целью cleanup).
// RU: Производство вызывает это РОВНО ОДИН РАЗ на реальный поиск, из главного потока, после
// RU: захвата GPU-блокировки и создания папки задания и до установки обработчиков сигналов
// RU: (snapshot предшествует install_signal_handlers). Повторный вызов - только selftest/
// RU: defensive-сценарий: с тем же job_dir он атомарно заменяет snapshot свежими значениями
// RU: полей и сохраняет written=1; с другим job_dir НОВЫЙ путь становится целью cleanup, а
// RU: СТАРЫЙ файл НЕ удаляется автоматически - удалить его - ответственность вызывающего.
// RU: Идентификатор запуска берётся из status_run() (единственное санкционированное
// RU: использование здесь): один и тот же run-id должен быть в run.lock и status.json.
// EN: Records the active backend name and runtime string for the additive "backend"/"runtime"
// EN: fields in <job>/run.lock v1. Call before runlock_init().
// RU: Запоминает имя бэкенда и строку рантайма для аддитивных полей "backend"/"runtime" в
// RU: <job>/run.lock v1. Вызывать до runlock_init().
void runlock_set_backend(const char *backend_name, const char *runtime_ver);

enum { RUNLOCK_DEVICES_MAX = 32 };

typedef struct {
    int  index;
    char device_key[512];
    char type[16];
    char backend[16];
    char name[256];
    char runtime[128];
} RunLockDevice;

// EN: Registers active devices for the additive "devices" array in <job>/run.lock v1.
// RU: Регистрирует активные устройства для аддитивного массива "devices" в <job>/run.lock v1.
void runlock_set_devices(const RunLockDevice *devs, int n);

int runlock_init(const char *job_dir, const char *gpu_name, const char *device_key);

// EN: Removes the snapshot written by the last successful runlock_init. A no-op while written
// EN: is 0 (silent: bench/dump and pre-init calls never touch the filesystem). Success, or the
// EN: file already being absent, sets written to 0 and clears the cleanup path. A failed
// EN: removal prints ONE warning (unless silent != 0), keeps written=1 (the file stays on disk
// EN: and remains the target of a retry - retrying is allowed and documented) and is never
// EN: presented as a successful removal.
// EN: Threading: runlock_remove() runs inside save_all_and_report() under finish_lock before
// EN: g_finished is set to 1, including when called from the Windows console-close callback
// EN: thread (platform.c). Because finish_lock + g_finished serialize that body, removal runs
// EN: at most once, finishes before win_ctrl_handler observes g_finished == 1, and never races
// EN: with runlock_init (which runs before install_signal_handlers). Pass silent = in_handler so
// EN: the console-close handler avoids stdio. No internal mutexes by design.
// RU: Удаляет snapshot, записанный последним успешным runlock_init. Пока written равен 0 -
// RU: тихий no-op (bench/dump и вызовы до init никогда не касаются файловой системы). Успех
// RU: или уже отсутствующий файл сбрасывают written в 0 и очищают cleanup-путь. Неудачное
// RU: удаление печатает ОДНО предупреждение (если silent == 0), сохраняет written=1 (файл
// RU: остаётся на диске и остаётся целью повторного удаления - повтор разрешён и
// RU: документирован) и ни в каком виде не выдаётся за успешное удаление.
// RU: Потоки: runlock_remove() выполняется внутри save_all_and_report() под finish_lock до
// RU: установки g_finished = 1, в том числе при вызове из callback-потока закрытия консоли
// RU: Windows (platform.c). Так как finish_lock + g_finished сериализуют это тело, удаление
// RU: выполняется максимум один раз, завершается до того как win_ctrl_handler увидит
// RU: g_finished == 1, и никогда не гонится с runlock_init (который выполняется до
// RU: install_signal_handlers). Передавайте silent = in_handler, чтобы обработчик консоли не
// RU: использовал stdio. Внутренних мьютексов нет по дизайну.
void runlock_remove(int silent);

// EN: 1 while a written snapshot is the cleanup target, 0 otherwise.
// RU: 1, пока записанный snapshot является целью cleanup, иначе 0.
int runlock_written(void);

#endif
