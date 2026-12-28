# DGX Spark (GB10) step-by-step: build, install, regression and baseline

> Language: **English** | [中文](dgx-spark-step-by-step.zh.md)

Board: NVIDIA DGX Spark (GB10 Grace Blackwell, 20-core Arm v9.2 CPU + Blackwell
GPU, 128 GiB unified LPDDR5x), EwokOS.  
Flow: **build → package EFI bundle → install to boot media → boot → fetch logs
and run the regression check → record the performance baseline**.

- Machine directory: `hardwares/nvidia/dgx.spark`.
- Boot mode: ACPI-only UEFI; `rootfs = self` (160 MiB ext3 RAMFS); `init.ramfs.rd` keeps only the boot critical path and runs services/regression from `/etc/init.ramfs.bg.rd` in the background; the SBSA
  hardware watchdog resets the board through firmware/PSCI on failure or lifetime expiry.
- Paths are relative to the repository root; GB10 has no externally accessible
  serial connector, and the console is mirrored to the HDMI/GOP framebuffer.

---

## 1. Prerequisites

| Item | Requirement |
|---|---|
| Cross toolchain | `aarch64-none-elf-gcc` / `aarch64-none-elf-ld` / binutils |
| Packaging tools | Python 3, e2fsprogs (`mke2fs`, `e2cp`), `openssl` |
| GPU daemon dependency | OpenRM 580 source tree (`NVSRC=...`); `gpu/nv-kernel-aarch64.o` is checked in |
| GB10 GSP firmware | `gsp_ga10x.bin` (NVIDIA proprietary, not committed); pass `GSP_FW=...` or place it in `firmware/` |
| WiFi credentials | `system/drivers/wlan/network.json` is an empty template; prepare a local json with real SSID/PSK and pass `WLAN_CFG=...` |
| Device | Boot media with a FAT32 ESP (`<esp>`) accessible from the build/recovery environment; the development bundle is unsigned and must be signed with platform Secure Boot keys for verified-boot deployments |
| Guard rail | Keep a recovery boot path (UEFI shell or removable boot media); install EwokOS as the boot entry on the target media |

---

## 2. Build

Use the layered board entry `build.sh` (equivalent to the explicit `make -C`
commands):

```sh
cd hardwares/nvidia/dgx.spark

./build.sh kernel                         # kernel/kernel.bin (SMP, 20 cores)
./build.sh kernel SMP=no                  # kernel/kernel_up.bin (UP)
./build.sh system all \
    NVSRC=<openrm580-tree> \
    WLAN_CFG=<network.json>               # layers basic→network→gui→x→apps→gpu→final
./build.sh projects                       # opengl/vulkan/imgui/opencl/llm/kllm
./build.sh kudacc                         # native host device compiler
./build.sh tools                          # tools/glsl2cu converters
./build.sh dist GSP_FW=<gsp_ga10x.bin>
```

Products and settings:

- Kernel: `kernel/kernel.bin` / `kernel/kernel_up.bin`; `LOAD_ADDRESS=0x80080000`,
  `PAGE_SIZE=16k`, `ARCH=aarch64`, `SMP=yes|no`; `__entry` is pinned as the
  first image byte.
- Shared userland SDK: `system/build_aarch64/dgx.spark/` (libs, headers,
  `rootfs/`).
- Board `final` staging: `hardwares/nvidia/dgx.spark/system/build_aarch64/`,
  produced by the `final` target with permission normalization and consumed by
  `efi/Makefile`.
- Boot bundle: `efi/dist/EFI/ewokos/{BOOTAA64.EFI,KERNEL.BIN,ROOTFS.IMG}`;
  `ROOTFS.IMG` defaults to 160 MiB (`INITRAMFS_MB=...` override).
- `build.sh` accepts `kernel|system|projects|kudacc|tools|gpu|all|dist|clean`
  and passes extra make variables (`NVSRC=...`, `WLAN_CFG=...`, `GSP_FW=...`)
  through unchanged.  Prebuilt cubins `projects/kuda/cubin/ops.dgx.cubin` and
  `projects/kllm/kllm_ops.dgx.cubin` are produced by the native `kudacc`
  `dgx.spark` target and installed as `/models/{ops,kllm_ops}.cubin`.

---

## 3. Install and boot from the boot media

Install writes only `<esp>/EFI/ewokos/` (atomic `.new` + rename; other boot
entries and data partitions are untouched; `SPARK.LOG`/`LOADER.LOG` are
preallocated once and never truncated on upgrades):

```sh
sudo hardwares/nvidia/dgx.spark/tools/install-esp.sh <esp>   # mounted ESP
```

Boot selection (pick one):

- UEFI shell: `fs0:\EFI\ewokos\BOOTAA64.EFI`
- or add a firmware boot entry for `\EFI\ewokos\BOOTAA64.EFI` (for example
  `efibootmgr -c -d <disk> -p 1 -L "EwokOS Debug" -l "\\EFI\\ewokos\\BOOTAA64.EFI"`).

Watchdog and fallback:

- UEFI Boot Services watchdog 120 s for the loader; kernel `.init` arms the
  SBSA GWDT with a 120 s boot timeout.
- `boot-watchdog` takes over petting after `/dev/tty0` and `/bin/session`
  exist (30 s timeout, 10 s pet, 3600 s profile lifetime).
- Any stage failure or lifetime expiry resets the board through firmware/PSCI
  to the firmware default boot path.
- Recovery/rollback: a failed profile enters the rescue shell on `/dev/tty0`;
  keep a UEFI shell or removable recovery boot media available, verify the
  installed boot entry after updates, and uninstall by deleting
  `<esp>/EFI/ewokos`.

---

## 4. Regression verification

From a recovery environment with the ESP mounted:

```sh
mkdir -p hardwares/nvidia/dgx.spark/build
python3 hardwares/nvidia/dgx.spark/tools/read-log.py \
    <esp>/EFI/ewokos/SPARK.LOG > hardwares/nvidia/dgx.spark/build/SPARK.txt
python3 hardwares/nvidia/dgx.spark/tools/check-boot-log.py \
    hardwares/nvidia/dgx.spark/build/SPARK.txt
```

Expected (2026-12-27 real GB10 boot; the 57/57 checklist is pending re-run on the rebuilt 2026-12-28 helper-renamed image):

```text
hardwares/nvidia/dgx.spark/build/SPARK.txt: PASS (57/57 checks)
```

Covered paths (all logged to `SPARK.LOG` and checked by the script):

- Boot/platform: 20-core SMP, `kernel: start cores ... 0..19`, ACPI/GICv3,
  DSDT copied through the FADT pointer and resolved for platform devices
  (`NVDA2014` HDA, `NVDA8000`/`NVDA8001` xHCI, `NVDA8800` thermal, `_CPC`
  CPPC base), `init: starting rescue shell`, `watchdog: boot_ms=`,
  `watchdog: boot ready ... lifetime=3600s`.
- Storage: `pciprobe: 13 function(s)`, `ext4probe`, `hostchk`, `fatchk`,
  `nvmesmart`.
- Network/clock: `netchk: done wlan=1 ip=1 ping=1 remote_tcp=1 local_tcp=1`
  (DHCP, ICMP, TCP, DNS, HTTP 200, local `sshd` banner),
  `timechk: synced epoch=`.
- Bluetooth/USB: `btusbd: acpi NVDA8000:5 ...` / `btusbd: connected port3` /
  `btusbd: ready 13d3:3630 chip=0x00007925`, `btchk: state powered=1 ready=1`,
  scan device count; external xHCI host discovered from ACPI
  `NVDA8000`/`NVDA8001` controllers (USB0–4): `dgx usb: ready hcs=5 ports=10`
  with shared `usbhostd` on `/dev/usb0`; internal BT controller is reserved by
  its ACPI identity and its connected root port is auto-selected.
- GPU/compute/graphics: `gputest: info/copy/fill/rectcopy/compute`,
  `pgltest: clear/program/draw`, `fsbench` all block sizes `rc=0`,
  `clprobe: ... ok=1`, `g2dcheck: blt_phy/scale`, `[gpud] gpuinit OK`,
  `GSP-RM adapter fully initialized`.
- Platform services: `cpufreq`/`freqchk` (2808 MHz), `cpufreqd` selftest +
  thermal guard, `memchk`, `nvbench` (32 MiB sequential + 4 KiB NVMe read
  baseline), `randchk`, `zerchk`, `wdtchk`, `kmsgchk`, `powerchk`, `tempchk`.
- Audio: `hdad: ready gcap=` / `hdad: started`, `hdad: caps pcm=000e07f0 fmt=00000005 wcap=000062b1`,
  `hdachk: done ok=1` and `hdachk: formats=15/15` (`/dev/sound0` PCM
  params/prepare/write/LPIB across 10 codec-supported configs — 16/20/24-bit,
  1/2/8 channels, 24/32/44.1/48/88.2/96/176.4 kHz — plus rejection of 32-bit, 8-bit, 8 kHz
  and 192 kHz/9-channel with `hw=-1`), `hdaprobe` codec/DMA check preserving the active
  stream; live SSH standard `wavplayer` played 16-bit mono 44.1 kHz,
  16-bit stereo 24/32 kHz, 20/24-bit stereo 48 kHz, 24-bit stereo 88.2/96/176.4 kHz
  and 8-channel 16-bit 48 kHz WAVs, all returning 0 after `hdaprobe` had run.

Failure criteria: any missing checklist marker or any forbidden marker
(`init: switchroot failed`, `init: /sbin/sessiond [failed]!`, `kernel panic`,
`FATAL`) fails the run.  After a watchdog reset, inspect the latest active
`SPARK.LOG` slot and `LOADER.LOG` instead of re-running blindly.  Detailed
bring-up notes are in `hardwares/nvidia/dgx.spark/docs/debug-notes.md`.

---

## 5. Performance baseline (measured on hardware)

Conditions: DGX Spark (GB10, `NVIDIA_DGX_Spark`, DMI BIOS `5.36_0ACUM018`),
20-core SMP, `PAGE_SIZE=16k`, 160 MiB ext3 RAMFS, GSP-RM `580.126.09`,
default background profile; values from real-board boots on 2026-12-26–28
(`SPARK.LOG`: `memchk` / `fsbench` / `gputest` / `g2dcheck` / `netchk`),
including the ACPI-discovery update (USB hcs=5/ports=10) and the 2026-12-28
KLLM decode run.

### 5.1 Boot and memory

| Metric | Measured |
|---|---|
| Reset to rescue console/watchdog ready (`watchdog: boot_ms`) | ~11.7 s (11686–12097 ms across runs; background profile + 50 ms watchdog poll; previously 15.8 s) |
| Total usable RAM (`memchk: usable`) | 137404809216 B (127.97 GiB) |
| Free pages (`free` / `kfree` / `free_1k`) | 130354970624 B (121.40 GiB) / 568560 B / 0 |
| Shared memory (`shared`) | 18104320 B (17.3 MiB) |
| DMA occupancy (`dma_used`) | 11878400 B (11.3 MiB; includes 2 MiB xHCI DMA pool) |
| Allocable heap (`allocable_ram`) | 133023596544 B (123.89 GiB) |
| Kernel core (`kernel_ram`) | 107986944 B (103.0 MiB) |
| Page size / cores / max_task | 16384 B / 20 / 512 |
| External USB host bring-up (`usbhostd`) | 5 xHCI controllers / 10 root ports discovered from ACPI `NVDA8000`/`NVDA8001` (USB0–4) in the background profile (`dgx usb: ready hcs=5 ports=10`, 2 MiB xHCI DMA pool); HID/hub/MSC class paths staged, no device attached |

### 5.2 CPU, GPU and graphics

| Metric | Measured |
|---|---|
| CPU frequency pin (`cpufreq max`) | 10 core register blocks desired=108 → 2808 MHz (min 338 MHz) |
| GPU GSP-RM / VBIOS | GSP `580.126.09`, VBIOS `9a.0b.1e.00.00`, GPU temp ~50 °C |
| `pgltest` | clear `ret=0 match=4096/4096`; program `handle=0`; draw `ret=0 center=0xffffffff` |
| `gputest compute` | `match=1024/1024 out0=0x40000000`; copy/fill `4096/4096`; rectcopy `512/512` |
| `clprobe` (bsp_cl compute proxy) | `prog=0 dispatch=0 match=1024/1024 ok=1` |
| `g2dcheck` | blt_phy/clean `4096/4096`; GPU scale `corners=4/4 pixels=4096/4096` |
| GPU sysmem pool | 3.75 GiB contiguous pool (`0x400000000`, 4 KiB SMMU pages) with free-list reuse; no `pool exhausted` in the profile log |
| LLM / KLLM on GB10 GPU | `llmchk: selftest: 124 passed, 0 failed` (`DGX Spark (GB10, sm_121)`); `kllmchk: f32 gemv max_diff=0.000e+00 PASS` (`kuda sm_121 x 48 SMs`), serialized through `/tmp/llmchk.done` |
| KLLM NVFP4 decode (`llama1b_nvfp4.gguf`, 16 layers, embd 2048, ff 8192, vocab 256, greedy, prompt `hello`, `--quiet --raw --tokens 16`, `KLLM_WARMUP=2`) | Before: 3.94 ms/token (254.07 tok/s at 8 tokens; prior 16-token runs 4.0–4.3 ms/token). After confirmed path: **3.16 ms/token (316.56 tok/s)**; `prefill 5 tokens` 6.2 ms (baseline 5.6–6.0 ms, not improved) |
| KUDACC DGX target | native `kudacc-nv --arch sm_121a` backend (no host `nvcc`): 96-kernel tensor-config ops cubin and 123-kernel `kllm_ops.dgx.cubin` (1 registered decline) parsed by the shared `cubin_parse`; u4/s4 IMMA lowered to two u8/s8 ops; only experimental `tiled_gemm`/`wmma_gemm`/`tf32rate_gemm` and opt-in `q4k_gemvc8r2` are ledger declines in the ops ledger |
| HDA PCM (`hdachk`) | 15/15 configs: accepted 16/48k/2, 16/44.1k/1, 20/48k/2, 24/48k/2, 24/96k/2, 16/24k/2, 16/32k/2, 24/88.2k/2, 24/176.4k/2, 16/48k/8; rejected 32/48k/2, 8/8k/1, 16/8k/1, 16ch9/48k, 16/192k/2 via codec caps |
| `fsbench` fullscreen compute 1024×768 (best/worst block) | `4x32`: 4110–4209 us = 186–191 MP/s; `16x16`/`8x32`: 4221–4224 us = 186 MP/s; `1x512`: 6789 us = 115 MP/s |
| GPU daemon startup (`gpud: init_took_ms`) | ~6.0–6.5 s (5960–6477 ms) after removing firmware FNV hash/dump; started first in the background profile so `pgltest` wait fell from ~67 to ~39 × 100 ms polls |
| Vulkan / OpenCL runtimes (earlier verified on the same image) | `vkinfo`/`vktest` 90/90 API checks; `cltest` 225/225; `tuner`/`vktuner` 320×180 GPU rendering |

### 5.3 Network, storage and thermals

| Metric | Measured |
|---|---|
| WiFi | MT7925: dual-band scan table 64 entries (46 APs observed, prefers 5 GHz `ch=40 bw=2`), WPA2 association, DHCP, gateway ICMP RTT 93–310 ms, TCP, DNS, HTTP 200; live-SSH `scp` 4 MiB byte-exact: download ~1.3 MiB/s, upload 0.15–0.82 MiB/s; quiet-window 2 MiB run 1.00/0.61 MiB/s (end-to-end SSH path, not isolated WiFi link rate) |
| NVMe | SAMSUNG MZALC4T0HBL1-00B07 (4 TB), SMART temp 51 °C, `pct_used=0`, `media_err=0`, `power_hours≈204` |
| NVMe read throughput (`nvbench`, 20 s quiet window) | 32 MiB sequential 1339–1581 MiB/s (39–46 us/64 KiB); 4 KiB reads 396–451 MiB/s (8–9 us) — A/B before 64 KiB PRP-list batching was 676 / 358 MiB/s |
| Filesystem paths | FAT32 ESP read/write (`fatchk`), ext4 mounted read-only (`ext4probe`/`hostchk`, writes rejected) |
| Thermals | 7 ACPI zones 52–56 °C; WLAN 52 °C; RM GPU 50 °C; `cpufreqd` guard thresholds 90 °C/80 °C |
| Note | NVMe throughput is measured by `nvbench 20` in a 20 s quiet window; WiFi `scp` is measured by a host-side live-SSH script (not in the default profile) over the remote SSH path, so it measures end-to-end throughput rather than the MT7925 link ceiling; a 128 KiB NVMe transfer A/B was neutral (86 µs/128 KiB vs 39–46 µs/64 KiB) and reverted to 64 KiB |

### 5.4 Untested / blocked items

- RTL8127 wired NIC: root port `0007:00:00.0` reports `2.5GT/s x1`, `DLActive-`,
  `PresDet-`, `CommClk-` and `SltCap PwrCtrl-`, and no endpoint enumerates;
  ACPI exposes no RP0 power/reset method.  This is a firmware/hardware
  power-clock state rather than an EwokOS driver gap; a physical power cycle
  (or firmware clock enable) is required before `rtl8127probe`/`ethd` can be
  re-verified.
- ConnectX-7 (`15b3:1021` ×4): enumerates link-down, no driver.
- Display modeset (DCE/DRM): headless board with no connector; not implemented
  or verified.
- External USB host: shared `usbhostd` enumerates the ACPI xHCI platform
  devices (`NVDA8000`/`NVDA8001`, USB0–4) and drives them through the polled
  xHCI stack (`bsp_usb.c` + `xhci.c`); 5 controllers and 10 root ports register
  and `/dev/usb0` comes up, while the internal `NVDA8000` UID 5 controller is
  discovered by `btusbd` from ACPI and its connected root port auto-selected.
  HID/hub handling plus bulk-only MSC transport (transaction-driven bulk
  IN/OUT, SCSI CBW/CSW, `usbfat32fsd` auto-mount on an on-demand `/mnt/udisk0`
  mount point with mount-table busy check) are implemented and packaged, but
  no external device was attached for physical verification.
- WiFi link-rate ceiling: no same-subnet peer is available, so raw WiFi/TCP throughput cannot be isolated from the end-to-end SSH path; `scp` numbers are not a link-rate bound.
- HDA audio: `hdad` discovers its MMIO base/size/IRQ from the ACPI DSDT
  (`NVDA2014` UID 0, `hdad: acpi base=...`), implements the `/dev/sound0` PCM
  playback driver and queries converter capabilities (`AC_PAR_PCM=0x000e07f0`,
  `AC_PAR_STREAM=0x5`, widget caps `0x000062b1` (8 channels)): it accepts codec-supported 16/20/24-bit, 1–8
  channels and advertised 24/32/44.1/48/88.2/96/176.4 kHz rates, rejecting 8-bit,
  32-bit and unsupported rates such as 8 kHz with `hw=-1` (64 KiB cyclic
  BDL, converter 0x08→pin 0x04; `close` drains queued audio). `hdachk`
  verifies 15 configs (10 accepted + 5 rejected) end-to-end (LPIB
  advance/consumption) and live SSH standard `wavplayer` played supported
  16-bit mono 44.1 kHz, 16-bit stereo 24/32 kHz, 20/24-bit stereo 48 kHz,
  24-bit stereo 88.2/96/176.4 kHz and 8-channel 16-bit 48 kHz WAVs, all returning
  0 after `hdaprobe` runs;
  `hdaprobe` restores CORB/RIRB and observes an active stream instead of
  resetting it. No physical HDMI/DP output sink is present, so audible
  playback remains untested.
