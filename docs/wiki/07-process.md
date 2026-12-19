# 07 Processes and the Scheduler

> Language: **English** | [中文](07-process.zh.md)
>
> Goal: understand that a "process" inside the kernel is just a struct; read
> the complete implementation of context switching and the scheduling
> algorithm; understand the fork / exec / exit lifecycle.
> This chapter carries three milestones of the hands-on main line: "code set
> #4" (the first user-mode process), "code set #6" (process scheduling), and
> "code set #8" (fork).
> Terminology (pid/ELF/fork/exec/ZOMBIE/SMP/context…) is in the
> [glossary](99-glossary.md).

## 7.1 What Is a Process

A program is dead code lying on a disk; a **process** is code in motion: it
has a current execution position (the program counter), data (registers,
stack, heap), and its own memory space.

An analogy: a program is a recipe; a process is one act of cooking with that
recipe — the same recipe can be cooked several times simultaneously (the same
program running as multiple processes), and each act has its own progress,
ingredients, and stove.

So to describe a process, the kernel only needs three things:

```c
// kernel/kernel/include/kernel/proc.h (simplified)
typedef struct st_proc {
    proc_info_t   info;      // identity & state: pid, parent, uid, state, core...
    proc_space_t* space;     // memory space: page tables, heap, shm table, IPC server...
    context_t     ctx;       // context: a snapshot of all registers (the CPU scene)
    ...
} proc_t;
```

Here `context_t` is exactly the register snapshot that was pushed onto the
stack during exception handling in Ch. 04 — **pausing a process = storing the
registers into `ctx`; resuming a process = loading `ctx` back into the
registers**. That is the entire magic of context switching.

These are the **three essentials of a process**, and none can be missing:

| Essential | Question it answers | Without it |
|---|---|---|
| `info` (identity & state) | Who is it? What state is it in? | The kernel can't manage it |
| `space` (memory space) | Where does it live? | No isolation; processes stomp on each other |
| `ctx` (register scene) | How far did it get? | Can't pause or resume |

Processes (and threads — they are tasks too) live in the kernel in a
**task table** `_task_table`: a `kmalloc`'d array of `proc_t*` pointers,
one slot per pid, sized at boot by `procs_init()` from the single
`max_task_num` config knob (clamped to `[MIN_TASK_NUM=256,
MAX_TASK_NUM=4096]`, both defined in
[kernel/kernel.h](../../kernel/kernel/include/kernel/kernel.h)). Only the
pointer array is reserved up front; each `proc_t` itself is allocated on
demand when a task is born and freed when it is reaped, so an idle system
with a large ceiling pays only for the slots it actually uses.

## 7.2 The OS's First Child: How a Process Is Created

Enough theory — let's watch a real "birth". The last step of kernel startup
([kernel.c](../../kernel/kernel/src/kernel.c)):

```c
load_init_proc();   // create the first user process /sbin/init
```

This single step condenses the **entire procedure** of creating a process —
six steps in total:

```
① Find a free slot in the process table, allocate a pid, set state to READY
② Build the memory space: clone a page table (Ch. 05 §5.8) — the high half
  shares the kernel, the low half stays empty
③ Load the content: read /sbin/init's program image (during boot the
  kernel's built-in mini ext2 driver reads the SD card directly — details
  in Ch. 10) and map it into the low half
④ Set up the context: ctx.pc ← the program entry, ctx.sp ← the stack top,
  spsr ← EL0 (the "five-piece crossing set" from Ch. 04 §4.6)
⑤ Put it into the ready queue
⑥ Wait for the scheduler to pick it; proc_switch restores ctx + eret —
  the child is born, living in user mode
```

Note the chicken-and-egg in step ③: the filesystem hasn't started yet, so
`/sbin/init` is **read off the SD card by the kernel itself**. That is why
the kernel keeps a small, trimmed ext2 reader
([kernel/lib/ext2](../../kernel/lib/ext2)) — solely to give birth to the
first child. Once the child is born (init starts `vfsd`/`sdfsd`), this code
retires with honor; nobody ever uses it to load programs again.

From here on, every new process in the system is born from an **existing
process** via `fork`/`exec`, tracing back up the parent chain all the way to
init — the world of processes, like the world of life, has its own genealogy.

## 7.3 The Process State Machine

Every process has a state
([procinfo.h](../../kernel/kernel/include/procinfo.h)):

```
              fork / wakeup
                 │
                 ▼
   ┌──────► READY (queued, waiting for the CPU)
   │            │ picked by the scheduler
   │            ▼
   │        RUNNING
   │            │
   │            ├── time slice expired ───────┐
   │            ├── waiting for an event       │
   │            │   (wait / sleep)             │
   │            │        ▼                     │
   │            │      WAIT (blocked) ─────────┘ event arrives → wake up
   │            ├── finished normally
   │            │        ▼
   │            └──► ZOMBIE (waiting for the parent to collect the body)
   │                         │ parent calls wait
   └─────────────────────────┴──► UNUSED (freed)
```

## 7.4 The Ready Queue and the Scheduler

Each CPU core has a **ready queue** `_ready_queue[core]`, holding the
processes in the READY state. The scheduler's code is surprisingly short
([schedule.c](../../kernel/kernel/src/schedule.c)):

```c
int32_t schedule(context_t* ctx) {
    uint32_t core = get_core_id();
    proc_t* idle_proc = _cpu_cores[core].idle_proc;
    if(idle_proc != NULL) {
        idle_proc->info.state = WAIT;      // the idle process normally sleeps
    }

    proc_t* next = proc_get_next_ready();  // take the next process off the ready queue
    if(next == NULL && idle_proc != NULL)
        next = idle_proc;                  // nobody to run → run idle (spin)

    if(next != NULL) {
        next->info.state = RUNNING;
        proc_switch(ctx, next, false);     // ★ switch over
        return 0;
    }
    halt();                                // not even an idle proc = something is very wrong
}
```

`proc_get_next_ready()` picks a process from the queue by priority and
round-robin rules (EwokOS supports `SYS_PROC_PRIORITY` for adjusting
priorities).

**Who calls `schedule()`?** Recall Ch. 06: every timer interrupt calls it.
So scheduling happens on two occasions:
1. **Time slice expiry** (the timer interrupt — forced);
2. **Voluntary yield**: blocking (waiting for data), `SYS_YIELD`, exiting.

**The idle process**: each core has a special process that does nothing but
loop and sleep. It guarantees "there is always something to run", and it is
also the basis for measuring "CPU idle time".

## 7.5 Context Switching: Reading proc_switch Line by Line

Look at `proc_switch` in [proc.c](../../kernel/kernel/src/proc.c)
(simplified):

```c
void proc_switch(context_t* ctx, proc_t* to, bool quick){
    proc_t* cproc = get_current_proc();     // the current process

    // ① Save the current process's register scene
    memcpy(&cproc->ctx, ctx, sizeof(context_t));

    // ② Swap page tables (if the two tasks don't share a memory space).
    //    Threads of one proc share a space, so a thread-to-thread switch
    //    keeps the current table; only a cross-space switch reloads TTBR0,
    //    tagged with the target space's ASID (Ch. 05 / Ch. 23).
    if(cproc != to && cproc->space != to->space) {
        proc_space_activate(to->space);   // set TTBR0 | (asid<<48)
    }

    // ③ If the new process has pending interrupts/signals/IPC requests,
    //    "hijack" its context to the corresponding handler (details in §7.7)
    ...

    // ④ If the old process can still run, put it back on the ready queue
    if(cproc->info.state == RUNNING) {
        cproc->info.state = READY;
        queue_push(&_ready_queue[cproc->info.core], cproc);
    }

    // ⑤ After returning, the exception exit path restores registers from
    //    to->ctx — the new process starts running
}
```

The key is step ⑤: `proc_switch` is called on the exception-handling path.
It places `to->ctx` where the scene-restoring code will pick it up, and the
moment `eret` executes, the CPU "wakes up" with the new process's registers
and page table — **for the new process, it simply continues from the
instruction where it was paused**, completely unaware.

## 7.6 A Process's Life: Life Reproduces

The first process in §7.2 was a special case, hand-crafted by the kernel.
Normally, processes **reproduce like living things**: `fork` spawns a child
identical to itself, `exec` turns the child into someone else, and `exit`
takes the final bow. This corresponds to "code set #8" on the hands-on main
line.

### fork: Process Fission

`fork()`'s semantics are brutally simple: **copy yourself, get an identical
duplicate**. Code, data, stack, open files, which line is executing — all
the same. Even "the next instruction to execute" is the same. So how do
parent and child tell each other apart?

The convention hides in the **return value**: `fork()` returns once in the
parent and once in the child —

```c
int32_t pid = fork();
if(pid == 0) {
    // I'm the child: fork() returned 0
} else if(pid > 0) {
    // I'm the parent: fork() returned the child's pid
} else {
    // negative: creation failed
}
```

One function, two worlds; identities told apart by the return value. This is
one of the most famous designs in operating-system history.

### The Parting of Parent and Child

Once fission completes, parent and child are **two fully independent
processes**:

- Each has its own register scene, each is scheduled on its own; neither
  waits for the other;
- Each has an independent memory view — afterwards, one side writing its own
  variables has no effect whatsoever on the other;
- The only remaining ties are two kinship records: the child's `parent`
  points to the father (for body collection and signal delivery), and the
  father's `children` list holds the child.

The typical division of labor is "the parent waits for a result while the
child works", or pairing with `exec` — the child morphs into a new program
the moment it's born (this is exactly how the shell in Ch. 11 executes
commands: fork a child, the child immediately execs into `ls`, and the
parent `wait`s to collect the body).

### fork's Implementation: Copy-on-Write

The naive approach copies all of the parent's memory for the child — slow
and wasteful: many children `exec` right after birth, throwing away the
memory that was just copied.

EwokOS uses **Copy-on-Write (CoW)**. The `kfork()` flow in
[proc.c](../../kernel/kernel/src/proc.c):

```
① Find a free slot in the process table, allocate a new pid, record the
  parent-child relation
② Copy the parent's page-table structure — but only copy the "tables",
  not the "pages": both sides' page-table entries point to the same batch
  of physical pages, and both are marked read-only
③ Bump the physical pages' reference counts (Ch. 05's _pages_ref)
④ The child's ctx is copied straight from the parent's; only fork's
  return value is changed to 0
⑤ The child enters the ready queue and waits to be scheduled
```

At this point parent and child truly are "identical", sharing all physical
memory. The split happens on the first write:

```
The child writes to some page → the page-table entry is read-only
→ an exception fires → the kernel sees it's a CoW page
→ allocates a fresh physical page, copies the content, points the writer's
  page-table entry at the new page and restores writability
→ returns to user mode; the write re-executes and succeeds
```

**Copying is deferred until the moment it's truly needed — and only the
page being written is copied.** For the program, everything is transparent;
for the kernel, the cost of one `fork` drops from "copying tens of MB of
memory" to "copying a few pages of page tables".

> By the way: the `_pages_ref` reference count also prevents memory leaks
> here — when either side exits and frees its memory, pages whose reference
> count is greater than 1 must not be truly freed; only the count drops.

### exec: Loading a New Program

The `SYS_EXEC_ELF` system call replaces the current process's memory space
with the content of an **ELF file** (the standard format for executables):
parse the ELF header → map the code and data segments into the process's
memory → write the entry address into `ctx.pc`. A shell executing a command
is the combination of `fork()` + `exec()` (Ch. 11).

### exit: The Final Bow

A process cannot be destroyed immediately upon exit — its parent may still
want to read its exit code. So it first becomes a **ZOMBIE**, keeping the
minimal information; only after the parent collects the body via `wait()` is
it freed. If the parent dies first, the child is adopted by `init`, which
takes care of the body collection (one of the reasons init must exist
forever).

## 7.7 The Microkernel's Advanced Trick: Context Hijacking

Step ③ of `proc_switch` hides a mechanism that runs through the whole book.
When the kernel needs some process to "cut in line and execute" a piece of
code (for example: a hardware interrupt has arrived and a driver process
must handle it, or an IPC request has arrived and a server must process it),
it does not wake up a new thread — instead it **directly rewrites the
context that process is about to resume with**:

```c
// Example: injecting one hardware-interrupt handling into a process:
to->ctx.gpr[0] = interrupt_no;              // argument 1: the interrupt number
to->ctx.gpr[1] = data;                      // argument 2: extra data
to->ctx.pc = to->ctx.lr = entry;            // ★ program counter points at the handler
to->ctx.sp = a freshly allocated stack;     // give the handler a clean stack
```

The next time that process is scheduled, it "inexplicably" starts executing
from the `entry` function — as if it had itself called
`entry(interrupt_no, data)`. Once handling is done (calling
`SYS_INTR_END`/`SYS_IPC_END`), the kernel restores the process's original
saved context — the process resumes its previous work, unaware and
unscathed.

**All of a microkernel's drivers and servers are "woken up" by this
mechanism.** You will see it again in Ch. 09 when we discuss IPC.

## 7.8 Multicore (SMP)

The Pi 3B/4B has 4 cores. EwokOS's approach:

- Each core has one ready queue and one idle process;
- Cores kick each other with **IPIs (inter-processor interrupts)**: "hey,
  new task / time to schedule";
- Shared data structures are protected by spinlocks (`mcore_lock`).

The line `kernel: start cores ... 0 1 2 3` in the kernel boot log is the
main core waking the 3 secondary cores.

### Where does each core's kernel stack come from?

When a process traps into the kernel (syscall/interrupt) it switches to a
kernel stack, and every core needs its own — otherwise two cores trapping
at the same time would trample each other's stacks. This stack is called
the **SVC stack**.

The early approach statically reserved `0x4000 × (core ceiling - 1)` in
the linker script (e.g. [raspi5's mkos.lds.S](../../hardwares/raspi5/kernel/mkos.lds.S)).
The problem: that "core count" was really the compile-time ceiling
`MAX_CORE_NUM`, unrelated to the core count actually probed at boot — a
4-core board still reserved slots for the ceiling, wasting image space.
Now the stacks are **allocated at runtime from the actual core count**,
in two tiers:

1. **Shared boot stack**: the linker script keeps a single 16K static
   `_ap_boot_stack`; every secondary core (AP) enters on it right after
   waking up. Sharing is safe because the boot core's wake-up loop waits
   for the previous AP to report `actived` before waking the next — only
   one AP uses it at any moment.
2. **Per-core real stack**: before waking the secondaries, the boot core
   `kmalloc`s one 16K block (`CORE_SVC_STACK_SIZE`) per core for the
   probed count `_sys_info.cores` and publishes the stack tops into the
   [_core_svc_stacks](../../kernel/kernel/include/kernel/core.h) array;
   core 0 keeps the static `_svc_stack`.

```c
// kernel.c: boot core, before the start-cores loop
for(uint32_t i=1; i<_sys_info.cores; i++) {
    char* stk = kmalloc(CORE_SVC_STACK_SIZE);  // 16K, 16-byte aligned
    ...
    _core_svc_stacks[i] = (ewokos_addr_t)(stk + CORE_SVC_STACK_SIZE); // top
}
```

An AP cannot use that kmalloc'd stack right away: its bootstrap page
tables map only the kernel image region, the heap is not mapped, and
touching it would fault. So [_slave_kernel_entry_c](../../kernel/kernel/src/kernel.c)
first switches to the full kernel VM, then calls
`arch_ap_stack_handoff(cid, cont)` to swap stacks and tail-call the rest
of the bring-up. The aarch64 strong override is just four instructions
([system.S](../../kernel/platform/aarch64/arch/v8/system.S)):

```asm
arch_ap_stack_handoff:
    ldr x2, =_core_svc_stacks
    ldr x2, [x2, x0, lsl #3]   // this core's stack top
    mov sp, x2                 // swap stacks
    br x1                      // tail-call cont(cid)
```

x86 does the same (`mov rsp` + `jmp`, see [x64 system.S](../../kernel/platform/x86/arch/x64/system.S)).
Two ordering rules: the handoff must happen **before** `actived = true`
(otherwise the boot core wakes the next AP onto the shared boot stack
still in use), and **after** the full kernel VM is active.

arm v7 has joined the same mechanism too; its strong override lives in
[v7 system.S](../../kernel/platform/arm/arch/v7/system.S)
(`ldr sp` + `bx`). All four SMP arches (aarch64/x86/riscv/arm v7) now hand
off at runtime; the weak default in
[kernel.c](../../kernel/kernel/src/kernel.c) is just the fallback for
platforms without an override. v7 needed two board-level adaptations:

- The SVC stack is only one of four banked stacks: IRQ/ABT/UND modes each
  have their own SP, and exception entry (e.g. `irq_entry` in
  [interrupt.S](../../kernel/platform/arm/arch/v7/interrupt.S)) uses the
  matching mode's stack directly, never the SVC stack — so those three
  stay static per-core and the runtime handoff only covers SVC.
- Secondaries enter `__entry` with the MMU off: they run early bring-up
  on the low init-section `_svc_start_stack` buffer and switch to the
  shared in-image `_ap_boot_stack` only after the MMU is on. The core id
  read from MPIDR is authoritative, so no resolve hook is needed.

riscv rv64 (k3) also takes the runtime scheme; its strong override lives in
[rv64 system.S](../../kernel/platform/riscv/arch/rv64/system.S)
(`ld sp` + `jr`). k3 needed three board-level adaptations:

- Its `__core_id()` derives the core id from which stack region the SP
  falls into; it now checks the stack-top ranges published in
  `_core_svc_stacks` (plus the static IRQ stack ranges).
- At slave entry the SP is still on the shared boot stack, so the SP-based
  detection would resolve every AP to core 0; the strong
  `arch_slave_resolve_core` override simply returns the core id passed in
  by SBI.
- IRQ stacks and boot page tables are needed at trap entry (before the
  allocator is up), so they stay static, sized by the **physical hart
  ceiling**; in the non-RVV configuration the A100 AI harts (8-15) never
  enter the scheduler — they run concurrent mailbox workers and never
  reach the handoff hook, so they keep static stacks, selected by hart id
  in [core_entry.S](../../hardwares/spacemit/k3/kernel/bsp/core_entry.S).

## 7.9 Dynamic Creation in Detail: Every Allocation Behind fork/exec

§7.6 gave the semantics; this section opens the hood. When a task is born,
**which allocator hands over which bytes**, in what order, and what happens
when any of them says "no"? Everything below lives in
[proc.c](../../kernel/kernel/src/proc.c) unless noted otherwise.

### The four allocators a birth touches

| Allocator | What it hands out | What a birth uses it for |
|---|---|---|
| `kmalloc` ([kmalloc.c](../../kernel/kernel/src/mm/kmalloc.c)) | small kernel objects | `proc_t`, `proc_space_t`, the ELF segment table |
| `kalloc` ([kalloc.c](../../kernel/kernel/src/mm/kalloc.c)) | physical pages (+1KB blocks) | heap pages, stack pages |
| `kalloc_page_table` (same file) | pages from the dedicated page-table pool (Ch. 05 §5.7) | page-table pages, the single-page root table |
| `kalloc_contig` (same file) | physically-contiguous page runs | ARM32's multi-page root run |
| `kmalloc_vm` ([kmalloc_vm.c](../../kernel/kernel/src/mm/kmalloc_vm.c)) | page blocks mapped into **one process's** VA | thread stacks, injected-handler stacks, fork stack copies |

`kmalloc` itself runs **two trunks**: a small bootstrap carve-out
(`[KMALLOC_BOOT_BASE, KMALLOC_BOOT_END)`, the only physically reserved
kmalloc region, identity-mapped at boot — it even backs the page allocator's
own refs+bitmap metadata), and the main window `[KMALLOC_BASE, KMALLOC_END)`
— a **pure VA cap (max 512MB), not a reservation**. The main window claims
general-RAM pages on demand (`km_expand` = `kalloc_page` + `map_page`) and
returns them on tail shrink (`km_shrink`); `kfree` routes by address range,
and an IRQ-save spinlock protects the free lists because every core calls
it from process, syscall and IRQ context. The layout constants are in
[mmu.h](../../kernel/kernel/include/mm/mmu.h).

### proc_create: the slot, the struct, the space

`proc_create(type, parent)` is the single funnel — init, the idle tasks,
fork and thread creation all pass through it:

```
① Slot scan: rotate from _last_create_pid over _task_table, skip slots
  reserved by pending kernel events (kev_pid_reserved). pid == slot index.
  kmalloc(sizeof(proc_t)) for the struct itself — the pointer array was
  sized at boot (§7.1), but each task's struct is paid for only at birth.
② memset the struct; uuid = ++_proc_uuid; state = CREATED. (x86 also seeds
  a clean FPU image so the first fxrstor cannot fault on MXCSR=0.)
③ Capability bootstrap (Ch. 21): a fresh sid; kernel-created tasks
  (parent == NULL) get the root capset; a forked child inherits its owner
  process's cnode verbatim — exec re-bases it on the uid later.
④ Address space:
  - PROC: proc_init_space() → vm_root_alloc() claims the root table from
    the page-table pool (kalloc_page_table, 1 page on most arches;
    ARM32's 16KB L1 needs a 28KB kalloc_contig run with 4KB pages,
    aligned inside the run for TTBR — Ch. 05 §5.8);
    kmalloc(proc_space_t); set_vm() shares the kernel high half;
    asid_alloc() takes a TLB tag from the 128-id bitmap (exhaustion →
    ASID 0 = full-flush switch fallback, no hard cap); flush_tlb_asid().
  - THREAD: no new space at all — parent->space->refs++ and the thread
    lives in its creator's address space.
⑤ Inherit father_pid / uid / gid / cmd from the parent.
⑥ User stack:
  - PROC: map_stack() maps STACK_PAGES = 32 pages right below
    USER_STACK_TOP (= KERNEL_BASE - PAGE_SIZE): per page kalloc_page +
    zero + map_page_ref + a no-exec PTE mark. Transactional: on OOM the
    pages mapped so far are unmapped and the creation fails.
  - THREAD: thread_stack_alloc() takes a kmalloc_vm block of
    THREAD_STACK_PAGES = 64 pages in the KMALLOC_VM window — no per-proc
    slot table and no per-process thread cap; exhaustion just fails.
⑦ CONTEXT_INIT + publish the vsyscall page; the task is ready to be
  filled in by kfork / proc_load_elf.
```

**Every step is reversible.** If any allocation returns NULL, the code
unwinds what it already claimed — free the page tables, return the root run
(`vm_root_free`), give back the ASID (`asid_free`), `kfree` the space and the
struct, clear the slot — and returns NULL. The ordering rule is *allocate →
bump the shared refcount → publish*: a half-built task never holds a slot or
a reference. This is deliberate: an unchecked kernel allocation turns OOM
into a NULL-pointer `memset` that corrupts whatever maps at address 0 — on a
board without a serial console that looks exactly like a scheduling bug.
Here OOM surfaces as a **failed fork/thread creation**, nothing worse.

### kfork: retry, CoW clone, and the core daemon's handshake

`kfork_raw()` wraps `proc_create` with the birth policy:

- **Table full?** Terminated tasks sit as zombies until the 1Hz funeral
  sweep; a burst can exhaust the table first. So on NULL it calls
  `proc_zombie_funeral(true)` to bury waiting zombies **now** and retries
  once before reporting failure.
- The child's `ctx` is copied from the parent's trap frame; `gpr[0] = 0`
  makes `fork()` return 0 in the child (§7.6).
- **PROC child** → `proc_clone()`:
  - every backed heap page is shared into the child with `map_page_ref`
    (read-only, `_pages_ref`++), and the parent's PTE is downgraded to
    read-only too — the CoW setup of §7.6. Reserved-but-unbacked holes are
    skipped, and the parent's actual break (`heap_used`) is preserved so
    the user allocator stays in sync;
  - the **user stack is copied eagerly**, page by page — it is small and
    the child writes it immediately, so CoW would only add faults;
  - forking **from an IPC worker thread**: the child is a new PROC with
    only the main stack mapped, but its inherited `ctx.sp` still points
    into the calling thread's stack. `kmalloc_vm_clone` duplicates that
    block at the same VA in the child (`fork_stack_base`) so it can resume
    long enough to exec;
  - `dl_window_clone` carries the parent's dlopen'd objects (Ch. 25) — the
    plugin pointers just copied into the child still refer to them.
  - If page-table memory runs out mid-clone the fork **fails**: the child
    is terminated detached, and its funeral drops every reference it took.
- **THREAD child** → `sp` is set to the top of its fresh thread stack and
  `tls_base` is reset (fresh thread_locals, Ch. 17).

Then `kfork()` attaches the child to a core. Once the **core daemon**
(`cored`, Ch. 11) is up, a process fork is a two-phase handshake: the child
stays CREATED, `sys_fork` ([svc.c](../../kernel/kernel/src/svc.c)) parks
**both** parent and child on the child's pid token and publishes
`KEV_PROC_CREATED`. The daemon
([core.c](../../system/basic/sys/core/core.c)) tells vfsd to clone the fd
table (`VFS_PROC_CLONE` — the pid-indexed slot table and its lazily
allocated fd arrays are covered in [Ch. 10](10-filesystem.md)), clones
cwd and environment into its own per-proc
table, then wakes the pair with `proc_wakeup_by`. Only then do parent and
child return from `fork()` with their userspace metadata consistent.
Threads and early-boot forks are readied directly.

### exec: the ELF rides a shm segment

The user side ([libewoksys proc.c](../../system/basic/libc/libewoksys/ewoksys/src/proc.c))
never hands the kernel a file path: `proc_exec_with_cmdline` saves the
environment to cored, `shmget`s a segment the size of the file, `shmat`s it,
reads the file **directly into the segment** via vfsd, closes `FD_CLOEXEC`
fds, and calls `SYS_EXEC_ELF(cmd_line, shm_id, size)`.

`sys_load_elf` admits only the address-space **owner** (a thread exec would
free the heap its siblings run on) and copies `cmd` into a kernel buffer
first — the old image, cmd string included, is about to disappear. Then
`proc_load_elf` runs in four stages:

```
① Validate (old image still intact — failure here is harmless):
  shm_proc_map the segment (zero-copy); size must fit the segment;
  proc_elf_parse checks ELF32/64 magic, ET_EXEC, phnum ≤ 64, every header
  offset inside the image, entry < DL_WINDOW_BASE. The segment table is
  kmalloc'd and COPIED OUT of the shm — the caller can still write the
  segment, so what was validated must be what is loaded.
② Point of no return: reset irq/signal/IPC handlers, new uuid,
  proc_free_heap() releases every heap page through unmap_page_ref
  (CoW references honored — a fork parent's pages survive), release the
  dlopen window, free the inherited fork-stack copy.
③ Load each segment: proc_expand_mem() grows the break to
  ALIGN_UP(vaddr + span) — one kalloc_page + zero + map_page_ref per page;
  then copy the file bytes through the kernel alias (bss zeroed), clean
  the D-cache to PoU for executable pages, and remap read-only segments
  AP_RW_R + flush the TLB.
④ Finish: malloc_base = heap_size (the heap starts right above the image),
  sp = main-stack top, pc = lr = entry, tls_base = 0, invalidate the
  I-cache on all cores, proc_cap_on_exec (uid ≤ 0 → root capset, user
  image → empty cnode), proc_ready, unmap the shm segment.
```

`proc_expand_mem` is the same engine behind userland `malloc`
(`SYS_MALLOC_EXPAND`), and it refuses impossible requests **up front**
(grow > free memory, break past `DL_WINDOW_BASE`, or — when the DMA range
sits above 4GB — into it) instead of draining the page allocator under the
kernel lock. After birth, memory keeps growing on demand: untouched heap /
stack pages fault in through `proc_fault_in_page`, and fully-free interior
heap pages can be handed back with `SYS_MALLOC_RELEASE` (Ch. 05 §5.8).

The failure contract is explicit: `-1` means the image was refused **before
teardown** — the caller is exactly as it was and just fails the exec;
`PROC_LOAD_ELF_FATAL` means the old image is already gone, so `sys_load_elf`
ends the process instead of resuming it on freed pages.

### The birth ledger

One table to sum up who pays for what (sizes at 4KB pages):

| Object | Allocator | Size | Freed when |
|---|---|---|---|
| task-table pointer array | `kmalloc` at boot | `max_task_num × sizeof(proc_t*)` | never (boot-sized) |
| `proc_t` | `kmalloc` | one struct | funeral (wait/1Hz sweep) |
| `proc_space_t` | `kmalloc` | one struct | funeral |
| root page-table run | `kalloc_page_table` (ARM32: `kalloc_contig`) | 1 page (ARM32: 28KB) | funeral (`vm_root_free`) |
| ASID | 128-id bitmap | — | funeral (`asid_free`) |
| main user stack | `kalloc_page` ×32 | 128KB | funeral |
| thread stack | `kmalloc_vm` | 64 pages = 256KB | thread exit; exec drops the fork copy |
| image + heap pages | `kalloc_page` per page, `map_page_ref` | on demand | exec teardown / exit / CoW split |
| ELF transport | shm segment | file size | caller `IPC_RMID` after exec |

The `proc_t` / `proc_space_t` frees are actually *deferred*: the funeral
NULLs the task-table slot first, then queues the struct through
`call_rcu()` — the memory survives one full RCU grace period so a lockless
reader holding a stale pointer never dereferences reused memory
([Ch. 33](33-rcu.md)).

Nothing is reserved "just in case": an idle system with a 4096-task ceiling
pays for the pointer array and the tasks actually alive — the same
on-demand philosophy as the kernel heap and the dma/shm ranges (Ch. 05).

## 7.10 Exercises

1. Boot the system, run `ps`, and explain each process's state against the
   state machine in §7.3;
2. Run two `sleep 10` background tasks plus a busy task like `graphbench`,
   and watch them run "simultaneously" — flawless under 1024 switches per
   second;
3. Read all of [schedule.c](../../kernel/kernel/src/schedule.c) (only 35
   lines), then locate `proc_switch` in
   [proc.c](../../kernel/kernel/src/proc.c) and find the three steps "save
   the scene / swap page tables / put back on the queue".

## 7.11 Summary

- A process's three essentials = identity info + memory space + register
  scene (`proc_t`);
- The task table is a runtime-sized pointer array (single `max_task_num`
  knob, 256–4096); each task's root page table and ASID are allocated on
  demand and freed on exit, so capacity costs nothing until it is used;
- The first process is crafted by the kernel's six-step procedure
  (load_init_proc); all later processes are reproduced by existing ones;
- The state machine: READY → RUNNING → WAIT/ZOMBIE → freed;
- Scheduling = taking the next process off the ready queue; preemption is
  triggered by the timer interrupt;
- Context switching = save the old `ctx`, swap page tables, restore the new
  `ctx`, `eret`;
- fork uses copy-on-write, exec replaces the entire memory space, exit
  turns into a zombie first;
- A birth is a ledger of on-demand allocations (§7.9): `kmalloc` for the
  kernel structs, the page-table pool for the root table, `kalloc_page` for
  stack/heap pages, `kmalloc_vm` for thread stacks — every step NULL-checked
  and reversible, so OOM fails the fork instead of hanging the system;
- A microkernel injects interrupt/IPC requests into target processes via
  "context hijacking";
- Per-core SVC stacks are kmalloc'd at boot from the actual core count;
  APs enter on a shared static boot stack and hand off once the full
  kernel VM is active.

Next chapter: how user programs knock on the kernel's door — system calls.
