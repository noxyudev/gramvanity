// EN: backend_cuda.c - NVIDIA CUDA Driver API implementation of ComputeBackend (see backend.h).
// EN: Loads nvcuda.dll / libcuda.so.1 dynamically via cuda_loader.c and runs the precompiled PTX
// EN: embedded in embedded_cuda.h. Zero CUDA SDK dependency for normal builds; all state lives
// EN: inside ComputeContext with per-context CUcontext switching (Multi-GPU ready).
// RU: backend_cuda.c - реализация ComputeBackend через NVIDIA CUDA Driver API (см. backend.h).
// RU: Динамически загружает nvcuda.dll / libcuda.so.1 через cuda_loader.c и исполняет PTX из
// RU: embedded_cuda.h. Обычная сборка не зависит от CUDA SDK; всё состояние хранится внутри
// RU: ComputeContext с переключением CUcontext (готово к Multi-GPU).
#include "sv.h"
#include "platform.h"
#include "i18n.h"
#include "options.h"
#include "crypto.h"
#include "sha512_simd.h"
#include "cuda_loader.h"
#include "backend.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "embedded_cuda.h"

enum { CUDA_BUF_SLOTS = 2 };

typedef struct {
    int in_use;
    uint32_t cap_n;
    CUdeviceptr d_keys, d_state, d_out, d_pub;
} CudaBufSlot;

struct ComputeContext {
    CUdevice dev;
    CUcontext cu_ctx;
    CUmodule mod;
    CUfunction f_init, f_iter, f_slip, f_ed;
    CUstream stream;
    CUdeviceptr d_edtab;
    CudaBufSlot slots[CUDA_BUF_SLOTS];
    uint64_t global_mem;
    uint64_t max_alloc;
    unsigned int block;
    uint32_t chunk_iters;
    double last_iter_time;
    double iter_cost;
};

struct ComputeJob {
    int slot; // EN: 0..CUDA_BUF_SLOTS-1 when pooled, -1 for direct fallback | RU: слот пула или -1
    CUdeviceptr d_keys, d_state, d_out, d_pub;
    uint32_t n;
    CUevent ev_start, ev_stop, ev_done;
    int has_profile;
    int submitted;
    int ev_done_recorded;
    int waited;
    uint32_t kiters;
};

static int upload_const(CUmodule mod, const char *sym, const void *data, size_t size, char *err, size_t err_cap) {
    CUdeviceptr ptr = 0;
    size_t bytes = 0;
    CUresult rc = g_cu.cuModuleGetGlobal(&ptr, &bytes, mod, sym);
    if (rc != CUDA_SUCCESS) {
        if (err && err_cap)
            snprintf(err, err_cap, "cuModuleGetGlobal(%s) failed: %s (%d)", sym, cuda_err_name(rc), rc);
        return -1;
    }
    if (bytes < size) {
        if (err && err_cap)
            snprintf(err, err_cap, "CUDA constant '%s' too small (%zu < %zu)", sym, bytes, size);
        return -1;
    }
    rc = g_cu.cuMemcpyHtoD(ptr, data, size);
    if (rc != CUDA_SUCCESS) {
        if (err && err_cap)
            snprintf(err, err_cap, "cuMemcpyHtoD(%s) failed: %s (%d)", sym, cuda_err_name(rc), rc);
        return -1;
    }
    return 0;
}

static int cuda_check_driver(char *diag, size_t diag_cap) {
    if (!cuda_load(diag, diag_cap)) return 0;
    int drv_ver = cuda_driver_version();
    if (drv_ver < CUDA_PTX_MIN_DRIVER) {
        if (diag && diag_cap)
            snprintf(diag, diag_cap,
                     "CUDA driver %d.%d is too old for embedded PTX (need >= %d.%d)",
                     drv_ver / 1000, (drv_ver % 1000) / 10,
                     CUDA_PTX_MIN_DRIVER / 1000, (CUDA_PTX_MIN_DRIVER % 1000) / 10);
        return 0;
    }
    return 1;
}

// EN: Joins CUDA_PTX_LINES[] into a single contiguous NUL-terminated buffer for cuModuleLoadData.
// RU: Склеивает CUDA_PTX_LINES[] в один непрерывный NUL-терминированный буфер для cuModuleLoadData.
static char *join_ptx(void) {
    size_t total = 0;
    for (size_t i = 0; i < CUDA_PTX_LINE_COUNT; i++)
        total += strlen(CUDA_PTX_LINES[i]);
    char *buf = malloc(total + 1);
    if (!buf) return NULL;
    size_t off = 0;
    for (size_t i = 0; i < CUDA_PTX_LINE_COUNT; i++) {
        size_t len = strlen(CUDA_PTX_LINES[i]);
        memcpy(buf + off, CUDA_PTX_LINES[i], len);
        off += len;
    }
    buf[off] = 0;
    return buf;
}

// EN: Embedded CUDA PTX targets sm_52 (Maxwell 2.0+). Skip older sm_50 GPUs so they fall back
// EN: cleanly to OpenCL instead of failing cuModuleLoadData().
// RU: Встроенный CUDA PTX собран под sm_52 (Maxwell 2.0+). Пропускаем более старые sm_50 GPU,
// RU: чтобы они спокойно работали через OpenCL вместо сбоя в cuModuleLoadData().
static int cuda_dev_supported_cc(CUdevice dev) {
    int maj = 0, min = 0;
    if (g_cu.cuDeviceGetAttribute(&maj, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR, dev) == CUDA_SUCCESS &&
        g_cu.cuDeviceGetAttribute(&min, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR, dev) == CUDA_SUCCESS) {
        return (maj > 5) || (maj == 5 && min >= 2);
    }
    return 1;
}

static int cuda_probe(char *diag, size_t diag_cap) {
    if (!cuda_check_driver(diag, diag_cap)) return 0;
    int count = 0;
    CUresult rc = g_cu.cuDeviceGetCount(&count);
    if (rc != CUDA_SUCCESS || count <= 0) {
        if (diag && diag_cap)
            snprintf(diag, diag_cap, "no CUDA devices found (rc=%d)", rc);
        return 0;
    }
    for (int i = 0; i < count; i++) {
        CUdevice dev = 0;
        if (g_cu.cuDeviceGet(&dev, i) == CUDA_SUCCESS && cuda_dev_supported_cc(dev))
            return 1;
    }
    if (diag && diag_cap)
        snprintf(diag, diag_cap, "no CUDA device with compute capability >= 5.2");
    return 0;
}

static int cuda_enumerate(BackendDeviceDesc *out, int max) {
    if (!out || max <= 0) return 0;
    if (!cuda_check_driver(NULL, 0)) return 0;
    int count = 0;
    if (g_cu.cuDeviceGetCount(&count) != CUDA_SUCCESS || count <= 0) return 0;
    int drv_ver = cuda_driver_version();
    int n = 0;
    for (int i = 0; i < count && n < max; i++) {
        CUdevice dev = 0;
        if (g_cu.cuDeviceGet(&dev, i) != CUDA_SUCCESS) continue;
        if (!cuda_dev_supported_cc(dev)) continue;
        BackendDeviceDesc *d = &out[n];
        memset(d, 0, sizeof *d);
        d->backend = BACKEND_CUDA;
        d->vendor_id = 0x10DEu;
        d->backend_ordinal = i;
        d->native_handle = (void *)(intptr_t)dev;
        if (g_cu.cuDeviceGetName(d->name, (int)sizeof d->name, dev) != CUDA_SUCCESS)
            snprintf(d->name, sizeof d->name, "CUDA Device %d", i);
        d->name[sizeof d->name - 1] = 0;
        size_t gmem = 0;
        if (g_cu.cuDeviceTotalMem(&gmem, dev) == CUDA_SUCCESS) {
            d->global_mem = (uint64_t)gmem;
            d->max_alloc = (uint64_t)gmem;
        }
        int sm = 0, integrated = 0;
        if (g_cu.cuDeviceGetAttribute(&sm, CU_DEVICE_ATTRIBUTE_MULTIPROCESSOR_COUNT, dev) == CUDA_SUCCESS)
            d->compute_units = sm > 0 ? (uint32_t)sm : 0;
        if (g_cu.cuDeviceGetAttribute(&integrated, CU_DEVICE_ATTRIBUTE_INTEGRATED, dev) == CUDA_SUCCESS && integrated) {
            d->kind = DEV_TYPE_IGPU;
            d->flags |= 1;
        } else {
            d->kind = DEV_TYPE_DGPU;
        }
        if (g_cu.cuDeviceGetUuid) {
            CUuuid_st u;
            memset(&u, 0, sizeof u);
            if (g_cu.cuDeviceGetUuid(&u, dev) == CUDA_SUCCESS) {
                int nz = 0;
                for (int k = 0; k < 16; k++) nz |= (unsigned char)u.bytes[k];
                if (nz) {
                    memcpy(d->uuid, u.bytes, 16);
                    d->has_uuid = 1;
                }
            }
        }
        if (g_cu.cuDeviceGetPCIBusId) {
            char bdf[64] = "";
            if (g_cu.cuDeviceGetPCIBusId(bdf, (int)sizeof bdf, dev) == CUDA_SUCCESS) {
                unsigned int pdom = 0, pbus = 0, pdev = 0, pfn = 0;
                if (sscanf(bdf, "%x:%x:%x.%x", &pdom, &pbus, &pdev, &pfn) == 4 &&
                    (pdom || pbus || pdev || pfn)) {
                    d->has_pci = 1;
                    d->pci_domain = pdom;
                    d->pci_bus = pbus;
                    d->pci_device = pdev;
                    d->pci_function = pfn;
                }
            }
        }
        if (drv_ver > 0) {
            snprintf(d->runtime_ver, sizeof d->runtime_ver, "CUDA %d.%d", drv_ver / 1000, (drv_ver % 1000) / 10);
            snprintf(d->driver_ver, sizeof d->driver_ver, "CUDA %d.%d", drv_ver / 1000, (drv_ver % 1000) / 10);
        } else {
            snprintf(d->runtime_ver, sizeof d->runtime_ver, "CUDA");
        }
        n++;
    }
    return n;
}

static void cuda_slot_free(CudaBufSlot *s) {
    if (s->d_keys)  { g_cu.cuMemFree(s->d_keys);  s->d_keys = 0; }
    if (s->d_state) { g_cu.cuMemFree(s->d_state); s->d_state = 0; }
    if (s->d_out)   { g_cu.cuMemFree(s->d_out);   s->d_out = 0; }
    if (s->d_pub)   { g_cu.cuMemFree(s->d_pub);   s->d_pub = 0; }
    s->cap_n = 0;
    s->in_use = 0;
}

static void cuda_ctx_destroy(ComputeContext *ctx) {
    if (!ctx) return;
    if (ctx->cu_ctx) {
        g_cu.cuCtxSetCurrent(ctx->cu_ctx);
        if (ctx->stream) g_cu.cuStreamSynchronize(ctx->stream);
    }
    for (int i = 0; i < CUDA_BUF_SLOTS; i++) cuda_slot_free(&ctx->slots[i]);
    if (ctx->d_edtab) g_cu.cuMemFree(ctx->d_edtab);
    if (ctx->stream) g_cu.cuStreamDestroy(ctx->stream);
    if (ctx->mod) g_cu.cuModuleUnload(ctx->mod);
    if (ctx->cu_ctx) g_cu.cuCtxDestroy(ctx->cu_ctx);
    free(ctx);
}

static ComputeContext *cuda_ctx_create(const BackendDeviceDesc *dev, int compute_threads,
                                       char *err, size_t err_cap) {
    (void)compute_threads;
    if (!cuda_check_driver(err, err_cap)) return NULL;
    if (!dev) {
        if (err && err_cap) snprintf(err, err_cap, "missing CUDA device descriptor");
        return NULL;
    }
    ComputeContext *ctx = calloc(1, sizeof *ctx);
    if (!ctx) {
        if (err && err_cap) snprintf(err, err_cap, "%s", tr("out of memory", "не хватает памяти"));
        return NULL;
    }
    ctx->dev = (CUdevice)(intptr_t)dev->native_handle;
    ctx->global_mem = dev->global_mem;
    ctx->max_alloc = dev->max_alloc ? dev->max_alloc : dev->global_mem;
    if (!ctx->global_mem) {
        size_t gmem = 0;
        if (g_cu.cuDeviceTotalMem(&gmem, ctx->dev) == CUDA_SUCCESS) {
            ctx->global_mem = (uint64_t)gmem;
            if (!ctx->max_alloc) ctx->max_alloc = (uint64_t)gmem;
        }
    }
    ctx->chunk_iters = 64;
    ctx->block = 64;

    CUresult rc = g_cu.cuCtxCreate(&ctx->cu_ctx, CU_CTX_SCHED_AUTO, ctx->dev);
    if (rc != CUDA_SUCCESS) {
        if (err && err_cap) snprintf(err, err_cap, "cuCtxCreate failed: %s (%d)", cuda_err_name(rc), rc);
        cuda_ctx_destroy(ctx);
        return NULL;
    }
    char *ptx_buf = join_ptx();
    if (!ptx_buf) {
        if (err && err_cap) snprintf(err, err_cap, "%s", tr("out of memory", "не хватает памяти"));
        cuda_ctx_destroy(ctx);
        return NULL;
    }
    rc = g_cu.cuModuleLoadData(&ctx->mod, ptx_buf);
    free(ptx_buf);
    if (rc != CUDA_SUCCESS) {
        if (err && err_cap) snprintf(err, err_cap, "cuModuleLoadData failed: %s (%d)", cuda_err_name(rc), rc);
        cuda_ctx_destroy(ctx);
        return NULL;
    }
    if ((rc = g_cu.cuModuleGetFunction(&ctx->f_init, ctx->mod, "pbkdf2_init")) != CUDA_SUCCESS ||
        (rc = g_cu.cuModuleGetFunction(&ctx->f_iter, ctx->mod, "pbkdf2_iter")) != CUDA_SUCCESS ||
        (rc = g_cu.cuModuleGetFunction(&ctx->f_slip, ctx->mod, "slip10"))      != CUDA_SUCCESS ||
        (rc = g_cu.cuModuleGetFunction(&ctx->f_ed,   ctx->mod, "edpub"))       != CUDA_SUCCESS) {
        if (err && err_cap) snprintf(err, err_cap, "cuModuleGetFunction failed: %s (%d)", cuda_err_name(rc), rc);
        cuda_ctx_destroy(ctx);
        return NULL;
    }
    {
        CUfunction fns[4] = {ctx->f_init, ctx->f_iter, ctx->f_slip, ctx->f_ed};
        for (int i = 0; i < 4; i++) {
            int max_threads = 64;
            if (g_cu.cuFuncGetAttribute(&max_threads, CU_FUNC_ATTRIBUTE_MAX_THREADS_PER_BLOCK, fns[i]) == CUDA_SUCCESS &&
                max_threads > 0 && (unsigned int)max_threads < ctx->block) {
                ctx->block = (unsigned int)max_threads;
            }
        }
    }
    rc = g_cu.cuStreamCreate(&ctx->stream, CU_STREAM_DEFAULT);
    if (rc != CUDA_SUCCESS) {
        if (err && err_cap) snprintf(err, err_cap, "cuStreamCreate failed: %s (%d)", cuda_err_name(rc), rc);
        cuda_ctx_destroy(ctx);
        return NULL;
    }

    uint64_t w[16];
    salt_block(SALT_MNEMONIC, 8, w);
    if (upload_const(ctx->mod, "c_salt_mnemonic", w, 128, err, err_cap) != 0) { cuda_ctx_destroy(ctx); return NULL; }
    salt_block(SALT_TON_VERSION, 16, w);
    if (upload_const(ctx->mod, "c_salt_ton_version", w, 128, err, err_cap) != 0) { cuda_ctx_destroy(ctx); return NULL; }
    salt_block(SALT_TON_DEFAULT, 16, w);
    if (upload_const(ctx->mod, "c_salt_ton_default", w, 128, err, err_cap) != 0) { cuda_ctx_destroy(ctx); return NULL; }
    uint64_t kb[16];
    key_block((const uint8_t *)"ed25519 seed", 12, kb);
    sha512_hmac_precompute(kb, w);
    if (upload_const(ctx->mod, "c_mkey", w, 128, err, err_cap) != 0) { cuda_ctx_destroy(ctx); return NULL; }

    {
        int32_t *tab = malloc((size_t)ED_TAB_WORDS * 4);
        if (!tab) {
            if (err && err_cap) snprintf(err, err_cap, "%s", tr("out of memory", "не хватает памяти"));
            cuda_ctx_destroy(ctx);
            return NULL;
        }
        ed25519_gpu_table(tab);
        rc = g_cu.cuMemAlloc(&ctx->d_edtab, (size_t)ED_TAB_WORDS * 4);
        if (rc == CUDA_SUCCESS)
            rc = g_cu.cuMemcpyHtoD(ctx->d_edtab, tab, (size_t)ED_TAB_WORDS * 4);
        free(tab);
        if (rc != CUDA_SUCCESS) {
            if (err && err_cap) snprintf(err, err_cap, "edtab upload failed: %s (%d)", cuda_err_name(rc), rc);
            cuda_ctx_destroy(ctx);
            return NULL;
        }
    }
    return ctx;
}

static void cuda_job_release(ComputeContext *ctx, ComputeJob *j) {
    if (!j) return;
    if (ctx && ctx->cu_ctx) {
        g_cu.cuCtxSetCurrent(ctx->cu_ctx);
        // EN: Enforce ComputeBackend contract: synchronize an unwaited async job before releasing
        // EN: slot/device buffers so host_out/host_pub/keys are never touched after return.
        // RU: Контракт ComputeBackend: синхронизируем нежданное асинхронное задание до освобождения
        // RU: слота/буферов, чтобы DMA не обращался к буферам хоста после возврата.
        if (j->submitted && !j->waited) {
            if (j->ev_done && j->ev_done_recorded) g_cu.cuEventSynchronize(j->ev_done);
            else if (ctx->stream) g_cu.cuStreamSynchronize(ctx->stream);
            j->waited = 1;
        }
    }
    if (j->ev_start) g_cu.cuEventDestroy(j->ev_start);
    if (j->ev_stop) g_cu.cuEventDestroy(j->ev_stop);
    if (j->ev_done) g_cu.cuEventDestroy(j->ev_done);
    if (j->slot >= 0 && j->slot < CUDA_BUF_SLOTS && ctx) {
        ctx->slots[j->slot].in_use = 0;
    } else {
        if (j->d_keys) g_cu.cuMemFree(j->d_keys);
        if (j->d_state) g_cu.cuMemFree(j->d_state);
        if (j->d_out) g_cu.cuMemFree(j->d_out);
        if (j->d_pub) g_cu.cuMemFree(j->d_pub);
    }
    free(j);
}

static CUresult cuda_slot_acquire(ComputeContext *ctx, uint32_t n, int need_out, int need_pub, ComputeJob *j) {
    int pick = -1;
    for (int i = 0; i < CUDA_BUF_SLOTS; i++) {
        if (!ctx->slots[i].in_use) { pick = i; break; }
    }
    if (pick >= 0) {
        CudaBufSlot *s = &ctx->slots[pick];
        if (s->cap_n < n || (need_out && !s->d_out) || (need_pub && !s->d_pub)) {
            // EN: Synchronize stream once before reallocating a pooled slot to avoid freeing
            // EN: device memory still referenced by an earlier queued operation.
            // RU: Синхронизируем поток один раз перед перевыделением слота пула.
            if (ctx->stream) g_cu.cuStreamSynchronize(ctx->stream);
            uint32_t target_cap = s->cap_n >= n ? s->cap_n : n;
            if (s->cap_n < target_cap) {
                cuda_slot_free(s);
                CUresult rc = g_cu.cuMemAlloc(&s->d_keys, (size_t)target_cap * 128);
                if (rc == CUDA_SUCCESS) rc = g_cu.cuMemAlloc(&s->d_state, (size_t)target_cap * 256);
                if (rc == CUDA_SUCCESS) rc = g_cu.cuMemAlloc(&s->d_out, (size_t)target_cap * 32);
                if (rc == CUDA_SUCCESS) rc = g_cu.cuMemAlloc(&s->d_pub, (size_t)target_cap * 32);
                if (rc != CUDA_SUCCESS) {
                    cuda_slot_free(s);
                    return rc;
                }
                s->cap_n = target_cap;
            }
        }
        s->in_use = 1;
        j->slot = pick;
        j->d_keys = s->d_keys;
        j->d_state = s->d_state;
        j->d_out = s->d_out;
        j->d_pub = s->d_pub;
        return CUDA_SUCCESS;
    }
    // EN: Fallback when > CUDA_BUF_SLOTS jobs are simultaneously in flight on one context.
    // RU: Резервный путь, если на одном контексте одновременно более CUDA_BUF_SLOTS заданий.
    j->slot = -1;
    CUresult rc = g_cu.cuMemAlloc(&j->d_keys, (size_t)n * 128);
    if (rc == CUDA_SUCCESS) rc = g_cu.cuMemAlloc(&j->d_state, (size_t)n * 256);
    if (rc == CUDA_SUCCESS && need_out) rc = g_cu.cuMemAlloc(&j->d_out, (size_t)n * 32);
    if (rc == CUDA_SUCCESS && need_pub) rc = g_cu.cuMemAlloc(&j->d_pub, (size_t)n * 32);
    return rc;
}

#define CU_RET(expr, ctx_, j_) do { \
    CUresult rc_ = (expr); \
    if (rc_ != CUDA_SUCCESS) { \
        fprintf(stderr, "CUDA error %s (%d) at line %d: %s\n", cuda_err_name(rc_), rc_, __LINE__, #expr); \
        g_cu.cuStreamSynchronize((ctx_)->stream); \
        (j_)->waited = 1; \
        cuda_job_release((ctx_), (j_)); \
        return -1; \
    } \
} while (0)

static int cuda_job_submit(ComputeContext *ctx, ComputeJob **out_job,
                           const uint64_t *keys, uint32_t n, SaltKind salt,
                           uint32_t iters, int slip10, uint32_t out_words,
                           uint64_t *host_out, uint8_t *host_pub) {
    if (out_job) *out_job = NULL;
    if (!ctx || !out_job || !keys || !host_out || n == 0 || iters == 0) return -1;
    if (!slip10 && (out_words == 0 || out_words > 8)) return -1;
    if (!slip10 && host_pub && out_words < 4) return -1;

    CUresult set_rc = g_cu.cuCtxSetCurrent(ctx->cu_ctx);
    if (set_rc != CUDA_SUCCESS) {
        fprintf(stderr, "CUDA cuCtxSetCurrent failed: %s (%d)\n", cuda_err_name(set_rc), set_rc);
        return -1;
    }

    ComputeJob *j = calloc(1, sizeof *j);
    if (!j) {
        fprintf(stderr, "%s\n", tr("out of memory", "не хватает памяти"));
        return -1;
    }
    j->slot = -1;
    j->n = n;
    CU_RET(cuda_slot_acquire(ctx, n, slip10 != 0, host_pub != NULL, j), ctx, j);
    CU_RET(g_cu.cuEventCreate(&j->ev_done, CU_EVENT_DEFAULT), ctx, j);
    CU_RET(g_cu.cuMemcpyHtoDAsync(j->d_keys, keys, (size_t)n * 128, ctx->stream), ctx, j);
    j->submitted = 1;

    uint64_t grid64 = ((uint64_t)n + ctx->block - 1u) / ctx->block;
    if (grid64 == 0 || grid64 > 0xFFFFFFFFu) {
        fprintf(stderr, "CUDA grid size out of range for n=%u block=%u\n", n, ctx->block);
        cuda_job_release(ctx, j);
        return -1;
    }
    unsigned int grid = (unsigned int)grid64;
    int salt_kind = (int)salt;
    void *init_args[4] = {&j->d_keys, &salt_kind, &j->d_state, &n};
    CU_RET(g_cu.cuLaunchKernel(ctx->f_init, grid, 1, 1, ctx->block, 1, 1, 0, ctx->stream, init_args, NULL), ctx, j);

    uint32_t step = ctx->chunk_iters ? ctx->chunk_iters : 1;
    for (uint32_t done = 1; done < iters;) {
        uint32_t k = iters - done < step ? iters - done : step;
        int profile = !j->has_profile && (done + k >= iters || done > 1);
        if (profile) {
            CU_RET(g_cu.cuEventCreate(&j->ev_start, CU_EVENT_DEFAULT), ctx, j);
            CU_RET(g_cu.cuEventCreate(&j->ev_stop, CU_EVENT_DEFAULT), ctx, j);
            CU_RET(g_cu.cuEventRecord(j->ev_start, ctx->stream), ctx, j);
        }
        void *iter_args[3] = {&j->d_state, &k, &n};
        CU_RET(g_cu.cuLaunchKernel(ctx->f_iter, grid, 1, 1, ctx->block, 1, 1, 0, ctx->stream, iter_args, NULL), ctx, j);
        if (profile) {
            CU_RET(g_cu.cuEventRecord(j->ev_stop, ctx->stream), ctx, j);
            j->has_profile = 1;
            j->kiters = k;
        }
        done += k;
    }

    CUdeviceptr priv = j->d_state;
    uint32_t stride = 32, offset = 24;
    if (slip10) {
        void *slip_args[3] = {&j->d_state, &j->d_out, &n};
        CU_RET(g_cu.cuLaunchKernel(ctx->f_slip, grid, 1, 1, ctx->block, 1, 1, 0, ctx->stream, slip_args, NULL), ctx, j);
        priv = j->d_out;
        stride = 4;
        offset = 0;
    }
    if (host_pub) {
        void *ed_args[6] = {&priv, &stride, &offset, &ctx->d_edtab, &j->d_pub, &n};
        CU_RET(g_cu.cuLaunchKernel(ctx->f_ed, grid, 1, 1, ctx->block, 1, 1, 0, ctx->stream, ed_args, NULL), ctx, j);
    }

    if (slip10) {
        CU_RET(g_cu.cuMemcpyDtoHAsync(host_out, j->d_out, (size_t)n * 32, ctx->stream), ctx, j);
    } else {
        CUDA_MEMCPY2D_st cp;
        memset(&cp, 0, sizeof cp);
        cp.srcXInBytes = 24 * 8;
        cp.srcMemoryType = CU_MEMORYTYPE_DEVICE;
        cp.srcDevice = j->d_state;
        cp.srcPitch = 256;
        cp.dstMemoryType = CU_MEMORYTYPE_HOST;
        cp.dstHost = host_out;
        cp.dstPitch = (size_t)out_words * 8;
        cp.WidthInBytes = (size_t)out_words * 8;
        cp.Height = (size_t)n;
        CU_RET(g_cu.cuMemcpy2DAsync(&cp, ctx->stream), ctx, j);
    }
    if (host_pub)
        CU_RET(g_cu.cuMemcpyDtoHAsync(host_pub, j->d_pub, (size_t)n * 32, ctx->stream), ctx, j);
    // EN: Record per-job completion event so double-buffered job_wait(cur) does not stall on next.
    // RU: Записываем по-задачное событие завершения, чтобы job_wait(cur) не ждал пакет next.
    CU_RET(g_cu.cuEventRecord(j->ev_done, ctx->stream), ctx, j);
    j->ev_done_recorded = 1;

    *out_job = j;
    return 0;
}
#undef CU_RET

static int cuda_job_wait(ComputeContext *ctx, ComputeJob *j, double *iter_time_out) {
    if (!ctx || !j || !j->ev_done) return -1;
    CUresult rc = g_cu.cuCtxSetCurrent(ctx->cu_ctx);
    if (rc != CUDA_SUCCESS) {
        fprintf(stderr, "CUDA cuCtxSetCurrent failed: %s (%d)\n", cuda_err_name(rc), rc);
        return -1;
    }
    rc = g_cu.cuEventSynchronize(j->ev_done);
    if (rc != CUDA_SUCCESS) {
        fprintf(stderr, "CUDA cuEventSynchronize failed: %s (%d)\n", cuda_err_name(rc), rc);
        return -1;
    }
    j->waited = 1;
    ctx->last_iter_time = 0;
    if (j->has_profile && j->kiters) {
        float ms = 0.0f;
        if (g_cu.cuEventElapsedTime(&ms, j->ev_start, j->ev_stop) == CUDA_SUCCESS && ms > 0.0f)
            ctx->last_iter_time = (double)ms / 1e3 / (double)j->kiters;
    }
    if (iter_time_out) *iter_time_out = ctx->last_iter_time;
    return 0;
}

static int cuda_selftest_edpub(ComputeContext *ctx, const uint64_t seed_words[4], uint8_t pub_out[32]) {
    if (!ctx || !seed_words || !pub_out) return -1;
    CUresult rc = g_cu.cuCtxSetCurrent(ctx->cu_ctx);
    if (rc != CUDA_SUCCESS) return -1;
    CUdeviceptr d_in = 0, d_out = 0;
    rc = g_cu.cuMemAlloc(&d_in, 32);
    if (rc == CUDA_SUCCESS) rc = g_cu.cuMemAlloc(&d_out, 32);
    if (rc == CUDA_SUCCESS) rc = g_cu.cuMemcpyHtoD(d_in, seed_words, 32);
    if (rc == CUDA_SUCCESS) {
        uint32_t stride = 4, offset = 0, one = 1;
        void *args[6] = {&d_in, &stride, &offset, &ctx->d_edtab, &d_out, &one};
        rc = g_cu.cuLaunchKernel(ctx->f_ed, 1, 1, 1, ctx->block, 1, 1, 0, ctx->stream, args, NULL);
    }
    if (rc == CUDA_SUCCESS) rc = g_cu.cuStreamSynchronize(ctx->stream);
    if (rc == CUDA_SUCCESS) rc = g_cu.cuMemcpyDtoH(pub_out, d_out, 32);
    if (d_in) g_cu.cuMemFree(d_in);
    if (d_out) g_cu.cuMemFree(d_out);
    if (rc != CUDA_SUCCESS) {
        fprintf(stderr, "CUDA error %s (%d) in cuda_selftest_edpub\n", cuda_err_name(rc), rc);
        return -1;
    }
    return 0;
}

static void cuda_tune_chunk(ComputeContext *ctx, uint32_t iters, uint32_t n, double loop_time) {
    double est = loop_time > 0 && iters > 0 && n > 0 ? loop_time / ((double)iters * n) : 0;
    if (ctx->last_iter_time > 0 && n > 0) {
        double prof = ctx->last_iter_time / n;
        if (prof > est) est = prof;
    }
    if (est <= 0) return;
    ctx->iter_cost = est > ctx->iter_cost * 0.8 ? est : ctx->iter_cost * 0.8;
    double c = 0.25 / (ctx->iter_cost * n);
    ctx->chunk_iters = (uint32_t)(c < 8 ? 8 : c > 4096 ? 4096 : c);
}

static void cuda_get_tuning(const ComputeContext *ctx, uint32_t *chunk_iters, double *iter_cost, double *last_iter_time) {
    if (chunk_iters) *chunk_iters = ctx->chunk_iters;
    if (iter_cost) *iter_cost = ctx->iter_cost;
    if (last_iter_time) *last_iter_time = ctx->last_iter_time;
}

static void cuda_set_chunk_iters(ComputeContext *ctx, uint32_t chunk_iters) {
    ctx->chunk_iters = chunk_iters ? chunk_iters : 1;
}

static void cuda_batch_bounds(const ComputeContext *ctx, int mode, uint32_t *init_n, uint32_t *max_n) {
    (void)mode;
    backend_gpu_batch_bounds(ctx ? ctx->global_mem : 0, ctx ? ctx->max_alloc : 0, init_n, max_n);
}

const ComputeBackend g_backend_cuda = {
    .kind            = BACKEND_CUDA,
    .name            = "cuda",
    .probe           = cuda_probe,
    .enumerate       = cuda_enumerate,
    .ctx_create      = cuda_ctx_create,
    .ctx_destroy     = cuda_ctx_destroy,
    .job_submit      = cuda_job_submit,
    .job_wait        = cuda_job_wait,
    .job_release     = cuda_job_release,
    .selftest_edpub  = cuda_selftest_edpub,
    .tune_chunk      = cuda_tune_chunk,
    .get_tuning      = cuda_get_tuning,
    .set_chunk_iters = cuda_set_chunk_iters,
    .batch_bounds    = cuda_batch_bounds,
    .set_cancel      = NULL,
};
