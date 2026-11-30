/*
 * api.c - libkuda core: initialization, device/context management, errors.
 */
#include "internal.h"
#include <stdlib.h>
#include <string.h>

int kuda_initialized = 0;
const struct kuda_backend *kuda_be = NULL;
int kuda_ndev = 0;
CUcontext kuda_ctx_list = NULL;
CUcontext kuda_ctx_current = NULL;

CUresult kuda_check_init(void)
{
    return kuda_initialized ? KUDA_SUCCESS : KUDA_ERROR_NOT_INITIALIZED;
}

CUresult kuda_check_device(CUdevice dev)
{
    if (dev < 0 || dev >= kuda_ndev)
        return KUDA_ERROR_INVALID_DEVICE;
    return KUDA_SUCCESS;
}

int kuda_ctx_live(CUcontext ctx)
{
    for (CUcontext c = kuda_ctx_list; c; c = c->next)
        if (c == ctx)
            return 1;
    return 0;
}

int kuda_mod_live(CUmodule mod)
{
    for (CUcontext c = kuda_ctx_list; c; c = c->next)
        for (CUmodule m = c->mods; m; m = m->next)
            if (m == mod)
                return 1;
    return 0;
}

int kuda_func_live(CUfunction f)
{
    for (CUcontext c = kuda_ctx_list; c; c = c->next)
        for (CUmodule m = c->mods; m; m = m->next)
            for (CUfunction g = m->funcs; g; g = g->next)
                if (g == f)
                    return 1;
    return 0;
}

int kuda_stream_live(CUstream s)
{
    for (CUcontext c = kuda_ctx_list; c; c = c->next)
        for (CUstream t = c->streams; t; t = t->next)
            if (t == s)
                return 1;
    return 0;
}

int kuda_event_live(CUevent ev)
{
    for (CUcontext c = kuda_ctx_list; c; c = c->next)
        for (CUevent e = c->events; e; e = e->next)
            if (e == ev)
                return 1;
    return 0;
}

CUresult kuda_check_ctx(CUcontext ctx)
{
    return kuda_ctx_live(ctx) ? KUDA_SUCCESS : KUDA_ERROR_INVALID_CONTEXT;
}

CUresult kuda_current_ctx(CUcontext *out)
{
    CUresult r = kuda_check_init();
    if (r)
        return r;
    if (!kuda_ctx_current)
        return KUDA_ERROR_INVALID_CONTEXT;
    *out = kuda_ctx_current;
    return KUDA_SUCCESS;
}

CUresult kuInit(unsigned int Flags)
{
    if (Flags != 0)
        return KUDA_ERROR_INVALID_VALUE;
    if (kuda_initialized)
        return KUDA_SUCCESS;
    kuda_be = kuda_backend_bsp();
    if (!kuda_be)
        kuda_ndev = 0;
    else
        kuda_ndev = kuda_be->probe();
    if (kuda_ndev == 0) {
        /* No GPU driver node: route operators to local CPU compute. */
        kuda_be = kuda_backend_sim();
        kuda_ndev = kuda_be->probe();
    }
    kuda_initialized = 1;
    return KUDA_SUCCESS;
}

CUresult kuDriverGetVersion(int *driverVersion)
{
    if (!driverVersion)
        return KUDA_ERROR_INVALID_VALUE;
    *driverVersion = KUDA_VERSION;
    return KUDA_SUCCESS;
}

CUresult kuDeviceGetCount(int *count)
{
    CUresult r = kuda_check_init();
    if (r)
        return r;
    if (!count)
        return KUDA_ERROR_INVALID_VALUE;
    *count = kuda_ndev;
    return KUDA_SUCCESS;
}

CUresult kuDeviceGet(CUdevice *device, int ordinal)
{
    CUresult r = kuda_check_init();
    if (r)
        return r;
    if (!device)
        return KUDA_ERROR_INVALID_VALUE;
    if (ordinal < 0 || ordinal >= kuda_ndev)
        return KUDA_ERROR_INVALID_DEVICE;
    *device = ordinal;
    return KUDA_SUCCESS;
}

CUresult kuDeviceGetName(char *name, int len, CUdevice dev)
{
    CUresult r = kuda_check_init();
    if (r)
        return r;
    if (!name || len <= 0)
        return KUDA_ERROR_INVALID_VALUE;
    r = kuda_check_device(dev);
    if (r)
        return r;
    return kuda_be->device_name(dev, name, len);
}

CUresult kuDeviceTotalMem_v2(size_t *bytes, CUdevice dev)
{
    CUresult r = kuda_check_init();
    if (r)
        return r;
    if (!bytes)
        return KUDA_ERROR_INVALID_VALUE;
    r = kuda_check_device(dev);
    if (r)
        return r;
    return kuda_be->device_total_mem(dev, bytes);
}

CUresult kuDeviceGetAttribute(int *pi, CUdevice_attribute attrib, CUdevice dev)
{
    CUresult r = kuda_check_init();
    if (r)
        return r;
    if (!pi)
        return KUDA_ERROR_INVALID_VALUE;
    r = kuda_check_device(dev);
    if (r)
        return r;
    return kuda_be->device_attr(dev, attrib, pi);
}

CUresult kuDeviceComputeCapability(int *major, int *minor, CUdevice dev)
{
    CUresult r;
    if (!major || !minor)
        return KUDA_ERROR_INVALID_VALUE;
    r = kuDeviceGetAttribute(major, KU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR, dev);
    if (r)
        return r;
    return kuDeviceGetAttribute(minor, KU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR, dev);
}

CUresult kuCtxCreate_v2(CUcontext *pctx, unsigned int flags, CUdevice dev)
{
    CUresult r = kuda_check_init();
    if (r)
        return r;
    if (!pctx)
        return KUDA_ERROR_INVALID_VALUE;
    r = kuda_check_device(dev);
    if (r)
        return r;
    CUcontext ctx = (CUcontext)calloc(1, sizeof(*ctx));
    if (!ctx)
        return KUDA_ERROR_OUT_OF_MEMORY;
    ctx->be = kuda_be;
    ctx->dev = dev;
    ctx->flags = flags;
    r = kuda_be->ctx_create(ctx);
    if (r) {
        free(ctx);
        return r;
    }
    ctx->next = kuda_ctx_list;
    kuda_ctx_list = ctx;
    kuda_ctx_current = ctx; /* NVIDIA: kuCtxCreate makes the context current */
    *pctx = ctx;
    return KUDA_SUCCESS;
}

CUresult kuCtxDestroy_v2(CUcontext ctx)
{
    CUresult r = kuda_check_ctx(ctx);
    if (r)
        return r;
    CUcontext *pp = &kuda_ctx_list;
    while (*pp && *pp != ctx)
        pp = &(*pp)->next;
    if (*pp)
        *pp = ctx->next;
    if (kuda_ctx_current == ctx)
        kuda_ctx_current = NULL;
    /* Everything the context owns goes with it, so no module/stream/event
     * handle is left pointing at a freed context. */
    while (ctx->events)
        kuda_event_destroy(ctx->events);
    while (ctx->streams)
        kuda_stream_destroy(ctx->streams);
    while (ctx->mods)
        kuda_module_destroy(ctx->mods);
    ctx->be->ctx_destroy(ctx);
    free(ctx);
    return KUDA_SUCCESS;
}

CUresult kuCtxSetCurrent(CUcontext ctx)
{
    CUresult r = kuda_check_init();
    if (r)
        return r;
    if (ctx) {
        r = kuda_check_ctx(ctx);
        if (r)
            return r;
    }
    kuda_ctx_current = ctx;
    return KUDA_SUCCESS;
}

CUresult kuCtxGetCurrent(CUcontext *pctx)
{
    CUresult r = kuda_check_init();
    if (r)
        return r;
    if (!pctx)
        return KUDA_ERROR_INVALID_VALUE;
    *pctx = kuda_ctx_current;
    return KUDA_SUCCESS;
}

CUresult kuCtxSynchronize(void)
{
    CUcontext ctx;
    CUresult r = kuda_current_ctx(&ctx);
    if (r)
        return r;
    return ctx->be->ctx_sync(ctx);
}

CUresult kuCtxGetDevice(CUdevice *device)
{
    CUcontext ctx;
    CUresult r = kuda_current_ctx(&ctx);
    if (r)
        return r;
    if (!device)
        return KUDA_ERROR_INVALID_VALUE;
    *device = ctx->dev;
    return KUDA_SUCCESS;
}

struct err_entry {
    CUresult code;
    const char *name;
    const char *desc;
};

static const struct err_entry err_table[] = {
    { KUDA_SUCCESS, "KUDA_SUCCESS", "no error" },
    { KUDA_ERROR_INVALID_VALUE, "KUDA_ERROR_INVALID_VALUE", "invalid argument" },
    { KUDA_ERROR_OUT_OF_MEMORY, "KUDA_ERROR_OUT_OF_MEMORY", "out of memory" },
    { KUDA_ERROR_NOT_INITIALIZED, "KUDA_ERROR_NOT_INITIALIZED", "driver not initialized" },
    { KUDA_ERROR_DEINITIALIZED, "KUDA_ERROR_DEINITIALIZED", "driver deinitialized" },
    { KUDA_ERROR_NO_DEVICE, "KUDA_ERROR_NO_DEVICE", "no KUDA-capable device" },
    { KUDA_ERROR_INVALID_DEVICE, "KUDA_ERROR_INVALID_DEVICE", "invalid device ordinal" },
    { KUDA_ERROR_INVALID_IMAGE, "KUDA_ERROR_INVALID_IMAGE", "invalid cubin image" },
    { KUDA_ERROR_INVALID_CONTEXT, "KUDA_ERROR_INVALID_CONTEXT", "invalid context" },
    { KUDA_ERROR_NO_BINARY_FOR_GPU, "KUDA_ERROR_NO_BINARY_FOR_GPU", "no cubin for this GPU" },
    { KUDA_ERROR_INVALID_PTX, "KUDA_ERROR_INVALID_PTX", "PTX JIT not supported (compile offline with nvcc -cubin)" },
    { KUDA_ERROR_INVALID_SOURCE, "KUDA_ERROR_INVALID_SOURCE", "device kernel image is invalid" },
    { KUDA_ERROR_FILE_NOT_FOUND, "KUDA_ERROR_FILE_NOT_FOUND", "file not found" },
    { KUDA_ERROR_INVALID_HANDLE, "KUDA_ERROR_INVALID_HANDLE", "invalid resource handle" },
    { KUDA_ERROR_NOT_FOUND, "KUDA_ERROR_NOT_FOUND", "named item not found" },
    { KUDA_ERROR_NOT_READY, "KUDA_ERROR_NOT_READY", "not ready" },
    { KUDA_ERROR_LAUNCH_OUT_OF_RESOURCES, "KUDA_ERROR_LAUNCH_OUT_OF_RESOURCES", "launch exceeds device resources" },
    { KUDA_ERROR_CONTEXT_IS_DESTROYED, "KUDA_ERROR_CONTEXT_IS_DESTROYED", "context is destroyed" },
    { KUDA_ERROR_LAUNCH_FAILED, "KUDA_ERROR_LAUNCH_FAILED", "unspecified launch failure" },
    { KUDA_ERROR_NOT_SUPPORTED, "KUDA_ERROR_NOT_SUPPORTED", "operation not supported" },
    { KUDA_ERROR_UNKNOWN, "KUDA_ERROR_UNKNOWN", "unknown error" },
};

static const struct err_entry *err_lookup(CUresult error)
{
    for (unsigned i = 0; i < sizeof(err_table) / sizeof(err_table[0]); i++)
        if (err_table[i].code == error)
            return &err_table[i];
    return NULL;
}

CUresult kuGetErrorString(CUresult error, const char **pStr)
{
    if (!pStr)
        return KUDA_ERROR_INVALID_VALUE;
    const struct err_entry *e = err_lookup(error);
    *pStr = e ? e->desc : "unrecognized error code";
    return e ? KUDA_SUCCESS : KUDA_ERROR_INVALID_VALUE;
}

CUresult kuGetErrorName(CUresult error, const char **pStr)
{
    if (!pStr)
        return KUDA_ERROR_INVALID_VALUE;
    const struct err_entry *e = err_lookup(error);
    *pStr = e ? e->name : "KUDA_ERROR_UNRECOGNIZED";
    return e ? KUDA_SUCCESS : KUDA_ERROR_INVALID_VALUE;
}