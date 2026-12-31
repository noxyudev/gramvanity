// EN: search.c - the candidate pipelines and the range bookkeeping (see search.h). The BIP39 pipeline
// EN: derives everything in one GPU pass; the TON pipeline keeps only the ~1/256 stage-1 survivors of
// EN: each batch and runs the expensive 100000-iteration PBKDF2 on them in stage 2.
// RU: search.c - конвейеры кандидатов и учёт диапазона (см. search.h). Конвейер BIP39 выводит всё
// RU: за один проход GPU; конвейер TON оставляет только ~1/256 выживших стадии 1 из каждого пакета
// RU: и запускает для них дорогой PBKDF2 на 100000 итераций на стадии 2.
#include "sv.h"
#include "platform.h"
#include "i18n.h"
#include "options.h"
#include "crypto.h"
#include "detsearch.h"
#include "backend.h"
#include "stats.h"
#include "checkpoint.h"
#include "hits.h"
#include "worker_pool.h"
#include "search.h"

#include <stdlib.h>
#include <string.h>

#include "third_party/monocypher/monocypher.h"

static const ComputeBackend *s_be;
static ComputeContext *s_ctx;

void search_set_context(const ComputeBackend *be, ComputeContext *ctx) {
    s_be = be;
    s_ctx = ctx;
}

// ---------------------------------------------------------------- BIP39 pipeline

void bip_prep_fn(void *p, int tid, int nt) {
    BipBatch *b = (BipBatch *)p;
    int idx[24];
    char phrase[256];
    for (uint32_t i = (uint32_t)tid; i < b->n; i += (uint32_t)nt) {
        if (det.enabled) det_entropy(b->base + i, b->ent + (size_t)i * b->entlen, (size_t)b->entlen);
        bip39_indices(b->ent + (size_t)i * b->entlen, b->entlen, idx);
        size_t l = phrase_bytes(idx, b->nw, phrase);
        key_block((const uint8_t *)phrase, l, b->keys + (size_t)i * 16);
        crypto_wipe(phrase, sizeof phrase);
        crypto_wipe(idx, sizeof idx);
    }
}

void words_to_bytes(const uint64_t *w, int nwords, uint8_t *out) {
    for (int j = 0; j < nwords; j++)
        for (int k = 0; k < 8; k++) out[j * 8 + k] = (uint8_t)(w[j] >> (56 - 8 * k));
}

typedef struct {
    const uint8_t *pub;
    uint32_t n;
    uint8_t *flags;
    const TargetSnapshot *snap;
} MatchScanCtx;

static void match_scan_fn(void *p, int tid, int nt) {
    MatchScanCtx *m = (MatchScanCtx *)p;
    for (uint32_t i = (uint32_t)tid; i < m->n; i += (uint32_t)nt) {
        if (candidate_matches_pub_snap(m->pub + (size_t)i * 32, m->snap))
            m->flags[i] = 1;
    }
}

void bip_post_fn(void *p, int tid, int nt) {
    BipBatch *b = (BipBatch *)p;
    int idx[24];
    uint8_t priv[32];
    for (uint32_t i = (uint32_t)tid; i < b->n; i += (uint32_t)nt) {
        bip39_indices(b->ent + (size_t)i * b->entlen, b->entlen, idx);
        words_to_bytes(b->priv + (size_t)i * 4, 4, priv);
        finish(idx, b->nw, priv, b->pub + (size_t)i * 32, b->base + i);
    }
}

// EN: Checks a completed BIP39 batch in parallel, then processes hits strictly in ascending
// EN: index order so deterministic runs pick the lowest matching index regardless of thread timing.
// RU: Проверяет готовый пакет BIP39 параллельно, а совпадения обрабатывает строго по возрастанию
// RU: индекса, чтобы детерминированный запуск всегда выбирал наименьший подходящий индекс.
void bip_process_hits(BipBatch *b, int threads) {
    int idx[24];
    uint8_t priv[32];
    if (opt.dump) {
        for (uint32_t i = 0; i < b->n; i++) {
            mutex_lock(&stat_lock);
            int full = (dumped >= opt.dump);
            mutex_unlock(&stat_lock);
            if (full) break;
            bip39_indices(b->ent + (size_t)i * b->entlen, b->entlen, idx);
            words_to_bytes(b->priv + (size_t)i * 4, 4, priv);
            finish(idx, b->nw, priv, b->pub + (size_t)i * 32, b->base + i);
        }
        crypto_wipe(priv, sizeof priv);
        crypto_wipe(idx, sizeof idx);
        return;
    }
    if (!b->n) return;
    TargetSnapshot *snap = target_snap_acquire();
    if ((snap && snap->n_targets <= 0) || (!snap && !n_targets)) {
        target_snap_release(snap);
        return;
    }
    uint8_t *flags = calloc(b->n, 1);
    if (!flags) {
        target_snap_release(snap);
        die(tr("out of memory", "не хватает памяти"));
    }
    MatchScanCtx ms = { b->pub, b->n, flags, snap };
    hostpool_run_default(threads, match_scan_fn, &ms);
    target_snap_release(snap);
    for (uint32_t i = 0; i < b->n; i++) {
        if (!flags[i]) continue;
        if (all_targets_done()) break;
        bip39_indices(b->ent + (size_t)i * b->entlen, b->entlen, idx);
        words_to_bytes(b->priv + (size_t)i * 4, 4, priv);
        finish(idx, b->nw, priv, b->pub + (size_t)i * 32, b->base + i);
    }
    crypto_wipe(priv, sizeof priv);
    crypto_wipe(idx, sizeof idx);
    free(flags);
}

int bip_collect_hits(BipBatch *b, int threads, PendingHit **out_hits, uint32_t *out_n) {
    *out_hits = NULL;
    *out_n = 0;
    if (!b || !b->n) return 0;
    if (opt.dump || !det.enabled) {
        bip_process_hits(b, threads);
        return 0;
    }
    TargetSnapshot *snap = target_snap_acquire();
    if ((snap && snap->n_targets <= 0) || (!snap && !n_targets)) {
        target_snap_release(snap);
        return 0;
    }
    uint8_t *flags = calloc(b->n, 1);
    if (!flags) {
        target_snap_release(snap);
        return -1;
    }
    MatchScanCtx ms = { b->pub, b->n, flags, snap };
    hostpool_run_default(threads, match_scan_fn, &ms);
    target_snap_release(snap);
    uint32_t nh = 0;
    for (uint32_t i = 0; i < b->n; i++)
        if (flags[i]) nh++;
    if (nh == 0) {
        free(flags);
        return 0;
    }
    PendingHit *hits = calloc(nh, sizeof *hits);
    if (!hits) {
        free(flags);
        return -1;
    }
    uint32_t k = 0;
    for (uint32_t i = 0; i < b->n; i++) {
        if (!flags[i]) continue;
        PendingHit *h = &hits[k++];
        h->index = b->base + i;
        h->nw = b->nw;
        bip39_indices(b->ent + (size_t)i * b->entlen, b->entlen, h->idx);
        words_to_bytes(b->priv + (size_t)i * 4, 4, h->priv);
        memcpy(h->pub, b->pub + (size_t)i * 32, 32);
    }
    free(flags);
    *out_hits = hits;
    *out_n = nh;
    return 0;
}

BipBatch *bip_new_ex(const ComputeBackend *be, ComputeContext *ctx, uint32_t n, uint64_t base,
                     char *err_out, size_t err_cap) {
    if (err_out && err_cap) err_out[0] = 0;
    BipBatch *b = calloc(1, sizeof *b);
    if (!b) {
        if (err_out && err_cap) snprintf(err_out, err_cap, "%s", tr("out of memory", "не хватает памяти"));
        return NULL;
    }
    b->n = n;
    b->base = base;
    b->entlen = (opt.mode == BIP12 || opt.mode == TG) ? 16 : 32;
    b->nw = (opt.mode == BIP12 || opt.mode == TG) ? 12 : 24;
    b->ent = malloc((size_t)n * b->entlen);
    b->keys = malloc((size_t)n * 128);
    b->priv = malloc((size_t)n * 32);
    b->pub = malloc((size_t)n * 32);
    if (!b->ent || !b->keys || !b->priv || !b->pub) {
        bip_free_ex(be, ctx, b);
        if (err_out && err_cap) snprintf(err_out, err_cap, "%s", tr("out of memory", "не хватает памяти"));
        return NULL;
    }
    if (!det.enabled) random_bytes(b->ent, (size_t)n * b->entlen);
    hostpool_run_default(opt.threads, bip_prep_fn, b);
    if (be->job_submit(ctx, &b->job, b->keys, n, SALT_KIND_MNEMONIC, 2048, 1, 0, b->priv, b->pub) != 0) {
        bip_free_ex(be, ctx, b);
        if (err_out && err_cap)
            snprintf(err_out, err_cap, "%s", tr("compute job submission failed", "не удалось отправить вычислительное задание"));
        return NULL;
    }
    return b;
}

BipBatch *bip_new(uint32_t n, uint64_t base) {
    char err[256] = "";
    BipBatch *b = bip_new_ex(s_be, s_ctx, n, base, err, sizeof err);
    if (!b) die_reason("gpu_error", "%s", err[0] ? err : tr("compute job submission failed", "не удалось отправить вычислительное задание"));
    return b;
}

void bip_free_ex(const ComputeBackend *be, ComputeContext *ctx, BipBatch *b) {
    if (!b) return;
    if (b->job && be && ctx) be->job_release(ctx, b->job);
    if (b->ent)  { crypto_wipe(b->ent,  (size_t)b->n * b->entlen); free(b->ent); }
    if (b->keys) { crypto_wipe(b->keys, (size_t)b->n * 128);       free(b->keys); }
    if (b->priv) { crypto_wipe(b->priv, (size_t)b->n * 32);        free(b->priv); }
    free(b->pub);
    free(b);
}

void bip_free(BipBatch *b) {
    bip_free_ex(s_be, s_ctx, b);
}

// ---------------------------------------------------------------- TON pipeline

void ton_prep_fn(void *p, int tid, int nt) {
    TonBatch *b = (TonBatch *)p;
    char phrase[256];
    for (uint32_t i = (uint32_t)tid; i < b->n; i += (uint32_t)nt) {
        TonCand *c = &b->cand[i];
        uint8_t r[33];
        if (det.enabled) det_entropy(b->base + i, r, 33);
        else memcpy(r, b->rnd + (size_t)i * 33, 33);
        indices11(r, 24, c->idx);
        crypto_wipe(r, sizeof r);
        c->index = b->base + i;
        size_t l = phrase_bytes(c->idx, 24, phrase);
        ton_entropy(phrase, l, c->ent);
        key_block(c->ent, 64, b->keys + (size_t)i * 16);
        crypto_wipe(phrase, sizeof phrase);
    }
}

TonCand *survivors;
uint32_t n_surv, cap_surv;

void ton_post_fn(void *p, int tid, int nt) {
    TonBatch *b = (TonBatch *)p;
    uint8_t priv[32];
    for (uint32_t i = (uint32_t)tid; i < b->n; i += (uint32_t)nt) {
        words_to_bytes(b->out + (size_t)i * 4, 4, priv);
        finish(b->cand[i].idx, 24, priv, b->pub + (size_t)i * 32, b->cand[i].index);
    }
}

void ton_process_hits(TonBatch *b, int threads) {
    uint8_t priv[32];
    if (opt.dump) {
        for (uint32_t i = 0; i < b->n; i++) {
            mutex_lock(&stat_lock);
            int full = (dumped >= opt.dump);
            mutex_unlock(&stat_lock);
            if (full) break;
            words_to_bytes(b->out + (size_t)i * 4, 4, priv);
            finish(b->cand[i].idx, 24, priv, b->pub + (size_t)i * 32, b->cand[i].index);
        }
        crypto_wipe(priv, sizeof priv);
        return;
    }
    if (!b->n) return;
    TargetSnapshot *snap = target_snap_acquire();
    if ((snap && snap->n_targets <= 0) || (!snap && !n_targets)) {
        target_snap_release(snap);
        return;
    }
    uint8_t *flags = calloc(b->n, 1);
    if (!flags) {
        target_snap_release(snap);
        die(tr("out of memory", "не хватает памяти"));
    }
    MatchScanCtx ms = { b->pub, b->n, flags, snap };
    hostpool_run_default(threads, match_scan_fn, &ms);
    target_snap_release(snap);
    for (uint32_t i = 0; i < b->n; i++) {
        if (!flags[i]) continue;
        if (all_targets_done()) break;
        words_to_bytes(b->out + (size_t)i * 4, 4, priv);
        finish(b->cand[i].idx, 24, priv, b->pub + (size_t)i * 32, b->cand[i].index);
    }
    crypto_wipe(priv, sizeof priv);
    free(flags);
}

int ton_collect_hits(TonBatch *b, int threads, PendingHit **out_hits, uint32_t *out_n) {
    *out_hits = NULL;
    *out_n = 0;
    if (!b || !b->n) return 0;
    if (opt.dump || !det.enabled) {
        ton_process_hits(b, threads);
        return 0;
    }
    TargetSnapshot *snap = target_snap_acquire();
    if ((snap && snap->n_targets <= 0) || (!snap && !n_targets)) {
        target_snap_release(snap);
        return 0;
    }
    uint8_t *flags = calloc(b->n, 1);
    if (!flags) {
        target_snap_release(snap);
        return -1;
    }
    MatchScanCtx ms = { b->pub, b->n, flags, snap };
    hostpool_run_default(threads, match_scan_fn, &ms);
    target_snap_release(snap);
    uint32_t nh = 0;
    for (uint32_t i = 0; i < b->n; i++)
        if (flags[i]) nh++;
    if (nh == 0) {
        free(flags);
        return 0;
    }
    PendingHit *hits = calloc(nh, sizeof *hits);
    if (!hits) {
        free(flags);
        return -1;
    }
    uint32_t k = 0;
    for (uint32_t i = 0; i < b->n; i++) {
        if (!flags[i]) continue;
        PendingHit *h = &hits[k++];
        h->index = b->cand[i].index;
        h->nw = 24;
        memcpy(h->idx, b->cand[i].idx, sizeof h->idx);
        words_to_bytes(b->out + (size_t)i * 4, 4, h->priv);
        memcpy(h->pub, b->pub + (size_t)i * 32, 32);
    }
    free(flags);
    *out_hits = hits;
    *out_n = nh;
    return 0;
}

void det_commit(uint64_t upto); // range bookkeeping, defined below

void ton_flush(uint32_t maxn) {
    if (!n_surv) return;
    uint32_t s2n = n_surv < maxn ? n_surv : maxn;
    TonBatch s2 = {0};
    s2.n = s2n;
    s2.cand = survivors;
    s2.keys = malloc((size_t)s2n * 128);
    s2.out = malloc((size_t)s2n * 32);
    s2.pub = malloc((size_t)s2n * 32);
    if (!s2.keys || !s2.out || !s2.pub) die(tr("out of memory", "не хватает памяти"));
    for (uint32_t i = 0; i < s2n; i++) key_block(survivors[i].ent, 64, s2.keys + (size_t)i * 16);
    ComputeJob *j = NULL;
    if (s_be->job_submit(s_ctx, &j, s2.keys, s2n, SALT_KIND_TON_DEFAULT, TON_ITERS, 0, 4, s2.out, s2.pub) != 0)
        die_reason("gpu_error", tr("compute job submission failed", "не удалось отправить вычислительное задание"));
    int wrc = s_be->job_wait(s_ctx, j, NULL);
    s_be->job_release(s_ctx, j);
    if (wrc == GV_JOB_CANCELLED) {
        crypto_wipe(s2.keys, (size_t)s2n * 128);
        crypto_wipe(s2.out, (size_t)s2n * 32);
        free(s2.keys); free(s2.out); free(s2.pub);
        return;
    }
    if (wrc != 0)
        die_reason("gpu_error", tr("compute job wait failed", "ошибка ожидания вычислительного задания"));
    ton_process_hits(&s2, opt.threads);
    mutex_lock(&stat_lock);
    total_done += s2.n;
    mutex_unlock(&stat_lock);
    det_commit(survivors[s2n - 1].index + 1);
    uint32_t rem = n_surv - s2n;
    if (rem > 0) memmove(survivors, survivors + s2n, (size_t)rem * sizeof(TonCand));
    crypto_wipe(survivors + rem, (size_t)s2n * sizeof(TonCand));
    n_surv = rem;
    crypto_wipe(s2.keys, (size_t)s2n * 128);
    crypto_wipe(s2.out, (size_t)s2n * 32);
    free(s2.keys); free(s2.out); free(s2.pub);
}

// ---------------------------------------------------------------- range bookkeeping

uint64_t det_alloc(uint32_t want, uint32_t *got) {
    *got = want;
    if (!det.enabled) return 0;
    uint64_t rem, base;
    mutex_lock(&stat_lock);
    if (det.has_end) rem = det.end > det.cursor ? det.end - det.cursor : 0;
    else rem = UINT64_MAX - det.cursor; // EN: unlimited: covers every index except the very last one
                                        // RU: без ограничения: покрывает все индексы, кроме самого последнего
    if (rem == 0) {
        mutex_unlock(&stat_lock);
        *got = 0;
        return 0;
    }
    if ((uint64_t)want > rem) *got = (uint32_t)rem;
    base = det.cursor;
    det.cursor += *got;
    mutex_unlock(&stat_lock);
    return base;
}

void det_commit_s1(uint64_t upto) {
    if (!det.enabled || opt.dump || opt.bench > 0) return;
    // EN: Update det.s1_next and read det.last_save under stat_lock (closing F2: the Windows
    // EN: console-close handler reads det.s1_next in capture_view() under stat_lock), then
    // EN: release stat_lock before calling checkpoint_save() (checkpoint_lock -> stat_lock).
    // RU: Обновляем det.s1_next и читаем det.last_save под stat_lock (закрываем F2: обработчик
    // RU: закрытия консоли Windows читает det.s1_next в capture_view() под stat_lock), затем
    // RU: отпускаем stat_lock до вызова checkpoint_save() (checkpoint_lock -> stat_lock).
    mutex_lock(&stat_lock);
    if (upto > det.s1_next) det.s1_next = upto;
    double saved_at = det.last_save;
    mutex_unlock(&stat_lock);
    if (now_sec() - saved_at >= (double)opt.checkpoint_interval) {
        if (checkpoint_save()) checkpoint_save_warn(); // EN: a failed autosave must be visible | RU: неудавшееся автосохранение должно быть видно
    }
}

void det_commit(uint64_t upto) {
    if (!det.enabled || opt.dump || opt.bench > 0) return;
    // EN: Same F2 synchronization as det_commit_s1: release stat_lock before checkpoint_save().
    // RU: Та же синхронизация F2, что в det_commit_s1: отпускаем stat_lock до checkpoint_save().
    mutex_lock(&stat_lock);
    if (upto > det.next) det.next = upto;
    if (opt.mode != TON24 && upto > det.s1_next) det.s1_next = upto;
    double saved_at = det.last_save;
    mutex_unlock(&stat_lock);
    if (now_sec() - saved_at >= (double)opt.checkpoint_interval) {
        if (checkpoint_save()) checkpoint_save_warn(); // EN: a failed autosave must be visible | RU: неудавшееся автосохранение должно быть видно
    }
}
