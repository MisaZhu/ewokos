# 35 Kernel IPC Extensions: Mailboxes, Managed Memory, POSIX IPC and Scheduler Integration

> Language: **English** | [中文](35-kernel-ipc.zh.md)
>
> Goal: document the kernel-only branch `feature/kernel`, which migrates the
> kernel-side IPC work from `gaokun3-desktop-v0.1.0` onto upstream
> `master`. This chapter explains what each modified or added kernel file is
> for, what it changes, how the pieces interact, which limits and invariants
> apply, how the branch was built and boot-tested, and which companion
> userland/driver/test changes were deliberately **not** migrated.
>
> This chapter extends [09 IPC](09-ipc.md) and relies on
> [21 Capability](21-capability.md), [25 Runtime Dynamic Loading](25-dlopen.md)
> and [33 RCU](33-rcu.md). Terms are collected in
> the [Glossary](99-glossary.md).

Every reference below points to a real file in this branch:

| Area | Files |
|---|---|
| New kernel syscall ABI | [`ipc_msg.h`](../../kernel/kernel/include/ipc_msg.h), [`posix_ipc.h`](../../kernel/kernel/include/posix_ipc.h), [`syscalls.h`](../../kernel/kernel/include/syscalls.h) |
| Mailbox and scheduler headers | [`mailbox.h`](../../kernel/kernel/include/kernel/mailbox.h), [`mailbox_age.h`](../../kernel/kernel/include/kernel/mailbox_age.h), [`mailbox_budget.h`](../../kernel/kernel/include/kernel/mailbox_budget.h), [`mailbox_region.h`](../../kernel/kernel/include/kernel/mailbox_region.h), [`kernel/posix_ipc.h`](../../kernel/kernel/include/kernel/posix_ipc.h) |
| Core process/IPC headers | [`kernel/ipc.h`](../../kernel/kernel/include/kernel/ipc.h), [`kernel/proc.h`](../../kernel/kernel/include/kernel/proc.h), [`kernel/irq.h`](../../kernel/kernel/include/kernel/irq.h), [`kernel/system.h`](../../kernel/kernel/include/kernel/system.h), [`mm/ipc_buffer.h`](../../kernel/kernel/include/mm/ipc_buffer.h) |
| New kernel implementations | [`mailbox.c`](../../kernel/kernel/src/mailbox.c), [`posix_ipc.c`](../../kernel/kernel/src/posix_ipc.c), [`ipc_buffer.c`](../../kernel/kernel/src/mm/ipc_buffer.c) |
| Modified kernel implementations | [`ipc.c`](../../kernel/kernel/src/ipc.c), [`proc.c`](../../kernel/kernel/src/proc.c), [`svc.c`](../../kernel/kernel/src/svc.c), [`irq.c`](../../kernel/kernel/src/irq.c), [`system.c`](../../kernel/kernel/src/system.c), [`mmu.c`](../../kernel/kernel/src/mm/mmu.c) |
| Build integration | [`kernel/platform/aarch64/make.rule`](../../kernel/platform/aarch64/make.rule) (and arm/riscv/x86), [`system/platform/make.inc`](../../system/platform/make.inc) |
| QEMU virt kernel BSP | [`porting.qemu/kernel/bsp/irq.c`](../../porting.qemu/kernel/bsp/irq.c), [`porting.qemu/kernel/bsp/timer.c`](../../porting.qemu/kernel/bsp/timer.c) |
| Background chapters | [09 IPC](09-ipc.md), [21 Capability](21-capability.md), [25 Runtime Dynamic Loading](25-dlopen.md), [33 RCU](33-rcu.md) |

---

## 35.1 Scope and migration summary

`feature/kernel` is based directly on upstream `master` (`6ef14ff4c`) and
contains only two commits:

```text
f0b58c295 qemu: enable virt local timer hooks for idle IPC scheduling
a6ca96bef kernel: migrate IPC mailbox, memory objects and POSIX IPC from v0.1.0
```

The first commit carries **27 files: 4522 insertions, 204 deletions**:
26 files under `kernel/` plus the two-line kernel-header export update in
`system/platform/make.inc`. The second commit carries **2 files: 30
insertions** in the QEMU virt kernel BSP.

The migrated files are byte-for-byte identical to their
`gaokun3-desktop-v0.1.0` versions:

```sh
git diff gaokun3-desktop-v0.1.0..feature/kernel -- \
  kernel porting.qemu/kernel/bsp system/platform/make.inc
# empty
```

The original branch contained roughly forty non-merge commits touching the
kernel between 2026-12-16 and 2026-12-22. They formed one coherent IPC
architecture effort — described in the original branch documentation as
fifteen phases — spanning kernel objects, an AArch64 fast path, scheduler
integration and diagnostics. This branch condenses the kernel side into
two reviewable commits while preserving the exact final state.

### What is in this branch

| Layer | Included | Purpose |
|---|---|---|
| Kernel ABI headers | `ipc_msg.h`, `posix_ipc.h`, `syscalls.h`, `kernel/*.h`, `mm/ipc_buffer.h` | Stable wire ABI and internal prototypes |
| Kernel implementations | `mailbox.c`, `ipc_buffer.c`, `posix_ipc.c` | Mailboxes/packets/capabilities, managed memory, POSIX IPC backend |
| Kernel integrations | `ipc.c`, `proc.c`, `svc.c`, `irq.c`, `system.c`, `mm/mmu.c` | Scheduling, locking, syscall dispatch, IRQ/syscall accounting, virtual-window isolation |
| Build plumbing | `kernel/platform/*/make.rule`, `system/platform/make.inc` | Compile/link the new objects and export headers |
| QEMU virt BSP hooks | `porting.qemu/kernel/bsp/{irq,timer}.c` | Local timer support and idle timer backoff |

### What is intentionally not in this branch

This is a **kernel-only** branch. The matching libc wrappers, device-router
integration, drivers, userland tests and documentation changes from
`gaokun3-desktop-v0.1.0` are not migrated. Section 35.9 lists them in
detail. The branch therefore builds and boots with the unchanged upstream
userland, while the new kernel ABI is available for follow-up integration
PRs.

---

## 35.2 Why the kernel needed these changes

The existing IPC model documented in [Chapter 09](09-ipc.md) is built around
`proto_t` byte streams and fixed per-server task slots. It works well for
classic RPC services, but the desktop/NSH/txiki workloads in
`gaokun3-desktop-v0.1.0` exposed several limits:

1. **No explicit bounded mailbox.** A service could not publish a named,
   bounded queue with ticket-based replies, absolute deadlines, cancellation,
   or several independent in-flight requests per thread.
2. **No explicit memory ownership.** Large payloads had to be copied or
   passed through shared memory with side conventions. There was no kernel
   object that could be mapped/unmapped, borrowed read-only or read-write,
   moved between address spaces, or registered for long-lived zero-copy use.
3. **No kernel-backed POSIX IPC.** Message queues, local stream/datagram
   sockets and AIO event sources required userland or `netd` support rather
   than a small, auditable kernel backend.
4. **Global lock and wake costs.** Busy IPC paths serialized on the global
   kernel lock, wakeups were sent one by one, and remote mailbox wakeups had
   no batching or adaptive core placement.
5. **No fast synchronous path on AArch64.** Every scalar round trip paid for
   queueing, wakeup/context-switch bookkeeping and repeated kernel entry,
   even when a receiver was already waiting.
6. **No IPC scheduling policy.** Synchronous requests could not lend
   priority or CPU time to a service thread, and one process could run on
   more cores than desired.
7. **Observability gaps.** Syscall counting used one global spinlock; there
   was no per-core latency histogram, no per-stage trace, and no resource
   audit for IPC transport objects.
8. **Shared virtual-window hazards.** Managed IPC buffers and `dlopen`
   anonymous mappings share the `DL_WINDOW` address region; without
   coordination, `sys_mem_map`/`unmap` or `dl_window` allocation could
   overlap a live IPC buffer.
9. **Small correctness/performance bugs.** These included a double
   scheduling on `IRQ_TIMER0`, a stale `ready_item` requeue stealing a
   mailbox inbox node, an unaligned COW-segment validation bug, and
   unnecessary idle timer interrupts on secondary CPUs.

The migrated kernel work addresses these areas while keeping the old
`proto_t` IPC ABI intact.

---

## 35.3 New system call ABI and build integration

### 35.3.1 `SYS_IPC_MSG`

[`syscalls.h`](../../kernel/kernel/include/syscalls.h) renames the reserved
slot `SYS_RESERVED1` to `SYS_IPC_MSG`:

```c
SYS_IPC_MSG, /* previously SYS_RESERVED1, preserves SYS_CALL_NUM */
```

The numeric value and `SYS_CALL_NUM` do not change, so existing userland
code and syscall counters keep ABI compatibility.

[`svc.c`](../../kernel/kernel/src/svc.c) dispatches it to
`mailbox_syscall(ctx, arg0, arg1, arg2)` where:

- `arg0` is an `EWOK_MB_*` operation code,
- `arg1` is an endpoint/connection/buffer handle or core/index argument,
- `arg2` is a user pointer or scalar argument,
- the return value is written to `x0` (or `a0` on other architectures).

The operation families in [`ipc_msg.h`](../../kernel/kernel/include/ipc_msg.h)
are:

| Family | Operations |
|---|---|
| Endpoint/connection | `CREATE`, `CREATE_EX`, `PUBLISH`, `CONNECT`, `RESOLVE`, `DISCONNECT`, `CLOSE`, `ADVERTISE`, `SERVER_BIND`, `FOLLOW`, `ADAPT` |
| Messages/calls | `SEND`, `TRY_SEND`, `CALL`, `CALL_UNTIL`, `ASYNC`, `WAIT`, `WAIT_UNTIL`, `TRY_WAIT`, `CANCEL`, `CANCEL_PENDING`, `REPLY`, `REPLY_RECEIVE`, `RECEIVE`, `TRY_RECEIVE` |
| Packets/services | `PACKET`, `PACKET_RECV`, `PACKET_REPLY`, `PACKET_WAIT`, `PACKET_REPLY_RECV` |
| Memory ownership | `LEND`, `LEND_ASYNC`, `MOVE`, `MOVE_ASYNC`, `GRANT`, `GRANT_ASYNC` |
| Buffers/regions/DMA | `BUFFER_ALLOC`, `BUFFER_ALLOC_DMA`, `BUFFER_MAP`, `BUFFER_UNMAP`, `BUFFER_FREE`, `BUFFER_INFO`, `BUFFER_PIN`, `BUFFER_UNPIN`, `REGION_REGISTER`, `REGION_UNREGISTER`, `REGION_SUBMIT`, `REGION_CALL`, `REGION_STATS`, `DMA_BEGIN`, `DMA_END`, `DMA_STATS` |
| Waiting/events | `WAIT_ANY`, `WATCH`, `SLEEP`, `EPOCH`, `POSIX` (private POSIX IPC backend, e.g. `PX_PULSE`) |
| Fast-path/diagnostics | `REG_CALL`, `REG_RECV`, `REG_REPLY`, `REG_REPLY_RECV`, `REG_DONATE`, `FAST_STATS`, `SCHED_STATS`, `CORE_STATS`, `SHARD_STATS`, `STATS`, `BUDGET`, `PERIODIC` |

### 35.3.2 Message and transaction ABI

[`ipc_msg.h`](../../kernel/kernel/include/ipc_msg.h) defines the shared
wire structures. The important ones:

```c
typedef struct {
    uint32_t type, opcode;
    ewokos_addr_t args[4];
} ipc_message_t;

typedef struct {
    ipc_message_t msg;
    ipc_reply_t reply; /* zero for one-way messages */
    int32_t sender_pid;
    uint32_t sender_uuid;
} ipc_envelope_t;
```

- Message types are `SCALAR`, `CALL`, `BORROW`, `BORROW_MUT`, `MOVE`,
  `CAP` and `INLINE`.
- Replies use a one-time `ipc_reply_t` token; the caller collects the result
  with `ipc_ticket_t`.
- Common errors are negative codes, notably `AGAIN`, `TIMEOUT`,
  `DELIVERED`, `BUSY`, `DENIED`, `CLOSED`, `LIMIT`, `SELF`, `INVALID` and
  `NOMEM`.
- Extended submissions use `ipc_submit_t` (envelope + absolute deadline);
  waits use `ipc_msg_result_t`/`ipc_timed_wait_t`.
- `ipc_packet_t` carries an operation code, up to 512 bytes inline
  (`IPC_INLINE_MAX`), an optional memory handle and right, a result and a
  deadline.
- `ipc_waitset_t` holds at most 16 ticket/endpoint sources; `ipc_watch_t`
  carries up to 1024 event keys of type `PX_*`.
- `ipc_buffer_t`, `ipc_region_t`, `ipc_region_request_t`, `ipc_dma_pin_t`
  describe managed memory, registered regions and DMA leases.

### 35.3.3 Private POSIX IPC ABI

[`posix_ipc.h`](../../kernel/kernel/include/posix_ipc.h) defines the
kernel-private request format used by the libc POSIX layer (not migrated):

- `px_req_t` is a fixed-size request/response record.
- Names are up to 108 bytes including the leading `/`.
- Queues have `PX_MAXMSG = 64`, `PX_MSGSIZE = 8192`, priorities
  `0..32767`.
- Stream buffers start at 16 KiB (`PX_STREAM_BYTES`) and can grow to
  64 KiB (`PX_RING_MAX`).
- Transfer modes are `PX_COPY`, `PX_SHARED` and `PX_RING`.
- Error numbers are private `PX_*` values (101+) so kernel/libc errno
  conventions can be translated independently.

### 35.3.4 Build and header export

- [`system/platform/make.inc`](../../system/platform/make.inc) adds
  `kernel/kernel/include/posix_ipc.h` and `ipc_msg.h` to `KERNEL_H`, so
  `make kernel_heads` copies them into the system-build include directory.
- The four platform `make.rule` files add:
  - `mm/ipc_buffer.o` to the memory objects,
  - `posix_ipc.o` and `mailbox.o` to the core objects.

With these changes, a normal kernel build links the new subsystem into
every supported architecture. The new objects use `#ifdef __aarch64__` and
`#ifdef KERNEL_SMP` guards for architecture-specific fast paths, leaving
portable fallback behavior on arm/riscv/x86 and on uniprocessor builds.

---

## 35.4 Mailboxes, tickets and packets — `mailbox.c`

[`mailbox.c`](../../kernel/kernel/src/mailbox.c) is the largest new file
(1952 lines). It implements a bounded, handle-based message system with
optional synchronous calls, async tickets, deadlines, cancellation,
capabilities, packet services, wait sets and diagnostics.

### 35.4.1 Object model and lifecycle

```text
proc_space_t
  ├── endpoint (owned, has queue[] of ipc_envelope_t)
  │     ├── readers[core] queue of waiter_t
  │     ├── writers queue of waiter_t
  │     └── features / name / adaptive hints
  └── connection (owned, references one endpoint)

tickets[core] shards
  └── call_t (ticket)
        ├── caller proc_t, receiver proc_t, endpoint
        ├── status/value, deadline, waiting/cancel flags
        ├── optional loan/buffer object
        ├── optional ipc_packet_t
        └── grant snapshot (capability)
```

Handles are positive, globally unique and never recycled during a boot.
The low bits select a cache-line-isolated shard; remaining bits select a
bucket. This design lets fast-path lookup run under a shared admission
(pin) without taking the global lock.

The main limits are:

| Resource | Limit |
|---|---|
| Endpoints globally | 64 |
| Endpoints per address space | 8 |
| Connections per address space | 64 |
| Endpoint queue capacity | 1–64 envelopes |
| Name length | 31 bytes + NUL |
| Live tickets per task | 16 |
| Live calls globally | 512 |
| Wait-set sources | 16 |
| Watch keys | 1024 |
| Per-CPU object caches | 8 calls, 8 waiters, 8 packets |

### 35.4.2 Sending, receiving and synchronous calls

`send_message()` implements:

- `SEND` / `TRY_SEND`: one-way scalar message; `TRY_SEND` returns
  `IPC_MSG_AGAIN` on a full queue instead of parking.
- `CALL` / `CALL_UNTIL` / `ASYNC`: allocate a ticket, append the envelope
  to the endpoint FIFO and return the ticket to the caller; `CALL` and
  `CALL_UNTIL` may block waiting for queue space.
- `LEND`, `LEND_ASYNC`, `MOVE`, `MOVE_ASYNC`, `GRANT`, `GRANT_ASYNC`:
  extended messages that carry memory ownership or a capability snapshot.
- `PACKET` / `REGION_SUBMIT` / `REGION_CALL`: packet-service messages.

`receive()` implements:

- `RECEIVE` / `TRY_RECEIVE`: pop the head envelope, filling the caller's
  `ipc_envelope_t`.
- For a call, the kernel verifies the reply token, delivers any pending
  memory loan/move/capability, attaches the call to the receiver for
  budget/priority accounting, and then pops the queue.
- If the queue is empty, it registers a per-core reader waiter and returns
  `IPC_MSG_AGAIN`; the syscall wrapper blocks the caller.

`collect()` implements `WAIT`, `WAIT_UNTIL`, `TRY_WAIT` and `CANCEL`:

- It validates that the ticket belongs to the calling task.
- Once a call has a terminal status, the result is copied out and the
  ticket is destroyed.
- `CANCEL` has explicit outcomes:
  - `0`: removed from FIFO before delivery (order of other messages is
    preserved);
  - `IPC_MSG_DELIVERED`: already delivered to a receiver; the kernel drops
    the reply, but side effects may still occur;
  - `IPC_MSG_BUSY`: reply already committed; caller must still collect it;
  - `IPC_MSG_TIMEOUT`: transaction timed out and this call consumes it;
  - `IPC_MSG_CLOSED` / `IPC_MSG_DENIED`: invalid/foreign ticket.
- Absolute deadlines are microseconds of kernel uptime; zero means
  unlimited. `mailbox_tick()` scans ticket and waiter lists whenever the
  nearest deadline expires, calls `finish()` with `IPC_MSG_TIMEOUT`, and
  wakes waiters.

`reply()` / `reply_receive()` implement service replies:

- Only the task that received the call (`t->receiver == p`) may reply,
  with its one-time token.
- `REPLY_RECEIVE` first tries to receive the next message (or park), then
  commits the reply, cutting one syscall from the request/response loop.
  If receiving fails before commit, the original reply token remains valid.

### 35.4.3 Packet endpoints, wait sets and events

`service()` and the packet paths implement versioned packet services:

- `ADVERTISE` binds a process endpoint to the current process, sets
  `features`, and records `pid`; an address space may advertise at most
  one service endpoint.
- `RESOLVE` by pid checks capability authorization (`CAP_X` when private or
  when the legacy server has `IPC_CAP_CHECK`), returns a connection id,
  the service instance UUID and feature bits.
- `PACKET` sends an `ipc_packet_t`: up to 512 inline bytes; optional
  registered region (`IPC_SERVICE_REGION`) or a temporary loan.
- `PACKET_RECV` / `PACKET_REPLY` / `PACKET_WAIT` / `PACKET_REPLY_RECV`
  manage the receiving side; `PACKET_REPLY_RECV` reuses the same buffer
  and clears the old reply token before the next receive.
- Packets with loans use **cooperative cancellation**: after delivery,
  `CANCEL` sets `cancel_requested` and returns `BUSY`; the receiver checks
  `CANCEL_PENDING` and replies at a safe point. Delivered views remain
  mapped until reply or receiver exit.

Event waiting:

- `mailbox_event(type, id, events, scope)` increments the global epoch and
  wakes matching waiters. A waiter with no keys receives all events in its
  scope; a keyed waiter matches type/id and `events & (key.events | HUP |
  ERROR | 16)`.
- `waiter_t` stores keys inline; `WAIT_ANY` converts ticket/endpoint
  entries to keys and uses `subscribe()`; `WATCH` accepts up to 1024
  `px_key_t` keys and converts POSIX object handles to stable serial
  numbers.
- `SLEEP` records a waiter with only a deadline and an epoch check;
  `EPOCH` lets userland perform the check-then-sleep race avoidance.

### 35.4.4 Memory ownership and capability messages

`mailbox.c` orchestrates delivery but delegates actual page handling to
`ipc_buffer.c`:

- `LEND` / `LEND_ASYNC`: `ipc_loan_begin()` validates the sender has
  exactly one valid mapping and the requested rights, removes the owner's
  mapping, and attaches the object to the call's `loan` field.
- On receive, `ipc_loan_deliver()` maps the peer view.
- On reply/cancel/timeout/close/exit, `finish()` calls `ipc_loan_end()` to
  revoke the peer view and restore the owner mapping.
- `MOVE`: `ipc_move_deliver()` checks the receiver quota and virtual
  window, maps the object in the receiver, changes its handle and moves
  the object between address-space lists at delivery.
- `GRANT`: `prepare_grant()` snapshots an attenuated capability from the
  sender's CNode (`CAP_GRANT` required, `CAP_ROOT` forbidden, rights must
  be a non-empty subset); `deliver_grant()` inserts it into the receiver's
  CNode and returns slot/type/rights in message args.

Queued packets and calls keep their loan references; `drop_call()`,
`close_endpoint()` and `mailbox_cleanup()` unwind everything in the right
order.

### 35.4.5 AArch64 register rendezvous and sharded fast path

When `__aarch64__` and `KERNEL_SMP` are set, `mailbox.c` supports the
`REG_*` operations:

| Operation | Registers / meaning |
|---|---|
| `REG_CALL` | `x0=SYS_IPC_MSG`, `x1=REG_CALL`, `x2=connection`, `x3=opcode`, `x4..x7=args`; returns ticket in `x1` on `AGAIN` |
| `REG_RECV` / `REG_REPLY_RECV` | `x2=endpoint`, `x3=envelope pointer`; direct delivery puts `x0=1`, ticket in `x1`, sender pid/uuid/opcode/args in `x2..x8`; ordinary dequeue uses `x0=0` and the envelope |
| `REG_REPLY` | `x2=ticket`, `x3=result`; on direct reply caller resumes with `x0=0`, `x1=result` |
| `REG_DONATE` | marks a `REG_CALL` as budget-funded |

Fast-path sequence:

1. `kernel_try_pin(core)` registers this CPU as a reader and verifies the
   global lock is not held (see 35.7).
2. Look up the connection/endpoint under the pin.
3. Acquire a per-endpoint rendezvous lock, then `proc_lock`.
4. Verify task state, ticket, quotas and receiver conditions.
5. Commit direct handoff/reply or fall back to the normal FIFO path.

Direct handoff (`handoff_call()`) is used only when the endpoint queue is
empty, a receiver is already parked in a register receive frame, and
scheduling/priority conditions permit it. Otherwise the call is enqueued
normally, preserving FIFO order. `commit_reply()` implements the symmetric
direct reply path, including cross-core delivery through the mailbox
inbox.

### 35.4.6 Cleanup and failure isolation

`mailbox_cleanup(task, whole_space)` runs on task exit, process exit and
exec:

- forgets the task's waiter;
- walks every ticket shard:
  - calls originated by the task/space are removed or cancelled; if a
    packet loan was already delivered to a live receiver, ownership of the
    ticket is detached from the caller and the receiver's view remains
    valid until it replies or exits;
  - calls received by a dying receiver are dropped;
- resets per-task budget state;
- for `whole_space`, calls `px_cleanup()`, drops all connections and closes
  all endpoints owned by the space.

`mailbox_syscall()` rejects calls from injected interrupt/signal/legacy
server callback contexts with `IPC_MSG_BUSY`, and `finish()` guarantees
that queued calls are removed exactly once via `remove_queued()` without
disturbing FIFO order.

### 35.4.7 Diagnostics

`mailbox.c` maintains:

- `ipc_fast_stats_t`: attempts, direct/remote matches, register replies,
  combined operations, call/packet hits, payload bytes, match/service/reply
  ticks and frequency.
- `ipc_sched_stats_t`: direct/remote returns, boosts, donations, exhausted
  budgets, charged microseconds, binds/follows and current priority/credit.
- `ipc_core_stats_t`: per-core posted/kick/coalesced/drained/peak counts,
  local/remote matches, cache hits/misses, migrations/refills, pending
  queues, and eight stage histograms (`lock`, `match`, request wake/run,
  `service`, reply wake/run) with 17 buckets each.
- `ipc_shard_stats_t`: per-core fast-path `calls`, `replies`, `fallback`.

These are read through `FAST_STATS`, `SCHED_STATS`, `CORE_STATS`,
`SHARD_STATS` and `STATS`. In this kernel-only branch the userland
`ipcstat` tool is not included; the structs are part of the kernel ABI.

---

## 35.5 Managed IPC memory — `ipc_buffer.c` and virtual-window coordination

### 35.5.1 Object model and quotas

[`ipc_buffer.c`](../../kernel/kernel/src/mm/ipc_buffer.c) implements
`struct ipc_mem_object`, a page-backed memory object owned by a
`proc_space_t`:

```text
proc_space_t
  ├── ipc_buffers  (owned objects)
  └── ipc_borrows  (temporary peer views of objects owned by other spaces)

object_t:
  handle, size, pages, rights, map_refs, base
  owner, peer, peer_base, next_borrow
  generation/conn/region_* (registered region state)
  dma_base, pin/device_* (DMA lease state)
  backing[] (array of kalloc page pointers)
```

Quotas per address space:

| Limit | Value |
|---|---|
| Object size | 16 MiB max (`IPC_BUFFER_MAX_SIZE`) |
| Objects per space | 64 (`IPC_BUFFER_MAX_COUNT`) |
| Total bytes per space | 64 MiB (`IPC_BUFFER_MAX_BYTES`) |
| Registered regions per space | 16 |
| Registered bytes per space | 16 MiB |
| DMA holds globally | 64 |
| DMA bytes globally | 16 MiB |
| Shared transport page pool | 512 KiB |

Every page is zeroed on allocation and when reused from the page pool.
On allocation, the tail of the last page beyond `size` is also zeroed so
it cannot leak into a later partner view.

### 35.5.2 Allocation, mapping and virtual-window isolation

`BUFFER_ALLOC` / `BUFFER_ALLOC_DMA`:

- validates size and quota, finds a free virtual range with
  `dl_window_find()`, allocates pages (normal pages or contiguous DMA
  pages), zeroes them, maps them read-write, and assigns a new handle.

`BUFFER_MAP` / `BUFFER_UNMAP` / `BUFFER_FREE` / `BUFFER_INFO`:

- `attach()` supports `IPC_BUFFER_READ` or `IPC_BUFFER_RW`; mapping with
  different rights while already mapped returns `BUSY`; repeated mapping
  with the same rights increments `map_refs`.
- `revoke()` unmaps, flushes TLB with `flush_tlb_range()`, and clears
  `rights`/`map_refs` while retaining the backing pages and VA reservation.
- `BUFFER_FREE` refuses if `map_refs > 1`; final destruction frees pages
  or DMA memory.

Virtual-window coordination:

- [`mmu.c`](../../kernel/kernel/src/mm/mmu.c) refactors
  `dl_window_alloc()` to use the new `dl_window_find()`. Lookup skips both
  used `dlopen` slots and ranges covered by `ipc_buffer_overlaps()`.
- `dl_window_protect()` and `dl_window_free()` also reject ranges that
  overlap IPC buffers/borrows.
- [`svc.c`](../../kernel/kernel/src/svc.c) rejects `SYS_MEM_MAP` and
  `SYS_MEM_UNMAP` ranges that overlap IPC reservations.
- `ipc_buffer_overlaps()` checks both `space->ipc_buffers` and
  `space->ipc_borrows`, including the full 64 KiB-aligned reservation even
  between unmap and remap.

This prevents legacy `dlopen`/`mmap` paths from corrupting managed IPC
buffers while sharing the same virtual address window.

### 35.5.3 Borrowing (loan) and ownership transfer

Borrowing flow:

1. `ipc_loan_begin()` validates the sender's handle, rights, exact one
   map reference, and that the user request buffer does not overlap the
   object being lent.
2. The owner's view is unmapped (`unmap_view()`), but the VA reservation
   and page tables are retained for restoration.
3. At receive, `ipc_loan_deliver()` maps the object into the receiver's
   address space as a read-only or read-write view (`map_peer()`), with
   peer borrow quotas.
4. `ipc_loan_end()` detaches the peer view, flushes TLB, restores the
   owner's original rights/mapping, and clears `owner`.

Variants:

- **Registered region loans** (`generation != 0`): delivery maps the
  region once, then reuses the mapping (`region_maps`, `region_reuses`);
  `inflight` tracks outstanding requests; disconnect revokes only when
  inflight drops to zero.
- **Move** (`ipc_move_deliver()`): checks receiver quota and VA, maps the
  object into the receiver with RW rights, moves the object link between
  space lists, assigns a new handle, and sets the old loan pointer to
  NULL. Failure before commit leaves the owner unchanged.
- **Shared pages** (`ipc_shared_new/free/map/unmap/detach/adopt/io`):
  pages backing POSIX queues/rings are detached from the sender's space,
  cleared in the tail, adopted by the receiver, and copy in/out through
  permanent kernel aliases without repeated TLB invalidations.

### 35.5.4 Registered regions

`REGION_REGISTER`:

- validates the handle, rights, alignment (page-aligned offset/length if
  provided, non-zero length), and that the buffer is not already owned or
  multiply mapped;
- increments a global `generation`, binds the object to the connection and
  owner space, records `region_first`/`region_size`, and returns
  `{handle, generation}`;
- limits: 16 regions / 16 MiB per space, `generation` cannot wrap.

`ipc_region_begin()` is called from `send_message()` for
`REGION_SUBMIT`/`REGION_CALL`: it validates the connection, generation,
rights, offset/length and `inflight` count, then records `*loan = o`
without mapping until delivery. `ipc_region_revoke()` marks all regions for
a connection closing; `ipc_region_matches()` lets connection teardown
cancel matching queued calls.

This enables long-lived zero-copy file/device paths (e.g. the original
branch's `sdfsd` region path) without remapping pages per request.

### 35.5.5 DMA pinning and quarantine

When `CAP_DMA` is held with `CAP_W`:

- `BUFFER_ALLOC_DMA` allocates contiguous non-cached DMA memory via
  `dma_alloc(IPC_DMA_OWNER, size)`.
- `BUFFER_PIN` requires RW mapping with `map_refs == 1`, calls
  `dma_pin()`, assigns a `pin` generation, and returns `ipc_dma_pin_t`
  (`id`, `generation`, `phys`, `size`).
- `DMA_BEGIN` verifies the pin generation/physical address, consumes the
  one-time device hold (`device_used`), enforces global 64 holds / 16 MiB,
  calls `dma_pin()` again, and marks `device_active`.
- `DMA_END` releases one hold and clears `device_active`.
- `BUFFER_UNPIN` is refused while `device_active`.
- If an object is destroyed while `device_active`, pages are counted as
  `quarantined` and `dma_free()` is not treated as proof that hardware
  stopped. They remain unavailable until reboot, preventing reuse during
  an in-flight DMA.
- `DMA_STATS` reports holds/bytes and quarantined counts.

This addresses a core safety problem in microkernel drivers: process death
does not imply device completion.

---

## 35.6 POSIX IPC kernel backend — `posix_ipc.c`

[`posix_ipc.c`](../../kernel/kernel/src/posix_ipc.c) (783 lines) is reached
through `EWOK_MB_POSIX` and is intentionally independent of libc errno/poll
ABI. It currently provides the kernel side only; the libc headers and
wrappers that expose `mq_*`, `aio_*`, `socketpair(AF_UNIX)` and
`ipc_wait_sources()` are not part of this branch.

### 35.6.1 Objects, handles and allocation

- `enum { MQ, STREAM, DGRAM }` identifies message queues, streams and
  datagrams.
- `object_t` holds state: refcounts, owner/peer links, name, permissions,
  queue head/tail, optional shared ring, pending connection list, AIO
  notification ref, accounting counters.
- `description_t` is per-open-file description state (`flags`, refs);
  `ref_t` links a description into a process address space with a handle id
  and optional ring view.
- `install()` assigns handles up to 192 per space; `px_clone()` copies
  descriptor references on fork; `px_cleanup()` releases handles on
  process exit/exec.
- Objects are global, at most 256; shared active data budget is 4 MiB
  globally and 2 MiB per UID; memory is charged in page-rounded units.

### 35.6.2 Message queues

- Names start with `/` and contain no further `/`; `PX_OPEN`, `PX_UNLINK`.
- Permission checking uses uid/gid/mode bits (`access_ok()`).
- `PX_SEND`/`PX_RECV` support priority ordering (0–32767) and FIFO within
  equal priority, message boundaries (`MQ`), blocking/non-blocking modes.
- Notification: `PX_ARM`, `PX_DISARM`, `PX_NOTIFIED` implement one-shot
  empty-to-nonempty notification (`mq_notify` kernel side).
- Shared message paths:
  - `PX_SHARED` stores a message in an `ipc_shared` page object;
  - `PX_MOVE` transfers an `ipc_buffer` object into the queue;
  - `PX_TAKE` adopts a shared page as a process buffer object.
- Ring/queue budgets are charged to the creator's UID; receiver buffering is
  charged to the endpoint owner as documented in the original design.

### 35.6.3 Local stream and datagram sockets

- `PX_SOCKET` / `PX_PAIR` create unbound or connected pairs; `PX_BIND`,
  `PX_LISTEN`, `PX_CONNECT`, `PX_ACCEPT`, `PX_SHUT`, `PX_NAME_LOCAL`,
  `PX_NAME_PEER` implement local stream/datagram semantics without
  `netd`.
- Listening backlog is capped at 32; pending children are linked from the
  listener and adopted by `ACCEPT`.
- Stream data uses an optional ring buffer:
  - starts at 16 KiB and is allocated lazily when a large write arrives;
  - grows x2 up to 64 KiB when saturated, and shrinks after four quiet
    writes at <= quarter window;
  - `PX_VIEW` maps a read-only view for zero-copy consuming; `PX_CONSUME`
    advances the cursor and validates the view/length;
  - `tune_ring()` only changes capacity when empty and no views exist.
- Datagram sends preserve message boundaries and `PX_PEEK`/truncation
  semantics; `PX_POLL` returns `PX_READ`/`PX_WRITE`/`PX_HUP` readiness.

### 35.6.4 Events, AIO and mixed waits

- POSIX operations call `mailbox_event()` with `PX_OBJECT` (stable object
  serial), `PX_AIO`, `PX_NODE`, `PX_PRESENT`, `PX_VIDEO` or `PX_HUP/WRITE`.
- `PX_PULSE` emits an event for a given type/id/mask, allowing userland
  AIO workers or device paths to wake waiters without polling.
- `subscribe()` (in `mailbox.c`) resolves `PX_OBJECT`/`PX_LISTENER` handles
  to object serials and verifies `PX_TICKET` ownership and
  `PX_ENDPOINT` ownership; it stores a copy of the key array for filtered
  wakeups.
- `WAIT_ANY` supports mixed ticket/endpoint waits; `WATCH` covers file/
  descriptor/event keys with an epoch value for missed-wakeup avoidance.
- AIO tickets are represented on the kernel side by event keys and
  `PX_PULSE` notifications; submitting and collecting AIO requests is the
  responsibility of the not-yet-migrated libc layer.

### 35.6.5 Quotas, auditing and cleanup

- `px_stats`/`snapshot()` report objects, handles, messages, live bytes,
  per-UID bytes, peak bytes, pool hits/misses/trims, grows/shrinks,
  subscriptions, delivered/filtered events and `audit_errors`.
- `snapshot()` recomputes accounting per object and compares it with the
  global totals; any mismatch increments `audit_errors`.
- `destroy()` signals `PX_HUP` to both ends, drops rings/messages, and
  recursively destroys pending accepted children.
- `release()` clears notifications and shared views, decrements refs and
  frees the description/object when the last reference disappears.
- `px_overlaps()` checks whether a virtual range overlaps any mapped ring
  view, so `sys_mem_map`/`unmap` cannot collide with POSIX ring mappings.

---

## 35.7 Scheduler, locking, IRQ and syscall integration

The new IPC paths reach into existing kernel files for capacity limits,
wakeups, scheduling, accounting, locking and architecture hooks.

### 35.7.1 `proc.h` and `ipc.h`: new state

[`kernel/proc.h`](../../kernel/kernel/include/kernel/proc.h) adds:

- `proc_space_t`:
  - `process_id` — a unique 64-bit identity captured at space creation;
    retained across threads/exec, renewed on fork even when a task slot or
    ASID is recycled;
  - `px_refs` — POSIX IPC handle list;
  - `region_maps`, `region_reuses` counters;
  - `ipc_buffers` and `ipc_borrows` lists.
- `proc_t`:
  - `mailbox_call mb_call` — per-task embedded synchronous call slot;
  - `mb_donors`, `mb_cpu_ticks`, `mb_start_ticks`, `mb_stamp`,
    `mb_credit`, `mb_priority`, `mb_quota`, `mb_period`, `mb_refill_at`,
    `mb_posted`, `mb_drained`, `mb_direction`, `mb_lent`, `mb_boosted`,
    `mb_urgent`, `mb_lock_wait`, `mb_wait`, `mb_live`, `mb_frame`.
- Prototypes for mailbox scheduling hooks (`proc_mailbox_runtime`,
  `proc_mailbox_remote`, `proc_mailbox_notify`,
  `proc_irq_pause_and_drain`, `proc_mailbox_load`, `proc_mailbox_pending`,
  `proc_mailbox_handoff`, `proc_budget_lock_wait`) and the inline
  `proc_process_id()` helper.

[`kernel/ipc.h`](../../kernel/kernel/include/kernel/ipc.h) adds
`client_process_id` to `ipc_task_t`: legacy server task accounting uses the
shared process identity, not just pid/uuid, so a thread teardown cannot
reset the per-process admission cap.

### 35.7.2 `ipc.c`: process-level admission and fairness

The changes in [`ipc.c`](../../kernel/kernel/src/ipc.c):

- `ipc_server_client_busy_locked()` now checks both per-thread ordering
  and a process-level in-flight cap (`IPC_CLIENT_PROC_INFLIGHT_MAX = 2`)
  using `client_process_id`. A multi-threaded client can no longer bypass
  the cap by using different uuids.
- The cap is applied during assignment, during waiter re-checks, and in the
  multi-task wake path.
- `proc_ipc_task_abort()` calls `proc_ipc_wakeup(serv_proc)` for
  non-`IPC_MULTI_CORE` servers so a sibling waiting on quota is woken when
  an aborted task frees capacity.
- `proc_ipc_wakeup()` skips waiters still blocked by the cap without
  consuming the wake budget or rotating the FIFO; it pops only eligible
  waiters.
- `ipc_pool_pick_idle_locked()` clears `idle_sec` when it actually selects
  a worker; `ipc_pool_bind_locked()` no longer does this for every bind.
- `proc_ipc_pool_park()` only calls `proc_ipc_wakeup()` if waiters exist.
- `proc_ipc_req()` stores `client_process_id`.

### 35.7.3 `proc.c`: mailbox-aware scheduler and accounting

Major additions in [`proc.c`](../../kernel/kernel/src/proc.c):

- **Mail inbox per core**: `_mail_inbox[core]` holds remote mailbox-woken
  tasks. It shares the same `ready_item` node with the normal ready queue,
  so removal/migration/destruction use existing unlink paths safely.
- **Budget accounting**:
  - `proc_account_running_until()` tracks `mb_cpu_ticks` from AArch64
    `CNTVCT` while not waiting on the kernel lock;
  - `proc_budget_lock_wait()` freezes donation time during kernel-lock
    waits while keeping ordinary utilization accounting live;
  - `proc_mailbox_runtime()` returns accumulated CPU ticks plus the active
    interval;
  - `mb_start_ticks` is reset on switch-in.
- **Wake batching**:
  - `proc_mailbox_remote()` queues the task into its core's inbox, cancels
    pending IPIs, and only sends an IPI when the inbox transitions from
    empty (or defers to an armed idle poll);
  - `drain_mailbox_locked()` moves inbox entries into the ready queue
    (head for urgent/boosted/funded tasks, tail otherwise) and updates
    aging state;
  - `proc_mailbox_notify()` uses remote batching for blocked remote tasks
    and local wakeup otherwise.
- **AArch64 register handoff and idle poll**:
  - `proc_mailbox_handoff()` marks the caller blocked and switches directly
    to the receiver;
  - `proc_block_by()` can directly switch to the sole ready peer for
    matching `WAIT`/`REG_RECV` frames under the held `proc_lock`;
  - `proc_irq_pause_and_drain()` pauses accounting and drains the inbox
    before the IRQ handler takes `kernel_lock`, returning whether the CPU
    was idle and safe for the local-timer path.
- **Scheduler fairness**:
  - `below_run_cap()` enforces `PROC_RUN_CAP = 2` per process across cores
    using `process_id`;
  - `proc_switch()` rechecks the cap at commit and selects another task if
    needed;
  - `funded_slice()` returns a preempted budget-funded task to the head of
    the ready queue within its remaining credit;
  - mailbox aging in `age_mailbox_locked()` (via `mailbox_age.h`) can
    promote the first mailbox waiter after 1 ms, with cooldown, lookahead 8
    and priority restrictions.
- **Priority inheritance and budget**:
  - `effective()`/`reprioritize()` derive the service thread's effective
    priority from its base priority and active synchronous donors;
  - `charge()` debits funded calls, `accept_call()`/`release_context()`
    attach/detach donors, `fund_call()` moves caller credit to the ticket;
  - `proc_ready_with_order()` uses boosted priority for timeslice refill
    and pushes funded/boosted tasks at wake, not repeatedly on expiry.
- **Correctness fixes**:
  - COW: `user_range_prepare()` validates the first actually requested
    byte (`page < ptr ? ptr : page`) before breaking COW on a writable ELF
    segment whose first page is unaligned;
  - `renew_priority_counter()` does not call `proc_ready()` for a task
    already linked in `_mail_inbox`, avoiding stealing the inbox node and
    sending a duplicate IPI;
  - `proc_account_pause_current()` and `proc_account_resume_current()` take
    `proc_lock` around accounting state updates.
- **Lifecycle hooks**:
  - `proc_terminate()` calls `mailbox_cleanup(proc, type == PROC)`;
  - `proc_exec`/`proc_load_elf()` calls `mailbox_cleanup(proc, true)` and
    `ipc_buffer_release_all(proc->space)` before replacing the image;
  - `proc_funeral()` releases IPC buffers on final space destruction;
  - `kfork_raw()` calls `px_clone()` after `proc_clone()`, cloning POSIX
    IPC descriptors for child processes;
  - `renew_kernel_tic()` calls `mailbox_tick()`.

### 35.7.4 `svc.c`: per-CPU counters, dispatch and fast path

[`svc.c`](../../kernel/kernel/src/svc.c) changes:

- Replaces the global `_svc_counter` and spinlock with
  `svc_counts[CPU_MAX_CORES]`, each row 64-byte aligned. Each CPU writes
  only its own cache line; `sys_get_sys_state()` aggregates rows and
  computes `svc_total` from the same copied samples.
- Dispatches `SYS_IPC_MSG` to `mailbox_syscall()`.
- On AArch64 SMP, tries `mailbox_try_shard()` before `kernel_lock()` for
  `REG_CALL`, `REG_REPLY`, `REG_REPLY_RECV`. If it returns true, the SVC
  returns without taking the global lock.
- If budget donation is active, `proc_budget_lock_wait(true/false)` brackets
  lock acquisition and records lock trace timing.
- After `kernel_unlock()`, calls `mailbox_arm_idle()`; if an expected
  mailbox turn is pending and the CPU is idle, calls `mailbox_poll_idle()`
  (up to 8 µs) and schedules if a post arrived.
- `sys_mem_map()` / `sys_mem_unmap()` reject ranges overlapping IPC
  buffers via `ipc_buffer_overlaps()`.

### 35.7.5 `system.c`: reader pinning

[`system.c`](../../kernel/kernel/src/system.c) adds, on AArch64:

```c
static struct { unsigned active; } __attribute__((aligned(64))) pins[CPU_MAX_CORES];

int kernel_try_pin(unsigned core) {
    if(core >= CPU_MAX_CORES || core >= _sys_info.cores ||
            __atomic_load_n(&_spin, __ATOMIC_RELAXED)) return 0;
    __atomic_store_n(&pins[core].active, 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if(!__atomic_load_n(&_spin, __ATOMIC_ACQUIRE)) return 1;
    kernel_unpin(core);
    return 0;
}
```

`kernel_lock()` after acquiring `_spin` waits for every other online CPU's
`pins[i].active` to clear (with `yield`). The pin is a **reader admission**
that lets the mailbox fast path access handle/tickets without the global
lock while ensuring no writer can destroy them concurrently. Pinned code
must not enter `kernel_lock()` (including through user faults), and the
acquire store/fence pairing guarantees either the writer sees the pin or
the reader sees the closed lock gate.

### 35.7.6 `irq.c`: local timer and idle handling

[`irq.c`](../../kernel/kernel/src/irq.c):

- Adds weak hooks `irq_local_timer_supported()`, `irq_idle_timer_ack()`,
  `irq_idle_timer_restore()`.
- `_irq_handler()` no longer calls `schedule()` a second time when
  `irq == IRQ_TIMER0` and `need_resched` is set; the timer handler already
  chose a task. This avoids rotating a freshly selected task back out
  before returning to user mode.
- `irq_handler()` calls `proc_irq_pause_and_drain()` before taking
  `kernel_lock`. On a secondary idle CPU with local timer support and no
  pending reschedule, it acknowledges the timer and issues EOI without the
  global lock; otherwise it restores the normal timer interval and runs the
  full handler under `kernel_lock`.

### 35.7.7 QEMU virt BSP hooks

[`porting.qemu/kernel/bsp/irq.c`](../../porting.qemu/kernel/bsp/irq.c)
returns true from `irq_local_timer_supported()` because GICv3 IAR/EOIR and
CNTV_TVAL are per-CPU.

[`porting.qemu/kernel/bsp/timer.c`](../../porting.qemu/kernel/bsp/timer.c)
implements:

- `irq_idle_timer_ack()`: for an idle CPU, set the timer interval to
  `min(interval * 8, 8 ms)` and mark `deferred[core]`;
- `irq_idle_timer_restore()`: write the original `_cntv_step` back on the
  next non-idle interrupt.

The main CPU keeps driving software deadlines at the normal rate; only
confirmed-idle secondary CPUs defer ticks, reducing timer IRQ and global
lock contention while IPIs still wake them immediately.

### 35.7.8 `mmu.c` and `svc.c` virtual-window changes

- `dl_window_alloc()` is refactored to call `dl_window_find()`; the finder
  skips `dl_slot_used` slots and ranges overlapping IPC buffers/borrows.
- `dl_window_protect()` / `dl_window_free()` reject overlapping ranges.
- `sys_mem_map()` / `sys_mem_unmap()` reject IPC overlaps.
- `proc_funeral()` / exec paths call `ipc_buffer_release_all()` before
  `dl_window_release()`.

---

## 35.8 Limits, failure semantics and compatibility

### 35.8.1 Resource limits at a glance

| Subsystem | Limit |
|---|---|
| Mailbox endpoints / connections | 64 global; 8 endpoints, 64 connections per space; queue 1–64 |
| Mailbox tickets | 16 per task, 512 global |
| Packet inline | 512 bytes |
| IPC buffers | 16 MiB/object, 64 objects/space, 64 MiB/space |
| Borrow quotas | 64 objects/64 MiB per receiver space |
| Regions | 16/space, 16 MiB/space |
| DMA | 64 holds, 16 MiB globally; CAP_DMA required |
| Shared transport pool | 512 KiB |
| POSIX queues | 64 messages × 8192 bytes, priority 0–32767, 256 objects global, 192 handles/space |
| POSIX data budget | 4 MiB global + 2 MiB/UID |
| Scheduler budget | quota 1–10000 µs; period at least max(quota, 1000) µs and at most 1,000,000,000 µs |

### 35.8.2 Error and ownership rules

- A handle only grants access within its owning address space; sending a
  numeric handle to another process does not transfer access. Cross-process
  access requires `LEND`, `MOVE` or `REGION` operations.
- Only the receiving task can reply/cancel a delivered packet or return a
  loan.
- A call cancelled before delivery leaves the FIFO order intact; a call
  cancelled after delivery can still have side effects.
- A timed-out request is not guaranteed not to have executed; callers that
  need exactly-once semantics must use application-level request IDs.
- Memory mappings are revoked on timeout/cancel/close/exit/exec; callers
  must not dereference a borrowed pointer after reply or cancellation.
- `IPC_MSG_SELF` rejects same-address-space synchronous calls to avoid
  deadlock.
- `IPC_MSG_BUSY` is returned from injection/legacy callback contexts where
  replacing the task wait state or blocking a borrowed context is unsafe.

### 35.8.3 Compatibility with existing EwokOS userland

- The old `proto_t` `ipc_call()` / `ipc_serv_run()` / `ipc_server` paths
  still exist and are used by the upstream userland in this branch.
- `SYS_IPC_MSG` is additive; `SYS_RESERVED1` kept its number and
  `SYS_CALL_NUM` is unchanged.
- Existing `dlopen` anonymous mappings continue to work; managed IPC
  buffers coexist with `DL_WINDOW` through overlap checks and ownership
  separation.
- The kernel builds for arm/riscv/x86 too; only the AArch64 SMP fast path
  and QEMU virt local-timer hooks are architecture-specific. Missing hooks
  fall back to the original timer and global-lock paths.
- Default scheduling priorities, process cap behavior for legacy IPC and
  IRQ paths remain compatible; mailbox-specific priority inheritance and
  budget only apply to new calls that use those features.

---

## 35.9 What was not migrated

This branch deliberately excludes everything not required to compile and
boot the kernel with its existing upstream userland. The following pieces
from `gaokun3-desktop-v0.1.0` belong to follow-up integration PRs.

### 35.9.1 libc / libewoksys wrappers and POSIX APIs

Not in this branch:

- `system/basic/libc/libewoksys/ewoksys/include/ewoksys/ipc_msg.h`
- `.../ewoksys/include/ewoksys/ipc_buffer.h`
- `.../ewoksys/include/ewoksys/posix_ipc.h`
- `.../ewoksys/include/ewoksys/ipc_router.h`
- `.../ewoksys/src/ipc_msg.c`, `ipc_buffer.c`, `posix_ipc.c`, `mqueue.c`,
  `aio.c`, `ipc_router.c`, `ipc_route_cost.h`
- libc headers and implementations for `mqueue.h`, `aio.h`, signal
  extensions, `poll()` mixed waits, `vfs.c`, `libgloss/syscalls.c`,
  `umask`, `sys/socket.h` (`AF_UNIX` additions), etc.

Effect without them: userland cannot call the new C APIs (`ipc_endpoint_*`,
`ipc_buffer_*`, `mq_*`, `aio_*`, `ipc_wait_sources`, router modes) until
those wrappers are ported. Kernel ABI headers are exported, so a follow-up
libc PR can implement them.

### 35.9.2 Drivers, routers and adaptive I/O

Not in this branch:

- `system/basic/sys/vfsd` changes (mixed waits, directory cooperative
  protocol, vfs descriptor registration)
- `system/basic/drivers/piped` ring/shared-pipe changes
- `system/network` (`netd`, socket library) changes for packet/retry and
  local socket integration
- `system/xwin/drivers/xserverd`, `system/xwin/libs/x`
  `PX_PRESENT`/`PX_VIDEO`/frame/router changes
- `porting.qemu/system/libs/arch_virt` changes (`virtio.c`,
  `framebuffer.c`, `fw_cfg.c`, `sd.c`, Makefile trace switch, tests)
- media/camera/USB/block device router integration

These drivers provide the actual device-side peers for region/packet/ring
paths. Without them, the kernel backends can be exercised only by new
custom userland clients or future tests.

### 35.9.3 Tests, benchmarks and tools

Not in this branch:

- `porting.qemu/test_ipc_router.py`, `test_ipc_budget.c`,
  `test_ipc_tail_analysis.py`, `analyze_ipc_tail.py`
- `system/basic/bin/test/{msgtest,buftest,lendtest,movetest,posixtest,routecheck,ipcstat,ipcstress,ipcbench,fastbench,msgcontract,memcontract,regiontest,tailprobe,...}`
- `tools/ipc_baseline.py`, `tools/ipc_regression.py`,
  `tools/test_ipc_regression.py`, `tools/tests/*ipc*`, `repro/*`
- the QEMU matrix harness (`test_ipc_router.py --matrix`) and board
  baseline tooling

### 35.9.4 Documentation and submodules

Not in this branch:

- the 700+ lines of new IPC documentation appended to
  `docs/wiki/09-ipc.zh.md` in v0.1.0 (this chapter is the kernel-branch
  explanation instead)
- `hardwares` and `projects` submodule pointer updates and their board code
- `porting.qemu/system/libs/arch_virt/Makefile` dependency on libc
  headers, which must be migrated with the corresponding libc/router work
- hardware-specific DMA/IOMMU, camera, network, audio and display changes

### 35.9.5 Later kernel work outside v0.1.0

The branch also does not include the later `gaokun3-desktop-v0.2.0` kernel
changes (`secure_random.h`, `core_window.h`, RNDR syscalls in `syscalls.h`
and `svc.c`), because the requested source is specifically
`gaokun3-desktop-v0.1.0`.

### 35.9.6 Summary of what works now

| Capability | In this branch |
|---|---|
| Kernel builds for AArch64 QEMU virt | Yes — `mailbox.o`, `ipc_buffer.o`, `posix_ipc.o` linked |
| Existing upstream userland boots | Yes — legacy IPC ABI preserved; smoke boot with NSH image passed |
| Legacy `proto_t` IPC | Yes — unchanged |
| New mailbox/ABI exercises | Available to kernel/custom syscall clients; no libc wrappers yet |
| POSIX mqueue/socket/AIO user API | Kernel backend present; libc wrappers absent |
| IPC router / adaptive I/O / device integration | Not in this branch |
| Kernel unit/matrix tests from v0.1.0 | Not in this branch |

---

## 35.10 Build and verification

### 35.10.1 Build the kernel

```sh
export PATH="<path-to-aarch64-none-elf-toolchain>/bin:$PATH"
make -C porting.qemu/kernel ARCH=aarch64 PAGE_SIZE=16k QEMU_MEM=1024 -j4
```

Result:

```text
porting.qemu/kernel/kernel8.elf
porting.qemu/kernel/kernel8.img
```

The link line includes `mm/ipc_buffer.o`, `posix_ipc.o` and `mailbox.o`.

### 35.10.2 Boot verification

The branch was tested by booting the new kernel together with an existing
NSH userland image (from the separate `feature/nsh` work, which exercises
`SYS_IPC_MSG` packets and `IPC_IO_FRAME` presentation). The image is not
part of this branch; it is used only as a userland client for boot/IPC
verification.

Both presentation modes passed:

- asynchronous presentation: `NSH_SMOKE_OK`, `present=async`,
  `IPC_IO_FRAME=1`, `audit_errors=0`;
- keyed presentation (`fps_async=0`): `present=keyed`,
  `KERNEL_NSH_SYNC_OK`.

Kernel counters observed in the guest:

```text
packets since boot
submitted 1435 received 1435 replies 1435 loans 406 timeouts 0 wait sleeps 34
ipcstat: ... audit_errors=0
```

This confirms that the new kernel boots under QEMU virt (4-core TCG) and
that mailbox, packet, loan, wait/wakeup, event notification and
`IPC_IO_FRAME` paths operate with the new ABI.

### 35.10.3 What this verification does not prove

- The full v0.1.0 userland and IPC matrix (`test_ipc_router.py --matrix`,
  `msgtest`, `lendtest`, `movetest`, `posixtest`, `ipcstress`, etc.) is
  not in this branch and was not run.
- Base upstream userland with this kernel is expected to boot because
  legacy IPC is untouched, but only the NSH-rootfs smoke combination was
  executed in this work.
- Real hardware (raspi5/other boards) and platform DMA/IOMMU behavior were
  not tested.

---

## 35.11 Summary

The `feature/kernel` branch is a clean, kernel-only extraction of the
`gaokun3-desktop-v0.1.0` IPC overhaul:

- a new additive `SYS_IPC_MSG` ABI with bounded mailboxes, tickets,
  deadlines, cancellation, wait sets/watch events, packet services,
  capability grants and memory ownership operations;
- managed page-backed IPC memory with borrow/loan, move, registered
  regions, DMA pinning/quarantine and a shared transport page pool;
- a kernel POSIX IPC backend for message queues, local stream/datagram
  sockets, shared/ring buffering, AIO events and audit stats;
- scheduler and locking changes for process-wide admission fairness, direct
  AArch64 register rendezvous, reader pinning, batched inbox wakeups,
  priority inheritance, CPU budget donation, per-CPU syscall accounting,
  idle local timer handling and several correctness fixes;
- QEMU virt BSP hooks that enable the local timer fast path and idle
  tick backoff.

The old IPC model remains intact. The missing libc wrappers, routers,
drivers, tests and documentation are explicitly left for follow-up PRs and
are listed in Section 35.9. For the background model, read
[Chapter 09 IPC](09-ipc.md); for capability details, read
[Chapter 21](21-capability.md); for virtual-window details, read
[Chapter 25](25-dlopen.md); and for the RCU/lifetime model used by retired
tasks, read [Chapter 33](33-rcu.md).
