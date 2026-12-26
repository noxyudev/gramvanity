// EN: worker_pool.h - persistent OS thread pool (HostPool) replacing per-batch thread creation
// EN: in parallel(), plus the core budget split between GPU feeders and the native CPU worker.
// RU: worker_pool.h - постоянный пул потоков ОС (HostPool), заменяющий пересоздание потоков на
// RU: каждый пакет в parallel(), и расчёт бюджета ядер между GPU-фидерами и CPU-воркером.
#ifndef SV_WORKER_POOL_H
#define SV_WORKER_POOL_H

typedef struct HostPool HostPool;

// EN: Splits `total_cores` between GPU feeder threads (normal priority) and the native CPU
// EN: compute worker (low priority). req_cpu_threads > 0 overrides the CPU share.
// RU: Делит `total_cores` между потоками GPU-фидеров (обычный приоритет) и нативным CPU-воркером
// RU: (пониженный приоритет). req_cpu_threads > 0 задаёт число потоков CPU явно.
void hostpool_compute_budget(int total_cores, int n_gpu, int has_cpu, int req_cpu_threads,
                             int *feeder_out, int *cpu_out);

HostPool *hostpool_create(int nthreads, int low_priority);
void hostpool_destroy(HostPool *pool);
int hostpool_size(const HostPool *pool);

// EN: Runs fn(ctx, tid, actual_nt) across the pool and blocks until all slices complete.
// EN: Safe to invoke concurrently from multiple GPU/CPU worker threads.
// RU: Запускает fn(ctx, tid, actual_nt) в пуле и ждёт завершения всех частей.
// RU: Потокобезопасно при одновременном вызове несколькими GPU/CPU-воркерами.
void hostpool_run(HostPool *pool, int nt, void (*fn)(void *, int, int), void *ctx);

// EN: Process-wide default feeder pool (falls back to platform.c parallel() when NULL).
// RU: Глобальный пул фидеров процесса (при NULL использует parallel() из platform.c).
void hostpool_set_default(HostPool *pool);
void hostpool_run_default(int nt, void (*fn)(void *, int, int), void *ctx);

#endif
