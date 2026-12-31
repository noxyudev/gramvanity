// EN: scheduler.h - thread-safe RangeScheduler (GV_LOCK_SCHED) coordinating heterogeneous
// EN: GPU/CPU workers with gap-free monotonic checkpoint v1 watermarks, backpressure (max_lag),
// EN: and ordered ton-24 stage-1 FIFO survivor merge with backfill support.
// RU: scheduler.h - потокобезопасный RangeScheduler (GV_LOCK_SCHED), координирующий гетерогенные
// RU: GPU/CPU-воркеры с монотонными отметками checkpoint v1 без дыр, противодавлением (max_lag)
// RU: и упорядоченным FIFO-слиянием выживших ton-24 стадии 1 с поддержкой backfill.
#ifndef SV_SCHEDULER_H
#define SV_SCHEDULER_H

#include <signal.h>
#include <stdint.h>

#include "platform.h"
#include "search.h"

enum {
    SCHED_RING_CAP      = 256,
    MAX_WORKERS         = 32,
    TON_FIFO_HIGH_WATER = (1u << 18) // EN: ~32 MB cap on buffered ton-24 survivors | RU: лимит ~32 МБ на буфер выживших ton-24
};

typedef struct {
    uint64_t base;
    uint32_t count;
    int      completed;
    int      cancelled;
    int      backfill;
    int      in_use;
    // EN: ton-24 stage 1 local survivors held until this span reaches the ring head.
    // RU: локальные выжившие ton-24 стадии 1, хранимые до выхода спана в голову кольца.
    TonCand *surv;
    uint32_t n_surv;
    // EN: Deferred hits buffered until this span reaches the ring head (strict ascending commit).
    // RU: Отложенные хиты, буферизованные до выхода спана в голову кольца (строгий порядок).
    PendingHit *hits;
    uint32_t    n_hits;
} SchedSpan;

typedef struct {
    int      index;
    uint32_t batch_n;
    uint64_t phrases;
    double   rate;
    int      power;
    int      state; // 0=init, 1=running, 2=paused, 3=stopped
} WorkerSnap;

typedef struct {
    mutex_t  mu; // EN: GV_LOCK_SCHED (lock order: sched_lock -> stat_lock)
                 // RU: GV_LOCK_SCHED (порядок: sched_lock -> stat_lock)
    cond_t   cv;

    int      ton_mode;
    int      det_enabled;
    int      n_gpu_workers;
    int      stop_alloc;
    int      targets_completed; // EN: sticky guard after mid-span all_targets_done() stops further watermark jumps
                                // RU: постоянный флаг после all_targets_done() в середине спана
    volatile sig_atomic_t stop_flag; // EN: lock-free stop flag wired to CPU backend set_cancel
                                     // RU: lock-free флаг остановки для set_cancel CPU-бэкенда
    int      exhausted;
    int      draining_s1; // EN: single-drainer guard while committing head hits outside rs->mu
                          // RU: защита одного дренирующего потока при коммите хитов вне rs->mu
    int      draining_s2;
    uint64_t max_lag; // EN: 0 = ring capacity only | RU: 0 = только ёмкость кольца

    // EN: BIP39/TG single-stage ring OR ton-24 stage-1 ring.
    // RU: одностадийное кольцо BIP39/TG ИЛИ кольцо стадии 1 ton-24.
    SchedSpan s1_ring[SCHED_RING_CAP];
    int       s1_head;
    int       s1_count;
    uint64_t  s1_watermark;

    // EN: ton-24 global FIFO survivor queue (guarded by sched_lock, never stat_lock).
    // RU: глобальная FIFO-очередь выживших ton-24 (под sched_lock, никогда не под stat_lock).
    TonCand  *ton_fifo;
    uint32_t  ton_fifo_n;
    uint32_t  ton_fifo_cap;

    // EN: ton-24 stage-2 ring (tracks survivor spans in strict FIFO index order).
    // RU: кольцо стадии 2 ton-24 (отслеживает спаны выживших в строгом порядке индексов).
    SchedSpan s2_ring[SCHED_RING_CAP];
    int       s2_head;
    int       s2_count;
    uint64_t  s2_watermark;
    int       s2_have_watermark;

    // EN: Optional autosave callback invoked after releasing sched_lock (never under lock!).
    // RU: Опциональный колбэк автосохранения, вызываемый после освобождения sched_lock.
    int       enable_autosave;

    // EN: Counters for deterministic verification.
    // RU: Счётчики для детерминированной верификации.
    uint64_t  s1_allocated;
    uint64_t  s1_committed;
    uint64_t  s2_committed;
    int       peak_in_flight;
} RangeScheduler;

void sched_init(RangeScheduler *rs, int ton_mode, int det_enabled, int n_gpu_workers,
                uint64_t max_lag, int enable_autosave);
void sched_destroy(RangeScheduler *rs);
void sched_request_stop(RangeScheduler *rs);
const volatile sig_atomic_t *sched_cancel_ptr(const RangeScheduler *rs);
int  sched_is_exhausted(RangeScheduler *rs);
int  sched_stop_requested(RangeScheduler *rs);
uint32_t sched_ton_fifo_len(RangeScheduler *rs);

// EN: Allocates the next BIP39/TG slice [base, base+*got). Returns 1 when a slice was allocated
// EN: (*slot_out holds the ring slot), 0 when stopped or range exhausted.
// RU: Выделяет следующий срез BIP39/TG [base, base+*got). 1 — срез выдан (*slot_out = слот),
// RU: 0 — остановка или диапазон исчерпан.
int sched_alloc_bip(RangeScheduler *rs, uint32_t want, int *slot_out,
                    uint64_t *base_out, uint32_t *got_out);
// EN: Marks a BIP39/TG span completed and takes ownership of `hits` (wipes and frees them).
// EN: Hits are committed via finish() strictly in ascending index order outside rs->mu once
// EN: every preceding span has completed; if all_targets_done() triggers mid-span, det.next
// EN: advances only to hit.index + 1 and stop_alloc/stop_flag are raised.
// RU: Помечает спан BIP39/TG завершённым и забирает владение `hits` (затирает и освобождает).
// RU: Хиты коммитятся через finish() строго по возрастанию индекса вне rs->mu после всех
// RU: предыдущих спанов; при all_targets_done() det.next сдвигается до hit.index + 1.
void sched_complete_bip_hits(RangeScheduler *rs, int slot, uint32_t done_count,
                             PendingHit *hits, uint32_t n_hits);
void sched_complete_bip(RangeScheduler *rs, int slot, uint32_t done_count);
void sched_cancel_bip(RangeScheduler *rs, int slot);

// EN: Allocates the next ton-24 stage-1 slice (drains backfill before fresh cursor indices).
// EN: When ton_fifo_n >= TON_FIFO_HIGH_WATER, stage-2-capable workers (is_gpu || n_gpu_workers==0)
// EN: return 0 immediately instead of blocking so they loop back and drain ton_fifo.
// RU: Выделяет следующий срез стадии 1 ton-24 (сначала backfill, потом свежие индексы).
// RU: При ton_fifo_n >= TON_FIFO_HIGH_WATER воркеры стадии 2 (is_gpu || n_gpu_workers==0)
// RU: сразу возвращают 0 вместо блокировки, чтобы вернуться и разобрать ton_fifo.
int sched_alloc_ton_s1(RangeScheduler *rs, uint32_t want, int is_gpu, int *slot_out,
                       uint64_t *base_out, uint32_t *got_out, int *backfill_out);
// EN: Takes ownership of `local_surv` (heap-allocated or NULL when n_local == 0).
// EN: Returns 0 on success, -1 on OOM while merging into ton_fifo (head span stays unpopped
// EN: and det.s1_next does not advance past unmerged survivors).
// RU: Забирает владение `local_surv` (из кучи или NULL при n_local == 0).
// RU: Возвращает 0 при успехе, -1 при OOM при слиянии в ton_fifo (голова кольца остаётся
// RU: нетронутой, и det.s1_next не сдвигается мимо неслитых выживших).
int  sched_complete_ton_s1(RangeScheduler *rs, int slot, uint32_t done_count,
                           TonCand *local_surv, uint32_t n_local);
void sched_cancel_ton_s1(RangeScheduler *rs, int slot);

// EN: Pops up to `maxn` FIFO survivors for ton-24 stage 2. When !is_gpu and GPU workers exist,
// EN: returns 0 so CPU workers avoid heavy 100k-iteration stage-2 batches.
// EN: Returns 1 when a batch was allocated, 0 when nothing is ready, -1 on OOM.
// RU: Забирает до `maxn` выживших из FIFO для стадии 2 ton-24. При !is_gpu и наличии GPU-воркеров
// RU: возвращает 0, чтобы CPU не брал тяжёлые пачки стадии 2 на 100 000 итераций.
// RU: Возвращает 1 если пакет выдан, 0 если данных нет, -1 при OOM.
int sched_alloc_ton_s2(RangeScheduler *rs, uint32_t maxn, int is_gpu, int force_partial,
                       int *slot_out, TonCand **cands_out, uint32_t *n_out);
void sched_complete_ton_s2_hits(RangeScheduler *rs, int slot, uint32_t done_count,
                                PendingHit *hits, uint32_t n_hits);
void sched_complete_ton_s2(RangeScheduler *rs, int slot, uint32_t done_count);
void sched_cancel_ton_s2(RangeScheduler *rs, int slot);

// EN: Marks ton-24 exhausted/done when all stage-1 spans, FIFO and stage-2 spans are drained.
// RU: Обновляет состояние исчерпания диапазона ton-24, когда всё дренировано.
int sched_ton_check_exhausted(RangeScheduler *rs);

#endif
