/*
 * bsp_default.c - weak BSP fallbacks for a core-only link.
 *
 * With no libkudabsp.a linked, kuInit falls back to the CPU sim backend on a
 * generic device model and no built-in operators (sim descriptor modules
 * still work).  A machine BSP overrides all four symbols; see internal.h for
 * the archive link order / -u contract that makes the strong definitions win.
 */
#include "internal.h"
#include <kuda_sim.h>

__attribute__((weak)) const struct kuda_backend *kuda_backend_bsp(void)
{
    return NULL;
}

__attribute__((weak)) CUresult kuda_sim_device_attr(CUdevice_attribute attrib,
                                                    int *pi)
{
    switch (attrib) {
    case KU_DEVICE_ATTRIBUTE_MAX_THREADS_PER_BLOCK:          *pi = 1024; break;
    case KU_DEVICE_ATTRIBUTE_MAX_BLOCK_DIM_X:                *pi = 1024; break;
    case KU_DEVICE_ATTRIBUTE_MAX_BLOCK_DIM_Y:                *pi = 1024; break;
    case KU_DEVICE_ATTRIBUTE_MAX_BLOCK_DIM_Z:                *pi = 64; break;
    case KU_DEVICE_ATTRIBUTE_MAX_GRID_DIM_X:                 *pi = 0x7fffffff; break;
    case KU_DEVICE_ATTRIBUTE_MAX_GRID_DIM_Y:                 *pi = 65535; break;
    case KU_DEVICE_ATTRIBUTE_MAX_GRID_DIM_Z:                 *pi = 65535; break;
    case KU_DEVICE_ATTRIBUTE_MAX_SHARED_MEMORY_PER_BLOCK:    *pi = 48 * 1024; break;
    case KU_DEVICE_ATTRIBUTE_TOTAL_CONSTANT_MEMORY:          *pi = 64 * 1024; break;
    case KU_DEVICE_ATTRIBUTE_WARP_SIZE:                      *pi = 32; break;
    case KU_DEVICE_ATTRIBUTE_MAX_REGISTERS_PER_BLOCK:        *pi = 65536; break;
    case KU_DEVICE_ATTRIBUTE_CLOCK_RATE:                     *pi = 0; break;
    case KU_DEVICE_ATTRIBUTE_MULTIPROCESSOR_COUNT:           *pi = 1; break;
    case KU_DEVICE_ATTRIBUTE_INTEGRATED:                     *pi = 1; break;
    case KU_DEVICE_ATTRIBUTE_CAN_MAP_HOST_MEMORY:            *pi = 1; break;
    case KU_DEVICE_ATTRIBUTE_CONCURRENT_KERNELS:             *pi = 0; break;
    case KU_DEVICE_ATTRIBUTE_MEMORY_CLOCK_RATE:              *pi = 0; break;
    case KU_DEVICE_ATTRIBUTE_GLOBAL_MEMORY_BUS_WIDTH:        *pi = 0; break;
    case KU_DEVICE_ATTRIBUTE_L2_CACHE_SIZE:                  *pi = 0; break;
    case KU_DEVICE_ATTRIBUTE_MAX_THREADS_PER_MULTIPROCESSOR: *pi = 1024; break;
    case KU_DEVICE_ATTRIBUTE_ASYNC_ENGINE_COUNT:             *pi = 0; break;
    case KU_DEVICE_ATTRIBUTE_UNIFIED_ADDRESSING:             *pi = 1; break;
    case KU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR:       *pi = 0; break;
    case KU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR:       *pi = 0; break;
    case KU_DEVICE_ATTRIBUTE_MAX_SHARED_MEMORY_PER_MULTIPROCESSOR:
        *pi = 48 * 1024;
        break;
    case KU_DEVICE_ATTRIBUTE_MAX_REGISTERS_PER_MULTIPROCESSOR: *pi = 65536; break;
    case KU_DEVICE_ATTRIBUTE_COOPERATIVE_LAUNCH:             *pi = 0; break;
    case KU_DEVICE_ATTRIBUTE_MAX_SHARED_MEMORY_PER_BLOCK_OPTIN:
        *pi = 48 * 1024;
        break;
    case KU_DEVICE_ATTRIBUTE_MAX_BLOCKS_PER_MULTIPROCESSOR:  *pi = 16; break;
    case KU_DEVICE_ATTRIBUTE_RESERVED_SHARED_MEMORY_PER_BLOCK: *pi = 0; break;
    default:
        return KUDA_ERROR_INVALID_VALUE;
    }
    return KUDA_SUCCESS;
}

__attribute__((weak)) int kuda_sim_arch_ok(int arch)
{
    (void)arch;
    return 1;
}

__attribute__((weak)) CUresult kuda_sim_module_load_image(CUmodule mod,
                                                          const void *image,
                                                          size_t size_hint)
{
    (void)mod;
    (void)image;
    (void)size_hint;
    return KUDA_ERROR_NOT_SUPPORTED; /* no BSP: no binary image parser */
}

static const struct kuda_sim_kernel no_kernels[1];
__attribute__((weak)) const struct kuda_sim_module kuda_sim_module_ops = {
    KUDA_SIM_MODULE_MAGIC, 0, no_kernels
};