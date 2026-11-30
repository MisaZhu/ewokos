/*
 * kuda_sim.h - EwokOS libkuda simulation extension (NOT NVIDIA driver API).
 *
 * When no GPU driver node is present, kuInit routes to the CPU simulation
 * backend.  The sim backend executes kernels registered as C twins of the
 * single-source ops .cu kernels (same source nvcc compiles to cubin for the
 * GPU path).  A sim module is a C descriptor table passed to kuModuleLoadData
 * in place of a cubin image; the core converts it into the same cubin_image
 * parameter layout, so kuModuleGetFunction / kuLaunchKernel parameter packing
 * are exercised exactly as on the GPU path.
 *
 * Kernel twins must be per-thread independent (no __syncthreads / __shared__):
 * the sim harness runs threads sequentially within each block.  A real cubin
 * kernel is bound to its twin by name, and the launch is refused unless the
 * cubin's parameter layout matches the twin's param_size[] table.
 */
#ifndef KUDA_SIM_H
#define KUDA_SIM_H

#define KUDA_SIM_MODULE_MAGIC 0x4553494du /* "ESIM" little-endian */
#define KUDA_SIM_MAX_PARAMS   32

/* The twin computes the whole launch in one call (sequential stand-in for a
 * kernel that needs __shared__/__syncthreads/warp primitives): the harness
 * invokes it once per launch instead of once per thread. */
#define KUDA_SIM_KERNEL_WHOLE_LAUNCH 0x1u

struct kuda_sim_kernel {
    const char *name;                      /* matches kuModuleGetFunction */
    unsigned nparams;
    unsigned short param_size[KUDA_SIM_MAX_PARAMS]; /* ordinal order, bytes */
    void (*invoke)(const void *packed_params);      /* unpack + call twin */
    unsigned flags;                        /* KUDA_SIM_KERNEL_* */
};

struct kuda_sim_module {
    unsigned magic;                        /* KUDA_SIM_MODULE_MAGIC */
    unsigned nkernels;
    const struct kuda_sim_kernel *kernels;
};

/* Built-in operator set (libs/kuda/ops): vec_add, gemm, layernorm, softmax,
 * gelu, rmsnorm, rope, silu, gemv, vec_mul, attention_decode (+ GPU-only
 * tiled_gemm / wmma_gemm twins).  Apps pass &kuda_sim_module_ops to
 * kuModuleLoadData on the sim path. */
extern const struct kuda_sim_module kuda_sim_module_ops;

#endif /* KUDA_SIM_H */