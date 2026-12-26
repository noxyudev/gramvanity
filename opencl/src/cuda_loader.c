// EN: cuda_loader.c - dynamic CUDA Driver API loader (see cuda_loader.h). Loads nvcuda.dll
// EN: (Windows) or libcuda.so.1 (Linux) via platform.c's dynlib_* helpers with _v2 fallbacks.
// RU: cuda_loader.c - динамический загрузчик CUDA Driver API (см. cuda_loader.h). Загружает
// RU: nvcuda.dll (Windows) или libcuda.so.1 (Linux) через dynlib_* с фоллбэками _v2.
#include "sv.h"
#include "platform.h"
#include "cuda_loader.h"

#include <stdio.h>
#include <string.h>

CudaApi g_cu;

static int cuda_loaded;
static int cuda_attempted;
static int cuda_drv_ver;
static char cuda_err[256];

static void *sym_v2(dynlib_t lib, const char *v2, const char *v1) {
    void *s = dynlib_sym(lib, v2);
    if (!s && v1) s = dynlib_sym(lib, v1);
    return s;
}

static int resolve_all_symbols(dynlib_t lib, const char *lib_name, CudaApi *out, char *err, size_t err_cap) {
    memset(out, 0, sizeof *out);
#define REQ(field, name) do { \
    void *s_ = dynlib_sym(lib, name); \
    if (!s_) { \
        if (err && err_cap > 0) \
            snprintf(err, err_cap, "CUDA library '%s' is missing required symbol '%s'", lib_name, name); \
        memset(out, 0, sizeof *out); \
        return 0; \
    } \
    out->field = (pfn_##field)(uintptr_t)s_; \
} while (0)
#define REQ_V2(field, v2, v1) do { \
    void *s_ = sym_v2(lib, v2, v1); \
    if (!s_) { \
        if (err && err_cap > 0) \
            snprintf(err, err_cap, "CUDA library '%s' is missing required symbol '%s'", lib_name, v2); \
        memset(out, 0, sizeof *out); \
        return 0; \
    } \
    out->field = (pfn_##field)(uintptr_t)s_; \
} while (0)
#define OPT(field, name) do { \
    void *s_ = dynlib_sym(lib, name); \
    if (s_) out->field = (pfn_##field)(uintptr_t)s_; \
} while (0)

    REQ(cuInit, "cuInit");
    REQ(cuDriverGetVersion, "cuDriverGetVersion");
    REQ(cuDeviceGetCount, "cuDeviceGetCount");
    REQ(cuDeviceGet, "cuDeviceGet");
    REQ(cuDeviceGetName, "cuDeviceGetName");
    REQ(cuDeviceTotalMem, "cuDeviceTotalMem_v2");
    REQ(cuDeviceGetAttribute, "cuDeviceGetAttribute");
    {
        void *uuid_s = sym_v2(lib, "cuDeviceGetUuid_v2", "cuDeviceGetUuid");
        if (uuid_s) out->cuDeviceGetUuid = (pfn_cuDeviceGetUuid)(uintptr_t)uuid_s;
    }
    OPT(cuDeviceGetPCIBusId, "cuDeviceGetPCIBusId");
    REQ_V2(cuCtxCreate, "cuCtxCreate_v2", "cuCtxCreate");
    REQ_V2(cuCtxDestroy, "cuCtxDestroy_v2", "cuCtxDestroy");
    REQ(cuCtxSetCurrent, "cuCtxSetCurrent");
    REQ(cuModuleLoadData, "cuModuleLoadData");
    REQ(cuModuleUnload, "cuModuleUnload");
    REQ(cuModuleGetFunction, "cuModuleGetFunction");
    REQ(cuModuleGetGlobal, "cuModuleGetGlobal_v2");
    REQ(cuFuncGetAttribute, "cuFuncGetAttribute");
    REQ(cuStreamCreate, "cuStreamCreate");
    REQ_V2(cuStreamDestroy, "cuStreamDestroy_v2", "cuStreamDestroy");
    REQ(cuStreamSynchronize, "cuStreamSynchronize");
    REQ(cuEventCreate, "cuEventCreate");
    REQ_V2(cuEventDestroy, "cuEventDestroy_v2", "cuEventDestroy");
    REQ(cuEventRecord, "cuEventRecord");
    REQ(cuEventSynchronize, "cuEventSynchronize");
    REQ(cuEventElapsedTime, "cuEventElapsedTime");
    REQ(cuMemAlloc, "cuMemAlloc_v2");
    REQ(cuMemFree, "cuMemFree_v2");
    REQ(cuMemcpyHtoD, "cuMemcpyHtoD_v2");
    REQ(cuMemcpyHtoDAsync, "cuMemcpyHtoDAsync_v2");
    REQ(cuMemcpyDtoH, "cuMemcpyDtoH_v2");
    REQ(cuMemcpyDtoHAsync, "cuMemcpyDtoHAsync_v2");
    REQ(cuMemcpy2DAsync, "cuMemcpy2DAsync_v2");
    REQ(cuLaunchKernel, "cuLaunchKernel");
    OPT(cuGetErrorName, "cuGetErrorName");
    OPT(cuGetErrorString, "cuGetErrorString");
#undef OPT
#undef REQ_V2
#undef REQ
    return 1;
}

static void cuda_load_impl(void) {
#ifdef _WIN32
    static const char *const candidates[] = {"nvcuda.dll"};
#else
    static const char *const candidates[] = {"libcuda.so.1", "libcuda.so"};
#endif
    cuda_err[0] = 0;
    for (size_t i = 0; i < sizeof candidates / sizeof candidates[0]; i++) {
        dynlib_t lib = dynlib_open(candidates[i]);
        if (!lib) continue;
        CudaApi tmp;
        char sym_err[256] = "";
        if (resolve_all_symbols(lib, candidates[i], &tmp, sym_err, sizeof sym_err)) {
            CUresult init_rc = tmp.cuInit(0);
            if (init_rc != CUDA_SUCCESS) {
                snprintf(cuda_err, sizeof cuda_err, "cuInit(0) failed with CUDA error %d", init_rc);
                // EN: Do not unload the driver library or retry an alias after calling cuInit(0).
                // RU: Не выгружаем библиотеку драйвера и не повторяем cuInit(0) на алиасе.
                __atomic_store_n(&cuda_attempted, 1, __ATOMIC_RELEASE);
                return;
            }
            int drv_ver = 0;
            CUresult ver_rc = tmp.cuDriverGetVersion(&drv_ver);
            if (ver_rc != CUDA_SUCCESS || drv_ver <= 0) {
                snprintf(cuda_err, sizeof cuda_err, "cuDriverGetVersion failed (rc=%d, ver=%d)", ver_rc, drv_ver);
                __atomic_store_n(&cuda_attempted, 1, __ATOMIC_RELEASE);
                return;
            }
            g_cu = tmp;
            __atomic_store_n(&cuda_drv_ver, drv_ver, __ATOMIC_RELEASE);
            // EN: Keep the driver library loaded for the process lifetime (same as ocl_loader).
            // RU: Держим библиотеку драйвера загруженной до конца процесса (как в ocl_loader).
            cuda_err[0] = 0;
            __atomic_store_n(&cuda_loaded, 1, __ATOMIC_RELEASE);
            __atomic_store_n(&cuda_attempted, 1, __ATOMIC_RELEASE);
            return;
        }
        dynlib_close(lib);
        if (!cuda_err[0] && sym_err[0]) snprintf(cuda_err, sizeof cuda_err, "%s", sym_err);
    }
    if (!cuda_err[0]) {
#ifdef _WIN32
        snprintf(cuda_err, sizeof cuda_err, "CUDA driver not found (could not load nvcuda.dll)");
#else
        snprintf(cuda_err, sizeof cuda_err, "CUDA driver not found (could not load libcuda.so.1 or libcuda.so)");
#endif
    }
    __atomic_store_n(&cuda_attempted, 1, __ATOMIC_RELEASE);
}

#ifdef _WIN32
static INIT_ONCE cuda_once = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK cuda_init_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    cuda_load_impl();
    return TRUE;
}
#else
static pthread_once_t cuda_once = PTHREAD_ONCE_INIT;
#endif

int cuda_load(char *err, size_t err_cap) {
#ifdef _WIN32
    InitOnceExecuteOnce(&cuda_once, cuda_init_cb, NULL, NULL);
#else
    pthread_once(&cuda_once, cuda_load_impl);
#endif
    int loaded = __atomic_load_n(&cuda_loaded, __ATOMIC_ACQUIRE);
    if (!loaded && err && err_cap > 0) snprintf(err, err_cap, "%s", cuda_err);
    return loaded;
}

int cuda_is_loaded(void) {
    return __atomic_load_n(&cuda_loaded, __ATOMIC_ACQUIRE);
}

const char *cuda_last_error(void) {
    if (!__atomic_load_n(&cuda_attempted, __ATOMIC_ACQUIRE)) return "";
    return cuda_err;
}

const char *cuda_err_name(CUresult rc) {
    const char *s = NULL;
    if (cuda_is_loaded() && g_cu.cuGetErrorName && g_cu.cuGetErrorName(rc, &s) == CUDA_SUCCESS && s)
        return s;
    return "CUDA_ERROR";
}

int cuda_driver_version(void) {
    if (!cuda_is_loaded()) return 0;
    return __atomic_load_n(&cuda_drv_ver, __ATOMIC_ACQUIRE);
}

int cuda_probe_library(const char *lib_name, char *err, size_t err_cap) {
    if (err && err_cap > 0) err[0] = 0;
    if (!lib_name || !lib_name[0]) {
        if (err && err_cap > 0) snprintf(err, err_cap, "empty library name");
        return 0;
    }
    dynlib_t lib = dynlib_open(lib_name);
    if (!lib) {
        if (err && err_cap > 0) snprintf(err, err_cap, "could not load library '%s'", lib_name);
        return 0;
    }
    CudaApi tmp;
    int ok = resolve_all_symbols(lib, lib_name, &tmp, err, err_cap);
    dynlib_close(lib);
    return ok;
}
