/*
 * backend_sim.c - CPU simulation backend.
 *
 * Selected automatically by kuInit when no GPU driver node is present, so
 * KUDA apps run on local CPU compute before the nvgpu GR driver (M1) lands.
 * Device memory is host malloc (CUdeviceptr is a host pointer), launches run
 * the registered C kernel twins sequentially over the grid/block hierarchy,
 * and events time with CLOCK_MONOTONIC.  Device attributes come from the
 * BSP-supplied sim model (kuda_sim_device_attr), so app-side resource checks
 * behave the same as on the machine's GPU path.  Execution is synchronous:
 * streams are no-ops.  The dim3 harness state is global, so launches are not
 * reentrant.
 */
#include "internal.h"
#include <kuda_sim.h>
#include "kuda_sim_shim.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

struct kuda_sim_dim3 kuda_sim_threadIdx;
struct kuda_sim_dim3 kuda_sim_blockIdx;
struct kuda_sim_dim3 kuda_sim_blockDim;
struct kuda_sim_dim3 kuda_sim_gridDim;

#define SIM_ALLOC_HDR 16 /* bytes; keeps returned pointers 16-aligned */

/* Every device allocation is tracked so frees and copies can be validated
 * against live ranges (NVIDIA rejects foreign pointers with INVALID_VALUE)
 * and a destroyed context releases what the app leaked. */
struct sim_alloc {
    struct sim_alloc *next;
    size_t size;
};

struct sim_ctx {
    struct sim_alloc *allocs;
    size_t used;
};

typedef char sim_alloc_hdr_fits[sizeof(struct sim_alloc) <= SIM_ALLOC_HDR ? 1 : -1];

static size_t sim_total_mem(void)
{
    uint64_t total = (uint64_t)8 << 30; /* Orin Nano 8GB, shared with the CPU */
    return total > SIZE_MAX ? SIZE_MAX : (size_t)total;
}

static uintptr_t sim_base(const struct sim_alloc *a)
{
    return (uintptr_t)a + SIM_ALLOC_HDR;
}

/* Host pointer for [dptr, dptr+n) if it lies inside one live allocation. */
static void *sim_range(CUcontext ctx, CUdeviceptr dptr, size_t n)
{
    const struct sim_ctx *sc = (const struct sim_ctx *)ctx->be_priv;
    for (const struct sim_alloc *a = sc->allocs; a; a = a->next) {
        uintptr_t base = sim_base(a);
        if (dptr >= base && dptr - base <= a->size &&
            n <= a->size - (size_t)(dptr - base))
            return (void *)(uintptr_t)dptr;
    }
    return NULL;
}

static int sim_probe(void)
{
    return 1;
}

static CUresult sim_device_name(CUdevice dev, char *name, int len)
{
    (void)dev;
    strncpy(name, "EwokOS KUDA sim (CPU)", len - 1);
    name[len - 1] = '\0';
    return KUDA_SUCCESS;
}

static CUresult sim_device_attr(CUdevice dev, CUdevice_attribute attrib, int *pi)
{
    (void)dev;
    return kuda_sim_device_attr(attrib, pi);
}

static CUresult sim_device_total_mem(CUdevice dev, size_t *bytes)
{
    (void)dev;
    *bytes = sim_total_mem();
    return KUDA_SUCCESS;
}

static CUresult sim_ctx_create(CUcontext ctx)
{
    struct sim_ctx *sc = (struct sim_ctx *)calloc(1, sizeof(*sc));
    if (!sc)
        return KUDA_ERROR_OUT_OF_MEMORY;
    ctx->be_priv = sc;
    return KUDA_SUCCESS;
}

static CUresult sim_ctx_destroy(CUcontext ctx)
{
    struct sim_ctx *sc = (struct sim_ctx *)ctx->be_priv;
    while (sc->allocs) {
        struct sim_alloc *a = sc->allocs;
        sc->allocs = a->next;
        free(a);
    }
    free(sc);
    ctx->be_priv = NULL;
    return KUDA_SUCCESS;
}

static CUresult sim_ctx_sync(CUcontext ctx)
{
    (void)ctx;
    return KUDA_SUCCESS; /* all work is synchronous */
}

static CUresult sim_module_load(CUmodule mod)
{
    /* Real binary image: executable here when a CPU twin is registered for
     * the kernel name (launch binds to the BSP ops registry).  The BSP
     * decides which image archs the sim accepts.  Device globals /
     * relocations are irrelevant: the twin is native C. */
    if (mod->image_copy && !kuda_sim_arch_ok(mod->arch))
        return KUDA_ERROR_NO_BINARY_FOR_GPU;
    return KUDA_SUCCESS;
}

static CUresult sim_module_unload(CUmodule mod)
{
    /* Binary images carry a BSP-allocated parse state; sim descriptor
     * modules point at a static table that must not be freed. */
    if (mod->image_copy) {
        free(mod->be_priv);
        mod->be_priv = NULL;
    }
    return KUDA_SUCCESS;
}

static CUresult sim_mem_alloc(CUcontext ctx, CUdeviceptr *dptr, size_t bytes)
{
    struct sim_ctx *sc = (struct sim_ctx *)ctx->be_priv;
    if (bytes > sim_total_mem() - sc->used)
        return KUDA_ERROR_OUT_OF_MEMORY;
    struct sim_alloc *a = (struct sim_alloc *)malloc(bytes + SIM_ALLOC_HDR);
    if (!a)
        return KUDA_ERROR_OUT_OF_MEMORY;
    a->size = bytes;
    a->next = sc->allocs;
    sc->allocs = a;
    sc->used += bytes;
    *dptr = (CUdeviceptr)sim_base(a);
    return KUDA_SUCCESS;
}

static CUresult sim_mem_free(CUcontext ctx, CUdeviceptr dptr)
{
    struct sim_ctx *sc = (struct sim_ctx *)ctx->be_priv;
    for (struct sim_alloc **pp = &sc->allocs; *pp; pp = &(*pp)->next) {
        struct sim_alloc *a = *pp;
        if (sim_base(a) == dptr) {
            *pp = a->next;
            sc->used -= a->size;
            free(a);
            return KUDA_SUCCESS;
        }
    }
    return KUDA_ERROR_INVALID_VALUE; /* not a live allocation (or double free) */
}

static CUresult sim_mem_info(CUcontext ctx, size_t *free, size_t *total)
{
    struct sim_ctx *sc = (struct sim_ctx *)ctx->be_priv;
    *total = sim_total_mem();
    *free = *total - sc->used;
    return KUDA_SUCCESS;
}

static CUresult sim_memcpy_h2d(CUcontext ctx, CUdeviceptr dst, const void *src, size_t n)
{
    void *d = sim_range(ctx, dst, n);
    if (!d)
        return KUDA_ERROR_INVALID_VALUE;
    memcpy(d, src, n);
    return KUDA_SUCCESS;
}

static CUresult sim_memcpy_d2h(CUcontext ctx, void *dst, CUdeviceptr src, size_t n)
{
    const void *s = sim_range(ctx, src, n);
    if (!s)
        return KUDA_ERROR_INVALID_VALUE;
    memcpy(dst, s, n);
    return KUDA_SUCCESS;
}

static CUresult sim_memcpy_d2d(CUcontext ctx, CUdeviceptr dst, CUdeviceptr src, size_t n)
{
    void *d = sim_range(ctx, dst, n);
    const void *s = sim_range(ctx, src, n);
    if (!d || !s)
        return KUDA_ERROR_INVALID_VALUE;
    memmove(d, s, n);
    return KUDA_SUCCESS;
}

static CUresult sim_memset_d8(CUcontext ctx, CUdeviceptr dst, unsigned char v, size_t n)
{
    void *d = sim_range(ctx, dst, n);
    if (!d)
        return KUDA_ERROR_INVALID_VALUE;
    memset(d, v, n);
    return KUDA_SUCCESS;
}

static CUresult sim_memset_d32(CUcontext ctx, CUdeviceptr dst, unsigned int v, size_t n)
{
    if (n > SIZE_MAX / 4 || (dst & 3))
        return KUDA_ERROR_INVALID_VALUE;
    uint32_t *p = (uint32_t *)sim_range(ctx, dst, n * 4);
    if (!p)
        return KUDA_ERROR_INVALID_VALUE;
    for (size_t i = 0; i < n; i++)
        p[i] = v;
    return KUDA_SUCCESS;
}

/* A real binary kernel is bound to its twin by name only, and the twin's
 * invoker unpacks fixed offsets: refuse the launch unless the image's
 * parameter layout is exactly the twin's natural-alignment one. */
static int sim_abi_matches(const struct kuda_kernel_info *k,
                           const struct kuda_sim_kernel *sk)
{
    if (k->nparams != sk->nparams)
        return 0;
    unsigned off = 0;
    for (unsigned p = 0; p < sk->nparams; p++) {
        unsigned sz = sk->param_size[p];
        off = (off + sz - 1) & ~(sz - 1);
        if (k->params[p].size != sz || k->params[p].offset != off)
            return 0;
        off += sz;
    }
    return off <= k->param_total;
}

static CUresult sim_launch(CUcontext ctx, CUfunction f, const struct kuda_launch_cfg *cfg)
{
    (void)ctx;
    /* Sim descriptor modules carry their own table in be_priv; real
     * binaries (image_copy set, be_priv = BSP parse state) bind to the BSP
     * operator registry by kernel name. */
    int from_image = f->mod->image_copy != NULL;
    const struct kuda_sim_module *sm = from_image
        ? &kuda_sim_module_ops
        : (const struct kuda_sim_module *)f->mod->be_priv;
    const struct kuda_sim_kernel *sk = NULL;
    for (unsigned i = 0; i < sm->nkernels; i++) {
        if (strcmp(sm->kernels[i].name, f->kernel->name) == 0) {
            sk = &sm->kernels[i];
            break;
        }
    }
    if (!sk)
        return KUDA_ERROR_NOT_FOUND;
    if (from_image && !sim_abi_matches(f->kernel, sk))
        return KUDA_ERROR_NOT_SUPPORTED;

    kuda_sim_gridDim.x = cfg->grid[0];
    kuda_sim_gridDim.y = cfg->grid[1];
    kuda_sim_gridDim.z = cfg->grid[2];
    kuda_sim_blockDim.x = cfg->block[0];
    kuda_sim_blockDim.y = cfg->block[1];
    kuda_sim_blockDim.z = cfg->block[2];

    if (sk->flags & KUDA_SIM_KERNEL_WHOLE_LAUNCH) {
        /* the twin runs the whole launch itself; indices must start at 0,
         * not inherit the last thread of a previous per-thread launch */
        kuda_sim_blockIdx.x = kuda_sim_blockIdx.y = kuda_sim_blockIdx.z = 0;
        kuda_sim_threadIdx.x = kuda_sim_threadIdx.y = kuda_sim_threadIdx.z = 0;
        sk->invoke(cfg->params);
        return KUDA_SUCCESS;
    }

    for (unsigned bz = 0; bz < cfg->grid[2]; bz++)
        for (unsigned by = 0; by < cfg->grid[1]; by++)
            for (unsigned bx = 0; bx < cfg->grid[0]; bx++) {
                kuda_sim_blockIdx.x = bx;
                kuda_sim_blockIdx.y = by;
                kuda_sim_blockIdx.z = bz;
                for (unsigned tz = 0; tz < cfg->block[2]; tz++)
                    for (unsigned ty = 0; ty < cfg->block[1]; ty++)
                        for (unsigned tx = 0; tx < cfg->block[0]; tx++) {
                            kuda_sim_threadIdx.x = tx;
                            kuda_sim_threadIdx.y = ty;
                            kuda_sim_threadIdx.z = tz;
                            sk->invoke(cfg->params);
                        }
            }
    return KUDA_SUCCESS;
}

static CUresult sim_stream_create(CUstream s) { (void)s; return KUDA_SUCCESS; }
static CUresult sim_stream_destroy(CUstream s) { (void)s; return KUDA_SUCCESS; }
static CUresult sim_stream_sync(CUcontext c, CUstream s)
{ (void)c; (void)s; return KUDA_SUCCESS; }
static CUresult sim_stream_query(CUcontext c, CUstream s)
{ (void)c; (void)s; return KUDA_SUCCESS; }
/* Launches run synchronously, so a recorded event is always complete. */
static CUresult sim_stream_wait_event(CUcontext c, CUstream s, CUevent ev, unsigned f)
{ (void)c; (void)s; (void)ev; (void)f; return KUDA_SUCCESS; }

static CUresult sim_event_create(CUevent ev)
{
    ev->be_priv = NULL;
    return KUDA_SUCCESS;
}

static CUresult sim_event_destroy(CUevent ev)
{
    free(ev->be_priv);
    ev->be_priv = NULL;
    return KUDA_SUCCESS;
}

static CUresult sim_event_record(CUevent ev, CUstream s)
{
    (void)s;
    struct timespec *ts = (struct timespec *)ev->be_priv;
    if (!ts) {
        ts = (struct timespec *)malloc(sizeof(*ts));
        if (!ts)
            return KUDA_ERROR_OUT_OF_MEMORY;
        ev->be_priv = ts;
    }
    if (clock_gettime(CLOCK_MONOTONIC, ts))
        return KUDA_ERROR_UNKNOWN;
    return KUDA_SUCCESS;
}

static CUresult sim_event_sync(CUevent ev) { (void)ev; return KUDA_SUCCESS; }
static CUresult sim_event_query(CUevent ev) { (void)ev; return KUDA_SUCCESS; }

static CUresult sim_event_elapsed(CUevent start, CUevent end, float *ms)
{
    const struct timespec *t0 = (const struct timespec *)start->be_priv;
    const struct timespec *t1 = (const struct timespec *)end->be_priv;
    if (!t0 || !t1)
        return KUDA_ERROR_INVALID_HANDLE; /* not recorded */
    double sec = (double)(t1->tv_sec - t0->tv_sec);
    double nsec = (double)(t1->tv_nsec - t0->tv_nsec);
    *ms = (float)(sec * 1e3 + nsec * 1e-6);
    return KUDA_SUCCESS;
}

static const struct kuda_backend sim_backend = {
    .name = "sim",
    .probe = sim_probe,
    .device_name = sim_device_name,
    .device_attr = sim_device_attr,
    .device_total_mem = sim_device_total_mem,
    .ctx_create = sim_ctx_create,
    .ctx_destroy = sim_ctx_destroy,
    .ctx_sync = sim_ctx_sync,
    .module_load_image = kuda_sim_module_load_image,
    .module_load = sim_module_load,
    .module_unload = sim_module_unload,
    .mem_alloc = sim_mem_alloc,
    .mem_free = sim_mem_free,
    .mem_info = sim_mem_info,
    .memcpy_h2d = sim_memcpy_h2d,
    .memcpy_d2h = sim_memcpy_d2h,
    .memcpy_d2d = sim_memcpy_d2d,
    .memset_d8 = sim_memset_d8,
    .memset_d32 = sim_memset_d32,
    .launch = sim_launch,
    .stream_create = sim_stream_create,
    .stream_destroy = sim_stream_destroy,
    .stream_sync = sim_stream_sync,
    .stream_query = sim_stream_query,
    .stream_wait_event = sim_stream_wait_event,
    .event_create = sim_event_create,
    .event_destroy = sim_event_destroy,
    .event_record = sim_event_record,
    .event_sync = sim_event_sync,
    .event_query = sim_event_query,
    .event_elapsed = sim_event_elapsed,
};

const struct kuda_backend *kuda_backend_sim(void)
{
    return &sim_backend;
}