# raspi5 kuda Step by Step: Build, SD Card, Boot Test and Expected Results

> Language: **English** | [中文](raspi5-kuda-step-by-step.zh.md)

Board: Raspberry Pi 5 (BCM2712, 4×Cortex-A76 / VideoCore VII **V3D 7.1**), EwokOS. The flow is:
**build → create the SD card → boot on the board → run the kuda self-test and the llm benchmark →
compare against the expected results**. Pitfalls and diagnostics are collected in chapter 8; the
main flow only says what to do.

- The machine directory is `hardwares/raspi5` (a submodule; older documents say `machines/raspi5`).
  `system/make.inc` exports `HW=raspi5 ARCH=aarch64 ARCH_VER=v8`, so most sub-makes pick the machine
  up automatically; the top-level `kernel` / `system` / `projects` invocations still pass
  `HW=raspi5 ARCH=aarch64` explicitly.
- The Pi 5 is brought up by the **Raspberry Pi GPU firmware** (`start4.elf` / `fixup4.dat` /
  `bootcode.bin` + `config.txt` + a `bcm2712` device tree) on a FAT32 partition, which then loads our
  kernel as `kernel8.img` at `0x80000` (`kernel/config.mk`). Chapter 3 reflects that.
- The numbers in chapter 5 come from the **2026-12-16 measurements** on the running board
  (code baseline hardwares `859947b` / projects `9ef0cc98`, plus the same-day q6k pad-repack
  change of §5.5), accessed over SSH at `192.168.0.15`;
  **refreshed on 2026-12-17 over SSH at `10.91.8.147` with the latest kudacc image + the uniform
  canvas attach-cache fix — see §5.7** (§5.1–5.6 keep the 12-16 historical figures).
  The SD-card / serial-boot flow in chapters 3–4 follows wiki ch. 14
  ([14-raspi-image.md](../wiki/14-raspi-image.md)) and [tools/makesd.sh](../../tools/makesd.sh);
  the board used for chapter 5 was already flashed and reached over the network, so the flash steps
  themselves are marked **【to be verified on a fresh card】** where they were not re-run this session.
- The GPU kernels are a **portable V3D QPU image (`ops.v3d`) compiled by the in-house `kudacc`**
  (wiki ch. 31), not an nvcc cubin and not an on-board shader compiler. `kudacc --target raspi5`
  packs the QPU image; the same `ops/*.cu` sources also build a CPU sim twin (`-DKUDA_SIM`).

---

## 1. Prerequisites

| Item | Requirement |
|---|---|
| Cross toolchain | `brew install --cask gcc-aarch64-embedded` (Arm GNU Toolchain, provides `aarch64-none-elf-*`); `kernel/platform/aarch64/make.rule` hardcodes that prefix. Check `which aarch64-none-elf-gcc` and add its `bin/` to PATH if missing |
| Host tools | `python3`, `clang`/`clang++` (or `gcc`/`g++`) — `kudacc` is a **host** tool; the machine `kuda/Makefile` pins `HOST_CC`/`HOST_CXX` so a cross compiler never leaks into it |
| SD card environment | macOS can partition + format the FAT32 bootfs (`tools/makesd.sh`, needs `brew install e2fsprogs` for `mke2fs`); **the ext3 rootfs must be written from Linux** (a VM/QEMU or a real Linux host) — macOS cannot mount ext3 |
| Serial | 115200 8N1 on the Pi 5 debug UART (GPIO14/15, header pins 8/10); `ls /dev/cu.usbserial*` to find the cable. Login `root`/`root` |
| Network (optional) | the board used here runs `sshd` (`192.168.0.15` on 12-16, `10.91.8.147` for the 12-17 re-measurement); `scp`/`ssh` are the convenient path for swapping `ops.v3d` and running `llm` without a serial cable |
| Models | the benchmark model is a **llama-architecture** synthetic GGUF (random weights, Q4_K/Q6_K quantized), generated on-board with `llm --synth` (no download needed); real `*.gguf` models can be copied into the rootfs, but see the **large-allocation freeze** pitfall (8.5) before loading anything ≥0.3 GB |

---

## 2. Build

**Run every machine-side build from inside `hardwares/raspi5`** (`final` uses
`FINAL_DIR = build_$(ARCH)` relative to the current directory; calling it elsewhere puts the
artifacts in the wrong place and `make sd` then packs the wrong tree).

```bash
cd hardwares/raspi5

make -C kernel HW=raspi5 ARCH=aarch64     # -> kernel/kernel_2712.img  (BUILD_DIR = .)
make -C system x HW=raspi5 ARCH=aarch64   # userspace; final lands in system/build_aarch64/
```

`system` targets are cumulative: `basic ⊂ network ⊂ gui ⊂ x` (`x` is the default and includes the
desktop and all drivers). **`kuda_vec_add` / `kuda_graph` only link in the `gui` phase** — they need
`libg2dclient`, which `gui/libs` stages just before `make -C libs/kuda test` runs
(`system/Makefile` `gui_sys`). On a fresh SDK a `basic`-only build cannot link them.

### 2.1 raspi5 test stack (ops.v3d / kuda_vec_add / llm)

```bash
# 1) KUDA kernel image ops.v3d + the sim/bsp libs.  The IMAGE rule builds kudacc
#    (host) and then compiles projects/kuda/scripts/ops_all.cu into the V3D image.
cd hardwares/raspi5
make -C system/libs/kuda HW=raspi5 ARCH=aarch64
#    -> system/build_aarch64/raspi5/rootfs/lib/kuda/ops.v3d

# 2) test programs (kuda_vec_add, kuda_graph) -> rootfs/bin/
make -C system/libs/kuda test HW=raspi5 ARCH=aarch64

# 3) llm: must be built gguf -> tok -> engine -> bin (each lib installs its headers into the SDK)
cd projects/llm
for d in gguf tok engine; do make -C libs/$d HW=raspi5 ARCH=aarch64; done
make -C bin/llm HW=raspi5 ARCH=aarch64
```

`make -C system x` already runs the kuda `test` link in `gui_sys` and `final` copies
`rootfs/*` into `system/build_aarch64/`, so after a full `x` build the three artifacts are usually
already in the final tree. If you built them separately, confirm they landed:

| Artifact | Produced at | Final location |
|---|---|---|
| `ops.v3d` | `system/build_aarch64/raspi5/rootfs/lib/kuda/ops.v3d` | `system/build_aarch64/lib/kuda/ops.v3d` |
| `kuda_vec_add` | `system/build_aarch64/raspi5/rootfs/bin/kuda_vec_add` | `system/build_aarch64/bin/kuda_vec_add` |
| `kuda_graph` | `system/build_aarch64/raspi5/rootfs/bin/kuda_graph` | `system/build_aarch64/bin/kuda_graph` |
| `llm` | `system/build_aarch64/raspi5/rootfs/bin/llm` | `system/build_aarch64/bin/llm` |

### 2.2 Rebuilding just the kernel image (kudacc)

When only a `projects/kuda/libs/kuda/ops/*.cu` kernel changed, you do not need a full system build:

```bash
# build the host compiler once (clang preferred, gcc fallback)
make -C projects/kudacc bin/kudacc bin/kudacc-v3d CC=cc HOST_CC=clang HOST_CXX=clang++ AR=ar

# compile the whole ops TU into a V3D image
projects/kudacc/bin/kudacc --target raspi5 -o /tmp/ops.v3d projects/kuda/scripts/ops_all.cu
```

The image is a `KVD7` container (magic `0x3744564b`); the raspi5 payload is the V3D QPU kernel table.
To prove a change is **isolated to one kernel** (the A/B discipline used in chapter 5), diff two
images per kernel — blob bytes, spill bytes and code equality — rather than trusting the source
diff alone. A helper used this session prints `kernel / blobA / blobB / spillA / spillB / code` and
a `differing=N` count; the goal is that **only the kernels you touched/added differ** (`differing=1`
for a single-kernel edit, `differing=2` for the two added q6k pad twins) with `spill=0`.

### 2.3 Pack the rootfs image (`make sd`)

```bash
cd hardwares/raspi5/system
make sd HW=raspi5 ARCH=aarch64        # -> root_aarch64.img (512 MB ext3, -b 4096 -I 128)
```

`make sd` creates a 512 MB ext3 image and `e2cp`s the whole `FINAL_DIR` (`build_aarch64/`) into it.
**Building a single driver/app directory only updates `build_aarch64/raspi5/rootfs/`; it does not
repack `root_aarch64.img`.** Re-run `make sd` before flashing, or you flash the old system (wiki
ch. 14.2). When in doubt compare mtimes: `root_aarch64.img` must be newer than the binaries you built.

---

## 3. SD card creation

The Pi 5 SD card has two MBR partitions (wiki ch. 14.1):

```
SD card
├── Partition 1 (FAT32, label bootfs, MBR type 0x0C)   ← the GPU firmware only reads FAT32
│   ├── bootcode.bin / start4.elf / fixup4.dat            GPU firmware (Pi 5 uses the *4 files)
│   ├── bcm2712-rpi-5-b.dtb (+ other model dtbs)          device trees
│   ├── config.txt                                        boot configuration ([pi5] section)
│   └── kernel8.img                                       ★ our kernel (kernel_2712.img renamed)
│
└── Partition 2 (ext3, label rootfs, MBR type 0x83)
    └── the complete root filesystem (copy of build_aarch64/ or root_aarch64.img)
```

The firmware files and `config.txt` for all Pi models are in
[tools/bootfs/raspix/](../../tools/bootfs/raspix/), ready to use. **The kernel must be named
`kernel8.img` on the card**: `config.txt` sets `arm_64bit=1` and no `kernel=` override, so the
firmware loads the default `kernel8.img` at `0x80000` — copy `kernel/kernel_2712.img` across under
that name.

### 3.1 Partition + format (macOS)

```bash
diskutil list                              # be VERY sure of the disk number — not your hard drive
sudo tools/makesd.sh /dev/disk4
```

`makesd.sh` unmounts the card, writes a fresh MBR with `fdisk` (p1 FAT32/LBA `0x0C` start 2048
size 262144 = 128 MiB; p2 Linux `0x83` start 264192 to end), formats p1 with
`newfs_msdos -F 32 -v bootfs` and p2 with `mke2fs -t ext3 -b 4096 -I 128`. It deliberately avoids
`diskutil partitionDisk`, which deadlocks on DiskArbitration on this host. It refuses `/dev/disk0`.

### 3.2 bootfs (p1, macOS mounts FAT32 directly)

```bash
cp tools/bootfs/raspix/* /Volumes/bootfs/
cp hardwares/raspi5/kernel/kernel_2712.img /Volumes/bootfs/kernel8.img   # ★ rename
sync; diskutil unmountDisk /dev/disk4
```

`config.txt` `[pi5]` carries `disable_fw_kms_setup=1`, `max_framebuffers=2`, `dtparam=pciex1`,
`gpu_freq=1150`, `over_voltage_delta=25000`; `[all]` carries `arm_64bit=1`, `enable_uart=1`,
`force_turbo=1`. The GPU clock / voltage knobs are the raspi5 tuning surface (chapter 6).

### 3.3 rootfs (p2, must be written from Linux)

macOS cannot mount ext3 — do **not** try third-party ext3 drivers (they corrupt permissions,
symlinks and device nodes). In a Linux VM / host with the card passed through as `/dev/sdX`:

```bash
# Method A (recommended): dd the packed image straight into partition 2
sudo dd if=root_aarch64.img of=/dev/sdX2 bs=1M conv=fsync
sudo e2fsck -f /dev/sdX2

# Method B: copy the final tree in with e2cp
sudo e2cp -rap build_aarch64/* /dev/sdX2:/
```

After copying, confirm the test stack is complete on p2:

```
etc/init.rd  etc/kernel/kernel.conf
bin/llm  bin/kuda_vec_add  bin/kuda_graph
lib/kuda/ops.v3d
drivers/raspi5/{g2dd,net,uartd,...}
```

### 3.4 Verify before unplugging **【to be verified on a fresh card】**

```bash
sudo fsck.vfat -n /dev/sdX1; sudo e2fsck -fn /dev/sdX2
sudo fdisk -l /dev/sdX | tail -6           # MBR, p1=0x0C, p2=0x83 last
# bootfs must contain kernel8.img (not kernel_2712.img) + start4.elf + config.txt + a bcm2712 dtb
```

---

## 4. Boot test

### 4.1 Serial console

Wire the USB-TTL cable before powering on (cross-connect: cable RX → Pi TX, cable TX → Pi RX):

```
USB-TTL cable         Pi 5 40-pin header
─────────────────────────────────────
GND (black)  ──────────► Pin 6  (GND)
RXD (white)  ──────────► Pin 8  (GPIO14 TXD)
TXD (green)  ──────────► Pin 10 (GPIO15 RXD)
```

```bash
screen /dev/cu.usbserial-XXXX 115200      # macOS, Ctrl-A K to exit
# or: minicom -D /dev/ttyUSB0 -b 115200   # Linux
```

### 4.2 Expected serial output

```text
=== ewokos booting ===
kernel: init kernel malloc     ... [OK]
kernel: init sd                ... [OK]
kernel: load kernel config     ... [OK]
kernel: remapping kernel mem   ... [OK]
  machine              Raspberry Pi 5
  arch                 aarch64-16k
  cores                4
-----------------------------------------------------
kernel: init kernel event      ... [OK]
kernel: loading init ... [ok]
kernel: start cores ... 0 1 2 3

init: rootfs selected=sd bootnet=0
switchroot: bootfs pid=... /boot
[/dev/tty0] login:
```

### 4.3 Verdict

| You see | Meaning |
|---|---|
| `kernel: start cores ... 0 1 2 3` (no `N:FAIL`) | SMP is fine |
| `init: rootfs selected=sd bootnet=0` | the SD rootfs mounted |
| `[/dev/tty0] login:` appearing once and waiting | boot finished, serial input works |
| `init: no rootfs backend succeeded` | rootfs did not mount → 8.3 |
| nothing at all on serial | check `enable_uart=1`, the cable cross-over, and that the kernel is named `kernel8.img` → 8.2 |

### 4.4 Run the kuda self-test and the llm benchmark

After logging in (`root`/`root`), or over SSH. The V3D backend is probed through `g2dd`; a healthy
`kuda_vec_add` prints `device: VideoCore VII (V3D 7.1)` and ends with `RASPI5 V3D KUDA vec_add PASS`.

```sh
# correctness + perf: 61 checks (vec_add / eltwise / rope / gelu / q4k / q6k / q6k pad
# word-load twins q6k_gemvw+q6k_roww / q8_0 / q4_0 / silu_mul / rope_qk) then perf_vec_add,
# perf_q4k_gemv, perf_copy_latency.
/bin/kuda_vec_add                       # defaults to /lib/kuda/ops.v3d
/bin/kuda_vec_add /lib/kuda/ops.v3d     # explicit image path (argv[1])

# llm correctness gate: GPU logits vs a double reference across 14 model families
/bin/llm --selftest /lib/kuda/ops.v3d

# generate a small synthetic llama model (ramfs /tmp; vanishes on reboot) and benchmark decode
/bin/llm --synth /tmp/small.gguf E=1024 L=4 KV=4 HD=64 FF=4096 V=4096 CTX=256
/bin/llm --bench /tmp/small.gguf --pp 16 --tg 127 --cubin /lib/kuda/ops.v3d --prof

# CL multi-core supergroup issuance window (default on; 0 = legacy serialized fallback)
devcmd /dev/g2d csdsgid              # query -> "csdsgid 1"
devcmd /dev/g2d csdsgid 0            # A/B fallback; the next dispatch picks it up
```

- **`llm` needs an explicit `--cubin /lib/kuda/ops.v3d`.** The default cubin string is `ops.cubin`,
  which `resolve_cubin` turns into a *relative* path → `kuModuleLoad ... file not found`
  (`projects/llm/bin/llm/llm.c`). A path ending in `.v3d`/`.cubin`/`.fatbin`/`.q8b` is used as a file.
- **`--bench` clamps ctx to the model's trained `n_ctx`.** With `CTX=128` the run aborts with
  `prompt 16 tokens + 127 new > ctx 128`; synth with `CTX=256` so `pp16+tg127` fits. Omitting
  `--ctx` auto-sizes to `pp+tg+64` (=207 here).
- `--prof` prints a per-category kernel-time breakdown (rmsnorm / attention / gemv q4k / gemv q6k /
  lm_head / …) with GB/s for the weight-streaming categories — the attribution tables in 5.4–5.5.
- **`LLM_Q6PAD=0` disables the q6k pad repack** (§5.5) and falls back to the byte-wise q6k kernels —
  the A/B kill switch. The device shell drops `VAR=x cmd` prefixes, so set it via an uploaded
  script (8.7).
- **`csdsgid` is default-on** (§5.8): CL compute dispatch programs CFG3 `MAX_SG_ID` so a job's
  supergroups issue concurrently across the 3 V3D cores. `devcmd /dev/g2d csdsgid 0` restores the
  legacy serialized issuance for A/B — the knob is read per dispatch, no relaunch or rebuild needed.
- On-device diagnostics use **`slog`**, not `klog`, and there is **no `/proc/meminfo`** (this is
  EwokOS, not Linux); see 8.5.

---

## 5. Expected results (measured 2026-12-16; 2026-12-17 refresh in §5.7, multi-core dispatch in §5.8, compiler fix + attention online softmax in §5.9, device argmax + MTP drafting in §5.10)

### 5.1 Platform state and correctness

| Check | Expected |
|---|---|
| `kuda_vec_add /lib/kuda/ops.v3d` | all checks OK, ends `RASPI5 V3D KUDA vec_add PASS`, no `mismatch` |
| `llm --selftest /lib/kuda/ops.v3d` | **0 FAIL / 504 PASS** across 14 families (llama / mistral / qwen2 / qwen3 / gemma / gemma2 / phi3 × F32 / quantized); quantized logits `max_diff ≲ 1e-3` (tol `2e-3`), F32 `≈ 1e-6` |
| `ops.v3d` (deployed) | **39 kernels / 153348 B / md5 `182935e0…`** (12-17 compiler fix + attention online softmax, §5.9); previous pad image 165436 B / md5 `3884187b…` (12-16); latest-kudacc re-measurement image md5 `911f3f42…` (§5.7) |
| `llm` | 715944 B / md5 `373f98fa…` (12-16); 12-17 build 719880 B / md5 `e0bfe491…` |
| `kuda_vec_add` | 319112 B / md5 `99f6cc7a…` (12-16); 12-17 build md5 `b982aeac…` (same size) |

> **2026-12-26 refresh (§5.10):** the deployed `ops.v3d` is now 55 kernels (19 omitted) /
> 218844 B / md5 `8c409ba4…`, carrying the no-shared-memory `argmax_f32_parts` twin; the llm
> selftest also covers qwen35 / qwen4exp. Re-tested subsets after the argmax fix: `LLM_ONLY=qwen35`
> **432 passed / 0 failed**, `LLM_ONLY=llama,gemma4,qwen3` (substring also matches qwen35) **700
> passed / 0 failed** — MTP speculative drafting actually drafts and verifies now.

> The trailing `gemma4` synthetic in `--selftest` can print `device alloc failed … rc=2` on a
> fragmented GPU-physical region (8.5); that is an allocation failure, **not** a kernel correctness
> failure — judge the 14-family PASS/FAIL set, not the tail load.

### 5.2 Streaming bandwidth (`perf_vec_add`)

| Shape | Result (12-16) | 12-17 re-measurement (§5.7) |
|---|---|---|
| `vec_add n=1048576` (2 reads + 1 write) | **≈1.40 ms/launch, ≈8.99 GB/s** | **1.20 ms/launch, 10.51 GB/s** |
| workgroup sweep, `wg=3` (6 CSD groups) | **≈9.9 GB/s** — the TMU streaming ceiling | **11.50 GB/s** |

The launcher's `// v3d_grid_stride` pragma collapses dispatch to `V3D_GS_MAX_WG=24` CSD groups;
`local_size=128`, `block=256` ⇒ CSD groups = 2×grid, so `wg=3/6` probe below the cap. Few groups =
fixed per-workgroup CSD setup dominates; many groups = TMU streaming ceiling. This ~10–11.5 GB/s is
the **hardware bus ceiling** the quantized gemv kernels are measured against.
Also measured on 12-17: launch floor (1 wg×256) **0.020 ms/launch** (attach-cache hits; 0.233 ms
with the cache off), memcpy 4MB HtoD **3.34 GB/s** / DtoH 0.69 GB/s.

### 5.3 q4k gemv op-level A/B (`perf_q4k_gemv`, reversed-order passes)

Two 37-kernel images differing **only** in `q4k_gemv` (per-kernel codegen diff proves isolation):
pre-affine md5 `77f5d651…` (156156 B) vs affine md5 `2c98bbce…` (155516 B). The affine variant
factors the per-weight scale out of the dot in `q4k_quad_dot` (PORTABLE): `ds*sum(q*x) - dm*sum(x)`;
blob 8836→8196 B, spill=0.

| Shape (N, K) | pre-affine | affine | Delta |
|---|---|---|---|
| 4096, 4096 | 9.831 ms / 0.96 GB/s | 9.305–9.310 ms / 1.01 GB/s | **+5.3%** |
| 14336, 4096 | 34.258 ms | 32.50 ms | **+5.1%** |
| 4096, 14336 | 37.40 ms | 36.04 ms | **+3.7%** |

All correctness checks PASS; timings stable to <0.1% across reversed-order repeats.

12-17 re-measurement on the latest image (md5 `911f3f42…`): 4096×4096 **7.97 ms / 1.18 GB/s**,
14336×4096 **27.87 ms / 1.19 GB/s**, 4096×14336 **31.18 ms / 1.06 GB/s** — a further ~+17% over the
affine baseline (latest kudacc codegen + attach-cache hits, §5.7).

### 5.4 q4k affine decode A/B + attribution (historical, before the q6k pad repack)

Model: a synthetic **llama** GGUF (random weights, Q4_K/Q6_K quantized),
`E=1024 L=4 KV=4 HD=64 FF=4096 V=4096` (0.04 GiB on device, loads reliably), `--pp 16 --tg 127`,
greedy temp 0, reversed-order passes:

| Image | tg126 decode | tok/s |
|---|---|---|
| pre-affine | 11468.5 / 11475.1 ms | 11.07 |
| **affine (deployed)** | 11343.6 / 11336.6 ms | **11.20** |

**+1.2% decode**, consistent with the `--prof` attribution below (gemv q4k is 28.8% of kernel time
× 5.3% op gain ≈ 1.5%).

`--prof` breakdown (affine image, before the q6k pad repack, ≈12.25 s in kernels):

| Category | Share | GB/s | Note |
|---|---:|---:|---|
| gemv q6k | **39.3%** | 0.43 | dominant remaining cost |
| gemv q4k | 28.8% | 0.97 | affine-factored |
| attention | 19.1% | — | next-largest target |
| lm_head | 8.2% | 0.44 | q6k row dot |
| rmsnorm | 3.9% | — | |
| add/mul/silu, rope, emb, logits d2h, argmax | <1% each | — | |

### 5.5 q6k 212-byte pad repack — solved (2.47× op, +38% decode)

**History (negative results).** q6k (gemv q6k 39.3% + lm_head 8.2% ≈ 47% of decode at ~0.43 GB/s,
~2.3× slower per byte than q4k) first resisted two in-place attempts: scale-hoist only
(`s*sum(q*x)`) was neutral (4833.6 ms, 11.17 tok/s), and word-load + funnel realign **regressed**
0.43 → 0.32 GB/s (6461.4 ms, 9.67 tok/s). Mechanism: Q6_K's super-block stride is **210 B = 2-byte
aligned** (Q4_K is 144 B = 4-aligned), so whole-word loads over the native layout need a runtime
funnel realign `(w[q]>>sh)|(w[q+1]<<(32-sh))` whose extra `w[q+1]` load roughly doubles TMU ops.
The bottleneck is byte-wise TMU loads, not arithmetic — the fix must remove the realignment, not
factor the math.

**The fix: repack to a 4-aligned layout.** The engine now repacks every Q6_K tensor at upload
(`q6k_repack_pad` in `projects/llm/libs/engine/src/llm.c`): each 210-byte block is copied into a
**212-byte block** (+2 zero bytes). 212 = 4×53, so on the 256-aligned device allocations every
block stays 4-byte aligned and `ql`/`qh`/scales/`d` all load as whole `uint32` words — no funnel
shift. Two new portable kernels consume the padded layout: `q6k_gemvw` (gemv) and `q6k_roww`
(embedding/lm_head row dot), a runtime-bound rolled loop over 4-weight quads with only three quant
words live at a time (unrolled word-dot bodies spill to TMU scratch on V3D). Cost: +0.95% weight
bytes. The repack is gated on both kernels being present in the image, and **`LLM_Q6PAD=0` is the
kill switch** that falls back to the byte-wise baseline kernels (set it via an uploaded script —
the device shell drops env prefixes, 8.7).

**A kudacc codegen hazard found on the way.** The first pad build passed the host differential and
sim but failed on the board (selftest 419 PASS / 85 FAIL; `kuda_vec_add` `q6k_gemvw` got 5447.91 vs
want 501.99 at N=1, K=256). Root cause: **the kudacc V3D portable path drops the sign extension of
an `(int8_t)` narrowing cast applied to a `uint32` expression** — the extracted scale byte stays
unsigned. A host fault model treating the scales as unsigned reproduced the device output exactly.
Signed loads through `(const int8_t*)` pointers are unaffected (the baseline kernel passes).
Workaround in the kernel: sign-extend arithmetically, `v - ((v & 0x80) << 1)` (`q6k_sc_w` in
`q6k_gemv.cu`). See 8.7; any new portable kernel extracting signed sub-word fields from word loads
must avoid narrowing signed casts and must be checked on the real V3D backend.

**Verification chain (all on the fixed build).** Host differential `bad=0` (worst row rel
9.2e-5); per-kernel image diff vs the affine baseline: `differing=2` — only the two added kernels,
all 37 baseline kernels byte-identical; `verify_v3d` all-validated, `q6k_gemvw` blob 4324 B /
`q6k_roww` 4428 B, **spill = 0 B** both; `kuda_vec_add` gained 15 differential cases for the twins
(11 `q6k_gemvw` + 4 `q6k_roww`) — all OK, `RASPI5 V3D KUDA vec_add PASS`; `llm --selftest`
**504 PASS / 0 FAIL** — identical to the pad-off run and to the affine baseline binary+image
(the trailing gemma4 alloc note appears in all three, pre-existing).

**A/B bench (same binary + image, ABBA order OFF/ON/ON/OFF via `LLM_Q6PAD`):**

| Pass | gemv q6k us/call | GB/s | lm_head us/call | pp16 tok/s | tg126 tok/s |
|---|---:|---:|---:|---:|---:|
| OFF1 | 4236.01 | 0.43 | 7913.78 | 15.82 | 11.18 |
| **ON1** | **1743.60** | **1.06** | **3242.38** | **23.33** | **15.46** |
| ON2 | 1743.55 | 1.06 | 3246.55 | 23.32 | 15.47 |
| OFF2 | 4236.30 | 0.43 | 7899.18 | 15.78 | 11.18 |

- **gemv q6k 2.47× faster** (1136 calls, 4812 → 1981 ms), lm_head 2.44× (127 calls, 1005 → 412 ms);
  **decode +38%** (11.18 → 15.46 tok/s), **prefill +47%** (15.8 → 23.33 tok/s).
- The q4k control is flat at **0.97 GB/s in all four passes** — the gain is isolated to q6k.
- `--prof` GB/s counts the padded bytes (+0.95%), so the payload rate is ~1.05 GB/s — q6k now
  streams at the same per-byte rate as q4k.

`--prof` breakdown (pad ON, ≈8.83 s in kernels):

| Category | Share | GB/s | Note |
|---|---:|---:|---|
| gemv q4k | **40.1%** | 0.97 | now the dominant cost |
| attention | 26.6% | — | next-largest non-streaming target |
| gemv q6k | 22.4% | 1.06 | was 39.3% @ 0.43 |
| rmsnorm | 5.4% | — | |
| lm_head | 4.7% | 1.07 | was 8.2% @ 0.44 |
| add/mul/silu, rope, emb, logits d2h, argmax | <1% each | — | |

The pad image (39 kernels) is the deployed default; the affine q4k factoring of §5.3–5.4 is
unchanged inside it.

### 5.6 Context: raspi5 vs 8gen3

A 1B-shaped synthetic (V=8192) decoded at **~1.0 tok/s on raspi5** vs **~55 tok/s on 8gen3**
(Llama-3.2-1B Q4_K_M, wiki ch. 28). The gap decomposes into ~6× irreducible hardware bandwidth
(~9 GB/s V3D vec_add vs ~56 GB/s Adreno) plus ~10× unfinished kernel optimization (q4k and — since
the pad repack — q6k both effective ~1.0 GB/s against the ~9 GB/s bus ceiling). A fully optimized
raspi5 is projected at **~14 tok/s** on that shape — a projection, not a measurement; the full 1B
decode A/B is blocked by the large-allocation freeze (8.5), so the reproducible benchmark in
5.3–5.5 uses the small model (whose decode already reaches 15.46 tok/s after the q6k pad repack,
18.19 tok/s in the 12-17 re-measurement, §5.7, 18.6 tok/s with the multi-core issuance window
default-on, §5.8, and 23.4 tok/s after the compiler word-index fix + attention online softmax,
§5.9).

### 5.7 2026-12-17 re-measurement baseline (latest kudacc + uniform canvas attach-cache fix)

Environment: the same raspi5 (over SSH `10.91.8.147`), `ops.v3d` rebuilt with the latest kudacc
(**39 kernels / 165436 B / md5 `911f3f42…`**; per-kernel diff vs the 12-16 baseline image shows only
2 GQA record metadata differences, blobs identical), `kuda_vec_add` md5 `b982aeac…`, `llm`
719880 B / md5 `e0bfe491…`. **Attach cache ON by default** (the real environment, not the
`cache 0` degraded path).

**A launch-failure bug was fixed (8.8).** The g2dd attach cache freezes the byte count of the
FIRST fill per shm id; the kuda backend's uniform canvas used to advertise a per-kernel
`uniform_dwords*4` size (vec_add 12B fills the cache first → rope_neox 24B is silently rejected),
so every launch after the first small-uniform kernel failed with
`unspecified launch failure (719)` / rc=-1. Fix: `v3d_launch`'s `req.unif` always advertises the
segment capacity `V3D_UNIFORM_BYTES`
(`hardwares/raspi5/system/libs/kuda/src/backend.c`), w stays the dword count.

**Correctness**: `kuda_vec_add` all checks OK (`RASPI5 V3D KUDA vec_add PASS`); `llm --selftest`
**504 PASS / 0 FAIL** (the trailing gemma4 alloc note is the same as 12-16, pre-existing
fragmentation, 8.5).

**Small-model bench** (same synth command, `--pp 16 --tg 127 --prof`, two repeats agree):

| Metric | 12-16 baseline | 12-17 re-measurement | Delta |
|---|---:|---:|---|
| tg126 decode | 15.46 tok/s | **18.19 tok/s** (6925 ms) | **+17.7%** |
| pp16 prefill | 23.33 tok/s | **27.19 tok/s** (588 ms) | +16.5% |
| vec_add n=1M | 1.40 ms / 8.99 GB/s | **1.20 ms / 10.51 GB/s** | +17% |
| vec_add wg=3 peak | ≈9.9 GB/s | **11.50 GB/s** | +16% |
| q4k_gemv large N | 0.97–1.01 GB/s | **1.18–1.19 GB/s** | +18% |
| launch floor | — (0.233 ms cache-off) | **0.020 ms** | cache-hit dividend |
| memcpy 4MB HtoD | — (2.56 GB/s cache-off) | **3.34 GB/s** | +30% |

`--prof` breakdown (≈7.51 s in kernels; 12-16 pad ON was ≈8.83 s):

| Category | Share | GB/s | us/call |
|---|---:|---:|---:|
| gemv q4k | **40.4%** | 1.13 | 1068 |
| attention | 26.0% | — | 3440 |
| gemv q6k | 22.5% | 1.24 | 1486 |
| rmsnorm | 5.4% | — | 349 |
| lm_head | 4.6% | 1.27 | 2745 |
| add/mul/silu, rope, emb, logits d2h, argmax | <1% each | — | |

**Gain attribution**: two stacked effects — the latest kudacc image's kernel efficiency
(q4k/q6k per-byte rates 0.97/1.06 → 1.13/1.24 GB/s), and the attach cache hitting normally after
the fix, removing the per-launch shmat/shmdt page-table walk (launch floor 0.233 → 0.020 ms;
small kernels benefit most). q6k GB/s still counts the padded bytes (+0.95%).

### 5.8 Multi-core CSD issuance: `csdsgid` MAX_SG_ID, default-on (2026-12-17)

**Mechanism.** The CL compute route dispatches one workgroup per supergroup (`wgs_per_sg=1`) and
used to encode CFG3 `MAX_SG_ID=0`, which caps concurrent supergroup issuance at one — the
grid-stride kernels' 24 workgroups ran serialized on a single core. The fix programs
`MAX_SG_ID = num_sgs - 1` (exact count, guarded to `num_sgs ≤ 64` to fit the 6-bit field; larger
dispatches keep the legacy 0) for CL jobs only
(`hardwares/raspi5/system/libs/videocore/src/v3d_g2d.c`). The 2D/GLES kernels already encode
`MAX_SG_ID=15` and are untouched. Runtime knob: `devcmd /dev/g2d csdsgid <0|1>`, **default 1**,
read once per dispatch — a write changes the next job, no relaunch needed.

**Falsified hypothesis.** Clearing CFG5 `SINGLE_SEG` was probed first: correctness PASS but zero
throughput change. It is the thread-section spawn hint (`start_in_final_thread_section`
semantics), not a core-confinement bit; the probe was reverted.

**Operator-level ABBA** (same product daemon, runtime knob, order 0→1→1→0):

| Workload | csdsgid 0 | csdsgid 1 | Gain |
|---|---:|---:|---:|
| q4k_gemv 4096×4096 | 9.290 / 9.288 ms (1.02 GB/s) | 6.376 / 6.366 ms (**1.48 GB/s**) | **1.46×** |
| q4k_gemv 14336×4096 | — | 21.95 ms | 1.48× |
| q4k_gemv 4096×14336 | — | 24.90 ms | 1.45× |
| vec_add 4M | 1.332 ms (9.44 GB/s) | 1.133 / 1.130 ms (**11.1 GB/s**) | at the ~11.5 GB/s bus ceiling |

Perfectly reversible, no thermal/order drift; all runs correctness PASS, 819 dispatches,
timeout 0, no faults.

**Small-model bench A/B/A** (same boot, same binary, `--pp 16 --tg 127 --prof`):

| Metric | csdsgid 0 | csdsgid 1 | csdsgid 1 repeat | Gain |
|---|---:|---:|---:|---:|
| tg126 decode | 15.37 tok/s (8197 ms) | **18.61 tok/s** (6771 ms) | **18.65 tok/s** (6755 ms) | **+21%** |
| pp16 prefill | 23.10 tok/s (693 ms) | **30.70 tok/s** (521 ms) | **30.82 tok/s** (519 ms) | **+33%** |

`--prof` attribution (OFF → ON per-call): gemv q4k 1263→865 us (0.96→**1.40 GB/s**, 1.46× —
matches the standalone gemv A/B), gemv q6k 1746→1416 us (1.06→1.30 GB/s, 1.23×), lm_head
3237→2624 us (1.23×); attention (4130→4101 us) and rmsnorm are flat — not CL-gemv-bound. Total
kernel time 8887→7289 ms. The decode gain (+21%) is smaller than the raw q4k gemv gain (1.46×)
because attention (32%) and rmsnorm (6.6%) do not benefit — Amdahl's law.

**Correctness**: `kuda_vec_add` all checks PASS in every ABBA run; `llm --selftest` on the product
daemon **504 PASS / 0 FAIL / 0 advisory**.

**Environment**: product `g2dd` md5 `e5ee6a22…`, `ops.v3d` md5 `3884187b…` (12-16 pad image),
`llm` md5 `7567d3ad…` (HEAD rebuild), `kuda_vec_add` md5 `b982aeac…`. The OFF control here
(15.37 tok/s) is a same-boot measurement with the HEAD-rebuilt `llm`; §5.7's 18.19 used the
earlier `e0bfe491…` build — absolute decode numbers are environment-dependent, and the
single-boot runtime-knob A/B is what attributes the gain.

### 5.9 Compiler word-index fix + attention online softmax (2026-12-17)

Two source-level wins, shipped as one rebuilt `ops.v3d`: the pre-rename kernel source
(`908b2756`, name-compatible with the engine's 39-kernel contract) compiled by the **fixed**
HEAD kudacc. Both gated on the physical board before deployment.

**Compiler fix (`kudacc/src/codegen/glsl.c`, `emit_wi`).** The whole-word index lowering
introduced in `f834108d` divides every pointer-offset constant by 4, assuming a **byte-rooted**
pointer. A **float-rooted** pointer's arithmetic (q4k word-dot's `x + b*256 + (q>>1)*64 + …`)
is already in word units, so the generated GLSL indexed x at ¼ of the correct window
(`b*64` instead of `b*256`, `x1` at `+8` instead of `+32`) — q4k_gemv silently wrong on the
board only (vec_add `got=-23138.5 expected=3435.9`). Fix: gate the `word_form` fast path on
byte-rooted pointers (root pointee size == 1); float/uint roots take the exact
`emit_ptr(base) / 4u` path. This makes the q4k word-dot optimization (previously only present
in the 12-16 pad image built by the older compiler) reproducible from source:
**q4k_gemv 2.12 GB/s** vs 1.40–1.48 GB/s deployed (~1.4×).

**Attention online softmax (`attention_decode_gqa.cu`, `gqa_head_scalar`).** The portable
scalar path ran three passes over K (max / exp-sum / weighted-V), each recomputing the full
hd dot. The max and exp-sum passes fuse into one running `(m, sum)` update — **two dot passes
instead of three**. The rescale is scalar-only: no hd-wide local accumulator, which would
spill to TMU scratch on the CSD CL route (no shared memory, no shuffle). Attention per-call
**4095 → 3194 us (−22%)**.

**End-to-end ABBA** (same boot, csdsgid 1, `--pp 16 --tg 127 --prof`; A = deployed
`3884187b…`, B = compiler fix `7acb8025…`, C = fix + attention `182935e0…`):

| Metric | A deployed | B fix | C fix+attn | Total gain |
|---|---:|---:|---:|---:|
| tg126 decode | 18.65 tok/s | 21.41 / 21.39 | **23.39 / 23.41** | **+25.5%** |
| pp16 prefill | 30.85 / 30.82 | 38.43 / 38.44 | **39.12 / 39.08** | **+26.7%** |

`--prof` attribution A → C (per-call): gemv q4k 864→640 us (1.40→**1.89 GB/s**), gemv q6k
1414→1175 us (1.30→1.57 GB/s), lm_head 2620→2170 us (1.33→1.60 GB/s), attention
4101→3194 us (−22%), rmsnorm flat. Total kernel time 7271→5793 ms. Reversible: re-running B
after C reproduces B exactly (21.39 tok/s, attention 4095 us).

**Correctness**: `kuda_vec_add` full suite PASS and `llm --selftest` **504 PASS / 0 FAIL /
0 advisory** on both B and C (the gemma4 rc=2 alloc failure is the documented pre-existing
GPU pool limit, dispatch-disjoint). **Deployed**: canonical `/lib/kuda/ops.v3d` =
`182935e0…`; canonical-path bench confirms 23.42 tok/s decode / 39.82 tok/s prefill.

**Naming caveat (follow-up)**: HEAD `ops_all.cu` renames `q4k_gemv` → `q4k_gemvr8s1` and drops
`q6k_gemv` (`f834108d`), so a HEAD-source image is name-incompatible with the engine
(`kuModuleGetFunction … named item not found`). The shipped image is therefore built from the
pre-rename source snapshot; reconciling the kernel names with the engine contract is pending.

---

### 5.10 V3D device argmax twin + MTP drafting enabled (2026-12-26)

Without a device argmax kernel the llm engine kept greedy decode on the host
(`gpu_greedy = 0`) and never drafted in MTP speculative decoding: the full
`--selftest` run before this fix ended **1528 passed / 10 failed**, and all 10
failures were MTP drafting (0 drafted) or MTP checkpoint checks that assume
drafting. The classic `argmax_f32` reduces via shared memory, which the V3D
subset gate declines, so `ops.v3d` had omitted it.

**Fix.** `argmax_f32.cu` gained a `#ifdef KUDACC_V3D` twin `argmax_f32_parts`:
`__launch_bounds__(256)`, no shared memory (4 workgroups × 256 = 1024 threads for
the 1024-thread dispatch), a 1024-thread stride over the logits, and one
`(value bits, index)` pair written per thread through a local union bitcast
(kudacc has no `__float_as_int` builtin). The llm engine looks up
`argmax_f32_parts`, aliases `f_argmax` to it when classic `argmax_f32` is absent
(`argmax_parts = 1`), sizes the greedy rows for 2×1024 ints and reduces the 1024
pairs on the host with the same NaN/tie rules; with a device argmax loaded,
`gpu_greedy = 1` and MTP speculative drafting turn on. `llm_has_device_argmax()`
also makes the selftest skip the MTP-drafting and MTP-checkpoint checks on
platforms whose greedy decode is host-only (e.g. `LLM_HOST_ARGMAX=1`), instead
of reporting false failures.

**Artifacts.** `ops.v3d` = **55 kernels (19 omitted) / 218844 B / md5
`8c409ba43b5c3bba97d73862ae7a8a05`**; `llm` = 748784 B / md5
`2ebd882583f247f6d549dce7ff033291`; deployed to `/lib/kuda/ops.v3d` and
`/home/root/llm_v3d` (old copies saved as `/home/root/ops_v3d.bak` and
`/home/root/llm_v3d.bak`; both md5s verified on device).

**Board verification (raspi5, 2026-12-26).**

| Run | Result |
|---|---|
| `LLM_ONLY=qwen35 /home/root/llm_argmax --selftest /home/root/ops_argmax.v3d` | **432 passed / 0 failed**; MTP drafting ran (`mtp drafts k=1: verified (23 drafted, 0 accepted)`, `replayed drafts k=1, catch-up on: ids same (9/14 accepted)`) and the MTP checkpoint steps pass |
| `LLM_ONLY=llama,gemma4,qwen3 ... --selftest /home/root/ops_argmax.v3d` (substring also selects qwen35) | **700 passed / 0 failed** — covers every rewritten argmax call site |

The test copies `/home/root/llm_argmax` and `/home/root/ops_argmax.v3d` are
byte-identical to the deployed files (same md5s). The full 16-minute suite was
not re-run after the fix; the two subsets cover all changed paths (all pre-fix
failures lived in the qwen35 MTP sections).

---

## 6. Tuning surface: config.txt GPU clocks and the kernel-image A/B method

### 6.1 config.txt GPU clocks

The Pi 5 GPU clock / voltage are set in `config.txt` `[pi5]`:

| Key | Value here | Effect |
|---|---|---|
| `gpu_freq` | 1150 | V3D clock (MHz) |
| `over_voltage_delta` | 25000 | extra GPU voltage (µV) to sustain the clock |
| `force_turbo` | 1 (`[all]`) | pins clocks, disables dynamic scaling |

**【to be verified】** No bandwidth sweep across `gpu_freq` values was measured this session, so do
not quote a clock→GB/s curve. After any clock/voltage change, re-run
`kuda_vec_add` and confirm the `vec_add` GB/s actually moved before comparing absolute decode
numbers, and never compare across clock settings. Mind thermals and stability when raising
`over_voltage_delta`.

### 6.2 Kernel-image A/B discipline (verified this session)

The reproducible way to attribute a decode change to one kernel:

1. **Feature-scoped correctness gate** — host differential on the edited kernel body (random
   blocks, both alignments) → `bad=0`; then the on-board **kernel differential**
   (`kuda_vec_add`, CPU references — catches V3D codegen hazards the host/sim cannot, 8.7);
   then on-device `llm --selftest` → 0 FAIL.
2. **Codegen-isolation proof** — build the image, per-kernel diff vs the baseline image; require
   that only the touched/added kernels differ and `spill=0` (a source edit can perturb unrelated
   kernels).
3. **Deploy before run** — `scp` the image to `/lib/kuda/ops.v3d`, confirm md5 on the board.
4. **Warmup + reversed order** — run optimized→baseline→optimized→baseline; treat <0.1% op-level
   drift as noise.
5. **If optimized is slower, locate the mechanism and restructure or revert** — do not ship a
   regression (the 210 B word-load variant was reverted exactly this way; the 212 B pad repack
   then removed the mechanism and shipped, 5.5).

---

## 7. Artifacts, backups and on-board verification

- Host backups: `.tmp/q6k_gemv.cu.bak` (baseline q6k source, md5 `559773f4…`),
  `.tmp/ops_affine.v3d` (affine baseline image, md5 `2c98bbce…`), `.tmp/ops_preaffine.v3d`
  (md5 `77f5d651…`), `.tmp/ops_q6pad.v3d` (deployed pad image, md5 `3884187b…`); host
  differential harnesses `.tmp/q6k_host_diff.c` / `.tmp/q6pad_host_diff.c`, fault-model probe
  `.tmp/q6pad_fault.c` (reproduces the int8-cast hazard, 8.7).
- Device helpers: `.tmp/dscp9.sh` (scp), `.tmp/rsh15.py` (25 s) / `.tmp/rsh15_long.py` (280 s),
  `.tmp/v3d_diff.py` (per-kernel image diff).

| Item | Status | Evidence |
|---|---|---|
| V3D backend probed | ✅ confirmed on board | `kuda_vec_add` prints `device: VideoCore VII (V3D 7.1)` → `RASPI5 V3D KUDA vec_add PASS` |
| ops.v3d loads + 14-family self-test | ✅ confirmed on board | `llm --selftest` 0 FAIL / 504 PASS |
| q4k affine op gain | ✅ confirmed on board | reversed-order `perf_q4k_gemv` +5.3% / +5.1% / +3.7% |
| q4k affine decode gain | ✅ confirmed on board | small-model tg126 11.07→11.20 tok/s (+1.2%) |
| q6k pad-repack speedup | ✅ confirmed on board, deployed | ABBA via `LLM_Q6PAD`: gemv q6k 0.43→1.06 GB/s (2.47×), decode 11.18→15.46 tok/s (+38%), prefill 15.8→23.33 tok/s; q4k control flat (5.5) |
| kudacc int8 narrowing-cast hazard | ✅ root-caused + worked around | unsigned-scale fault model matches the device exactly; `q6k_sc_w` arithmetic sign-extend; 15 new `kuda_vec_add` cases (5.5, 8.7) |
| uniform canvas attach-cache frozen-size rejection | ✅ fixed + verified on board | `req.unif` always advertises segment capacity; all 61 checks PASS, decode 15.46→18.19 tok/s (5.7, 8.8) |
| multi-core CSD issuance (`csdsgid`) | ✅ confirmed on board, default-on | runtime-knob ABBA: q4k_gemv 1.02→1.48 GB/s (1.46×), small-model decode 15.37→18.6 tok/s (+21%), prefill 23.10→30.8 tok/s (+33%); 504 PASS / 0 FAIL (5.8) |
| compiler word-index fix + attention online softmax | ✅ confirmed on board, deployed | image ABBA: q4k_gemv 1.40→1.89 GB/s, attention 4095→3194 us (−22%), decode 18.65→23.4 tok/s (+25.5%), prefill 30.85→39.1 tok/s (+26.7%); vec_add PASS + 504 PASS / 0 FAIL; canonical `ops.v3d` md5 `182935e0…` (5.9) |
| SD flash + serial boot this session | ⏳ not re-run | board reached over SSH; flow follows wiki ch. 14 + makesd.sh |
| full 1B-model decode A/B | ⏳ blocked | ≥0.3 GB contiguous load freezes the board (8.5) |

---

## 8. Troubleshooting

### 8.1 Build

- **`aarch64-none-elf-gcc: No such file or directory`**: you installed `aarch64-elf-gcc` (the
  formula, `aarch64-elf-*` prefix); the make.rule hardcodes `aarch64-none-elf-*`. Install
  `brew install --cask gcc-aarch64-embedded`, or symlink the prefix on PATH.
- **`kuda_vec_add` won't link in a `basic` build**: it needs `libg2dclient`, staged in the `gui`
  phase. Build `make -C system x` (or at least `gui`), then `make -C system/libs/kuda test`.
- **`make -C system/libs/kuda` rebuilds kudacc with a cross compiler**: the IMAGE rule pins
  `CC=cc HOST_CC/HOST_CXX` to host compilers; if you invoke kudacc by hand, do the same — a cross
  `aarch64-none-elf-gcc` must never build the host tool.
- **The library changed but the binary did not**: rebuilding a lib does not relink consumers. Delete
  the `llm` / `kuda_vec_add` target binaries to force a relink; confirm with
  `aarch64-none-elf-objdump -d <bin> | grep '<new symbol>'`.
- **`make sd` packed an old system**: `make sd` reads `FINAL_DIR` (`build_aarch64/`), not the
  per-directory `rootfs/`. Re-run `make -C system x` (or `final`) then `make sd`; compare mtimes.
- **`kuda.h: No such file or directory` building the kuda tests by hand**: `make.inc` sets
  `ewokos=~/work/ewokos` and the tilde does not expand after `-I`. Pass an absolute path on the
  make command line: `make ... ewokos=/absolute/path/to/ewokos test`.

### 8.2 SD card / firmware

- **Kernel not loading**: the firmware loads `kernel8.img` by default (`arm_64bit=1`, no `kernel=`
  override). Our build output is `kernel_2712.img` — **rename it to `kernel8.img`** on bootfs.
- **Pi 5 needs the `*4` firmware**: `start4.elf` / `fixup4.dat` (not `start.elf` / `fixup.dat`, which
  are Pi 3/4). `tools/bootfs/raspix/` ships both; copy them all.
- **No serial output**: confirm `enable_uart=1`, the RX/TX cross-over, 115200 8N1, and the right
  `cu.usbserial*` device (the Q8B cable is a different one — do not mix).
- **ext3 corrupted after copying from macOS**: do not mount ext3 on macOS with third-party drivers;
  write p2 from Linux (`dd` the image or `e2cp`).

### 8.3 Boot / rootfs does not mount

- **`init: no rootfs backend succeeded`**: the SD rootfs did not mount. raspi5 boots straight off the
  SD and hands `sdfsd` no firmware bootfs (`bsp_bootfs_map()` always fails, `bsp_init_has_bootfs()`
  returns 0 → init takes the legacy physical-SD path). Check the ext3 partition is `-b 4096 -I 128`
  and that `kernel.conf` `rootfs =` selects `sd`/`auto`.
- **`rootfs =` policy**: `sd` / `usb` / `self` / `nvme` / `auto`; `auto` tries
  `self → sd → usb → nvme → net`. Use `auto` or `sd` for an SD boot.

### 8.4 llm / kuda runtime

- **`kuModuleLoad ... file not found`**: you omitted `--cubin`; the default `ops.cubin` resolves to a
  relative path. Pass `--cubin /lib/kuda/ops.v3d` explicitly.
- **`prompt N tokens + M new > ctx K` then exit**: `--bench`/interactive ctx is clamped to the model
  `n_ctx`; synth with a larger `CTX` (e.g. 256) or reduce `--pp`/`--tg`.
- **`cannot parse GGUF` right after a reboot**: `/tmp` is ramfs and the synthetic model vanished;
  re-run `llm --synth /tmp/small.gguf …`.
- **`device count != 1 (V3D probe declined?)`**: `g2dd` is not running or the V3D probe failed;
  confirm the g2d daemon is up before `kuda_vec_add` / `llm`.

### 8.5 GPU-physical memory freeze (the big one)

- **Symptom**: loading a model ≥0.3 GB (or writing a ~600 MB file to `/data`) prints
  `device alloc failed <tensor> (<N> B), rc=2` and then the **whole board freezes** — SSH times out,
  no recovery without a **physical power cycle**.
- **Root cause** (engine comment, `projects/llm/libs/engine/src/llm.c` ~L1779): every device buffer is
  a separate **physically-contiguous** `g2d_shm_alloc_phy` run. Once the host cache grows to several
  GiB it fragments the GPU-physical region; the next contiguous request falls into the kernel's
  **page-move compaction, which holds the kernel lock and freezes the board**. There is no
  `/proc/meminfo` to inspect (EwokOS, not Linux).
- **Adaptation**: benchmark with the **small synthetic model** (0.04 GiB) and the op-level
  `kuda_vec_add` harness (~33 MB allocs), which load reliably. `llm_free` does free device memory on
  a normal exit (`dev_free(1)` + `kuCtxDestroy`); a CHECK-abort exit leaks shm until reboot.
- **Stop on error**: when a load fails or the board stops responding, stop and report — do not poll
  in a long sleep/retry loop.

### 8.6 Performance flakiness

- **Every kernel uniformly slower = platform state**, not the code: re-run `kuda_vec_add` and check
  the `vec_add` GB/s (~10.5 GB/s healthy; ~9 GB/s on the 12-16 figures) before trusting a decode
  number.
- **Absolute numbers across boots / clock settings**: re-run the bandwidth bench after any
  `config.txt` change; never compare across `gpu_freq` settings.
- **Single-sample deltas**: a one-off decode slowdown is an observation, not a conclusion — confirm
  with reversed-order repeats (the q4k +1.2% and the q6k pad +38% results were both repeated).

### 8.7 kudacc V3D codegen hazard + device-shell quirks

- **Whole-word index lowering assumes byte-rooted pointers (fixed 12-17, §5.9).** The
  `word_form` fast path in `emit_wi` divides offset constants by 4; on a float-rooted
  pointer (`x + b*256`) the offsets are already words, so the emitted index was ¼ of the
  correct one — board-only numeric corruption of the q4k word-dot. The fix gates the fast
  path on root pointee size == 1. **Detection**: rebuild the image from source and run the
  on-board `kuda_vec_add` differential before trusting any codegen change; inspect the
  `-keep` GLSL when a kernel's numerics break only on the device.
- **`(int8_t)` narrowing casts lose sign extension on the V3D path.** A cast like
  `(int8_t)((word >> (8*i)) & 0xffu)` compiles correctly as host C / sim but the kudacc V3D
  portable path keeps the byte **unsigned** — silently wrong numerics on the board only
  (q6k pad kernels: selftest 419/85, `q6k_gemvw` off by ~10×). Signed loads through
  `(const int8_t*)` pointers are fine. **Workaround**: sign-extend arithmetically,
  `v - ((v & 0x80) << 1)`. **Detection**: host sim cannot catch this — run the on-board kernel
  differential (`kuda_vec_add` vs its CPU references) before the `llm --selftest` gate; a host
  fault model (`.tmp/q6pad_fault.c`) that treats the bytes as unsigned reproducing the device
  output exactly is the confirmation (5.5).
- **Env prefixes are dropped**: `LLM_Q6PAD=0 /bin/llm …` runs with the variable *unset* (empty
  output or baseline behavior). `bash -c '…'` is also unreliable — the device shell mangles the
  quotes (`unexpected EOF while looking for matching '`). **Write the env export + command into a
  script file, `scp` it to `/tmp`, and run `bash /tmp/x.sh`.**
- **One plain command per remote call**: `&&` chains, redirects and quoted grep args get mangled
  by the device shell; keep each rsh invocation a single plain command.

### 8.8 g2dd attach cache frozen byte count: silent uniform-canvas rejection (fixed 12-17)

- **Symptom**: the first few `kuda_vec_add` checks (vec_add / eltwise) are OK, then a kernel
  (e.g. rope_neox) fails with `unspecified launch failure (719)`; `/dev/log` shows only the client
  `kuda: launch … rc=-1` line, no g2dd failure line.
- **Root cause**: the g2dd attach cache freezes the byte count of the FIRST fill per shm id; a
  cache hit claiming more bytes is silently rejected (-1, no slog). The kuda uniform shm is
  allocated once per ctx, but the old code advertised a per-kernel uniform span as the size
  (12B → 24B → …), so everything after the first small kernel was rejected. The failure logs via
  klog (UART) — invisible remotely.
- **Forensics**: `devcmd /dev/g2d stat reset` → reproduce → `devcmd /dev/g2d stat`: the excess of
  `cl_dispatch` over `v3d dispatch` counts is exactly the requests that died in g2dd's validation
  layer; re-running with `devcmd /dev/g2d cache 0` turning PASS confirms the cache rejection
  (restore with `cache 1` afterwards).
- **Fix contract**: any persistently reused staging/uniform canvas must advertise the SEGMENT
  CAPACITY, not this request's logical span (`req.unif` always sends `V3D_UNIFORM_BYTES`, w stays
  the dword count — the g2dd geometry gate only checks `w == num_uniforms`). Same precedent as
  the vkclient fb/z staging `.cap` contract.

---

## References

- Wiki ch. 14 — building the image and flashing a Raspberry Pi:
  [14-raspi-image.md](../wiki/14-raspi-image.md) ([中文](../wiki/14-raspi-image.zh.md))
- Wiki ch. 28 — KUDA LLM decode stack and the 8gen3 numbers:
  [28-kuda.md](../wiki/28-kuda.md) ([中文](../wiki/28-kuda.zh.md))
- Wiki ch. 31 — the in-house kudacc compiler:
  [31-kudacc.md](../wiki/31-kudacc.md) ([中文](../wiki/31-kudacc.zh.md))
- Sibling board guides: [q8b-kuda-step-by-step.md](q8b-kuda-step-by-step.md) (Adreno 690),
  [orin-nano-step-by-step.md](orin-nano-step-by-step.md) (GA10B)
- SD partition script: [tools/makesd.sh](../../tools/makesd.sh); firmware + config.txt:
  [tools/bootfs/raspix/](../../tools/bootfs/raspix/)