#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sched.h>
#include <pthread.h>
#include <ewoksys/spinlock.h>
#include <sys/shm.h>
#include <ewoksys/proto.h>
#include <ewoksys/klog.h>
#include <ewoksys/kernel_tic.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/sys.h>
#include <ewoksys/syscall.h>
#include <ewoksys/shm.h>
#include <ewoksys/proc.h>
#include <sysinfo.h>
#include <bsp/bsp_g2d.h>
#include <bsp/bsp_g3d.h>
#include <bsp/bsp_cl.h>
#include <g2dclient/g2dclient.h>
#ifndef BSP_HAS_G2D_CLEAN
extern int32_t bsp_g2d_clean(uint32_t* argb, ewokos_addr_t argb_phy, int32_t argb_w, int32_t argb_h,
			int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color) __attribute__((weak));
#endif

/* stateless g2d service: the driver owns no canvas. every request
   carries its canvases (g2d_canvas_t) either as keyed shm segment ids
   the driver attaches to, or as dma addresses the driver mem-maps on
   attach. the driver operates in place and detaches shm canvases when
   done.

   answers carry the g2dclient result codes (G2D_OK / G2D_ERR_FAILED /
   G2D_ERR_NOT_SUPPORTED). back end return values pass through verbatim,
   so a platform can decline one op with G2D_ERR_NOT_SUPPORTED and the
   client stops offloading just that op. */
#define G2DD_DEBUG 0

/* Opt-in: the back end manages cache coherency for cacheable shm canvases
   (Orin). Platforms that leave this weak default keep NOCACHE canvases. */
__attribute__((weak)) int32_t bsp_g2d_canvas_cacheable(void) {
	return 0;
}


/* g2d request counter: each debug line reports how many requests were
   served in the ~1s window since the previous line at that call site
   (a per-second rate, not a running total); incremented atomically at
   dev_cntl entry - no lock (three fine-grained locks replaced the old
   _g2d_task_lock, see below, and none of them covers the counter). */
static uint64_t _g2dd_req_cnt = 0;

/* per-command request accounting for `devcmd /dev/g2d stat`: count and
   wall time (fine clock, no syscall) of each dev_cntl handler, from
   proto decode to answer - attach, clipping, the back end's dispatch
   and detach, but not the IPC transport around it. Against a client-
   measured round trip this isolates the IPC cost; against the back
   end's own per-dispatch phase counters (bsp_g2d_cmd "stat") it isolates
   the attach/clip/CPU share of a request. Plain atomics: a stat, like
   _g2dd_req_cnt. */
/* FILL_ALPHA is a synthetic slot (fill_triangle with a<0xff), so it must
   sit past the last real command slot - now KLLM_REGISTER (the kuda m4k
   shader registration verb was appended after KLLM_SUBMIT), not
   CL_DISPATCH_KARG. */
#define G2DD_STAT_FILL_ALPHA (G2D_DEV_CNTL_KLLM_REGISTER + 1) /* FILL_RECT, a<0xff */
#define G2DD_STAT_CMDS (G2DD_STAT_FILL_ALPHA + 1)
static uint64_t _g2dd_stat_cnt[G2DD_STAT_CMDS];
static uint64_t _g2dd_stat_ns[G2DD_STAT_CMDS];
static const char* const _g2dd_stat_name[G2DD_STAT_CMDS] = {
	"fill", "blit", "blit_alpha", "rotate", "scale", "clock", "blit_phy", "blur",
	"rotate_phy", "fill_tri", "pgl_clear", "pgl_draw", "pgl_program", "version",
	"cl_program", "cl_dispatch", "cl_free", "cl_defer", "cl_finish", "cl_batch",
	"clean", "cl_karg", "kllm_map", "kllm_submit", "kllm_register", "fill_alpha"
};

/* g2dd runs multi-task (device_run with multi_task=true): dev_cntl
   handlers execute on concurrent ipc worker threads. The kernel pins
   requests to the requesting client's core and serializes requests
   from ONE requester (see kernel/kernel/src/ipc.c header comment), so
   the concurrency we see here is xapps + xserverd + xwm arriving at
   the same time - each on its own worker. Three fine-grained locks
   replace the previous single _g2d_task_lock so those workers overlap
   the phases that have nothing to do with each other:

   - _g2d_map_lock guards the shm attach-cache table, every
     shmdt/SYS_MEM_MAP_NOCACHE/SYS_MEM_UNMAP the driver issues, and the
     placeholder protocol that serializes concurrent shmats of the
     SAME id. The kernel's shm_proc_map returns the existing address
     WITHOUT bumping it->refs on a repeat attach (kernel/kernel/src/
     mm/shm.c), so two workers shmat'ing the same id off-lock would
     each think they own the mapping and the first shmdt would tear it
     out from under the second. The placeholder (filling=1) + cond_wait
     in g2d_cache_find prevents this: only one worker shmats a given
     id; others wait. Workers attaching DIFFERENT ids release the lock
     before their shmat and run in parallel. dma canvases still hold
     map_lock across their attach/use/detach triple so no in-flight
     blit shares a SYS_MEM_UNMAP'd mapping (see g2d_detach).

   - _g2d_prng_lock guards rand() in g2d_tmp_shm_key (rotated blit's
     temp surface alloc); rand() is not thread-safe.

   - _g2d_dma_lock serializes dma canvas attach/use/detach (SYS_MEM_MAP_NOCACHE
     + SYS_MEM_UNMAP) independently of the shm cache, so a dma blit
     never blocks a shm cache lookup and vice versa.

   - _g2d_tmp_lock guards the rotated blit's scratch surface pool
     (g2d_tmp_acquire/release): private segments nobody else attaches,
     so only the table and its counters need the lock.

   GPU dispatch serialization now lives inside the platform back end
   (bsp_g2d_* / bsp_g3d_*), since this daemon has no CPU pixel fallback:
   every pixel op either dispatches on the GPU or returns failure.

   Lock order: never hold two at once. Handlers acquire map_lock (shm)
   or dma_lock (dma) for attach/detach, release it, then call bsp_g2d_*
   (which internally acquires the v3d run lock only when a GPU dispatch
   is needed). The cache counters (hits/misses/evicts/swept/bytes)
   live under map_lock with the table they describe; the request counter
   uses __atomic_add_fetch. G2DD_LOG's per-call-site rate-limit statics
   may race harmlessly (worst case one duplicate or dropped log line per
   second) and stay unlocked. */
static spinlock_t _g2d_map_lock = SPINLOCK_INIT;
static spinlock_t _g2d_dma_lock = SPINLOCK_INIT;
static spinlock_t _g2d_prng_lock = SPINLOCK_INIT;

static inline void g2d_map_lock(void) {
	spin_lock(&_g2d_map_lock);
}

static inline void g2d_map_unlock(void) {
	spin_unlock(&_g2d_map_lock);
}

static inline void g2d_dma_lock(void) {
	spin_lock(&_g2d_dma_lock);
}

static inline void g2d_dma_unlock(void) {
	spin_unlock(&_g2d_dma_lock);
}

static inline void g2d_prng_lock(void) {
	spin_lock(&_g2d_prng_lock);
}

static inline void g2d_prng_unlock(void) {
	spin_unlock(&_g2d_prng_lock);
}

/* debug logs are rate-limited to one line per second per call site:
   g2dd services every frame, so per-request logging floods the
   console */
#if G2DD_DEBUG
#define G2DD_LOG(fmt, ...) do { \
	static uint64_t _last_ms = 0; \
	static uint64_t _last_cnt = 0; \
	uint64_t _now_ms = kernel_tic_ms(0); \
	if(_last_ms == 0 || _now_ms - _last_ms >= 1000) { \
		slog("[%llu/s] " fmt, (unsigned long long)(_g2dd_req_cnt - _last_cnt), ##__VA_ARGS__); \
		_last_ms = _now_ms; \
		_last_cnt = _g2dd_req_cnt; \
	} \
} while(0)
#else
#define G2DD_LOG(fmt, ...)
#endif

#define G2D_DATA_ALIGN 64u

static int g2d_addr_aligned(ewokos_addr_t addr) {
	return addr != 0 && (addr & (G2D_DATA_ALIGN - 1u)) == 0;
}

typedef struct {
	uint32_t* buffer;
	uint32_t width;
	uint32_t height;
	uint32_t size; /* validated exposed byte size: dma mapped size (for
	                  SYS_MEM_UNMAP), kernel-bounded shm claim, or the
	                  dma==2 subrange span */
	uint8_t dma; /* dma canvas: buffer is a dma address, no shmdt */
	uint8_t cached; /* mapping is owned by the attach cache: detach only
	                   drops the cache reference, never shmdt()s */
	int32_t shm_id; /* segment a cached mapping is bound to */
	ewokos_addr_t phy; /* physical base of the buffer (device-reachable) */
} g2d_attached_t;

/* Flush/invalidate a cacheable shm canvas around an accelerator access.
   DMA canvases use the uncached sys_dma window and shm canvases on other
   boards stay NOCACHE, so both are skipped. sys_cache_op is capped at
   16MiB per call; chunk larger canvases. */
static void g2d_att_cache_sync(const g2d_attached_t* at, int op) {
	if(at == NULL || at->buffer == NULL || at->size == 0 ||
			at->dma != 0 || at->shm_id <= 0)
		return;
	if(bsp_g2d_canvas_cacheable() == 0)
		return;
	uint8_t* p = (uint8_t*)at->buffer;
	uint32_t left = at->size;
	while(left > 0) {
		uint32_t n = left > (16u << 20) ? (16u << 20) : left;
		sys_cache_op(p, n, op);
		p += n;
		left -= n;
	}
}

static int32_t g2d_norm_degree(int32_t degree) {
	return ((degree % 360) + 360) % 360;
}

/* map a dma canvas into this process. addr is the vaddr the allocator
   got from dma_alloc(): a slot in the sys_dma v window that the kernel
   only mapped into the allocator itself, so map the same vaddr here.
   identity dma addresses (inside the phy window) are already visible
   in every process and need no mapping */
static int32_t g2d_dma_map(ewokos_addr_t addr, uint32_t size, ewokos_addr_t* paddr) {
	sys_info_t sysinfo;

	sys_get_sys_info(&sysinfo);
	if(addr >= sysinfo.sys_dma.v_base &&
			(addr + size) <= (sysinfo.sys_dma.v_base + sysinfo.sys_dma.size)) {
		*paddr = addr - sysinfo.sys_dma.v_base + sysinfo.sys_dma.phy_base;
	}
	else if(addr >= sysinfo.sys_dma.phy_base &&
			(addr + size) <= (sysinfo.sys_dma.phy_base + sysinfo.sys_dma.size)) {
		*paddr = addr;
		return 0;
	}
	else
		return G2D_ERR_FAILED;

	if(syscall3(SYS_MEM_MAP_NOCACHE, addr, *paddr, size) != addr)
		return G2D_ERR_FAILED;
	return 0;
}

/* attach cache: a compositor hands the very same handful of full-frame
   shm canvases to every single request (the scan-out buffer, each
   window's workspace snapshot, its frame graph), and shmat/shmdt of one
   is a per-page walk in the kernel - shm_proc_map() does a map_page()
   plus a flush_tlb_addr() for EVERY page and the unmap side does the
   same again. An 800x480 argb frame is 375 pages, so one blit attaching
   src and dst costs around 1500 page table updates and 1500 TLB
   invalidations to move 1.4MB: the mapping churn, not the copy, is what
   the engine spends its time on. Keeping the recent segments attached
   turns all of that into a table lookup.

   Two properties keep this correct:
   - a cached mapping can never go stale. The kernel frees a segment
     only when its last attach goes away (every free_item() call in
     mm/shm.c - the unmap path, IPC_RMID and the owner-death reaper - is
     gated on refs <= 0), and the entry's own shmat IS one of those
     attaches. So while an entry stands, the id it names is alive and
     its window address still belongs to that segment; no per-hit
     revalidation (an earlier per-canvas shmctl syscall per request) is
     needed. Ids grow monotonically on top of
     that, so a freed id is never handed out again either.
   - entries are dropped again (idle TTL, plus LRU eviction when the
     table is full). graph_free() only shmdt()s and the kernel frees a
     segment once its last attach goes away, so holding a mapping
     forever would pin the segment and leak the physically contiguous
     slab the whole display stack allocates from. An entry still
     referenced by an in-flight request is never evicted.

   Table access, its counters, and every shmat/shmdt issued on its
   behalf run under _g2d_map_lock (see the lock comment at the top of
   this file for why shmat must be inside the lock). */
#define G2D_ATTACH_CACHE_MAX 32
#define G2D_ATTACH_CACHE_TTL_MS 250

typedef struct {
	int32_t shm_id;
	uint32_t* buffer;
	ewokos_addr_t phy;
	uint32_t bytes; /* segment size: the cache budgets what it pins */
	uint32_t refs; /* in-flight attaches; >0 pins the entry */
	uint8_t filling; /* placeholder: shmat in progress outside the lock */
	uint64_t last_ms; /* kernel_tic_ms of the most recent attach */
	uint8_t used;
} g2d_attach_entry_t;

static g2d_attach_entry_t _g2d_attach_cache[G2D_ATTACH_CACHE_MAX];
static uint64_t _g2d_attach_sweep_ms = 0;

/* ON by default: a compositor hands the very same handful of full-frame
   canvases to every request, so nearly every attach is a table hit and
   the per-request page walk disappears. What keeps the pinning honest is
   g2d_cache_budget() below (a quarter of the DMA range), the idle TTL
   sweep and LRU eviction.

   `devcmd /dev/g2d cache 0` still drops back to the plain shmat/shmdt
   path without a rebuild - and drains the table when it does. That drain
   is not cosmetic: the kernel takes NO reference on a repeat shmat of an
   id this process already has mapped, so a bypass attach of a cached id
   is a no-op handing back the very address an entry owns, and its paired
   shmdt() would tear that mapping out of the page table while the entry
   still points at it. Bare `cache` reports the counters. */
static int32_t _g2d_cache_enabled = 1;
static uint64_t _g2d_cache_hits = 0;
static uint64_t _g2d_cache_misses = 0;
static uint64_t _g2d_cache_evicts = 0;
static uint64_t _g2d_cache_bytes = 0;
/* TTL drops are accounted separately from evictions: an eviction means the
   table or its byte budget was full, a sweep drop means the entry simply
   went idle. Without this split a ~50% hit rate with `evict 0` cannot be
   told apart from a stream of never-seen-before segment ids. */
static uint64_t _g2d_cache_swept = 0;

/* the cache's shmat is a kernel reference, so every entry pins its
   segment (and its contiguous physical run) even after the owner
   released it. an unbounded pin set starves fresh graph_new_shm()
   allocations: shm runs are drawn from the same DMA-reachable range as
   dma_alloc, and pinned pages cannot be compacted away. cap the pinning
   at a quarter of that range, resolved once from sysinfo. */
static uint64_t g2d_cache_budget(const g2d_canvas_t* canvas) {
	static uint64_t budget = 0;
	sys_info_t si;

	if(budget == 0) {
		sys_get_sys_info(&si);
		budget = si.sys_dma.size / 4;
		if(budget == 0)
			budget = 4 * 1024 * 1024;
	}
	/* Compute subrange slabs are already held by their client; caching their
	   mappings does not grow the physical footprint, and idle entries still
	   drop the daemon reference after the TTL. */
	if(canvas && canvas->dma == 2)
		return budget * 3;
	return budget;
}

/* tear an entry down: the mapping goes back to the kernel (which frees
   the segment once this last reference drops) and its bytes leave the
   pin budget */
static void g2d_cache_drop(g2d_attach_entry_t* e) {
	shmdt(e->buffer);
	_g2d_cache_bytes -= e->bytes;
	e->buffer = NULL;
	e->bytes = 0;
	e->filling = 0;
	e->used = 0;
}

static g2d_attach_entry_t* g2d_cache_find(int32_t shm_id) {
	for(uint32_t i = 0; i < G2D_ATTACH_CACHE_MAX; i++) {
		if(_g2d_attach_cache[i].used && _g2d_attach_cache[i].shm_id == shm_id) {
			g2d_attach_entry_t* e = &_g2d_attach_cache[i];
			/* another worker is doing shmat for this id outside the
			   lock: wait until it finishes (or fails and clears the
			   placeholder). */
			while(e->filling) {
				spin_unlock(&_g2d_map_lock);
				sched_yield();
				spin_lock(&_g2d_map_lock);
				if(!e->used || e->shm_id != shm_id)
					return NULL; /* placeholder was recycled */
			}
			return e;
		}
	}
	return NULL;
}

/* unpin the segments nobody has asked for within the TTL, so a canvas
   its owner already released stops blocking its own free. Throttled to
   one walk per TTL: on a 60fps compositor this runs a few times a
   second instead of once per canvas. */
static void g2d_cache_sweep(uint64_t now_ms) {
	if(_g2d_attach_sweep_ms != 0 &&
			(now_ms - _g2d_attach_sweep_ms) < G2D_ATTACH_CACHE_TTL_MS)
		return;
	_g2d_attach_sweep_ms = now_ms;

	for(uint32_t i = 0; i < G2D_ATTACH_CACHE_MAX; i++) {
		g2d_attach_entry_t* e = &_g2d_attach_cache[i];
		if(!e->used || e->refs > 0)
			continue;
		if((now_ms - e->last_ms) < G2D_ATTACH_CACHE_TTL_MS)
			continue;
		g2d_cache_drop(e);
		_g2d_cache_swept++;
	}
}

/* a free slot, else the least recently used unpinned one (detached to
   make room). NULL when every entry is in flight, which leaves the
   caller on the plain shmat/shmdt path - slow but always correct. */
static g2d_attach_entry_t* g2d_cache_alloc(void) {
	g2d_attach_entry_t* oldest = NULL;

	for(uint32_t i = 0; i < G2D_ATTACH_CACHE_MAX; i++) {
		g2d_attach_entry_t* e = &_g2d_attach_cache[i];
		if(!e->used)
			return e;
		if(e->refs > 0)
			continue;
		if(oldest == NULL || e->last_ms < oldest->last_ms)
			oldest = e;
	}
	if(oldest == NULL)
		return NULL;

	g2d_cache_drop(oldest);
	_g2d_cache_evicts++;
	return oldest;
}

/* unpin one in-flight reference; the mapping stays for the next request
   (the sweep / LRU eviction decide when it finally goes) */
static void g2d_cache_release(int32_t shm_id) {
	g2d_attach_entry_t* e = g2d_cache_find(shm_id);
	if(e == NULL || e->refs == 0)
		return;
	e->refs--;
}

/* hand every unpinned mapping back at once. Called when the cache is
   switched off at runtime: the sweep only runs on the enabled path, so a
   table left standing would pin its segments forever and, as the comment
   on _g2d_cache_enabled spells out, the bypass path would then unmap
   buffers the entries are still pointing at. An entry with refs>0 belongs
   to the request in flight; g2d_cache_release drops it once that request
   is done with it. */
static void g2d_cache_drain(void) {
	for(uint32_t i = 0; i < G2D_ATTACH_CACHE_MAX; i++) {
		g2d_attach_entry_t* e = &_g2d_attach_cache[i];
		if(!e->used || e->refs > 0)
			continue;
		g2d_cache_drop(e);
	}
	_g2d_attach_sweep_ms = 0;
}

/* Resolve a freshly shmat'ed shm canvas against the kernel. The physical
   base comes from shm_phy_addr ONLY: a client-supplied canvas->phy is at
   most a cross-check (mismatch rejects), never an input to the hardware -
   g2dd holds the device authority, so trusting a request's phy would let
   any local client aim the 2D/GPU engine at arbitrary physical memory,
   bypassing the kernel's CAP_FRAME gate on mem_map. The claimed size is
   bounded the same way: the kernel resolves a vaddr only inside the
   segment, so resolving the LAST claimed byte rejects any size reaching
   past the segment into whatever sits next in physical memory. Runs off
   _g2d_map_lock (two syscalls). */
static int32_t g2d_shm_resolve(const g2d_canvas_t* canvas, void* p,
		ewokos_addr_t* phy_out) {
	ewokos_addr_t phy = shm_phy_addr(canvas->shm_id, (ewokos_addr_t)p);
	if(phy == 0)
		return G2D_ERR_FAILED;
	if(shm_phy_addr(canvas->shm_id,
			(ewokos_addr_t)p + canvas->size - 1) == 0)
		return G2D_ERR_FAILED;
	if(canvas->phy != 0 && canvas->phy != phy)
		return G2D_ERR_FAILED;
	if(!g2d_addr_aligned((ewokos_addr_t)p) || !g2d_addr_aligned(phy))
		return G2D_ERR_FAILED;
	*phy_out = phy;
	return 0;
}

/* attach a request canvas; rejects undersized segments so the mapping
   can never be written past its end. The shm cache path uses a
   placeholder + cond_wait protocol: the table slot is reserved under
   _g2d_map_lock (filling=1, refs=1) so no second worker duplicates the
   shmat for the same id, then the lock is released for the expensive
   page-table walk. Workers attaching DIFFERENT ids shmat in parallel;
   a worker hitting the SAME id cond_waits until the filler broadcasts.
   The dma path uses its own _g2d_dma_lock so dma attach/detach never
   blocks shm cache operations and vice versa. */
static int32_t g2d_attach_base(const g2d_canvas_t* canvas, g2d_attached_t* at) {
	void* p;
	int32_t rc;

	if(canvas == NULL || at == NULL)
		return G2D_ERR_FAILED;
	if(canvas->w == 0 || canvas->h == 0)
		return G2D_ERR_FAILED;
	/* 64-bit product: w*h in uint32 wraps (65536x65536 -> 0) and would
	   let an oversized geometry through the size gate */
	if((uint64_t)canvas->size < (uint64_t)canvas->w * canvas->h * sizeof(uint32_t))
		return G2D_ERR_FAILED;

	/* at is a caller stack variable: every field detach looks at has to
	   be written here, cached/shm_id included */
	at->cached = 0;
	at->shm_id = -1;
	at->phy = 0;

	if(canvas->dma == 1) {
		/* dma canvas: addr is the dma buffer address in the allocator's
		   sys_dma v window; map it into this process before use.
		   Serialized by _g2d_dma_lock (not map_lock) so different
		   dma addresses still overlap with shm cache work.
		   Only dword alignment is required: g2d_dma_map resolves the
		   exact physical base linearly inside the sys_dma window and
		   the compute route feeds that base to the QPU as an SSBO
		   uniform (vec4 loads need 4 bytes, not the 2D path's 64-byte
		   G2D_DATA_ALIGN), so interior 4-aligned pointers are legal. */
		if(canvas->addr == 0 || (canvas->addr & 3u) != 0)
			return G2D_ERR_FAILED;
		g2d_dma_lock();
		rc = g2d_dma_map(canvas->addr, canvas->size, &at->phy);
		if(rc != 0) {
			g2d_dma_unlock();
			return G2D_ERR_FAILED;
		}
		if((at->phy & 3u) != 0) {
			/* no SYS_MEM_UNMAP here: the mapping belongs to the
			   client's dma_alloc run in the shared kernel-half tables
			   (see g2d_detach), the daemon only borrows it. */
			g2d_dma_unlock();
			return G2D_ERR_FAILED;
		}
		at->buffer = (uint32_t*)(uintptr_t)canvas->addr;
		at->width = canvas->w;
		at->height = canvas->h;
		at->size = canvas->size;
		at->dma = 1;
		g2d_dma_unlock();
		return 0;
	}

	if(canvas->shm_id <= 0)
		return G2D_ERR_FAILED;

	g2d_map_lock();

	uint64_t now_ms = kernel_tic_ms(0);

	if(_g2d_cache_enabled == 0) {
		/* bypass: release the lock before shmat so different ids
		   proceed in parallel; no cache state to update. */
		g2d_map_unlock();
		p = shmat(canvas->shm_id, 0, 0);
		if(p == (void*)-1)
			return G2D_ERR_FAILED;
		at->buffer = (uint32_t*)p;
		at->width = canvas->w;
		at->height = canvas->h;
		at->dma = 0;
		if(g2d_shm_resolve(canvas, p, &at->phy) != 0) {
			shmdt(p);
			return G2D_ERR_FAILED;
		}
		at->size = canvas->size;
		return 0;
	}

	/* Reclaim idle entries on EVERY attach (hit or miss). g2d_cache_sweep
	   is throttled to one walk per TTL, and live desktop canvases are
	   touched every frame so it never drops them - only genuinely idle
	   entries are detached (at most one under-lock shmdt per TTL). This
	   must run on hits too: a dead client's canvases go idle, but the
	   compositor's steady-state requests all HIT the persistent desktop
	   canvases, so a miss-only sweep never fires and the dead client's
	   pinned runs linger, fragmenting the contig shm pool and starving the
	   next GPU app's framebuffer allocation (permanent CPU fallback). */
	g2d_cache_sweep(now_ms);

	/* a standing entry is authoritative: its own shmat pins the segment
	   in the kernel (see the attach-cache comment above), so there is
	   nothing to revalidate - the hit path is a table walk and no
	   syscall */
	g2d_attach_entry_t* e = g2d_cache_find(canvas->shm_id);
	if(e != NULL) {
		/* the entry's phy and bytes were resolved/validated against the
		   kernel when it was filled; a request claiming more bytes than
		   that, or a phy disagreeing with the cached base, is rejected -
		   never served the cached mapping with the request's own numbers */
		if(canvas->phy != 0 && canvas->phy != e->phy) {
			g2d_map_unlock();
			return G2D_ERR_FAILED;
		}
		if(canvas->size > e->bytes) {
			if(shm_phy_addr(canvas->shm_id,
					(ewokos_addr_t)e->buffer + canvas->size - 1) == 0) {
				g2d_map_unlock();
				return G2D_ERR_FAILED;
			}
			e->bytes = canvas->size;
		}
		_g2d_cache_hits++;
		e->refs++;
		e->last_ms = now_ms;
		at->buffer = e->buffer;
		at->width = canvas->w;
		at->height = canvas->h;
		at->dma = 0;
		at->phy = e->phy;
		at->size = e->bytes;
		at->cached = 1;
		at->shm_id = canvas->shm_id;
		g2d_map_unlock();
		return 0;
	}

	/* Cache miss: make room inside the pin budget, then reserve a
	   placeholder slot BEFORE releasing the lock for shmat. The
	   placeholder (filling=1, refs=1) prevents a second worker from
	   duplicating the shmat for the same id; the second worker's
	   g2d_cache_find() will cond_wait until we fill or clear it. */
	while(_g2d_cache_bytes + canvas->size > g2d_cache_budget(canvas)) {
		g2d_attach_entry_t* lru = NULL;
		for(uint32_t i = 0; i < G2D_ATTACH_CACHE_MAX; i++) {
			g2d_attach_entry_t* c = &_g2d_attach_cache[i];
			if(!c->used || c->refs > 0)
				continue;
			if(lru == NULL || c->last_ms < lru->last_ms)
				lru = c;
		}
		if(lru == NULL)
			break;
		g2d_cache_drop(lru);
		_g2d_cache_evicts++;
	}

	e = g2d_cache_alloc();
	if(e != NULL && _g2d_cache_bytes + canvas->size <= g2d_cache_budget(canvas)) {
		/* reserve the placeholder under the lock */
		e->shm_id = canvas->shm_id;
		e->buffer = NULL;
		e->phy = 0;
		e->bytes = canvas->size;
		e->refs = 1;
		e->filling = 1;
		e->last_ms = now_ms;
		e->used = 1;
		_g2d_cache_bytes += canvas->size;
		g2d_map_unlock();

		/* expensive page-table walk and kernel-side phy/size validation
		   happen outside the lock so workers attaching different ids
		   run in parallel */
		p = shmat(canvas->shm_id, 0, 0);
		ewokos_addr_t phy = 0;
		int32_t rrc = (p == (void*)-1) ? G2D_ERR_FAILED :
			g2d_shm_resolve(canvas, p, &phy);

		g2d_map_lock();
		if(rrc != 0) {
			/* shmat or validation failed: clear the placeholder so
			   waiters don't hang, then let them retry on their own. */
			if(p != (void*)-1)
				shmdt(p);
			e->used = 0;
			e->filling = 0;
			_g2d_cache_bytes -= canvas->size;
			g2d_map_unlock();
			return G2D_ERR_FAILED;
		}
		/* fill the entry and wake anyone waiting on this id */
		e->buffer = (uint32_t*)p;
		e->phy = phy;
		e->filling = 0;
		_g2d_cache_misses++;
		at->buffer = (uint32_t*)p;
		at->width = canvas->w;
		at->height = canvas->h;
		at->dma = 0;
		at->phy = phy;
		at->size = canvas->size;
		at->cached = 1;
		at->shm_id = canvas->shm_id;
		g2d_map_unlock();
		return 0;
	}

	/* no slot available (all pinned or over budget): plain shmat outside
	   the lock, uncached - same semantics as the old fallback path. */
	g2d_map_unlock();
	p = shmat(canvas->shm_id, 0, 0);
	if(p == (void*)-1)
		return G2D_ERR_FAILED;
	__atomic_add_fetch(&_g2d_cache_misses, 1, __ATOMIC_RELAXED);
	at->buffer = (uint32_t*)p;
	at->width = canvas->w;
	at->height = canvas->h;
	at->dma = 0;
	if(g2d_shm_resolve(canvas, p, &at->phy) != 0) {
		shmdt(p);
		return G2D_ERR_FAILED;
	}
	at->size = canvas->size;
	return 0;
}

/* Each path takes its own lock: dma uses _g2d_dma_lock, shm cache and
   bare shmdt use _g2d_map_lock. The two never overlap. */
static void g2d_detach(const g2d_attached_t* at) {
	if(at == NULL || at->buffer == NULL)
		return;
	if(at->dma != 0) {
		/*
		 * dma canvas: the buffer is a client dma_alloc() run in the
		 * sys_dma v window. On aarch64 that window lives in the kernel
		 * high-half tables every process shares by reference (see
		 * arch_set_proc_vm), so the client's dma_alloc already mapped it
		 * here and its dma_free owns the teardown. The daemon only borrows
		 * the mapping for the dispatch: unmapping it on detach would clear
		 * the SHARED leaf PTEs and pull the buffer out from under the
		 * client (its next CPU read of the run would translation-fault).
		 * So a dma attach installs no mapping the daemon owns, and the
		 * detach is a no-op - the client keeps the run until dma_free.
		 */
		return;
	}
	g2d_map_lock();
	if(at->cached != 0) {
		/* the cache owns the mapping and hands it to the next request;
		   tearing it down here is exactly the churn this avoids */
		g2d_cache_release(at->shm_id);
		g2d_map_unlock();
		return;
	}
	/* a temp surface from g2d_alloc_surface, or an attach the full cache
	   could not adopt: this process is the only one left holding it, so
	   the shmdt is what lets the kernel free the segment */
	shmdt(at->buffer);
	g2d_map_unlock();
}

static int32_t g2d_attach(const g2d_canvas_t* canvas, g2d_attached_t* at) {
	int32_t rc = g2d_attach_base(canvas, at);
	if(rc != 0 || canvas->dma != 2)
		return rc;
	uint64_t offset = canvas->addr;
	uint64_t span = (uint64_t)canvas->w * canvas->h * sizeof(uint32_t);
	/* at->size is the kernel-validated segment size (never the request's
	   own claim), so offset+span is bounded by the real segment. The
	   exposed size handed on is the SPAN, not the whole segment: the phy
	   already carries the offset, so passing the full segment size would
	   let the backend reach past the segment end by offset bytes. */
	if(offset > at->size || span > at->size - offset ||
			(offset & 3u) != 0 || ((at->phy + offset) & 3u) != 0) {
		g2d_detach(at);
		return G2D_ERR_FAILED;
	}
	at->phy += offset;
	at->size = (uint32_t)span;
	return 0;
}

/* window clipping at the driver boundary: every rect handed to bsp_g2d
   is computed exact and in-bounds here first, the back end does not
   guarantee coordinate validity (a hardware 2d engine may not clip at
   all). */

/* clip a rect to a w x h canvas; returns 0 when nothing is left */
static int32_t g2d_clip_rect(int32_t w, int32_t h,
		int32_t* x, int32_t* y, int32_t* rw, int32_t* rh) {
	if(*x < 0) { *rw += *x; *x = 0; }
	if(*y < 0) { *rh += *y; *y = 0; }
	if(*x + *rw > w) *rw = w - *x;
	if(*y + *rh > h) *rh = h - *y;
	return (*rw > 0 && *rh > 0);
}

/* clip the dst rect to the dst canvas, scaling the src rect with the
   same proportion so the src->dst mapping stays aligned; returns 0
   when nothing is left to draw. sw/sh/dw/dh must be > 0 on entry. */
static int32_t g2d_clip_dst(int32_t dst_w, int32_t dst_h,
		int32_t* sx, int32_t* sy, int32_t* sw, int32_t* sh,
		int32_t* dx, int32_t* dy, int32_t* dw, int32_t* dh) {
	if(*dx < 0) {
		int32_t cut = (int32_t)((int64_t)(-*dx) * *sw / *dw);
		*sx += cut; *sw -= cut;
		*dw += *dx; *dx = 0;
	}
	if(*dy < 0) {
		int32_t cut = (int32_t)((int64_t)(-*dy) * *sh / *dh);
		*sy += cut; *sh -= cut;
		*dh += *dy; *dy = 0;
	}
	if(*dx + *dw > dst_w) {
		int32_t over = *dx + *dw - dst_w;
		int32_t cut = (int32_t)((int64_t)over * *sw / *dw);
		*dw -= over; *sw -= cut;
	}
	if(*dy + *dh > dst_h) {
		int32_t over = *dy + *dh - dst_h;
		int32_t cut = (int32_t)((int64_t)over * *sh / *dh);
		*dh -= over; *sh -= cut;
	}
	return (*sw > 0 && *sh > 0 && *dw > 0 && *dh > 0);
}

/* temp surfaces for the rotated path: backed by keyed shm segments the
   same way graph_new_shm() does it (keyed 0666, IPC_EXCL, a fresh key
   per attempt), so the backing is physically contiguous and the back
   end gets the resolved physical base for hardware 2d paths. the kernel
   frees the segment once every attached process has detached, so
   freeing is a plain g2d_detach() (shmdt). */

/* key generator for temp shm segments: g2dd runs at a fixed pid, so a
   pid-derived key space would repeat itself across restarts. seed a
   PRNG once from the wall clock plus address entropy and draw a fresh
   32-bit id per attempt; IPC_EXCL + retry still resolves any rare
   collision. rand() is not thread-safe, so the whole draw runs under
   _g2d_prng_lock. */
static key_t g2d_tmp_shm_key(void) {
	static int32_t seeded = 0;
	key_t k;

	g2d_prng_lock();
	if(seeded == 0) {
		seeded = 1;
		srand((unsigned int)(time(NULL) ^ (uintptr_t)&seeded));
	}
	k = (key_t)(0x47324430u +
			((((uint32_t)rand() & 0xffffu) << 16) | ((uint32_t)rand() & 0xffffu)));
	g2d_prng_unlock();
	return k;
}

static int32_t g2d_alloc_surface(int32_t w, int32_t h, g2d_attached_t* surf) {
	uint32_t size;
	int32_t shm_id = -1;
	void* p;

	if(surf == NULL || w <= 0 || h <= 0)
		return G2D_ERR_FAILED;
	memset(surf, 0, sizeof(*surf));

	size = (uint32_t)w * (uint32_t)h * sizeof(uint32_t);
	/* a fresh random key per attempt: IPC_EXCL fails on key collisions.
	   every shm segment is physically contiguous, so the back end always
	   gets a resolved physical base for hardware 2d paths. */
	for(int32_t i = 0; i < 4 && shm_id <= 0; i++) {
		shm_id = shmget(g2d_tmp_shm_key(), (int)size,
				0666 | IPC_CREAT | IPC_EXCL | SHM_NOCACHE);
	}
	if(shm_id <= 0)
		return G2D_ERR_FAILED;

	p = shmat(shm_id, 0, 0);
	if(p == (void*)-1) {
		/* destroy the never-attached segment so it cannot leak */
		shmctl(shm_id, IPC_RMID, NULL);
		return G2D_ERR_FAILED;
	}

	surf->buffer = (uint32_t*)p;
	surf->width = (uint32_t)w;
	surf->height = (uint32_t)h;
	surf->dma = 0;
	surf->shm_id = shm_id;
	surf->phy = shm_phy_addr(shm_id, (ewokos_addr_t)p);
	if(!g2d_addr_aligned((ewokos_addr_t)p) ||
			!g2d_addr_aligned(surf->phy)) {
		shmdt(p);
		shmctl(shm_id, IPC_RMID, NULL);
		return G2D_ERR_FAILED;
	}
	return 0;
}

/* temp surface pool: a rotated blit needs two scratch canvases (the crop
   and its rotation) and a compositor issues the same rotated blit every
   frame at the same size. Allocating them per request is two shmget +
   two shmat + two shmdt - each a per-page kernel walk (see the attach
   cache comment) plus a contiguous-run alloc/free - for canvases that are
   then thrown away. The pool keeps a handful of released scratch
   segments mapped and hands them out again by capacity (grow-only
   fit: a wider surface serves any smaller request, the row pitch is the
   requested width since the caller writes it packed).

   The segments are private to g2dd (random IPC_EXCL keys, never shared
   with a client), so the repeat-shmat hazard of the attach cache does
   not arise and a plain spinlock around the table is enough. Idle
   entries are dropped after a TTL so a one-off giant rotate does not
   pin slab forever; a surface that finds no free slot is simply
   detached on release as before. */
#define G2D_TMP_POOL_MAX 4
#define G2D_TMP_POOL_TTL_MS 1000

typedef struct {
	g2d_attached_t surf; /* as allocated: width*height*4 is the capacity */
	uint32_t bytes;
	uint8_t busy;
	uint8_t used;
	uint64_t last_ms;
} g2d_tmp_entry_t;

static g2d_tmp_entry_t _g2d_tmp_pool[G2D_TMP_POOL_MAX];
static spinlock_t _g2d_tmp_lock = SPINLOCK_INIT;
static uint64_t _g2d_tmp_hits = 0;
static uint64_t _g2d_tmp_misses = 0;

static void g2d_tmp_drop(g2d_tmp_entry_t* e) {
	shmdt(e->surf.buffer);
	memset(e, 0, sizeof(*e));
}

/* hand out a pooled surface of at least w x h, or allocate a fresh one.
   The returned surf reports the REQUESTED geometry; its backing may be
   bigger. */
static int32_t g2d_tmp_acquire(int32_t w, int32_t h, g2d_attached_t* surf) {
	uint64_t now_ms;
	uint32_t need;
	g2d_tmp_entry_t* best = NULL;
	g2d_tmp_entry_t* slot = NULL;
	int32_t ret;

	if(surf == NULL || w <= 0 || h <= 0)
		return G2D_ERR_FAILED;
	need = (uint32_t)w * (uint32_t)h * sizeof(uint32_t);
	now_ms = kernel_tic_ms(0);

	spin_lock(&_g2d_tmp_lock);
	for(uint32_t i = 0; i < G2D_TMP_POOL_MAX; i++) {
		g2d_tmp_entry_t* e = &_g2d_tmp_pool[i];
		if(!e->used || e->busy)
			continue;
		if((now_ms - e->last_ms) >= G2D_TMP_POOL_TTL_MS) {
			g2d_tmp_drop(e);
			continue;
		}
		/* tightest fit, so a small request does not burn the big slot */
		if(e->bytes >= need && (best == NULL || e->bytes < best->bytes))
			best = e;
	}
	if(best != NULL) {
		best->busy = 1;
		best->last_ms = now_ms;
		*surf = best->surf;
		surf->width = (uint32_t)w;
		surf->height = (uint32_t)h;
		_g2d_tmp_hits++;
		spin_unlock(&_g2d_tmp_lock);
		return 0;
	}
	_g2d_tmp_misses++;
	spin_unlock(&_g2d_tmp_lock);

	ret = g2d_alloc_surface(w, h, surf);
	if(ret != 0)
		return ret;

	/* park the new mapping in a free slot (or the least recently used
	   idle one) so its release keeps it; no slot => plain detach later */
	spin_lock(&_g2d_tmp_lock);
	for(uint32_t i = 0; i < G2D_TMP_POOL_MAX; i++) {
		g2d_tmp_entry_t* e = &_g2d_tmp_pool[i];
		if(!e->used) {
			slot = e;
			break;
		}
		if(e->busy)
			continue;
		if(slot == NULL || e->last_ms < slot->last_ms)
			slot = e;
	}
	if(slot != NULL) {
		if(slot->used)
			g2d_tmp_drop(slot);
		slot->surf = *surf;
		slot->bytes = need;
		slot->busy = 1;
		slot->used = 1;
		slot->last_ms = now_ms;
	}
	spin_unlock(&_g2d_tmp_lock);
	return 0;
}

static void g2d_tmp_release(const g2d_attached_t* surf) {
	if(surf == NULL || surf->buffer == NULL)
		return;
	spin_lock(&_g2d_tmp_lock);
	for(uint32_t i = 0; i < G2D_TMP_POOL_MAX; i++) {
		g2d_tmp_entry_t* e = &_g2d_tmp_pool[i];
		if(e->used && e->surf.buffer == surf->buffer) {
			e->busy = 0;
			e->last_ms = kernel_tic_ms(0);
			spin_unlock(&_g2d_tmp_lock);
			return;
		}
	}
	spin_unlock(&_g2d_tmp_lock);
	/* not pooled (every slot was in flight): the segment dies with its
	   only attach, as the per-request path always did */
	g2d_detach(surf);
}

/* GPU-backed 1:1 blit dispatch: the back end is compute-only and has no
   CPU fallback, so return its result verbatim (no split/tail or software
   retry here). */
static int32_t g2d_blt_split(const g2d_attached_t* dst,
		uint32_t* src_buf, ewokos_addr_t src_phy,
		int32_t src_w, int32_t src_h, int32_t sx, int32_t sy, int32_t sw, int32_t sh,
		int32_t dx, int32_t dy, uint8_t use_alpha, uint8_t alpha) {
	if(use_alpha != 0 && alpha == 0)
		return G2D_OK;
	if(use_alpha != 0) {
		return bsp_g2d_blt_alpha(src_buf, src_phy, src_w, src_h,
				sx, sy, sw, sh,
				dst->buffer, dst->phy, (int32_t)dst->width, (int32_t)dst->height,
				dx, dy, sw, sh, alpha);
	}
	return bsp_g2d_blt(src_buf, src_phy, src_w, src_h,
			sx, sy, sw, sh,
			dst->buffer, dst->phy, (int32_t)dst->width, (int32_t)dst->height,
			dx, dy, sw, sh);
}

/* slot: stat index for this request - translucent fills are a different
   back-end path (blend read-modify-write) and are accounted separately */
static int32_t g2dd_handle_fill_rect(proto_t* in, int* slot) {
	g2d_fill_req_t req;
	g2d_attached_t dst;
	int32_t ret = G2D_ERR_FAILED;

	if(in == NULL)
		return G2D_ERR_FAILED;
	if(proto_read_to(in, &req, sizeof(req)) != sizeof(req))
		return G2D_ERR_FAILED;

	if(g2d_attach(&req.dst, &dst) != 0)
		return G2D_ERR_FAILED;

	/* clip the fill rect to the canvas: the back end gets exact
	   in-bounds coordinates only */
	if(!g2d_clip_rect((int32_t)dst.width, (int32_t)dst.height,
			&req.rect.x, &req.rect.y, &req.rect.w, &req.rect.h)) {
		g2d_detach(&dst);
		return 0; /* fully clipped: nothing to fill */
	}

	G2DD_LOG("g2d_fill rect dst: %d x %d, color: 0x%08X, dst phy: 0x%08X\n", dst.width, dst.height, req.color, dst.phy);

	if(((req.color >> 24) & 0xff) == 0xff) {
		ret = bsp_g2d_fill(dst.buffer, dst.phy, (int32_t)dst.width, (int32_t)dst.height, req.rect.x, req.rect.y, req.rect.w, req.rect.h, req.color);
	}
	else {
		*slot = G2DD_STAT_FILL_ALPHA;
		ret = bsp_g2d_fill_alpha(dst.buffer, dst.phy, (int32_t)dst.width, (int32_t)dst.height, req.rect.x, req.rect.y, req.rect.w, req.rect.h, req.color);
	}
	g2d_detach(&dst);
	return ret;
}

/* GPU raw clean/clear: overwrite a clipped rect with the exact ARGB value
   (including alpha 0 or translucent); no CPU fallback exists. */
static int32_t g2dd_handle_clean_rect(proto_t* in) {
	g2d_clean_req_t req;
	g2d_attached_t dst;
	int32_t ret;

	if(in == NULL)
		return G2D_ERR_FAILED;
	if(proto_read_to(in, &req, sizeof(req)) != sizeof(req))
		return G2D_ERR_FAILED;
	if(g2d_attach(&req.dst, &dst) != 0)
		return G2D_ERR_FAILED;
	if(!g2d_clip_rect((int32_t)dst.width, (int32_t)dst.height,
			&req.rect.x, &req.rect.y, &req.rect.w, &req.rect.h)) {
		g2d_detach(&dst);
		return G2D_OK;
	}
	if(dst.phy == 0) {
		g2d_detach(&dst);
		return G2D_ERR_FAILED;
	}
#ifndef BSP_HAS_G2D_CLEAN
	if(bsp_g2d_clean == NULL) {
		g2d_detach(&dst);
		return G2D_ERR_NOT_SUPPORTED;
	}
#endif
	ret = bsp_g2d_clean(dst.buffer, dst.phy,
			(int32_t)dst.width, (int32_t)dst.height,
			req.rect.x, req.rect.y, req.rect.w, req.rect.h, req.color);
	g2d_detach(&dst);
	return ret;
}

/* solid/alpha filled triangle: rasterize into the dst canvas via the back
   end's triangle op. the three vertices pass through verbatim (the back end
   clips each rasterized scanline span to the canvas bounds); a triangle
   whose bounding box is fully outside the canvas is refused here with 0
   (nothing to draw). like fill_rect, a translucent color (a<0xff) takes the
   blend path and is accounted separately. */
static int32_t g2dd_handle_fill_triangle(proto_t* in, int* slot) {
	g2d_triangle_req_t req;
	g2d_attached_t dst;
	int32_t ret;
	int32_t minx, maxx, miny, maxy;

	if(in == NULL)
		return G2D_ERR_FAILED;
	if(proto_read_to(in, &req, sizeof(req)) != sizeof(req))
		return G2D_ERR_FAILED;

	if(g2d_attach(&req.dst, &dst) != 0)
		return G2D_ERR_FAILED;

	/* bounding box of the three vertices, for the fully-outside reject */
	minx = (req.x1 < req.x2) ? req.x1 : req.x2;
	if(req.x3 < minx) minx = req.x3;
	maxx = (req.x1 > req.x2) ? req.x1 : req.x2;
	if(req.x3 > maxx) maxx = req.x3;
	miny = (req.y1 < req.y2) ? req.y1 : req.y2;
	if(req.y3 < miny) miny = req.y3;
	maxy = (req.y1 > req.y2) ? req.y1 : req.y2;
	if(req.y3 > maxy) maxy = req.y3;

	if(minx >= (int32_t)dst.width || miny >= (int32_t)dst.height ||
			maxx < 0 || maxy < 0) {
		g2d_detach(&dst);
		return 0; /* fully clipped: nothing to fill */
	}

	G2DD_LOG("g2d_fill_triangle (%d,%d)(%d,%d)(%d,%d), color: 0x%08X\n",
			req.x1, req.y1, req.x2, req.y2, req.x3, req.y3, req.color);

	if(((req.color >> 24) & 0xff) != 0xff)
		*slot = G2DD_STAT_FILL_ALPHA;

	ret = bsp_g2d_fill_triangle(dst.buffer, dst.phy, (int32_t)dst.width, (int32_t)dst.height, req.x1, req.y1, req.x2, req.y2, req.x3, req.y3, req.color);
	g2d_detach(&dst);
	return ret;
}

/* Render one clipped src->dst blit; picks between the 1:1 pitch-split
   path and the scaled bsp dispatch. */
static int32_t g2d_blit_render(const g2d_attached_t* dst,
		uint32_t* src_buf, ewokos_addr_t src_phy, int32_t src_w, int32_t src_h,
		int32_t sx, int32_t sy, int32_t sw, int32_t sh,
		const g2d_blit_req_t* req, uint8_t use_alpha) {
	int32_t dx;
	int32_t dy;
	int32_t dw;
	int32_t dh;

	if(dst == NULL || dst->buffer == NULL || src_buf == NULL || req == NULL)
		return G2D_ERR_FAILED;
	if(sw <= 0 || sh <= 0 || req->dw <= 0 || req->dh <= 0)
		return G2D_ERR_FAILED;

	/* clip the dst rect to the dst canvas, scaling the src rect with the
	   same proportion: the back end gets exact in-bounds coordinates
	   only */
	dx = req->dx;
	dy = req->dy;
	dw = req->dw;
	dh = req->dh;
	if(!g2d_clip_dst((int32_t)dst->width, (int32_t)dst->height,
			&sx, &sy, &sw, &sh, &dx, &dy, &dw, &dh))
		return 0; /* fully clipped: nothing to draw */

	G2DD_LOG("g2d_blit_render src:%d x %d, dst: %d x %d, alpha: %d, src phy: 0x%08X, dst phy: 0x%08X\n",
            src_w, src_h, dst->width, dst->height, use_alpha, src_phy, dst->phy);

	/* 1:1 copies go straight to the GPU back end (no CPU tail); scaled
	   blits go through the back end's scaled GPU path */
	if(sw == dw && sh == dh) {
		return g2d_blt_split(dst, src_buf, src_phy, src_w, src_h,
				sx, sy, sw, sh, dx, dy, use_alpha, req->alpha);
	}

	if(use_alpha != 0) {
		return bsp_g2d_blt_alpha(src_buf, src_phy, src_w, src_h, sx, sy, sw, sh, dst->buffer, dst->phy, (int32_t)dst->width, (int32_t)dst->height, dx, dy, dw, dh, req->alpha);
	}

	return bsp_g2d_blt(src_buf, src_phy, src_w, src_h, sx, sy, sw, sh, dst->buffer, dst->phy, (int32_t)dst->width, (int32_t)dst->height, dx, dy, dw, dh);
}

/* blit src crop into the dst canvas; with rotation the crop goes into
   temp buffers first, then the rotated result is scaled into the dst
   rect */
static int32_t g2dd_handle_blit(proto_t* in, uint8_t use_alpha) {

	g2d_blit_req_t req;
	g2d_attached_t dst;
	g2d_attached_t src;
	g2d_attached_t cropped;
	g2d_attached_t rotated;
	int32_t degree;
	int32_t rw;
	int32_t rh;
	int32_t ret;

	if(in == NULL)
		return G2D_ERR_FAILED;
	if(proto_read_to(in, &req, sizeof(req)) != sizeof(req))
		return G2D_ERR_FAILED;
	if(req.sw <= 0 || req.sh <= 0)
		return G2D_ERR_FAILED;

	if(g2d_attach(&req.dst, &dst) != 0)
		return G2D_ERR_FAILED;
	if(g2d_attach(&req.src, &src) != 0) {
		g2d_detach(&dst);
		return G2D_ERR_FAILED;
	}

	ret = G2D_ERR_FAILED;
	/* clip the crop rect to the source canvas (cutting), scaling the dst
	   rect with the same proportion; g2d_blit_render clips the dst side
	   the same way */
	if(req.sx < 0) {
		int32_t cut = (int32_t)((int64_t)(-req.sx) * req.dw / req.sw);
		req.dx += cut; req.dw -= cut;
		req.sw += req.sx; req.sx = 0;
	}
	if(req.sy < 0) {
		int32_t cut = (int32_t)((int64_t)(-req.sy) * req.dh / req.sh);
		req.dy += cut; req.dh -= cut;
		req.sh += req.sy; req.sy = 0;
	}
	if(req.sx + req.sw > (int32_t)src.width) {
		int32_t over = req.sx + req.sw - (int32_t)src.width;
		int32_t cut = (int32_t)((int64_t)over * req.dw / req.sw);
		req.dw -= cut; req.sw -= over;
	}
	if(req.sy + req.sh > (int32_t)src.height) {
		int32_t over = req.sy + req.sh - (int32_t)src.height;
		int32_t cut = (int32_t)((int64_t)over * req.dh / req.sh);
		req.dh -= cut; req.sh -= over;
	}
	if(req.sw <= 0 || req.sh <= 0 || req.dw <= 0 || req.dh <= 0)
		goto done;

	/* rotate is clockwise degrees, normalized to [0, 360) */
	degree = g2d_norm_degree(req.rotate);

	/* no rotation: blt scales and clips the crop rect directly */
	if(degree == 0) {
		ret = g2d_blit_render(&dst, src.buffer, src.phy,
				(int32_t)src.width, (int32_t)src.height,
				req.sx, req.sy, req.sw, req.sh, &req, use_alpha);
		goto done;
	}

	/* rotated path: crop into a temp surface, then rotate into another;
	   the temp surfaces are shm-backed so they carry phy to the
	   back end like any client canvas, and pooled across requests. */
	if(g2d_tmp_acquire(req.sw, req.sh, &cropped) != 0)
		goto done;
	ret = g2d_blt_split(&cropped, src.buffer, src.phy,
			(int32_t)src.width, (int32_t)src.height,
			req.sx, req.sy, req.sw, req.sh, 0, 0, 0, 0xff);
	if(ret != 0) {
		g2d_tmp_release(&cropped);
		goto done;
	}

	bsp_g2d_rotated_size(req.sw, req.sh, degree, &rw, &rh);
	if(rw <= 0 || rh <= 0) {
		g2d_tmp_release(&cropped);
		ret = G2D_ERR_FAILED;
		goto done;
	}
	if(g2d_tmp_acquire(rw, rh, &rotated) != 0) {
		g2d_tmp_release(&cropped);
		goto done;
	}
	ret = bsp_g2d_rotate(cropped.buffer, cropped.phy, req.sw, req.sh, rotated.buffer, rotated.phy, rw, rh, degree);
	g2d_tmp_release(&cropped);
	if(ret != 0) {
		g2d_tmp_release(&rotated);
		goto done;
	}

	ret = g2d_blit_render(&dst, rotated.buffer, rotated.phy, rw, rh,
			0, 0, rw, rh, &req, use_alpha);
	g2d_tmp_release(&rotated);

done:
	g2d_detach(&src);
	g2d_detach(&dst);
	return ret;
}

/* rotate the src canvas into the dst canvas; the dst canvas size must
   match the rotated size computed by the backend */
static int32_t g2dd_handle_rotate(proto_t* in) {
	g2d_rotate_req_t req;
	g2d_attached_t src;
	g2d_attached_t dst;
	int32_t degree;
	int32_t rw;
	int32_t rh;
	int32_t ret = G2D_ERR_FAILED;

	if(in == NULL)
		return G2D_ERR_FAILED;
	if(proto_read_to(in, &req, sizeof(req)) != sizeof(req))
		return G2D_ERR_FAILED;

	degree = g2d_norm_degree(req.rotate);
	if(degree == 0)
		return G2D_ERR_FAILED;

	if(g2d_attach(&req.src, &src) != 0)
		return G2D_ERR_FAILED;
	if(g2d_attach(&req.dst, &dst) != 0) {
		g2d_detach(&src);
		return G2D_ERR_FAILED;
	}

	ret = G2D_ERR_FAILED;
	bsp_g2d_rotated_size((int32_t)src.width, (int32_t)src.height,
			degree, &rw, &rh);
	if(rw == (int32_t)dst.width && rh == (int32_t)dst.height) {
		ret = bsp_g2d_rotate(src.buffer, src.phy, (int32_t)src.width, (int32_t)src.height, dst.buffer, dst.phy, rw, rh, degree);
	}

	g2d_detach(&src);
	g2d_detach(&dst);
	return ret;
}

static int32_t g2dd_handle_scale_to(proto_t* in) {
	g2d_scale_to_req_t req;
	g2d_attached_t src;
	g2d_attached_t dst;
	int32_t ret = G2D_ERR_FAILED;

	if(in == NULL)
		return G2D_ERR_FAILED;
	if(proto_read_to(in, &req, sizeof(req)) != sizeof(req))
		return G2D_ERR_FAILED;

	if(g2d_attach(&req.src, &src) != 0)
		return G2D_ERR_FAILED;
	if(g2d_attach(&req.dst, &dst) != 0) {
		g2d_detach(&src);
		return G2D_ERR_FAILED;
	}

	G2DD_LOG("g2dd_handle_scale_to %d x %d, src phy: 0x%08X, dst phy: 0x%08X\n", src.width, src.height, src.phy, dst.phy);

	/* same-size scale_to is a plain 1:1 copy: route it through the pitch
	   split instead of the scaler's internal full-buffer row copy */
	if(src.width == dst.width && src.height == dst.height) {
		ret = g2d_blt_split(&dst, src.buffer, src.phy,
				(int32_t)src.width, (int32_t)src.height,
				0, 0, (int32_t)src.width, (int32_t)src.height, 0, 0, 0, 0xff);
	}
	else {
		ret = bsp_g2d_scale_to(src.buffer, src.phy, (int32_t)src.width, (int32_t)src.height, dst.buffer, dst.phy, (int32_t)dst.width, (int32_t)dst.height);
	}

	g2d_detach(&src);
	g2d_detach(&dst);
	return ret;
}

/* blit a src crop into a raw physical destination (scan-out buffer):
   no dst canvas to attach, the back end writes the physical range
   directly. the src must be a shm canvas with a resolved phy (the only kind the
   hardware 2d can read); the dst range is validated against the
   declared geometry and size here, and against the ram windows inside
   the back end. supports both 1:1 copy and scaled (sw!=dw) blits;
   machines whose bsp declines scaling return an error and the client
   falls back to its own CPU path. */
static int32_t g2dd_handle_blit_to_phy(proto_t* in) {
	g2d_blit_to_phy_req_t req;
	g2d_attached_t src;
	int32_t sx, sy, sw, sh;
	int32_t dx, dy, dw, dh;
	int32_t ret = G2D_ERR_FAILED;

	if(in == NULL)
		return G2D_ERR_FAILED;
	if(proto_read_to(in, &req, sizeof(req)) != sizeof(req))
		return G2D_ERR_FAILED;
	if(req.sw <= 0 || req.sh <= 0 || req.dw <= 0 || req.dh <= 0 ||
			req.dst_w <= 0 || req.dst_h <= 0 || req.dst_size == 0)
		return G2D_ERR_FAILED;
	if(req.pitch < (uint32_t)req.dst_w * 4u || (req.pitch & 3u) != 0)
		return G2D_ERR_FAILED;

	if(g2d_attach(&req.src, &src) != 0)
		return G2D_ERR_FAILED;
	if(src.phy == 0)
		goto done;

	/* clip the src rect to the src canvas, proportionally adjusting the
	   dst rect (handles both 1:1 and scaled blits) */
	sx = req.sx; sy = req.sy; sw = req.sw; sh = req.sh;
	dx = req.dx; dy = req.dy; dw = req.dw; dh = req.dh;
	if(!g2d_clip_dst((int32_t)src.width, (int32_t)src.height,
			&dx, &dy, &dw, &dh, &sx, &sy, &sw, &sh))
		goto done;
	/* clip the dst rect to the visible geometry */
	if(!g2d_clip_dst(req.dst_w, req.dst_h,
			&sx, &sy, &sw, &sh, &dx, &dy, &dw, &dh))
		goto done;
	/* the touched rows must fit the declared physical segment */
	if((uint64_t)(dy + dh - 1) * req.pitch +
			(uint64_t)(dx + dw) * 4u > req.dst_size)
		goto done;

	G2DD_LOG("g2dd_handle_blit_to_phy %d x %d, src phy: 0x%08X, dst: 0x%08X sz:%d\n", src.width, src.height, src.phy, req.dst_phy, req.dst_size);
	ret = bsp_g2d_blt_phy(src.buffer, src.phy, (int32_t)src.width, (int32_t)src.height, sx, sy, sw, sh, req.dst_phy, req.dst_size, req.dst_w, req.dst_h, req.pitch, dx, dy, dw, dh);
done:
	g2d_detach(&src);
	return ret;
}

/* rotate a src crop by a right angle straight into a raw physical
   destination (rotated-panel scan-out). unlike blit_to_phy nothing is
   clipped: the crop must lie inside the src canvas and the rotated rect
   inside the declared dst geometry, otherwise the request fails before
   the back end sees it. the back end answers -1 for a geometry it has
   no engine path for (nothing written) and the client runs that rect on
   its own; G2D_ERR_NOT_SUPPORTED means no such path at all. */
static int32_t g2dd_handle_rotate_to_phy(proto_t* in) {
	g2d_rotate_to_phy_req_t req;
	g2d_attached_t src;
	int32_t degree;
	int32_t rw, rh;
	int32_t ret = G2D_ERR_FAILED;

	if(in == NULL)
		return G2D_ERR_FAILED;
	if(proto_read_to(in, &req, sizeof(req)) != sizeof(req))
		return G2D_ERR_FAILED;
	if(req.sw <= 0 || req.sh <= 0 || req.sx < 0 || req.sy < 0 ||
			req.dst_w <= 0 || req.dst_h <= 0 || req.dst_size == 0 ||
			req.dx < 0 || req.dy < 0)
		return G2D_ERR_FAILED;
	if(req.pitch < (uint32_t)req.dst_w * 4u || (req.pitch & 3u) != 0)
		return G2D_ERR_FAILED;
	degree = g2d_norm_degree(req.rotate);
	if(degree != 90 && degree != 180 && degree != 270)
		return G2D_ERR_FAILED;

	if(g2d_attach(&req.src, &src) != 0)
		return G2D_ERR_FAILED;
	if(src.phy == 0)
		goto done;
	if(req.sx > (int32_t)src.width - req.sw || req.sy > (int32_t)src.height - req.sh)
		goto done;

	bsp_g2d_rotated_size(req.sw, req.sh, degree, &rw, &rh);
	if(rw <= 0 || rh <= 0 || req.dx > req.dst_w - rw || req.dy > req.dst_h - rh)
		goto done;
	/* the touched rows must fit the declared physical segment */
	if((uint64_t)(req.dy + rh - 1) * req.pitch +
			(uint64_t)(req.dx + rw) * 4u > req.dst_size)
		goto done;

	G2DD_LOG("g2dd_handle_rotate_to_phy %d x %d crop %d,%d %dx%d rot %d -> 0x%08X +%d,%d\n",
			src.width, src.height, req.sx, req.sy, req.sw, req.sh, degree, req.dst_phy, req.dx, req.dy);
	ret = bsp_g2d_rotate_phy(src.buffer, src.phy, (int32_t)src.width, (int32_t)src.height, req.sx, req.sy, req.sw, req.sh, req.dst_phy, req.dst_size, req.dst_w, req.dst_h, req.pitch, req.dx, req.dy, degree);
done:
	g2d_detach(&src);
	return ret;
}

static char* g2d_strdup(const char* s) {
	size_t len;
	char* ret;

	if(s == NULL)
		return NULL;
	len = strlen(s);
	ret = (char*)malloc(len + 1);
	if(ret == NULL)
		return NULL;
	memcpy(ret, s, len + 1);
	return ret;
}

static char* g2d_cmd(vdevice_t* dev, int from_pid, int argc, char** argv, void* p) {
	(void)dev;
	(void)from_pid;
	(void)p;

	if(argc <= 0 || argv == NULL || argv[0] == NULL)
		return NULL;

	if(strcmp(argv[0], "info") == 0)
		return g2d_strdup("stateless argb8888 shm canvases via soft");

	/* `devcmd /dev/g2d sleep|wake` is powerd's GPU power hint: on sleep the
	   back end may collapse idle GPU power domains (QCOM8GEN3: GMU IFPC), on wake
	   it restores them.  bsp_g3d_sleep is a weak symbol - only the QCOM8GEN3 BSP
	   defines it, every other machine resolves it to NULL and declines, so
	   the shared compositor needs no per-machine #ifdef. */
	if(strcmp(argv[0], "sleep") == 0 || strcmp(argv[0], "wake") == 0) {
		extern int32_t bsp_g3d_sleep(int32_t sleep) __attribute__((weak));
		if(bsp_g3d_sleep == NULL)
			return g2d_strdup("gpu power: not supported\n");
		int32_t rc = bsp_g3d_sleep(strcmp(argv[0], "sleep") == 0 ? 1 : 0);
		return g2d_strdup(rc == 0 ? "ok\n" : "gpu power: declined\n");
	}

	/* `devcmd /dev/g2d cache 0|1` toggles the attach cache at runtime,
	   `devcmd /dev/g2d cache` reports the hit/miss/evict counters. The
	   table walk, its counters and the drain all run under _g2d_map_lock
	   (see the lock comment at the top of this file). */
	if(strcmp(argv[0], "cache") == 0) {
		char buf[320];
		uint32_t slots = 0;
		int32_t on;
		uint64_t hits, misses, swept, evicts, bytes;
		int32_t enabled;

		g2d_map_lock();
		if(argc > 1 && argv[1] != NULL) {
			on = (atoi(argv[1]) != 0) ? 1 : 0;
			/* never leave cached mappings behind a bypass: their shmdt
			   would come from a path the cache cannot see */
			if(on == 0 && _g2d_cache_enabled != 0)
				g2d_cache_drain();
			_g2d_cache_enabled = on;
		}
		for(uint32_t i = 0; i < G2D_ATTACH_CACHE_MAX; i++) {
			if(_g2d_attach_cache[i].used)
				slots++;
		}
		enabled = _g2d_cache_enabled;
		hits = _g2d_cache_hits;
		misses = _g2d_cache_misses;
		swept = _g2d_cache_swept;
		evicts = _g2d_cache_evicts;
		bytes = _g2d_cache_bytes;
		g2d_map_unlock();

		/* the rotated-blit scratch pool reports alongside: a low hit rate
		   there means per-frame rotated blits are still paying shmget */
		uint64_t thits, tmisses;
		uint32_t tslots = 0, tbytes = 0;
		spin_lock(&_g2d_tmp_lock);
		for(uint32_t i = 0; i < G2D_TMP_POOL_MAX; i++) {
			if(_g2d_tmp_pool[i].used) {
				tslots++;
				tbytes += _g2d_tmp_pool[i].bytes;
			}
		}
		thits = _g2d_tmp_hits;
		tmisses = _g2d_tmp_misses;
		spin_unlock(&_g2d_tmp_lock);

		snprintf(buf, sizeof(buf),
				"cache %s hits %llu miss %llu sweep %llu evict %llu slots %u/%u pin %uKB/%uKB "
				"tmp hits %llu miss %llu slots %u/%u pin %uKB",
				enabled ? "on" : "off",
				(unsigned long long)hits,
				(unsigned long long)misses,
				(unsigned long long)swept,
				(unsigned long long)evicts,
				(unsigned int)slots,
				(unsigned int)G2D_ATTACH_CACHE_MAX,
				(unsigned int)(bytes / 1024),
				(unsigned int)(g2d_cache_budget(NULL) / 1024),
				(unsigned long long)thits,
				(unsigned long long)tmisses,
				(unsigned int)tslots,
				(unsigned int)G2D_TMP_POOL_MAX,
				(unsigned int)(tbytes / 1024));
		return g2d_strdup(buf);
	}

	/* `devcmd /dev/g2d stat` reports per-command request counts and
	   average handler time, then whatever the back end has to add
	   (bsp_g2d_cmd, e.g. the GPU's per-dispatch phase split);
	   `devcmd /dev/g2d stat reset` reports and zeroes both. A snapshot
	   of relaxed atomics: counts and times from one command may be
	   off by an in-flight request, which is noise against the
	   thousands a benchmark run produces. */
	if(strcmp(argv[0], "stat") == 0) {
		char buf[1024];
		char bsp[512];
		int reset = (argc > 1 && argv[1] != NULL && strcmp(argv[1], "reset") == 0);
		size_t off = 0;
		int n;

		for(int i = 0; i < G2DD_STAT_CMDS; i++) {
			uint64_t cnt = __atomic_load_n(&_g2dd_stat_cnt[i], __ATOMIC_RELAXED);
			uint64_t ns = __atomic_load_n(&_g2dd_stat_ns[i], __ATOMIC_RELAXED);
			if(reset) {
				__atomic_store_n(&_g2dd_stat_cnt[i], 0, __ATOMIC_RELAXED);
				__atomic_store_n(&_g2dd_stat_ns[i], 0, __ATOMIC_RELAXED);
			}
			if(cnt == 0)
				continue;
			n = snprintf(buf + off, sizeof(buf) - off, "%s %llu avg %lluus\n",
					_g2dd_stat_name[i],
					(unsigned long long)cnt,
					(unsigned long long)(ns / cnt / 1000u));
			if(n < 0 || (size_t)n >= sizeof(buf) - off)
				break;
			off += (size_t)n;
		}
		if(bsp_g2d_cmd(argc, argv, bsp, sizeof(bsp)) == 0)
			snprintf(buf + off, sizeof(buf) - off, "%s\n", bsp);
		else if(off == 0)
			snprintf(buf, sizeof(buf), "no requests\n");
		return g2d_strdup(buf);
	}

	/* anything else is the back end's to answer or ignore */
	{
		char buf[1024];
		if(bsp_g2d_cmd(argc, argv, buf, sizeof(buf)) == 0)
			return g2d_strdup(buf);
	}
	return NULL;
}

/* A2D-class backends decline packed pitches that are not a multiple of
   64 bytes (the pitch fields are shr6, so the width must be a multiple
   of 16). That geometry limit belongs to the engine, not to every canvas
   owner: instead of pushing pitch padding up into the compositor/apps,
   stage the rect through a pooled scratch canvas whose pitch IS aligned.
   The rect travels with a radius-wide margin of real canvas pixels so
   the kernel's boundary clamping sees the same neighborhood an in-place
   blur would; the <=15 padding columns are edge-replicated. Only the
   final copy-back writes the client canvas, and only after the GPU pass
   succeeded. Called ONLY after a direct attempt answered G2D_ERR_FAILED
   (declined, nothing submitted - submitted faults map to G2D_ERR_TIMEOUT
   and must never be replayed). */
/* GPU-only blur of a clipped canvas rect, in place. Exact backends use
   separable Q16 stages; QCOM8GEN3 uses a throughput-first bilinear mip cascade.
   Scratch guarantees (h-1) canvas-pitch rows plus one rect row. Backend
   geometry/radius restrictions return FAILED with dst unchanged (scratch
   is disposable); the client may then run its software blur. Submitted
   faults/timeouts are terminal and must not be replayed. */
static int32_t g2dd_handle_gaussian_blur(proto_t* in) {
	g2d_gaussian_blur_req_t req;
	g2d_attached_t dst;
	g2d_attached_t tmp;
	int32_t x, y, w, h;
	int64_t left, top, right, bottom;
	int32_t gpu_eligible;
	int32_t ret;

	if(in == NULL)
		return G2D_ERR_FAILED;
	if(proto_read_to(in, &req, sizeof(req)) != sizeof(req)) {
		return G2D_ERR_FAILED;
	}
	if(req.radius <= 0) {
		return G2D_ERR_FAILED;
	}

	if(g2d_attach(&req.dst, &dst) != 0) {
		return G2D_ERR_FAILED;
	}

	/* clamp the requested rect into the dst canvas (same rule the arch
	   engine and graph_gaussian_cpu use) */
	left = req.rect.x; top = req.rect.y;
	right = left + (int64_t)req.rect.w;
	bottom = top + (int64_t)req.rect.h;
	if(left < 0) left = 0;
	if(top < 0) top = 0;
	if(right > dst.width) right = dst.width;
	if(bottom > dst.height) bottom = dst.height;
	if(right <= left || bottom <= top || dst.width > INT32_MAX || dst.height > INT32_MAX) {
		g2d_detach(&dst);
		return G2D_ERR_FAILED;
	}
	x = (int32_t)left; y = (int32_t)top;
	w = (int32_t)(right-left); h = (int32_t)(bottom-top);

	/* Check the portable minimum with wide arithmetic. Each BSP proves
	   its own layout fits this budget before submitting a GPU write. */
	gpu_eligible = (req.radius >= 1 &&
			req.tmp.size >=
				(uint64_t)(h - 1) * (uint32_t)dst.width * 4u +
				(uint64_t)w * 4u);

	ret = G2D_ERR_FAILED;
	if(gpu_eligible) {
		if(g2d_attach(&req.tmp, &tmp) == 0) {
			ret = bsp_g2d_gaussian_blur(dst.buffer, dst.phy, tmp.buffer, tmp.phy, (int32_t)dst.width, (int32_t)dst.height, x, y, w, h, req.radius);
			g2d_detach(&tmp);
		}
	}

	g2d_detach(&dst);
	return ret; /* 0 = G2D_OK, -1 = G2D_ERR_FAILED */
}

/* portablegl GPU full-frame clear: attach the dst render target and hand
   its physical base to the back end.  GPU-only - there is no driver CPU
   fallback (the portablegl client keeps its own clear); a machine with no
   3D path, or a non-GPU-visible target, answers G2D_ERR_NOT_SUPPORTED so
   the client latches the capability off and stops offloading. */
static int32_t g2dd_handle_pgl_clear(proto_t* in) {
	g2d_pgl_req_t req;
	g2d_attached_t dst;
	uint32_t stride;
	int32_t ret;

	if(in == NULL)
		return G2D_ERR_FAILED;
	if(proto_read_to(in, &req, sizeof(req)) != sizeof(req))
		return G2D_ERR_FAILED;

	if(g2d_attach(&req.dst, &dst) != 0)
		return G2D_ERR_FAILED;
	if(dst.phy == 0) {
		g2d_detach(&dst);
		return G2D_ERR_NOT_SUPPORTED;
	}

	stride = req.stride ? req.stride : dst.width * 4u;
	g2d_att_cache_sync(&dst, SYS_CACHE_OP_CLEAN);
	ret = bsp_g3d_clear(dst.buffer, dst.phy, (int32_t)dst.width, (int32_t)dst.height, stride, req.fmt, req.color, req.rb_swap);
	if(ret == G2D_OK)
		g2d_att_cache_sync(&dst, SYS_CACHE_OP_INVAL);
	g2d_detach(&dst);
	return ret;
}

/* forward: ownership probe defined with the PGL owner table below */
static int g2dd_pgl_prog_owned(int h, int from_pid);

/* portablegl GPU primitive draw: attach the render target plus the two
   CPU-computed vertex canvases (pos float3, col byte4) and hand their
   physical bases to the back end zero-copy.  All three must be
   GPU-addressable (resolved phy); an unresolvable buffer or a machine with no 3D path
   answers G2D_ERR_NOT_SUPPORTED.  The back end applies its own state /
   geometry gate and declines (G2D_ERR_NOT_SUPPORTED) anything outside the
   supported subset, never drawing it incorrectly. */
static int32_t g2dd_handle_pgl_draw(proto_t* in, int from_pid) {
	g2d_pgl_req_t req;
	g2d_attached_t dst;
	g2d_attached_t pos;
	g2d_attached_t col;
	g2d_attached_t z;
	g2d_attached_t tex;
	g2d_attached_t uv;
	g2d_attached_t unif;
	g2d_attached_t ctex[G2D_PGL_MAX_TEX_UNITS];
	int have_ctex[G2D_PGL_MAX_TEX_UNITS];
	const void* unif_ptr = NULL;
	int have_unif = 0;
	ewokos_addr_t z_phy = 0;
	int have_z = 0;
	int have_tex = 0;
	int have_uv = 0;
	g2d_pgl_tex_t texreq;
	g2d_pgl_ctex_t ctexreq;
	int use_tex = 0;
	int use_ctex = 0;
	uint32_t stride;
	int32_t ret;
	int col_absent;

	if(in == NULL)
		return G2D_ERR_FAILED;
	if(proto_read_to(in, &req, sizeof(req)) != sizeof(req))
		return G2D_ERR_FAILED;
	if(req.nverts == 0 || req.nverts > G2D_PGL_MAX_VERTS)
		return G2D_ERR_FAILED;
	/* a compiled-shader draw must name a live program owned by the
	   requester; fixed-function draws (prog_handle < 0) carry no handle */
	if(req.prog_handle >= 0 && !g2dd_pgl_prog_owned(req.prog_handle, from_pid)) {
		slog("g2dd: pgl_draw handle %d not owned by pid %d\n",
		     req.prog_handle, from_pid);
		return G2D_ERR_FAILED;
	}
	/* col is optional on two paths: the TEX_MOD fixed-function path (uv
	   replaces it in attribute slot 1) and the compiled-shader path
	   (prog_handle >= 0), where a pos-only program (e.g. shadertoy's
	   full-screen quad) derives colour procedurally and stages no colour
	   attribute, so the client sends a zero-size col canvas.  A compiled
	   draw that DOES supply col (e.g. a de-interleaved mesh's attr-1
	   NORMAL stream) sends col.size != 0 and is validated like any other. */
	col_absent = (req.col.size == 0) &&
	             (req.fs_id == G2D_PGL_FS_TEX_MOD || req.prog_handle >= 0);
	/* the vertex canvases are modelled w=nverts (pos h=3, col h=1) so the
	   driver's size>=w*h*4 attach check encodes the byte count; make sure
	   the declared width agrees with nverts.  pos is always required and uv
	   is modelled w=nverts h=3 (nverts*3*4 == nverts*12 bytes). */
	if(req.pos.w != req.nverts)
		return G2D_ERR_FAILED;
	if(req.fs_id == G2D_PGL_FS_TEX_MOD) {
		if(req.uv.w != req.nverts || req.uv.size == 0 || req.tex.size == 0)
			return G2D_ERR_FAILED;
	} else if(!col_absent && req.col.w != req.nverts) {
		return G2D_ERR_FAILED;
	}

	if(g2d_attach(&req.dst, &dst) != 0)
		return G2D_ERR_FAILED;
	if(dst.phy == 0) {
		g2d_detach(&dst);
		return G2D_ERR_NOT_SUPPORTED;
	}
	if(g2d_attach(&req.pos, &pos) != 0) {
		g2d_detach(&dst);
		return G2D_ERR_FAILED;
	}
	/* col is optional on the TEX_MOD / compiled pos-only paths: an unused
	   zero-size canvas skips attach so the caller does not need to allocate
	   a placeholder. */
	if(!col_absent) {
		if(g2d_attach(&req.col, &col) != 0) {
			g2d_detach(&pos);
			g2d_detach(&dst);
			return G2D_ERR_FAILED;
		}
	} else {
		memset(&col, 0, sizeof(col));
	}
	if(pos.phy == 0 ||
	   (!col_absent && (col.phy == 0))) {
		ret = G2D_ERR_NOT_SUPPORTED;
		goto done;
	}
	/* the persistent Z32F depth surface is optional (z.size == 0 -> the back
	   end keeps tile-local Z).  When present it must have a resolved phy and
	   GPU-addressable like the render target; a Z canvas that cannot be
	   attached declines (NOT_SUPPORTED) rather than rendering against a
	   stale or absent depth buffer. */
	if(req.z.size != 0) {
		if(g2d_attach(&req.z, &z) != 0) {
			ret = G2D_ERR_FAILED;
			goto done;
		}
		have_z = 1;
		if(z.phy == 0) {
			ret = G2D_ERR_NOT_SUPPORTED;
			goto done;
		}
		z_phy = z.phy;
	}
	/* Phase D: the TEX_MOD path resolves two additional canvases (linear
	   RGBA8 texture image + per-vertex uv float3 attribute) into a filled
	   g2d_pgl_tex_t.  A non-TEX_MOD request leaves use_tex == 0 and passes
	   NULL, so the raspi5 back end keeps every tex field zero. */
	memset(&texreq, 0, sizeof(texreq));
	if(req.fs_id == G2D_PGL_FS_TEX_MOD) {
		if(g2d_attach(&req.tex, &tex) != 0) {
			ret = G2D_ERR_FAILED;
			goto done;
		}
		have_tex = 1;
		if(g2d_attach(&req.uv, &uv) != 0) {
			ret = G2D_ERR_FAILED;
			goto done;
		}
		have_uv = 1;
		if(tex.phy == 0 ||
		   uv.phy == 0) {
			ret = G2D_ERR_NOT_SUPPORTED;
			goto done;
		}
		texreq.tex_phy    = tex.phy;
		texreq.tex_stride = req.tex_stride;
		texreq.tex_w      = req.tex_w;
		texreq.tex_h      = req.tex_h;
		texreq.uv_phy     = uv.phy;
		use_tex = 1;
	}

	/* WS4 compiled-shader draw: when prog_handle >= 0 the back end builds the
	   V3D shader-state record from the cached program and CPU-reads the
	   per-draw GL uniform storage (num_uniforms u32 values) to expand its
	   QUNIFORM stream.  The uniform canvas is attached for its CPU buffer
	   (not its phys); a fixed-function draw (prog_handle < 0) skips it. */
	if(req.prog_handle >= 0 && req.num_uniforms > 0) {
		if(req.unif.size < req.num_uniforms * 4u ||
		   req.unif.w != req.num_uniforms) {
			ret = G2D_ERR_FAILED;
			goto done;
		}
		if(g2d_attach(&req.unif, &unif) != 0) {
			ret = G2D_ERR_FAILED;
			goto done;
		}
		have_unif = 1;
		if(unif.buffer == NULL) {
			ret = G2D_ERR_FAILED;
			goto done;
		}
		unif_ptr = unif.buffer;
	}

	/* WS4 compiled-shader sampler bindings: attach each of the up-to-4
	   per-unit texture canvases the client staged in req.ctex[] and build
	   a filled g2d_pgl_ctex_t so the raspi5 back end can point each TMU
	   slot at its resolved physical base.  A slot with size == 0 stays
	   unbound (ctex_phy[i] = 0), which is safe for programs whose FS
	   never samples that unit.  A fixed-function draw (prog_handle < 0)
	   skips this block entirely, so use_ctex stays 0 and NULL is passed
	   to bsp_g3d_draw.  Each attached canvas must be GPU-visible
	   (like the TEX_MOD tex image); an unresolvable ctex declines the whole
	   draw rather than partially binding (the FS may sample any unit). */
	memset(&ctexreq, 0, sizeof(ctexreq));
	memset(have_ctex, 0, sizeof(have_ctex));
	if(req.prog_handle >= 0) {
		uint32_t i;
		for(i = 0; i < G2D_PGL_MAX_TEX_UNITS; i++) {
			if(req.ctex[i].size == 0)
				continue;
			if(g2d_attach(&req.ctex[i], &ctex[i]) != 0) {
				ret = G2D_ERR_FAILED;
				goto done;
			}
			have_ctex[i] = 1;
			if(ctex[i].phy == 0) {
				ret = G2D_ERR_NOT_SUPPORTED;
				goto done;
			}
			ctexreq.ctex_phy[i]    = ctex[i].phy;
			ctexreq.ctex_stride[i] = req.ctex_stride[i];
			ctexreq.ctex_w[i]      = req.ctex_w[i];
			ctexreq.ctex_h[i]      = req.ctex_h[i];
			ctexreq.ctex_tiling[i] = req.ctex_tiling[i];
			ctexreq.ctex_ub_pad[i] = req.ctex_ub_pad[i];
			ctexreq.ctex_depth[i]       = req.ctex_depth[i];
			ctexreq.ctex_arrstride64[i] = req.ctex_arrstride64[i];
			ctexreq.ctex_levels[i]      = req.ctex_levels[i];
			ctexreq.ctex_sampler[i]     = req.ctex_sampler[i];
			use_ctex = 1;
		}
	}

	stride = req.stride ? req.stride : dst.width * 4u;
	/* Cacheable canvases: flush CPU-written inputs/dst to DRAM before the
	   GPU reads/writes them, then drop stale CPU lines after dst is written. */
	g2d_att_cache_sync(&dst, SYS_CACHE_OP_CLEAN);
	g2d_att_cache_sync(&pos, SYS_CACHE_OP_CLEAN);
	if(!col_absent)
		g2d_att_cache_sync(&col, SYS_CACHE_OP_CLEAN);
	if(have_z)
		g2d_att_cache_sync(&z, SYS_CACHE_OP_CLEAN);
	if(have_tex)
		g2d_att_cache_sync(&tex, SYS_CACHE_OP_CLEAN);
	if(have_uv)
		g2d_att_cache_sync(&uv, SYS_CACHE_OP_CLEAN);
	if(have_unif)
		g2d_att_cache_sync(&unif, SYS_CACHE_OP_CLEAN);
	{
		uint32_t ci;
		for(ci = 0; ci < G2D_PGL_MAX_TEX_UNITS; ci++)
			if(have_ctex[ci])
				g2d_att_cache_sync(&ctex[ci], SYS_CACHE_OP_CLEAN);
	}
	ret = bsp_g3d_draw(dst.phy, (int32_t)dst.width, (int32_t)dst.height, stride, req.fmt, req.mode, req.nverts, pos.phy, col.phy, req.fs_id, req.color, req.rb_swap, req.depth_func, req.depth_mask, req.blend_en, req.cull_en, z_phy, req.z_stride, req.first_frame, req.clear_rgba, req.clear_z, &req.ext, use_tex ? &texreq : NULL, req.prog_handle, unif_ptr, req.num_uniforms, use_ctex ? &ctexreq : NULL);
	if(ret == G2D_OK)
		g2d_att_cache_sync(&dst, SYS_CACHE_OP_INVAL);
done:
	{
		uint32_t i;
		for(i = 0; i < G2D_PGL_MAX_TEX_UNITS; i++)
			if(have_ctex[i])
				g2d_detach(&ctex[i]);
	}
	if(have_unif)
		g2d_detach(&unif);
	if(have_uv)
		g2d_detach(&uv);
	if(have_tex)
		g2d_detach(&tex);
	if(have_z)
		g2d_detach(&z);
	if(!col_absent)
		g2d_detach(&col);
	g2d_detach(&pos);
	g2d_detach(&dst);
	return ret;
}

/* portablegl compiled-shader program upload: attach the CPU-side blob canvas
   (a serialized g2d_pgl_program_blob_t header + QPU/uniform payload) and hand
   it to the back end, which parses it and copies the QPU into GPU dma.  The
   blob needs only a readable mapping (no phy requirement): bsp_g3d
   reads it on the CPU.  On success the non-negative program handle is returned
   via *handle_out and this returns G2D_OK, so the handle rides the reply
   payload (never the status int) because dev_cntl_by_pid normalises a positive
   status to -1.  A machine with no 3D path, or a malformed blob, answers a
   negative G2D_ERR_* so the client latches that program back to its CPU path.

   Program ownership: the back end caches only a handful of programs and a
   client never tells us when it exits (shadertoy uploads 11 per launch), so
   every handle is recorded against the uploading process (pid + kernel uuid,
   so a recycled pid cannot inherit it) and, before each new upload, handles
   whose owner is gone are released through bsp_g3d_program_free.  Uploads
   are rare and may block in the back end (dma_alloc), hence a mutex rather
   than one of the spinlocks.  Sized to cover the back end's program slot
   space (8gen3 adreno_3d.c ADRENO_3D_MAX_PROGS): a KUDA ops image uploads
   one program per kernel (68+), handles index these tables directly. */
#define G2DD_PROG_OWNERS 128

typedef struct {
	int      used;
	int      pid;
	uint32_t uuid;
} g2dd_prog_owner_t;

static g2dd_prog_owner_t _g2dd_prog_owner[G2DD_PROG_OWNERS];
static pthread_mutex_t _g2dd_prog_lock = PTHREAD_MUTEX_INITIALIZER;

/* owner alive: pid still maps to the same task instance and is not winding
   down.  proc_info fails once the pid is recycled or gone. */
static int g2dd_prog_owner_alive(const g2dd_prog_owner_t* o) {
	procinfo_t pi;
	if(proc_info(o->pid, &pi) != 0)
		return 0;
	if(o->uuid != 0 && pi.uuid != o->uuid)
		return 0;
	return pi.state != UNUSED && pi.state != ZOMBIE;
}

/* The Adreno back end keeps CL compute and PGL geometry programs in ONE
   shared slot table (both bsp_cl_program and bsp_g3d_program call
   adreno_3d_program_load), so the two owner tables index the SAME backend
   slots even though they are tracked separately here.  A sweep in one space
   must therefore never release a slot that a live program in the other space
   still occupies: a stale PGL owner entry left by an exited client would
   otherwise free the slot a running client's CL compute program now holds,
   the next PGL upload reuses it as a geometry kernel, and every later CL
   dispatch on that handle declines (is_geom) into a catastrophic native-res
   CPU fallback.  Forward declaration of the CL owner table for the cross-check
   in g2dd_prog_sweep (defined below alongside the CL handlers). */
static g2dd_prog_owner_t _g2dd_cl_prog_owner[G2DD_PROG_OWNERS];

/* release every program whose owning client has exited (caller holds
   _g2dd_prog_lock) */
static void g2dd_prog_sweep(void) {
	int h;
	for(h = 0; h < G2DD_PROG_OWNERS; h++) {
		g2dd_prog_owner_t* o = &_g2dd_prog_owner[h];
		g2dd_prog_owner_t* c;
		if(!o->used || g2dd_prog_owner_alive(o))
			continue;
		/* Shared backend slot: if a live CL program claims this slot, drop
		   only the stale PGL claim and keep the slot (do NOT free it). */
		c = &_g2dd_cl_prog_owner[h];
		if(c->used && g2dd_prog_owner_alive(c)) {
			memset(o, 0, sizeof(*o));
			continue;
		}
		slog("g2dd: pgl_program %d owner pid %d gone, freed (%d)\n",
			h, o->pid, bsp_g3d_program_free(h));
		memset(o, 0, sizeof(*o));
	}
}

static void g2dd_prog_record(int h, int from_pid) {
	g2dd_prog_owner_t* o;
	procinfo_t pi;
	int pid;

	if(h < 0 || h >= G2DD_PROG_OWNERS)
		return;
	/* a thread's request is owned by its process */
	pid = proc_getpid(from_pid);
	if(pid < 0)
		pid = from_pid;
	o = &_g2dd_prog_owner[h];
	o->used = 1;
	o->pid = pid;
	o->uuid = (proc_info(pid, &pi) == 0) ? pi.uuid : 0;
}

/* self-locking ownership probe for the draw path (forward-declared above
   g2dd_handle_pgl_draw): a compiled-shader draw must name a live PGL
   program owned by the requester, same rule as the CL dispatch gate. */
static int g2dd_pgl_prog_owned(int h, int from_pid) {
	g2dd_prog_owner_t* o;
	int pid, ok;

	if(h < 0 || h >= G2DD_PROG_OWNERS)
		return 0;
	pthread_mutex_lock(&_g2dd_prog_lock);
	o = &_g2dd_prog_owner[h];
	ok = o->used && g2dd_prog_owner_alive(o);
	if(ok) {
		pid = proc_getpid(from_pid);
		if(pid < 0)
			pid = from_pid;
		ok = (o->pid == pid);
	}
	pthread_mutex_unlock(&_g2dd_prog_lock);
	return ok;
}

static int32_t g2dd_handle_pgl_program(proto_t* in, int from_pid, int* handle_out) {
	g2d_pgl_program_req_t req;
	g2d_attached_t blob;
	int32_t h;

	*handle_out = 0;
	if(in == NULL)
		return G2D_ERR_FAILED;
	if(proto_read_to(in, &req, sizeof(req)) != sizeof(req))
		return -10;   /* diag: req struct size mismatch client vs daemon */
	/* transport sanity: the canvas must at least hold the fixed header so the
	   back end can dereference it safely.  Full magic/version/payload validation
	   lives in bsp_g3d_program (the only layer that both knows the blob layout
	   and owns a 3D back end). */
	if(req.blob.size < sizeof(g2d_pgl_program_blob_t)) {
		slog("g2dd: pgl_program blob %u < header\n", req.blob.size);
		return -11;
	}

	if(g2d_attach(&req.blob, &blob) != 0) {
		slog("g2dd: pgl_program attach shm %d size %u failed\n", req.blob.shm_id, req.blob.size);
		return -12;
	}
	if(blob.buffer == NULL) {
		g2d_detach(&blob);
		return -13;
	}

	pthread_mutex_lock(&_g2dd_prog_lock);
	g2dd_prog_sweep();
	h = bsp_g3d_program(blob.buffer, req.blob.size);
	if(h >= 0)
		g2dd_prog_record(h, from_pid);
	pthread_mutex_unlock(&_g2dd_prog_lock);
	g2d_detach(&blob);

	if(h >= 0) {
		*handle_out = h;
		return G2D_OK;
	}
	return h; /* negative G2D_ERR_* passes through verbatim */
}

/* OpenCL compute program upload / dispatch / free.  These mirror the pgl
   compiled-shader path exactly: the blob is the same g2d_pgl_program_blob_t
   wire format (compute stage only), the handle rides the reply's second int,
   and handles are recorded against the uploading pid and swept when it exits.
   CL gets its own owner table and lock for the upload/dispatch serialisation,
   but NOTE the Adreno back end stores CL and PGL programs in one shared slot
   table, so both sweeps cross-check the other owner table before freeing a
   slot (see g2dd_prog_sweep); the alive-probe is generic and shared.  The CL
   owner table itself is forward-declared above g2dd_prog_sweep. */
static pthread_mutex_t _g2dd_cl_prog_lock = PTHREAD_MUTEX_INITIALIZER;

/* release every CL program whose owning client has exited (caller holds
   _g2dd_cl_prog_lock) */
static void g2dd_cl_prog_sweep(void) {
	int h;
	for(h = 0; h < G2DD_PROG_OWNERS; h++) {
		g2dd_prog_owner_t* o = &_g2dd_cl_prog_owner[h];
		g2dd_prog_owner_t* p;
		if(!o->used || g2dd_prog_owner_alive(o))
			continue;
		/* Shared backend slot: if a live PGL program claims this slot, drop
		   only the stale CL claim and keep the slot (do NOT free it). */
		p = &_g2dd_prog_owner[h];
		if(p->used && g2dd_prog_owner_alive(p)) {
			memset(o, 0, sizeof(*o));
			continue;
		}
		slog("g2dd: cl_program %d owner pid %d gone, freed (%d)\n",
			h, o->pid, bsp_cl_program_free(h));
		memset(o, 0, sizeof(*o));
	}
}

static void g2dd_cl_prog_record(int h, int from_pid) {
	g2dd_prog_owner_t* o;
	procinfo_t pi;
	int pid;

	if(h < 0 || h >= G2DD_PROG_OWNERS)
		return;
	pid = proc_getpid(from_pid);
	if(pid < 0)
		pid = from_pid;
	o = &_g2dd_cl_prog_owner[h];
	o->used = 1;
	o->pid = pid;
	o->uuid = (proc_info(pid, &pi) == 0) ? pi.uuid : 0;
}

/* caller holds _g2dd_cl_prog_lock: a dispatch/free must name a LIVE CL
   program owned by the requesting process. Handles are small integers
   anyone can guess and the device node is world-writable, so without
   this check any local client could dispatch through - or free - another
   process's program. The uuid probe in owner_alive rules out a recycled
   pid inheriting the handle. */
static int g2dd_cl_prog_owned(int h, int from_pid) {
	g2dd_prog_owner_t* o;
	int pid;

	if(h < 0 || h >= G2DD_PROG_OWNERS)
		return 0;
	o = &_g2dd_cl_prog_owner[h];
	if(!o->used || !g2dd_prog_owner_alive(o))
		return 0;
	/* a thread's request is owned by its process, same rule as record */
	pid = proc_getpid(from_pid);
	if(pid < 0)
		pid = from_pid;
	return o->pid == pid;
}

static int32_t g2dd_handle_cl_program(proto_t* in, int from_pid, int* handle_out) {
	g2d_cl_program_req_t req;
	g2d_attached_t blob;
	int32_t h;

	*handle_out = 0;
	if(in == NULL)
		return G2D_ERR_FAILED;
	if(proto_read_to(in, &req, sizeof(req)) != sizeof(req))
		return -10;   /* diag: req struct size mismatch client vs daemon */
	/* the canvas must at least hold the fixed header so the back end can
	   dereference it safely; full magic/version/payload validation lives in
	   bsp_cl_program (the only layer that both knows the blob layout and owns
	   a compute back end). */
	if(req.blob.size < sizeof(g2d_pgl_program_blob_t)) {
		slog("g2dd: cl_program blob %u < header\n", req.blob.size);
		return -11;
	}

	if(g2d_attach(&req.blob, &blob) != 0) {
		slog("g2dd: cl_program attach shm %d size %u failed\n", req.blob.shm_id, req.blob.size);
		return -12;
	}
	if(blob.buffer == NULL) {
		g2d_detach(&blob);
		return -13;
	}

	pthread_mutex_lock(&_g2dd_cl_prog_lock);
	g2dd_cl_prog_sweep();
	h = bsp_cl_program(blob.buffer, req.blob.size);
	if(h >= 0)
		g2dd_cl_prog_record(h, from_pid);
	pthread_mutex_unlock(&_g2dd_cl_prog_lock);
	g2d_detach(&blob);

	if(h >= 0) {
		*handle_out = h;
		return G2D_OK;
	}
	return h; /* negative G2D_ERR_* passes through verbatim */
}

/* Resolve each __global buffer argument canvas to its physical base
   (zero copy, exactly like the pgl sampler-unit ctex canvases) and the packed
   uniform canvas to a CPU buffer, then hand the lot to bsp_cl_dispatch.  A
   unresolvable argument is a per-launch staging problem, not a
   platform capability gap, so it answers the transient G2D_ERR_FAILED (the
   client replays that launch on its CPU device) rather than the sticky
   G2D_ERR_NOT_SUPPORTED that would latch the whole GPU device off. */
#ifdef BSP_CL_DEFERRED
/* Buffers of the queued launches stay attached (pinned) until the back end
   has collected them: it has done so for every earlier batch once the last
   launch of a batch returns, and for all of them after bsp_cl_finish().
   [0, _g2dd_cl_defer_run) belong to earlier batches, the rest to this one. */
static pthread_mutex_t _g2dd_cl_defer_lock = PTHREAD_MUTEX_INITIALIZER;
static g2d_attached_t _g2dd_cl_defer_at[2 * G2D_CL_BATCH_MAX * G2D_CL_MAX_ARGS];
static uint32_t _g2dd_cl_defer_n = 0;
static uint32_t _g2dd_cl_defer_run = 0;

static void g2dd_cl_defer_release(void) {
	for(uint32_t i = 0; i < _g2dd_cl_defer_n; i++) {
		g2d_att_cache_sync(&_g2dd_cl_defer_at[i], SYS_CACHE_OP_INVAL);
		g2d_detach(&_g2dd_cl_defer_at[i]);
	}
	_g2dd_cl_defer_n = 0;
	_g2dd_cl_defer_run = 0;
}

static void g2dd_cl_defer_release_earlier(void) {
	uint32_t run = _g2dd_cl_defer_run;
	for(uint32_t i = 0; i < run; i++) {
		g2d_att_cache_sync(&_g2dd_cl_defer_at[i], SYS_CACHE_OP_INVAL);
		g2d_detach(&_g2dd_cl_defer_at[i]);
	}
	_g2dd_cl_defer_n -= run;
	memmove(_g2dd_cl_defer_at, _g2dd_cl_defer_at + run,
			_g2dd_cl_defer_n * sizeof(_g2dd_cl_defer_at[0]));
	_g2dd_cl_defer_run = _g2dd_cl_defer_n;
}

static int32_t g2dd_handle_cl_finish(void) {
	pthread_mutex_lock(&_g2dd_cl_defer_lock);
	int32_t ret = bsp_cl_finish();
	g2dd_cl_defer_release();
	pthread_mutex_unlock(&_g2dd_cl_defer_lock);
	return ret;
}
#else
/* No launch queue on this back end, but the drain is still owed: a client that
   is about to hand GPU-visible memory back to the allocator asks for it through
   CL_FINISH.  Machines whose back end has nothing to drain leave bsp_cl_finish
   undefined, so it is wired as a weak extern here (exactly like
   bsp_cl_dispatch_karg below) and CL_FINISH stays the historical no-op there. */
extern int32_t bsp_cl_finish(void) __attribute__((weak));

static int32_t g2dd_handle_cl_finish(void) {
	if(bsp_cl_finish != NULL)
		return bsp_cl_finish();
	return G2D_OK;
}
#endif

/* inline_unif: the launch's uniforms when they do not come in req.unif */
static int32_t g2dd_cl_dispatch_one(const g2d_cl_dispatch_req_t* rq,
		const uint32_t* inline_unif, int defer, int more, int from_pid);

static int32_t g2dd_handle_cl_dispatch(proto_t* in, int defer, int from_pid) {
	g2d_cl_dispatch_req_t req;

	if(in == NULL) {
		klog("cl_dispatch: null input\n");
		return G2D_ERR_FAILED;
	}
	if(proto_read_to(in, &req, sizeof(req)) != sizeof(req)) {
		klog("cl_dispatch: short request size=%u expected=%u\n", in->size, sizeof(req));
		return -10;
	}
	return g2dd_cl_dispatch_one(&req, NULL, defer, 0, from_pid);
}

/* KUDA raw-kernarg dispatch: an OPTIONAL back-end hook (only strix.halo's
   bsp_cl implements it), so it is wired as a weak extern rather than a
   universal contract symbol - machines without it resolve NULL and decline
   with the sticky G2D_ERR_NOT_SUPPORTED, keeping their libbsp untouched.
   The back end maps each named pointer slot's physical base into the GPU
   address space, patches the inline kernarg block, and launches with the
   per-dispatch work-group and local sizes (the CUDA block shape varies per
   launch, so it cannot live in the uploaded program). */
extern int32_t bsp_cl_dispatch_karg(int32_t handle, const uint8_t* karg,
		uint32_t karg_bytes, const uint32_t* ptr_offsets,
		const uint32_t* ptr_sizes, uint32_t num_ptrs,
		const uint32_t* wg_count, const uint32_t* local_size) __attribute__((weak));

static int32_t g2dd_handle_cl_dispatch_karg(proto_t* in) {
	g2d_cl_dispatch_karg_req_t req;
	uint32_t offs[G2D_CL_KARG_MAX_PTRS];
	uint32_t sizes[G2D_CL_KARG_MAX_PTRS];

	if(bsp_cl_dispatch_karg == NULL)
		return G2D_ERR_NOT_SUPPORTED;
	if(in == NULL) {
		klog("cl_dispatch_karg: null input\n");
		return G2D_ERR_FAILED;
	}
	if(proto_read_to(in, &req, sizeof(req)) != sizeof(req)) {
		klog("cl_dispatch_karg: short request size=%u expected=%u\n",
				in->size, sizeof(req));
		return -10;
	}
	if(req.num_ptrs > G2D_CL_KARG_MAX_PTRS)
		return G2D_ERR_FAILED;
	for(uint32_t i = 0; i < req.num_ptrs; i++) {
		offs[i] = req.ptrs[i].offset;
		sizes[i] = req.ptrs[i].size;
	}
	return bsp_cl_dispatch_karg(req.prog_handle, req.karg, G2D_CL_KARG_BYTES,
			offs, sizes, req.num_ptrs, req.wg_count, req.local_size);
}

#ifdef BSP_CL_DEFERRED
static int32_t g2dd_handle_cl_batch(proto_t* in, int from_pid) {
	uint32_t head[2];
	int32_t size = 0;
	const uint8_t* blob = NULL;

	if(in == NULL || proto_read_to(in, head, sizeof(head)) != sizeof(head) ||
	   head[0] > G2D_CL_BATCH_MAX)
		return G2D_ERR_FAILED;
	if(head[0] > 0) {
		blob = (const uint8_t*)proto_read(in, &size);
		if(blob == NULL ||
		   (uint32_t)size != head[0] * sizeof(g2d_cl_batch_entry_t))
			return G2D_ERR_FAILED;
	}
	for(uint32_t i = 0; i < head[0]; i++) {
		g2d_cl_batch_entry_t e;
		memcpy(&e, blob + i * sizeof(e), sizeof(e));
		if(e.req.num_uniforms > G2D_CL_BATCH_UNIFORMS)
			return G2D_ERR_FAILED;
		int32_t ret = g2dd_cl_dispatch_one(&e.req, e.unif, 1, i + 1 < head[0], from_pid);
		if(ret != G2D_OK) {
			g2dd_handle_cl_finish();
			return ret;
		}
	}
	return head[1] ? g2dd_handle_cl_finish() : G2D_OK;
}
#else
static int32_t g2dd_handle_cl_batch(proto_t* in, int from_pid) {
	(void)in;
	(void)from_pid;
	return G2D_ERR_NOT_SUPPORTED;
}
#endif

static int32_t g2dd_cl_dispatch_one(const g2d_cl_dispatch_req_t* rq,
		const uint32_t* inline_unif, int defer, int more, int from_pid) {
	g2d_cl_dispatch_req_t req = *rq;
	bsp_cl_dispatch_t d;
	g2d_attached_t at[G2D_CL_MAX_ARGS];
	uint8_t have[G2D_CL_MAX_ARGS];
	g2d_attached_t unif;
	int have_unif = 0;
	int32_t ret = G2D_ERR_FAILED;
	uint32_t i;

	if(req.num_args > G2D_CL_MAX_ARGS) {
		klog("cl_dispatch: invalid argument count\n");
		return G2D_ERR_FAILED;
	}
	/* the handle must name a live program owned by the requester; this
	   also bounds it to the owner table. Brief lock, released before any
	   attach (lock order: never hold two at once). */
	pthread_mutex_lock(&_g2dd_cl_prog_lock);
	int owned = g2dd_cl_prog_owned(req.prog_handle, from_pid);
	pthread_mutex_unlock(&_g2dd_cl_prog_lock);
	if(!owned) {
		slog("cl_dispatch: handle %d not owned by pid %d\n",
		     req.prog_handle, from_pid);
		return G2D_ERR_FAILED;
	}
	if(req.wg_size == 0 || req.wg_size > 256) {
		klog("cl_dispatch: invalid workgroup size\n");
		return G2D_ERR_FAILED;
	}

	memset(&d, 0, sizeof(d));
	memset(at, 0, sizeof(at));
	memset(have, 0, sizeof(have));
	d.wg_count[0] = req.wg_count[0];
	d.wg_count[1] = req.wg_count[1];
	d.wg_count[2] = req.wg_count[2];
	d.wg_size = req.wg_size;
	d.num_args = req.num_args;
	d.num_uniforms = req.num_uniforms;

	for(i = 0; i < req.num_args; i++) {
		if(req.args[i].size == 0) {
			d.arg_phy[i] = 0;
			d.arg_size[i] = 0;
			continue;
		}
		int arc = g2d_attach(&req.args[i], &at[i]);
		if(arc != 0) {
			klog("cl_dispatch: attach arg %u failed rc=%d shm=%d off=%llu size=%u\n",
			         i, arc, req.args[i].shm_id,
			         (unsigned long long)req.args[i].addr, req.args[i].size);
			ret = G2D_ERR_FAILED;
			goto done;
		}
		have[i] = 1;
		if(at[i].phy == 0) {
			klog("cl_dispatch: arg %u has no physical address\n", i);
			ret = G2D_ERR_FAILED;
			goto done;
		}
		d.arg_phy[i] = at[i].phy;
		/* the attach-validated exposed size, never the request's claim
		   (a dma==2 subrange exposes its span, not the whole segment) */
		d.arg_size[i] = at[i].size;
	}

	if(req.num_uniforms > 0 && inline_unif != NULL) {
		d.unif = inline_unif;
	} else if(req.num_uniforms > 0) {
		if(req.unif.size < req.num_uniforms * 4u ||
		   req.unif.w != req.num_uniforms) {
			klog("cl_dispatch: uniform geometry n=%u size=%u w=%u\n",
			         req.num_uniforms, req.unif.size, req.unif.w);
			ret = G2D_ERR_FAILED;
			goto done;
		}
		int urc = g2d_attach(&req.unif, &unif);
		if(urc != 0) {
			klog("cl_dispatch: attach uniform failed rc=%d shm=%d size=%u\n",
			         urc, req.unif.shm_id, req.unif.size);
			ret = G2D_ERR_FAILED;
			goto done;
		}
		have_unif = 1;
		if(unif.buffer == NULL) {
			klog("cl_dispatch: uniform has no CPU buffer\n");
			ret = G2D_ERR_FAILED;
			goto done;
		}
		d.unif = unif.buffer;
	}

#ifdef BSP_CL_DEFERRED
	pthread_mutex_lock(&_g2dd_cl_defer_lock);
	d.defer = defer ? 1 : 0;
	d.more = defer && more;
	for(i = 0; i < req.num_args; i++)
		if(have[i])
			g2d_att_cache_sync(&at[i], SYS_CACHE_OP_CLEAN);
	if(have_unif)
		g2d_att_cache_sync(&unif, SYS_CACHE_OP_CLEAN);
	ret = bsp_cl_dispatch(req.prog_handle, &d);
	if(ret != G2D_OK) {
		bsp_cl_finish();
		g2dd_cl_defer_release();
	}
	else if(!defer) {
		/* a synchronous launch runs behind everything queued */
		g2dd_cl_defer_release();
		for(i = 0; i < req.num_args; i++)
			if(have[i])
				g2d_att_cache_sync(&at[i], SYS_CACHE_OP_INVAL);
	}
	else {
		for(i = 0; i < req.num_args; i++) {
			if(!have[i])
				continue;
			_g2dd_cl_defer_at[_g2dd_cl_defer_n++] = at[i];
			have[i] = 0;
		}
		if(!more)
			g2dd_cl_defer_release_earlier();
	}
	pthread_mutex_unlock(&_g2dd_cl_defer_lock);
#else
	(void)defer; (void)more;
	for(i = 0; i < req.num_args; i++)
		if(have[i])
			g2d_att_cache_sync(&at[i], SYS_CACHE_OP_CLEAN);
	if(have_unif)
		g2d_att_cache_sync(&unif, SYS_CACHE_OP_CLEAN);
	ret = bsp_cl_dispatch(req.prog_handle, &d);
	if(ret == G2D_OK) {
		for(i = 0; i < req.num_args; i++)
			if(have[i])
				g2d_att_cache_sync(&at[i], SYS_CACHE_OP_INVAL);
	}
#endif
done:
	if(have_unif)
		g2d_detach(&unif);
	for(i = 0; i < req.num_args; i++)
		if(have[i])
			g2d_detach(&at[i]);
	if(ret != G2D_OK)
		klog("cl_dispatch: ret=%d handle=%d args=%u uniforms=%u wg=%u,%u,%u size=%u\n",
		     ret, req.prog_handle, req.num_args, req.num_uniforms,
		     req.wg_count[0], req.wg_count[1], req.wg_count[2], req.wg_size);
	return ret;
}

static int32_t g2dd_handle_cl_program_free(proto_t* in, int from_pid) {
	g2d_cl_program_free_req_t req;
	int32_t ret;

	if(in == NULL)
		return G2D_ERR_FAILED;
	if(proto_read_to(in, &req, sizeof(req)) != sizeof(req))
		return -10;
	if(req.prog_handle < 0 || req.prog_handle >= G2DD_PROG_OWNERS)
		return G2D_ERR_NOT_SUPPORTED;

	pthread_mutex_lock(&_g2dd_cl_prog_lock);
	/* only the owning process may free its program: a guessed handle
	   from another client must not tear down a live launch's kernel */
	if(!g2dd_cl_prog_owned(req.prog_handle, from_pid)) {
		pthread_mutex_unlock(&_g2dd_cl_prog_lock);
		slog("cl_program_free: handle %d not owned by pid %d\n",
		     req.prog_handle, from_pid);
		return G2D_ERR_FAILED;
	}
	ret = bsp_cl_program_free(req.prog_handle);
	memset(&_g2dd_cl_prog_owner[req.prog_handle], 0,
		sizeof(_g2dd_cl_prog_owner[0]));
	pthread_mutex_unlock(&_g2dd_cl_prog_lock);
	return ret;
}


__attribute__((weak)) int32_t bsp_g2d_kllm_map(uint64_t gpu_va, uint64_t phy, uint32_t bytes) {
	(void)gpu_va; (void)phy; (void)bytes;
	return G2D_ERR_NOT_SUPPORTED;
}
__attribute__((weak)) int32_t bsp_g2d_kllm_submit(const void* cmd, uint32_t bytes) {
	(void)cmd; (void)bytes;
	return G2D_ERR_NOT_SUPPORTED;
}
__attribute__((weak)) int32_t bsp_g2d_kllm_register(const void* cmd, uint32_t bytes,
		int32_t* shader_id) {
	(void)cmd; (void)bytes; (void)shader_id;
	return G2D_ERR_NOT_SUPPORTED;
}

static int32_t g2dd_handle_kllm_map(proto_t* in) {
	g2d_kllm_map_req_t req;
	sys_info_t si;
	if(in == NULL || proto_read_to(in, &req, sizeof(req)) != (int32_t)sizeof(req))
		return G2D_ERR_FAILED;
	if(req.magic != G2D_KLLM_MAP_REQ_MAGIC || req.bytes == 0 ||
			(req.gpu_va & 0x3fffu) != 0)
		return G2D_ERR_FAILED;
	sys_get_sys_info(&si);
	if(req.dma_va < si.sys_dma.v_base ||
			req.dma_va + req.bytes > si.sys_dma.v_base + si.sys_dma.size)
		return G2D_ERR_FAILED;
	uint64_t phy = req.dma_va - si.sys_dma.v_base + si.sys_dma.phy_base;
	uint32_t bytes = (req.bytes + 0x3fffu) & ~0x3fffu;
	return bsp_g2d_kllm_map(req.gpu_va, phy, bytes);
}

static int32_t g2dd_handle_kllm_submit(proto_t* in) {
	g2d_kllm_submit_req_t req;
	sys_info_t si;
	if(in == NULL || proto_read_to(in, &req, sizeof(req)) != (int32_t)sizeof(req))
		return G2D_ERR_FAILED;
	if(req.magic != G2D_KLLM_SUBMIT_REQ_MAGIC || req.cmd_bytes == 0 ||
			req.cmd_bytes > (1u << 20))
		return G2D_ERR_FAILED;
	sys_get_sys_info(&si);
	uint32_t map_bytes = (req.cmd_bytes + 0x3fffu) & ~0x3fffu;
	if(req.cmd_va < si.sys_dma.v_base ||
			req.cmd_va + map_bytes > si.sys_dma.v_base + si.sys_dma.size)
		return G2D_ERR_FAILED;
	ewokos_addr_t phy = 0;
	g2d_dma_lock();
	int32_t drc = g2d_dma_map((ewokos_addr_t)req.cmd_va, map_bytes, &phy);
	g2d_dma_unlock();
	if(drc != 0)
		return G2D_ERR_FAILED;
	return bsp_g2d_kllm_submit((const void*)(uintptr_t)req.cmd_va, req.cmd_bytes);
}

static int32_t g2dd_handle_kllm_register(proto_t* in, int32_t* shader_id) {
	g2d_kllm_register_req_t req;
	sys_info_t si;
	if(in == NULL || proto_read_to(in, &req, sizeof(req)) != (int32_t)sizeof(req))
		return G2D_ERR_FAILED;
	if(req.magic != G2D_KLLM_REG_REQ_MAGIC ||
			req.cmd_bytes < sizeof(g2d_kllm_reg_cmd_t) ||
			req.cmd_bytes > (1u << 20))
		return G2D_ERR_FAILED;
	sys_get_sys_info(&si);
	uint32_t map_bytes = (req.cmd_bytes + 0x3fffu) & ~0x3fffu;
	if(req.cmd_va < si.sys_dma.v_base ||
			req.cmd_va + map_bytes > si.sys_dma.v_base + si.sys_dma.size)
		return G2D_ERR_FAILED;
	ewokos_addr_t phy = 0;
	g2d_dma_lock();
	int32_t drc = g2d_dma_map((ewokos_addr_t)req.cmd_va, map_bytes, &phy);
	g2d_dma_unlock();
	if(drc != 0)
		return G2D_ERR_FAILED;
	return bsp_g2d_kllm_register((const void*)(uintptr_t)req.cmd_va,
			req.cmd_bytes, shader_id);
}

static int g2d_dev_cntl(vdevice_t* dev, int from_pid, int cmd, proto_t* in, proto_t* ret, void* p) {
	(void)dev;
	(void)ret;
	(void)p;

	int res = G2D_ERR_FAILED;
	uint32_t clock_hz = 0;
	uint32_t ver = 0;
	int is_clock = (cmd == G2D_DEV_CNTL_GET_CLOCK);
	int is_version = (cmd == G2D_DEV_CNTL_GET_VERSION);
	int is_cacheable = (cmd == G2D_DEV_CNTL_GET_CANVAS_CACHE);
	int cacheable = 0;
	int is_program = (cmd == G2D_DEV_CNTL_PGL_PROGRAM);
	int is_cl_program = (cmd == G2D_DEV_CNTL_CL_PROGRAM);
	int is_kllm_register = (cmd == G2D_DEV_CNTL_KLLM_REGISTER);
	int prog_handle = 0;
	int32_t kllm_shader_id = 0;
	uint64_t t0 = 0, t1 = 0;
	int slot = cmd;

	/* No outer lock: each handler takes _g2d_map_lock for its attach /
	   detach steps; GPU dispatch serialization lives inside v3d_g2d_run()
	   in libvideocore. Two workers from different requesters overlap the
	   phases that have nothing to do with each other (see the lock
	   comment at the top of this file). The request counter is a plain
	   stat - bump it atomically instead of dragging a lock in for one
	   increment. */
	__atomic_add_fetch(&_g2dd_req_cnt, 1, __ATOMIC_RELAXED);
	kernel_tic_nsec(&t0);

	switch (cmd) {
	case G2D_DEV_CNTL_FILL_RECT:
		res = g2dd_handle_fill_rect(in, &slot);
		break;
	case G2D_DEV_CNTL_CLEAN_RECT:
		res = g2dd_handle_clean_rect(in);
		break;
	case G2D_DEV_CNTL_BLIT:
		res = g2dd_handle_blit(in, 0);
		break;
	case G2D_DEV_CNTL_BLIT_ALPHA:
		res = g2dd_handle_blit(in, 1);
		break;
	case G2D_DEV_CNTL_ROTATE:
		res = g2dd_handle_rotate(in);
		break;
	case G2D_DEV_CNTL_SCALE_TO:
		res = g2dd_handle_scale_to(in);
		break;
	case G2D_DEV_CNTL_GET_CLOCK:
		/* report the engine clock pinned at startup; a backend
		   without one has no clock capability to report. The value is
		   set once by bsp_g2d_init and read-only thereafter, so no
		   lock is needed for the read. */
		clock_hz = bsp_g2d_clock_hz();
		res = (clock_hz > 0) ? G2D_OK : G2D_ERR_NOT_SUPPORTED;
		break;
	case G2D_DEV_CNTL_GET_VERSION:
		/* report the V3D architecture version x10 pinned at driver
		   init (21 = V3D 2.1 Pi3, 42 = V3D 4.2 Pi4, 71 = V3D 7.1 Pi5);
		   0 when the platform has no V3D engine.  Read-only after init,
		   so no lock is needed.  The opengl app-side compiler queries
		   this once to pick its codegen target on a machine shipping one
		   binary across chip generations (raspix). */
		ver = bsp_g2d_version();
		res = (ver > 0) ? G2D_OK : G2D_ERR_NOT_SUPPORTED;
		break;
	case G2D_DEV_CNTL_GET_CANVAS_CACHE:
		cacheable = bsp_g2d_canvas_cacheable() ? 1 : 0;
		res = G2D_OK;
		break;
	case G2D_DEV_CNTL_BLIT_TO_PHY:
		res = g2dd_handle_blit_to_phy(in);
		break;
	case G2D_DEV_CNTL_GAUSSIAN_BLUR:
		res = g2dd_handle_gaussian_blur(in);
		break;
	case G2D_DEV_CNTL_ROTATE_TO_PHY:
		res = g2dd_handle_rotate_to_phy(in);
		break;
	case G2D_DEV_CNTL_FILL_TRIANGLE:
		res = g2dd_handle_fill_triangle(in, &slot);
		break;
	case G2D_DEV_CNTL_PGL_CLEAR:
		res = g2dd_handle_pgl_clear(in);
		break;
	case G2D_DEV_CNTL_PGL_DRAW:
		res = g2dd_handle_pgl_draw(in, from_pid);
		break;
	case G2D_DEV_CNTL_PGL_PROGRAM:
		res = g2dd_handle_pgl_program(in, from_pid, &prog_handle);
		break;
	case G2D_DEV_CNTL_CL_PROGRAM:
		res = g2dd_handle_cl_program(in, from_pid, &prog_handle);
		break;
	case G2D_DEV_CNTL_CL_DISPATCH:
		res = g2dd_handle_cl_dispatch(in, 0, from_pid);
		break;
	case G2D_DEV_CNTL_CL_DISPATCH_DEFER:
		res = g2dd_handle_cl_dispatch(in, 1, from_pid);
		break;
	case G2D_DEV_CNTL_CL_DISPATCH_KARG:
		res = g2dd_handle_cl_dispatch_karg(in);
		break;
	case G2D_DEV_CNTL_KLLM_MAP:
		res = g2dd_handle_kllm_map(in);
		break;
	case G2D_DEV_CNTL_KLLM_SUBMIT:
		res = g2dd_handle_kllm_submit(in);
		break;
	case G2D_DEV_CNTL_KLLM_REGISTER:
		res = g2dd_handle_kllm_register(in, &kllm_shader_id);
		break;
	case G2D_DEV_CNTL_CL_FINISH:
		res = g2dd_handle_cl_finish();
		break;
	case G2D_DEV_CNTL_CL_BATCH:
		res = g2dd_handle_cl_batch(in, from_pid);
		break;
	case G2D_DEV_CNTL_CL_PROGRAM_FREE:
		res = g2dd_handle_cl_program_free(in, from_pid);
		break;
	default:
		/* an unknown command is a capability this driver does not
		   have at all, not an operation that failed */
		res = G2D_ERR_NOT_SUPPORTED;
	}

	if(slot >= 0 && slot < G2DD_STAT_CMDS) {
		kernel_tic_nsec(&t1);
		__atomic_add_fetch(&_g2dd_stat_cnt[slot], 1, __ATOMIC_RELAXED);
		__atomic_add_fetch(&_g2dd_stat_ns[slot], t1 - t0, __ATOMIC_RELAXED);
	}

	if(res != 0 && !is_clock && !is_version && !is_cacheable && !is_program && !is_cl_program) {
		G2DD_LOG("g2d_dev_cntl: cmd %d res %d\n", cmd, res);
	}
	PF->clear(ret)->addi(ret, res);
	if(is_clock && res == 0)
		PF->addi(ret, clock_hz);
	if(is_version && res == 0)
		PF->addi(ret, ver);
	if(is_cacheable && res == 0)
		PF->addi(ret, cacheable);
	/* a successful program upload (pgl or cl) appends the non-negative handle
	   as the reply's second int (the client's g2d_pgl_program / g2d_cl_program
	   reads it there); the status int stays 0 so dev_cntl_by_pid does not
	   normalise it. */
	if((is_program || is_cl_program) && res == 0)
		PF->addi(ret, prog_handle);
	/* a successful kllm shader registration appends the non-negative shader
	   id the same way (the client's g2d_kllm_register reads it there) */
	if(is_kllm_register && res == 0)
		PF->addi(ret, kllm_shader_id);
	return res;
}

int main(int argc, char** argv) {
	const char* mnt_point;
	vdevice_t dev;

	mnt_point = (argc > 1) ? argv[1] : "/dev/g2d";

	if(bsp_g2d_init() != 0)
		return -1;

	/* 3D (portablegl V3D) offload is optional: only raspi5 provides a real
	   back end, every other machine declines with G2D_ERR_NOT_SUPPORTED so
	   portablegl keeps its own CPU/NEON rasterizer.  Ignore the result. */
	bsp_g3d_init();

	/* OpenCL compute (V3D CSD) offload is optional on the same terms: only
	   raspi5 provides a real back end, every other machine declines with
	   G2D_ERR_NOT_SUPPORTED so libOpenCL keeps its always-present CPU device.
	   Ignore the result. */
	bsp_cl_init();

	memset(&dev, 0, sizeof(dev));
	strcpy(dev.desc, "g2d");
	dev.dev_cntl = g2d_dev_cntl;
	dev.cmd = g2d_cmd;
	dev.extra_data = NULL;

	if(device_run(&dev, mnt_point, FS_TYPE_CHAR, 0666, true) != 0)
		return -1;
	return 0;
}
