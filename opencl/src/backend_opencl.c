// EN: backend_opencl.c - OpenCL 1.2 implementation of ComputeBackend (see backend.h).
// EN: All device state, constant buffers and chunk-tuning scalars live inside ComputeContext
// EN: with zero per-device globals. Builds the embedded kernel sources, manages the
// EN: double-buffered job pipeline and keeps single launches short enough for Windows TDR.
// RU: backend_opencl.c - реализация ComputeBackend для OpenCL 1.2 (см. backend.h).
// RU: Всё состояние устройства, постоянные буферы и параметры подстройки чанков живут внутри
// RU: ComputeContext без глобальных переменных на устройство. Собирает встроенные исходники ядер,
// RU: управляет конвейером заданий с двойной буферизацией и держит отдельные запуски короткими
// RU: для Windows TDR.
#include "sv.h"
#include "platform.h"
#include "i18n.h"
#include "options.h"
#include "crypto.h"
#include "ocl_loader.h"
#include "backend.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "embedded.h"

// EN: ComputeContext holds all per-device OpenCL handles and tuning state; no globals.
// RU: ComputeContext хранит все дескрипторы OpenCL и параметры подстройки на устройство; глобалов нет.
struct ComputeContext {
    cl_device_id dev;
    cl_context ctx;
    cl_command_queue q;
    cl_program prog;
    cl_kernel kinit, kiter, kslip, ked;
    cl_mem salt_mnemonic, salt_ton_version, salt_ton_default, mkey, edtab;
    uint64_t global_mem;
    uint64_t max_alloc;
    size_t local;
    // EN: Adaptive PBKDF2 chunk: iterations per kernel launch, tuned to keep each launch ~0.25 s.
    // EN: Until measured, 16384 threads x 64 iterations is short even on weak GPUs.
    // RU: Подстраиваемая часть PBKDF2: итераций на запуск ядра, подбирается под ~0.25 с на запуск.
    // RU: До измерений 16384 потока x 64 итерации коротко даже на слабых GPU.
    uint32_t chunk_iters;
    double last_iter_time; // EN: measured GPU time per iteration per batch (s) | RU: измеренное время GPU на итерацию и пакет (с)
    double iter_cost;      // EN: seconds per PBKDF2 iteration per thread | RU: секунды на итерацию PBKDF2 на поток
};

struct ComputeJob {
    cl_mem keys, state, out, pub;
    uint32_t n;
    cl_event ev;
    // EN: one pbkdf2_iter launch, profiled to tune chunk_iters
    // RU: один запуск pbkdf2_iter, измеряется для настройки chunk_iters
    cl_event kev;
    // EN: iterations in that launch | RU: итераций в этом запуске
    uint32_t kiters;
    // EN: 1 once async commands referencing host buffers have been queued; waited=1 after sync.
    // RU: 1 после постановки асинхронных команд с буферами хоста; waited=1 после синхронизации.
    int submitted;
    int waited;
};

static cl_mem const_buffer(cl_context clctx, const void *data, size_t size, cl_int *err_out) {
    cl_int e = CL_SUCCESS;
    cl_mem m = g_cl.clCreateBuffer(clctx, CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR, size, (void *)data, &e);
    if (err_out) *err_out = e;
    return e == CL_SUCCESS ? m : NULL;
}

static cl_mem pick_salt(const ComputeContext *ctx, SaltKind salt) {
    switch (salt) {
    case SALT_KIND_MNEMONIC:    return ctx->salt_mnemonic;
    case SALT_KIND_TON_VERSION: return ctx->salt_ton_version;
    case SALT_KIND_TON_DEFAULT: return ctx->salt_ton_default;
    }
    return ctx->salt_mnemonic;
}

static size_t round_up(const ComputeContext *ctx, size_t n) {
    return (n + ctx->local - 1) / ctx->local * ctx->local;
}

// EN: SHA-512 compression on the CPU, used once per context: the ipad/opad states of the constant
// EN: SLIP-10 master key "ed25519 seed" (Monocypher does not expose intermediate SHA-512 states).
// RU: Сжатие SHA-512 на CPU, используется один раз на контекст: состояния ipad/opad постоянного
// RU: мастер-ключа SLIP-10 "ed25519 seed" (Monocypher не предоставляет промежуточные состояния SHA-512).
static const uint64_t K512C[80] = {
#define X(v) v##ULL
    X(0x428a2f98d728ae22), X(0x7137449123ef65cd), X(0xb5c0fbcfec4d3b2f), X(0xe9b5dba58189dbbc), X(0x3956c25bf348b538),
    X(0x59f111f1b605d019), X(0x923f82a4af194f9b), X(0xab1c5ed5da6d8118), X(0xd807aa98a3030242), X(0x12835b0145706fbe),
    X(0x243185be4ee4b28c), X(0x550c7dc3d5ffb4e2), X(0x72be5d74f27b896f), X(0x80deb1fe3b1696b1), X(0x9bdc06a725c71235),
    X(0xc19bf174cf692694), X(0xe49b69c19ef14ad2), X(0xefbe4786384f25e3), X(0x0fc19dc68b8cd5b5), X(0x240ca1cc77ac9c65),
    X(0x2de92c6f592b0275), X(0x4a7484aa6ea6e483), X(0x5cb0a9dcbd41fbd4), X(0x76f988da831153b5), X(0x983e5152ee66dfab),
    X(0xa831c66d2db43210), X(0xb00327c898fb213f), X(0xbf597fc7beef0ee4), X(0xc6e00bf33da88fc2), X(0xd5a79147930aa725),
    X(0x06ca6351e003826f), X(0x142929670a0e6e70), X(0x27b70a8546d22ffc), X(0x2e1b21385c26c926), X(0x4d2c6dfc5ac42aed),
    X(0x53380d139d95b3df), X(0x650a73548baf63de), X(0x766a0abb3c77b2a8), X(0x81c2c92e47edaee6), X(0x92722c851482353b),
    X(0xa2bfe8a14cf10364), X(0xa81a664bbc423001), X(0xc24b8b70d0f89791), X(0xc76c51a30654be30), X(0xd192e819d6ef5218),
    X(0xd69906245565a910), X(0xf40e35855771202a), X(0x106aa07032bbd1b8), X(0x19a4c116b8d2d0c8), X(0x1e376c085141ab53),
    X(0x2748774cdf8eeb99), X(0x34b0bcb5e19b48a8), X(0x391c0cb3c5c95a63), X(0x4ed8aa4ae3418acb), X(0x5b9cca4f7763e373),
    X(0x682e6ff3d6b2b8a3), X(0x748f82ee5defb2fc), X(0x78a5636f43172f60), X(0x84c87814a1f0ab72), X(0x8cc702081a6439ec),
    X(0x90befffa23631e28), X(0xa4506cebde82bde9), X(0xbef9a3f7b2c67915), X(0xc67178f2e372532b), X(0xca273eceea26619c),
    X(0xd186b8c721c0c207), X(0xeada7dd6cde0eb1e), X(0xf57d4f7fee6ed178), X(0x06f067aa72176fba), X(0x0a637dc5a2c898a6),
    X(0x113f9804bef90dae), X(0x1b710b35131c471b), X(0x28db77f523047d84), X(0x32caab7b40c72493), X(0x3c9ebe0a15c9bebc),
    X(0x431d67c49c100d4c), X(0x4cc5d4becb3e42b6), X(0x597f299cfc657e2a), X(0x5fcb6fab3ad6faec), X(0x6c44198c4a475817)
#undef X
};
#define R64(x, n) (((x) >> (n)) | ((x) << (64 - (n))))
static void cpu_compress(uint64_t st[8], const uint64_t blk[16]) {
    uint64_t w[80], a = st[0], b = st[1], c = st[2], d = st[3], e = st[4], f = st[5], g = st[6], h = st[7];
    for (int i = 0; i < 16; i++) w[i] = blk[i];
    for (int i = 16; i < 80; i++)
        w[i] = w[i - 16] + (R64(w[i - 15], 1) ^ R64(w[i - 15], 8) ^ (w[i - 15] >> 7)) + w[i - 7] +
               (R64(w[i - 2], 19) ^ R64(w[i - 2], 61) ^ (w[i - 2] >> 6));
    for (int i = 0; i < 80; i++) {
        uint64_t t1 = h + (R64(e, 14) ^ R64(e, 18) ^ R64(e, 41)) + ((e & f) ^ (~e & g)) + K512C[i] + w[i];
        uint64_t t2 = (R64(a, 28) ^ R64(a, 34) ^ R64(a, 39)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    st[0] += a; st[1] += b; st[2] += c; st[3] += d; st[4] += e; st[5] += f; st[6] += g; st[7] += h;
}

static cl_mem make_mkey_buf(cl_context clctx, cl_int *err_out) {
    static const uint64_t IV[8] = {0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
                                   0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL};
    uint64_t kb[16], blk[16], st[16];
    key_block((const uint8_t *)"ed25519 seed", 12, kb);
    memcpy(st, IV, 64);
    for (int j = 0; j < 16; j++) blk[j] = kb[j] ^ 0x3636363636363636ULL;
    cpu_compress(st, blk);
    memcpy(st + 8, IV, 64);
    for (int j = 0; j < 16; j++) blk[j] = kb[j] ^ 0x5c5c5c5c5c5c5c5cULL;
    cpu_compress(st + 8, blk);
    return const_buffer(clctx, st, 128, err_out);
}

static int ocl_probe(char *diag, size_t diag_cap) {
    if (!ocl_load(diag, diag_cap)) return 0;
    cl_uint np = 0;
    cl_int err = g_cl.clGetPlatformIDs(0, NULL, &np);
    if (err != CL_SUCCESS || np == 0) {
        if (diag && diag_cap)
            snprintf(diag, diag_cap, "no OpenCL platforms found (err=%d)", (int)err);
        return 0;
    }
    cl_uint cap = np > 256 ? 256 : np;
    cl_platform_id *plats = (cl_platform_id *)calloc(cap, sizeof *plats);
    if (!plats) {
        if (diag && diag_cap)
            snprintf(diag, diag_cap, "out of memory enumerating OpenCL platforms");
        return 0;
    }
    cl_uint got = 0;
    if (g_cl.clGetPlatformIDs(cap, plats, &got) != CL_SUCCESS) {
        free(plats);
        if (diag && diag_cap)
            snprintf(diag, diag_cap, "failed to enumerate OpenCL platforms");
        return 0;
    }
    if (got > cap) got = cap;
    for (cl_uint p = 0; p < got; p++) {
        cl_uint nd = 0;
        if (g_cl.clGetDeviceIDs(plats[p], CL_DEVICE_TYPE_GPU, 0, NULL, &nd) == CL_SUCCESS && nd > 0) {
            free(plats);
            return 1;
        }
    }
    free(plats);
    if (diag && diag_cap)
        snprintf(diag, diag_cap, "no OpenCL GPU devices found");
    return 0;
}

static int ocl_has_ext(cl_device_id dev, const char *name) {
    char exts[8192] = {0};
    if (g_cl.clGetDeviceInfo(dev, CL_DEVICE_EXTENSIONS, sizeof exts - 1, exts, NULL) != CL_SUCCESS) return 0;
    size_t nl = strlen(name);
    const char *p = exts;
    while ((p = strstr(p, name)) != NULL) {
        char before = p == exts ? ' ' : p[-1];
        char after = p[nl];
        if ((before == ' ' || before == 0) && (after == ' ' || after == 0)) return 1;
        p += nl;
    }
    return 0;
}

static void ocl_query_identity(cl_device_id dev, BackendDeviceDesc *info) {
    // 1. cl_khr_device_uuid
    if (ocl_has_ext(dev, "cl_khr_device_uuid")) {
        uint8_t uuid[16] = {0};
        if (g_cl.clGetDeviceInfo(dev, CL_DEVICE_UUID_KHR, 16, uuid, NULL) == CL_SUCCESS) {
            int nz = 0;
            for (int k = 0; k < 16; k++) nz |= uuid[k];
            if (nz) {
                memcpy(info->uuid, uuid, 16);
                info->has_uuid = 1;
            }
        }
    }
    // 2. cl_khr_pci_bus_info
    if (ocl_has_ext(dev, "cl_khr_pci_bus_info")) {
        cl_device_pci_bus_info_khr pci;
        memset(&pci, 0, sizeof pci);
        if (g_cl.clGetDeviceInfo(dev, CL_DEVICE_PCI_BUS_INFO_KHR, sizeof pci, &pci, NULL) == CL_SUCCESS &&
            (pci.pci_domain || pci.pci_bus || pci.pci_device || pci.pci_function)) {
            info->has_pci = 1;
            info->pci_domain = pci.pci_domain;
            info->pci_bus = pci.pci_bus;
            info->pci_device = pci.pci_device;
            info->pci_function = pci.pci_function;
            return;
        }
    }
    // 3. NVIDIA cl_nv_device_attribute_query
    if (ocl_has_ext(dev, "cl_nv_device_attribute_query")) {
        cl_uint bus = 0, slot = 0, dom = 0;
        cl_int brc = g_cl.clGetDeviceInfo(dev, 0x4008 /* CL_DEVICE_PCI_BUS_ID_NV */, sizeof bus, &bus, NULL);
        cl_int src = g_cl.clGetDeviceInfo(dev, 0x4009 /* CL_DEVICE_PCI_SLOT_ID_NV */, sizeof slot, &slot, NULL);
        cl_int drc = g_cl.clGetDeviceInfo(dev, 0x400A /* CL_DEVICE_PCI_DOMAIN_ID_NV */, sizeof dom, &dom, NULL);
        if (brc == CL_SUCCESS && src == CL_SUCCESS) {
            cl_uint dom_val = drc == CL_SUCCESS ? dom : 0;
            cl_uint dev_val = slot >> 3;
            cl_uint fn_val = slot & 7u;
            if (dom_val || bus || dev_val || fn_val) {
                info->has_pci = 1;
                info->pci_domain = dom_val;
                info->pci_bus = bus;
                info->pci_device = dev_val;
                info->pci_function = fn_val;
                return;
            }
        }
    }
    // 4. AMD cl_amd_device_attribute_query (CL_DEVICE_TOPOLOGY_AMD)
    if (ocl_has_ext(dev, "cl_amd_device_attribute_query")) {
        struct {
            struct { cl_uint type; cl_uint data[5]; } raw;
        } topo;
        memset(&topo, 0, sizeof topo);
        if (g_cl.clGetDeviceInfo(dev, 0x4037 /* CL_DEVICE_TOPOLOGY_AMD */, sizeof topo, &topo, NULL) == CL_SUCCESS &&
            topo.raw.type == 1 /* CL_DEVICE_TOPOLOGY_TYPE_PCIE_AMD */) {
            const uint8_t *bytes = (const uint8_t *)&topo;
            // cl_device_topology_amd.pcie: uint32 type, uint8 unused[17], uint8 bus, uint8 device, uint8 function
            if (bytes[21] || bytes[22] || bytes[23]) {
                info->has_pci = 1;
                info->pci_domain = 0;
                info->pci_bus = bytes[21];
                info->pci_device = bytes[22];
                info->pci_function = bytes[23];
            }
        }
    }
}

static int ocl_enumerate(BackendDeviceDesc *out, int max) {
    if (!ocl_load(NULL, 0)) return 0;
    cl_uint np = 0;
    if (g_cl.clGetPlatformIDs(0, NULL, &np) != CL_SUCCESS || !np) return 0;
    cl_platform_id *plats = malloc((size_t)np * sizeof *plats);
    if (!plats) return 0;
    if (g_cl.clGetPlatformIDs(np, plats, NULL) != CL_SUCCESS) {
        free(plats);
        return 0;
    }
    int n = 0;
    for (cl_uint p = 0; p < np && n < max; p++) {
        cl_uint nd = 0;
        if (g_cl.clGetDeviceIDs(plats[p], CL_DEVICE_TYPE_GPU, 0, NULL, &nd) != CL_SUCCESS || !nd) continue;
        cl_device_id *devs = malloc((size_t)nd * sizeof *devs);
        if (!devs) break;
        if (g_cl.clGetDeviceIDs(plats[p], CL_DEVICE_TYPE_GPU, nd, devs, NULL) == CL_SUCCESS) {
            for (cl_uint d = 0; d < nd && n < max; d++) {
                BackendDeviceDesc *info = &out[n];
                memset(info, 0, sizeof *info);
                info->backend = BACKEND_OPENCL;
                info->backend_ordinal = n;
                info->native_handle = (void *)devs[d];
                cl_uint cu = 0, vid = 0;
                cl_ulong gmem = 0, malloc_sz = 0;
                cl_bool unified = CL_FALSE;
                g_cl.clGetDeviceInfo(devs[d], CL_DEVICE_NAME, sizeof info->name, info->name, NULL);
                g_cl.clGetDeviceInfo(devs[d], CL_DEVICE_VERSION, sizeof info->runtime_ver, info->runtime_ver, NULL);
                g_cl.clGetDeviceInfo(devs[d], CL_DRIVER_VERSION, sizeof info->driver_ver, info->driver_ver, NULL);
                cl_int cu_rc = g_cl.clGetDeviceInfo(devs[d], CL_DEVICE_MAX_COMPUTE_UNITS, sizeof cu, &cu, NULL);
                g_cl.clGetDeviceInfo(devs[d], CL_DEVICE_VENDOR_ID, sizeof vid, &vid, NULL);
                cl_int gmem_rc = g_cl.clGetDeviceInfo(devs[d], CL_DEVICE_GLOBAL_MEM_SIZE, sizeof gmem, &gmem, NULL);
                cl_int msz_rc = g_cl.clGetDeviceInfo(devs[d], CL_DEVICE_MAX_MEM_ALLOC_SIZE, sizeof malloc_sz, &malloc_sz, NULL);
                cl_int uni_rc = g_cl.clGetDeviceInfo(devs[d], CL_DEVICE_HOST_UNIFIED_MEMORY, sizeof unified, &unified, NULL);
                if (uni_rc != CL_SUCCESS) unified = CL_FALSE;
                info->compute_units = cu_rc == CL_SUCCESS ? (uint32_t)cu : 0;
                info->vendor_id = (uint32_t)vid;
                info->global_mem = gmem_rc == CL_SUCCESS ? (uint64_t)gmem : 0;
                info->max_alloc = msz_rc == CL_SUCCESS ? (uint64_t)malloc_sz : 0;
                info->kind = unified ? DEV_TYPE_IGPU : DEV_TYPE_DGPU;
                if (unified) info->flags |= 1;
                if (unified && cu_rc == CL_SUCCESS && cu > 0 && cu <= 2) info->flags |= 2;
                info->name[sizeof info->name - 1] = 0;
                info->runtime_ver[sizeof info->runtime_ver - 1] = 0;
                info->driver_ver[sizeof info->driver_ver - 1] = 0;
                ocl_query_identity(devs[d], info);
                n++;
            }
        }
        free(devs);
    }
    free(plats);
    return n;
}

static void ocl_ctx_destroy(ComputeContext *ctx) {
    if (!ctx) return;
    if (ctx->salt_mnemonic) g_cl.clReleaseMemObject(ctx->salt_mnemonic);
    if (ctx->salt_ton_version) g_cl.clReleaseMemObject(ctx->salt_ton_version);
    if (ctx->salt_ton_default) g_cl.clReleaseMemObject(ctx->salt_ton_default);
    if (ctx->mkey) g_cl.clReleaseMemObject(ctx->mkey);
    if (ctx->edtab) g_cl.clReleaseMemObject(ctx->edtab);
    if (ctx->kinit) g_cl.clReleaseKernel(ctx->kinit);
    if (ctx->kiter) g_cl.clReleaseKernel(ctx->kiter);
    if (ctx->kslip) g_cl.clReleaseKernel(ctx->kslip);
    if (ctx->ked) g_cl.clReleaseKernel(ctx->ked);
    if (ctx->prog) g_cl.clReleaseProgram(ctx->prog);
    if (ctx->q) g_cl.clReleaseCommandQueue(ctx->q);
    if (ctx->ctx) g_cl.clReleaseContext(ctx->ctx);
    free(ctx);
}

static ComputeContext *ocl_ctx_create(const BackendDeviceDesc *dev, int compute_threads,
                                      char *err, size_t err_cap) {
    (void)compute_threads;
    char ocl_err[256];
    if (!ocl_load(ocl_err, sizeof ocl_err)) {
        if (err && err_cap) snprintf(err, err_cap, "%s", ocl_err);
        return NULL;
    }
    if (!dev || !dev->native_handle) {
        if (err && err_cap) snprintf(err, err_cap, "missing OpenCL device handle");
        return NULL;
    }
    ComputeContext *ctx = calloc(1, sizeof *ctx);
    if (!ctx) {
        if (err && err_cap) snprintf(err, err_cap, "%s", tr("out of memory", "не хватает памяти"));
        return NULL;
    }
    ctx->dev = (cl_device_id)dev->native_handle;
    ctx->global_mem = dev->global_mem;
    ctx->max_alloc = dev->max_alloc;
    if (!ctx->global_mem) {
        cl_ulong gmem = 0;
        if (g_cl.clGetDeviceInfo(ctx->dev, CL_DEVICE_GLOBAL_MEM_SIZE, sizeof gmem, &gmem, NULL) == CL_SUCCESS)
            ctx->global_mem = (uint64_t)gmem;
    }
    if (!ctx->max_alloc) {
        cl_ulong msz = 0;
        if (g_cl.clGetDeviceInfo(ctx->dev, CL_DEVICE_MAX_MEM_ALLOC_SIZE, sizeof msz, &msz, NULL) == CL_SUCCESS)
            ctx->max_alloc = (uint64_t)msz;
    }
    ctx->chunk_iters = 64;

    cl_int e = CL_SUCCESS;
    ctx->ctx = g_cl.clCreateContext(NULL, 1, &ctx->dev, NULL, NULL, &e);
    if (e != CL_SUCCESS) {
        if (err && err_cap) snprintf(err, err_cap, "clCreateContext failed: %d", e);
        ocl_ctx_destroy(ctx);
        return NULL;
    }
    ctx->q = g_cl.clCreateCommandQueue(ctx->ctx, ctx->dev, CL_QUEUE_PROFILING_ENABLE, &e);
    if (e != CL_SUCCESS) {
        if (err && err_cap) snprintf(err, err_cap, "clCreateCommandQueue failed: %d", e);
        ocl_ctx_destroy(ctx);
        return NULL;
    }
    ctx->prog = g_cl.clCreateProgramWithSource(ctx->ctx, (cl_uint)KERNEL_SRC_LINES, (const char **)KERNEL_SRC, NULL, &e);
    if (e != CL_SUCCESS) {
        if (err && err_cap) snprintf(err, err_cap, "clCreateProgramWithSource failed: %d", e);
        ocl_ctx_destroy(ctx);
        return NULL;
    }
    if (g_cl.clBuildProgram(ctx->prog, 1, &ctx->dev, "-cl-std=CL1.2", NULL, NULL) != CL_SUCCESS) {
        size_t len = 0;
        g_cl.clGetProgramBuildInfo(ctx->prog, ctx->dev, CL_PROGRAM_BUILD_LOG, 0, NULL, &len);
        char *log = len ? calloc(len + 1, 1) : NULL;
        if (log && g_cl.clGetProgramBuildInfo(ctx->prog, ctx->dev, CL_PROGRAM_BUILD_LOG, len, log, NULL) == CL_SUCCESS) {
            log[len] = 0;
            const char *hdr = tr("OpenCL kernel build failed:\n%s", "сборка ядра OpenCL не удалась:\n%s");
            if (err && err_cap) {
                int w = snprintf(err, err_cap, hdr, log);
                if (w < 0 || (size_t)w >= err_cap)
                    fprintf(stderr, hdr, log);
            } else {
                fprintf(stderr, hdr, log);
            }
        } else if (err && err_cap) {
            snprintf(err, err_cap, "%s", tr("OpenCL kernel build failed", "сборка ядра OpenCL не удалась"));
        }
        free(log);
        ocl_ctx_destroy(ctx);
        return NULL;
    }
    ctx->kinit = g_cl.clCreateKernel(ctx->prog, "pbkdf2_init", &e);
    if (e == CL_SUCCESS) ctx->kiter = g_cl.clCreateKernel(ctx->prog, "pbkdf2_iter", &e);
    if (e == CL_SUCCESS) ctx->kslip = g_cl.clCreateKernel(ctx->prog, "slip10", &e);
    if (e == CL_SUCCESS) ctx->ked = g_cl.clCreateKernel(ctx->prog, "edpub", &e);
    if (e != CL_SUCCESS) {
        if (err && err_cap) snprintf(err, err_cap, "clCreateKernel failed: %d", e);
        ocl_ctx_destroy(ctx);
        return NULL;
    }
    // EN: Query CL_KERNEL_WORK_GROUP_SIZE across all 4 kernels (edpub can use more registers
    // EN: than pbkdf2_iter) and round down to a power of two <= 64 (at least 1).
    // RU: Запрашиваем CL_KERNEL_WORK_GROUP_SIZE у всех 4 ядер (edpub может требовать больше
    // RU: регистров, чем pbkdf2_iter) и округляем вниз до степени двойки <= 64 (не ниже 1).
    size_t wg = 64;
    cl_kernel ks[4] = {ctx->kinit, ctx->kiter, ctx->kslip, ctx->ked};
    for (int i = 0; i < 4; i++) {
        size_t maxwg = 0;
        if (g_cl.clGetKernelWorkGroupInfo(ks[i], ctx->dev, CL_KERNEL_WORK_GROUP_SIZE,
                                          sizeof maxwg, &maxwg, NULL) == CL_SUCCESS &&
            maxwg > 0 && maxwg < wg) {
            wg = maxwg;
        }
    }
    size_t pow2 = 1;
    while ((pow2 << 1) <= wg) pow2 <<= 1;
    ctx->local = pow2;

    uint64_t w[16];
    salt_block(SALT_MNEMONIC, 8, w);
    ctx->salt_mnemonic = const_buffer(ctx->ctx, w, 128, &e);
    if (e == CL_SUCCESS) {
        salt_block(SALT_TON_VERSION, 16, w);
        ctx->salt_ton_version = const_buffer(ctx->ctx, w, 128, &e);
    }
    if (e == CL_SUCCESS) {
        salt_block(SALT_TON_DEFAULT, 16, w);
        ctx->salt_ton_default = const_buffer(ctx->ctx, w, 128, &e);
    }
    if (e != CL_SUCCESS) {
        if (err && err_cap) snprintf(err, err_cap, "salt buffer allocation failed: %d", e);
        ocl_ctx_destroy(ctx);
        return NULL;
    }
    { // EN: fixed-base table for the GPU Ed25519 public-key kernel (a few ms, once)
      // RU: таблица фиксированной базы для GPU-ядра публичных ключей Ed25519 (несколько мс, один раз)
        int32_t *tab = malloc((size_t)ED_TAB_WORDS * 4);
        if (!tab) {
            if (err && err_cap) snprintf(err, err_cap, "%s", tr("out of memory", "не хватает памяти"));
            ocl_ctx_destroy(ctx);
            return NULL;
        }
        ed25519_gpu_table(tab);
        ctx->edtab = const_buffer(ctx->ctx, tab, (size_t)ED_TAB_WORDS * 4, &e);
        free(tab);
        if (e != CL_SUCCESS) {
            if (err && err_cap) snprintf(err, err_cap, "edtab allocation failed: %d", e);
            ocl_ctx_destroy(ctx);
            return NULL;
        }
    }
    ctx->mkey = make_mkey_buf(ctx->ctx, &e);
    if (e != CL_SUCCESS) {
        if (err && err_cap) snprintf(err, err_cap, "mkey allocation failed: %d", e);
        ocl_ctx_destroy(ctx);
        return NULL;
    }
    return ctx;
}

static void ocl_job_release(ComputeContext *ctx, ComputeJob *j) {
    if (!j) return;
    // EN: Enforce ComputeBackend contract: never return while async OpenCL DMA reads/writes
    // EN: may still touch caller-owned host buffers (keys, host_out, host_pub).
    // RU: Контракт ComputeBackend: никогда не возвращать управление, пока асинхронный DMA
    // RU: OpenCL может обращаться к буферам хоста (keys, host_out, host_pub).
    if (j->submitted && !j->waited) {
        if (j->ev) {
            g_cl.clWaitForEvents(1, &j->ev);
        } else if (ctx && ctx->q) {
            g_cl.clFinish(ctx->q);
        }
        j->waited = 1;
    }
    if (j->keys) g_cl.clReleaseMemObject(j->keys);
    if (j->state) g_cl.clReleaseMemObject(j->state);
    if (j->out) g_cl.clReleaseMemObject(j->out);
    if (j->pub) g_cl.clReleaseMemObject(j->pub);
    if (j->ev) g_cl.clReleaseEvent(j->ev);
    if (j->kev) g_cl.clReleaseEvent(j->kev);
    free(j);
}

#define OCL_RET(x, on_err) do { \
    cl_int e_ = (x); \
    if (e_ != CL_SUCCESS) { \
        fprintf(stderr, "OpenCL error %d at line %d: %s\n", e_, __LINE__, #x); \
        on_err; \
        return -1; \
    } \
} while (0)

static int ocl_job_submit(ComputeContext *ctx, ComputeJob **out_job,
                          const uint64_t *keys, uint32_t n, SaltKind salt,
                          uint32_t iters, int slip10, uint32_t out_words,
                          uint64_t *host_out, uint8_t *host_pub) {
    if (out_job) *out_job = NULL;
    if (!ctx || !out_job || !keys || !host_out || n == 0) return -1;
    ComputeJob *j = calloc(1, sizeof *j);
    if (!j) {
        fprintf(stderr, "%s\n", tr("out of memory", "не хватает памяти"));
        return -1;
    }
    cl_int e = CL_SUCCESS;
    cl_mem salt_buf = pick_salt(ctx, salt);
    j->n = n;
    j->keys = g_cl.clCreateBuffer(ctx->ctx, CL_MEM_READ_ONLY, (size_t)n * 128, NULL, &e);
    OCL_RET(e, ocl_job_release(ctx, j));
    j->state = g_cl.clCreateBuffer(ctx->ctx, CL_MEM_READ_WRITE, (size_t)n * 256, NULL, &e);
    OCL_RET(e, ocl_job_release(ctx, j));
    OCL_RET(g_cl.clEnqueueWriteBuffer(ctx->q, j->keys, CL_FALSE, 0, (size_t)n * 128, keys, 0, NULL, NULL),
            ocl_job_release(ctx, j));
    j->submitted = 1;
    size_t g = round_up(ctx, n);
    OCL_RET(g_cl.clSetKernelArg(ctx->kinit, 0, sizeof(cl_mem), &j->keys), ocl_job_release(ctx, j));
    OCL_RET(g_cl.clSetKernelArg(ctx->kinit, 1, sizeof(cl_mem), &salt_buf), ocl_job_release(ctx, j));
    OCL_RET(g_cl.clSetKernelArg(ctx->kinit, 2, sizeof(cl_mem), &j->state), ocl_job_release(ctx, j));
    OCL_RET(g_cl.clSetKernelArg(ctx->kinit, 3, sizeof(cl_uint), &n), ocl_job_release(ctx, j));
    OCL_RET(g_cl.clEnqueueNDRangeKernel(ctx->q, ctx->kinit, 1, NULL, &g, &ctx->local, 0, NULL, NULL),
            ocl_job_release(ctx, j));
    uint32_t step = ctx->chunk_iters ? ctx->chunk_iters : 1;
    for (uint32_t done = 1; done < iters;) {
        uint32_t k = iters - done < step ? iters - done : step;
        OCL_RET(g_cl.clSetKernelArg(ctx->kiter, 0, sizeof(cl_mem), &j->state), ocl_job_release(ctx, j));
        OCL_RET(g_cl.clSetKernelArg(ctx->kiter, 1, sizeof(cl_uint), &k), ocl_job_release(ctx, j));
        OCL_RET(g_cl.clSetKernelArg(ctx->kiter, 2, sizeof(cl_uint), &n), ocl_job_release(ctx, j));
        int profile = !j->kev && (done + k >= iters || done > 1); // EN: the second launch, or the only one
                                                                  // RU: второй запуск или единственный
        OCL_RET(g_cl.clEnqueueNDRangeKernel(ctx->q, ctx->kiter, 1, NULL, &g, &ctx->local, 0, NULL, profile ? &j->kev : NULL),
                ocl_job_release(ctx, j));
        if (profile) j->kiters = k;
        OCL_RET(g_cl.clFlush(ctx->q), ocl_job_release(ctx, j));
        done += k;
    }
    cl_mem priv = j->state;
    cl_uint stride = 32, offset = 24; // EN: PBKDF2 output at words 24..27 of each 32-word PState
                                      // RU: вывод PBKDF2 в словах 24..27 каждого 32-словного PState
    if (slip10) {
        j->out = g_cl.clCreateBuffer(ctx->ctx, host_pub ? CL_MEM_READ_WRITE : CL_MEM_WRITE_ONLY,
                                     (size_t)n * 32, NULL, &e);
        OCL_RET(e, ocl_job_release(ctx, j));
        OCL_RET(g_cl.clSetKernelArg(ctx->kslip, 0, sizeof(cl_mem), &j->state), ocl_job_release(ctx, j));
        OCL_RET(g_cl.clSetKernelArg(ctx->kslip, 1, sizeof(cl_mem), &ctx->mkey), ocl_job_release(ctx, j));
        OCL_RET(g_cl.clSetKernelArg(ctx->kslip, 2, sizeof(cl_mem), &j->out), ocl_job_release(ctx, j));
        OCL_RET(g_cl.clSetKernelArg(ctx->kslip, 3, sizeof(cl_uint), &n), ocl_job_release(ctx, j));
        OCL_RET(g_cl.clEnqueueNDRangeKernel(ctx->q, ctx->kslip, 1, NULL, &g, &ctx->local, 0, NULL, NULL),
                ocl_job_release(ctx, j));
        priv = j->out;
        stride = 4;
        offset = 0;
    }
    if (host_pub) {
        j->pub = g_cl.clCreateBuffer(ctx->ctx, CL_MEM_WRITE_ONLY, (size_t)n * 32, NULL, &e);
        OCL_RET(e, ocl_job_release(ctx, j));
        OCL_RET(g_cl.clSetKernelArg(ctx->ked, 0, sizeof(cl_mem), &priv), ocl_job_release(ctx, j));
        OCL_RET(g_cl.clSetKernelArg(ctx->ked, 1, sizeof(cl_uint), &stride), ocl_job_release(ctx, j));
        OCL_RET(g_cl.clSetKernelArg(ctx->ked, 2, sizeof(cl_uint), &offset), ocl_job_release(ctx, j));
        OCL_RET(g_cl.clSetKernelArg(ctx->ked, 3, sizeof(cl_mem), &ctx->edtab), ocl_job_release(ctx, j));
        OCL_RET(g_cl.clSetKernelArg(ctx->ked, 4, sizeof(cl_mem), &j->pub), ocl_job_release(ctx, j));
        OCL_RET(g_cl.clSetKernelArg(ctx->ked, 5, sizeof(cl_uint), &n), ocl_job_release(ctx, j));
        OCL_RET(g_cl.clEnqueueNDRangeKernel(ctx->q, ctx->ked, 1, NULL, &g, &ctx->local, 0, NULL, NULL),
                ocl_job_release(ctx, j));
    }
    // EN: the queue is in order, so the host wait only needs the last read
    // RU: очередь упорядочена, поэтому ожиданию хоста достаточно последнего чтения
    cl_event *ev = host_pub ? NULL : &j->ev;
    if (slip10) {
        OCL_RET(g_cl.clEnqueueReadBuffer(ctx->q, j->out, CL_FALSE, 0, (size_t)n * 32, host_out, 0, NULL, ev),
                ocl_job_release(ctx, j));
    } else {
        // EN: t starts at word 24 of each 32-word PState; read it with a rectangular copy
        // RU: t начинается со слова 24 каждого 32-словного PState; читаем прямоугольной копией
        size_t origin[3] = {24 * 8, 0, 0}, horigin[3] = {0, 0, 0}, region[3] = {(size_t)out_words * 8, n, 1};
        OCL_RET(g_cl.clEnqueueReadBufferRect(ctx->q, j->state, CL_FALSE, origin, horigin, region, 256, 0,
                                             (size_t)out_words * 8, 0, host_out, 0, NULL, ev),
                ocl_job_release(ctx, j));
    }
    if (host_pub)
        OCL_RET(g_cl.clEnqueueReadBuffer(ctx->q, j->pub, CL_FALSE, 0, (size_t)n * 32, host_pub, 0, NULL, &j->ev),
                ocl_job_release(ctx, j));
    OCL_RET(g_cl.clFlush(ctx->q), ocl_job_release(ctx, j));
    *out_job = j;
    return 0;
}

static int ocl_job_wait(ComputeContext *ctx, ComputeJob *j, double *iter_time_out) {
    if (!ctx || !j || !j->ev) return -1;
    OCL_RET(g_cl.clWaitForEvents(1, &j->ev), (void)0);
    j->waited = 1;
    ctx->last_iter_time = 0;
    if (j->kev && j->kiters) {
        cl_ulong t0 = 0, t1 = 0;
        if (g_cl.clGetEventProfilingInfo(j->kev, CL_PROFILING_COMMAND_START, sizeof t0, &t0, NULL) == CL_SUCCESS &&
            g_cl.clGetEventProfilingInfo(j->kev, CL_PROFILING_COMMAND_END, sizeof t1, &t1, NULL) == CL_SUCCESS && t1 > t0)
            ctx->last_iter_time = (double)(t1 - t0) / 1e9 / j->kiters;
    }
    if (iter_time_out) *iter_time_out = ctx->last_iter_time;
    return 0;
}

static int ocl_selftest_edpub(ComputeContext *ctx, const uint64_t seed_words[4], uint8_t pub_out[32]) {
    if (!ctx || !seed_words || !pub_out) return -1;
    cl_int e2 = CL_SUCCESS;
    cl_mem pin = g_cl.clCreateBuffer(ctx->ctx, CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR, 32, (void *)seed_words, &e2);
    if (e2 != CL_SUCCESS || !pin) {
        fprintf(stderr, "OpenCL error %d in ocl_selftest_edpub (pin)\n", e2);
        return -1;
    }
    cl_mem pout = g_cl.clCreateBuffer(ctx->ctx, CL_MEM_WRITE_ONLY, 32, NULL, &e2);
    if (e2 != CL_SUCCESS || !pout) {
        fprintf(stderr, "OpenCL error %d in ocl_selftest_edpub (pout)\n", e2);
        g_cl.clReleaseMemObject(pin);
        return -1;
    }
    cl_uint stride = 4, offset = 0, one = 1;
    size_t gg = ctx->local;
    cl_int rc = CL_SUCCESS;
    rc = g_cl.clSetKernelArg(ctx->ked, 0, sizeof(cl_mem), &pin);
    if (rc == CL_SUCCESS) rc = g_cl.clSetKernelArg(ctx->ked, 1, sizeof(cl_uint), &stride);
    if (rc == CL_SUCCESS) rc = g_cl.clSetKernelArg(ctx->ked, 2, sizeof(cl_uint), &offset);
    if (rc == CL_SUCCESS) rc = g_cl.clSetKernelArg(ctx->ked, 3, sizeof(cl_mem), &ctx->edtab);
    if (rc == CL_SUCCESS) rc = g_cl.clSetKernelArg(ctx->ked, 4, sizeof(cl_mem), &pout);
    if (rc == CL_SUCCESS) rc = g_cl.clSetKernelArg(ctx->ked, 5, sizeof(cl_uint), &one);
    if (rc == CL_SUCCESS) rc = g_cl.clEnqueueNDRangeKernel(ctx->q, ctx->ked, 1, NULL, &gg, &ctx->local, 0, NULL, NULL);
    if (rc == CL_SUCCESS) rc = g_cl.clEnqueueReadBuffer(ctx->q, pout, CL_TRUE, 0, 32, pub_out, 0, NULL, NULL);
    g_cl.clReleaseMemObject(pin);
    g_cl.clReleaseMemObject(pout);
    if (rc != CL_SUCCESS) {
        fprintf(stderr, "OpenCL error %d in ocl_selftest_edpub\n", rc);
        return -1;
    }
    return 0;
}
#undef OCL_RET

static void ocl_tune_chunk(ComputeContext *ctx, uint32_t iters, uint32_t n, double loop_time) {
    double est = loop_time > 0 ? loop_time / ((double)iters * n) : 0;
    if (ctx->last_iter_time > 0) {
        double prof = ctx->last_iter_time / n;
        if (prof > est) est = prof;
    }
    if (est <= 0) return;
    ctx->iter_cost = est > ctx->iter_cost * 0.8 ? est : ctx->iter_cost * 0.8;
    double c = 0.25 / (ctx->iter_cost * n);
    ctx->chunk_iters = (uint32_t)(c < 8 ? 8 : c > 4096 ? 4096 : c);
}

static void ocl_get_tuning(const ComputeContext *ctx, uint32_t *chunk_iters, double *iter_cost, double *last_iter_time) {
    if (chunk_iters) *chunk_iters = ctx->chunk_iters;
    if (iter_cost) *iter_cost = ctx->iter_cost;
    if (last_iter_time) *last_iter_time = ctx->last_iter_time;
}

static void ocl_set_chunk_iters(ComputeContext *ctx, uint32_t chunk_iters) {
    ctx->chunk_iters = chunk_iters ? chunk_iters : 1;
}

static void ocl_batch_bounds(const ComputeContext *ctx, int mode, uint32_t *init_n, uint32_t *max_n) {
    (void)mode;
    backend_gpu_batch_bounds(ctx ? ctx->global_mem : 0, ctx ? ctx->max_alloc : 0, init_n, max_n);
}

const ComputeBackend g_backend_opencl = {
    .kind            = BACKEND_OPENCL,
    .name            = "opencl",
    .probe           = ocl_probe,
    .enumerate       = ocl_enumerate,
    .ctx_create      = ocl_ctx_create,
    .ctx_destroy     = ocl_ctx_destroy,
    .job_submit      = ocl_job_submit,
    .job_wait        = ocl_job_wait,
    .job_release     = ocl_job_release,
    .set_cancel      = NULL,
    .selftest_edpub  = ocl_selftest_edpub,
    .tune_chunk      = ocl_tune_chunk,
    .get_tuning      = ocl_get_tuning,
    .set_chunk_iters = ocl_set_chunk_iters,
    .batch_bounds    = ocl_batch_bounds,
};
