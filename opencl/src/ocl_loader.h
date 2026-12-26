// EN: ocl_loader.h - dynamic runtime loader for the OpenCL 1.2 ICD library (OpenCL.dll on
// EN: Windows, libOpenCL.so.1 / libOpenCL.so on POSIX). Removing the direct -lOpenCL link
// EN: lets CPU-only commands (--selftest-det, --pattern-info, --reveal, --list-devices) start
// EN: cleanly even on machines without an OpenCL driver or ICD installed.
// RU: ocl_loader.h - динамический загрузчик библиотеки OpenCL 1.2 ICD (OpenCL.dll на Windows,
// RU: libOpenCL.so.1 / libOpenCL.so на POSIX). Отказ от прямой линковки -lOpenCL позволяет
// RU: CPU-командам (--selftest-det, --pattern-info, --reveal, --list-devices) чисто
// RU: запускаться даже на машинах без установленного драйвера или ICD OpenCL.
#ifndef SV_OCL_LOADER_H
#define SV_OCL_LOADER_H

#ifndef CL_TARGET_OPENCL_VERSION
#define CL_TARGET_OPENCL_VERSION 120
#endif
#ifndef CL_SILENCE_DEPRECATION
#define CL_SILENCE_DEPRECATION
#endif

#include <CL/cl.h>
#include <CL/cl_ext.h>
#include <stddef.h>

typedef cl_int (CL_API_CALL *pfn_clGetPlatformIDs)(cl_uint, cl_platform_id *, cl_uint *);
typedef cl_int (CL_API_CALL *pfn_clGetDeviceIDs)(cl_platform_id, cl_device_type, cl_uint, cl_device_id *, cl_uint *);
typedef cl_int (CL_API_CALL *pfn_clGetDeviceInfo)(cl_device_id, cl_device_info, size_t, void *, size_t *);
typedef cl_context (CL_API_CALL *pfn_clCreateContext)(const cl_context_properties *, cl_uint, const cl_device_id *,
                                                      void (CL_CALLBACK *)(const char *, const void *, size_t, void *),
                                                      void *, cl_int *);
typedef cl_int (CL_API_CALL *pfn_clReleaseContext)(cl_context);
typedef cl_command_queue (CL_API_CALL *pfn_clCreateCommandQueue)(cl_context, cl_device_id, cl_command_queue_properties, cl_int *);
typedef cl_int (CL_API_CALL *pfn_clReleaseCommandQueue)(cl_command_queue);
typedef cl_program (CL_API_CALL *pfn_clCreateProgramWithSource)(cl_context, cl_uint, const char **, const size_t *, cl_int *);
typedef cl_int (CL_API_CALL *pfn_clBuildProgram)(cl_program, cl_uint, const cl_device_id *, const char *,
                                                 void (CL_CALLBACK *)(cl_program, void *), void *);
typedef cl_int (CL_API_CALL *pfn_clGetProgramBuildInfo)(cl_program, cl_device_id, cl_program_build_info, size_t, void *, size_t *);
typedef cl_int (CL_API_CALL *pfn_clReleaseProgram)(cl_program);
typedef cl_kernel (CL_API_CALL *pfn_clCreateKernel)(cl_program, const char *, cl_int *);
typedef cl_int (CL_API_CALL *pfn_clReleaseKernel)(cl_kernel);
typedef cl_int (CL_API_CALL *pfn_clGetKernelWorkGroupInfo)(cl_kernel, cl_device_id, cl_kernel_work_group_info, size_t, void *, size_t *);
typedef cl_mem (CL_API_CALL *pfn_clCreateBuffer)(cl_context, cl_mem_flags, size_t, void *, cl_int *);
typedef cl_int (CL_API_CALL *pfn_clReleaseMemObject)(cl_mem);
typedef cl_int (CL_API_CALL *pfn_clEnqueueWriteBuffer)(cl_command_queue, cl_mem, cl_bool, size_t, size_t, const void *,
                                                       cl_uint, const cl_event *, cl_event *);
typedef cl_int (CL_API_CALL *pfn_clEnqueueReadBuffer)(cl_command_queue, cl_mem, cl_bool, size_t, size_t, void *,
                                                      cl_uint, const cl_event *, cl_event *);
typedef cl_int (CL_API_CALL *pfn_clEnqueueReadBufferRect)(cl_command_queue, cl_mem, cl_bool, const size_t *, const size_t *,
                                                          const size_t *, size_t, size_t, size_t, size_t, void *,
                                                          cl_uint, const cl_event *, cl_event *);
typedef cl_int (CL_API_CALL *pfn_clSetKernelArg)(cl_kernel, cl_uint, size_t, const void *);
typedef cl_int (CL_API_CALL *pfn_clEnqueueNDRangeKernel)(cl_command_queue, cl_kernel, cl_uint, const size_t *, const size_t *,
                                                         const size_t *, cl_uint, const cl_event *, cl_event *);
typedef cl_int (CL_API_CALL *pfn_clFlush)(cl_command_queue);
typedef cl_int (CL_API_CALL *pfn_clFinish)(cl_command_queue);
typedef cl_int (CL_API_CALL *pfn_clWaitForEvents)(cl_uint, const cl_event *);
typedef cl_int (CL_API_CALL *pfn_clGetEventProfilingInfo)(cl_event, cl_profiling_info, size_t, void *, size_t *);
typedef cl_int (CL_API_CALL *pfn_clReleaseEvent)(cl_event);

typedef struct {
    pfn_clGetPlatformIDs          clGetPlatformIDs;
    pfn_clGetDeviceIDs            clGetDeviceIDs;
    pfn_clGetDeviceInfo           clGetDeviceInfo;
    pfn_clCreateContext           clCreateContext;
    pfn_clReleaseContext          clReleaseContext;
    pfn_clCreateCommandQueue      clCreateCommandQueue;
    pfn_clReleaseCommandQueue     clReleaseCommandQueue;
    pfn_clCreateProgramWithSource clCreateProgramWithSource;
    pfn_clBuildProgram            clBuildProgram;
    pfn_clGetProgramBuildInfo     clGetProgramBuildInfo;
    pfn_clReleaseProgram          clReleaseProgram;
    pfn_clCreateKernel            clCreateKernel;
    pfn_clReleaseKernel           clReleaseKernel;
    pfn_clGetKernelWorkGroupInfo  clGetKernelWorkGroupInfo;
    pfn_clCreateBuffer            clCreateBuffer;
    pfn_clReleaseMemObject        clReleaseMemObject;
    pfn_clEnqueueWriteBuffer      clEnqueueWriteBuffer;
    pfn_clEnqueueReadBuffer       clEnqueueReadBuffer;
    pfn_clEnqueueReadBufferRect   clEnqueueReadBufferRect;
    pfn_clSetKernelArg            clSetKernelArg;
    pfn_clEnqueueNDRangeKernel    clEnqueueNDRangeKernel;
    pfn_clFlush                   clFlush;
    pfn_clFinish                  clFinish;
    pfn_clWaitForEvents           clWaitForEvents;
    pfn_clGetEventProfilingInfo   clGetEventProfilingInfo;
    pfn_clReleaseEvent            clReleaseEvent;
} ClApi;

extern ClApi g_cl;

// EN: Thread-safe, idempotent OpenCL 1.2 loader. Returns 1 when all required symbols were
// EN: resolved into g_cl, 0 otherwise (filling err with a short diagnostic when non-NULL).
// RU: Потокобезопасный идемпотентный загрузчик OpenCL 1.2. Возвращает 1, если все нужные
// RU: символы загружены в g_cl, иначе 0 (записывая короткую диагностику в err, если не NULL).
int ocl_load(char *err, size_t err_cap);

// EN: 1 when ocl_load() succeeded, 0 otherwise (does not trigger loading).
// RU: 1, если ocl_load() завершился успешно, иначе 0 (не запускает загрузку).
int ocl_is_loaded(void);

// EN: Diagnostic from the one-time load attempt ("" when loaded or not yet attempted).
// RU: Диагностика однократной попытки загрузки ("" при успехе или до первой попытки).
const char *ocl_last_error(void);

// EN: Probes a single named library for the complete OpenCL 1.2 symbol table without touching
// EN: g_cl, then closes the handle. Exposed for --selftest-det to verify missing-library and
// EN: incomplete-symbol (< OpenCL 1.2) handling deterministically without a GPU.
// RU: Проверяет одну указанную библиотеку на полноту таблицы символов OpenCL 1.2, не меняя
// RU: g_cl, и закрывает хэндл. Экспортировано для --selftest-det для проверки отказов при
// RU: отсутствующей библиотеке и неполном наборе символов (< OpenCL 1.2) без GPU.
int ocl_probe_library(const char *lib_name, char *err, size_t err_cap);

#endif
