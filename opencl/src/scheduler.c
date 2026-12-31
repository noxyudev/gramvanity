// EN: scheduler.c - thread-safe RangeScheduler implementation (see scheduler.h).
// EN: Lock rule: sched_lock -> stat_lock. Never holds sched_lock across compute, I/O,
// EN: checkpoint_save() or handle_hit().
// RU: scheduler.c - потокобезопасная реализация RangeScheduler (см. scheduler.h).
// RU: Правило блокировок: sched_lock -> stat_lock. sched_lock никогда не держится во время
// RU: вычислений, I/O, checkpoint_save() или handle_hit().
#include "sv.h"
#include "platform.h"
#include "i18n.h"
#include "options.h"
#include "detsearch.h"
#include "stats.h"
#include "checkpoint.h"
#include "crypto.h"
#include "hits.h"
#include "scheduler.h"

#include <stdlib.h>
#include <string.h>

#include "third_party/monocypher/monocypher.h"

static void sched_maybe_autosave(int should_check, double saved_at) {
    if (!should_check || !det.enabled || opt.dump || opt.bench > 0) return;
    if (now_sec() - saved_at >= (double)opt.checkpoint_interval) {
        if (checkpoint_save()) checkpoint_save_warn();
    }
}

void sched_init(RangeScheduler *rs, int ton_mode, int det_enabled, int n_gpu_workers,
                uint64_t max_lag, int enable_autosave) {
    memset(rs, 0, sizeof *rs);
    mutex_init(&rs->mu);
    mutex_tag(&rs->mu, GV_LOCK_SCHED);
    cond_init(&rs->cv);
    rs->ton_mode = ton_mode;
    rs->det_enabled = det_enabled;
    rs->n_gpu_workers = n_gpu_workers;
    rs->max_lag = max_lag;
    rs->enable_autosave = enable_autosave;
    if (det_enabled) {
        mutex_lock(&stat_lock);
        rs->s1_watermark = det.s1_next;
        rs->s2_watermark = det.next;
        rs->s2_have_watermark = 1;
        mutex_unlock(&stat_lock);
    }
}

void sched_destroy(RangeScheduler *rs) {
    if (!rs) return;
    for (int i = 0; i < SCHED_RING_CAP; i++) {
        if (rs->s1_ring[i].surv) {
            crypto_wipe(rs->s1_ring[i].surv, (size_t)rs->s1_ring[i].n_surv * sizeof(TonCand));
            free(rs->s1_ring[i].surv);
            rs->s1_ring[i].surv = NULL;
        }
        if (rs->s1_ring[i].hits) {
            crypto_wipe(rs->s1_ring[i].hits, (size_t)rs->s1_ring[i].n_hits * sizeof(PendingHit));
            free(rs->s1_ring[i].hits);
            rs->s1_ring[i].hits = NULL;
        }
        if (rs->s2_ring[i].surv) {
            crypto_wipe(rs->s2_ring[i].surv, (size_t)rs->s2_ring[i].n_surv * sizeof(TonCand));
            free(rs->s2_ring[i].surv);
            rs->s2_ring[i].surv = NULL;
        }
        if (rs->s2_ring[i].hits) {
            crypto_wipe(rs->s2_ring[i].hits, (size_t)rs->s2_ring[i].n_hits * sizeof(PendingHit));
            free(rs->s2_ring[i].hits);
            rs->s2_ring[i].hits = NULL;
        }
    }
    if (rs->ton_fifo) {
        crypto_wipe(rs->ton_fifo, (size_t)rs->ton_fifo_n * sizeof(TonCand));
        free(rs->ton_fifo);
        rs->ton_fifo = NULL;
    }
    cond_destroy(&rs->cv);
    mutex_destroy(&rs->mu);
}

void sched_request_stop(RangeScheduler *rs) {
    if (!rs) return;
    __atomic_store_n(&rs->stop_flag, 1, __ATOMIC_RELEASE);
    mutex_lock(&rs->mu);
    rs->stop_alloc = 1;
    cond_broadcast(&rs->cv);
    mutex_unlock(&rs->mu);
}

const volatile sig_atomic_t *sched_cancel_ptr(const RangeScheduler *rs) {
    return rs ? &rs->stop_flag : NULL;
}

int sched_is_exhausted(RangeScheduler *rs) {
    mutex_lock(&rs->mu);
    int v = rs->exhausted;
    mutex_unlock(&rs->mu);
    return v;
}

int sched_stop_requested(RangeScheduler *rs) {
    mutex_lock(&rs->mu);
    int v = rs->stop_alloc;
    mutex_unlock(&rs->mu);
    return v;
}

uint32_t sched_ton_fifo_len(RangeScheduler *rs) {
    mutex_lock(&rs->mu);
    uint32_t v = rs->ton_fifo_n;
    mutex_unlock(&rs->mu);
    return v;
}

// ---------------------------------------------------------------- BIP39 / TG

static int s1_lag_blocked(const RangeScheduler *rs) {
    if (rs->s1_count >= SCHED_RING_CAP) return 1;
    if (rs->ton_mode && rs->ton_fifo_n >= TON_FIFO_HIGH_WATER) return 1;
    if (!rs->det_enabled || rs->max_lag == 0 || rs->s1_count == 0) return 0;
    // EN: s1_head is the oldest unfinished span; cursor - watermark measures in-flight span.
    // RU: s1_head — самый старый незавершённый спан; cursor - watermark измеряет отставание.
    uint64_t head_base = rs->s1_ring[rs->s1_head].base;
    int tail_idx = (rs->s1_head + rs->s1_count - 1) % SCHED_RING_CAP;
    uint64_t tail_end = rs->s1_ring[tail_idx].base + rs->s1_ring[tail_idx].count;
    return tail_end > head_base && (tail_end - head_base) >= rs->max_lag;
}

int sched_alloc_bip(RangeScheduler *rs, uint32_t want, int *slot_out,
                    uint64_t *base_out, uint32_t *got_out) {
    *slot_out = -1;
    *base_out = 0;
    *got_out = 0;
    if (want == 0) return 0;

    mutex_lock(&rs->mu);
    // EN: In --random mode there is no index range or checkpoint ordering; bypass s1_ring so a
    // EN: fast GPU is never stalled behind a slower worker across SCHED_RING_CAP batches.
    // RU: В режиме --random нет диапазона индексов и упорядочивания checkpoint; обходим s1_ring,
    // RU: чтобы быстрый GPU никогда не тормозился за медленным воркером на лимите SCHED_RING_CAP.
    if (!rs->det_enabled) {
        if (rs->stop_alloc || g_stop || g_ctrl_stop || rs->exhausted) {
            mutex_unlock(&rs->mu);
            return 0;
        }
        rs->s1_allocated += want;
        *slot_out = 0;
        *base_out = 0;
        *got_out = want;
        mutex_unlock(&rs->mu);
        return 1;
    }

    for (;;) {
        if (rs->stop_alloc || g_stop || g_ctrl_stop || rs->exhausted) {
            mutex_unlock(&rs->mu);
            return 0;
        }
        if (!s1_lag_blocked(rs)) break;
        cond_wait_ms(&rs->cv, &rs->mu, 100);
    }

    uint32_t got = want;
    uint64_t base = 0;
    mutex_lock(&stat_lock);
    uint64_t rem = det.has_end
                       ? (det.end > det.cursor ? det.end - det.cursor : 0)
                       : (UINT64_MAX - det.cursor);
    if (rem == 0) {
        mutex_unlock(&stat_lock);
        if (rs->s1_count == 0 && !rs->draining_s1) rs->exhausted = 1;
        cond_broadcast(&rs->cv);
        mutex_unlock(&rs->mu);
        return 0;
    }
    if ((uint64_t)got > rem) got = (uint32_t)rem;
    base = det.cursor;
    det.cursor += got;
    mutex_unlock(&stat_lock);

    int slot = (rs->s1_head + rs->s1_count) % SCHED_RING_CAP;
    SchedSpan *sp = &rs->s1_ring[slot];
    sp->base = base;
    sp->count = got;
    sp->completed = 0;
    sp->cancelled = 0;
    sp->backfill = 0;
    sp->in_use = 1;
    sp->surv = NULL;
    sp->n_surv = 0;
    sp->hits = NULL;
    sp->n_hits = 0;
    rs->s1_count++;
    rs->s1_allocated += got;
    if (rs->s1_count > rs->peak_in_flight) rs->peak_in_flight = rs->s1_count;

    *slot_out = slot;
    *base_out = base;
    *got_out = got;
    mutex_unlock(&rs->mu);
    return 1;
}

typedef struct {
    uint64_t    base;
    uint32_t    count;
    PendingHit *hits;
    uint32_t    n_hits;
} DrainedSpan;

static void wipe_free_hits(PendingHit *hits, uint32_t n_hits) {
    if (!hits) return;
    if (n_hits > 0) crypto_wipe(hits, (size_t)n_hits * sizeof(PendingHit));
    free(hits);
}

void sched_complete_bip_hits(RangeScheduler *rs, int slot, uint32_t done_count,
                             PendingHit *hits, uint32_t n_hits) {
    if (!rs->det_enabled) {
        // EN: --random mode bypasses s1_ring; process any passed hits directly outside all locks.
        // RU: Режим --random обходит s1_ring; обрабатываем переданные хиты сразу вне блокировок.
        if (hits && n_hits > 0) {
            for (uint32_t k = 0; k < n_hits; k++) {
                if (all_targets_done()) break;
                finish(hits[k].idx, hits[k].nw, hits[k].priv, hits[k].pub, hits[k].index);
            }
        }
        wipe_free_hits(hits, n_hits);
        mutex_lock(&rs->mu);
        rs->s1_committed += done_count;
        mutex_lock(&stat_lock);
        total_done += done_count;
        mutex_unlock(&stat_lock);
        mutex_unlock(&rs->mu);
        return;
    }

    int advanced_any = 0;
    double saved_at = 0;
    int do_autosave = 0;

    mutex_lock(&rs->mu);
    if (slot < 0 || slot >= SCHED_RING_CAP || !rs->s1_ring[slot].in_use) {
        mutex_unlock(&rs->mu);
        wipe_free_hits(hits, n_hits);
        return;
    }
    if (rs->targets_completed) {
        // EN: Targets already completed at an earlier index; never advance det.next past it.
        // RU: Цели уже выполнены на более раннем индексе; не сдвигаем det.next дальше.
        rs->s1_ring[slot].cancelled = 1;
        mutex_unlock(&rs->mu);
        wipe_free_hits(hits, n_hits);
        return;
    }
    rs->s1_ring[slot].hits = hits;
    rs->s1_ring[slot].n_hits = n_hits;
    rs->s1_ring[slot].completed = 1;

    mutex_lock(&stat_lock);
    total_done += done_count;
    saved_at = det.last_save;
    mutex_unlock(&stat_lock);

    if (rs->draining_s1) {
        // EN: Another worker is actively draining the head; it will pick up this span before exit.
        // RU: Другой воркер уже дренирует голову кольца и подхватит этот спан до завершения.
        mutex_unlock(&rs->mu);
        return;
    }
    rs->draining_s1 = 1;

    int stop_all = rs->targets_completed;
    for (;;) {
        DrainedSpan drained[16];
        int nd = 0;
        while (!stop_all && nd < 16 && rs->s1_count > 0) {
            SchedSpan *hd = &rs->s1_ring[rs->s1_head];
            if (!hd->completed) break;
            drained[nd].base = hd->base;
            drained[nd].count = hd->count;
            drained[nd].hits = hd->hits;
            drained[nd].n_hits = hd->n_hits;
            hd->hits = NULL;
            hd->n_hits = 0;
            hd->in_use = 0;
            hd->completed = 0;
            rs->s1_head = (rs->s1_head + 1) % SCHED_RING_CAP;
            rs->s1_count--;
            nd++;
        }
        if (nd == 0) break;

        // EN: Release rs->mu before calling finish() to obey the strict lock hierarchy.
        // RU: Отпускаем rs->mu до вызова finish(), соблюдая строгую иерархию блокировок.
        mutex_unlock(&rs->mu);

        uint64_t commit_upto = 0;
        int have_commit = 0;
        uint64_t committed_count = 0;
        for (int i = 0; i < nd; i++) {
            if (!stop_all && all_targets_done()) stop_all = 1;
            if (stop_all) {
                wipe_free_hits(drained[i].hits, drained[i].n_hits);
                continue;
            }
            if (drained[i].n_hits > 0) {
                for (uint32_t k = 0; k < drained[i].n_hits; k++) {
                    if (all_targets_done()) {
                        stop_all = 1;
                        break;
                    }
                    const PendingHit *h = &drained[i].hits[k];
                    finish(h->idx, h->nw, h->priv, h->pub, h->index);
                    if (all_targets_done()) {
                        commit_upto = h->index + 1;
                        have_commit = 1;
                        stop_all = 1;
                        break;
                    }
                }
            }
            wipe_free_hits(drained[i].hits, drained[i].n_hits);
            if (!stop_all) {
                commit_upto = drained[i].base + drained[i].count;
                have_commit = 1;
                committed_count += drained[i].count;
            }
        }

        mutex_lock(&rs->mu);
        rs->s1_committed += committed_count;
        if (have_commit && commit_upto > rs->s1_watermark) {
            rs->s1_watermark = commit_upto;
            advanced_any = 1;
            mutex_lock(&stat_lock);
            if (commit_upto > det.next) det.next = commit_upto;
            if (commit_upto > det.s1_next) det.s1_next = commit_upto;
            if (det.has_end && det.next >= det.end) rs->exhausted = 1;
            saved_at = det.last_save;
            mutex_unlock(&stat_lock);
        } else if (committed_count > 0) {
            advanced_any = 1;
        }
        if (stop_all) {
            rs->targets_completed = 1;
            rs->stop_alloc = 1;
            __atomic_store_n(&rs->stop_flag, 1, __ATOMIC_RELEASE);
            break;
        }
    }

    rs->draining_s1 = 0;
    if (!stop_all && rs->s1_count == 0 && !rs->exhausted) {
        mutex_lock(&stat_lock);
        if (det.has_end ? (det.cursor >= det.end) : (det.cursor == UINT64_MAX))
            rs->exhausted = 1;
        mutex_unlock(&stat_lock);
    }

    if (advanced_any || stop_all || rs->exhausted) cond_broadcast(&rs->cv);
    do_autosave = rs->enable_autosave && advanced_any && !stop_all;
    mutex_unlock(&rs->mu);

    sched_maybe_autosave(do_autosave, saved_at);
}

void sched_complete_bip(RangeScheduler *rs, int slot, uint32_t done_count) {
    sched_complete_bip_hits(rs, slot, done_count, NULL, 0);
}

void sched_cancel_bip(RangeScheduler *rs, int slot) {
    mutex_lock(&rs->mu);
    if (rs->det_enabled && slot >= 0 && slot < SCHED_RING_CAP &&
        rs->s1_ring[slot].in_use && !rs->s1_ring[slot].completed) {
        // EN: Leave cancelled span blocking the watermark so det.next never skips unchecked indices.
        // RU: Оставляем отменённый спан стопором, чтобы det.next не перепрыгнул непроверенные индексы.
        rs->s1_ring[slot].cancelled = 1;
    }
    cond_broadcast(&rs->cv);
    mutex_unlock(&rs->mu);
}

// ---------------------------------------------------------------- TON-24 stage 1

int sched_alloc_ton_s1(RangeScheduler *rs, uint32_t want, int is_gpu, int *slot_out,
                       uint64_t *base_out, uint32_t *got_out, int *backfill_out) {
    *slot_out = -1;
    *base_out = 0;
    *got_out = 0;
    *backfill_out = 0;
    if (want == 0) return 0;

    mutex_lock(&rs->mu);
    int can_drain_s2 = is_gpu || rs->n_gpu_workers == 0;
    // EN: In --random mode there is no index range or checkpoint ordering; bypass s1_ring so a
    // EN: fast GPU is never stalled behind a slower worker across SCHED_RING_CAP batches, while
    // EN: still respecting TON_FIFO_HIGH_WATER backpressure on the survivor queue. Stage-2-capable
    // EN: workers return 0 immediately on high-water so they drain ton_fifo instead of deadlocking.
    // RU: В режиме --random нет диапазона индексов и упорядочивания checkpoint; обходим s1_ring,
    // RU: чтобы быстрый GPU не тормозился за медленным воркером на лимите SCHED_RING_CAP, но
    // RU: сохраняем обратное давление TON_FIFO_HIGH_WATER на очереди выживших. Воркеры стадии 2
    // RU: при переполнении сразу возвращают 0, чтобы разобрать ton_fifo без взаимной блокировки.
    if (!rs->det_enabled) {
        for (;;) {
            if (rs->stop_alloc || g_stop || g_ctrl_stop || rs->exhausted) {
                mutex_unlock(&rs->mu);
                return 0;
            }
            if (rs->ton_fifo_n < TON_FIFO_HIGH_WATER) break;
            if (can_drain_s2) {
                mutex_unlock(&rs->mu);
                return 0;
            }
            cond_wait_ms(&rs->cv, &rs->mu, 100);
        }
        rs->s1_allocated += want;
        *slot_out = 0;
        *base_out = 0;
        *got_out = want;
        *backfill_out = 0;
        mutex_unlock(&rs->mu);
        return 1;
    }

    for (;;) {
        if (rs->stop_alloc || g_stop || g_ctrl_stop || rs->exhausted) {
            mutex_unlock(&rs->mu);
            return 0;
        }
        if (can_drain_s2 && rs->ton_fifo_n >= TON_FIFO_HIGH_WATER) {
            mutex_unlock(&rs->mu);
            return 0;
        }
        if (!s1_lag_blocked(rs)) break;
        cond_wait_ms(&rs->cv, &rs->mu, 100);
    }

    int is_bf = 0;
    uint32_t got = 0;
    uint64_t base = 0;
    mutex_lock(&stat_lock);
    if (det.backfill_end > det.backfill_base) {
        is_bf = 1;
        base = det.backfill_base;
        uint64_t rem = det.backfill_end - det.backfill_base;
        got = rem > (uint64_t)want ? want : (uint32_t)rem;
        det.backfill_base += got;
    } else {
        uint64_t rem = det.has_end
                           ? (det.end > det.cursor ? det.end - det.cursor : 0)
                           : (UINT64_MAX - det.cursor);
        if (rem == 0) {
            mutex_unlock(&stat_lock);
            mutex_unlock(&rs->mu);
            return 0;
        }
        got = rem > (uint64_t)want ? want : (uint32_t)rem;
        base = det.cursor;
        det.cursor += got;
    }
    mutex_unlock(&stat_lock);

    int slot = (rs->s1_head + rs->s1_count) % SCHED_RING_CAP;
    SchedSpan *sp = &rs->s1_ring[slot];
    sp->base = base;
    sp->count = got;
    sp->completed = 0;
    sp->cancelled = 0;
    sp->backfill = is_bf;
    sp->in_use = 1;
    sp->surv = NULL;
    sp->n_surv = 0;
    sp->hits = NULL;
    sp->n_hits = 0;
    rs->s1_count++;
    rs->s1_allocated += got;
    if (rs->s1_count > rs->peak_in_flight) rs->peak_in_flight = rs->s1_count;

    *slot_out = slot;
    *base_out = base;
    *got_out = got;
    *backfill_out = is_bf;
    mutex_unlock(&rs->mu);
    return 1;
}

static int fifo_append_locked(RangeScheduler *rs, const TonCand *items, uint32_t n) {
    if (!n) return 0;
    if (rs->ton_fifo_n + n > rs->ton_fifo_cap) {
        uint32_t ncap = rs->ton_fifo_cap ? rs->ton_fifo_cap * 2 : 32768;
        while (ncap < rs->ton_fifo_n + n) ncap *= 2;
        TonCand *p = malloc((size_t)ncap * sizeof(TonCand));
        if (!p) return -1;
        if (rs->ton_fifo && rs->ton_fifo_n > 0)
            memcpy(p, rs->ton_fifo, (size_t)rs->ton_fifo_n * sizeof(TonCand));
        if (rs->ton_fifo) {
            crypto_wipe(rs->ton_fifo, (size_t)rs->ton_fifo_n * sizeof(TonCand));
            free(rs->ton_fifo);
        }
        rs->ton_fifo = p;
        rs->ton_fifo_cap = ncap;
    }
    memcpy(rs->ton_fifo + rs->ton_fifo_n, items, (size_t)n * sizeof(TonCand));
    rs->ton_fifo_n += n;
    return 0;
}

int sched_complete_ton_s1(RangeScheduler *rs, int slot, uint32_t done_count,
                          TonCand *local_surv, uint32_t n_local) {
    int advanced = 0;
    int non_bf_advanced = 0;
    int merge_err = 0;
    double saved_at = 0;
    int do_autosave = 0;

    mutex_lock(&rs->mu);
    if (!rs->det_enabled) {
        if (local_surv && n_local > 0) {
            if (fifo_append_locked(rs, local_surv, n_local) != 0)
                merge_err = -1;
        }
        if (local_surv) {
            crypto_wipe(local_surv, (size_t)n_local * sizeof(TonCand));
            free(local_surv);
        }
        if (!merge_err) rs->s1_committed += done_count;
        cond_broadcast(&rs->cv);
        mutex_unlock(&rs->mu);
        return merge_err;
    }
    if (slot < 0 || slot >= SCHED_RING_CAP || !rs->s1_ring[slot].in_use) {
        if (local_surv) {
            crypto_wipe(local_surv, (size_t)n_local * sizeof(TonCand));
            free(local_surv);
        }
        mutex_unlock(&rs->mu);
        return 0;
    }
    rs->s1_ring[slot].surv = local_surv;
    rs->s1_ring[slot].n_surv = n_local;
    rs->s1_ring[slot].completed = 1;

    uint64_t new_s1 = rs->s1_watermark;
    while (rs->s1_count > 0) {
        SchedSpan *hd = &rs->s1_ring[rs->s1_head];
        if (!hd->completed) break;
        if (hd->surv && hd->n_surv > 0) {
            if (fifo_append_locked(rs, hd->surv, hd->n_surv) != 0) {
                // EN: Leave hd in place (completed=1, surv intact) so sched_destroy wipes it
                // EN: and det.s1_next never advances past unmerged survivors.
                // RU: Оставляем голову кольца нетронутой (sched_destroy затрёт surv,
                // RU: а det.s1_next не сдвинется мимо неслитых выживших).
                merge_err = -1;
                break;
            }
            crypto_wipe(hd->surv, (size_t)hd->n_surv * sizeof(TonCand));
            free(hd->surv);
        }
        hd->surv = NULL;
        hd->n_surv = 0;
        if (!hd->backfill && hd->base + hd->count > new_s1) {
            new_s1 = hd->base + hd->count;
            non_bf_advanced = 1;
        }
        rs->s1_committed += hd->count;
        hd->in_use = 0;
        hd->completed = 0;
        rs->s1_head = (rs->s1_head + 1) % SCHED_RING_CAP;
        rs->s1_count--;
        advanced = 1;
    }
    rs->s1_watermark = new_s1;

    mutex_lock(&stat_lock);
    if (non_bf_advanced && new_s1 > det.s1_next)
        det.s1_next = new_s1;
    saved_at = det.last_save;
    mutex_unlock(&stat_lock);

    if (advanced || merge_err) cond_broadcast(&rs->cv);
    do_autosave = rs->enable_autosave && non_bf_advanced && !merge_err;
    mutex_unlock(&rs->mu);

    sched_maybe_autosave(do_autosave, saved_at);
    return merge_err;
}

void sched_cancel_ton_s1(RangeScheduler *rs, int slot) {
    mutex_lock(&rs->mu);
    if (!rs->det_enabled) {
        cond_broadcast(&rs->cv);
        mutex_unlock(&rs->mu);
        return;
    }
    if (slot >= 0 && slot < SCHED_RING_CAP && rs->s1_ring[slot].in_use && !rs->s1_ring[slot].completed) {
        SchedSpan *sp = &rs->s1_ring[slot];
        sp->cancelled = 1;
        if (sp->backfill && rs->det_enabled) {
            // EN: Only rewind backfill_base when no later backfill span in the ring completed.
            // RU: Откатываем backfill_base только если ни один более поздний backfill-спан не завершён.
            int higher_done = 0;
            for (int k = 0; k < rs->s1_count; k++) {
                int idx = (rs->s1_head + k) % SCHED_RING_CAP;
                const SchedSpan *o = &rs->s1_ring[idx];
                if (o->in_use && o->backfill && o->completed && o->base > sp->base) {
                    higher_done = 1;
                    break;
                }
            }
            if (!higher_done) {
                mutex_lock(&stat_lock);
                if (sp->base < det.backfill_base) det.backfill_base = sp->base;
                mutex_unlock(&stat_lock);
            }
        }
    }
    cond_broadcast(&rs->cv);
    mutex_unlock(&rs->mu);
}

// ---------------------------------------------------------------- TON-24 stage 2

int sched_alloc_ton_s2(RangeScheduler *rs, uint32_t maxn, int is_gpu, int force_partial,
                       int *slot_out, TonCand **cands_out, uint32_t *n_out) {
    *slot_out = -1;
    *cands_out = NULL;
    *n_out = 0;
    if (maxn == 0) return 0;

    mutex_lock(&rs->mu);
    // EN: When at least one GPU worker exists, CPU skips heavy 100k-iteration stage-2 batches.
    // RU: Если есть хотя бы один GPU-воркер, CPU не берёт тяжёлые пачки стадии 2 (100k итераций).
    if (!is_gpu && rs->n_gpu_workers > 0) {
        mutex_unlock(&rs->mu);
        return 0;
    }
    if ((rs->det_enabled && rs->s2_count >= SCHED_RING_CAP) || rs->ton_fifo_n == 0) {
        mutex_unlock(&rs->mu);
        return 0;
    }
    if (!force_partial && rs->ton_fifo_n < maxn) {
        // EN: Allow draining when stage-1 range is already exhausted.
        // RU: Разрешаем досрочный сброс, когда диапазон стадии 1 уже исчерпан.
        int s1_done = 0;
        if (rs->det_enabled && rs->s1_count == 0) {
            mutex_lock(&stat_lock);
            s1_done = (det.backfill_end <= det.backfill_base) &&
                      (det.has_end ? (det.cursor >= det.end) : (det.cursor == UINT64_MAX));
            mutex_unlock(&stat_lock);
        }
        if (!s1_done) {
            mutex_unlock(&rs->mu);
            return 0;
        }
    }

    uint32_t take = rs->ton_fifo_n < maxn ? rs->ton_fifo_n : maxn;
    TonCand *buf = malloc((size_t)take * sizeof(TonCand));
    if (!buf) {
        mutex_unlock(&rs->mu);
        return -1;
    }
    uint32_t prev_n = rs->ton_fifo_n;
    memcpy(buf, rs->ton_fifo, (size_t)take * sizeof(TonCand));
    uint64_t upto = rs->det_enabled ? (buf[take - 1].index + 1) : 0;
    uint32_t rem = rs->ton_fifo_n - take;
    if (rem > 0) memmove(rs->ton_fifo, rs->ton_fifo + take, (size_t)rem * sizeof(TonCand));
    crypto_wipe(rs->ton_fifo + rem, (size_t)take * sizeof(TonCand));
    rs->ton_fifo_n = rem;
    if (prev_n >= TON_FIFO_HIGH_WATER && rs->ton_fifo_n < TON_FIFO_HIGH_WATER)
        cond_broadcast(&rs->cv);

    if (!rs->det_enabled) {
        *slot_out = 0;
        *cands_out = buf;
        *n_out = take;
        mutex_unlock(&rs->mu);
        return 1;
    }

    int slot = (rs->s2_head + rs->s2_count) % SCHED_RING_CAP;
    SchedSpan *sp = &rs->s2_ring[slot];
    sp->base = upto; // EN: stores exclusive upper index (last_index + 1) | RU: хранит верхнюю границу (last_index + 1)
    sp->count = take;
    sp->completed = 0;
    sp->cancelled = 0;
    sp->backfill = 0;
    sp->in_use = 1;
    sp->surv = NULL;
    sp->n_surv = 0;
    sp->hits = NULL;
    sp->n_hits = 0;
    rs->s2_count++;

    *slot_out = slot;
    *cands_out = buf;
    *n_out = take;
    mutex_unlock(&rs->mu);
    return 1;
}

void sched_complete_ton_s2_hits(RangeScheduler *rs, int slot, uint32_t done_count,
                                PendingHit *hits, uint32_t n_hits) {
    if (!rs->det_enabled) {
        if (hits && n_hits > 0) {
            for (uint32_t k = 0; k < n_hits; k++) {
                if (all_targets_done()) break;
                finish(hits[k].idx, hits[k].nw, hits[k].priv, hits[k].pub, hits[k].index);
            }
        }
        wipe_free_hits(hits, n_hits);
        mutex_lock(&rs->mu);
        rs->s2_committed += done_count;
        mutex_lock(&stat_lock);
        total_done += done_count;
        mutex_unlock(&stat_lock);
        cond_broadcast(&rs->cv);
        mutex_unlock(&rs->mu);
        return;
    }

    int advanced_any = 0;
    double saved_at = 0;
    int do_autosave = 0;

    mutex_lock(&rs->mu);
    if (slot < 0 || slot >= SCHED_RING_CAP || !rs->s2_ring[slot].in_use) {
        mutex_unlock(&rs->mu);
        wipe_free_hits(hits, n_hits);
        return;
    }
    if (rs->targets_completed) {
        // EN: Note: keep targets_completed distinct from stop_alloc so workers_stop_and_join()
        // EN: ton-24 flush still drains survivors while stop_alloc == 1.
        // RU: targets_completed отделён от stop_alloc, чтобы сброс выживших ton-24 работал.
        rs->s2_ring[slot].cancelled = 1;
        mutex_unlock(&rs->mu);
        wipe_free_hits(hits, n_hits);
        return;
    }
    rs->s2_ring[slot].hits = hits;
    rs->s2_ring[slot].n_hits = n_hits;
    rs->s2_ring[slot].completed = 1;

    mutex_lock(&stat_lock);
    total_done += done_count;
    saved_at = det.last_save;
    mutex_unlock(&stat_lock);

    if (rs->draining_s2) {
        mutex_unlock(&rs->mu);
        return;
    }
    rs->draining_s2 = 1;

    int stop_all = rs->targets_completed;
    for (;;) {
        DrainedSpan drained[16];
        int nd = 0;
        while (!stop_all && nd < 16 && rs->s2_count > 0) {
            SchedSpan *hd = &rs->s2_ring[rs->s2_head];
            if (!hd->completed) break;
            drained[nd].base = hd->base;
            drained[nd].count = hd->count;
            drained[nd].hits = hd->hits;
            drained[nd].n_hits = hd->n_hits;
            hd->hits = NULL;
            hd->n_hits = 0;
            hd->in_use = 0;
            hd->completed = 0;
            rs->s2_head = (rs->s2_head + 1) % SCHED_RING_CAP;
            rs->s2_count--;
            nd++;
        }
        if (nd == 0) break;

        mutex_unlock(&rs->mu);

        uint64_t commit_upto = 0;
        int have_commit = 0;
        uint64_t committed_count = 0;
        for (int i = 0; i < nd; i++) {
            if (!stop_all && all_targets_done()) stop_all = 1;
            if (stop_all) {
                wipe_free_hits(drained[i].hits, drained[i].n_hits);
                continue;
            }
            if (drained[i].n_hits > 0) {
                for (uint32_t k = 0; k < drained[i].n_hits; k++) {
                    if (all_targets_done()) {
                        stop_all = 1;
                        break;
                    }
                    const PendingHit *h = &drained[i].hits[k];
                    finish(h->idx, h->nw, h->priv, h->pub, h->index);
                    if (all_targets_done()) {
                        commit_upto = h->index + 1;
                        have_commit = 1;
                        stop_all = 1;
                        break;
                    }
                }
            }
            wipe_free_hits(drained[i].hits, drained[i].n_hits);
            if (!stop_all) {
                commit_upto = drained[i].base;
                have_commit = 1;
                committed_count += drained[i].count;
            }
        }

        mutex_lock(&rs->mu);
        rs->s2_committed += committed_count;
        if (have_commit && commit_upto > rs->s2_watermark) {
            rs->s2_watermark = commit_upto;
            advanced_any = 1;
            mutex_lock(&stat_lock);
            if (commit_upto > det.next) det.next = commit_upto;
            saved_at = det.last_save;
            mutex_unlock(&stat_lock);
        } else if (committed_count > 0) {
            advanced_any = 1;
        }
        if (stop_all) {
            rs->targets_completed = 1;
            rs->stop_alloc = 1;
            __atomic_store_n(&rs->stop_flag, 1, __ATOMIC_RELEASE);
            break;
        }
    }

    rs->draining_s2 = 0;
    if (advanced_any || stop_all) cond_broadcast(&rs->cv);
    do_autosave = rs->enable_autosave && advanced_any && !stop_all;
    mutex_unlock(&rs->mu);

    sched_maybe_autosave(do_autosave, saved_at);
}

void sched_complete_ton_s2(RangeScheduler *rs, int slot, uint32_t done_count) {
    sched_complete_ton_s2_hits(rs, slot, done_count, NULL, 0);
}

void sched_cancel_ton_s2(RangeScheduler *rs, int slot) {
    mutex_lock(&rs->mu);
    if (rs->det_enabled && slot >= 0 && slot < SCHED_RING_CAP && rs->s2_ring[slot].in_use && !rs->s2_ring[slot].completed) {
        rs->s2_ring[slot].cancelled = 1;
    }
    cond_broadcast(&rs->cv);
    mutex_unlock(&rs->mu);
}

int sched_ton_check_exhausted(RangeScheduler *rs) {
    mutex_lock(&rs->mu);
    int done = 0;
    if (rs->det_enabled && !rs->stop_alloc && !rs->targets_completed &&
        rs->s1_count == 0 && rs->ton_fifo_n == 0 &&
        rs->s2_count == 0 && !rs->draining_s2) {
        mutex_lock(&stat_lock);
        int no_more_s1 = (det.backfill_end <= det.backfill_base) &&
                         (det.has_end ? (det.cursor >= det.end) : (det.cursor == UINT64_MAX));
        if (no_more_s1) {
            if (det.has_end) det.next = det.s1_next = det.end;
            rs->exhausted = 1;
            done = 1;
        }
        mutex_unlock(&stat_lock);
    }
    mutex_unlock(&rs->mu);
    return done;
}
