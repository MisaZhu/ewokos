# MTT E300 Step by Step: Build, TFTP Boot, Driver Tests and Expected Results

> Language: **English** | [中文](e300-step-by-step.zh.md)

Board: MThreads MTT E300 (M1000 "Changjiang" SoC) on an M1000 AIMODULE
reference carrier. The flow is: **build → pack kernel + initramfs → load over
U-Boot TFTP → log in over serial → verify drivers and throughput**. Pitfalls
and diagnostics are collected in chapter 8; the main flow only says what to do.

- The machine directory is `hardwares/mthreads/mtt.e300`.
- The numbers in chapters 5 and 6 come from **real-board verification on
  2026-12-21/22**: M1000 AIMODULE reference board, 64 GiB module, U-Boot
  2025.04, SMP kernel (`make -C kernel SMP=yes`), U-Boot TFTP boot.
- This port is console-only and boots from the TFTP initrd (`rootfs = self`);
  there is no persistent rootfs on eMMC/NVMe yet. On-board details live in
  `hardwares/mthreads/mtt.e300/README.md`.

---

## 1. Prerequisites

| Item | Requirement |
|---|---|
| Cross toolchain | Arm GNU Toolchain providing `aarch64-none-elf-gcc` (same as 8gen3); verify with `which aarch64-none-elf-gcc` |
| Host packaging tools | `mke2fs` (ext3) and `e2cp` (e2fsprogs), plus `python3` if you drive the board debug service |
| Target | MTT E300 module on an M1000 AIMODULE reference carrier, powered and connected to serial + GbE |
| Serial / debug host | Raspberry Pi debug host (`raspi-mcp`, `192.168.8.1`): CP2102N UART `/dev/ttyUSB0` at 115200 8N1, `board-pxe-mcp` service on TCP 8899, TFTP root `/home/tony/board-pxe-mcp/pxe/tftp/` |
| TFTP files | Built `kernel.bin` and `initramfs.img`, plus the board DTB `m1000-aimodule.dtb` from the M1000 BSP |
| Reset / safety | Reset the target through the debug host (`hw_reset {"via":"gpio"}`, Pi GPIO BCM19); do not use the U-Boot `reset` command and do not run `saveenv`. The stock NVMe/eMMC contents are read-only test targets and must not be written. |

The debug host service is line-delimited JSON-RPC. A minimal helper `/tmp/mcpq.py`
is shown in `hardwares/mthreads/mtt.e300/README.md` ("MCP debug workflow");
the examples below call it as `python3 /tmp/mcpq.py <tool> <json-args>`.
If you work locally, tunnel the service with
`ssh -N -L 127.0.0.1:18899:127.0.0.1:8899 raspi-mcp`.

---

## 2. Build

Run every build from the machine directory.

```bash
cd hardwares/mthreads/mtt.e300

make -C kernel SMP=yes    # 12-core PSCI kernel -> kernel/kernel.bin
make -C system            # userspace -> system/build_aarch64/
make -C boot              # -> boot/kernel.bin + boot/initramfs.img (16 MiB ext3)
```

- `make -C kernel` without `SMP=yes` builds the single-core kernel as
  `kernel/kernel_up.bin`. `boot` defaults to `../kernel/kernel.bin`; to pack
  the UP kernel use `make -C boot KERNEL_VARIANT=_up`.
- `make -C system` builds shared `system/basic`, the machine `libbsp` (eMMC,
  NVMe, GEM Ethernet, fan, I2C/PCA9555, QSPI, GPIO, xHCI/USB), `uartd`, `net`,
  `fand`, `usbhostd`, `hid_keybd`, `hid_moused`, and the shared network stack
  (`libsocket` + `netd`), then `hwprobe` and `nettest`.
- `make -C boot` only validates and packs the already-built outputs; it does not
  rebuild the kernel or userspace.

### 2.1 Artifact check before TFTP

```bash
ls -l kernel/kernel.bin boot/kernel.bin boot/initramfs.img
cmp kernel/kernel.bin boot/kernel.bin
debugfs -R 'ls -l /' boot/initramfs.img
debugfs -R 'ls -l /bin' boot/initramfs.img
debugfs -R 'ls -l /drivers' boot/initramfs.img
```

Expected: `boot/kernel.bin` is byte-identical to `kernel/kernel.bin`;
`initramfs.img` is a 16 MiB ext3 image containing `/bin/hwprobe`,
`/bin/nettest`, `/bin/ipcserv`, `/drivers/e300/{uartd,net,usbhostd,hid_keybd,hid_moused}`,
`/drivers/netd`, `/drivers/fand`, and `/etc/kernel/kernel.conf` with
`rootfs = self`.

---

## 3. U-Boot TFTP deployment

Copy the boot bundle to the Pi TFTP root. Keep the DTB there as well.

```bash
scp boot/kernel.bin boot/initramfs.img raspi-mcp:/home/tony/board-pxe-mcp/pxe/tftp/
# m1000-aimodule.dtb must also exist in that directory
```

On the debug Pi, `eth0` serves TFTP at `192.168.8.1`; this U-Boot has
`tftpboot`/`bootp`/`ping` but no `pxe`, `sysboot`, `wget`, or `dhcp`. Connect
the carrier's `gem0` port (`ethernet@734000`) to the Pi. U-Boot already has
static `ipaddr=192.168.8.10`, `serverip=192.168.8.1`, and
`tftpblocksize=1468` / `tftpwindowsize=1` configured (default 512-byte blocks
are unusably slow).

### 3.1 Enter the U-Boot prompt

```bash
python3 /tmp/mcpq.py hw_status '{}'
python3 /tmp/mcpq.py hw_reset '{"via":"gpio"}'
# while polling the serial cache, send spaces as soon as
# "Press <SPACE> key to stop autoboot in  2s" appears:
python3 /tmp/mcpq.py serial_control '{"action":"write","text":" ","eol":"none"}'
python3 /tmp/mcpq.py serial_log '{"action":"read","lines":50}'
```

Poll the serial log every ~40 ms; the autoboot stop window is 2 seconds. Stop
on either `U-Boot>` (success) or terminal failures such as `Starting kernel`,
`Kernel panic`, `Bad Linux ARM64 Image magic!`, or `TFTP error`. Do not use
the U-Boot `reset` command: it hangs this board until a GPIO reset.

### 3.2 Load and boot

At the `U-Boot>` prompt:

```text
tftpboot ${dtbaddr} m1000-aimodule.dtb
tftpboot ${kerneladdr} kernel.bin
tftpboot ${initrdaddr} initramfs.img
booti ${kerneladdr} ${initrdaddr}:${filesize} ${dtbaddr}
```

Expected U-Boot addresses and behavior:

| Variable | Value | Notes |
|---|---|---|
| `${dtbaddr}` | `0x810100000` | U-Boot may relocate the DTB near the top of RAM for `booti` (observed `0x17bebbe000`); the kernel receives that relocated address in `x0` and copies it during early boot |
| `${kerneladdr}` | `0x810200000` | Kernel image header has `text_offset = 0` and flags BIT(3); U-Boot keeps it at this address (no relocation to DRAM base) |
| `${initrdaddr}` | `0x818200000` | Always use `${initrdaddr}`; do not hardcode the template default `0x812200000` |
| `${filesize}` | initramfs size | After the last `tftpboot`, U-Boot passes the initramfs byte count to `booti` |

The initramfs is passed through DTB `/chosen/linux,initrd-start/end` and
mounted by the kernel as the boot ext3 rootfs.

---

## 4. Boot test

### 4.1 Expected serial output

```text
Starting kernel ...
[E300] x0=0x00000017bebbe000 fdt ok
[E300] mmu on

=== ewokos booting ===
...
  machine              M1000 AIMODULE Board
  arch                 aarch64-16k
  cores                12
  kernel_timer_freq    1024
  mem_offset           0x0000000802000000
  phy mem size         65504 MB
  usable mem size      65504 MB
...
kernel: start cores ... 0 I/TC: Secondary CPU 1 initializing
I/TC: Secondary CPU 1 switching to normal world boot
...
 11
sdfsd: backend ready sd_mode=0 nvme_mode=0 boot=1
sdfsd: ext3_probe ret=3
sdfsd: ext3_init ret=0
sdfsd: entering device_run mnt=/
sdfsd: mount collect ret=0 kids=5
sdfsd: mount published
e300 eth: ready mac=ac:86:d1:10:0e:36 phy=4f51:e91b link=1
ethernet device initialized, dev=net1
e300 fand: ready speed=30% period=10000 raw=0xb3 enabled=1
usbhostd: init begin node=/dev/usb0 rootfs_probe=0
e300 usb: 1912:0014 xhci at pci 1:0.0 bar=70000000
e300 usb: xhci noop code=1
e300 usb: xhci ready ports=8 slots=32 connected=0
...
init: rootfs=self; keeping boot RAMFS, switchroot skipped
init: starting rescue shell
...
[/dev/tty0] login:
netd: link generation 0 -> 1 on /dev/eth0, address re-announced
DHCP IP: 192.168.8.10
DHCP GATEWAY: 192.168.8.1
```

The `I/TC: Secondary CPU ...` lines are normal OP-TEE output while PSCI
`CPU_ON` wakes the secondary cores. The MAC address, PHY ID, and DHCP lease
depend on the board/network.

### 4.2 Login and basic checks

Log in at `login:` with `root` / `root`:

```text
[/dev/tty0:root]:/home/root# uname -a
Ewok micro-kernel OS, M1000 AIMODULE Board, V 0.01

[/dev/tty0:root]:/home/root# sysinfo
# expect: 12 cores, managed ~63.1G, free ~62.8G

[/dev/tty0:root]:/home/root# ps
# init / core / vfsd / sdfsd / timerd / ramfsd / logd / uartd /
# sessiond / session / shell spread over CPU cores 0-11
```

On the debug Pi, verify connectivity:

```bash
ping -c 2 192.168.8.10
```

---

## 5. Driver tests and expected results

All commands below run in the serial shell unless noted as host-side. The
board's `hwprobe` modes are independent; run them one at a time.

| Command | Checks | Expected key output (2026-12-21/22 board) |
|---|---|---|
| `hwprobe` | GEM registers, Cadence eMMC init + sector 0 read, PCIe1/PCIe3 ECAM scan, NVMe identify + LBA reads | `EMMC init=0 sectors=122159104 stage=12 int=c0ff8080 err=0000`, `EMMC read0 rc=512`; `NVME init=0`, `Lexar SSD NQ7A1 1TB`, `nsze=2000409264`, `bs=512`, LBA1 `EFI PART`, LBA802 ext magic `53ef` |
| `hwprobe bench` | eMMC PIO/ADMA read bandwidth, NVMe 64 KiB / 512 KiB read bandwidth | `BENCH emmc init=0 bus=8 hs=1 adma=1`; 1 MiB single-sector `ms=93` (≈11 MB/s); 2 MiB multi-block `ms=45..46` (≈45 MB/s); NVMe 64 KiB `ms≈40` (≈1.6 GB/s), 512 KiB `ms≈27..29` (≈2.3–2.4 GB/s) |
| `hwprobe i2cprobe` | M1000 I2C host, PCA9555 @ i2c7, RT5672 @ i2c5, absent buses/devices | i2c7 `probe=0`, PCA9555 regs `ff ff ff ff 00 00 fb ff`, write-same readback equals written config, 1000 reads ≈135 µs/read; i2c5 RT5672 `probe=0`; i2c6/i2c11 and absent 0x50 return non-zero probe |
| `hwprobe ethprobe` | GEM0/GEM1 registers and MDIO PHY discovery | gem0 reports MAC `ac:86:d1:10:0e:36` and a PHY; gem1 reports MAC `ac:86:d1:10:0e:37` but no PHY response on this carrier |
| `hwprobe qspitest` | `mt-qspi` NOR flash JEDEC ID and read path | `QSPI bsp init=0 idrc=0 id=85 20 19`; bytes at `0x6a0000` match the U-Boot reference (`aa 55 bb 2a 14 00 f6 00 ...`), including the 13-byte unaligned tail |
| `hwprobe gpioprobe` | Safe level-matched output/input/restore on pin 6 and pin 93 | `GPIO pin6 in=1 out-same=1 restored=1`; same for pin93 |
| `hwprobe usbprobe` | PCIe3 Renesas xHCI capability and port state | `XHCI id=1912:0014`, `ver=0100`, `ports=8 slots=32`, `ac64=1 csz=1`, all ports `ccs=0` with no device attached |
| `devcmd /dev/fan speed 30` | PWM fan duty control | `fan=30% period=10000ns raw_duty=0xb3(179/256) enabled=1`; 0% → `raw=0xff`, 100% → `raw=0x00` (carrier PWM is inverted) |
| `nettest ...` | UDP/TCP throughput and payload integrity | See 5.1 below |

### 5.1 Network benchmarks

The board gets `192.168.8.10/24` by DHCP automatically; the Pi debug host is
`192.168.8.1`. All payload tests use bytes `0x5a` and verify zero corruption.
Run a `0x5a` UDP/TCP sink or source on the Pi on the same ports before
starting the board side.

Board side commands:

```text
nettest udp-tx 192.168.8.1 5001 3 1400
nettest udp-rx 6001 3
nettest tcp-tx 192.168.8.1 5002 3 1400
nettest tcp-rx 6002 3
```

Host setup:

- `udp-tx`: Pi UDP sink on port 5001 for at least 4 s; compare packet count
  with the board `pkts` field.
- `udp-rx`: Pi UDP source sending `0x5a` payload to
  `192.168.8.10:6001` at line rate for 3 s (a C sender was used for the
  high-rate burst figure).
- `tcp-tx`: Pi TCP server on port 5002 reading until EOF; expect exact byte
  count and payload match.
- `tcp-rx`: Pi TCP client connecting to `192.168.8.10:6002` and sending
  `0x5a` bytes; board prints received bytes with `bad=0`.

Expected board outputs (measured):

```text
NETTEST udp-tx bytes=88873400 pkts=63481 errs=0 ms=3000 kbps=315000
NETTEST udp-rx bytes=... pkts=172761 bad=0 ... ms=3000 kbps=645000
NETTEST tcp-tx bytes=... errs=0 ms=3000 kbps=143000
NETTEST tcp-rx bytes=115143000 bad=0 ms=... kbps=304000
```

For UDP TX the Pi sink received the exact board count (84,380/84,380 packets
in the 315 Mbps run, zero loss). For UDP RX the driver reported
`dropped=0 rxe=0`; remaining loss under an over-rate host burst occurs in the
netd socket queue, not in the GEM driver. Exact kbps depends on host load.

---

## 6. Measured performance summary

| Path | Before optimization | Final (this baseline) |
|---|---|---|
| eMMC 1 MiB single-sector read | 4015 ms (≈511 KB/s; fixed 1 ms response sleep) → 524 ms after removing sleep → 231 ms 8-bit → 207 ms HS → **93 ms** ADMA2 (≈11 MB/s) | 93 ms, ≈11 MB/s |
| eMMC 2 MiB multi-block read | PIO 231 ms (≈8.9 MB/s) → **ADMA2 45–46 ms (≈44.5–45.5 MB/s)** | ≈45 MB/s at 8-bit HS 50 MHz (≈91% of 50 MB/s line rate) |
| NVMe 64 MiB read | 64 KiB requests ≈40 ms (≈1.6 GB/s); 512 KiB requests 27–29 ms (**≈2.3–2.4 GB/s**) | cached 512 KiB bounce, MDTS-clamped |
| PCA9555 write+read latency | 231 µs/read (100 µs status sleep) → **≈135 µs/read** (spin + 10 µs) | 1000-read benchmark |
| Ethernet UDP TX | ≈237 Mbps | **≈315 Mbps**, exact packet count at Pi sink |
| Ethernet UDP RX | ≈190 Mbps with burst loss; 10 ms polling + 16-entry ring | **≈645 Mbps**, 172,761 packets / 3 s, `bad=0`, driver `dropped=0 rxe=0` |
| Ethernet TCP RX | ≈194–249 Mbps plus occasional IP length errors | **≈304 Mbps**, 115,143,000 bytes exact, `bad=0` |
| Ethernet TCP TX | ≈141 Mbps | **≈143 Mbps** |

Ethernet optimizations: 128-entry TX/RX rings, cached DMA buffers with
per-frame `sys_cache_op(INVAL/CLEAN)`, asynchronous TX descriptor queueing,
`NETDEV_RX_BATCH_V1` (up to 32 frames per IPC), and ~1 ms adaptive polling.
The TX ceiling is dominated by netd per-packet socket/IPC scheduling, not GEM
DMA.

---

## 7. Current boundaries

These are intentionally **not** claimed as implemented:

- **GPU / DPU / display**: MUSA GPU kernel driver and display DRM/secure
  firmware are closed source; U-Boot's own `m1000_dc_probe` returns `ret=1`
  on this board. Only safe GPU/DPU register probing is present; no g2d,
  compute, or framebuffer output.
- **NPU / audio**: dual NPU and audio paths are not implemented in this port.
- **Persistent storage**: eMMC and NVMe are read-only verified; no formatting,
  writes, partition changes, or persistent rootfs. `initramfs.img` is the
  rootfs (`rootfs = self`). Stock NVMe partitions were only read.
- **Ethernet eth1**: second GEM exists in registers but is not clock/pin
  initialized by stock U-Boot and its MDIO PHY does not respond; only gem0 is
  registered.
- **USB devices**: PCIe3 xHCI is initialized and its command/event DMA rings
  work (`No-Op code=1`), but no USB device was attached during verification
  (`connected=0`). Bulk/MSC/BT are stubs; HID paths await a real device test.
- **Native SoC USB (usb0–usb3)**: marked disabled in the U-Boot control DTB;
  touching those registers hangs the board and is not implemented.
- **I2C6 / I2C11**: no responding device on the AIMODULE reference carrier;
  I2C7 PCA9555 and I2C5 RT5672 are probe/read verified.
- **QSPI**: read-only driver; erase/write are deliberately not exposed to
  avoid damaging firmware.
- **GPIO**: verified on U-Boot-DTB-designated GPIO pins 6 and 93 with
  level-matched output/restore; unknown carrier wiring is not driven.

---

## 8. Troubleshooting

### 8.1 Build and packaging

- **`boot` says `missing ../kernel/kernel.bin`**: `make -C kernel` builds
  `kernel_up.bin`; run `make -C kernel SMP=yes` or pack with
  `make -C boot KERNEL_VARIANT=_up`.
- **`make -C boot` says missing system output**: run `make -C system` first;
  `boot` only packs existing outputs.
- **Missing `mke2fs` / `e2cp`**: install e2fsprogs (macOS:
  `brew install e2fsprogs`), whose `mke2fs` and `e2cp` are used to create the
  16 MiB ext3 initramfs.
- **Early `.init` code hangs after enabling MMU**: with `-fPIC`, default
  visibility globals in `.init` may be reached through high-half GOT entries
  that are not mapped in the physical early window. Keep early-boot data
  hidden or in fixed physical staging (see `kernel/bsp/start.c` and
  `e300_image_header.S`).

### 8.2 U-Boot, TFTP and reset

- **Reset hangs after `resetting ...`**: the U-Boot `reset` command hangs on
  this board; always reset via MCP `hw_reset {"via":"gpio"}` (Pi GPIO BCM19).
- **Missed autoboot stop window**: `Press <SPACE> key to stop autoboot in 2s`
  is short; poll serial every ~40 ms and send spaces without EOL as soon as
  it appears. Without stopping, U-Boot runs its configured TFTP/NVMe boot.
- **TFTP extremely slow**: U-Boot needs `tftpblocksize=1468` and
  `tftpwindowsize=1`; default 512-byte blocks measured ~18.6 KiB/s.
- **`Bad Linux ARM64 Image magic!`**: TFTP failed or loaded the wrong file;
  check Pi TFTP root, cable on `gem0`, and that `kernel.bin` is the packed
  ARM64 Image. Do not `saveenv`; use the existing environment variables.
- **Wrong initrd address or corrupt rootfs**: use `${initrdaddr}` (saved
  `0x818200000`), not the `0x812200000` template default, and pass the last
  TFTP `${filesize}` to `booti`.

### 8.3 Device tree and boot memory

- **FDT parse failure or wrong memory size**: U-Boot relocates the DTB near
  the top of 64 GiB RAM before entering the kernel; the kernel must use the
  pointer in `x0`, not assume it stays at `${dtbaddr}`. The module's DT memory
  node is fixed up by U-Boot for the installed 64 GiB module.
- **Only 1 core online**: booted the UP image or U-Boot loaded the wrong
  `kernel.bin`; rebuild with `make -C kernel SMP=yes` and verify
  `sysinfo` reports 12 cores.
- **Address overflow above 4 GiB**: keep all memory/address arithmetic
  64-bit clean (`RAM_BASE = 0x802000000`); the kernel uses 16 KiB pages.

### 8.4 DMA, cache and USB probes

- **External abort / SError when mapping device MMIO**: do not use
  `SYS_MEM_MAP_NOCACHE` for device BARs; use `SYS_MEM_MAP` (device attribute).
  This was required for the PCIe3 xHCI BAR.
- **Rare Ethernet IP length errors or mixed frame lengths**: caused by
  invalidating a whole cached RX region while the NIC was still writing.
  Invalidate per completed frame with `sys_cache_op(INVAL)` immediately
  before copying it; clean TX per frame before handing a descriptor to GEM.
- **DHCP stops or hangs after net changes**: never call `ipc_disable` inside
  vdevice read/write/dcntl callbacks (they run in IPC-upcall context, where
  waiting for IPC disable can deadlock). Keep it only in the main
  `net_loop_step` path.
- **Native USB SoC registers hang the board**: `usb0`–`usb3` are disabled and
  clock-gated in the U-Boot control DTB; only the PCIe3 Renesas xHCI
  controller is supported.

### 8.5 Storage, fan and GPIO

- **eMMC init fails or OCR/CMD2 CRC error**: the Cadence SD4HC PHY requires
  the HRS legacy update sequence (`HRS04/HRS05`, `HRS09 ready`, then
  HRS09/HRS10/HRS16/HRS07); writing only final HRS values produces corrupted
  identification. For HS mode keep the same sequence with `HRS10=0x30000` and
  `HC1.HISPD`.
- **eMMC CMD6 SWITCH has no effect**: access mode is `3 << 24` in the CMD6
  argument, not `3 << 26`.
- **Fan register access raises SError**: PWM @ `0x701000` requires 32-bit
  MMIO read-modify-write only; 8/16-bit accesses fault. Duty is inverted:
  `raw = round((100 - percent) * 256 / 100)`.
- **GPIO test changes a board signal**: only test pins known to be GPIO with
  a level-matched output-then-restore sequence; pin 6/93 were verified safe,
  other carrier pins may be connected to devices.
- **NVMe/eMMC stock data**: never write or repartition stock devices during
  bring-up; verify with read-only probes and preserve the existing GPT/ext
  contents.

---

## References

- Board details, bring-up notes, MCP workflow and full driver log:
  `hardwares/mthreads/mtt.e300/README.md`
- Sibling port flow and documentation style:
  `docs/benchmark/q8b-kuda-step-by-step.md`
- M1000 platform header and BSP:
  `hardwares/mthreads/mtt.e300/include/mtt_e300_platform.h`,
  `hardwares/mthreads/mtt.e300/kernel/`,
  `hardwares/mthreads/mtt.e300/system/libs/bsp/`
