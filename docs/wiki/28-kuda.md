# 28 KUDA: a CUDA-Compatible Compute Layer

> Language: **English** | [中文](28-kuda.zh.md)
>
> Goal: understand `projects/kuda` — a CUDA **driver API** compatibility
> layer for EwokOS: what its API surface promises (and deliberately does
> not), how the machine-independent core is split from per-machine BSP
> backends, how the built-in CPU simulator keeps every app runnable without
> a GPU, and how the shipping Adreno 690 backend turns GLSL compute shaders
> into a CUDA-shaped operator set that runs LLM inference on real silicon.
>
> Read [27 GPU Support](27-gpu.md) first for the daemon/IPC/compiler shape
> this chapter builds on; [09 IPC](09-ipc.md) and
> [05 Memory & MMU](05-mmu.md) explain the transport and the zero-copy
> buffers. Terminology is collected in the [glossary](99-glossary.md).

KUDA lets CUDA driver-API code compile and run on EwokOS **unchanged at the
source level**: same `CUresult`/`CUcontext`/`CUmodule`/`CUstream` types, same
error codes, same `_v2` naming convention — only the prefix changes from
`cu*`/`CU_*` to `ku*`/`KU_*` (a mechanical rename). There is no PTX JIT and
no NVIDIA binary compatibility promise beyond what each BSP accepts; the
contract is *source* compatibility for a well-defined subset, plus honest
`KUDA_ERROR_NOT_SUPPORTED` everywhere else.

Every code reference below points at a real file:

| Piece | File |
|---|---|
| Public API header (M0 subset) | [`projects/kuda/libs/kuda/include/kuda.h`](../../projects/kuda/libs/kuda/include/kuda.h) |
| Core state & backend contract | [`projects/kuda/libs/kuda/src/internal.h`](../../projects/kuda/libs/kuda/src/internal.h) |
| Init / device / context / handle liveness | [`projects/kuda/libs/kuda/src/api.c`](../../projects/kuda/libs/kuda/src/api.c) |
| Module loading & function query | [`projects/kuda/libs/kuda/src/module.c`](../../projects/kuda/libs/kuda/src/module.c) |
| Launch validation & parameter packing | [`projects/kuda/libs/kuda/src/launch.c`](../../projects/kuda/libs/kuda/src/launch.c) |
| Memory / streams / occupancy wrappers | [`mem.c`](../../projects/kuda/libs/kuda/src/mem.c), [`stream.c`](../../projects/kuda/libs/kuda/src/stream.c), [`occupancy.c`](../../projects/kuda/libs/kuda/src/occupancy.c) |
| CUDA-compatible graphs (build, capture, instantiate, replay) | [`projects/kuda/libs/kuda/src/graph.c`](../../projects/kuda/libs/kuda/src/graph.c) — dedicated chapter [32](32-kuda-graph.md) |
| Built-in CPU simulation backend | [`projects/kuda/libs/kuda/src/backend_sim.c`](../../projects/kuda/libs/kuda/src/backend_sim.c) |
| Sim module descriptor format | [`projects/kuda/libs/kuda/include/kuda_sim.h`](../../projects/kuda/libs/kuda/include/kuda_sim.h) |
| Weak BSP fallbacks | [`projects/kuda/libs/kuda/src/bsp_default.c`](../../projects/kuda/libs/kuda/src/bsp_default.c) |
| Adreno 690 KUDA BSP | [`hardwares/qcom/8gen3/system/libs/kuda/src/backend.c`](../../hardwares/qcom/8gen3/system/libs/kuda/src/backend.c), [`image.c`](../../hardwares/qcom/8gen3/system/libs/kuda/src/image.c) |
| `ops.q8b` image format | [`hardwares/qcom/8gen3/system/libs/kuda/include/q8b_kuda_image.h`](../../hardwares/qcom/8gen3/system/libs/kuda/include/q8b_kuda_image.h) |
| Host-side operator image generator | [`hardwares/qcom/8gen3/system/libs/kuda/tools/generate.c`](../../hardwares/qcom/8gen3/system/libs/kuda/tools/generate.c) + `shaders/*.comp` |
| Board test / benchmark app | [`hardwares/qcom/8gen3/system/libs/kuda/test/vec_add.c`](../../hardwares/qcom/8gen3/system/libs/kuda/test/vec_add.c) |
| GA10B cubin/QMD reuse | [`hardwares/nvidia/orin.nano/system/libs/ga10b/ga10b_compute.c`](../../hardwares/nvidia/orin.nano/system/libs/ga10b/ga10b_compute.c) |
| raspi5 VideoCore VII KUDA BSP | [`hardwares/raspi5/system/libs/kuda/src/backend.c`](../../hardwares/raspi5/system/libs/kuda/src/backend.c), [`image.c`](../../hardwares/raspi5/system/libs/kuda/src/image.c) |
| `ops.v3d` image format | [`hardwares/raspi5/system/libs/kuda/include/v3d_kuda_image.h`](../../hardwares/raspi5/system/libs/kuda/include/v3d_kuda_image.h) |
| raspi5 board test / graph test | [`hardwares/raspi5/system/libs/kuda/test/vec_add.c`](../../hardwares/raspi5/system/libs/kuda/test/vec_add.c), [`test/graph.c`](../../hardwares/raspi5/system/libs/kuda/test/graph.c) |
| Strix Halo gfx1151 KUDA BSP (g2dd transport) | [`hardwares/amd/strix.halo/system/libs/kuda/src/backend_g2d.c`](../../hardwares/amd/strix.halo/system/libs/kuda/src/backend_g2d.c), [`bsp_cl.c`](../../hardwares/amd/strix.halo/system/libs/bsp/src/bsp_cl.c) |
| Apple M4 AGX KUDA BSP (g2dd transport) | [`hardwares/apple/m4/system/libs/kuda/src/backend.c`](../../hardwares/apple/m4/system/libs/kuda/src/backend.c), [`image.c`](../../hardwares/apple/m4/system/libs/kuda/src/image.c) |
| `ops.m4` image format | [`hardwares/apple/m4/system/libs/kuda/include/`](../../hardwares/apple/m4/system/libs/kuda/include/) |
| raspi5 board flow & measured results | [`raspi5-kuda-step-by-step.md`](../benchmark/raspi5-kuda-step-by-step.md) |
| M4 board flow & measured results | [`apple-m4-kuda-step-by-step.md`](../benchmark/apple-m4-kuda-step-by-step.md) |
| Board test flow & measured results | [`q8b-kuda-test-flow.md`](../../hardwares/qcom/8gen3/docs/q8b-kuda-test-flow.md), [`q8b-kuda-gemv-optimization.md`](../../hardwares/qcom/8gen3/docs/q8b-kuda-gemv-optimization.md), [`q8b-rebuild-llm-report-20261201.md`](../../hardwares/qcom/8gen3/docs/q8b-rebuild-llm-report-20261201.md) |

---

## 28.1 The API surface: what M0 promises

`kuda.h` declares `KUDA_VERSION 12000` and mirrors NVIDIA's driver API for
the **M0 subset**:

| Area | Functions |
|---|---|
| Init / device | `kuInit`, `kuDriverGetVersion`, `kuDeviceGetCount/Get/GetName/TotalMem_v2/GetAttribute/ComputeCapability` |
| Context | `kuCtxCreate_v2`, `kuCtxDestroy_v2`, `kuCtxSetCurrent/GetCurrent/Synchronize/GetDevice` |
| Modules | `kuModuleLoad` (file), `kuModuleLoadData` (image), `kuModuleUnload`, `kuModuleGetFunction` |
| Function attributes | `kuFuncGetAttribute`, `kuFuncSetAttribute` (dynamic shared-memory opt-in) |
| Memory | `kuMemAlloc_v2/Free_v2/GetInfo_v2`, `kuMemcpyHtoD/DtoH/DtoD_v2`, `kuMemsetD8/D32_v2` |
| Launch | `kuLaunchKernel` (both `kernelParams` and `extra` forms) |
| Streams / events | create/destroy/synchronize/query, `kuStreamWaitEvent`, `kuEventRecord/ElapsedTime` |
| Occupancy | `kuOccupancyMaxActiveBlocksPerMultiprocessor[WithFlags]`, `kuOccupancyMaxPotentialBlockSize[WithFlags]` |
| Graphs | `kuGraphCreate/Destroy/AddKernelNode/AddEmptyNode/AddDependencies/GetNodes/KernelNodeSetParams/Instantiate/ExecDestroy/Launch`, `kuStreamBeginCapture/EndCapture/IsCapturing/GetCaptureInfo` — see [32 KUDA Graphs](32-kuda-graph.md) |
| Errors | `kuGetErrorString`, `kuGetErrorName` |

Plain-name aliases (`#define kuMemAlloc kuMemAlloc_v2`, ...) match NVIDIA's
header, so existing driver-API sources need only the prefix rename.

**Deliberately not implemented** (documented in the header): PTX JIT
(compile offline with the in-house `kudacc` or `nvcc -cubin`),
arrays/textures, graphics interop,
unified/managed memory, IPC handles.
CUDA graphs **are implemented** — the full `cuGraph*` driver-API surface
plus stream capture, with honest `NOT_SUPPORTED` degradation on backends
without a graph path; see the dedicated chapter
[32 KUDA Graphs](32-kuda-graph.md).

The PTX-JIT exclusion is a **scope decision, not a gap**: KUDA's workload
is a closed inference operator set, so one offline `kudacc`/`nvcc` compile
covers every target family in the `kfatbin`, and PTX — NVIDIA's virtual
ISA — means nothing to the Adreno, V3D and RVV backends. A runtime PTX
path would only duplicate the offline compiler on-device, adding load-time
latency and a resident compiler for zero gain. This is not an OS-wide
stance against JIT: dynamic workloads elsewhere in EwokOS (shaders,
JavaScript) do compile on-device.

The in-house replacement, kudacc, is well past the starting line (see 28.8
and [31 kudacc](31-kudacc.md)): on GA10B (Orin Nano) its compiled operator
set is board-verified bit-exact against an nvcc reference and drives coherent
LLM decoding at ~19 tok/s; on raspi5 (VideoCore VII) the compiled V3D operator
image passes the on-board correctness suite and drives quantized LLM decoding
(28.6); on Adreno 690 on-device numerical equivalence is board-signed-off
(the 68-kernel q8b image's greedy ids are bit-exact against the generate.c
baseline, with pp/tg matching and beating it).

**Documented deviations from NVIDIA**: the current context is
*process-wide*, not per-thread; the library is not thread-safe; destroying a
context releases its modules, streams, events and device memory (CUDA leaves
that to the caller).

## 28.2 The core/BSP split and the link contract

```
 libkuda.a  (projects/kuda — machine independent)
   api.c / module.c / mem.c / launch.c / stream.c / occupancy.c
   owns: handle validation, object lifetime, parameter packing
   includes: backend_sim.c (CPU fallback, always present)
        │  struct kuda_backend vtable (internal.h)
        ▼
 libkudabsp.a  (hardwares/<vendor>/<hw>/system/libs/kuda — per machine)
   binary image parsing, device model, hardware submission, operator set
   today: qcom/8gen3 (Adreno 690), nvidia/orin.nano (GA10B),
          spacemit/k3 (A100 RVV), raspi5 (VideoCore VII V3D 7.1),
          zhihe/a210 (TORQ RVV), amd/strix.halo (Radeon 8060S gfx1151),
          apple/m4 (AGX Apple9)
```

The core talks to a backend only through `struct kuda_backend` — a vtable
covering probe, device queries, context create/destroy/sync, module
load/unload, alloc/free/memcpy/memset, launch, and the full stream/event
set. Everything that touches a device or an image format lives in the BSP.

Four symbols cross the boundary: `kuda_backend_bsp` (the hardware backend
selector; NULL routes `kuInit` to the simulator), `kuda_sim_module_ops`,
`kuda_sim_device_attr` and `kuda_sim_arch_ok` (the BSP supplies the sim
device model so the simulator reports the *same limits* as the machine's
GPU path). `bsp_default.c` provides **weak fallbacks** so a core-only link
stays alive. To pull the strong definitions out of the BSP archive, the
machine Makefile links it *before* `libkuda.a` inside `--start-group` and
forces the references — this is the real link line from
`hardwares/qcom/8gen3/system/libs/kuda/Makefile`:

```make
$(LD) -Ttext=100 $< -u kuda_backend_bsp -u kuda_sim_module_ops \
        --start-group $(BSP_LIB) $(KUDA_LIB) --end-group \
        -L$(BUILD_DIR)/lib -lg2dclient -lopenlibm $(EWOK_LIBC) -o $@
```

Ownership is intrusive-list based: a context owns its modules, streams and
events; a module owns the function handles it handed out. Destroying the
owner destroys what it owns, so no handle outlives its object.

## 28.3 Core walkthrough

**`api.c` — init and liveness.** `kuInit` asks `kuda_backend_bsp()` for a
backend and calls its `probe()`; if the BSP reports zero devices (driver
node absent, gate not set), the core falls back to `kuda_backend_sim()`.
Handle validation never dereferences the handle: `kuda_ctx_live` /
`kuda_mod_live` / `kuda_func_live` / `kuda_stream_live` / `kuda_event_live`
walk the live lists, so a stale handle to a destroyed object is rejected
without touching freed memory. `kuCtxCreate_v2` makes the new context
current; `kuCtxDestroy_v2` cascades events → streams → modules, then calls
the backend's `ctx_destroy` (which releases every device allocation the
context still owns).

**`module.c` — one loader, two image kinds.** `kuModuleLoadData` peeks the
first four bytes: magic `KUDA_SIM_MODULE_MAGIC` (`"ESIM"`) means a sim
descriptor table (C kernel twins); anything else goes to the BSP's
`module_load_image`, which validates the format, takes ownership of a copy
(`mod->image_copy`), and fills the format-neutral kernel table
(`struct kuda_kernel_info`: name, per-parameter offset/size window,
`param_base` — 0x160 for cubin cbank0 — static shared bytes, frame size,
register count, cbank0 size). `kuModuleGetFunction` returns **one handle
per kernel** (repeated lookups return the same object). `kuFuncGetAttribute`
answers from that table (`PTX_VERSION` is 0 — binary-only; `BINARY_VERSION`
is the module's arch tag); `kuFuncSetAttribute` implements the
dynamic-shared-memory opt-in, checked against the device's
`MAX_SHARED_MEMORY_PER_BLOCK_OPTIN` minus the kernel's static shared size.

**`launch.c` — validate, pack, dispatch.** `kuLaunchKernel` first checks
grid/block dimensions and total threads against the device attributes;
then `pack_params` builds a zero-padded parameter window from the
`kernelParams` array using each parameter's BSP-declared offset/size (a
64×`uint64_t` stack buffer covers the common case; larger windows go to the
heap). The `extra` form (`KU_LAUNCH_PARAM_BUFFER_POINTER` / `_SIZE`) is
accepted too. Static + dynamic shared memory above the opt-in limit returns
`KUDA_ERROR_LAUNCH_OUT_OF_RESOURCES` before anything is submitted. The
packed window plus grid/block/smem/stream go to the backend as
`struct kuda_launch_cfg`.

**`mem.c` / `stream.c` / `occupancy.c`** are thin, validating wrappers over
the vtable; occupancy math uses the device attributes and the kernel's
register/shared footprint.

## 28.4 The CPU simulation backend

`backend_sim.c` is the always-present fallback — the same "CPU is the
reference" contract as the rest of the graphics stack:

- **Device memory is host memory**: each allocation is a `malloc` with a
  16-byte tracking header; `sim_range` validates every memcpy/memset/launch
  argument against the live allocation list (double frees are rejected).
  The simulated device reports 8 GB total.
- **Kernels are C twins** of the GPU operators, registered through
  `kuda_sim.h` descriptor tables. The harness loops grid × block and calls
  the twin once per thread with the *same packed parameter window* the GPU
  path would build — so parameter packing is exercised identically.
  Twins must be per-thread independent (no `__syncthreads`/`__shared__`);
  kernels that need block-wide cooperation set
  `KUDA_SIM_KERNEL_WHOLE_LAUNCH` and compute the whole launch in one call.
- **Real cubins can bind to twins**: the BSP's image parser fills the
  kernel table even on the sim path, and `sim_abi_matches` refuses the
  launch unless the cubin's parameter layout matches the twin's
  `param_size[]` table — a cheap ABI cross-check between the GPU and CPU
  versions of an operator.
- **Streams are no-ops, events are real**: everything executes
  synchronously, but events timestamp with `CLOCK_MONOTONIC`, so
  `kuEventElapsedTime` still measures something meaningful.
- The sim device model comes from the BSP (`kuda_sim_device_attr`), so a
  sim run on the 8gen3 reports Adreno-shaped limits, not generic ones.

The optional operator tree (`projects/kuda/libs/kuda/ops`, single-source
`.cu` kernels compiled by nvcc for the GPU and as C twins with `-DKUDA_SIM`
for the simulator) is exactly that — optional: when absent, the weak
`kuda_sim_module_ops` fallback applies and the hardware image path still
works.

## 28.5 The Adreno 690 BSP: CUDA-shaped operators on GLSL compute

The shipping hardware backend lives in
`hardwares/qcom/8gen3/system/libs/kuda` and rides the same `g2dd` /
`g2dclient` compute path as OpenCL ([27.4](27-gpu.md)).

**Probe & device model.** `q8b_probe` requires `ADRENO_ENABLE` in the
environment *and* `g2d_get_version() == 690`. The device model reports:
1024 threads/block, warp size 64, 8 SMs, 32 KB shared memory per block,
compute capability 6.0, 8 GB total — a deliberate CUDA-shaped facade over
the a6xx compute engine.

**Operator images: `ops.q8b`.** Instead of cubins, this BSP consumes a
purpose-built image (magic `0x3844514B`, `"KUDQ"`): a header, one record
per kernel (name, `local_size`, shared/frame/register/cbank0 sizes, the
parameter window, pointer ordinals, scalar→uniform-dword mapping,
`rows_per_group`), and the serialized **ir3 program blobs**. The image is
generated *on the host*: `tools/generate.c` + `tools/Makefile.host` compile
`shaders/*.comp` (GLSL compute) through the shared mesa front end and the
freedreno/ir3 back end, then pack the records. `image.c` validates
aggressively at load (local-size product ≤ 256, 8-byte-aligned blobs, blob
size ≥ `adreno_prog_blob_t`, parameter count/size caps) and uploads each
blob through `g2d_cl_program`.

**Memory.** Allocations come from 64 MB physically-contiguous shm pools
(1 MB minimum allocation, 256-byte alignment); a 256-byte uniform shm
carries scalar arguments. `CUdeviceptr` is the host virtual address of the
pool slice — the GPU reads the same physical pages (zero copy, CB0
identity-mapped).

**Launch: deferred, batched, chained.** A launch is *queued*, not
submitted: `q8b_launch` converts the CUDA grid into workgroups (honoring
the record's `local_size` and `rows_per_group` override), binds pointer
arguments as shm subranges and scalars as uniform dwords, then calls
`g2d_cl_dispatch_deferred`. Small launches (≤ 128 workgroups) collect into
a batch of up to `G2D_CL_BATCH_MAX` (8) and flush together through
`g2d_cl_dispatch_batch` — one doorbell, one fence. The flush happens
before the CPU touches device memory (`memcpy`/`free`/`ctx_sync` all call
`q8b_finish` first), because a queued launch may still be running.
Two environment knobs make A/B testing trivial: `KUDA_Q8B_SYNC=1` runs
every launch to completion; `KUDA_Q8B_BATCH=0` gives every launch its own
driver round trip.

The submission layer was further tuned with **chained IBs** (launches of
one decode step build into a single Indirect Buffer while the previous
submission is still executing) and **ring queueing** (a second staging IB
rings the doorbell before waiting on the previous fence). Board A/B
numbers are in
[`q8b-kuda-gemv-optimization.md`](../../hardwares/qcom/8gen3/docs/q8b-kuda-gemv-optimization.md).

**The operator set is an LLM decode stack.** `shaders/` contains `vec_add`,
`vec_mul`, `gemv`, `rmsnorm`, `add_rmsnorm`, `silu`, `silu_mul`, `rope_*`
(rotary position embedding variants), `argmax_f32`,
`attention_decode_gqa(_sc)` (grouped-query attention), and quantized GEMV
kernels `q4k_gemv(3)` / `q6k_gemv(3)` / `q4k_row` / `q6k_row` for llama.cpp
K-quant weights. Four more shaders cover the newer families:
`ssm_conv_silu` (causal conv + SiLU gate), `gdn_step` (gated delta-net
step), `rope_neox_part` (partial GPT-NeoX rotary) and `sigmoid_mul`
(output gate); with them the image holds 42 kernels (`ops.q8b` 210440 B,
md5 `ac54ebe3…`), and `LLM_ONLY=qwen4exp llm --selftest
/lib/kuda/ops.q8b` completes that section on the Q8B with
`selftest: 478 passed, 0 failed` (`LLM_SPEC_K=2`). Measured on the Radxa
Dragon Q8B (Adreno 690), from the board reports linked above:

| Workload | Result |
|---|---|
| `vec_add` streaming bandwidth (reference) | 46.69 GB/s |
| Llama-3.2-1B Q4_K_M decode | ~50.7 tok/s (16-token and 96-token rounds agree) |
| Qwen3-4B Q4_K_M decode | ~15.6–15.9 tok/s |
| chain / ring A/B | 49.12 vs 48.45 tok/s; 49.60 vs 49.07 tok/s |

The reports are explicit that these are *measured* numbers for the current
implementation, not hardware peak claims — the quantized GEMV kernels run
at 42–45 GB/s against the 46.69 GB/s streaming reference, and the remaining
per-step gap is itemized there.

## 28.6 GA10B: shared cubin/QMD machinery and the Orin KUDA BSP

`ga10b_compute.c` parses real nvcc sm_87 cubins and builds QMD v3.0
launches with the host-tested cubin parser and QMD builder from
`projects/kuda` (its header comment names `libs/kuda/src/cubin.c`,
`qmd.c`), sharing the cbank0 parameter-window convention (`param_base`
0x160) that the KUDA core also uses. `vectorAdd` is board-verified
([27.5](27-gpu.md)).

On Orin Nano this machinery is now wrapped by a real **KUDA BSP**
([`hardwares/nvidia/orin.nano/system/libs/kuda/src/backend.c`](../../hardwares/nvidia/orin.nano/system/libs/kuda/src/backend.c)):
it fills the same backend vtable as the Adreno BSP over the `ga10b`
driver, including the graph callbacks — instantiation pre-builds QMD
templates per node and a graph exec replays the whole batch with one
doorbell ([32.6](32-kuda-graph.md)). On machines without any BSP, KUDA
apps still run on the built-in CPU simulator.

### The SpacemiT K3 RVK path: compiled CUDA on the A100 cores

The K3 BSP
([`k3_kuda_backend.c`](../../hardwares/spacemit/k3/system/libs/kuda/src/k3_kuda_backend.c))
adds a third hardware family: it loads **kudacc-compiled `.rvk` /
`.kfatbin` modules** — RV64+RVV PIC (Position-Independent Code) images,
`rvk_image` ABI v5 — and executes them on the 8× A100 AI cores
(RVV 1.0 VLEN=1024 + SpacemiT IME2 matrix extension). The kernel
discovers the A100 TCM (Tightly-Coupled Memory) window from the board FDT
and allows userspace mapping; the BSP adds an IME2 weight tile cache.
ABI v5 `hw_caps` lets a newer image probe IME2 at load time and fall back
to plain RVV on older BSPs. `k3_rvk_check` verifies the operator set on
board (per-operator error checks + 8× A100 microbenchmarks,
`K3_RVK_CHECK_ALL_PASSED`), and `projects/llm` runs GGUF inference on the
same compiled modules. Build/QEMU/board flow: the
[K3 Quickstart](../../hardwares/spacemit/k3/docs/QUICKSTART.md); the
compiler side is [31.2](31-kudacc.md)'s RISC-V branch.

### The raspi5 V3D path: kudacc-compiled QPU kernels on VideoCore VII

The raspi5 BSP
([`backend.c`](../../hardwares/raspi5/system/libs/kuda/src/backend.c))
adds the VideoCore VII **V3D 7.1** compute block as a fourth hardware family,
riding the same `g2dd` / `g2dclient` CL transport as the Adreno BSP and the
OpenCL/Vulkan compute paths ([27.4](27-gpu.md)).

**Probe & device model.** `v3d_probe` requires `g2d_get_version() == 71`
(`V3D_ENABLE=0` forces the CPU simulator). The device model reports the CSD
shape honestly: 256 threads/block, warp size 16 (QPU lanes), **zero shared
memory** (the CL route declines it), 4 SSBO binding points, 8 GB total.

**Operator images: `ops.v3d`.** The BSP consumes a `KVD7`-magic image
([`v3d_kuda_image.h`](../../hardwares/raspi5/system/libs/kuda/include/v3d_kuda_image.h)):
a header, one record per kernel (name, `local_size`, parameter window at
`param_base` 0x160, pointer ordinals, scalar→uniform-dword mapping,
`rows_per_group`, `grid_stride`, spill size) and the compute-only QPU program
blobs. The image is compiled **by kudacc itself** (`kudacc --target raspi5`,
[31.2](31-kudacc.md)): the same `ops/*.cu` source, through the shared
`pglcompiler` frontend and the machine's `v3dcompiler` (NIR → V3D 7.1 QPU).
Kernels outside the V3D CL subset (shared memory, warp shuffle, >4 pointers,
>256 threads) are omitted at compile time with an explicit notice — the
current ops source omits 19 kernels and the shipping image carries 55
(including the q6k pad-layout word-load twins `q6k_gemvw`/`q6k_roww` and
the no-shared-memory `argmax_f32_parts` below).

**Device argmax without shared memory.** The classic `argmax_f32` is omitted
on V3D because its reduction uses shared memory. A `#ifdef KUDACC_V3D` twin,
`argmax_f32_parts` (`__launch_bounds__(256)`, no shared memory), has 1024
threads stride over the logits and each write one `(value bits, index)` pair
via a local union bitcast (kudacc has no `__float_as_int` builtin); the llm
engine aliases it when `argmax_f32` is absent and reduces the 1024 pairs on
the host with the same NaN/tie rules. With an argmax kernel loaded, greedy
decode stays on the device (`gpu_greedy`) and MTP speculative drafting turns
on; on platforms with host-only greedy decode the llm selftest gates the
MTP-drafting and MTP-checkpoint checks off instead of reporting failures.

**Launch: synchronous, with grid collapse.** Unlike Adreno's deferred ring,
the V3D CSD engine is a synchronous submit/wait engine — every
`g2d_cl_dispatch` runs to completion, and this machine's `bsp_cl` carries no
`BSP_CL_DEFERRED`, so the backend never uses the batch/defer services.
Two launch-shape levers are built into the record:

- `rows_per_group` — the launcher sizes the grid to one pass over the rows,
  whatever grid the caller picked;
- `grid_stride` (the `// v3d_grid_stride` source pragma) — the CSD charges a
  fixed ~0.9 µs setup per workgroup, so a grid-stride kernel's dispatch is
  collapsed to `V3D_GS_MAX_WG = 24` persistent workgroups (2 per QPU × 12
  QPUs). The vec_add sweep measured ~8.9 GB/s collapsed vs ~2.5 GB/s for the
  un-collapsed thousands-of-groups launch.

`gridDim`/`blockDim` ride **ordinary uniforms** (`u_gdim*`/`u_bdim*`): the
CSD QUNIFORM interpreter has no num-workgroups slot, so the record carries
their reflected dword offsets and the launcher packs the reshaped grid /
baked block shape per launch. Programs upload lazily on first launch into a
client-side LRU (12 residents) because the daemon's program cache is a small
shared resource (16 slots, raster clients included). Memory comes from the
same 64 MB physically-contiguous shm pools as the Adreno BSP (zero copy;
`KUDA_V3D_POOL=1` routes every allocation through the pool). The graph
callbacks are filled: replay rides the same `v3d_launch` dispatch
([32](32-kuda-graph.md)).

**Board-verified.** `/bin/kuda_vec_add` checks the subset operator set
against independent CPU references — including 15 differential cases for the
q6k pad word-load twins (ends `RASPI5 V3D KUDA vec_add PASS`),
`/bin/kuda_graph` prints `RASPI5_V3D_GRAPH_OK`, and `projects/llm` runs GGUF
inference on the same image: the 14-family baseline was **0 FAIL / 504 PASS**;
after the no-shared-memory `argmax_f32_parts` twin (55-kernel image, 218844 B,
md5 `8c409ba4…`) greedy decode runs on device and MTP speculative drafting is
on — the 2026-12-26 re-tested subsets pass **432/0** (`qwen35`) and **700/0**
(`llama,gemma4,qwen3`, substring also selects qwen35), with draft/verify and
the MTP checkpoint steps green. The engine repacks Q6_K weights to a 212-byte 4-aligned
block layout at upload (`LLM_Q6PAD=0` falls back), so the q6k word-load
kernels stream at **1.06 GB/s vs the byte-wise 0.43** — a small synthetic
model decoded at ~15.5 tok/s after the repack, then **~18.6 tok/s** with the
multi-core CSD issuance window (`csdsgid`, default-on), and now
**~23.4 tok/s** (prefill ~39.1) after the kudacc word-index fix + attention
online softmax. Streaming `vec_add` measures ~11.1 GB/s with multi-core
issuance. Build/SD/boot flow and the full measurement log (the q4k
word-load + affine-factoring A/B, the q6k 212-byte pad repack, `csdsgid`,
and the compiler fix + online softmax): the
[raspi5 KUDA step-by-step guide](../benchmark/raspi5-kuda-step-by-step.md).

### The Strix Halo gfx1151 path: KUDA riding the GUI daemon's CL transport

The AMD Strix Halo BSP
([`backend_g2d.c`](../../hardwares/amd/strix.halo/system/libs/kuda/src/backend_g2d.c))
adds the Radeon 8060S (RDNA 3.5, gfx1151) — and the first KUDA backend
that **does not own the GPU**. The board boots with the GUI enabled and
`g2dd` already owns the MES compute queue; MES accepts one queue setup
per boot, so a second exclusive owner is impossible. Instead of
re-initializing the hardware, this backend rides the daemon's existing
CL transport (selected with `make KUDA_BACKEND=backend_g2d`; the default
`backend` remains the exclusive direct path used by the native
`llm`/kudacc stack):

- **New verb, same channel.** `G2D_DEV_CNTL_CL_DISPATCH_KARG`
  ([`g2dclient.h`](../../system/gui/libs/g2dclient/include/g2dclient/g2dclient.h))
  carries a raw kernel-argument block to `g2dd`, whose handler
  ([`bsp_cl_dispatch_karg`](../../hardwares/amd/strix.halo/system/libs/bsp/src/bsp_cl.c))
  maps the pointer bases into the GPU's GART and launches on the shared
  CP ring — the same ring the GUI's 2D/3D work uses.
- **Client VAs, physical launches.** `kuMemAlloc` returns a client VA
  backed by the kernel's **`sys_dma` pool** (`dma_alloc`): allocations
  ≥1 MB get a dedicated physically-contiguous run, smaller ones share
  32 MB dma-backed bump pools that are returned to the kernel when the
  last slice frees. This memory lives outside the GUI's shm window, and
  its capacity is the `kernel.conf contig_phy_range` span (queried at
  runtime via `sys_get_sys_info`, raisable toward board RAM) — large
  enough for device-resident multi-GB models. The torch subset fills
  kernel pointer parameters with that raw dptr, so the backend's launch
  path resolves each pointer to its physical base through its
  allocation table before sending; the daemon maps *physical* bases.
  Skipping this translation makes the shader read garbage and wedges
  the queue.
- **Operator image.** `ops.gfx1151` is compiled by kudacc's AMDGPU
  target from the shared `ops_all.cu` ([31](31-kudacc.md)); the BSP
  parses the same record format as the native `llm` path.
- **Coexistence contract.** Compute dispatches and GUI rendering share
  one queue and one submit lock; fence waits park on the timer (a short
  spin, then 1 ms sleeps) so an idle daemon costs ~0% CPU. Because MES
  state is set up once per boot, swapping the daemon binary requires a
  reboot, not a hot restart.

**Board-verified.** On the Strix Halo board with the GUI live: torch
`matmul` results are exact (ones(256)² = 256; arange(4)² matches a
pure-Python reference), and the SGLang subset's 39-case suite passes in
0.94 s on the real GPU (device `AMD Radeon 8060S (gfx1151, Strix Halo)`)
while `g2dd` idles at 0% CPU and the window system keeps rendering
([34](34-sglang.md)). The vLLM/SGLang subsets also run a real ~800 MB
Llama-3.2-1B GGUF fully device-resident in this `sys_dma` memory —
weights, KV cache and rope tables stay out of the process heap
(python3 heap 43 MB) — served over HTTP from the board
([30](30-vllm.md), [34](34-sglang.md)).

### The Apple M4 AGX path: dynamic shader registration on the daemon transport

The M4 BSP
([`backend.c`](../../hardwares/apple/m4/system/libs/kuda/src/backend.c),
[`image.c`](../../hardwares/apple/m4/system/libs/kuda/src/image.c)) is the
second backend that **does not own the GPU** — like Strix Halo it rides
`g2dd`, which already holds the AGX submission queue from boot. What is new
is that compute shaders are **registered at runtime, not baked into a fixed
table**.

- **The `m4k` image.** `kudacc --target apple.m4` produces `ops.m4`: a
  header (magic, version, kernel count) plus one record per kernel carrying
  the main/launch blobs, resource bindings, uniform dword indices and the
  compiled local shape. `m4_module_parse` validates the whole structure
  before anything reaches the GPU: record bounds, 8-byte alignment of
  `main`/`launch`, `resource_count ≤ 7`, `uniform_dwords ≤ 64` with every
  dword index inside that window, pointer/scalar ordinals, params inside
  `param_total`, and `code_entry < main_bytes`.
- **Lazy registration.** `m4_shader_register` allocates an AGX dynamic slot
  per kernel on first use, through the `KLLM_REGISTER` verb on the g2dd
  transport. `g2dd_handle_kllm_register`
  ([`g2dd.c`](../../system/gui/drivers/g2dd/g2dd.c)) treats the client blob as
  untrusted and re-validates it — magic, `cmd_bytes` in
  `[sizeof(hdr), 1 MB]`, `cmd_va` inside the `sys_dma` window, then a
  `g2d_dma_map` of the rounded size — before `bsp_g2d_kllm_register`
  re-checks offsets, sizes, alignment, `code_entry`, local size ≤ 1024 and a
  NUL-terminated name, and `agx_shader_register` re-checks
  `resource_binding[i] ≤ 7`. The launch blob shape must equal
  `82 + 24 × N` exactly.
- **Launch normalization.** `m4_launch` re-derives the workgroup count as
  `ceil(grid × block / compiled local_size)`, where `local_size` comes from
  `__launch_bounds__` (default **128**), and exposes `gridDim`/`blockDim`
  through the params UBO (`u_gdim` = group count, `u_bdim` = compiled local
  shape) so `gridDim × blockDim` still equals the total thread count for
  grid-stride bodies. `rows_per_group` kernels are sized from their ROWS
  parameter instead. This makes a caller's wave64-tuned launch *safe*, but
  not necessarily *efficient* — see §31.7.
- **Shader-table cap: 64 distinct kernels per daemon lifetime.** The dynamic
  table holds 64 slots (`AGX_DYN_SHADER_MAX`); identical re-registrations are
  deduplicated by content hash, but there is no unregister verb, so
  registering more than 64 distinct kernels in one `g2dd` lifetime eventually
  returns `LAUNCH_OUT_OF_RESOURCES`.
- **Deferred batching: one round trip per token, not per launch.** Each
  `kuLaunchKernel` appends its job and params page to a per-context batch
  command buffer; the queue is flushed as a single `g2d_kllm_submit`
  carrying up to **195 chained jobs** (`M4_KLLM_BATCH_MAX`) in one firmware
  Work, which `g2dd` runs to completion inside its `agx_dispatch_kllm`.
  The flush happens at every sync, device-memory access or when the batch
  is full. A per-launch submit was measured at ~1.4 ms per round trip;
  batched, the marginal cost is **~6.3 µs per job** — batching the whole
  decode token (~123 launches) into one round trip is what makes the
  compute path usable. Streams, events and timestamps are no-ops;
  `m4_graph_exec` loops `m4_launch` per node into the same batch.
- **Device memory.** `m4_mem_alloc` returns 16 KiB-aligned `dma_alloc`
  memory, and `m4_gpu_map` hands out GPU VAs from a bump window at
  `0x4000000000`. `m4_module_unload` frees only the client id table.
- **Declared width narrowing.** kudacc has no int64/fp64 lowering, so
  `size_t` weight offsets are computed in 32 bits. That is fine below 4 GB
  per tensor and overflows above it.

**kllm routing.** The M4 build uses `-DKLLM_SHARED_OPS=1` (which forces
`amd_ = true`, selecting the shared-ops binding path) and
`-DKLLM_NO_SHARED_POOL=1`, with `GPU_LIBS=-lkudabsp -lg2dclient`; `ops.m4`
is staged as `/models/kllm_ops.cubin`. That path looks up **125** kernel
names — 15 required `LOOKUP`s plus 110 optional `LOOKUP_OPT`s — of which
**22** exist in `ops.m4`: all 15 required ones resolve (so init succeeds),
but every AMD fused fast path is absent and kllm silently runs the unfused
fallbacks.

**Status: device-verified.** The 70-kernel `ops.m4` (915258-byte `m4k`
payload) passes the on-board `kuda_vec_add` CPU-twin suite, and the `llm`
decode path runs on the AGX with bit-exact token ids at **204–206 tok/s**
tg127 (7.2× over the 28.19 tok/s unoptimized baseline); the 17 omitted
kernels each carry an explicit reason. Build, deploy, expected results and
the full optimization ladder are in the
[M4 benchmark guide](../benchmark/apple-m4-kuda-step-by-step.md); the efficiency
comparison against Strix Halo is in [31 kudacc](31-kudacc.md).

## 28.7 Trying it

Build (8gen3, from the repository root):

```sh
# core + BSP + default ops.q8b image
make -C hardwares/qcom/8gen3/system/libs kuda HW=8gen3 ARCH=aarch64
# board test app (built after gui libs install libg2dclient)
make -C hardwares/qcom/8gen3/system/libs kuda HW=8gen3 ARCH=aarch64 test
# regenerate the operator image after editing shaders/*.comp (host toolchain)
make -C hardwares/qcom/8gen3/system/libs/kuda -f tools/Makefile.host image
```

Run on the board (the `.rd` profile in
[`q8b-kuda-test-flow.md`](../../hardwares/qcom/8gen3/docs/q8b-kuda-test-flow.md)
starts `g2dd` with `ADRENO_ENABLE=1`):

```sh
kuda_vec_add /lib/kuda/ops.q8b            # correctness: CPU twin vs GPU
kuda_vec_add /lib/kuda/ops.q8b --bench    # per-shape ms/iter and GB/s
KUDA_BENCH_FILTER=scan ...                # single-weight shaders only
KUDA_BENCH_FILTER=k3_ ...                 # fused kernels (GB/s output)
KUDA_Q8B_SYNC=1 ...                       # synchronous launches (debug/A-B)
```

The test app loads the image through `kuModuleLoad`, looks up kernels with
`kuModuleGetFunction`, and checks GPU results against a CPU reference —
the same discipline as `vktest`/`cltest`. Without `ADRENO_ENABLE` (or on a
machine without the BSP), `kuInit` transparently lands on the simulator and
the same source still runs.

Build and run (raspi5):

```sh
# core + BSP + ops.v3d (the IMAGE rule builds host kudacc, then compiles
# projects/kuda/scripts/ops_all.cu with --target raspi5)
make -C hardwares/raspi5/system/libs/kuda ARCH=aarch64 HW=raspi5
make -C hardwares/raspi5/system/libs/kuda ARCH=aarch64 HW=raspi5 test
# on the board (g2dd running, V3D 7.1):
kuda_vec_add /lib/kuda/ops.v3d            # correctness + perf harness
kuda_graph                                # prints RASPI5_V3D_GRAPH_OK
llm --selftest /lib/kuda/ops.v3d          # GPU-vs-double gate (incl. qwen35/qwen4exp)
```

The first framework-level consumer of this layer is the PyTorch-compatible
inference subset (`projects/PyTorch`): ordinary `torch` Python code dispatches
through the same operator family on the CPython 3.12 port — see
[29 PyTorch on KUDA](29-pytorch.md).

## 28.8 kudacc: an in-house nvcc-compatible device compiler

Everything above consumes *prebuilt* operator images: `generate.c` compiles
hand-written `shaders/*.comp` for the Adreno BSP, and the GA10B path parses
nvcc- or kudacc-produced cubins. [`projects/kudacc`](../../projects/kudacc/README.md)
removes both external dependencies: it compiles the **same single-source
`.cu` kernels** the CPU simulator builds as C twins
(`projects/kuda/libs/kuda/ops/*.cu`) straight to per-platform GPU binaries
with **no NVIDIA toolchain and no hand-written `kernel_spec[]` tables**.
**Status: GA10B board-verified, raspi5 board-verified, Adreno 690
board-signed-off, RV64+RVV QEMU- and K3-board-verified, AMD gfx1151
board-verified** — the compiled
operator set is bit-exact against an nvcc reference on Orin Nano (opseq) and
decodes Llama at ~19 tok/s; on raspi5 the V3D image passes the on-board
correctness suite and drives quantized LLM decoding (28.6); on Adreno 690
on-device numerical equivalence is board-signed-off (68-kernel image greedy
ids bit-exact, pp/tg matching and beating the baseline; real-model speed
pending); the RV path (`kudacc-rv`) passes
QEMU verification at VLEN=1024/256 plus `k3_rvk_check` on the K3 A100
cores, with GGUF LLM inference on the compiled images; the AMD backend
(`kudacc-amdgpu`, `--target strix.halo|gfx1151`) compiles the preprocessed
CUDA TU through LLVM's AMDGPU device path into a standalone `ops.gfx1151`
image, board-verified on the Radeon 8060S for both the native `llm` path
and the g2dd-transport framework stack (28.6); see
[31 kudacc](31-kudacc.md) for the current verification status.

```
.cu ── host cc -E -nostdinc (include/ stub headers)
    ── kfe        CUDA C parser (fork of opencl clc) → AST
    ── codegen    GLSL ES 3.10 compute per kernel + kmeta sidecar
    ── kudacc-nv  pglcompiler FE + nvcompiler     → sm_87 SASS → cubin
    ── kudacc-qc  pglcompiler FE + adrenocompiler → ir3/a6xx  → Adreno image
    ── kudacc-v3d pglcompiler FE + v3dcompiler    → V3D 7.1 QPU → v3d image
    ── kudacc-rv  RV64/RVV C99 codegen + cross cc + ld.lld → .rvk PIC image
    ── kudacc-amdgpu  LLVM AMDGPU device cc (HIP mode) + llvm-mc → gfx1151 image
    ── kfatbin pack {sm_87 entry, adreno entry, v3d entry, rvk entry}
libkuda: kfatbin probe/select by backend arch → existing module_load_image
```

**One frontend, five backends, one container.** The driver
([`src/driver.c`](../../projects/kudacc/src/driver.c)) mirrors nvcc's phase
design: preprocess with freestanding stub headers, parse CUDA with `kfe`,
emit GLSL ES 3.10 plus a binary metadata sidecar
([`src/kmeta.h`](../../projects/kudacc/src/kmeta.h)), then spawn one backend
executable per target. The backends are **separate executables** because
`nvcompiler`, `adrenocompiler` and `v3dcompiler` each define the `pglc_*`
contract symbols and cannot link into one binary. They never re-parse CUDA:
they compile the
embedded GLSL through the shared `pglcompiler` frontend, reflect scalar
uniforms (`p<ordinal>`) to dword offsets, remap SSBO bindings, and pack the
artifact. The RV backend (`kudacc-rv`) skips the GLSL stage and emits
freestanding RV64/RVV C99 instead ([31.2](31-kudacc.md)). The AMD
backend (`kudacc-amdgpu`) also bypasses the GLSL waist: it takes the
preprocessed CUDA TU through LLVM's AMDGPU device compilation into a
standalone `ops.gfx1151` image, outside the default `all` pack (28.6).
The default output is a `.kfatbin` holding the per-target entries;
`libkuda`
selects the one matching the active backend arch at load time, so a single
image runs on Orin Nano, 8gen3, raspi5 *and* the SpacemiT K3.

**gridDim / blockDim without a format bump.** Codegen emits `gridDim` as
`u_gdimx/y/z` uniforms and `blockDim` as `u_bdimx/y/z` runtime uniforms. The
nv and qc backends rewrite the `u_gdim` loads to `load_num_workgroups`, which
each backend reads from the dispatch grid the launcher already fills — nv
from the QMD grid fields (`c[0][0x0c]`), qc from the ir3
`IR3_DP_CS(num_work_groups_x)` driver param the `g2dd` daemon fills per
dispatch (`adreno_3d.c`). The v3d backend keeps them as ordinary uniforms
(the CSD has no num-workgroups QUNIFORM) and the launcher packs the values
per launch. This reuses the *existing* grid
fields on both GPU targets: no Adreno record-format change, no launch-path change,
and `generate.c` v1 images keep loading unchanged.

**Build, test, use** (host clang/gcc only; not part of the EwokOS image):

```sh
make -C projects/kudacc            # bin/kudacc + kudacc-nv + kudacc-qc + kudacc-v3d + kudacc-rv
make -C projects/kudacc test       # host suites: kfe / scope / codegen / pack
make -C projects/kudacc check-ops  # compile ops_all.cu for the GPU targets + validate
# regenerate the shipping multi-arch image:
projects/kuda/scripts/build_kfatbin.sh   # → projects/kuda/cubin/ops.kfatbin
```

`check-ops` runs the whole pipeline on the real ops TU (33 kernels, 0 TU
failures) and validates each artifact against its loader contract:
`verify_multi` parses the cubin with the **real** `projects/kuda`
`cubin_parse`; `verify_q8b` checks the Adreno image against the exact structural
contract of `image.c q8b_module_parse`; `verify_v3d` mirrors the raspi5
loader's validation and cross-checks the V3D subset policy against the
sidecar. On-device numerical equivalence on Adreno is
board-signed-off (2026-12-17: the 68-kernel image's greedy ids are bit-exact
against the baseline, see Ch. 31); the v3d image is board-verified on raspi5 (28.6).

The CLI is nvcc-shaped from day one (`-o/-I/-D/-U/-E/-std/-arch=sm_87/
-gencode/-cubin/-fatbin`, plus the
`--target qcom8gen3|orin.nano|raspi5|riscv64|spacemit.k3|all`
extension); semantics-changing flags (`-use_fast_math`, `--fmad=false`, …)
and host-phase flags (`-c`, `-rdc=true`, `-ptx`, …) are declined with
diagnostics. **M1** is device compilation of the entire in-tree `extern "C"`
C-style subset (no templates/WMMA/double); **M2** adds host compilation and
`<<<grid,block,smem,stream>>>` lowering to `kuLaunchKernel`; **M3** grows
templates, fp16, `-ptx`, WMMA and more archs through the same GLSL stage.
See the [kudacc README](../../projects/kudacc/README.md) for the full CLI
matrix and milestone detail, and the dedicated chapter
[31 kudacc](31-kudacc.md) for a stage-by-stage walk of the unified-compilation
architecture (with diagrams) and its current development/verification status.

---

Back to [27 GPU Support Across the Mainstream Platforms](27-gpu.md) for the
graphics side of the same stack; the CUDA-compatible graph feature has its
own chapter, [32 KUDA Graphs](32-kuda-graph.md); unfamiliar abbreviations
are in the [glossary](99-glossary.md).