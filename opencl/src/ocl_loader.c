// EN: ocl_loader.c - dynamic OpenCL 1.2 ICD loader (see ocl_loader.h). Loads all required
// EN: entry points through platform.c's dynlib_* helpers and rejects incomplete (< OpenCL 1.2)
// EN: libraries cleanly instead of leaving partial function pointers in g_cl.
// RU: ocl_loader.c - динамический загрузчик OpenCL 1.2 ICD (см. ocl_loader.h). Загружает все
// RU: нужные точки входа через dynlib_* из platform.c и чисто отвергает неполные (< OpenCL 1.2)
// RU: библиотеки, не оставляя частичных указателей в g_cl.
#include "sv.h"
#include "platform.h"
#include "ocl_loader.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

ClApi g_cl;

static int ocl_loaded;
static int ocl_attempted;
static char ocl_err[256];

static int resolve_all_symbols(dynlib_t lib, const char *lib_name, ClApi *out, char *err, size_t err_cap) {
    memset(out, 0, sizeof *out);
#define LOAD_SYM(fn) do { \
    void *sym_ = dynlib_sym(lib, #fn); \
    if (!sym_) { \
        if (err && err_cap > 0) \
            snprintf(err, err_cap, "OpenCL library '%s' is missing required OpenCL 1.2 symbol '%s'", lib_name, #fn); \
        memset(out, 0, sizeof *out); \
        return 0; \
    } \
    out->fn = (pfn_##fn)(uintptr_t)sym_; \
} while (0)

    LOAD_SYM(clGetPlatformIDs);
    LOAD_SYM(clGetDeviceIDs);
    LOAD_SYM(clGetDeviceInfo);
    LOAD_SYM(clCreateContext);
    LOAD_SYM(clReleaseContext);
    LOAD_SYM(clCreateCommandQueue);
    LOAD_SYM(clReleaseCommandQueue);
    LOAD_SYM(clCreateProgramWithSource);
    LOAD_SYM(clBuildProgram);
    LOAD_SYM(clGetProgramBuildInfo);
    LOAD_SYM(clReleaseProgram);
    LOAD_SYM(clCreateKernel);
    LOAD_SYM(clReleaseKernel);
    LOAD_SYM(clGetKernelWorkGroupInfo);
    LOAD_SYM(clCreateBuffer);
    LOAD_SYM(clReleaseMemObject);
    LOAD_SYM(clEnqueueWriteBuffer);
    LOAD_SYM(clEnqueueReadBuffer);
    LOAD_SYM(clEnqueueReadBufferRect);
    LOAD_SYM(clSetKernelArg);
    LOAD_SYM(clEnqueueNDRangeKernel);
    LOAD_SYM(clFlush);
    LOAD_SYM(clFinish);
    LOAD_SYM(clWaitForEvents);
    LOAD_SYM(clGetEventProfilingInfo);
    LOAD_SYM(clReleaseEvent);
#undef LOAD_SYM
    return 1;
}

static void ocl_load_impl(void) {
#ifdef _WIN32
    static const char *const candidates[] = {"OpenCL.dll"};
#else
    static const char *const candidates[] = {"libOpenCL.so.1", "libOpenCL.so"};
#endif
    ocl_err[0] = 0;
    for (size_t i = 0; i < sizeof candidates / sizeof candidates[0]; i++) {
        dynlib_t lib = dynlib_open(candidates[i]);
        if (!lib) continue;
        ClApi tmp;
        char sym_err[256] = "";
        if (resolve_all_symbols(lib, candidates[i], &tmp, sym_err, sizeof sym_err)) {
            g_cl = tmp;
            // EN: keep the ICD library loaded for the lifetime of the process so OpenCL
            // EN: drivers never crash during atexit/DLL teardown.
            // RU: держим библиотеку ICD загруженной до конца жизни процесса, чтобы драйверы
            // RU: OpenCL не падали при atexit/выгрузке DLL.
            ocl_err[0] = 0;
            __atomic_store_n(&ocl_loaded, 1, __ATOMIC_RELEASE);
            __atomic_store_n(&ocl_attempted, 1, __ATOMIC_RELEASE);
            return;
        }
        dynlib_close(lib);
        if (!ocl_err[0] && sym_err[0]) snprintf(ocl_err, sizeof ocl_err, "%s", sym_err);
    }
    if (!ocl_err[0]) {
#ifdef _WIN32
        snprintf(ocl_err, sizeof ocl_err, "OpenCL runtime not found (could not load OpenCL.dll)");
#else
        snprintf(ocl_err, sizeof ocl_err, "OpenCL runtime not found (could not load libOpenCL.so.1 or libOpenCL.so)");
#endif
    }
    __atomic_store_n(&ocl_attempted, 1, __ATOMIC_RELEASE);
}

#ifdef _WIN32
static INIT_ONCE ocl_once = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK ocl_init_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    ocl_load_impl();
    return TRUE;
}
#else
static pthread_once_t ocl_once = PTHREAD_ONCE_INIT;
#endif

int ocl_load(char *err, size_t err_cap) {
#ifdef _WIN32
    InitOnceExecuteOnce(&ocl_once, ocl_init_cb, NULL, NULL);
#else
    pthread_once(&ocl_once, ocl_load_impl);
#endif
    int loaded = __atomic_load_n(&ocl_loaded, __ATOMIC_ACQUIRE);
    if (!loaded && err && err_cap > 0) snprintf(err, err_cap, "%s", ocl_err);
    return loaded;
}

int ocl_is_loaded(void) {
    return __atomic_load_n(&ocl_loaded, __ATOMIC_ACQUIRE);
}

const char *ocl_last_error(void) {
    if (!__atomic_load_n(&ocl_attempted, __ATOMIC_ACQUIRE)) return "";
    return ocl_err;
}

int ocl_probe_library(const char *lib_name, char *err, size_t err_cap) {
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
    ClApi tmp;
    int ok = resolve_all_symbols(lib, lib_name, &tmp, err, err_cap);
    dynlib_close(lib);
    return ok;
}
