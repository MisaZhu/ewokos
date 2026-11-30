/*
 * mem.c - device memory management dispatch.
 */
#include "internal.h"

CUresult kuMemAlloc_v2(CUdeviceptr *dptr, size_t bytesize)
{
    CUcontext ctx;
    CUresult r = kuda_current_ctx(&ctx);
    if (r)
        return r;
    if (!dptr || bytesize == 0)
        return KUDA_ERROR_INVALID_VALUE;
    return ctx->be->mem_alloc(ctx, dptr, bytesize);
}

CUresult kuMemFree_v2(CUdeviceptr dptr)
{
    CUcontext ctx;
    CUresult r = kuda_current_ctx(&ctx);
    if (r)
        return r;
    if (dptr == 0)
        return KUDA_ERROR_INVALID_VALUE;
    return ctx->be->mem_free(ctx, dptr);
}

CUresult kuMemGetInfo_v2(size_t *free, size_t *total)
{
    CUcontext ctx;
    CUresult r = kuda_current_ctx(&ctx);
    if (r)
        return r;
    if (!free || !total)
        return KUDA_ERROR_INVALID_VALUE;
    return ctx->be->mem_info(ctx, free, total);
}

CUresult kuMemcpyHtoD_v2(CUdeviceptr dstDevice, const void *srcHost, size_t ByteCount)
{
    CUcontext ctx;
    CUresult r = kuda_current_ctx(&ctx);
    if (r)
        return r;
    if (!dstDevice || !srcHost)
        return KUDA_ERROR_INVALID_VALUE;
    return ctx->be->memcpy_h2d(ctx, dstDevice, srcHost, ByteCount);
}

CUresult kuMemcpyDtoH_v2(void *dstHost, CUdeviceptr srcDevice, size_t ByteCount)
{
    CUcontext ctx;
    CUresult r = kuda_current_ctx(&ctx);
    if (r)
        return r;
    if (!dstHost || !srcDevice)
        return KUDA_ERROR_INVALID_VALUE;
    return ctx->be->memcpy_d2h(ctx, dstHost, srcDevice, ByteCount);
}

CUresult kuMemcpyDtoD_v2(CUdeviceptr dstDevice, CUdeviceptr srcDevice, size_t ByteCount)
{
    CUcontext ctx;
    CUresult r = kuda_current_ctx(&ctx);
    if (r)
        return r;
    if (!dstDevice || !srcDevice)
        return KUDA_ERROR_INVALID_VALUE;
    return ctx->be->memcpy_d2d(ctx, dstDevice, srcDevice, ByteCount);
}

CUresult kuMemsetD8_v2(CUdeviceptr dstDevice, unsigned char uc, size_t N)
{
    CUcontext ctx;
    CUresult r = kuda_current_ctx(&ctx);
    if (r)
        return r;
    if (!dstDevice)
        return KUDA_ERROR_INVALID_VALUE;
    return ctx->be->memset_d8(ctx, dstDevice, uc, N);
}

CUresult kuMemsetD32_v2(CUdeviceptr dstDevice, unsigned int ui, size_t N)
{
    CUcontext ctx;
    CUresult r = kuda_current_ctx(&ctx);
    if (r)
        return r;
    if (!dstDevice)
        return KUDA_ERROR_INVALID_VALUE;
    return ctx->be->memset_d32(ctx, dstDevice, ui, N);
}