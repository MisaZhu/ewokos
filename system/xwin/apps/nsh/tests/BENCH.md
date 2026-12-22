# NSH renderer benchmark

Build the normal NSH image and its dependencies first. From the NSH source
directory run this target with the same cross-toolchain environment.

```sh
make -f tests/bench.mk ARCH=aarch64 HW=8gen3 bench
```

The target links `aarch64/bench/nshbench` without installing it. It embeds
the matching api.js, base.js, runtime.js and desktop.js and opens the installed
`/apps/xprocs/res/App.tsx` and `/apps/nsh/res/gallery/App.tsx`. The remaining
framework modules and the demo sources must already match the test build.
Use a separate path for the executable. In a graphical session with access to
/dev/x, for example, run the following commands.

```sh
/home/misa/nshbench xprocs all 120
/home/misa/nshbench switch all 120
/home/misa/nshbench switch reverse 120
/home/misa/nshbench xprocs reverse 120
```

Each invocation forks one fresh process per renderer, in order or reverse
order. To measure a single renderer, replace the order with `legacy`, `full`
or `batch`. These select the existing direct renderer, full Widget++ frames
or the optimized renderer in the same executable. Repeat counts are 2–200.
A test window becomes visible and may receive focus. Synthesized X mouse
clicks are dispatched through libx using only its own registered window
handle. No global pointer injection or screen capture is used.

For QEMU use HW=virt and an up-to-date NSH=yes virt image, then run the
following command. Add --hvf on supported Apple Silicon hosts. For repeated
before/after runs use --order batch-only to launch only the batch child.
Keep at least one full comparison for the cross-renderer pixel check.

```sh
python3 tests/bench_qemu.py --output /tmp/nsh-smoke --repeats 5
```

For a timed comparison, use `--order batch-only --repeats 50` on both
builds. This runs just the Widget++ batch renderer in the same forked
process arrangement as the three-mode test. Run the comparisons serially.
Use the default three-mode test separately to compare Switch pixel hashes
across renderers.

## Reading the results

* Require BENCH_OK for every requested mode and BENCH_DONE result=0 for an
  ordered run. xprocs pauses sampling before toggling PID sort. Switch toggles
  Notifications. Both discard two warm-up actions. Each measured click must
  redraw, produce the expected mounted state and match the corresponding
  warm-up pixel hash sampled from its own acknowledged handoff buffer. PID
  values and therefore xprocs hashes can differ between processes.
* launch_us starts at process entry for a single renderer or just after
  fork in ordered runs. It ends when the first actionable page has been
  rendered and its handoff consumed. It excludes ELF loading. Reverse the
  order to check for filesystem and font cache effects.
* dispatch_return times libx event delivery through repaint return. consumed
  additionally waits for a pending asynchronous flip and the server to clear
  update_requested. This measures the client handoff, not scanout or panel
  latency. Percentiles are in microseconds. fps_x100 uses completed actions
  per elapsed second including validation and process sampling, times 100.
* window_cpu_x100 is the arithmetic mean of one main-task run_usec sample
  per measured action, expressed as percent of one core times 100. The
  kernel periodically resets its accounting window. Short runs can include
  startup work, so do not treat this as CPU time spent only on the clicks.
  heap_peak_bytes is the maximum sampled task heap size at loop entry and
  after actions, excluding shared buffers and short-lived allocations
  between samples.
* BENCH_NATIVE contains deltas over the measured actions. layout_calls
  includes text measurement. draw_calls covers the drawing and clip API.
  signal_calls counts reactive bindings. widget_calls covers Widget++
  entry points except the stats probe. Each batch counts once regardless of
  internal C operations. Other bindings such as timers and process sampling
  are outside these counters. dirty_px and damage describe the native batch
  path only. A zero value for legacy or full does not imply a clean frame.

## Component work counters

Build a separate diagnostic binary for the Switch and xprocs tests. Keep
the default binary for timing because the counters allocate JS objects.

```sh
make -f tests/bench.mk ARCH=aarch64 HW=virt BENCH_TRACE=count bench
python3 tests/bench_qemu.py --binary aarch64/bench-count/nshbench --output /tmp/nsh-count --repeats 5
grep '^NSH_WORK batch ' /tmp/nsh-count/switch-all.log | tail -5
```

For each mode, take the last N records of a successful run with N repeats.
Earlier samples include startup and warmup. `root` counts visits from the
root, `jsx` counts function elements visited including local replay and
`app` counts raw App function children separately. `sidebarRows` is a
subset of `jsx`. `layout` counts JS passes including cache hits.
`computed` counts synchronous evaluations. `retained` compares JS node
identity against the last render, independently of native widget reuse.

## Render stages

Run this diagnostic separately from the uninstrumented latency test. The
clock is the guest kernel timer. The production runtime contains no probes.

```sh
make -f tests/bench.mk ARCH=aarch64 HW=virt NSH=yes BENCH_TRACE=stages bench
python3 tests/bench_qemu.py --binary aarch64/bench-stages/nshbench --output /tmp/nsh-stages --order batch-only --hvf --repeats 50
grep '^AUDIT batch ' /tmp/nsh-stages/switch-batch-only.log | tail -50
```

Check for BENCH_DONE with result=0 in both logs. Take the last N records
per app. Each array holds a local replay flag followed by six microsecond
values for visit, selectors, layout including wrap, paint preparation,
Widget++ flush, and total render through flushDerived. The total includes
work outside the five sections. It excludes xserverd consumption and scanout.
Use the normal benchmark for dispatch and consumption latency.

With BENCH_TRACE=count, nativeLayout counts JS calls to the layout bridge,
initialHit counts first-pass hits and paintReuse counts reused descriptions.
The Gallery interaction log records sparse, sparseRows and patch on redraw.
Sum sparseRows and live over the same sparse frames. The initial xwin
snapshot precedes the action and must be excluded from that calculation.
