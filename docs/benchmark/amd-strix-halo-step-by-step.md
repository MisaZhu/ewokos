# Strix Halo Step by Step: Build, Boot Media, GPU Validation and LLM Benchmarks

Board: AMD Ryzen AI Max+ 395 / Radeon 8060S (gfx1151), EwokOS x86-64.
Flow: **build -> prepare boot media -> boot test -> GPU operator check -> run LLM ->
compare against expected results**. Troubleshooting is chapter 8.

Machine directory: `hardwares/amd/strix.halo`.

## 1. Prerequisites

- x86-64 Linux build host with `gcc`, `binutils`, `make`, `python3` and
  `sha256sum`. The board build is native; no cross prefix is used.
- Target board with UEFI firmware (Legacy BIOS works for QEMU regression).
  A 16 GB machine is sufficient for the 1B model used below.
- Optional: QEMU with OVMF for the `kernel` run targets.
- Model: `Llama-3.2-1B-Instruct` in GGUF Q4_K_M form, about 0.74 GiB on device.
- A display or serial console. Boards without a serial port use the GOP/VGA
  console for early boot logs.

All commands below run from the machine directory unless stated otherwise.

## 2. Build

### 2.1 Kernel and userland

```bash
cd hardwares/amd/strix.halo

./build.sh kernel            # kernel/kernel.elf, kernel/kernel.img
./build.sh system            # full rootfs staging under system/build_x86/
```

`build.sh` undefines the host `__linux__` family so shared code takes the
EwokOS branches. `basic` builds a console-only profile; `xwin` is the default
full profile.

### 2.2 GPU operator image

The KUDA image is built from the shared source tree:

```text
projects/kuda/scripts/ops_all.cu
```

The board rule stages it as:

```text
system/build_x86/strix.halo/rootfs/lib/kuda/ops.gfx1151
```

`./build.sh system` then runs `final`, which copies the staging rootfs to
`system/build_x86/`. All artifact checks below use that final tree.

Default build behavior:

- if `projects/kudacc/bin/kudacc` exists, the image is regenerated from
  `ops_all.cu`;
- otherwise the checked-in `projects/kuda/cubin/ops.gfx1151` is installed and
  the build prints that it used the prebuilt file.

To regenerate explicitly:

```bash
make -C projects/kudacc
make -C hardwares/amd/strix.halo/system/libs/kuda image \
     KUDACC="$PWD/projects/kudacc/bin/kudacc"
```

Verify the result is byte-identical to the checked-in image:

```bash
sha256sum projects/kuda/cubin/ops.gfx1151 \
          system/build_x86/lib/kuda/ops.gfx1151
```

A mismatch means the compiler or the `KUDACC_AMDGPU` input set changed; do not
mix the new image with benchmarks taken on the old one.

### 2.3 LLM binary

```bash
./build.sh projects
./build.sh tools             # optional board test tools
./build.sh system final     # copy the refreshed staging rootfs to system/build_x86
make -C system initramfs     # system/initramfs.img (16 MB bootstrap)
```

This builds `projects/kuda` and then `projects/llm` with the board toolchain.
The resulting `llm` binary is staged into the same rootfs tree; `final` makes
it part of the deployable tree.

### 2.4 Pre-packaging checks

```bash
ls -l kernel/kernel.elf
ls -l system/initramfs.img
ls -l system/build_x86/bin/llm
ls -l system/build_x86/lib/kuda/ops.gfx1151
```

All four must exist before creating boot media.

## 3. Boot media

The reference layout is one disk with two partitions:

| Partition | Size | FS | Contents |
|---|---|---|---|
| p1 | 256 MB | FAT32 | `EFI/ewokos/BOOTX64.EFI`, `KERNEL.ELF`, `ROOTFS.IMG` |
| p2 | >= 512 MB | ext3 | full rootfs |

`ROOTFS.IMG` is `system/initramfs.img` (16 MB bootstrap). The persistent
rootfs comes from p2 and is selected by `/etc/kernel/kernel.conf`
(`rootfs = nvme`).

Create the rootfs image when a packaged image is preferred:

```bash
./build.sh system sd ROOTFS_MB=256   # -> system/root_x86.img
```

Copy and verify:

```bash
sha256sum kernel/kernel.elf system/initramfs.img system/root_x86.img
```

`tools/install-grub.sh` and `tools/install-esp.sh` show a reference install
flow. Any bootloader that can load `KERNEL.ELF` with `ROOTFS.IMG` as the
multiboot/EFI ramdisk is equivalent.

## 4. Boot test

Boot the target in UEFI mode. Expected early output:

```text
kuda: gfx1151 probe rc=0
```

At the shell, run the operator check:

```bash
/bin/kuda_op_check /lib/kuda/ops.gfx1151
```

A healthy board reports every test as `PASS` and ends with:

```text
opcheck: DONE fails=0
```

The launch/bandwidth probe at the end is informative only; use the LLM and
the profile table for performance decisions.

If the machine has no serial port, capture the same output through the
GOP/VGA console or redirect it to a file on the rootfs.

## 5. Running the LLM

Place the GGUF file on the rootfs (for example `/llama.gguf`) and run:

```bash
/bin/llm --raw /llama.gguf --prompt France --tokens 32 --ctx 128 \
         --cubin /lib/kuda/ops.gfx1151
```

Profile mode:

```bash
/bin/llm --raw /llama.gguf --prof --prompt France --tokens 32 --ctx 128 \
         --cubin /lib/kuda/ops.gfx1151
```

`--prof` synchronizes after every launch. It is meant for per-kernel
attribution; its absolute decode time is not comparable to a non-prof run.
Use at least 8 generated tokens for a meaningful decode number.

Useful switches:

| Variable | Meaning |
|---|---|
| `KUDA_GEMV3=0/1` | Disable/enable the fused Q4K multi-matrix launch |
| `KUDA_GEMV_WARPS` | Upper bound on GEMV warps (32..4096) |
| `KUDA_GEMV_BLOCK` | Thread block size (64..1024, multiple of 32) |
| `LLM_PACKED_GEMV=0` | Disable the packed Q4K/Q6K layout when the image provides it |

## 6. Expected results

The current default is a non-prof run with 64 KiB GART fragments:

| Configuration | Decode |
|---|---:|
| `GART_FRAG=4` (default) | 154 tok/s (771 ms / 120 tokens) |
| `GART_FRAG=0` (4 KiB) | 82 tok/s |
| `GART_FRAG=9` (2 MiB) | 140-150 tok/s |

Decode varies by a few percent from run to run with the board's clock state,
so treat differences below about 5% as noise.

The following category table is the earlier 4 KiB `--prof` reference; it is
kept for per-kernel attribution, predates the current submission path and is
not the current default throughput.

| Category | Calls | Time | Per call | Bandwidth |
|---|---:|---:|---:|---:|
| rmsnorm | 1089 | 38.4 ms | 35.3 us | - |
| add/mul/silu | 528 | 19.8 ms | 37.6 us | - |
| rope | 528 | 9.6 ms | 18.2 us | - |
| attention | 528 | 10.8 ms | 20.5 us | - |
| gemv q4k (fused) | 1888 | 207.3 ms | 109.8 us | 74.4 GB/s |
| gemv q6k | 528 | 65.5 ms | 124.0 us | 59.0 GB/s |
| lm_head | 32 | 45.6 ms | 1425 us | 151.2 GB/s |
| decode | 32 tok | 381 ms | - | 81.5 tok/s |

Pure copy bandwidth on the same board is about 196.4 GB/s. The gap between
q4k/q6k and the copy ceiling is the remaining kernel-level work, not a host
or launch artifact.

The 1 GiB GART aperture keeps the weights resident, while 64 KiB fragments
keep the translations inside the L1 TLB. The fused Q4K path merges q/k/v and
gate/up into single launches, cutting q4k calls from 3168 to 1888. The older
512 MiB aperture baseline is about 70.5 tok/s.

Kernels are submitted one at a time, each only after the previous dispatch
has retired, but the CPU writes the next submission while the GPU runs the
current one: a launch measured 14.1 us with a full CPU round trip against
8.8 us of GPU-side dispatch, and overlapping that work is worth about 25% of
decode.

### 6.1 Graphics throughput and submission chain

`g2dtest` per-frame time for the default 1920x1080 group (same board and build
chain, microseconds):

| Operation | Before | After |
|---|---:|---:|
| `fill_rect` (opaque fill) | 52 | 42 |
| `fill_alpha` (translucent fill) | 65 | 52 |
| `blit_opaque` (1:1 copy) | 70 | 51 |
| `blit_alpha` (1:1 blend) | 73 | 66 |
| `rotate_180` | 72 | 52 |
| `rotate_90_pingpong` | 404 | 76 |
| `rotate_45_bbox` | 259 | 226 |
| `scale_to_1to1` | 70 | 52 |
| `gaussian_blur_r2` | 270 | 174 |
| `mixed_frame` (fill+blit+alpha) | 197 | 159 |

At 3840x2160 the same paths measure about 82 us for `fill_rect` and
342-345 us for 1:1 copy, rotate 180 and same-size scale. Graphics chain changes:

- Added gfx1151 `uint4` vector kernels for opaque/translucent fill, 1:1
  rectangle copy and 180-degree rotation (unaligned geometries fall back to the
  scalar kernels); same-size `scale_to` takes the copy fast path, while alpha
  blend is already limited by its three-stream bandwidth.
- Rotate 90 uses a 16x16 LDS tiled transpose (both source and destination stay
  coalesced with `uint4`); arbitrary-angle rotation amortizes inverse-rotation
  coordinates across 4 rows per thread; gaussian blur adds r2/r4 four-pixel
  vector separable kernels, bit-exact against the 320x200 reference.
- Synchronous G2D/G3D submissions skip the PCIe doorbell readback and restore
  GRBM selection after the fence wait; the pre-dispatch cache invalidate and
  post-dispatch writeback stay in place.
- GART map/unmap uses a direct-mapped hint index so repeated canvas mappings
  are O(1), falling back to the linear scan on a miss.
- `gpu_submit_lock` contention now spins briefly and yields with `SYS_YIELD`
  instead of sleeping for a kernel tick.

The lock change fixes multi-thread present/compositor serialization: the EGL
profile's 4K back-buffer present copy drops from 6.81 ms to 0.72 ms, and the
4K `ocean nohud` client render loop reaches about 141 FPS (`fps_async` can run
above the 60 Hz display cadence). Later staging, lighting and event-path
fixes (6.2) raise 4K `ocean` to 199-215 FPS no-hud (about 188 FPS with the
GPU HUD) and 640x480 `teapot` to 1678 FPS no-hud / 1370-1400 FPS with the
fully-GPU HUD. All 69 G2D correctness checks pass. The watchdog guard stays
enabled (`aimax-guard 240 20 300`).

### 6.2 3D pipeline timing

Final measurements on the same board with `nohud` (4K desktop session unless
noted):

| Path | Measure | Before | After |
|---|---|---:|---:|
| `teapot` 640x480, 19200 verts / 6400 tris | FPS | 28 | 1678 nohud / 1370-1400 with GPU HUD |
| `teapot` CPU vertex lighting (SSE2, bit-identical) | per frame | 6.0 ms | 0.04 ms |
| `teapot` EGL internal flush | per frame | 28.8 ms | 0.89 ms |
| `teapot` EGL swap (wall) | per frame | 29.2 ms | 0.39 ms |
| `teapot` PGL staging + clflush | per frame | ~28 ms | 0.39 ms |
| `teapot` PGL IPC + fence | per frame | included above | 0.44 ms |
| `teapot` GPU geometry dispatch (daemon) | per frame | 0.58 ms | 0.58 ms |
| `teapot` x_run event poll (`GET_EVT`) | per frame | 5.35 ms | 0.01 ms |
| `ocean` 2560x1440 fullscreen compute | FPS | 205 | 205 |
| `ocean` 3840x2160 fullscreen compute | FPS | 107 | 199-215 |
| `ocean` 3840x2160 GPU compute | per frame | 4.0 ms | 4.0 ms |

`ocean` EGL present fallback blit is 0.29 ms at 2560x1440 and 0.67 ms at
3840x2160; `teapot` present blit is about 0.2 ms. Display scan-out `blit_phy`
runs at roughly 60/s. Final clean-boot runs sustain 4K `ocean` at about
188 FPS and 640x480 `teapot` at 1370-1400 FPS with the GPU HUD (1678 FPS with
`nohud`) for more than 10 seconds without GPU timeouts.

The teapot cost was reduced in three layers:

1. Client vertex staging copied 19200 vertices (about 460 KiB) into NOCACHE
   shm with per-vertex `memcpy` (~28 ms/frame), while daemon geometry work was
   only 0.58 ms. GLES staging is now cacheable shm on x86 with `clflush` +
   `mfence` writeback before each GPU dispatch; non-x86 keeps NOCACHE. EGL
   flush dropped from 28.8 ms to 0.89 ms.
2. CPU per-vertex Blinn-Phong lighting took 6.0 ms/frame. A four-vertex SSE2
   path (bit-identical to the scalar result: 19200-vertex `maxdiff=0`) cuts it
   to 0.04 ms.
3. `x_run` polled `X_DCNTL_GET_EVT` every frame and waited on xserverd's
   single-threaded, 60 Hz compositor loop (5.35 ms). On strix.halo xserverd
   runs with `multi_task=1` and answers `GET_EVT` on its own event-pool lock
   without taking `x_server_lock`; event polling drops to 0.01 ms.
4. The EGL fallback present split the copy across a worker pool; on G2D
   boards every band became its own concurrent G2D GPU blit (7 in flight at
   1250 FPS), which could drive the GPU into a fence timeout. `present_blt`
   now issues one `graph_blt` when G2D can take both canvases; the threaded
   CPU copy remains only for non-G2D canvases.
5. The Dear ImGui HUD originally cost about 0.5 ms/frame as two GPU texcol
   draws (716 FPS vs 1250 no-hud). A temporary CPU-rasterized HUD route was
   dropped for visual artifacts; the final HUD stays fully on the GPU:
   - `ImGui_ImplGLES2` merges adjacent same-texture commands with compatible
     clip boxes into one `glDrawElements` and tightens the scissor to the
     merged vertex bounding box, collapsing the teapot HUD's two draws into
     one.
   - gfx1151 uses a 32x32-pixel screen-tile texcol raster kernel (8x8
     threads, ordered per-pixel blending without atomics) instead of one
     workgroup per triangle, with scissor-limited tile dispatch passed through
     `ext->dispatch_*`; large translucent UI quads now parallelize across
     tiles.
   - BSP stages uniforms in cacheable DMA memory flushed with `clflush` +
     `mfence` (~0.1 ms/draw saved versus uncached stores), keeps the full
     512-byte geometry karg (truncating it to 144 B caused intermittent fence
     timeouts), skips the redundant GPU colour clear (`pgl_Clear` already
     clears the shared target CPU-side; depth is still GPU-filled), uses a
     fast stride-6 deinterleave copy, and submits depth fill, xform and raster
     as separate fence-waited launches (the compute queue can overlap
     back-to-back dispatches and read stale vout/depth).
   - The full-screen compute path also flushes the cached uniform scratch
     before dispatch.

After these changes the remaining 640x480 teapot frame is about 0.60 ms with
`nohud` (1678 FPS) and about 0.72 ms with the GPU HUD (1370-1400 FPS), limited
by `draw_teapot` CPU work (~0.33 ms), present swap (~0.04 ms) and the single
GPU HUD draw; `ocean` is compute-bound and scales with pixel count (~4.0 ms at
4K, ~1.83 ms at 2560x1440). The ocean loop uses `sched_yield()` instead of the
tick-quantized `usleep(1000)`, raising 4K no-hud from 107 to 199-215 FPS.
Full back-buffer screenshots from the final build verified clean HUD output
with no artifacts, and `aimax-guard 240 20 300` remained armed throughout.

### 6.3 Vulkan API performance

Same board and build chain, `vkteapot` against OpenGL `teapot` at 640x480:

| Path | OpenGL | Vulkan |
|---|---:|---:|
| `teapot` with GPU HUD | 1227 FPS | 1551 FPS |
| `teapot` `nohud` | 1671 FPS | 1906 FPS |

At 3840x2160 the steady-state `tuner`: `vktuner` runs about 84-114 FPS
and OpenGL `tuner` about 88-115 FPS, within the ~5% variation from the
board's clock state (Vulkan's first second includes cold start/cache work
and reads low). The watchdog guard stays armed as `aimax-guard 240 20 300`.

The Vulkan gfx1151 fast path reuses the precompiled OpenGL tile kernels:
opaque pre-lighted meshes use kind1 (`geom_xform_color` +
`geom_raster_tile`, dual position/colour streams, `uMVP` from the UBO),
while the ImGui overlay uses kind4 (`geom_xform_texcol` + 32x32
screen-tile texcol raster, stride-10 vertices, push-constant transform,
RGBA->0xAARRGGBB texture swizzle and scissor tile dispatch). The
descriptor table maps Vulkan generated-source hashes to those kernels and
the cache version is bumped to invalidate old blobs. Vulkan deferred
first-frame clearing requests the BSP fill through the existing
`color_mask` high bit `G2D_PGL_EXT_MASK_FILL_FB` (ABI unchanged), which
fills colour/depth; the ImGui Vulkan backend merges adjacent compatible
same-texture commands and tightens the scissor, `vkteapot` uses SSE2 CPU
lighting written directly into the mapped colour buffer, and `vktuner`
unmaps its static position buffer after building the coverage mesh. The
fast-layout predicates run after pipeline geometry preparation and only
enable for BGRA colour targets, falling back to the CPU otherwise.

### 6.4 kllm dense decode

`projects/kllm` also builds for `ARCH=x86 HW=strix.halo`; it needs the GPU
cold-init exclusivity (run without `g2dd` on a test init) and loads the shared
`/lib/kuda/ops.gfx1151` image. Uploads use cacheable GPU shm with explicit
`clflush` + `mfence` (`GFX1151_CACHEABLE=0` restores `SHM_NOCACHE`), and the
Strix backend selects `GART_FRAG=5` (128 KiB) for the dense decode path.
On the same board and model the upload dropped from about 91 s to 0.43 s.
The decode path stores K/V in fp16 (matching vLLM; `KLLM_KV_FP32` selects
fp32) and packs the tied Q6_K head into the interleaved-16 layout. Fused
kernels cover register-held RMSNorm + Q4_K QKV + RoPE (`q4k_qkv_norm_rope` /
`q4k_qkv_q6v_norm_rope`, RoPE table), gate/up + SwiGLU + RMSNorm
(`q4k_gate_silu_norm`), residual-add Q4_K/Q6_K GEMV with exact two-row warp
partition (`q4k_gemv_res` / `q6k_gemv_res_w32`), full-warp fp16-KV GQA
(`attention_decode_gqa_h64_32`), packed head GEMV with final RMSNorm
(`q6k_gemv_v2_i16_w32_sx_u2_norm`), and a greedy decode kernel that fuses
head argmax with the next-token embedding (`head_argmax_next` /
`argmax_q6k_embed`), avoiding the 128256-logit round trip. The BSP caches
unchanged compute-state PM4 registers between dispatches.

The batched prefill path (`prefill.cu`) defaults to 64-token WMMA chunks.
Activations are packed into a fragment-major layout indexed by
`(chunk, kb, ntile, ks, tl, part)` (`prefill_pack_wmma_x`, `rmsadd_pack_wh`,
and an 8-token-per-warp `silu_mul_pack`) so each lane reads contiguous
fragments. Q4_K and Q6_K projections use 256-thread shared-B WMMA kernels
(`q4k_gemm_wmma_sb`, `q6k_gemm_wmma_sb`; 128 output rows per block with an
8-warp shared B tile), Q4_K gate/up is a fused 16-warp shared-B launch
(`q4k_gate_up_wmma_sb`), and large Q4_K down projections split K four ways
across `grid.x` and reduce with `prefill_sum4_f32`. Causal GQA prefill
attention uses a WMMA tile with shared Q/K/V/P tiles and online softmax
(`attention_prefill_gqa_h64_wmma`). The prefill workspace, KV caches and
scratch buffers are preallocated, cached on the engine, and zero-filled at
allocation; `preload` warms the embedding row kernel. On the BSP side,
`wait_fence_ge` now spins with a bounded timeout instead of falling into
500 us `usleep` polls, removing launch-to-launch stall latency. RoPE and
causal GQA prefill attention output still matches sequential decode. The
async staged submit writes back/invalidates caches for each dispatch's
kernarg slot and carries a release barrier, with the in-flight window
capped at 96 to fit the 32 KiB CP ring; this fixes nondeterministic prefill
output, intermittent `unspecified launch failure` and long-run hangs (the
final 2027-01-01 build raises the CP ring to 64 KiB and lifts the in-flight
window cap to 2048, relying on the BSP ring-full guard; see §6.4.1).

A non-profiled 511-token prefill run on the same board/model
(`/bin/kllm /llama.gguf --raw -n 1 --ctx 1024 --temp 0 --ignore-eos
--quiet --cubin /models/kllm_ops.cubin < prompt512.txt`) measures
**prefill: 511 tokens in 59.5 ms (8586.07 tok/s)** and next token ` The`
(earlier runs on the same build: 60.7-60.8 ms). For comparison, Linux
`llama-bench` on the same GGUF with Vulkan RADV
(`llama-bench -ngl 999 -fa on -p 512 -n 0`) measured **7994.39 ± 0.00
tok/s** in the same comparison (earlier reference run 8175.8 ± 339.4
tok/s), so EwokOS kllm exceeds the measured Linux pp512 throughput
(~1.07x). Final artifacts for this build: `kllm` md5
`3ecf9e759f6e8513b304f79936a894b2`, `kllm_ops.cubin` md5
`b6dbea613dca0abd504cd928ca6efee6`.

An earlier warmed run on the preceding build (`KLLM_WARMUP=8`: one prefill
+ 8 decode tokens on the same prompt, then reset before timing) on prompt
`Count` (context 512) measures prefill 2 tokens **8.7 ms (229.52 tok/s)**
and decode 120 tokens **489.9 ms (244.96 tok/s, 4.08 ms/token)**, with the
exact expected output text (`ing the number of times a word appears in a
text can be a useful task, ...`). That build's artifacts were `kllm` md5
`8eb7dc044039b5d6405f891a8c3167dd`, `ops.gfx1151` md5
`fb2b73e91ba891a32d8147ab1264a244`; its prose/code/repeat scenarios from
Orin §7.1 (all warmed with `KLLM_WARMUP=8`; code prompt is "Write a Python
function that checks whether a number is prime."):

| scenario | prompt tok | prefill ms | prefill tok/s | decode tok | decode ms | decode tok/s | decode ms/token |
|---|---:|---:|---:|---:|---:|---:|---:|
| prose (`-n 96 --ctx 512`) | 35 | 8.6 | 4071.19 | 96 | 397.5 | 241.51 | 4.14 |
| code (`-n 96 --ignore-eos --ctx 512`) | 33 | 8.5 | 3861.91 | 96 | 389.3 | 246.61 | 4.06 |
| repeat (`-n 64 --ignore-eos --ctx 512`) | 37 | 9.2 | 4021.30 | 64 | 262.1 | 244.21 | 4.09 |

All three outputs match the sequential-decoding baseline character for
character. Decode varies about ±0.5% with board clock state (artifacts for
this earlier build are listed above).

### 6.4.1 2027-01-01 default-build closeout: 1B/3B correctness and decode/prefill gains

Root causes fixed and optimizations landed:

- Fixed the `q6k_gemm_wmma_sb` shared-B tile load stride overrun (root cause
  of 1B/3B batch-prefill wrong output) and the missing `return` in the
  `gqa_decode` h64 dispatch (which launched both attention kernels per layer).
- Fused output head (`head_fused_argmax_q6k16`: RMSNorm + packed Q6_K head
  GEMV + argmax + next-token embedding dequant) removes the two-kernel race
  and intermediate round trip; the 3B packed-head path was extended from
  `cols<=2048` to `cols<=3072`.
- Fast decode path: after `DenseEngine` clears strict order, non-strict
  dispatches skip the per-kernel global `ACQUIRE_MEM` (keeping partial flush
  and release fence; `KLLM_DECODE_INV=1` restores full invalidation).
  Prefill still invalidates every dispatch and now defaults to async
  submission (`KLLM_PF_STRICT=1` restores strict WAIT ordering).
- Prefill: fused `q4k_gate_up_silu_wmma_sb` is default; its `blockIdx` is
  chunk-major for weight L2 reuse; Q6_K down projection uses split-K=2 with
  `prefill_sum4_f32` reduction.
- Wide QKV kernel `q4k_qkv_norm_rope_w` is now default for `cols<=3072`
  (previously only 3B `cols==3072`), so 1B also uses wide `uint4` loads.
- BSP CP ring enlarged 32 KiB -> 64 KiB; kuda in-flight window cap raised
  96 -> 2048, relying on the BSP ring-full guard, reducing decode batch-boundary
  stalls.

Final default build (no environment variables; `/etc/x/kllm` +
`/models/kllm_ops.cubin`) versus same-session Linux llama.cpp Vulkan RADV:

| model / item | EwokOS kllm default | Linux same session |
|---|---:|---:|
| 1B `Count` decode 120 | **248.62 tok/s** (482.7 ms, 4.02 ms/token) | 241.75 ± 0.92 (`-p2 -r10`); 240.08 ± 2.61 (`-p512 -r3`) |
| 3B `Count` decode 120 | **101.69 tok/s** (1180.0 ms, 9.83 ms/token) | 98.15 ± 0.28 (`-p2 -r5`); 98.08 ± 0.34 (`-p512 -r3`) |
| 1B prefill 511 | **51.3 ms / 9965.09 tok/s** | pp512 8176.22 ± 107.57 |
| 3B prefill 510 | **143.9 ms / 3543.81 tok/s** | pp512 3090.98 ± 9.78 |

1B decode exceeds the previous historical best of 247.3 tok/s. Correctness:
1B/3B `Count` 120-token outputs match the CPU reference character-for-character
(544 / 433 chars); 1B/3B 511/510-token prompt outputs match the strict-prefill
baseline character for character. Final deployed artifacts: `kllm` md5
`9bf61bdde4cf52e3a19bc987fca562e7`, `kllm_ops.cubin` md5
`14500fe427ebeb27f1aeb51cc9db8a96`.

AMD official comparison note: the AMD Ryzen AI Max+ 395 blog chart for
Llama-3.2-3B-Instruct Q4_K_M (LM Studio) publishes relative multipliers only
(vs Intel Core Ultra 7 258V / Arc 140V: up to 2.1x tokens/s, up to 4x faster
TTFT, AMD TTFT about 25.3% of Intel), with no absolute tok/s; absolute
same-model comparison therefore uses the CPU reference and same-board Linux
llama.cpp Vulkan measurements above.

### 6.5 Linux vLLM baseline

On the same board in Ubuntu Linux (kernel 7.0.0-48, ROCm 10.1, Python
3.14.4, vLLM 0.35.0+rocm101, torch 2.13.0+rocm10.1.0), the converted bf16
HF model (`/home/tony/models/llama32-hf`, 2.4 GiB) loaded with
`max_model_len=512` and `gpu_memory_utilization=0.6` in the default V1
inductor + graph-capture mode (`enforce_eager=False`) measured
**1332.1–1332.5 ms for 120 tokens = 90.06–90.08 tok/s (11.10 ms/token)**
greedy on prompt `Count`, with coherent output (`ing the number of times a
word appears in a text can be a useful task, ...`). `enforce_eager=True`
gives 85.6 tok/s. The vLLM GGUF plugin path (`quantization="gguf"`) ran at
28.6 tok/s but produced degraded text, so it is excluded; the valid Linux
baseline is **90.1 tok/s**. The PyPI SGLang 0.5.10.post1 wheel (tested
2026-12-24) imports but cannot start on gfx1151 because it requires the
CUDA-built `sgl_kernel` extension (no ROCm wheel); upstream also ships
`rocm/sgl-dev:*-gfx1151*` container images, a channel that bypasses wheels
entirely (not yet tested on this board). The EwokOS SGLang subset, in contrast, runs on
this board's real GPU with the GUI live (6.7).

The GGUF-to-HF conversion must undo llama.cpp's interleaved-RoPE row
permutation for `attn_q`/`attn_k` (`reshape(nh, head_dim/2, 2, in)`,
`transpose(0,2,1,3)`), otherwise the text degrades despite correct tensor
shapes; after this fix vLLM and kllm produce the same output. kllm on
EwokOS at 247.3 tok/s warmed is **2.73-2.75x** this vLLM metric.

### 6.6 Online tuning audit and platform ceiling

Web sources on gfx1151/Strix Halo (kyuz0 toolboxes, strixhalo.wiki,
epheo's ROCm note, soothill's engine comparison, libstrix) recommend ROCm
environment switches (`TORCH_ROCM_AOTRITON_ENABLE_EXPERIMENTAL=1`,
`HIP_FORCE_DEV_KERNARG=1`, `ROCBLAS_USE_HIPBLASLT=1`,
`FLASH_ATTENTION_TRITON_AMD_ENABLE=TRUE`), `--dtype float16`, Triton
attention, `tcmalloc`, CPU/GPU performance profiles, kernel command-line
`amd_iommu=off` + GTT limits, and Vulkan/RADV for llama.cpp decode. Tested
on the board with the same 120-token greedy `Count` run:

- vLLM 0.35 bf16 baseline: 90.06-90.08 tok/s; ROCm env switches combined:
  89.80-89.81; `dtype=float16`: 89.83-90.16; `TRITON_ATTN`: 90.21-90.28;
  `max_num_seqs=1`: **90.36-90.40** (best vLLM); prefix caching off:
  89.87-90.00; tcmalloc preload: 89.95-90.06; CPU governor `performance`:
  90.04-90.07; GPU DPM `high`: 90.10-90.16.
- vLLM AWQ 4-bit (`casperhansen/llama-3.2-1b-instruct-awq`,
  `VLLM_USE_TRITON_AWQ=1`, `max_num_seqs=1`): 2909.4-2910.1 ms =
  41.24-41.25 tok/s; slower than bf16 on the Triton AWQ path.
- The same GGUF (`/home/tony/q4o/models/llama.gguf`) with llama.cpp Vulkan
  on RADV (`/home/tony/llama.cpp/build-vk/bin/llama-bench`, `-ngl 999
  -fa on -p 2 -n 120`, `RADV STRIX_HALO`, KHR_coopmat, int dot enabled):
  pp2 449-461 tok/s and **tg120 244.50-244.83 tok/s** (threads 6/8/16/32,
  `RADV_PERFTEST=nogttspill`; stable within ±0.15). This is the highest
  measured Linux decode on the same weights and quantization.
- Pending comparison: the official `rocm/sgl-dev:*-gfx1151*` image with
  `--attention-backend triton`, same greedy 120-token `Count` prompt, as a
  second Linux-side engine baseline (a more meaningful comparison than the
  90 tok/s vLLM; not yet tested on this board, excluded from current
  conclusions).
- The current `/proc/cmdline` has no `amd_iommu=off`; online reports
  <2% tg / ~6% memory-read impact for that reboot-level change, not
  applied here.

Linux vLLM best is 90.4 tok/s (kllm at 247.3 tok/s warmed is 2.735x), and
the measured platform best across engines is llama.cpp Vulkan **244.8
tok/s**; kllm at 247.3 tok/s warmed is **1.010x** that platform ceiling, so
the kudacc target is exceeded.

### 6.7 Framework stack with the GUI live: g2dd-transport KUDA

The native `llm`/kllm runs above open the GPU exclusively (test init without
`g2dd`). The PyTorch/vLLM/SGLang framework stack instead rides the GUI
daemon: `libs/kuda` builds a second backend variant with
`make KUDA_BACKEND=backend_g2d` (`src/backend_g2d.c`) that dispatches through
g2dd's CL channel via the `G2D_DEV_CNTL_CL_DISPATCH_KARG` verb instead of
re-initializing the hardware. Compute and rendering share the MES queue
g2dd owns from boot; `kuMemAlloc` returns client VAs backed by the kernel's
`sys_dma` pool (`dma_alloc`), the backend resolves them to physical bases
before dispatch, and the daemon maps the physical bases into the GART.
Fence waits park on the timer, so an
idle g2dd stays at ~0% CPU.

Build/run:

- `make -C hardwares/amd/strix.halo/system/libs/kuda KUDA_BACKEND=backend_g2d`
  stages a `libkudabsp.a` that switches `_torch` from the portable CPU-sim
  runtime to real hardware dispatch (capability-probed at link time in
  `projects/Python/3.12/Makefile`; BSP-less builds are unaffected).
- The guest loads the same `/lib/kuda/ops.gfx1151` image through
  `TORCH_KUDA_IMAGE`; small elementwise ops stay on the CPU fast path.

Board-verified with the GUI live (xserverd running, all 32 cores 93-99%
idle):

- torch reports device `AMD Radeon 8060S (gfx1151, Strix Halo)`;
  ones(256) matmul is exact (min=max=256) and 5x matmul-256 runs in 0.084 s.
- The SGLang subset's 39-case suite passes on the real GPU:
  `Ran 39 tests in 0.939s OK`.
- g2dd before and after compute: 0% CPU, 3 threads, sleeping — no load
  regression from the compute path.

Follow-up round — end-to-end `generate` is now verified on the same board.
The vLLM/SGLang loader streams GGUF weights into device-only torch
storages (chunked `torch._kuda_upload_at`) and keeps the KV cache and
rope tables on device (`zeros_device`); `backend_g2d`'s device memory
moved from the GUI's shm window to the kernel's `sys_dma` pool
(`dma_alloc`, capacity = `kernel.conf contig_phy_range`, 8G on this board,
raisable toward board RAM for much larger models). A real ~800 MB
Llama-3.2-1B GGUF (`/llama.gguf`) loads in ~28 s and greedy decode of
`Count` matches the §6.5 Linux vLLM reference;
`sglang.launch_server --model-path /llama.gguf --device cuda` serves it
over HTTP: `/health`, `/get_model_info` and `/generate` verified
host→board, a 24-token `/generate` returns the reference continuation
exactly, and three consecutive requests return identical text. The
python3 process stays at 43 MB heap / 2 MB shm — the ~1.1 GB of
weights+KV+rope all live in sys_dma — with the GUI alive throughout.
Artifacts for this round: `_torch.so` md5
`03d77894affecab954de0df4ef539350`, `vllm/model_executor/loader.py` md5
`58b70ff9cc6fe4656c2b10724bc8bd56` (maps llama.cpp's standard
`attn_output.weight` GGUF spelling alongside the older `attn_o.weight`).

MES accepts one queue setup per boot: swapping the g2dd binary requires a
reboot, not a hot restart. Artifacts for this verification: `g2dd` md5
`23b5880ee8ed3522dfebb6a3eb5572b2`, `_torch.so` md5
`5acd11f5075dc48c89ceb83adc6f519f`, `ops.gfx1151` md5
`fb2b73e91ba891a32d8147ab1264a244`.

## 7. Artifacts and verification

- Keep the exact `kernel.elf`, `initramfs.img`, `root_x86.img` and
  `ops.gfx1151` hashes with every performance number.
- Re-run `kuda_op_check` after any BSP, GART or kernel-image change.
- `tools/tco_guard.c` builds an optional hardware watchdog for unattended
  test boots. It arms the FCH TCO timer and resets the board if the test init
  does not finish.
- The GPU image is reproducible from `ops_all.cu`; a source/image hash change
  invalidates cross-version comparisons.

## 8. Troubleshooting

### 8.1 Build

- `x86_64-elf-*` not found: use this board's `build.sh`, which selects the
  native compiler and only changes the predefined OS macros.
- Missing `libkudabsp.a`: ensure `./build.sh system` ran after `bsp` was
  installed; the kuda BSP links against the staged SDK.
- `ops.gfx1151` says "prebuilt": install or build `kudacc`, or pass
  `KUDACC=` explicitly to the image target.

### 8.2 GPU init

- `MES set_hw_rsrc failed` or `kiq timeout`: the GPU was already cold-started
  once in this boot. On the exclusive direct path (`backend`), run one
  LLM/test process per boot and reboot between configurations. With the
  g2dd-transport backend (6.7), g2dd owns the cold init and compute clients
  come and go freely — but swapping the g2dd binary itself needs a reboot.
- `set_resources ok=0` is expected on this firmware and is non-fatal.
- Map failures after many tensors: check GART capacity, `GART_FRAG` and that
  no other GPU client holds mappings.

### 8.3 Boot / rootfs

- Kernel panic before init: verify `ROOTFS.IMG` is the 16 MB bootstrap and
  not a full disk image.
- Dropped to a shell without the full profile: check
  `/etc/kernel/kernel.conf` and that p2 is ext3 (`-I 128` when creating it).
- No display: use the GOP/VGA console; DCN handoff requires a valid GOP
  framebuffer.

### 8.4 LLM

- `cannot parse GGUF: --prof`: `--raw` consumes the next argument as the model
  path. Put the model immediately after `--raw`.
- Garbage tokens: verify `ops.gfx1151` matches the checked-in image and rerun
  `kuda_op_check`; a stale image with a new engine is not supported.
- Unexpectedly low decode: check whether `--prof` is enabled and whether
  `GART_FRAG` was changed from the default 4.

## References

- `README.md` in this machine directory.
- `docs/wiki/28-kuda.md` §28.6 (the g2dd-transport KUDA path in depth).
- `docs/benchmark/q8b-kuda-step-by-step.md` (same structure for Q8B).
- `docs/benchmark/orin-nano-step-by-step.md` (same structure for Orin Nano).