/*
 * internal.h - libkuda core state and backend contract (machine-independent).
 *
 * The core (api/module/mem/launch/stream/occupancy) owns handle validation,
 * object lifetime and launch parameter packing.  Everything touching a
 * device or an image format lives in a BSP library (libkudabsp.a, built per
 * machine under machines/<vendor>/<hw>/system/libs/kuda): binary image
 * parsing, device models, hardware backends and the operator set.
 *
 * Link contract: the core references four BSP symbols (kuda_backend_bsp,
 * kuda_sim_module_ops, kuda_sim_device_attr, kuda_sim_arch_ok).  Weak
 * fallbacks in bsp_default.c keep a core-only link alive (sim backend, no
 * operators); to make the linker pull the strong definitions out of the BSP
 * archive, link it BEFORE libkuda.a inside --start-group and force the
 * references with -u kuda_backend_bsp -u kuda_sim_module_ops.
 *
 * Ownership: a context owns its modules, streams and events (intrusive
 * lists), a module owns the function handles it handed out.  Destroying the
 * owner destroys what it owns, so no handle outlives the object it points to.
 * A handle is valid iff it is reachable from the live context list
 * (kuda_*_live): validation never dereferences the handle, so a stale handle
 * to a destroyed object is rejected without touching freed memory.
 */
#ifndef KUDA_INTERNAL_H
#define KUDA_INTERNAL_H

#include <kuda.h>
#include <stdint.h>

#define KUDA_MAX_KERNELS 64
#define KUDA_MAX_PARAMS  32
#define KUDA_NAME_MAX    128

/* One launch parameter: byte offset/size within the kernel's parameter
 * window (the BSP decides where that window lives in device memory). */
struct kuda_param {
    uint16_t ordinal;
    uint16_t offset;
    uint16_t size;
};

/* Format-neutral kernel descriptor.  The BSP fills one per kernel at
 * module load, from whatever image format it consumes (cubin KPARAM, sim
 * descriptor tables, ...). */
struct kuda_kernel_info {
    char name[KUDA_NAME_MAX];
    uint16_t nparams;
    struct kuda_param params[KUDA_MAX_PARAMS]; /* indexed by ordinal */
    uint16_t param_base;   /* window origin metadata (cubin cbank0: 0x160) */
    uint16_t param_total;  /* total parameter window bytes */
    uint32_t shared_size;  /* static shared bytes */
    uint32_t frame_size;   /* per-thread local memory bytes */
    uint32_t reg_count;    /* registers per thread */
    uint32_t cbank0_size;  /* constant bank 0 bytes (params + constants) */
};

struct CUctx_st {
    const struct kuda_backend *be;
    CUdevice dev;
    unsigned flags;
    void *be_priv;
    struct CUmod_st *mods;
    struct CUstream_st *streams;
    struct CUevent_st *events;
    struct CUctx_st *next;
};

struct CUmod_st {
    CUcontext ctx;
    uint8_t *image_copy;      /* owned binary image buffer (NULL for sim) */
    size_t image_size;
    int arch;                 /* image arch tag (cubin SM; 0 for sim) */
    int nkernels;
    struct kuda_kernel_info kernels[KUDA_MAX_KERNELS];
    void *be_priv;
    struct CUfunc_st *funcs;
    struct CUmod_st *next;
};

struct CUfunc_st {
    CUmodule mod;
    const struct kuda_kernel_info *kernel;
    uint32_t max_dyn_smem;    /* valid when dyn_smem_set */
    int dyn_smem_set;         /* kuFuncSetAttribute(MAX_DYNAMIC_SHARED_SIZE) */
    int be_id;                /* backend kernel id, -1 until first launch */
    struct CUfunc_st *next;
};

struct CUstream_st {
    CUcontext ctx;
    unsigned flags;
    void *be_priv;
    struct CUstream_st *next;
};

struct CUevent_st {
    CUcontext ctx;
    unsigned flags;
    void *be_priv;
    struct CUevent_st *next;
};

struct kuda_launch_cfg {
    unsigned grid[3];
    unsigned block[3];
    unsigned smem;            /* static + dynamic bytes */
    CUstream stream;          /* NULL = default stream */
    const void *params;       /* packed parameter window, param_total bytes */
    size_t params_size;
};

struct kuda_backend {
    const char *name;
    /* Number of devices present (0 when the driver node is absent). */
    int (*probe)(void);
    CUresult (*device_name)(CUdevice dev, char *name, int len);
    CUresult (*device_attr)(CUdevice dev, CUdevice_attribute attrib, int *pi);
    CUresult (*device_total_mem)(CUdevice dev, size_t *bytes);
    CUresult (*ctx_create)(CUcontext ctx);
    /* Releases every device allocation still owned by the context. */
    CUresult (*ctx_destroy)(CUcontext ctx);
    CUresult (*ctx_sync)(CUcontext ctx);
    /* Binary images: validate the format, take ownership of a copy
     * (mod->image_copy/image_size), fill mod->arch/kernels/nkernels and
     * upload code/constants.  Sim descriptor modules skip this and go
     * through module_load with the core-filled table. */
    CUresult (*module_load_image)(CUmodule mod, const void *image, size_t size_hint);
    CUresult (*module_load)(CUmodule mod);
    CUresult (*module_unload)(CUmodule mod);
    CUresult (*mem_alloc)(CUcontext ctx, CUdeviceptr *dptr, size_t bytes);
    CUresult (*mem_free)(CUcontext ctx, CUdeviceptr dptr);
    CUresult (*mem_info)(CUcontext ctx, size_t *free, size_t *total);
    CUresult (*memcpy_h2d)(CUcontext ctx, CUdeviceptr dst, const void *src, size_t n);
    CUresult (*memcpy_d2h)(CUcontext ctx, void *dst, CUdeviceptr src, size_t n);
    CUresult (*memcpy_d2d)(CUcontext ctx, CUdeviceptr dst, CUdeviceptr src, size_t n);
    CUresult (*memset_d8)(CUcontext ctx, CUdeviceptr dst, unsigned char v, size_t n);
    CUresult (*memset_d32)(CUcontext ctx, CUdeviceptr dst, unsigned int v, size_t n);
    CUresult (*launch)(CUcontext ctx, CUfunction f, const struct kuda_launch_cfg *cfg);
    CUresult (*stream_create)(CUstream s);
    CUresult (*stream_destroy)(CUstream s);
    /* s == NULL addresses the context's default stream. */
    CUresult (*stream_sync)(CUcontext ctx, CUstream s);
    CUresult (*stream_query)(CUcontext ctx, CUstream s);
    CUresult (*stream_wait_event)(CUcontext ctx, CUstream s, CUevent ev, unsigned flags);
    CUresult (*event_create)(CUevent ev);
    CUresult (*event_destroy)(CUevent ev);
    CUresult (*event_record)(CUevent ev, CUstream s);
    CUresult (*event_sync)(CUevent ev);
    CUresult (*event_query)(CUevent ev);
    CUresult (*event_elapsed)(CUevent start, CUevent end, float *ms);
};

/* CPU simulation backend (backend_sim.c), the no-GPU fallback. */
const struct kuda_backend *kuda_backend_sim(void);

/* BSP-provided (strong definitions in libkudabsp.a; weak fallbacks in
 * bsp_default.c).  The hardware backend selector: NULL routes kuInit to the
 * CPU sim backend. */
const struct kuda_backend *kuda_backend_bsp(void);
/* Sim device model and image-arch acceptance, supplied by the BSP so the
 * simulator reports the same limits as the machine's GPU path. */
CUresult kuda_sim_device_attr(CUdevice_attribute attrib, int *pi);
int kuda_sim_arch_ok(int arch);
/* Binary-image parsing for the sim backend (no GPU upload): the BSP's
 * format parser fills the module table so real images can bind CPU twins. */
CUresult kuda_sim_module_load_image(CUmodule mod, const void *image, size_t size_hint);

/* Core state (api.c) */
extern int kuda_initialized;
extern const struct kuda_backend *kuda_be;
extern int kuda_ndev;
extern CUcontext kuda_ctx_list;
extern CUcontext kuda_ctx_current;

CUresult kuda_check_init(void);
CUresult kuda_check_device(CUdevice dev);
CUresult kuda_check_ctx(CUcontext ctx);

/* Handle liveness across all contexts; false for NULL. */
int kuda_ctx_live(CUcontext ctx);
int kuda_mod_live(CUmodule mod);
int kuda_func_live(CUfunction f);
int kuda_stream_live(CUstream s);
int kuda_event_live(CUevent ev);
CUresult kuda_current_ctx(CUcontext *out);

/* Unlink from the owner, release backend state and free (module.c/stream.c). */
void kuda_module_destroy(CUmodule mod);
void kuda_stream_destroy(CUstream s);
void kuda_event_destroy(CUevent ev);

/* Dynamic shared memory a launch of f may request: the opt-in value set via
 * kuFuncSetAttribute, else MAX_SHARED_MEMORY_PER_BLOCK minus the kernel's
 * static shared memory (0 if the static part alone exceeds it). */
CUresult kuda_func_max_dyn_smem(CUfunction f, uint32_t *bytes);

#endif /* KUDA_INTERNAL_H */