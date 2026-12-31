// EN: status.c - the status.json writer (see status.h). The contract is docs/ui.md section 3
// EN: (version 1) and the plan's PR 1 item 3: one JSON document with the fixed field set, written
// EN: atomically without fsync on an interval or on demand, plus a terminal write that never
// EN: repeats. Lock discipline (docs/architecture.md "Rules for new code", rules 1-4): the live
// EN: snapshot copies fields and the hit ring under stat_lock, releases it, then rate/chance/ETA
// EN: are computed and the JSON is formatted; the file write is serialized by status_lock, which
// EN: never overlaps stat_lock or any other lock. Every fully formed snapshot is published as the
// EN: retained version under status_lock; status_finalize takes only status_lock and builds the
// EN: terminal record exclusively from that retained copy, so the die() hook (a later stage)
// EN: cannot deadlock inside a critical section and never reads stat_lock-protected state.
// RU: status.c - писатель status.json (см. status.h). Контракт - docs/ui.md раздел 3 (версия 1)
// RU: и пункт 3 PR 1 плана: один JSON-документ с фиксированным набором полей, атомарно и без
// RU: fsync, по интервалу или по требованию, плюс терминальная запись, которая не повторяется.
// RU: Дисциплина блокировок (docs/architecture.md "Rules for new code", правила 1-4): живой
// RU: снимок копирует поля и кольцо хитов под stat_lock и отпускает его, затем считаются
// RU: rate/chance/ETA и форматируется JSON; запись файла сериализуется status_lock, который
// RU: не пересекается ни с stat_lock, ни с любой другой блокировкой. Каждый полностью
// RU: сформированный снимок публикуется как retained-версия под status_lock; status_finalize
// RU: берёт только status_lock и строит терминальную запись исключительно из этой копии, поэтому
// RU: хук die() (будущий этап) не может заблокироваться внутри критической секции и никогда
// RU: не читает состояние под stat_lock.
#include "sv.h"
#include "platform.h"
#include "json.h"
#include "i18n.h"
#include "options.h"   // opt, job_dir
#include "pattern.h"   // targets, Target
#include "stats.h"     // counters, stat_lock, target_done_locked, expected_tries_remaining
#include "detsearch.h" // det: cursors, checkpoint path, last_save
#include "addresses.h"
#include "gpulock.h"   // gpulock_path_ascii (docs/ui.md section 7.1)
// EN: No GPU header needed: device name/runtime strings are passed via status_set_device_info().
// RU: Заголовок GPU не нужен: имя устройства и строка рантайма передаются через status_set_device_info().
#include "status.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// EN: The documented state and reason vocabularies (docs/ui.md section 3). hard_kill and
// EN: process_gone are UI-supervisor overlays and are deliberately absent: C never writes them.
// RU: Документированные словари состояний и причин (docs/ui.md раздел 3). hard_kill и
// RU: process_gone - наложения супервизора UI и здесь отсутствуют намеренно: их пишет не C.
static const char *const state_names[] = {
    "starting", "searching", "stopping", "stopped", "completed", "failed"
};
static const char *const reason_names[] = {
    "control", "signal", "tries_exhausted", "stop_after", "all_targets_done",
    "index_exhausted", "gpu_error", "io_error", "usage_error", "internal_error"
};

// EN: Module state. Everything below status_lock is guarded by it; the ring is guarded by
// EN: stat_lock (the publication site is the stat_lock section of handle_hit, a later stage).
// RU: Состояние модуля. Всё, что ниже status_lock, охраняется им; кольцо охраняется stat_lock
// RU: (место публикации - секция stat_lock в handle_hit, отдельный этап).
static mutex_t status_lock;
static int status_inited;
static int status_active;      // EN: 1 while the status file is maintained | RU: 1, пока файл статуса ведётся
static int status_finalized;   // EN: a terminal write has been attempted | RU: терминальная запись предпринята
static int status_warned;      // EN: the one-time write-failure warning | RU: разовое предупреждение об ошибке записи
static char status_path[4096];
static int interval_ms = 2000;
static char run_id[24];        // EN: "YYYYMMDDTHHMMSSZ-xxxxxx" | RU: "YYYYMMDDTHHMMSSZ-xxxxxx"
static int run_generated;
static char cfg_gpu[256];      // EN: device name from status_set_device_info() | RU: имя устройства из status_set_device_info()
static char cfg_opencl[128];   // EN: runtime version from status_set_device_info() | RU: версия рантайма из status_set_device_info()
static char cfg_backend[32];   // EN: backend name from status_set_backend() | RU: имя бэкенда из status_set_backend()
typedef struct { uint64_t phrases; uint32_t batch_n; char state[16]; } DevLiveSnap;
static StatusDevice cfg_devs[STATUS_DEVICES_MAX];
static int cfg_n_devs;
static StatusDevice retained_devs[STATUS_DEVICES_MAX]; // EN: guarded by status_lock | RU: под status_lock
static int retained_n_devs;
static DevLiveSnap live_devs[STATUS_DEVICES_MAX];
static uint64_t window_dev_done[STATUS_DEVICES_MAX];
static double window_dev_rate[STATUS_DEVICES_MAX];
static JsonBuf status_jb;      // EN: preallocated at init, reused under status_lock: the terminal
                               // EN: writer must not depend on malloc (it may run on the die() path)
                               // RU: выделяется при инициализации и переиспользуется под status_lock:
                               // RU: терминальный писатель не должен зависеть от malloc (он может
                               // RU: выполняться на пути die())
static double window_start;    // EN: rate window anchor, monotonic clock | RU: якорь окна rate, монотонные часы
static double window_done;     // EN: total_done at the anchor | RU: total_done в якоре
static int window_reset_needed; // EN: set by status_set_power under status_lock | RU: ставит status_set_power под status_lock
static double last_write;      // EN: monotonic time of the last completed write | RU: монотонное время последней записи
static StatusState cur_state = ST_STARTING;
static char cur_reason[24];    // EN: "" = null | RU: "" = null
static char cur_message[256];
static int cur_priority = PRIO_NORMAL;
static uint64_t cur_reload_seq;
static char cur_reload_error[256];

// EN: The recent_hits ring, newest first (docs/ui.md section 3). Guarded by stat_lock: the
// EN: publisher copies whole value structures inside its existing stat_lock section, the snapshot
// EN: copies the ring out under the same lock.
// RU: Кольцо recent_hits, новые первыми (docs/ui.md раздел 3). Охраняется stat_lock: публикатор
// RU: копирует структуры-значения целиком внутри своей существующей секции stat_lock, снимок
// EN: выносит кольцо под той же блокировкой.
static StatusHit ring[STATUS_RECENT_HITS];
static int ring_n;

// EN: A point-in-time copy of everything the record needs, all synchronized under stat_lock:
// EN: total_done, hits/verified/skipped, per-target hits/done, the ring, det.last_save and the
// EN: det.s1_next/det.next cursors (F2 closed: both readers and writers hold stat_lock).
// EN: det.start/end/has_end and the checkpoint path are final after startup.
// EN: Fits the stack: the ring dominates (~38 KiB), matching the existing large stack buffers.
// RU: Мгновенный снимок всего, что нужно записи, целиком синхронизирован под stat_lock:
// RU: total_done, hits/verified/skipped, хиты и флаги done целей, кольцо, det.last_save и
// RU: курсоры det.s1_next/det.next (F2 закрыта: и читатели, и писатели держат stat_lock).
// RU: det.start/end/has_end и путь checkpoint неизменны после старта.
// RU: Помещается на стеке: основную массу даёт кольцо (~38 КиБ), как и существующие крупные
// RU: стековые буферы хоста.
enum { SNAP_TARGETS = 64 }; // EN: the status contract caps the target list at 64 | RU: контракт статуса ограничивает список целей 64
typedef struct {
    char id[MAX_TARGET_NAME];
    char label[MAX_TARGET_LABEL];
    int done;
    int hits;
    int count_given;
    uint64_t count;
    double expected;
    double probability;
} SnapTarget;

typedef struct {
    double total_done;
    int hits, verified, skipped;
    // EN: index/confirmed are det.s1_next/det.next, copied under stat_lock; start/end/has_end are
    // EN: final after startup
    // RU: index/confirmed - курсоры det.s1_next/det.next, копируются под stat_lock;
    // RU: start/end/has_end неизменны после старта
    uint64_t index, confirmed, start, end;
    int has_end;
    int n_targets;
    uint64_t targets_gen;
    // EN: stat_lock-guarded on both sides: checkpoint_save publishes it under stat_lock nested in
    // EN: checkpoint_lock
    // RU: под stat_lock с обеих сторон: checkpoint_save публикует под stat_lock, вложенным в
    // RU: checkpoint_lock
    double last_save;
    SnapTarget tg[SNAP_TARGETS];
    StatusHit ring[STATUS_RECENT_HITS];
    int ring_n;
    int n_devs;
    DevLiveSnap devs[STATUS_DEVICES_MAX];
} Snap;

// EN: The retained snapshot: the last fully formed data version, gathered under stat_lock by a
// EN: completed init/periodic cycle and published with one struct copy under status_lock.
// EN: status_finalize builds the terminal record exclusively from this copy, so the terminal path
// EN: never re-reads live counters, the target table state or the hit ring, and never takes
// EN: stat_lock. The version may be up to one status interval older than the terminal event
// EN: (best effort by contract, docs/ui.md section 3). All three fields are guarded by
// EN: status_lock only.
// RU: Retained-снимок: последняя полностью сформированная версия данных, собранная под stat_lock
// RU: завершившимся init/периодическим циклом и опубликованная одним копированием структуры под
// RU: status_lock. status_finalize строит терминальную запись исключительно из этой копии, поэтому
// RU: терминальный путь никогда не перечитывает живые счётчики, состояние целей или кольцо хитов
// RU: и никогда не берёт stat_lock. Версия может быть до одного статусного интервала старше
// RU: терминального события (best effort по контракту, docs/ui.md раздел 3). Все три поля
// RU: охраняются только status_lock.
static Snap last_snap;         // EN: retained snapshot | RU: retained-снимок
static double last_expected;   // EN: expected_tries_remaining() of the published version
                               // RU: expected_tries_remaining() опубликованной версии
static int last_active_t;      // EN: active target count of the published version
                               // RU: число активных целей опубликованной версии

// EN: Copies the state into a Snap under stat_lock: field reads and one memcpy of pointer-free
// EN: structures only, per docs/architecture.md rule 2. This lock protects the counters, the
// EN: per-target state, the ring, det.last_save and the det.s1_next/det.next cursors on both
// EN: read and write sides (F2 closed). The copy feeds the periodic record and, through
// EN: snap_retain(), the retained terminal version.
// RU: Копирует состояние в Snap под stat_lock: только чтение полей и один memcpy структур без
// RU: указателей, по правилу 2 docs/architecture.md. Эта блокировка защищает счётчики, состояние
// RU: целей, кольцо, det.last_save и курсоры det.s1_next/det.next со стороны и чтения, и записи
// RU: (F2 закрыта). Копия питает периодическую запись и, через snap_retain(), retained-терминальную
// RU: версию.
static void snap_fill(Snap *s) {
    mutex_lock(&stat_lock);
    s->total_done = total_done;
    s->hits = hits_found;
    s->verified = verified;
    s->skipped = skipped;
    s->index = det.s1_next;
    s->confirmed = det.next;
    s->start = det.start;
    s->has_end = det.has_end;
    s->end = det.end;
    const TargetSnapshot *tsnap = target_snap_peek_locked();
    const Target *ts = tsnap ? tsnap->targets : targets;
    int total_nt = tsnap ? tsnap->n_targets : n_targets;
    s->n_targets = total_nt;
    s->targets_gen = tsnap ? tsnap->gen : 0;
    s->last_save = det.last_save;
    int nt = total_nt < SNAP_TARGETS ? total_nt : SNAP_TARGETS;
    for (int i = 0; i < nt; i++) {
        memcpy(s->tg[i].id, ts[i].name, sizeof s->tg[i].id);
        memcpy(s->tg[i].label, ts[i].label, sizeof s->tg[i].label);
        s->tg[i].done = target_done_locked(&ts[i]);
        s->tg[i].hits = ts[i].hits;
        s->tg[i].count_given = ts[i].count_given;
        s->tg[i].count = ts[i].count;
        s->tg[i].probability = (tsnap && tsnap->cached_prob) ? tsnap->cached_prob[i] : target_probability(&ts[i]);
        s->tg[i].expected = (tsnap && tsnap->cached_exp) ? tsnap->cached_exp[i] : target_expected(&ts[i]);
    }
    memcpy(s->ring, ring, sizeof s->ring);
    s->ring_n = ring_n;
    s->n_devs = cfg_n_devs;
    for (int i = 0; i < cfg_n_devs; i++) s->devs[i] = live_devs[i];
    mutex_unlock(&stat_lock);
}

// EN: Publishes one fully formed snapshot as the retained version. Called with status_lock held.
// EN: The source is a thread-local Snap gathered earlier under stat_lock (snap_fill) plus the
// EN: expected/active pair computed by expected_tries_remaining() in its own stat_lock section -
// EN: the snapshot-then-compute order sanctioned by docs/architecture.md rule 3. The publication
// EN: itself is a single status_lock-protected struct copy, so a concurrent terminal reader can
// EN: never observe a partial version. The version is published whenever the snapshot is complete,
// EN: independently of the JSON build and the file-write outcome: a failed write disables the
// EN: status and the terminal path then performs no write at all, so a retained version is never
// EN: consumed in a half-formed state.
// RU: Публикует полностью сформированный снимок как retained-версию. Вызывается под status_lock.
// RU: Источник - потоково-локальный Snap, собранный ранее под stat_lock (snap_fill), плюс пара
// RU: expected/active из expected_tries_remaining() в её собственной секции stat_lock - порядок
// RU: "снимок, затем вычисление", санкционированный правилом 3 docs/architecture.md. Сама
// RU: публикация - одно копирование структуры под status_lock, поэтому конкурентный терминальный
// RU: читатель никогда не видит частичную версию. Версия публикуется всегда, когда снимок
// RU: сформирован, независимо от успеха сборки JSON и записи файла: неудачная запись отключает
// RU: статус, и терминальный путь тогда вообще не пишет, поэтому retained-версия не потребляется
// RU: в недоформированном виде.
static void snap_retain(const Snap *s, double expected, int active_t) {
    last_snap = *s;
    last_expected = expected;
    last_active_t = active_t;
}

// EN: Unix epoch seconds with millisecond-resolution formatting. Wall clock on purpose: the
// EN: monotonic clock of now_sec() is for internal measurements only (docs/ui.md section 3).
// EN: Windows: GetSystemTimeAsFileTime has coarser granularity than 1 ms, the printed resolution
// EN: is the documented millisecond format.
// RU: Секунды Unix epoch с форматированием до миллисекунд. Специально настенные часы:
// RU: монотонные часы now_sec() - только для внутренних измерений (docs/ui.md раздел 3).
// RU: Windows: гранулярность GetSystemTimeAsFileTime грубее 1 мс, печатаемое разрешение -
// RU: документированный формат миллисекунд.
static double epoch_sec(void) {
#ifdef _WIN32
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    unsigned long long t = ((unsigned long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    return (double)(t - 116444736000000000ULL) / 1e7; // EN: 100 ns since 1601 -> epoch | RU: 100 нс от 1601 -> epoch
#else
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
#endif
}

static const char *validate_reason(const char *r) {
    if (!r || !r[0]) return NULL;
    for (size_t i = 0; i < sizeof reason_names / sizeof reason_names[0]; i++)
        if (!strcmp(r, reason_names[i])) return reason_names[i];
    return NULL;
}

// EN: Builds one full record into the preallocated builder. Called with status_lock held: the
// EN: state triple and the rate window are read and updated under it, the guarded values come
// EN: from the snapshot taken earlier under stat_lock, and the immutable target metadata (labels,
// EN: counts, patterns) is read directly - the target table is final after startup.
// RU: Строит одну полную запись в переиспользуемом сборщике. Вызывается под status_lock: тройка
// RU: состояния и окно rate читаются и обновляются под ним, охраняемые значения приходят из
// RU: снимка, взятого ранее под stat_lock, а неизменяемые метаданные целей (метки, лимиты,
// RU: шаблоны) читаются напрямую - таблица целей после старта неизменна.
static void build_record(StatusState st, const char *reason, const char *message, const Snap *s,
                         double expected, int active_t, double now_mono) {
    // EN: reset the reusable builder for a new document; an allocation failure of the previous
    // EN: document must not poison this one
    // RU: сбрасываем переиспользуемый сборщик под новый документ; отказ выделения прошлого
    // RU: документа не должен отравлять этот
    status_jb.len = 0;
    status_jb.oom = 0;
    JsonBuf *jb = &status_jb;
    if (st < ST_STARTING || st > ST_FAILED) st = ST_FAILED; // EN: defensive clamp | RU: защитное ограничение

    jb_printf(jb, "{\"v\":1,\"ts\":%.3f,\"run\":", epoch_sec());
    jb_string(jb, run_id);
    jb_printf(jb, ",\"pid\":%d,\"state\":", process_id());
    jb_string(jb, state_names[st]);
    if (reason && reason[0]) {
        jb_printf(jb, ",\"reason\":");
        jb_string(jb, reason);
    } else {
        jb_printf(jb, ",\"reason\":null");
    }
    jb_printf(jb, ",\"message\":");
    jb_string(jb, message ? message : "");

    jb_printf(jb, ",\"job_dir\":");
    jb_string(jb, job_dir);
    jb_printf(jb, ",\"mode\":");
    jb_string(jb, MODE_NAME[opt.mode]);
    jb_printf(jb, ",\"form\":\"%s\",\"net\":\"%s\",\"power\":%d,\"priority\":\"%s\",\"threads\":%d,\"device\":%d",
              form_id(), opt.testnet ? "testnet" : "mainnet",
              __atomic_load_n(&opt.power, __ATOMIC_RELAXED),
              platform_priority_name(cur_priority),
              opt.threads, opt.device);
    jb_printf(jb, ",\"gpu\":");
    jb_string(jb, cfg_gpu);
    jb_printf(jb, ",\"opencl\":");
    jb_string(jb, cfg_opencl);
    if (cfg_backend[0]) {
        jb_printf(jb, ",\"backend\":");
        jb_string(jb, cfg_backend);
    }
    jb_printf(jb, ",\"verify\":%s", opt.verify ? "true" : "false");

    // EN: phrases: job total including work restored from a checkpoint; the counter is the same
    // EN: one the CLI progress line uses (docs/ui.md section 3)
    // RU: phrases: итог задания вместе с работой, восстановленной из checkpoint; счётчик тот же,
    // RU: что в строке прогресса CLI (docs/ui.md раздел 3)
    jb_printf(jb, ",\"phrases\":\"%llu\"", (unsigned long long)(s->total_done > 0 ? s->total_done : 0));

    // EN: rate over the rolling window (about 30 s, or since the run start if younger); the window
    // EN: slides after a long enough gap, exactly like the 30 s progress line resets its cursors
    // RU: rate по скользящему окну (около 30 с или с начала запуска, если окно короче); окно
    // RU: сдвигается после достаточно длинного промежутка - так же, как строка прогресса раз
    // RU: в 30 секунд сбрасывает свои курсоры
    if (window_reset_needed) {
        window_reset_needed = 0;
        window_start = now_mono;
        window_done = s->total_done;
        for (int i = 0; i < s->n_devs && i < STATUS_DEVICES_MAX; i++) {
            window_dev_done[i] = s->devs[i].phrases;
            window_dev_rate[i] = 0;
        }
    }
    double rate = 0;
    double el = now_mono - window_start;
    if (el > 0 && s->total_done - window_done > 0) rate = (s->total_done - window_done) / el;
    if (!(rate > 0) || !isfinite(rate)) rate = 0;
    for (int i = 0; i < s->n_devs && i < STATUS_DEVICES_MAX; i++) {
        double dr = 0;
        if (el > 0 && s->devs[i].phrases >= window_dev_done[i])
            dr = (double)(s->devs[i].phrases - window_dev_done[i]) / el;
        if (!(dr > 0) || !isfinite(dr)) dr = 0;
        window_dev_rate[i] = dr;
    }
    if (el >= 30.0) {
        window_start = now_mono;
        window_done = s->total_done;
        for (int i = 0; i < s->n_devs && i < STATUS_DEVICES_MAX; i++)
            window_dev_done[i] = s->devs[i].phrases;
    }
    jb_printf(jb, ",\"rate\":%.1f,\"hits\":%d,\"verified\":%d,\"skipped\":%d",
              rate, s->hits, s->verified, s->skipped);
    if (s->n_devs > 0 && retained_n_devs > 0) {
        int nd = s->n_devs < retained_n_devs ? s->n_devs : retained_n_devs;
        if (nd > STATUS_DEVICES_MAX) nd = STATUS_DEVICES_MAX;
        jb_printf(jb, ",\"devices\":[");
        for (int i = 0; i < nd; i++) {
            const StatusDevice *d = &retained_devs[i];
            jb_printf(jb, "%s{\"index\":%d,\"device_key\":", i ? "," : "", d->index);
            jb_string(jb, d->device_key);
            jb_printf(jb, ",\"type\":");
            jb_string(jb, d->type);
            jb_printf(jb, ",\"backend\":");
            jb_string(jb, d->backend);
            jb_printf(jb, ",\"name\":");
            jb_string(jb, d->name);
            jb_printf(jb, ",\"runtime\":");
            jb_string(jb, d->runtime);
            jb_printf(jb, ",\"power\":%d,\"rate\":%.1f,\"phrases\":\"%llu\",\"batch_n\":%u,\"state\":",
                      d->power, window_dev_rate[i],
                      (unsigned long long)s->devs[i].phrases, s->devs[i].batch_n);
            jb_string(jb, s->devs[i].state[0] ? s->devs[i].state : "starting");
            jb_printf(jb, "}");
        }
        jb_printf(jb, "]");
    }

    jb_printf(jb, ",\"index\":\"%llu\",\"confirmed\":\"%llu\",\"start\":\"%llu\",\"end\":",
              (unsigned long long)s->index, (unsigned long long)s->confirmed, (unsigned long long)s->start);
    if (s->has_end) jb_printf(jb, "\"%llu\"", (unsigned long long)s->end);
    else jb_printf(jb, "null");
    if (s->has_end && s->end > s->start)
        jb_printf(jb, ",\"pct\":%.2f", 100.0 * (double)(s->index - s->start) / (double)(s->end - s->start));
    else
        jb_printf(jb, ",\"pct\":null");

    jb_printf(jb, ",\"checkpoint\":");
    jb_string(jb, det.checkpoint_path); // EN: final after startup | RU: неизменен после старта
    if (s->last_save > 0) {
        double age = now_mono - s->last_save;
        if (!(age > 0)) age = 0;
        jb_printf(jb, ",\"checkpoint_age_s\":%.0f", age);
    } else {
        jb_printf(jb, ",\"checkpoint_age_s\":null");
    }

    // EN: expected/chance follow the CLI progress line model: null when it would print
    // EN: "all targets reached" (no active target) or "no possible hit remains" (infinite expected)
    // RU: expected/chance повторяют модель строки прогресса CLI: null, когда она напечатала бы
    // RU: "all targets reached" (нет активных целей) или "no possible hit remains" (бесконечный
    // RU: ожидаемый объём)
    if (active_t > 0 && isfinite(expected) && expected > 0) {
        double chance = 1 - exp(-(s->total_done > 0 ? s->total_done : 0) / expected);
        jb_printf(jb, ",\"expected_phrases\":%.0f,\"chance\":%.4g", expected, chance);
    } else {
        jb_printf(jb, ",\"expected_phrases\":null,\"chance\":null");
    }

    jb_printf(jb, ",\"targets_gen\":%llu,\"reload_seq\":%llu,\"reload_error\":",
              (unsigned long long)s->targets_gen, (unsigned long long)cur_reload_seq);
    jb_string(jb, cur_reload_error);

    jb_printf(jb, ",\"targets\":[");
    int nt = s->n_targets < SNAP_TARGETS ? s->n_targets : SNAP_TARGETS;
    for (int i = 0; i < nt; i++) {
        const SnapTarget *t = &s->tg[i];
        jb_printf(jb, "%s{\"id\":", i ? "," : "");
        jb_string(jb, t->id);
        jb_printf(jb, ",\"label\":");
        jb_string(jb, t->label);
        jb_printf(jb, ",\"hits\":%d,\"count\":", t->hits);
        if (t->count_given) jb_printf(jb, "\"%llu\"", (unsigned long long)t->count);
        else jb_printf(jb, "null");
        jb_printf(jb, ",\"done\":%s,\"expected\":", t->done ? "true" : "false");
        if (isfinite(t->expected)) jb_printf(jb, "%.0f", t->expected);
        else jb_printf(jb, "null");
        jb_printf(jb, ",\"probability\":%.6g}", t->probability);
    }
    jb_printf(jb, "],\"targets_truncated\":%s", s->n_targets > SNAP_TARGETS ? "true" : "false");

    // EN: recent_hits, newest first; `file` is the primary hit file or null when nothing was saved;
    // EN: no phrase or key ever enters the record
    // RU: recent_hits, новые первыми; `file` - основной hit-файл или null, если ничего не
    // RU: сохранено; фраза и ключ не попадают в запись никогда
    jb_printf(jb, ",\"recent_hits\":[");
    for (int j = 0; j < s->ring_n; j++) {
        const StatusHit *h = &s->ring[j];
        jb_printf(jb, "%s{\"index\":\"%llu\",\"uq\":", j ? "," : "", (unsigned long long)h->index);
        jb_string(jb, h->uq);
        jb_printf(jb, ",\"eq\":");
        jb_string(jb, h->eq);
        jb_printf(jb, ",\"targets\":[");
        int emitted = 0;
        if (h->n_target_labels > 0 && h->target_labels_len > 0) {
            int pos = 0;
            for (int k = 0; k < h->n_target_labels && pos < h->target_labels_len; k++) {
                const char *lbl = h->target_labels + pos;
                size_t ll = strnlen(lbl, (size_t)(h->target_labels_len - pos));
                jb_printf(jb, "%s", emitted ? "," : "");
                emitted++;
                jb_string(jb, lbl);
                pos += (int)ll + 1;
            }
        } else {
            for (int k = 0; k < h->n_targets; k++) {
                int idx = h->targets[k];
                if (idx < 0 || idx >= nt) continue; // EN: defensive bounds | RU: защитная проверка границ
                jb_printf(jb, "%s", emitted ? "," : "");
                emitted++;
                jb_string(jb, s->tg[idx].label);
            }
        }
        jb_printf(jb, "],\"verified\":%s,\"saved\":%s,\"file\":",
                  h->verified ? "true" : "false", h->saved ? "true" : "false");
        if (h->n_files > 0) jb_string(jb, h->files[0]);
        else jb_printf(jb, "null");
        jb_printf(jb, ",\"files\":[");
        for (int k = 0; k < h->n_files && k < STATUS_HIT_FILES_MAX; k++) {
            jb_printf(jb, "%s", k ? "," : "");
            jb_string(jb, h->files[k]);
        }
        jb_printf(jb, "],\"files_truncated\":%s,\"files_path_truncated\":%s,\"ts\":",
                  h->files_truncated ? "true" : "false",
                  h->files_path_truncated ? "true" : "false");
        jb_string(jb, h->ts);
        jb_printf(jb, "}");
    }
    jb_printf(jb, "]}");
}

// EN: Writes the built document. An allocation-failed (incomplete) or empty document is never
// EN: written, so no partial or invalid JSON can reach the file.
// RU: Пишет собранный документ. Незавершённый (после отказа выделения) или пустой документ не
// RU: пишется никогда, поэтому в файл не попадёт частичного или некорректного JSON.
static int status_emit(void) {
    if (!jb_ok(&status_jb) || status_jb.len == 0) return 0;
    return write_file_replace(status_path, (const uint8_t *)jb_text(&status_jb), status_jb.len, 0) == 0;
}

// EN: The single failure mode of the contract: one warning, then disabled for the rest of the run.
// RU: Единственный режим отказа по контракту: одно предупреждение, затем отключение до конца запуска.
static void status_disable_warn(void) {
    if (!status_warned) {
        status_warned = 1;
        fprintf(stderr, "%s\n",
                tr("status write failed; status is disabled for this run (the search continues)",
                   "не удалось записать статус; статус отключён до конца запуска (поиск продолжается)"));
    }
    status_active = 0;
}

// EN: One write cycle for tick/force. Phase order follows docs/architecture.md rules 3-4: checks
// EN: and the state triple under status_lock, the fresh snapshot under stat_lock (released before
// EN: status_lock is taken again), rate/chance computed outside both, then the fully formed
// EN: snapshot is published as the retained version and the JSON is formatted and written under
// EN: status_lock. The re-check after the snapshot keeps a terminal write from being overwritten.
// EN: det.s1_next/det.next are synchronized under stat_lock (F2 closed).
// RU: Один цикл записи для tick/force. Порядок фаз по правилам 3-4 docs/architecture.md: проверки
// RU: и тройка состояния под status_lock, свежий снимок под stat_lock (отпускается до повторного
// RU: захвата status_lock), rate/chance считаются вне обеих блокировок, затем полностью
// RU: сформированный снимок публикуется как retained-версия, а JSON форматируется и записывается
// RU: под status_lock. Повторная проверка после снимка не даёт перезаписать терминальную запись.
// RU: det.s1_next/det.next синхронизированы под stat_lock (F2 закрыта).
static void status_write_cycle(int forced) {
    if (!status_inited) return;
    mutex_lock(&status_lock);
    if (!status_active || status_finalized) { mutex_unlock(&status_lock); return; }
    if (!forced && now_sec() - last_write < (double)interval_ms / 1000.0) {
        mutex_unlock(&status_lock);
        return;
    }
    mutex_unlock(&status_lock);

    Snap s;
    snap_fill(&s);
    int active_t = 0;
    double expected = expected_tries_remaining(&active_t); // EN: its own stat_lock section | RU: своя секция stat_lock

    mutex_lock(&status_lock);
    if (!status_active || status_finalized) { mutex_unlock(&status_lock); return; }
    double now = now_sec();
    snap_retain(&s, expected, active_t);
    build_record(cur_state, cur_reason[0] ? cur_reason : NULL, cur_message, &s, expected, active_t, now);
    if (status_emit()) last_write = now;
    else status_disable_warn();
    mutex_unlock(&status_lock);
}

static void run_generate(void) {
    if (run_generated) return;
    run_generated = 1;
    time_t t = time(NULL);
    struct tm tmv;
#ifdef _WIN32
    gmtime_s(&tmv, &t);
#else
    gmtime_r(&t, &tmv);
#endif
    char stamp[24];
    strftime(stamp, sizeof stamp, "%Y%m%dT%H%M%SZ", &tmv);
    uint8_t rnd[3];
    random_bytes(rnd, sizeof rnd); // EN: like every other run token; an RNG failure is fatal program-wide
                                   // RU: как и прочие токены запуска; отказ RNG фатален для всей программы
    snprintf(run_id, sizeof run_id, "%s-%02x%02x%02x", stamp, rnd[0], rnd[1], rnd[2]);
}

void status_set_device_info(const char *name, const char *runtime_ver) {
    if (status_inited) mutex_lock(&status_lock);
    snprintf(cfg_gpu, sizeof cfg_gpu, "%s", name ? name : "");
    snprintf(cfg_opencl, sizeof cfg_opencl, "%s", runtime_ver ? runtime_ver : "");
    if (status_inited) mutex_unlock(&status_lock);
}

void status_set_backend(const char *backend_name) {
    if (status_inited) mutex_lock(&status_lock);
    snprintf(cfg_backend, sizeof cfg_backend, "%s", backend_name ? backend_name : "");
    if (status_inited) mutex_unlock(&status_lock);
}

void status_set_devices(const StatusDevice *devs, int n) {
    if (!devs || n <= 0) {
        mutex_lock(&stat_lock);
        cfg_n_devs = 0;
        mutex_unlock(&stat_lock);
        if (status_inited) mutex_lock(&status_lock);
        retained_n_devs = 0;
        if (status_inited) mutex_unlock(&status_lock);
        return;
    }
    if (n > STATUS_DEVICES_MAX) n = STATUS_DEVICES_MAX;
    mutex_lock(&stat_lock);
    cfg_n_devs = n;
    for (int i = 0; i < n; i++) {
        cfg_devs[i] = devs[i];
        live_devs[i].phrases = devs[i].phrases;
        live_devs[i].batch_n = devs[i].batch_n;
        memcpy(live_devs[i].state, devs[i].state, sizeof live_devs[i].state);
    }
    mutex_unlock(&stat_lock);
    if (status_inited) mutex_lock(&status_lock);
    retained_n_devs = n;
    for (int i = 0; i < n; i++) {
        retained_devs[i] = devs[i];
        window_dev_done[i] = devs[i].phrases;
        window_dev_rate[i] = 0;
    }
    if (status_inited) mutex_unlock(&status_lock);
}

void status_set_power(int power) {
    if (power < 1 || power > 100) return;
    mutex_lock(&stat_lock);
    for (int i = 0; i < cfg_n_devs && i < STATUS_DEVICES_MAX; i++)
        cfg_devs[i].power = power;
    mutex_unlock(&stat_lock);
    if (status_inited) mutex_lock(&status_lock);
    for (int i = 0; i < retained_n_devs && i < STATUS_DEVICES_MAX; i++)
        retained_devs[i].power = power;
    window_reset_needed = 1;
    if (status_inited) mutex_unlock(&status_lock);
}

void status_set_priority(int prio) {
    if (prio < PRIO_BELOW || prio > PRIO_HIGH) return;
    if (status_inited) mutex_lock(&status_lock);
    cur_priority = prio;
    if (status_inited) mutex_unlock(&status_lock);
}

void status_set_reload_result(uint64_t seq, const char *err) {
    if (status_inited) mutex_lock(&status_lock);
    cur_reload_seq = seq;
    snprintf(cur_reload_error, sizeof cur_reload_error, "%s", err ? err : "");
    if (status_inited) mutex_unlock(&status_lock);
}

void status_update_device(int slot, uint64_t phrases, uint32_t batch_n, const char *state) {
    if (slot < 0 || slot >= STATUS_DEVICES_MAX) return;
    char st_copy[16];
    memset(st_copy, 0, sizeof st_copy);
    if (state) {
        size_t sl = strlen(state);
        if (sl >= sizeof st_copy) sl = sizeof st_copy - 1;
        memcpy(st_copy, state, sl);
    }
    mutex_lock(&stat_lock);
    if (slot < cfg_n_devs) {
        live_devs[slot].phrases = phrases;
        live_devs[slot].batch_n = batch_n;
        if (st_copy[0]) memcpy(live_devs[slot].state, st_copy, sizeof live_devs[slot].state);
    }
    mutex_unlock(&stat_lock);
}

int status_init(const char *path, int interval_ms_arg) {
    if (status_inited) return status_active; // EN: once per process | RU: один раз за процесс
    // EN: the path is validated before any filesystem side effect; a non-ASCII status path is a
    // EN: fail-closed error (docs/ui.md section 7.1), not a silent disable
    // RU: путь проверяется до любых побочных эффектов на файловой системе; не-ASCII путь статуса -
    // RU: ошибка с закрытием запуска (docs/ui.md раздел 7.1), а не молчаливое отключение
    if (!path || !path[0]) {
        fprintf(stderr, "%s\n", tr("status path is empty", "путь статуса пуст"));
        return -1;
    }
    if (!gpulock_path_ascii(path)) {
        fprintf(stderr, tr("non-ASCII status path: %s\n", "не-ASCII путь статуса: %s\n"), path);
        return -1;
    }
    if (strlen(path) >= sizeof status_path) {
        fprintf(stderr, tr("status path too long: %s\n", "слишком длинный путь статуса: %s\n"), path);
        return -1;
    }
    mutex_init(&status_lock);
    mutex_tag(&status_lock, GV_LOCK_STATUS);
    snprintf(status_path, sizeof status_path, "%s", path);
    // EN: the documented --status-interval range (docs/ui.md section 4); the CLI validates the
    // EN: flag in a later stage, the module clamps defensively
    // RU: документированный диапазон --status-interval (docs/ui.md раздел 4); CLI проверит флаг на
    // RU: отдельном этапе, модуль ограничивает защитно
    interval_ms = interval_ms_arg < 100 ? 100 : interval_ms_arg > 3600000 ? 3600000 : interval_ms_arg;
    status_inited = 1;
    run_generate();
    jb_init(&status_jb);
    // EN: preallocate enough headroom for a full status record + 512-byte fatal message, so
    // EN: status_fatal_hook() from an OOM die() does not depend on realloc (docs/ui.md section 3)
    // RU: заранее выделяем запас под полную запись статуса + 512-байтное сообщение ошибки, чтобы
    // RU: status_fatal_hook() при die() из-за OOM не зависел от realloc (docs/ui.md раздел 3)
    jb_reserve(&status_jb, 131072);

    Snap s;
    snap_fill(&s);
    int active_t = 0;
    double expected = expected_tries_remaining(&active_t);
    window_start = now_sec();
    window_done = s.total_done; // EN: the rate measures this session, not the restored work | RU: rate меряет текущий запуск, не восстановленную работу
    window_reset_needed = 0;
    last_write = 0;

    mutex_lock(&status_lock);
    cur_state = ST_STARTING;
    cur_reason[0] = 0;
    cur_message[0] = 0;
    // EN: the retained version is published before the first write attempt, so it is fully defined
    // EN: even if the initial write fails (the terminal path then performs no write, but the
    // EN: snapshot state stays defined, never partially formed)
    // RU: retained-версия публикуется до первой попытки записи, поэтому она полностью определена
    // RU: даже при неудаче начальной записи (терминальный путь тогда не пишет вовсе, но состояние
    // RU: снимка остаётся определённым, никогда не частично сформированным)
    snap_retain(&s, expected, active_t);
    build_record(ST_STARTING, NULL, "", &s, expected, active_t, now_sec());
    if (status_emit()) {
        status_active = 1;
        last_write = now_sec();
    } else {
        status_disable_warn(); // EN: includes the initial write; the fatal hook must not be registered then
                               // RU: включая начальную запись; тогда фатальный хук регистрировать нельзя
    }
    mutex_unlock(&status_lock);
    return status_active;
}

void status_set_state(StatusState st, const char *reason, const char *message) {
    if (!status_inited) return;
    if (st < ST_STARTING || st > ST_FAILED) return;
    // EN: terminal states belong to status_finalize
    // RU: терминальные состояния принадлежат status_finalize
    if (st == ST_STOPPED || st == ST_COMPLETED || st == ST_FAILED) return;
    const char *r = validate_reason(reason);
    mutex_lock(&status_lock);
    // EN: documented transitions only: starting->searching, starting/stopping and
    // EN: searching->stopping, plus re-setting the current state (a reason/message refresh);
    // EN: anything else is ignored, no undocumented transition can enter the file
    // RU: только документированные переходы: starting->searching, starting->stopping и
    // RU: searching->stopping, плюс повторная установка текущего состояния (обновление
    // RU: reason/message); остальное игнорируется, недокументированный переход не попадёт в файл
    int legal = (st == cur_state) ||
                (cur_state == ST_STARTING && (st == ST_SEARCHING || st == ST_STOPPING)) ||
                (cur_state == ST_SEARCHING && st == ST_STOPPING);
    if (legal && status_active && !status_finalized) {
        cur_state = st;
        snprintf(cur_reason, sizeof cur_reason, "%s", r ? r : "");
        snprintf(cur_message, sizeof cur_message, "%s", message ? message : "");
    }
    mutex_unlock(&status_lock);
}

void status_tick(void) { status_write_cycle(0); }

void status_force(void) { status_write_cycle(1); }

void status_refresh_snapshot(void) {
    if (!status_inited) return;
    mutex_lock(&status_lock);
    int need = status_active && !status_finalized;
    mutex_unlock(&status_lock);
    if (!need) return;

    Snap s;
    snap_fill(&s);
    int active_t = 0;
    double expected = expected_tries_remaining(&active_t);

    mutex_lock(&status_lock);
    if (status_active && !status_finalized)
        snap_retain(&s, expected, active_t);
    mutex_unlock(&status_lock);
}

void status_finalize(StatusState st, const char *reason, const char *message) {
    if (!status_inited) return;
    if (st != ST_STOPPED && st != ST_COMPLETED && st != ST_FAILED) return;
    const char *r = validate_reason(reason);
    mutex_lock(&status_lock);
    if (status_finalized) { mutex_unlock(&status_lock); return; } // EN: never twice | RU: никогда дважды
    status_finalized = 1; // EN: set even when the write fails; no later writer may overwrite the file
                          // RU: ставится даже при неудачной записи; ни один последующий писатель не перезапишет файл
    if (!status_active) { mutex_unlock(&status_lock); return; }
    status_active = 0; // EN: disabled after the terminal attempt regardless of the write result
                       // RU: отключается после терминальной попытки независимо от её результата
    // EN: terminal record built exclusively from the retained snapshot published under status_lock
    // EN: by the last completed init/periodic cycle: no stat_lock, no live re-reads - safe from the
    // EN: die() hook inside any critical section. The metrics may be up to one status interval
    // EN: older than the terminal event (best effort by contract); state, reason and message come
    // EN: from the arguments, the timestamps from the current clock.
    // RU: терминальная запись строится исключительно из retained-снимка, опубликованного под
    // RU: status_lock последним завершившимся init/периодическим циклом: без stat_lock и без
    // RU: перечитывания живых данных - безопасно для хука die() внутри любой критической секции.
    // RU: Метрики могут быть до одного статусного интервала старше терминального события
    // RU: (best effort по контракту); state, reason и message берутся из аргументов,
    // RU: отметки времени - из текущих часов.
    build_record(st, r, message, &last_snap, last_expected, last_active_t, now_sec());
    if (!status_emit()) status_disable_warn();
    mutex_unlock(&status_lock);
}

void status_fatal_hook(const char *reason, const char *message) {
    // EN: only the four fatal reasons (docs/ui.md section 3.1) are valid for state=failed;
    // EN: NULL, unknown or non-fatal reasons default to "internal_error".
    // RU: для state=failed допустимы только четыре фатальные причины (docs/ui.md раздел 3.1);
    // RU: NULL, неизвестные и нефатальные причины сводятся к "internal_error".
    const char *r = "internal_error";
    if (reason && (!strcmp(reason, "gpu_error") || !strcmp(reason, "io_error") ||
                   !strcmp(reason, "usage_error") || !strcmp(reason, "internal_error")))
        r = reason;
    gv_lock_enter_fatal();
    status_finalize(ST_FAILED, r, message);
    gv_lock_leave_fatal();
}

int status_is_active(void) {
    if (!status_inited) return 0;
    mutex_lock(&status_lock);
    int a = status_active && !status_finalized;
    mutex_unlock(&status_lock);
    return a;
}

const char *status_run(void) {
    if (!run_generated) run_generate();
    return run_id;
}

void status_hit_publish(const StatusHit *hit) {
    if (!hit) return;
    // EN: the caller holds stat_lock (docs/architecture.md rule 5); pure value copies only
    // RU: вызывающий держит stat_lock (docs/architecture.md, правило 5); только копирование значений
    int moved = ring_n < STATUS_RECENT_HITS ? ring_n : STATUS_RECENT_HITS - 1;
    memmove(ring + 1, ring, (size_t)moved * sizeof ring[0]);
    ring[0] = *hit;
    if (ring_n < STATUS_RECENT_HITS) ring_n++;
}
