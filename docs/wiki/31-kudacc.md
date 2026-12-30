# 31 kudacc: A Fully In-House, Cross-Platform CUDA Compiler

> Language: **English** | [中文](31-kudacc.zh.md)
>
> Goal: understand `projects/kudacc` — an nvcc-shaped device compiler that
> turns **one** CUDA source into device binaries for **six target
> families** (NVIDIA GA10B / sm_87, Qualcomm Adreno 690, Broadcom
> VideoCore VII / V3D 7.1 on raspi5, RV64+RVV /
> SpacemiT IME2 on the K3 A100 cores, AMD Radeon 8060S / gfx1151 on
> Strix Halo, and Apple AGX / Apple9 on the M4), with the entire CUDA compilation
> pipeline written in-house and **no dependency on NVIDIA's proprietary
> toolchain** (the AMD route rides LLVM's AMDGPU device compilation).
> This chapter walks the unified-compilation
> architecture stage by stage, with concrete diagrams.
>
> **Status: in development, with GA10B, raspi5, Adreno 690, AMD
> Strix Halo and Apple M4 board-verified.**
> The M1
> device-compilation pipeline is implemented and host-validated (the whole
> in-tree operator subset compiles on both targets and every artifact passes
> its loader's structural contract). On GA10B (Orin Nano) the kudacc-compiled
> operator set is now **board-verified bit-exact** against an nvcc reference
> (the opseq differential suite; the few declared divergences are tracked in
> §31.9) and drives coherent LLM decoding at ~19 tok/s; on Adreno 690 (8gen3
> board) on-device numerical equivalence is **board-signed-off**: greedy
> decode ids of the 72-kernel q8b image are bit-exact against the generate.c
> baseline, and synthetic-model pp/tg are at parity with the hand-written
> baseline (pp −0.1%, tg +0.6%; §31.7). The V3D backend (`kudacc-v3d`,
> `--target raspi5`) compiles the subset that fits the V3D CSD CL route
> (≤4 SSBO pointers, no shared memory, no shuffle, ≤256 threads) into a
> 55-kernel `ops.v3d` image (19 kernels omitted; including the
> no-shared-memory `argmax_f32_parts` twin that keeps greedy argmax on device
> and enables MTP speculative drafting) that is **board-verified on raspi5**:
> the on-board correctness suite passes, the 14-family baseline selftest was
> 0 FAIL / 504 PASS and the 2026-12-26 re-tested subsets pass with 0 FAIL
> (qwen35 432 PASS; llama+gemma4+qwen3 700 PASS), and quantized LLM decoding
> runs on the compiled image at ~23.4 tok/s on the small synthetic model
> after the q6k pad repack, multi-core CSD issuance and the word-index fix +
> attention online softmax (§31.7). The RV64+RVV backend (`kudacc-rv`,
> `--target riscv64|spacemit.k3`) is QEMU-verified end to end (built-in ops
> plus 57 custom CUDA kernels at VLEN=1024 and VLEN=256) and board-verified
> on the SpacemiT K3 by `k3_rvk_check`, with GGUF LLM inference running on
> the compiled images. The AMD backend (`kudacc-amdgpu`,
> `--target strix.halo|gfx1151`) takes the preprocessed CUDA TU through
> LLVM's AMDGPU device compilation (clang HIP device mode + llvm-mc,
> LLVM ≥ 23) into a standalone `ops.gfx1151` image — outside the default
> `all` kfatbin pack — board-verified on the Radeon 8060S: it drives the
> native `llm` decode path and, through the g2dd-transport KUDA BSP, the
> torch/vLLM/SGLang framework stack with the GUI live ([28.6](28-kuda.md)).
> The Apple backend (`kudacc-m4`, `--target apple.m4`) is the sixth: it
> drives the same kmeta sidecar through the shared `pglcompiler` frontend
> and the vendored Apple9 `agxcompiler` into an `m4k` image and is now
> **board-verified** — the 70-kernel `ops.m4` drives `llm` decode on the
> M4's AGX with bit-exact token ids at 204–206 tok/s tg127 after the
> split-K / split-reduction optimization campaign (§31.7,
> [M4 benchmark guide](../benchmark/apple-m4-kuda-step-by-step.md)).
> The host-compilation / launch-lowering
> milestones are still ahead. Read this as a working design report, not a
> finished product.
>
> Read [28 KUDA](28-kuda.md) first for the driver-API layer and the
> backend image formats this compiler feeds; [27 GPU Support](27-gpu.md) for
> the in-tree mesa-derived shader compilers the backends reuse. Terminology
> is in the [glossary](99-glossary.md).

## 31.1 The problem: two external dependencies

Before kudacc, getting the KUDA operator set onto silicon needed two things
that lived **outside** the project's own build:

1. **NVIDIA's `nvcc`** (run inside an OrbStack VM) to compile the `.cu`
   kernels into sm_87 cubins for the GA10B path.
2. A **hand-written `kernel_spec[]` table** in
   [`tools/generate.c`](../../hardwares/qcom/8gen3/system/libs/kuda/tools/generate.c)
   that described each Adreno kernel's parameters by hand, paired with
   hand-written `shaders/*.comp` GLSL — a second, parallel source of truth
   for the same operators.

So one operator family had two compile flows, two parameter descriptions,
and a hard dependency on a proprietary compiler plus a VM. kudacc's goal is
to collapse that into **one source, one frontend, one machine-neutral
intermediate, and a per-target backend** — all built from in-tree sources
with the host C/C++ compiler:

```
one .cu  ──►  one in-house frontend  ──►  one neutral IR  ──►  N backends  ──►  one container
```

"Unified compilation" here means precisely this: the CUDA-specific work
(parsing, lowering, parameter layout, work-group shape) happens **once**, in
a machine-independent form; only the final GLSL→ISA step is per-platform.

## 31.2 The architecture at a glance

The shape is an hourglass: many CUDA kernels narrow to one neutral
intermediate, then widen again to per-target binaries.

```
                          one CUDA source (.cu)
                                   │
                 host cc -E -nostdinc  (include/ stub headers)
                                   │  preprocessed TU (.i)
                                   ▼
                  ┌─────────────────────────────────┐
                  │  kfe — in-house CUDA frontend    │  fork of opencl clc
                  │  lex / parse / types / builtins  │  → AST (kfe_program)
                  └─────────────────────────────────┘
                                   │
                                   ▼
                  ┌─────────────────────────────────┐
                  │  codegen — CUDA → GLSL ES 3.10   │  one compute shader
                  │  + kmeta binary sidecar          │  per __global__ kernel
                  └─────────────────────────────────┘
                                   │
            machine-neutral IR: GLSL text + kmeta records (the waist)
                                   │
            ┌──────────────────────┼──────────────────────┐
            ▼                      ▼                      ▼
   ┌─────────────────┐   ┌─────────────────┐   ┌──────────────────┐
   │ kudacc-nv       │   │ kudacc-qc       │   │ kudacc-v3d       │
   │ pglcompiler FE  │   │ pglcompiler FE  │   │ pglcompiler FE   │
   │ → NIR           │   │ → NIR           │   │ → NIR            │
   │ gridDim →       │   │ gridDim →       │   │ gdim/bdim stay   │
   │ num_workgroups  │   │ num_workgroups  │   │ uniforms         │
   │ nvcompiler →    │   │ adrenocompiler →│   │ v3dcompiler →    │
   │ sm_87 SASS      │   │ ir3/a6xx        │   │ V3D 7.1 QPU      │
   │ nv_cubin_build  │   │ pglc_program_   │   │ v3d image pack   │
   │ _multi          │   │ serialize       │   │ (subset gate)    │
   └─────────────────┘   └─────────────────┘   └──────────────────┘
            │ cubin (arch 87)     │ adreno (arch 690)  │ v3d (arch 71)
            └──────────────────────┼──────────────────────┘
                                   ▼   (+ kudacc-rv .rvk entry, arch 900)
                  ┌─────────────────────────────────┐
                  │ kfatbin pack — "KFAT" container  │
                  │ { 87 cubin, 690 adreno, 71 v3d,  │
                  │   900 rvk }                      │
                  └─────────────────────────────────┘
                                   │ ops.kfatbin
                                   ▼
                  ┌─────────────────────────────────┐
                  │ libkuda: kfatbin_probe / select  │
                  │ by the active backend image_arch │
                  └─────────────────────────────────┘
                     │                  │                │
                     ▼                  ▼                ▼
           GA10B module_load   adreno module_load   v3d module_load
           (Orin Nano, sm_87)  (8gen3, Adreno)      (raspi5, V3D 7.1)
                               (+ K3 rvk module_load, RV64+RVV)
```

Every box maps to a real file:

| Stage | File |
|---|---|
| Driver / phase orchestration | [`src/driver.c`](../../projects/kudacc/src/driver.c) |
| CUDA frontend (AST) | [`src/kfe/`](../../projects/kudacc/src/kfe/kfe.h) (`kfe_lex/parse/types/builtins`) |
| GLSL codegen + sidecar | [`src/codegen/glsl.c`](../../projects/kudacc/src/codegen/glsl.c), [`src/kmeta.h`](../../projects/kudacc/src/kmeta.h) |
| NVIDIA backend | [`backends/nv/main.c`](../../projects/kudacc/backends/nv/main.c) |
| Adreno backend | [`backends/qc/main.c`](../../projects/kudacc/backends/qc/main.c) |
| V3D backend | [`backends/v3d/main.c`](../../projects/kudacc/backends/v3d/main.c) (`kudacc-v3d`) |
| v3d image format | [`hardwares/raspi5/system/libs/kuda/include/v3d_kuda_image.h`](../../hardwares/raspi5/system/libs/kuda/include/v3d_kuda_image.h) |
| v3d host structural check | [`tests/verify_v3d.c`](../../projects/kudacc/tests/verify_v3d.c) |
| Apple M4 backend | [`backends/m4/main.c`](../../projects/kudacc/backends/m4/main.c) (`kudacc-m4`) |
| m4 image format | [`hardwares/apple/m4/system/libs/kuda/include/m4_kuda_image.h`](../../hardwares/apple/m4/system/libs/kuda/include/m4_kuda_image.h) (`KAGX` magic; kfatbin kind 6 / arch 1100) |
| RV codegen + passes | [`src/codegen/rv_analysis.c`](../../projects/kudacc/src/codegen/rv_analysis.c), `rv_emit_base.c`, `rv_pass_spmd.c`, `rv_pass_sm.c`, `rv_pass_red.c`, `rv_pass_qdot.c`, [`targets/spacemit_ime2.c`](../../projects/kudacc/src/codegen/targets/spacemit_ime2.c) |
| RISC-V backend | [`backends/rv/main.c`](../../projects/kudacc/backends/rv/main.c) (`kudacc-rv`) |
| RVK image format | [`libs/kuda/src/rvk_image.h`](../../projects/kuda/libs/kuda/src/rvk_image.h) (libkuda, ABI v5) |
| Container packer | [`src/kfatbin_pack.c`](../../projects/kudacc/src/kfatbin_pack.c) |
| Container format + select | [`libs/kuda/src/kfatbin.h`](../../projects/kuda/libs/kuda/src/kfatbin.h) (libkuda) |
| Freestanding stub headers | [`include/`](../../projects/kudacc/include) |

### The RISC-V branch: a third target that skips GLSL

The hourglass above is the GPU path. The RV backend widens the same waist
into a **CPU-vector** target without touching the GLSL stage: from the same
`kfe` AST, `src/codegen/rv_*.c` emits a freestanding RV64/RVV C99 translation
unit plus an `rvmeta` sidecar, running SPMD lowering, shared-memory tiling,
reduction and quantized-dot optimization passes (with a SpacemiT IME2
matrix-extension target hook). `kudacc-rv` then compiles that TU with a
RISC-V cross-compiler, links it with `ld.lld` into a **zero-relocation PIC
image** (`.text` + `.rodata` at VA 0), and parses the ELF symbol table
in-process to fill each kernel's entry offset — the `.rvk` image
(`rvk_image` v5). Two targets share this path:

- `--target spacemit.k3` — K3 A100 profile: VLEN=1024, Zvfh, Zicbop and
  IME2 lowering for quantized matrix ops;
- `--target riscv64` — plain RV64GCV, zero vendor instructions, portable to
  any RVV 1.0 CPU or QEMU.

ABI v5 carries `hw_caps`: the image probes IME2 support at load time, so a
newer `.kfatbin` paired with an older `libkudabsp` safely falls back to
standard RVV instead of crashing. The K3 BSP
([`k3_kuda_backend.c`](../../hardwares/spacemit/k3/system/libs/kuda/src/k3_kuda_backend.c))
loads these images onto the 8× A100 cores with FDT-discovered TCM and an
IME2 weight tile cache; `projects/llm` accepts `.rvk`/`.kfatbin` modules
for GGUF inference. The end-to-end flow (build, QEMU verification, board
deployment, `k3_rvk_check`, LLM) is documented in the
[K3 Quickstart](../../hardwares/spacemit/k3/docs/QUICKSTART.md).

### The V3D branch: a fourth target through the same GLSL waist

`kudacc-v3d` ([`backends/v3d/main.c`](../../projects/kudacc/backends/v3d/main.c))
is the proof that adding a GPU target is a new backend executable, not a new
frontend: it consumes the **same kmeta sidecar** and compiles each kernel's
embedded GLSL through the shared `pglcompiler` frontend plus the raspi5
`v3dcompiler` (NIR → V3D 7.1 QPU), then packs the compute-only program blobs
into a `KVD7`-magic `v3d` image
([`v3d_kuda_image.h`](../../hardwares/raspi5/system/libs/kuda/include/v3d_kuda_image.h)).
Parameter placement mirrors the Adreno backend exactly (pointer ordinals →
SSBO bindings, `p<ordinal>` scalars → reflected uniform dwords, the same
0x160 parameter window), so the core's launch packing is unchanged.

Two things are genuinely V3D-specific:

- **A compile-time subset gate.** The CSD CL route has 4 SSBO binding
  points, no shared memory and a 256-thread workgroup limit. Kernels
  outside it (shared/barriers, shuffle emulation, >4 pointers, >256 threads)
  are **omitted with an explicit notice — never silently miscompiled**;
  consumers guard the NULL function handle. Every emitted kernel runs on
  the GPU; this is not a CPU downgrade. `verify_v3d` cross-checks both
  directions of the policy against the sidecar. The kernel set fills this
  gap where it matters: classic `argmax_f32` is omitted (its reduction uses
  shared memory), so `argmax_f32.cu` adds a `#ifdef KUDACC_V3D` twin
  `argmax_f32_parts` (`__launch_bounds__(256)`, no shared memory) in which
  1024 threads stride over the logits and each write a `(value bits, index)`
  pair via a local union bitcast (kudacc has no `__float_as_int` builtin);
  the llm engine aliases it when `argmax_f32` is absent and reduces the
  1024 pairs on the host with the same NaN/tie rules — keeping greedy
  decode on device and enabling MTP speculative drafting.
- **No gridDim NIR rewrite.** The CSD QUNIFORM interpreter has no
  num-workgroups / workgroup-size slot, so `u_gdim*`/`u_bdim*` stay ordinary
  uniforms: the record carries their reflected dword offsets (`0xffff` for
  dead-stripped components) and the raspi5 launcher packs the reshaped
  dispatch grid / baked block shape per launch.

The `v3dcompiler` itself gained three lowering passes for the kudacc codegen
([`v3d_backend.c`](../../hardwares/raspi5/system/libs/v3dcompiler/v3d_backend.c)):
`ffma` expands to `fmul + fadd` (the QPU has separate ADD/MUL pipes and no
fused multiply-add), `expf` becomes the native `exp2` SFU op scaled by
log2(e), and the combined `pack/unpack_half_2x16` opcodes split into the
VFPACK / FMOV+UNPACK_L forms the QPU actually has.

On the kernel side, the portable ops gained a `// v3d_grid_stride` pragma
(recorded in kmeta as `grid_stride`): the launcher may collapse such a
kernel's dispatch to 24 persistent workgroups, because the CSD charges a
fixed ~0.9 µs setup per workgroup. The `KUDACC_PORTABLE` q4k GEMV also gained
a whole-word-load dequant path (one `uint4` live at a time, rolled loops to
stay under the unroll cap and avoid TMU scratch spills) with affine scale
factoring; the q6k GEMV/row kernels gained word-load twins over a 212-byte
4-aligned padded block layout the engine repacks to at upload. The measured
A/Bs are in §31.7 and the
[raspi5 benchmark guide](../benchmark/raspi5-kuda-step-by-step.md).

### The Apple M4 branch: a sixth target on the V3D macro set

`kudacc-m4` ([`backends/m4/main.c`](../../projects/kudacc/backends/m4/main.c))
is selected with `--target apple.m4` (alias `m4`) and, like the AMD and
Vulkan routes, is a **standalone** target: `--target all` still means
nv + qc + rv + v3d, so an M4 image never enters the default kfatbin pack by
accident. It consumes the same kmeta sidecar, compiles each kernel's
embedded GLSL through the shared `pglcompiler` frontend plus the board's
vendored Apple9 `agxcompiler`
([`hardwares/apple/m4/system/libs/agxcompiler/`](../../hardwares/apple/m4/system/libs/agxcompiler/),
wrapped by `m4_pglc.c` / `m4_blob.c`; `VENDORED.txt` records GravityLinux
mesa, branch `apple9-driver-split-20260912-231747`, commit `5742ecc`), and
packs an `m4k` image — magic `KAGX` (`M4_KUDA_MAGIC 0x5847414B`) — carried in
the `KFAT` container as kind 6 / arch 1100 and unwrapped by libkuda's
`kfatbin_select` before `m4_module_parse` ever sees it.

**Macro set.** The driver preprocesses the M4 TU with the portable set
**plus both `KUDACC_V3D` and `KUDACC_M4`**
(`run_preprocess(..., define_v3d = (t == 2 || t == 5), define_m4 = (t == 5))`),
and says why in the source: *"Apple M4 (AGX Apple9) shares the V3D scalar
portable macro set (no warp shuffle / `__shared__` in the compute subset) and
adds `KUDACC_M4` for target-specific gating."*

**The Apple9 subset, probe-verified.** Two synthetic kernels compiled through
`--target apple.m4` show exactly what that gate buys:

| Construct | Apple9 result |
|---|---|
| `__shfl_down_sync` warp reduction | **omitted** — "warp shuffle (shared-memory emulation)" |
| `__shared__` tile + `__syncthreads()` | **omitted** — "shared memory (the Apple9 compute subset declines it)" |
| `float4` vector loads, 4 accumulators | **emitted** — 2372 B `main` vs 3058 B for the scalar twin (−22% AGX code) |

So the `KUDACC_V3D` gate is factually right about shuffle and shared memory
but **broader than the hardware requires**: it also switches off bodies whose
only requirement is a vector load. The float4 lowering itself is already
vector-friendly — `glsl.c` emits
`vec4(b0[t0/4u+0u], b0[t0/4u+1u], b0[t0/4u+2u], b0[t0/4u+3u])` from a hoisted
whole-word base; what blocks the NIR load/store vectorizer in the byte model
is the `* 4u` / `/ 4u` pair, not the Apple9 backend.

**Shuffle: encoding present, gated fail-closed (device-proven blocker).** The
Apple9 engine now carries a `{window}shuffle*` encoding
(`AGX_APPLE9_ENC_SHUFFLE`, xor/up/down variants) cross-derived from
`agx_opcodes.py`, `agx2_disasm.c print_shuffle` and `agx_pack.c agx_pack_alu`.
Lane-pattern probes on the M4 (AGX G16) proved *why* shuffle still cannot ship:
the exchange reads its source from the register **cache**, not the register
file. Load-fed sources read 0 (an empty cache line) and ALU-fed sources read
stale float ramps left by prior kernels, and the source hint does **not** select
register-file vs cache — hint 1, 2 and 3 return byte-identical stale content.
The tiny engine's compact-ALU and authored-load producers never write that
cache (the compact form has no destination cache bit). A full-form bitop IOR
with `dst.cache=1` — the full driver's `agx_opt_register_cache` mechanism — was
tried as a register-file→cache bridge and did **not** fix it on this hardware.
Shuffle therefore stays fail-closed gated (`KUDACC_M4_SHUFFLE`, default off; the
`subset_skip` reject stands) until a working cache-publish path is device-proven.
With the gate off, `ops.m4` is byte-identical whether or not the encoding is
present, so the shipped path is unaffected.

**What the ops TU emits today.** 70 of the 95 kernels in the M4 TU make it
into `ops.m4` (915258 bytes); 17 are omitted, each with a reason — 10 for
shared memory (`attention_decode`, `attention_decode_gqa_rows`,
`attention_decode_gqa2`, `attention_decode_gqa3`, `argmax_q6k_embed`,
`argmax_f32_v2`, `rms_add_scale`, `rms_rope_qk`, `route_topk`,
`idx_scores`), 2 for warp shuffle (`q5k_gemv`, `gemv_f32_gelu`), 3 for NIR
shapes the Apple9 buffer compiler does not support (`fence_probe`,
`iq1m_gemv`, `ssm_conv_silu`), and 2 for resource caps
(`rms_add_scale_norm` — a 274-byte launch blob against the 256-byte dynamic
slot; `gdn_step` — 9 package resources against the 8-slot window). The
remaining 8 are NVIDIA inline-PTX fused kernels declined at the frontend
(the three GPU-only research GEMM probes — `tiled_gemm`, `wmma_gemm`,
`tf32rate_gemm` — are skipped as out-of-subset before kernel counting). As on
V3D, omission is a compile-time notice, never a silent miscompile, and
consumers guard the NULL function handle.

**Declared width narrowing.** kudacc has no int64/fp64 lowering, so `size_t`
weight offsets are computed in 32 bits — correct below 4 GB per tensor,
overflowing above it.

The efficiency consequences of this subset, and the measured decode
comparison against Strix Halo, are in §31.7.

## 31.3 Stage by stage: how one source becomes two binaries

### Stage 0 — preprocess with freestanding stub headers

The driver runs the host `cc -E -nostdinc -x c++` with `-D__CUDACC__
-DKUDACC` and `-I include/` (the project's own freestanding stub headers:
`stdint`, `math`, `float`, …). `KUDA_SIM` is deliberately **not** defined:
kudacc always compiles the GPU branch, never the CPU twin. The result is a
single preprocessed translation unit (`.i`) — exactly the phase model nvcc
uses, so `-I/-D/-U/-std/-E` behave as a CUDA user expects.

### Stage 1 — kfe, the in-house CUDA frontend

[`kfe`](../../projects/kudacc/src/kfe/kfe.h) is forked from the project's own
OpenCL `clc` frontend and extended for the CUDA subset the
[`ops/*.cu`](../../projects/kuda/libs/kuda/ops) kernels use: `extern "C"`
`__global__` kernels, `__device__` helpers, `__shared__`/`__constant__`,
scalar and 1/2/3/4-vector arithmetic, `threadIdx/blockIdx/blockDim/gridDim`,
the CUDA math aliases (`*f`), warp shuffles, `__byte_perm`,
`__syncthreads`/`__syncwarp`, unions used as bitcasts, fp16 conversion
intrinsics, and **constant-int function templates** (`template<int N>…`,
instantiated at compile time). It produces a typed
AST (`kfe_program` → `kfe_function` → statements/expressions). Anything
outside the subset (general templates, WMMA, `double`, dynamic parallelism)
is **declined with a `file:line` diagnostic**, not silently miscompiled.

### Stage 2 — codegen: the machine-neutral waist

[`glsl.c`](../../projects/kudacc/src/codegen/glsl.c) walks the AST for each
kernel and emits **one GLSL ES 3.10 compute shader** plus a record in the
binary **kmeta sidecar**. This is where CUDA semantics are lowered once, for
all targets:

| CUDA construct | GLSL lowering |
|---|---|
| pointer argument | a `uint` **byte offset** into one `std430` SSBO (binding = pointer ordinal) |
| scalar argument | a default-block uniform named `p<ordinal>` |
| `__shared__` array | a GLSL `shared` global |
| `threadIdx` / `blockIdx` | `gl_LocalInvocationID` / `gl_WorkGroupID` |
| `blockDim` | injected uniforms `u_bdimx/y/z` (runtime block shape; `gl_WorkGroupSize` would constant-fold to the baked `local_size`, so it is not used) |
| `gridDim` | injected uniforms `u_gdimx/y/z` (rewritten per backend, §31.5) |
| `if (p)` / `p != NULL` | a bit in the `u_null_mask` uniform (one bit per SSBO) |
| `__device__` helper | inlined (single trailing return) |
| warp shuffle | hardware `subgroupShuffle*` (`GL_KHR_shader_subgroup_shuffle`); shuffle in divergent flow needs `KUDACC_DIV_SHFL=1` |
| half | carried as a `uint` bit pattern, converted at boundaries via `packHalf2x16`/`unpackHalf2x16` |
| inline PTX `mma.sync` | private builtin `__intrinsic_imma`/`__intrinsic_imma8` → NIR intrinsic → backend IMMA (NV target only) |
| 64-bit int (`size_t`) | 32-bit `int`/`uint` |

The sidecar ([`kmeta.h`](../../projects/kudacc/src/kmeta.h)) is a freestanding
binary blob — `kmeta_header` + one `kmeta_kernel` record per kernel + the GLSL
text payload. Each record carries the name, baked `local_size[3]`, static
`shared_size`, the parameter window (ordinal/kind/size/offset/binding),
pointer ordinals, and flags (`grid_dim_present`, `null_mask_present`,
`rows_per_group`, …). **The backends never re-parse CUDA** — they consume
this sidecar, so the CUDA-specific knowledge lives in exactly one place.

### Stage 3 — the GPU backends, one shared frontend

The driver spawns one backend **executable** per target. They are separate
processes because `nvcompiler`, `adrenocompiler` and `v3dcompiler` each
define the `pglc_*` contract symbols and cannot link into a single binary —
mirroring nvcc's `cicc`/`ptxas` phase split. All three share the same first
half:

1. Compile the embedded GLSL through the in-tree
   [`pglcompiler`](../../projects/opengl/libs/gles/pglcompiler) frontend →
   linked NIR (`pglc_fe_compile_compute` → `pglc_fe_nir`).
2. Reflect scalar uniforms (`p<ordinal>`) to dword offsets
   (`pglc_fe_build_uniform_bindings`) and remap SSBO bindings
   (`pglc_fe_ssbo_binding`) — the frontend renumbers blocks, so the declared
   `layout(binding)` must be recovered for the launcher.
3. Rewrite `gridDim` loads (§31.5).

Then they diverge only in the ISA step and the container record:

- **kudacc-nv**: `nvcompiler` lowers NIR → **sm_87 SASS**;
  `nv_cubin_build_multi` packs every kernel into one multi-kernel cubin.
  Parameters land at absolute cb0 offsets (`NV_UNIFORM_BASE_OFF + dword*4`
  for scalars, `NV_SSBO_BASE_OFF + linked*8` for pointer base VAs).
- **kudacc-qc**: `adrenocompiler` lowers NIR → **ir3 / a6xx**;
  `pglc_program_serialize` lays out the `adreno_prog_blob_t` wire format, and
  the backend builds a `q8b_kuda_record` (param window + scalar→dword
  reflection + pointer ordinals) around each blob — the **same** container
  `generate.c` emits, but driven by kfe metadata instead of a hand-written
  `kernel_spec[]`.
- **kudacc-v3d**: `v3dcompiler` lowers NIR → **V3D 7.1 QPU**; the backend
  packs compute-only `g2d_pgl_program_blob_t` payloads into `v3d_kuda_record`s
  with the same parameter ABI, applying the V3D subset gate (§31.2) and
  keeping gridDim/blockDim as ordinary uniforms.

### Stage 4 — one container, runtime selection

[`kfatbin_pack.c`](../../projects/kudacc/src/kfatbin_pack.c) wraps the
per-target images into a `KFAT` container: a header plus one entry per arch
(`arch=87` cubin, `arch=690` adreno, `arch=71` v3d, `arch=900` rvk), payloads
8-byte aligned. At load time
libkuda's [`kfatbin_select`](../../projects/kuda/libs/kuda/src/kfatbin.h)
picks the entry matching the active backend's `image_arch` and hands the
payload to the existing `module_load_image` path. **One `.kfatbin` artifact
runs on Orin Nano, 8gen3, raspi5 and the SpacemiT K3** — the selection is
the only thing that differs at runtime.

## 31.4 One parameter ABI for every target

The reason a single source can feed every loader is a shared parameter-window
contract, declared once in kmeta and honored by all backends:

```
declaration order (ordinal):  p0:pointer  p1:pointer  p2:scalar  p3:scalar ...
window layout (align to size): [ p0 : 8B ][ p1 : 8B ][ p2 : 4B ][ p3 : 4B ] ...
                                ^ param_base 0x160 (cubin cbank0 convention)

  nv cubin : KPARAM_INFO offset = absolute cb0 offset (param_base 0)
             scalar → NV_UNIFORM_BASE_OFF + reflected dword*4
             pointer→ NV_SSBO_BASE_OFF  + linked SSBO index*8
  adreno image: rec.params[ordinal] = {offset,size} in the 0x160 window
                rec.scalars[] maps p<ordinal> → uniform dword (reflection)
                pointer_ordinals[] → SSBO bindings the launcher binds by VA
  v3d image: the same record layout as adreno (params/scalars/pointer_ordinals),
             plus gdim/bdim dword offsets the launcher packs per launch
```

Because every side lays arguments out by the **same ordinal/size rules**, the
core's `kuLaunchKernel` parameter packing (`launch.c`) writes each argument
exactly where each kernel reads it — no per-target packing code. This is the
quiet invariant that makes "unified" more than a slogan.

## 31.5 gridDim / blockDim without a format bump

`gridDim` is the one builtin that is genuinely runtime-variable on every
target. Codegen
emits it as `u_gdimx/y/z` uniforms; the nv and qc backends rewrite those
`load_uniform` ops to NIR `load_num_workgroups`, which each backend already
reads from the dispatch grid the launcher fills:

- **nv**: the QMD grid fields (`c[0][0x0c]`).
- **qc**: the ir3 `IR3_DP_CS(num_work_groups_x)` driver param, filled per
  dispatch by the `g2dd` daemon (`adreno_3d.c`: `dp[0]=grid[0] … dp[3]=3`).
- **v3d**: no rewrite at all — the CSD QUNIFORM interpreter has no
  num-workgroups slot, so the record carries the reflected `u_gdim*`/`u_bdim*`
  dword offsets and the raspi5 launcher packs the reshaped grid / baked
  block shape into the per-launch uniform blob (§31.2).

`blockDim` is likewise a runtime value: codegen emits `u_bdimx/y/z` uniforms
instead of `gl_WorkGroupSize` (which would constant-fold to the baked
`local_size`). The nv backend rewrites them to `load_workgroup_size` with
`workgroup_size_variable = true` and reads the launch-time CTA shape from
cb0[0x00]; the qc backend rewrites to the same NIR op but keeps the folded
constant equal to the baked `local_size` (the Adreno backend rejects
variable-size blobs, and the launcher reshapes every dispatch to
`rec->local_size`). The payoff: this reuses the *existing* grid/block fields
on both targets — **no Adreno record-format bump, no launch-path change**, and
`generate.c` v1 images keep loading unchanged. (One
reflection subtlety: `pglc_fe_build_uniform_bindings` iterates NIR uniform
*variables*, so `u_gdim` survive reflection after the load rewrite; the Adreno
backend counts them separately when validating the uniform binding count.)

## 31.6 What "fully in-house" means here

The claim is specific and honest:

- **No NVIDIA proprietary toolchain.** No `nvcc`, `ptxas`, `cicc`, no CUDA
  SDK, no OrbStack/VM. The only external tool invoked is the host `cc -E`
  for preprocessing.
- **The CUDA pipeline is written in-house**: the `kfe` frontend, the
  CUDA→GLSL codegen, the `kmeta` sidecar, the nvcc-shaped driver, the
  `kfatbin` packer, and the per-target backend orchestration are all
  project code (`projects/kudacc`).
- **The GLSL→ISA stage reuses the project's own in-tree compilers** — the
  mesa-derived `pglcompiler` frontend and the `nvcompiler` /
  `adrenocompiler` / `v3dcompiler`
  backends that the graphics stack ([27](27-gpu.md)) already ships. These are
  vendored open-source trees (they keep their upstream licenses); kudacc
  contributes the CUDA-specific frontend and the metadata-driven packing
  around them, not a from-scratch ISA emitter.

So "cross-platform compilation, fully in-house" means: **one self-built CUDA
front end and one neutral IR drive the project's own shader compilers to
emit binaries for three GPU families, with nothing proprietary in the loop.**
Adding a target is a new backend executable, not a new frontend — the V3D
backend (§31.2) landed exactly that way, reusing the raspi5 `v3dcompiler`
the graphics stack already ships.

## 31.7 Build, test, and current verification status

Host clang/gcc only; kudacc is a host tool, **not** part of the EwokOS target
image.

```sh
make -C projects/kudacc            # bin/kudacc + kudacc-nv + kudacc-qc + kudacc-v3d + kudacc-rv
make -C projects/kudacc test       # host suites: kfe / scope / codegen / pack / contract / rv_contract
make -C projects/kudacc check-ops  # compile ops_all.cu for all four targets + validate
make -C projects/kudacc check-passes  # RV pass-hit / soundness CI assertions
make -C projects/kudacc check-rv   # RV end-to-end under QEMU (VLEN 1024 & 256)
projects/kuda/scripts/build_kfatbin.sh   # regenerate cubin/ops.kfatbin
```

### Where things land — host tool, not the device rootfs

kudacc is built and run **on the host** (macOS/Linux). It is deliberately
kept out of `projects/Makefile`'s `DIRS`, so it never enters the ARCH/HW
target menu, the cross-compiled build-all, or the device rootfs / SDK staging
tree (`system/build_<ARCH>/<HW>/`). **There is no `kudacc` command to find in
the rootfs** — do not look for it there.

- **Commands → `projects/kudacc/bin/`** (`kudacc`, `kudacc-nv`, `kudacc-qc`,
  `kudacc-v3d`, `kudacc-rv`,
  plus `test_*` / `verify_*` / `ops_coverage`). The whole `bin/` is
  **gitignored** local build output, not committed. The driver finds its
  backends *next to itself* (`exe_dir(argv[0])`), so the executables
  must stay together. Build and invoke from the host: `make -C projects
  kudacc`, then `projects/kudacc/bin/kudacc …`.
- **The GPU images are data, not rootfs executables.** Output goes to the
  `-o` path (default `<input-base>.kfatbin` in the current directory); `-keep`
  leaves the `.i/.kmeta/.glsl/.cubin/.q8b` intermediates in the current
  directory, otherwise they live in a private `/tmp/kudacc.XXXXXX` removed on
  exit. `check-ops` writes to `projects/kudacc/bin/ops-check/`;
  `build_kfatbin.sh` regenerates the shipping `projects/kuda/cubin/ops.kfatbin`.
- **On the device**, `libkuda` `kfatbin_select` picks the entry matching the
  backend arch and feeds the existing `module_load_image` path — the image is
  consumed as data at load time, not installed as a command.

**What is verified today (M1):**

- The whole in-tree operator TU compiles on **both full-coverage GPU
  targets** (nv/qc) with **0
  translation-unit failures**, including the `gridDim` kernels and the
  previously hard ones (`attention_decode`, `ssm_conv_silu`, `gdn_step`).
  The per-configuration kernel ledgers (67 kernels default, 85 in the
  delivery configuration) and their emitted/declined/divergent accounting
  are in §31.9 (the default ledger is an 81-kernel union after the
  extensions merge).
- `bin/verify_kmeta` decides the §31.10 semantic contract (C01–C15) on a
  sidecar; `check-ops` runs it on the 58-kernel ops TU before the per-target
  verifiers, and the same checker gates the producer and all three GPU
  backends fail-closed.
- `bin/verify_rvmeta` decides the RV semantic contract (R01–R12) on the
  rvmeta sidecar; `check-ops` runs it on the ops TU, and the same
  checker gates `kudacc_rv_sidecar` and `kudacc-rv` fail-closed.
- `bin/verify_multi` parses the cubin with the **real** `projects/kuda`
  `cubin_parse` and checks every kernel's text/reg/exit/param-window fit.
- `bin/verify_q8b` validates the Adreno image against the exact structural
  contract of the qcom8gen3 loader (`image.c q8b_module_parse`); the
  `gridDim` kernels show driver params reserved (`dp=0/4`), proving the
  `load_num_workgroups` rewrite took effect.
- `bin/verify_v3d` mirrors the raspi5 loader's structural validation
  (`image.c v3d_module_parse`) and, given the sidecar, cross-checks both
  directions of the V3D subset policy: every record resolves in the sidecar,
  and every in-subset sidecar kernel is present in the image.
- `--target all` produces one `ops.kfatbin` carrying every built entry.
- **The V3D path is board-verified on raspi5** (2026-12-16 measurements,
  refreshed 2026-12-26; full log in the
  [raspi5 benchmark guide](../benchmark/raspi5-kuda-step-by-step.md)): the
  current 55-kernel `ops.v3d` (19 omitted, 218844 B, md5 `8c409ba4…`, adding
  the no-shared-memory `argmax_f32_parts` twin) passes the on-board suite;
  the 2026-12-26 re-tested subsets pass `llm --selftest` with **qwen35 432
  PASS / 0 FAIL** and **llama+gemma4+qwen3 700 PASS / 0 FAIL** with MTP
  speculative drafting active, while the 39-kernel 2026-12-16 baseline
  passed `/bin/kuda_vec_add` (independent CPU references incl. the q6k pad
  word-load twins, `RASPI5 V3D KUDA vec_add PASS`), `/bin/kuda_graph`
  (`RASPI5_V3D_GRAPH_OK`) and `llm --selftest` **0 FAIL / 504 PASS** across
  14 model families (quantized logits max_diff ≲ 1e-3 against a double
  reference, tol 2e-3); streaming `vec_add` measures ~11.1 GB/s with
  multi-core CSD issuance (`csdsgid`); a small synthetic model decodes at
  **~23.4 tok/s** (prefill ~39.1 tok/s) after the q6k pad repack, multi-core
  issuance and the word-index fix + attention online softmax below.
- **The Adreno path is board-signed-off on 8gen3** (2026-12-17
  measurements, see the
  [q8b benchmark guide §5.4](../benchmark/q8b-kuda-step-by-step.md)):
  the kudacc-compiled 68-kernel `ops_all.q8b` loads, `llm --gen-ids`
  32-token greedy output is **bit-exact** against the generate.c baseline
  image, and the synthetic model (4-layer llama bench_c256) pp/tg match
  and beat the baseline (kd24: pp 1202.65 / tg 637.78 vs baseline
  1189.66 / 633.63 tok/s; re-measured on par after the extensions merge).
  The full 68-kernel image requires the system g2dd/adreno program-slot
  tables ≥68 (raised 64→128 on 2026-12-17). Re-measured 2026-12-18 with the
  72-kernel image (four optional fused-AN kernels added): pp parity
  (1204.92 vs 1206.15) and tg +0.6% (639.62 vs 635.66) — the 12-17 pp edge
  was a thermal/run-order artifact. Opt-in decode levers: `LLM_SPEC=1`
  lookup speculation (+18% bench tg, ids bit-exact) and regime-gated
  `LLM_QC_AN=1` fusion (+33% tg only under `KUDA_Q8B_SYNC=1` /
  `KUDA_Q8B_BATCH=0`, declined under the batched driver); see
  [q8b benchmark guide §5.5](../benchmark/q8b-kuda-step-by-step.md).
- **The RV path is numerically verified without hardware**: `make check-rv`
  compiles the real ops TU plus 57 custom CUDA kernels
  ([`tests/test_rv_custom.cu`](../../projects/kudacc/tests/test_rv_custom.cu))
  and runs [`verify_rv`](../../projects/kudacc/tests/verify_rv.c) under
  `qemu-riscv64` at VLEN=1024 (A100 profile) and VLEN=256 (X100 profile),
  including a `--strict-fp32` build and a generic `riscv64` build;
  [`check_rv_passes.py`](../../projects/kudacc/tests/check_rv_passes.py)
  asserts the optimization passes actually fire. On the K3 board,
  [`k3_rvk_check`](../../hardwares/spacemit/k3/system/libs/kuda/test/k3_rvk_check.c)
  re-verifies the same images on the 8× A100 cores with per-operator error
  checks and microbenchmarks (`K3_RVK_CHECK_ALL_PASSED`), and
  `projects/llm` runs GGUF inference on the compiled modules.

**What is still in development / verification:**

- **Real-model speed on Adreno is not yet measured on board.** On-device
  numerical equivalence is board-signed-off (2026-12-17: the 68-kernel
  image's greedy ids are bit-exact against the generate.c baseline and
  synthetic-model pp/tg match and beat it — see above and the parity
  campaign below); the board currently only carries the 4-layer synthetic
  model, so a 1B-class real-model speed comparison is still pending.
  `check-ops` itself proves the *compilation pipeline and loader
  contracts*, not numerical equivalence on silicon.
- **M2 — host compilation + launch lowering** is not implemented: compiling
  the host side, lowering `<<<grid,block,smem,stream>>>` to `kuLaunchKernel`,
  a generated registration ctor embedding the kfatbin, and cudart-style
  stubs over the driver API.
- **M3 — wider language coverage**: general templates/limited overloads
  (constant-int templates already landed), fp16
  arithmetic, `-ptx` emission, WMMA/HMMA, more archs, multi-arch `-gencode`
  entries.

### The operator-parity campaign behind the GA10B sign-off (2026-12-14)

The board-verified bit-exactness above was reached by a sequence of compiler
and kernel fixes, all landed in `projects/main`:

- **Language coverage for the full llama op set**: constant-int function
  templates in kfe, hardware `subgroupShuffle*` lowering (no shared-memory
  scratch), runtime `blockDim`, early-return `__device__` helpers, and a
  `KUDACC_PORTABLE` scalar q4k/q6k branch so the quantized GEMVs compile
  without the inline-PTX `mma` fast path.
- **Quantized-inference parity**: correct tensor inline-PTX lowering and
  dynamic SSBO selection, fixed Q4_K/Q6_K segmented accumulation, and
  device router/indexer kernels with launch shapes kept within backend
  limits.
- **Bit-exact math**: fused FMA preserved through the frontend, GELU and
  LayerNorm evaluation order matched to the reference — the opseq suite
  reached 85 OK / 0 FAIL / 7 SKIP with complete Llama benchmarks against
  nvcc.
- **Signed sub-word reads**: int8/int16 SSBO reads now sign-extend (a
  `uint8_t*` weight buffer cast to `const int8_t*` previously decoded
  negative weights as +128..+255), with the halfword shift, masking
  precedence and `elem_kind` mapping fixed and a `subword` regression test
  added.
- **Warp-32 reductions on the kudacc path**: `q8_0_gemv` and `q5k_gemv`
  switched from one-thread-per-row (31 of every 32 launched lanes idle) to
  warp-per-row `__shfl_down_sync` reductions matching the nvcc branch.

Around the compiler, the KUDA layer also gained a host **M0 46-API
conformance suite** (`kuda/tests/host/test_m0_conformance.c`), reproducible
out-of-tree builds of the KUDA images and the host LLM simulator, and
Apache-2.0 SPDX alignment across the kudacc sources.

Treat the current state as a working M1 device compiler — host-validated on
every target, board-verified on GA10B, raspi5, Adreno 690, Strix Halo and
Apple M4 — inside a larger, still-evolving nvcc-compatibility effort.

### The raspi5 V3D kernel campaign (2026-12-16)

The board numbers above came with a kernel-level optimization campaign on
the portable ops, all A/B-verified on the physical Pi 5 (measurement log:
[raspi5 benchmark guide §5](../benchmark/raspi5-kuda-step-by-step.md)):

- **Grid collapse** (`// v3d_grid_stride`): the CSD's fixed ~0.9 µs
  per-workgroup setup made thousands-of-groups launches crawl (~2.5 GB/s);
  collapsing to 24 persistent workgroups (2 per QPU) took `vec_add` to
  ~8.99 GB/s, near the ~9.9 GB/s TMU streaming ceiling.
- **q4k whole-word loads + affine factoring** (`KUDACC_PORTABLE`): the
  144-byte Q4_K super-block is 4-byte aligned, so the dequant-dot reads one
  `uint4` header + eight `uint4` quant loads per block (36 word loads vs
  ~150 byte extracts), with a runtime-bound rolled loop so only one `uint4`
  is live (unrolled bodies spill to TMU scratch on V3D). Affine factoring
  (`ds*sum(q*x) - dm*sum(x)`) drops the per-weight scale multiplies.
  Op-level A/B (two 37-kernel images differing only in `q4k_gemv`):
  **+5.3% / +5.1% / +3.7%** on three shapes; decode on the small synthetic
  model 11.07 → **11.20 tok/s** (+1.2%, matching the `--prof` attribution).
  The affine factoring stays in the deployed image; spill = 0 B.
- **q6k — solved by a 212-byte pad repack.** Q6_K's native 210-byte stride
  is only 2-byte aligned; a word-load + funnel-realign attempt over the
  native layout *regressed* 0.43 → 0.32 GB/s (the runtime shift doubles TMU
  ops) and scale-hoist alone was neutral — both were reverted. The fix
  moved the layout instead: the engine repacks each 210-byte block into a
  **212-byte block** (+2 zero bytes, 212 = 4×53) at upload, so the new
  `q6k_gemvw`/`q6k_roww` word-load twins read whole `uint32` words with no
  realignment (rolled quad loop, three quant words live, spill = 0 B;
  +0.95% weight bytes; `LLM_Q6PAD=0` kill switch). ABBA A/B on the board:
  gemv q6k **0.43 → 1.06 GB/s (2.47×)**, decode **11.18 → 15.46 tok/s
  (+38%)**, prefill 15.8 → 23.33 tok/s (+47%), q4k control flat at
  0.97 GB/s. The 39-kernel pad image is the deployed default.
- **A V3D codegen hazard the campaign exposed**: the portable path drops
  the sign extension of an `(int8_t)` narrowing cast applied to a `uint32`
  expression — the extracted byte stays unsigned, so the first pad build
  was correct as host C/sim but numerically wrong on the board only
  (selftest 419/85). A host fault model treating the scale bytes as unsigned
  reproduced the device output exactly; signed loads through
  `(const int8_t*)` pointers are unaffected. The kernels work around it
  with arithmetic sign extension (`v - ((v & 0x80) << 1)`, `q6k_sc_w`), and
  `kuda_vec_add` gained 15 on-board differential cases so this class of
  miscompile is caught before the selftest gate. Compiler-side fix is still
  open.

### raspi5 V3D: multi-core issuance + compiler fix + online softmax (2026-12-17)

Continuation of the campaign above, all A/B-verified on the physical Pi 5
(measurement log: [raspi5 benchmark guide §5.8–5.9](../benchmark/raspi5-kuda-step-by-step.md)):

- **Multi-core CSD issuance (`csdsgid`, driver side, default-on)**: the CL
  route encoded CFG3 `MAX_SG_ID=0`, serializing the grid-stride workgroups
  on one core; programming the exact supergroup count took q4k_gemv
  1.02 → **1.48 GB/s** (1.46×), small-model decode 15.37 → **18.6 tok/s**
  (+21%), prefill 23.10 → 30.8 tok/s (+33%), vec_add 9.44 → 11.1 GB/s.
  Runtime knob `devcmd /dev/g2d csdsgid <0|1>`, perfectly reversible.
- **Compiler word-index fix (`emit_wi`)**: the whole-word index lowering
  divided every offset constant by 4 assuming byte-rooted pointers; on
  float-rooted arithmetic (the q4k word-dot x window) the emitted index was
  ¼ of the correct one — board-only numeric corruption. Gating the fast
  path on root pointee size == 1 makes the q4k word-dot reproducible from
  source: **2.12 GB/s** standalone, 1.40 → 1.89 GB/s in the decode profile.
- **Attention online softmax**: `gqa_head_scalar` fused its max and exp-sum
  passes into one running (m, sum) update — two K dot passes instead of
  three, scalar-only rescale (no hd-wide accumulator to spill to TMU
  scratch). Attention 4095 → **3194 us/call (−22%)**.
- **Shipped**: the combined image (pre-rename kernel source + fixed
  compiler, md5 `182935e0…`) passes vec_add + selftest 504/0/0; same-boot
  ABBA decode 18.65 → **23.4 tok/s (+25.5%)**, prefill 30.85 →
  **39.1 tok/s (+26.7%)**, reversible. HEAD's kernel renames
  (`q4k_gemvr8s1`, dropped `q6k_gemv`) are still name-incompatible with the
  engine contract — reconciliation pending.

### The Adreno 690 q8b parity campaign (2026-12-17)

The Adreno sign-off likewise came with a kernel-level optimization
campaign: the kudacc-compiled q8b image went from an initial tg 85 /
pp 97 tok/s (scalar portable form) to matching and beating the
hand-written generate.c baseline (same-board alternating A/B, synthetic
bench_c256 model):

- **Batch-kernel QC cooperative ports**: q4k_gemvc3 (8 rows/group,
  3-column segments), q6k_gemvc3 (32 rows/group, 3 columns) and
  q4k_gemv3x2 (dual-warp 4-row 2-column fused QKV) moved from scalar
  portable form to workgroup-cooperative form, aligning prefill launch
  counts with the baseline (q4k 3564→1884, q6k 1528→856);
  pp 694→1173 tok/s.
- **Whole-word store hoist**: 4-byte-aligned stores in glsl.c now emit
  whole-word indices — the `(X*4)/4` shift pair cannot be folded by NIR
  under unsigned-wrap semantics, wasting instructions and blocking
  consecutive-store vectorization; after the fix, rmsnorm/emb per-launch
  times beat the baseline.
- **Cooperative attention**: attention_decode_gqa/gqa_rows ported to the
  64-thread/group two-level reduction (scores[2048]+red[64]+red2[8],
  8-wide dot products, 4-wide V accumulation), generic kernels wrapped
  in `#ifndef KUDACC_QC`. kd24 image same-board A/B: **pp 1202.65 /
  tg 637.78 tok/s vs baseline 1189.66 / 633.63** — both metrics ahead,
  greedy ids bit-exact.
- **Extensions merge and the 64-slot lift**: merging the
  kudacc-compiler-extensions branch into main grew the image to 68
  kernels, hitting the shared adreno/g2dd program-slot table's 64 limit
  (kuModuleLoad unspecified launch failure); both limits were raised
  64→128 in lockstep (`ADRENO_3D_MAX_PROGS` / `G2DD_PROG_OWNERS`), and
  after rebuilding and deploying g2dd the full 68-kernel image loads,
  greedy ids stay bit-exact, and the bench is on par with the 64-kernel
  crop (the four extra kernels are llm opt[] optional — zero overhead).
- **Decode campaign (2026-12-18)**: `q4k_gemv2` stage-2 reduction fix
  (all 8 lane-quads), f32 gemv warp-per-row QC gate (`gemv_f32`
  1.56→40.43 GB/s, 25.9×; end-to-end pp/tg unchanged — quantized hot path
  is at the bandwidth wall), opt-in `LLM_SPEC=1` lookup speculation in
  bench/gen-ids (+18% tg, ids bit-exact) and regime-gated `LLM_QC_AN=1`
  fused decode (+33% tg in sync/defer driver regimes, declined under
  batching); the image grows to 72 kernels, pp parity / tg +0.6% vs the
  hand-written baseline (guide §5.5).
- **Leftovers**: the `KUDACC_DIV_SHFL` / `KUDACC_TENSOR` macro
  configurations have a pre-existing nv-side GLSL frontend failure
  (vector `?:` condition), attributed to the extensions branch before
  the merge; real-model (1B GGUF) speed is not yet measured on board.

### The Apple M4 target: board-verified (2026-12-30)

The 70-kernel `ops.m4` (915258-byte `m4k` payload in the `KFAT` wrapper,
md5 `57a3f33b…`) is now **measured on the board**: the on-board
`kuda_vec_add` CPU-twin suite passes, and the `llm` decode path runs on the
AGX with bit-exact token ids at **204–206 tok/s** tg127 / **215.8–218.2
tok/s** pp128 on the synthetic decode shape (E=1024, L=4, KV=4, HD=64,
FF=4096, V=4096, CTX=256) — **7.2×** over the 28.19 tok/s unoptimized
starting point. Build, deploy, expected results and the full ABBA-verified
optimization ladder are in the
[M4 benchmark guide](../benchmark/apple-m4-kuda-step-by-step.md). Real-model
(1B GGUF) speed on the board is still unmeasured.

**Kernel coverage.** The M4 kllm build sets `-DKLLM_SHARED_OPS=1`, which
forces `amd_ = true` and therefore takes the *same* shared-ops binding path
as Strix Halo. That branch looks up **125** distinct kernel names — 15
required `LOOKUP`s and 110 optional `LOOKUP_OPT`s — of which **22** exist in
`ops.m4`. All 15 required ones resolve, so init succeeds; the AMD fused fast
paths (the `q6k_gemv_v2_*` ladder, `q4k_gemv_res*`, `q4k_gate_*`,
`q4k_qkv_norm_rope*`, `q4k_gemm_bt*` / `q4k_gemm_wmma*`, `prefill_*`,
`attention_prefill_gqa_h64`, `attn_o_fuse`, `q4k_gemv16` / `q6k_gemv16`, …)
are `LOOKUP_OPT`, decline gracefully, and kllm silently runs the unfused
fallbacks. The AMD translation unit carries 138 kernels against the M4 TU's
95; 56 of them exist only under `KUDACC_AMDGPU`.

**The optimization campaign.** The 7.2× came from replacing serial
one-thread reductions with subset-legal split kernels, each step
ABBA-measured with a bit-exact token-id gate (guide §5.2):

- **Split-K quantized GEMV** (`q4k_gemv_sk` / `q6k_gemv_sk` + `gemv_sk_red`):
  28.19 → 98.58 tok/s (+250%). The base `q4k_gemv` / `q6k_gemv` bodies are
  one-thread-per-row; splitting K across threads and reducing the partials
  is what unlocks the AGX's lanes without shared memory or shuffle.
- **Split rmsnorm + parts argmax** (`rmsnorm_ss`/`rmsnorm_inv`/`rmsnorm_apply`,
  `argmax_f32_parts`): → ~112.5 tok/s.
- **Residual add via `vec_add` + split norm** (replacing the serial
  thread-0 `add_rmsnorm`, 8×/token, ~3.2 ms/token): → 190.20 tok/s (+69%).
- **Split softmax** (parallel exp + ascending-order serial sum, bit-exact):
  → 204.45 tok/s; final clean build 204.18–205.96.

Tested and rejected (guide §5.5): 64-way split-K (neutral at the real
FF=4096 shape), multi-row GEMV x-reuse (both variants regress), and
`LLM_SPEC` prompt-lookup speculation (0 drafts on this workload).

**What the base bodies look like.** Per-kernel, from the preprocessed
M4 TU (these are the fallbacks kllm binds; the `llm` path binds the split
variants above):

- `q4k_gemv` takes the `q4k_row_dot_w` body under
  `KUDACC_PORTABLE && !KUDACC_RV` — a `uint4` header plus eight `uint4`
  quant loads and four accumulators — so **loads are vectorized**; what is
  missing is cross-lane cooperation, not vectorization. `q4k_gemvr8s1` is a
  byte-identical duplicate of that body.
- `q6k_gemv` stays byte-wise over the 210-byte block layout (28698 B). The
  padded 212-byte word-load twin `q6k_gemvw` (12794 B) **is** emitted but is
  never bound by the shared-ops path — `q6k_gemvw` appears nowhere in
  `kuda_backend.cpp`.
- f32 `gemv` is fully scalar with a single accumulator (1202 B) — and the
  AMD build gets the same body, since its gate excludes only RV/QC/VK.

**Launch geometry.** The `amd_` path sizes Q4_K as `warps = rows`,
`blk = 128`, `wpb = 4`, `max_blocks = sms × 7`. The M4 BSP hardcodes
`MULTIPROCESSOR_COUNT = 10`, so for 2048 rows: `warps = 280` (capped),
`grid = 70`, `block = 128` — 8960 threads for 2048 units of work, **22.9%
lane utilization**, and 70 workgroups where 16 would do. The runtime's
normalization makes that *safe*, not *efficient*; the `llm` split kernels
launch subset-tuned shapes instead.

**Launch count and batching.** The BSP defers launches into a per-context
batch and flushes up to 195 chained jobs in one `KLLM_SUBMIT` firmware Work
([28.6](28-kuda.md)): a per-launch submit measured ~1.4 ms per round trip,
while the batched marginal cost is **~6.3 µs per job**. `llm` decode issues
~123 launches per token (12778 launches / 104 tokens measured), batched
into roughly one round trip per token — batching is what makes the decode
path usable at all.

**Roofline.** The measured `vec_add` wall is 35.3–53.9 GB/s (shape
dependent) while the quantized GEMV kernels run at ~15–17 GB/s effective
weight bandwidth — ALU/occupancy-bound dequant-dot, not the copy wall.
GEMV is ~80% of the token; the remaining ~2× headroom against the copy
roofline was attacked with multi-row x-reuse and falsified by measurement
(both variants regressed). Within the Apple9 subset (no shared memory, no
shuffle) and this kernel family, 204–206 tok/s is the measured optimum.

**Against Strix Halo.** AMD's board number (247.3 tok/s on
Llama-3.2-1B-Instruct Q4_K_M, at 100% of its measured 196.4 GB/s copy
roofline) is a real 1B model; the M4's 204–206 tok/s is the much smaller
synthetic decode shape, so the two are not directly comparable. What the
M4 measurement does settle is the old static projection's inputs: the
per-launch round-trip cost is amortized by batching (~6.3 µs/job), and the
serial-reduction bottleneck — not the launch transport — was the dominant
gap. A like-for-like real-model comparison awaits an on-board 1B run.

## 31.8 The CLI, shaped like nvcc from day one

The driver accepts the nvcc device-compilation surface so existing build
lines port with minimal change: `-o/-I/-D/-U/-E`, `-std=c++11/14/17`,
`-arch=sm_87`, `-gencode arch=compute_87,code=sm_87`, `-cubin`, `-fatbin`,
plus the kudacc extension
`--target qcom8gen3|orin.nano|dgx.spark|raspi5|riscv64|spacemit.k3|strix.halo|vulkan|apple.m4|gpu|all`
(default `all` = nv + qc + rv + v3d, the RV entry being added when
`kudacc-rv` is built; `strix.halo`, `vulkan` and `apple.m4` are standalone
single-target routes),
`--kfatbin` (the default multi-arch mode) and the RV-path flags `--rvk`,
`--rv-march=<isa>`, `--strict-fp32`, `--trace-passes`. Benign flags (`-lineinfo`,
`-G`, `-w`, …) warn-and-ignore; semantics-changing flags (`-use_fast_math`,
`--fmad=false`, `-ftz=true`, …) and host-phase flags (`-c`, `-rdc=true`,
`-ptx`, …) are **declined with diagnostics**. The full matrix is in the
[kudacc README](../../projects/kudacc/README.md).

"100% nvcc" is a staged target, not M1: the CLI and phase model are
nvcc-shaped from the start so coverage can grow without rework.

## 31.8a Upstream merge: what the superproject push actually requires (2026-12-16)

The superproject push is rejected (9 upstream commits vs 45 local). Diagnosed in a clean detached
worktree, then aborted -- nothing in the main tree or either submodule was changed.

**Fetch note**: the submodule remotes have `fetch = https` and `push = ssh`. HTTPS fails to connect
from this host; fetching explicitly over `git@github.com:...` works. Both upstream submodule commits
(`hardwares 27a13c01`, `projects e2af8fe7`) are now present locally.

**Superproject**: the docs auto-merge cleanly. Only the two submodule gitlinks conflict, so the
superproject merge is just "merge inside each submodule, then record the merged pointers".

**hardwares**: not attempted; upstream's changes there are 8gen3 brightness / DCS and K3, disjoint
from the nvcompiler work.

**projects**: 6 files conflict, 17 hunks. Five are mechanical unions and were resolved cleanly in the
worktree before aborting:

| file | resolution |
|---|---|
| `llm/libs/engine/src/llm.c` | keep our rows-per-warp + warp cap, add upstream's `q6_pad ? f_q6k_gemvw`; block size `q6_pad ? (warps==128?512:256) : 512` preserves both platforms' tuning |
| `kuda/.../q4k_gemv.cu`, `q6k_gemv.cu` | comment-only; our warp-per-row comment is the one matching the body, keep upstream's `// v3d_grid_stride` marker |
| `kudacc/src/codegen/glsl.c` | keep our implemented `BI_SYNCWARP`, add upstream's `BI_DP4A` decline |
| `kudacc/Makefile` | union: upstream's v3d/rv targets plus our kcaps deps, coverage/kcaps test targets, and `verify_v3d` |

**`kudacc/src/driver.c` is structural, not textual.** Our side rewrote it into a **per-target loop**
(`tr[]`, each target with its own kfe parse, semantic AST, sidecar and backend run -- the P2 ownership
work) plus kcaps reporting and the fail-closed coverage gate. Upstream extended the **old flat
structure** with `want_rv` / `want_v3d`, an rvmeta sidecar, `--rv-march`, `--strict-fp32` and a
`MODE_RVK` output path. All 9 hunks are that same architectural difference.

Merging it means **porting the rv and v3d targets into the per-target loop**, not picking hunks:
the rv path needs its own `kudacc_rv_sidecar` phase and a different backend argv, so it does not fit
the uniform `sc_path/rep_path/img_path` triple without extending `struct target_run`.

**Why this was not forced**: the result would change dispatch for raspi5, riscv64 and spacemit.k3,
and only orin.nano can be verified here. Landing an unverified cross-target dispatch rewrite would
risk regressing three platforms to publish docs. The merge should be done where those targets can be
built and checked.

## 31.9 Capability declaration and the NVIDIA dialect (audit revision; P0-P3 landed, P2 ABI / P4 advanced, P5 integer atomics landed)

**Status: revised after the 2026-12-14 audit; baselines and the expected-kernel list (P0)
plus ownership diagnostics and the target contract (P1), P2 single-source target layout /
explicit narrowing / per-target ownership, and P3 per-target profiles (ES 3.20) are
implemented, and P4 has started (shuffle mask/width tiered by provability and declared).
P5's integer SSBO atomics landed and were accepted bit-exact on hardware (2026-12-15):
`nv_atomg` had three wrong bit fields (opcode must be 0x3A8 not 0x9A8; `.E` is bit 72 while
[73:77] is sz; bit 91 belongs to the opcode, not addr64). Corrected against the sm_87
instruction spec's ENCODING section, `atomic_hist` is now OK (bit-exact), the codegen's
`decline:atomics` gate is removed and both ledgers mark it emit.
P2's real int64/fp64 lowering, the rest of P4, the rest of P5 and P6/P7 are not.** Keep the in-house kfe and extend CUDA/C++ in stages. GLSL is the sole cross-backend
interchange language; internal NIR is allowed. Evidence and acceptance live in
[benchmark §8.4](../benchmark/orin-nano-step-by-step.md), with the design in
[paper §11](../papers/kudacc_paper_en.pdf). The layered dialect and profile switch below
remain a target design, not current support.

Follow-up (2026-12-15): the landing missed the **capability declaration itself** —
`backends/nv/main.c` still said "Atomics: no codegen emission at all" and `--caps` reported
all four atomics dimensions as 0, contradicting the bit-exact hardware acceptance. Corrected
against evidence: orin.nano now declares atomics compiler/runtime/tested = 1 (backed by the
coverage gate asserting emission for both targets plus board `atomic_hist OK (bit-exact)`),
while qcom8gen3 sets compiler=1 only (it emits, but with no board available runtime/tested
stay 0). `test_kcaps.sh` used to lump atomics into the "hardware bit only, must not claim
implementation" set; that assertion is now a **positive requirement that the atomics claim
carry hardware acceptance**, while the no-overclaim check for int64/fp64/fp16/wmma stays.
Float atomics remain declined with attribution.

The same pass found a second instance: `inline_ptx` declared compiler=0 with the comment
"kfe rejects inline asm", yet `kfe_parse.c` accepts **three** mma.sync templates (m16n8k64
u4/s4, m16n8k32 u8/s8, m16n8k32 s8/s8), lowers them to IMMA and rejects every other template
explicitly. That whitelisted subset is exactly the quantized GEMV execution path and is
board-verified bit-exact, so compiler/runtime/tested are now set with a comment stating it is
a subset, not general PTX. `wmma` stays compiler=0 — mma.h is still a stub, so the C++ API
genuinely does not exist. The `--report` surface was also checked: 81 emit / 1 decline, and
that decline is attributed (attention_decode_gqa3, shared 68608 > 48KB), so "no silent
decline" holds.

Follow-up (2026-12-15): `__threadfence()` landed end to end. kfe recognises the builtin,
codegen emits `memoryBarrierBuffer()`, and the NV backend emits `MEMBAR` from
`nir_intrinsic_barrier` when the execution scope is SCOPE_NONE and the memory scope is
SCOPE_DEVICE. The `nv_membar` encoder already existed but had no caller. The encoding was
checked bit-for-bit against nvcc sm_87: opcode `0x992`, device scope **2**,
`__threadfence_block` CTA scope **0**, flags clear; kudacc matches nvcc below the control
field. A non-device memory scope fails loudly instead of emitting the wrong scope. The
vocabulary gains a `threadfence` feature: orin.nano declares hw/compiler/runtime/**tested**, qcom8gen3
hw/compiler only (ir3 lowers the device-scope barrier itself; with no board, tested stays 0).

**Board acceptance added the same day**: a new `fence_probe` kernel has every thread store
`p[t]`, `__threadfence()`, `__syncthreads()`, then read a peer slot `p[t^1]`, so the read depends
on the store being globally visible. The new opseq case checks it against both a host reference
and nvcc, and **both are bit-exact on GA10B**, taking the suite from 86 to
**87 OK / 6 known-divergent / 7 SKIP**. The nvcc reference image was rebuilt from the same TU so
it carries the kernel (otherwise the A side skips). The contract test asserts both targets so
neither can drift. Coverage passes 33 checks.



### Landed: the kcaps declaration, the expected-kernel list, and fail-closed coverage

`src/kcaps.h` is the shared vocabulary of three machine-readable surfaces: a backend
`--caps` exports target identity, layout/ABI, resource limits and a four-dimensional
status per capability (hardware present / compiler implemented / runtime contract
available / test verified); `--report` records per-kernel emit or decline with a reason;
`--expect` loads the expected-kernel manifest. The driver forwards `--caps` verbatim so
the declaration stays single-source instead of copying constants.

The expected list is independent of the sidecar: the driver scans the preprocessed text
for `__global__` itself, so a silent frontend skip or a codegen decline cannot hide a
missing kernel. kfe records the name and diagnostic of each dropped declaration, codegen
reports every decline reason, and a backend decline must map to a declared capability or
it is a hard error. Any requested kernel not emitted, any decline reason that disagrees
with the manifest, any ghost or unregistered entry fails the whole compile and publishes
no container. Without `--expect` the default is strict: every kernel in the TU must be
emitted for every requested target.

The manifest for `ops_all.cu` lives at `projects/kuda/scripts/ops_all.kernels` (67 kernels
at the time of this audit: NV 53 emitted / 14 registered declines, QC 54 / 13; regenerated
after the extensions merge, the default ledger is an 81-kernel union: NV 62 emitted +
1 divergent + 18 declines, QC 66 + 2 + 13, with kernels macro-gated out of a target's own
TU registered as decline:preprocess). `verify_multi` now requires exact set
equality instead of "output is a subset of the sidecar". Acceptance: `make check-ops`
includes `test-coverage` (1 positive + 6 negative cases; each negative tampers with the
manifest and must fail with no container) and `test-kcaps` (declaration ABI agrees with the
kmeta constants, warp32 stays separate from the physical subgroup, a hardware bit never
reads as implemented). Artifacts from that run are byte-identical to the pre-change build.
On-hardware e2e (one power cycle after reset): the full opseq suite is 85 OK, all bit-exact
/ 0 FAIL / 7 SKIP (the 7 being pre-existing idle cases), and llm decoded 64 tokens at
19.22 / 19.26 / 19.25 / 19.25 tok/s over four runs with coherent output.

### P2 first step: one target-layout source, narrowing no longer silent

`kmeta.h` now carries the target scalar ABI constants (pointer / size_t / int64 / fp64 all
8 bytes). kfe's `base_size`/`kfe_type_size`/`kfe_type_align` and codegen's `type_bytes` all
read those constants instead of the host `sizeof` — previously kfe laid out frames at 8
bytes while codegen computed strides at 4, so the two could diverge.

int64/fp64 still have no lowering path, but `(size_t)` offsets and `double` accumulation
appear throughout roughly 20 operators that are already bit-exact on hardware, so a blanket
decline would be a large capability regression. The 32-bit mapping is therefore kept, but
the narrowing is recorded in `gctx.narrow` and reported per kernel as a "declared width
narrowing" diagnostic, printed by the driver and asserted by `test-coverage` (size_t and
double must declare it; a 32-bit-only kernel must not claim it). Narrowing is now an
explicit declared decision rather than a silent width change. Artifacts stay byte-identical
(`a02d9276` / `8a840a37`) and the delivery archive still reproduces `a4fd7b8b`.

### P2 second step: per-target ownership

The driver no longer parses once, emits one sidecar and feeds both backends. Each requested
target runs its own kfe parse → semantic AST → codegen → sidecar → backend, sharing nothing:
kfe/codegen rewrite call nodes in place while hoisting, so a shared AST would let one
target's lowering leak into the other's artifact. Sidecars land as `<base>.nv.kmeta` /
`<base>.qc.kmeta`, with per-target reports and artifacts; the coverage gate judges each
target against its own AST, decline list and sidecar. A single-target build produces only
its own files. Two `test-coverage` cases assert both targets get their own set and that a
single-target build leaks nothing. This is the prerequisite for P3 per-target profiles (a
profile divergence is only possible with independent ownership); artifacts stay
byte-identical and `make check-ops` is green with 12 cases.

### P3: per-target profiles wired; desktop 450 blocked by the vendored frontend

The frontend gained `pglc_fe_compile_compute_profile(src, opts, version, is_es, max_ssbo,
max_ssbo_block, ...)`; the original `pglc_fe_compile_compute` delegates with (310, true, 0, 0)
so the graphics path is unchanged. The profile entry overrides the SSBO limits after
`shaders_create`: the desktop branch resets bindings/block size to 4/4096 while the base init
uses 8 / 128 MiB, so any desktop attempt must override them explicitly rather than only
changing the version.

**The plan's "NV desktop 450" is currently unreachable**: `_mesa_is_desktop_gl_core` and
`_mesa_is_desktop_gl_compat` in `mesa/src/mesa/main/context.h` sit inside `#if HAVE_OPENGL`
with `#else return false`, and HAVE_OPENGL is defined nowhere in the pglcompiler tree, its
Makefile, mesa/include or either host_config.h. The desktop version-table branch is therefore
never taken: even with `API_OPENGL_CORE` and `GLSLVersion=450`, emitting `#version 450` fails
with "Supported versions are: 1.00 ES, 3.00 ES, 3.10 ES, and 3.20 ES". This is compile-time
trimming, not a parameter problem; desktop support needs HAVE_OPENGL plus the desktop paths
that are not vendored.

Both targets therefore move to **ES 3.20**, the highest ES profile this frontend supports.
Codegen emits `#version` from `target_run.profile`, kcaps declares `language.glsl_profile`,
and `test-kcaps` asserts per target that the declaration matches the emitted `#version`.
ES310→ES320 is a pure language-entry advance for the current subset: artifacts stay
byte-identical, confirming that a profile switch opens language entry points without
implementing numeric or hardware capabilities.

### P4 started: warp shuffle mask/width no longer silently dropped

`__shfl*_sync(mask, var, lane, width)` used to emit only `subgroupShuffle*(var, lane)`,
dropping mask and width. They are now handled by provability: a constant full mask emits
directly; a constant partial mask emits only when the exchange provably stays inside it
(XOR, and every participating lane's partner is also participating); a constant width != 32
is a hard decline; a runtime mask/width cannot be proven at compile time, so the original
lowering is kept but reported per kernel as "shuffle mask/width not provable" — the same
discipline as the 64→32 narrowing: a registered gap, not a silent semantic change.
Seven `test-coverage` cases cover the tiers.

The delivery configuration's `q4k_ffn_an`/`_2560` use exactly such a runtime mask
(`qmask = 0xffu << (threadIdx.x & 24)`, a per-lane aligned 8-lane segment), so they fall in
the "kept and declared" tier and the delivery product still reproduces `a4fd7b8b`
byte-for-byte — tightening the check did not regress capability.

### `__syncwarp` landed: two kernels moved from declined to emitted

`__syncwarp()` (omitted mask means full mask) now lowers to `subgroupBarrier()`, and the NV
backend emits a subgroup-scope barrier as `WARPSYNC 0xffffffff` (it previously supported only
workgroup scope and failed on anything else). A partial mask cannot be expressed by
subgroupBarrier and is a hard decline; convergence is checked too — a new flow-flag bit 4
marks syncwarp, and it is declined in non-warp-uniform branches and in predicated flow (a
barrier cannot be predicated). The prologue adds `GL_KHR_shader_subgroup_basic`.

`route_topk` and `idx_scores` therefore become emittable (default config NV 53→55, QC 54→56)
and the artifacts change (cubin `3773bb7d`, ops.q8b `29b1b1f2`). But **hardware differential
acceptance found both numerically divergent**: opseq had no cases for them (so they were
unaudited); after adding A/B comparison cases the board reports `route_topk MISMATCH buf2` and
`idx_scores MISMATCH buf2`, while the other 85 kernels stay bit-exact. The cause is not
syncwarp: both kernels **deliberately accumulate in `double` to match host FP order** (stated in
their source comments), and the declared fp64→float narrowing changes that precision.

The ledger therefore gains a third state, `diverge:<feature>`: emitted, but numerically
divergent for a declared reason, and **not counted as supported** — exactly what separating
"compiler implemented" from "test verified" in the four-dimensional status means. The gate
requires a diverge kernel to actually be emitted and reports it separately. Current accounting:
NV 53 emitted + 2 divergent + 12 declines, QC 54 + 2 + 11; delivery config 74 + 2 + 9. On board:
opseq 85 OK / 2 FAIL (the two known divergent) / 7 SKIP, llm 19.39 tok/s with no regression.

Conclusion: the syncwarp mechanism is correct and verified, but the **net usable capability gain
is currently zero** — the only two kernels it unblocks are also blocked on fp64. Only three
kernels in the library use `double` (idx_pool/idx_scores/route_topk) and idx_pool measures
bit-exact, so a blanket double decline would regress a verified kernel; the real fix is P2's
genuine fp64 lowering.

The negative tests now rewrite the ledger by kernel name and assert exactly one entry matched,
so a ledger change can no longer make a sed pattern miss and silently turn a test into a no-op
(which is what happened this round when route_topk became emitted).

### P2 fp64: the GA10B encodings, recovered from nvcc's own artifact (2026-12-16)

Genuine fp64 is the one remaining item that converts a *declared divergence* into a supported
capability: `idx_scores` and `route_topk` accumulate in `double` on purpose, so narrowing to float
is what makes them diverge. Implementing it needs no new toolchain -- the nvcc reference cubin
already contains those two kernels, so the encodings can be read straight out of it with
`dump_sass.py`'s section reader (no container, no nvcc).

Census of the low 9 opcode bits in `.text.idx_scores` / `.text.route_topk`, then the operand
structure of each candidate:

| opcode | instr | n | even (64-bit pair) dst | sources | nvcc delay mode |
|---|---|---|---|---|---|
| `0x028` | **DMUL** | 7 | **7/7** | s0, s1 | 1 (5/7) |
| `0x029` | **DADD** | 29 | **29/29** | s0, s2 (s1 = 0) | 7 (18/29) |
| `0x02a` | **DSETP** | 2 | **2/2** | s0, s1; dst is a predicate | 14 (2/2) |
| `0x02b` | **DFMA** | 48 | **48/48** | s0, s1, s2 | 6-7 (33/48) |

**Every destination of all four is even-aligned**, i.e. a 64-bit register pair -- 86/86. That is the
decisive evidence, not the opcode numbering: `0x028/0x029/0x02a/0x02b` sit immediately after
`FMUL 0x020 / FADD 0x021 / FFMA 0x023` and mirror them, with DFMA carrying the accumulator in s2 and
DADD using the FADD form (s0, s2). DSETP writes a predicate, matching FSETP.

Latency is only slightly above FP32 -- DADD/DFMA producer->consumer mode **7** against the ALU 6,
DSETP **14** against the predicate 13 -- so the existing `s2class` scheme extends with one FP64 class
rather than a new mechanism. (FP64 *throughput* is a separate matter from latency and is not visible
in the delay field.)

**Latency correction, and the backend step landed (2026-12-16).** The mode above is over *all*
occurrences. Restricting to the case that actually sets a minimum -- the **immediately following
instruction consumes the result** -- nvcc uses **6** for DADD/DMUL/DFMA (identical to FP32 ALU) and
**2** for F2F. So the backend's existing `ct_alu()` delay of 6 is already correct for fp64 and no new
latency class is needed; the 7 was scheduling slack, not a requirement.

Implemented and verified on the host:

- `nv_dadd` / `nv_dmul` / `nv_dfma` encoders. Slot forms differ per op and were taken from nvcc:
  DADD leaves src1 unused and carries b in src2 (`has_s1 = 0`, form 1), DMUL carries b in src1,
  DFMA uses all three. All modifier fields are zero. A round-trip test against nvcc's actual words
  (masking only control and guard) reports **all three match bit-exactly**.
- `nv_f2f` **already existed and already encodes fp64 correctly** -- its `size_log2` fields reproduce
  both measured directions exactly. No new conversion encoder was needed.
- Backend: `def_const` refuses >32-bit values so they get registers instead of a truncated immediate;
  `touch` gives a 64-bit def `ncomp = 2, align = 2`; 64-bit `load_const` emits two MOVs; a dispatch
  ahead of the 32-bit switch handles mov/f2f/fadd/fsub/fmul/ffma at 64 bits and fails cleanly on
  anything else.

A probe shader with route_topk's exact op set compiles end to end (36 instrs, 32 GPRs) and every
fp64 destination is even-aligned, with the loop phi alternating between two pairs as expected.

**Scheduler safety is structural, not incidental**: fp64 opcodes are `s2class == -1`, so
`nv_retime_straight` treats them as full barriers (waits on every pending register and predicate) and
**never shortens their delay** -- shortening requires the previous instruction to be class 0. The
emitted 6 therefore survives, which is exactly the measured requirement.

Still inert for the library: codegen continues to narrow, so the product rebuilds **byte-identical**
to `e5aa11d5`, coverage 33/33, kcaps and profile agreement PASSED.

**Activation anchor located.** Codegen already coerces binary operands explicitly, because CUDA's
implicit int/uint/float conversions do not exist in GLSL ES -- the `VK_BOOL/INT/UINT/FLOAT` value-kind
system with `base_vkind()` and `eexpr_kind()`. That is exactly the machinery fp64 promotion needs, so
activation is an extension rather than a new mechanism: add a `VK_DOUBLE` kind, map `KFE_DOUBLE` to it
in `base_vkind()` (today it returns `VK_FLOAT`, which is the narrowing), teach `eexpr_kind()` the
`double(...)` / `float(...)` casts, and let `tname()` emit `double`/`dvec` for a target that declares
fp64. Then kcaps declares it, the two ledger entries move `diverge:fp64` -> `emit`, and the coverage
assertions about declared narrowing are updated for orin.nano only.

### P2 fp64 activation: wired end to end, but NOT numerically correct yet (2026-12-16)

The activation above is implemented: `VK_DOUBLE`, `edoublelit()` (`%.17g` + the `lf` suffix the lexer
accepts -- wrapping a float literal in `double()` would round through 24 bits first), `tname()`
emitting `double`/`dvec`, and a per-target `kudacc_glsl_set_fp64()` the driver calls. A per-kernel scan
(`expr_ddiv`/`stmt_ddiv`) keeps the declared narrowing for kernels that **divide** in double, since
there is no fp64 reciprocal refinement yet. With that gate, `route_topk` emits 1 DADD + 2 F2F while
`idx_scores`/`idx_pool` stay narrowed -- exactly the intended split. All three macro configurations
build; coverage grew to 36 checks including the opt-in path and the default-narrowing assertion.

**Two real bugs found and fixed on the way:**

1. `emit_phi_moves` and the `mov` lowering iterated `def->num_components`, which is **1** for an fp64
   scalar. The loop-carried `sum` phi therefore copied only the low half. Added `nreg_of()` (2 for
   64-bit) and an explicit two-register 64-bit `mov` -- the swizzle loop cannot address the high half.
2. `arms_regs_disjoint` likewise compared only one register per def.

**Still wrong on board, and the baseline comparison is the key evidence.** `route_topk` was never
structurally broken: the narrowed build gives `3e1be68d` against nvcc's `3e1be68c` -- **maxULP 3**,
maxrel 1.9e-07. With fp64 carried it gives `26800000` -- **maxrel 1**, i.e. catastrophically wrong. So
the fp64 path itself is defective, not the kernel.

Ruled out by direct inspection, so the next round does not redo them: the DADD/DMUL/DFMA words match
nvcc bit-exactly; both F2F directions match nvcc's `w1`/`w2` exactly; the 0.0 constant really is
materialised (`MOV R6,0` / `MOV R7,0` at 0x190/0x1a0) and nothing clobbers R6/R7 before the preheader
copy; after the phi fix both halves are copied (`MOV R10,R6` / `MOV R11,R7`); no wide load overlaps
the pair registers; and the scoreboards are right (`LDS wr=5`, `F2F wt=0x20`, `DADD wt=0x21`).

**Next diagnostic must be dynamic, not static.** Static inspection is exhausted. The cheapest
isolation is `tests/opseq/accprobe.cu` + the `accprobe` mode, which **already computes a `double` CPU
reference**: add a kernel that accumulates in double and compare, which separates fp64 arithmetic
from everything else in route_topk. The host emulator `nv_emu.c` models neither LDS nor the fp64 ops,
so it is not a shortcut without extending it.

**Shipping decision**: carrying double is therefore **opt-in via `KUDACC_FP64=1`**, default off, so
the delivery product stays at the verified `e5aa11d5`. The infrastructure is committed and tested; the
ledger entries stay `diverge:fp64` because a ledger `emit` requires board acceptance.

### P2 fp64: dynamic bisection isolates the fault to DADD alone (2026-12-16)

Added five isolation kernels to `tests/opseq/accprobe.cu` and ran them through the existing
`accprobe` mode, which already computes a `double` CPU reference. This replaces guesswork with a
ladder where each rung adds exactly one feature:

| probe | what it exercises | result |
|---|---|---|
| `p_dbl_cst` | `double a = 3.5; y = (float)a` | 3.5 -- but **fully constant-folded, zero fp64 ops**, so it proves nothing |
| `p_dbl_rt` | float -> double -> float, **2 real F2F** | **4294967.0, exact** |
| `p_dbl_one` | `a = 0.0; a += (double)w[0]` -- one DADD, no loop | **0** (want 4294967) |
| `p_dbl_seed` | `a = 1.0; a += (double)w[0]` -- seeded | **0** (want 4294968) |
| `p_dbl_add` | the loop/phi form route_topk uses | **0** |
| `p_dbl_fma` | adds DMUL | **hangs the GPU** (`sem timeout`, `sm1_pc`) |

Always check the emitted opcodes before trusting a probe: `p_dbl_cst` looked like a pass but the
compiler folded the whole thing to a float store. `p_dbl_rt` is the one that genuinely proves the
conversions, and it does -- **both F2F directions and the 64-bit register pairs are correct**, so the
earlier phi/mov fix was real and necessary.

The fault is the **fp64 ALU family**: DADD writes zero regardless of operands (the seeded probe rules
out "no-op", which would leave 1.0). **Expressing the add as `DFMA(v, 1.0, acc)` also yields zero**, so
this is not a DADD-specific opcode-identity error -- it is common to the 0x02x fp64 ALU ops, while
F2F (0x110) works. DMUL separately hangs.

**A wrong hypothesis worth recording so it is not repeated.** Assuming the hardware read the second
operand from src1, I moved it there; the result stayed 0. Reading a *real* nvcc DADD word verbatim
settled it: `0e0e7229 00000000 0000000c 001ece00` -- operand b is in **w2 (src2)**, and our encoder
reproduces w0/w1/w2 **bit-for-bit**, differing only in w3 (scheduling). The earlier "bit-exact" claim
was against a word I had reconstructed myself, which is why the src1 form also passed it; the
comparison is now against the artifact directly.

So the encoding is right and the conversions are right, yet the ALU result is zero. The remaining
suspects are the **operand registers' contents at issue time** (something the static dump is not
showing) or a functional field outside w0-w2. The next step is to make the probe **store the raw
halves** of the accumulator so the actual bits are visible, rather than inferring them from a float
that rounds to zero. Both experiments were reverted; the product rebuilds byte-identical to
`e5aa11d5`.

**Three more experiments, all negative, all reverted (2026-12-16).**

- **Bit-level readout is not expressible today.** `union { double d; uint32_t u[2]; }` declines with
  `unsupported index base`; the struct-field variant fails in the frontend. So "just print the raw
  halves" needs a codegen feature first, not a probe.
- **4-aligned pairs instead of 2-aligned: no change.** The one structural difference between the
  passing round-trip probe (pair at R8) and the failing ones (pair at R10) was alignment; forcing
  `iv->align = 4` for 64-bit defs changed nothing. nvcc itself uses 2-aligned pairs (dst 14, 22, 26),
  so this was a long shot and is now closed.
- **`p_dbl_obs`, an operand-observation probe, had a race** -- threads `i > 0` also wrote `y[1..3]`,
  overwriting lane 0's observations. Fixed to lane-0-only (the `NONDET` flag disappeared, confirming
  the race). With it fixed the result stands: **the addend converted back to float is 0 *before* the
  add**, while `p_dbl_rt` performs the identical conversion correctly.

That last point is the sharpest clue and it moves the suspicion **off the DADD opcode**: in
`p_dbl_obs` the sequence is `F2F fwd dst=10 s1=8` then `F2F rev dst=8 s1=10`, structurally identical
to the passing `p_dbl_rt` (`fwd dst=8 s1=5`, `rev dst=5 s1=8`), with the same size fields
(`w2=00201800` / `00301000`) and no intervening write to R8/R9/R10/R11. Same instructions, same
shape, different registers -- and a different answer. So the fault tracks **which registers the
64-bit values land in**, i.e. allocation or liveness, not the arithmetic encoding.

Next concrete step: dump `def_reg` and the interval (`start`, `end`, `ncomp`, `align`) for every
64-bit def in `p_dbl_obs` and `p_dbl_rt` and diff them. That compares the allocator's actual decision
against the emitted code, which is the one thing the SASS dump cannot show.

### P2 fp64: the fault is NOT the arithmetic -- two live doubles alone reproduce it (2026-12-16)

`p_dbl_two` holds **two live `double` values and performs no fp64 arithmetic at all** -- just
`double a = 1.0; double v = (double)W[..];` and four `(float)` reads of them. Result:

```
y0 = (float)a = 1.0        correct
y1 = (float)v = nan        WRONG
y2 = (float)a = 1.0        correct
y3 = (float)v = 4294967.0  correct   <-- the SAME value as y1
```

**The same value reads back NaN and then correct, and the run is flagged NONDET.** So the defect is
in how a 64-bit value is produced/read when it has more than one consumer -- not in DADD, not in the
encodings, and not in allocation. `p_dbl_rt` passes only because it has a single consumer.

The allocator was checked directly (`NV_DBG_RA`): `p_dbl_rt` gives its one double `reg=8 ncomp=2
align=2`, `p_dbl_obs` gives `def0 reg=6`, `def19 reg=10`, `def21 reg=12`, all `ncomp=2 align=2` with
non-overlapping live ranges. **The allocation is correct.**

Four further experiments, all negative, all reverted:

| experiment | result |
|---|---|
| express `a += v` as `DFMA(v, 1.0, a)` | still 0 -- not a DADD identity error |
| force `iv->align = 4` for 64-bit defs | no change (nvcc itself uses 2-aligned pairs) |
| classify F2F as a 17-cycle conversion | no change |
| pair-aware `s2sets` + classify DMUL/DADD/DFMA | no change |
| force delay 15 after a 64-bit-producing F2F | no change -- not producer latency |

Two methodology traps caught in this round, worth keeping:

- **A probe race**: `p_dbl_obs` had threads `i > 0` also writing `y[1..3]`, overwriting lane 0's
  observations. The harness's `NONDET` flag is what exposed it. Fixed to lane-0-only.
- **A stale cubin**: a build invoked from the wrong directory silently produced nothing, so the
  board ran the previous image and reported `LAUNCH FAIL` for a kernel that was simply absent. That
  looked exactly like a resource-declaration bug. Always confirm the kernel is present in the ELF
  section list before believing a launch failure.

Where to look next: the **multiple-consumer path for a 64-bit def** -- `get_opnd(c, d, comp)` with
`comp` 0/1, and how the two halves are read when a value feeds more than one instruction. The
single-consumer case works, so the difference is in that path, not in the instruction encoding.

### P2 fp64: one of the two faults found and fixed -- FP64 result latency (2026-12-16)

**`p_dbl_two` is now bit-correct and the NONDET flag is gone.** The cause was neither allocation nor
the multi-consumer read path: it was **producer latency**. FP64 results are not ready at the ALU's
6 cycles. With 6, a second consumer of a converted value reads stale bits; with the field maximum
15 the same kernel is exact and deterministic. The backend now raises the stall to 15 for every
fp64 op (`def->bit_size == 64 || src bit_size == 64`). Five lines; the delivery product is unchanged
because fp64 is still opt-in.

**The earlier "latency ruled out" conclusion was wrong, and the reason matters.** That experiment
set `ct.delay = 15` but the build silently did not happen -- `make bin/kudacc-nv` was invoked from
the *nvcompiler* directory, where the target does not exist, so `&&` short-circuited and the board
ran the previous image. Reading the delay back out of the staged cubin showed **6, not 15**. This is
the third stale-build incident in this investigation; the rule is now: **after any compiler edit,
read the changed field back out of the artifact before trusting a board result.** Building from
`projects/kudacc` and verifying the field takes ten seconds and invalidates nothing.

**What remains broken: DADD.** With correct operands (R6:R7 = 0.0 verified from the MOV immediates,
R10:R11 = the converted addend), a 15-cycle stall, and an encoding that matches nvcc's word for word
in w0/w1/w2, `DADD` still yields 0 -- for both a 0.0 and a 1.0 seed. `p_dbl_rt`/`p_dbl_two` (no fp64
ALU) are exact; `p_dbl_one`/`p_dbl_seed`/`p_dbl_obs`/`p_dbl_add` (one DADD) are 0; DMUL hangs. So the
conversion half of fp64 is now correct and the arithmetic half is not.

Since the words match, the next step is to stop comparing against a *sampled* nvcc instruction and
instead **diff a whole nvcc fp64 region against ours instruction by instruction**, including the
surrounding control flow -- or find a GA10B erratum/enable for the FP64 pipe. The seed experiment
already rules out min/max and multiply interpretations of `0x029`, since both would leave 1.0.

The probes are kept in `accprobe.cu` and ordered **before** the float cases, because `p_dbl_fma`'s
hang otherwise kills every later probe in the run.

### P2 fp64 ROOT CAUSE FOUND AND FIXED: FP64 is variable-latency, not ALU-latency (2026-12-16)

**FP64 ops need the MIO write scoreboard, exactly like MUFU/F2I/I2F/FRND.** GA10B runs FP64 at 1/64
rate, so the result latency is not the ALU's fixed 6 cycles -- and a fixed stall cannot cover it,
*even the field maximum 15*. The fix is one line: use `ct_mio()` instead of `ct_alu()` for every fp64
op, which sets `wr_bar = rd_bar = 5` and makes the next instruction wait on it.

The evidence was in nvcc's control fields all along, once decoded properly instead of being lumped
into "w3 is scheduling":

| op | nvcc `(delay, wr_bar, rd_bar)` -- most common |
|---|---|
| DADD | `(7, 3, 7)`, `(7, 4, 7)`, `(7, 1, 7)`, `(7, 0, 7)` ... |
| DFMA | `(6, 0, 7)` x10, `(7, 1, 2)`, `(7, 2, 1)` ... |
| DMUL | `(1, 0, 7)` x5 |
| F2F | `(1, 0, 7)` x8, `(1, 1, 7)`, `(8, 0, 7)` ... |

**`wr_bar` is 0-4, not 7, in the majority of cases** -- these are scoreboard-producing instructions.
Our encoder emitted `wr = 7` (none), so no consumer ever waited.

Board result with the fix, against the harness's `double` CPU reference:

| probe | before | after |
|---|---|---|
| `p_dbl_one` (one DADD) | 0 | **4294967.0 exact** |
| `p_dbl_seed` (seeded DADD) | 0 | **4294968.0 exact** |
| `p_dbl_obs` (observe operands) | all 0 | **before 0, addend/after/re-read all 4294967.0** |
| `p_dbl_two` (two live doubles) | NaN + NONDET | **exact, deterministic** |
| `p_dbl_add` (loop/phi) | 0 | **4329327104** vs double ref 4329327133.07 -- correct float rounding |

So the fp64 **add and conversion** path works. Every earlier hypothesis was wrong for the same reason:
the encodings, allocation, alignment and operand contents were all correct, and the fault was a missing
**dependency barrier**, which no amount of static instruction-word comparison could reveal.

**Scope caveat resolved -- DMUL verified too.** `p_dbl_fma` (double sum of products, i.e. DMUL +
DADD) now runs and gives **9592306944442368** against the double reference **9592307194667224**, while
the float-accumulating control `p_flat` gives 9592330566762496. The double path is ~93x closer to the
reference, which is the expected result of accumulating in double and rounding once to float. So
**DADD, DMUL, DFMA and both F2F directions are all verified**; the earlier hang was the same missing
scoreboard.

Getting that verdict required fixing a harness bug I had introduced: reordering `kn[]` left the
`t == 7` special buffer layout for `p_multi11` applied to whatever kernel landed at index 7. That
corrupted GPU state and cascaded `rc=709` into every later probe, so `p_dbl_fma`'s `LAUNCH FAIL` was
collateral, not a DMUL verdict. The special case is now selected **by kernel name**, not index --
the same fix already applied to the reference selection.

The `delay = 15` change from the previous round was a partial workaround that happened to cover the
conversion-only case; it is replaced by the scoreboard, which is the actual mechanism.

Method note: the lesson is to decode **control fields** of the reference, not just operand and
modifier fields. Three rounds were spent comparing w0-w2 while the answer sat in w3.

### P2 fp64 ACTIVATED: a declared divergence becomes a supported capability (2026-12-16)

With the scoreboard fix, the full parity suite on the tensor delivery configuration gives
**88 OK / 5 FAIL / 7 SKIP**, up from 87/6/7, and **`route_topk OK (bit-exact)`**. That is exactly the
acceptance criterion set when the encodings were recovered. fp64 is therefore **on by default** for
orin.nano; `KUDACC_FP64=0` is the documented opt-out and rebuilds the previous product
**byte-identically** (`e5aa11d5`).

Declarations updated to match what is now verified, not what is hoped:

- `kcaps`: `fp64` gains `compiler/runtime/tested = 1`, with the scope stated -- the arithmetic and
  conversion path, **not** double division. `int64`/`fp16`/`wmma` keep their hardware-only bits.
- `test_kcaps.sh`: fp64 moves out of the no-overclaim list and gains a positive assertion backed by
  the board result; the no-overclaim check still covers int64/fp16/wmma.
- Ledgers: `route_topk`'s **nv** column moves `diverge:fp64` -> `emit` in all three configurations.
  The qc column stays `diverge:fp64` (Adreno has no fp64). `idx_scores` and `idx_pool` stay as they
  were: they divide in double, so codegen keeps their declared narrowing.
- `test_coverage.sh`: asserts orin.nano carries double **by default**, that `KUDACC_FP64=0` restores
  the narrowing, that Adreno still narrows, and that a double division keeps narrowing even with
  fp64 on. 36 checks.

All three macro configurations build with the new default: portable `6b1e2519`, divshfl `b1782afa`,
tensor `6e93ae53`.

**Remaining fp64 work**: double division (`idx_scores`' `sum / D`), which needs a reciprocal
refinement -- nvcc uses `MUFU.RCP64` plus a DFMA chain. That is the last item before `idx_scores`
can also move from `diverge` to `emit`.

**Full e2e on the activated product `6e93ae53`** (five cases, clean reset each, md5 re-checked at
every boot): opseq **88 OK / 5 FAIL / 7 SKIP**, prose **52.73**, counting **53.19**, repeat **52.76**,
long **48.82**, dialog **`text same`**. No regression against the pre-activation product
(52.72 / 53.20 / 52.72 / 48.82) -- expected, since `route_topk` is an MoE routing kernel and is not
on the llama-1b dense path. Host coverage 36/36, kcaps and profile agreement PASSED.

**Barrier-pressure constraint to respect as fp64 use grows**: `ct_mio()` puts every fp64 op on
write barrier 5, shared with loads/MUFU. The measured GA10B limit is ~15 outstanding instructions
per barrier (nvcc never exceeds 15; a past attempt that pressed 64 LDGs onto one barrier trapped with
`addr=80000000`). `route_topk` has only a handful of fp64 ops so it is far from the limit, but a
fp64-heavy kernel would need the outstanding count bounded per barrier, not just the scoreboard set.

### P2 fp64 division: every primitive recovered and verified (2026-12-16)

The last fp64 item is double division (`idx_scores`' `sum / D`). All the encodings it needs are now
pinned against nvcc's own words, and **no new encoder is required**:

- **`MUFU.RCP64` is subop 6** (the subop field is bits 74-80; 4 = RCP, 5 = RSQ). Verified: our
  `nv_mufu(w, 13, gpr(15), 6, ...)` reproduces nvcc's `000d7308 0000000f 00001800` exactly.
  Its destination is **odd** -- it writes only the HIGH half of the reciprocal estimate, and the
  following `MOV` supplies the low half. Added as `NV_MUFU_RCP64`.
- **The refinement uses negated DFMA with a high-half immediate.** nvcc's
  `0e12742b 3ff00000 0000010c` is `DFMA` with src0 negated and the immediate `0x3ff00000` -- the high
  half of double 1.0, low half zero. Our existing `nv_dfma` reproduces it **exactly** when the
  immediate is passed as the **third** argument: `nv_dfma(w, dst, neg(d), r, nv_imm(0x3ff00000))`.
  Passing it second yields form 4 instead of form 2 and does not match -- the same form trap already
  recorded for LOP3.

nvcc's chain (idx_scores, at 0x0c20), now extracted in full:

```
MUFU.RCP64 R13, R15          ; r.hi from b's HIGH half only (R14:R15 = b)
MOV        R12, <imm>        ; r.lo
DFMA R18, -R14, R12, 1.0hi   ; e  = 1 - b*r
DFMA R18,  R18, R18, R18     ; t  = e*e + e
DFMA R12,  R12, R18, R12     ; r  = r*t + r      (cubic: r*(1+e+e^2))
DFMA R18, -R14, R12, 1.0hi   ; e2 = 1 - b*r
DFMA R12,  R12, R18, R12     ; r  = r*e2 + r
BRA                          ; leaves this block
```

Two things to respect when lowering it:

1. **`MUFU.RCP64` reads only the divisor's high word** (s1 = R15, not R14), and writes only the
   estimate's high word (dst R13, odd). The low word comes from a separate MOV.
2. **This block is a special-case path**, not the whole division: it is guarded by an `ISETP` at
   0x0c40 and exits via `BRA` at 0x0ca0, and the surrounding code continues with an `F2F` + `DFMA`
   at 0x0d10-0x0d20. Reproducing only the Newton core would miss nvcc's case split, so the lowering
   must be checked against the double reference across the full input range, not one value.

The refinement is the cubic reciprocal iteration `r <- r*(1 + e + e^2)` with `e = 1 - b*r`, followed
by a linear step.

### P2 fp64 division IMPLEMENTED (2026-12-16)

Lowered as: `RCP64` into the estimate's high half (low half zeroed), two reciprocal passes (cubic then
linear), `DMUL` for the trial quotient, then one residual correction `q = r*(a - b*q) + q` -- the same
shape as the existing FP32 path. Temporaries are four register pairs allocated above the RA range on
first use (scratch is only two pairs); every op carries `ct_mio()`.

**Isolation probe exact**: `p_dbl_div` (`a / (double)K`, runtime divisor) returns **2097.151855**
against the reference **2097.151855**.

**`idx_scores` improves ~11x but is still not bit-exact**: `178/512 differ, maxULP 65,
maxrel 7.32e-06` becomes `61/512 differ, maxULP 6, maxrel 3.74e-07`. It therefore **stays
`diverge:fp64`** -- the ledger is not moved, because a ledger `emit` requires bit-exactness.

**The residual is not in the division.** A second residual pass was tried: instruction count 368->370
and the error **identical** (maxULP 6, same 61 elements). The residual is already zero after one pass,
so the remaining difference lives in the float part of `idx_scores`
(`1.0f / sqrtf((float)(sum/D) + eps)`), i.e. the known soft-precision `sqrtf` modelling, not fp64.
Reverted as neutral.

Cost: `idx_scores` 40 -> 48 GPRs, `idx_pool` 48 -> 56; both stay under the 64 occupancy threshold, and
`route_topk` is unchanged. The per-kernel division gate and its AST scan are removed -- fp64 is now
carried for every kernel on a target that declares it. Coverage 36/36 asserts division is carried
rather than narrowed; all three macro configurations build.

**Full e2e on `9cf777af`** (five cases, clean reset each, md5 re-checked every boot): opseq
**88 OK / 5 FAIL / 7 SKIP**, prose **52.72**, counting **53.21**, repeat **52.70**, long **48.78**,
dialog **`text same`**. No regression against the pre-division product (52.73 / 53.19 / 52.76 / 48.82)
-- all within the ~0.04-0.1% run-to-run spread. Host coverage 36/36, kcaps and profile agreement
PASSED.

**P2 fp64 is now complete as a capability**: constants, both conversions, DADD/DMUL/DFMA and division
are all lowered, run and board-verified. What remains declared rather than supported is exactly one
bounded residual (`idx_scores`, 6 ULP, in the float `sqrtf` path), which is the pre-existing
soft-precision category, not fp64.

Remaining work for P2 fp64, in order: encoders for the four opcodes; 64-bit defs as aligned register
pairs in `assign_registers`/`dst_reg` (the backend today has no `bit_size == 64` ALU path at all, only
64-bit load/store types); F2F for the double<->float conversions at the kernel boundary; then stop
declaring the fp64 narrowing for orin.nano and move the two ledger entries from `diverge:fp64` to
`emit`. Acceptance is already defined and hard: `idx_scores` and `route_topk` must go bit-exact, taking
opseq from 87 OK / 6 FAIL to 89 OK / 4 FAIL, with `idx_pool` (the third `double` user, currently
bit-exact) not regressing.

### P2 fp64 step 1 landed: the frontend carries genuine double (2026-12-16)

The gating question was whether `double` can survive the frontend at all, since `tname()` maps
`KFE_DOUBLE` to GLSL `float` and everything downstream is therefore 32-bit. It can. Two changes:

1. `init_context()` sets `ctx->Extensions.ARB_gpu_shader_fp64 = true`.
2. The vendored `extensions_table.h` entry for `ARB_gpu_shader_fp64` has its **ES2** column raised
   from `x` (`~0`, i.e. never) to `31`. The availability predicate is
   `exts->driver_cap && gl_version >= table.version[api]`, and `_mesa_glsl_process_extension` forces
   `api = API_OPENGLES2` for an ES shader -- so with `x` the extension is rejected in compute no matter
   what the context enables. Note the column is a **GL version (31), not a GLSL version (310)**;
   setting 310 compiles and silently still fails. This is the same kind of target-specific declaration
   the table already carries for `AMD_gpu_shader_half_float`.

Verified with a standalone probe (`#version 320 es` + `#extension GL_ARB_gpu_shader_fp64 : require`):
the linked NIR now holds real 64-bit values -- `64 %5 = fmul`, `64 %7 = fadd`, `u2f64`, and
`load_const (0x3ff8000000000000 = 1.500000)`. ES has no implicit float->double promotion, so the
codegen must emit explicit `double(...)` constructors and double literals.

**Inert by construction**: codegen still narrows, so no kernel emits the type. Product rebuilt
**byte-identical** to `e5aa11d5`, coverage 33/33, kcaps and profile agreement PASSED.

Two build traps cost time here and are worth recording: `make bin/kudacc-nv` does **not** depend on
frontend sources (it reports "up to date" after a frontend edit), so the frontend must be built
explicitly via `make -C $NVCOMP -f tests/host/Makefile.host compiler OUT=$PWD/bin/nv-host`; and the
extension table lives in `extensions_table.c`, a *different* object from `glsl_parser_extras.c` that
reads it -- deleting only the latter leaves the old table linked in.

**Scope for the next step, from the sources**: `route_topk` needs only `load_const` 64, float->double,
`fadd` 64 and double->float -- no multiply, no divide -- so it is the minimal first kernel to bring to
bit-exact. `idx_scores` additionally needs `fmul`/`ffma` 64 **and `sum / D`, a genuine fp64 division**,
which is a separate sub-feature (no DDIV instruction; nvcc uses a reciprocal refinement).

**F2F, the boundary conversion, also recovered** (opcode `0x110`, source in the **src1** slot at
bits 32-40, not src0):

| direction | n | dst | src1 | bits 73-80 | w2 |
|---|---|---|---|---|---|
| F2F.F64.F32 (float -> double) | 29 | even pair | single 32-bit | `0x0c` | `0x201800` |
| F2F.F32.F64 (double -> float) | 1 + 3 | single | even pair | `0x08` | `0x301000` |

The two differ in bit 75 and in bits 84/85, so one encoder with a direction flag covers both. In
`route_topk` the 29 forward conversions are the unrolled `sum += probs[i]`, and the single reverse one
is `(float)sum` -- exactly the op set the scope above predicts.

**Backend constraint to respect when implementing**: a 64-bit value occupies two consecutive
even-aligned GPRs, so the scheduler's dependency model (`s2sets`, which tracks single registers) must
account for both halves. Getting that wrong reproduces the register-corruption class already recorded
in the benchmark notes, not a clean failure.

### Out-of-scope features: hard diagnosis with capability attribution

The plan requires device malloc/new, dynamic parallelism, printf and RDC/device link to be
hard-diagnosed and registered this period. Previously printf fell through to a generic
"unsupported CUDA builtin", malloc to "unresolved function call", and `<<<>>>` never reached
the call path at all (the lexer splits it into `<<` `<`), leaving only a parse warning while the
kernel was dropped. All three now hard-diagnose with attribution: `device printf not implemented
(printf)`, `device-side allocation not implemented (device_malloc)`, `dynamic parallelism not
implemented (dynamic_parallelism)`; `-rdc=true` remains in the driver's decline list. The
coverage gate's error now carries the frontend drop reason or the codegen decline reason instead
of only "lost before the backend". Four `test-coverage` cases assert the attribution and that no
container is published.

### Divergent-flow shuffle: from an invisible env switch to a declaration

`KUDACC_DIV_SHFL` changes compiler semantics (it permits a shuffle inside a lane-divergent
branch) and previously declared nothing. Now kcaps carries a `divergent_shuffle` capability
whose compiler dimension follows that env, and codegen sets `gctx.div_shfl` when it actually
takes that path, reporting per kernel "shuffle lowered in lane-divergent flow (convergence not
guaranteed)". In the delivery configuration **13 kernels** carry this declaration — previously
invisible. Three `test-coverage` cases assert: declined by default, compiles and declares when
enabled, and the kcaps declaration tracks the env. Artifacts byte-identical.

### SSBO ceiling 8->16 landed (with a pre-existing bug fixed)

Raising the ceiling once dropped the delivery sidecar 77->46. The real cause was that codegen's
six file-scope recursion guards (pb_depth, ps_depth, larr_depth, pn_depth, pnull_depth, cs_depth)
were **never reset per kernel**: a decline unwinding through an early return left them elevated
and every later kernel's ptr_binding returned -1. They are now reset at the top of
kudacc_glsl_kernel — an independently valid fix. Also, the frontend must raise three limits
together (MaxShaderStorageBufferBindings, Program[COMPUTE].MaxShaderStorageBlocks and
MaxCombinedShaderStorageBlocks); raising only the first does nothing.

Acceptance used an nvcc reference rebuilt from the same source with the delivery macros
(`ops_nvten.cubin`, 85 kernels) plus four new opseq rope_an cases. The four kernels show a
bounded ULP residual (maxULP<=128, maxrel<=1.17e-05, nbig<=1), not a layout bug; the other 85
stay bit-exact; llm actually dispatches to `q4k_gemv3r_rope_an` with coherent output at
19.07 tok/s. The four macros are therefore 16 and these kernels are `diverge:fp_residual`
(emitted, verified, not bit-exact). Delivery accounting: 74 emitted + 6 divergent + 5 declines,
product `47725c93`. Both libga10br (client) and gpud (daemon) carry the ceiling and must be
rebuilt too.

### Ledgers are per macro configuration, and mk.sh must check the exit code

`KUDACC_TENSOR=1 KUDACC_DIV_SHFL=1` changes which kernels the TU emits, so the ledger must
be per configuration: `ops_all.kernels` (default, 67 kernels at the time of this audit:
53 emitted / 14 declines; an 81-kernel union after the extensions merge) and
`ops_all.tensor.kernels` (delivery, 85: 74 emitted / 11 declines). `mk.sh` picks the ledger
from the macros it is given.

**Corrected acceptance bug**: `mk.sh` only checked whether `ops_all.cubin` existed. With
`-keep` the backend writes the cubin before the driver's coverage gate runs, so the file is
still there when the gate rejects — the old script copied a rejected intermediate out as if
it were a good product. It now checks the driver's exit status. The driver also prints every
codegen decline with its attribution (new `pointer_model` capability id), so a decline is no
longer just a count.

### Why a backend-declared capability list is needed

The waist of §31.3 lowers CUDA once into GLSL ES 3.10 for an implicit two-target common
denominator: codegen, frontend context and backend limits are hardcoded separately.
Accepting fp16 tokens does not establish half-precision execution; frontend and codegen
also disagree on type widths and layout, while skipped declarations distort coverage.
CUDA logical warp32 and physical subgroups must be modeled separately: a wider Adreno
wave does not justify changing the source program's 32-lane semantics.

### kcaps: one source, three consumers

One backend entry exports target identity and layout/ABI, hardware and resources,
implemented compiler features, and runtime constraints. Test evidence is tracked separately;
a hardware bit is not complete support. The driver consumes machine-readable `--caps`
queries without merging backend processes. The frontend configures profile, extensions
and limits; codegen chooses semantics-preserving lowering; consistency tests check the
declaration against device tables and implementation. This describes an offline compilation
target, not live board status or a resource reservation.

### Generation from the declaration, and a layered dialect

Each target gets separate preprocessing, semantic analysis and AST, with independently
owned lowering. Unify type layout and parameter ABI before extending references, templates
and objects. Never silently narrow 64-bit types; preserve CUDA warp mask, width and
convergence throughout. Separate per-target sidecars can retain the current format;
upgrade only when the metadata contract actually changes.

The NVIDIA dialect retains four tiers. Tier 0 reuses standard GLSL entry points, but
int64, double and atomics still require complete lowering and backend/library support.
Tier 1 private builtins add HMMA, `ldmatrix`, `cp.async` and masked warp operations;
Tier 2 private types add narrow integers and pointers; Tier 3 diagnoses unimplemented
features. The chain is kfe → common GLSL plus NVIDIA dialect → standard or extended NIR
→ backend representation → SASS, never bypassing GLSL. Stock NIR does not cover every
NVIDIA feature: extensions must preserve side effects, memory ordering, convergence and
async completion; encoding, register allocation and scheduling remain backend work.
WMMA requires headers, fragment layout, dynamic shared memory, matrix and async operations.

### An often-missed gate: source and context must agree

Source `#version` is parsed, but must match the frontend context/profile and extension
switches; the current compute entry is fixed to ES 310. Target NV desktop 450 and QC
ES 320, validating each transition separately and overriding resource limits after defaults
so desktop does not revert to 4 SSBO bindings / 4096 B. A profile change opens language
entry points, not numeric or hardware implementation, and does not itself require an ABI change.

### Boundaries

Long-term full nvcc compatibility is measured by version, C++ standard, architecture and
compilation phase. A private dialect can extend standard GLSL, not replace execution
machinery. Device malloc/new, dynamic parallelism, printf implementation and RDC/device
link receive hard diagnostics and ledger entries this phase; unimplemented recursion and
indirect calls are also rejected. Any requested kernel or target failure fails the build;
no incomplete container is published, and rejection is not support. Order: baseline and
kernel sets → ownership/diagnostics and target contract → layout/ABI → per-target profile
→ control flow/warp/memory → C++ and numeric/atomic features → WMMA → UR and performance.
Only same-configuration mechanical refactoring requires byte identity; semantic fixes need
regressions and hardware parity, coverage needs independent expected sets, and performance
needs correct output plus measured throughput.

## 31.10 The semantic contract: kmeta C01–C15, rvmeta R01–R12, checkers, preservation argument

§31.4 states the *engineering* contract: a struct layout both sides agree on.
This section upgrades it to a **checkable semantic contract** — a finite rule
enumeration C01–C15 where each rule preserves one observable of the source
kernel, a machine checker enforced at **both ends** of the sidecar, and a
semi-formal argument that lowering preserves source semantics whenever every
consumer honors the recorded semantics. It is deliberately not a mechanized
(Coq-style) proof; it is the lightweight middle point: the specification is
code, the rules are enumerable, and every rule has a counterexample test.
The RV waist carries the same discipline under the block-function ABI with
its own enumeration R01–R12, its own checker, gates, mutation suite and
standalone verifier.

### Implementation map (the contract is code, not prose)

| Piece | Where | Role |
|---|---|---|
| Rule table + checker | [`src/kmeta_contract.{h,c}`](../../projects/kudacc/src/kmeta_contract.c) | `kmeta_contract_rules[]` carries each rule's id, normative statement and the observable it preserves; `kmeta_contract_check()` decides conformance of a whole sidecar byte buffer (bounded reads, C99/C++17 clean) |
| Producer gate | `kudacc_glsl_sidecar()` in [`glsl.c`](../../projects/kudacc/src/codegen/glsl.c) | **fail-closed**: the assembled sidecar must pass the checker before the driver ever writes it |
| Consumer gates | [`nv`](../../projects/kudacc/backends/nv/main.c) / [`qc`](../../projects/kudacc/backends/qc/main.c) / [`v3d`](../../projects/kudacc/backends/v3d/main.c) backends | the same checker runs on the received bytes before any record is consumed (replaces the old ad-hoc magic/version checks) |
| Mutation suite | [`tests/test_contract.c`](../../projects/kudacc/tests/test_contract.c) (`make test`) | a 5-kernel fixture (grid-stride, shared+device helper, null tests, shuffle, sub-word buffers): positive check, then **one targeted mutation per rule** — each must be rejected *by that rule* — plus a coverage assertion that no rule lacks a counterexample, plus truncation/byte-flip robustness |
| Standalone verifier | [`tests/verify_kmeta.c`](../../projects/kudacc/tests/verify_kmeta.c) → `bin/verify_kmeta <file.kmeta>` (`--list` prints the enumeration) | wired into `make check-ops` against the 58-kernel ops TU |
| RV rule table + checker | [`src/rvmeta_contract.{h,c}`](../../projects/kudacc/src/rvmeta_contract.c) | `rvmeta_contract_rules[]` R01–R12 over the rvmeta records **and the embedded C TU**; `rvmeta_contract_check()` mirrors the GPU checker (bounded reads, safe on hostile input) |
| RV producer gate | `kudacc_rv_sidecar()` in [`rv_driver.c`](../../projects/kudacc/src/codegen/rv_driver.c) | **fail-closed** at the RV sidecar, exactly as on the GPU side |
| RV consumer gate | [`backends/rv/main.c`](../../projects/kudacc/backends/rv/main.c) (kudacc-rv) | the same checker runs before any record is consumed |
| RV mutation suite | [`tests/test_rv_contract.c`](../../projects/kudacc/tests/test_rv_contract.c) (`make test`) | a 4-kernel fixture (grid-stride SPMD, shared+barrier, warp shuffle, split-reduction argmax) built for `spacemit.k3` (non-strict FP32) so R10 has a real declaration to bite on: positive check, one targeted counterexample per rule, the same coverage assertion, 8 truncations + 2000 single-byte mutations |
| RV standalone verifier | [`tests/verify_rvmeta.c`](../../projects/kudacc/tests/verify_rvmeta.c) → `bin/verify_rvmeta <file.rvmeta>` (`--list`) | wired into `make check-ops` against `bin/ops-check/ops_all.rvmeta` |

Because the sidecar crosses a **process boundary** (driver → backend
executable, via a temp file), the same bytes are checked twice by the same
code: a non-conforming artifact can neither be emitted nor consumed, including
stale or mixed-version artifacts.

### The rule enumeration

| Rule | Normative statement (abridged; full text in `kmeta_contract_rules[]`) | Preserves |
|---|---|---|
| C01 | header magic/version/size, record count and every record inside the buffer | artifact identity & framing |
| C02 | payloads 4-byte-strided, NUL-terminated, `#version 310 es`, offsets sum to `payload_n` | the text the backend compiles is the text the producer checked |
| C03 | kernel names NUL-terminated, non-empty, unique | name-based module lookup is injective |
| C04 | params in ordinal order; pointers 8 B / scalars 4 B, offset = align-to-size of the running end; counts match | **argument correspondence** — `kuda_pack_params` and the record compute the same window |
| C05 | pointer *j* ↔ binding *j* (dense), `pointer_ordinals` the exact inverse, scalars unbound, ≤ `KMETA_MAX_SSBO` | **buffer correspondence** — runtime buffer *j* lands where the body reads |
| C06 | element kinds in range; pointer stride ∈ {1,2,4,8,12,16}, vec4 ⇒ 16; scalars scalar-kind, stride 0 | std430 layout = source pointee layout |
| C07 | flags ⊆ {ROWS, READONLY}; READONLY only on pointers; ROWS ⇒ `rows_per_group` ≠ 0; presence fields boolean | memory-view qualifiers, launch geometry well-formed |
| C08 | `local_size` ≥ 1 per axis, product ≤ 1024 | one CUDA block = one workgroup |
| C09 | GLSL `layout(local_size_*)` equals the record | runtime dispatch geometry = compiled geometry |
| C10 | one `layout(std430, binding = j) [readonly] buffer Bufj { elem bj[]; };` per pointer, elem/qualifier exactly as recorded | SSBO declarations match the record the runtime binds against |
| C11 | one `uniform <t> p<ordinal>;` per scalar of the matching type; uniform closure = scalars + the 7 reserved | **scalar values** reach the body under the right name/type |
| C12 | `grid_dim_present`/`block_dim_present`/`null_mask_present` ⇔ the corresponding injected-uniform use markers | builtin rewrites and null lowering are *declared*, never silent |
| C13 | every emitted `u_null_mask & 0x…` mask nonzero and within the pointer-bit domain | **null tests** read exactly the pointer bits the runtime sets |
| C14 | Σ declared `shared` array bytes == `shared_size` | shared-memory budget; no hidden shared aliasing |
| C15 | `uses_shuffle` ⇔ `subgroupShuffle` use + `GL_KHR_shader_subgroup_shuffle` require | **lane identity** across the warp↔subgroup map |

### The RV mirror: rvmeta rules R01–R12

The RV sidecar is not a GPU sidecar with different field names: the record set
is the same idea, but the payload is a freestanding C99 translation unit that
the cross-compiler compiles, and the entry points are block functions resolved
from the backend ELF. Its contract is therefore its own enumeration, checked
by its own total function and gated at both ends.

| Rule | Normative statement (abridged; full text in `rvmeta_contract_rules[]`) | Preserves |
|---|---|---|
| R01 | magic/version/`header_bytes`, `1 <= kernel_count <= RVK_MAX_KERNELS`, all records inside the buffer, `c_offset == header_bytes + kernel_count * sizeof(rvk_kernel_record)`, `c_bytes > 0`, `total_bytes == c_offset + c_bytes` | artifact identity and framing |
| R02 | the embedded C TU contains no NUL byte, opens with the kudacc (`rv_c`) prologue marker and includes `kudacc_rv_rt.h` | the TU the cross-compiler receives is the TU the producer emitted |
| R03 | each name NUL-terminated within `RVK_NAME_MAX`, non-empty, unique, identifier characters only | name-based entry-symbol lookup is injective |
| R04 | params in ordinal order; kind ∈ {POINTER, SCALAR}; WRITABLE only on pointers; pointers 8 B, scalars ≥ 1 B; `offset == align-to-min(size,16)` of the running end; `param_total == align4(end)`; `nparams <= RVK_MAX_PARAMS` | **argument correspondence** — libkuda `pack_params` and the record compute the same window |
| R05 | every record's `entry_offset == 0` in the sidecar stage | the backend ELF symbol table is the sole authority for entry offsets |
| R06 | low flag bits ⊆ `RVK_FLAG_*` (0x7f); nonzero upper-16 SoA bytes ⇒ COMPACT_SOA; at most one of GRID_STRIDE / LINEAR_1D / SPLIT_RED | launch partition strategy and shared-layout decisions are unambiguous |
| R07 | a record without USES_SMEM has `shared_size == 0` | no hidden shared-memory use beyond the recorded budget |
| R08 | the C TU defines exactly one `void __kuda_rv_entry_<name>(` per record, and the total entry-definition count equals `kernel_count` | name-to-code correspondence: every record resolves to exactly one compiled block function |
| R09 | inside each entry body, every recorded parameter appears as a `_pb + <offset>, <size>` unpack matching the record | the code reads each argument at exactly the recorded window position |
| R10 | `RVMETA_FLAG_STRICT_FP32` ⇒ the TU does not include the SpacemiT IME2 quantized-activation header | the declared FP32 precision contract matches the emitted lowering |
| R11 | `RVK_FLAG_SPLIT_RED` ⇒ the entry body tests both phase tags `0x80000001u` and `0x80000002u` on `_dim->grid[2]` | the two-phase split-reduction protocol the launcher drives is present |
| R12 | `RVK_FLAG_HAS_SHUFFLE` ⇒ the entry body contains a shuffle-lowering marker (`_shfl` state-machine fields, `kfe_rvv_warp` helpers, `__riscv_v` intrinsics or `vfred` reductions) | warp shuffle semantics are lowered, never silently dropped |

The RV obligations mirror the GPU ones rather than copying them: R04/R09 pin
the window on both sides (record *and* emitted unpack), R05 deliberately hands
entry-offset authority to the backend ELF symbol table instead of trusting the
sidecar, R08/R09 pin name→code and window→code agreement, and R10/R11/R12 make
the precision, split-reduction and shuffle lowerings *declared* facts rather
than silent ones. A rule the back end cannot honor is again a decline, not an
approximation.

The preservation claim carries over with the RV instantiations: *L_rv* = kfe +
`rv_*.c` producing the C TU + rvmeta record, *C_rv* = R01 ∧ … ∧ R12,
*B_rv* = faithful C99/RVV execution of the compiled block functions
(cross-compiler + K3/QEMU runtime TCB), and *R_rv* = libkuda's RV packer
packing the window exactly per R04, the launcher resolving entries from the
backend ELF per R05/R08 and driving the two-phase protocol per R11. Then
obs( Exec_rv( L_rv(K), a, G, B ) ) = obs( ⟦K⟧(a, G, B) ) modulo the same
declared relaxations *E* (FP reassociation/FMA; the IME2 quantized-activation
path is excluded by the strict-FP32 declaration R10). The C cross-compiler
additionally decides what the structural contract cannot: full C scope/type
correctness of the emitted TU — the two gates are complementary, and
`check-ops` exercises both.

### The preservation argument (semi-formal)

**Setup.** Let ⟦K⟧ be the source semantics of a supported-subset kernel
(§31.2): a function of (argument tuple *a*, grid *G*, block *B*) whose
observable *O* is the tuple of (buffer contents at reachable indices, scalar
results, termination). Let *L* be the lowering (kfe + `glsl.c`), producing
GLSL text + record *m*. Let *C* = C01 ∧ … ∧ C15, decided by the checker.

The remaining obligations are named, not hidden:

- **B_t (backend obligations).** Faithful GLSL ES 3.10 execution of the body
  (compiler/driver TCB); the §31.5 `gridDim`/`blockDim` rewrites are
  *value-preserving*: nv lowers them to `load_num_workgroups` /
  `load_workgroup_size`; Adreno folds them to constants **and** the launcher
  reshapes the dispatch so total invocations and per-invocation indices are
  unchanged (product equality, §31.5); V3D's launcher packs the recorded
  geometry into the reserved uniforms.
- **R (runtime obligations, libkuda).** `kuda_pack_params` packs the window
  exactly per C04 (same ordinal/size/offset arithmetic); pointer *j* is bound
  to binding *j*; scalars upload to `p<ordinal>`; `u_null_mask` bit *j* ⇔
  pointer *j* is NULL; the dispatch grid equals the launch grid.
- **E (declared relaxations, §31.9).** FP reassociation/FMA, `expf`→`exp2`,
  the 64→32-bit narrowing domain, and the warp↔subgroup lane bijection. These
  are the *only* permitted deviations, each with a stated domain.

**Claim.** For every supported kernel *K*, arguments *a* and geometry
(*G*, *B*): if *L(K)* passes *C* (enforced fail-closed at both ends), the
backend satisfies *B_t* and the runtime satisfies *R*, then

> obs( Exec_t( L(K), a, G, B ) ) = obs( ⟦K⟧(a, G, B) )  modulo *E*.

**Proof sketch — partition of the observable.** The GLSL body is a
statement-preserving transliteration of the source body *modulo the recorded
rewrites* (that relation is pinned separately: `test_codegen`'s literal
assertions, `check-scope`'s `file:line` refusals, and the board differentials
below). Given that, each coordinate of *O* is preserved by one rule family,
because each family fixes the interpretation of exactly the free variables
the transliteration introduced:

1. *Argument correspondence* (C03, C04, C11 + R): the *i*-th source argument
   is recoverable from the window at the recorded offset, and `p<ordinal>`
   names are injective — so every parameter read in the body denotes the
   right argument value.
2. *Buffer correspondence* (C05, C06, C10 + R): pointer ordinal *j* ↔ dense
   binding *j* ↔ declared element type with std430 stride = `elem_size`, so
   buffer index expressions denote the same memory cells as the source
   pointer arithmetic (within the declared extent).
3. *Thread-index space* (C07–C09 + B_t): `blockIdx`/`threadIdx` lower to the
   GLSL invocation IDs, and the `gridDim`/`blockDim` rewrites are
   value-preserving per target — every built-in evaluates to the same tuple
   as CUDA for the dispatch (*G*, *B*).
4. *Null tests* (C12, C13 + R): `p == 0` ⇔ mask bit ⇔ runtime pointer
   nullity; the mask-domain check forbids reading bits the runtime never
   sets.
5. *Shared memory* (C14): declared arrays sum to the recorded budget, so no
   out-of-budget shared aliasing; `barrier()` carries the `__syncthreads`
   obligation (execution-model TCB).
6. *Lane identity* (C15 + E): shuffle lowers to hardware subgroup ops under
   a lane bijection with width ≤ 32 — the declared warp↔subgroup relaxation.
7. *Framing* (C01–C03): the bytes the backend parses are exactly the bytes
   the producer checked — the two gates close the process boundary.

The observable is the tuple of these coordinates; each is preserved, hence
the tuple is preserved modulo *E*. ∎ (sketch)

**What this is not.** The checker decides the *recorded* contract, not the
source→GLSL transliteration itself; the GLSL compilers/drivers and the
execution model stay in the TCB. The RV path is not covered by this checker —
it has its own enumeration R01–R12, its own checker, gates, mutation suite and
standalone verifier (above), because the payload it gates is a C translation
unit under the block-function ABI rather than GLSL text; the two contracts are
separate by ABI, not weaker on one side. Nothing here is mechanized — the
argument's force comes from the rules being enumerable, enforced in code, and
each having a live counterexample.

### Empirical discharges (receipts)

- **Host (GPU contract)**: `test_contract` — all 15 rules reject their targeted
  mutation, coverage complete, truncation/flip robust; `verify_kmeta` on the
  58-kernel ops TU: CONFORMING; `check-ops` re-checks every shipped image
  against the sidecar (`verify_multi` / `verify_q8b` / `verify_v3d`).
- **Host (RV contract)**: `test_rv_contract` — the real `rv_c` sidecar conforms,
  all 12 rules reject their targeted counterexample, coverage complete,
  truncation + 2000 single-byte mutations survived; `verify_rvmeta` on the
  ops TU: CONFORMING (58 kernels, 12 rules). `make test` runs both suites and
  `make check-ops` runs both standalone checkers, so the discipline is
  exercised on production artifacts, not only on fixtures.
- **Host (full pipeline, 2026-12-17)**: `make check-ops` green on **all four
  targets** — kmeta CONFORMING (58 kernels, 15 rules), rvmeta CONFORMING
  (60 kernels, 12 rules), cubin 57 kernels validated, q8b 58 kernels
  validated, v3d 39 kernels validated, and the RV leg cross-compiled + linked
  into `ops_all.rvk` (135424 B) with Homebrew LLVM (`KUDACC_RV_CC` /
  `KUDACC_RV_LD`). This run exposed and fixed a latent driver bug: the GLSL
  pass hoists device calls by rewriting the shared kfe AST **in place**, so
  under `--target all` the RV pipeline consumed a mutated tree and emitted C
  with undeclared result temps (`gelu`, `q*_row`). The driver now re-parses a
  pristine AST for the RV pipeline when a GPU target ran first; the raspi5
  shipping image rebuilt afterwards is still bit-identical to the deployed
  baseline (md5 `3884187b…`), proving the fix GPU-neutral. Merging PR #26
  afterwards superseded that re-parse with a cleaner structure — RV always
  preprocesses + parses its own TU with `KUDACC_RV` defined (which also keeps
  the V3D portable-workaround twins out of the RV sidecar, now 58 kernels) —
  and `make test` + `check-ops` re-ran green on the merged tree with the
  raspi5 image still bit-identical.
- **GA10B (sm_87)**: bit-exact parity against the `nvcc -O0` differential
  (§31.2).
- **raspi5 physical board (192.168.0.15, 2026-12-17)**: `ops.v3d` rebuilt
  through the gated pipeline is **bit-identical** to the deployed baseline
  (165436 B, md5 `3884187b…`) — the gates admit the real TU without changing
  a byte; `kuda_vec_add` 61 checks OK (`RASPI5 V3D KUDA vec_add PASS`,
  vec_add ≈ 9.6 GB/s); `llm --selftest` **504 PASS / 0 FAIL** across the 14
  families; device log clean (no V3D fault/timeout).
- **QEMU RVV**: `ops.rvfatbin` self-test 0 FAIL (§31.7 flow).

---

Back to [28 KUDA: a CUDA-Compatible Compute Layer](28-kuda.md) for the
driver-API layer these binaries plug into, or
[27 GPU Support](27-gpu.md) for the shader compilers the backends reuse;
unfamiliar abbreviations are in the [glossary](99-glossary.md).