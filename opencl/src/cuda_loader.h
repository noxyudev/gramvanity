// EN: cuda_loader.h - dynamic runtime loader for the NVIDIA CUDA Driver API (nvcuda.dll on
// EN: Windows, libcuda.so.1 on Linux). Declares minimal ABI-stable types and constants directly
// EN: so normal builds (`make -C opencl`) need zero CUDA SDK headers or libraries.
// RU: cuda_loader.h - динамический загрузчик NVIDIA CUDA Driver API (nvcuda.dll на Windows,
// RU: libcuda.so.1 на Linux). Объявляет минимальные ABI-стабильные типы и константы напрямую,
// RU: поэтому обычная сборка (`make -C opencl`) не требует заголовков и библиотек CUDA SDK.
#ifndef SV_CUDA_LOADER_H
#define SV_CUDA_LOADER_H

#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
#define CUDAAPI __stdcall
#else
#define CUDAAPI
#endif

typedef int      CUresult;
typedef int      CUdevice;
typedef struct CUctx_st    *CUcontext;
typedef struct CUmod_st    *CUmodule;
typedef struct CUfunc_st   *CUfunction;
typedef struct CUstream_st *CUstream;
typedef struct CUevent_st  *CUevent;
typedef uint64_t CUdeviceptr;

typedef struct {
    char bytes[16];
} CUuuid_st;

typedef struct {
    size_t srcXInBytes;
    size_t srcY;
    int    srcMemoryType; // 1=HOST, 2=DEVICE
    const void *srcHost;
    CUdeviceptr srcDevice;
    void  *srcArray;
    size_t srcPitch;

    size_t dstXInBytes;
    size_t dstY;
    int    dstMemoryType;
    void  *dstHost;
    CUdeviceptr dstDevice;
    void  *dstArray;
    size_t dstPitch;

    size_t WidthInBytes;
    size_t Height;
} CUDA_MEMCPY2D_st;

enum {
    CUDA_SUCCESS = 0,
    CU_MEMORYTYPE_HOST   = 1,
    CU_MEMORYTYPE_DEVICE = 2,
    CU_EVENT_DEFAULT     = 0,
    CU_STREAM_DEFAULT    = 0,
    CU_CTX_SCHED_AUTO    = 0,
    CU_DEVICE_ATTRIBUTE_MULTIPROCESSOR_COUNT = 16,
    CU_DEVICE_ATTRIBUTE_INTEGRATED           = 18,
    CU_DEVICE_ATTRIBUTE_PCI_BUS_ID                 = 33,
    CU_DEVICE_ATTRIBUTE_PCI_DEVICE_ID              = 34,
    CU_DEVICE_ATTRIBUTE_PCI_DOMAIN_ID              = 50,
    CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR   = 75,
    CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR   = 76,
    CU_FUNC_ATTRIBUTE_MAX_THREADS_PER_BLOCK        = 0,
};

typedef CUresult (CUDAAPI *pfn_cuInit)(unsigned int flags);
typedef CUresult (CUDAAPI *pfn_cuDriverGetVersion)(int *driverVersion);
typedef CUresult (CUDAAPI *pfn_cuDeviceGetCount)(int *count);
typedef CUresult (CUDAAPI *pfn_cuDeviceGet)(CUdevice *device, int ordinal);
typedef CUresult (CUDAAPI *pfn_cuDeviceGetName)(char *name, int len, CUdevice dev);
typedef CUresult (CUDAAPI *pfn_cuDeviceTotalMem)(size_t *bytes, CUdevice dev);
typedef CUresult (CUDAAPI *pfn_cuDeviceGetAttribute)(int *pi, int attrib, CUdevice dev);
typedef CUresult (CUDAAPI *pfn_cuDeviceGetUuid)(CUuuid_st *uuid, CUdevice dev);
typedef CUresult (CUDAAPI *pfn_cuDeviceGetPCIBusId)(char *pciBusId, int len, CUdevice dev);
typedef CUresult (CUDAAPI *pfn_cuCtxCreate)(CUcontext *pctx, unsigned int flags, CUdevice dev);
typedef CUresult (CUDAAPI *pfn_cuCtxDestroy)(CUcontext ctx);
typedef CUresult (CUDAAPI *pfn_cuCtxSetCurrent)(CUcontext ctx);
typedef CUresult (CUDAAPI *pfn_cuModuleLoadData)(CUmodule *module, const void *image);
typedef CUresult (CUDAAPI *pfn_cuModuleUnload)(CUmodule hmod);
typedef CUresult (CUDAAPI *pfn_cuModuleGetFunction)(CUfunction *hfunc, CUmodule hmod, const char *name);
typedef CUresult (CUDAAPI *pfn_cuModuleGetGlobal)(CUdeviceptr *dptr, size_t *bytes, CUmodule hmod, const char *name);
typedef CUresult (CUDAAPI *pfn_cuFuncGetAttribute)(int *pi, int attrib, CUfunction hfunc);
typedef CUresult (CUDAAPI *pfn_cuStreamCreate)(CUstream *phStream, unsigned int flags);
typedef CUresult (CUDAAPI *pfn_cuStreamDestroy)(CUstream hStream);
typedef CUresult (CUDAAPI *pfn_cuStreamSynchronize)(CUstream hStream);
typedef CUresult (CUDAAPI *pfn_cuEventCreate)(CUevent *phEvent, unsigned int flags);
typedef CUresult (CUDAAPI *pfn_cuEventDestroy)(CUevent hEvent);
typedef CUresult (CUDAAPI *pfn_cuEventRecord)(CUevent hEvent, CUstream hStream);
typedef CUresult (CUDAAPI *pfn_cuEventSynchronize)(CUevent hEvent);
typedef CUresult (CUDAAPI *pfn_cuEventElapsedTime)(float *pMilliseconds, CUevent hStart, CUevent hEnd);
typedef CUresult (CUDAAPI *pfn_cuMemAlloc)(CUdeviceptr *dptr, size_t bytesize);
typedef CUresult (CUDAAPI *pfn_cuMemFree)(CUdeviceptr dptr);
typedef CUresult (CUDAAPI *pfn_cuMemcpyHtoD)(CUdeviceptr dstDevice, const void *srcHost, size_t ByteCount);
typedef CUresult (CUDAAPI *pfn_cuMemcpyHtoDAsync)(CUdeviceptr dstDevice, const void *srcHost, size_t ByteCount, CUstream hStream);
typedef CUresult (CUDAAPI *pfn_cuMemcpyDtoH)(void *dstHost, CUdeviceptr srcDevice, size_t ByteCount);
typedef CUresult (CUDAAPI *pfn_cuMemcpyDtoHAsync)(void *dstHost, CUdeviceptr srcDevice, size_t ByteCount, CUstream hStream);
typedef CUresult (CUDAAPI *pfn_cuMemcpy2DAsync)(const CUDA_MEMCPY2D_st *pCopy, CUstream hStream);
typedef CUresult (CUDAAPI *pfn_cuLaunchKernel)(CUfunction f,
                                               unsigned int gridDimX, unsigned int gridDimY, unsigned int gridDimZ,
                                               unsigned int blockDimX, unsigned int blockDimY, unsigned int blockDimZ,
                                               unsigned int sharedMemBytes, CUstream hStream,
                                               void **kernelParams, void **extra);
typedef CUresult (CUDAAPI *pfn_cuGetErrorName)(CUresult error, const char **pStr);
typedef CUresult (CUDAAPI *pfn_cuGetErrorString)(CUresult error, const char **pStr);

typedef struct {
    pfn_cuInit               cuInit;
    pfn_cuDriverGetVersion   cuDriverGetVersion;
    pfn_cuDeviceGetCount     cuDeviceGetCount;
    pfn_cuDeviceGet          cuDeviceGet;
    pfn_cuDeviceGetName      cuDeviceGetName;
    pfn_cuDeviceTotalMem     cuDeviceTotalMem;
    pfn_cuDeviceGetAttribute cuDeviceGetAttribute;
    pfn_cuDeviceGetUuid      cuDeviceGetUuid; // EN: optional | RU: опционально
    pfn_cuDeviceGetPCIBusId  cuDeviceGetPCIBusId; // EN: optional | RU: опционально
    pfn_cuCtxCreate          cuCtxCreate;
    pfn_cuCtxDestroy         cuCtxDestroy;
    pfn_cuCtxSetCurrent      cuCtxSetCurrent;
    pfn_cuModuleLoadData     cuModuleLoadData;
    pfn_cuModuleUnload       cuModuleUnload;
    pfn_cuModuleGetFunction  cuModuleGetFunction;
    pfn_cuModuleGetGlobal    cuModuleGetGlobal;
    pfn_cuFuncGetAttribute   cuFuncGetAttribute;
    pfn_cuStreamCreate       cuStreamCreate;
    pfn_cuStreamDestroy      cuStreamDestroy;
    pfn_cuStreamSynchronize  cuStreamSynchronize;
    pfn_cuEventCreate        cuEventCreate;
    pfn_cuEventDestroy       cuEventDestroy;
    pfn_cuEventRecord        cuEventRecord;
    pfn_cuEventSynchronize   cuEventSynchronize;
    pfn_cuEventElapsedTime   cuEventElapsedTime;
    pfn_cuMemAlloc           cuMemAlloc;
    pfn_cuMemFree            cuMemFree;
    pfn_cuMemcpyHtoD         cuMemcpyHtoD;
    pfn_cuMemcpyHtoDAsync    cuMemcpyHtoDAsync;
    pfn_cuMemcpyDtoH         cuMemcpyDtoH;
    pfn_cuMemcpyDtoHAsync    cuMemcpyDtoHAsync;
    pfn_cuMemcpy2DAsync      cuMemcpy2DAsync;
    pfn_cuLaunchKernel       cuLaunchKernel;
    pfn_cuGetErrorName       cuGetErrorName;   // EN: optional | RU: опционально
    pfn_cuGetErrorString     cuGetErrorString; // EN: optional | RU: опционально
} CudaApi;

extern CudaApi g_cu;

// EN: Thread-safe, idempotent CUDA Driver API loader. Returns 1 when loaded, 0 otherwise.
// RU: Потокобезопасный идемпотентный загрузчик CUDA Driver API. 1 при успехе, иначе 0.
int cuda_load(char *err, size_t err_cap);
int cuda_is_loaded(void);
const char *cuda_last_error(void);
// EN: Human-readable CUDA error helper (returns "CUDA_ERROR" when cuGetErrorName is absent).
// RU: Читаемая строка ошибки CUDA (при отсутствии cuGetErrorName возвращает "CUDA_ERROR").
const char *cuda_err_name(CUresult rc);
// EN: Reported CUDA driver version (e.g. 13010 for CUDA 13.1), or 0 if not loaded.
// RU: Версия драйвера CUDA (например 13010 для CUDA 13.1), или 0 если драйвер не загружен.
int cuda_driver_version(void);
// EN: Probes an explicit library path without touching g_cu (used by --selftest-det).
// RU: Проверяет явный путь к библиотеке, не трогая g_cu (используется в --selftest-det).
int cuda_probe_library(const char *lib_name, char *err, size_t err_cap);

#endif
