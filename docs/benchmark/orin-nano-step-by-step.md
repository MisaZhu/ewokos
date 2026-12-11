# Orin Nano Step by Step: Build, SD Card, Boot Test and LLM Benchmarks

> Language: **English** | [中文](orin-nano-step-by-step.zh.md)

Board: Jetson Orin Nano (6×Cortex-A78AE, GA10B / sm_87 / 8 SM), EwokOS.
The flow is: **build → enable the SD rootfs → create the SD card → boot on the board → run the
LLM → compare against the expected results**. Pitfalls and diagnostics are collected in chapter 9;
the main flow only says what to do.

- The machine directory is `hardwares/nvidia/orin.nano`. **The `machines/nvidia/orin.nano` paths in
  the README, `autoboot.py` and `docs/*.md` do not exist in the current tree** (the submodule was
  renamed), so copying them fails.
- Differences from the Q8B guide: the Orin GPU kernels are a **cubin compiled offline with nvcc**
  (there is no on-board shader compiler), the GPU is owned by the resident **`gpud`** daemon, and
  **the current tree does not enable the SD rootfs by default** — see chapter 3.
  The in-house compiler kudacc (wiki ch. 31) has been started to remove the nvcc dependency;
  verification is still in progress (on-device numerical parity pending), so this guide still
  compiles with nvcc.
- This document is written in the order "enable the SD rootfs first, then flash the card". **Every
  step that has not been verified on the board in the current tree is marked 【待验证】/to be
  verified**; what is verified is listed item by item in chapter 8.

---

## 1. Prerequisites

| Item | Requirement |
|---|---|
| Cross toolchain | `brew install --cask gcc-aarch64-embedded` (provides `aarch64-none-elf-*`); `system/platform/aarch64/make.rule` hardcodes `AR/AS/CC/CXX/LD_BIN` to that prefix |
| Host tools | `python3` (`mkpefi.py` / `mklz4.py`), `clang`/`clang++` (the machine `make.inc` sets `PGL_G3D=yes` and `PGL_G3D_FRONTEND=yes`) |
| cubin build environment | **CUDA nvcc on an x86_64 Linux host** (the kernels are compiled offline, not on the board): `$HOME/kuda-nvcc-full/nvidia/cu13/bin/nvcc` with `LD_LIBRARY_PATH=$HOME/amd64-libs/usr/lib/x86_64-linux-gnu`; repo script `projects/kuda/scripts/build_cubins.sh`. The in-house replacement kudacc has been started; verification is still in progress (wiki ch. 31) |
| GPU firmware | `efi/Makefile` has `GPU_FW_DIR ?= /Users/tony/work/gpu-fw/ga10b`, packed into the initramfs at `/fs/nvidia/ga10b`. **Those blobs are not in git**; without them the initramfs has no GPU firmware |
| SD card | microSD (the board's slot is **SDMMC1**); large enough for the rootfs (plus optional models, ~8.3GB for all three) |
| Serial | **J14 debug UART, 115200 8N1**, login `root`/`root` |
| Models | `llama.gguf` (807MB) / `model.gguf` (Qwen3-4B, 2.5GB) / `g4.gguf` (Gemma4-E4B, 4.98GB); over NFS or copied into the system partition |

---

## 2. Build (run everything inside the machine directory)

```bash
export PATH="$PATH:$HOME/toolchain/arm-gnu-toolchain-14.3.rel1-darwin-arm64-aarch64-none-elf/bin"
cd hardwares/nvidia/orin.nano

make -C kernel HW=orin.nano ARCH=aarch64     # -> kernel/kernel.bin (SMP, 6 cores)
make -C system x HW=orin.nano ARCH=aarch64   # userspace; final lands in system/build_aarch64/
make -C efi                                  # -> efi/{BOOTAA64.EFI,kernel.bin,initramfs.img(+.lz4)}
```

- `system` targets: `all = basic + usb`, `x` adds the desktop; `final` copies
  `system/build_aarch64/orin.nano/rootfs` into `system/build_aarch64` (`FINAL_DIR`) and **deletes
  the source**, and `efi` packaging reads `FINAL_DIR`.
- **Both UP and SMP only produce `kernel.bin`**: `KERNEL_VARIANT` is empty in both branches of
  `config.mk` and the objcopy in `make.rule` hardcodes `kernel.bin`; `kernel_up.bin` is just a stale
  manual artifact (`autoboot.py:127-129` notes the same). To test UP, run `make -C kernel SMP=no`
  and **immediately** copy `kernel/kernel.bin` to `efi/kernel.bin`.
- The `kernel` target of `make -C efi` **only does `cp -p ../kernel/kernel.bin kernel.bin`**; it
  does not build the kernel.
- Changing kernel CFLAGS (e.g. `WATCHDOG=1`) **does not trigger a rebuild** (deps do not track
  CFLAGS) → `rm -rf bsp/aarch64/orin.nano_up` (or the matching dir) to force it.
- **GPU kernel image ops.cubin** (compiled offline with nvcc, see chapter 1):

```bash
export LD_LIBRARY_PATH=$HOME/amd64-libs/usr/lib/x86_64-linux-gnu
REPO=$HOME/work/ewokos/projects/kuda
$HOME/kuda-nvcc-full/nvidia/cu13/bin/nvcc -arch=sm_87 -cubin \
  -o $REPO/cubin/ops.cubin $REPO/scripts/ops_all.cu
```

  `ops_all.cu` is the aggregation TU for nvcc (`nvcc -cubin` takes a single input file). Kernel
  count limits are `KUDA_MAX_KERNELS 64` (`projects/kuda/libs/kuda/src/internal.h:30`) and
  `KUBIN_MAX_KERNELS 64` (`cubin.h:21`); exceeding them makes `kuModuleLoad` fail outright.
  `efi` packs the cubins from `projects/kuda/cubin` into the initramfs at `/fs/kuda`.
- **The cubin must be rebuilt from the current `ops_all.cu`.** A stale image silently loses the
  multi-x prefill kernels (`q4k_gemvc8r` / `q4k_gemvc6r`), and the engine then falls back to
  single-column prefill — measured 186 ms vs 76 ms on the 24-token prose prompt, while decode is
  unaffected. Verify the result with `cuobjdump -res-usage`: 64 functions is the
  `KUDA_MAX_KERNELS` ceiling, and no entry may be `_Z…` mangled. The system build installs this
  file as `/models/ops.cubin`.
- **llm**: `make -C projects/llm HW=orin.nano ARCH=aarch64` (header order gguf → tok → engine →
  bin). Because `final` moves and deletes the rootfs, **confirm `system/build_aarch64/bin/llm` is
  your own build (by size/mtime) before packaging** instead of rebuilding blindly.
- **The shared `system/basic/**/aarch64/*.o` are not per-HW**: another machine's build can overwrite
  them (this once polluted `init.o` and hung the boot right after `init: /sbin/sdfsd [ok]`). The
  check is the `build_aarch64/<HW>/include` path inside the `.d` file, plus `strings` on the staged
  `sbin/init` before packing.

---

## 3. Enabling the SD rootfs (Orin-specific; off by default in the current tree)

The current tree has a **triple lock**, so an image built with the defaults never switchroots:

1. the machine source `system/etc/basic/kernel/kernel.conf` says `rootfs = self`, with the comment
   "no persistent-disk driver is packed yet, so switchroot never runs";
2. `SELF_ROOT ?= 1` in `efi/Makefile:26` **rewrites** the staged kernel.conf back to `rootfs = self`
   at packaging time (the sed + grep check at `:215-218`);
3. the image has **no `/etc/init.rd`** — `system/etc/` only contains `basic/ gui/ xwin/
   init.ramfs.rd`, and the boot RAMFS profile comment says "the image ships no /etc/init.rd"; after
   switchroot init only runs `/etc/init.rd`, so without it there is no persistent profile.

To enable it, do these four things in order:

1. **Change the policy**: machine source `system/etc/basic/kernel/kernel.conf` → `rootfs = auto`
   (or `sd`).
2. **Stop packaging from reverting it**: `make -C efi SELF_ROOT=0` (skips the sed at `:215-218`).
3. **Give the rootfs a persistent profile**: put one at `system/build_aarch64/etc/init.rd`; the
   minimum usable version is a serial console plus the GPU service:

   ```
   @/bin/ipcserv /drivers/orin.nano/uartd   /dev/tty0
   @/bin/ipcserv /drivers/timerd
   @/bin/ipcserv /drivers/piped             /dev/pipe0
   @/bin/ipcserv /drivers/ramfsd            /tmp
   @/bin/ipcserv /drivers/nulld             /dev/null
   @/bin/ipcserv /sbin/sessiond
   @/bin/bgrun /bin/session -r -t /dev/tty0
   @/bin/ipcserv /drivers/orin.nano/gpud    /dev/gpu
   ```

   To be verified: whether `net` / `netd` / `fand` / `usbhostd` / `hid_*` already started in the
   RAMFS phase still work after switchroot, or must be started again by the persistent profile —
   this has not been verified on the board.
4. **Confirm the SD backend is in the image**: `sbin/sdfsd` is already in the `efi/Makefile` list
   (precheck `:46`, copy `:225-227`), and the backend is `system/libs/bsp/src/bsp_sd.c`
   (`bsp_sd_init()` / `bsp_sd_init_physical()`) plus `bsp_sdmmc.c` (Tegra234 **SDMMC1**, standard
   SDHCI + Tegra vendor registers, polled PIO, 25MHz, no UHS/1.8V tuning — the comment says that is
   enough for a rootfs but marks it **hardware-unverified**). Before relying on it you can use
   `@/drivers/orin.nano/sdprobe`, which the boot RAMFS profile already starts (one-shot: runs the SD
   init sequence and dumps sector 0, results via klog on the serial console).

---

## 4. Creating the SD card

The layout is the same shape as Q8B (MBR, p1 FAT32 ESP + p2 ext3); only the **file names the loader
looks for** differ.

```bash
ls /dev/sd*; lsblk -o NAME,SIZE,MODEL,PTTYPE,PARTTYPE,FSTYPE,LABEL,START,MOUNTPOINTS /dev/sda
sudo wipefs -a /dev/sda
SIZE_MB=$(sudo blockdev --getsize64 /dev/sda | awk '{print int($1/1048576)}')
sudo dd if=/dev/zero of=/dev/sda bs=1M count=16 conv=fsync
sudo dd if=/dev/zero of=/dev/sda bs=1M seek=$((SIZE_MB-16)) count=16 conv=fsync
sudo partprobe /dev/sda; sudo udevadm settle

sudo sfdisk --force --no-reread /dev/sda <<'EOF'
label: dos
unit: sectors

start=2048, size=262144, type=ef, bootable
start=266240, type=83
EOF
sudo partprobe /dev/sda; sudo udevadm settle
```

### 4.1 EFI partition (p1)

```bash
sudo mkfs.fat -F32 -n EFI /dev/sda1
sudo mount /dev/sda1 /mnt/efi
sudo mkdir -p /mnt/efi/EFI/BOOT /mnt/efi/orin
sudo cp efi/BOOTAA64.EFI   /mnt/efi/EFI/BOOT/BOOTAA64.EFI
sudo cp efi/kernel.bin     /mnt/efi/orin/KERNEL.BIN
sudo cp efi/initramfs.img  /mnt/efi/orin/INITRAMFS.IMG
sync; sudo umount /dev/sda1
```

The loader's **local** candidates (`efi/main.c:786-810`) are, in order:

- kernel: `\orin\KERNEL.BIN` → `\KERNEL.BIN` → `\EFI\BOOT\KERNEL.BIN`
- ramfs: `\orin\INITRAMFS.IMG` → `\INITRAMFS.IMG` → `\EFI\BOOT\INITRAMFS.IMG`
  (the `.LZ4` variants are tried first)

The README deploy section (`README.md:121-131`) uses the same layout and notes that "the loader
also accepts `\KERNEL.BIN` / `\EFI\BOOT\KERNEL.BIN`". If nothing matches you get
`[uefi] FATAL: KERNEL.BIN not found`.

### 4.2 System partition (p2)

```bash
sudo mkfs.ext3 -b 4096 -I 128 /dev/sda2
sudo mount /dev/sda2 /mnt/system
sudo cp -rf system/build_aarch64/* /mnt/system/

# optional: offline models
sudo mkdir -p /mnt/system/models
sudo cp $HOME/work/nfs-orin/{llama,model,g4}.gguf /mnt/system/models/
sync; sudo umount /dev/sda2
```

- ext3 must be `-b 4096 -I 128` (256-byte inodes break the ext3 library); the `mke2fs` 2038 warning
  is expected.
- **The rootfs must be the last MBR partition with a non-zero start LBA**: the selection rule lives
  in the shared `system/basic/libs/sd/src/partition.c`, which checks neither `os_type` nor the
  volume label, so do not add partitions after p2. (On a GPT card the first partition whose type
  GUID matches rootfs wins, so a Radxa OS style card with a `config` partition gets hijacked — see
  the troubleshooting chapter of the Q8B guide.)

### 4.3 Verify before unplugging

```bash
sudo fsck.fat -n /dev/sda1; sudo fsck.ext3 -fn /dev/sda2
sudo fdisk -l /dev/sda | tail -6
sudo mount -o ro /dev/sda1 /mnt/efi; sudo mount -o ro /dev/sda2 /mnt/system
sudo find /mnt/efi -type f | sort
sudo mount -o loop,ro /mnt/efi/orin/INITRAMFS.IMG /mnt/img
sudo grep -n '^rootfs' /mnt/img/etc/kernel/kernel.conf    # must be auto (or sd), not self
e2ls -l /mnt/img:/sbin | grep -E 'sdfsd|switchroot'      # the SD backend must be there
e2ls -l /mnt/img:/drivers/orin.nano | grep -E 'gpud|sdprobe'
sudo umount /mnt/img
sudo head -3 /mnt/system/etc/init.rd                      # the persistent profile must be there
sudo sha256sum /mnt/efi/EFI/BOOT/BOOTAA64.EFI /mnt/efi/orin/{KERNEL.BIN,INITRAMFS.IMG}
sudo umount /mnt/efi /mnt/system
```

---

## 5. Boot test

### 5.1 Expected serial output

```text
orin: model=<DTB /model> cores=6 ram=<N>MB serial=1
orin: bootinfo rd=0x.../<N>KB flags=0x1 resv=<N> fb=0x...
orin: gic boot-core=0 gicr=6/6 spi-aff=0x0
orin: PSCI CPU_ON core 1 mpidr=0x100 ok
...
=== ewokos booting ===
kernel: init kernel malloc     ... [OK]
kernel: init sd                ... [OK]
kernel: load kernel config     ... [OK]
kernel: remapping kernel mem   ... [OK]
  machine / arch / cores / kernel_timer_freq / mem_offset / phy mem size ...
-----------------------------------------------------
kernel: init kernel event      ... [OK]
kernel: loading init ... [ok]
kernel: start cores ... 0 1 2 3 4 5

init: rootfs selected=sd bootnet=0
switchroot: bootfs pid=12 /boot
[/dev/tty0] login:
```

### 5.2 Verdict

| You see | Meaning |
|---|---|
| `orin: gic boot-core=0 gicr=6/6` | GIC affinity is complete; a short count prints `WARNING gicr affinity match incomplete` (MPIDR table mismatch) |
| `orin: PSCI CPU_ON core N … ok` for every secondary | SMP is fine; a missing one means that core did not come up |
| `init: rootfs selected=sd bootnet=0` | the SD rootfs mounted (without chapter 3 this is `self` / absent) |
| `[/dev/tty0] login:` **appearing once and waiting for input** | boot finished and serial input works |
| `gpud: resident GA10B service at /dev/gpu (bring-up on first open)` | the GPU service is resident and ready |

With the current tree's **defaults** (chapter 3 not done) the behaviour is: the boot RAMFS profile
returns, init takes the self-root path into the serial rescue console, `uartd`/`sessiond`/`session`
start exactly once, and you log in as `root`/`root` on the J14 UART.

---

## 6. Running the LLM

### 6.1 The GPU service

`gpud` is the resident GA10B owner (`system/drivers/gpud/gpud.c`), started by the profile with
`@/bin/ipcserv /drivers/orin.nano/gpud /dev/gpu`; it is idle at boot and **brings the GPU up on the
first OPEN**, serialises every request, uses one VM / one compute channel / synchronous launches and
gives each client a 4GB GPU VA window. Log lines: `gpud: client pid N opened (idx …)` /
`released (idx …)` / `died, reclaiming session`. `devcmd /dev/gpu` supports `stat`,
`pipeline on|off`, `memclk on|off`, `prof on|off|reset|dump`.

### 6.2 Where the models come from

- **NFS** (the `nfsfsd` binary is packed into the initramfs but **no profile starts it**, so start it
  by hand):

  ```sh
  /bin/ipcserv /drivers/nfsfsd /mnt/nfs 192.168.8.1:/Users/tony/work/nfs-orin
  cd /mnt/nfs
  ```

- **Offline on the card**: `/models/*.gguf` (copied in step 4.2) plus `/models/ops.cubin`
  (installed by the system build).

### 6.3 Commands

```sh
export LLM_PB=8            # prefill batch size, default 8
export LLM_Q4F=2           # Gemma only
/bin/llm --gen /mnt/nfs/llama.gguf --cubin /models/ops.cubin \
  --ctx 512 --ignore-eos --tokens 96 \
  --prompt "Explain in one paragraph why the sky appears blue during the day."
```

- The cubin is installed into the rootfs at `/models/ops.cubin` (the system build copies it
  from `projects/kuda/cubin`); the boot RAMFS keeps its own copy at `/fs/kuda`.
- **The board shell has no `unset`**, and `export X=` (empty) makes the engine's `atoi("")==0`
  silently change the configuration; always set the target value **explicitly** each round.
- Other knobs: `LLM_MX` (0 = force single-column fallback), `LLM_MXCHECK=1` (on-board kernel self
  check), `KUDA_GEMV_WARPS` (the limit has been relaxed to 2048; 2048 measured no better, default
  1024).
- Interactive mode: `/bin/llm /mnt/nfs/llama.gguf --cubin /models/ops.cubin --ctx 2048`
  (`ctx` must be ≥ prompt + `--tokens`; interactive defaults `--tokens` to 512).
- Before sending long commands (if you go through the Pico serial bridge):
  `pico_gpio {"action":"set","tx_delay_us":20000}`, then confirm a full echo with
  `echo READY_MARKER`; **truncation is silent** and the board only reports `not found`.

---

## 7. Expected results

Measured on this board after the batched multi-x prefill GEMM work, normalised per token.

| Model | Scenario | prompt tok | prefill tok/s | decode tok/s |
|---|---|---|---|---|
| Llama-3.2-1B | prose | 24 | 282 | 99.9 |
| | repeat sentence | 26 | 292 | 100.0 |
| | counting | 21 | 226 | 100.5 |
| | multi-turn dialog | — | — | 93.9 |
| Qwen3-4B | prose | 22 | 65 | 31.6 |
| | repeat sentence | 24 | 87 | 31.5 |
| | counting | 20 | 81 | 31.5 |
| | multi-turn dialog | — | — | 31.2 |
| Gemma4-E4B | prose | 22 | 48 | 21.1 |
| | repeat sentence | 25 | 60 | 21.1 |
| | counting | 21 | 49 | 21.2 |
| | multi-turn dialog | — | — | 20.6 |

### 7.1 Scenario definitions

| Scenario | Actual prompt (this exact text is fed to the model) | Parameters | What it measures |
|---|---|---|---|
| prose | "Explain in one paragraph why the sky appears blue during the day." | `--ctx 512 --tokens 96` | high-entropy free text |
| repeat sentence | "Repeat this sentence five times: The quick brown fox jumps over the lazy dog." | `--ctx 512 --tokens 64 --ignore-eos` | low-entropy repetition, forced to generate all 64 tokens |
| counting | "Count from 1 to 30 separated by commas." | `--ctx 2048 --tokens 16` | short generation, long context |
| multi-turn dialog | 6 turns (`@dialog.txt`) | `--dialog --ctx 1024 --tokens 96` | decode after long accumulated context |

### 7.2 Speed-up over the pre-optimisation baseline

Absolute prefill time: Llama 197/212/174 → 85/89/93 ms (2.37×/2.41×/1.83×); Qwen 675/735/617 →
341/276/248 ms (1.97×/2.73×/2.49×); Gemma 830/1044 → 459/415 ms (1.91×/2.81×). Decode for Qwen is
+5.4% inside the same boot. All output text is correct.

### 7.3 Patterns visible after normalisation

- **decode is nearly identical across the three scenarios** (Llama 99.9/100.0/100.5, Qwen
  31.6/31.5/31.5, Gemma 21.1/21.1/21.2): every token reads a fixed amount of weights, so it is
  purely bandwidth-bound and content-independent.
- **prefill swings with batch alignment**: Qwen's 24-token repeat sentence is three full batches
  (8+8+8) and reaches 87 tok/s, while the 22-token prose prompt is 8+8+6 (last batch only 6 columns)
  and drops to 65 tok/s. A partially filled last batch is a direct loss.
- **batching only bought 2–2.9× instead of 8×**: at T=8 the weight traffic per token should fall to
  1/8; the rest is the multi-x GEMV bandwidth loss against single-column GEMV (21.0 vs 69.4 GB/s).

### 7.4 Notes on the data

- The multi-turn dialog row has **no prefill number**: the driver only reports the decode phase, and
  the three models finished different numbers of turns (Llama reached turn 4, Qwen/Gemma only
  turn 1), so it is not comparable across models.
- **Gemma's three scenarios were each measured after a separate reset** (a second load of the
  4.64 GiB model in one boot fails with `device alloc failed`), so its three rows are not a
  same-boot comparison; Llama and Qwen ran inside one boot.
- **Numbers are not comparable across boots** (board drift is about 20%); only same-boot A/B counts.

### 7.5 Prefill breakdown (measured by ablation)

Baseline: Llama, 24 prompt tokens, `LLM_PB=8`, freshly reset board, 79.3 ms.

| Component | Time | Share | Basis |
|---|---|---|---|
| gemv q4k | ~42.8 ms | 54% | ablation 51.0/94.0 ms (long-running board), scaled proportionally |
| gemv q6k | 15.6 ms | 20% | ablation BASE 79.3 → NOQ6 63.7 ms |
| rmsnorm | ~2.6 ms | 3% | ablation BASE 81.3 → NONORM 78.7 ms, smaller than BASE's 6.1% spread |
| rest | ~18.3 ms | 23% | residual |

**GEMV is about 74% in total — the kernel workload dominates.** One prefill issues 750 launches:
gemv q4k 336, rmsnorm 140, gemv q6k 64, add/mul/silu 64, attention 64, rope 56, emb row 24,
lm_head 1, argmax 1.

| Category | Launches | Ablation saving | Work per launch |
|---|---|---|---|
| rmsnorm | 140 | 2.6 ms | 18.6 us |
| gemv q4k | 336 | 51 ms | 152 us |
| gemv q6k | 64 | 15.6 ms | 244 us |

13× apart, so a single small kernel's ablation residual can never be used to solve for a global
fixed cost.

### 7.6 Measurement method

- **Ablation (reliable)**: stub one kernel class's entry (timing only, output wrong) and take the
  non-prof end-to-end prefill difference. Gate only the GPU section of the single-source `.cu` (the
  SIM twin comes first, so a first-match regex gates the wrong section), **positively confirm the
  variant's md5 differs from the baseline**, deploy under a file name the board has already cached,
  then interleave non-prof A/B runs.
- **`--prof` must not be used for kernel-level A/B**: it synchronises on every launch and the sync
  tax measures about 170 us/launch, which swamps the effect under test. `--tokens 1` reads the
  pure-prefill GB/s.
- The same BASE config measured 94.0 ms on a long-running board and 81.3 ms after a reset — 14%
  apart. Ratios hold across boots, absolute values do not.

### 7.7 Bottleneck hypotheses already ruled out

| Hypothesis | Why it is ruled out |
|---|---|
| ALU instruction count | a probe removing 63% of the main-loop instructions (434→160, IMAD 211→1) made prefill 93.3→96.7 ms, i.e. 3.6% slower, consistent over 3/3 rounds |
| Tensor pipe | T=1 single 202 us vs T=8 single 301 us: 8× the multiply-adds cost only 1.5× the time |
| DRAM bandwidth | q4k effective 32.2 GB/s, q6k about 19–22 GB/s, lm_head 92.45 GB/s, ceiling about 97 GB/s |
| Occupancy 16→20 warps | block 256/288/320 three-point A/B is flat (256: 79/80/93, 288: 90, 320: 91/93 ms) |
| Occupancy 24 warps | PB=6 (110 ms) vs PB=8 (93.3 ms), but confounded by the batch count — neither confirmed nor refuted |
| digit table construction | ablation measures about 3% |
| Launch overhead | 64 q6k launches save 15.6 ms; if launches dominated the most it could be is 64×57 us ≈ 3.6 ms, measured 4.3× that |
| Hardware counter diagnosis | the BSP PMU only handles Falcon firmware/IRQ, there are no performance counters |

**GEMV kernels account for 74% but the bottleneck is still not located.**

Retracted conclusions:

1. "Locked by ALU issue" (from SASS 6.8 instructions/IMMA) — refuted by the probe measurement. A
   63% instruction share is not a 63% time share.
2. "Prefill is launch-bound, L=57 us is 46%" — refuted by the q6k ablation. The mistake was
   attributing all 43 ms left after NOQ4 to launch overhead, when it contains the real work of
   414 non-GEMV kernels.

### 7.8 Directions not yet tested

**Access pattern.** lm_head runs at T=1 (no digit table, 8016 blocks, 92.45 GB/s) while the
multi-x kernels run at T=8 (619 prologue instructions per block building the table, 128 blocks,
32.2 GB/s). To do: scan N from 2048 to 8192 with the same kernel and the same T, changing only N,
and see whether GB/s rises with the block count. If it does, 128 blocks cannot fill 8 SMs (2
resident per SM = 16 slots, only 8 waves), and more parallelism is the lever.

Known constraint pairs:

- Reducing the batch count is blocked by shared memory: BT = T·SEG·4·32·8 bytes. T=8/SEG=4 already
  uses 32,768 B; T=24/SEG=4 would need 98 KB, above the 48 KB static limit. SEG=2 brings shared
  down to 17,536 B, but registers stay at 100, blocks/SM is unchanged (still 2), and it adds
  barriers.
- `__launch_bounds__` has two kinds of no-op: when shared memory is over budget the compiler does
  not squeeze registers, and it may also fail to reach the target register count. Always compute
  the resources before compiling and verify that REG actually moved.

---

## 8. Artifacts, backups and verification status

| Item | Status | Basis |
|---|---|---|
| Build chain (kernel / system / efi / cubin / llm) | ✅ verified | README build section + `build_cubins.sh`; the README itself says "Verified (build-only, no Orin hardware attached)" (`README.md:144-176`) |
| Loader local path candidates | ✅ source-verified | `efi/main.c:786-810`; matches the README deploy section |
| SD backend present and packed | ✅ source-verified | `efi/Makefile:46,225` (`sbin/sdfsd`), `bsp_sd.c` + `bsp_sdmmc.c` |
| SD controller is detected | ⏳ to be verified | the `sdprobe` line is already in the boot RAMFS profile; `bsp_sdmmc.c` marks itself hardware-unverified |
| **SD rootfs enabled + switchroot** | ⏳ **to be verified** | needs the four changes in chapter 3; the tree defaults to `rootfs = self` and has no `/etc/init.rd` |
| Persistent profile (`/etc/init.rd`) | ⏳ to be verified | not in the tree; you must supply one (chapter 3 gives a minimal version) |
| GPU service and cubin run | ✅ verified on board historically | `gpud` logs and the measured data in chapter 7 (PXE era) |
| Three-model speed on SD | ⏳ not measured | chapter 7 numbers come from the PXE/NFS path; not re-measured on SD |

Backups and artifacts: back up the build outputs of
`hardwares/nvidia/orin.nano/{kernel,system,efi}` before rebuilding; the GPU firmware lives in
`GPU_FW_DIR` (**not in git**) and the cubins in `projects/kuda/cubin` (committed copies exist, but
the A/B baseline is the NFS copy `ops104.cubin` with md5 `f6a201907aca312f483d957fac0ef981`).

---

## 9. Troubleshooting

### 9.1 Build

- **`machines/nvidia/orin.nano` does not exist**: the current tree is `hardwares/nvidia/orin.nano`
  (the README, `autoboot.py:87` and `docs/*.md` still use the old path).
- **Assuming `kernel_up.bin` was produced**: both branches only write `kernel.bin`; copy it right
  after the UP build.
- **CFLAGS changed but nothing rebuilt** (e.g. `WATCHDOG=1`): deps do not track CFLAGS, so delete
  `bsp/aarch64/orin.nano*` to force it.
- **`final` moved away the artifact you just built**: `system/build_aarch64/orin.nano/rootfs` is
  copied into `FINAL_DIR` and then deleted; confirm `FINAL_DIR/bin` holds your own file by
  size/mtime before packaging.
- **Cross-machine `.o` contamination**: `system/basic/**/aarch64/*.o` are not per-HW and another
  machine's build can overwrite them (this once left `init.o` without the `rootfs=self` logic and
  hung the boot after `init: /sbin/sdfsd [ok]`). Check the `build_aarch64/<HW>/include` path in the
  `.d` file and `strings` the staged `sbin/init` before packing.
- **`autoboot.py` does not apply here**: it is PXE/MCP driven (needs the board-pxe MCP on 8899 and
  the board on PXE) and its `Rig.machine` points at the non-existent `machines/...`.
- **cubin reports `invalid cubin image` / kernels not found**: the limits are
  `KUDA_MAX_KERNELS 64` / `KUBIN_MAX_KERNELS 64`, and entry points must sit inside the GPU branch's
  `extern "C" {` or the symbols get C++-mangled. SASS analysis must use the baseline cubin on NFS;
  the committed `projects/kuda/cubin/ops.cubin` is an old artifact.

### 9.2 SD / boot

- **`[uefi] FATAL: KERNEL.BIN not found`**: the only local candidates are `\orin\KERNEL.BIN` /
  `\KERNEL.BIN` / `\EFI\BOOT\KERNEL.BIN` (same shape for the ramfs, `.LZ4` first); FAT is
  case-insensitive but keep the names uppercase.
- **It boots but never switchroots**: almost certainly one of the three locks in chapter 3 — the
  machine source `rootfs = self`, `SELF_ROOT ?= 1` rewriting it back at packaging time, or the
  rootfs having no `/etc/init.rd`.
- **`sdprobe` prints but the rootfs will not mount**: look at the `init:` lines; sdfsd's SD branch
  fails **without printing anything** and just `return -1` (same as Q8B). `bsp_sdmmc.c` marks itself
  hardware-unverified, 25MHz / no UHS.
- **BPMP related**: `pcied` / `i2cd` / `gpiod` are **commented out** in the boot RAMFS profile —
  touching the BPMP HSP doorbell (`0x03c50300`) raises a RAS bus error / core power-off, and
  unclocked I2C/GPIO register access raises an SError → EL3 crash. `net` (RTL8168 on PCIe C8),
  `fand` and `usbhostd` are enabled.
- **A GPT card can hijack the rootfs**: GPT takes the first partition whose type GUID matches
  rootfs; the MBR layout in this document is the safe one.

### 9.3 Serial / login

- **The login prompt scrolls and input is not echoed**: usually a second
  `uartd`/`sessiond`/`session` started by the persistent profile fighting the RAMFS-phase one over
  the same `/dev/tty0`; the serial console must be provided by exactly one place.
- **Long commands are silently truncated** (the board only reports `not found` and the poller waits
  until timeout): set `pico_gpio {"action":"set","tx_delay_us":20000}` — **re-set it after every
  reset** (the firmware setting falls back to 1000) — then verify a full echo with
  `echo READY_MARKER`.
- **The board shell has no `unset`**; an empty `export X=` makes `atoi("")==0` silently change the
  configuration.

### 9.4 Models / performance

- **A new cubin or binary is `not found` on the board while the host `ls` shows it**: stale NFS
  directory cache → re-run `/bin/ipcserv /drivers/nfsfsd /mnt/nfs …` on the same mount point and
  confirm with `ls -l`; if that is not enough, overwrite a file name the board has already loaded
  successfully (works for cubins; for executables it can read a new/old mix and produce a corrupt
  binary — resetting the board is the reliable fix).
- **`device alloc failed`**: two different faults — ① Gemma (4.64GiB) failing on a second load in
  one boot → **reset per scenario**; ② long runs (hundreds of runs) fragmenting VRAM, where both
  arms time out including a previously stable BASE → one reset is enough; the discriminator is the
  tensor name and byte count on that log line.
- **A third model load in one boot hits a 215MB allocation failure**: a platform limit, so Llama's
  four scenarios need two boots.
- **Both arms return digit-for-digit identical numbers**: de-duplication failed (`tail -c` character
  offsets move as the log grows) → key on the timestamp of the `prompt tok` line inside the block
  and only accept blocks **later than this round's send time**.
- **The `profile (` line has no timestamp**: matching on a timestamp prefix never matches → grep the
  raw serial cache for `profile (` and `prompt tok` before trusting a driver's verdict.
- **Hot-swapping `gpud`**: `bgrun ipcserv /mnt/nfs/<new>` fails; instead `cp` it to `/tmp` (writable
  ramfs), then `killall gpud` + `bgrun /tmp/gpudnew /dev/gpu`. The NFS export is **read-only**, so
  never back things up there.

### 9.5 USB host

- **Two `bsp_usb: init ready` lines, and two `usbhostd` processes in `ps`**: `init` starts a second
  host after switchroot. The boot profile (`system/etc/init.ramfs.rd`) starts the first one and
  switchroot only *remounts* it into the persistent root, but the `rootfs = sd` branch of
  `select_rootfs()` never sets `usb_host`, so `init.c` calls `start_usb_host()` again. The second
  process runs `bsp_usb_init()`, which resets xHCI underneath the first one — that is what breaks
  USB on this board. `start_usb_host()` now returns early when `/dev/usb0` already has an owner and
  logs `init: usb host already running`. Only Orin starts a host from its boot profile, so no other
  machine changes behaviour.
- **Endless `root port=6 reset` / `xhci attach failed`, plus `xhci up root ports=8` every ~10 s**:
  root port 6 is an unrouted USB3 port that latches CCS=1 with nothing attached. The scan keeps
  resetting and re-attaching it, and every failure escalates to `bsp_usb_reinit()`, which tears
  down the devices that do work. `bsp_usb_root_port_connected()` now reports `false` while a port
  is quarantined (the scan keys on that, not on the change mask), a port that already proved
  itself unrouted is re-quarantined after a single failed probe, and the backoff doubles from
  30 s up to 10 min.
- **Measured root-port dump** (one-shot, printed at the first scan):

  | port | portsc | ccs | ped |
  |---|---|---|---|
  | 1–5, 7, 8 | `000002a0` | 0 | 0 |
  | 6 | `000202e1` | 1 | 0 |

  Only port 6 claims a connection, and its PORTSC carries the USB3 warm-reset bit while
  `bsp_xusb.c` powers the USB2-1 pad only — nothing is routed to it.
- **What to check after a boot**: `ps` shows exactly one `usbhostd`, the log contains
  `init: usb host already running` after switchroot, and a plugged-in device enumerates without
  any `xhci up root ports=` re-init line following it.

### 9.6 Card capacity, the ESP and the bootfs mount

- **`card ready SDHC/SDXC, 16 MB` on a 32 GB card**: the CSD parse read the response words in the
  wrong order. SDHCI returns the 136-bit R2 response right-aligned in RESPONSE0..3, so the 8-bit
  header pushes the CSD down one byte — CSD word N is `(resp[N] << 8) | (resp[N-1] >> 24)`.
  With that fixed `sdprobe` reports `61074432 sectors (29821 MB)`, which matches the end of the
  last partition exactly. Only the reported capacity was wrong; addressing always used block
  addresses, so mounting never depended on it.
- **Mounting the ESP from the board**: `sdfat32fsd` only accepts partition types `0x0B`/`0x0C`,
  and an EFI system partition is `0xEF` — it silently falls back to "no partition table" and then
  fails on sector 0. Pass the partition index (`sdfat32fsd /mnt/esp 0`); an explicit index now
  overrides the type filter.
- **`/boot/fs/kuda/ops.cubin` missing, llm falls back to `EwokOS KUDA sim (CPU)`**: switchroot
  remounts the boot image at `/boot`, so **the rootfs must contain a `/boot` directory**. The
  build output does not create one — add `mkdir -p /mnt/system/boot` when writing the card (or
  `mkdir /boot` on a running system before the next reboot).
- **`llm: device 0: EwokOS KUDA sim (CPU)` even with a valid `--cubin`**: `ga10b_probe()` gates the
  GPU backend on the directory `/fs/nvidia/ga10b` (the GA10B firmware set, `GPU_FW_DIR`, kept
  outside the repository). `../efi` packs it into the boot RAMFS, but the persistent rootfs needs
  it too, otherwise `kuInit()` finds no GPU and silently falls back to the CPU backend. The
  system build now installs both `/fs/nvidia/ga10b` and `/models/ops.cubin` into the rootfs; with
  them present the log shows `llm: device 0: Orin Nano (GA10B)` plus the `ga10b: kernel …`
  enumeration and `gpud: client … opened`.

---

## References

- `hardwares/nvidia/orin.nano/README.md` (build / deploy / expected serial / watchdog)
- `hardwares/nvidia/orin.nano/docs/`: `ga10b-3d-handover.md`, `nvcompiler-handover.md`,
  `vic-2d-handover.md`, `display-4k-handover.md`, `gpu-accel-research.md`, `ga10bd-audit/`
- `projects/kuda/scripts/build_cubins.sh`, `projects/kuda/scripts/ops_all.cu`
- `docs/wiki/27-gpu.md`, `docs/wiki/28-kuda.md` (and `.zh.md`)
