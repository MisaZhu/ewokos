#ifndef VIRT_MPIDR_H
#define VIRT_MPIDR_H

/*
 * QEMU virt with GICv3 packs MPIDR in clusters of 16 (hw/arm/virt.c
 * virt_cpu_mp_affinity -> arm_build_mp_affinity(idx, GICV3_TARGETLIST_BITS)):
 * Aff1 = idx / 16, Aff0 = idx % 16. The 16-per-Aff0 layout mirrors the
 * 16-bit ICC_SGI1R target-list width. Logical core ids are therefore NOT
 * raw MPIDRs past core 15: every PSCI target (AFFINITY_INFO, CPU_ON) and
 * SGI destination must go through this translation.
 * ARM32 virt uses GICv2 (8 CPUs max, linear Aff0) and needs no translation.
 */
#define VIRT_CPUS_PER_CLUSTER 16
#define VIRT_CORE_TO_MPIDR(core) \
	((((core) / VIRT_CPUS_PER_CLUSTER) << 8) | ((core) % VIRT_CPUS_PER_CLUSTER))
#define VIRT_MPIDR_TO_CORE(mpidr) \
	(((((mpidr) >> 8) & 0xFF) * VIRT_CPUS_PER_CLUSTER) + ((mpidr) & 0xFF))

#endif