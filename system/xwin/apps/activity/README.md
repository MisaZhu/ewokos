# Activity Monitor

Build the AArch64 desktop with `NSH=yes`. Open **Activity Monitor** in
Applications or run `/apps/activity/activity`. The launcher keeps the app's
identity while NSH renders the TSX through Widget++ with native Tailwind
utilities and the system font.

Click a heading to sort, click again to reverse, or search to narrow the
process list. Drag vertically to scroll. Select a row and click **Info**
to inspect its command, owner, parent, memory and scheduling details.
The **More** menu controls the process filter, pause, manual refresh and
update interval (1, 2 or 5 seconds). Summary figures cover the whole
system even when the list is filtered.

* **CPU** shows current process load across threads. One fully occupied
  core represents 100% for a process. The system summary averages across
  cores. CPU Time integrates samples observed by this window and excludes
  pauses. The kernel does not expose lifetime CPU time, GPU use or idle
  wakeups here.
* **Memory** reports process heap and shared memory separately. The
  summary uses managed system RAM. Shared pages may appear in multiple
  processes, so adding rows will not reproduce total usage.
* **Energy** shows each process's share of the current CPU load across
  all processes and its average CPU usage over the observed period. The
  chart averages up to ten recent system CPU samples. Battery level and
  charging state require supported hardware. The virt battery simulator
  is excluded. Per-process power measurements are unavailable.
* **Disk** counts successful file reads and writes handled by sdfsd,
  including cached reads and zero-copy transfers. These byte counts
  describe application requests, excluding filesystem metadata and
  device-level amplification.
* **Network** counts socket payloads handled by netd, including loopback.
  Packet headers and wire retransmissions are excluded.

Disk and Network require updated drivers. Their totals accumulate over
each service's lifetime, including processes that have exited. Rates
require two consecutive samples on the same tab. A system without the
corresponding counters shows mount or interface information instead.

**Force Quit** sends SIGKILL after confirmation and may lose unsaved
work. It is restricted to eligible applications owned by the same
non-root user. The monitor checks PID and process UUID before sending
the signal.

## Tests

With the virt kernel and desktop installed, run the following from the
repository root.

```sh
python3 porting.qemu/test_activity.py --output /tmp/activity-results
```

Add `--hvf` on supported Macs. The test boots a disposable guest, checks
all five tabs, live and paused samples, sorting, dragging, keyboard search
and process inspection. It saves screenshots and a serial log.

Run these checks separately to exercise Force Quit, TCP traffic accounting
and concurrent driver updates.

```sh
python3 porting.qemu/test_activity.py --quit-helper --output /tmp/activity-quit
python3 porting.qemu/test_activity_loopback.py
system/basic/libc/libewoksys/tests/run_activity.sh
```

* `--quit-helper` runs the monitor and a temporary copy of sleep as
  `misa` in a disposable guest. A guard allows only this helper to be
  terminated. The test checks that it disappears from search results
  after confirmation and remains absent across refreshes.
* The loopback test builds two AArch64 TCP peers and verifies netd byte
  counters in an isolated guest without external networking.
* The host test uses AddressSanitizer and UndefinedBehaviorSanitizer. It
  covers concurrent updates, 64-bit counts, PID reuse and a transfer that
  completes after its original owner exits.
