# 32 KUDA Graphs: CUDA-Compatible Launch Orchestration

> Language: **English** | [中文](32-kuda-graph.zh.md)
>
> Goal: understand the CUDA-graph feature of `projects/kuda` — why it lives
> in the runtime library and not in the compiler, how the `CUgraph` /
> `CUgraphExec` / `CUgraphNode` object model and stream capture are built on
> top of the M0 subset, how instantiation pre-fills the hardware launch
> descriptors so a whole graph replays with **one doorbell**, and how a
> backend without a graph path degrades honestly instead of breaking.
>
> Read [28 KUDA](28-kuda.md) first for the core/BSP split and the launch
> path this chapter extends; [27 GPU Support](27-gpu.md) explains the
> GA10B queue/doorbell machinery the batch path rides. Terminology is
> collected in the [glossary](99-glossary.md).

A CUDA graph records a set of kernel launches and their dependencies once,
then replays the whole batch with a single call. KUDA implements the
driver-API graph surface (`cuGraph*` → `kuGraph*`, same types and error
codes) with **interface compatibility as the primary goal** — existing
CUDA driver-API sources that use graphs compile and run with only the
prefix rename. Performance is a welcome consequence, not the design
driver: the compiler (`kudacc`, [31](31-kudacc.md)) is **not touched at
all**, because every kernel is already launchable on its own; a graph is
pure launch orchestration.

Three decisions shape the implementation:

1. **Runtime, not compiler.** Graphs are objects in `libkuda`
   ([`graph.c`](../../projects/kuda/libs/kuda/src/graph.c)); no new
   compiler phase, no new binary format.
2. **One capture point.** Every launch already funnels through
   `kuLaunchKernel`, so stream capture is a flag check at that single
   entry — no driver-side capture machinery.
3. **Pre-filled descriptors, one doorbell.** Kernel arguments are
   snapshotted into the kmeta parameter window at node creation, so
   instantiation can hand the BSP a fully packed launch array; the BSP
   pre-builds its hardware descriptors (QMDs on GA10B) once, and a graph
   exec patches only the per-launch slots and rings the doorbell **once
   for the whole batch**.

Every code reference below points at a real file:

| Piece | File |
|---|---|
| Graph API & types (`CUgraph`, `KUDA_KERNEL_NODE_PARAMS`, capture enums) | [`projects/kuda/libs/kuda/include/kuda.h`](../../projects/kuda/libs/kuda/include/kuda.h) |
| Object model, explicit build, capture, instantiate, launch | [`projects/kuda/libs/kuda/src/graph.c`](../../projects/kuda/libs/kuda/src/graph.c) |
| Capture interception at the single launch entry | [`projects/kuda/libs/kuda/src/launch.c`](../../projects/kuda/libs/kuda/src/launch.c) |
| Event record/wait capture hooks, stream-destroy invalidation | [`projects/kuda/libs/kuda/src/stream.c`](../../projects/kuda/libs/kuda/src/stream.c) |
| memcpy/memset capture guard | [`projects/kuda/libs/kuda/src/mem.c`](../../projects/kuda/libs/kuda/src/mem.c) |
| Backend vtable (`graph_instantiate` / `graph_exec` / `graph_exec_destroy`) | [`projects/kuda/libs/kuda/src/internal.h`](../../projects/kuda/libs/kuda/src/internal.h) |
| CPU simulator graph replay | [`projects/kuda/libs/kuda/src/backend_sim.c`](../../projects/kuda/libs/kuda/src/backend_sim.c) |
| Orin KUDA BSP graph glue | [`hardwares/nvidia/orin.nano/system/libs/kuda/src/backend.c`](../../hardwares/nvidia/orin.nano/system/libs/kuda/src/backend.c) |
| K3 RVV BSP graph replay (ordered `k3_launch` dispatch) | [`hardwares/spacemit/k3/system/libs/kuda/src/k3_kuda_backend.c`](../../hardwares/spacemit/k3/system/libs/kuda/src/k3_kuda_backend.c) |
| Driver batch: templates, one-doorbell exec, queue-full retry | [`ga10b_dev.c`](../../hardwares/nvidia/orin.nano/system/libs/ga10b/ga10b_dev.c), [`ga10b_compute.c`](../../hardwares/nvidia/orin.nano/system/libs/ga10b/ga10b_compute.c) |
| Driver graph API contract | [`ga10b_dev.h`](../../hardwares/nvidia/orin.nano/system/libs/ga10b/include/ga10b/ga10b_dev.h) |
| Host graph suite (185 assertions) | [`projects/kuda/tests/host/test_graph.c`](../../projects/kuda/tests/host/test_graph.c) |
| Host runner + sanitizer switch | [`projects/kuda/scripts/run_host_tests.sh`](../../projects/kuda/scripts/run_host_tests.sh) |
| Orin driver-level stub test (template / one doorbell) | [`test_graph_tpl.c`](../../hardwares/nvidia/orin.nano/system/libs/ga10b/test/test_graph_tpl.c) |
| MMIO-side doorbell check (firmware-gated) | [`test_integration.c`](../../hardwares/nvidia/orin.nano/system/libs/ga10b/test/test_integration.c) |
| 8gen3 graph board test (no degradation) | [`hardwares/qcom/8gen3/system/libs/kuda/test/graph.c`](../../hardwares/qcom/8gen3/system/libs/kuda/test/graph.c) |
| A210 TORQ graph replay (ordered TORQ launch dispatch) | [`hardwares/zhihe/a210/system/libs/kuda/backend.c`](../../hardwares/zhihe/a210/system/libs/kuda/backend.c) |
| A210 TORQ graph board test | [`hardwares/zhihe/a210/system/libs/kuda/graph.c`](../../hardwares/zhihe/a210/system/libs/kuda/graph.c) |
| K3 graph board test (no degradation) | [`hardwares/spacemit/k3/system/libs/kuda/test/graph.c`](../../hardwares/spacemit/k3/system/libs/kuda/test/graph.c) |
| raspi5 V3D BSP graph replay (ordered `v3d_launch` dispatch) | [`hardwares/raspi5/system/libs/kuda/src/backend.c`](../../hardwares/raspi5/system/libs/kuda/src/backend.c) |
| raspi5 graph board test (no degradation) | [`hardwares/raspi5/system/libs/kuda/test/graph.c`](../../hardwares/raspi5/system/libs/kuda/test/graph.c) |

---

## 32.1 The API surface

`kuda.h` adds the three opaque handle types `CUgraph`, `CUgraphExec`,
`CUgraphNode` and mirrors NVIDIA's driver-API graph functions:

| Area | Functions |
|---|---|
| Graph lifecycle | `kuGraphCreate`, `kuGraphDestroy` |
| Explicit build | `kuGraphAddKernelNode`, `kuGraphAddEmptyNode`, `kuGraphAddDependencies`, `kuGraphGetNodes`, `kuGraphKernelNodeSetParams` |
| Instantiate / replay | `kuGraphInstantiate`, `kuGraphExecDestroy`, `kuGraphLaunch` |
| Stream capture | `kuStreamBeginCapture`, `kuStreamEndCapture`, `kuStreamIsCapturing`, `kuStreamGetCaptureInfo` |

Supporting types follow NVIDIA as well: `KU_GRAPH_NODE_TYPE_KERNEL` /
`_EMPTY`, the three capture modes (`GLOBAL` / `THREAD_LOCAL` / `RELAXED`)
and statuses (`NONE` / `ACTIVE` / `INVALIDATED`), and
`KUDA_KERNEL_NODE_PARAMS` — the layout of `CUDA_KERNEL_NODE_PARAMS`
(`func`, grid/block dims, `sharedMemBytes`, `kernelParams`, `extra`).
`kernelParams` follows the `kuLaunchKernel` convention (array of pointers
to each argument) and is **snapshotted at the call**: the pointers need
not stay valid afterwards. `extra` must be NULL (the extra-form is
declined with `KUDA_ERROR_NOT_SUPPORTED`).

**Deliberately not implemented** (documented in `graph.c`): memcpy /
memset / host / child-graph nodes, graph clone/update, exec update.
Node types are kernel and empty only — enough for the fork/join shapes
CUDA graphs are actually used for in the M0 compute subset.

## 32.2 Object model and ownership

Ownership is intrusive-list based, exactly like the rest of the core
([28.2](28-kuda.md)):

- The **context** owns its graphs and graph execs; destroying the context
  cascades them.
- A **graph** owns its nodes and each node's private parameter snapshot.
- An **exec** owns its topological order array and its BSP state, but only
  *borrows* the graph's nodes. It re-validates function liveness at every
  `kuGraphLaunch`, so unloading a module between instantiate and launch is
  rejected (`KUDA_ERROR_INVALID_HANDLE`), never dereferenced. Destroying
  the graph makes its execs stale: the next launch returns
  `INVALID_HANDLE` rather than touching freed nodes.

Handle validation never dereferences the handle: `kuda_graph_live` /
`kuda_graph_node_live` / `kuda_graph_exec_live` walk the live lists, so a
stale handle to a destroyed object is rejected without touching freed
memory — the same discipline as contexts/modules/streams.

## 32.3 Explicit build: nodes, snapshots, edges

`kuGraphAddKernelNode` validates the parameter block through the *same*
launch checks as `kuLaunchKernel` (`kuda_check_launch`: grid/block limits,
shared-memory opt-in), then packs the arguments into the kernel's kmeta
parameter window (`kuda_pack_params`, "offset plus value" per parameter)
and takes a **private copy** — the snapshot is stable until the node is
destroyed or re-parameterized. This is what lets instantiation hand the
BSP a fully packed launch array with no caller memory involved.

`kuGraphAddEmptyNode` creates a join point that carries dependencies only
and submits no GPU work. Dependencies are explicit edges:

- **Duplicate edges are deduplicated** (NVIDIA behavior).
- **Cycles are refused** with `KUDA_ERROR_INVALID_VALUE`: `closes_cycle`
  walks forward from the edge's target looking for its source, with an
  iterative DFS (no recursion limit). If the check cannot even allocate
  its scratch, the edge is refused too — "cannot prove acyclic" is not
  "acyclic".
- **All-or-nothing**: `kuGraphAddDependencies` resolves every handle in
  both lists before touching the graph, so a bad handle late in the list
  cannot leave half the edges applied; a failed node append rolls back.

`kuGraphGetNodes` with a NULL array returns the node count;
`kuGraphKernelNodeSetParams` re-validates and replaces a kernel node's
snapshot. **Documented deviation**: NVIDIA requires an explicit exec
update for new parameters to take effect; here the exec holds no private
parameter copy — it borrows the node's window, so the new snapshot takes
effect on the exec's *next launch* automatically.

## 32.4 Instantiation: topological order + backend pre-build

`kuGraphInstantiate` (flags must be 0):

1. Re-checks that every kernel node's function is still live.
2. Computes a **Kahn topological order** of the nodes (a cycle here would
   return `INVALID_VALUE`; edges are already cycle-checked on add).
3. Fills a `struct kuda_launch_cfg` array in that order — the cfgs borrow
   the nodes' parameter windows — and calls the backend's
   `graph_instantiate`.

The backend contract in `internal.h` is three callbacks:
`graph_instantiate` (pre-build whatever the hardware needs),
`graph_exec` (submit the whole ordered array as **one batch**, return
when completed) and `graph_exec_destroy`. **NULL callbacks mean the
backend has no graph path: the core returns
`KUDA_ERROR_NOT_SUPPORTED`** — graph building and capture still work, so
applications can construct graphs portably and probe support honestly.

`kuGraphLaunch` re-validates the exec, the stream and every function,
rebuilds the launch array from the current node snapshots, and calls
`graph_exec`. Launching into a capturing stream is refused
(`KUDA_ERROR_STREAM_CAPTURE_UNSUPPORTED`).

## 32.5 Stream capture: one flag at the single launch entry

Because every launch funnels through `kuLaunchKernel`, capture needs no
driver machinery: after validation and parameter packing, the launch
entry checks `hStream->capture_graph` and, if set, records the launch
into the graph (`kuda_capture_launch`) instead of submitting it. The
packed window snapshot moves into the new node; the caller's pointers
are free immediately.

The capture state lives on the stream as a `capture_id`:
**0 = not capturing, 1 = invalidated, ≥ 2 = active capture id** (also
stored on the graph being built).

- `kuStreamBeginCapture` accepts all three NVIDIA modes (the library is
  process-wide and single-threaded, so they behave identically) and
  refuses an already-capturing or invalidated stream.
- Each captured launch chains behind the stream's `capture_tail`.
- **Fork/join through events** — the same contract CUDA uses:
  `kuEventRecord` on a capturing stream remembers the stream's current
  node instead of touching the backend; `kuStreamWaitEvent` on an event
  recorded inside the same capture inserts an **empty join node**
  depending on both the waiting stream's point and the event's point
  (linking the event straight into the old tail would cycle, since the
  event's node already descends from that tail). A *non-capturing* stream
  waiting on a capture-recorded event is pulled into the same capture
  graph (fork).
- `kuStreamEndCapture` detaches the stream; the graph is handed out only
  when the **last** forked stream ends (until then `*phGraph` is NULL,
  NVIDIA behavior). Ending capture clears `capture_id` to 0, so the
  captured graph is instantiable like an explicitly built one.
- **memcpy/memset are refused while any stream of the context is
  capturing** (`mem_capture_guard`): they have no graph-node counterpart
  in this subset, and NVIDIA refuses likewise.
- **Invalidation** follows NVIDIA: destroying a capturing stream
  invalidates the whole capture graph — every stream sharing it is
  marked invalidated (`capture_id` 1) and the graph is released;
  destroying the graph directly detaches and invalidates its capturing
  streams the same way.

## 32.6 Backend paths

### CPU simulator: ordered synchronous replay

`backend_sim.c` implements all three callbacks trivially: instantiate is
a no-op (nothing to pre-build on the CPU path), exec replays the
topologically ordered launches synchronously — the hardware's "one
doorbell" degenerates to "run them in order". Empty nodes carry no
function and are skipped. The same graph source therefore runs on any
machine, with or without a GPU BSP.

### Orin GA10B: pre-built QMD templates, one doorbell per exec

The Orin KUDA BSP
([`backend.c`](../../hardwares/nvidia/orin.nano/system/libs/kuda/src/backend.c))
fills the three callbacks over the `ga10b` driver:

- **Instantiate** resolves each node's kernel id once (cached on the
  function handle), builds a `ga10b_dev_graph_node_t` array and calls
  `ga10b_dev_graph_instantiate`. The driver pre-builds **one QMD template
  plus one constant-bank-0 image per node** (`ga10b_graph_tpl_build`):
  the kmeta-fixed launch state — blockDim, gridDim, the 16-byte-aligned
  per-thread stack pointer — is baked into the template's cb0 head, and
  the QMD is complete except two fields.
- **Exec** (`ga10b_dev_graph_exec`) sets `defer_doorbell = 1` on the
  channel, then for each node `ga10b_graph_exec_node`:
  1. copies the template cb0 into a fresh queue slot and overlays **only
     the parameter window** at `param_base`;
  2. copies the template QMD and patches exactly two fields — the cb0
     buffer address (`kuda_qmd_set_cbuf`) and the release semaphore
     payload (`kuda_qmd_set_release0`);
  3. queues the QMD **without ringing the doorbell**.

  Empty join nodes queue nothing. After the last node the channel clears
  `defer_doorbell` and rings **one** `ga10b_compute_submit` for the whole
  batch, then drains. If the queue fills mid-batch, the driver submits +
  drains what is queued and retries the same node — the batch still
  completes. A node whose parameter size no longer matches the kernel's
  kmeta window is rejected before any slot is touched.
- If the driver-side pre-build fails (e.g. allocation), the BSP falls
  back to per-node async launches plus one drain — the driver still
  batches them into one submission/flush.

This is the kmeta payoff the design promised: because the compiler
already emits a fixed parameter ABI and launch-state layout, the driver
can pre-fill everything except the per-launch addresses — no re-parsing,
no per-node descriptor rebuild, one doorbell per replay.

### SpacemiT K3: ordered replay on the RVV launch path

The K3 KUDA BSP
([`k3_kuda_backend.c`](../../hardwares/spacemit/k3/system/libs/kuda/src/k3_kuda_backend.c))
fills all three callbacks with the same contract as the CPU simulator:
instantiate is a no-op (the RVV dispatch is synchronous, nothing to
pre-build), exec replays the topologically ordered launches through the
regular `k3_launch` entry — RVV operator or sim twin, exactly what an
ordinary `kuLaunchKernel` would run — skipping empty join nodes and
stopping at the first error. One `kuGraphLaunch` therefore runs the whole
batch in order and returns when it is complete; **no `NOT_SUPPORTED`
degradation on this path**. The `a100_blob` backend variant
([`backend_a100.c`](../../hardwares/spacemit/k3/system/libs/kuda/src/backend_a100.c))
overrides `graph_exec` the same way so replay goes through its A100
mailbox launch instead of the inherited sim launch.

### 8gen3 Adreno: ordered replay through the Adreno dispatch

The Adreno backend
([`backend.c`](../../hardwares/qcom/8gen3/system/libs/kuda/src/backend.c))
fills all three callbacks: instantiate is a no-op (the driver already
batches small launches), exec replays the topologically ordered launches
through the same `q8b_launch` an ordinary `kuLaunchKernel` uses — so the
driver-side batching/deferred-dispatch paths apply unchanged and the
regular sync points (`kuCtxSynchronize`, stream/event sync) drain the
batch. Empty join nodes are skipped; the first error stops the replay.
**No `NOT_SUPPORTED` degradation on this path.** (Historical note: before
the callbacks existed, the board test `graph_notsup` pinned the graceful
degradation contract — captured launches never touched device memory and
the runtime kept working; that contract still holds in the core for any
future backend without a graph path.)

### A210 TORQ: ordered replay on the RVV tile path

The TORQ backend
([`backend.c`](../../hardwares/zhihe/a210/system/libs/kuda/backend.c))
builds its vtable from the core's host services and overrides `launch`
with its own RVV tile dispatch; it overrides `graph_exec` the same way so
replay goes through the TORQ launch (span validation included) instead of
the inherited sim launch. Instantiate and exec destroy stay the
host-services no-ops. One `kuGraphLaunch` runs the whole batch in order
and returns when it is complete — no degradation here either.

### raspi5 VideoCore VII: ordered replay on the synchronous CL path

The V3D backend
([`backend.c`](../../hardwares/raspi5/system/libs/kuda/src/backend.c))
fills all three callbacks with the same contract: instantiate is a no-op
(each CSD control-list dispatch runs to completion synchronously, nothing
to pre-build), exec replays the topologically ordered launches through the
same `v3d_launch` an ordinary `kuLaunchKernel` uses — including the
grid-collapse and uniform-packing paths — skipping empty join nodes and
stopping at the first error. **No `NOT_SUPPORTED` degradation on this
path**, and unlike the other backends this one is already verified on real
silicon: `/bin/kuda_graph` prints `RASPI5_V3D_GRAPH_OK` on the physical
Pi 5 (§32.8).

## 32.7 Teardown ordering (a use-after-free lesson)

`kuda_graph_destroy` must clear **every reference to the graph's nodes
before freeing them**: events recorded inside the capture point at nodes
(`ev->capture_node`), so the destroy path first detaches capturing
streams, then walks the context's event list nulling `capture_node`
entries that belong to this graph, and only then frees the nodes. The
original order (free nodes, then scan events) read freed memory — a
use-after-free that **functional tests cannot see**, because freed heap
memory is usually still readable. The regression discipline that catches
this class of bug is now part of the runner: `KUDA_SANITIZE=1` rebuilds
both host suites with ASan + UBSan.

## 32.8 Verification status

| Layer | Test | Result |
|---|---|---|
| Core (host, CPU sim) | `test_graph.c`: explicit build, cycle refusal, snapshots, capture fork/join, invalidate/destroy paths, numeric replay checks | **185 PASS / 0 FAIL** |
| Core (host) | M0 conformance incl. 12 negative image-path checks | **46 PASS / 0 FAIL / 0 UNSUPPORTED** |
| Core (host, sanitizers) | both suites under `KUDA_SANITIZE=1` (ASan + UBSan) | clean, no reports |
| Orin driver (host stub) | `test_graph_tpl.c`: real `ga10b_dev.c` + `ga10b_compute.c` + cubin/QMD builders, recording stubs for bring-up/DMA/queue — asserts template cb0 head, exactly-two-field QMD patch, **one doorbell per exec** (`submit == 1`, per-node launch == 0), param-window overlay, bad kernel index, params-size mismatch, queue-full retry | **PASS** (also under ASan + UBSan) |
| Orin MMIO side | `check_graph_doorbell` in `test_integration.c` (defer-doorbell queueing + single submit at the register level) | present, **firmware-gated** (SKIPs without the signed blobs) |
| K3 RVV backend (host stub) | real `k3_kuda_backend.c` + real core + real ops registry linked against scalar `k3ai_vec_add/mul` and syscall/clock shims; board test `test/graph.c`: explicit chain, cycle refusal, empty join, replay, SetParams, capture — instantiate/launch succeed, numeric checks pass | **`K3_GRAPH_OK`**, exit 0 |
| 8gen3 Adreno backend (host stub) | real `backend.c` + `image.c` + real core linked against recording g2d stubs (probe answers Adreno 690); board test `test/graph.c`: instantiate/launch succeed and **every replay dispatches through `q8b_launch`** (dispatch-count assertions; numeric output is board-only, no GPU on the host) | **`Q8B_GRAPH_OK`**, exit 0 |
| A210 TORQ backend (host stub) | real `backend.c` + host services + real core linked against scalar `toqr_rvv_vec_add/mul`; board test `graph.c`: explicit chain, cycle refusal, empty join, replay (dispatch-count checked via `toqr_launches`), SetParams, capture — numeric checks pass | **`TORQ_GRAPH_OK`**, exit 0 |
| raspi5 V3D backend (real board) | board test `test/graph.c` on the physical Pi 5: explicit chain, cycle refusal, empty join, replay through `v3d_launch`, SetParams, capture — numeric checks against independent CPU references on the real V3D 7.1 QPUs (2026-12-16, [measurement log](../benchmark/raspi5-kuda-step-by-step.md)) | **`RASPI5_V3D_GRAPH_OK`**, exit 0 |
| 8gen3 board (real device) | graph suite 185 PASS; M0 46 PASS (JSON receipt: `backend=sim`, `machine=aarch64`); `kuda_vec_add` rc=0 on the real Adreno GPU; historical `kuda_graph_notsup` rc=0 receipt predates the graph callbacks (degradation + capture isolation + post-capture GPU correctness) | **all green** (graph board run pending toolchain/board) |

Honest scope note: the Orin graph batch path is verified at driver level
on the host (what the driver writes and how often it rings); the
register-level integration check needs the signed firmware set. The K3,
8gen3 and TORQ graph replays are verified on the host against the real
backend objects (RVV intrinsics compile out under the `__riscv_vector`
guard or are stubbed except the ops each test exercises; the Adreno run
asserts dispatch counts because the host has no GPU); the on-board
`/bin/k3_kuda_graph`, `/bin/kuda_graph` and `/bin/a210-rvv-graph` runs need
the respective toolchains and boards. The raspi5 replay is the exception
that already ran on silicon: `/bin/kuda_graph` on the physical Pi 5 prints
`RASPI5_V3D_GRAPH_OK` (2026-12-16). Every shipped BSP now fills the
graph callbacks — the core's `NOT_SUPPORTED` degradation remains the
contract for any future backend without a graph path.

## 32.9 Trying it

Host (no cross toolchain needed):

```sh
cd projects/kuda
sh scripts/run_host_tests.sh              # M0 (46) + graph suite (185)
KUDA_SANITIZE=1 sh scripts/run_host_tests.sh   # same, under ASan + UBSan
```

Orin driver-level stub test (from `hardwares/nvidia/orin.nano/system/libs/ga10b`;
build command in the file's header comment):

```sh
/tmp/test_graph_tpl [cubin_path]          # defaults to projects/kuda vectorAdd
```

On the 8gen3 board (binaries deployed to `/bin`, fixtures in `/home/root`):

```sh
/bin/kuda_test_graph                      # 185 PASS / 0 FAIL
/bin/kuda_test_m0 --module vectorAdd.cubin --fatbin vectorAdd.fatbin --kfatbin ops.kfatbin
/bin/kuda_vec_add                         # real GPU numeric check, rc=0
/bin/kuda_graph                           # explicit + capture, prints Q8B_GRAPH_OK
```

On the K3 board (built with `make -C hardwares/spacemit/k3/system/libs/kuda
ARCH=riscv HW=k3 test`, expects `/lib/kuda/ops.cubin`):

```sh
/bin/k3_kuda_graph                        # explicit + capture, prints K3_GRAPH_OK
```

On the A210 board (built by `compile_torq.py`, expects `/etc/toqr/ops.torq`):

```sh
/bin/a210-rvv-graph                       # explicit + capture, prints TORQ_GRAPH_OK
```

On the raspi5 board (built with `make -C hardwares/raspi5/system/libs/kuda
ARCH=aarch64 HW=raspi5 test`, expects `/lib/kuda/ops.v3d`):

```sh
/bin/kuda_graph                           # explicit + capture, prints RASPI5_V3D_GRAPH_OK
```

---

Back to [28 KUDA: a CUDA-Compatible Compute Layer](28-kuda.md) for the
core/BSP architecture this feature plugs into; the compiler side is
[31 kudacc](31-kudacc.md) (untouched by graphs); unfamiliar abbreviations
are in the [glossary](99-glossary.md).