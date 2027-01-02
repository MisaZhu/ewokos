# 36 Trace: tracefs, Kernel Scheduling Events and User Markers

> Language: **English** | [中文](36-trace.zh.md)
>
> Goal of this chapter: understand the EwokOS trace capability (ported in
> spirit from the TranquilOS trace feature), the Linux-style tracefs files it
> exposes at `/sys/kernel/tracing`, and how to export ftrace text that
> Perfetto can open.

## 36.1 User interface: tracefs at /sys/kernel/tracing

[system/basic/drivers/tracefsd](../../system/basic/drivers/tracefsd) is a
vdevice driver.  `/sbin/init` starts it for every boot profile (basic / gui /
xwin) before running `/etc/init*.rd` when `/drivers/tracefsd` exists and
`/sys/kernel/tracing/tracing_on` is not already mounted.  It can also be
started explicitly as `/drivers/tracefsd /sys/kernel/tracing` (or another
mount point).

It exposes a standard ftrace-text view of the kernel trace ring:

| File | Behaviour |
| --- | --- |
| `trace_marker` | write raw marker text (e.g. `echo hello > trace_marker`, or `B\|pid\|name` / `E\|pid` as atrace does) |
| `trace` | read a non-consuming snapshot with the ftrace header; any write clears the buffer |
| `trace_pipe` | consuming streaming read; blocks while empty (like a pipe) |
| `tracing_on` | `1`/`0`; while on, user markers are recorded and enabled sched events are captured |
| `events/sched/enable` | `1`/`0` for `sched_switch`, `sched_wakeup`, `sched_waking` (all three share one mask bit) |
| `events/sched/sched_switch/enable` | per-event enable names accepted for compatibility (same sched bit) |
| `events/sched/sched_wakeup/enable`, `sched_waking/enable` | same sched bit |
| `events/enable` | alias of the sched event enable |
| `set_event` | `sched:sched_switch` / `sched:*` etc. enables sched; `none` disables it; reading lists enabled events |
| `current_tracer` | `nop` (only tracer supported) |
| `available_tracers` | `nop` |
| `trace_clock` | `mono` (monotonic since boot) |
| `buffer_size_kb` | usable kernel ring size (read-only) |

Typical Linux-style use:

```sh
echo 1 > /sys/kernel/tracing/events/sched/enable
echo 1 > /sys/kernel/tracing/tracing_on
echo hello > /sys/kernel/tracing/trace_marker
# ... workload ...
echo 0 > /sys/kernel/tracing/tracing_on
cat /sys/kernel/tracing/trace
head -n 3 /sys/kernel/tracing/trace_pipe
```

`tracing_on` controls user markers; the `events/sched` files control scheduler
events.  `echo > trace` clears the snapshot.  The same daemon can be mounted at
`/sys/kernel/debug/tracing` by changing the boot line (`tracefsd [mount-point]`
uses the path passed as its first argument); there is no separate debugfs in
EwokOS.  The `trace` CLI accepts both mount locations.

## 36.2 What is recorded

Two categories (mask bits in the kernel ring):

| Mask | Value | Records |
| --- | --- | --- |
| `TRACE_MASK_USER` | `1` | `tracing_mark_write: B\|pid\|name` / `E\|pid` user markers, plus raw `trace_marker` text |
| `TRACE_MASK_SCHED` | `2` | `sched_switch`, `sched_waking`, `sched_wakeup` |

`# trace_session_start` is appended when the capture mask changes from 0 to
non-zero.  Each line starts with the usual ftrace prefix:

```
trace-54 (54) [001] ...1 10.245013000: tracing_mark_write: B|54|trace.record
trace-54 (54) [001] ...1 10.245013000: sched_switch: prev_comm=trace prev_pid=54 prev_prio=0 prev_state=S ==> next_comm=idle next_pid=0 next_prio=0 prev_queued=0 prev_sctx_state=2
idle-0 (0) [000] ...1 10.246368000: sched_waking: comm=ttyd pid=28 prio=0 target_cpu=002 target_queued=1
```

The scheduler hooks run from `proc_switch()` and the single wakeup enqueue
point `proc_ready_with_order()`; no tracing work is formatted while the mask
is off (the fast path is one lock-free 32-bit mask read).

## 36.3 How tracefsd and the kernel interact

Source of the kernel side: [kernel/kernel/src/trace.c](../../kernel/kernel/src/trace.c),
headers [kernel/kernel/include/trace_ring.h](../../kernel/kernel/include/trace_ring.h)
and [kernel/kernel/include/trace_abi.h](../../kernel/kernel/include/trace_abi.h).

- On boot `trace_init()` allocates a 2 MiB page-backed ring (falling back to
  512 KiB / 128 KiB; QEMU reports 4088 records of 512 bytes).  Each record has
  its own publication sequence, so a reader validates the record it copied
  while other slots are overwritten.  Failure to allocate only disables
  tracing, never boot.
- Writer and reader paths hold the per-kernel trace spinlock with local IRQs
  disabled.  The order is BKL/proc lock -> trace lock; the trace path never
  takes the BKL, so it is safe inside the scheduler hooks.
- `tracefsd` polls the kernel ring every 10 ms through the internal
  `SYS_TRACE` operations (`INFO`, `SET_MASK`, `GET_MASK`, `PENDING`, `MARK`,
  `MARK_RAW`, `READ`, `ACK`, `CLEAR`).  `READ` copies complete records without
  advancing the read cursor; `ACK(cursor)` advances it after the records have
  been moved into tracefsd's own buffer.  `SYS_TRACE` is internal plumbing for
  the tracefs driver and lib markers, not a Linux ABI (Linux itself has no
  `SYS_TRACE`); the user-facing interface is the tracefs files.
- tracefsd keeps a 128 MiB text buffer (falling back to smaller sizes under
  memory pressure).  `trace` reads snapshot it without consuming; `trace_pipe`
  consumes it and blocks when empty.  When either the kernel ring or the local
  buffer overwrites old data, a comment line reports the gap
  (`# trace_ring overwritten_records=...` or
  `# trace_buffer overwritten_bytes=...`); drops are aligned to whole lines.
- Mask control, ring reads and acknowledgements need root or the `sys` service
  user (uid <= 1, or `CAP_ROOT`).  Any process may emit markers.  `trace_marker`
  writes are attributed to the writing task (the shell/echo process), matching
  Linux trace_marker behaviour.

## 36.4 User API and `trace` command

Headers: [system/basic/libc/libewoksys/ewoksys/include/ewoksys/trace.h](../../system/basic/libc/libewoksys/ewoksys/include/ewoksys/trace.h)
(compiled into `libewoksys`):

```c
#include <ewoksys/trace.h>

trace_begin("app.load");      /* emits B|pid|app.load when the user mask is on */
/* ... work ... */
trace_end();

TRACE_SCOPE("wms.frame");     /* paired B/E, also closed on early return */

trace_set_enabled(0);         /* process-local fast gate: skip the syscall */
trace_mark_raw("B|4242|job", 9);   /* raw trace_marker text, same as tracefs */
```

`trace_begin()` returns `1` when a record was appended, `0` when disabled and
`-1` on error.  The default local gate is enabled; latency-sensitive services
can call `trace_set_enabled(0)` to skip the marker syscall when capture is off.
`trace_get_info/read/ack/clear` implement the tracefsd producer/consumer
protocol and are normally used only by the driver.

`trace` (installed as `/bin/trace` from
[system/basic/bin/trace](../../system/basic/bin/trace/trace.c)) now drives the
tracefs files:

```sh
trace info                          # tracing_on, sched events, tracer, buffer/trace size
trace start [all|user|sched]        # stop, clear, configure sched events, tracing_on=1
trace stop                          # tracing_on=0
trace clear                         # write to trace (clears snapshot/ring)
trace dump [file]                   # copy /sys/kernel/tracing/trace to file/stdout
trace record [seconds] [file]       # clear, capture, stop and save
                                    # default: 3 s -> /tmp/trace.txt
```

Run it as root.  `trace record 1 /tmp/trace.txt` on QEMU produced an about
500 KB file with roughly 1900 `sched_switch`, 900 `sched_wakeup` and a paired
`tracing_mark_write` B/E marker for the tool's own `trace.record` scope:

```sh
head -n 4 /tmp/trace.txt
# tracer: nop
# EwokOS ftrace text v1; clock: monotonic
# trace_session_start
...
```

## 36.5 Limits and verification

- This is text tracing of scheduling and user markers; it does not include PMU
  / Perf sampling or call-stack sampling.  Only the `nop` tracer is available
  and sched events share a single enable bit.
- The kernel ring and tracefsd buffer are volatile RAM.  Records overwritten
  before reading are dropped and reported; `trace_pipe` blocks until new data.
- Host unit test for the ring reader (whole records, wrap gaps, sequence
  validation, bad versions, session boundaries):

  ```sh
  make -C kernel/tests run     # trace ring test: passed
  ```
- QEMU verification (`porting.qemu`, aarch64 `HW=virt`, 16 KiB pages, 4 cores):
  the kernel logs `kernel: trace ring ready, 4088 records (2048 KB)`;
  `ls /sys/kernel/tracing` lists the files above; `echo 1 > tracing_on`,
  `echo hello > trace_marker`, `echo 0 > tracing_on`, then
  `grep tracing_mark_write /sys/kernel/tracing/trace` shows
  `tracing_mark_write: hello`; `events/sched/enable=1` captured about 15k
  `sched_switch` lines; writing to `trace` left only the two-line header;
  `head -n 3 trace_pipe` consumed the oldest lines.
