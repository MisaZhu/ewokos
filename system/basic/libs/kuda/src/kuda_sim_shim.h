/*
 * kuda_sim_shim.h - compile the single-source ops .cu kernels as plain C
 * (cc -x c -DKUDA_SIM) for the CPU simulation backend.  Without KUDA_SIM the
 * same files compile under nvcc with the real KUDA builtins.
 *
 * Only per-thread-independent kernels are supported: __syncthreads and
 * __shared__ are deliberately NOT defined, so using them fails the build.
 */
#ifndef KUDA_SIM_SHIM_H
#define KUDA_SIM_SHIM_H

#include <math.h>
#include <stddef.h>

struct kuda_sim_dim3 {
    unsigned x, y, z;
};

extern struct kuda_sim_dim3 kuda_sim_threadIdx;
extern struct kuda_sim_dim3 kuda_sim_blockIdx;
extern struct kuda_sim_dim3 kuda_sim_blockDim;
extern struct kuda_sim_dim3 kuda_sim_gridDim;

#define threadIdx kuda_sim_threadIdx
#define blockIdx  kuda_sim_blockIdx
#define blockDim  kuda_sim_blockDim
#define gridDim   kuda_sim_gridDim

#define __global__
#define __device__
#define __restrict__ restrict

#endif /* KUDA_SIM_SHIM_H */