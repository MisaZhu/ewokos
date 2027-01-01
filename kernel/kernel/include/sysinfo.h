#ifndef SYSINFO_H
#define SYSINFO_H

#include <syscalls.h>
#include <stdint.h>
#include <ewokos_config.h>

typedef struct {
	ewokos_addr_t phy_base;
	ewokos_addr_t v_base;
	uint32_t size;
} mmio_info_t;

typedef struct {
	ewokos_addr_t free;
	ewokos_addr_t kfree;
	ewokos_addr_t shared;
} mem_info_t;

typedef struct {
	/* ewokos_addr_t (not uint32_t): the sys_dma range may span >4GB of
	   general RAM. Byte layout is unchanged - on 64-bit the old uint32_t
	   already occupied an 8-byte-aligned slot before phy_base, and on
	   32-bit ewokos_addr_t == uint32_t - so the user-space ABI is preserved. */
	ewokos_addr_t size;
	ewokos_addr_t phy_base;
	ewokos_addr_t v_base;
} dma_info_t;

#define PLATFORM_DATA_SIZE  128

#ifndef MAX_CORE_NUM
#define MAX_CORE_NUM 64
#endif

/* Per-core arrays inside sys_info_t are sized by this ABI constant, NOT by the
 * board's MAX_CORE_NUM (which only sizes the kernel's own tables). Sizing them
 * by MAX_CORE_NUM moved every field behind them - platform_data included -
 * whenever a board raised its core cap, so a kernel and a userland built with
 * different caps silently disagreed on offsets and SYS_GET_SYS_INFO rejected
 * the call. */
#define SYS_INFO_MAX_CORES  256

/* Fixed ABI size of sys_info_t. The kernel may append fields; a caller passes
 * the size of its own sys_info_t and the kernel writes at most that many
 * bytes, so a caller that only needs the leading fields - or was built against
 * an older, smaller header - keeps working instead of being rejected. */
#define SYS_INFO_SIZE       4096

#define MACHINE_MAX  32
#define ARCH_MAX     16

/*static attr*/
typedef union {
	struct {
		char           machine[MACHINE_MAX];
		char           arch[ARCH_MAX];
		ewokos_addr_t  total_phy_mem_size;
		/* bytes currently backed in the dynamic kmalloc main window (pages
		   claimed from general RAM on demand, max 512MB) - NOT a reserved
		   capacity; the small bootstrap carve-out is part of the kernel core */
		uint32_t       kmalloc_size;
		ewokos_addr_t  total_usable_mem_size;
		ewokos_addr_t  phy_offset;
		ewokos_addr_t  kernel_base;
		ewokos_addr_t  vector_base;

		ewokos_addr_t  allocable_phy_mem_top;
		ewokos_addr_t  allocable_phy_mem_base;

		mmio_info_t    mmio;
		/* DMA-reachable physical address range [phy_base, phy_base+size),
		   page-aligned. NOT a reserved carve-out: these pages stay general
		   allocable RAM and dma_alloc draws contiguous runs from them (with
		   page_move compaction). v_base is the identity DMA window base used
		   by dma_v_addr()/dma_phy_addr(); the range only constrains where DMA
		   buffers may land so limited DMA masters can reach them. */
		dma_info_t     sys_dma;
		uint32_t       cores;
		uint32_t       core_idles[SYS_INFO_MAX_CORES];
		uint32_t       core_procs[SYS_INFO_MAX_CORES];
		uint32_t       core_kernels[SYS_INFO_MAX_CORES];

		uint32_t       max_task_num;
		uint32_t       page_size;
		uint8_t        platform_data[PLATFORM_DATA_SIZE];
		/* Bitmask of heterogeneous AI compute cores (e.g. SpacemiT K3 A100
		 * cores 8..15 with VLEN=1024 + IME2). Bit i == 1 means logical core i
		 * is reserved for explicit AI threads (SYS_BIND_CORE) and excluded
		 * from default general-purpose scheduling. Zero on homogeneous SoCs. */
		uint32_t       core_ai_mask;
		/* ISA feature bits (SYS_CPU_FEAT_*), filled by the arch at boot from
		 * the CPU ID registers so user space can pick hardware-accelerated
		 * code paths at run time. EL0 cannot read the ID registers itself
		 * (the trap kills the process), and the same ARCH binary runs on
		 * SoCs with and without the extensions (8gen3 has AES/SHA2, the
		 * Raspberry Pi BCM27xx parts do not). Zero on kernels predating the
		 * field (the copy is a zeroed static), so a missing bit always means
		 * "use the portable path". */
		uint32_t       cpu_features;
		/* Physical base of the kernel core from arch_kernel_core_range().
		   Zero when the BSP uses the legacy prefix layout (core directly
		   below allocable_phy_mem_base); lets reporters locate the core
		   when the allocable span starts below it (e.g. M4 reclaimed gap). */
		ewokos_addr_t  kernel_core_base;
		/* Bitmask of high-performance cores on big.LITTLE parts (e.g. Apple
		   M4: P-cores at logical 0 and 7..9, E-cores at 1..6). Bit i == 1
		   means core i is a performance core; the scheduler places new
		   tasks on a free performance core first and falls back to the
		   efficiency cores once every performance core has runnable work.
		   Zero on homogeneous SoCs (no preference) and on kernels predating
		   the field (the copy is a zeroed static). */
		uint32_t       core_perf_mask;
	};
	uint8_t raw[SYS_INFO_SIZE];
} sys_info_t;

#define SYS_CPU_FEAT_AES      (1u << 0)  /* AESE/AESD/AESMC/AESIMC */
#define SYS_CPU_FEAT_PMULL    (1u << 1)  /* PMULL/PMULL2 (64x64 -> 128) */
#define SYS_CPU_FEAT_SHA1     (1u << 2)
#define SYS_CPU_FEAT_SHA2     (1u << 3)  /* SHA256H/SHA256H2/SHA256SU0/SU1 */
#define SYS_CPU_FEAT_SHA512   (1u << 4)
#define SYS_CPU_FEAT_SHA3     (1u << 5)
#define SYS_CPU_FEAT_CRC32    (1u << 6)
#define SYS_CPU_FEAT_ATOMICS  (1u << 7)  /* LSE */
#define SYS_CPU_FEAT_DOTPROD  (1u << 8)  /* SDOT/UDOT */
#define SYS_CPU_FEAT_I8MM     (1u << 9)

#ifdef __cplusplus
static_assert(sizeof(sys_info_t) == SYS_INFO_SIZE,
              "sys_info_t must fit the fixed ABI size");
#else
_Static_assert(sizeof(sys_info_t) == SYS_INFO_SIZE,
               "sys_info_t must fit the fixed ABI size");
#endif

/*dynamic attr*/
typedef struct {
	mem_info_t mem;
	uint64_t kernel_usec;
	uint32_t svc_total;
	uint32_t svc_counter[SYS_CALL_NUM];
	/*
	 * Appended last on purpose (same rule as vsyscall_info_t.fine): existing
	 * offsets stay stable for partially-rebuilt trees. Precise occupancy
	 * breakdown for memory reporting:
	 * - dma_used: bytes held by DMA allocations (live + device-pinned).
	 *   sys_dma is a range over general RAM, NOT a carve-out; only these
	 *   bytes are actually occupied by the DMA layer.
	 * - free_1k: free bytes in split-page 1K chunks, invisible to mem.free
	 *   (whole-page list). Exact free capacity = mem.free + free_1k + mem.kfree.
	 * Shm occupancy is mem.shared: every segment is a live contiguous run
	 * of general RAM, and free blocks hold no pages.
	 */
	ewokos_addr_t dma_used;
	ewokos_addr_t free_1k;
	/*
	 * Appended last (same ABI rule): general-RAM bytes actually managed by
	 * the page allocator inside the allocable heap span. Firmware-reserved
	 * holes (UEFI non-usable regions / bootinfo reservations / ramdisk / fb)
	 * are never handed to the allocator, so they are absent here while still
	 * lying inside total_usable_mem_size. Honest reporting:
	 *   managed  = (allocable_phy_mem_base - phy_offset) + allocable_ram
	 *   used     = managed - (mem.free + free_1k + mem.kfree)
	 *   firmware = total_usable_mem_size - managed
	 * "used" must never include the firmware holes - they are not consumed
	 * by anything, the kernel simply may not touch them.
	 */
	ewokos_addr_t allocable_ram;
	/*
	 * Appended last (same ABI rule): kernel-core bytes reported by
	 * arch_kernel_core_range() (bootinfo + image + page-table pool + bootstrap
	 * carve-out). Zero on BSPs using the weak empty default (core is then the
	 * reserved prefix below allocable_phy_mem_base). When nonzero it is the
	 * honest kernel footprint: the firmware hand-off gap below the core is
	 * NOT kernel memory and is excluded from managed RAM. Reporters:
	 *   core      = kernel_ram ? kernel_ram
	 *                        : (allocable_phy_mem_base - phy_offset)
	 *   kernel mem = core
	 *   managed    = core + allocable_ram
	 * On the prefix layout core top == allocable_phy_mem_base, so the core
	 * physical range is [allocable_phy_mem_base - core, allocable_phy_mem_base).
	 */
	ewokos_addr_t kernel_ram;
	/*
	 * Appended last (same ABI rule): per-core interrupt + kernel-lock span
	 * in usec-per-second (clamped to 1e6), same window as the core_* arrays
	 * in sys_info_t. IRQ entry pauses task accounting, so this time belongs
	 * to no task; it is EXCLUDED from core_kernels, making
	 * core_procs + core_kernels the real per-core work load. Reporters show
	 * this field separately as overhead (large on oversubscribed SMP
	 * guests whose vCPUs wait on the host runqueue mid-handler, tiny on
	 * real hardware).
	 */
	uint32_t core_irqs[SYS_INFO_MAX_CORES];
} sys_state_t;

/*
 * BKL (kernel_lock) observability, filled by SYS_KLOCK_STATS. Every counter
 * is updated while the lock is held, so a snapshot taken under the lock is
 * consistent without atomics. Histogram buckets are log2-usec: bucket 0 is
 * <1us, bucket b (1..14) covers [2^(b-1), 2^b) us, bucket 15 is >=16384us.
 * "contended" counts acquisitions whose measured wait was >=1us - a
 * timer-granularity approximation, diagnostic only.
 */
#define KLOCK_HIST_BUCKETS 16
typedef struct {
        uint64_t acquires;
        uint64_t contended;
        uint64_t wait_usec;
        uint64_t hold_usec;
        uint64_t hold_max_usec;
        /* Syscall number of the longest hold (SYS_CALL_NUM = IRQ/other). */
        uint64_t hold_max_site;
        uint32_t hist[KLOCK_HIST_BUCKETS];
} klock_stats_t;

typedef struct {
	uint32_t uuid;
	int32_t  father_pid;
	int32_t  type;
} proc_base_info_t;

/*
 * Sub-tick clock interpolation base, republished on every scheduler tick.
 *
 * kernel_usec alone is quantized to the tick period (~976us at the default
 * timer_freq=1024), which is orders of magnitude too coarse for nanosleep()
 * and CLOCK_MONOTONIC. Platforms whose free-running counter is readable from
 * userspace (CNTVCT_EL0 on arm/aarch64, `time` on riscv) also publish the
 * counter value captured at the same instant as kernel_usec, so libc can
 * interpolate between ticks with no syscall at all:
 *
 *   nsec = base_usec*1000 + (cnt - base_cnt) * nsec_per_cnt
 *
 * nsec_per_cnt is precomputed here as a 32.32 fixed-point value so the reader
 * needs only a 64x64->hi64 multiply and never a 64-bit divide (arm32 has no
 * hardware divide and __udivdi3 in a spin loop would dominate the wait).
 *
 * seq guards the (base_cnt, base_usec, kernel_usec) triple: the kernel makes it
 * odd while updating and even when done, and a reader that sees it change
 * retries. Without that a torn read is off by a whole tick - the exact error
 * this struct exists to remove.
 *
 * fine_cnt_hz == 0 means "no user-readable counter here"; every other field is
 * then meaningless and the reader must use kernel_usec alone.
 *
 * tick_usec is the measured tick period, which lets libc reserve exactly one
 * tick of spin slack when it needs a precise long sleep (see proc.c). It is
 * measured rather than derived from timer_freq because some BSPs do not honour
 * that setting (hardwares/qemu.riscv hardcodes a 40000-count reload).
 */
typedef struct {
	uint32_t seq;
	uint32_t fine_cnt_hz;
	uint32_t nsec_q32_hi;
	uint32_t nsec_q32_lo;
	uint32_t tick_usec;
	uint32_t _reserved;
	uint64_t base_cnt;
} vsyscall_fine_clock_t;

typedef struct {
	uint64_t kernel_usec;
	/*
	 * fine sits BEFORE proc_info[] because proc_info is a flexible array
	 * member and must be last. This moved fine's offset: kernel and ALL
	 * userland must be rebuilt together (lock-free readers address these
	 * fields directly, a partially-rebuilt tree desyncs silently).
	 */
	vsyscall_fine_clock_t fine;
	/*
	 * Dynamically sized by the runtime max_task_num knob: the kernel backs
	 * exactly max_task_num entries at boot (clamped to the MAX_TASK_NUM=4096
	 * ABI ceiling, <kernel/kernel.h>) and unmaps the tail of the reserved VA
	 * window. Userland bounds every index with sys_info_t.max_task_num from
	 * sys_get_sys_info (libc caches it as sys_get_max_task_num) - never a
	 * compile-time macro.
	 */
	proc_base_info_t proc_info[];
} vsyscall_info_t;

#endif
