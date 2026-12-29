# 27 GPU Support Across the Mainstream Platforms

> Language: **English** | [中文](27-gpu.zh.md)
>
> Goal: see how one and the same EwokOS graphics stack drives **six real GPU
> families** — Broadcom VideoCore IV/VI (Raspberry Pi 1..4), VideoCore VII
> (Raspberry Pi 5), Qualcomm Adreno 690 (SC8280XP / 8gen3), NVIDIA GA10B
> (Jetson Orin Nano), AMD Radeon 8060S (Strix Halo, gfx1151) and Apple AGX
> (M4, Apple9) — through a
> shared daemon/IPC shape, per-machine shader
> compilers, and a CPU-first fallback contract; and know what is verified on
> each board today.
>
> This chapter builds on [13 Graphics & Windows](13-graphics.md),
> [09 IPC](09-ipc.md) and [23 Cache Maintenance](23-cache.md). The
> CUDA-compatible compute layer gets its own chapter:
> [28 KUDA](28-kuda.md). Terminology is collected in the
> [glossary](99-glossary.md).

EwokOS has no hosted GPU driver stack (no DRM/KMS, no mesa gallium driver, no
vendor kernel module). Every GPU is programmed **directly from user space**:
a machine BSP library brings the silicon up, a shared daemon (`g2dd`) owns
submission, and the `projects/` API stacks (GLES2/EGL, Vulkan, OpenCL, KUDA)
compile shaders on the device and dispatch work over IPC. The invariant
everywhere: **the CPU path is the reference; the GPU may only add speed,
never change results.**

Every code reference below points at a real file:

| Layer | File |
|---|---|
| GLES2/EGL front end + engine adapter | [`projects/opengl/libs/gles/`](../../projects/opengl/libs/gles/) |
| Shared mesa GLSL→NIR compiler front end | [`projects/opengl/libs/gles/pglcompiler/`](../../projects/opengl/libs/gles/pglcompiler/) |
| Vulkan runtime (CPU + GPU devices) | [`projects/vulkan/libs/vulkan/src/`](../../projects/vulkan/libs/vulkan/src/) |
| OpenCL runtime (CPU + GPU devices) | [`projects/opencl/libs/opencl/src/`](../../projects/opencl/libs/opencl/src/) |
| 2D/3D/CL client library (IPC verbs) | [`system/gui/libs/g2dclient/`](../../system/gui/libs/g2dclient/) |
| The shared GPU daemon | [`system/gui/drivers/g2dd/g2dd.c`](../../system/gui/drivers/g2dd/g2dd.c) |
| Pi GPU library (V3D 2.1/4.2/7.1) | [`hardwares/raspi5/system/libs/videocore/`](../../hardwares/raspi5/system/libs/videocore/), `hardwares/raspix/system/libs/videocore/` |
| Pi 5 shader compiler (V3D 7.1 QPU) | [`hardwares/raspi5/system/libs/v3dcompiler/`](../../hardwares/raspi5/system/libs/v3dcompiler/) |
| Pi 4/CM4 shader compiler (V3D 4.2 QPU) | [`hardwares/raspix/system/libs/v3dcompiler/`](../../hardwares/raspix/system/libs/v3dcompiler/) |
| Adreno driver library | [`hardwares/qcom/8gen3/system/libs/adreno/`](../../hardwares/qcom/8gen3/system/libs/adreno/) |
| Adreno shader compiler (ir3) | [`hardwares/qcom/8gen3/system/libs/adrenocompiler/`](../../hardwares/qcom/8gen3/system/libs/adrenocompiler/) |
| GA10B driver library | [`hardwares/nvidia/orin.nano/system/libs/ga10b/`](../../hardwares/nvidia/orin.nano/system/libs/ga10b/) |
| GA10B shader compiler (sm_87 SASS) | [`hardwares/nvidia/orin.nano/system/libs/nvcompiler/`](../../hardwares/nvidia/orin.nano/system/libs/nvcompiler/) |
| AGX driver library (Apple9) | [`hardwares/apple/m4/system/libs/agx/`](../../hardwares/apple/m4/system/libs/agx/) |
| AGX shader compiler (Apple9) | [`hardwares/apple/m4/system/libs/agxcompiler/`](../../hardwares/apple/m4/system/libs/agxcompiler/) (vendored asahi engine, see `VENDORED.txt`) |
| AGX KUDA BSP | [`hardwares/apple/m4/system/libs/kuda/`](../../hardwares/apple/m4/system/libs/kuda/) (`backend.c`, `image.c`) |

---

## 27.1 One stack, many GPUs

```
 app: GLES2/EGL · Vulkan · OpenCL · KUDA          (projects/*)
        │  CPU back end always present; GPU back end per machine
        │  on-device shader compile (pglcompiler front end + machine back end)
        ▼
 g2dclient  ── IPC (/dev/g2d) ──►  g2dd daemon     (system/gui)
        │  bsp_g2d_* (2D)   bsp_g3d_* (3D)   bsp_cl_* (compute)
        ▼
 machine BSP library                               (hardwares/<vendor>/<hw>)
   libvideocore (Pi)   libadreno (8gen3)   libga10b + VIC (Orin Nano)
        ▼
 the GPU itself: QPU array / a6xx CP+SP / GA10B GR+CE
```

Three properties are shared by all ports:

1. **Zero copy.** GPU work runs on the caller's buffers through their
   *physical* addresses (contiguous `sys_dma` / `shm_contig` memory, see
   [05 Memory & MMU](05-mmu.md)). There is no GPU MMU translation on the
   VideoCore path at all; Adreno's CB0 is identity-mapped (`pa == iova`);
   GA10B has a real GMMU but the driver still feeds it DMA pools. When
   fragmentation leaves no free contiguous run, the kernel can evacuate
   movable pages to build one — even on SMP, under the RCU expedited
   rendezvous ([Ch. 33](33-rcu.md)).
2. **Sticky, honest fallback.** A GPU path that declines (unsupported shader
   shape, failed bring-up, ineligible buffer) reports failure; the API layer
   latches to the CPU back end. A *submitted* dispatch is never replayed —
   it may already have written the destination.
3. **Cache discipline.** Every dispatch brackets itself with the right
   clean/invalidate sequence for its silicon (V3D L2 + TMU write combiner,
   Adreno UCHE, GA10B FB); `NOCACHE` canvases skip it. See
   [23 Cache Maintenance](23-cache.md).

## 27.2 Platform matrix

| Machine | GPU | 2D | 3D (GLES offload) | Compute (CL / Vulkan / KUDA) | Shader compiler |
|---|---|---|---|---|---|
| `hardwares/raspix/` (Pi 3) | VideoCore IV, V3D 2.1 | QPU kernels via **SRQ** launcher | — (no CSD on V3D 2.1; CPU fallback) | — | hand-written QPU assembly (`qpuasm.py`) |
| `hardwares/raspix/` (Pi 4/CM4) | VideoCore VI, V3D 4.2 | QPU kernels via **CSD** | two-pass compute rasterizer | Vulkan GPU device via CSD; no CL/KUDA | `v3dcompiler` (mesa V3D 4.2: NIR→VIR→QPU) |
| `hardwares/raspi5/` | VideoCore VII, V3D 7.1 (12 QPUs) | CSD, 8 kernels, banding/tiling | two-pass compute rasterizer | `bsp_cl` → V3D CSD | `v3dcompiler` (mesa V3D: NIR→VIR→QPU) |
| `hardwares/qcom/8gen3/` | Adreno 690 (a6xx) | `adreno_2d` | two-pass compute rasterizer | `bsp_cl` → `CP_EXEC_CS` on the CP ring; KUDA BSP | `adrenocompiler` (mesa freedreno/ir3) |
| `hardwares/nvidia/orin.nano/` | GA10B (Ampere, 1 GPC / 4 TPC / 8 SM, sm_87) | CE blit + **VIC** 2D engine | two-pass compute rasterizer | nvcc cubin → QMD launch on GR compute channels | `nvcompiler` (hand-written NIR→SASS→cubin) |
| `hardwares/amd/strix.halo/` | Radeon 8060S (RDNA 3.5, gfx1151, 40 CU) | MES + CP ring compute kernels | portablegl offload (two-pass geometry + per-pixel compute) | `bsp_cl` → CP ring dispatch; KUDA BSP rides the g2dd CL transport so compute coexists with the GUI | `kudacc` (AMDGPU gfx1151 target); `gfx1151compiler` for portablegl |
| `hardwares/apple/m4/` | Apple AGX (Apple9, 10-core base M4) | AGX 2D/3D via `agx` | AGX 3D desktop path | KUDA BSP → dynamic AGX shader registration + `KLLM_REGISTER` verb on the g2dd transport | `kudacc` (apple.m4 target) → `agxcompiler` (vendored asahi Apple9 engine) |

The Raspberry Pi family also carries the deepest **2D** acceleration (fill,
blit, alpha blend, rotate, scale, copy on ARGB8888, in place); the full
three-generation VideoCore story — mailbox firmware interface, SRQ vs CSD
launch, eligibility gates, banding/tile policy, vec4 fast path — is documented
in [`hardwares/README.md`](../../hardwares/README.md) and not repeated here.

The shared `raspix` image (one binary across Pi 3/4/5) enables the GLES
offload too: its `v3dcompiler` is the same mesa Broadcom back end built for
**V3D 4.2** (Pi 4/CM4). At init the client queries the live V3D version over
the g2d dev-cntl channel and declines to the CPU/NEON rasterizer on
unsupported silicon — Pi 3's V3D 2.1 has no CSD compute, and Pi 5 boards are
served by the dedicated `raspi5` image (V3D 7.1), so enabling the GPU path
on the shared binary is safe on every `raspix` board.

## 27.3 Raspberry Pi 5: VideoCore VII (V3D 7.1)

The Pi 5 port programs the V3D 7.1 QPU array as a **pure compute device**:
the BCM2712 binner cannot rasterize real primitives, so even 3D geometry is
transformed, lit and rasterized by CSD (Compute Shader Dispatch) compute
shaders.

- **Bring-up**: SMS power-up + hub AXI kick; registers reached through a
  `SYS_MEM_MAP_NOCACHE` window (V3D sits outside the main MMIO window); V3D
  clock pinned to max via the firmware mailbox.
- **Compiler**: `hardwares/raspi5/system/libs/v3dcompiler` runs mesa's
  `GLSL ES 3.10 → NIR → VIR → QPU` pipeline **on the device**.
- **3D shape**: a per-vertex transform pass plus a one-lane-per-triangle
  raster pass, pixel-exact against the CPU rasterizer; fullscreen coverage
  is tessellated into a grid mesh (one workgroup per textured triangle
  wedged the GPU — see the `vkolddisp` fix in the top-level README).
- **Compute**: `bsp_cl.c` delegates to `libvideocore`'s `vc_cl`, zero-copy on
  shm/dma buffers; lazy, idempotent, latched bring-up.
- **Memory headroom**: the offload framebuffer grows geometrically, so
  drag-to-resize collapses into a handful of reallocations instead of
  exhausting the contiguous pool (which would silently latch apps to CPU).

The `opengl` apps (`teapot`, `gears`, `3ddemo`, `matrix`, `Fireworks`,
`imgui_demo`, `ocean`, ...) and the Vulkan/OpenCL demos all exercise this
path through the same front ends.

## 27.4 Qualcomm 8gen3: Adreno 690 (a6xx)

The SC8280XP port drives the Adreno 690 the way the freedreno/turnip drivers
do, but entirely from user space:

- **Firmware & bring-up** (`libadreno`: `adreno_fw.c`, `adreno_gmu.c`,
  `adreno_gpucc.c`, `adreno_rpmh.c`): Qualcomm-signed zap shader, GMU and SQE
  firmwares are loaded from `/firmware` (packaged from the board's firmware
  partition, never committed to git); the GMU (GPU Management Unit) is booted
  over RPMh power domains, then the CP (Command Processor) ring is owned by
  the driver (`adreno_ring.c`).
- **Compiler**: `adrenocompiler` pairs the shared mesa GLSL→NIR front end
  with mesa's **freedreno/ir3** back end (`adreno_backend.c`), performing the
  compute NIR lowerings gallium normally does (system values, shared memory
  offsets, uniforms→UBO 0 with byte offsets). Target is fixed:
  `fd_dev_id {690, 0x060900ff}`.
- **Compute dispatch**: `bsp_cl.c` loads the serialized
  `adreno_prog_blob_t` through `adreno_3d_program_load` (the same table the
  GLES path uses) and submits one `CP_EXEC_CS` per NDRange; `__global`
  arguments bind as UAV descriptors at their resolved physical bases —
  CB0 is identity-mapped, so this is zero copy.
- **Textures**: compute sampling uses the a6xx **bindful** model — texture
  and sampler descriptors live in separate BO regions pointed at by
  `SP_CS_TEXMEMOBJ_BASE` / `SP_CS_SAMPLER_BASE`, preloaded with
  `CP_LOAD_STATE6_FRAG`; an unbound sampled slot is *declined* back to the
  CPU, never silently sampled as zero.
- **Gating**: the whole path is opt-in via `ADRENO_ENABLE=1` plus a
  successful `adreno_3d_init`; the probe result is sticky. One hardware
  contract worth knowing: fullscreen compute output framebuffers must have
  a **64-byte-aligned row pitch** — the a6xx line addressing wedges
  otherwise (fixed in the daemon/client contract).
- **NPU**: the Hexagon HTP is a separate accelerator (`libadrenonpu`,
  `apps/nputest`), not part of the Adreno graphics path.

Board-verified: GLES apps, the Vulkan apps (`vkteapot`, `vkmatrix`,
`vkfonts`, `vkolddisp`), OpenCL demos, and KUDA-driven LLM inference
([28 KUDA](28-kuda.md)).

## 27.5 NVIDIA Jetson Orin Nano: GA10B (Ampere, sm_87)

Retail Tegra234 parts have the `priv_sec_en` fuse set, so the GPU cannot be
used without walking NVIDIA's full **secure boot chain**. The `libga10b`
driver does exactly that, in user space (details and register evidence in
[`ga10b-3d-handover.md`](../../hardwares/nvidia/orin.nano/docs/ga10b-3d-handover.md)):

```
BPMP power/clock/reset → chip detect (0x17b) → fuse topology (1 GPC/4 TPC/8 SM)
 → ACR-GSP HS boot (WPR1 carve-out) → PMU RTOS boot (+ FBQ RPC: INIT_WPR_REGION,
   BOOTSTRAP_GR_FALCONS) → FECS/GPCCS HS signature → FECS ctxsw INIT_DONE
 → golden context save → per-channel compute/graphics channels
```

Two root-caused bring-up lessons are worth remembering: the PMU RTOS blocks
on its debug-log ring until the host acks the read offset (a pure-polling
driver must drain it), and the non-MIG golden context needs the global
ctx buffers (pagepool / bundle cb / attrib cb) committed before the sw
bundle, with per-channel addresses fixed up through a patch buffer.

On top of that foundation:

- **CE (Copy Engine)** blit passes without any GR falcons — the M0 sanity
  check (`ga --hw ce`).
- **Compute (M1)**: real `nvcc`-produced **sm_87 cubins** are parsed, uploaded
  into a GMMU v2 VM and launched through **QMD v3.0** on GR compute channels
  (`ga10b_compute.c`); `vectorAdd` (1024 elements, 4 blocks × 256 threads)
  is board-verified. The cubin parser and QMD builder are shared with
  `projects/kuda` ([28 KUDA](28-kuda.md)). The in-house nvcc replacement
  kudacc's GA10B, raspi5 and Adreno 690 targets are all board-verified
  (GA10B bit-exact against an nvcc reference, driving coherent LLM decoding;
  Adreno 690 signed off the 68-kernel q8b image's numerical equivalence on
  2026-12-17, pp/tg matching and beating the hand-written baseline — see
  [31 kudacc](31-kudacc.md)). The compute path currently consumes
  nvcc-produced cubins.
- **3D**: `nvcompiler` is a hand-written pure-C **NIR → sm_87 SASS** back end
  (encoder + liveness/linear-scan register allocation + structured control
  flow), synthesizing a cubin that rides the same QMD path. It is validated
  bit-exactly against nvcc 13.5 output and by a differential warp-emulator
  oracle on the host. The real `ocean` shader compiles on-board in ~0.1 s and
  renders 3840×2160 at 18–23 fps; `cube`/`teapot`/`3ddemo`/`matrix` run
  concurrently on the X desktop through GA10B, and the `g3dtest` suite
  compares 7 scenes pixel-exactly against the CPU reference.
- **VIC**: the separate Video Image Compositor engine handles 2D
  (fill/blit/scale/rotate) and is integrated into the xwin desktop
  ([`vic-2d-handover.md`](../../hardwares/nvidia/orin.nano/docs/vic-2d-handover.md)).

The base Orin port (UEFI loader, ramfs rescue shell, Ethernet) is described
in [`hardwares/nvidia/orin.nano/README.md`](../../hardwares/nvidia/orin.nano/README.md).

## 27.5a Apple M4: AGX (Apple9)

The M4 port is the sixth GPU family and the second one whose compute path
**does not own the GPU**: the board boots with the GUI enabled and `g2dd`
already owns the AGX submission queue, so the KUDA BSP
([`backend.c`](../../hardwares/apple/m4/system/libs/kuda/src/backend.c))
rides the daemon's transport instead of re-initializing the silicon.

- **AGX driver library.** [`hardwares/apple/m4/system/libs/agx/`](../../hardwares/apple/m4/system/libs/agx/)
  brings the GPU up (`agx_boot.c`), owns the UAT page tables and the dynamic
  shader table, and exposes the 2D/3D paths the desktop uses.
- **Shader compiler.** [`agxcompiler`](../../hardwares/apple/m4/system/libs/agxcompiler/)
  is a vendored GravityLinux Apple9 compute engine (`VENDORED.txt` records the
  upstream branch and commit) wrapped by `m4_pglc.c` / `m4_blob.c`. It compiles
  the GLSL that kudacc emits into Apple9 machine code. The desktop 3D path does
  **not** use it: `PGL_G3D_COMPILER_DIR` points at
  [`libs/m4pglc/`](../../hardwares/apple/m4/system/libs/m4pglc/), a
  precompiled-kernel back end that maps portablegl's fixed geometry GLSL to an
  embedded Apple9 kernel id by exact source match and declines everything else
  — which is why the machine exports `PGL_G3D_FRONTEND=no`.
- **Dynamic shader registration.** The AGX driver does carry a fixed baseline of
  eight pre-registered kllm compute shaders
  ([`shaders/*.comp`](../../hardwares/apple/m4/system/libs/agx/shaders/),
  embedded as `agx_kllm_shaders_gen.h` and looked up by id), but the KUDA BSP
  does not use them: `m4_shader_register`
  registers each kernel of the kudacc image lazily through the `KLLM_REGISTER`
  verb on the g2dd transport, and `g2dd_handle_kllm_register` re-validates the
  untrusted client blob (magic, `cmd_bytes` ≤ 1 MB, DMA window bounds,
  offsets/sizes/alignment, `code_entry`, local size ≤ 1024, NUL-terminated name)
  before it reaches `agx_shader_register`. The table holds **64** dynamic slots
  (`AGX_DYN_SHADER_MAX`); registrations are deduplicated by content hash
  (FNV-1a over name + main + launch + ABI fields, the same idiom as the BSP
  bench cache), so repeated client processes reuse slots instead of leaking
  them. There is still no unregister verb: 64 *distinct* kernels per `g2dd`
  lifetime remain the hard cap, and exceeding it returns
  `LAUNCH_OUT_OF_RESOURCES`.
- **Compute subset.** The Apple9 compute subset declines `__shared__` and warp
  shuffle, and caps the dynamic launch slot at 256 bytes (`82 + 24 × resources`,
  i.e. at most 7 package resources). Kernels outside the subset are **omitted
  with an explicit reason** — never silently miscompiled.

**Verification status.** The board port itself is verified (UEFI loader →
ANS2 NVMe ext3 rootfs, 10-core SMP, HDMI + Type-C DP 5120×2160@60 HiDPI
desktop, AGX 2D/3D, BCM4388 Wi-Fi/BT, DWC3 USB host, audio, H.264/HEVC/VP9
decode). The KUDA/kudacc compute stack on top of it is now
**device-verified**: the 70-kernel `ops.m4` image passes the on-board
`kuda_vec_add` CPU-twin suite, and the `llm` decode path runs on the AGX
with bit-exact token ids at **204–206 tok/s** tg127 on the synthetic decode
shape — 7.2× over the 28.19 tok/s starting point, reached by the split-K /
split-reduction optimization campaign documented in the
[M4 benchmark guide](../benchmark/apple-m4-kuda-step-by-step.md). See
[28 KUDA](28-kuda.md) for the backend and [31 kudacc](31-kudacc.md) for the
target, the omitted-kernel list and the efficiency comparison against
Strix Halo.

## 27.6 The shared compiler front end and `PGL_G3D`

All four 3D-capable machines share one vendored mesa **GLSL→NIR front end**
(`projects/opengl/libs/gles/pglcompiler`, upstream pin in `VENDORED.txt`).
Each machine selects its own back end through two variables in its
`system/make.inc`:

```make
export PGL_G3D=yes                     # build the GPU offload path at all
PGL_G3D_COMPILER_DIR := .../libs/v3dcompiler      # raspi5 (V3D 7.1) / raspix (V3D 4.2)
#                       .../libs/adrenocompiler   # qcom/8gen3
#                       .../libs/nvcompiler       # nvidia/orin.nano
```

A machine whose back end carries no compiler of its own (precompiled kernels
only) exports `PGL_G3D_FRONTEND=no`, and the shared front end is then neither
built nor merged — the M4 does exactly that, while kudacc's host-side
`kudacc-m4` still links the shared front end plus the vendored Apple9 engine
([31](31-kudacc.md)).

The engine adapter (`gles/src/engine/pgl_engine.c`) picks CPU vs GPU per
draw; the Vulkan and OpenCL runtimes reuse the same compiler contract
(`pglcompiler.h`) for their GPU devices, transpiling SPIR-V / OpenCL-C to
GLSL ES 3.10 compute first. Anything outside the GPU subset is **declined,
never mis-compiled**, and runs on the CPU back end with identical results.

## 27.7 Trying it

| Platform | Build gate | What to run |
|---|---|---|
| raspi5 | `PGL_G3D=yes` in `hardwares/raspi5/system/make.inc` (default) | `teapot`, `ocean`, `vkteapot`, `cltest`, `vktest` |
| raspix (Pi 4/CM4) | `PGL_G3D=yes` in `hardwares/raspix/system/make.inc` (default; runtime V3D-version gate picks Pi 4) | the same GLES demos; Vulkan apps |
| qcom/8gen3 | `PGL_G3D=yes` + `ADRENO_ENABLE=1` at runtime | same GLES/Vulkan/CL apps; `kuda_vec_add /lib/kuda/ops.q8b` |
| nvidia/orin.nano | `PGL_G3D=yes` (default) | `ga --hw ce/pmu/compute`, `g3dtest`, `ocean`, the four GLES demos |

`vktest`/`cltest` run each benchmark twice (CPU device vs GPU device) and
print a speedup table — on the Pi 5 V3D path the compute benches reach
~40–270× over the CPU interpreter, which is also the quickest way to confirm
the GPU path is really engaged (a silent CPU fallback shows ~1.0×).

---

Next: [28 KUDA: a CUDA-Compatible Compute Layer](28-kuda.md) — the driver-API
compatibility layer, its core/BSP split, and how it drives LLM inference on
Adreno 690.