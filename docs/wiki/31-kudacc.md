# 31 kudacc: A Fully In-House, Cross-Platform CUDA Compiler

> Language: **English** | [中文](31-kudacc.zh.md)
>
> Goal: understand `projects/kudacc` — an nvcc-shaped device compiler that
> turns **one** CUDA source into device binaries for **four target
> families** (NVIDIA GA10B / sm_87, Qualcomm Adreno 690, Broadcom
> VideoCore VII / V3D 7.1 on raspi5, and RV64+RVV /
> SpacemiT IME2 on the K3 A100 cores), with the entire CUDA compilation
> pipeline written in-house and **no dependency on NVIDIA's proprietary
> toolchain**. This chapter walks the unified-compilation
> architecture stage by stage, with concrete diagrams.
>
> **Status: in development, with the GA10B and raspi5 sides board-verified.**
> The M1
> device-compilation pipeline is implemented and host-validated (the whole
> in-tree operator subset compiles on both targets and every artifact passes
> its loader's structural contract). On GA10B (Orin Nano) the kudacc-compiled
> operator set is now **board-verified bit-exact** against an nvcc reference
> (the opseq differential suite; the few declared divergences are tracked in
> §31.9) and drives coherent LLM decoding at ~19 tok/s; on Adreno 690 (Q8B board)
> compilation and loader contracts are verified, but on-device numerical
> parity remains hardware-gated. The V3D backend (`kudacc-v3d`,
> `--target raspi5`) compiles the subset that fits the V3D CSD CL route
> (≤4 SSBO pointers, no shared memory, no shuffle, ≤256 threads) into a
> 39-kernel `ops.v3d` image that is **board-verified on raspi5**: the
> on-board correctness suite passes, `llm --selftest` is 0 FAIL / 504 PASS
> across 14 model families, and quantized LLM decoding runs on the compiled
> image at ~15.5 tok/s on the small synthetic model after the q6k 212-byte
> pad repack (§31.7). The RV64+RVV backend (`kudacc-rv`,
> `--target riscv64|spacemit.k3`) is QEMU-verified end to end (built-in ops
> plus 57 custom CUDA kernels at VLEN=1024 and VLEN=256) and board-verified
> on the SpacemiT K3 by `k3_rvk_check`, with GGUF LLM inference running on
> the compiled images. The host-compilation / launch-lowering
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
  directions of the policy against the sidecar.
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
make -C projects/kudacc test       # host suites: kfe / scope / codegen / pack
make -C projects/kudacc check-ops  # compile ops_all.cu for the GPU targets + validate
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
  are in §31.9.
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
  full log in the
  [raspi5 benchmark guide](../benchmark/raspi5-kuda-step-by-step.md)):
  the 39-kernel `ops.v3d` passes `/bin/kuda_vec_add` (independent CPU
  references incl. the q6k pad word-load twins, `RASPI5 V3D KUDA vec_add
  PASS`) and `/bin/kuda_graph` (`RASPI5_V3D_GRAPH_OK`); `llm --selftest` is
  **0 FAIL / 504 PASS** across 14 model families (quantized logits max_diff
  ≲ 1e-3 against a double reference, tol 2e-3); streaming `vec_add` measures
  ~8.99 GB/s against a ~9.9 GB/s TMU ceiling; a small synthetic model decodes
  at **~15.5 tok/s** (prefill ~23.3 tok/s) after the q6k pad repack below.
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

- **The Adreno side of on-device numerical parity is hardware-gated.** On
  GA10B (Orin Nano) the kudacc-compiled operators are board-verified: the
  opseq differential suite is bit-exact against an nvcc reference (declared
  divergences tracked in §31.9) and `projects/llm` decodes coherently at
  ~19 tok/s. There is no Adreno model in QEMU and the q8b board has no host
  ssh route, so bit-exact GPU-vs-CPU results on Adreno are not yet signed
  off. `check-ops` itself proves the *compilation pipeline and loader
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
every target, board-verified on GA10B and raspi5 — inside a larger,
still-evolving nvcc-compatibility effort.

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

## 31.8 The CLI, shaped like nvcc from day one

The driver accepts the nvcc device-compilation surface so existing build
lines port with minimal change: `-o/-I/-D/-U/-E`, `-std=c++11/14/17`,
`-arch=sm_87`, `-gencode arch=compute_87,code=sm_87`, `-cubin`, `-fatbin`,
plus the kudacc extension
`--target qcom8gen3|orin.nano|raspi5|riscv64|spacemit.k3|all`
(default `all`; the RV entry is added when `kudacc-rv` is built),
`--kfatbin` (the default multi-arch mode) and the RV-path flags `--rvk`,
`--rv-march=<isa>`, `--strict-fp32`, `--trace-passes`. Benign flags (`-lineinfo`,
`-G`, `-w`, …) warn-and-ignore; semantics-changing flags (`-use_fast_math`,
`--fmad=false`, `-ftz=true`, …) and host-phase flags (`-c`, `-rdc=true`,
`-ptx`, …) are **declined with diagnostics**. The full matrix is in the
[kudacc README](../../projects/kudacc/README.md).

"100% nvcc" is a staged target, not M1: the CLI and phase model are
nvcc-shaped from the start so coverage can grow without rework.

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

The manifest for `ops_all.cu` lives at `projects/kuda/scripts/ops_all.kernels` (67 kernels:
NV 53 emitted / 14 registered declines, QC 54 / 13). `verify_multi` now requires exact set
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
be per configuration: `ops_all.kernels` (default, 67 kernels: 53 emitted / 14 declines) and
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

---

Back to [28 KUDA: a CUDA-Compatible Compute Layer](28-kuda.md) for the
driver-API layer these binaries plug into, or
[27 GPU Support](27-gpu.md) for the shader compilers the backends reuse;
unfamiliar abbreviations are in the [glossary](99-glossary.md).