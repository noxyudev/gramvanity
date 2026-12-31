// EN: backend_cpu.c - native CPU implementation of ComputeBackend (see backend.h) built on the
// EN: runtime-dispatched multi-buffer SIMD PBKDF2-HMAC-SHA512 engine (sha512_simd.c).
// EN: All state lives inside ComputeContext with zero per-context globals.
// RU: backend_cpu.c - нативная CPU-реализация ComputeBackend (см. backend.h) на базе
// RU: многобуферного SIMD-движка PBKDF2-HMAC-SHA512 с runtime-диспетчеризацией (sha512_simd.c).
// RU: Всё состояние хранится внутри ComputeContext без глобальных переменных на контекст.
#include "sv.h"
#include "platform.h"
#include "i18n.h"
#include "options.h"
#include "crypto.h"
#include "sha512_simd.h"
#include "worker_pool.h"
#include "backend.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "third_party/monocypher/monocypher.h"

struct ComputeContext {
    int threads;
    int last_proc_prio;
    HostPool *pool;
    Sha512SimdKind simd;
    uint64_t salt_mnemonic[16];
    uint64_t salt_ton_version[16];
    uint64_t salt_ton_default[16];
    uint64_t mkey[16];
    uint32_t chunk_iters;
    double last_iter_time;
    double iter_cost;
    const volatile sig_atomic_t *cancel;
};

struct ComputeJob {
    const uint64_t *keys;
    uint32_t n;
    SaltKind salt;
    uint32_t iters;
    int slip10;
    uint32_t out_words;
    uint64_t *host_out;
    uint8_t *host_pub;
};

static const uint64_t *pick_salt(const ComputeContext *ctx, SaltKind salt) {
    switch (salt) {
    case SALT_KIND_MNEMONIC:    return ctx->salt_mnemonic;
    case SALT_KIND_TON_VERSION: return ctx->salt_ton_version;
    case SALT_KIND_TON_DEFAULT: return ctx->salt_ton_default;
    }
    return ctx->salt_mnemonic;
}

static void be_words_to_bytes32(const uint64_t w[4], uint8_t out[32]) {
    for (int j = 0; j < 4; j++)
        for (int k = 0; k < 8; k++)
            out[j * 8 + k] = (uint8_t)(w[j] >> (56 - 8 * k));
}

static int cpu_probe(char *diag, size_t diag_cap) {
    if (diag && diag_cap) diag[0] = 0;
    return 1;
}

static int cpu_enumerate(BackendDeviceDesc *out, int max) {
    if (!out || max <= 0) return 0;
    BackendDeviceDesc *d = &out[0];
    memset(d, 0, sizeof *d);
    int cores = cpu_count();
    if (cores < 1) cores = 1;
    Sha512SimdKind best = sha512_simd_best();
    d->backend = BACKEND_CPU;
    d->kind = DEV_TYPE_CPU;
    d->vendor_id = 0;
    d->compute_units = (uint32_t)cores;
    d->backend_ordinal = 0;
    if (best >= SHA512_SIMD_AVX2) d->flags |= DEV_FLAG_STRONG_CPU;
    snprintf(d->name, sizeof d->name, "Host CPU");
    snprintf(d->runtime_ver, sizeof d->runtime_ver, "CPU %s (%d threads)",
             sha512_simd_name(best), cores);
    return 1;
}

static void cpu_ctx_destroy(ComputeContext *ctx) {
    if (!ctx) return;
    hostpool_destroy(ctx->pool);
    free(ctx);
}

static ComputeContext *cpu_ctx_create(const BackendDeviceDesc *dev, int compute_threads,
                                      char *err, size_t err_cap) {
    (void)dev;
    ComputeContext *ctx = calloc(1, sizeof *ctx);
    if (!ctx) {
        if (err && err_cap) snprintf(err, err_cap, "%s", tr("out of memory", "не хватает памяти"));
        return NULL;
    }
    int cores = cpu_count();
    if (cores < 1) cores = 1;
    ctx->threads = compute_threads > 0 ? compute_threads : cores;
    ctx->last_proc_prio = -1;
    // EN: Lower OS priority keeps CPU compute workers from starving GPU feeder threads.
    // EN: Create threads - 1 helpers because the caller thread participates as tid 0.
    // RU: Пониженный приоритет ОС не даёт CPU-воркеру душить потоки GPU-фидеров.
    // RU: Создаём threads - 1 помощников, так как вызывающий поток выполняет tid 0.
    ctx->pool = ctx->threads > 1 ? hostpool_create(ctx->threads - 1, 1) : NULL;
    ctx->simd = sha512_simd_best();
    ctx->chunk_iters = 512;

    salt_block(SALT_MNEMONIC, 8, ctx->salt_mnemonic);
    salt_block(SALT_TON_VERSION, 16, ctx->salt_ton_version);
    salt_block(SALT_TON_DEFAULT, 16, ctx->salt_ton_default);
    uint64_t kb[16];
    key_block((const uint8_t *)"ed25519 seed", 12, kb);
    sha512_hmac_precompute(kb, ctx->mkey);
    return ctx;
}

static void cpu_job_release(ComputeContext *ctx, ComputeJob *j) {
    (void)ctx;
    free(j);
}

static int cpu_job_submit(ComputeContext *ctx, ComputeJob **out_job,
                          const uint64_t *keys, uint32_t n, SaltKind salt,
                          uint32_t iters, int slip10, uint32_t out_words,
                          uint64_t *host_out, uint8_t *host_pub) {
    if (out_job) *out_job = NULL;
    if (!ctx || !out_job || !keys || !host_out || n == 0 || iters == 0) return -1;
    if (!slip10 && (out_words == 0 || out_words > 8)) return -1;
    if (!slip10 && host_pub && out_words < 4) return -1;

    ComputeJob *j = calloc(1, sizeof *j);
    if (!j) {
        fprintf(stderr, "%s\n", tr("out of memory", "не хватает памяти"));
        return -1;
    }
    // EN: Deferred execution inside cpu_job_wait() avoids oversubscribing CPU cores when
    // EN: bip_step() double-buffers the next batch before waiting on the current one.
    // RU: Отложенное выполнение внутри cpu_job_wait() исключает двойную конкуренцию за ядра
    // RU: CPU, когда bip_step() ставит следующий пакет в очередь до ожидания текущего.
    j->keys = keys;
    j->n = n;
    j->salt = salt;
    j->iters = iters;
    j->slip10 = slip10;
    j->out_words = out_words;
    j->host_out = host_out;
    j->host_pub = host_pub;
    *out_job = j;
    return 0;
}

typedef struct {
    const ComputeContext *ctx;
    const ComputeJob *job;
    const uint64_t *salt;
    int lanes;
    int err;
    int cancelled;
} CpuWorkerArg;

static void cpu_set_cancel(ComputeContext *ctx, const volatile sig_atomic_t *cancel) {
    if (ctx) ctx->cancel = cancel;
}

static void cpu_process_range(CpuWorkerArg *a, uint32_t start, uint32_t count) {
    const ComputeContext *ctx = a->ctx;
    const ComputeJob *j = a->job;
    const volatile sig_atomic_t *cancels[3] = { &g_stop, &g_ctrl_stop, ctx->cancel };
    int n_cancels = ctx->cancel ? 3 : 2;
    uint64_t seed_buf[8 * 8]; // EN: up to 8 lanes (AVX-512F) | RU: до 8 линий (AVX-512F)
    uint32_t done = 0;
    while (done < count) {
        uint32_t chunk = count - done < (uint32_t)a->lanes ? count - done : (uint32_t)a->lanes;
        uint32_t base = start + done;
        int rc = pbkdf2_sha512_dispatch_ex(ctx->simd,
                                           j->keys + (size_t)base * 16,
                                           chunk, a->salt, j->iters,
                                           ctx->chunk_iters, cancels, n_cancels, seed_buf);
        if (rc == GV_JOB_CANCELLED) {
            crypto_wipe(seed_buf, sizeof seed_buf);
            __atomic_store_n(&a->cancelled, 1, __ATOMIC_RELAXED);
            return;
        }
        if (rc != 0) {
            crypto_wipe(seed_buf, sizeof seed_buf);
            __atomic_store_n(&a->err, 1, __ATOMIC_RELAXED);
            return;
        }
        for (uint32_t k = 0; k < chunk; k++) {
            uint32_t idx = base + k;
            const uint64_t *seed = seed_buf + (size_t)k * 8;
            uint64_t priv_w[4];
            if (j->slip10) {
                slip10_words(seed, ctx->mkey, priv_w);
                memcpy(j->host_out + (size_t)idx * 4, priv_w, 32);
            } else {
                memcpy(j->host_out + (size_t)idx * j->out_words, seed, (size_t)j->out_words * 8);
                if (j->host_pub) memcpy(priv_w, seed, 32);
            }
            if (j->host_pub) {
                uint8_t priv_b[32];
                be_words_to_bytes32(priv_w, priv_b);
                ed25519_public(priv_b, j->host_pub + (size_t)idx * 32);
                crypto_wipe(priv_b, sizeof priv_b);
            }
            crypto_wipe(priv_w, sizeof priv_w);
        }
        done += chunk;
    }
    crypto_wipe(seed_buf, sizeof seed_buf);
}

static void cpu_worker_fn(void *p, int tid, int nt) {
    CpuWorkerArg *a = (CpuWorkerArg *)p;
    uint32_t lanes = (uint32_t)a->lanes;
    uint32_t full = (a->job->n / lanes) * lanes;
    uint32_t stride = (uint32_t)nt * lanes;
    for (uint32_t base = (uint32_t)tid * lanes; base < full; base += stride) {
        if (g_stop || g_ctrl_stop || (a->ctx->cancel && *a->ctx->cancel)) {
            __atomic_store_n(&a->cancelled, 1, __ATOMIC_RELAXED);
            return;
        }
        if (__atomic_load_n(&a->err, __ATOMIC_RELAXED) ||
            __atomic_load_n(&a->cancelled, __ATOMIC_RELAXED))
            return;
        cpu_process_range(a, base, lanes);
    }
    if (tid == 0 && full < a->job->n &&
        !__atomic_load_n(&a->err, __ATOMIC_RELAXED) &&
        !__atomic_load_n(&a->cancelled, __ATOMIC_RELAXED)) {
        cpu_process_range(a, full, a->job->n - full);
    }
}

static int cpu_job_wait(ComputeContext *ctx, ComputeJob *j, double *iter_time_out) {
    if (!ctx || !j) return -1;
    // EN: Keep tid 0 (the caller thread, and the sole thread when cpu_threads == 1) synced with
    // EN: live process-priority updates so CPU workers never starve GPU feeders or the desktop.
    // RU: Синхронизируем tid 0 (вызывающий поток, и единственный при cpu_threads == 1) с живыми
    // RU: изменениями приоритета процесса, чтобы CPU-воркеры не душили GPU-фидеры и систему.
    platform_sync_low_thread_priority(&ctx->last_proc_prio);
    double t0 = now_sec();
    CpuWorkerArg arg = {
        .ctx = ctx,
        .job = j,
        .salt = pick_salt(ctx, j->salt),
        .lanes = sha512_simd_lanes(ctx->simd),
        .err = 0,
        .cancelled = 0,
    };
    int nt = ctx->threads > 0 ? ctx->threads : 1;
    if ((uint32_t)nt > (j->n + (uint32_t)arg.lanes - 1) / (uint32_t)arg.lanes) {
        nt = (int)((j->n + (uint32_t)arg.lanes - 1) / (uint32_t)arg.lanes);
        if (nt < 1) nt = 1;
    }
    hostpool_run(ctx->pool, nt, cpu_worker_fn, &arg);
    double elapsed = now_sec() - t0;
    if (arg.err) return -1;
    if (arg.cancelled) return GV_JOB_CANCELLED;
    ctx->last_iter_time = j->iters ? elapsed / (double)j->iters : 0.0;
    if (iter_time_out) *iter_time_out = ctx->last_iter_time;
    return 0;
}

static int cpu_selftest_edpub(ComputeContext *ctx, const uint64_t seed_words[4], uint8_t pub_out[32]) {
    (void)ctx;
    if (!seed_words || !pub_out) return -1;
    uint8_t priv_b[32];
    be_words_to_bytes32(seed_words, priv_b);
    ed25519_public(priv_b, pub_out);
    crypto_wipe(priv_b, sizeof priv_b);
    return 0;
}

static void cpu_tune_chunk(ComputeContext *ctx, uint32_t iters, uint32_t n, double loop_time) {
    double est = loop_time > 0 && iters > 0 && n > 0 ? loop_time / ((double)iters * n) : 0;
    if (ctx->last_iter_time > 0 && n > 0) {
        double prof = ctx->last_iter_time / n;
        if (prof > est) est = prof;
    }
    if (est <= 0) return;
    ctx->iter_cost = est > ctx->iter_cost * 0.8 ? est : ctx->iter_cost * 0.8;
    // EN: keep each cancellation check within ~0.1 s even on 100k-iteration ton-24
    // RU: проверка отмены не реже ~0.1 с даже на 100 000 итерациях ton-24
    double c = 0.1 / (ctx->iter_cost * n);
    ctx->chunk_iters = (uint32_t)(c < 64 ? 64 : c > 4096 ? 4096 : c);
}

static void cpu_get_tuning(const ComputeContext *ctx, uint32_t *chunk_iters, double *iter_cost, double *last_iter_time) {
    if (chunk_iters) *chunk_iters = ctx->chunk_iters;
    if (iter_cost) *iter_cost = ctx->iter_cost;
    if (last_iter_time) *last_iter_time = ctx->last_iter_time;
}

static void cpu_set_chunk_iters(ComputeContext *ctx, uint32_t chunk_iters) {
    ctx->chunk_iters = chunk_iters ? chunk_iters : 1;
}

static void cpu_batch_bounds(const ComputeContext *ctx, int mode, uint32_t *init_n, uint32_t *max_n) {
    (void)ctx;
    if (mode == TON24) {
        if (init_n) *init_n = 256u;
        if (max_n) *max_n = 4096u;
    } else {
        if (init_n) *init_n = 512u;
        if (max_n) *max_n = 8192u;
    }
}

const ComputeBackend g_backend_cpu = {
    .kind            = BACKEND_CPU,
    .name            = "cpu",
    .probe           = cpu_probe,
    .enumerate       = cpu_enumerate,
    .ctx_create      = cpu_ctx_create,
    .ctx_destroy     = cpu_ctx_destroy,
    .job_submit      = cpu_job_submit,
    .job_wait        = cpu_job_wait,
    .job_release     = cpu_job_release,
    .set_cancel      = cpu_set_cancel,
    .selftest_edpub  = cpu_selftest_edpub,
    .tune_chunk      = cpu_tune_chunk,
    .get_tuning      = cpu_get_tuning,
    .set_chunk_iters = cpu_set_chunk_iters,
    .batch_bounds    = cpu_batch_bounds,
};
