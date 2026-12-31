// EN: status.h - the Control Center status contract, version 1 (docs/ui.md section 3): the search
// EN: process writes a machine-readable status.json for the UI sidecar; C writes, Go reads. The file
// EN: never contains a phrase, the search key or any private key. The module owns the state machine,
// EN: the rate/chance math, the recent-hits ring and the atomic write; it is not wired into main.c
// EN: yet - the CLI flags, the startup call order and the die() hook land in later PR 1 stages
// EN: (plan items 6-8). Writes go through write_file_replace(..., durable=0): atomic replace, no
// EN: fsync, a per-process temporary name, Windows sharing-violation retries.
// RU: status.h - контракт статуса Control Center, версия 1 (docs/ui.md раздел 3): процесс поиска
// RU: пишет машиночитаемый status.json для сайдкара UI; пишет C, читает Go. В файле никогда нет
// RU: фразы, ключа поиска или приватного ключа. Модуль владеет машиной состояний, математикой
// RU: rate/chance, кольцом последних хитов и атомарной записью; в main.c он ещё не подключён -
// RU: CLI-флаги, порядок вызовов при старте и хук die() появляются в следующих этапах PR 1
// RU: (пункты 6-8 плана). Запись идёт через write_file_replace(..., durable=0): атомарная замена,
// RU: без fsync, временное имя конкретного процесса, повторы при sharing violation на Windows.
#ifndef SV_STATUS_H
#define SV_STATUS_H

#include <stdint.h>

// EN: The six documented states (docs/ui.md section 3). Terminal states (stopped, completed,
// EN: failed) are written only by status_finalize(); status_set_state() drives the live ones.
// RU: Шесть состояний из контракта (docs/ui.md раздел 3). Терминальные (stopped, completed,
// RU: failed) пишет только status_finalize(); живые ведёт status_set_state().
typedef enum {
    ST_STARTING = 0, // EN: context build, startup self-test; status starts after the job folder
                     // RU: сборка контекста, стартовый self-test; статус начинается после папки задания
    ST_SEARCHING,    // EN: the search loop runs | RU: идёт поиск
    ST_STOPPING,     // EN: stop received, saving | RU: получена остановка, сохраняем
    ST_STOPPED,      // EN: terminal | RU: терминальное
    ST_COMPLETED,    // EN: terminal | RU: терминальное
    ST_FAILED        // EN: terminal | RU: терминальное
} StatusState;

// EN: recent_hits ring capacity (at most 8 entries, docs/ui.md section 3), the per-hit file list
// EN: (at most 8 STORED paths, `file` first) and the per-hit target list cap. The path length
// EN: follows the hit_files[64][300] convention of the stop report, but a path that does not fit
// EN: STATUS_HIT_PATH_MAX together with its NUL is skipped, never truncated; files_truncated is
// EN: the limit on the number of written files, independent of how many paths are stored.
// RU: вместимость кольца recent_hits (не больше 8 записей, docs/ui.md раздел 3), список файлов хита
// RU: (не больше 8 ХРАНИМЫХ путей, `file` первым) и предел числа целей на хит. Длина пути повторяет
// RU: соглашение hit_files[64][300] stop-отчёта, но путь, не помещающийся в STATUS_HIT_PATH_MAX
// RU: вместе с NUL, пропускается, а не усекается; files_truncated - предел числа записанных файлов,
// RU: независимый от того, сколько путей сохранено.
enum {
    STATUS_RECENT_HITS     = 8,
    STATUS_HIT_FILES_MAX   = 8,
    STATUS_HIT_PATH_MAX    = 300,
    STATUS_HIT_TARGETS_MAX = 64,
    STATUS_HIT_LABELS_BUF  = 1024,
    STATUS_DEVICES_MAX     = 32
};

// EN: Static + dynamic descriptor for one active compute device in status.json devices[].
// EN: Never contains phrases or keys.
// RU: Описание одного активного вычислительного устройства для devices[] в status.json.
// RU: Никогда не содержит фраз или ключей.
typedef struct {
    int      index;
    char     device_key[512];
    char     type[16];     // "dgpu" | "igpu" | "cpu"
    char     backend[16];  // "cuda" | "opencl" | "cpu"
    char     name[256];
    char     runtime[128];
    int      power;
    uint64_t phrases;
    uint32_t batch_n;
    char     state[16];    // "starting" | "searching" | "stopping" | "stopped" | "failed"
} StatusDevice;

// EN: One pointer-free, phrase-free hit summary for the recent_hits ring (docs/ui.md section 3).
// EN: It is a plain value structure on purpose: the future publication from handle_hit copies it
// EN: into the ring with one memcpy inside the existing stat_lock section (docs/architecture.md
// EN: "Rules for new code", rule 5). targets[] holds indices into the targets[] table, which is
// EN: final after startup, so the serializer can resolve the labels later. ts is ISO 8601 UTC
// EN: (ts_iso()); the caller fills it before taking stat_lock, because publish does no formatting.
// EN: A hit that matched more than STATUS_HIT_TARGETS_MAX targets keeps the first ones.
// RU: Одна сводка хита для кольца recent_hits без указателей и без фразы (docs/ui.md раздел 3).
// RU: Это простая структура-значение специально: будущая публикация из handle_hit копирует её в
// RU: кольцо одним memcpy внутри существующей секции stat_lock (docs/architecture.md "Rules for
// RU: new code", правило 5). targets[] хранит индексы в таблицу targets[], которая после старта
// RU: неизменна, поэтому сериализатор разрешит метки позже. ts - ISO 8601 UTC (ts_iso()); его
// RU: заполняет вызывающий до захвата stat_lock, потому что публикация ничего не форматирует.
// RU: Хит, совпавший более чем с STATUS_HIT_TARGETS_MAX целями, сохраняет первые из них.
typedef struct {
    uint64_t index;      // EN: candidate index | RU: индекс кандидата
    char uq[49];         // EN: non-bounceable address (friendly(), 48 chars + NUL)
                         // RU: небounceable-адрес (friendly(), 48 символов + NUL)
    char eq[49];         // EN: bounceable address | RU: bounceable-адрес
    int n_targets;       // EN: entries used in targets[] | RU: число занятых записей targets[]
    uint16_t targets[STATUS_HIT_TARGETS_MAX]; // EN: indices into targets[] | RU: индексы в targets[]
    int n_target_labels; // EN: resolved NUL-separated label count in target_labels[] | RU: число разрешённых меток
    int target_labels_len;
    char target_labels[STATUS_HIT_LABELS_BUF];
    int verified;        // EN: passed CPU re-derivation (+ verifier) | RU: прошёл повторный вывод (+ верификатор)
    int saved;           // EN: at least one hit file was written | RU: записан хотя бы один hit-файл
    int n_files;         // EN: entries used in files[] | RU: число занятых записей files[]
    int files_truncated; // EN: more hit files exist beyond the cap | RU: есть файлы сверх предела
    // EN: true when at least one successfully written file has a path representation (after the
    // EN: basename rule) that does not fit STATUS_HIT_PATH_MAX together with its NUL; such a long
    // EN: path is skipped, not truncated; independent of files_truncated
    // RU: true, если хотя бы один успешно записанный файл имеет представление пути (после
    // RU: basename-правила), не помещающееся в STATUS_HIT_PATH_MAX вместе с NUL; такой длинный путь
    // RU: пропускается, не обрезается; независимо от files_truncated
    int files_path_truncated;
    char files[STATUS_HIT_FILES_MAX][STATUS_HIT_PATH_MAX]; // EN: file first, basenames inside job_dir
                                                           // RU: file первым, внутри job_dir - базовые имена
    char ts[32];         // EN: ISO 8601 UTC, filled by the caller | RU: ISO 8601 UTC, заполняет вызывающий
} StatusHit;

// EN: Records the active compute device name and runtime version string for the status.json
// EN: "gpu" and "opencl" fields. Call before status_init() once the device is selected.
// RU: Запоминает имя активного вычислительного устройства и строку версии рантайма для полей
// RU: "gpu" и "opencl" в status.json. Вызывать до status_init() после выбора устройства.
void status_set_device_info(const char *name, const char *runtime_ver);
// EN: Records the active backend name ("cuda", "opencl", "cpu") for the additive "backend"
// EN: field in status.json v1.
// RU: Запоминает имя активного бэкенда ("cuda", "opencl", "cpu") для аддитивного поля
// RU: "backend" в status.json v1.
void status_set_backend(const char *backend_name);
// EN: Registers active compute devices for the additive "devices" array in status.json v1.
// RU: Регистрирует активные устройства для аддитивного массива "devices" в status.json v1.
void status_set_devices(const StatusDevice *devs, int n);
// EN: Updates per-device live counters/state under stat_lock (safe from worker threads).
// RU: Обновляет счётчики и состояние устройства под stat_lock (безопасно из потоков воркеров).
void status_update_device(int slot, uint64_t phrases, uint32_t batch_n, const char *state);
// EN: Updates live power in retained device descriptors under status_lock.
// RU: Обновляет живую мощность в описаниях устройств под status_lock.
void status_set_power(int power);
// EN: Records the active OS process priority level for status.json ("priority").
// RU: Запоминает активный уровень приоритета процесса ОС для status.json ("priority").
void status_set_priority(int prio);
// EN: Records the outcome of a live target hot-reload attempt ("reload_seq", "reload_error").
// RU: Запоминает результат попытки горячей перезагрузки целей ("reload_seq", "reload_error").
void status_set_reload_result(uint64_t seq, const char *err);

// EN: Initializes the status file and writes the initial `starting` record. Call once per process,
// EN: after the GPU lock, the job folder and the run.lock attempt (docs/ui.md section 1.3 step 9);
// EN: it initializes the module mutex, so never mutex_init it elsewhere. interval_ms is clamped to
// EN: the documented 100..3600000 range (the CLI flag validation is a later stage). Returns 1 when
// EN: the status is active, 0 when the initial write failed (one stderr warning; status disabled
// EN: for the run, the search continues, and the fatal-status hook must not be registered), and
// EN: -1 when the path itself is unusable (empty, longer than 4095 bytes or non-ASCII per
// EN: docs/ui.md section 7.1 - the caller must print nothing more and exit 1).
// RU: Инициализирует файл статуса и пишет начальную запись `starting`. Вызывать один раз за
// RU: процесс, после GPU-блокировки, папки задания и попытки записи run.lock (docs/ui.md
// RU: раздел 1.3, шаг 9); он инициализирует мьютекс модуля, поэтому не делайте mutex_init где-то
// RU: ещё. interval_ms ограничивается документированным диапазоном 100..3600000 (проверка CLI-флага
// RU: - отдельный этап). Возвращает 1, когда статус активен; 0, когда начальная запись не удалась
// RU: (одно предупреждение в stderr; статус отключён до конца запуска, поиск продолжается, а
// RU: фатальный хук статуса регистрировать нельзя); -1, когда сам путь непригоден (пустой, длиннее
// RU: 4095 байт или не-ASCII по docs/ui.md раздел 7.1 - вызывающий должен завершиться с кодом 1).
int status_init(const char *path, int interval_ms);

// EN: Records a live state change (state, reason, message) without writing the file; the next
// EN: status_tick()/status_force() publishes it. Legal transitions: starting->searching,
// EN: starting->stopping, searching->stopping, plus re-setting the current state (a reason/message
// EN: refresh); anything else is ignored, and terminal states are rejected here - they belong to
// EN: status_finalize(). reason must be NULL or one of the ten documented C reasons, otherwise it
// EN: is recorded as null. message is copied truncated to 255 bytes; it never may contain a phrase
// EN: or a key. The set_state + force stop pattern belongs to the main search loop thread (see
// EN: status_finalize for the console-handler exception).
// RU: Запоминает смену живого состояния (state, reason, message) без записи файла; следующая
// RU: status_tick()/status_force() опубликует её. Допустимые переходы: starting->searching,
// RU: starting->stopping, searching->stopping, плюс повторная установка текущего состояния
// RU: (обновление reason/message); всё остальное игнорируется, а терминальные состояния здесь
// RU: отвергаются - они принадлежат status_finalize(). reason должен быть NULL или одной из десяти
// RU: документированных причин C, иначе запоминается как null. message копируется с усечением до
// RU: 255 байт; фраза или ключ в нём недопустимы. Паттерн остановки set_state + force принадлежит
// RU: главному потоку поискового цикла (исключение для обработчика консоли см. в status_finalize).
void status_set_state(StatusState st, const char *reason, const char *message);

// EN: Periodic write: writes the current state only when interval_ms has elapsed since the previous
// EN: write. det.next / det.s1_next are read under stat_lock (F2 closed), though the status module
// EN: itself still intends periodic updates to be driven from the main search loop thread. No-op
// EN: while the status is disabled or finalized.
// RU: Периодическая запись: пишет текущее состояние, только если с предыдущей записи истёк
// RU: interval_ms. det.next / det.s1_next читаются под stat_lock (F2 закрыта), хотя сам модуль
// RU: статуса по-прежнему вызывает периодические обновления из главного потока цикла. При
// RU: отключённом или финализированном статусе - no-op.
void status_tick(void);

// EN: Forced write: same record as status_tick(), but ignoring the interval - the stop path calls
// EN: it right after status_set_state(ST_STOPPING, ...) so the UI sees `stopping` before the
// EN: checkpoint save finishes, and a terminal write may be preceded by one last refresh.
// EN: det.next / det.s1_next are synchronized under stat_lock (F2 closed).
// RU: Принудительная запись: та же запись, что у status_tick(), но без учета интервала - путь
// RU: остановки вызывает её сразу после status_set_state(ST_STOPPING, ...), чтобы UI увидел
// RU: `stopping` до конца сохранения checkpoint, а терминальной записи может предшествовать
// RU: последнее обновление данных. det.next / det.s1_next синхронизированы под stat_lock
// RU: (F2 закрыта).
void status_force(void);

// EN: Refreshes the retained snapshot from live state without writing the file (main search
// EN: loop thread ONLY, never from a signal/console handler). Called right before
// EN: status_finalize() on clean main-thread exits so the terminal record carries the final
// EN: counters and checkpoint_age_s without an extra intermediate disk write.
// RU: Обновляет retained-снимок из живого состояния без записи файла (ТОЛЬКО главный поток
// RU: поискового цикла, никогда из обработчика сигналов/консоли). Вызывается прямо перед
// RU: status_finalize() при чистом выходе из главного потока, чтобы терминальная запись
// RU: содержала итоговые счётчики и checkpoint_age_s без лишней промежуточной записи на диск.
void status_refresh_snapshot(void);

// EN: The single terminal write (docs/ui.md section 3): normal completion, --tries, --stop-after,
// EN: control stop, signals and the die() hook all come here. st must be a terminal state
// EN: (stopped, completed, failed); anything else is ignored. It takes only status_lock - never
// EN: hit_lock, stat_lock, checkpoint_lock or finish_lock - so a fatal error inside a critical
// EN: section cannot deadlock the hook. Every data field of the record comes from the retained
// EN: snapshot: the copy of the counters, the target states and the recent-hits ring published
// EN: under status_lock by the last completed init/periodic cycle. The terminal path never
// EN: re-reads live counters and never takes stat_lock. The retained snapshot may be up to one
// EN: status interval older than the terminal event (how stale depends on the interval and on
// EN: the success of the periodic updates; the version is always fully defined, never partial);
// EN: state, reason, message and the timestamps come from the arguments and the current clock.
// EN: The status_finalized flag is set even when the write fails, and the status is disabled
// EN: afterwards: no later writer may overwrite the file, and a second call is a no-op.
// EN: Stage 7/8 wiring contract: the emergency Windows console-close path still uses only this
// EN: thread-agnostic function (which takes only status_lock and builds the record from the
// EN: retained snapshot) to avoid taking stat_lock or performing extra work in the handler.
// RU: Единственная терминальная запись (docs/ui.md раздел 3): нормальное завершение, --tries,
// RU: --stop-after, остановка через control, сигналы и хук die() приходят сюда. st должен быть
// RU: терминальным (stopped, completed, failed); прочее игнорируется. Берётся только status_lock -
// RU: никогда hit_lock, stat_lock, checkpoint_lock или finish_lock, - поэтому фатальная ошибка
// RU: внутри критической секции не может заблокировать хук. Все поля данных записи берутся из
// RU: retained-снимка: копии счётчиков, состояний целей и кольца последних хитов, опубликованной
// RU: под status_lock последним завершившимся init/периодическим циклом. Терминальный путь
// RU: никогда не перечитывает живые счётчики и никогда не берёт stat_lock. Retained-снимок может
// RU: быть до одного статусного интервала старше терминального события (степень устаревания
// RU: зависит от интервала и успешности периодических обновлений; версия всегда полностью
// RU: определена, никогда не частичная); state, reason, message и отметки времени берутся из
// RU: аргументов и текущих часов. Флаг status_finalized ставится даже при неудачной записи,
// RU: затем статус отключается: ни один последующий писатель не перезапишет файл, а повторный
// RU: вызов - no-op. Контракт интеграции Stage 7/8: аварийный путь обработчика закрытия консоли Windows
// RU: по-прежнему использует только эту потоконезависимую функцию (берёт только status_lock и
// RU: строит запись из retained-снимка), чтобы не брать stat_lock и не делать лишнюю работу.
void status_finalize(StatusState st, const char *reason, const char *message);

// EN: Adapter for platform.c's set_fatal_hook(): writes the terminal failed record via
// EN: status_finalize(ST_FAILED, ...), defaulting a NULL or unrecognized reason to
// EN: "internal_error" (docs/ui.md section 3). Takes only status_lock, never stat_lock or
// EN: other locks, and relies on the preallocated buffer and retained snapshot.
// RU: Адаптер для set_fatal_hook() из platform.c: пишет терминальную запись failed через
// RU: status_finalize(ST_FAILED, ...), подставляя "internal_error" для NULL или неизвестной
// RU: причины (docs/ui.md раздел 3). Берёт только status_lock, никогда stat_lock или прочие
// RU: блокировки, опирается на заранее выделенный буфер и retained-снимок.
void status_fatal_hook(const char *reason, const char *message);

// EN: 1 while status tracking is initialized and active (not disabled or finalized), 0 otherwise.
// RU: 1, пока ведение статуса инициализировано и активно (не отключено и не финализировано), иначе 0.
int status_is_active(void);

// EN: The run identifier of this process ("YYYYMMDDTHHMMSSZ-<6 hex>", docs/ui.md section 3),
// EN: generated once on the first call. C generates it after taking the GPU lock and before
// EN: writing run.lock/status.json; the same value must appear in both files, so the future
// EN: run.lock writer (plan item 6) obtains it here instead of generating a second one. The
// EN: caller is responsible for the post-lock timing; generation happens on the main thread only.
// RU: Идентификатор запуска процесса ("YYYYMMDDTHHMMSSZ-<6 hex>", docs/ui.md раздел 3),
// RU: генерируется один раз при первом вызове. C генерирует его после захвата GPU-блокировки и
// RU: до записи run.lock/status.json; одно и то же значение должно быть в обоих файлах, поэтому
// RU: будущий писатель run.lock (пункт 6 плана) берёт его здесь, а не генерирует второй. За
// RU: момент вызова после блокировки отвечает вызывающий; генерация происходит только в
// RU: главном потоке.
const char *status_run(void);

// EN: Copies one hit summary into the recent_hits ring, newest first, at most STATUS_RECENT_HITS
// EN: entries. The caller MUST hold stat_lock (the future call site is the existing stat_lock
// EN: section of handle_hit, docs/architecture.md rule 5); the function only copies value
// EN: structures - no formatting, no allocation, no I/O - so it is safe inside that section. It
// EN: does not take status_lock. Nothing calls it yet: the handle_hit publication is a later
// EN: PR 1 stage (plan item 4); the deterministic tests exercise it directly.
// RU: Копирует сводку хита в кольцо recent_hits, новые первыми, не более STATUS_RECENT_HITS записей.
// RU: Вызывающий ОБЯЗАН держать stat_lock (будущее место вызова - существующая секция stat_lock в
// RU: handle_hit, docs/architecture.md, правило 5); функция только копирует структуры-значения -
// RU: без форматирования, выделений памяти и I/O, - поэтому безопасна внутри этой секции. status_lock
// RU: она не берёт. Пока её никто не вызывает: публикация в handle_hit - отдельный этап PR 1
// RU: (пункт 4 плана); детерминированные проверки вызывают её напрямую.
void status_hit_publish(const StatusHit *hit);

#endif
