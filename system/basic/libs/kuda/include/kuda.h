/*
 * kuda.h - KUDA Driver API compatible header (EwokOS libkuda, M0 subset).
 *
 * Types, enum values and function signatures follow NVIDIA's kuda.h so KUDA
 * driver-API sources compile unchanged against this library.  The _v2 naming
 * convention and the plain-name #define aliases match NVIDIA's header.
 *
 * M0 scope: init/device/context, cubin module load, function query, memory
 * management, kernel launch, streams and events.  Not implemented: PTX JIT
 * (compile offline with nvcc -cubin), arrays/textures, graphics interop,
 * unified/managed memory, IPC, graphs.  Hardware paths return
 * KUDA_ERROR_NOT_SUPPORTED until the nvgpu GR driver (M1) lands; the cubin
 * loader, QMD builder and API dispatch are fully functional without a GPU.
 *
 * Deviations from NVIDIA: the current context is process-wide, not
 * per-thread, and the library is not thread-safe; destroying a context
 * releases its modules, streams, events and device memory.
 */
#ifndef __kuda_h__
#define __kuda_h__

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define KUDA_VERSION 12000

typedef int CUdevice;
typedef unsigned long long CUdeviceptr;
typedef struct CUctx_st *CUcontext;
typedef struct CUmod_st *CUmodule;
typedef struct CUfunc_st *CUfunction;
typedef struct CUstream_st *CUstream;
typedef struct CUevent_st *CUevent;

typedef enum kudaError_enum {
    KUDA_SUCCESS                  = 0,
    KUDA_ERROR_INVALID_VALUE      = 1,
    KUDA_ERROR_OUT_OF_MEMORY      = 2,
    KUDA_ERROR_NOT_INITIALIZED    = 3,
    KUDA_ERROR_DEINITIALIZED      = 4,
    KUDA_ERROR_NO_DEVICE          = 100,
    KUDA_ERROR_INVALID_DEVICE     = 101,
    KUDA_ERROR_INVALID_IMAGE      = 200,
    KUDA_ERROR_INVALID_CONTEXT    = 201,
    KUDA_ERROR_NO_BINARY_FOR_GPU  = 209,
    KUDA_ERROR_INVALID_PTX        = 218,
    KUDA_ERROR_INVALID_SOURCE     = 300,
    KUDA_ERROR_FILE_NOT_FOUND     = 301,
    KUDA_ERROR_INVALID_HANDLE     = 400,
    KUDA_ERROR_NOT_FOUND          = 500,
    KUDA_ERROR_NOT_READY          = 600,
    KUDA_ERROR_LAUNCH_OUT_OF_RESOURCES = 701,
    KUDA_ERROR_CONTEXT_IS_DESTROYED = 709,
    KUDA_ERROR_LAUNCH_FAILED      = 719,
    KUDA_ERROR_NOT_SUPPORTED      = 801,
    KUDA_ERROR_UNKNOWN            = 999
} CUresult;

typedef enum CUdevice_attribute_enum {
    KU_DEVICE_ATTRIBUTE_MAX_THREADS_PER_BLOCK            = 1,
    KU_DEVICE_ATTRIBUTE_MAX_BLOCK_DIM_X                  = 2,
    KU_DEVICE_ATTRIBUTE_MAX_BLOCK_DIM_Y                  = 3,
    KU_DEVICE_ATTRIBUTE_MAX_BLOCK_DIM_Z                  = 4,
    KU_DEVICE_ATTRIBUTE_MAX_GRID_DIM_X                   = 5,
    KU_DEVICE_ATTRIBUTE_MAX_GRID_DIM_Y                   = 6,
    KU_DEVICE_ATTRIBUTE_MAX_GRID_DIM_Z                   = 7,
    KU_DEVICE_ATTRIBUTE_MAX_SHARED_MEMORY_PER_BLOCK      = 8,
    KU_DEVICE_ATTRIBUTE_TOTAL_CONSTANT_MEMORY            = 9,
    KU_DEVICE_ATTRIBUTE_WARP_SIZE                        = 10,
    KU_DEVICE_ATTRIBUTE_MAX_REGISTERS_PER_BLOCK          = 12,
    KU_DEVICE_ATTRIBUTE_CLOCK_RATE                       = 13,
    KU_DEVICE_ATTRIBUTE_MULTIPROCESSOR_COUNT             = 16,
    KU_DEVICE_ATTRIBUTE_INTEGRATED                       = 18,
    KU_DEVICE_ATTRIBUTE_CAN_MAP_HOST_MEMORY              = 19,
    KU_DEVICE_ATTRIBUTE_CONCURRENT_KERNELS               = 31,
    KU_DEVICE_ATTRIBUTE_MEMORY_CLOCK_RATE                = 36,
    KU_DEVICE_ATTRIBUTE_GLOBAL_MEMORY_BUS_WIDTH          = 37,
    KU_DEVICE_ATTRIBUTE_L2_CACHE_SIZE                    = 38,
    KU_DEVICE_ATTRIBUTE_MAX_THREADS_PER_MULTIPROCESSOR   = 39,
    KU_DEVICE_ATTRIBUTE_ASYNC_ENGINE_COUNT               = 40,
    KU_DEVICE_ATTRIBUTE_UNIFIED_ADDRESSING               = 41,
    KU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR         = 75,
    KU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR         = 76,
    KU_DEVICE_ATTRIBUTE_MAX_SHARED_MEMORY_PER_MULTIPROCESSOR = 81,
    KU_DEVICE_ATTRIBUTE_MAX_REGISTERS_PER_MULTIPROCESSOR = 82,
    KU_DEVICE_ATTRIBUTE_COOPERATIVE_LAUNCH               = 95,
    KU_DEVICE_ATTRIBUTE_MAX_SHARED_MEMORY_PER_BLOCK_OPTIN = 97,
    KU_DEVICE_ATTRIBUTE_MAX_BLOCKS_PER_MULTIPROCESSOR    = 106,
    KU_DEVICE_ATTRIBUTE_RESERVED_SHARED_MEMORY_PER_BLOCK = 111
} CUdevice_attribute;

typedef enum CUfunction_attribute_enum {
    KU_FUNC_ATTRIBUTE_MAX_THREADS_PER_BLOCK      = 0,
    KU_FUNC_ATTRIBUTE_SHARED_SIZE_BYTES          = 1,
    KU_FUNC_ATTRIBUTE_CONST_SIZE_BYTES           = 2,
    KU_FUNC_ATTRIBUTE_LOCAL_SIZE_BYTES           = 3,
    KU_FUNC_ATTRIBUTE_NUM_REGS                   = 4,
    KU_FUNC_ATTRIBUTE_PTX_VERSION                = 5,
    KU_FUNC_ATTRIBUTE_BINARY_VERSION             = 6,
    KU_FUNC_ATTRIBUTE_MAX_DYNAMIC_SHARED_SIZE_BYTES = 8,
    KU_FUNC_ATTRIBUTE_PREFERRED_SHARED_MEMORY_CARVEOUT = 9
} CUfunction_attribute;

/* kuCtxCreate flags */
#define KU_CTX_SCHED_AUTO        0x00
#define KU_CTX_SCHED_SPIN        0x01
#define KU_CTX_SCHED_YIELD       0x02
#define KU_CTX_SCHED_BLOCKING_SYNC 0x04
#define KU_CTX_MAP_HOST          0x08
#define KU_CTX_LMEM_RESIZE_TO_MAX 0x10

/* kuStreamCreate flags */
#define KU_STREAM_DEFAULT        0x0
#define KU_STREAM_NON_BLOCKING   0x1

/* kuEventCreate flags */
#define KU_EVENT_DEFAULT         0x0
#define KU_EVENT_BLOCKING_SYNC   0x1
#define KU_EVENT_DISABLE_TIMING  0x2
#define KU_EVENT_INTERPROCESS    0x4

/* kuLaunchKernel extra parameter list */
#define KU_LAUNCH_PARAM_END            ((void *)0x00)
#define KU_LAUNCH_PARAM_BUFFER_POINTER ((void *)0x01)
#define KU_LAUNCH_PARAM_BUFFER_SIZE    ((void *)0x02)

/* kuOccupancy* flags */
typedef enum CUoccupancy_flags_enum {
    KU_OCCUPANCY_DEFAULT                        = 0x00,
    KU_OCCUPANCY_DISABLE_CACHING_OVERRIDE       = 0x01
} CUoccupancy_flags;

/* Block size -> per-block dynamic shared memory size, for kuOccupancy*. */
typedef size_t (*CUoccupancyB2DSize)(int blockSize);

CUresult kuInit(unsigned int Flags);
CUresult kuDriverGetVersion(int *driverVersion);

CUresult kuDeviceGetCount(int *count);
CUresult kuDeviceGet(CUdevice *device, int ordinal);
CUresult kuDeviceGetName(char *name, int len, CUdevice dev);
CUresult kuDeviceTotalMem_v2(size_t *bytes, CUdevice dev);
CUresult kuDeviceGetAttribute(int *pi, CUdevice_attribute attrib, CUdevice dev);
CUresult kuDeviceComputeCapability(int *major, int *minor, CUdevice dev);

CUresult kuCtxCreate_v2(CUcontext *pctx, unsigned int flags, CUdevice dev);
CUresult kuCtxDestroy_v2(CUcontext ctx);
CUresult kuCtxSetCurrent(CUcontext ctx);
CUresult kuCtxGetCurrent(CUcontext *pctx);
CUresult kuCtxSynchronize(void);
CUresult kuCtxGetDevice(CUdevice *device);

CUresult kuModuleLoad(CUmodule *module, const char *fname);
CUresult kuModuleLoadData(CUmodule *module, const void *image);
CUresult kuModuleUnload(CUmodule hmod);
CUresult kuModuleGetFunction(CUfunction *hfunc, CUmodule hmod, const char *name);

CUresult kuFuncGetAttribute(int *pi, CUfunction_attribute attrib, CUfunction hfunc);
CUresult kuFuncSetAttribute(CUfunction hfunc, CUfunction_attribute attrib, int value);

CUresult kuOccupancyMaxActiveBlocksPerMultiprocessor(int *numBlocks, CUfunction func,
                                                     int blockSize, size_t dynamicSMemSize);
CUresult kuOccupancyMaxActiveBlocksPerMultiprocessorWithFlags(int *numBlocks, CUfunction func,
                                                              int blockSize, size_t dynamicSMemSize,
                                                              unsigned int flags);
CUresult kuOccupancyMaxPotentialBlockSize(int *minGridSize, int *blockSize, CUfunction func,
                                          CUoccupancyB2DSize blockSizeToDynamicSMemSize,
                                          size_t dynamicSMemSize, int blockSizeLimit);
CUresult kuOccupancyMaxPotentialBlockSizeWithFlags(int *minGridSize, int *blockSize, CUfunction func,
                                                   CUoccupancyB2DSize blockSizeToDynamicSMemSize,
                                                   size_t dynamicSMemSize, int blockSizeLimit,
                                                   unsigned int flags);

CUresult kuMemAlloc_v2(CUdeviceptr *dptr, size_t bytesize);
CUresult kuMemFree_v2(CUdeviceptr dptr);
CUresult kuMemGetInfo_v2(size_t *free, size_t *total);
CUresult kuMemcpyHtoD_v2(CUdeviceptr dstDevice, const void *srcHost, size_t ByteCount);
CUresult kuMemcpyDtoH_v2(void *dstHost, CUdeviceptr srcDevice, size_t ByteCount);
CUresult kuMemcpyDtoD_v2(CUdeviceptr dstDevice, CUdeviceptr srcDevice, size_t ByteCount);
CUresult kuMemsetD8_v2(CUdeviceptr dstDevice, unsigned char uc, size_t N);
CUresult kuMemsetD32_v2(CUdeviceptr dstDevice, unsigned int ui, size_t N);

CUresult kuLaunchKernel(CUfunction f,
                        unsigned int gridDimX, unsigned int gridDimY, unsigned int gridDimZ,
                        unsigned int blockDimX, unsigned int blockDimY, unsigned int blockDimZ,
                        unsigned int sharedMemBytes, CUstream hStream,
                        void **kernelParams, void **extra);

CUresult kuStreamCreate(CUstream *phStream, unsigned int Flags);
CUresult kuStreamDestroy_v2(CUstream hStream);
CUresult kuStreamSynchronize(CUstream hStream);
CUresult kuStreamQuery(CUstream hStream);
CUresult kuStreamWaitEvent(CUstream hStream, CUevent hEvent, unsigned int Flags);

CUresult kuEventCreate(CUevent *phEvent, unsigned int Flags);
CUresult kuEventDestroy_v2(CUevent hEvent);
CUresult kuEventRecord(CUevent hEvent, CUstream hStream);
CUresult kuEventSynchronize(CUevent hEvent);
CUresult kuEventQuery(CUevent hEvent);
CUresult kuEventElapsedTime(float *pMilliseconds, CUevent hStart, CUevent hEnd);

CUresult kuGetErrorString(CUresult error, const char **pStr);
CUresult kuGetErrorName(CUresult error, const char **pStr);

#define kuCtxCreate      kuCtxCreate_v2
#define kuCtxDestroy     kuCtxDestroy_v2
#define kuDeviceTotalMem kuDeviceTotalMem_v2
#define kuMemAlloc       kuMemAlloc_v2
#define kuMemFree        kuMemFree_v2
#define kuMemGetInfo     kuMemGetInfo_v2
#define kuMemcpyHtoD     kuMemcpyHtoD_v2
#define kuMemcpyDtoH     kuMemcpyDtoH_v2
#define kuMemcpyDtoD     kuMemcpyDtoD_v2
#define kuMemsetD8       kuMemsetD8_v2
#define kuMemsetD32      kuMemsetD32_v2
#define kuStreamDestroy  kuStreamDestroy_v2
#define kuEventDestroy   kuEventDestroy_v2

#ifdef __cplusplus
}
#endif

#endif /* __kuda_h__ */