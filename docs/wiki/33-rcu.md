# 33. RCU-lite and the Big Kernel Lock

> Language: **English** | [中文](33-rcu.zh.md)

This chapter explains two related design decisions in the EwokOS kernel:

1. **Why a microkernel can keep one Big Kernel Lock (BKL)** long after Linux
   spent 15 years dismantling its own — and where that choice still bites.
2. **What EwokOS borrows from Linux RCU** (Read-Copy-Update): a small
   "RCU-lite" that defers freeing process structures until every core has
   passed a quiescent state, and an *expedited rendezvous* that finally
   unlocks physical-page compaction on SMP.

Everything here maps to real source:
[`kernel/kernel/src/rcu.c`](../../kernel/kernel/src/rcu.c),
[`kernel/kernel/include/kernel/rcu.h`](../../kernel/kernel/include/kernel/rcu.h),
and the integration points listed at the end.

## 33.1 Why EwokOS keeps the BKL

The kernel lock (`kernel_lock()` in
[`system.c`](../../kernel/kernel/src/system.c)) is a single global
test-and-test-and-set spinlock (`mcore_lock`, with owner tracking for
diagnostics). Every syscall slow path and every interrupt handler takes it.
Linux removed its BKL in 2011; why does EwokOS keep one?

**1. Critical sections are naturally short.**
Linux's BKL pain came from what it covered: VFS, inodes, the page cache, the
block layer — one hold could be hundreds of microseconds to milliseconds.
EwokOS moves filesystems, networking and drivers to user-space services.
What remains inside the kernel is scheduling, IPC forwarding, page-table and
shm operations — **microsecond-scale** actions. The same lock covering 5 µs
and 5 ms is a completely different thing.

**2. The historically contended structures simply do not exist.**
There is no kernel page cache, no inode hash table, no dentry cache lock
chain. The reason Linux's BKL was so hard to remove was its entanglement
with those subsystems; a microkernel structurally has none of those objects.

**3. The kernel-time fraction `f` is low.**
CPUs spend most of their time in user code — applications *and* services.
The BKL is only contended on kernel entry, and IPC frequency is far below
the syscall frequency of a general-purpose Linux workload.

**4. The target loads are not multi-core CPU-bound.**
Edge inference, single-channel video, audio, GUI: the GPU does the heavy
lifting, CPUs orchestrate and synchronize. LLM decode is
**bandwidth-bound**, not CPU-bound — the BKL is not on the critical path.

**5. An uncontended lock is almost free.**
One uncontended spinlock acquire/release is tens of nanoseconds, cheaper
than the syscall itself. At low contention, "one lock" versus "ten locks"
is not measurable.

### Quantifying it: Amdahl's view

Let `f` be the fraction of time serialized by the BKL. The speedup ceiling
on `n` cores is:

\[S(n) = \frac{1}{f + \frac{1-f}{n}}\]

| kernel fraction `f` | 4 cores | 8 cores | 16 cores | ceiling `1/f` |
| --- | --- | --- | --- | --- |
| 5% | 3.48× | 5.93× | 9.15× | 20× |
| 10% | 3.08× | 4.71× | 6.40× | 10× |
| 20% | 2.50× | 3.33× | 4.00× | 5× |

A microkernel pushes `f` toward 5%, so on 8 cores the BKL costs roughly 25%
of scalability; Linux at `f` = 20–40% lost half its scaling at 8 cores.
**That is the whole reason "the same lock" is usable here and took 15 years
to remove there.**

### Where it will still bite (measure, don't guess)

1. **More cores, no more throughput**: fix the load, scale 4→8 cores; a
   saturating curve is the BKL signature.
2. **p99 latency spikes**: averages look fine while p999 shows tens of
   milliseconds of lock wait — the classic BKL symptom.
3. **Syscall/IPC-heavy CPU-bound loads**: GUI composition, packet
   processing, fork/exit storms, page-fault storms.
4. **GPU submit paths**: if a kernel-launch/ioctl-style operation sits
   under the BKL, high-frequency small submissions serialize — the first
   place worth splitting out.

### The decomposition order (only split what is hot)

Do not go fine-grained everywhere; follow the ROI:

1. **Measure first**: histogram lock-hold times, find the top-3 long paths.
2. **Move long paths out**: anything that can block (GPU wait, DMA wait,
   disk wait) must never run inside the lock.
3. **Split per object**: GPU submit queue, shm map table, process table —
   one lock each; keep the BKL for the rest.
4. **Per-CPU first**: scheduler state and statistics partition naturally.

The performance problem is never "locks not fine-grained enough" — it is
"the shared surface not small enough". EwokOS is fine today precisely
because its shared surface is structurally small. Guard the one invariant
— **no blocking operation inside the lock** — and the BKL can stay for a
long time. The RCU-lite below is the first step of that program: it shrinks
what the lock must protect *without* adding new lock ordering rules.
33.6/33.7 are the worked example of step 1: the built-in hold histogram
found the real long path (compaction, not the scheduler) and bounded it.

## 33.2 RCU in one paragraph

Linux RCU lets readers dereference shared pointers **without any lock**,
while writers publish a new version and defer freeing the old one until
every CPU has passed a *quiescent state* (QS) — a point where it provably
holds no reference to the old version (context switch, return to user,
idle). That waiting window is the *grace period*. EwokOS borrows exactly
this contract, in a deliberately small implementation.

## 33.3 The RCU-lite core

### Read-side discipline

An RCU read section in EwokOS is any kernel path that dereferences a
published pointer. The discipline is the same as the svc query fastpath:

- interrupts are disabled (every syscall/IRQ entry does this),
- the path never parks (no blocking wait inside),
- it never writes user memory (a demand fault would leave the section).

No read-side lock exists. A core executing user code, or spinning on the
kernel lock, holds no kernel reference — its next QS closes any grace
period opened before.

### Quiescent-state report points

| point | where |
| --- | --- |
| context switch | `proc_switch_done:` in [`proc.c`](../../kernel/kernel/src/proc.c) |
| kernel → user return | `svc_return_to_user()` — all four exits of `svc_handler` |
| IRQ exit (non-idle task) | end of `irq_handler` in [`irq.c`](../../kernel/kernel/src/irq.c) |
| before idle (`wfi`) | idle branch of `irq_handler` |
| expedited park gate | `rcu_expedite_gate()` (see 33.5) |

### Generation-based grace period

`call_rcu(head, func)` stamps the callback with a fresh global generation
(`_rcu_gp`, bumped under the RCU list lock) and queues it. Each core stamps
`_cpu_cores[cid].rcu_gp_seen` with the current generation at every QS.
`rcu_advance()` — driven by the 1 Hz zombie sweep
(`proc_zombie_funeral`) — frees a queued head once **every active core**
has reported a QS at its generation or later (wrap-safe signed compare).
Cores that lag (a tickless secondary running a user task) are kicked with
an IPI so their next kernel entry reports.

Two implementation choices worth knowing:

- **Generation counter, not per-core snapshot arrays.** `MAX_CORE_NUM` is
  64; a snapshot array inside every `rcu_head_t` would bloat each deferred
  object. One global counter plus one `uint32_t` per core keeps
  `rcu_head_t` at 16 bytes on 32-bit.
- **No atomic read-modify-write builtins.** The kernel is freestanding and
  links no libgcc/libatomic helpers. On aarch64 without LSE,
  `__atomic_add_fetch` lowers to an out-of-line `__aarch64_ldadd4_acq_rel`
  call that does not exist at link time; the generation bump therefore
  rides the existing RCU spinlock, and only plain atomic loads/stores
  (`ldar`/`stlr`-class) are used. On the ARMv5 board (lego.ev3) the arch
  backend supplies `__atomic_load_4`/`__atomic_store_4` next to the
  existing `__sync_synchronize` fallback.

**UP builds**: no other core can hold a reference, so `call_rcu()` invokes
the callback immediately and the rendezvous is a no-op.

## 33.4 Process reclamation under the grace period

Before RCU-lite, the kernel already had hand-crafted deferred reclamation:
zombies waited for the 1 Hz funeral, kev-orphan `proc_t` blocks waited for
`kev_pop`, and pid reservation prevented pid reuse while a buried block
lived. RCU-lite unifies all of it under one contract:

- **Publication**: `proc_create()` builds the whole `proc_t` *off-table*
  and publishes it with a release store
  (`rcu_assign_pointer(_task_table[index], proc)`) only when fully
  initialized. Failure paths never touch the slot.
- **Lookup**: `proc_get()` / `proc_get_by_uuid()` read the slot with an
  acquire load (`rcu_dereference`). A reader that sees a live pointer also
  sees everything initialized before publication.
- **Un publication + deferred free**: the funeral and both reapers NULL the
  slot with a release store, then `proc_free_struct()` queues the `proc_t`
  via `call_rcu()`; the `proc_space_t` rides the same grace period. The
  pointed-to memory survives at least one full grace period after the slot
  goes NULL, so a lockless reader holding an old pointer never dereferences
  freed memory.
- **kev orphans**: a buried orphan is freed by `kev_pop()` through
  `call_rcu()`; the callback also clears `_kev_pid_reserved[pid]` — a pid
  can never name a new task while an old reader may still hold the buried
  `proc_t`.

**Honest caveat**: the *deep* resources (page tables, vm runs, IPC
payloads) are still freed inside the funeral, before the grace period.
Walking them remains legal only under the kernel lock / `proc_lock`, which
every current walker holds. The grace period protects the shallow
`proc_t`/`proc_space_t` shells that lockless readers touch.

## 33.5 The expedited rendezvous: SMP compaction unlocked

Physical-page compaction (`kalloc_contig_compact` →
[`page_move`](../../kernel/kernel/src/mm/mmu.c)) retargets PTEs from one
physical page to another so a contiguous run can be claimed. It needs the
whole system quiescent: no concurrent alloc/free, and no stale TLB walk of
a retargeted page. The old code simply refused on SMP
(`if(get_cpu_cores() > 1) return NULL;`).

RCU-lite adds a **stop-machine-lite** rendezvous
(`rcu_expedite_begin()/end()`):

1. The initiator (holding the BKL) bumps the rendezvous **generation**,
   flags it active, and IPIs every other active core.
2. Each participant reaches a safe park point — IRQ entry *before* the
   kernel lock, kernel→user return *after* it, or idle entry — reports a
   QS, flushes its **local** TLB, acks with the generation it observed,
   and spins until the rendezvous closes *or a new generation opens*.
3. The initiator **drops the BKL while waiting for acks**. This is the
   key trick: a core spinning on the BKL entered its trap with interrupts
   disabled and cannot take the IPI until it acquires the lock. Letting it
   in, finish, and reach its return-point park is the only way to collect
   its ack. Nothing touches pages until every core acked and the lock is
   retaken.
4. The initiator compacts (each `page_move` ends with a local TLB flush),
   then closes the rendezvous; participants flush their TLBs once more
   before resuming, dropping anything a speculative walk cached.

Safety valves:

- **Bounded wait**: 100 ms timeout; on failure the rendezvous closes and
  compaction degrades to the old "no free run" answer — never corruption.
- **Nested attempts refused**: a second `rcu_expedite_begin()` while one
  is in flight returns false immediately.
- **Generation-stamped acks**: `ack[cid]` carries the generation a core
  acked, not a bare 0/1 flag. Between two back-to-back compaction quanta
  a core can still be inside the previous park loop when the next
  rendezvous opens: a stale ack must not be mistaken for an ack of the
  new one, and the new rendezvous must not strand the core in the old
  park loop. Bumping the generation invalidates every stale ack (`begin`
  waits for `ack[c] == gen`) and releases every old parker — no ack
  zeroing, no cross-quantum ABA race. Before this fix the race showed up
  as spurious rendezvous timeouts under chunked compaction.
- **`flush_tlb_local()` is a new per-arch primitive** with a strict
  contract: local-core invalidate only, safe while other cores are parked.
  - aarch64: the usual `tlbi` (hardware-broadcast completion is fine —
    parked cores need not answer software).
  - ARM v5/v6/v7: D-cache sweep + local TLB invalidate (page-table
    publication on these cores needs the sweep; no icache maintenance).
  - riscv: local `sfence.vma` only — the full `flush_tlb()` issues a
    *synchronous SBI remote fence* that parked harts could never answer:
    instant deadlock.
  - x86: local invalidate only — the full `flush_tlb()` does an IPI
    shootdown, same deadlock.

## 33.6 BKL observability: `SYS_KLOCK_STATS` and `klockstat`

Step 1 of the decomposition order above ("measure first") is now built in.
`kernel_lock()`/`kernel_unlock()` in
[`system.c`](../../kernel/kernel/src/system.c) account every acquisition:

- **acquires / contended**: total takes, and takes whose measured wait was
  ≥1 µs (timer-granularity approximation, diagnostic only).
- **wait / hold totals**: cumulative spin-wait and hold time in µs.
- **max hold + site**: the longest single hold and *who* took it — the
  syscall number tagged by the svc slow path, or `SYS_CALL_NUM` as the
  "IRQ/other" sentinel for interrupt and abort entries. The tag rides
  along across deliberate unlock/lock pairs (rendezvous wait, compaction
  quantum yield) so attribution survives them.
- **histogram**: 16 log2-µs buckets — bucket 0 is <1 µs, bucket *b*
  (1..14) covers [2^(b-1), 2^b) µs, bucket 15 is ≥16384 µs.

Every counter is updated while the lock is held, so a snapshot taken under
the lock is consistent without atomics. `SYS_KLOCK_STATS` copies the whole
`klock_stats_t` ([`sysinfo.h`](../../kernel/kernel/include/sysinfo.h)) to
user space, optionally resetting; the libewoksys wrapper is
`sys_klock_stats()`. The guest tool
[`klockstat`](../../system/basic/bin/test/klockstat.c) prints the report:

```
klockstat          # snapshot since boot (or last -r)
klockstat -r       # snapshot and reset
klockstat -w 10    # reset, wait 10 s, snapshot the window
```

What the first measurements said (QEMU virt SMP 4, 16K pages): idle and
fork/exit churn hold the BKL for **~2 µs on average** — the scheduler path
is not the bottleneck. But a `dmafrag` + churn window exposed a **255 ms**
max hold, and the site tag named it: `SYS_DMA_ALLOC` — the compaction
scan, not the scheduler. That single number redirected the whole step 2.

## 33.7 Chunked compaction: bounding the BKL hold

The rendezvous of 33.5 made SMP compaction *possible*; it still ran the
whole scan under one hold. Sliding a npages-wide window over a nearly-full
arena is O(range × npages) page checks plus `page_move` copies — measured
as a 251 ms BKL hold with every other core spinning.

The scan is now **restartable and work-budgeted**
([`kalloc.c`](../../kernel/kernel/src/mm/kalloc.c)):

- A cursor remembers the current window; a per-quantum budget counts
  abstract work units: **1 unit per page actually examined** by window
  validation (most windows fail on their first unmovable page — charging
  a flat npages per window would starve the scan), and
  **`COMPACT_MOVE_WORK` (512) units per `page_move` attempt**, failed
  destination draws included (they walk the free list). A moves-only
  budget is not enough: under a nearly-full arena the unbounded
  validation and failed draws alone ran 251 ms.
- Per-quantum budget `COMPACT_SCAN_WORK` (32768) + npages guarantees a
  fresh quantum always validates at least one whole window, so the cursor
  advances; ≈3–8 ms of hold per quantum in practice.
- Between quanta the initiator closes the rendezvous
  (`rcu_expedite_end()`), **drops and retakes the BKL**, then opens the
  next quantum. The page free list has its own IRQ-save lock, and every
  window is revalidated under a fresh rendezvous, so nothing is assumed
  stable across the gap. `COMPACT_MAX_QUANTA` (512) caps retries against
  cores refilling evacuated holes; exhaustion degrades to "no run".
- **`may_yield` contract**: dropping the BKL mid-call is only legal when
  the caller holds *no secondary spinlock* across it. `shm_phys_alloc()`
  calls `mm_alloc_contig()` under `_shm_spin`; a quantum yield there
  inverts the lock order — another core takes the BKL and spins on
  `_shm_spin` while its owner needs the BKL to finish and release it.
  This was observed as a live deadlock (three cores in BKL wait, one
  holding the BKL spinning on `_shm_spin`). Such callers pass
  `may_yield == 0` and get a **single bounded pass**: the rendezvous
  still parks the other cores (`page_move` only flushes the local TLB),
  but the work budget is capped at `COMPACT_SINGLE_SCAN_WORK`
  (16 × `COMPACT_SCAN_WORK`) plus room for npages moves. Since the BKL
  cannot be dropped, that budget *is* the hold-time bound: a hopeless
  scan of a range littered with unmovable kernel pages once walked
  ~61K windows under one 1.1 s hold; the cap ends such walks at a few
  quanta's worth while still letting one full-window evacuation complete.
  `dma_alloc()` and `sys_alloc_phy_contig()` hold only the BKL
  and pass 1. UP builds always run the single pass.

Measured effect (same rig, dmafrag + 300 churn rounds): the compaction
hold disappears from the long-tail — quanta land in the 4–8 ms buckets,
full-session avg wait drops 55→44 µs, churn finishes 300/300 in 153.9 s
(baseline 154.0 s), dmafrag still **PASS** with all 1920 kept chunks
intact. The remaining 93 ms max hold is tagged IRQ/other (batched
reclamation on the interrupt path, present before this change); a
churn-only window maxes at 2.7 ms.

## 33.8 Keeping the reserve ranges compactable

Chunking bounded the *cost* of a compaction attempt; it did not make
attempts *winnable* in the ranges that matter. Two contiguous-run
claimers exist: every shm segment is a contiguous run from the shm range
(placed at the top of RAM by `arch_relocate_dma_high()`), and `dma_alloc`
claims from the low `sys_dma` window. A fragmentation probe (`shmfrag`)
showed shm compaction always failing there, and the reason is structural:

- The page free list is LIFO and boot appends pages ascending, so the
  allocation head is the **top of RAM — exactly the shm range**. Every
  general allocation lands there first.
- Page-table pages are **unmovable**: they are referenced through parent
  TABLE descriptors, not leaf PTEs, so `page_move` cannot evacuate them
  (`refs == 0`). One table page poisons every compaction window covering
  it. Under a near-full-RAM load the head descends through the shm range
  and interleaves tables into every window — compaction can never win.

Two fixes, layered:

1. **Reserve partition** (`kalloc_reserve_range()`): `dma_init()` and
   `shm_init()` register their ranges *before* the boot populate, so the
   free list is built directly as **[general | shm-reserve | dma-reserve]**
   (boot appends route each page in place; a post-hoc full-list walk per
   registration cost seconds of boot delay on large-RAM machines).
   General allocation
   consumes the general segment first, shm-reserve next, dma-reserve
   last, so unmovable general pages stay out of both ranges while any
   general RAM remains. The order matters: removing only shm from
   general would push the head down through the DMA range and litter
   *it* instead (observed as a dmafrag regression). Free paths route
   pages back to their own segment; `_dma_res_head` marks the dma suffix.
2. **Dedicated page-table pool** (`kalloc_pt_pool_init()`): the partition
   alone cannot win — once general RAM runs low, whichever reserve the
   head reaches first gets littered with tables. The pool carves
   `max(128, pages/128)` pages out of the general free-list head at boot
   (≈64 MB on the 8 GB virt rig) and serves page-table allocations via
   `kalloc_page_table()` / `kfree_page_table()`: `map_page`'s table
   levels on aarch64/riscv/x86, x86 `proc_pdpt`, and single-page root
   tables (`vm_root_alloc`, Ch. 05 §5.8). Pool pages stay permanently
   busy in the occupancy bitmap, so contiguous scans and compaction
   destinations never see them; a per-page ownership bitmap routes
   frees back to the pool. Exhaustion falls back to `kalloc_page()` —
   essential on riscv, whose weak `arch_set_proc_vm` rebuilds the kernel
   half per process and can drain any fixed pool. ARM32 keeps its 1 KB
   `kalloc1k` tables and skips the pool.

With both in place, table pages never enter the shm/dma ranges: windows
there are no longer poisoned by scattered unmovable tables, so free
pages and movable user leaves can be evacuated and the ranges are
compactable again (live shm/DMA runs themselves stay unmovable by
design — a window covering one is still skipped).

## 33.9 What was deliberately NOT done

The original survey also considered publish-subscribe + deferred free for
read-mostly kernel tables (IRQ handler table, capability policy). Inspection
showed both are **static arrays** (`_interrupts[SYS_INT_MAX]`,
`_cap_policy[32]`) with no dynamic allocation — there is nothing to defer
freeing, and RCU would add cost without benefit. The task-table publication
in 33.4 is the real publish-subscribe application. While the BKL serializes
all writers, converting more tables buys nothing; revisit only when a
measured hot path leaves the BKL.

## 33.10 Verification (QEMU virt, SMP 4)

On `porting.qemu` (aarch64, 16K pages, `-smp 4`, hvf):

- Boot clean on all 4 cores; login, daemons, GUI session normal.
- `dmatest 64` / `dmatest 128`: contiguous DMA runs allocated inside the
  sys_dma range, pattern-written and verified word-for-word, freed and
  re-allocated — **PASS**.
- A fragmentation probe (`dmafrag`) filled nearly all RAM with a patterned
  2 MB-chunk arena (7.5 GB), freed every other chunk (2 MB holes only), then
  requested 64 MB contiguous runs: the kernel log shows
  `kalloc: contig run won by compaction (RCU rendezvous)` firing 13 times
  across the runs — the expedited path really ran — while fork/exec/exit
  churn hammered the other cores (80- and 120-round sessions, zero
  failures). In the fully captured run, 3 runs of 64 MB were won by
  compaction and all 1920 kept arena chunks (3.8 GB) verified intact
  word-for-word after the moves: **no lost stores, no wrong PTE retarget**.
- 300 fork/exit rounds across the session; task count returned to
  baseline (no zombie/orphan leak); zero rendezvous timeouts; no panic,
  fault or hang.
- Chunked-compaction rerun (33.7), dmafrag + 300 churn rounds on the same
  rig: dmafrag **PASS** (4 runs of 64 MB won by compaction, 1920 kept
  chunks verified intact), churn 300/300 in 153.9 s. `klockstat`
  before/after over the full session:

  | metric | before chunking | after |
  | --- | --- | --- |
  | max hold | 255508 µs (`SYS_DMA_ALLOC`) | 93488 µs (IRQ/other, pre-existing tail) |
  | avg wait | 55 µs | 44 µs |
  | avg hold | 7 µs | 5 µs |
  | holds ≥16 ms | compaction-dominated | 14 (max tagged IRQ/other) |

  A churn-only control window (no dmafrag) maxes at 2763 µs, confirming
  the remaining tail is unrelated to the compaction path.
- Reserve-partition + page-table-pool rerun (33.8), with the probes
  corrected to free **3 of 4** arena chunks: libc's trunk allocator only
  releases interior pages to the kernel when the heap is predominantly
  free (`free_bytes > used_bytes`), so the old every-other-chunk pattern
  (exactly 50%) never reached physical RAM — those earlier passes had
  been direct free-run claims, not compaction. With real 6 MB holes:
  `shmfrag` **PASS** (4 × 64 MB shm segments won by compaction under
  `_shm_spin` — the `may_yield == 0` bounded pass), `dmafrag` **PASS**
  (14–15 × 64 MB runs), and the 960 kept chunks (1920 MB) verified
  intact in both. Three back-to-back rounds of dmafrag + 300 churn
  rounds: fails=0 every round (~164 s), 17 `won by compaction` kernel
  log lines, zero rendezvous timeouts, no panic/fault. Per-round
  `klockstat` longest holds of 185–384 ms are tagged `SYS_PROC_SHM_GET`
  / `SYS_DMA_ALLOC` — the contiguous-allocation syscalls themselves
  (the shm single pass is one bounded hold by design, and the probe
  tears down a multi-GB arena); average wait stayed at 92–468 µs.

## 33.11 Source map

| file | role |
| --- | --- |
| [`kernel/kernel/include/kernel/rcu.h`](../../kernel/kernel/include/kernel/rcu.h) | contract, `rcu_head_t`, acquire/release helpers, UP no-ops |
| [`kernel/kernel/src/rcu.c`](../../kernel/kernel/src/rcu.c) | generation GP, callback queue, QS report, generation-stamped expedited rendezvous |
| [`kernel/kernel/src/proc.c`](../../kernel/kernel/src/proc.c) | publication/lookup, funeral + reaper deferred frees, QS at switch, 1 Hz `rcu_advance` |
| [`kernel/kernel/src/kevqueue.c`](../../kernel/kernel/src/kevqueue.c) | orphan free + pid reservation release via callback |
| [`kernel/kernel/src/svc.c`](../../kernel/kernel/src/svc.c) | `svc_return_to_user()` gate + QS at every exit |
| [`kernel/kernel/src/irq.c`](../../kernel/kernel/src/irq.c) | IRQ-entry/exit gates, idle QS |
| [`kernel/kernel/src/mm/kalloc.c`](../../kernel/kernel/src/mm/kalloc.c) | compaction in rendezvous quanta: restartable work-budgeted scan, BKL yield, `may_yield`; reserve partition + dedicated page-table pool |
| [`kernel/kernel/src/mm/mmu.c`](../../kernel/kernel/src/mm/mmu.c) | `page_move` under the rendezvous, `flush_tlb_local`, `mm_alloc_contig` |
| [`kernel/kernel/src/mm/shm.c`](../../kernel/kernel/src/mm/shm.c) / [`dma.c`](../../kernel/kernel/src/mm/dma.c) | `may_yield` callers: shm under `_shm_spin` (0), DMA BKL-only (1); reserve-range registration |
| `kernel/platform/{aarch64,riscv,x86}/arch/common/src/mmu_arch.c` | table alloc/free routed through `kalloc_page_table()` / `kfree_page_table()` |
| [`kernel/kernel/src/system.c`](../../kernel/kernel/src/system.c) | instrumented BKL: counters, log2 histogram, hold-site tags |
| [`kernel/kernel/include/sysinfo.h`](../../kernel/kernel/include/sysinfo.h) | `klock_stats_t` snapshot layout |
| [`system/basic/bin/test/klockstat.c`](../../system/basic/bin/test/klockstat.c) | guest report tool (`-r` reset, `-w` window) |
| `kernel/platform/*/arch/*/system_arch.c` | per-arch `flush_tlb_local()` |

---

Next: the [glossary](99-glossary.md) collects the terms used here
(QS, grace period, BKL, TLB shootdown).