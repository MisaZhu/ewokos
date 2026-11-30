/*
 * occupancy.c - launch occupancy estimates from kernel metadata + device
 * attributes.  Machine-independent: the model is driven entirely by the
 * backend's device attributes and the BSP-filled kernel descriptor.
 *
 * The model is the sm_8x path of NVIDIA's occupancy calculator
 * (kuda_occupancy.h) and is checked against it differentially:
 *   - warps per block = ceil(threads / warp size), no further rounding;
 *   - registers are allocated per warp in units of 256 and per SM
 *     sub-partition (4 per SM); the per-block hardware check assumes the
 *     block's warps are rounded up to the sub-partition count;
 *   - shared memory per block = static + driver-reserved + dynamic, rounded
 *     to 128 bytes, against the whole-SM carveout;
 *   - the suggested block size is the largest one reaching the best
 *     resident-thread count.
 * Carveout preference and cache-config overrides are not modelled (default
 * preference = the largest carveout).
 */
#include "internal.h"

#define SM8X_REG_UNIT        256  /* registers, per warp */
#define SM8X_REGS_PER_THREAD 256
#define SM8X_SUBPARTITIONS   4
#define SM8X_SMEM_UNIT       128

struct occ_dev {
    int threads_block, threads_sm, warp_size;
    int regs_block, regs_sm;
    int smem_block, smem_optin, smem_sm, smem_reserved;
    int blocks_sm, sms;
};

static CUresult occ_dev_load(CUcontext ctx, struct occ_dev *d)
{
    const struct { CUdevice_attribute attr; int *out; } q[] = {
        { KU_DEVICE_ATTRIBUTE_MAX_THREADS_PER_BLOCK, &d->threads_block },
        { KU_DEVICE_ATTRIBUTE_MAX_THREADS_PER_MULTIPROCESSOR, &d->threads_sm },
        { KU_DEVICE_ATTRIBUTE_WARP_SIZE, &d->warp_size },
        { KU_DEVICE_ATTRIBUTE_MAX_REGISTERS_PER_BLOCK, &d->regs_block },
        { KU_DEVICE_ATTRIBUTE_MAX_REGISTERS_PER_MULTIPROCESSOR, &d->regs_sm },
        { KU_DEVICE_ATTRIBUTE_MAX_SHARED_MEMORY_PER_BLOCK, &d->smem_block },
        { KU_DEVICE_ATTRIBUTE_MAX_SHARED_MEMORY_PER_BLOCK_OPTIN, &d->smem_optin },
        { KU_DEVICE_ATTRIBUTE_MAX_SHARED_MEMORY_PER_MULTIPROCESSOR, &d->smem_sm },
        { KU_DEVICE_ATTRIBUTE_RESERVED_SHARED_MEMORY_PER_BLOCK, &d->smem_reserved },
        { KU_DEVICE_ATTRIBUTE_MAX_BLOCKS_PER_MULTIPROCESSOR, &d->blocks_sm },
        { KU_DEVICE_ATTRIBUTE_MULTIPROCESSOR_COUNT, &d->sms },
    };
    for (unsigned i = 0; i < sizeof(q) / sizeof(q[0]); i++) {
        CUresult r = ctx->be->device_attr(ctx->dev, q[i].attr, q[i].out);
        if (r)
            return r;
    }
    return KUDA_SUCCESS;
}

static uint64_t round_up(uint64_t v, uint64_t unit)
{
    return (v + unit - 1) / unit * unit;
}

static int blocks_per_sm(const struct occ_dev *d, const struct kuda_kernel_info *k,
                         uint32_t max_dyn, int block_size, size_t dyn)
{
    if (block_size > d->threads_block || dyn > max_dyn)
        return 0;
    int warps = (block_size + d->warp_size - 1) / d->warp_size;
    int n = d->blocks_sm;

    int by_warps = d->threads_sm / d->warp_size / warps;
    if (by_warps < n)
        n = by_warps;

    if (k->reg_count > SM8X_REGS_PER_THREAD)
        return 0;
    uint64_t regs_warp = round_up((uint64_t)k->reg_count * d->warp_size,
                                  SM8X_REG_UNIT);
    if (regs_warp) {
        if (regs_warp * round_up(warps, SM8X_SUBPARTITIONS) > (uint64_t)d->regs_block)
            return 0;
        uint64_t warps_sm = (uint64_t)d->regs_sm / SM8X_SUBPARTITIONS / regs_warp *
                            SM8X_SUBPARTITIONS;
        uint64_t by_regs = warps_sm / warps;
        if (by_regs < (uint64_t)n)
            n = (int)by_regs;
    }

    uint64_t stat = (uint64_t)k->shared_size + d->smem_reserved;
    uint64_t alloc = round_up(stat + dyn, SM8X_SMEM_UNIT);
    uint64_t limit = (stat + max_dyn > (uint64_t)d->smem_block ? d->smem_optin
                                                              : d->smem_block);
    if (alloc > limit + d->smem_reserved)
        return 0;
    if (alloc) {
        uint64_t by_smem = (uint64_t)d->smem_sm / alloc;
        if (by_smem < (uint64_t)n)
            n = (int)by_smem;
    }
    return n;
}

static CUresult occ_args(CUfunction func, unsigned flags, CUcontext *ctx,
                         struct occ_dev *d, uint32_t *max_dyn)
{
    CUresult r = kuda_current_ctx(ctx);
    if (r)
        return r;
    if (!kuda_func_live(func))
        return KUDA_ERROR_INVALID_VALUE;
    if (flags & ~(unsigned)KU_OCCUPANCY_DISABLE_CACHING_OVERRIDE)
        return KUDA_ERROR_INVALID_VALUE;
    r = occ_dev_load(*ctx, d);
    if (r)
        return r;
    return kuda_func_max_dyn_smem(func, max_dyn);
}

CUresult kuOccupancyMaxActiveBlocksPerMultiprocessorWithFlags(int *numBlocks,
    CUfunction func, int blockSize, size_t dynamicSMemSize, unsigned int flags)
{
    CUcontext ctx;
    struct occ_dev d;
    uint32_t max_dyn;
    CUresult r = occ_args(func, flags, &ctx, &d, &max_dyn);
    if (r)
        return r;
    if (!numBlocks || blockSize <= 0)
        return KUDA_ERROR_INVALID_VALUE;
    *numBlocks = blocks_per_sm(&d, func->kernel, max_dyn, blockSize,
                               dynamicSMemSize);
    return KUDA_SUCCESS;
}

CUresult kuOccupancyMaxActiveBlocksPerMultiprocessor(int *numBlocks,
    CUfunction func, int blockSize, size_t dynamicSMemSize)
{
    return kuOccupancyMaxActiveBlocksPerMultiprocessorWithFlags(numBlocks, func,
        blockSize, dynamicSMemSize, KU_OCCUPANCY_DEFAULT);
}

CUresult kuOccupancyMaxPotentialBlockSizeWithFlags(int *minGridSize,
    int *blockSize, CUfunction func,
    CUoccupancyB2DSize blockSizeToDynamicSMemSize, size_t dynamicSMemSize,
    int blockSizeLimit, unsigned int flags)
{
    CUcontext ctx;
    struct occ_dev d;
    uint32_t max_dyn;
    CUresult r = occ_args(func, flags, &ctx, &d, &max_dyn);
    if (r)
        return r;
    if ((!minGridSize && !blockSize) || blockSizeLimit < 0)
        return KUDA_ERROR_INVALID_VALUE;

    int limit = d.threads_block;
    if (blockSizeLimit && blockSizeLimit < limit)
        limit = blockSizeLimit;
    int best_threads = 0, best_block = 0, best_blocks = 0;
    for (int aligned = (int)round_up(limit, d.warp_size); aligned > 0;
         aligned -= d.warp_size) {
        int bs = aligned < limit ? aligned : limit;
        if (blockSizeToDynamicSMemSize)
            dynamicSMemSize = blockSizeToDynamicSMemSize(bs);
        int n = blocks_per_sm(&d, func->kernel, max_dyn, bs, dynamicSMemSize);
        if (n * bs > best_threads) {
            best_threads = n * bs;
            best_block = bs;
            best_blocks = n;
        }
        if (best_threads == d.threads_sm)
            break;
    }
    if (minGridSize)
        *minGridSize = best_blocks * d.sms;
    if (blockSize)
        *blockSize = best_block;
    return KUDA_SUCCESS;
}

CUresult kuOccupancyMaxPotentialBlockSize(int *minGridSize, int *blockSize,
    CUfunction func, CUoccupancyB2DSize blockSizeToDynamicSMemSize,
    size_t dynamicSMemSize, int blockSizeLimit)
{
    return kuOccupancyMaxPotentialBlockSizeWithFlags(minGridSize, blockSize,
        func, blockSizeToDynamicSMemSize, dynamicSMemSize, blockSizeLimit,
        KU_OCCUPANCY_DEFAULT);
}
