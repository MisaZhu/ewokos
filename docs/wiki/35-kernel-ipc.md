# 35 Kernel IPC Extensions: Mailboxes, Managed Memory, POSIX IPC and Scheduler Integration

> Language: **English** | [中文](35-kernel-ipc.zh.md)
>
> Goal: document the `feature/kernel` branch, which migrates the complete
> IPC work from `gaokun3-desktop-v0.1.0` onto upstream `master`: the kernel
> ABI and implementation, the companion libc/POSIX APIs, the adaptive IPC
> router and driver integration, the regression tests/benchmarks/tools and
> the project documentation. This chapter explains the purpose and effect
> of every modified or added file, how the pieces interact, the applicable
> limits and invariants, the build and QEMU verification results, and the
> remaining exclusions that are not part of the IPC work.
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
| Companion libc/POSIX APIs | [`ipc_msg.h`](../../system/basic/libc/libewoksys/ewoksys/include/ewoksys/ipc_msg.h), [`ipc_buffer.h`](../../system/basic/libc/libewoksys/ewoksys/include/ewoksys/ipc_buffer.h), [`ipc_router.h`](../../system/basic/libc/libewoksys/ewoksys/include/ewoksys/ipc_router.h), [`posix_ipc.h`](../../system/basic/libc/libewoksys/ewoksys/include/ewoksys/posix_ipc.h), [`mqueue.h`](../../system/basic/libc/libewoksys/include/mqueue.h), [`aio.h`](../../system/basic/libc/libewoksys/include/aio.h) |
| Companion router/driver integration | [`vfsd/`](../../system/basic/sys/vfsd/), [`sdfsd.c`](../../system/basic/sys/rootfs/sdfsd.c), [`socket/`](../../system/network/libs/socket/), [`netd/`](../../system/network/drivers/netd/), [`xserverd/`](../../system/xwin/drivers/xserverd/), [`xwin.c`](../../system/xwin/libs/x/src/xwin.c), [`usbhostd.c`](../../system/gui/drivers/usbhostd/usbhostd.c), [`arch_virt/`](../../porting.qemu/system/libs/arch_virt/) |
| Companion tests, benchmarks and tools | [`test_ipc_router.py`](../../porting.qemu/test_ipc_router.py), [`system/basic/bin/test/`](../../system/basic/bin/test/), [`tools/tests/`](../../tools/tests/), [`tools/test_ipc_regression.py`](../../tools/test_ipc_regression.py) |
| Extended IPC documentation | [`docs/wiki/09-ipc.zh.md`](09-ipc.zh.md) (sections 9.11–9.25) |
| Background chapters | [09 IPC](09-ipc.md), [21 Capability](21-capability.md), [25 Runtime Dynamic Loading](25-dlopen.md), [33 RCU](33-rcu.md) |

---

## 35.1 Scope and migration summary

`feature/kernel` is based directly on upstream `master` (`6ef14ff4c`) and
contains the full IPC change set from `gaokun3-desktop-v0.1.0`. The work was
migrated in reviewable groups:

```text
f0b58c295 qemu: enable virt local timer hooks for idle IPC scheduling
a6ca96bef kernel: migrate IPC mailbox, memory objects and POSIX IPC from v0.1.0
          + companion commits: libc/POSIX APIs, router/driver integration,
            tests/benchmarks/tools and documentation
```

The two kernel commits carry **29 files: 4552 insertions, 204 deletions**
(26 files under `kernel/`, the two-line kernel-header export update in
`system/platform/make.inc`, and 2 QEMU virt BSP files). The kernel files are
byte-for-byte identical to their `gaokun3-desktop-v0.1.0` final versions:

```sh
git diff gaokun3-desktop-v0.1.0..feature/kernel -- \
  kernel porting.qemu/kernel/bsp system/platform/make.inc
# empty
```

The companion migration adds **93 files** covering the userland C/POSIX
APIs, adaptive IPC router, device/service integration, QEMU tests,
benchmarks/tools and the extended IPC documentation.

### How the companion content was isolated

The core IPC series in `gaokun3-desktop-v0.1.0` was originally developed on
an earlier base (`efe95a954`), before the branch merged upstream `master`
(`52beaa4fe`, included in this branch's `6ef14ff4c` base). To preserve the
IPC changes without pulling unrelated desktop, NSH, txiki.js or Gaokun3
work, the companion files were built by:

1. three-way merging the core IPC series (`efe95a954..3db371a8c`) onto the
   upstream-master base for each touched file (shared files keep their
   upstream-master changes plus only the IPC hunks);
2. overlaying the later IPC-only integration commits (IPC 14/15, Region,
   adaptive routing, local queue, remote-tail and their tests/tools);
3. resolving four small merge intersections in `system/basic/bin/test/Makefile`,
   `vfsd.c`, `sdfsd.c` and `usbhostd.c` by keeping upstream-master code and
   adding only the IPC integration.

### What is in this branch

| Layer | Included | Purpose |
|---|---|---|
| Kernel ABI headers | `ipc_msg.h`, `posix_ipc.h`, `syscalls.h`, `kernel/*.h`, `mm/ipc_buffer.h` | Stable wire ABI and internal prototypes |
| Kernel implementations | `mailbox.c`, `ipc_buffer.c`, `posix_ipc.c` | Mailboxes/packets/capabilities, managed memory, POSIX IPC backend |
| Kernel integrations | `ipc.c`, `proc.c`, `svc.c`, `irq.c`, `system.c`, `mm/mmu.c` | Scheduling, locking, syscall dispatch, IRQ/syscall accounting, virtual-window isolation |
| Kernel build plumbing | `kernel/platform/*/make.rule`, `system/platform/make.inc` | Compile/link the new kernel objects and export headers |
| QEMU virt BSP hooks | `porting.qemu/kernel/bsp/{irq,timer}.c` | Local timer support and idle timer backoff |
| Userland libc/POSIX API | `ewoksys/include/ewoksys/{ipc_msg,ipc_buffer,ipc_router,posix_ipc}.h`, `ewoksys/src/{ipc_msg,ipc_buffer,ipc_router,posix_ipc,mqueue,aio}.c`, `mqueue.h`, `aio.h`, `poll.c`, `vfs.c`, `vdevice.c`, `devcmd.c`, `libgloss/syscalls.c` | C wrappers for the new kernel ABI, POSIX message queues/AIO/local sockets/waits, adaptive I/O routing |
| Device/router integration | `vfsd`, `sdfsd`, `piped`, `ramfsd`, `usbfat32fsd`, `usbhostd`, `netd`, `socket`, `graph_png.c`, `arch_virt/{virtio,sd,Makefile}`, `snd.c`, `xserverd`, `xwin` | Real service peers for packet, loan, region, ring, AIO, frame and device I/O paths |
| Tests, benchmarks, tools | `porting.qemu/test_ipc_router.py`, `system/basic/bin/test/*`, `tools/tests/*` | Guest matrix and host coverage for mailbox, buffers, POSIX IPC, router, scheduling and accounting |
| Documentation | `docs/wiki/09-ipc.zh.md` sections 9.11–9.25 plus this bilingual chapter | Full API/behavior guide and kernel-branch analysis |

### Remaining exclusions (not IPC work)

- Unrelated `gaokun3-desktop-v0.1.0` features: desktop/NSH/txiki.js/JSC/
  QuickJS/Gomoku work and Gaokun3 board drivers are not part of this
  branch.
- `hardwares` and `projects` submodule pointer updates are board/app
  dependency changes, not IPC companion code; the `projects` submodule stays
  at upstream `28d2ea54` (the theme/asset files it provides are only needed
  when building the full X desktop).
- The two `dev-docs/` notes tracked temporarily by v0.1.0 were removed by an
  unrelated chore commit and are not added.
- Later `gaokun3-desktop-v0.2.0` kernel work (`secure_random.h`,
  `core_window.h`, RNDR syscalls) is outside the requested source branch.
- Real hardware/board verification was not performed here; QEMU virt is the
  verified target.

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

## 35.9 Companion content migrated in this branch

The following companion layers make the kernel ABI usable end to end and
are now part of `feature/kernel`.

### 35.9.1 libc / libewoksys APIs and POSIX layer

- **[`ipc_msg.h`](../../system/basic/libc/libewoksys/ewoksys/include/ewoksys/ipc_msg.h) / `ipc_msg.c`**: userland wrappers for endpoint create/publish/connect, scalar send/call/fast-call, async/timed calls, wait/try-wait/cancel, reply/reply-receive, lend/borrow/return, move, capability grant, packet advertise/resolve/submit/receive/reply/reply-receive/wait/cancel-pending, wait-any, server bind/follow/adaptive, budget/periodic budget and scheduler/fast/core statistics. It also implements the AArch64 register fast call (`ipc_fast_call`) and the loan/packet view helpers.
- **[`ipc_buffer.h`](../../system/basic/libc/libewoksys/ewoksys/include/ewoksys/ipc_buffer.h) / `ipc_buffer.c`**: managed buffer alloc/map/unmap/free/info, region register/range register/unregister/submit/call/stats and DMA alloc/pin/unpin/begin/end/stats wrappers.
- **[`posix_ipc.h`](../../system/basic/libc/libewoksys/ewoksys/include/ewoksys/posix_ipc.h) / `posix_ipc.c`, [`mqueue.h`](../../system/basic/libc/libewoksys/include/mqueue.h)/`mqueue.c`, [`aio.h`](../../system/basic/libc/libewoksys/include/aio.h)/`aio.c`**: POSIX `mq_*` message queues, `aio_*`/`lio_listio` asynchronous file I/O worker and requests, `ipc_wait_sources()` mixed waits (FD/queue/ticket/endpoint/AIO), `ipc_transport_stats/trim`, `ipc_mq_move/take`, `ipc_stream_view/consume`, and `PX_*` event/epoch helpers. `signal.h` adds `sigevent`/`sigval`/`SIGEV_*`; `umask.c` supplies queue permission masks; `poll.c` adds the mixed source path; `libgloss/syscalls.c` wires the syscall stubs.
- **[`ipc_router.h`](../../system/basic/libc/libewoksys/ewoksys/include/ewoksys/ipc_router.h) / `ipc_router.c` + [`ipc_route_cost.h`](../../system/basic/libc/libewoksys/ewoksys/src/ipc_route_cost.h)**: adaptive I/O router with `AUTO`/`LEGACY`/`PACKET`/`REGION` modes, route selection among protocol/SHM/DMA/inline/borrow/ring/region, per-service capability negotiation, cost sampling/fallback, registered staging reuse, `io_alloc`/`io_free` exclusive buffer pool and `ipc_router_begin/finish/io` submission APIs.
- **`vfs.c`, `vdevice.c`, `devcmd.c`, `vdevice.h`**: local POSIX descriptor integration (`px_local`, `px_duplicate`, `px_io`, `px_flags`, `px_forget`, `px_node`), `px_signal` node/read/write wakeups, cooperative `vfs_kids` listing over `IPC_IO_LIST`, device-router registration (`device_enable_router`, `device_route_queries`, `device_route_serial`, `device_route_adaptive`, `device_route_lock/unlock`) and device packet helpers. `usb_uvc.h` adds the UVC frame notification sequence/magic used by the keyed frame path.

### 35.9.2 Drivers, services and adaptive router integration

| Component | Migrated IPC work |
|---|---|
| [`system/basic/sys/vfsd/`](../../system/basic/sys/vfsd/) | Packet-based directory listing endpoint (`ipc_endpoint_create` + `ipc_advertise` + `list_loop`), `vfs_authorized_kids()`, `packet_kids()` with wait-set/deadline/overflow fallback to legacy, `px_signal(PX_NODE, ...)` wakeups in `waitq.c`, router-aware async driver flow |
| [`system/basic/sys/rootfs/sdfsd.c`](../../system/basic/sys/rootfs/sdfsd.c) | `device_route_adaptive()` + `device_enable_router(IPC_SERVICE_REGION | IPC_IO_READ | IPC_IO_STAGE | IPC_IO_KIDS | IPC_IO_INLINE | IPC_IO_BORROW | WRITE)`, packet block I/O path in `usb_msc_io()` |
| `piped`, `ramfsd`, `usbfat32fsd`, `netd`, `socket` | shared pipe notifications (`px_signal`), block/network router hooks, `AF_UNIX` local socket / `mqueue` / AIO syscalls in `socket.c`, `socket.h`, `un.h`, plus `servicecheck`/`unixsocktest` userspace tools |
| [`system/gui/drivers/usbhostd/usbhostd.c`](../../system/gui/drivers/usbhostd/usbhostd.c) | `device_route_queries`, `device_route_router` features for UVC/USB block I/O and block read/write callbacks |
| [`graph_png.c`](../../system/gui/libs/graph/src/graph_png.c) | Reusable `io_alloc` input buffer for PNG decoding through the router pool |
| [`porting.qemu/system/libs/arch_virt/`](../../porting.qemu/system/libs/arch_virt/) | `virtio.c`: pinned DMA queue/payload lifetime and reset quarantine; `sd.c`: block path integration; `Makefile`: `ipc_msg.h` dependency/copy rule for direct libc builds |
| [`porting.qemu/system/drivers/snd/snd.c`](../../porting.qemu/system/drivers/snd/snd.c), [`system/basic/libs/sd/src/sd.c`](../../system/basic/libs/sd/src/sd.c), [`system/basic/sys/init/readfs.c`](../../system/basic/sys/init/readfs.c) | Stream/block device and bootstrap read-path hooks needed by the router/DMA paths |
| [`xserverd.c`](../../system/xwin/drivers/xserverd/xserverd.c), [`xwin.c`](../../system/xwin/drivers/xserverd/xwin.c), [`xwin.c`](../../system/xwin/libs/x/src/xwin.c), [`x/xcntl.h`](../../system/xwin/libs/x/include/x/xcntl.h), `x.json` | X server `device_route_queries` for event/pointer queries and `IPC_IO_QUERY | IPC_IO_FRAME`, `PX_PRESENT` notifications, frame/update_requested flags and `multi_task: 1` configuration |
| `system/network/drivers/netd/{netd,task}.c` | Socket/retry integration for UDP/TCP device paths |

### 35.9.3 Tests, benchmarks and tools

- **QEMU integration harness**: [`porting.qemu/test_ipc_router.py`](../../porting.qemu/test_ipc_router.py) builds disposable ext3 images and runs the full guest test suite across page sizes and core counts. Its `--matrix` mode rebuilds the kernel for 4 KiB, 64 KiB and 16 KiB page configurations; `--bench-runs`/`--host-stats` support repeated timing and host scheduling observation. [`analyze_ipc_tail.py`](../../porting.qemu/analyze_ipc_tail.py), [`analyze_tailprobe.py`](../../porting.qemu/analyze_tailprobe.py), [`test_ipc_tail_analysis.py`](../../porting.qemu/test_ipc_tail_analysis.py) and [`test_tailprobe.py`](../../porting.qemu/test_tailprobe.py) provide tail/probe analysis.
- **Guest tests** under [`system/basic/bin/test/`](../../system/basic/bin/test/): `msgtest` (mailbox/tickets/cancel/close/exit), `buftest` (buffer quotas/lifecycle), `lendtest` (borrow/return), `movetest` (ownership/capability transfer), `regiontest` (region lifecycle/DMA quarantine), `posixtest` (mqueue/AIO/adaptive), `routecheck` (router modes/fallback/Region), `servicecheck` (packet service), `unixsocktest` (local socket ring/backpressure), `ipcstress` (MPMC/selective waits/accounting), `fastbench` (AArch64 rendezvous/budget), `ipcbench` (file read routes), `ipcstat` (kernel stats/audit), `corecontract`/`msgcontract`/`memcontract` (contract checks) and `tailprobe`.
- **Host tests/tools** under [`tools/`](../../tools/): `tools/ipc_baseline.py`, `tools/ipc_regression.py`, `tools/test_ipc_regression.py`, `tools/tests/test_ipc_legacy.py`, `test_ipc_run_cap.py`, `test_ipc_shard_pin.py`, `test_ipc_mailbox_age.c`, `test_ipc_route_cost.c`, `test_mailbox_region.c`, `schedprobe.c`, `ipc_legacy_host.h`, `repro/*`; `porting.qemu/test_ipc_budget.c` checks sub-microsecond budget arithmetic.

### 35.9.4 Documentation

[`docs/wiki/09-ipc.zh.md`](09-ipc.zh.md) now includes sections 9.11–9.25, documenting mailbox transactions, async tickets/deadlines/cancellation, IPC memory objects, borrowing, move/capability transfer, adaptive routing, POSIX IPC, page pooling, system-service integration, the AArch64 fast path, scheduling/budgets, sharding/locking, registered memory/DMA and verification commands. This chapter (35) provides the English/Chinese kernel-branch analysis and file-by-file map.

### 35.9.5 Remaining exclusions and limits

- Unrelated v0.1.0 features (desktop UI, NSH, JSC/QuickJS/txiki.js, Gomoku,
  Gaokun3 hardware drivers) and `hardwares`/`projects` submodule pointer
  updates are not part of this IPC branch.
- The temporary `dev-docs/` notes were removed by an unrelated v0.1.0 chore
  commit and are not added.
- Later `gaokun3-desktop-v0.2.0` kernel changes (`secure_random.h`,
  `core_window.h`, RNDR syscalls) are outside the requested v0.1.0 source.
- Real-hardware board runs were not performed. The host tests and QEMU
  matrix verify the kernel/API/router behavior; vendor-specific DMA/IOMMU,
  camera, audio, network and display hardware paths still require board
  validation.

### 35.9.6 Capability summary

| Capability | Status in this branch |
|---|---|
| Kernel builds for AArch64 QEMU virt | Yes — `mailbox.o`, `ipc_buffer.o`, `posix_ipc.o` linked |
| Basic userland build (`make -C porting.qemu/system basic`) | Yes |
| Full X userland build (`make -C porting.qemu/system x`) | Yes (with the recorded upstream `projects` submodule checked out) |
| Legacy `proto_t` IPC | Preserved |
| New mailbox/ABI and libc wrappers | Available (`ipc_msg.h`, `ipc_buffer.h`, `posix_ipc.h`, `ipc_router.h`) |
| POSIX mqueue/socket/AIO APIs | Available through libc, built on the kernel backend |
| Adaptive IPC router and driver integration | Migrated for basic, network, USB, storage, sound, display/X and QEMU virtio paths |
| IPC regression matrix (4k/64k/16k, 1/4 cores) | Passed — all guest tests PASS and `audit_errors=0` |
| Kernel/headers host tests | Passed |
| Real hardware validation | Not performed in this branch |

---

## 35.10 Build and verification

### 35.10.1 Build the kernel

```sh
export PATH="<path-to-aarch64-none-elf-toolchain>/bin:$PATH"
make -C porting.qemu/kernel ARCH=aarch64 PAGE_SIZE=16k QEMU_MEM=1024 -j4
```

Result: `porting.qemu/kernel/kernel8.elf` and `kernel8.img`, linking
`mm/ipc_buffer.o`, `posix_ipc.o` and `mailbox.o`.

### 35.10.2 Build basic and full X userland

```sh
# Basic rootfs for the IPC guest matrix (use a serial build for a fresh SDK)
make -C porting.qemu/system basic -j1

# Socket local-IPC test binaries built by the matrix harness
make -C system/network/libs/socket ARCH=aarch64 HW=virt \
  aarch64/unixsocktest aarch64/servicecheck

# Full desktop build (requires projects submodule checked out at its recorded commit)
make -C porting.qemu/system x -j6
```

Both `basic` and `x` builds completed successfully. The full X build was
verified after initializing the recorded `projects` submodule at
`28d2ea54` (no submodule pointer change is made by this branch).

### 35.10.3 QEMU IPC regression matrix

```sh
python3 -B porting.qemu/test_ipc_router.py --matrix
```

Passed on all four configurations:

- 4 KiB pages, 4 cores;
- 64 KiB pages, 4 cores;
- 16 KiB pages, 1 core;
- 16 KiB pages, 4 cores.

Every configuration reported PASS for `servicecheck`, `fastbench`,
`unixsocktest`, `posixtest`, `ipcstress`, `routecheck`, `ipcbench`,
`msgtest`, `lendtest`, `movetest`, `regiontest`, `corecontract`,
`msgcontract` and `memcontract`, with final audit
`objects=0 handles=0 queued=0 live=0 uid=0 ... audit_errors=0` and the
per-core shard counters active on 4-core runs.

### 35.10.4 Host-side checks

Passed in this branch:

```sh
python3 -I tools/test_ipc_regression.py          # 2 tests OK
python3 porting.qemu/test_ipc_tail_analysis.py   # 5 tests OK
cc -std=c99 -Wall -Wextra -Werror -Ikernel/kernel/include/kernel \
   porting.qemu/test_ipc_budget.c -o /tmp/test_ipc_budget && /tmp/test_ipc_budget
python3 tools/tests/test_ipc_legacy.py           # PASS lines, rc=0
python3 tools/tests/test_ipc_run_cap.py          # PASS, rc=0
python3 tools/tests/test_ipc_shard_pin.py        # PASS, rc=0
```

The C header tests `tools/tests/test_ipc_mailbox_age.c`,
`test_ipc_route_cost.c` and `test_mailbox_region.c` also compile and exit 0.
Earlier NSH smoke verification (async and keyed presentation) also passed
with this kernel.

### 35.10.5 What remains unverified

- Real hardware (raspi5/Gaokun3/other boards), platform-specific DMA/IOMMU
  paths, camera/audio/network hardware behavior and board P99 baselines.
- Non-AArch64 architecture builds (the new objects have portable fallbacks,
  but only AArch64 QEMU virt was built and tested here).
- Full desktop/NSH/txiki workloads are not part of this branch's scope and
  were not re-run as IPC tests.

---

## 35.11 Summary

The `feature/kernel` branch now carries the complete `gaokun3-desktop-v0.1.0`
IPC change set in a clean, reviewable form:

- a new additive `SYS_IPC_MSG` ABI with bounded mailboxes, tickets,
  deadlines, cancellation, wait sets/watch events, packet services,
  capability grants and memory ownership operations;
- managed page-backed IPC memory with borrow/loan, move, registered
  regions, DMA pinning/quarantine and a shared transport page pool;
- a kernel POSIX IPC backend plus userland POSIX mqueue/AIO/local-socket
  and mixed-wait APIs;
- the adaptive IPC router and real service/driver integration (`vfsd`,
  `sdfsd`, `netd`/socket, USB/storage, sound, X/display and QEMU virtio);
- scheduler and locking changes for process-wide admission fairness, direct
  AArch64 register rendezvous, reader pinning, batched inbox wakeups,
  priority inheritance, CPU budget donation, per-CPU syscall accounting,
  idle local timer handling and several correctness fixes;
- QEMU virt BSP hooks and the full guest/host test, benchmark and tool
  suite;
- extended IPC documentation (chapter 09) and this bilingual chapter.

The legacy `proto_t` IPC model remains intact. The branch passes the full
QEMU IPC matrix across page sizes and core counts, plus host-side tests; the
remaining exclusions are limited to unrelated features, submodule pointers,
later v0.2.0 kernel work and real-hardware validation. For the user API
details, read [09 IPC](09-ipc.md) and its Chinese extended sections; for
capability details, read [Chapter 21](21-capability.md); for virtual-window
details, read [Chapter 25](25-dlopen.md); and for the RCU/lifetime model used
by retired tasks, read [Chapter 33](33-rcu.md).
