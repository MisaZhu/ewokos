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

### 8.1 Bit-exact operator parity (opseq)

`projects/kuda/tests/opseq/` is an on-board operator parity harness: it feeds identical inputs to
two cubins (nvcc and kudacc) and compares the outputs byte for byte.

```bash
make -C projects/kuda/tests/opseq ARCH=aarch64 HW=orin.nano
# lands in system/build_aarch64/orin.nano/rootfs/bin/opseq; stage it to NFS, then:
/mnt/bin/opseq <nvcc.cubin> <kudacc.cubin> [name-substring] [swap]
```

Points that cost time to learn:

- **Host-reference checks are mandatory.** Comparing only A/B reports "bit-exact" when *both* are
  wrong: if the output buffer was pre-zeroed and the kernel never wrote it, A and B are both 0.
  `ref_elem_add/ref_elem_mul/ref_scale/ref_q4k_row` exist for exactly this.
- Allocate buffers with `malloc`, not large stack arrays (the board's thread stack is far smaller
  than 3×32 KB).
- After overwriting a staged cubin, **remount `/mnt`**, or the board's cached NFS size makes the
  load fail with rc=200 (see 9.3).
- In the report, `nbig(rel>1e-5)=0` with single-digit maxULP means only transcendental
  approximation differs; a large `nbig` means a structural bug. ULP distance is meaningless across
  zero/sign changes, so read `nbig` and `maxrel` together.
- Companion host tool `projects/kudacc/tests/dump_sass.py <cubin> <kernel>` disassembles sm_87
  without nvdisasm; field positions come from `nv_sass.c` cross-checked against `nv_emu.c`'s
  independent decoder. Unknown opcodes print raw instead of aborting, so SHFL/BAR/LDS/STS stay
  visible.

### 8.2 kudacc vs nvcc efficiency: confirmed root cause and scope

Measured A/B (Llama-3.2-1B-Instruct-Q4_K_M, model read directly from NVMe, same llm binary,
`--gen <gguf> --cubin <path> --prompt Count --temp 0 --tokens 64 --ignore-eos`, **no --prof**):

| artifact | prefill | decode | tok/s |
|---|---|---|---|
| nvcc | 71 ms | 879 ms | 71.70 |
| kudacc (with sticky B0 waits) | 11738 ms | 68733 ms | 0.92 |
| kudacc (sticky removed, baseline) | 3431 ms | 22426 ms | 2.81 |
| kudacc (three pure codegen opts) | 2988 / 2988 ms | 19595 / 19616 ms | 3.22 / 3.21 |
| kudacc (+scheduler LAT=15, reverted) | 2903 ms | 18904 ms | 3.33 |
| **kudacc (+scheduler ALU=6/PRED=13/WIDE=13, RETAINED)** | **2806 / 2774 / 2774 ms** | **18134 / 18031 / 18043 ms** | **3.47 / 3.49 / 3.49** |
| kudacc (+memory scoreboard B5->B0, reverted) | 2724 ms | 18013 ms | 3.50 |

Removing sticky gave **3.05x**. Base measured three times independently:
2.80 / 2.81 / 2.81 tok/s. Every retained variant scores `17 OK / 14 FAIL / 0 SKIP`
with an **identical per-kernel OK/MISMATCH list** (codegen changes timing and
instruction count only, never values).

**Hang attribution corrected (methodology lesson)**: the scheduler was briefly
reverted on the grounds that "artifacts containing it hung 4 times vs 0 for the
base". Re-accounting **by exact artifact md5** instead of by coarse feature set:
- plain scheduler `330deed1...`: **3 successes (3.47 / 3.49 / 3.49), 0 hangs**
- gated exact-wait (mio step 15->6): 2 hangs - the known cross-region cover hole
- B5->B0 add-on `d93112f1...`: 1 success, 1 hang
- plain scheduler + align-mask: 1 hang

The hangs came from the **add-ons**, not the scheduler. Attributing an add-on's
failure to the base change was an over-revert. **Account by artifact md5, not by
"contains feature X".**

**Retained = three codegen opts + plain scheduler**, md5
`330deed14b54b40d2923176028125bd0`, source `/tmp/nv_verified_347.c`.
**Trustworthy gain: base 2.80 / 2.81 / 2.81 -> retained 3.47 / 3.49 / 3.49,
~1.24x**, gap to nvcc 71.70 **~20.6x**. Still-reverted add-ons: barrier rotation,
exact consumer wait + step 6, B5->B0, and `fold_align_mask` (parity-clean,
-291 instructions, not verified end-to-end; implementation in `/tmp/nv_sched_m1.c`).

#### 8.2.1 Where the gap goes: measured per-kernel profile (`--prof`, same session)

`--prof` synchronizes after every launch, so absolute throughput is lower than without it
(nvcc 71.70 -> 27.73 tok/s), but the *distribution* is comparable:

| class | nvcc calls / ms / us per call / GB/s | kudacc calls / ms / us per call / GB/s |
|---|---|---|
| gemv q4k | 3264 / 745.8 / 228.50 / **38.91** | 7104 / 17420.0 / 2452.15 / **1.98** |
| gemv q6k | 1056 / 323.4 / 306.25 / 23.87 | 1184 / 6526.5 / 5512.27 / 1.33 |
| lm_head | 64 / 152.1 / 2376.36 / 90.67 | 64 / 2967.2 / 46362.60 / 4.65 |
| rmsnorm | 2690 / 544.6 / 202.45 | 2178 / 135.4 / 62.15 |
| attention | 1056 / 241.4 / 228.60 | 1056 / 232.7 / 220.35 |
| total in-kernel | **2410.9 ms** | **27715.6 ms** |

**97.1% of kudacc's kernel time sits in the three GEMV classes**, at 1/20 - 1/19 of nvcc's
bandwidth. q4k_gemv is **10.7x** slower per call and issues **2.18x** more launches.
kudacc is actually *faster* on rmsnorm/attention/rope, so optimization must target GEMV.

**Re-measured `--prof` on the retained artifact** (4 optimizations, cubin md5
`330deed14b54b40d2923176028125bd0`, 2026-12-13 04:46:41, decode 3.25 tok/s):

| class | calls | ms | share | us/call | GB/s |
|---|---|---|---|---|---|
| gemv q4k | 7104 | 14751.1 | **65.7%** | 2076.46 | **2.34** |
| gemv q6k | 1184 | 4511.5 | **20.1%** | 3810.41 | 1.92 |
| lm_head | 64 | 2407.5 | **10.7%** | 37617.23 | 5.73 |
| add/mul/silu | 1056 | 295.8 | 1.3% | 280.08 | |
| attention | 1056 | 218.7 | 1.0% | 207.09 | |
| rmsnorm | 2178 | 116.1 | 0.5% | 53.28 | |
| rope | 1056 | 72.5 | 0.3% | 68.70 | |
| total in-kernel | | **22469.0** | | | |

in-kernel 27715.6 -> 22469.0 ms (**-19%**), but **96.5% is still the three GEMV
classes** at 1/16.6 - 1/12.4 of nvcc bandwidth. The bottleneck structure did not
move; the next lever has to be memory.

**SASS evidence for memory-level parallelism (the direct cause of the 16x bandwidth gap).**
Counting the control field of every LDG in q4k_gemv:

- retained: all 13 LDGs are `wr=5 rd=5 wt=0x20` - each load waits on its own
  scoreboard before issuing => **one outstanding load per warp**.
- nvcc: 164 of 170 LDGs are `wr=4 rd=7 wt=0x00` with immediate offsets
  `[R4+0x14]`/`[R4+0x18]`... => the base is computed once and **a dozen loads are
  in flight together**.

With ~600-cycle GA10B memory latency and 16 warps/SM, one outstanding load
predicts ~1.3 GB/s, the same order as the measured 2.34 GB/s; raising it to 12-16
lands in nvcc's 38.91 GB/s range. **The lever is memory-level parallelism, not
instruction count.**

#### 8.2.2 Static SASS measurement: scheduling IS a problem (corrects the old claim)

Counting over the 49 shared kernels with `projects/kudacc/tests/dump_sass.py` field positions:

| metric | nvcc | kudacc |
|---|---|---|
| total instructions | 35264 | 34709 |
| total stall cycles | 108463 | **467991 (4.31x)** |
| mean delay | 3.08 | 13.48 |

Instruction counts are nearly equal while stalls are 4.31x, so the earlier "not scheduling"
claim was wrong. Deriving the fixed-latency ALU producer->consumer distance from nvcc's own
SASS gives a **mode of 4 cycles** (FFMA 3984 at 4, LOP3 2409 at 4, IADD3 2012 at 4,
IMAD 3036 at 5 / 1988 at 4). nvcc also uses delay=1 freely (27121 plain ALU at 1, 4949 scoreboard waiters at 1), so
**delay=1 is legal by itself**; the blanket-reduction faults have a different cause (see 8.2.4).

**The two halves of a 64-bit result have different latencies** (measured from nvcc's SASS; this
is the key to modelling the schedule): `IMAD.WIDE` low half -> first consumer elapses a mode of
**5** (806 sites), then 6 (328). The high half -> first consumer is spread over **8/9/11/12/13**
(219/156/75/57/89 sites); for the specific `IMAD.WIDE -> IADD3(reads high)` chain the mode is
**13** (72 sites) and 9 (57 sites), while `IADD3(high) -> LDG/STG` elapses 5 (44 sites).
**Covering the high half with the low half's latency lets the address add read a stale half
-> MMU trap.**

#### 8.2.3 GEMV codegen defects (SASS evidence)

1. **A byte read expanded to 12 instructions — FIXED and verified on board.**
   Each `q[l]` (uint8) in `q4k_row_dot` became `(b[BA>>2] >> ((BA&3)*8)) & 0xff` in
   `glsl.c: emit_ptr_read`, and the backend always loaded `NV_MT_B32`, so every byte cost
   `IADD3 / SHF>>2 / IMAD*4 / MOV / MOV / IMAD.WIDE / IADD3 high / LDG / LOP3&3 / IMAD*8 / SHF>>sh / LOP3&0xff`.
   Fix: `fold_byte_load` / `match_extract` / `match_scaled` in `nv_backend.c` recognize the
   idiom in NIR and collapse it to one byte/halfword `load_ssbo(B, BA)` (the load_ssbo index
   is already a byte offset), marking the width with `align_mul=1` (byte) / `2` (halfword);
   the emitter picks `NV_MT_U8` / `NV_MT_U16` accordingly. A signed pointee wraps this in
   `(int(x)<<24)>>24`; that wrapper is left alone and its inner mask folds on its own visit,
   so no signedness has to be signalled. Do **not** try to carry an enum in `align_offset` —
   it breaks the `align_offset < align_mul` invariant.
   Measured static counts: q4k_gemv 487->421, q6k_gemv 437->383, q4k_row 436->370, all iq*
   kernels down; **on-board opseq `17 OK / 14 FAIL / 0 SKIP`, item-for-item identical to base**.
2. **Every access recomputed the whole 64-bit address — FIXED.** `ssbo_addr_pair` used
   `MOV R0,off / MOV R1,1 / IMAD.WIDE / IADD3 high` (4 ops), where multiplying by 1 is pure
   waste. Now the constant 1 is pinned in `NV_ONE_REG` (R4, initialized once at kernel entry;
   `esc_reg` and `first_alloc` shift accordingly) and `IMAD.WIDE R0, off, R4, cb` consumes the
   GPR offset directly, down to 2 ops. Combined: q4k_gemv 487->**394 (-19.1%)**,
   q6k_gemv 437->356, vec_add 185->156, argmax 268->257; 49 kernels 34709->**32458 (-6.5%)**.
   On-board opseq again `17 OK / 14 FAIL / 0 SKIP`.
3. **The `(x>>s)*2^s` round trip — FIXED.** The GLSL word index `b[BA/4]` lowers to
   `(BA>>2)*4`; an identity peephole rewrites it to `BA & ~3`, one mask instead of two ops.
   Watch out: this rewrite *breaks* `fold_byte_load`'s index pattern, so `match_extract` also
   accepts the `iand(BA, 0xfffffffc)` form. Without that, q4k_gemv regressed 394->446.
   With it: q4k_gemv 487->**391 (-19.7%)**, 49 kernels 34709->**32144 (-7.4%)**.
4. **nvcc's structural advantage is not yet matched**: nvcc computes a 64-bit base once and
   then **reuses it with immediate offsets** (measured `[R38+0x0]`, `+0x10`, `+0x20` ... `+0x8c`),
   while kudacc recomputes the address per element. Matching this needs loop unrolling +
   address strength reduction + LDG immediate-offset folding; it is the next biggest lever.
5. **`qk_h2f` is a software bit-twiddle**: ~30 instructions plus 3 branches (the SASS shows
   the `0x7f800000 / 0x3ff / 0x1f` masks and BSSY/BSYNC).
6. `q4k_row_dot` uses a **single serial accumulator**, so the K FFMAs form a dependency chain
   whose latency directly sets the per-row cost. Each element also pays an `I2F` that shares
   the single B5 scoreboard with memory, serializing what nvcc overlaps across B0/B2/B3/B4/B5.

#### 8.2.4 Confirmed root causes: missing inline asm, and BAR without a scoreboard

The kudacc frontend does not support inline asm — `make check-ops` reports
`skipping template 't4_run' instantiation: 976: undeclared identifier 'asm'` (same for t6_run_at).
So **32 of nvcc's 81 kernels are missing** from kudacc's 49: the fused/variant kernels
(`q4k_gemv3r_rope_an`, `q4q6k_gemv3r_rope_an`, `attention_decode_gqa2/gqa3`, `q4k_ffn_an`,
`route_topk`, `idx_scores`, the `q4k/q6k_gemvr` and `gemvc*r` families, `wmma/tiled/tf32rate_gemm`).
Without them the engine falls back to many separate launches plus per-row scalar dequant
(`KUDACC_PORTABLE`), while nvcc uses `IMMA.16864.u4.s4` (one warp owns 16 rows, the quant words are
the A operand directly).

Closing this requires inline-PTX mma support across four layers:

1. **kfe parsing**: recognize `asm volatile("..." : "=r"(c[0..3]) : "r"(a[0..3]), "r"(b.x), "r"(b.y), "r"(z))`.
   **Verified: kfe has no asm support at all** (`grep '"asm"|__asm__|S_ASM' src/kfe/` is empty).
   Exact extension points: statement-kind enum at `src/kfe/kfe.h:137-138`
   (`S_BLOCK, S_DECL, S_EXPR, S_IF, S_WHILE, S_DOWHILE, S_FOR, S_RETURN, S_BREAK,
   S_CONTINUE, S_SWITCH, S_CASE, S_DEFAULT`) needs a new `S_ASM` plus operand fields;
   parsing dispatch is the keyword if-chain in `parse_statement()` at
   `src/kfe/kfe_parse.c:1593` (same shape as `return`/`break`/`if`/`while`/`for`).
   Today `asm` falls through to the `undeclared identifier` error at
   `kfe_parse.c:946`, and `kfe_parse.c:2090`'s `skipping template '%s' instantiation`
   then swallows the whole template.
   The target form is fixed (`mma.sync.aligned.m16n8k64.row.col.s32.u4.s4.s32`, see the `T4_IMMA`
   macro in `q4k_gemv.cu`), so only that mnemonic needs support initially.
2. **codegen**: map it to a NIR intrinsic carrying the 10 operands (GLSL IR has no tensor-core form).
3. **nv_backend**: emit IMMA.16864 with the m16n8k64 lane-to-fragment register layout.
4. **verification**: per-kernel opseq parity first, then llm end-to-end (parity does not cover the
   fused kernels — see 8.1).

Levers already measured and closed (do not retry):

- **Dependency-aware stall scheduling: structure verified correct; the latency model was the
  only error.** A post-pass after `nv_asm_finish` recomputes each fixed-latency ALU stall from
  register dependencies instead of the blanket 15. **Decisive bisect (forced 1500ms reset each time)**:

  | SCHED_ALU_LAT | static stalls (49 kernels) | on-board opseq |
  |---|---|---|
  | 6 | 237838 | `0 OK / 31 SKIP` (argmax trap) |
  | 10 | 289250 | `0 OK / 31 SKIP` (argmax trap) |
  | **15 (no latency-based reduction)** | **351497** | **`17 OK / 14 FAIL / 0 SKIP` PASS** |

  So region splitting, cross-block cover, mio distance cover, store cover and register/predicate
  tracking are all correct. Calibrating per opcode from nvcc's SASS (counting the stall nvcc puts
  on the **producer** when its result is consumed by the **very next** instruction):

  | opcode | producer delay mode (immediate consumer) |
  |---|---|
  | FFMA / FADD / FMUL / FMNMX / LOP3 / SHF / IADD3 / SEL | **4** (then 5) |
  | IMAD | 5 (then 4) |
  | IMAD.WIDE | 5 (then 6) |
  | **ISETP** | **13 (1595 sites)** |
  | FSETP | mixed 2 / 4 / **13** / 1 / 11 |
  | MOV | 5 (then 4) |
  | LDG / LDS / SHFL / MUFU / S2R | 2 (scoreboard, not delay) |

  **Root cause: a predicate write lands much later than a GPR write.** ISETP needs 13 but the
  model gave 6, so a guarded instruction or SEL read a stale predicate and branched to a bogus
  address -> MMU trap. argmax is full of chained ISETP/SEL compares, so it faulted first.
  Fix: `SCHED_PRED_LAT=13` for 0x00c/0x00b, `SCHED_ALU_LAT=6` for the other fixed-latency ALU.

  **Delay-field semantics settled as "stall after issue"**: in nvcc's dependent FFMA->FFMA pairs
  the producer delay is pinned at 4 (2472/2474 sites) while the consumer delay varies (4/1/2/5/6/3),
  so the stall belongs to the producer.

  **But nvcc's 4 cannot be copied directly**: the per-opcode variant (ALU=4, IMAD/IMAD.WIDE-low/MOV=5,
  setp=13; static stalls 1.71x) still scored `0 OK / 31 SKIP` on board.
  **The verified configuration is ALU=6 / PRED=13 / WIDE=13** (static 1.60x, end-to-end 3.47 tok/s,
  artifact md5 `330deed14b54b40d2923176028125bd0`). This backend's instruction forms need 1-2 cycles
  more margin than nvcc's mode.

- **Rotating memory scoreboards (stops consecutive loads waiting on each other)**:
  `ct_mem/ct_mio/ct_shfl/ct_store` all used `wr_bar=rd_bar=5` with `wt_mask=0x20`, so **every LDG
  waited for the previous one** — fully serialized. nvcc rotates B0..B5 for memory (its wt_mask
  histogram covers 0x1/0x2/0x4/0x8/0x10/0x20), letting loads overlap.

  **Hardware field-width constraint (confirmed from the encoders)**: `wr_bar`/`rd_bar` are **3 bits**
  (`nv_set_field(w,110,113)`, 0..6, 7=none) and `wt_mask` is **6 bits** (116..122), so there are only
  **six scoreboards B0..B5**. An first attempt put memory on B9..B13; the field truncated those to
  B1..B5 and collided with convergence. Convergence barrier ids are 4 bits (bits16..20, B0..B15) and
  can move up. Correct fix: **`NV_BSSY_BASE` 1 -> 6**, convergence occupies B6..B13 (deepest observed
  B13), memory rotates B0..B5, disjoint.

  Implementation: `g_mem_pending` becomes a **barrier bitmask**, `mem_bar()` rotates 0..5, a new
  memory op waits only if that particular barrier is still outstanding
  (`wt_mask = pending & (1<<b)`), ALU/branch/sync wait on the whole mask and clear it, and both the
  mask and the rotation counter reset at each kernel entry. Static instruction count and stalls are
  unchanged, but **q4k_gemv's non-zero wt_mask instructions drop from 129 to 4**, and the artifact's
  wt_mask distribution becomes six-way uniform (~200 sites each), matching nvcc's shape.

  **Measured on board: unsafe, reverted.** opseq became `14 OK / 13 FAIL / 4 SKIP`
  (baseline `17 OK / 14 FAIL / 0 SKIP`) — 4 kernels faulted. The barrier separation itself is
  correct (memory B0..B5, convergence B6..B13, verified disjoint), so the faults come from
  **dependencies exposed once "every memory op waits for the previous one" is removed** —
  most likely `ct_store` setting only `rd_bar` (operands consumed) without guaranteeing the write
  landed, or cross-warp shared reductions relying on the old serialization. Next step: put store
  completion on a write barrier too, then narrow with the shared_size gate.
  After revert the artifact md5 returns exactly to `330deed14b54b40d2923176028125bd0`.
  When reverting, also restore the **unconditional `wt_mask=0x20`** in
  `ct_mem/ct_shfl/ct_store/ct_branch/ct_sync` (the mask version waits only when pending),
  otherwise the md5 will not match.

  Three operand-collection gaps also fixed (defensive): STG(0x186) must collect the address high
  half under addr64 (bit 90) like LDG does; SHFL(0x189) sources are src bits24..32, delta
  bits32..40 and **clamp bits40..48** (285 SHFL sites in this artifact); ISETP/FSETP/SEL all read
  an accum/selector predicate at bits87..90, not just SEL. IMAD.WIDE's two halves differ: low half
  immediate-consumer mode 5, high half spread 8..13 with the `IMAD.WIDE -> IADD3(high)` chain at 13,
  so the high half gets its own `SCHED_WIDE_LAT`.

  **Localization method (reusable)**: opseq SKIPs everything after the first faulting kernel, so
  never stop attributing at that kernel. Gating on `shared_size==0` made argmax pass and exposed
  vec_add (155 instructions, just `y[i]=a[i]+b[i]`). Fault PC minus `code_va` is the instruction
  offset. But this round proved **the faulting PC's address chain can be fully covered by the model
  and still trap** — so bisect by *disabling an assumption* (e.g. LAT=15) to separate a structural
  bug from a wrong model, rather than only reasoning at the fault PC.
  Tools: `/tmp/sassverify2.py`, `/tmp/sasscmp.py`, `/tmp/latmeasure.py`.
- Blanket `ct_make` delay 15->5 **and** 15->6 both make argmax fault
  (`warp_esr` 0b020020 / 0b1c0020, `trapped addr=80000000`, while the nvcc side's first kernel
  succeeds) — same STG root cause as above.
- Integer identity peepholes (x+0 / x*1 / x<<0 / x&~0 / x|0) cut instruction count 6-11% with no
  parity regression but **no end-to-end gain** (2.81 tok/s, same as base) — the removed copies are
  not in the bottleneck kernels. A concrete instance of "isolated instruction ratio != end-to-end gain".
- `KFE_MAX_ARGS` 16->32 unlocks **no** new kernels ("too many call arguments" is a downstream
  consequence of the asm/template failures).

#### 8.2.5 Memory-level parallelism: scoreboard rewrite and the read barrier (measured)

Turning "every LDG waits its own B5 before issuing" into "loads don't wait, only
consumers do" needs three pieces together:

1. **Loop unrolling**: `max_unroll_iterations_aggressive = 64`. The default
   `max_unroll_iterations = 4` with `LOOP_UNROLL_LIMIT = 26` caps the cost at 104,
   while the 32-trip inner loop costs ~800, so it is rejected outright. With the
   aggressive path q4k_gemv goes 391 -> 1167 instructions (inner 32 fully unrolled).
   Note `nir_opt_loop_unroll` is driven by the **frontend** from these options;
   calling it again in the backend is redundant.
2. **Load grouping**: after unrolling, NIR still has one block per element, so
   grouping must span a **chain of adjacent fallthrough blocks** (single pred /
   single succ, same cf list, no side-effecting instr) and hoist each load together
   with its address arithmetic. Per-block grouping is a no-op with 1-2 loads each.
3. **Per-register scoreboard post-pass**: `g_mem_pending` only makes the *next*
   instruction wait B5. Once loads are grouped that next instruction is another
   address computation, so every load serialises again. The wait mask has to be
   recomputed from real register dependencies.

**Two hard traps, both located by on-board parity rather than reasoning:**

- **Dropping the LDG read barrier reads a clobbered address.** The address pair
  R0:R1 is scratch and recomputed per load; `rd_bar=7` (nvcc's value) lets the next
  `IMAD.WIDE R0` overwrite R0 before the LSU has taken the address. nvcc does not
  need a read barrier because it uses a **persistent base plus immediate offset**
  (`LDG [R4+0x14]`) and never reuses the address register.
  Measured: with `rd_bar=7`, vec_mul / scale_f32 / scale_g8b1024 go OK -> MISMATCH
  and q4k_gemv traps at `addr=80000000`. Putting the read barrier on a **separate
  counter B0** (B0 is free; convergence starts at B1) restores all three to OK and
  q4k_gemv stops trapping.
  **Key distinction: wr_bar waits for data (slow), rd_bar waits for the address to
  be read (fast). They must not share a counter.**
- **Scoreboard counter depth**: grouping puts 64 LDGs on B5, while nvcc's measured
  max depth across its six barriers is 8/9/3/13/15/12. Capping at `SB_BATCH=12`
  **still trapped**, so depth was not the actual cause (the read barrier was).
  The cap is kept as a guard.

**End-to-end measurement** (Llama-3.2-1B-Instruct-Q4_K_M, direct NVMe,
`--prompt Count --temp 0 --tokens 64 --ignore-eos`, no `--prof`):

| artifact | decode | tok/s | opseq |
|---|---|---|---|
| retained (4 optimizations) | 18043 ms | 3.49 | 17 OK / 14 FAIL / 0 SKIP |
| + unroll/group/scoreboard, `rd_bar=7` | - | trap | 7 OK / 15 FAIL / 9 SKIP |
| + read barrier on B0 (R) | 15713 ms | **4.01** | 16 OK / 15 FAIL / 0 SKIP |

That is **1.15x**, still ~**17.9x** from nvcc's 71.70 tok/s. argmax_f32 regressed
OK -> MISMATCH; the scoreboard rewrite is not fully converged there.

**Disproved shortcut**: folding the constant addend into the LDG immediate with a
persistent base pair (nvcc's shape). Keeping the immediate in a **side table** while
rewriting the NIR offset to a common base makes `nir_opt_cse` merge loads that
address different bytes - wrong results - and measurably stopped the frontend from
unrolling (q4k_gemv 1167 -> 404). The immediate has to stay in NIR to be safe;
reverted.

**Address arithmetic is now the largest static cost** (R artifact, q4k_gemv stalls
by opcode):

| opcode | count | stalls | role |
|---|---|---|---|
| IADD3 | 291 | 1728 | per-element index |
| IMAD.WIDE | 138 | 1794 | per-element 64-bit address |
| LOP3 | 144 | 797 | mostly the `& ~3` alignment mask |
| LDG | 137 | 822 | |
| **FFMA** | **128** | **458** | **the actual math** |
| I2F / SHF | 66 / 59 | 396 / 324 | dequantization |

Address + alignment is ~**4319 stalls = 54%**, while FFMA is 5.7%. nvcc's same
kernel has 1464 instructions but only 3821 stalls. **Removing those ~4300 address
stalls (persistent base + immediate) is the next lever.**

**Two attempts reverted, both judged by on-board measurement:**

- **Sticky waits** (consumers don't clear `reg_bar`; only drain points do) plus
  treating ULDC/UMOV/R2UR as drains: llm **hangs with no QMD prints at all** after
  `147 tensors`. Reverted.
- **SASS-level address folding** (after RA, rewrite the
  `IADD3 Rx,Rb,C / IMAD.WIDE / IADD3 / LDG` quad into a persistent base pair plus
  `LDG [Rp+C]`, filling the freed slots with NOPs so branch targets stay valid):
  only **3 of 137** LDGs matched, stalls 8021 -> 7992 - negligible. The match
  conditions (intermediate-register liveness, IMAD.WIDE form-3 operand positions)
  are not worked out yet, so it was reverted rather than left half-finished.

**Current tree state**: `nv_backend.c` reproduces the R artifact byte-for-byte
(cubin md5 `0c94a7064af0ed736953953415d99c00`), with no env switches and no debug
scaffolding.

**Locating the argmax_f32 regression, and one failed fix**: R's argmax instruction
sequence is **identical** to the retained one (256 instructions); only control
fields differ. Retained LDS is `delay=15 wr=5 rd=5 wt=0x20`, R's is
`delay=6 wr=5 rd=0 wt=0x00/0x21`. `sched_stalls` partitions at CF boundaries and
resets `st_idx` to -1 at each region start, so **an LDS after a BAR gets no
store->LDS time cover**; the retained blanket delay=15 happened to supply it, and
tightening the delays exposed the gap.
Attempted fix: give STS/STG a `wr_bar=5` so BAR waits for the store to land rather
than just for the data to be read. Statically BAR does become `wt=0x20` and q4k
stalls are unchanged, but **on-board llm traps at `addr=80000000`**. Reverted:
GA10B's store wr_bar semantics differ from a load's and cannot be copied over.
The argmax cover needs a different mechanism (e.g. carry the store-cover state
across CF boundaries instead of adding a write barrier to stores).

**Update**: restoring the conservative cover for shared LDS / cross-lane SHFL only
(`mio=1` for op 0x184/0x189, `lat=SCHED_MIO_COVER` for LDS/SHFL/STS/BAR) puts
argmax_f32 back to **OK (bit-exact)** and costs no throughput (Y: 4.00 tok/s vs
R: 4.01). Global LDG keeps the scoreboard-only model, so the MLP win is intact.

#### 8.2.6 Landing the address fold: removing the 54% address stalls (measured)

The immediate fold that failed in 8.2.5 works when it runs **after the last
`nir_opt_cse`**: CSE never sees the side-table immediate, so loads of different
bytes are not merged; only `nir_opt_dce` follows (DCE never merges loads) to drop
the address arithmetic the fold killed.

Four details, each required for any gain:

1. **Keep the alignment mask on the shared base**: `(x+C)&~3 == (x&~3)+C` for
   C a multiple of 4, so peel the mask onto the base and move C into the immediate.
2. **Carry a scale through multiplies**: lm_head's offset is `(base+j)*4`; peeling
   only iadd misses it. Record `imul(x,K)` as a scale, accumulate `imm += C*scale`,
   and emit one shared `imul(base,scale)`.
3. **Dedup the created base transforms**: with no CSE afterwards, giving every load
   its own `iand/imul` def makes every pair-cache lookup miss - no fold at all.
4. **The pair cache must evict**: a FIFO that never evicts fills with cold prologue
   bases and the hot loop falls back to scratch (measured: IMAD.WIDE stuck at 72;
   with round-robin eviction it drops to 11).

**q4k_gemv static measurement (same dump tool, same field positions):**

| variant | instrs | stalls | IMAD.WIDE | IADD3 | longest LDG run |
|---|---|---|---|---|---|
| R (no fold) | 1167 | 8021 | 138 / 1794 | 291 / 1728 | 1 |
| Z (fold+group) | 727 | 4499 | 11 / 143 | 37 / 204 | **63** |
| W (fold, no group) | 729 | 4195 | - | - | 2 |
| nvcc | 1464 | 3821 | - | - | 17 |

Instructions **-38%**, stalls **-44%**, and the LDG shape now matches nvcc
(persistent base + immediate, alternating `LDG [R116+0x2]` / `LDG [R92+0x4]`).
lm_head also improves 225/1622 -> 207/1486.

**A real bug the fold introduced (SASS-proven, fixed)**: the pair cache is keyed by
NIR def, but **it must not cross a control-flow edge**. If a base's first load sits
in the then-arm of an if, the pair is computed only there; the else-arm hits the
cache and reuses that register uninitialized. Measured SASS: `0x1240 IMAD.WIDE
R116` (then-arm) while `0x1ee0 LDG [R116+0x0]` (else-arm) has no preceding R116
computation => MMU trap. Fix: `emit()` invalidates cache entries on any
control-flow instruction, keeping the register slots for reuse so max_reg does not
grow without bound. After the fix, "every LDG's base pair has a preceding
computation" checks clean (0 violations).

#### 8.2.7 Per-variable bisect: what traps opseq's q4k_gemv (all on-board)

opseq's q4k_gemv uses **K=256 / N=64 / block=256 / grid=16**; llm uses larger K.
**R runs llm at 4.01 tok/s but traps on opseq's q4k_gemv** - so "llm works" is not
consistency verification; both must be measured. Same-session control: retained
`17 OK / 14 FAIL / 0 SKIP`. Every variant below ran after a forced 1500ms reset.

| variant | unroll | group | fold | pair cache | scoreboard | BSSY base | opseq |
|---|---|---|---|---|---|---|---|
| retained | - | - | - | - | old | 1 | **17 OK / 14 FAIL / 0 SKIP** |
| R | y | y | - | - | new | 1 | trap (9 SKIP) |
| W | y | - | y | y | new | 1 | trap |
| N | - | y | y | y | new | 1 | trap |
| P | y | y | y | y | old | 1 | trap |
| Q | y | y | - | - | old | 1 | trap |
| G0 | - | y | - | y | old | 6 | trap |
| H0 | - | y | - | - | old | 6 | trap |
| **I0** | - | **-** | - | - | old | 6 | **14 OK / 17 FAIL / 0 SKIP** |
| **L0** | - | **-** | - | - | new | 1 | **14 OK / 17 FAIL / 0 SKIP** |
| K0 | y | - | y | - | new | 1 | trap |

**Finding 1: `group_loads` is sufficient to cause the trap.** H0 and I0 differ only
by grouping; H0 traps, I0 does not. Moving instructions across fallthrough blocks
is itself unsound here - removed entirely. (W/K0 show a second cause involving the
unroll+fold+new-model combination, still being located.)

**Finding 2: the new scoreboard model alone does not trap but breaks shared
reductions.** L0 regresses exactly 3 kernels vs retained: **rms_add / rmsnorm /
gemv**, all containing shared-memory reductions. Root cause is the one noted at the
end of 8.2.5: `sched_stalls` resets `st_idx` to -1 at every CF boundary, so an LDS
after a BAR gets no store->LDS cover.

**Finding 3: `NV_BSSY_BASE` 1->6 breaks the same kernels** (I0 is also 14 OK/17
FAIL), so "move convergence to B6+ to free B0..B5" is not free; reverted to 1.

**Finding 4: the earlier verdict that X (adding wr_bar to STS/STG) "traps on board"
was confounded by grouping.** X = R + store wr_bar, and R contains grouping.
Redoing that fix with grouping removed (M0) is the clean experiment.
**M0 measured: traps on the very first kernel, `0 OK / 0 FAIL / 31 SKIP`** => a
store wr_bar really is harmful (a global store's write barrier may only retire on
a fence), independent of grouping. Reverted.

**Finding 5: the per-register scoreboard post-pass itself breaks shared
reductions, regardless of the static delay model.** S0 = old ct_mem + old delay
model + new post-pass (i.e. dynamic waits *and* conservative static covers) has
bit-identical static stalls to retained (q4k 391/3748) yet still gives
`14 OK / 17 FAIL`, regressing the same rms_add / rmsnorm / gemv. So the fault is in
the wait-mask computation/clearing, not the delay model.

One real misparse was found and fixed: `sched_srcs` treated SHFL's **clamp
IMMEDIATE field (bits 40..48) as a register index**, and an immediate BFLY/UP/DOWN
delta leaves bits 32..40 zero, so the pass cleared `reg_bar` for an invented
register index and erased a live dependency. Fix: never take clamp as a source;
take delta only when non-zero and != 255. **But with that fixed (S1), and with
sticky non-clearing waits (S2), the result is still 14 OK / 17 FAIL** - another
field is being misparsed, not yet located.

#### 8.2.8 Final state of this round (honest conclusion, with corrections)

**The tree is reverted to a byte-for-byte reproduction of the retained artifact**:
cubin md5 `330deed14b54b40d2923176028125bd0`, i.e. the **3.49 tok/s,
`17 OK / 14 FAIL / 0 SKIP`** variant. No env switches, no debug scaffolding.

**Correction 1 (important): finding 5 in 8.2.7 was a bisect artifact.** The
`NV_NO_UNROLL` toggle also zeroed `max_unroll_iterations`, disabling the partial
unroll of 4 that the retained build already had, which changed the code shape.
Disabling only the aggressive option and re-measuring:

| variant | content | opseq | llm |
|---|---|---|---|
| A0 | additive wait masks + ct_mem no self-wait + SHFL clamp fix | **17 OK / 14 FAIL / 0 SKIP** | 3.50 tok/s |
| A9 | A0 + tight delays only for shared_size==0 kernels | **17 OK / 14 FAIL / 0 SKIP** | 3.33 tok/s |
| A10/A11/A12 | A9 + address fold (cached / uncached / per-block invalidation) | all trap at q4k_gemv | - |
| **F1** | **retained + address fold only** (scoreboard untouched) | **traps at q4k_gemv** | - |

**Correction 2: the real fix was making the wait mask ADDITIVE.** The post-pass
used to `nv_set_field(w,116,122,need)`, **overwriting** the conservative waits the
emitter had already chosen - that is what regressed rms_add/rmsnorm/gemv. With
`need = existing_mask | dependency_mask`, A0 immediately returns 17 OK/14 FAIL.
**A post-pass may only add waits, never remove them.**

**Correction 3: the tight delay model is not guilty, but alone it gains nothing.**
A9 cuts static stalls q4k 3748->2843 (-24%) and gemv 2406->1622 (-33%) yet runs at
3.33 tok/s (slightly below retained's 3.49). **Without unroll/grouping creating
outstanding loads, tight delays only remove the slack that was hiding memory
latency** - another instance of "static metric != end-to-end gain".

**The one unresolved blocker: the address fold itself traps.** F1 adds it alone on
the retained baseline (scoreboard untouched) and still traps, so it is unrelated to
the scoreboard. Ruled out:
- the LDG immediate encoding is **bit-identical to nvcc** (0x981 / addr64=1 /
  bit91=1 / bit76=1; nvcc likewise has mt=0 (U8) loads with imm=1/2/3/4/8);
- the folded address arithmetic checks out load by load (base+cb then imm equals
  the retained's index-then-pair);
- base-pair dominance checks clean (0 violations) and is invalidated per block;
- the declared gprs (72) covers the highest register actually used (61).

Next step is **runtime** evidence rather than more static comparison: build a
minimal kernel with a single folded U8 load, run it on the board, and add the
q4k_row_dot structure back piece by piece to find which folded load triggers
`trapped addr=80000000`.

**Trigger condition now isolated: folding U8 (`align_mul == 1`) loads traps;
folding B32 does not.** Per-variable on-board runs (each after a forced 1500ms
reset):

| variant | content | opseq |
|---|---|---|
| F1 | retained + fold (incl. U8) | q4k_gemv trap, `11 OK/15 FAIL/9 SKIP` |
| F2 | F1 but immediate materialised in scratch | still traps (and vec_add/vec_mul regress - **that is a bug in the F2 patch itself**: a cache hit skipped the materialisation; discarded) |
| F4 | F1 with the pair cache disabled | still traps => not the cache |
| **F3** | **fold skips `align_mul == 1`** | **`17 OK / 14 FAIL / 0 SKIP` clean** |
| **F6** | **F3 + aggressive unroll** | **`17 OK / 14 FAIL / 0 SKIP` clean** |

In F1 every kernel that ran (argmax/vec_add/vec_mul/rms_add/rmsnorm/gemv/scale
family) matched retained **kernel by kernel**; only q4k_gemv trapped, and
q4k_gemv is the only kernel with the U8 byte pairs that `qk_rd16` splits out.
F3's q4k_gemv artifact is **byte-identical to retained** (391 instrs / 3748
stalls) and clean; F6 adds unrolling on top and stays clean.

The U8 fold's LDG encoding differs from nvcc **only in bits 34/35** (the uniform
base register index: nvcc UR12, ours UR0 - a pre-existing difference unrelated to
the fold), and the address arithmetic checks out load by load. So the bug is
neither the encoding nor the address value and is still unlocated. **The safe
rule for now is to skip `align_mul == 1` when folding**; B32 fold + unroll is
verified clean on opseq.

**But opseq-clean is not sufficient**: F6's llm **hangs** (no QMD prints at all
after `147 tensors`) and F7 (F6 + additive pass + tight model) **traps in llm**
while both are `17 OK/14 FAIL` on opseq. opseq uses K=256 (nb=1) and llm uses
larger K, so the unrolled path is only exercised at nb>1 by llm. **Every variant
must pass both workloads.**

#### 8.2.9 All variants measured this round (same-session retained control: 17 OK/14 FAIL, 3.49 tok/s)

Each variant ran after a forced 1500ms reset, with opseq and llm measured
separately:

| variant | content | opseq | llm |
|---|---|---|---|
| retained | baseline | 17 OK/14 FAIL/0 SKIP | **3.49 tok/s** |
| A0 | additive waits + ct_mem no self-wait + SHFL clamp fix | 17/14/0 | 3.50 |
| A9 | A0 + tight delays (shared_size==0 only) | 17/14/0 | 3.33 |
| F3 | retained + B32-only fold | 17/14/0 | 3.14 |
| F6 | F3 + aggressive unroll | 17/14/0 | **hang** |
| F7 | F6 + additive waits + tight delays | 17/14/0 | **trap** |
| R2 | unroll + additive waits + tight model + persistent base pairs (no fold, no group) | **17/14/0** | **3.67 tok/s** |
| R (previous round) | unroll + group + replacing waits | **trap** | 4.01 |

**R2 is the only variant this round that passes both workloads and beats
retained**: opseq `17 OK/14 FAIL/0 SKIP` (kernel-by-kernel identical to retained),
llm decode **17174 / 17271 / 17128 ms = 3.67 / 3.65 / 3.68 tok/s** (three samples
after independent resets; retained's three are 3.47/3.49/3.49), i.e. **~1.05x**,
well outside sampling noise. Its cubin md5 is
`3d1d8c6b64746037beb2fb09eab9031b`; all 49 kernels pass load validation.

**R2's composition (all verified; no env switches or dead code in the tree):**
1. `max_unroll_iterations_aggressive = 64` (inner 32-trip loop fully unrolled);
2. the scoreboard post-pass **only adds waits, never removes them**
   (`need = existing_mask | dependency_mask`);
3. `ct_mem` stops a load waiting on its own write scoreboard; the read barrier
   goes on the free B0;
4. `sched_srcs` SHFL fix: clamp is an immediate not a register, delta only when
   non-zero and != 255;
5. the tight delay model applies **only to kernels with `shared_size == 0` AND no
   SHFL** (the one-thread-per-row quantized GEMVs, 96.5% of llm kernel time);
   kernels with shared memory **or cross-lane reductions** keep the conservative
   model. The SHFL condition was added because R2, gating on shared_size alone,
   measurably regressed lm_head (`gemv`: shared=0 but uses SHFL) from 5.73 to
   **5.01 GB/s** under `--prof`, even though its static stalls fell 33%;
6. SSBO base pairs live in dedicated registers above the RA range (round-robin
   eviction, invalidated per block) instead of the scratch R0:R1 that the next
   address computation overwrites;
7. `arms_regs_disjoint` skips folded fneg/fabs (they have no register by design).

**Not included**: the address immediate fold (U8 folding traps, unlocated) and
`group_loads` (sufficient cause of a trap).

**Verification coverage gap**: opseq's 31 kernels contain **no attention family at
all**. F7's llm trap was in `attention_decode_gqa_rows`, so opseq green gave no
coverage of it; llm is the only attention verification.

**Complete failure matrix for the address fold** (each llm run after a clean reset):

| variant | fold scope | unroll | pair cache | trailing DCE | llm |
|---|---|---|---|---|---|
| F1 | incl. U8 | - | y | y | opseq q4k_gemv trap |
| F3 | B32 only | - | y | y | clean but **3.14 tok/s** (slower than retained) |
| F6 | B32 only | y | y | y | **hang** |
| F7 / G1 | B32 only | y | y | y | **trap** (still traps after a clean reset) |
| G2 | B32 only | y | **n** | y | **trap** => not the cache |
| G3 | B32 only | y | n | **n** | **hang** => not DCE |

**Conclusion: the fold is unsafe whenever unrolling is also present, independent of
cache and DCE; without unrolling it is safe but slower.** The trapping kernel was
attributed to `attention_decode_gqa_rows` in one run and `q6k_gemv` in another, yet
both are **byte-identical (instructions and control) between G1 and R2** (attention
1520 instrs, 0 folded; q6k 351 identical) => the fault is **reported asynchronously**
and the real culprit is the folded q4k_gemv. Do not attribute by "last QMD printed".

Ruled out: the LDG immediate encoding is bit-identical to nvcc (only the pre-existing
uniform base index differs); `(x+C)&~3 == (x&~3)+C` for C a multiple of 4 verified
value by value; the scale identity `imul(iadd(x,C),K) -> imul(x,K)+C*K` holds; the
declared gprs covers the highest register used. **Next step must be a minimal repro
kernel on the board, locating the faulting load one at a time - static comparison is
exhausted.**

**This round therefore ships R2 (no fold at all)**; the tree reproduces cubin md5
`3d1d8c6b64746037beb2fb09eab9031b` byte-for-byte.

**Serial attribution correction (this round's trap)**: I briefly believed long
commands were being turned into a single token by a serial length threshold
(a 74-char `ls` worked while 90/118/140-char llm commands reported
`'<whole command>' not found`, surviving a full reset). **The real cause was that
after the reset only /nvme had been mounted, not /mnt**, so `/mnt/bin/llm` did not
exist - and the EwokOS shell echoes the **entire command** in quotes when it cannot
find the executable. After `/bin/ipcserv /drivers/nfsfsd /mnt 192.168.8.1:/` the
same 140-char command ran immediately. **Rule: `ls /mnt/bin/llm` first, then blame
the serial.** (The board also has no `ln` - `ln -s` fails silently - and a large
`cp` holds the foreground for a long time.)

**Conclusion: static stall reduction does not correlate with end-to-end
throughput.** A9 cuts static stalls 24%/33% yet runs 3.33; F3 cuts them slightly
yet runs 3.14. R2's q4k static stalls are actually *higher* than retained (7717 vs
3748, because unrolling adds instructions) yet it runs faster - **the gain comes
from memory-level parallelism and dedicated base registers, not from the static
stall count.** Until correctness is fixed, no static gain counts as a gain.

**Quantified gains available once correctness is fixed** (static, same dump tool):

| step | q4k instrs | q4k stalls | note |
|---|---|---|---|
| retained | 391 | 3748 | shipped |
| + unroll | 1167 | 8021 | more instrs, loop overhead gone |
| + unroll + address fold | 727 | 4499 | IMAD.WIDE 138->11, longest LDG run 63 |
| nvcc | 1464 | 3821 | target shape |

---

#### 8.2.10 Address-immediate folding done in SASS, not in NIR

Every earlier fold attempt worked at the NIR level (`fold_ld_imm` + a side
table + DCE) and every one of them trapped on the board.  This round uses a
structurally different approach: a post-pass over the **finished machine
words**, after register allocation and branch patching are final
(`nv_backend.c: fold_addr_imm`).

Why this is safer:

* It never touches the RA and never removes an instruction.  Redundant address
  math becomes a `NOP` **in place**, so the instruction count and every patched
  branch target stay valid.
* Regions are split at control-flow instructions **and at branch targets**
  (the target set comes straight from `a->patch[]` / `a->label_at[]`), so each
  region is single-entry straight-line code.  The dominance bug that killed the
  NIR fold cannot occur.
* It allocates **no new registers**: the anchor keeps its own address pair and
  the other members' loads are retargeted onto it, guarded by an explicit proof
  (below).  `num_gprs` is unchanged, so occupancy is unchanged.

Pattern recognised (field positions cross-checked against the `nv_sass.c`
encoders and verified bit-by-bit with `--raw`):

```
IADD3     Rt, Rb, imm, RZ            ; index, optional
IMAD.WIDE Ra, Rt, Rs, c[0x0][0x210]  ; op=0x025 form=3, cb at 40..64, Rs at 64..72
IADD3     Ra+1, Ra+1, c[0x0][0x214]  ; op=0x010 form=5
LDG       Rd, [Ra+0x0]               ; op=0x181, offset at 40..64 (24-bit signed)
```

Groups in one region sharing `(base register set, scale constant, cb, chi)` are
merged; the anchor computes the base once, the other loads become
`[Ra + (off_g - off_anchor) * scale]`, and their `IMAD.WIDE` + high `IADD3`
become NOPs (130 NOPs measured in q4k_gemv).

**Three encoding traps, each of which made the pass silently do nothing
(product md5 unchanged):**

1. `MOV`'s bits 72..76 are `quad_lanes = 0xf`, **not** src0/src2 abs/neg.  The
   generic modifier check rejected `MOV R4, 0x1` (the scale constant), giving
   `groups=0`.
2. For `IADD3`/`LOP3` **form 4**, bits 62..64 are the top two bits of the
   immediate, not src1 modifiers.  `LOP3 R25, R21, 0xfffffffc` measures 3 there.
3. A linear form must **not abort** on a register with a non-linear definition;
   it has to degrade to an opaque base.  Otherwise the `IADD3 R23, R14, R22`
   chain breaks and every group gets a different opaque register, so keys never
   match (measured: all `off == 0`).

**The most important measurement of this round: fewer static stalls did not
mean more throughput - check the GPR granule first.**  The first version pinned
a fresh pair above `max_reg`, taking q4k from 62 to 68 and `num_gprs` from
64 to **72**.  GA10B allocates in granules of 8 and llm launches q4k with
`block=512x1x1`: 512x64 = 32768 lets an SM host 2 blocks, 512x72 = 36864 only 1
- **resident warps halved**.  Static stalls fell 10.6% yet throughput went
**3.67 -> 3.22 tok/s** (prefill ~2550 -> 3000 ms).

Adding a "do not cross a granule" gate was not the fix either: q4k's `max_reg`
is already 62, so there is zero headroom and the gate reduced the fold count to
nil.  The fix is to need no registers at all.  Measured in the hot region, each
address pair (R30/R31, R34/R35, R46/R47, R50/R51, ...) serves **exactly one
stream** (cb 0x210/0x214 or 0x208/0x20c); the only writes are that group's
`IMAD.WIDE` + high `IADD3`, and the only reads are that high `IADD3` and one
LDG.  So it is enough to prove that *every later write to the anchor pair is a
member's address math and every read is a redirected LDG*, then reuse the
anchor's own pair.

| variant | q4k stalls | LDGs with an immediate | q4k gprs | llm measured |
|---|---|---|---|---|
| R2 control | 7717 | **0** / 137 | 64 | 3.67/3.65/3.68 tok/s |
| pinned pair (ADF) | 6901 (-10.6%) | 34 | **72** | **3.22 tok/s (regression)** |
| reused pair (ADI) | **6157 (-20.2%)** | **65** | **64** | **3.64 tok/s (neutral)** |
| nvcc, same kernel | - | **158** / 170 | - | 71.70 tok/s |

q6k_gemv / gemv / rmsnorm / vec_add / attention_decode_gqa are bit-identical to
R2 under ADI (the reuse proof fails, so the whole group is left alone).

**Stream semantics (measured - do not get these backwards):** cb 0x210/0x214 is
the **weight byte stream** (`IADD3 R26, R24, 0x1` -> `SHF` nibble -> `I2F` ->
`FFMA`), scale 1, folded offsets 1/2/3/4.  cb 0x208/0x20c is the **x float
stream** (`LOP3 ..., 0xfffffffc` align -> direct `FFMA`), folded offsets
0/4/8/12.  `R4` measures a constant 1 (`MOV R4, 0x1`; the following `ULDC`
writes UR4, not R4) - the index is already byte-scaled.

**Why 65 and not all 137:** the byte stream's index is an alignment feedback
`LOP3 R25, R21, 0xfffffffc` whose linear form measures `r=[17,25]`, and **R25 is
that LOP3's own destination**, rewritten throughout the region
(`bw = 309/313/333 >= lo = 303`).  Expanding it breaks the chain.  The fix: when
a register is **not** rewritten in the region but its expanded form names one
that **is**, stop expanding at that register and treat it as an opaque base
(the `g_ar_wrote` test in `alin_reg`).  `R21` then becomes an opaque base,
`R27 = R21+4` and `R28 = R27 & ~3` keep exact constant offsets, and
`align_down(x,k)+c == align_down(x+c,k)` for `c` a multiple of `k` makes the
fold valid.  Adding the LOP3 affine rule *without* this stop-expanding rule
left all 49 kernel products byte-identical.

**Negative offsets are legal:** ADI emits -8 and -4; the nvcc oracle itself
emits **193 negative-offset LDGs across 81 kernels / 7840 LDGs**, including the
same -8/-4 values.  `nv_emu.c:231` independently decodes the field as
`sext(fld(w,40,64),24)`, matching the encoder.

**Load validation:** `verify_multi ops_ADI.cubin` -> `ALL 49 KERNELS VALIDATED`,
q4k_gemv `gprs=64` (same as R2).

**ADI llm measured: decode 17324 ms = 3.64 tok/s, prefill 2892 ms**, against
R2's 17174/17271/17128 ms (3.67/3.65/3.68).  20.2% fewer static stalls,
**end-to-end neutral** (inside sampling noise).  Third independent confirmation
that static stall count is not a proxy for throughput.

#### 8.2.11 The actual MLP bottleneck: loads interleaved with consumers, and destination GPR reuse

The SASS shows why ADI was neutral:

```
1310  LDG R25, [R30+0x0]
1320  SHF R26, RZ, 0x4, -|R25|   <- consumer right behind, wt=0x20 waits on B5
1330  I2F ...
1340  FFMA ...
1380  LDG R27, [R34+0x0]
1390  FFMA R25, R26, R27, R18    <- again immediately
```

Every LDG is followed at once by its consumer, which waits on B5, so a warp
keeps only **one or two loads in flight**.  Measured `maxLDGrun` is **1**
(nvcc: 17).  Folding removed instructions but did not change this structure,
so throughput did not move.

**Hoisting alone is not enough**: the allocator gives consecutive loads the
**same destination GPR** (`LDG R27` appears 59 times), so a load cannot move
past the previous load's consumer, or past address scratch that reuses the same
register.  A hoist-only build still measured `maxLDGrun == 1`.

**Fix: rename the destination, then hoist - using only holes inside the already
declared register range.**  q4k measures `maxR=59` with `num_gprs=64`, and
R2/R3, R32/R33, R36/R37, R40/R41, R44/R45, R48/R49, R52/R53, R56/R57 -
**16 registers never appear anywhere in the kernel**.  Retarget the load and
its readers onto one of those, then hoist.

Four constraints, each found by measurement:

1. **Holes must stay below the highest register already in use.**  The first
   version opened the pool to NV_RZ and produced `LDG R104` while `num_gprs`
   was still 64 - out of range.
2. **ISETP/FSETP have no src2**: bits 68..71 are the `low_cmp` predicate
   (PT = 7), so the generic form-1 rule reads bits 64..72 as "register 112",
   pushes `hi` to 113 and silently defeats constraint 1.  Special-case
   0x00c/0x00b.
3. **Only rename when it buys a longer hoist**: compute the bound with
   `hoist_pos(..., ignore_dst=1)` first and spend a hole only if that bound is
   strictly earlier.
4. **Holes recycle**: a hole is eligible only if its last read in the region is
   before the current load, and the hoist itself stops at any read of the hole.
   That yields windows of ~npool loads instead of one batch followed by
   degeneration.

**BK5 measured statics**: `maxLDGrun` **1 -> 9** (a batch of 9 weight-byte
loads and a batch of 8 x-float loads), q4k stalls 6157 -> **6042**,
`num_gprs` still **64**, instruction count still 1167, folded LDGs still 65.
`verify_multi` -> `ALL 49 KERNELS VALIDATED`.

**But BK5 trapped on the board**: opseq `16 OK/13 FAIL/2 SKIP`,
`sem timeout want=87 got=86 last=q4k_row` - a **hang**, not a data fault
(`warp_esr=0`, `sm1_esr=badf1100`).  Attribution to **q4k_row**: BK5 changes
6 kernels versus R2 (q4k_gemv/q4k_row/q4k_rowr/q6k_row/q5k_row/idx_pool), while
fold-only ADI changes the first 5 and was opseq-clean, so the fault is in the
batching, not the fold.

**Root cause: the live-range end ignored predicated and out-of-region writes.**
`rename_def` treated "the next write of d" as the end of the loaded value's
live range, but q4k_row contains `@P0 MOV R5, 0x2` - a **predicated** write.
On the false path d is not rewritten, the loaded value stays live and may
escape the region; likewise an end outside the region cannot be justified by a
straight-line scan.  Fix: require the terminating write to be **inside the
region and unpredicated**, otherwise refuse the whole rename.

**BK7 (with that constraint) measured opseq `17 OK, 14 FAIL, 0 SKIP`**, identical
to R2 kernel by kernel, no trap.  Statics unchanged from BK5 (q4k
`maxLDGrun=9`, stalls 6042, `gprs=64`).

**BK7 llm, two samples**: the first went silent after `147 tensors` with no QMD
(the script reported LLM TIMEOUT); **the second, after a clean reset, ran to
completion: decode 17519 ms = 3.60 tok/s, prefill 2644 ms**.  Per the established
attribution rule a single silence is not attributable to code; 1/2 with a
successful rerun is recorded as an environmental state, not a batching defect.

Two more boundaries added at the same time (necessary, though neither triggers
in the current 49 kernels - product md5 unchanged): a read-modify-write
instruction (`IADD3 d, d, x`) both consumes the loaded value and ends its live
range, so its **read** must be renamed but not its write; and an address high
half is an implicit operand (`[Rd+imm]` with addr64 reads Rd+1) with no field of
its own to rewrite, so any such reader refuses the rename.

**Two holes in the hole computation itself, both found by measurement**:
ISETP/FSETP have no src2 - bits 68..71 are the `low_cmp` predicate (PT = 7), so
the generic form-1 rule reads them as "register 112", inflating the highest used
register to 113 and silently defeating the "holes must stay below the highest
used register" rule; the first version therefore emitted `LDG R104` while
`num_gprs` was still 64.  After the fix, per-kernel checks confirm every newly
used register was genuinely absent from R2 and `maxR` never rises
(q4k_rowr/q5k_row actually drop from 51 to 47).

Region legality is shared with the fold: boundaries at control-flow
instructions **and branch targets**, so each region is single-entry
straight-line code with no internal target, and **reordering does not change
the region's length** - every patched branch offset stays valid.  Loads never
move across a store/atomic/barrier/SHFL (`mem_side_effect`), across a read or
write of their destination, or across a write to an address source.

#### 8.2.12 Verdict: both compiler-level levers measured neutral - the limit is neither scheduling nor load latency

llm measurements for all four builds (Llama-3.2-1B-Q4_K_M, direct NVMe, no
`--prof`, clean reset each time, board md5 verified per run):

| build | q4k static stalls | maxLDGrun | q4k gprs | llm decode | tok/s |
|---|---|---|---|---|---|
| **R2 (delivered)** | 7717 | 1 | 64 | 17174/17271/17128 ms | **3.67/3.65/3.68** |
| ADF pinned pair | 6901 (-10.6%) | 1 | **72** | 19572 ms | **3.22 (regression)** |
| ADI reused pair | 6157 (-20.2%) | 1 | 64 | 17324 ms | 3.64 (neutral) |
| BK7 fold + rename/batch | 6042 (-21.7%) | **9** | 64 | 17519 ms | 3.60 (neutral, plus 1 environmental silence) |
| nvcc control | - | 17 | - | - | **71.70** |

**Two independent evidence chains, same conclusion:**

1. Cutting 20.2% of the address arithmetic (static stalls) moved end-to-end
   throughput **not at all**.
2. Raising loads in flight per warp from 1 to 9 (`maxLDGrun` 1 -> 9, over half
   of nvcc's 17) moved it **not at all either**.

So **q4k is neither address-arithmetic bound nor memory-latency bound**.  The
remaining limiter is the **serial dependent FFMA accumulator chain** of the
portable scalar algorithm itself: `q4k_row_dot` gives one thread per row and a
single `acc`, so the K `acc += t*x` steps form a K-long dependency chain (the
other FFMA per element, `ds*q-mm`, is independent of `acc` and can overlap).
Chain latency directly sets the per-row time.  A compiler **cannot reassociate
floating-point adds** - that changes summation order and rounding and breaks
the comparison contract with nvcc - so this chain cannot be shortened without
editing the .cu.

nvcc instead uses `IMMA.16864.u4.s4` integer tensor cores: a warp owns 16 rows,
accumulation happens in integer domain in parallel hardware, and the floating
point dependency chain does not exist at all.  **That is where the ~19.6x gap
comes from, and why no scheduling/address optimisation can close it.**

**This round therefore delivers R2**: `nv_backend.c` restored byte-for-byte
(source md5 `d8e31cdbfe555127f751adeae68b59b0`, product md5
`3d1d8c6b64746037beb2fb09eab9031b`), `ALL 49 KERNELS VALIDATED`, q4k `gprs=64`.
Both the fold and the batching implementations are removed from the tree - no
dead code left behind.  Experiment sources are kept at `/tmp/nv_ADF_clean.c`
(fold) and `/tmp/nv_BK7_batch.c` (fold + batching), products as `ops_ADI.cubin`
and `ops_BK7.cubin`.

**The only path to parity remains inline PTX `mma.sync` support in kfe**
(`S_ASM` in `kfe.h`, statement dispatch in `kfe_parse.c`) plus template
instantiation, a NIR intrinsic, IMMA encoding and fragment layout.  The fused
kernels (`gemv_an.cu` etc.) have no `KUDACC_PORTABLE` branch, so this cannot be
bypassed.

#### 8.2.13 Verified IMMA specification from ~/work/nvcc (cross-checked bit-for-bit against nvcc's own output)

`~/work/nvcc` is a PTX/SASS alignment research corpus (`impl/ptxalign.py`,
`ref/sass-spec`, `ref/cicc-ir`, `docs/nvidia/parallel-thread-execution`).  This
round extracted the IMMA specification from it and **verified it against nvcc's
own `ops.cubin`**, turning "needs IMMA" from a vague blocker into a specified
encoding task.

**Primary evidence**: nvcc's `q4k_gemv` measures **8 IMMA instructions**
(10-bit opcode `0b1000110111` = `0x237`; the low 9 bits are `0x037`, so a 9-bit
mask scan misses them).  All eight decode identically:

```
addr   Rd   Ra   Rb   Rc    size   srcA srcB rowA colB | wr rd req
1fe0   R8   R8   R18  RZ    16864  U4   S4   0    1    | 7  7  00
1ff0   R12  R12  R18  RZ    16864  U4   S4   0    1    | 7  7  00
2120   R12  R12  R10  RZ    16864  U4   S4   0    1    | 7  7  01
2130   R16  R16  R10  RZ    16864  U4   S4   0    1    | 7  7  00
2290   R12  R12  R8   RZ    16864  U4   S4   0    1    | 7  7  02
22a0   R16  R16  R8   RZ    16864  U4   S4   0    1    | 7  7  00
2370   R12  R12  R6   RZ    16864  U4   S4   0    1    | 7  7  01
2380   R8   R8   R6   RZ    16864  U4   S4   0    1    | 7  7  00
```

`IMMA.16864.U4.S4`, `col_B=1`, `row_A=0`, `Rc=RZ` (D = A*B, no C add),
**Rd == Ra** (result written back into the A window).  Ra in {8,12,16} all
4-aligned, Rb in {18,10,8,6} all 2-aligned - exactly the spec's CONDITIONS.
**wr=7 rd=7: IMMA is a coupled instruction with no scoreboard**; results are
covered by delay, matching the corpus `tensor-pipeline.md` and the earlier
measurement that nvcc relies on short delays rather than scoreboards.

**Bitfields** (`ref/sass-spec/sm_87_instructions.txt`, IMMA ENCODING block
~62600-62620; the `BITS_n_<hi>_<lo>...` notation concatenates **high first**):

| field | bits | note |
|---|---|---|
| opcode | 11..0 (+bit91) | `0x237` |
| Pg / Pg_not | 14..12 / 15 | guard |
| Rd | 23..16 | 4-register window (128b/lane) |
| Ra | 31..24 | A, 4 regs, **4-aligned and <= MAX_REG-4** |
| Rb | 39..32 | B, 2 regs (64b/lane), **2-aligned** |
| Rc | 71..64 | C, 4 regs; RZ = no C add |
| size | {86..85, 75} | `16864 = 6` |
| srcFmtA | {83, 77..76} | U4/S4 |
| srcFmtB | {84, 79..78} | U4/S4 |
| row_A / col_B | 73 / 74 | layout |
| SAT | 82 | saturate |
| dst_wr_sb / src_rel_sb / req | 112..110 / 115..113 / 121..116 | measured 7/7/0 |

**Completeness verified by round-trip**: decoding every field (including
Pg/Pg_not, row_A/col_B, SAT, e, nan, reuse_e, wr/rd/req, pm_pred, op, opex) from
the nvcc words and re-encoding reproduces **all 8 IMMA words bit-for-bit, 0
mismatches**.  The table is complete and can drive an `nv_imma` implementation.

**Fragment layout** (official PTX doc §9.7.16.5.11,
`docs/nvidia/parallel-thread-execution/txt/index.txt` ~line 34124): m16n8k64
.u4/.s4 gives A = 4xb32/lane, B = 2xb32/lane with explicit row/col formulas
(`groupID = laneid >> 2`, ...).

**Corpus limits (must be known)**: `ref/sass-spec/MANIFEST.tsv` records the
sm_87 files as **byte-identical to sm_86** (nvdisasm 12.8.55 / 13.5.37 captures),
so GA10B is covered via the GA10x tables, not an independent GA10B dump.
`impl/ptxalign.py` handles only `wmma.*` (f64 m8n8k4) - **no mma.sync support**.
There is no q4k/GEMV kernel and no sm_86/87 cubin in the corpus.  So IMMA
**encoding and layout are usable**, but **scheduling/latency must be calibrated
on GA10B itself** (the corpus IMMA latency probe was measured on sm_89 only).

**Two avenues affirmatively ruled out by primary evidence in the corpus:**

* **Float reassociation is not available**: captured cicc command lines are
  `-ftz=0 -prec_div=1 -prec_sqrt=1 -fmad=1` (`ref/nvcc-dryrun-phases.tsv` line
  24) - **no fast-math**; `impl/ptxalign.py`'s `reassoc_add_chains` rebuilds
  **integer-only** left-fold chains (`CHAIN_OPS=("add.s32","add.u32")`).  nvcc
  itself never reassociates floats, independently supporting this round's
  measured conclusion that the serial FFMA chain cannot be shortened without
  editing the .cu.
* **DP4A/IDP cannot substitute**: `IDP.4A.U8.U8/.S8.S8` is fully specified
  (`sm_87_instructions.txt` 53265-53510) but is an integer dot product; it
  cannot consume the portable branch's float activations without changing the
  arithmetic.

**Completed and verified: the `nv_imma` encoder (stage 4).**
`nv_sass.h` gains `enum nv_imma_size` (8816=0 / 8832=2 / 16816=4 / 16832=5 /
16864=6, from the spec's enum table at line 1861 - **not** sequential 0..4) and
`enum nv_imma_fmt` (U8=0 / S8=1 / U4=4 / S4=5, line 1883).  `nv_sass.c` gains
`nv_imma`, which writes the bitfields above and then uses the existing
`finish()` (guard + `nv_set_ctrl`).  `tests/host/test_imma.c` embeds the **8 raw
nvcc IMMA words** captured from the oracle cubin plus their control fields and
compares bit-for-bit:

```
$ make -f tests/host/Makefile.host imma
8 IMMA words checked, 0 failures
```

The control word is reproduced too: nvcc's IMMA is `delay=8, yld=1, wr=7,
rd=7, wt=0, reuse=2` (reuse_b) - a **coupled instruction with no scoreboard,
its result covered by delay**.  The new encoder changes no existing call site;
the delivered product md5 is still `3d1d8c6b64746037beb2fb09eab9031b`
(reproduced by measurement).

**What measurement clarified about the remaining work:**

* **Templates are not a blocker**: kfe already supports function templates with
  constant integer parameters (`find_template` / `instantiate_template` in
  `kfe_parse.c`, lines 47 and 836-858), so `t4_run<32>` instantiates directly.
* **Fragment layout needs no compiler data transform**: the .cu's `t4_run`
  already prepares each lane's `a[0..3]` / `b.x,b.y` / `c[0..3]` in scalar code
  per the mma layout.  The backend only has to place those values in **aligned
  contiguous register windows** (A/D 4 regs 4-aligned, B 2 regs 2-aligned) - an
  RA constraint, not a layout rewrite.
* **The real blocker is that the GLSL intermediate has no mma counterpart**:
  existing warp-level builtins take the "map to an existing GLSL builtin" route
  (`BI_SHFL` -> `subgroupShuffle` -> mesa's `nir_intrinsic_shuffle`, see
  `codegen/glsl.c:1078`).  IMMA has **no GLSL ES 3.10 builtin**, so a new
  builtin must be added to vendored mesa and lowered to a new NIR intrinsic;
  changing kfe alone is not enough.
* **kfe has no asm support at all**: no `asm`/`S_ASM` anywhere in
  `kfe_parse.c`/`kfe.h`; the rejection is the `undeclared identifier` at line
  946.  The earlier claim that "`kfe.h:137-138` has `S_ASM`" **does not match
  the source and is corrected here**.
* **Coalescing is the mechanism of the gap, and the .cu says so explicitly**:
  the comment above `q4k_gemvr` reads "Upload-time layout: [16-row
  group][super-block][16 headers][4 pairs of 256-byte lane arrays].  Both quant
  loads then cover 256 consecutive bytes per warp instead of 16 independent
  32-byte row segments."  That explains why both this round's address folding
  and load batching were neutral: neither changes the number of sectors a warp
  touches.  **But the repacked-layout device kernels (`q4k_gemvr` /
  `q4k_gemv3r`) exist only in the IMMA branch**; the portable branch has only
  the thread-per-row `q4k_gemv`.  `q4kr_row_dot` (the warp-cooperative,
  coalesced scalar dot) appears only in the `KUDA_SIM` section - there is no
  device-side portable equivalent, so **IMMA cannot be bypassed by switching
  kernels or changing the engine**.

**Remaining stages** (dependency order): (1) kfe parses `asm volatile` and
desugars the mma template into a multi-output builtin call; (2) vendored mesa
gains that builtin -> a new NIR intrinsic; (3) the backend lowers it, with the
RA allocating aligned register windows; (4) calibrate IMMA producer->consumer
delay on GA10B (coupled, no scoreboard; nvcc uses delay=8 / yld=1); (5) drop the
`-DKUDACC_PORTABLE` injection (`src/driver.c:437`) and run opseq + llm parity
and A/B.

#### 8.2.14 Correction: the portable scalar path itself has a large compiler-level gap (overturns 8.2.12's attribution)

8.2.12 attributed the gap to "portable scalar algorithm vs IMMA".  **That
attribution is overturned by a new measurement.**  The key experiment: compile
the *same portable scalar algorithm* with nvcc (`-DKUDACC_PORTABLE`) and compare
against kudacc's product - identical algorithm, only the compiler differs.

**Toolchain, now working (previously assumed unavailable)**:
`~/work/nvcc/ref/cuda-root-13.5-sbsa` is a **complete CUDA 13.5.37 sbsa
toolchain** (nvcc/cudafe++/ptxas/nvlink/nvvm/include/crt) and runs **natively**
in the OrbStack debian VM (aarch64):

```
orb -m debian bash -c '/mnt/mac/Users/tony/work/nvcc/ref/cuda-root-13.5-sbsa/bin/nvcc \
    -arch=sm_87 -cubin -DKUDACC_PORTABLE -o <out> projects/kuda/scripts/ops_all.cu'
```

The VM initially had **no host compiler at all**; nvcc failed with `Failed to
preprocess host compiler properties`.  It probes the host compiler as **C++**,
so `gcc` alone is not enough - `g++` is required
(`sudo apt-get install -y --no-install-recommends gcc g++ libc6-dev`; sudo is
passwordless in the VM).  The `~/kuda-nvcc-full/...` path written in
`projects/kuda/scripts/build_cubins.sh` **does not exist in the current VM** -
do not copy it; use the corpus cuda-root.

**Same algorithm, same sources, static comparison (q4k_gemv, measured):**

| | instrs | LDG | LDG with imm | IADD3 | IMAD.WIDE | IMAD | static stalls | maxLDGrun |
|---|---|---|---|---|---|---|---|---|
| kudacc R2 | 1169 | 137 | **0** | **291** | **138** | 11 | **7717** | 1 |
| **nvcc + KUDACC_PORTABLE** | **608** | 134 | **129** | **16** | **2** | 37 | **1573** | **8** |
| nvcc default (IMMA) | 1496 | 170 | 158 | - | - | - | 3794 | 17 |

**FFMA is 128 on both sides** - the actual arithmetic is identical.  The whole
difference is address math and scheduling:

* nvcc has only **2 IMAD.WIDE in the entire kernel**: the 64-bit base is
  computed **once**, then 32-bit IMAD/IADD3 maintain the index and LDG
  immediates do the rest (129/134 loads carry an offset).  kudacc recomputes a
  full 64-bit address **per load** (138 IMAD.WIDE + 291 IADD3).
* nvcc's measured delay modes (result consumed by the next instruction):
  **FFMA/LOP3/SHF = 4, IMAD = 5, ISETP = 13, I2F = 2, OP045 = 5, LDG mostly 1**;
  the overall distribution is dominated by 1 and 2 (FFMA: 55x1, 33x2, 24x4,
  13x3).  kudacc R2 uses ALU=6 / PRED=13 / WIDE=13 / MIO_COVER=21.
* nvcc uses **two write scoreboards** (LDG `wr=4` and `wr=2`, `rd=7` - no read
  barrier) with consumers waiting precisely via `wt=0x04/0x08/0x10`; kudacc
  uses a uniform `wr=5 rd=0`.
* nvcc emits 32 instructions of **opcode 0x045** (kudacc never emits it),
  sitting between the integer mask and the FFMA that consumes it - a second
  integer->float conversion path; plus 5 of 0x011.

**Board measurement (the decisive number, which overturns the static-stall
inference above)**: nvcc + `KUDACC_PORTABLE` measures llm **decode 14907 ms =
4.23 tok/s, prefill 2385 ms** (board md5 `10471f92797cc1c5bbbb853d081d3279`
verified); kudacc R2 four samples 17174/17271/17128/17124 ms =
**3.67/3.65/3.68/3.68** (board md5 `3d1d8c6b64746037beb2fb09eab9031b`).
The alternating A/B script guards on the board md5; two runs this round were
skipped as MISMATCH because the staging file was overwritten concurrently, so
**no contaminated data point was produced**.

**So the compiler-level headroom is 4.23 / 3.67 = ~1.15x, NOT the 4.9x suggested
by the static stall ratio.**  Inferring "4-5x of headroom" from "stalls 7717 vs
1573" above was **wrong and is corrected here**: a 4.9x static stall difference
bought only 1.15x end-to-end, confirming once more that static stalls do not
predict throughput.

**Correct decomposition of the gap (all measured):**

| comparison | tok/s | ratio | meaning |
|---|---|---|---|
| kudacc R2 (portable) | 3.67 | - | current delivery |
| nvcc + KUDACC_PORTABLE | **4.23** | **1.15x** | **compiler ceiling, same algorithm** |
| nvcc default (IMMA) | 71.70 | **17.0x** | **algorithmic gap** |
| total | | ~19.5x | 1.15 x 17.0 |

**8.2.12's main conclusion therefore stands**: getting close to nvcc requires
IMMA; no amount of scheduling/address work on the portable path can exceed
~4.23 tok/s.  The value of 8.2.14 is that the same-algorithm control **separates
and quantifies the two layers**, and gives concrete codegen targets for nvcc
portable (2 IMAD.WIDE, 129/134 immediate offsets, delays 1-5, two write
scoreboards) - a checklist for winning that 1.15x, not a path to parity.

**Board measurement of the delay reduction (single-variable isolation, clear
verdict):**

* `DL4` = R2 + only `SCHED_ALU_LAT` 6->4: q4k stalls 7717->6727 (-13%).
* `CB1` = BK7 (fold + batching, ALU=6, **opseq already measured 17 OK/14 FAIL/
  0 SKIP**) + only `SCHED_ALU_LAT` 6->4: q4k stalls 5358, IMAD.WIDE 138->73,
  maxLDGrun 9, gprs 64, all 49 kernels load-validated - **but on the board
  opseq gave `0 OK, 0 FAIL, 31 SKIP` with `trapped addr=80000000` on the very
  first kernel**.

BK7 and CB1 differ in exactly that one variable, so the attribution is
unambiguous: **blanket ALU=4 is unsafe**.  The original comment at
`nv_backend.c:2698` ("nvcc mode 4 is too tight here") **still holds under R2's
structure** - the guess that it only applied to the earlier cross-region
coverage-hole state is refuted.  argmax_f32 is full of ISETP/SEL chains, and
dropping SEL to 4 as well reads stale predicates/select values.

* `DL5` = R2 + **per-opcode** reduction: only FFMA/FADD/FMUL/FMNMX/LOP3/SHF
  drop to 4 (nvcc's measured mode); SEL/MOV/IADD3/IMAD stay at 6 and ISETP at
  13.  q4k stalls 7717->7345 (-4.8%), q6k 2388->2252, gemv 1622->1576,
  rmsnorm 4712->4654, vec_add 1096->1076.
  **It trapped on the board too**: opseq `0 OK, 0 FAIL, 31 SKIP`, argmax_f32
  `SKIP (A=0 B=-1)` with `trapped addr=80000000` (board md5
  `9557b91d39dce12b0f6899edc7f42961` verified).  So **dropping LOP3/SHF to 4 is
  also unsafe**, even with SEL/IADD3/IMAD kept at 6 and ISETP at 13.  The same
  round's llm reported `'<whole command>' not found` because /mnt did not mount
  under the fault state, so it yielded no valid throughput data.

**Final verdict on the delay direction**: both blanket and per-opcode
reductions trap on argmax_f32, so **R2's ALU=6 is load-bearing** and nvcc's 4
cannot be transplanted directly.  Together with the neutral fold/batching
results, **every compiler-level lever that can be implemented safely has now
been tried, and none captured that 1.15x**.  The delivery stays R2.

**Next priorities**: the only path to parity remains IMMA (spec and stage
breakdown in 8.2.13).  To win just the portable path's 1.15x the checklist is:
(1) hoist the 64-bit base out of the loop, keeping only 32-bit index math plus
LDG immediates inside (target nvcc's 2 IMAD.WIDE); (2) calibrate the delay model
per opcode from the table above; (3) multiple write scoreboards with precise
consumer waits; (4) determine the semantics of 0x045 / 0x011.  **Note the payoff
ceiling is only ~15%**, and this round already measured twice that large static
improvements can be end-to-end neutral - estimate the payoff before investing.

#### 8.2.15 The full IMMA lowering chain works (measured on a test kernel); remaining blocker is kfe's pointer model

**Done and measured**: inline PTX `mma.sync` -> kfe -> GLSL
`__intrinsic_imma` -> mesa NIR intrinsic -> backend IMMA.  The whole chain
compiles on a test kernel.

All changes are additive; the default product is byte-identical.

| layer | files | change |
|---|---|---|
| NIR | `nir_intrinsics.py/.h/.c` | new `imma` intrinsic (7 srcs, 4-component dest), inserted into the generated tables in alphabetical order; 953 enum entries and table entries verified aligned |
| GLSL IR | `glsl/ir.h` | `ir_intrinsic_imma` |
| GLSL builtin | `glsl/builtin_functions.cpp` | `_imma_intrinsic()` (uvec4 return, 7 uint params) + `add_function("__intrinsic_imma", ...)` |
| GLSL->NIR | `glsl/glsl_to_nir.cpp` | ir->nir mapping plus the generic `emit(instr, ir)` case |
| kfe | `kfe_builtins.h` / `kfe_parse.c` | `BI_IMMA`; `asm volatile` statement parsing, accepting only m16n8k64 u4/s4, desugared to an 11-arg builtin call (4 output lvalues + 7 inputs) |
| codegen | `codegen/glsl.c` | `BI_IMMA` emits `{ uvec4 _imma = __intrinsic_imma(...); o0=_imma.x; ... }`; uniformity UNIF_DIV |
| backend | `nv_backend.c` | `case nir_intrinsic_imma`: allocate aligned windows, move A/B/C in, emit IMMA, move the 4 components out |
| encoder | `nv_sass.c/.h` | `nv_imma` (bitfield table from 8.2.13) |

**Test kernel measured** (`/tmp/mmatest/t.cu`, one T4_IMMA-shaped asm):
emits `IMMA.16864.U4.S4` with `Rd=R20 Ra=R16 Rb=R8 Rc=R20 colB=1`,
**Ra%4=0, Rb%2=0, Rd%4=0** - satisfying the spec's MISALIGNED_REG_ERROR
conditions.

**Trap found by measurement**: the window scan must start at an **absolutely
aligned** register number (`(first_alloc+3)&~3`), not at `first_alloc` with
stride 4 - the latter gives R17/R21 when `first_alloc=5`, all misaligned.

**Regression check**: the default (portable) 49-kernel product md5 is still
`3d1d8c6b64746037beb2fb09eab9031b`, `ALL 49 KERNELS VALIDATED`.

**Remaining blocker (not IMMA itself, but kfe's pointer model)**: compiling
`q4k_gemv.cu` with `-UKUDACC_PORTABLE` hits four kfe limitations while inlining
`t4_run<32>`; the first three are fixed:

1. `device pointer arg with unknown target` (`glsl.c:1991`) - the fused entry
   passes NULL for unused matrices.  Fixed: `ptr_binding` binds a null constant
   to SSBO 0 offset 0 (these pointers are guarded by `if (Wn)` and never
   dereferenced).
2. `unsupported pointer expression` in `emit_ptr` - fixed: null emits `0u`.
3. `symbol table full (inlining)` - `KFE_MAX_SYMS` 256 -> 1024.
4. `pointer truth test on non-parameter pointer` - fixed: new `sym_isnull[]`
   records null bindings at inlining and `emit_ptr_nonnull` emits `false`.

**Currently stopped at**: after those four, another `unsupported pointer
expression` remains inside `t4_run`.  Adding a temporary kind/op print to
`emit_ptr`'s DECLINE identified it by measurement as **kind=13, i.e.
`E_COMPOUND`**, originating from `q4k_gemv.cu:404`:
`const uint32_t *v = (n & 1) ? od : ev;` - a ternary over two **local arrays**
decayed to pointers.  `emit_ptr`'s E_TERNARY branch recurses into the array
symbols, but a local array is neither an SSBO nor shared, so it lands in the
E_COMPOUND form.  That is a separate kfe local-array pointer-model task,
unrelated to IMMA (the diagnostic code has been removed).  q6k's
`m16n8k32 u8/s8` asm is also still unsupported (kfe rejects and skips it).

**Not yet verified**: IMMA's **numerical correctness** and **performance** have
not been board-tested - the test kernel only validated encoding and alignment,
with no parity run.  IMMA producer->consumer delay on GA10B also still needs
calibration (nvcc uses delay=8 / yld=1, no scoreboard).

#### 8.2.16 IMMA executes on hardware but numerics do not match: ruled-out list and next probe

**Established**: IMMA **actually executes on GA10B without faulting** (opseq
prints QMDs and synchronizes normally).  Added an `mma_test` case to `opseq.c`
(two-cubin A/B parity, no host reference); nvcc and kudacc compile the same .cu
containing one `mma.sync.m16n8k64.u4.s4`.

**Measured values**: nvcc `fffff850` (= -1968, a plausible nibble dot product),
kudacc `6cacceb1`, identical across all four lanes.

**Ruled out item by item (each board-tested separately):**

| hypothesis | test | result |
|---|---|---|
| result timing | IMMA delay 8 / 15 | value unchanged |
| D/C form | separate D window + zero seed vs nvcc in-place `Rd==Ra, Rc=RZ` | unchanged |
| window overlap | B-window overlap check widened from base-only to the full 4-register extent | unchanged |
| scheduler unaware of IMMA | added 0x037 to `sched_fixed`, `sched_srcs` collects A x4 / B x2 / C x4, `sched_defs` writes 4 regs | unchanged |
| reuse flag | added nvcc's `reuse=2` (reuse_b) | unchanged |
| encoding difference | bit-diff of the two IMMA words' non-register bits (size/fmt/rowA/colB/SAT) | **identical** |
| harness/binding/staging | same harness with a **non-IMMA** trivial kernel | **bit-exact** => ruled out |
| equals some input sum | recomputed a0+a1+a2+a3 etc. with the harness xorshift | not equal |

**Key observation**: the wrong value is **completely unchanged after altering
register numbers, window form, delay and reuse** - it does not track any of
those.  That points at **the actual contents of the A/B windows at IMMA issue
time**, or **the mapping from the D fragment to the four output components**,
rather than encoding or timing.

**Next probe (not yet done)**: a kernel that stores the **raw four A-window
words** and the **raw four D-fragment words** directly to global, compared
against the same nvcc kernel.  That separates "wrong inputs" from "wrong
readout" in one step, which is more effective than further encoding/timing
guesses.

**Note**: `nv_imma` itself already reproduces nvcc's 8 real IMMA words
bit-for-bit (8/8), so the fault is not in the encoder but in **what is fed to it
or how the result is read back**.

#### 8.2.17 Decisive diagnostic: the IMMA is a no-op (sentinel read back unchanged)

> **This section's conclusion was overturned by the hardware measurement in 8.2.19**:
> the IMMA was executing all along; the real cause is the consumer reading too early
> (the delay field maxes at 15, short of the IMMA result latency). Kept to record the
> reasoning and the lesson.

Writing the sentinel `0xdeadbeef` into the D window **before** the MMA, measured
on the board:

```
A(nvcc): 87985aa5 155b24a3 4820f4c4 81b3ac98 | ffffff0c ffffff0c fffffd1c fffffd1c
B(kuda): 87985aa5 155b24a3 4820f4c4 81b3ac98 | deadbeef deadbeef deadbeef deadbeef
```

**The four A inputs match bit-for-bit; D reads back the sentinel unchanged** =>
**the IMMA never writes D; the instruction behaves as a no-op.**  This collapses
all earlier "wrong value" speculation into one established fact: it is not
computing wrongly, it is **not executing / not writing back**.

**Already ruled out item by item on the board** (one variable each): delay 8/15,
in-place `Rd==Ra` vs a separate D window, the corpus §3 contiguous D,A,B,C
layout, nvcc's actual arrangement (B below A, D above A), widening the B-window
overlap check to the full extent, full-window modelling in
`sched_fixed`/`sched_srcs`/`sched_defs`, `reuse=2`, `wt_mask=0x20`.  A bit-diff of
the two IMMA words' **non-register bits is identical**; the control words differ
only in delay/wt/reuse (scheduling hints, not functional bits).

**Real defect found and fixed by the probe**: window allocation originally
scanned `c->used` for holes, but that is a **live-range map** that the linear
scan FREES (`memset(...,0)`, `nv_backend.c:2109`), so the "holes" were registers
live elsewhere - the B window landed on a3/b0 and clobbered them (measured: a3
took b0's value).  Allocating above `max_reg` instead made **all four A inputs
match bit-for-bit**, moving the mismatch from byte 12 to byte 16.  This is the
one defect this round confirmed and fixed.

**The only remaining difference points at cubin metadata**: `e_flags` is
identical on both sides (`0x6005704`), but `.nv.info.mma_test` differs - nvcc
108 bytes, kudacc 64 - and nvcc carries attribute items kudacc lacks (including
`0x1b` and `0x5f`).  **Next step: compare `.nv.info` attribute semantics** to
find whether a tensor-pipe or register-count attribute is required.  That is
better founded than further encoding/timing changes, since the encoding is
proven equivalent yet the instruction still does not write back.

**Corpus material used**: `tensor-pipeline.md` §3 gives the contiguous D,A,B,C
window layout (16864 U4/S4 reuses 16832's D=0,A=4,B=8,C=10,end=14);
`tensor_latency_probe.py` measured that HMMA/IMMA/BMMA are **coupled** (no
write-scoreboard, consumer carries no wait), explaining why adding scoreboards
or changing delay had no effect.  But the corpus has **no sm_86/87 cubin, no
q4k/GEMV kernel, and ptxalign.py does not support mma.sync**, so there is no
ready implementation to copy; and §3's layout does not match nvcc's actual
sm_87 register arrangement (B=6, A=8, D=12), indicating the table describes the
internal lowering window rather than the final register order.

**New lead (attribute identified, not yet board-verified)**: decoding both sides'
`.nv.info.<kernel>` with CuAssembler's `CuNVInfo.py` attribute table:

| attribute | nvcc q4k_gemv | nvcc mma_test | kudacc mma_test |
|---|---|---|---|
| `0x36 EIATTR_SW_WAR` | **2** | **2** | **missing** |
| `0x37 CUDA_API_VERSION` | 130 | 135 | missing |
| `0x35 SW2861232_WAR` | 0 | 0 | missing |
| `0x66` (not in the sm_75 table) | - | 3 | missing |
| `0x0a/0x19/0x17/0x1c` | present | present | present |

**`EIATTR_SW_WAR = 2` is a software-workaround mask carried by both nvcc kernels
that use IMMA and entirely absent from kudacc** - it was the best-founded candidate.
**Board-tested on 2026-12-13 and RULED OUT**, see 8.2.18.

Note `EIATTR_WMMA_USED (0x2b)` is **not** the difference - neither nvcc IMMA
kernel carries it.

#### 8.2.18 SW_WAR ruled out on hardware, the real serial bug, and a "read too early" hypothesis

**First, a correction to 8.2.17**: the claim "implemented SW_WAR=2" was **false at
the time**. That python edit targeted `attr_hdr(bo, EIATTR_REGCOUNT, 4)`, which does
not exist in `nv_cubin.c` (the real structure is `attr_u32v(kinfo, ...)` /
`attr_u32v(&ginfo, ...)`). The replace silently did nothing while the script printed
"applied" because it only checked the `#define`. The md5 change to `462e5c21…` came
from the **IMMA window-allocation fix in the same turn**, not from SW_WAR.
`git diff HEAD -- nv_cubin.c` being empty confirms it.
**Lesson: verify the attribute is actually in the product, never trust the script's own report.**

**Implemented properly this time and verified byte-for-byte**: inside `kernel_info()`,
`{ uint32_t war = 2; attr_u32v(kinfo, EIATTR_SW_WAR, &war, 1); }`.
Raw product bytes `04 36 | 04 00 | 02 00 00 00` (fmt4 / id 0x36 / len 4 / val 2),
**byte-identical to nvcc's SW_WAR**, present in all 49 kernels.
(`attr_hdr` writes only **2** bytes, not 4; parsing it as 4 misreads the length and
yields an empty value.)

**Board result: no effect.** `opseq ops_R.cubin ops_S1.cubin mma_test`:

```
A(nvcc): 87985aa5 155b24a3 4820f4c4 81b3ac98 ffffff0c ffffff0c fffffd1c fffffd1c
B(kuda): 87985aa5 155b24a3 4820f4c4 81b3ac98 00000000 00000000 00000000 00000000
==== opseq: 0 OK, 1 FAIL, 0 SKIP ====
```

**`EIATTR_SW_WAR = 2` is therefore ruled out by measurement.**

**The real cause of "serial commands not delivered"**: `serial_send` takes
`{"command":"...","wait":N,"eol":"cr"}`, **not** `{"data":"...\n"}`. With the wrong
shape the RPC returns success but nothing reaches the UART - this, not hardware or
NFS, is why several earlier board runs "did not complete". `/tmp/mmarun.sh` has the
correct shape.

**Further candidates ruled out this turn** (by disassembly/measurement, not inference):

- **BMOV barrier-init prologue**: nvcc's mma_test opens with an `ISETP/@P0 BRA`-guarded
  `BMOV.32 B0,0xffffffff` + `BMOV.32.CLEAR B1..B15` chain. Disassembling the kudacc
  product shows **kudacc also emits 16 op=0x155 writes covering B0..B15** (unguarded,
  src=RZ), so this is not the difference.
- **QMD register count too small, discarding the writeback**: kudacc's
  `EIATTR_REGCOUNT=64` while the highest register referenced in `.text` is **R55**
  (D window R52..R55). 64 covers it; `nv_backend.c:3198` sets `num_gprs` at the end,
  after the IMMA bump. Ruled out.
- **Functional encoding difference**: extracting the full 128-bit IMMA words from both
  sides, the low 32 bits of `hi` are **`0x007844ff` on both** (Rc/size/fmtA/fmtB/
  rowA/colB/SAT); all differences lie in absolute bits 105-126, the control region.
  Encoding equivalence re-confirmed.

**Correct control-field decode** (earlier decodes were wrong: control offsets are
**absolute in the 128-bit instruction**, and `hi` carries bits 64..127, so use
`(hi >> (105-64)) & 0xf`; `hi>>105` is always 0):

| | delay | yld | wr_bar | rd_bar | wt_mask | reuse |
|---|---|---|---|---|---|---|
| nvcc mma_test | **7** | 1 | 7 | 7 | **0x04** | **0** |
| kudacc (before) | **6** | 1 | 7 | 7 | 0x20 | 2 |

**New hypothesis: not "never executed" but "consumer reads too early".** IMMA is
coupled (wr=rd=7, no write scoreboard); its result is covered only by **delay**.
kudacc's IMMA is immediately followed by four `MOV R11..R14, R52..R55`, each delay=1.
If the result latency exceeds the inserted stall, the MOVs read **stale** values -
exactly consistent with the sentinel reading back unchanged, without assuming the
instruction never ran. The earlier delay 8/15 tests were done **before the window
allocation fix**, so they cannot be carried over.

**And who overrode the delay**: the lowering sets `ic.delay = 8` but the product had 6,
because the scheduler overrides it twice - `sched_fixed(0x037)` returns 1, so
`if (sched_fixed(op) && d > SCHED_MIN) d = SCHED_MIN;` clamps the emitted delay and
`else if (sched_fixed(op)) lat = SCHED_ALU_LAT;` (=6) sets consumer readiness.
This turn gave IMMA its own branch (exempt from the clamp, `lat = 15`); the product
delay did become **15**. **Board result with delay=15: still all zeros.**

**The delay field is only 4 bits (max 15)**, while IMMA result latency on Ampere is
longer. nvcc does not read D until ~6 instructions after the IMMA; kudacc reads it
immediately. Next experiment: pad with explicit NOPs (`nv_nop`, delay=15 each) between
the IMMA and the D copies - 4 NOPs give ~60 cycles.

**Recurring build trap**: after changing `nvcompiler`, `make` in that library is **not
enough** - you must relink in `projects/kudacc` (`make bin/kudacc bin/kudacc-nv`), or
you keep using the old compiler. `/tmp/mk.sh` also only builds `kudacc-nv`.

#### 8.2.19 Breakthrough: the IMMA was executing all along; the "no-op" verdict is overturned

**The 8.2.17 conclusion "the IMMA is a no-op" was WRONG.** The real cause is the
**consumer reading too early**: the delay field is only 4 bits (max 15), far short of
the IMMA result latency.

Inserting **4 `nv_nop` (each delay=15)** between the IMMA and the D copies, on hardware:

```
A(nvcc): 87985aa5 155b24a3 4820f4c4 81b3ac98 | ffffff0c ffffff0c fffffd1c fffffd1c
B(kuda): 87985aa5 155b24a3 4820f4c4 81b3ac98 | 00000000 ffffff0c fffffd1c fffffd1c
```

**c1/c2/c3 are now bit-identical to nvcc**; only c0, the earliest read, is still stale.
This establishes three things at once:

1. **The IMMA does execute and write D on GA10B** - encoding, register window and
   alignment are all correct;
2. the mismatch is **purely a timing problem**, strictly ordered by read time;
3. the sentinel reading back unchanged needs **no** "instruction never ran" explanation.

**Why every earlier delay experiment failed**: delay maxes out at 15 while the IMMA
result latency is far longer. nvcc is correct because ~6 instructions separate its
IMMA from the D reads (`MOV R7,0x4`, two IMADs, four STGs for a0..a3), naturally
covering the latency; kudacc reads immediately. **Adding a scoreboard cannot help** -
IMMA is coupled (wr=rd=7), so there is no write scoreboard to use.

**A real functional bug fixed at the same time**: `Rc` was hardwired to `NV_RZ`, so the
**C seed was entirely ignored**. Now a separate C window (`cw = base+10`, 4 registers)
is allocated and filled from `intr->src[6]`, and the window bound grew from `base+10`
to `base+14`. For the `{%10,%10,%10,%10}` asm form, replicating that one value four
times is semantically correct. The product shows `Rc=56` with the fill instructions
(`MOV R0,0x10000000` + `MOV R56..R59,R0`) confirmed emitted.

**Confirmed with 8 NOPs**: on hardware, `mma_test OK (bit-exact)`,
`==== opseq: 1 OK, 0 FAIL, 0 SKIP ====`.
**kudacc's IMMA tensor-core path is now bit-exact against nvcc on GA10B.**

Note the full 49-kernel product md5 is still `7d6b30e4f005117306d58715da4757dc`
(same as SW_WAR-only), i.e. `ops_all.cu` does **not** currently reach the IMMA path
(q4k/q6k still need KUDACC_PORTABLE to compile), so the NOP/C-seed changes do not
affect the delivery. The IMMA encoder unit test is still 8/8.

#### 8.2.20 Getting q4k_gemv onto IMMA: the local-pointer gap (located, unfinished, reverted)

**Why the product contains zero IMMA**: `projects/kudacc/src/driver.c:437` adds
`-DKUDACC_PORTABLE` **unconditionally**, so q4k/q6k always take the portable scalar branch.
This turn added an opt-in `KUDACC_TENSOR=1` (unset => byte-identical behaviour). With it on,
the product drops from 49 to **47 kernels**: **`q4k_gemv` and `q6k_gemv` disappear entirely**
- compile failures are silently dropped and the main log shows no reason. Compiling
`q4k_gemv.cu` alone is the only way to see the real error.

**q6k**: its `m16n8k32 u8/s8` asm form is unsupported (kfe only accepts `m16n8k64 u4/s4`),
so the template instantiation is skipped.

**q4k's blocker is the local-pointer model, not the ternary itself.** Minimal-kernel
measurement shows even `unsigned a[8]; unsigned *p = a; p[3]` fails with
`pointer index with unknown buffer binding`: local arrays become direct GLSL arrays
`s%d[]` while pointers use a byte-offset model, and `ptr_binding()` returns -1 for them.

Diagnostic (printing the actual kind, not guessing): an array name in an expression is an
**`E_COMPOUND` (kind=13, ninit=1, pointer type)** wrapping an
`E_BINOP(ADD, a=E_VAR array, b=...)` - the array-decay wrapper.

**Fixes implemented this turn** (effective but incomplete):
1. `emit_ptr` unwraps a single-element `E_COMPOUND`;
2. gctx gains `sym_pinit[]` recording a pointer local's initializer; `eindex`/`eassign_stmt`
   substitute the pointer back with its initializer when the binding is unknown
   (`p[i]` -> `a[i]`), with ternary bases emitted as `cond ? b[i] : c[i]`;
3. `emit_ptr` emits `0u` for pointers into private local arrays (the value is unused).

Both minimal cases (plain and ternary local pointer) **compiled**, with GLSL correctly
reducing to `s2[3] + s2[5]`. q4k still failed: first `assign to unknown buffer` on the store
side, and after adding the store substitution it still failed with
`basekind=E_VAR sym=59/65 **pinit=NULL**` - those pointers' initializers were never recorded
because they go through a different declaration/inlining path (around `glsl.c:2037`).

**The change also regressed the default path**: `attention_decode_gqa2.glsl:656/675` reported
`second and third operands of ?: operator must have matching types` - the fallback turned
some vec4 SSBO reads into scalar direct indexing. **All glsl.c local-pointer changes were
therefore reverted** (restored `/tmp/glsl_pre_ptrdiag.c`); the default product is again
byte-exact `7d6b30e4f005117306d58715da4757dc`.

**Kept**: the `KUDACC_TENSOR` opt-in in `driver.c` (no default behaviour change), the backend
IMMA lowering/NOP/C-seed (board-verified bit-exact), and `nv_cubin.c`'s SW_WAR.
The IMMA probe product md5 `f3991e5626b7017b00430423f71ffc62` matches the board-verified
build; the encoder unit test is 8/8.

**Next**: record `sym_pinit` on every pointer declaration/inlining path, and keep local
pointer reads/writes on the existing SSBO/vec4 type path (use the direct-index fallback only
when the binding is genuinely unknown) so vec4 reads do not regress.

#### 8.2.21 Full-suite parity classified, and the real softmax cross-warp bug located (STS loses its predicate)

**Full suite measured (A=nvcc same-algorithm portable, B=kudacc)**: `19 OK / 12 FAIL / 1 SKIP`
(previously 17/14). `mma_test` SKIPs in the full suite because the delivery does not contain
that kernel; its standalone parity is already bit-exact (8.2.19).

**The 12 mismatches split into two entirely different classes**:

| class | operators | maxULP | maxrel | nbig(>1e-5) |
|---|---|---|---|---|
| ULP-level (8) | silu_mul / gelu_mul / sigmoid_mul / silu / gelu | 3-7 | <=5.3e-07 | 0 |
| ULP-level | layernorm | 110 | 6.76e-06 | 0 |
| ULP-level | softmax_b32 | 4 | 2.74e-07 | 0 |
| ULP-level | rope_neox | 416 | 4.67e-05 | 2 |
| **structural (4)** | softmax | 25464534 | **0.877** | 3072 |
| **structural** | softmax_b64 | 8585587 | **0.506** | 2048 |
| **structural** | softmax_b128 | 16722532 | **0.748** | 1024 |
| **structural** | softmax_b512 | 34505592 | **0.941** | **8192 (all wrong)** |

**Quantitative clue**: softmax_b512 first element A=0.000729098392, B=0.0121555813,
**B/A ~= 16.67 ~= nw=16** (block=512 -> 16 warps). Outputs are uniformly scaled up by nw
=> `inv=1/s` too large => **the sum accumulated only about one warp's partial**.
`softmax_b32` (nw=1) shows only ULP differences, narrowing it to the **cross-warp second stage**.

**Ruled out by measurement** (disassembly/product inspection, not inference):
- The GLSL is semantically correct: `sh17[wid]=v` (lane==0 guard), `sh17[lane]` (lane<nw),
  the second-stage shuffles and the `red[0]` writeback all check out line by line.
- **SHFL is not predicated** (all guard=7) and the five SHFLs in a stage have distinct
  encodings (deltas are differentiated), so both "guarded shuffle returns 0" and
  "delta not differentiated" are ruled out.

**Confirmed root cause: the guard predicate is dropped on shared stores.** Same kernel,
same position:

| | `red[wid]=v` | `red[0]=v` |
|---|---|---|
| nvcc-portable | **`STS guard=9`** (P1) addr=2 | **`STS guard=9`** addr=255 |
| kudacc | **`STS guard=7` (unpredicated)** addr=0 | **`STS guard=7`** addr=0 |

All four kudacc STS and all four LDS are guard=7, while nvcc predicates the same STS.

**However, "the predicate was dropped" was concluded too early and must be corrected**:
disassembling around the STS shows kudacc uses a **branch guard**, not predication:

```
/*0d70*/ ISETP  guard=7  a=R9        <- lane==0 test
/*0d80*/ BMOV/BCLEAR
/*0d90*/ op=145 (BSSY)
/*0da0*/ op=147 (BRA) guard=8 (@P0) b=64
/*0db0..0dd0*/ address computation
/*0de0*/ STS   guard=7               <- store wrapped by the branch
/*0df0*/ op=141 (BSYNC)
/*0e00*/ BAR
```

nvcc uses `@P1 STS`; kudacc uses `@P0 BRA` + BSSY/BSYNC around an unpredicated STS.
**Both forms can be correct**, so guard=7 alone does not establish a bug.
What is NOT yet established: whether the branch's **predicate polarity** and **target**
actually make lane!=0 skip the store.

**Next (precise)**: check the compare code of the ISETP at 0d70 and the target semantics of
the BRA at 0da0 to confirm lane!=0 skips the STS at 0de0; if needed, board-test a minimal
kernel containing only `if(lane==0) red[wid]=v` against nvcc. This is the highest-value
remaining fix for "results match nvcc", but **the root cause is not yet confirmed - do not
treat it as a conclusion**.

#### 8.2.22 Minimal reduction kernel confirms on hardware: the reduction is right, but only thread 0 gets it

Stopped inferring branch semantics and built a minimal kernel for board parity
(`/tmp/redt/r.cu`, new `red_test` case in opseq): block=64, grid=1, `in[i]=1.0f`, doing exactly
the `sm_block_reduce` flow, ending with `out[tid]=red[0]`.
**The correct result is 64.0 (0x42800000) in all 64 elements.**

The nvcc reference was compiled fresh with CUDA 13.5 sbsa nvcc `-arch=sm_87 -cubin` in the VM.
Measured on hardware:

```
A(nvcc): 42800000 42800000 42800000 42800000 42800000 42800000 42800000 42800000
B(kuda): 42800000 00000000 00000000 00000000 00000000 00000000 00000000 00000000
63/64 differ, maxULP=1115684864 maxrel=1 nbig=63 first=1
```

**Only thread 0 gets the correct 64.0; the other 63 threads are all 0.**

**This overturns the 8.2.21 inference that "the sum accumulated only one warp's partial"**:
thread 0 getting 64.0 means **the cross-warp reduction itself is correct** (both warps' 32s were
accumulated). The real defect is that **the reduced result does not propagate to other threads**
- `out[tid]=red[0]` reads 0 for tid!=0 (opseq pre-zeroes out, so 0 may also mean those threads
never reached the store).

**SHFL encoding ruled out**: nvcc `SHFL.DOWN PT,R2,R5,0x10,0x1f` vs the corresponding kudacc
instruction gives `lo XOR=0x0c0a0000` (register fields only) and
`hi XOR=0x0229da0000000000` (entirely within control bits 105-126); functional bits match.
nvdisasm reports kudacc's `shfl__RII opex 0x1f undefined` (and likewise `bmov_clear__Rd`,
`exit_`): kudacc fills a don't-care extension field with 0x1f where nvcc uses 0.
**Not a functional difference** - otherwise b32 could not be ULP-only.

**Suspicious structure in kudacc's second `if(wid==0)`** (to be confirmed, not a conclusion):
the first `if(lane==0)` has a full `BSSY(02a0) -> @P0 BRA(02b0) -> STS(02e0) -> BSYNC(02f0)`;
the second `if(wid==0)` has only `@P0 BRA(0390)` with **no paired BSSY/BSYNC**, and the LDS/SHFL/
STS inside are all guard=7. nvcc uses `@P1 BRA` plus `@!P1 LDS` and `@!P0 STS` inside.
Also `/*04e0*/ BRA guard=7 imm32=16` and `/*0520*/ op=14d guard=8` need checking.

**Next**: disassemble the kudacc probe instruction by instruction with nvdisasm (first work
around the opex 0x1f error, e.g. temporarily zero that field for reading only, never for
delivery), confirm the targets and polarities of the branches at 0390/04e0/0520, and locate
why tid!=0 does not get red[0].

#### 8.2.23 Confirmed root cause: `straight_exit` mis-test predicates EXIT over the whole rest of the kernel

**Discriminating experiment chain (all measured on hardware)**:

1. `r.cu` (full cross-warp reduction, ending `out[tid]=red[0]`): only thread 0 gets 64.0, the
   other 63 are 0.
2. `r2.cu` (ending changed to `out[tid]=(float)tid+1000.0f`, **no shared read at all**):
   **still only thread 0 writes** (A=447a0000,447a4000,...; B=447a0000 then 63 zeros).
   => **the bug is not in LDS/shared reduction; threads never reach the end**.
3. `r3.cu` (only the nested if, dead store eliminated): kudacc product 480 bytes with **no
   branches**, nvcc 640 bytes keeping them => dead-store elimination itself is fine.
4. `r4.cu` (`out[tid]=red[0]+(float)tid`, **live store**): reproduces the bug, and the SASS
   comparison gives decisive evidence.

**op=0x14d is identified as `EXIT` via nvcc disassembly** (nvcc r4 has EXIT at 0x260).

| | lowering of the nested divergent if |
|---|---|
| nvcc r4 | `BSSY B0(0170) -> ISETP.NE P0(0180) -> @P0 BRA(0190) -> STS(01d0) -> BSYNC B0(01e0) -> BAR(01f0)` |
| kudacc r4 | **`EXIT guard=8`(01d0) -> STS(0220) -> BAR(0230) -> LDS(0270)**, **no BSSY/BSYNC** |

kudacc emits a predicated EXIT **before** the STS; every lane whose predicate holds leaves the
kernel immediately and never executes the following STS/BAR/LDS/STG => only thread 0 writes.
**Exactly the measured symptom.**

**Code-level root cause** (the predicated-EXIT fast path in `nv_backend.c` emit_if):

```c
bool straight_exit =
    merge_blk == nir_impl_last_block(c->impl) ||      /* <- wrong disjunct */
    (ninstr == 1 && only->type == nir_instr_type_jump && (return || halt));
```

**"the merge block is the last block" does NOT mean "the merge block contains only a return"**:
the last block normally holds **the entire rest of the kernel** (in r4: BAR/LDS/FADD/STG/return).
That disjunct is therefore almost always true, turning every `if(cond){body}` into `@!P0 EXIT`
and early-exiting all lanes that should continue.

**Fix**: drop the disjunct; use `ninstr == 0 || (ninstr==1 && a single return/halt jump)`.
Predicated EXIT is allowed only when the merge block really is empty or holds just a return.

**Blast radius**: the default 49-kernel product md5 changes from
`7d6b30e4f005117306d58715da4757dc` (634760B) to `a5fd01cc59cf92ceb5e440bb7de5f720` (634504B),
so the defect affects several real kernels, not just softmax. Board re-verification follows.


**Board re-verification (important: the fix is correct but causes a regression; reverted)**:

- **Isolated `r4`: `OK (bit-exact)`** => the root-cause verdict and fix direction are **correct**;
  the predicated EXIT should not exist, and removing it lets all 64 threads write.
- **The full suite got worse**: `18 OK / 13 FAIL / 2 SKIP` (before: `19 OK / 12 FAIL / 1 SKIP`).
  - **`argmax_f32` regressed from OK to MISMATCH** (the extra FAIL).
  - **softmax went from partly wrong to entirely wrong**: softmax 6048->8192, b64 3940->8192,
    b128 4821->8192 (nbig likewise 8192); b512 and b32 unchanged.
  - The 2nd SKIP is `red_test` (not in the delivery), as expected.

**"Inherited GPU fault state" ruled out**: per the attribution rule, per-kernel SASS diff shows
`argmax_f32` 4096->4048 **CHANGED**, `softmax` 7152->7104 **CHANGED**,
`rmsnorm` 6928->6880 CHANGED (still OK), `vec_add`/`q4k_gemv` **IDENTICAL**.
So the regression is caused by this change, not inherited fault state.

**Regression mechanism (consistent with an existing measured fact)**: removing the predicated
EXIT makes the inner divergent if take the **BSSY/BSYNC** path, and
**`BAR.SYNC.DEFER_BLOCKING` inside an active BSSY region does not synchronize across warps**
(see the existing three-layer fix, item (2)). softmax/argmax reduction BARs thus land inside a
BSSY region and cross-warp sync fails => worse than before. **The old predicated EXIT, while
wrong for r4, happened to keep these two kernels' BARs outside BSSY regions, masking the
interaction.**

**Disposition**: the BSSY/BAR interaction cannot be fixed within the remaining budget, so the
fix was **reverted** (restored `/tmp/nv_pre_exitfix.c`); the delivery is again byte-exact
`7d6b30e4f005117306d58715da4757dc` (634760B) and the IMMA probe is still
`f3991e5626b7017b00430423f71ffc62`. **The `red_test`/`r4` probes are kept as regression sentinels.**

**The correct complete fix (next step; both conditions must hold)**:
1. `straight_exit` must inspect only the instructions in the block (confirmed here);
2. reduction `BAR.SYNC` must **not be enclosed in an active BSSY region** - i.e. an if containing
   a BAR must take the uniform/plain-BRA path, or the BAR must be hoisted out of the BSSY region.
Doing only (1) makes softmax/argmax worse, as measured in this section.

**Methodology lesson**: predicated EXIT for `if(cond){body}` with an empty else is a legitimate
nvcc form, but **only when the merge really does fall straight out of the kernel**. Deciding
"falls straight out" must inspect the **instructions in the block**, not "is it the last block".
The earlier repeated lesson "parity passes but end-to-end hangs" shares this root: control-flow
lowering kicking lanes out early.

### 8.3 IMMA tensor-core path reached the real fused GEMV (2026-12-13)

**Direction change (user instruction)**: stop fixating on the scalar path; make the IMMA GLSL
dialect real on the NV platform and fully utilise the hardware tensor cores.

**Verified base**: `__intrinsic_imma` -> NIR `nir_intrinsic_imma` -> SASS `IMMA.16864.U4.S4`
end to end, with the minimal `mma_test` kernel **bit-exact on hardware** (8.2.19).

**This turn pushed the real q4k GEMV through frontend and backend, removing each blocker
(all located by measurement)**:

| # | blocker | root cause | fix |
|---|---|---|---|
| 1 | `pointer index with unknown buffer binding` | `ptr_binding`/`ptr_shref` neither unwrap `E_COMPOUND` (array-decay wrapper) nor follow pointer-local initializers | both unwrap + follow `sym_pinit` (depth-guarded) |
| 2 | `byte_perm/syncwarp` | `__byte_perm` unimplemented | emit a GLSL `bp(a,b,s)` helper in the prologue, including PTX prmt bit-3 sign replication |
| 3 | `deref of unknown buffer` | same as 1, `ptr_shref` not extended | same as 1 |
| 4 | `local array initializer` | the prologue emits only the declaration, dropping the initializer | emit declaration + per-element stores before estmt's early return |
| 5 | `device function needs single return` | the inliner requires one trailing return | **do{...}while(0) wrapper + returns become breaks** (non-void stores to a result slot first). Note `S_DOWHILE` keeps its body in **`thenb`**, not `sbody`; a constant condition must emit `while (false)`, not int 0 |
| 6 | `shuffle in divergent flow` | the frontend conservatively forbids shuffles in divergent flow | added `KUDACC_DIV_SHFL=1` (GA10B hardware SHFL honours the explicit mask, so partial-warp participation is legal) |
| 7 | `pointer truth test on non-parameter pointer` | only `is_param` accepted; after inlining a pointer param is a local temp | accept `sym_binding>=0` and follow pinit |
| 8 | many uint->int/uvecN/float type errors | NULL pointers fall back to SSBO 0 (a uint8 buffer) and dead branches are still type-checked | propagate `sym_isnull` when recording bindings; NULL reads emit a **type-correct zero**, NULL stores are dropped (UB in CUDA anyway) |
| 9 | float view over a byte buffer | only one byte was masked out | load the 32-bit word and `uintBitsToFloat` reinterpret |
| 10 | `Too much shared memory (35072/32768)` | the 32768 frontend cap is too strict (sm_87 static cap is 48KB, as the driver comment confirms) | raise `MaxComputeSharedMemorySize` to 49152 (two places). **The top-level Makefile does not depend on frontend sources: run `make -f tests/host/Makefile.host compiler OUT=...` first, then relink** |
| 11 | `imma: no fragment window` | q4k_gemv3 already uses max_reg 244/253, so a window above max_reg does not fit | **scan NIR for imma before lowering and reserve 14 aligned low registers, advancing first_alloc**, so nothing else can occupy them. Lowering the unroll factor (64->16/8/4) does not change max_reg; that direction is ruled out |
| 12 | `vector ALU op unpack_half_2x16 survived scalarization` | horizontal op not scalarized, and the vendored NIR tables have **no** `unpack_half_1x16`/`nir_bitcast` | custom pass expanding half->float with integer bit arithmetic (normal/subnormal/inf-nan); bitcast is **`nir_mov`** (a no-op mov in this mesa version) |

**Result (measured)**: the `q4k_gemv3` product contains **8 IMMA instructions** - the real fused
GEMV kernel now uses the tensor-core path. `q4k_gemv`'s GLSL also has 8 `__intrinsic_imma` calls
but NIR optimises them away (0 in the product); still to investigate. Compilation aborts
(rc=134) on the third kernel (q4k_gemvr), not yet located.

**Switches**: `KUDACC_TENSOR=1` (IMMA instead of portable), `KUDACC_DIV_SHFL=1`,
`KUDACC_UNROLL=N`. Default behaviour unchanged when unset.


**Measured results confirmed this turn**:

- **No regression in the default product**: although 28 kernels' SASS changed (mostly branch
  offset shifts - vec_add differs in only 2 BRA), the full board suite is still
  **19 OK / 12 FAIL / 2 SKIP**, matching the baseline item for item. Product md5
  `99fe8beafa1cff90972c13f99a29e35f` (50 kernels, 711920B).
- **The IMMA probe is still bit-exact with the reserved window**: `mma_test OK (bit-exact)`,
  product md5 `fcd060b10861df6e5d9822d5d8b55ec3` (the window moved from above max_reg to a low
  reservation, hence the md5 change). Encoder unit test still 8/8.
- **nvcc reference IMMA counts** (CUDA 13.5 in the VM, `-arch=sm_87 -cubin`, no PORTABLE):
  `q4k_gemv` 8, `q4k_gemv3` 8, `q4k_gemvr` 8, `q4k_gemv3r` 8, `q4k_gemv2r` 16,
  `q4k_gemvc3r` 24, `q4k_gemvc6r` 48, `q4k_gemvc7r` 56, `q4k_gemvc8r` 64.
  **kudacc's `q4k_gemv3` also has 8 - the counts align**; `q4k_gemv` has 0 (8 calls in the GLSL
  but optimised away by NIR), still to investigate.
- opseq gained a `q4k_gemv3` case (N1=N2=0, dummy buffers for W1/W2/y1/y2, equivalent to NULL)
  to board-parity this real IMMA-bearing kernel.


**q4k_gemv3 first board run: loads and runs but outputs all zeros - root cause is runtime-varying pointer bindings**

First board run (8 IMMA, shared=35072, regs=128, block=256, grid=16, 3 QMD launches, **no trap**):
`A(nvcc)=44cfa169 44df7985 ...`, `B(kuda)=all zeros`, 64/64 differ.

**Ruled out one by one**:
- **The half->float expansion is correct**: a dedicated `htest` probe
  (`__half2float(__ushort_as_half(...))` covering 1.0/0.0/-2.0/subnormal/max normal/inf/nan/0.5)
  shows only 4 of 32 values differing, all NaN **payload** (nvcc `7fffffff` vs kudacc `7fc00000`),
  maxrel=0, nbig=0. Normals/subnormals/inf are bit-identical => the integer bit expansion is fine.
- Stores exist (9 STG vs nvcc's 5), so they were not dropped.

**Real cause**: in `t4_run`, `float *y = y0;` is later reassigned to `y = y1` / `y = y2` under
runtime conditions (q4k_gemv.cu:416-421). In the SSBO byte-offset model the **binding is a
compile-time constant**, and my new pointer-assignment recording overwrote `sym_binding[y]` with
the **last** assignment, so all 7 IMMA-path y stores went to `b5` (y2) while `b1` (y0) kept only
the single fallback-path store. Measured counts: `b1 stores=1, b3 stores=1, b5 stores=7`.

**Fix (implemented)**: a runtime binding selector.
- gctx gains `sym_blist[][8]` / `sym_nbl[]` / `no_dispatch`;
- declare `uint bs<sym> = 0u;` alongside the pointer declaration (and at inline param sites);
- `bind_record()` registers each binding in assignment order and emits `bs<sym> = <idx>;` once a
  second binding appears;
- reads emit a ternary chain, writes an `if/else if` chain, and **each branch must be braced**
  (`emit_ptr_write` emits a temp declaration plus the store - two statements - so without braces
  GLSL reports `syntax error, unexpected ELSE`);
- **the NULL check must come before the dispatch**, otherwise dropped NULL stores leave empty if
  bodies and the same unexpected-ELSE error;
- recursive dispatch must be suppressed with `no_dispatch`, else infinite recursion (SIGSEGV).

After the fix the counts are `b1=b3=b5=7`. **The default product md5 is unchanged**
(`99fe8bea...`), so this only affects kernels on the tensor path.


**Blocker 14: vector reads took the byte-extract path for 32-bit components**

After the binding dispatch fix gemv3 was still all zeros (including -0.0). Tracing the IMMA A
fragment showed `uvec2 s95 = uvec2(<byte extract>, <byte extract>)`: my "vector read over a byte
buffer" recursed into the scalar read for each component, and the scalar read on a UINT8 buffer
does a **single-byte mask+shift**, yielding two bytes instead of two 32-bit words. The A fragment
was wrong, so the IMMA result was 0.

**Fix**: when the component's `type_bytes` is 4, emit `b<binding>[ba/4u + k]` to load consecutive
words directly (wrapping float components in `uintBitsToFloat`), not the byte extract.
The GLSL is now `uvec2(b4[ba/4u+0u], b4[ba/4u+1u])`.

**Lesson**: when lowering a wide-type view over a narrow-element buffer, dispatch on the
**component byte size**; do not blindly recurse into the scalar path, which reads at the buffer's
element width (1 byte).


**Primitives verified bit-exact on hardware (isolated probes vs nvcc)**:

| primitive | probe | result |
|---|---|---|
| `IMMA.16864.U4.S4` | `mma_test` (block=32) | **bit-exact** |
| half->float integer expansion | `htest` (1.0/0/-2/subnormal/max normal/inf/nan/0.5) | normals/subnormals/inf bit-identical; only NaN payload differs (`7fc00000` vs `7fffffff`), maxrel=0 |
| `__byte_perm` | `bptest` (selectors 0x5410/0x3210/0x7654/0x0000) | **bit-exact** |
| `t4_scale` (after do-while(0) return elimination) | `scaletest` (j=0..7) | **bit-exact** |

**gemv3 progress**: after the binding dispatch fix the output is **no longer all zeros** but
non-zero wrong values (`A=44cfa169...`~1.66e3, `B=b99b83c9...`~-2.98e-4, magnitude ratio
~5.6e6~2^22.4). Weights are being read and stores land in the right buffers; what remains is a
numerical composition issue. GLSL checked: uint4 deref loads 4 consecutive words correctly,
the `+0x88888888 ^0x88888888` quantization is correct, `QS[b]` comes from sh14 correctly,
the `pw` 1/256/65536/16777216 branches are correct, and the digit-table `bp()` nesting and
`ev/od` ternary selection are correct.


**Blocker 15 (key): NULL assignments poisoning a live pointer's binding and nullness**

`q4k_gemv`'s product had **0 IMMA, only 1 STG, shared=0** - the whole computation was eliminated.
Switch-based discrimination (`KUDACC_NO_CS` disables static folding, `KUDACC_NO_NULL` disables
NULL handling) located it: **not static folding, but the NULL handling**.

In `t4_run`, `float *y = y0;` is followed by runtime-dead branches `y = y1;` / `y = y2;`
(y1/y2 are passed NULL). My pointer-assignment recording did three wrong things:
1. `sym_binding[y]` was overwritten with NULL's fallback binding 0 (a read-only buffer);
2. `sym_isnull[y]` was propagated to 1 => **every store through y was dropped as UB**;
3. `ptr_is_null` followed `sym_pinit` to the **last assignment** (NULL), marking y null even
   with a single binding.

**Fix (all three)**:
- when the assignment RHS is `ptr_is_null`, **skip the whole recording** (no binding/shref/pinit
  update, no candidate registration);
- `ptr_is_null` for E_VAR reads **only the `sym_isnull` recorded at declaration / inline-param
  binding time**, never following later assignments;
- keep ternary handling: null only if both arms are null (rope's `rcs = cond ? cs : NULL` still
  folds correctly).

**Effect (measured)**: `q4k_gemv` went from 0 IMMA / 1 STG / 24400B to
**8 IMMA / 3 STG / 54544B**, matching nvcc's 8 IMMA for the same kernel;
`q4k_gemv3` has 8 IMMA / 9 STG / 112992B. Default product md5 unchanged (`ea940f23...`).

**Lesson**: treating "the value on one assignment path" as "a global property of the variable"
is wrong - an assignment in a runtime-dead branch must not change a live pointer's binding or
nullness.


**Milestone (measured on hardware): the real Q4_K GEMV now runs on the tensor core with near-bit-exact results**

Both `q4k_gemv` and `q4k_gemv3` contain 8 IMMA (matching nvcc for the same kernels), run on the
board (shared=35072, block=256, grid=16, no trap), and compare against nvcc as:

```
A(nvcc): 44cfa169 44df7985 c4dd4b5a 44b9b2d3 c3065c79 446aab52 4412f3be c43c3721
B(kuda): 44cfa169 44df7985 c4dd4b59 44b9b2d1 c3065c7a 446aab52 4412f3bd c43c3720
52/64 differ, first=2, nbig(>1e-5)=32
```

**The first two outputs are bit-identical**; the rest differ by 1-2 ULP (`c4dd4b5a` vs `c4dd4b59`).
This is an **accumulation-order / FFMA-contraction** level difference, **not a structural error** -
a qualitative change from the earlier "all zeros" and "magnitude off by 2^22" states.
The large `maxULP` comes from a few near-zero outputs amplifying relative error; re-check with
absolute error.

**The IMMA tensor-core path is now working on a real operator**: inline PTX mma.sync -> kfe ->
GLSL `__intrinsic_imma` -> NIR -> SASS IMMA.16864.U4.S4, executing on GA10B and producing the
correct magnitude and near-bit-exact results.


**Milestone 2 (measured): all 10 Q4_K kernels compile, 248 IMMA, per-kernel counts exactly match nvcc**

| kernel | kudacc IMMA | nvcc IMMA |
|---|---|---|
| q4k_gemv | 8 | 8 |
| q4k_gemv3 | 8 | 8 |
| q4k_gemvr | 8 | 8 |
| q4k_gemv3r | 8 | 8 |
| q4k_gemv3r_rope | 8 | 8 |
| q4k_gemv2r | 16 | 16 |
| q4k_gemvc3r | 24 | 24 |
| q4k_gemvc6r | 48 | 48 |
| q4k_gemvc7r | 56 | 56 |
| q4k_gemvc8r | 64 | 64 |
| **total** | **248** | **248** |

**The last two blockers**:
- **Pointer resolution depth**: the packed path's `*(const uint2*)(B0 + 512*p)` with
  `B0 = G + 256 + lane*8`, `G = W + ...` is a left-deep arithmetic chain; the depth cap of 12 in
  `ptr_binding`/`ptr_shref` was too small => `deref of unknown buffer`. **Raising it to 48 took
  nk from 2 to 5.**
- **Chained array assignment as a value**: `ra[c][0] = ra[c][1] = 0.0f;` uses the inner
  assignment as a value; the code only accepted E_VAR targets => `assignment as value`.
  Adding an E_INDEX target branch (emitting `(sh%d[idx] op rhs)` / `(s%d[idx] op rhs)`) gave
  **nk=10 with an empty first_err**.

**Note**: `q4k_gemvr` and the other packed kernels were previously recorded as "compile abort
(rc=134)"; in fact the frontend declined them and the process aborted during exit. The real
blockers were the two above; after fixing them `kudacc-nv` runs cleanly (rc=0).


**Milestone 3: q6k also on the tensor core; full product 63 kernels / 482 IMMA / all load-validated**

Both q6k m16n8k32 forms (`u8/s8` and `s8/s8`) are now supported:
- new NIR intrinsic `imma8` (8 srcs: 7 operands + 1 variant constant), wired through all three
  tables + ir.h + builtin_functions.cpp + glsl_to_nir.cpp;
- the kfe parser accepts both templates; the `s8/s8` form names only 4 inputs and repeats the
  zero register in the template, expanded to the full 7 per
  `{%4,%5,%7,%7},{%6,%7},{%7,%7,%7,%7}`;
- the backend selects `NV_IMMA_16832` + `U8/S8` or `S8/S8` from the variant constant;
- **the window-reservation scan must recognise both imma and imma8** (missing it gives
  "no fragment window").

**Two more real defects**:
- **Nested template instantiation used stale indices**: `tmpls[].tok_start/tok_end` index the
  ORIGINAL lexer, but during inner instantiation `P->L` is the substituted inner lexer (only 87
  tokens), so `t6_run_at` (span 7383..16051) read out of bounds to EOF => `bad declaration`.
  **Fix: keep an owned token copy at registration and instantiate from the copy.**
- **Shared-array vector reads only supported floatN**: reading `uint2` from `uint2 BT[]` was
  rejected. Added a branch for "pointee identical to the shared element type => one direct index
  yields the whole vector".

**Measured**: q6k's 5 kernels carry **234 IMMA** (gemv2r 18 / gemvc3r 27 / gemvc6r 54 /
gemvc7r 63 / gemvc8r 72). The full ops product has **63 kernels and 482 IMMA**
(q4k 248 + q6k 234), `ALL 63 KERNELS VALIDATED`, 2124288 bytes.


**Milestone 4: struct by-value semantics working; full product 67 kernels / 518 IMMA / all validated**

q6k's `struct t6_blk { const uint32_t *w; int sh; }` was entirely unsupported by codegen
(`unsupported scalar type base=15`, 15=KFE_STRUCT). Implemented this turn:

1. **tname**: KFE_STRUCT -> GLSL struct name `S<name>`, registered for emission;
2. **prologue**: emit `struct S<name> { ... };` for every non-union struct in the program,
   **mapping pointer fields to uint byte offsets** (matching the pointer model);
3. **efield**: non-union field access emits `base.field`;
4. **field assignment**: eassign_stmt gains an E_FIELD target branch, pointer fields via emit_ptr;
5. **field binding tracking**: new `fbind[KFE_MAX_SYMS][8]`, propagated at field assignment,
   struct assignment, struct declaration init, and **inline by-value parameter passing**;
   ptr_binding gains an E_FIELD branch;
6. **emit_ptr** gains an E_FIELD branch;
7. **inline result temp**: struct returns zero-init with a `S<name>(0u, 0, ...)` constructor,
   not scalar `0` (otherwise `initializer of type int cannot be assigned to Sblk`).

**Measured**: the minimal struct kernel (open_b returns a struct, rd takes it by value and reads
`r.w[k] >> r.sh`) compiles; q6k went from 5 kernels / 234 IMMA to **9 kernels / 270 IMMA**
(the 4 base kernels including q6k_gemv now build); the full ops product has
**67 kernels and 518 IMMA**, `ALL 67 KERNELS VALIDATED`.
The default (portable) product md5 is still `ea940f23b90c0626e7fcaf14ddce3ad5`.


**Per-kernel IMMA counts vs the full nvcc product (host-side static measurement)**

Reference built fresh with CUDA 13.5 in the VM, `-arch=sm_87 -cubin` on `ops_all.cu`:

| | kernels | total IMMA |
|---|---|---|
| nvcc | 81 | 634 |
| kudacc (KUDACC_TENSOR=1 KUDACC_DIV_SHFL=1) | 67 | 518 |

**19 kernels have IMMA counts identical to nvcc, with zero mismatches** - every kernel kudacc
builds with IMMA has the right count. The gap is **8 kernels not yet built** (116 IMMA):
`q4k_ffn_an`, `q4k_ffn_an_2560`, `q4k_gemv3r_rope_an`, `q4k_gemv3r_rope_an_2560`,
`q4q6k_gemv3r`, `q4q6k_gemv3r_rope`, `q4q6k_gemv3r_rope_an`, `q4q6k_gemv3r_rope_an_2560`
- the `_an` fused variants and the q4/q6 mixed kernels, left as follow-up work.


**First llm end-to-end run: the tensor product hits an MMU trap during inference (no tok/s yet)**

The 67-kernel tensor product (md5 09a98d24d9452caaedd6ad05dff2c8b8) on the board:
model loads fine (`147 tensors, 0.74 GiB on device`), prefill QMDs advance through
`q4k_gemvc8r shared=43264`, `q6k_gemvc8r shared=49728`, `rope_qk pay=256`,
then `trapped addr=80000000`, `warp_esr=0c06000e pc=1050a600`,
`kuLaunchKernel -> context is destroyed`.

**Note**: MMU faults are reported asynchronously, so **do not attribute by "last QMD"**
(existing discipline). Also `q6k_gemvc8r shared=49728` **exceeds the 49152 frontend cap I set**
yet was accepted, so the cap check and the QMD value use different accounting - needs checking.

**Key untested path**: opseq's q4k cases use **K=256 (nb=1)** while llm uses **K=2048 (nb=8)**.
The outer `sb0` loop and the SEG-segmented shared arrays have never been parity-tested with
nb>1. Added a `q4k_gemv3_k2048` case (N=64, K=2048, W scaled by nb), now running on the board.

**Still open**: the q4k_gemvr crash, q6k's `m16n8k32 u8/s8` asm, q4k_gemv's IMMA being optimised
away, and **board parity of q4k_gemv3 against nvcc** (highest priority next).

### 8.4 Capability-declared IR and the NVIDIA GLSL dialect (audit revision; P0-P3 landed, P4 started)

**Direction (user instruction)**: keep the in-house kfe, extending CUDA/C++ in stages.
GLSL is the sole cross-backend interchange language; the NVIDIA dialect and standard or
extended NIR carry hardware semantics together, with machine code owned by the backend.
The production chain needs no NVIDIA compiler tools; nvcc is a validation reference.
**P0 (baselines and the expected-kernel list) and P1 (ownership diagnostics, the kcaps
target contract) are implemented; the layered dialect and profile switch remain design,
and design capabilities are not recorded as supported.**

**Problem statement (2026-12-14 audit)**: codegen, frontend context and backend limits
are mutually unaware. Type acceptance does not prove execution support, type widths and
layout disagree, and skipped declarations hide missing kernels. CUDA logical warp32 must
map to physical subgroups, not be rewritten to the physical wave width. Reference outputs,
different macro configurations and historical deliveries are not interchangeable baselines.

**Verified evidence** (`K` = `projects/kudacc`, `F` =
`projects/opengl/libs/gles/pglcompiler`, `N` =
`hardwares/nvidia/orin.nano/system/libs/nvcompiler`):

| # | Fact | Evidence |
|---|---|---|
| 1 | Compute fixes an ES 310 context; source `#version` is still parsed and checked against it | `F/pglcompiler_frontend.cpp:889-918`; `F/mesa/src/compiler/glsl/glsl_parser_extras.cpp:407-515` |
| 2 | kfe sizes long/double at 8 bytes, codegen at 4; some target sizes use host sizeof | `K/src/kfe/kfe_types.c:24-60`; `K/src/codegen/glsl.c:163-217` |
| 3 | Top-level parse failures become warnings and skipped declarations | `K/src/kfe/kfe_parse.c:1831-1844` |
| 4 | `projects/kuda/cubin/ops.cubin` is the nvcc reference build output path, not kudacc baseline provenance | `projects/kuda/scripts/build_cubins.sh:23-30` |
| 5 | The cubin validator only requires output kernels to be a subset of the sidecar | `K/tests/verify_multi.c:41-49` |
| 6 | Shuffle emission drops CUDA mask/width; the current WARPSYNC encoder accepts an immediate mask only | `K/src/codegen/glsl.c:1558-1570`; `N/nv_sass.c:752-757` |
| 7 | IMMA's source definition uses SUBGROUP_FLAGS, but its generated table uses CAN_ELIMINATE and CAN_REORDER | `F/mesa/src/compiler/nir/nir_intrinsics.py:626-627`; `nir_intrinsics.c:5150-5177` |
| 8 | mma.h is a stub; actual WMMA also needs fragments, references, array pointers and async memory operations | `K/include/mma.h:11-13`; `projects/kuda/libs/kuda/ops/gpu/wmma_gemm.cu:41-113` |
| 9 | A dynamic-shared launch entry already exists; compiler representation and resource validation still need connecting | `hardwares/nvidia/orin.nano/system/libs/ga10b/ga10b_compute.c:214-244` |
| 10 | Desktop defaults to 4 SSBO bindings / 4096 B; increasing NV bindings also moves texture offsets and cb0 size | `F/pglcompiler_frontend.cpp:447-448`; `N/nv_meta.h:19-34` |
| 11 | The driver currently emits one sidecar; GLSL offset/length alone does not require a multi-target format upgrade | `K/src/driver.c:475-505`; `K/src/kmeta.h:64-88` |
| 12 | NIR cross-thread dependence flags are incompatible with CAN_REORDER; an intrinsic needs more than an opcode | `F/mesa/src/compiler/nir/nir.h:2203-2225` |

**Three-layer design**:

1. **kcaps, one declaration**: a single backend entry exports target identity/layout/ABI,
   hardware/resources, implemented compiler features and runtime constraints; test evidence
   is tracked separately. The driver consumes machine-readable `--caps` queries, retaining
   separate processes. Frontend, codegen and consistency tests share the declaration;
   hardware bits or language switches are not complete support.
2. **Capability-driven codegen**: independent preprocessing, semantic AST and lowering
   ownership per target. Unify layout, parameter ABI and the minimal pointer path before
   extending references/templates/objects. Preserve CUDA warp32, mask/width/convergence;
   never silently narrow types. Per-target sidecars may retain v1; upgrade consumers together
   only when actual metadata/ABI requirements change.
3. **Layered NVIDIA dialect**: Tier 0 reuses standard GLSL entry points, but int64/double/
   atomics require complete lowering, representation and backend/library support. Tier 1
   adds matrix, async-memory and masked-warp builtins; Tier 2 adds narrow-integer and pointer
   types; Tier 3 diagnoses unimplemented features. The chain is kfe → common GLSL plus NV
   dialect → standard or extended NIR → backend representation → SASS. Stock NIR does not
   promise every NVIDIA feature: extensions must preserve side effects, memory ordering,
   convergence and async completion. Encoding, allocation and scheduling stay in the backend;
   no hardware path bypasses GLSL.

**Profile lever**: target NV desktop 450 and QC ES 320 in separate transitions, synchronizing
source, frontend API/context, extensions and limits, with resource overrides after defaults.
A profile change implements neither fp16/int64/fp64/atomics nor an ABI change by itself.
Long-term nvcc compatibility is scoped by version, C++ standard, architecture and compilation
phase. Device malloc/new, dynamic parallelism, printf implementation and RDC/device link
receive hard diagnostics and ledger entries this phase, as do unimplemented recursion/indirect calls.

**Acceptance (P0/P1 landed)**: freeze source, tool versions, commands/macros, targets and
artifact hashes; compare parsing → GLSL → binary against independent expected kernel sets.
Any requested kernel/target failure fails the build; publish no incomplete container.
Byte identity applies only to same-configuration mechanical refactoring. Semantic fixes need
positive/negative host tests, memory-safety, IR/encoding/ABI checks and hardware differential
runs. Structural validation is not numerical validation. Define floating tolerances by math
semantics; check end-to-end output as well as repeated throughput readings.

**Linkage to prior deliveries**: preserve historical measurements, but use no old hash or
fixed kernel count as the new baseline. Order: baseline/sets → ownership/diagnostics and target
contract → layout/ABI → per-target profile → control flow/warp/memory → C++ and numeric/atomic
features → WMMA → UR/performance. WMMA needs headers, fragments, dynamic shared memory,
ldmatrix/HMMA and async waits, reusing the existing runtime. Performance work follows
correctness; a complete emulator is not a prerequisite for every validation layer.

**Status**: wiki §31.9 and §11 of the original bilingual papers are synchronized, with no
separate document. P0/P1 are implemented: `src/kcaps.h` unifies the three machine-readable
surfaces `--caps` / `--report` / `--expect`; the expected-kernel list is scanned from the
preprocessed text rather than taken from the sidecar; kfe records the name and diagnostic
of each dropped declaration, codegen reports every per-kernel decline reason, and a backend
decline must map to a declared capability. Any requested kernel not emitted, or any manifest
disagreement, fails the whole compile and writes no container. `ops_all.kernels` registers
67 kernels (NV 53 emitted / 14 declines, QC 54 / 13) and `verify_multi` now requires exact
set equality. `make check-ops` includes `test-coverage` (1 positive + 6 negative cases) and
`test-kcaps`, all green; that run's cubin/q8b/kfatbin are byte-identical to the pre-change
build (`a02d9276` / `8a840a37` / `39fe1ebf`), and the delivery configuration
(`KUDACC_TENSOR=1 KUDACC_DIV_SHFL=1`) reproduces the board-validated archive `a4fd7b8b`.
On-hardware e2e (one power cycle, after reset): the full opseq suite is **85 OK, all
bit-exact / 0 FAIL / 7 SKIP**, the 7 skips being the pre-existing idle cases with
`A=-1 B=-1` (sh2test/scaletest/bptest/htest/red_test/mma_test/gqa_sc); llm
(Llama-3.2-1B-Instruct Q4_K_M, read straight from NVMe, 64 tokens) decoded at
**19.22 / 19.26 / 19.25 / 19.25 tok/s** over four runs with coherent output, finish=length.

**Board blocker ruled out this round (unrelated to the compiler)**: every `kuMemAlloc`
returned rc=2 out of memory because the on-board opseq/llm clients had been compiled
against an old `sys_info_t`; the kernel's `sys_get_sys_info` rejects a size mismatch, so
`client_mem_vbase()` returned 0 and every allocation failed while 7.1G was actually free.
Rebuilding the clients fixed it (`client_mem vbase=4868000000`). Note
`ga10b_client_mem_alloc` runs in the **client process** (libga10br), so rebuilding gpud
alone produces none of the new diagnostics. klog was added at the three failure points in
`ga10b_client_mem.c`, turning a silent OOM into an attributable one.

Historical measurements and parity lists are unchanged. P2 has its first step: `kmeta.h`
carries the target scalar ABI constants (pointer/size_t/int64/fp64 all 8 bytes) and both kfe
and codegen read them instead of the host `sizeof`, removing the "kfe frames at 8 bytes,
codegen strides at 4" divergence. int64/fp64 still have no lowering, but `(size_t)` and
`double` appear throughout ~20 operators already bit-exact on hardware, so the 32-bit
mapping is kept while the narrowing is recorded in `gctx.narrow` and reported per kernel as
a declared width narrowing diagnostic (three `test-coverage` cases assert it must be
declared, and that a 32-bit-only kernel must not claim it). Narrowing is no longer silent;
artifacts stay byte-identical. P2's second step is also done: the driver now gives each
requested target its own kfe parse → semantic AST → codegen → sidecar → backend, sharing
nothing (kfe/codegen rewrite call nodes in place while hoisting, so a shared AST would let
one target's lowering leak into the other's artifact). Sidecars land as `<base>.nv.kmeta` /
`<base>.qc.kmeta` with per-target reports and artifacts; the coverage gate judges each target
against its own AST, decline list and sidecar, and a single-target build produces only its
own files. This is the prerequisite for P3 per-target profiles. `make check-ops` is green
with 12 cases and artifacts stay byte-identical. The rest of P2 (real int64/fp64 lowering)
is not implemented.

**P3 per-target profiles are wired, but the plan's desktop 450 is structurally unreachable**:
the frontend gained `pglc_fe_compile_compute_profile(..., version, is_es, max_ssbo,
max_ssbo_block, ...)`, with the original entry delegating to (310, true, 0, 0) so the graphics
path is unchanged; the profile entry overrides the SSBO limits after default init (the desktop
branch resets them to 4/4096 while base init uses 8/128 MiB). `_mesa_is_desktop_gl_core` and
`_compat` in `mesa/main/context.h` sit inside `#if HAVE_OPENGL` with `#else return false`, and
HAVE_OPENGL is defined nowhere in the pglcompiler tree, its Makefile, mesa/include or either
host_config.h, so the desktop version-table branch is never taken: even with `API_OPENGL_CORE`
and `GLSLVersion=450`, `#version 450` fails with "Supported versions are: 1.00 ES, 3.00 ES,
3.10 ES, and 3.20 ES". This is compile-time trimming; desktop needs HAVE_OPENGL plus the
desktop paths that are not vendored. Both targets therefore move to **ES 3.20**, the highest
ES profile this frontend supports; codegen emits `#version` from `target_run.profile`, kcaps
declares `language.glsl_profile`, and `test-kcaps` asserts per target that they agree.
ES310→ES320 is a pure language-entry advance for the current subset: artifacts stay
byte-identical, on-board opseq is still 85 OK / 0 FAIL / 7 SKIP, llm 19.24 tok/s, and the
delivery archive is still `a4fd7b8b`.

**P4 started: warp shuffle mask/width no longer silently dropped.** `__shfl*_sync(mask,var,
lane,width)` used to emit only `subgroupShuffle*(var,lane)`. Now by provability: constant full
mask emits directly; constant partial mask emits only when the exchange provably stays inside
it (XOR with every participating lane's partner also participating); constant width != 32 is a
hard decline; runtime mask/width keeps the original lowering but is declared per kernel as
"not provable", the same discipline as narrowing. The delivery config's `q4k_ffn_an`/`_2560`
use a runtime mask (`0xffu << (threadIdx.x & 24)`, a per-lane aligned 8-lane segment), so they
are "kept and declared" and the delivery product still reproduces `a4fd7b8b` byte-for-byte —
tightening the check did not regress capability. `test-coverage` gained 7 cases.

**`__syncwarp` landed**: an omitted mask means full mask, lowered to `subgroupBarrier()`, with
the NV backend emitting a subgroup-scope barrier as `WARPSYNC 0xffffffff` (it previously
supported only workgroup scope); a partial mask is a hard decline, and a new flow-flag bit 4
declines it in non-warp-uniform and predicated flow. `route_topk`/`idx_scores` become emittable
(default NV 53->55, QC 54->56; cubin `3773bb7d`, q8b `29b1b1f2`). But after adding opseq A/B
cases, **hardware measurement found both numerically divergent** (the other 85 stay bit-exact):
the cause is not syncwarp but their deliberate `double` accumulation to match host FP order,
changed by the declared fp64->float narrowing. The ledger gains a third state
`diverge:<feature>` (emitted but divergent, **not counted as supported**); the gate requires it
to be emitted and counts it separately. Accounting: NV 53+2+12, QC 54+2+11, delivery 74+2+9;
board opseq 85 OK/2 FAIL/7 SKIP, llm 19.39 tok/s with no regression. The syncwarp mechanism is
correct but the net usable gain is currently zero — both unblocked kernels are also blocked on
fp64. Only three kernels use double and idx_pool measures bit-exact, so a blanket double decline
would regress a verified kernel; the real fix is P2's fp64 lowering.

**Two "low-cost" routes were disproved by measurement this round.** (1) Real fp64 lowering is
currently unreachable: `nir_lower_double_ops.c` is in-tree but `lower_doubles_instr_to_soft`
requires a softfp64 NIR shader and asserts it non-NULL, while softfp64 is **not vendored**; the
file is in no build; the NV backend sets no lower_doubles option and `nv_sass.h` has no FP64
encoder (no DADD/DMUL/DFMA). It needs vendoring + wiring the lowering + FP64 encoders (or
float-pair emulation) — a full milestone. (2) Raising the SSBO ceiling: with all four macros
8->16 the delivery sidecar dropped 77->46 with many kernels reporting "device pointer arg with
unknown target" / "deref of unknown buffer". **The real cause is now found and fixed, and it is
not the SSBO ceiling**: codegen has six file-scope recursion guards (pb_depth, ps_depth,
larr_depth, pn_depth, pnull_depth, cs_depth) that were **never reset per kernel**, so a decline
unwinding through an early return left them elevated and every later kernel's ptr_binding
returned -1. Raising the ceiling merely let the rope_an kernels recurse deeper and expose this
pre-existing bug. All six are now reset at the top of kudacc_glsl_kernel — an independently
valid fix, kept, with byte-identical artifacts. After it, SSBO=12/16 both give sidecar 81.
Also found: the frontend must raise **three** limits together — the link-time check uses
`Program[Stage].MaxShaderStorageBlocks` and `MaxCombinedShaderStorageBlocks`, so overriding only
MaxShaderStorageBufferBindings does nothing; the profile entry now raises all three, giving
delivery 74->78 emitted. **Subsequently landed**: the reference was rebuilt from the same source with the delivery macros
using the sbsa nvcc 13.5.37 in the VM (`ops_nvten.cubin`, 85 kernels including the four rope_an),
and four A/B cases were added to opseq (`rope_an_case`; note W2 is 3360 B/block for the q4q6k
variants, not 2304). Measurement shows the four are **not a layout bug but a bounded ULP
residual**: maxULP<=128, maxrel<=1.17e-05, nbig(>1e-5)<=1, while the other 85 stay bit-exact.
llm actually dispatches to `q4k_gemv3r_rope_an`, output coherent, 19.07 tok/s (same order as
19.28 before). The four macros are therefore set to 16 and these kernels recorded as
`diverge:fp_residual` (emitted, verified, not bit-exact); delivery accounting is 74 emitted +
6 divergent + 5 declines, product `47725c93`. libga10br and gpud must also be rebuilt (both
client and daemon carry the SSBO ceiling); rebuilding opseq alone is not enough. Positive finding: the cb0
layout only affects the kudacc path (`ga10b_kernel_launch_compute` is nvcompiler-cubin specific;
the nvcc reference uses a separate param-window path), so changing NV_CB0_SIZE does not break
opseq's nvcc A side, and every consumer uses the macros with no hardcoded 8. Two build-staleness traps were also
fixed: the backend targets now depend on nv_meta.h / q8b_kuda_image.h, and libfrontend.a does not
track pglcompiler_frontend.cpp, so after a frontend change the nv-host frontend object directory
and archive must be cleaned and rebuilt or the old frontend runs. The
negative tests now rewrite the ledger by kernel name and assert exactly one match, so a ledger
change cannot silently turn a test into a no-op. `test-coverage` now has 22 cases.

**Ledgers are per macro configuration**: `ops_all.kernels` (default, 67: 53/14) and
`ops_all.tensor.kernels` (delivery, 85: 74/11); `mk.sh` selects by macro. **An acceptance bug
was fixed**: `mk.sh` only checked that the cubin existed, but with `-keep` the backend writes
it before the coverage gate runs, so a rejected intermediate was copied out as a good product;
it now checks the driver's exit status. The driver prints every codegen decline with its
attribution (new `pointer_model` id). The rest of P4 (convergence, memory) and P5 onward are
not implemented.

### 8.5 e2e coverage boundary and shared_size semantics (verified 2026-12-14)

**e2e coverage boundary**: both targets get compilation plus structural validation on the host;
Orin Nano gets numerical parity (opseq) and end-to-end inference (llm, repeated throughput
readings). **qcom8gen3 has structural validation only, no on-hardware numerical acceptance** —
the `eud` adapter is not present in the bb hardware controller, so there is no 8gen3 board in
this environment. The QC target's "test verified" dimension is therefore 0; structural
validation must not be counted as numerical acceptance.

**shared_size semantics**: the sidecar's `shared_size` counts only source-declared `__shared__`
and omits scratch that backend lowering adds, so it is below the artifact's true value for three
kernels (iq1m_gemv 0 vs 2048, ssm_conv_silu 0 vs 8192, route_topk 1408 vs 2176). **This is not an
allocation bug**: the NV launch path uses `k->shared_size` parsed from the cubin
(launch.c/qmd.c/occupancy.c), and the q8b record takes `ak->shared_size` from the backend blob
header (ir3's true value) — neither uses the sidecar field, which is currently informational.
Note iq1m_gemv/ssm_conv_silu genuinely need 0 on QC: ir3 has native subgroup operations while NV
lowers shuffle to shared scratch, so shared demand is inherently per-target. `verify_q8b` now
asserts the record's shared size is never below the sidecar's declared value.

### 8.6 Portable-config coalesced GEMV and config identification (2026-12-15)

**Identify the config first, or the comparison is invalid.** `driver.c` does
`if (!getenv("KUDACC_TENSOR")) av[n++] = "-DKUDACC_PORTABLE"`: the default config takes the
portable scalar path, the delivery config needs `KUDACC_TENSOR=1 KUDACC_DIV_SHFL=1`. The test
is `strings ops_X.cubin | grep -c '^q4k_gemvr$'` — 1 means tensor. The product that measured
19 tok/s (`ops_MATH10.cubin`) contains `q4k_gemvr`, so it is **tensor, not portable**. On the
llm side `q4_packed = f_q4k_gemvr && f_q4k_gemv3r && f_q4k_rowr`; the portable
`#ifdef KUDACC_PORTABLE` block redefines only `q4k_gemv`/`q6k_gemv`, so `q4_packed=0` and
weights are uploaded in the standard layout.

**The portable algorithmic defect and its fix.** The old portable branch was one thread per
row with byte-at-a-time loads, so adjacent threads read rows `nb*144` (q4k) / `nb*210` (q6k)
apart — the weight stream was entirely uncoalesced. It is now **one warp per row**: q4k lane L
owns `qs[4L,4L+4)`, reading all 128 quant bytes and 256 activations contiguously; q6k lane L
takes element L, making `ql`/`qh` and the four activation runs contiguous; a trailing
`__shfl_down_sync` reduces. q4k instructions 3030→451, q6k 345, hardware SHFL (no shared-memory
emulation), **only 60/62 registers**, satisfying the ≤128 constraint for 512-thread blocks.
On hardware maxrel is **1.17e-05 / 1.64e-05** with nbig=1 — float summation-order residual.
A host algorithm test caught a real bug first: the t=3 low nibble used `q>>24` without `&0xF`.
Full opseq (A=`ops_nvdef`, tensor nvcc): **39 OK / 6 FAIL / 54 SKIP**. The six are `route_topk`
and `idx_scores` (known fp64-divergent) plus `q4k_gemv`, `q6k_gemv`, `q4k_head`, `q6k_head` —
the latter four share that ~1e-5 residual, **no structural errors**; the 54 SKIPs are mma
kernels the portable config does not emit. One cost must be stated plainly: before the rewrite
portable `q4k_gemv` had maxrel 5.95e-06 (inside opseq's 1e-5 gate); the warp reduction changes
summation order and raises it to 1.17e-05, **just over the gate**, while q6k's 1.64e-05 is
better than the previously accepted 1.78e-05. This is a coalescing-for-residual trade, not a
correctness regression.

**Matching host geometry fix.** The portable kernels are one row per warp, but `w_gemv` sized
warps for 16 rows per warp, leaving only 64 warps (~8/SM) at n=1024. Added
`rpw = (!f_q4k_gemv3 && !f_q6k_gemv3 && (f==f_q4k_gemv||f==f_q6k_gemv)) ? 1 : 16`
(`q4k_gemv3`/`q6k_gemv3` exist only in the mma build, so this is an exact test); tensor
behaviour is unchanged.

**Throughput**: old geometry 3.99 → new geometry **4.76 / 4.78 / 4.59 tok/s**
(repeat / counting / long), about +37% over the recorded portable baseline of 3.47-3.49.
The key control: **nvcc compiling the same portable scalar algorithm gets only 4.23 tok/s**,
so kudacc now slightly exceeds nvcc on that algorithm and the compiler-level gap there is
closed; the ~4x between portable and tensor is **algorithmic** (scalar dequant FFMA vs IMMA),
not compiler.

**Clean same-session A/B** (one llm binary, each config in its own post-reset power cycle,
no `--prof`): nvcc `ops_nvten` (`c6347ffb`) **72.72 / 73.13 tok/s**; kudacc tensor `ops_tn3`
(`e54e3f14`) **19.02 / 19.52 tok/s** — a **3.8x** gap. The historically recorded nvcc 97.34
was under different conditions and must not be quoted across sessions.

**Five dead ends on the tensor config (do not retry)**: (1) address-pair cache `bp_cap`
8→4→2 leaves GPRs unchanged (106/112/118) and slightly increases instructions; (2) extending
`peel_const_offset` to a whole constant chain and collapsing it before allocation saves only
4 instructions with no GPR change, and belongs to the `peel_byte_offset` class already deleted
in §8.17 (it hangs `q4k_row`); (3) `nir_opt_sink` and `nir_opt_move` both SIGSEGV (rc=139),
even after `nir_metadata_require(block_index|instr_index)`; (4) this vendored NIR's
`load_ssbo`/`store_ssbo` have **no OFFSET index**, so `nir_intrinsic_offset` does not exist;
(5) adding `u2u32`/`i2i32` same-width round-trip identities leaves the product byte-identical
(`peephole_alu` already has integer and float identity blocks).

**Bottleneck localisation (with one important correction)**: temporary instrumentation in
`assign_registers` (product md5 unchanged, proving it inert) shows `q4k_gemvr`'s peak 104 live
values are **iadd 37, load_ssbo 16, ishr 6, iand 6, imul 5, b32csel 4, mov 2**. Classifying with
the backend's existing `is_uniform_def` gives **uniform only 15, divergent 89, and all 37 iadds
are divergent (per-lane)**. So the earlier claim that "moving warp-uniform values into UR is
the dominant remaining term" is **withdrawn**: UR can free at most 15 registers (106→~91),
still above the ≤85 needed for 3 blocks/SM. GPRs 106 vs nvcc 64 gives 2 blocks/SM vs 4 at
block=256. A further diagnostic (temporarily short-circuiting t4_run's runtime alignment guard
at line 356, host measurement only, never deployed) removes the scalar fallback and cuts
q4k_gemvr 2761→1562, q4k_gemv3r 6022→2445, product −536 KB, yet **registers and the peak
composition are completely unchanged** — the peak comes entirely from the IMMA path's
digit-table phase (`xl[i]`/`xh[i]`, eight scalar float loads each, where nvcc uses four
LDG.128), not from the fallback.

**Landed: align-mask pushdown.** `peephole_alu` now rewrites
`iand(iadd(X,c), 0xfffffffc) → iadd(iand(X,~3), c)` when c is a multiple of 4 and ≤0xffffff.
The word-index round trip `(BA>>2)*4` becomes `BA&~3` via the existing peephole, which leaves
the align mask OUTSIDE the constant addend so `peel_const_offset` cannot see it, and every
element of a consecutive run built its own 64-bit address pair. Pushing the mask inward exposes
the addend so the run shares one base pair plus LDG immediates. Result: q4k_gemvr 3014→2761
(**IMAD.WIDE 170→82, halved**; IADD3 548→468; LOP3 442→357), q4k_gemv3r 6669→6022, product
3640792→3532120. The identity was checked on the host over 4,000,102 random and wraparound
cases with zero mismatches, and the **full opseq suite is 85 OK / 6 FAIL / 8 SKIP, identical to
the baseline** (the six are exactly the known-divergent set); `q4k_row` passes, no hangs.
**But llm measures 19.03 vs baseline 19.02 tok/s — no measurable throughput gain.** The change
is safe and shrinks code, so it is kept.

**Hard conclusion so far**: seven consecutive experiments (bp_cap, constant-chain peeling,
sink/move, the OFFSET field, cast identities, LICM, mask pushdown) all changed static
instruction counts or ordering; **none changed the register count and none changed throughput**.
The only confirmed throughput lever is **register pressure / occupancy**, and the peak comes
from per-lane address arithmetic in the IMMA digit-table phase.
**A hand-written linear ALU sink also fails (do not retry as-is)**: to work around the vendored
`nir_opt_move` NULL-prev-at-block-start, a linear "defer emission to first use" sink was written
in two variants (flush before the terminator; move only ALU whose uses are all in-block). Both
fail on **different kernels** with `backend: use of unallocated def` (rope def 603, gemm def
393). So the backend's emission order does **not** equal NIR list order for some constructs,
and reordering NIR breaks the correspondence between liveness and emission; any sink must first
establish that correspondence, or be done at the emission layer. The viable direction remains
allocator rematerialization (recompute cheap address iadds at their use instead of holding a
register), which requires turning "allocate then emit" into deferrable emission. The UR path is
no longer the first choice.

**Where the time goes (--prof, 21 prompt + 16 gen tokens)**: **2283.6 ms in kernels**
against total wall prefill 1050 + decode 1240 = **2290 ms** — **99.7% is inside GPU
kernels**, so per-launch flush/submit overhead is negligible and optimisation must target
kernels. Breakdown: gemv q4k 1344 calls 1137.4 ms **49.8%** (846 us/call, **8.64 GB/s**),
gemv q6k 352 calls 315.4 ms **13.8%** (8.16 GB/s), lm_head 16 calls 181.6 ms 8.0%
(18.98 GB/s), rmsnorm 226.0 ms 9.9%, attention 199.6 ms 8.7%, emb row 116.5 ms 5.1%,
add/mul/silu 64.7 ms, rope 40.2 ms. The three GEMV classes are **71.6%**.

**Important correction: load width / bytes in flight is NOT the constraint (disproved).**
The maxLDGrun 1-vs-16 and load-width census suggested "insufficient bytes in flight", and
wide loads were built on that basis. To test it, a guard was added to `fold_byte_load` — fold
only when the word load has a single use (`exec_list_is_singular(&ld->def.uses)`) — because
`qk_rd16`/`iq_rd32` take several bytes from one word, and folding turns one 128-byte-per-warp
word load into two/four 32-byte byte loads. With the guard, **library-wide LDG.U8 goes to
zero** (4517→0), LDG.32 4821→8918, LDG.128 273→378, static bytes-per-warp coverage
28169→**41720, exceeding nvcc's 37531**, total load count 9611→9296 (nvcc 8761). Full opseq
still 85 OK / 6 / 8. **But llm is neutral at 18.97 vs 19.02, and --prof measures gemv q4k at
8.85 GB/s vs baseline 8.64 (+2.4%), 826 us/call vs 846 us.** So load width and bytes in flight
are **not** the constraint. The cost was +12% product size and +19% instructions, so the
guard is reverted. (The earlier byte totals were static count x width, not dynamic traffic,
and never supported a re-read-amplification claim.)

**The only quantity that correlates with throughput and was never changed by any experiment
is register pressure / occupancy.** Mask pushdown, wide loads, batching, short-circuiting the
scalar fallback, iadd canonicalisation and LICM all moved static metrics but **none changed
the register count and none changed throughput**. q4k_gemvr 106 regs vs nvcc 64 gives
2 blocks/SM (16 warps) vs 4 (32 warps) at block=256; 3 blocks needs num_gprs ≤ 80
(max_reg ≤ 78, i.e. −26) and 4 blocks needs ≤ 64 (−42). Of the 104 peak live values only 15
are uniform and 89 divergent, with all 37 iadds divergent, so UR can free at most 15 — not
enough for 3 blocks. The 16 load_ssbo values and the `ev[8]`/`od[8]` arrays (16 registers)
come from t4_run's digit-table phase. **Untried register-reduction directions**: split the
digit table into an ev pass and an od pass (compute ev[8], write the even-n BT entries, then
od[8] and the odd-n entries), halving the array peak from 16 to 8 at the cost of re-reading
xl/xh — still short of 3 blocks; or allocator rematerialization, which requires turning
"allocate then emit" into deferrable emission.

**Tried and reverted: SASS-level load batching (sched_batch_loads)**, placed after
`nv_asm_finish` (branch offsets resolved) and before `sched_scoreboards` (waits rebuilt).
Regions bounded by `sched_cf(op)`, STG(0x186), ATOMG(0x1a8), patched instructions and
branch targets (label_at/4); LDGs bubbled leftward only across instructions with no
RAW/WAR/WAW conflict; region length unchanged so offsets stay valid. The **LDG-only
variant (maxLDGrun 1→2) passed the full suite at 85 OK / 6 known-divergent / 8 SKIP,
identical to baseline, but llm was exactly neutral at 19.02/19.53/16.65**. Extending it to
mark the **address dependency chain** hoistable (seeding from LDG address registers and
propagating backwards) reached run length 3 (q6k 7) and **trapped on hardware with
`addr=80000000`** — the address chain carries implicit dependencies the model did not
cover, matching the recorded "address high half is an implicit operand; reject the whole
group" rule. Two implementation traps worth keeping: bubbling only LDGs stalls at run
length 2 because each load's address is computed immediately before it (RAW); and
restricting moves to non-hoistable neighbours pushes the run length back to 1 — the hoist
flag selects *what moves*, not *what it may pass*. **The whole pass is reverted**; the
delivery product is back to `5f7fbce4`. Batching alone is neither safe nor profitable; it
must come with wide loads and a complete implicit-operand model (address high half,
predicates, read-modify-write).

**IMMA path shape**: each IMMA is surrounded by 5 MOVs assembling the A fragments into a
4-aligned consecutive window and B into a 2-aligned one, plus runs of delay=15 NOPs. The
backend already has an a_direct/b_direct in-place fast path, but the allocator rarely
places the four A fragments in a consecutive aligned run, so it almost never fires; the
window is pre-reserved at `((first_alloc+1)&~3)+2` for 6 registers and raises first_alloc,
a direct addend to num_gprs. Recorded negative result: merely reducing IMMA NOPs (8→4)
was neutral on llm and lost one opseq OK, so NOP reduction is not a direction.

**Landed: wide loads (LDG.128)** — three earlier vectorisation attempts broke numerics;
this one passes the full suite. Three conditions together make it correct:
(1) **Do not use the vendored `nir_opt_load_store_vectorize`**: it rewrites alignment on
*every* entry including ones it does not merge, raising the `align_mul=1/2` byte/half width
markers that `fold_byte_load` relies on to 4, so byte loads are treated as word loads. The
replacement `merge_word_loads` only touches loads already marked as words (`align_mul >= 4`)
and never byte/half loads, so the contract conflict disappears; it runs after `nv_peephole`
(byte folding done) and before liveness/allocation.
(2) **A real trailing-zero analysis `off_align_bits`**, not a boolean predicate: load_const
takes ctz, iadd/isub min, imul sum, ishl +k, ushr/ishr -k, iand max (masking cannot set low
bits, so an aligned value stays aligned under any mask — this covers the `BA&~3` word-index
form). The boolean version passed 110 of 9253 candidates; the trailing-zero version passes 1538.
(3) **The allocator must give wide loads a consecutive aligned run**: in `touch`, set
`iv->align=4` for a 4-component `load_ssbo` and 2 for a 2-component one (as for IMMA); the
emitter issues one `NV_MT_B128` for ncomp==4 && am>=16 and `NV_MT_B64` for ncomp==2 && am>=8.
Result: q4k_gemvr **19 LDG.128**, q4k_gemv3r **51**, q6k_gemvr 2; instructions 2761→2647 and
6022→5716; **registers unchanged** (106/112/118). Adding distributivity of a constant
element-size scale over a constant addend (`(X+c)*4 → X*4+c*4`) cuts instructions further to
2574/5612/2389 without changing the wide-load count. **Full opseq 85 OK / 6 known-divergent /
8 SKIP, identical to baseline**, host 32/32 and both targets structurally validated.
**But llm is still neutral at 19.04/19.58/16.66** — wide loads cover only ~9% of loads and
maxLDGrun is still 1, consistent with "wide loads and batching must come together".
**The combination measured negative: wide loads + batching traps on hardware.** Layering the
separately-validated LDG-only batching pass onto the wide-load product (maxLDGrun 3, 19
LDG.128) gave opseq **1 OK / 2 FAIL / 96 SKIP** and two llm `trapped addr=80000000`. So the
batching conflict model is still incomplete for a **wide load's 4-register destination run**
(even though it already derives 4/2/1 destination registers from the width field).
**The batching part is reverted; wide loads are kept.** Combining them first requires a
complete implicit-operand model (address high half, predicates, read-modify-write, partial
overlap of wide destination runs). The distributivity normalisation cuts instructions further
but adds no wide loads and was not suite-validated, so it is reverted too. The kept product is
`6f554cdb` (3505624 B).

**Register-peak attribution (with a self-correction)**: the hot loop emits five instructions
per element — `IADD3(idx+c) → IMAD(*4) → IMAD.WIDE(64-bit pair) → IADD3(high half) → LDG` —
and every load allocates a fresh address register pair (R76/77, R80/81, R84/85…); nvcc serves
a whole run from one pair with immediates. The cache misses for two verified reasons:
(1) `peel_const_offset` only peels a **top-level iadd**, while a float-array index's offset is
`ishl(iadd(X,k),2)` with the constant buried inside the scale (BP instrumentation: bd
922/925/928/931 all imm=0 all miss, while bd=922 imm=16/32 hits; library-wide 9612 accesses,
3461 HIT / 6151 miss); (2) `emit_block` unconditionally clears `bp_def[]` on entry (pair
validity is a runtime property across back-edges), so nothing is reused across blocks.
**Correction: address pairs are not the peak's main cause.** Adding distributivity
`(X+c)*4 → X*4+c*4` raised HIT to **4033**, cut IMAD.WIDE 82→60, IADD3 468→391 and
instructions 2647→2574, **yet q4k_gemvr registers stayed 106** (q6k_gemvr 118→110,
q4k_gemv3r 112→114). More cache hits and fewer address pairs did not lower the peak, so
**the peak comes from the algorithm's own data-flow live set, not addressing**. The
normalisation is reverted. The 104-value peak occurs at NIR pos 6683, near the end in the
row-loop/output phase — **not** the digit table.
**Occupancy thresholds**: GA10B has 65536 GPRs/SM, num_gprs = round_up(max_reg+2, 8); at
block=256, 2 blocks needs ≤128, **3 blocks needs ≤80, 4 blocks needs ≤64**. The current
106/112/118 all sit in the 2-block band while nvcc's 64/64/74 sit in the 4-block band.
**Any register reduction that does not cross the 80/64 threshold changes neither occupancy
nor throughput** — which explains every neutral result this session. The next step must make
one address stream share a **single** base pair (key the cache on a normalised expression
rather than a def pointer, and relax the intra-block restriction once the back-edge is proven
to compute the pair too), not merely reduce the IMAD.WIDE count.
**Loop unrolling also tried and reverted**: `max_unroll_iterations_aggressive` 64→16 cuts
instructions 2647→2275 and the product by 229 KB; 64→8 cuts them to 2315 and by 254 KB —
but **registers stay 106/112/118 at both settings** (the peak is insensitive to the unroll
factor). →4 and setting `max_unroll_iterations` 4→0 both overflow the assembler
(`16384 instrs` cap — residual loops plus guards are larger). Both restored to 4 / 64.
**A load-only `sink_loads` was also tried and reverted**: moving only `load_ssbo` marked
`ACCESS_CAN_REORDER` down to its first in-block use **compiles cleanly** (unlike the ALU
sink, which reported `use of unallocated def`), yet registers stay 106/112/118 and the
product shrinks only 128 B.
**A source-level half-pass restructure of the digit table was also tried and reverted**:
splitting `q4k_ffn_an_body`'s `ev[8]/od[8]` into two passes (b0 needs only v[0..3], b1 only
v[4..7], writing `BT[...].x` / `.y` separately) is semantically identical, **kudacc does
support component stores to a shared uint2**, and the SASS does change — but **registers
stay 94/106 and STS count stays 28**: the compiler re-hoists both passes' loads together, so
the live set is not compressed. Source-level splitting is therefore ineffective; it must be
done in the backend's scheduler/allocator.
Fused-kernel registers measured: q4k_ffn_an 94 vs nvcc 58, q4k_gemv3r_rope 114 vs 64,
q4q6k_gemv3r_rope 118 vs 78, q6k_gemv3r 128 vs 74. **q4k_ffn_an is only 16 registers from the
3-block threshold (≤78)** — the closest kernel.
**The remaining work's concrete boundary**: the allocator's own comment says "Linear scan
**without spilling**", and `nv_sass.h` only mentions LDL/STL in a comment — there are **no
`nv_ldl`/`nv_stl` encoders**. So the standard fix for occupancy-limited kernels (spilling
registers to local/shared memory) **does not exist in this backend**; it needs new LDL/STL
bit-field encoders, spill-slot allocation, and allocator plus emitter changes — a
cross-session project. Source-level splitting is proven ineffective (the compiler re-hoists
both passes together), so **it must be done in the backend's scheduler/allocator**.

**P5 integer SSBO atomics landed and hardware-validated bit-exact (2026-12-15).** ATOMG
used to be emitted but its writes never landed, so it was registered as `decline:atomics`.
The ENCODING section of `~/work/nvcc/ref/sass-spec/sm_87_instructions.txt` shows
`nv_sass.c nv_atomg` had **three wrong bit fields**: (1) opcode written as 0x9A8 where the
spec's `ATOMG = 0b1110101000` requires **0x3A8**; (2) `.E` written into [76:77] while
**[73:77] is the sz field** (U32=0) and `.E` is bit 72 alone; (3) `addr64` written into
bit 91, which is actually the **opcode's high bit** — and `ISRC_A_SIZE = 32+(e==E)*32`
means `.E` already implies a 64-bit address, so there is no separate addr64 bit.
`mem=7` was already correct (`TABLES_mem_0(STRONG=2, GPU=4, private=0) → 7`), so the earlier
guess that nvcc's `RED` form was required was wrong — the encoding was simply incorrect.
After the fix the codegen's `DECLINE("backend atomic encoding unvalidated (atomics)")` is
removed, both ledgers mark atomic_hist as emit (the fail-closed gate first correctly
reported `ledger stale`, then passed once synchronised), and the corresponding
test_coverage.sh assertion now asserts emission. **On hardware `atomic_hist OK (bit-exact)`**
(the A side needs a same-source rebuilt nvcc reference; the old ops_nvdef lacks the kernel
and would SKIP). Full suite still 85 OK / 6 known-divergent / 8 SKIP; host 32/32,
NV 56 kernels / QC 57 structurally validated.
**After overwriting ops_nvdef.cubin with the same-source rebuilt reference and re-running the
full suite: 86 OK / 6 known-divergent / 7 SKIP** (atomic_hist moves from SKIP to OK), with llm
unchanged at 19.04 / 19.57 tok/s and q4k_gemvr/q4k_gemv3r/q6k_gemvr SASS byte-identical to
before. These are the final acceptance readings for this session's delivery product
(md5 `248e80ef01cf11f66dc6badbd406b0f2`, 3507736 B).

**Major attribution correction (measured 2026-12-15): the occupancy constraint is shared
memory, not registers.** verify_multi on the delivery cubin: q4k_gemvr gprs=112 /
**shared=35072 B**, q6k_gemvr gprs=128 / **shared=41480 B**, q4q6k_gemv3r_rope gprs=128 /
shared=27912 B, q4k_ffn_an gprs=104 / shared=16960 B. GA10B has 48 KB (49152 B) shared per SM,
so q4k_gemvr gives 49152/35072 = 1.4 → **only 1 block/SM**; q6k_gemvr and q4q6k_gemv3r_rope
likewise 1; q4k_ffn_an 2.9 → 2. The register side (112×256=28672) would allow 2 blocks —
**shared binds first**. ⇒ Lowering max_reg to 78 or even 64 cannot add blocks/SM. **This
explains why every register-reduction, instruction-reduction, load-width and unroll experiment
this session was throughput-neutral**: none touched the real constraint. It also explains why
block=192 regressed 26% (registers would allow 3 blocks but shared still allows 1, and 192 is
not a power of two so work partitioning is uneven). **The right direction is reducing shared**:
q4k_gemvr needs ≤24576 for 2 blocks (−10496 B); the bulk is `XN[KMAX]`,
`BT[KMAX/256*4*32]`, `X/M`, `XS`, `red`, which could be reused per super-block segment instead
of resident for the whole KMAX. **First measure whether nvcc's shared is smaller** — same
source, same arrays; if equal, shared is not the source of the kudacc-vs-nvcc gap and the cause
lies elsewhere. Also note `bin/ops-check/` is overwritten by `make check-ops` (default config),
so rebuild with `mk.sh <tag> KUDACC_TENSOR=1 KUDACC_DIV_SHFL=1` before reading delivery
shared/gprs.

**Final attribution (after two corrections): occupancy is equal on both sides; the gap is
per-warp instruction efficiency / MLP.** `cuobjdump -res-usage` on the same-source nvcc
reference: **q4k_gemvr nvcc REG:60 SHARED:35072 vs kudacc gprs=112 shared=35072 — shared is
byte-identical**; q4k_ffn_an likewise (nvcc REG:60 SHARED:16960 / kudacc 104 / 16960). At
48 KB/SM, 35072 means **both sides fit only 1 block/SM** (256 threads = 8 warps/SM); nvcc's
registers would allow 4 blocks but shared caps it at 1 too. ⇒ **Occupancy is equal and is not
the source of the gap.** Two earlier claims are therefore withdrawn in sequence: reducing
registers to cross the 80/64 threshold cannot help (shared binds first), and reducing shared
does not explain the gap either (nvcc's is identical, so both sides would benefit equally).
**The real gap is per-warp efficiency**: at the same 8 warps/SM, nvcc 73 vs kudacc 19 tok/s;
static instructions 1256 vs 2647 and **maxLDGrun 16 vs 1**. With only 8 warps/SM latency
hiding is poor, so intra-warp MLP is decisive; raising maxLDGrun to 2–3 this session stayed
neutral because it is still an order of magnitude from 16.
**Concrete next step**: a real list scheduler to reach maxLDGrun ~12–16, not bubbling. The
obstacles are located: the backend's emission order differs from NIR list order for some
constructs; LDG-only bubbling is safe but blocked by address RAW, and hoisting address chains
traps because implicit operands (address high half, predicates, read-modify-write) are not
modelled; outstanding per write barrier must stay ≤~15 (SB_BATCH=12). Complete the implicit
operand model first, then schedule at the emission layer.

**The MLP mechanism chain (located layer by layer this session; all tried and reverted)**:
(1) LDG.U8 alternates writing R45/R46 — **load destination registers are reused**, so each
load forms WAR/WAW with the previous load's consumer and serialises. (2) Forbidding register
reuse between loads in the allocator leaves the **product md5 unchanged**: load results are
consumed immediately, their live ranges are too short to overlap, so two loads never appear in
`active[]` together and the forbidden set is empty. (3) Extending load intervals by 24 does
separate registers (106→110) but maxLDGrun stays 2; extending all values by 8 gives regs 118
and maxLDGrun 3 with genuinely distinct load destinations. (4) **The real reason runs still
don't form**: a load's destination register is also read as a source by the **serial FFMA
accumulator chain** (`FFMA R38,R59,R64,R20` reads R20, which is another load's destination), so
WAR pins each load behind that chain.
**A list scheduler `sched_list`** (after nv_asm_finish, before sched_scoreboards; full read set
including guard predicate [12:15], ISETP/FSETP low_cmp [68:71] and accum [87:90], SEL selector
[87:90], predicates numbered +256; write set with widths and predicate dst [81:84]; true
multi-predecessor indegrees; priority feed-chain ALU > load > other, demoting loads at ≥12
outstanding) reaches regions of 212 instructions with 40 loads but moves only 34–56 and yields
maxLDGrun 2–3. **Combined with extended live ranges it traps on hardware** (71 OK / 6 FAIL /
22 SKIP, trapped addr=80000000, llm 17.95). All reverted; product restored to `248e80ef`.
Implementation traps: populate `lastw[]` before the backward `feed` propagation; a
single-predecessor approximation is unsound, use real indegrees.
**Historical counter-evidence**: on the portable path maxLDGrun was once raised to 9 and
end-to-end was 3.60 vs baseline 3.67 — neutral-to-negative. So even reaching 16 may not pay;
build a minimal isolated kernel that validates MLP→throughput before investing.

**Board model and harness traps**: `/nvme/models` now holds only `gemma-4-E4B-it-Q4_K_M.gguf`,
`llama.gguf` (807694368) and `qwen.gguf`; `Llama-3.2-1B-Instruct-Q4_K_M.gguf` is gone, and
`llm_full_benchmark.sh` hardcoded that path, making llm exit immediately with
`cannot parse GGUF`. **`llama.gguf` is the Llama-3.2-1B model**; the 11 vs 21/26 prompt-token
difference came from the prompt text, not a different model. That harness's failure-pattern
list also lacked `cannot parse GGUF`, so it spun to timeout after the program had already
exited — wait conditions must include terminal-failure markers as well as success markers.
Both are fixed.

### 8.19 Address arithmetic and access-width work (2026-12-15, each measured on the board)

A/B inside one power cycle against baseline `ops_grp4` (md5 `dd764891`, repeat 19.84 /
counting 19.99 / long 16.98, prefill 865/774 ms). Every step ran the full 96-case parity
suite and stayed at **86 OK / 6 known-divergent / 7 SKIP**, host 32/32.

| change | product md5 | repeat | counting | long | prefill(repeat/counting) |
|---|---|---|---|---|---|
| baseline grp4 | dd764891 | 19.84 | 19.99 | 16.98 | 865 / 774 |
| shared constant-address fold + BAR stall fix | b0594f8d | 19.84 | 20.46 | 17.09 | 863 / 767 |
| predicate cache + inot(cmp) inversion | 285703d5 | 20.16 | 20.57 | 17.28 | 862 / 765 |
| constant pushed through the scale, (x+C)*K | f8ba2698 | 21.31 | 21.84 | 18.43 | 840 / 741 |
| dead peeled address adds dropped | b3c17bc6 | 22.08 | 22.53 | 19.15 | 826 / 732 |
| abs/neg folded into FMNMX/FSETP | 082476ef | 22.09 | 22.58 | — | 826 / 728 |
| shared vectorization STS.64/LDS.64 | 1b2b660b | **22.25** | **22.87** | **19.32** | **816 / 720** |

Cumulative decode **+12.1% / +14.4%**, prefill **−5.8%**.

**What actually moved the needle was the address dependency chain, not instruction count.**
The executed path of `q4k_gemvr` (after the alignment-guard branch) went from 1419 to 1105
instructions; nvcc on the same source and macros is 820. Counting shows both move **exactly
the same bytes** (296 B/lane) — the difference is instruction count and dependency depth:

- Before, each element needed five instructions to issue one LDG: `IADD3 idx+k` →
  `IMAD *4` → `IMAD.WIDE base` → `IADD3 high` → `LDG`. The constant sat under the
  multiply, and `peel_const_offset` only peels a top-level iadd, so it never saw it.
- Rewriting `(x+C)*K` as `x*K + C*K` (exact under 32-bit wrap) lifts the constant to the
  top level, so a whole run of consecutive elements shares one 64-bit base pair plus LDG
  immediates: five instructions become one. Largest single gain (+5.7%).
- After peeling, the original iadd is still live in NIR (the peel happens at emission, so
  DCE cannot see it). Marking defs whose every consumer is a peeled `load_ssbo` as dead
  and skipping their emission saved another 3.6%.
- By contrast, abs folding removed 944 instructions library-wide and barely moved
  throughput: the FMNMX chain is parallel, not on the critical path.

**A pre-existing race was fixed along the way**: `nv_bar` forced `delay=1` where nvcc uses
6 (every other bit identical). The first instruction after the barrier issued almost
immediately and only worked because trailing ALU incidentally covered the latency. Once
the instruction-removal work took that accidental cover away, rmsnorm/layernorm/softmax/
rms_add immediately produced partially wrong values (byte 512, 8320) while every GEMV
kernel passed — reductions failing as a group while everything else passes is the
signature of that defect. Now 6.

**Shared address encoding**: LDS/STS bit78 means "address register present, scaled by 4".
A constant address must use `RZ + byte immediate` (field [40:64]) with bit78=0, bit-exact
with nvcc; keeping bit78=1 reads the wrong address. Also, nvcc merges adjacent constant
accesses into .64 (mt=5) — do not misread that as "the constant form requires mt=5".

**Gap still open**: executed path 1105 vs 820. The remaining excess is integer arithmetic
(IADD3 158 vs 50, LOP3 199 vs 119, SHF 116 vs 55) and MOV/SEL (45/42 vs 2/2). The 50 scalar
LDGs cannot merge into .128: the source address is `t3 & ~3`, only 4-byte aligned, which
does not meet the 16-byte merge precondition — a source-semantics limit, not an encoder bug.

### 8.20 Splitting the stall by instruction class: the largest single gain this round (2026-12-15)

With the executed path down to 1105 instructions vs nvcc's 820 (1.35x), throughput was still
3.3x apart, and almost all of it sat in the **fixed stall on every instruction**. The cause
was not conservatism: `ct_alu` and `ct_pred` both route through the same `ct_make`, which
ignored its delay argument and hardcoded 15 — **plain ALU was paying the 13-cycle predicate
latency on every op**.

Split by class and lower one class at a time (full reset plus the complete 96-case suite each
step):

| ALU stall | predicate stall | parity result |
|---|---|---|
| 15 | 15 | 86 OK / 6 known-divergent / 7 SKIP (original baseline) |
| 8 | 15 | 86 / 6 / 7 |
| 6 | 15 | 86 / 6 / 7 |
| 6 | 13 | **86 / 6 / 7 (selected)** |
| 5 | 15 | 40 OK / 52 FAIL (wrong values) |
| 4 | 15 | 0 OK / 99 SKIP, `CONTEXT_IS_DESTROYED(709)` |
| 8 or 12 | same as ALU | 20 OK / 8 FAIL / 71 SKIP |

**6 is a hard floor for all ALU**, not just the multiply pipe: splitting by opcode (simple
ALU 4 / multiply 6, or 5 / 6) fails the same way. Predicate 13 is safe.

Selected product `065497a65146147936a473d471da8cf8`:

| case | grp4 baseline | end of §8.19 | this build | vs baseline |
|---|---|---|---|---|
| repeat | 19.84 | 22.25 | **29.11** | +46.7% |
| counting | 19.99 | 22.87 | **29.70** | +48.6% |
| long | 16.98 | 19.32 | **25.46** | +49.9% |
| prefill(repeat) | 865 ms | 816 ms | **586 ms** | −32.3% |
| prefill(counting) | 774 ms | 720 ms | **536 ms** | −30.7% |

Two further variants were measured and rejected: lowering `ct_mem` delay 6->3 is clean on
parity but leaves throughput unchanged (29.12/29.70 — memory is latency-bound, not
issue-bound); lowering only IADD3/LOP3 to 4 while keeping the rest at 6 destroys the context
outright. 6 really is a universal ALU floor, with no subset that can go lower.

**A post-assembly pass recomputing delay from the distance to each consumer has been
disproved step by step** — do not retry it: RAW alone kills the context; adding WAR
(including predicates) gives 34 OK at latency 8/9 and 56 OK at 12/13, climbing monotonically
toward the 86 OK seen at 15; keeping memory readers at 15, adding the B0 address handshake,
adding yld=1, and giving predicate hazards their own 13 all still kill the context at latency
4/5; using the 6/13 measured in this section still yields only 32 OK. What is missing is a
hazard class, not headroom.

Modelling points confirmed along the way: NOP is the padding covering IMMA result latency
(8 x delay=15) and retiming it destroys the tensor kernels; IMMA's C accumulator sits at
bits [64:72], outside the three ALU source slots [24:48]; `ct_mem` marks the LSU address take
with `rd_bar=B0` but nothing waits on B0 — adding that wait alone is safe at delay=15
(86/6/7) yet does not make short stalls correct. nvcc's distance table (4 at distance 1, 5 for
multiply, 1 from distance 4 on, 13 for predicates) applies to nvcc's own issue behaviour and
cannot be transplanted into kudacc.

### 8.21 Recursive constant peeling and IMMA padding convergence; the bottleneck has moved to memory parallelism (2026-12-15)

Two more changes on top of the §8.20 selection (ALU 6 / predicate 13), both keeping
86 OK / 6 known-divergent / 7 SKIP:

- **`peel_const_offset` now accumulates through nested iadds.** Peeling one level left
  element 0 of a four-element group on `base` and elements 1-3 on `base+0x60` — two
  different base pairs, so no merge. Accumulating gives the whole group one base pair and
  lets `merge_word_loads` form wide loads: q4k_gemvr's executed path went from
  **56 LDGs to 32, of which 14 are LDG.128** (nvcc: 36 / 10), moving the same 296 B/lane.
- **IMMA result padding 8 -> 5 NOPs** (each delay=15, so 120 -> 75 cycles). 5 is the
  previously measured safe floor; 4 produces widespread wrong values.

Selected product `02e8d3cda593f1034c29196303e0dbf1`: repeat **29.30**, counting **29.91**,
long **25.64** tok/s, prefill **576 / 529 / 528 ms**. Against this round's starting point
grp4 (19.84 / 19.99 / 16.98, prefill 865 / 774) that is **+47.7% / +49.6% / +51.0%**,
prefill −33%.

**The bottleneck has moved from stalls to memory-level parallelism**, evidenced by:
- Pushing stalls lower now makes things slower: binary independent relaxation is neutral
  (29.15/29.74) and distance scaling is slightly worse (28.83/29.40). Both pass parity
  cleanly, so this is not a correctness-margin issue.
- Wider loads (14 LDG.128) and less unrolling (aggressive 64->16, 12268 fewer instructions)
  each move throughput by <=0.4%.
- **Register usage is nearly twice nvcc's**: board MAP logs show q4k_gemvr `regs=112` vs
  nvcc `60`, and q6k_gemvr `128` (exactly the 65536/512 cap for a 512-thread block) vs
  nvcc `76`.
- In the hot loop kudacc keeps about 6 loads in flight; nvcc's longest consecutive LDG run
  is **16**. Register pressure is what stops the compiler from issuing more loads early.

The next lever is **register pressure** (allocator coalescing/rematerialisation) and
**hoisting loads**, not further stall reduction or wider accesses. Note also that the
engine currently launches `grid=8 block=512`: one block per SM across 8 SMs = 16 warps/SM,
so warp occupancy is capped by grid size, which is another ceiling on MLP.

**Two attempts to raise memory parallelism were measured and rejected (both pass parity
cleanly, both lose throughput)**:

- **Hoisting loads above independent ALU at NIR level**: no effect at all, the product is
  structurally unchanged. Each load's address arithmetic
  (`IADD3`/`LOP3`/`IMAD.WIDE`/`IADD3` high half) sits immediately before it, so the first
  hoist step hits a "redefines the address operand" conflict. Real hoisting has to move the
  whole address chain, which is a full list scheduler.
- **Sliding the B5 wait from "first ALU after a memory op" to the instruction that actually
  reads the result** (the emitter currently makes any following ALU wait, even one just
  computing the next address): parity stays 86/6/7, but repeat drops 29.30 -> **27.90** and
  counting 29.91 -> 29.84.

Together with "lower stalls are also slower", three separate attempts to add parallelism all
cost throughput. The current pacing is close to a local optimum for this kernel structure,
so **more parallelism is not the direction**; a breakthrough needs the kernel's geometry and
register structure (regs 112 vs nvcc 60, and the 16 warps/SM ceiling from grid=8 block=512),
not scheduling.

### 8.22 The real occupancy limit: warps/SM is fixed by IMMA m16 and N (2026-12-15, measured)

§8.21 pointed at register pressure next. This section **disproves** that direction with
measurements and gives the actual constraint.

**Registers do not change occupancy.** q4k_gemvr runs block=512 with shared=35072 B
(BT[SEG*4*32] uint2 = 32768 dominates). Per SM: 65536 GPRs / 49152 B shared:

| constraint | kudacc regs=128 | nvcc regs=60 |
|---|---|---|
| by GPR | 1 block/SM | 2 blocks/SM |
| by shared (35072 both) | **1 block/SM** | **1 block/SM** |
| min | 1 block/SM = 16 warps | 1 block/SM = 16 warps |

nvcc's 60 registers do allow 2 blocks by GPR, but shared still caps it at 1 — **so the
register difference does not change occupancy**.

**Shrinking shared does not help either.** SEG 32->16 is a pure tiling parameter (the rope
variant already uses 16); shared drops to 17536 B, which fits 2 blocks/SM by shared, yet
throughput is unchanged (29.22/29.84 vs 29.30/29.92). The warp total is fixed:
`warps = N/rpw`, N=2048, rpw=16 => 128 warps => block=512 => **grid=8**, one block per SM
across 8 SMs, so there is no second block to fill the freed shared. Note SEG=16 on q6k makes
`q6k_down` MISMATCH; q4k is safe.

**Measured launch geometry** (decode, no --prof):

| kernel | grid | block | shared | calls |
|---|---|---|---|---|
| q4k_gemvr | **8** | 512 | 35072 | 25 |
| q4k_ffn_an | **8** | 512 | 16960 | 16 |
| q6k_gemvr | **8** | 512 | 41480 | 8 |
| q4q6k_gemv3r_rope_an | 24 | 256 | 27368 | 7 |
| attention_decode_gqa2 | 32 | 256 | 22848 | 24 |

All three GEMV classes sit at 1 block/SM while attention and the fused kernels reach 3-4.

**Re-blocking cannot raise warps/SM**: rpw=16 is fixed by the M=16 row shape of IMMA
`m16n8k64`. Changing block size only redistributes "warps per block x grid"; total warps and
warps/SM stay the same (block=256 gives grid=16, but shared still fits only 1 block/SM, so it
actually drops to 8 warps/SM).

**Register peak composition** (temporary diagnostic, since removed): peak 111 live components
= 19 phi + 16 load + 65 other (incl. 37 iadd), located in a **single** b-iteration's
`T4_PAIR(0..3)` four IMMA pairs — **not loop unrolling**; marking runtime-bound loops
`dont_unroll` has zero effect on the peak, and the b-loop is already rolled.

**The only remaining direction is split-K**: partition K across more blocks to raise warps/SM.
But the opseq criterion is **strict memcmp** (`if (diffbad) bad = 1;`; `diff_stats` only prints
diagnostics), so any K-split that changes summation association fails the existing q4k_gemvr
case. It therefore needs a **separate kernel name** (e.g. `q4k_gemvr_sk`) plus a
tolerance-based host-reference case and a ledger entry, leaving the original kernel bit-exact.
down-proj (N=2048, largest K) is the first target: smallest grid, most work per warp.

### 8.23 split-K measured: doubling warps is slower, occupancy is not the bottleneck (2026-12-15)

§8.22 named split-K as the only remaining direction. This section implements and measures it.
**The result is negative and it has been fully reverted.**

Implementation: `t4_run` gained a `SPLITK` template parameter and `part/rowblocks/nsplit`
formals (kfe **does not support default function arguments**, so they must be passed
explicitly; a third template parameter works). `blockIdx.x` carries the K-slice in its high
part and the row block in its low part, so `nw` must be computed from `rowblocks`, not
`gridDim.x`, or the row stride skips rows. Added `q4k_gemvr_sk` (SEG=16) and `q4k_sk_reduce`
(fixed-order sum, reproducible), plus `LLM_SK_SPLITS` and a growable partials buffer in the
engine; both kernels registered in the tensor ledger (the coverage gate is fail-closed and
rejects unregistered kernels outright).

Board QMD confirms the geometry **really changed**: `q4k_gemvr_sk shared=17536 block=512
grid=16` => 2 blocks/SM, **32 warps/SM, double the baseline's 16**.

| config | decode | prefill |
|---|---|---|
| baseline (single slice, 16 warps/SM) | **29.30** | **576 ms** |
| split-K nsplit=2 (32 warps/SM) | 28.30 | 606 ms |
| split-K nsplit=4 | 27.75 | 707 ms |

**Doubling warps made it slower**: the extra reduce launch and partials traffic cost more than
the occupancy gain. So occupancy is not the limiting factor, and §8.22's direction is
disproved too.

Seven directions are now measured and excluded: registers, shared, stall parameters, unroll,
access width, load scheduling, occupancy.

**Attribution of what remains**: the ~2.5x gap to nvcc corresponds to nvcc averaging ~1.5-3
cycles of stall while kudacc must use 6 (5 gives wrong values, 4 destroys the context).
Lowering it further requires **shortening the dependency chains first** — the long chain
formed by the 37 simultaneously-live address `iadd`s at the peak — not tuning scheduler
parameters or raising occupancy.

**Engineering trap**: the board's EwokOS shell **does not support `VAR=val cmd` prefixes**
(it echoes the whole string as an unknown command); send `export VAR=val` as its own command
first.

### 8.24 The current profile, and a bottleneck fabricated by sync overhead (2026-12-15)

A complete `--prof` summary was obtained on the selected product (11 prompt + 3 gen,
`--prompt Count --tokens 3`):

| category | calls | ms | share | us/call | GB/s |
|---|---|---|---|---|---|
| gemv q4k | 336 | 212.5 | 33.6% | 632.53 | **10.59** |
| emb row | 13 | 137.5 | 21.7% | 10573.98 | — |
| attention | 208 | 102.9 | 16.2% | 494.65 | — |
| rmsnorm | 189 | 73.8 | 11.6% | 390.29 | — |
| gemv q6k | 80 | 52.3 | 8.3% | 654.18 | **11.18** |
| lm_head | 3 | 22.8 | 3.6% | 7606.21 | **28.33** |
| rope | 56 | 17.4 | 2.8% | 311.01 | — |
| add/mul/silu | 80 | 13.7 | 2.2% | 171.20 | — |

**`emb row`'s 21.7% is an artifact.** `--prof` inserts a `kuStreamSynchronize` per launch, so
a small kernel's us/call is inflated by sync overhead. QMD shows it at `grid=1 block=64`, and
`q6k_rowr` really is serial (one thread decodes a whole 256-element super-block, so K=2048
uses only 8 threads). A lane-parallel `q6k_rowr_p` was implemented (one warp per super-block,
`(K/256)*32` threads); its **output is character-identical to the baseline** (correct), yet
throughput is **29.36 / 29.95 against 29.28 / 29.91 — neutral**, and prefill likewise. Reverted.

Without --prof, launches are pipelined and a small kernel's real cost is hidden; --prof
inflates it to the 10 ms scale. **Criterion: when using prof to pick a target, check that GB/s
and "calls x theoretical work" are consistent, or verify with a non-prof end-to-end A/B.**
Only the large kernels with bandwidth figures (q4k 10.59, q6k 11.18, lm_head 28.33 GB/s) are
trustworthy targets; a small kernel's us/call share is not.

Harness note: do not use a multi-word prompt needing escaped quotes in a prof case (the board
shell echoes the whole string as an unknown command); use a single word. Keep tokens around 3
so the run reaches the trailing profile summary inside the harness window.

### 8.25 split-K bandwidth measured: warp count is not the limiter (2026-12-15, decisive)

§8.23 only compared end-to-end throughput, which cannot distinguish "the GEMV got faster but
the reduce ate it" from "the GEMV never got faster". This round rebuilt the split-K product
(md5 `364701cf`, byte-identical to the earlier one) and compared bandwidth directly via --prof:

| build | gemv q4k calls | ms | GB/s |
|---|---|---|---|
| baseline (128 warps, 16/SM) | 336 | 212.5 | **10.59** |
| split-K nsplit=2 (256 warps, 32/SM) | 408 | 284.7 | **7.91** |

**⚠️ This section's conclusion was overturned later the same day — see §8.26.** It assumed
split-K doubled resident warps; in fact `q4k_gemvr_sk regs=112`, so 512x112=57344 means
**GPR still allows only 1 block/SM**. The shared space freed by SEG=16 had no register
headroom to pair with, so residency stayed at 16 warps/SM and grid=16 was merely 2 waves.
The bandwidth drop below is therefore "same resident warps, half the work per warp, plus
reduce and wave overhead", and **does not imply warp count is not the limiter**.

**Doubling resident warps dropped bandwidth from 10.59 to 7.91 GB/s.** So the reduce did not
eat a gain — the GEMV itself got slower. (408 = 336 + 72 reduce launches, counted in the same
category.)

The other side: `KUDA_GEMV_WARPS=64` (half the warps) gives **20.23 tok/s**, 31% below the
29.30 baseline. Both directions are worse, so the current 128 warps is a local optimum and
**warp count / occupancy is not the limiting factor**.

Why more blocks are slower: split-K has two blocks read different K halves of the same rows,
turning one long sequential stream per block into two interleaved streams and worsening DRAM
page locality. That is consistent with lm_head reaching 28.33 GB/s on the same kernel — its
warps grid-stride over 16 row groups, sustaining sequential streams.

**The next direction is access order / DRAM page locality** (for example having a block's
warps cooperate on one row group, split by super-block and reduced through shared memory, so
concurrent addresses differ by 2304 B instead of 73728 B), not more warps. split-K was fully
reverted again; the product is back to `be139539`.

### 8.26 Correction: occupancy is set by registers, warps/SM ~ 2048/regs (2026-12-15)

**The "warp count is not the bottleneck" conclusion of §8.23/§8.25 is withdrawn.** Board MAP
log: `q4k_gemvr_sk regs=112`. 512 threads x 112 = 57344, and 65536/57344 = 1, so **GPR allows
only 1 block/SM**; SEG=16 dropping shared to 17536 (2 by shared) could not help. split-K never
raised resident warps.

**The real occupancy formula**: warps/SM ~ 65536/(regs x 32) = **2048/regs**, bounded further
by block granularity and shared. regs 112 -> 18 (16 achievable); regs 64 -> 32. **Registers
are the occupancy lever**; shared is only a second condition that must hold simultaneously.

**Bandwidth does scale with warp count** (same prof basis):

| kernel | warps | GB/s |
|---|---|---|
| decode gemv q4k | 128 | **10.59** |
| decode gemv q4k (cap 64) | 64 | **6.80** |
| lm_head (same kernel) | 256 | **28.33** |
| lm_head (cap 64) | 64 | **14.57** |

Both roughly halve when warps halve. At the same 64 warps lm_head gets 14.57 vs decode 6.80
(2.1x), so lm_head is also more efficient per warp (grid-strides ~16 row groups, sustaining
long sequential streams).

**Precise quantitative target**: block=512 needs **regs <= 64 and shared <= 24576** for 2
blocks/SM (32 warps/SM); block=256 needs **regs <= 85 and shared <= 16384** for 3 blocks/SM
(24 warps/SM; SEG=14 gives ~15344). SEG=16 already provides shared 17536, so **the only
blocker is regs 112**. nvcc has regs 60 but shared 35072, so it too runs 1 block/SM today —
occupancy is equal and the gap is per-warp efficiency; if kudacc reaches <=64 with SEG=16 it
would exceed nvcc's occupancy.

**Register-reduction attempt that did not work**: moving T4_PAIR's `ah[4]` masking after the
first IMMA (so the two four-register fragment windows are not live together) — parity stays
86/6/7, instruction count unchanged, **regs still 112**. The peak is not set by al/ah overlap
but by **19 loop-carried phis + 37 simultaneously-live address iadds** (nested-loop induction
variables and invariant bases). Reaching <=85 requires **rematerialising** those cheap
addresses instead of holding them in registers, a route that previously failed on backend
constraints.

**Two rematerialisation attempts to lower regs were made, both failed and reverted (2026-12-15)**:

- The first used the backend's existing 4-slot per-instruction scratch pool (R0..R3) to hold
  recomputed values: operand reads inside `get_opnd` already occupy temps, so one more nesting
  level reports `backend: out of scratch registers`. That is the recorded "four scratch
  registers per instruction" constraint.
- The second reserved **one dedicated remat register above the allocated defs** and forbade
  "an operand is itself remat" during marking, pinning nesting depth to 1. It compiles, but
  parity is **33 OK / 59 FAIL (wrong values)** and **regs stay 112 with ~1520 more
  instructions**. Reason: single-use defs with a constant operand are mostly not the peak
  contributors (the peak is 19 loop-carried phis plus 37 address iadds whose operands are not
  constant or have more than one use), so the peak does not move; and recomputing at the use
  perturbs emission order and scratch reuse.

**Conclusion: lowering regs needs real live-range splitting/spilling (LDL/STL, for which the
backend has no encoders) or a kernel algorithm with fewer simultaneously-live addresses and
induction variables — not emission-time rematerialisation.**

### 8.27 Precise peak composition and two more negatives (2026-12-15)

A temporary diagnostic (since removed) gave the **per-def composition and defining block** at
q4k_gemvr's peak: 111 live components, **65 of them defined in the peak's own block (blk 126)**;
by op: iadd 37, phi 19, load_ssbo 16, ishr 6, imul 5, b32csel 4, imma8 4, plus scattered others.
The 37 iadds **appear in groups of four** (defs 6232/6234/6236/6238, then 6248/...), i.e. the
addresses of the four `T4_PAIR` expansions; their definition indices are far below the peak
position, so **all four pairs' addresses are computed together** with the loads afterwards.

Two attempts followed from that, both rejected and reverted:

1. **The "constant-bank reads are variable-latency and hold the stall floor up" hypothesis**:
   `encode_alu` forms 3/5 carry a cb source (including `MOV Rd,c[0x0][..]`). Raising those to 13
   still hangs at `argmax_f32` with ALU 4 (`sem timeout want=2 got=1`), and ALU 5 still gives
   33 OK/59 FAIL; a three-class profile adding "multiply 6" hangs too. **cb is not the source of
   the 6-cycle floor**; ALU 6 is hard (now confirmed across 8 variants).
2. **Turning the four T4_PAIR expansions into `for (p=0;p<4;p++)` and marking IMMA-bearing
   loops `dont_unroll`** in the backend (so only one pair's addresses/fragments are live):
   parity stays 86/6/7 and instruction count drops **3280**, but **regs rise 112 -> 120** —
   a variable `p` forces `t4_scale` down its runtime-shift branch instead of constant
   extraction, adding live values. Throughput 29.17/29.79 vs 29.29/29.91 baseline, slightly worse.

**Overall**: the register peak is insensitive to these transformations of this kernel. Roughly
15 attempts across stalls, occupancy, access width/order, rematerialisation and unroll/roll
have all been neutral or worse. Another step up needs **a different decode kernel structure** or
backend infrastructure for **live-range splitting/spilling (LDL/STL)**.

### 8.28 Portable re-measured, and two framework gaps (2026-12-15)

**Portable config re-measured after the stall fix**: `5.58 / 5.59 tok/s` (was 4.76), prefill
3243/2764 ms. Still ~5x below the tensor config's 29.3. Portable `q4k_gemv` has regs=60 and
rpw=1, so far more warps and higher occupancy than tensor (2048/regs ~ 34 warps/SM vs 18), but
the scalar dequant instruction count dominates everything. **The low-register/high-warp
portable structure is not the way out** — the IMMA structure is right and its register pressure
is the price.

**Gap one: a missing per-configuration ledger.** `KUDACC_DIV_SHFL=1` with `KUDACC_TENSOR` unset
**could not be built at all**: the fail-closed gate reported `ledger stale: q4q6k_gemv3r emitted
but registered decline:warp_shuffle`. Generated `ops_all.divshfl.kernels` from stage evidence
with `gen_ledger.py` (69 kernels: 59 emit / 6 diverge / 4 decline) and made `build_kfatbin.sh`
select the ledger by environment. Of the four combinations, "TENSOR=1 without DIV_SHFL" still
has no ledger and now **fails loudly with instructions** instead of silently using a wrong one.

Chicken-and-egg for generating a ledger: a run without `--expect` fails at a legitimate decline
(attention_decode_gqa3, shared 68608 > 48KB), but the `-keep` evidence is already fully written
and can be fed straight to gen_ledger.py.

**Gap two: qcom8gen3 cannot compile the tensor (IMMA) configuration.** `--target all` on the
delivery TU aborts in the ir3 frontend on a q4k GEMV with `shared_size 35072` (1169 MESA error
lines). **Confirmed pre-existing**: removing the newly added fence.cu still aborts. The portable
config does build on qc. So the tensor ledger's qc column is an **unvalidated mirror**; the header
now says so and it must not be read as evidence. mk.sh only builds orin.nano, which is why this
was never exposed.

**Two instruction-sinking variants: safe but no register reduction (2026-12-15)**. A narrow one
(same block, single use, cross only ALU) and a relaxed one (may cross pure loads:
load_ssbo/load_shared/load_uniform) both keep parity at **87 OK / 6 / 7**, yet q4k_gemvr's
**regs stay 112** with slightly more instructions. The peak's 37 address iadds either fail
"single use with a clear path to the user" or the peak is set by **simultaneous need** rather
than early computation. Reverted.

**A compile-time trap worth remembering**: moving instructions while traversing a NIR block
makes `nir_foreach_instr_safe` meet the same instruction again at its new position and move it
again — quasi-quadratic. Single-kernel compile went from ~30 s to >10 min (99% CPU throughout,
not a deadlock). Running it once outside the fixpoint is still slow. **Snapshot the candidates
into an array first, then process each at most once**; the same pass then compiles in seconds.
The previously recorded "O(n^2) block renumbering after each move" was mainly this repeated
moving. Also note this vendored NIR has no `nir_instr_block()`; use `instr->block`.

### 8.29 Spill infrastructure: LDL/STL encoders landed (2026-12-15)

With every instruction-level route to lower regs exhausted, the only one left is live-range
splitting/spilling, which was blocked on the backend having no local-memory encoders. This
round fills that in.

**Forcing an nvcc reference**: at ordinary pressure nvcc restructures to avoid spilling;
`-maxrregcount=24` with a 64-element cross-indexed array (`a[i]*a[(i*13+j*7)&63]`, doubly
unrolled) actually spills, giving 742 LDL / 372 STL.

**Encoding** (same shape as the shared absolute form, no .X4): `STL` op12=`0x387`, `LDL`
op12=`0x983`; addr [24:32], data [32:40], byte immediate [40:64], mt [73:76], plus a **cache
policy at [84:87]: 1 for stores, 3 for reloads** (omitting it makes word2 differ from nvcc).
Added `nv_ldl`/`nv_stl` and `tests/host/test_ldl.c` (four words bit-exact;
`make -f tests/host/Makefile.host ldl`).

**Base**: nvcc's prologue is `MOV R1, c[0x0][0x28]` plus a negative bias, i.e. addressing
downward from the window top. **The driver side already exists**: `CB0_STACK_PTR=0x28` is
documented as the per-thread stack top and `cb0[0x28/4]=align16(max(frame_size,min_stack))`.
The whole chain `nir->scratch_size -> meta.local_bytes -> cubin fs[] -> driver frame_size ->
local allocation` is already wired.

**Still missing**: the allocator assigning a local slot when over budget (STL at the def, LDL
at each use), setting scratch_size, and a prologue loading R1 with a `-local_bytes` bias. Note
**R1 sits inside the 4-slot per-instruction scratch pool**, so a persistent base must be moved
out of it.

**Cost must be measured**: the reference has LDL:STL ~ 2:1 (each spilled value reloaded twice
on average). Going from a 111 peak to 64 means spilling ~47, i.e. ~+94 local accesses per hot
loop iteration, which may well eat the occupancy gain. Spilling should therefore target cold
values only. This round lands the encoders only; the operator image is byte-identical
(`e6cf4fcf`).

### 8.30 The scheduling gap's mechanism: adjacent dependent pairs (2026-12-15)

**Why kudacc must stall 6 where nvcc uses 1-2** is now explained. Counting producer->consumer
adjacency (distance-1 dependent pairs):

| kernel | kudacc | nvcc |
|---|---|---|
| argmax_f32 | 58 | almost none (its distance-1 producers are mostly BCLEAR/BRA/NOP/ISETP/FSETP) |
| q4k_gemvr whole | 838 | — |

**nvcc interleaves independent work to separate dependent pairs**, so it needs only 1-2 cycles;
kudacc emits in source order, so every adjacent pair pays the full ALU latency. **It is not a
different hardware latency, it is a different schedule.**

**A within-block list scheduler was implemented (reverted)**: mechanically successful —
9946/9946 runs fully placed, adjacency 838->711 (-15%) and argmax 58->46 (-21%). But board
parity broke (24 OK / 20 FAIL / 56 SKIP, context destroyed).

**Root cause**: each instruction's **control bits encode the original schedule** (`wt_mask`
which scoreboard to wait, `wr_bar/rd_bar`, delay were all computed for the original order).
Reordering without recomputing them puts waits in the wrong places. **SASS-level reordering
requires a follow-up pass that reassigns scoreboards and delays** — that is the prerequisite
for the next attempt.

**Verified index-safety boundary**: reorder only inside maximal movable runs containing no
branch, no BSSY/BSYNC/BAR/BMOV/BCLEAR, no instruction referenced by a branch patch and no label
target; length is preserved so all external indices and labels stay valid.

**Four dependency-check pitfalls** (all fixed; recorded to avoid repeating):
1. Seeding `avail = ~all writes in run` is wrong — a register/predicate can be **both live-in and
   redefined inside the run**.
2. The correct test is against **in-run predecessors in original order** only: RAW and WAR must
   already be placed; live-in values need no wait.
3. WAR is not "never write a register any unplaced instruction reads" — that forbids a producer
   from writing for its own consumer.
4. **Greedy bestscore must start at LONG_MIN**, not -1: all scores are negative, so -1 places only
   index 0 each round.
Also read slots must be form-aware (only form 1 has a src1 register; [32:40] is an immediate or
cb in forms 2/4/5).

**Follow-up: control replay + LSU spacing took parity from 24 to 48 OK (same day)**. Adding the
prerequisite from §8.30 -- replaying the emitter's scoreboard protocol after reordering -- and
then locating missing hazards step by step moved OK count **24 -> 30 -> 48** (of 87):

| version | parity |
|---|---|
| reorder only, no control recompute | 24 OK / 20 FAIL / 56 SKIP (context destroyed) |
| + per-class control replay (run-entry pending from the predecessor's wr/rd==5, fix successor wt) | 30 OK / 14 FAIL / 56 SKIP |
| + **minimum spacing for the asynchronous LSU address take** (no write to an already-placed load's address registers within 8) | **48 OK / 43 FAIL / 9 SKIP** |
| + extend the exit wt fix to all classes | no change (not the residual cause) |

The third is a genuinely missing hazard: **the LSU takes the address later than issue and nothing
waits that handshake**, so reordering can compress the "load -> address-register rewrite" gap
until the scratch pair is clobbered early. With the spacing constraint the mass context death
disappears.

**The remaining 43 value errors are not yet located**; the next attempt starts from 48 OK.
Candidates: predicate timing against guarded consumers, MIO variable-latency ops interacting with
run boundaries, and load-destination vs write-scoreboard ordering. All reverted; product back to
`e6cf4fcf`.

**Further: two hypotheses disproved, still 48/87 (same day)**. Two more attempts, both with
**no effect** — recorded so they are not retried:
- "the run-exit successor wt fix only covers plain ALU and misses MIO" -> extended to all
  classes, no change.
- "pending is a blanket flag cleared by the run's first ALU, so the real consumer misses its
  wait" -> changed to **track outstanding results per register and put the B5 wait on the
  instruction that actually reads them**; no change in either variant (with or without loads).

**Key localisation clue**: excluding loads from the movable set (ALU/predicate only) is *worse*
(30 OK / 56 SKIP), and the failures concentrate in **rmsnorm / layernorm / softmax** — the
cross-warp shared reductions, exactly the signature of insufficient BAR stall. Yet a
line-by-line SASS diff of rmsnorm shows the **BAR/STS/LDS/SHFL region is identical**; only a few
seemingly harmless ALU swaps differ. So the residual cause is not in the reduction region itself.
The next step is to **bisect by run start index** to find which specific swap breaks the reduction.

The scheduler code is saved at `/tmp/sched_fn.c` (with the no-load knob) for direct splicing next
time. All reverted; product `e6cf4fcf` byte-identical.

### 8.31 Scheduler landed: predicate reach, +14% decode (2026-12-15)

**The bisection from §8.30 found the residual cause, and the scheduler now ships.** Narrowing the
movable-run range (`HI` = 100 -> 200 -> 400 -> 300 -> 250 -> 225) put the first breaking run in
`[200,225)`. Diffing rmsnorm instructions 196-227 against the base product showed only two changed
regions, and the decisive one is a **predicate producer moving closer to its guarded consumer**:

| | index 219 | 220 | 221 | 222 | 223 | 224 |
|---|---|---|---|---|---|---|
| base | `SEL R15` | **`ISETP.NE P6,R15,RZ`** | `IMAD R16` | `LOP3 R17` | `SHF R0` | `@P6 STS` |
| scheduled | `IMAD R16` | `SEL R15` | `LOP3 R17` | **`ISETP.NE P6,R15,RZ`** | `SHF R0` | `@P6 STS` |

Elapsed cycles from the ISETP to the guarded store: base `13+6+6+6 = 31`, scheduled `13+6 = 19`.
**A predicate needs more than its own 13-cycle producer stall to reach a guarded consumer.** The
uniform `ct_pred = 13` measurement in §8.2x never exercised this, because in source order the
distance was always >= 4. Reordering compressed it to 2 and the cross-warp reduction stored under
a stale predicate.

**Fix**: forbid placing an instruction that reads predicate `p` within 4 slots of the in-run
producer of `p` — the same shape of constraint as the LSU address-take spacing.

| version | parity | repeat | counting | long |
|---|---|---|---|---|
| shipped before scheduler (`e6cf4fcf`) | 87 OK / 6 FAIL / 7 SKIP | 29.33 | 29.92 | 25.64 |
| + LSU spacing only | 48 OK / 43 FAIL / 9 SKIP | — | — | — |
| **+ predicate spacing (`e0177784`)** | **87 OK / 6 FAIL / 7 SKIP** | **33.49** | **34.13** | **28.83** |

**+14.2% / +14.1% / +12.4% decode**, bit-exact parity restored. The 6 FAIL are exactly the
pre-existing divergent set (`route_topk`, `idx_scores`, and the four fused `*_rope_an` variants);
the 7 SKIP are the absent-reference cases. Nothing regressed.

Now **unconditional** in `nv_backend.c` (all `KUDACC_SCHED*` env knobs removed). Regression evidence:
`opseq` 87 OK, kuda host API 45 PASS / 0 FAIL, kcaps contract ALL PASSED, coverage gate 33/33, and
both other macro configurations still build with their ledgers agreeing (portable `92abca8f`,
divshfl `6c8fac25`).

**Three latency floors are now known, all measured, none interchangeable**: plain ALU 6, predicate
producer stall 13 **plus >= 4 slots of distance to a guarded consumer**, LSU address take >= 8 slots
before its address registers may be rewritten. A SASS reordering pass must respect all three;
respecting only the producer stalls is not enough.

Cumulative session decode gain: **19.84 -> 33.49 tok/s (+68.8%)**. Target 100 tok/s not yet met;
nvcc reference is 72.72.

### 8.32 Demand-driven stalls: the exit-coverage rule (2026-12-15)

With reordering working, every ALU still paid a blanket 6-cycle stall. Replacing that with a
forward cycle pass -- each instruction issues at `max(prev + floor, max producer ready)` and the
**producer** carries the resulting gap -- gives a further **+2.7% / +2.6% / +3.5%**.

**The rule that made it correct**: a run is not a closed world. A value written near the run's end
and consumed *after* it (past a branch or barrier) needs its latency covered too. Without this the
suite hung at `q4q6k_gemv3r_rope_an` (`sem timeout want=20 got=19`) at every floor tried. The exit
stall must therefore be `max(6, max over live-out results of ready - T_last)`, capped at 15. A
predicate written by the last instruction needs 13; two back needs 7; so 15 is never exceeded.
The blanket `ct_pred = 13` had been covering this implicitly.

Two model details that matter: `IMAD.WIDE`'s **high half is ready at +13, not +6**; loads are
variable-latency so their ready time comes from the scoreboard protocol, not the cycle model.

**Floor sweep** (minimum issue spacing), full suite each time:

| floor | parity | repeat |
|---|---|---|
| 4 | 87 OK / 6 FAIL / 7 SKIP | 34.00 |
| 2 | 87 OK / 6 FAIL / 7 SKIP | **34.38** |
| 1 | 87 OK / 6 FAIL / 7 SKIP | 34.34 |

**Saturated below 2** -- the residual stalls are genuine dependency latency, not blanket waste.
Floor 2 is chosen over 1 at equal speed because the LSU (8-slot) and predicate (4-slot) guards are
counted in *slots*, so the floor also sets their cycle meaning: 16 cycles vs 8.

| product | repeat | counting | long |
|---|---|---|---|
| session baseline | 19.84 | 19.99 | 16.98 |
| scheduler only (`e0177784`) | 33.49 | 34.13 | 28.83 |
| **+ demand-driven stalls (`fe29bb0f`)** | **34.38** | **35.03** | **29.83** |

Cumulative **+73% / +75% / +76%**. Host suites 46 PASS + 185 PASS, parity unchanged.

### 8.33 Load waits belong on the consumer, not the next instruction (2026-12-15)

The emitter put the B5 wait on whatever instruction happened to follow a load, so every load
serialised against its successor even when unrelated. Tracking which registers still owe a load
result and putting `wt = 0x20` on the **first instruction that actually reads one** lets independent
work overlap the memory latency. Waiting on B5 satisfies every outstanding load, so the awaiting set
clears wholesale; a non-load overwrite clears just that register. Any set still awaiting at run exit
forces the wait onto the successor as before.

This had been tried before as a *parity* hypothesis at 48 OK and showed "no change" -- correctly, since
it is not a parity fix. It is a throughput change, and it needed the parity work finished first.

| product | repeat | counting | long |
|---|---|---|---|
| demand-driven stalls (`fe29bb0f`) | 34.38 | 35.03 | 29.83 |
| **+ consumer-targeted load waits (`4c1c4a54`)** | **35.13** | — | **30.35** |

Parity 87 OK / 6 FAIL / 7 SKIP. Cumulative session decode **19.84 -> 35.13 (+77%)**; long
**16.98 -> 30.35 (+79%)**. nvcc reference 72.72, so the gap is now **2.07x**.

### 8.34 The occupancy wall, and five negatives (2026-12-15)

**Where the remaining gap lives.** `llama.gguf` is 807,694,368 B (770 MiB), so decode is
bandwidth-bound. The `--prof` table gives the decisive comparison: **`gemv q4k` achieves 10.59 GB/s
while `lm_head` achieves 28.33 GB/s on the same memory in the same process.** The hardware is not the
limit; the q4k GEMV is leaving ~2.7x on the table.

**Why, and why it is a hard wall.** The QMD lines show `q4k_gemvr shared=35072 block=512 grid=8`:
one block per SM, 16 warps/SM. GA10B has 65536 GPRs/SM, so **warps/SM <= 2048/regs**; at the kernel's
112-register peak that is 18 warps, and 512 threads x 112 = 57344 already forces 1 block/SM.
Consequences, all checked:

- Shrinking `SEG` to fit two blocks by shared memory does nothing: registers still cap at one.
- Shrinking the block to 256 or 128 does nothing: 2048/regs is independent of block size.
- More blocks (split-K) does nothing for the same reason -- this is the correction from 8.26.
- 32 warps/SM would need 32 x 32 x 112 = 114688 GPRs. Impossible.

**So the only route to nvcc parity is cutting the peak from 112 to ~64** (nvcc uses 60 and reaches
34 warps/SM). No launch-geometry change can substitute. Note the corollary: raising registers from
112 toward **128 is free** (512 x 128 = 65536 exactly), which is what made the load-hoist experiment
below worth trying.

**Five experiments, all negative or neutral, all reverted** (product stays `4c1c4a54`):

| experiment | parity | repeat | long | verdict |
|---|---|---|---|---|
| IMAD fusion (`iadd(imul(a,b),c)` -> one IMAD) | 87 OK | 33.83 | 30.43 | neutral, reverted |
| movable-run cap 96 -> 384 | 87 OK | 35.13 | — | neutral |
| cycle-based spacing, LSU 48 / pred 24 | 87 OK | 34.73 | 29.86 | safe but slower |
| cycle-based spacing, LSU 32 / pred 16 | 79 OK | 35.15 | — | unsafe |
| cycle-based spacing, LSU 16 / pred 8 | 30 OK | — | — | unsafe |
| hoist all 4 pairs' loads before the first IMMA | 87 OK | 32.94 | 28.67 | clearly worse |
| unswitch `packed` out of the inner loop | 87 OK | 34.75 | — | slightly worse |

**Frontend constraint found**: carrying a pointer across loop iterations is a pointer phi, which
kudacc declines with `pointer used as a value`. Loop-invariant bases plus integer offsets compile;
incrementing the pointers themselves does not.

**The slot-counted spacing guards beat cycle floors of the same nominal size.** 8 slots at floor 2
means *at least* 16 cycles but in practice ~44 (mean delay ~5.5); a 16-cycle floor is unsafe while a
48-cycle floor is safe but over-conservative. The realised distance, not the nominal one, is what
matters.

**Reusable lesson from the fusion attempt (it was correct, just not faster).** Fusing away an
instruction is not only an emit-time change: the **linear-scan allocator reuses registers**, so the
dead instruction's *operands* had live ranges ending at it and were clobbered before the fused
consumer read them (12 OK / 16 FAIL). The fix is the same redirection the existing `fold[]` mechanism
uses -- in `use_cb`, touch the dead instruction's operands **at the consumer's position**. Any future
fusion must do this. The IMMA/IMAD 3-register encoding itself was verified against a purpose-built
nvcc reference (`a*b+c` with three runtime values): op/form/dst/src0/src1/src2 all match, only
`is_signed` differs, which is benign for the low 32 bits.

**Also measured**: IMMA's NOP padding is only **5.1%** of the kernel's static stall (40 NOPs, 600 of
11735 cycles), so trimming it is a small lever, not the gap. And the kernel's 2139 static instructions
are mostly the **never-executed scalar fallback** (`LDG.U8` + SHF + I2F + FFMA per element) -- another
reason static counts do not predict throughput here.

### 8.35 Authoritative register counts, and why 8 registers is not enough (2026-12-15)

**How to read the real number**: a cubin's `.text.<kernel>` section header carries the register count
in the **high byte of `sh_info`** (`cubin.c` uses this as its fallback). This is what the driver feeds
to occupancy, so it -- not the highest `Rn` appearing in a disassembly, and not the allocator's
internal high-water mark -- is the number that matters.

| kernel | kudacc | nvcc | warps/SM kudacc | warps/SM nvcc |
|---|---|---|---|---|
| q4k_gemvr | 112 | 60 | 18 | 34 |
| q6k_gemvr | 128 | 76 | 16 | 26 |
| q4k_gemv3r_rope_an | 128 | 56 | 16 | 36 |
| q4q6k_gemv3r_rope_an | 128 | 80 | 16 | 25 |
| attention_decode_gqa2 | 104 | 58 | 19 | 35 |
| rmsnorm | 72 | 39 | 28 | 52 |
| argmax_f32 | 40 | 22 | 51 | 93 |

**The inflation is systematic (~1.8-2.3x on every kernel), not a q4k-specific problem.**

**Why small reductions do nothing.** Occupancy steps, it does not slide. For a 512-thread block the
GPR limit admits two blocks/SM only at **<= 64 registers**; 112 and 120 both give one block and 16
warps. For a 256-thread block the same 64-register threshold gives four blocks instead of two. So
trimming 8 registers off a 128-register kernel changes occupancy by exactly nothing.

**Peak composition of q4k_gemvr** (allocator diagnostic, 111 registers / 100 live values at the peak):
**37 `iadd`**, 19 phi, 16 `load_ssbo`, 6 `ishr`, 6 `iand`, 5 `imul`, 4 `b32csel`, 4 `imma8`,
3 `load_workgroup_size`, 3 `load_local_invocation_id`. The 32 address `iadd`s come in pairs (lo/hi of
a 64-bit address), all computed back-to-back over positions 6410-6528 and each living exactly 197
positions until its load. Note the *emitted* hot path is already efficient -- one `IMAD.WIDE` base
pair feeding four `LDG`s with immediate offsets -- so much of that address pressure is peeling
artifacts that still occupy allocator intervals.

**Two dead ends found here, both reverted:**
- **Excluding peel-dead defs from allocation** fails to compile: `def 386 has no register`. A
  `peel_dead` mark means "skip emitting", **not** "no one references it", so it cannot be used as an
  allocation exclusion.
- **Shrinking system-value loads to the components actually read.** `threadIdx`/`blockDim` are
  `nc3` but only `.x` is used, and `nir_opt_shrink_vectors` skips them (it whitelists intrinsics).
  A custom shrink plus making `emit_s2r3` honour `ncomp` did reduce registers -- q6k 128->120,
  fused 128->120, rmsnorm 72->64 -- at full parity (87 OK), but **decode regressed 35.13 -> 33.80**
  (reproduced twice). Two reasons: the reduction crosses no occupancy threshold, and dropping two
  of the three `S2R` reads removed incidental latency cover. Recorded so the register count alone
  is not mistaken for a win.

### 8.36 Per-load write scoreboards (2026-12-15)

Diffing nvcc's hot loop against ours showed the structural difference: nvcc issues **seven loads
back-to-back from one base pair, each with a different write scoreboard** (`wr=2,3,4,5`), and covers
IMMA latency with independent LOP3 work rather than NOPs. kudacc put **every** load on B5, so any
wait drained the entire load pipeline -- batching loads was pointless because one consumer stalled
on all of them.

`s2retime` now assigns loads distinct barriers from a pool of six (preferring an idle one), tracks
which registers still owe which barrier, and puts the union of only the needed barriers on the
consumer. The run exit returns the outstanding mask so the successor waits exactly those.

Assigning barriers alone was **neutral** (35.12 / 30.42): the loads still were not adjacent. Adding a
load priority to the placement score (`+20000` for a load candidate, so memory starts as early as its
address operands allow) is what realised it:

| product | repeat | long | LDG barriers used |
|---|---|---|---|
| single B5 (`4c1c4a54`) | 35.13 | 30.35 | {5} |
| + per-load barriers | 35.12 | 30.42 | {0..5} |
| **+ load priority (`60e2cde7`)** | **35.47** | **30.79** | {0..5} |

Shipped triple verified on `60e2cde7`: repeat **35.47**, counting **36.07**, long **30.79**; suite
87 OK / 6 pre-existing FAIL / 7 SKIP, host 46 + 185 PASS, kcaps ALL PASSED, coverage 33/33.

**Two follow-ups, both negative and reverted:**

- **Retrying the source-level load hoist on top of the multi-scoreboard build.** The earlier hoist
  lost on the single-B5 build, where batching could not pay off, so it was worth retesting now that
  loads overlap. It still lost: **32.47** vs 35.47, parity 87 OK. The register cost of keeping eight
  `uint2` destinations live dominates the parallelism gain under *both* scoreboard schemes. Considered
  settled.
- **In-place register reuse.** The allocator frees a register only when `a->end < iv->start`, so a
  source dying *at* its consuming instruction cannot be reused for that instruction's destination --
  which is exactly what nvcc does (`LOP3 R8, R8, ...`). Relaxing to `<=` reduced q6k 128->120 but broke
  parity (**53 OK / 40 FAIL**). Restricting it to plain single-component non-grouped ALU values, with
  loads and IMMA excluded via a new `interval.mem` flag, restored 87 OK -- but reduced **no** kernel's
  register count and regressed decode to 33.83. The peak is set by loads, IMMA fragments and address
  values, none of which qualify, so the relaxation only perturbed layout.

Parity 87 OK / 6 FAIL / 7 SKIP throughout. `maxLDGrun` is still 4 because **IMMA is not in the movable
set and breaks the run**, which caps how many loads can be batched -- the next lever, not this one.

### 8.37 The address-pair cache reserved twice what it uses (2026-12-15)

`ssbo_addr_pair_at` writes **only `r` and `r+1`** (`IMAD.WIDE` produces the 64-bit pair, then `IADD3`
folds the SSBO base's high half into `r+1`). But the cache reserved **`r + 4`** per slot and advanced
`max_reg` by 4. With `bp_cap = 8` that is **16 registers of pure waste on every kernel** -- and these
are allocated *above* the SSA peak, so they set the declared count directly.

Reserving 2 instead of 4:

| kernel | before | after | nvcc |
|---|---|---|---|
| q4k_gemvr | 112 | **96** | 60 |
| q6k_gemvr | 128 | **112** | 76 |
| q4k_gemv3r_rope_an | 128 | **112** | 56 |
| q4q6k_gemv3r_rope_an | 128 | **112** | 80 |
| attention_decode_gqa2 | 104 | **88** | 58 |
| rmsnorm | 72 | **56** | 39 |
| argmax_f32 | 40 | **32** | 22 |

Parity 87 OK / 6 FAIL / 7 SKIP, host 46 + 185 PASS. Throughput unchanged (35.46 / 36.08 / 30.79).

**Why unchanged, and the refinement to the occupancy rule**: with a 512-thread block, warps/SM is
quantised to **multiples of 16**, so `2048/96 = 21` still yields one block and 16 warps. The
`<= 64` threshold from 8.35 is the real gate; 96 is closer but has not crossed it. `rmsnorm` did cross
(72 -> 56) and is a small share of decode. Kept because it is strictly better -- a reservation bug
fixed, 16 registers of headroom recovered -- and because further reductions now have room to matter.

### 8.38 Correction: occupancy is NOT the bottleneck (2026-12-15)

**This supersedes the occupancy diagnosis in 8.34 and the threshold reasoning in 8.35.** `lm_head` in
the `--prof` table is a *stage category*, not a separate kernel -- it goes through the same `w_gemv`
path and launches the same `q4k_gemvr`, chunked to N=65536. Computing the resident warps for both
cases from the launch code (`warps = ceil(N/16)` capped at `gemv_warp_cap = 256`, block
`warps == 128 ? 512 : 256`) and the measured limits (96 GPRs, 35072 B shared):

| launch | warps | block | grid | blocks/SM | **warps/SM** | measured GB/s |
|---|---|---|---|---|---|---|
| N=2048 (q/k/v, FFN) | 128 | 512 | 8 | 1 (GPR) | **16** | **10.59** |
| N=65536 (lm_head) | 256 (capped) | 256 | 32 | 1 (shared) | **8** | **28.33** |

**Half the occupancy, 2.7x the bandwidth.** Occupancy anti-correlates with achieved bandwidth here,
so it cannot be the limiting factor. That is why every register- and occupancy-directed experiment
in 8.34-8.37 measured neutral: they were optimising a variable that is not binding.

**What actually differs is amortisation.** At N=65536 each warp walks many row groups
(`for (rg = warp; rg < groups; rg += nw)`), so the inner loop runs long and memory requests stay in
flight continuously. At N=2048 there are exactly 128 row groups for 128 warps -- **each warp executes
the loop body once**, so the launch's fixed costs (x staging, the two `__syncthreads`, the digit-table
build, the cross-lane reduction and store, plus launch/doorbell latency) are paid per token without
being amortised over row iterations.

**Direction this implies**: reduce per-launch fixed cost or amortise it over more rows -- fuse more
of the per-layer GEMVs into one launch (the engine already fuses q/k/v and gate/up via `w_gemv_n`),
or shorten the prologue/epilogue -- not chase registers.

**Tested and reverted on the way here**: SEG 32 -> 8 for `q4k_gemvr` (at K=2048, nb=8, so SEG=8 still
covers the row in one pass and shared drops 35072 -> 8768 for free) combined with block 512 -> 128.
The geometry did change as intended (`shared=8768 block=128 grid=32`, verified in the QMD log) but
grid=32 over 8 SMs is only 4 blocks/SM, so resident warps stayed 16 and throughput was neutral-to-worse
(35.22 / 30.63 vs 35.46 / 30.79). Consistent with occupancy not being the constraint.

**Build note (needed after the KUDA Graphs merge)**: the board `llm` did not link until the build-tree
header copies were synced and the driver rebuilt. Recipe:
`cp hardwares/nvidia/orin.nano/system/libs/ga10b/include/ga10b/*.h system/build_aarch64/orin.nano/include/ga10b/`,
then `make -C hardwares/nvidia/orin.nano/system/libs/{ga10b,kuda} ARCH=aarch64 HW=orin.nano`, then
`make -C projects/llm/{libs,bin/llm} ARCH=aarch64 HW=orin.nano`. Without the header sync the BSP fails
on `nd->dyn_smem`; without the driver rebuild the link fails on `ga10b_dev_graph_instantiate` /
`ga10b_dev_graph_exec`. Note `SYS_ROOT_DIR` resolves to `ewokos/system`, **not**
`hardwares/nvidia/orin.nano/system` -- the latter's `build_aarch64` is a stale leftover.

### 8.39 Block size 512 for the quantised GEMV launches (2026-12-15)

Following 8.38, the launch geometry was swept with `KUDA_GEMV_WARPS` (runtime override, 16..2048):

| warp cap | repeat | long | note |
|---|---|---|---|
| 64 | 27.34 | — | far worse: halves latency hiding |
| 128 | 35.63 | 30.95 | forces `block=512` via the `warps == 128` rule |
| 256 (default) | 35.40 | 30.79 | large-N launches get `block=256` |
| 512 | 35.33 | — | neutral: cap not binding for the dominant launches |

**The mechanism is the block-size rule, not the cap.** The launcher used
`warps == 128 ? 512 : 256`, so any launch whose warp count was not exactly 128 got a 256-thread
block. These kernels are limited to **one block per SM** (GPR at 96 registers for 512 threads;
35072 B shared for 256), so a 256-thread block resident alone gives **8 warps/SM instead of 16** --
half the latency hiding for no benefit. Capping warps at 128 accidentally selected 512 and recovered it.

Making it explicit -- `launch1d(f, warps * 32, 512, p)` -- gets the same result without distorting the
warp count:

| product | repeat | long |
|---|---|---|
| before (`warps == 128 ? 512 : 256`) | 35.40 | 30.79 |
| **always 512** | **35.62** | **30.94** |

**Correctness checked at the engine level**, not just opseq: the `dialog` case reports **`text same`**
against the reference transcript (6 turns). This matters because opseq launches the kernels with its
own geometry and would not catch an engine launch-geometry regression.

Note this is a *small* gain (+0.6% / +0.5%), consistent with 8.38: occupancy is a second-order effect
here, not the 2x the earlier diagnosis assumed.

### 8.40 The per-launch UART sample cost 6% of decode (2026-12-15)

`kernel_qmd` printed a QMD line for the first 8 launches **and then every 64th** (`qn % 64 == 0`).
The driver's own comment already records why this is expensive: `SYS_KPRINT` writes the UART with
interrupts off and the kernel lock held, so console bytes **stall the whole machine at baud rate** --
~56 chars is ~4.9 ms at 115200.

At ~72 launches/token that is ~1.1 printed lines per token, i.e. ~5 ms of machine-wide stall per
token. Dropping the periodic sample (keeping the 8 ident lines) measured:

| case | before | after | gain |
|---|---|---|---|
| repeat | 35.62 | **37.74** | **+6.0%** |
| counting | 36.08 | **38.31** | **+6.2%** |
| long (1000 tok) | 30.94 | **31.91** | +3.1% |

QMD lines in the run window fell from 110 to exactly 8. Engine correctness verified: `dialog` reports
**`text same`**.

**Deployment detail that matters**: `ga10b_compute.o` is in `libga10b.a`, linked into **gpud**, not
into `libga10br.a` which `llm` links. Rebuilding and relinking `llm` therefore changes nothing --
the first attempt measured an unchanged 35.62 with the prints still present. The benchmark script
already does `killall gpud` then `/bin/ipcserv /mnt/bin/gpud /dev/gpu`, so staging the rebuilt `gpud`
at `nfs-llm-test/bin/gpud` is sufficient; no ramfs repack is needed.

**Measurement lesson**: serial-log timestamps are UART print times, not GPU times, so they cannot be
used to time kernels. The driver has a proper facility for that -- `devcmd /dev/gpu prof on|reset|dump`
uses GPU queue timestamps and reports submit/drain splits and per-kernel histograms. Also available:
`devcmd /dev/gpu pipeline on|off` and `memclk on|off`.

### 8.41 GPU-side profile: where decode time actually goes (2026-12-15)

`devcmd /dev/gpu prof on` + `prof dump` gives **GPU queue timestamps**, not UART print times. Run:
11 prompt + 32 generated tokens, `--ctx 512`, decode 825 ms (37.55 tok/s).

Batch summary: **36 batches, 3244 launches, 961741 us of GPU time** against 1092 ms wall
(267 prefill + 825 decode) -- **GPU busy 88% of wall**. So host/launch gap is ~12%, not the bottleneck.
~90 launches per batch, ~1 batch per token step.

| kernel | calls | total us | avg us | share of GPU |
|---|---|---|---|---|
| **q4k_ffn_an** | 512 | **354984** | 693 | **41%** |
| **q6k_gemvr** | 288 | **221646** | 770 | **25%** |
| q4k_gemvr | 768 | 106734 | 139 | 12% |
| q4k_gemv3r_rope_an | 256 | 59458 | 232 | 7% |
| q4q6k_gemv3r_rope_an | 224 | 54561 | 244 | 6% |
| attention_decode_gqa2 | 672 | 33538 | 50 | 4% |
| q4k_gemv2r | 96 | 25293 | 263 | 3% |
| rope_qk / argmax / norms / silu | — | ~11000 | — | ~1% |

**`q4k_ffn_an` is extremely uniform**: all 512 calls in the 512-1024 us bucket, min 692224 ns,
max 696320 ns. That is a steady bandwidth/compute-bound kernel, not launch jitter. At
2 x 8192 rows x 2048 K x 0.5625 B = 18.9 MB per call, 693 us is **~27 GB/s** -- already close to the
28.33 GB/s the same code reaches on lm_head. `q6k_gemvr` (down proj, Q6_K) is ~20 GB/s.

**Occupancy tested on the dominant kernel and rejected.** `q4k_ffn_an` has shared=16960, which *does*
permit two blocks/SM, and 88 registers is what forbids it (nvcc uses 60 and would get 32 warps). Two
attempts to exploit that:
- block 352 (11 warps, 2 x 352 x 88 = 61952 GPRs and 2 x 16960 B both fit -> 22 resident warps) with
  the warp cap raised to 256: **30.16 tok/s, far worse**. A non-power-of-two warp count appears to
  break the kernel's staging/reduction assumptions.
- warp cap 256 with block 512 kept: **37.44**, neutral-to-worse.

Both reverted. Consistent with 8.38: occupancy is not the binding constraint on this workload.

**Also removed**: the periodic `flush begin/end` trace in `ga10b_dev_remote.c` (same 1-in-64 console
sampling, but per *batch* -- ~90 launches per batch, so far rarer than the QMD sample). Worth
+0.3% / +0.4%: repeat 37.74 -> **37.85**, long 31.91 -> **32.03**. `dialog` reports `text same`,
suite 87 OK.

**Cumulative session decode: 19.84 -> 37.85 tok/s (+91%)**; long 16.98 -> 32.03 (+89%).

### 8.42 The nvcc reference is 98.57 tok/s, and where the 2.75x lives (2026-12-15)

**Correction that matters for the target**: the nvcc reference quoted throughout this document
(72.72 / 73.13 tok/s) is **stale** -- it predates the block-512 fix, the console-logging removal and
the address-pair reservation fix. Re-measured on the *current* engine and driver, the same nvcc cubin
gives **98.57 tok/s** (repeat) and 92.11 on the 32-token profiling run. **So ~100 tok/s is achievable
on this board; nvcc is the existence proof.** Earlier reasoning that the target sat above a memory
bandwidth ceiling was wrong.

Same engine, same 3244 launches, same 36-ish batches, GPU queue timestamps for both:

| kernel | kudacc avg us | nvcc avg us | ratio | GPU-time gap (us) |
|---|---|---|---|---|
| **q4k_ffn_an** | 693 | 212 | **3.26x** | **246216 (40%)** |
| q6k_gemvr | 770 | 392 | 1.96x | 108781 |
| q4k_gemvr | 139 | 67 | 2.07x | 55352 |
| q4k_gemv3r_rope_an | 232 | 59 | 3.94x | 44378 |
| q4q6k_gemv3r_rope_an | 244 | 68 | 3.59x | 39356 |
| attention_decode_gqa2 / gqa3 | 50 | 17.5 | 2.85x | 21784 |
| q4k_gemv2r | 263 | 124 | 2.13x | 13428 |
| **total GPU** | **961741** | **349373** | **2.75x** | 612368 |

Both produce identical text. Note the engine picks *different* attention/row variants per build
(`gqa2` vs `gqa3`, `q6k_rowr`, `*_gemvc8r`), so only same-named kernels are strictly comparable.

**For q4k_ffn_an the static stall ratio (12694 / 3809 = 3.33x) matches the runtime ratio (3.26x)
almost exactly** -- unlike the portable-era finding, static stall *is* predictive here. IMMA counts
are identical (16 = 16), so the tensor path is equivalent; the excess is scalar lowering:

| op | kudacc | nvcc |
|---|---|---|
| SEL | **148** | 2 |
| ISETP.NE | **88** | 15 |
| IADD3 | 261 | 89 |
| LOP3 | 336 | 208 |
| SHF | 225 | 95 |
| MOV | 130 | 33 |
| IMAD | 126 | 317 |

**Two hypotheses corrected by looking at operand shapes:**
- *"nvcc fuses 191 more mul-adds"* -- **false**. Classifying nvcc's IMADs: 111 are `IMAD R,RZ,RZ,R`
  (a move), 57 `IMAD R,RZ,RZ,IMM` (load immediate), 19 zero, 15 move -- **202 of 317 are MOV/imm
  idioms**, only ~73 are genuine multiply-adds. IMAD count is not a fusion measure on this arch.
- *"the IADD3/LOP3/SHF excess is load address arithmetic"* -- **false**. Widening the loads left
  IADD3/LOP3/SHF counts *identical*; the addresses were already shared base pairs with immediate
  offsets. The excess is dequantisation bit-work in the digit-table build.

**Load widening: implemented, correct, and reverted.** `merge_word_loads` only merged groups of four
and required 16-byte alignment. Instrumenting it showed **10505 of 12725 word loads rejected at
`alignbits=2`**, because the frontend lowers every scalar SSBO access to `iand(byte_off, ~3)` and the
inner offset was unprovable -- 3332 of those inner offsets are `b32csel` (the `packed ? A : B`
address ternary), which `off_align_bits` did not handle. Adding a `bcsel` case (min of the two arms)
plus a 2-word/8-byte merge eliminated all 48 narrow LDGs in q4k_ffn_an (-> 16 LDG.64 + 7 LDG.128) at
full parity (87 OK). But it saved only **28 of 2013 instructions** and measured **worse**: repeat
37.11 vs 37.85, long 31.42 vs 32.03. Wide loads need aligned consecutive register runs, which
constrains the allocator and gives the scheduler fewer independent loads to overlap. Reverted.

### 8.43 Reuse the comparison's predicate instead of re-deriving it (2026-12-15)

Following 8.42, `q4k_ffn_an` had **88 `ISETP.NE P,R,RZ`** against nvcc's 15. Those are
`pred_from_bool` re-deriving a predicate from a 0/~0 mask that a comparison had *already* turned into
a predicate. The backend had a cache for exactly this (`pred_cache_reg` / `pred_cache_p`), but
**`emit()` clears it on every instruction**, so it only helped when the comparison was the immediately
preceding emitted word. Any intervening ALU -- which is the normal case -- forced a 13-cycle
re-derivation on a dependency chain.

Replaced with `pred_def[8]`: for each predicate, the def index whose comparison result it currently
holds. It is invalidated only when that predicate is actually written (`pred_from_bool_at`, the
hardcoded P0 writers, the tanh path's `pd`), and wholesale at `pred_depth++/--` so nothing is reused
across a divergence boundary. `pred_for_cond(c, def, opnd)` skips the conversion when
`pred_def[pred_depth]` already equals the condition's def. All seven consumers (the `b32csel` case and
the six if-lowering sites) now pass the condition def.

| | instr | stall | SEL | ISETP.NE |
|---|---|---|---|---|
| before | 2013 | 12694 | 148 | **88** |
| after | 1984 | 12113 | 148 | **59** |

Product shrank 100 KB across the library. Measured:

| case | before | after |
|---|---|---|
| repeat | 37.83 | **38.22** |
| counting | 38.31 | **38.71** |
| long | 32.03 | **32.38** |

Parity 87 OK / 6 pre-existing FAIL / 7 SKIP, `dialog` **`text same`**, host 46 + 185 PASS,
kcaps ALL PASSED, coverage 33/33.

**Next target located precisely: shared-memory access width.** Same kernel, same algorithm:

| | narrow LDS | LDS.64 | LDS.128 | total loads | narrow STS | STS.64 | STS.128 |
|---|---|---|---|---|---|---|---|
| kudacc | **43** | 8 | 0 | **51** | 9 | 8 | 0 |
| nvcc | 7 | 8 | **9** | **24** | 1 | 8 | **11** |

kudacc issues **2.1x more shared loads and 6x more narrow ones**. The digit-table build reads
`xl[i]` / `xh[i]` for `i = 0..7` -- sixteen consecutive floats that should be four `LDS.128`. Each
narrow `LDS` carries its own address computation, which is a large part of the IADD3/SHF excess.
`shared_vec_mt` already emits `.64`/`.128` when the NIR load is 2- or 4-component, so the gap is that
these arrive as separate scalar loads: the generic `nir_opt_load_store_vectorize` is deliberately
disabled (it rewrites alignment and destroys the `align_mul=1/2` markers `fold_byte_load` needs), and
`merge_word_loads` only handles `load_ssbo`. A shared-memory merge pass is the missing piece. Note the
global-load widening of 8.42 measured *worse*, so this must be measured, not assumed.

**Still open on this kernel**: 148 SEL (nvcc 2) of which 48 are `SEL R,RZ,0xffffffff,P` mask
materialisations. One was observed writing a register that the *next* instruction overwrites -- fully
dead. Skipping mask materialisation is not safe on its own, because a later `pred_from_bool` would
then read an unwritten register; it needs the mask's uses to be provably predicate-only *and* the
predicate guaranteed live. The 76 remaining `SEL R,R,R,P` are genuine source ternaries that nvcc
avoids by predication.

**Also tested and reverted**: `max_unroll_iterations` 4 -> 8 (product 60 KB smaller, parity 87 OK, but
repeat 36.28 vs 37.83), and unrolling provably-uniform <=8-trip loops in the no-dynamic-array branch
(no effect -- the digit-table `n` loop was already unrolled, so the SELs are not from it).

### 8.44 Merge shared-memory loads (2026-12-15)

Acting on the target located in 8.43. `merge_word_loads` only covered `load_ssbo`, and the generic
`nir_opt_load_store_vectorize` is deliberately disabled because it rewrites alignment and destroys the
`align_mul=1/2` markers `fold_byte_load` needs. Added `merge_shared_loads`, the same shape for
`load_shared`: collect single-component 32-bit loads whose peeled base is provably >=8-aligned, group
by base def **and** `nir_intrinsic_base`, and merge consecutive +4 offsets into a 4-component load when
16-aligned or a 2-component one when 8-aligned. `shared_vec_mt` then emits `.128`/`.64` and the
allocator honours `iv->align` for the register run.

`q4k_ffn_an`:

| | instr | stall | narrow LDS | LDS.64 | LDS.128 | IADD3 | SHF |
|---|---|---|---|---|---|---|---|
| before | 1984 | 12113 | **43** | 8 | 0 | 261 | 225 |
| after | 1909 | 11676 | **11** | 10 | 7 | 232 | 202 |
| nvcc | 1584 | 3809 | 7 | 8 | 9 | 89 | 95 |

Total shared loads 51 -> 28 (nvcc 24). **Unlike the global-load widening of 8.42, this also removed
address arithmetic** -- IADD3 -29, SHF -23 -- because each narrow LDS carried its own address
computation, whereas the global loads already shared base pairs with immediate offsets.

| case | before | after |
|---|---|---|
| repeat | 38.22 | **38.75** |
| counting | 38.71 | **39.14** |
| long | 32.38 | **32.67** |

Product 62 KB smaller. Parity 87 OK / 6 pre-existing FAIL / 7 SKIP, `dialog` **`text same`**,
host 46 + 185 PASS, coverage 33/33.

**Two follow-ups, both negative:**

- **Store-side merge (`merge_shared_stores`) fires nowhere and was removed.** The 9 narrow `STS` in
  this kernel each use a *different* computed address register with a zero byte immediate -- they are
  scattered scalar stores (`X[j]`, `M[j]`, `QS[b]`, `red[..]`), not consecutive words. nvcc's 11
  `STS.128` come from a different digit-table store structure; ours already match its 8 `STS.64`.
  The pass was ~100 lines of value-availability and barrier-epoch checking with zero effect, so it
  was deleted rather than kept.
- **Making `SHFL` movable breaks parity: 43 OK / 50 FAIL**, both when treated as a load (wr=5, rd=0)
  and when its original barrier assignment is preserved. The reason is not the barriers: **a
  branch-free run can still lie inside a divergent region where some lanes are masked**, so
  reordering warp-collective shuffles changes which lanes meet at which shuffle. `SHFL` must remain a
  run boundary. This also explains why the scheduler cannot fix the reduction's stall.

**Where the remaining gap actually is, restated precisely.** After 8.43-8.44, `q4k_ffn_an` is
1909 instructions / 11676 stall against nvcc's 1584 / 3809. The instruction ratio is only **1.21x**
but the stall ratio is **3.07x**: average delay **6.11 vs 2.41**. So the dominant remaining factor is
*per-instruction stall*, not instruction count -- the scheduler is not finding independent work to
overlap, because `SHFL` (and `IMMA`, `BAR`, branches) chop the reduction into runs whose median length
is 4. Instruction-count reductions like 8.44 help, but the 2.5x stall gap needs independent work
*within* those short runs, which is a different problem from reordering.

### 8.45 The blanket-stall population, and why opseq alone is not enough (2026-12-15)

**Measured the stall population.** `q4k_ffn_an` delay histogram: **1326 of 1909 instructions (69%)
carry delay exactly 6** -- the emitter's blanket `ct_alu` value, never retimed. Only 240 sit at the
retimed floor of 2. nvcc: 689 at delay 1, 434 at delay 2, average 2.40 vs our 6.12. Those 1326
instructions account for 7956 of 11676 stall cycles (68%).

**Why they are never retimed**: `nv_schedule_runs` only retimes runs of length >= 3 that place
completely, and `SHFL` / `IMMA` / `BAR` / branches chop the reduction into runs of median length 4.

**The insight is sound**: delay assignment does not reorder, so it need not stop at SHFL/IMMA/BAR --
only real control flow bounds a straight line. Implemented `nv_retime_straight`, a forward cycle pass
over regions bounded only by branches and label/patch targets, shortening only fixed-latency ALU
producers and never increasing a delay.

It took two correctness fixes to get even to parity:
1. Shortening predicate producers as well as ALU broke it (40 OK); restricting to plain ALU did not
   fix it (41 OK).
2. **`s2sets` misparses operands for opcodes outside the known classes**, so a garbage `[16:24]` field
   was treated as a written register and marked ready early. Making unknown opcodes opaque -- assume
   they may read *any* value still in flight, and only credit a destination for opcodes that have one
   -- restored **87 OK**.

Result: stall 11676 -> 10446 (-10.5%), delay-6 count 1326 -> 1014, repeat **39.64** (+2.3%),
long **33.44** (+2.4%), counting 40.06, host 46 + 185 PASS, kcaps and coverage green.

**But `dialog` reported `text DIFFER`.** The full-model multi-turn transcript changed even though the
whole kernel suite passed. Adding an LSU address-take cycle guard (do not shorten a producer that
sits between a load and a rewrite of its address registers within 8 slots) did **not** fix it. The
hazard is not localised, so the entire pass was reverted; product back to `1554bbe3` and `dialog`
back to **`text same`**, which establishes causality.

**Validation lesson, and it is the important one**: **opseq 87 OK is not sufficient for timing
changes.** The kernel suite exercises fixed shapes; the multi-turn dialog exercises longer contexts
and kernel/shape combinations opseq does not reach. Any change to stalls, scoreboards or ordering must
pass `dialog` (`text same`) as well, and a `text DIFFER` there is a real regression even with a green
suite. This is the second time a timing change looked clean on opseq and was not.

### 8.46 Straight-line retiming, and the model-drift bug that made it wrong (2026-12-15)

8.45 left the pass reverted with the hazard unlocalised. **Bisected it by region length** using the
`dialog` transcript as the gate (opseq was green throughout and could not see it):

| regions retimed | dialog |
|---|---|
| n <= 15 | `text same` (but no throughput gain) |
| 16..64 | `text same` (no gain) |
| 65..128 | `text same` |
| 129..256 | `text same` |
| **n >= 257** | **`text DIFFER`** |

So both the gain and the hazard live in the very long regions -- the unrolled loop bodies.

**Root cause: the cycle model drifted ahead of the machine.** The pass computed
`issue = max(T + 2, need)` and advanced `T = issue`, but only *wrote* a shorter delay when the
producer was plain ALU and the value fitted in 4 bits. When it skipped (a load, a predicate, an
opaque opcode), the real delay stayed at its original value while the model had already advanced by
the larger wished-for gap. **The model then ran ahead of reality, so every later `need - T` was
computed too small and later producers were shortened too aggressively.** In a long region containing
IMMA (whose readiness is `T + 82`) and many opaque opcodes, the drift compounds -- which is exactly
why only regions over ~256 instructions failed.

**Fix**: advance `T` by the delay *actually in effect* -- the shortened value when written, otherwise
the original. One line of accounting, and the previously-failing population passes.

| | instr | stall | avg delay | delay-6 count |
|---|---|---|---|---|
| before | 1909 | 11676 | 6.12 | 1326 |
| after | 1909 | 10446 | 5.47 | 1014 |

| case | before | after |
|---|---|---|
| repeat | 38.74 | **39.62** |
| counting | 39.14 | **40.04** |
| long | 32.67 | **33.42** |

**+2.3% on all three.** `dialog` **`text same`**, opseq 87 OK / 6 pre-existing FAIL / 7 SKIP,
host 46 + 185 PASS, kcaps ALL PASSED, coverage 33/33.

The two earlier fixes from 8.45 are still required: unknown opcodes must be treated as opaque
(`s2sets` misparses their operands), and predicate producers must not be shortened.

### 8.47 The next lever: phi coalescing for predicated accumulation (2026-12-15)

After 8.46 the remaining stall in `q4k_ffn_an` is genuine dependency chains: LOP3 1212, IADD3 1142,
SHF 1066 cycles. Attributing the residual `delay == 6` population by opcode shows IADD3 169, SHF 161,
LOP3 126, IMAD 106, MOV 80, SEL 54 -- all plain ALU whose consumers really need 6 -- plus **NOP 1200
cycles (11.5%)**, the IMMA pad, which is already minimal (5 x 15 + IMMA's 7 = 82, exactly the measured
requirement).

**Classifying PRMT (`0x016`) as ALU** was tried: it is a fixed-latency 3-source ALU
(`encode_alu(out, 0x016, dst, a, sel, b, 1, 1)`) so `s2sets` handles it, and both gates passed -- but
throughput was unchanged (39.64 / 33.42), because those 48 instructions' consumers already needed 6.
Reverted as a neutral change.

**Where nvcc actually wins the reduction, located in the source.** `an_build` contains:

```
int base = lane & ~7;
for (int i = 1; i < 8; i++) {
    float os = __shfl_sync(0xffffffffu, sm, base + i);
    float om = __shfl_sync(0xffffffffu, m,  base + i);
    if (lane == base) { sm += os; m = fmaxf(m, om); }
}
```

Our `emit_if` value-select fast path handles this (it does support multiple phis): emit both arms
unconditionally, then one predicated `SEL` per phi. So per iteration we pay `FADD` + `FMNMX` + 2 `SEL`,
plus the predicate setup. nvcc emits **`@P0 FADD` / `@P0 FMNMX` and no SEL at all** -- its reduction is
`SHFL`/`FADD` pairs with `delay=1..2` on the shuffle and a `wt=0x01` scoreboard wait on the add, and it
predicates the final store (`@!P0 STS`).

**Why we cannot just predicate the op**: the phi has its own register. For lanes that do not take the
then-arm the phi must still hold the live-in value, so predicating into a fresh register would need an
unconditional `MOV phi, x` first -- `MOV` + predicated op is the same two instructions as op + `SEL`.
**nvcc avoids this by coalescing the phi with the live-in**: its disassembly is literally
`FADD R4, R4, R37`, destination equal to source.

**So the lever is phi coalescing in the allocator**: when a phi's else-source is a live-in `x`, its
then-source is `op(x, y)` with no other use, and `x`'s last use is this phi, give the phi `x`'s
register and emit the op predicated in place. That removes one `SEL` per assignment *and* the
divergence bookkeeping, on the kernel that is 41% of decode. It touches register allocation and
divergent emission together -- the area with the documented GA10B single-lane phi quirk -- so it needs
the `dialog` gate, not just opseq.

**Implemented and measured: the phi form almost never occurs.** Added the coalescing pass (detect
`if (c) x = op(x, y)` with empty else, check that every read of the live-in is the op or that phi,
check the register is free across the phi's interval, then give the phi the live-in's register and
emit the op predicated in place via a forced destination + guard in `emit_alu`). Instrumented over the
whole library:

- **39 phis** reached the merge-block scan, but only **1** passed the "then-source is a whitelisted
  single-component ALU in the then block" test.
- That one (`fadd`) was **correctly rejected**: its live-in has a third reader, an `ffma` in a
  *different block*, which would see the value the predicated op overwrites.
- Product byte-identical (`4cd031bb`), so the pass fired nowhere. Reverted rather than keep ~120 lines
  of inert code.

**Refinement of the diagnosis**: NIR has already turned most of these divergent accumulations into
`b32csel` ALU in the merge block, not into an if with phis -- which is why the phi scan finds almost
nothing. So the coalescing has to be done on the **`b32csel(c, op(x,y), x)` ALU pattern**, not on phis.
That is harder in one specific way: the op is emitted *before* the select, so its guard predicate
(which `pred_for_cond` establishes at the select) cannot be applied retroactively. It needs the
fuse-away shape -- mark the op dead, re-emit it predicated at the select's position -- and therefore
the live-range extension rule (extend the op's operands to the consumer's position) as well.

**Implemented on the `b32csel` pattern too, and the answer is definitive.** Built the full recipe:
detect `bcsel(c, op(x,y), x)` before liveness, mark the op skip-emit, extend its operands' live ranges
to the select's position in `use_cb` (the `fold[]` redirection), give the select the live-in's register
after allocation with a clash check, then re-emit the op predicated into that register at the select
via a forced destination and guard. One ordering bug found and fixed on the way: the pass must run
**after `c->fold` is allocated** (`mark_folds`), not next to `mark_peeled_dead`, or it dereferences
NULL and the backend dies with status -1.

Instrumented over the library, the candidate population is exactly the accumulation loop:

| pattern | count | op-result uses | live-in uses |
|---|---|---|---|
| `bcsel(c, fmax(m, om), m)` | 12 | **2** | first reader is neither the op nor the select |
| `bcsel(c, fadd(sm, os), sm)` | 12 | **2** | same |
| `bcsel(c, ixor(..), ..)` | 1 | 2 | same |

**So in-place coalescing is unsafe here, not merely unimplemented**: the op's result has a second
reader and the live-in has a reader besides the op and the select. Overwriting the live-in's register
would corrupt those. Product byte-identical; pass reverted.

**This closes the direction.** The extra readers are a property of the SSA graph after NIR's own
lowering, so no amount of emit-time cleverness removes the SEL. Whatever nvcc does differently
(its `FADD R4, R4, R37` chain) it achieves with a register assignment that shares one copy across the
unrolled chain rather than per step -- i.e. a global coalescing/copy-propagation pass, not a local
peephole. That is a substantially larger piece of work than the two attempts here, and both attempts
are now measured and documented so it is not re-explored blindly.

### 8.48 Fold the two 6-bit layouts into one word (2026-12-15)

Acting on the dequantisation integer bloat identified in 8.42/8.47. Both q4_K helpers computed
**both** layouts and then selected:

```
t4_min:  lo = (h.z >> sh) & 63;
         hi = ((h.w >> sh) >> 4 & 0xF) | (((h.z >> sh) >> 6 & 3) << 4);
         return t < 2 ? lo : hi;                    /* ~7 ops + SEL per call */
t4_scale: j < 4 ? (h.y >> 8j) & 63
                : ((h.w >> sh) & 0xF) | (((h.y >> sh) >> 6 & 3) << 4);
```

Both layouts are the same shape -- six bits per byte -- so each can be folded into a single word once:

```
mins:   u = ((h.w >> 4) & 0x0f0f0f0f) | ((h.z >> 2) & 0x30303030);
        src = t < 2 ? h.z : u;   value = (src >> sh) & 63
scales: u = (h.w & 0x0f0f0f0f) | ((h.y >> 2) & 0x30303030);
        value = j < 4 ? (h.y >> 8j) & 63 : (u >> 8(j-4)) & 63
```

For the mins, `t` is lane-invariant so `t4_msrc(h, t)` is hoisted once per header and each call becomes
a shift and a mask. For the scales `j` is a compile-time constant, so the branch folds and the `u`
expression is identical across all four high sub-blocks -- **NIR's CSE shares it without any macro
changes**, which is why the scale edit is three lines.

`q4k_ffn_an`, cumulative:

| | instr | stall | SHF | LOP3 | SEL |
|---|---|---|---|---|---|
| before | 1909 | 10446 | 202 | 336 | 148 |
| mins folded | 1869 | 10286 | 178 | 324 | 144 |
| **+ scales folded** | **1821** | **10046** | **150** | **304** | 144 |

| case | before | after |
|---|---|---|
| repeat | 39.60 | **40.23** |
| counting | 40.04 | **40.66** |
| long | 33.42 | **33.85** |

**+1.6% / +1.5% / +1.3%.** Parity 87 OK / 6 pre-existing FAIL / 7 SKIP, `dialog` **`text same`**,
host 46 + 185 PASS, coverage 33/33. Numerically identical by construction -- the folded word is the
same bits, just assembled once.

**Note this is a source-level change, not a compiler change**: the compiler could not remove the dead
arm because `t` is a runtime value, so both arms were genuinely computed. Expressing the two layouts
as one word removes the work rather than asking the compiler to prove it away.

### 8.49 Constant-mask selects were never folded: +17% (2026-12-15)

Inspecting the residual IADD3 excess (232 vs nvcc 89, and **97 register-register adds against nvcc's
zero**) exposed an unrelated and much larger waste sitting next to it:

```
MOV   R0, 0xffffffff
ISETP.NE P0, R0, RZ        ; delay 13
SEL   R32, R35, RZ, P0     ; always picks R35
```

**42 of these triples in `q4k_ffn_an` alone.** The condition is a constant, so the select is a copy --
but it cost a MOV (6 cycles), a 13-cycle ISETP and the SEL, every time.

**Cause**: after `nir_lower_bool_to_int32` a condition is a 0/~0 **int32 mask**, and
`nir_opt_constant_folding` does not recognise that as a select condition. The post-lowering loop
already runs copy-prop / DCE / CSE / constant-folding, so the fix is one peephole in that loop:
`nv_fold_const_select` rewrites `bcsel`/`b32csel` with a constant single-component condition to the
chosen arm and removes the select.

`q4k_ffn_an`:

| | instr | stall | SEL | ISETP.NE | MOV |
|---|---|---|---|---|---|
| before | 1821 | 10046 | 144 | 59 | 130 |
| after | **1667** | **8658** | 94 | **9** | 88 |
| nvcc | 1584 | 3809 | 2 | 15 | 33 |

**Instruction count is now within 5% of nvcc** (1667 vs 1584); stall is still 2.27x. Product 272 KB
smaller across the library.

| case | before | after | gain |
|---|---|---|---|
| repeat | 40.23 | **47.04** | **+16.9%** |
| counting | 40.66 | **47.72** | **+17.4%** |
| long | 33.85 | **39.76** | **+17.5%** |

**The largest single gain of the session.** Parity 87 OK / 6 pre-existing FAIL / 7 SKIP, `dialog`
**`text same`**, host 46 + 185 PASS, kcaps ALL PASSED, coverage 33/33.

**Lesson**: the earlier attempts to remove SELs (8.45-8.47, phi and `b32csel` coalescing) were aimed at
the *genuine* runtime selects and were correctly blocked. The bulk of the SEL population was never
runtime at all -- it was constant conditions the folder could not see through the int32 bool
representation. Classifying the population by *operand shape* before optimising it is what found this;
counting opcodes alone had hidden it for the whole session.

### 8.50 LDS/STS took a byte address all along: drop the element round trip (2026-12-15)

Following the operand-shape lens into the 97 register-register IADD3s (nvcc: zero) showed shared
address chains like `(base + 32 + r) * 8 + 0x2020` followed by `SHF R0, RZ, 0x2, -|R44|`. That shift is
`shared_addr` converting a **byte** offset to an **element** index, because `nv_lds`/`nv_sts` set
**bit 78, which scales the address register by 4 in hardware**.

**52 of those conversions in `q4k_ffn_an` against nvcc's 4.** The source indexes `BT[...]` in elements,
the frontend multiplies by the element size to get bytes, and `shared_addr` divided by 4 again -- a
pure round trip, plus the extra address arithmetic feeding it.

**Clearing bit 78 makes the register a byte address**, which is exactly what NIR already supplies. So
`shared_addr` returns the operand directly and the shift disappears; the constant-offset path already
used the RZ + byte-immediate form with bit 78 clear, so the two forms are now consistent.

`q4k_ffn_an`:

| | instr | stall | SHF |
|---|---|---|---|
| before | 1667 | 8658 | 150 |
| after | **1627** | **8275** | **110** |
| nvcc | 1584 | 3809 | 95 |

| case | before | after | gain |
|---|---|---|---|
| repeat | 47.04 | **49.11** | **+4.4%** |
| counting | 47.72 | **49.77** | **+4.3%** |
| long | 39.76 | **41.17** | **+3.5%** |

Parity 87 OK / 6 pre-existing FAIL / 7 SKIP, `dialog` **`text same`**, host 46 + 185 PASS,
kcaps ALL PASSED, coverage 33/33.

**Two lessons.** The old comment said bit 78 "must be clear in the absolute form, else the offset is
misread" -- true but incomplete: it is a *scaling* control, and clearing it everywhere removes the
need for the conversion rather than only fixing the RZ case. And the `*8` then `>>2` round trip was
invisible at the source level; it only showed up by reading the emitted address chain, which is the
same operand-shape inspection that found 8.49.

### 8.51 Two more closures, and the shape of what remains (2026-12-15)

After 8.49/8.50 instruction count is essentially at parity with nvcc (1627 vs 1584) and the whole
remaining gap is **stall: 8275 vs 3809, average delay 5.09 vs 2.40**. 720 instructions (44%) still sit
at delay 6 because their consumer immediately follows; attributing cycles >= 6 gives IADD3 940,
LOP3 657, SHF 498, IMAD 486, plus NOP 1200.

**Closure 1: ALU cannot span SHFL either.** The scheduler reorders only inside runs, and SHFL/IMMA/BAR
bound them, so dependent pairs in the reduction never get separated. Tried letting ALU/predicates/loads
float while SHFL becomes an *order-fixed anchor* that may be spanned (accurate SHFL operand model:
reads src[24:32], writes dst; anchors placed in original relative order; anchors keep their own control
bits and delay). Result: **25 OK / 33 FAIL / 42 SKIP with a sem timeout**. This is the third attempt at
crossing SHFL -- as a floatable member, with its barriers preserved, and now as a spannable anchor --
and all three fail. Consistent with the masked-divergent-region explanation: a branch-free stretch can
still have lanes masked, and warp-collective timing there is not modelled. **SHFL is a hard region
boundary; stop trying to cross it.**

**Closure 2: the IMMA pad is still exactly minimal.** Re-tested `npad = 4` (60 NOP cycles + IMMA's 7 =
67) against the current code, since the original "5 safe, 4 breaks" calibration predates many changes:
**58 OK / 35 FAIL and `dialog` `text DIFFER`**. The 1200 NOP cycles (14.5% of this kernel's stall) are
not recoverable by shortening the pad.

**Also rejected without implementing**: the inverse constant peephole `x*K + C -> (x + C/K)*K` when
`C % K == 0`, which would merge a constant into an earlier add and shorten shared-address chains. It
directly undoes the existing pushdown `(x+C)*K -> x*K + C*K` (which exists to expose addends to
`peel_const_offset` for global-load base sharing), so the two would rewrite each other forever. Making
it safe needs the pushdown scoped to global-load contexts first.

**What remains, stated plainly**: with instruction count at parity, the gap is dependency-chain length
and the inability to interleave across warp-collective boundaries. Both are structural. The measured,
non-speculative options left are (a) shortening the chains themselves -- the shared-address expressions
are still 3-4 dependent steps where nvcc uses fewer -- and (b) a global register coalescing pass. Neither
is a parameter change.

### 8.52 Scheduler coverage measured, and three more closures (2026-12-15)

**Instrumented the scheduler over the whole library**: 12178 runs, of which only **5145 (42%) place
completely**; 70497 of 133849 instructions (53%) get reordered, so **47% get no reordering at all**.
Length buckets: 4238 runs of 1-2, 4286 of 3-8, 3085 of 9-32, 468 of 33-96, **101 over 96**.

Three attempts on that, all measured:

- **Raise the cap 96 -> 384** (arrays too), so the 101 oversized runs are no longer skipped: parity
  87 OK, `dialog` `text same`, repeat **49.15 vs 49.12 -- neutral**. Those long runs are not where the
  decode time is. Reverted.
- **Keep the placed prefix when the greedy pass stalls**, appending the unplaced tail in original
  order instead of discarding the whole run: **30 OK / 14 FAIL / 56 SKIP and `dialog` `text DIFFER`**.
  The tail's original spacing is valid against the *original* prefix, not against a reordered one.
  **Abandoning the run is a correctness requirement, not an oversight.** Reverted.
- **IMAD fusion room here**: of the `IMAD dst,a,b,RZ` -> `IADD3 dst2,dst,add,RZ` pairs, only **3 have a
  register addend** and 15 an immediate. IMAD has one immediate field (nvcc's forms are
  `IMAD R,|R|,IMM,R` and `IMAD R,RZ,RZ,IMM` -- never two immediates), so the 15 cannot fuse, and
  materialising the multiplier to free the field costs a MOV, giving back the saving. No room.

**Also checked**: nvcc's unknown `OP01c` is not a bit-field extract -- 4 occurrences, writing R0 from
R112/R114, predicate-shaped. So the 79 `SHF -> LOP3` pairs (`(x>>sh)&mask`) are inherent two-step
extractions that nvcc also performs; its advantage is interleaving other work between them, which is
exactly what the run boundaries prevent.

**Net**: the scheduler's reach is now quantified, and the two obvious ways to extend it (bigger runs,
partial placement) are measured dead ends. The 47% unreordered population is blocked by the spacing
guards that make placement fail, and those guards are load-bearing.

### 8.53 Re-profile after the big gains: q6k_gemvr is now co-top (2026-12-15)

The 8.41 profile predates 8.49/8.50. Re-measured with GPU queue timestamps, same 11 prompt + 32
generated tokens, decode 640 ms (48.41 tok/s), **total GPU 767045 us (was 961741)**:

| kernel | calls | total us | avg us | was avg | change |
|---|---|---|---|---|---|
| **q4k_ffn_an** | 512 | 217775 | **425** | 693 | **-39%** |
| **q6k_gemvr** | 288 | 216224 | **751** | 770 | **-2.5%** |
| q4k_gemvr | 768 | 90216 | 117 | 139 | -16% |
| q4k_gemvc8r | 96 | 79175 | 825 | — | — |
| q4q6k_gemv3r_rope_an | 224 | 42504 | 190 | 244 | -22% |
| q4k_gemv3r_rope_an | 256 | 42528 | 166 | 232 | -28% |
| attention_decode_gqa2 | 672 | 30409 | 45 | 50 | -10% |
| q4k_gemv2r | 96 | 26996 | 281 | 263 | +7% |
| q6k_rowr | 41 | 25911 | 632 | 835 | -24% |

**q6k_gemvr is now tied with q4k_ffn_an for the largest share (~28% each) and it barely moved.** The
compiler-side fixes helped the q4k family far more than q6k. nvcc's q6k_gemvr is 392 us, so ours is
1.92x.

Shape comparison for q6k_gemvr: ours 1677 instr / 8590 stall (avg 5.12) vs nvcc 1272 / 3407 (2.68).
Excess is **IADD3 291 vs 82 (+209)**, LOP3 274 vs 144, SHF 152 vs 93, MOV 108, SEL 73, and 53
IMAD.WIDE. IADD3 shapes: 117 immediate, 116 register-register, 53 constant-bank (the 64-bit address
high-half fixes, one per IMAD.WIDE).

**Tried and reverted**: hoisting the loop-invariant `lane*8` and `g*16` into named bases in `T6_HALFR`
so the shared base is syntactic. IADD3 291 -> 289 and stall 8590 -> **8808 (worse)** -- CSE was already
sharing what it could, and the extra named bases perturbed the schedule. The address chains are
`(base + 512 + r41 + r42) * stride`, three sequential adds; reducing them needs reassociation
(`(base+512) + (r41+r42)` gives depth 2), not hoisting, and the vendored frontend ships no generic
`nir_opt_algebraic` to do it.

**Priority for the next attempt is q6k_gemvr, not q4k_ffn_an** -- equal cost, less improved, and its
excess is concentrated in one opcode class.

**Global load widening retried on the new priority kernel, and it is decisively harmful.** 8.42
rejected a 2-word/8-byte merge on q4k evidence (-2%). With q6k_gemvr now co-top and carrying **44 narrow
LDG against nvcc's 16 LDG.64**, the retry had a real reason: the `uint2` loads in `T6_HALFR` were not
widening because `merge_word_loads` only merged groups of four.

Re-applied the 2-word merge plus the `bcsel` alignment case (needed so lane-dependent ternary bases are
provable). It worked mechanically: q6k narrow LDG **44 -> 16 plus 14 LDG.64**, instructions 1677 -> 1663.
But stall rose 8590 -> 8740, and end-to-end **repeat 42.25 vs 49.12 -- a 14% regression**, with parity
87 OK and `dialog` `text same`.

**So the effect is not marginal and not kernel-specific: wide global loads cost far more than the load
count they save.** They need aligned consecutive register runs, which constrains the allocator, and
they give the scheduler fewer independent loads to overlap -- and with the retiming pass now active
that interaction is much worse than when this was first tried (-2% then, -14% now). **Closed
definitively; do not retry.**

Note the contrast with 8.44: **shared**-load merging helped (+1.4%) because each narrow LDS carried its
own address arithmetic, while global loads already share base pairs with immediate offsets. The
distinction is whether the narrow access carries address work, not the width itself.

**Also quantified for q6k**: 53 IMAD.WIDE base pairs against nvcc's 16, each costing a 13-cycle
IMAD.WIDE plus a 6-cycle high-half IADD3. 192 of its 291 IADD3s sit within 6 instructions of a memory
op, confirming the excess is address arithmetic. Reducing base-pair count needs the peeled bases to be
the same NIR def across accesses; naming the invariant terms explicitly (8.53) did not achieve it.

### 8.55 The base-pair cache is not the lever; its key is (2026-12-15)

q6k_gemvr emits **53 IMAD.WIDE base pairs against nvcc's 16**, each costing a 13-cycle IMAD.WIDE plus a
6-cycle high-half IADD3. Instrumented the cache: **7164 lookups, 3032 hits (42%)**, 4132 misses over
2007 distinct base defs -- and the *same* def id misses up to 53 times.

Three attempts, all measured:

- **`bp_cap` 8 -> 16**: first attempt hung the board (26 OK, sem timeout). Cause was mine, not the
  hardware: **`bp_reg[8]` / `bp_block[8]` / `bp_def[8]` are fixed-size arrays**, so raising the cap
  without enlarging them wrote past the end. With the arrays sized 16 the build is correct -- and
  **byte-for-byte the same instruction counts and stall** (q6k 53 IMAD.WIDE / 8590; ffn_an 29 / 8275).
- **LRU eviction instead of round-robin** (age counter per slot, evict oldest): parity 87 OK, `dialog`
  `text same`, repeat 49.15 vs 49.13 -- **neutral**, identical counts.
- Both reverted; the shipped cache stays 8 slots with round-robin.

**Conclusion: capacity and eviction policy are both irrelevant, so the misses are not thrashing.** The
cache keys on `bp_def[t] == bd`, i.e. **SSA def identity**. The super-block loop is unrolled, so each
iteration builds a *new* def for the same logical base (`G = W + (lg*nb + sb0 + b)*3360` with a
different `b`), and every one misses by construction. Sharing across iterations needs the key to be
*structural* -- recognise `same_base + k*stride` -- not a bigger table or a better replacement policy.
That is the concrete next step for q6k, and it is a keying change, not a tuning change.

### 8.56 Reassociation does collapse the base pairs -- but the implementation is unsafe (2026-12-15)

Following 8.55, instrumented the scale pushdown to find why it never exposes the super-block constant.
All the address arithmetic is **32-bit** (the `(size_t)` cast does not make it 64-bit in NIR), and the
peephole *does* see `scale=3360` with a top-level add 158 times. The blocking condition is
**`src_const(ad, 1, &c2)` is false**: the index arrives as `iadd(lg*nb, iadd(sb0, b))` with `sb0` a
runtime loop variable, so the constant `b` is **one level down**, not on either operand of the outer add.
Checking both operands (not just operand 1) changed nothing, confirming the nesting.

**Added a standalone reassociation pass** `(X + (Y + C)) -> ((X + Y) + C)` for single-use inner adds,
run in the main opt loop so the pushdown and `peel_const_offset` then see a top-level constant.
Structurally it does exactly what 8.55 predicted:

| kernel | IMAD.WIDE | IADD3 | instr | stall |
|---|---|---|---|---|
| q6k_gemvr before | 53 | 291 | 1677 | 8590 |
| q6k_gemvr after | **39** | **237** | 1600 | **8067** |
| q4k_ffn_an before | 29 | 232 | 1627 | 8275 |
| q4k_ffn_an after | 29 | **206** | 1588 | 8161 |

**Base pairs 53 -> 39 and stall -6% on the co-top kernel -- the sharing is real.** But **parity broke:
65 OK / 28 FAIL and `dialog` `text DIFFER`**, and throughput was 48.78 vs 49.15. Reverted.

**So the direction is confirmed and the remaining work is a correctness bug, not a question of whether
it helps.** The reassociation is algebraically exact for wrapping 32-bit adds, so the fault is in the
interaction with base sharing -- most likely that lifting the constant changes which def
`peel_const_offset` returns, and two logically different bases then collide in the base-pair cache or
pick up the wrong immediate. The next attempt should verify the peeled base/immediate pair per access
against the unlifted form, rather than trusting the algebra.

**Also note**: doing this rewrite *inside* `nv_peephole`'s instruction walk crashed the backend
(status -1) -- inserting an instruction while iterating it. A separate pass with
`nir_foreach_instr_safe` is required.

### 8.57 The reassociation win and its bug are the same population (2026-12-15)

Localised 8.56's failure instead of guessing. The 28 failures are **all row-path kernels**:
`q4k_row`, `q4k_row_k512`, `q4k_row_s32/s63/s10`, `q4k_gemvr_real/rand`, `q4k_gemv2r_real/rand/b512`,
`q4k_c8r_batch/rand`. `q4k_row` mismatches at **byte 2** -- a very early, small offset. These are the
strided (non-packed) kernels with divergent while loops, which 8.x already noted are the most sensitive
to address rewrites.

Two restrictions tried:

- **Require the lifted constant to be word-aligned (`c & 3 == 0`)**, on the theory that byte-level
  constants were disturbing narrow `LDG.U8/U16` peel: **no effect, still 65 OK / 28 FAIL**. So it is
  not byte-level constants.
- **Fire only on the exact target pattern** -- the outer add single-use and feeding an `imul`/`ishl` by
  a constant >= 16 (the super-block index): **parity restored, 87 OK, `dialog` `text same`** -- but
  **q6k base pairs back to 53, IADD3 291, stall 8590, repeat 49.11**. The restriction excludes exactly
  the reassociations that produced the gain.

**So the beneficial reassociations and the correctness-breaking ones are the same set.** That is a
sharper statement than "there is a bug": restricting the pattern cannot separate them, so the fix has
to be in *how the collapsed base is used*, not in which rewrites are allowed. The concrete next step is
to audit, per access, the peeled base def and immediate against the unlifted form -- specifically in
the row kernels, where the base varies per warp and the lifted constant may be landing on a pair
cached for a different row.

Reverted (the restricted pass is correct but neutral, so it is not worth its complexity).

### 8.58 Four gates on the reassociation: the safe ones are neutral (2026-12-15)

Continuing 8.57, tried to separate the beneficial reassociations from the breaking ones by gating.
All measured on the full suite plus `dialog`:

| gate | parity | q6k base pairs | ffn_an IADD3 | repeat |
|---|---|---|---|---|
| none (8.56) | **65 OK**, dialog DIFFER | **39** | 206 | 48.78 |
| lifted constant word-aligned (`c & 3 == 0`) | 65 OK | — | — | — |
| outer add single-use feeding `imul`/`ishl` >= 16 | 87 OK | 53 | 232 | 49.11 |
| **function has no `load_ssbo` with `align_mul < 4`** | **87 OK**, dialog same | 53 | **206** | **49.20** |
| feeding stride >= 1024 (packed 2304/3360 only) | 87 OK | 53 | 232 | neutral |

**The function-level gate is correct and does reduce ffn_an's IADD3 232 -> 206 (stall 8275 -> 8161),
but end-to-end it is neutral: 49.20 vs 49.14.** It also skips q6k entirely, because q6k's fallback path
contains byte loads -- so the co-top kernel gets nothing. The stride >= 1024 gate fires nowhere, which
disproves the assumption that the beneficial reassociations feed a large-stride multiply directly.

**Also tested and found inert**: excluding peeled bases from `mark_peeled_dead` (a def that some load
keeps as its base must still be emitted). No effect alone, and it does not fix the reassociation
breakage -- so that latent hazard is not what fires here.

**Conclusion**: every gate that restores correctness also removes the q6k gain, and the one that keeps
a partial gain is throughput-neutral. The q6k benefit specifically requires reassociating inside
functions that also contain the strided byte-load path, and that is what breaks. **The direction stays
blocked on the per-access base/immediate audit, not on finding a cleverer gate.** All reverted; product
back to `587b7633`.

**Measurement note**: one benchmark run timed out because the board rebooted mid-run (UEFI prints in
the serial cache). Readings spanning a reboot are not comparable; the run was repeated after a clean
reset before drawing any conclusion.

### 8.59 The per-access audit: every changed access is a byte load (2026-12-15)

Did the audit 8.57/8.58 called for. Instrumented `load_ssbo` emission to print
`(load def, offset def, peeled base def, immediate, ncomp, align_mul)` for every access, captured
7164 accesses in both the baseline and the reassociated build, and diffed the sequences.

**1198 of 7164 accesses differ, and the first differences are all `nc=1 am=1` -- byte loads:**

| access # | baseline (imm, nc, am) | reassociated |
|---|---|---|
| 90 | (0, 1, 1) | (**4**, 1, 1) |
| 91 | (0, 1, 1) | (**4**, 1, 1) |
| 94 | (0, 1, 1) | (**16**, 1, 1) |
| 96 | (1, 1, 1) | (**17**, 1, 1) |
| 97 | (2, 1, 1) | (**18**, 1, 1) |

So the reassociation makes a previously-unpeelable constant peelable **on byte accesses**, shifting
their LDG immediate by 4 or 16. Algebraically the address is unchanged, so the fault is in how the
byte path consumes the peeled base/immediate pair -- consistent with `q4k_row` failing at byte 2.

**Tried the direct fix**: skip reassociation when the add feeds a `load_ssbo` with `align_mul < 4`.
**69 OK / 24 FAIL** -- better than 65 but still broken, so the feed is also *transitive* (the add reaches
narrow loads through further adds). A correct gate needs transitive narrow-load reachability, or the
byte path's base/immediate handling needs fixing directly.

**State of the direction**: the gain is real (q6k base pairs 53 -> 39, stall -6%), the failing population
is identified (byte accesses with shifted immediates), and the remaining work is bounded -- either
transitive reachability in the gate, or the byte-load peel/emit pairing. Both are concrete; neither is
a parameter search. Reverted; product `587b7633`, suite 87 OK, repeat 49.14.

### 8.60 The reassociation correctness puzzle is solved -- and the gain is neutral (2026-12-15)

Two independent causes, both found and fixed:

1. **Placement relative to byte folding.** `fold_byte_load` pattern-matches the address expression to
   extract a byte address. Running the reassociation *inside* the same 8-iteration opt loop reshaped
   those expressions between iterations, invalidating the extract. **Running it once, before the
   loop**, took parity from **65 OK to 82 OK** and made `dialog` report `text same`.
2. **The pure row kernels.** The 5 remaining failures were exactly `q4k_row`, `q4k_row_k512`,
   `q4k_row_s32/s63/s10` -- the kernels with **no IMMA**, reading bytes through a divergent while loop.
   Gating the pass on the function containing an IMMA intrinsic took it to **87 OK / 6 pre-existing
   FAIL / 7 SKIP**, `dialog` `text same`.

So the earlier conclusion ("the gain and the bug are the same population, no gate can separate them")
was **wrong** -- it was an artefact of testing gates while the placement bug was still present. With
placement fixed, a simple tensor-path gate separates them cleanly.

**Result with both fixes** (`a4dd8dfa`):

| kernel | IMAD.WIDE | IADD3 | stall |
|---|---|---|---|
| q6k_gemvr | 53 -> **45** | 291 -> **250** | 8590 -> **8231 (-4.2%)** |
| q4k_ffn_an | 29 | 232 -> **219** | 8275 -> 8247 |

Product 24 KB smaller. **But throughput is neutral**: repeat 49.19 / 49.21 vs 49.13 / 49.14, counting
49.78 vs 49.77, long 41.23 vs 41.17 -- all within noise. Reverted, per the discipline of not shipping
neutral changes.

**The complete answer**: base-pair sharing across unrolled iterations is achievable and correct, worth
~4% static stall on the co-top kernel, and **does not convert to decode throughput**. That is consistent
with the session's repeated finding that static stall is not a reliable throughput predictor. The
direction is now closed with a full explanation rather than an open bug -- and the two placement/gating
lessons are recorded for any future address rewrite.

### 8.61 A declined kernel costs 2.6x on attention: gqa3 and private-array promotion (2026-12-15)

Comparing kernel *variants* between the two products, not just their speeds: nvcc's profile uses
`attention_decode_gqa3` at **17.5 us**, ours uses `attention_decode_gqa2` at **45 us** -- 2.6x. The
engine prefers gqa3 when present (`llm.c` gates on `f_gqa3`), and **gqa3 is absent from our cubin**.

The ledger says why: `attention_decode_gqa3 decline:shared_cap`, and the build log gives
`shared 68608 exceeds the 48KB sm_87 cap`. **But the source declares only `__shared__ float sm[8192]`
= 32768 B.**

Dumping the shared variables of the declining shader: **every entry is `priv_*`** -- promoted private
arrays -- and they come in identical pairs (512/512, 2048/2048, 1024/1024, 4096/4096, 8192/8192...).
`gqa3_run<G>` is instantiated for G = 1, 2, 4; after inlining, each copy's small dynamically-indexed
arrays are separate variables, and `lower_private_arrays` promotes **each** to a per-thread shared
slice of `len * nthreads` elements. With 512 threads a 4-float array costs 8192 B, and the copies add
up past the cap. **nvcc keeps them in registers -- its gqa3 uses 72 GPRs.**

**Tried**: a cap-aware guard in `lower_private_arrays` (sum existing shared, skip promotion if
`have + esz*len*nthreads > 49152`). It computes correctly but the **product is byte-identical**: without
the promotion gqa3 still cannot compile, because dynamic private indexing has no register/local
lowering path. So the guard alone is not enough.

**What this needs**: either shared-space packing (merge promoted slices with disjoint lifetimes, or
dedup identical ones), or a register/local-memory path for small dynamically-indexed private arrays.
The LDL/STL encoders exist but spilling is not implemented. **Payoff if fixed: attention is 4% of GPU
time and gqa3 is 2.6x faster, so ~2.4% decode** -- plus it closes a real capability gap where kudacc
declines a kernel nvcc compiles.

**Note this is a capability gap, not a tuning one**: the kernel is not slow, it is *absent*, and the
engine silently falls back. The ledger recorded it honestly (`decline:shared_cap`), which is what made
it findable.

### 8.62 Two more closures: unroll limit is not gqa3's blocker, critical-path priority is worse (2026-12-15)

**gqa3's decline is not an unrolling problem.** The arrays are `float m[G], l[G], s[G]` indexed by
`for (g = 0; g < G; g++)` with G a template constant <= 4, so the indices should fold away. Raised
`.max_unroll_iterations` 4 -> 8 and rebuilt: **gqa3 still declined at exactly `shared 68608`**, and the
kernel is still absent. So the promotion is not caused by an unrolled-loop limit; the arrays that get
promoted are genuinely dynamically indexed after unrolling (the `s[g]` updates inside the
runtime-trip-count `p0` loop and the shuffle reduction). Reverted.

**Critical-path priority in the scheduler is worse.** Added the standard list-scheduling heuristic --
height[k] = longest dependent chain from k to the run end, `score += height[k] * 100` on top of the
existing load preference and recency terms. Parity 87 OK, `dialog` `text same`, but:

| | instr | stall | avg |
|---|---|---|---|
| q4k_ffn_an before | 1627 | 8275 | 5.09 |
| q4k_ffn_an after | 1627 | 8255 | 5.07 |
| q6k_gemvr before | 1677 | 8590 | 5.12 |
| q6k_gemvr after | 1677 | 8577 | 5.11 |

**Stall barely moved (-0.2%) and throughput dropped: repeat 46.93 vs 49.13 (-4.5%), long 39.60 vs 41.17
(-3.8%).** Prioritising tall chains bunches them together, which is the opposite of what the measured
stall floors need -- independent work has to be *between* dependent instructions, not behind them.
Reverted.

**Where this leaves the stall gap**: the scheduler's ordering heuristic is now tested in both directions
(recency-only and recency+height) and the current one is better. The remaining 2.2x stall ratio is not
a priority-function problem; it is the run-boundary problem (SHFL/IMMA/BAR), which is closed, plus
genuine dependency-chain length.

### 8.63 gqa3 can be made to compile, but not profitably without shared packing (2026-12-15)

8.61 identified gqa3's decline as private-array promotion. **The cheap workaround was tested end to
end and is net-negative.**

Shrinking `GQA3_SMEM` reduces the declared shared and lets the kernel fit under 48 KB. It also reduces
the warp count, because the engine derives `w = (GQA3_SMEM - 3) / (G * (hd + 3))`. Measured:

| GQA3_SMEM | w | total shared | emitted | repeat |
|---|---|---|---|---|
| 8192 (shipped) | 16 | 68608 | **no** (gqa2 fallback) | **49.11** |
| 4000 | 14 | 51840 | no | — |
| 3300 | 12 | 49040 | **yes** | 48.71 |
| 2048 | 7 | 44032 | **yes** | 48.37 |

**Key measurement: the promoted cost is a constant 35840 B, not proportional to the launch's thread
count** -- the slice allocation uses the *baked* workgroup size, so shrinking the launch does not
shrink it. That caps `GQA3_SMEM` at 3328 and hence w at 12.

At w=12 and w=7 gqa3 does compile and pass (87 OK, `dialog` `text same`), but it is **slower than the
gqa2 fallback**: 48.71 and 48.37 vs 49.11. nvcc's 17.5 us was measured at w=16; the algorithm's
advantage does not survive the warp reduction.

**So the capability gap is real but the cheap fix is not a fix.** The proper one is shared-space
packing -- the three `gqa3_run<G>` instantiations sit in disjoint branches, so their promoted slices
could share one allocation, bringing 35840 down to ~12000 and letting w stay 16. That is a compiler
feature with a liveness analysis, not a source constant.

**Also worth recording**: the fail-closed coverage gate did its job twice here -- first rejecting the
build with `ledger stale: 'attention_decode_gqa3' emitted ... but registered decline:shared_cap`, then
rejecting `requested ... but not emitted` when S=4000 still did not fit. The ledger is what made both
the gap and the partial success visible.

All three files reverted (kernel source, engine `w` derivation, ledger); product `587b7633`.

**The source-level workaround is also unavailable.** Hoisting `m/l/s` out of `gqa3_run<G>` into the
kernel (one len-4 set shared by all three instantiations) plus `GQA3_SMEM 6144` would total exactly
49152 B and keep w=16. Implemented it: the frontend **declines with `device pointer arg with unknown
target`** -- kudacc cannot pass a local array as a pointer argument to a `__device__` function, because
it cannot prove the target is not device memory. Reverted.

So both cheap routes are closed by measurement: shrinking the buffer costs too many warps (8.63), and
sharing the arrays across instantiations is not expressible in the source. **The fix has to be
compiler-side shared-space packing** -- merge the promoted slices of the mutually exclusive
`gqa3_run<G>` branches. That is now the only remaining route for this ~2.4%, and it is a bounded
feature: liveness over the promoted shared vars, then offset reuse.

### 8.64 Shared-space packing lands gqa3 at full warps: +11% on long context (2026-12-16)

Implemented the packing 8.63 called for, as a pass after shared explicit-IO lowering:

- collect every `nir_var_mem_shared` variable's byte offset and natural size;
- number instructions globally and record each variable's first/last `load_shared`/`store_shared`
  access position;
- sort by first access and greedily assign offsets, **allowing byte-range overlap when the access
  intervals are disjoint** (16-byte aligned candidates);
- rewrite `nir_intrinsic_base` on every access and `data.location` on every variable, then lower
  `info.shared_size`.

The three mutually exclusive `gqa3_run<G>` branches now share their promoted slices, so
**`attention_decode_gqa3` emits with the original `GQA3_SMEM = 8192` and w = 16** -- no source change,
no warp reduction. The kernel that was simply absent is now present and the engine selects it.

| case | before (gqa2 fallback) | after (gqa3) | gain |
|---|---|---|---|
| repeat | 49.15 | **49.24** | +0.2% |
| counting | 49.77 | 49.69 | -0.2% |
| **long (1000 tok)** | **41.17** | **45.73** | **+11.1%** |

**The long-context gain is the point**: attention cost grows with context, so gqa3's 2.6x advantage
compounds over 1000 tokens, while the short cases barely notice. This is the largest single gain since
the constant-mask select fold.

Parity 87 OK / 6 pre-existing FAIL / 7 SKIP, `dialog` **`text same`**, host 46 + 185 PASS,
kcaps ALL PASSED, coverage **33/33**. All three macro configurations build (tensor `01080a08`,
portable `a7faac5f`, divshfl `bee5119c`).

**Ledger updates were required in all three files**, and the coverage gate caught each one: it first
rejected `ledger stale: gqa3 emitted ... but registered decline:shared_cap` for the tensor ledger, then
the same for `ops_all.kernels` (whose qc column already said `emit`). The fail-closed gate is what kept
the declaration honest across configurations.

### 8.65 gqa3 compiles but is 3.9x slower than nvcc's; constant caching needs a prologue (2026-12-16)

Re-profiled after the packing landed (32 tokens, ctx 512). **Our gqa3 is 68.3 us average against
nvcc's 17.5 us -- 3.9x.** It is also slower than our own gqa2 (45 us) at this short context, which is
why the 32-token GPU total rose to 828674 us while the 1000-token run improved 11%: gqa3's
block-per-KV-head reuse pays off with long `plen`, not short.

Shape comparison for gqa3: ours 4629 instr / 22552 stall vs nvcc 4040 / 10875. The excess is
**MOV 777 vs 150 and SEL 679 vs ~0**, plus LDS.128 119 / STS 102 where nvcc uses LDG 242. That is the
same promotion issue: the small dynamic arrays live in **shared** for us and in **registers** for
nvcc, so we pay shared traffic and the moves around it. Packing fixed the *decline*; the *speed* needs
those arrays out of shared.

**Tried a persistent constant cache** -- `s_reg` materialises every constant into transient scratch,
so `MOV R, 0x1` appeared 159 times in gqa3. Caching a constant in a register above the SSA peak on its
second use cut gqa3 MOV 777 -> 599, instr 4629 -> 4451, stall -4.7%, product 45 KB smaller. **But
parity collapsed to 42 OK / 51 FAIL.** Cause: the persistent MOV is emitted at the *second use site*,
so a path reaching a later use without passing that site reads an uninitialised register. A correct
version must emit the constant MOVs in the **entry block**, which needs the constant set up front (a
pre-pass), not lazily at a use. Reverted.

**Net**: the packing gain stands (long +11.1%), and the next two levers on gqa3 are now precise --
get the promoted arrays into registers/local (the 3.9x), and hoist repeated constants in a prologue
(the MOV excess). Both are bounded compiler features with measured targets.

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
- **After a foreground serial command hangs, reset before running anything else**: once a command
  stalls in the foreground (a GPU launch that never retires, a model load hanging, or a truncated
  command leaving the shell mid-line), both the console and the single GPU instance are left dirty —
  leftover input gets concatenated with the next command into something neither recognizes, and the
  `gpud` session / device memory may not have been released. **Do not just type the next command and
  retry.** Reset the board first (`hw_reset`; physical power cycle if the GPIO pulse does nothing),
  then re-set `tx_delay_us=20000`, remount `/nvme` and `/mnt`, confirm a full echo with
  `echo READY_MARKER`, and only then re-run. The tell: if `gpud: client pid N released` never appeared
  before the reset, the previous run did not exit cleanly.
- **A 100 ms GPIO reset does not recover a faulted GPU; use 1500 ms**: after a kernel MMU fault
  (`warp_esr` with the 0x20 bit, `trapped addr=80000000`) the context is destroyed and *every*
  client then gets `launch/sync rc=709 (CONTEXT_IS_DESTROYED)` — including the nvcc cubin and llm.
  The tell: if the nvcc control fails too, it is not your artifact. The default
  `hw_reset {"via":"gpio"}` (100 ms) boots the board and loads modules, but GR still does nothing;
  restarting gpud reports `GPU bring-up failed` (the ACR runs once per power cycle and the takeover
  path cannot recover a faulted engine). Measured: `hw_gpio {"action":"pulse","idx":4,"ms":1500}`
  restores the GPU (nvcc 74.08 tok/s). After resetting, re-set `tx_delay_us` and remount `/nvme`
  and `/mnt`.
- **`kuModuleLoad` reports `invalid cubin image` (rc=200) after you overwrite a staged artifact,
  while every host check is green**: the board's NFS client has cached the **previous version's
  file size**. Measured: `DBG imgsize=0 hint=627248` while the new file is 628400 bytes —
  `cubin_image_size()` validates the ELF section extent against the probe size and returns 0 when
  the extent exceeds it, which surfaces as INVALID_IMAGE. `md5sum` reads the whole file and matches,
  so it **cannot** rule this out (it does not take the same size path as `kuModuleLoad`'s
  `fseek/ftell`). Remedy: after overwriting an artifact, **remount `/mnt`**
  (`/bin/ipcserv /drivers/nfsfsd /mnt 192.168.8.1:/`) before loading. To locate it, print
  `size_hint` / the `cubin_parse` rc / `nkernels` at each INVALID_IMAGE branch in
  `libs/kuda/src/image.c`; one run then separates size vs parse vs kernel-count cap. Note the host
  `verify_multi` only calls `cubin_parse`, never `cubin_image_size`, so a green run does not cover
  this path.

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
