# Q8B kuda Step by Step: Build, SD Card, Boot Test and Expected Results

> Language: **English** | [中文](q8b-kuda-step-by-step.zh.md)

<img width="1707" height="1280" alt="6322204facb86a6336dd310e416331dc" src="https://github.com/user-attachments/assets/51feac65-b2c1-47dd-a4a3-2f46868ef475" />


Board: Radxa Dragon Q8B (SC8280XP / Adreno 690). The flow is: **build → create the SD card →
boot on the board → run the three models → compare against the expected results**. Pitfalls and
diagnostics are collected in chapter 8; the main flow only says what to do.

- The machine directory is `hardwares/qcom/8gen3` (older documents say `machines/qcom/8gen3`; the
  submodule was renamed).
- The numbers in chapter 5 come from the **2026-12-07 re-measurement** (code baseline hardwares
  `8c79323d` / projects `0ac27295`; only the SD slot probe, GPU default-on and this document were
  added afterwards, none of which affects these numbers), with BIOS `Target Memory Frequency
  = 4184 MT/s` (= 2092 MHz), same board.
- The commands in chapter 3 come from a card that was actually produced and booted (OrbStack
  `debian` VM).

---

## 1. Prerequisites

| Item | Requirement |
|---|---|
| Cross toolchain | `brew install --cask gcc-aarch64-embedded` (Arm GNU Toolchain, provides `aarch64-none-elf-*`); afterwards check `which aarch64-none-elf-gcc` and add its `bin/` to PATH if missing (do not install `aarch64-elf-gcc`, see 8.1) |
| Host tools | `python3`, `clang`/`clang++` (used by the host shader generator) |
| SD card environment | Linux (an OrbStack `debian` VM here, card passed through USB as `/dev/sda`); macOS cannot mount ext3 |
| Serial | 115200 8N1; confirm the device with `ls /dev/cu.usbserial*` (`…951` is the raspi5, do not mix) |
| Models | `llama.gguf` (807MB) / `model.gguf` (Qwen3-4B, 2.5GB) / `g4.gguf` (Gemma4-E4B, 4.98GB); keep them on the host NFS or copy them into the system partition |

---

## 2. Build

**Run every machine-side build from inside `hardwares/qcom/8gen3`** (`final` uses
`FINAL_DIR = build_$(ARCH)` relative to the current directory; calling it elsewhere puts the
artifacts in the wrong place and `efi` packaging then cannot find `../system/build_aarch64`).

```bash
cd hardwares/qcom/8gen3

make -C kernel HW=8gen3 ARCH=aarch64     # -> kernel/kernel.bin
make -C system x HW=8gen3 ARCH=aarch64   # userspace; final lands in system/build_aarch64/
make -C efi                              # -> efi/{BOOTAA64.EFI,kernel.bin,initramfs.img(+.lz4)}
```

`system` targets are cumulative: `basic ⊂ network ⊂ gui ⊂ x` (`x` is the default and includes the
desktop and all drivers). For the correct order after a clean, see 8.1.

### 2.1 Q8B test stack (ops.q8b / kuda_vec_add / llm)

```bash
# 1) KUDA kernel image ops.q8b (a GPU kernel table, not a disk image); cwd must be
#    system/libs/kuda because shaders/ is a relative path
cd hardwares/qcom/8gen3/system/libs/kuda
make -f tools/Makefile.host image OUT=/tmp/qcom8gen3-kuda HOST_CC=clang HOST_CXX=clang++

# 2) install the image and build the test program (back in the platform directory)
cd hardwares/qcom/8gen3
cp /tmp/qcom8gen3-kuda/ops.q8b system/build_aarch64/lib/kuda/ops.q8b
make -C system/libs/kuda test HW=8gen3 ARCH=aarch64

# 3) llm: must be built gguf -> tok -> engine -> bin (each lib installs its headers into the SDK)
cd projects/llm
for d in gguf tok engine; do make -C libs/$d HW=8gen3 ARCH=aarch64; done
make -C bin/llm HW=8gen3 ARCH=aarch64
```

These three artifacts have to be copied into the machine build directory by hand (`make x`'s
`final` does not move them):

| Artifact | Produced at | Copy to |
|---|---|---|
| `ops.q8b` | `/tmp/qcom8gen3-kuda/ops.q8b` | `hardwares/qcom/8gen3/system/build_aarch64/lib/kuda/ops.q8b` |
| `kuda_vec_add` | `system/build_aarch64/8gen3/rootfs/bin/kuda_vec_add` | `hardwares/qcom/8gen3/system/build_aarch64/bin/kuda_vec_add` |
| `llm` | `system/build_aarch64/8gen3/rootfs/bin/llm` | `hardwares/qcom/8gen3/system/build_aarch64/bin/llm` |

### 2.2 Build projects (`make projs`, optional)

```bash
cd hardwares/qcom/8gen3/system
make projs                        # interactive checkbox menu; non-tty / make -n / PROJS_NOSEL=1 = build all
make projs vulkan opengl          # build only the named projects
make clean projs [dirs]           # clean only projects/, keep system outputs and the staged SDK
```

- The entry point is `system/platform/make.inc:61-90`; `make -C projects list_dirs` prints the
  buildable list.
- `make projs` ends with `cp -r projects/{usr,data}` and `make final`, so the output lands directly
  in `system/build_aarch64/`; running `make` by directory name from inside `projects/` does **not**
  run `final`.
- **`llm` and `kuda` are not in the list**; build them separately as in 2.1.
- `projects/make.inc` defaults to `HW=virt` → **you must pass `HW=8gen3` explicitly**.

### 2.3 Four checks before packaging

1. **The artifacts must be built from the current source** — `make -C efi` only packages, it does
   not rebuild userspace; run `make -C system x` before packaging (see 8.1 for the criterion).
2. **The `kernel.conf` build copy must not be stale** — `efi/Makefile` reads
   `system/build_aarch64/etc/kernel/kernel.conf` while the real source is
   `system/etc/basic/kernel/kernel.conf`; an SD boot needs `rootfs = auto` (or `sd`).
3. **Keep `etc/init.rd` exactly as built (xwin)** — do not swap in `system/etc/basic/init.rd` (it
   starts a second uartd and the serial console dies after switchroot, see 8.4).
4. **The kernel must probe the SD slot** — `board_has_sd_slot()` in `kernel/bsp/sd.c` (see 8.3).

---

## 3. SD card creation

Order: create the EFI partition and copy EFI/kernel/initramfs into it, then create the system
partition and copy `build_aarch64/` into it. Run the following on Linux with the working directory
`hardwares/qcom/8gen3/system` (`../efi` is the machine's efi directory).

### 3.1 Wipe and partition

```bash
ls /dev/sd*; lsblk -o NAME,SIZE,MODEL,PTTYPE,PARTTYPE,FSTYPE,LABEL,START,MOUNTPOINTS /dev/sda
sudo wipefs -a /dev/sda                       # remove every signature
SIZE_MB=$(sudo blockdev --getsize64 /dev/sda | awk '{print int($1/1048576)}')
sudo dd if=/dev/zero of=/dev/sda bs=1M count=16 conv=fsync                       # wipe first 16MB
sudo dd if=/dev/zero of=/dev/sda bs=1M seek=$((SIZE_MB-16)) count=16 conv=fsync  # wipe last 16MB
sudo partprobe /dev/sda; sudo udevadm settle

sudo sfdisk --force --no-reread /dev/sda <<'EOF'
label: dos
unit: sectors

start=2048, size=262144, type=ef, bootable
start=266240, type=83
EOF
sudo partprobe /dev/sda; sudo udevadm settle
```

| Partition | Sectors | Filesystem | Purpose |
|---|---|---|---|
| p1 | 2048–264191 (128 MiB) | FAT32, label `EFI`, MBR type `0xEF` | UEFI boot: `EFI/BOOT/BOOTAA64.EFI` + `8gen3/{KERNEL.BIN,INITRAMFS.IMG}` |
| p2 | 266240–end | ext3 `-b 4096 -I 128`, MBR type `0x83` | EwokOS rootfs, full copy of `build_aarch64/` |

Why `0xEF`, why p2 starts at 266240, and what GPT cards do wrong: see 8.2.

### 3.2 EFI partition (p1)

```bash
sudo mkfs.fat -F32 -n EFI /dev/sda1
sudo mount /dev/sda1 /mnt/efi
sudo mkdir -p /mnt/efi/EFI/BOOT /mnt/efi/8gen3
sudo cp ../efi/BOOTAA64.EFI  /mnt/efi/EFI/BOOT/BOOTAA64.EFI
sudo cp ../efi/initramfs.img /mnt/efi/8gen3/INITRAMFS.IMG
sudo cp ../efi/kernel.bin     /mnt/efi/8gen3/KERNEL.BIN
sync; sudo umount /dev/sda1
```

- `\EFI\BOOT\BOOTAA64.EFI` is the removable-media default path; the BIOS default
  `Boot Device Order` is **USB → SD Card → NVMe → UFS** (chapter 6).
- The loader only reads FAT, and under `\8gen3\` there are **exactly four candidate names and no
  fallback** (see 8.2); use uppercase file names throughout.
- The boot image is the plain `initramfs.img` (16MB) produced by `make -C efi`. It only contains
  what booting needs and **does not contain llm / kuda_vec_add / ops.q8b / g2dd / netd / nfsfsd** —
  those come from the system partition.

### 3.3 System partition (p2)

```bash
sudo mkfs.ext3 -b 4096 -I 128 /dev/sda2
sudo mount /dev/sda2 /mnt/system
sudo cp -rf build_aarch64/* /mnt/system/

# optional: offline models (~8.3GB for all three)
sudo mkdir -p /mnt/system/models
sudo cp /mnt/mac/Users/tony/work/nfs-orin/{llama,model,g4}.gguf /mnt/system/models/
sync; sudo umount /dev/sda2
```

After copying, confirm the test stack is complete:

```
etc/init.rd  etc/kernel/kernel.conf
bin/llm  bin/kuda_vec_add  bin/devcmd  bin/sleep
lib/kuda/ops.q8b
drivers/8gen3/{g2dd,net,nfsfsd,uartd,soundd}
etc/firmware/adreno/{a660_gmu.bin,a660_sqe.fw,sc8280xp/...}
```

### 3.4 rootfs policy

`rootfs =` in `/etc/kernel/kernel.conf` accepts `sd` / `usb` / `self` / `nvme` / `auto` (plus an
optional `bootnet=1`); `auto` tries `self → sd → usb → nvme → net`
(`system/basic/sys/init/init.c:230-263,365-370`). Use `auto` or `sd` for an SD boot; **the copy in
the boot image is the one that counts**, not the one in the system partition.

### 3.5 Verify before unplugging

```bash
sudo fsck.fat -n /dev/sda1; sudo fsck.ext3 -fn /dev/sda2
sudo fdisk -l /dev/sda | tail -6          # MBR, p1=ef, p2 is the last partition
sudo mount -o ro /dev/sda1 /mnt/efi; sudo mount -o ro /dev/sda2 /mnt/system
sudo find /mnt/efi -type f | sort         # only EFI/BOOT/BOOTAA64.EFI + 8gen3/{KERNEL.BIN,INITRAMFS.IMG}
sudo mount -o loop,ro /mnt/efi/8gen3/INITRAMFS.IMG /mnt/img
sudo grep -n '^rootfs' /mnt/img/etc/kernel/kernel.conf     # must be auto (or sd)
sudo umount /mnt/img
sudo head -2 /mnt/system/etc/init.rd      # xwin (starts with @export TZ=CST-8)
sudo sha256sum /mnt/efi/EFI/BOOT/BOOTAA64.EFI /mnt/efi/8gen3/{KERNEL.BIN,INITRAMFS.IMG} \
               /mnt/system/bin/{llm,kuda_vec_add} /mnt/system/lib/kuda/ops.q8b
sudo umount /mnt/efi /mnt/system
```

Measured on the card (2026-12-07): `BOOTAA64.EFI` `e3bd797e…`, `KERNEL.BIN` `eb114630…`,
`INITRAMFS.IMG` `53e5e599…`, `llm` `c4d35e98…`, `kuda_vec_add` `6c9f5ed4…`,
`ops.q8b` `0fcb77ea…`; `fsck` clean.

---

## 4. Boot test

### 4.1 Expected serial output

```text
[uefi] platform model: Radxa Dragon Q8B
[uefi] try local \8gen3\KERNEL.BIN
[uefi]   self SFS (<src>) ok, 852392 bytes
[uefi] try local \8gen3\INITRAMFS.IMG.LZ4      # failing here is normal when there is no LZ4
[uefi] try local \8gen3\INITRAMFS.IMG
[uefi]   self SFS (<src>) ok, 16777216 bytes
[uefi] ExitBootServices retry

=== ewokos booting ===
kernel: init kernel malloc     ... [OK]
kernel: init sd                ... sd: 4bit try          # boards with a slot really probe; success prints [OK]
kernel: load kernel config     ... [OK]
kernel: remapping kernel mem   ... [OK]
  machine              Radxa Dragon Q8B
  arch                 aarch64-16k
  cores                8
  kernel_timer_freq    1024
  mem_offset / phy mem size / usable mem size / mmio_base / kernel image / sys_dma_base ...
-----------------------------------------------------
kernel: init kernel event      ... [OK]
kernel: loading init ... [ok]
kernel: start cores ... 0 1 2 3 4 5 6 7

init: rootfs selected=sd bootnet=0
switchroot: bootfs pid=12 /boot
[/dev/tty0] login:
```

### 4.2 Verdict

| You see | Meaning |
|---|---|
| `kernel: start cores ... 0 1 … 7` (no `N:FAIL`) | SMP is fine |
| `init: rootfs selected=sd bootnet=0` | the SD rootfs mounted |
| `[/dev/tty0] login:` **appearing once and waiting for input** | boot finished and serial input works |
| a lone `[FAILED]` line | some boot item failed; **not a test failure** (it appears on every boot) |
| `init: no rootfs backend succeeded` | rootfs did not mount → 8.3 |
| `sd: probe failed stage=…` | `stage=0x0` means the kernel never probed (by design, but it prevents the mount) → 8.3 |
| `[/dev/tty0] login:` scrolling with no echo | serial input is dead → 8.4 |

`kernel: irq enabled` is not in the current kernel source (the printf is commented out); only
builds carrying that debug printf print it, so do not use it as a criterion.

### 4.3 Run the three models

After logging in (`root`/`root`). **GPU acceleration is on by default**, so only confirm g2dd runs:

```sh
/bin/devcmd /dev/g2d stat         # output = running (the xwin profile starts it); if not:
# /bin/ipcserv /drivers/8gen3/g2dd /dev/g2d
```

Offline models on the card need no network:

```sh
export KUDA_Q8B_POOL=1
export LLM_SPEC_AB=off,lk2,lk3
/bin/llm --gen /models/llama.gguf --ctx 512 --ignore-eos --tokens 96 \
  --cubin /lib/kuda/ops.q8b \
  --prompt "Explain in one paragraph why the sky appears blue during the day."
```

Only the host-NFS path needs the network first (the xwin profile has the two eth0 lines commented
out and never starts `nfsfsd`):

```sh
/bin/ipcserv /drivers/8gen3/net    /dev/eth0
/bin/ipcserv /drivers/netd         /dev/net0 /dev/eth0
/bin/sleep 5; /bin/devcmd /dev/net0 ip
/bin/ipcserv /drivers/nfsfsd /mnt/nfs 192.168.8.1:/Users/tony/work/nfs-orin
```

- Use `model.gguf` for Qwen and `g4.gguf` for Gemma, and Gemma requires `export LLM_Q4F=2`;
  **`llm --selftest` must run with `LLM_Q4F` off** (the knob would quantize the synthetic model).
- For a quick correctness re-check, restrict to the qwen4exp subset:
  `LLM_ONLY=qwen4exp LLM_SPEC_K=2 /bin/llm --selftest /lib/kuda/ops.q8b`
  (board run 2026-12-26: 478 passed / 0 failed, covering F32 + all i-quant expert
  types + long ctx=100).
- At most 3 large allocations per boot; **two Gemma loads in one boot are not possible**, two
  Llama loads are.

### 4.4 Interactive chat mode

`llm` with no mode switch is a multi-turn interactive chat:

```sh
/bin/llm /models/llama.gguf --cubin /lib/kuda/ops.q8b --ctx 2048
```

A healthy start prints `kuda: g2d probe rc=0 version=690` → `llm: device 0: Adreno 690 (QCOM8GEN3)`
→ `qcom8gen3 cl: adreno compute bring-up OK`, then
`<model> (<arch>, ctx <N>) — type exit/quit to leave` and a `user> ` prompt.

- **`ctx` must be ≥ prompt + `--tokens`** (interactive mode defaults `--tokens` to 512). Otherwise
  it prints `llm: prompt N tokens + M new > ctx K` and **exits**; every turn re-prefills the whole
  history so the prompt keeps growing — do not use `--ctx 512`. Suggested: Llama `--ctx 2048`,
  Qwen `--ctx 1024`, Gemma `--ctx 512 --tokens 128` (Gemma OOMed at ctx2048; it only fits with
  `LLM_Q4F=2`).
- Reads stdin line by line and keeps the full history; `exit` / `quit` or Ctrl-D leaves, empty
  lines are skipped;
- statistics are printed after every turn (with speculation on they include
  `spec draft N, accepted M`);
- history is capped at 32 turns / 64 messages, then it prints `history full` and exits;
- `--tokens` defaults to 512 in interactive mode (64 in the other modes);
- options: `--cubin --system --ctx --temp --top-p --top-k --seed --stop --prof --ignore-eos`;
- `--cubin` is used as a file when it ends in `.cubin` / `.fatbin` / `.q8b`, otherwise as a
  directory with `/ops.cubin` appended;
- `export LLM_SPEC=1` enables greedy prompt-lookup speculation; `-s [--port N]` (8080 by default)
  starts an OpenAI-compatible server.

---

## 5. Expected results (measured 2026-12-07, updated 2026-12-26)

### 5.1 Platform state and correctness

| Check | Expected |
|---|---|
| `kuda_vec_add /lib/kuda/ops.q8b` (self test) | all `... : OK`, no `mismatch` (includes the attention cross-checks: 4 heads/kv/dim sets × 10 lengths × softcap on/off) |
| `llm --selftest /lib/kuda/ops.q8b` (`LLM_SPEC_K=2`) | 2026-12-26 engine (q4e prefetch thread off by default) + new `ops.q8b`, `LLM_ONLY=qwen4exp`: **478 passed / 0 failed** (F32 + IQ2_XXS/IQ2_XS/IQ2_S/IQ3_XXS/IQ3_S/IQ1_S/IQ1_M/IQ4_XS/IQ4_NL ten variants + long top_k=16 ctx=100; pool ON==OFF bit-identical). Old full baseline (2026-12-07): 865 passed / 17 failed (16 `batch==incr` tolerances + 1 quantized near-tie argmax) |
| the `vec_add` row of `kuda_vec_add … --bench` | **55.5–55.9 GB/s** (55.91 this time) |
| read-only stream (`gemv_f32` / `g4f_ple`) | 58.7–60.5 GB/s |
| `ops.q8b` | 42 kernels / 210440 B / md5 `ac54ebe3` (2026-12-26; old: 38 kernels / 199268 B / `0fcb77ea`) |
| attention microbench (`KUDA_BENCH_FILTER=attention`) | plen 30/128/512/1203/2048 → 0.0191 / 0.0408 / 0.1323 / 0.2987 / 0.4951 ms/iter |

> `KUDA_BENCH_FILTER` matches shape names by substring: `attention` skips every regular bench shape,
> so the bandwidth table silently disappears.
>
> Re-verified on Q8B on 2026-12-26 after the same round of fixes (vfs/vfsd/sdfsd/shell
> redirection): the PyTorch subset suite and the SGLang suite (cpu↔kuda included) both pass
> (see wiki chapters [29](../wiki/29-pytorch.md) and [34](../wiki/34-sglang.md)).

### 5.2 Three-model decode (ctx512, greedy temp 0, Gemma `LLM_Q4F=2`, token ids identical throughout)

| Model | Workload | off tok/s | k2 | k3 | k3 hits | prefill |
|---|---|---:|---:|---:|---|---:|
| Llama-3.2-1B | prose 96 | 54.73 | 54.82 | 55.30 | 3/7 | 183 ms |
| Llama-3.2-1B | repeat×5 64 | 54.89 | 74.76 | **87.33** | 33/35 = 94% | 201 ms |
| Qwen3-4B | prose 96 | 17.09 | 17.22 | 17.40 | 3/5 | 584 ms |
| Qwen3-4B | repeat×5 64 | 17.16 | 24.09 | **26.95** | 32/36 = 89% | 647 ms |
| Gemma4-E4B | prose 96 | 14.11 | 13.99 | 13.99 | 0/4 | 1199 ms |
| Gemma4-E4B | repeat×5 64 | 13.90 | 20.40 | **24.07** | 34/41 = 83% | 1366 ms |

Row format for parsing:
`spec_ab <k> <off|lookup k2|lookup k3> prefill <ms> decode <ms> <tok/s> tok/s draft <N> accepted <M> ids same|DIFFER`

### 5.3 Comparison with the 2026-12-03 baseline

| Model | Workload | 12-03 off / k3 | This run off / k3 | Delta |
|---|---|---|---|---|
| Llama | prose / repeat | 54.69 / — ; 54.87 / 87.50 | 54.73 / 55.30 ; 54.89 / 87.33 | +0.1% / −0.2% (within noise) |
| Qwen | prose / repeat | 17.16 / — ; 17.27 / 27.01 | 17.09 / 17.40 ; 17.16 / 26.95 | −0.4% / −0.2% (within noise) |
| Gemma | prose / repeat | 14.18 / — ; 14.32 / 24.40 | 14.11 / 13.99 ; 13.90 / 24.07 | −0.5% (within noise) / **−2.9%, −1.4% (single sample)** |

- Llama / Qwen / Gemma prose: no regression.
- The Gemma repeat slowdown is a **single sample** and not confirmed (Gemma prose on another boot
  with the same binary differs by only −0.5%).
- prefill differs a lot from the 12-03 document (Llama/Qwen faster, Gemma slower) — **an
  observation, not a conclusion**.

### 5.4 kudacc-compiled image matches the baseline (2026-12-17 measurements)

The kudacc-compiled q8b image (68 kernels after the extensions merge) is
signed off on the same board:

- **Numerical equivalence**: `llm --gen-ids <model> <ids> 32 --cubin <image>`
  greedy 32-token output is **bit-exact** against the generate.c baseline
  image.
- **Performance** (synthetic bench_c256 model, same-board alternating A/B,
  kd24 image):

| Metric | generate.c baseline | kudacc kd24 |
|---|---|---|
| pp (tok/s) | 1189.66 | **1202.65** |
| tg (tok/s) | 633.63 | **637.78** |

- Re-measured on par after the extensions merge (pp ~1203 / tg ~638); the
  full 68-kernel image benches exactly on par with the 64-kernel crop (the
  four extra kernels are llm opt[] optional — zero overhead).
- **Deployment prerequisite**: the full 68-kernel image requires the system
  g2dd/adreno program-slot tables ≥68 — `ADRENO_3D_MAX_PROGS` and
  `G2DD_PROG_OWNERS` were raised 64→128 in lockstep (2026-12-17) and g2dd
  rebuilt and deployed; loading the 68-kernel image on an old g2dd fails
  (kuModuleLoad unspecified launch failure).
- A/B methodology: fixed-order runs introduce thermal bias (the later-run
  side's pp reads spuriously 2–4% low); always alternate in both directions.
- Leftovers: the `KUDACC_DIV_SHFL`/`KUDACC_TENSOR` macro configurations have
  a pre-existing nv-side GLSL frontend failure (vector `?:` condition,
  pre-existing on the extensions branch); real-model (1B GGUF) speed is not
  yet measured on board.

### 5.5 Decode-campaign re-measurement (2026-12-18)

Fresh same-board ABBA (A = kudacc 72-kernel image, B = generate.c baseline
image, same `llm` binary, synthetic bench model, `--bench` pp128/tg64,
alternating A/B/B/A):

| Metric | generate.c baseline | kudacc (72 kernels) | Delta |
|---|---|---|---|
| pp (tok/s) | 1206.15 | 1204.92 | −0.1% (parity) |
| tg (tok/s) | 635.66 | **639.62** | **+0.62%** |

- The 12-17 "+1.09% pp edge" does not survive re-measurement (thermal /
  run-order artifact); treat pp as parity. The tg +0.6% edge is consistent.
- Correctness fixes carried by this image: `q4k_gemv2` stage-2 reduction now
  sums all 8 lane-quads (it previously dropped lanes 16–31, producing wrong
  logits); f32 `gemv` on Adreno now takes the warp-per-row float4+shuffle
  body instead of the V3D scalar form (`gemv_f32` 1.56→40.43 GB/s, 25.9×;
  end-to-end pp/tg unchanged — the quantized hot path already sits at the
  ~40–45 GB/s bandwidth wall).
- **`LLM_SPEC=1`** (opt-in prompt-lookup speculative decoding) now also
  applies to `--bench` and `--gen-ids`: tg 748.1–760.8 vs 640.7 tok/s
  (**+18%**, 22/31 drafts accepted); output ids stay **bit-exact** against
  the plain run at 64 and 128 tokens. `LLM_SPEC_K=2` is slower (730.0) —
  keep the default k=1.
- **`LLM_QC_AN=1`** (opt-in fused QC decode: `q4k_qk_rope_an` / `q4k_qk_an`
  + `q6k_gemv_an` + `q4q6k_ffn_an`) cuts launches/token 44.5→31.5 and wins
  **+33%** only when every launch pays a full driver round trip
  (`KUDA_Q8B_SYNC=1` or `KUDA_Q8B_BATCH=0`: 4.16→5.54 tok/s). Under the
  default batched driver the engine **declines** fusion with a log line
  (the workgroup-parallelism collapse would cost −8% there), so no
  reachable configuration runs slower than the unfused path; ids are
  bit-exact in every regime.
- The four new AN kernels are llm `opt[]` optional — zero overhead when
  unused; the image grows 68→72 kernels.

---

## 6. Changing the default DDR frequency in UEFI

```text
Power on, press F2 → BIOS Setup
  ► Radxa Platform Configuration → DRAM Settings      ← view / set the DDR frequency
  ► Boot Maintenance Manager → Boot From File / Boot Device Order
  Continue                                              ← save and continue booting
  Reset BIOS to default settings                        ← restore defaults (reboots the BIOS)
```

Keys: arrows to move, Enter to select, ESC to go back. Related items: `Boot Device Order` (default
**USB → SD Card → NVMe → UFS**, which is what makes the SD boot work), `Auto Boot Time-out`
(5s by default), `Debugging Settings`.

The three `DRAM Settings` entries (measured on this board):

| Entry | Value | Note |
|---|---|---|
| `Stock Memory Frequency` | 3416 MT/s | read-only, what the DRAM chips support |
| `Current Memory Frequency` | 4184 MT/s | read-only, **read it back after changing Target** |
| `Target Memory Frequency` | `<4184 MT/s>` | selectable: `Auto` / `3110` / `3416` / `4184` MT/s |

MT/s and the MHz printed by the SBL are related by double data rate: `4184 ÷ 2 = 2092 MHz`
(= `Max enabled DDR Freq = 2092 MHz`), `3416 ÷ 2 = 1708 MHz` (before the change),
`3110 ÷ 2 = 1555 MHz` (= the SBL line `DDR Frequency, 1555 MHz`).

**The SBL line `DDR Frequency, 1555 MHz` is not a criterion** — it stays exactly the same after
Target goes from 3416 to 4184. Check in this order: ① read `Current Memory Frequency` back in the
BIOS; ② run the `vec_add` bench and see the bandwidth actually change.

| Reference | Before (3416 MT/s) | After (4184 MT/s) |
|---|---:|---:|
| `vec_add` (2 reads 1 write) | 46.95–46.98 GB/s | **55.5–55.9 GB/s (+18.3%)** |
| read-only stream | — | 58.7–60.5 GB/s |
| peak from frequency (MT/s × 16B) | 54.7 GB/s | 66.9 GB/s (upper bound, not measured) |
| spec LPDDR4X-4266×128bit | 68.3 GB/s | 68.3 GB/s (independent of the setting) |

Measured/peak: 86% before, 84% after — efficiency is unchanged, the gain comes from the frequency
itself. A +18% bandwidth **only turns into +4–10%** (Llama/Qwen are already overhead-dominated).
After changing DDR, re-run the `vec_add` bench before comparing absolute numbers, and never compare
across BIOS settings. Note that 4184 MT/s is above `Stock 3416 MT/s` (beyond the rated
frequency), so judge stability and thermals yourself; `Auto` and 3110 were not measured.

---

## 7. Artifacts, backups and on-board verification

- Result files: `/tmp/q8b-retest-{bw,bw2,l,qp,qr,gp,gp2,gr}.txt` (volatile)
- Backups: `~/work/ewokos-backup/q8b-retest-20261207/` (artifacts before the re-measurement),
  `~/work/ewokos-backup/q8b-sd-20261207/` (`sd.c` / `kernel.bin` / `efi/*` before the SD work)

| Item | Status | Evidence |
|---|---|---|
| UEFI reads the EFI partition | ✅ confirmed on board | `try local \8gen3\KERNEL.BIN` → `self SFS ok, 852392 bytes`; `INITRAMFS.IMG` 16777216 B |
| kernel probes the physical SD | ✅ confirmed on board | `kernel: init sd ... sd: 4bit try` |
| SD rootfs mounts + switchroot | ✅ confirmed on board | `init: rootfs selected=sd bootnet=0` → `switchroot: bootfs pid=12 /boot` |
| serial login after switchroot | ✅ confirmed on board | reached `[/dev/tty0:root]:/home/root#` |
| offline model loads from the card | ✅ confirmed on board | `/bin/llm /models/llama.gguf …` prints the model and device lines |
| GPU acceleration on by default | ✅ confirmed on board | `kuda: g2d probe rc=0 version=690` → `llm: device 0: Adreno 690 (QCOM8GEN3)` → `147 tensors, 0.74 GiB on device` |
| three-model speed on SD | ⏳ not measured | the chapter 5 numbers come from the PXE self-test payload |

The three fixes made along the way are committed: hardwares `adeb24d6` (SD slot probe),
`7cf91d26` (GPU default-on), `82af4ba9` (this document); root repo `9e2cf29a3` (gitlink).

<img width="773" height="156" alt="eb38f218a2f6a29bb7175f777dbaa16d" src="https://github.com/user-attachments/assets/2c336dfd-7594-44c6-8d97-90d60e9b4dba" />

---

## 8. Troubleshooting

### 8.1 Build

- **`aarch64-none-elf-gcc: No such file or directory`**: you installed `aarch64-elf-gcc` (the
  formula) — it provides the `aarch64-elf-*` prefix, while `system/platform/aarch64/make.rule:4-11`
  hardcodes `aarch64-none-elf-*`. Install `brew install --cask gcc-aarch64-embedded`; if you only
  have `aarch64-elf-*`, symlink `aarch64-none-elf-*` on PATH as a stand-in.
- **`make x` fails after a clean**: `basic_sys` runs `make -C libs` (including the kuda test
  program link) before `make -C system/basic`, so `kuda_vec_add` links while
  `-lg2dclient -lopenlibm -lewoksys -lgloss` do not exist yet; two passes of `make -k` do not help.
  See `hardwares/qcom/8gen3/docs/q8b-rebuild-llm-report-20261201.md` for the order: `kernel_heads ewok_heads
  platform_headers firmware_install`, then `make -C system/basic` alone (you must export
  `BSP_LFLAGS="-lbsp -ladreno"` and the other machine variables), then `make x`.
  `make clean` also deletes the final directory (g2dd/llm/ops.q8b all gone) → back the whole
  directory up first.
- **`make -C system/libs kuda` hangs on `glcpp-parse` (`yylex` undeclared)**: its `all` includes
  `$(IMAGE)` and re-invokes the host generator based on the `shaders/*.comp` timestamps. Generate
  the image with the existing generator and `cp` it in; `make -C system/libs/kuda test` does not
  depend on `$(IMAGE)` and is safe.
- **Cheaper path when only one host compiler source changed**: `make -f tools/Makefile.host
  compiler` hits the same glcpp problem, but `$(OUT)/lib{frontend,backend}.a` already exist → take
  the compile command with `make -n … compiler | grep '<file>.c'`, run it alone,
  `ar r $(OUT)/libfrontend.a <new .o>`, then link
  `clang++ $(OUT)/kuda-generate.o $(OUT)/host_support.o $(OUT)/libbackend.a $(OUT)/libfrontend.a $(OUT)/libbackend.a -pthread -lm -o $(OUT)/kuda-generate`.
- **The library changed but the binary did not**: rebuilding a library does not relink its
  consumers. Delete the `llm` (projects side) and `kuda_vec_add` target binaries to force a
  relink, and confirm with `aarch64-none-elf-objdump -d <bin> | grep '<new symbol>'`.
  `make -C efi` **does not rebuild userspace** — always run `make -C system x` before packaging;
  the criterion is that the artifact mtime is later than `git log -1 --format=%ci` for the paths
  involved. (Hit in practice: a 12-03 rootfs was flashed, missing the 12-04 `61c731ef4` /
  `8ea398c50` / `1dfe3db7` / `19ed9312`, which left serial input dead after switchroot and no
  `soundd` at all.)
- **The `kernel.conf` build copy is polluted** (real source `rootfs = auto`, copy said `nvme`):
  `efi/Makefile` reads `system/build_aarch64/etc/kernel/kernel.conf`, so the packaged boot image
  goes looking for NVMe. Re-run `make -C system` after changing the config, or sync the copy by
  hand, and read it back with the loop mount from 3.5.
- **`browser` reports `No targets specified…` / cannot find `mario.o`**: `libs/ewebview` is a
  nested submodule → `git -C projects submodule update --init --recursive browser/libs/ewebview`.

### 8.2 SD card

- **Why p1 uses `0xEF` and not `0x0C`**: UEFI only treats a FAT partition of EFI System type as an
  ESP, which is what makes the removable-media path `\EFI\BOOT\BOOTAA64.EFI` reliable.
- **p2 starts at 266240** (= 2048 + 262144); the 264192 in the `tools/makesd.sh` comment overlaps
  p1 by 2048 sectors.
- **Volume labels are not read**: the code checks neither `os_type` nor the label; the MBR path
  takes the **last partition with a non-zero start LBA**
  (`system/basic/libs/sd/src/partition.c:280-296`), so do not add partitions after p2.
- **A GPT card can hijack the rootfs**: the GPT path takes the **first** partition whose type GUID
  matches rootfs, and the match set is `0FC63DAF-8483-4772-8E79-3D69D8477DE4` (Linux filesystem)
  plus the three Linux root GUIDs (`partition.c:263-278,313-323`, `include/sd/gpt.h:35`). On a
  Radxa OS GPT card (16M `config` + 1G `efi` + 28G `rootfs`) the `config` partition is exactly
  `0FC63DAF` → the rootfs is picked there. Either use the MBR layout from this document, or make
  sure only the real rootfs partition carries those GUIDs.
- **ext3 must be `-b 4096 -I 128`** (256-byte inodes break the ext3 library); the `mke2fs` warning
  "128-byte inodes cannot handle dates beyond 2038" is expected.
- **The loader cannot find the payload**: under `\8gen3\` there are only four candidate names and
  no fallback (`efi/main.c:1413-1439`) — `KERNEL.BIN`, `INITRAMFS.IMG` (`.LZ4` tried first),
  `ROOTFS.IMG` (`.LZ4` tried first); a missing one gives `[uefi] FATAL: … not found`. This flow
  never produces `ROOTFS.IMG`. FAT is case-insensitive, but keep the names uppercase.
- **`sdext_mount` descriptors**: `bootfs:ext3` refers to the **boot initramfs image**, not to an SD
  partition; `rootfs:ext2` means the partition has no journal.

### 8.3 Boot / rootfs does not mount

- **`sd: probe failed stage=0x0 detail=0x0` + `[FAILED]`**: this line **also appears on boards that
  boot fine** — `sd_init()` skips `sdcc2_probe()` whenever a firmware ramdisk is present (so TW220,
  which has no slot, does not stall before `load_kernel_config()`). But it also means nobody
  publishes `pd->sd.state`, so the user-space `physical_init_from_kernel()` in `bsp_sd.c` has to
  cold-identify, which never brought the card up on the Q8B → the SD rootfs does not mount.
  `kernel/bsp/sd.c` now has `board_has_sd_slot()` (only a firmware DTB model containing `Q8B`
  counts as having a slot), so boards with a slot probe even with a BOOT_ONLY initramfs while
  slot-less boards (TW220, fallback name `radxa-dragon-qcom8gen3`) keep the old behaviour.
  **A non-zero stage is a real probe failure.**
- **`init: /sbin/sdfsd [failed]!` followed by `init: no rootfs backend succeeded`**: the SD backend
  failed. The first thing sdfsd's SD branch does is `bsp_sd_init()`, and on failure it
  **`return -1` without printing anything**. The `sdinit: …` lines in the user-space `sdcc2_init()`
  are `printf`, not `klog`, and sdfsd's stdout does not necessarily reach the serial console — so
  **not seeing them does not mean they did not run**.
- **`qcom8gen3: no firmware rootfs, trying physical SD`**: the boot image carries no rootfs and it
  falls through to the physical SD — normal.
- **`sd: probe failed stage=<hex> detail=<hex>`** (non-zero): the kernel failed at a specific probe
  stage; work from the stage.
- **Card in the slot but nothing happens at all**: make sure it is not still in a USB card reader
  (the USB backend reports `usb device not ready!` and UEFI reports `boot source=unknown`).

### 8.4 Serial / login

- **Serial dead after switchroot (output works, input does not, `login:` scrolls with no echo)**:
  the most common cause is **replacing `etc/init.rd` with `system/etc/basic/init.rd`** — it starts
  a second `uartd` + `sessiond` + `session` after switchroot and the two uartds fight over the same
  `/dev/tty0` node. Keep the xwin profile exactly as built: its `uartd` and
  `session -r -t /dev/tty0` lines are commented out, and the serial console comes from the **boot
  RAMFS rescue session**, which keeps receiving input after switchroot thanks to `vdevice_wakeup()`
  (root repo `aad1a1253` + machine `ec3a6f45`).
- **Same symptom but the profile was not touched**: most likely the `init` / `sdfsd` / `uartd` in
  the rootfs predate later fixes (see the last bullet of 8.1); rebuilding userspace is enough.
- **`login:` appears but no `password:` after typing the user name**: `session_check()` returned
  `SESSION_ERR_USR` — sessiond's user table has no such user (`/etc/passwd` missing or
  unparseable). Note that **EwokOS has no `/etc/shadow`**; `login` → IPC → `sessiond` only reads
  `/etc/passwd` + `/etc/group`, and sessiond exits when it cannot read passwd unless it was
  started with `--recovery`.
- **`password:` appears but root/root is rejected**: sessiond did find the user (so passwd is
  fine), so it is a password or input problem; root's hash in `/etc/passwd` is
  `63a9f0ea7bb98050796b649e85481845` = MD5("root").
- **`Error, setgid failed!` / `setuid failed!`**: authentication succeeded but the privilege drop
  failed.

### 8.5 GPU

- **`llm: device 0: EwokOS KUDA sim (CPU)`**: `q8b_probe()` failed — g2dd is not running, or
  `g2d_get_version` is not 690. Healthy output is `kuda: g2d probe rc=0 version=690` +
  `llm: device 0: Adreno 690 (QCOM8GEN3)`.
- **Older builds also print `kuda: ADRENO_ENABLE is not set`**: that was the opt-in gate; it is now
  on by default and only `export ADRENO_ENABLE=0` (or `ADRENO_ENABLE=0` in `/tmp/adreno.cfg`) turns
  it off, printing `kuda: ADRENO_ENABLE=0, staying on the CPU simulator`.
- **`qcom8gen3 cl: adreno compute bring-up DECLINED`**: compute bring-up failed and it falls back
  to the CPU; `Adreno wedged` disables CL for the rest of the session.
- **The default-on behaviour also applies to TW220** (it shares this BSP); add
  `@export ADRENO_ENABLE=0` to its profile if you do not want it.

### 8.6 Performance flakiness (none of it points at the code)

- **Model upload stalls silently**: serial and NFS both stop (NFS server read rate drops to zero,
  no request after the last READ) while the host NIC and the NFS service are fine → treat it as
  link/environment and simply re-run (the first Gemma prose round stalled for 31 minutes here and
  the identical re-run passed).
- **Occasional missing NIC endpoint**: `qcom8gen3 eth: no 1179:0220 endpoint` → the board gets a
  169.254 address, `nfsfsd` errors out, `cannot parse GGUF`, and the whole run ends in seconds.
- **Every kernel uniformly slower = platform state**: all prof categories, including byte-identical
  old kernels, slow down ~4× together while an adjacent boot of the same image is normal. Quick
  check = `llm --selftest` duration (~15–25s healthy vs ~100s in the slow state); the
  `LLM_ONLY=qwen4exp` subset's all-pass baseline is 478 passed / 0 failed (2026-12-26).
- **Unstable power causes silent hard resets** (sensitive to single ~215MB allocations and the
  1.94GB Gemma PLE allocation); unrelated to software.
- **Absolute numbers across boots**: re-run the `vec_add` bench after any BIOS/environment change
  before comparing.

---

## References

- Radxa official BIOS description (menu structure, `DRAM Settings`, Boot Device Order):
  <https://docs.radxa.com/en/dragon/q8b/low-level-dev/bios>
- Radxa BIOS firmware flashing: <https://docs.radxa.com/en/dragon/q8b/low-level-dev/spi-fw>
