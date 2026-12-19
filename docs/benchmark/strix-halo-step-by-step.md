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
| `GART_FRAG=4` (default) | 146 tok/s (213 ms / 32 tokens) |
| `GART_FRAG=0` (4 KiB) | 82 tok/s |
| `GART_FRAG=9` (2 MiB) | 140-150 tok/s |

Decode varies between 135 and 146 tok/s from run to run with the board's
clock state, so treat differences below about 10% as noise.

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
  once in this boot. Run one LLM/test process per boot and reboot between
  configurations.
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
- `docs/benchmark/q8b-kuda-step-by-step.md` (same structure for Q8B).
- `docs/benchmark/orin-nano-step-by-step.md` (same structure for Orin Nano).