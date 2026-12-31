// EN: worker_pool.c - persistent HostPool implementation (see worker_pool.h).
// RU: worker_pool.c - реализация постоянного пула потоков HostPool (см. worker_pool.h).
#include "sv.h"
#include "platform.h"
#include "worker_pool.h"

#include <stdlib.h>

typedef struct PoolTask {
    void (*fn)(void *, int, int);
    void *ctx;
    int nt;
    int next_tid;
    int remaining;
    cond_t done_cv;
    struct PoolTask *next;
} PoolTask;

struct HostPool {
    int nthreads;
    int low_priority;
    int stopping;
    mutex_t mu;
    cond_t work_cv;
    PoolTask *head;
    PoolTask *tail;
    thread_t *threads;
};

static HostPool *volatile g_default_pool;

void hostpool_compute_budget(int total_cores, int n_gpu, int has_cpu, int req_cpu_threads,
                             int *feeder_out, int *cpu_out) {
    int total = total_cores < 1 ? 1 : total_cores;
    int feeder = 0;
    int cpu_t = 0;
    if (has_cpu && n_gpu > 0) {
        // EN: Reserve max(n_gpu * 2, total / 4) feeder threads (clamped to <= half) so fast GPUs
        // EN: are not starved of BIP39/TON prep threads while a CPU worker saturates remaining cores.
        // RU: Резервируем max(n_gpu * 2, total / 4) потоков-фидеров (не более половины ядер), чтобы
        // RU: быстрый GPU не голодал без подготовки фраз, пока CPU-воркер занимает остальные ядра.
        int half = total / 2;
        if (half < 2) half = 2;
        int quarter = total / 4;
        feeder = n_gpu * 2;
        if (feeder < quarter) feeder = quarter;
        if (feeder < 2) feeder = 2;
        if (feeder > half) feeder = half;
        if (req_cpu_threads > 0) {
            cpu_t = req_cpu_threads;
        } else {
            cpu_t = total - feeder;
            if (cpu_t < 1) cpu_t = 1;
        }
    } else if (!has_cpu) {
        feeder = total;
        cpu_t = 0;
    } else {
        feeder = total;
        cpu_t = req_cpu_threads > 0 ? req_cpu_threads : total;
    }
    if (feeder_out) *feeder_out = feeder;
    if (cpu_out) *cpu_out = cpu_t;
}

static void task_unlink(HostPool *pool, PoolTask *t) {
    if (pool->head == t) {
        pool->head = t->next;
        if (!pool->head) pool->tail = NULL;
        return;
    }
    PoolTask *p = pool->head;
    while (p && p->next != t) p = p->next;
    if (p) {
        p->next = t->next;
        if (pool->tail == t) pool->tail = p;
    }
}

static void pool_worker_main(void *arg) {
    HostPool *pool = (HostPool *)arg;
    int last_proc_prio = -1;
    for (;;) {
        mutex_lock(&pool->mu);
        while (!pool->stopping && !pool->head)
            cond_wait(&pool->work_cv, &pool->mu);
        if (pool->stopping && !pool->head) {
            mutex_unlock(&pool->mu);
            return;
        }
        PoolTask *t = pool->head;
        int tid = t->next_tid++;
        if (t->next_tid >= t->nt) task_unlink(pool, t);
        mutex_unlock(&pool->mu);

        if (pool->low_priority) platform_sync_low_thread_priority(&last_proc_prio);
        t->fn(t->ctx, tid, t->nt);

        mutex_lock(&pool->mu);
        t->remaining--;
        if (t->remaining == 0) cond_signal(&t->done_cv);
        mutex_unlock(&pool->mu);
    }
}

HostPool *hostpool_create(int nthreads, int low_priority) {
    if (nthreads < 1) nthreads = 1;
    HostPool *pool = calloc(1, sizeof *pool);
    if (!pool) return NULL;
    pool->nthreads = nthreads;
    pool->low_priority = low_priority ? 1 : 0;
    mutex_init(&pool->mu);
    cond_init(&pool->work_cv);
    pool->threads = calloc((size_t)nthreads, sizeof *pool->threads);
    if (!pool->threads) {
        cond_destroy(&pool->work_cv);
        mutex_destroy(&pool->mu);
        free(pool);
        return NULL;
    }
    for (int i = 0; i < nthreads; i++) {
        if (thread_start(&pool->threads[i], pool_worker_main, pool, low_priority) != 0) {
            pool->nthreads = i;
            hostpool_destroy(pool);
            return NULL;
        }
    }
    return pool;
}

void hostpool_destroy(HostPool *pool) {
    if (!pool) return;
    mutex_lock(&pool->mu);
    pool->stopping = 1;
    cond_broadcast(&pool->work_cv);
    mutex_unlock(&pool->mu);
    for (int i = 0; i < pool->nthreads; i++)
        thread_join(&pool->threads[i]);
    free(pool->threads);
    cond_destroy(&pool->work_cv);
    mutex_destroy(&pool->mu);
    free(pool);
}

int hostpool_size(const HostPool *pool) {
    return pool ? pool->nthreads : 0;
}

void hostpool_run(HostPool *pool, int nt, void (*fn)(void *, int, int), void *ctx) {
    if (!fn) return;
    if (!pool || nt <= 1) {
        if (nt <= 1) { fn(ctx, 0, 1); return; }
        parallel(nt, fn, ctx);
        return;
    }
    // EN: The caller executes tid 0 inline, so pool->nthreads helpers + caller = nthreads + 1 max.
    // RU: Вызывающий поток выполняет tid 0 сам, поэтому пул + вызывающий = до nthreads + 1 задач.
    int max_jobs = pool->nthreads + 1;
    int jobs = nt > max_jobs ? max_jobs : nt;
    if (jobs <= 1) { fn(ctx, 0, 1); return; }

    PoolTask task;
    task.fn = fn;
    task.ctx = ctx;
    task.nt = jobs;
    task.next_tid = 1; // EN: caller executes tid 0 inline | RU: вызывающий поток выполняет tid 0 сам
    task.remaining = jobs;
    task.next = NULL;
    cond_init(&task.done_cv);

    mutex_lock(&pool->mu);
    if (pool->stopping) {
        mutex_unlock(&pool->mu);
        cond_destroy(&task.done_cv);
        parallel(jobs, fn, ctx);
        return;
    }
    if (pool->tail) pool->tail->next = &task;
    else pool->head = &task;
    pool->tail = &task;
    cond_broadcast(&pool->work_cv);
    mutex_unlock(&pool->mu);

    // EN: Caller participates starting with tid 0 and helps drain any unclaimed slices before waiting.
    // RU: Вызывающий поток выполняет tid 0 и помогает забрать оставшиеся части до ожидания.
    int cur_tid = 0;
    for (;;) {
        fn(ctx, cur_tid, jobs);
        mutex_lock(&pool->mu);
        task.remaining--;
        if (task.remaining == 0) {
            mutex_unlock(&pool->mu);
            break;
        }
        if (task.next_tid < task.nt) {
            cur_tid = task.next_tid++;
            if (task.next_tid >= task.nt) task_unlink(pool, &task);
            mutex_unlock(&pool->mu);
            continue;
        }
        while (task.remaining > 0)
            cond_wait(&task.done_cv, &pool->mu);
        mutex_unlock(&pool->mu);
        break;
    }
    cond_destroy(&task.done_cv);
}

void hostpool_set_default(HostPool *pool) {
    __atomic_store_n(&g_default_pool, pool, __ATOMIC_RELEASE);
}

void hostpool_run_default(int nt, void (*fn)(void *, int, int), void *ctx) {
    HostPool *pool = __atomic_load_n(&g_default_pool, __ATOMIC_ACQUIRE);
    if (pool) hostpool_run(pool, nt, fn, ctx);
    else parallel(nt, fn, ctx);
}
