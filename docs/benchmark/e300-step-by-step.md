# MTT E300 Step by Step: Build, Boot Media, Boot Test and GPU Benchmarks

> Language: **English** | [中文](e300-step-by-step.zh.md)

Board: MThreads MTT E300 (M1000 "Changjiang" SoC), EwokOS.
The flow is: **build → install to boot media → boot on the device → verify drivers and GPU → compare expected results**.
This document describes a fresh, single-system installation and contains only installation steps and expected device results.

- The machine directory is `hardwares/mthreads/mtt.e300`.
- The device boots with `initramfs.img` as its root filesystem (`rootfs = self`). Existing eMMC and NVMe contents are read-only references; there is no persistent rootfs on them.
- The third physical DP output (DPTX0 / DP0) drives a 1920×1080 xwin desktop. The board has four physical DP outputs and no onboard panel; U-Boot trains the DP0 link before handoff.
- M1000 GPU firmware is installed at `/etc/firmware/mthreads/mtfw-gen2_1.bin`. The GPU job bundles are installed under `/etc/firmware/mthreads/cube/` (the `gpucube` renderer) and `/etc/firmware/mthreads/pgl_m1/` (the portablegl GPU backend loaded by `g2dd`, with kernel source `pgl_m1.mu` beside it). `g2dd` owns the single M1000 GPU context; `gpucube` autostart is disabled in `/etc/init.rd` and can be started manually when needed.
- The numbers in chapters 5 and 6 are the final installed-device measurements: M1000 AIMODULE reference carrier, 64 GiB module, U-Boot 2025.04, 12-core SMP kernel (`make -C kernel SMP=yes`).

---

## 1. Prerequisites

| Item | Requirement |
|---|---|
| Cross toolchain | Arm GNU Toolchain providing `aarch64-none-elf-gcc`/`aarch64-none-elf-ld` |
| Packaging tools | `mke2fs` (ext3) and `e2cp` from e2fsprogs |
| Target device | MTT E300 module on an M1000 AIMODULE reference carrier, four physical DP outputs, no onboard panel |
| Serial console | UART7 at 115200 8N1 for the U-Boot prompt and the EwokOS shell (login `root` / `root`) |
| Boot media | A U-Boot-readable boot source whose root contains `kernel.bin`, `initramfs.img`, and the board DTB `m1000-aimodule.dtb` (the verified path is a TFTP root directory) |
| Network (optional) | `gem0` GbE for network boot and `nettest`; board address by DHCP or static configuration, with a peer on the same subnet for throughput tests |
| Reset / safety | Reset through the board power/reset control. Do not use the U-Boot `reset` command and do not run `saveenv`. Treat existing NVMe/eMMC contents as read-only. |

---

## 2. Build

Run the build from the machine directory:

```bash
cd hardwares/mthreads/mtt.e300

make -C kernel SMP=yes       # 12-core PSCI kernel -> kernel/kernel.bin
make -C system               # userspace + xwin desktop -> system/build_aarch64/
make -C system projs 3dapps  # portablegl / ImGui / 3D demos -> system/build_aarch64/apps/opengl/
make -C boot                 # -> boot/kernel.bin + boot/initramfs.img (80 MiB ext3)
```

- `make -C kernel` without `SMP=yes` builds the single-core kernel as `kernel/kernel_up.bin`. `boot` packs `../kernel/kernel.bin` by default; use `make -C boot KERNEL_VARIANT=_up` for the UP kernel.
- `make -C system` builds the shared `system/basic` services, the machine `libbsp` (eMMC, NVMe, GEM Ethernet, fan, I2C/PCA9555, QSPI, GPIO, xHCI/USB, DP0 display, g2d/g3d/cl, GPU job bundle loader), `uartd`, `net`, `fand`, `usbhostd`, `hid_keybd`, `hid_moused`, the network stack (`libsocket` + `netd`), the GUI libraries, `g2dd`/`fbdisplayd`/`displaymand`/`fontd`/`consoled`, the xwin desktop (`xserverd`, `misa` WM, `statusbar`, `xlauncher`, `xmouse`, `xim_none`, `xsession`), and the board probes/tools (`hwprobe`, `nettest`, `gpucube`). The `x` target installs the E300 `xwin` profile and `/etc/x/x.json` (`multi_task: 1`).
- `make -C system projs 3dapps` builds `projects/opengl`, `projects/imgui`, and the OpenGL 3D demos, then merges them into the machine rootfs tree under `/apps/opengl/`. Build this after `make -C system` and before `make -C boot`.
- `make -C boot` only validates and packs the existing kernel/system outputs; it does not rebuild them.
- The portablegl GPU backend is enabled by the machine configuration (`PGL_G3D=yes`, `PGL_G3D_FRONTEND=no`, `libs/m1compiler`). No manual environment setup is required for the build.

### 2.1 Artifact check before installing

```bash
ls -l kernel/kernel.bin boot/kernel.bin boot/initramfs.img
cmp kernel/kernel.bin boot/kernel.bin
debugfs -R 'ls -l /' boot/initramfs.img
debugfs -R 'ls -l /apps/opengl' boot/initramfs.img
debugfs -R 'ls -l /etc/firmware/mthreads' boot/initramfs.img
```

Expected:

- `boot/kernel.bin` is byte-identical to `kernel/kernel.bin`.
- `boot/initramfs.img` is an 80 MiB ext3 image containing:
  - `/bin/hwprobe`, `/bin/nettest`, `/bin/ipcserv`, `/bin/load_font`, `/bin/gpucube`
  - `/apps/opengl/{cube,teapot,3ddemo,matrix,Fireworks,imgui_demo}/`
  - `/drivers/e300/{uartd,net,usbhostd,hid_keybd,hid_moused,fbdisplayd,g2dd}`, `/drivers/{netd,fand,displaymand,fontd,consoled}`, `/drivers/xserverd`
  - `/sbin/x/{xwm/misa,xmouse,xim_none}`, `/bin/x/{xsession,statusbar,xlauncher}`
  - `/etc/init.rd` (xwin desktop profile), `/etc/x/xinit.rd`, `/etc/x/x.json` (`"multi_task": 1`)
  - `/etc/firmware/mthreads/mtfw-gen2_1.bin` (786432 bytes), `/etc/firmware/mthreads/cube/` (26 compressed BOs and manifest), `/etc/firmware/mthreads/pgl_m1/` (25 compressed BOs, manifest, `cfg.txt`, and source `pgl_m1.mu`)
  - `/usr/system/fonts.json`, `/usr/system/fonts/system.ttf`, and `/etc/kernel/kernel.conf` containing `rootfs = self`.

---

## 3. Install to boot media

Install the boot bundle and board DTB at the root of the boot media. For the verified U-Boot network-boot path, the boot media is the TFTP root directory served to U-Boot.

```bash
cp boot/kernel.bin boot/initramfs.img m1000-aimodule.dtb <BOOT_MEDIA>/
```

The U-Boot environment provides `${dtbaddr}`, `${kerneladdr}`, `${initrdaddr}`, and the network parameters (`serverip`, `ipaddr`). Keep `tftpblocksize=1468` and `tftpwindowsize=1`; this U-Boot has `tftpboot`/`bootp`/`ping` but no `pxe`, `sysboot`, `wget`, or `dhcp`.

### 3.1 Enter the U-Boot prompt

Power on or reset the device and interrupt autoboot when `Press <SPACE> key to stop autoboot in 2s` appears by sending spaces; wait for the `U-Boot>` prompt. If the window is missed, U-Boot continues with its configured boot command.

### 3.2 Load and boot

At the `U-Boot>` prompt:

```text
tftpboot ${dtbaddr} m1000-aimodule.dtb
tftpboot ${kerneladdr} kernel.bin
tftpboot ${initrdaddr} initramfs.img
booti ${kerneladdr} ${initrdaddr}:${filesize} ${dtbaddr}
```

Expected U-Boot variables:

| Variable | Value | Notes |
|---|---|---|
| `${dtbaddr}` | `0x810100000` | U-Boot may relocate the DTB near the top of RAM for `booti`; the kernel receives the relocated pointer in `x0` |
| `${kerneladdr}` | `0x810200000` | Kernel Image header has `text_offset = 0` and flags BIT(3) |
| `${initrdaddr}` | `0x818200000` | Use `${initrdaddr}`; do not hardcode the template default `0x812200000` |
| `${filesize}` | initramfs size | Passed to `booti` from the last load |

The initramfs is passed through DTB `/chosen/linux,initrd-start/end` and mounted as the boot ext3 rootfs.

---

## 4. Boot test

### 4.1 Expected serial output

```text
Starting kernel ...
[E300] x0=0x17bebbe000 fdt ok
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
e300 eth: ready ...
ethernet device initialized, dev=net1
e300 fand: ready speed=30% period=10000 raw=0xb3 enabled=1
usbhostd: init begin node=/dev/usb0 rootfs_probe=0
e300 usb: 1912:0014 xhci at pci 1:0.0 bar=70000000
e300 usb: xhci noop code=1
e300 usb: xhci ready ports=8 slots=32 connected=0
...
init: rootfs=self; boot RAMFS carries the full UI
...
[/dev/tty0] login:
netd: link generation 0 -> 1 on /dev/eth0, address re-announced
DHCP IP: <board-ip>
DHCP GATEWAY: <gateway>
```

The `I/TC: Secondary CPU ...` lines are normal OP-TEE output while PSCI `CPU_ON` wakes the secondary cores.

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

`ps` should also list `/drivers/e300/g2dd`, `/drivers/displaymand`, `/drivers/e300/fbdisplayd`, `/drivers/fontd`, `/drivers/xserverd`, `/sbin/x/xwm/misa`, `/sbin/x/xmouse`, `/sbin/x/xim_none`, `/bin/x/statusbar`, `/bin/x/xlauncher`, and `/bin/session` on `/dev/tty0`. `ls /dev` should include `g2d`, `disp0`, `x`, `displayman`, and `font`. `devcmd /dev/g2d stat` should report non-zero `fill`/`blit` counters once the desktop is drawing.

`gpucube` autostart is disabled in `/etc/init.rd` so `g2dd` owns the M1000 GPU context for portablegl. Start it explicitly from the root shell when needed:

```text
bgrun /bin/gpucube
```

### 4.3 Display and GPU check

The third physical DP interface (1-based) maps to DPTX0 `0x508000` / PHY0 `0x514000` and DPU0 DC0 `0x300000`. U-Boot trains the DP0 link at 1920×1080 before handoff; `/drivers/e300/fbdisplayd` then uses two 1920×1080×32 vblank-synchronized framebuffers so the scanned buffer is never written while displayed.

`/etc/init.rd` starts the E300 xwin desktop: `g2dd` (`/dev/g2d`, shared AArch64 NEON 2D backend), `displaymand`, `fbdisplayd /dev/disp0`, `fontd`, `load_font`, the serial session, `xserverd /dev/x`, `xmouse`, `xim_none`, and `xsession misa` (`misa` WM + `statusbar` + `xlauncher`). The monitor on the third DP port shows the 1920×1080 xwin desktop; the serial console remains available on `/dev/tty0`.

The GPU path is installed as follows:

- **`gpucube`**: loads the `cube` bundle from `/etc/firmware/mthreads/cube/` (26 compressed BOs), renders a 640×480 rotating cube on the M1000 GPU, and presents it into its xwin window. Bundle load takes about 10–13 s after launch; the window then updates at 60 display fps without tearing and prints `gpucube: gpu ready` to the serial log.
- **portablegl demos**: `g2dd` loads the precompiled `pgl_m1` bundle from `/etc/firmware/mthreads/pgl_m1/` (25 compressed BOs; source `pgl_m1.mu` beside it). The demos `/apps/opengl/{cube,teapot,3ddemo,matrix,Fireworks,imgui_demo}/` run on the GPU and report `Renderer: GPU` in their HUD. `matrix` and `Fireworks` open 1920×1080 fullscreen windows; the others open 640×480 windows.
- Full-screen fragment-shader demos (`ocean`, `grass`, `rainwin`, `colorglass`, `pixar`, `tuner`, `macgl`, `bricks`) need arbitrary GLSL-to-GPU compute kernels and are not precompiled; they are not installed in the RAMFS so they cannot fall back to CPU.
- `bsp_cl` (OpenCL compute) still declines. The GPU path is a precompiled per-kernel job-bundle implementation, not a general MUSA driver/compiler.

---

## 5. Device tests and expected results

All commands below run in the device's root shell unless noted otherwise. `hwprobe` modes are independent; run them one at a time.

| Command | Checks | Expected key output (final baseline) |
|---|---|---|
| `hwprobe` | GEM registers, Cadence eMMC init + sector 0 read, PCIe1/PCIe3 ECAM scan, NVMe identify + LBA reads | `EMMC init=0 sectors=122159104 stage=12 int=c0ff8080 err=0000`, `EMMC read0 rc=512`; `NVME init=0`, NVMe model string, `nsze=2000409264`, `bs=512`, LBA1 `EFI PART`, LBA802 ext magic `53ef` |
| `hwprobe bench` | eMMC PIO/ADMA read bandwidth, NVMe 64 KiB / 512 KiB read bandwidth | `BENCH emmc init=0 bus=8 hs=1 adma=1`; 1 MiB single-sector `ms=93` (≈11 MB/s); 2 MiB multi-block `ms=45..46` (≈45 MB/s); NVMe 64 KiB `ms≈40` (≈1.6 GB/s), 512 KiB `ms≈27..29` (≈2.3–2.4 GB/s) |
| `hwprobe i2cprobe` | M1000 I2C host, PCA9555 @ i2c7, RT5672 @ i2c5, absent buses/devices | i2c7 `probe=0`, PCA9555 regs `ff ff ff ff 00 00 fb ff`, write-same readback equal, 1000 reads ≈135 µs/read; i2c5 RT5672 `probe=0`; i2c6/i2c11 and absent 0x50 return non-zero probe |
| `hwprobe ethprobe` | GEM0/GEM1 registers and MDIO PHY discovery | gem0 reports a MAC and a responding PHY; gem1 reports its MAC but no PHY response on this carrier |
| `hwprobe qspitest` | `mt-qspi` NOR flash JEDEC ID and read path | `QSPI bsp init=0 idrc=0 id=85 20 19`; bytes at `0x6a0000` match the reference (`aa 55 bb 2a 14 00 f6 00 ...`) including the 13-byte unaligned tail |
| `hwprobe gpioprobe` | Level-matched output/input/restore on pin 6 and pin 93 | `GPIO pin6 in=1 out-same=1 restored=1`; same for pin93 |
| `hwprobe usbprobe` | PCIe3 Renesas xHCI capability and port state | `XHCI id=1912:0014`, `ver=0100`, `ports=8 slots=32`, `ac64=1 csz=1`, all ports `ccs=0` with no device attached |
| `hwprobe gpuprobe` | M1000 GPU firmware load/start, MTMMU root, GP NOP and UQ GPU_NOP CCB round trips | `GPU init=0 stage=9 err=0 fwsize=786432`; `GPU fwstatus=0000014d`; `GPU nop rc=0 respval=0 token=1000`; `GPU gpu_nop rc=0 respval=0 token=1001` |
| `devcmd /dev/fan speed 30` | PWM fan duty control | `fan=30% period=10000ns raw_duty=0xb3(179/256) enabled=1`; 0% → `raw=0xff`, 100% → `raw=0x00` (carrier PWM inverted) |

`hwprobe gpuprobe` uses `/etc/firmware/mthreads/mtfw-gen2_1.bin` and the E300 BSP `bsp_gpu.c`: it loads the firmware, sets up the MTMMU v4 firmware page table and M1000 start sequence, then submits a GP-queue NOP and a UQ-queue GPU_NOP CCB item.

### 5.1 Network throughput test

The board obtains `<board-ip>/24` by DHCP. The peer must be on the same subnet and provide matching UDP/TCP endpoints for the direction under test. Payload tests use bytes `0x5a` and verify zero corruption.

Board commands:

```text
nettest udp-tx <peer-ip> 5001 3 1400
nettest udp-rx 6001 3
nettest tcp-tx <peer-ip> 5002 3 1400
nettest tcp-rx 6002 3
```

Expected board outputs:

```text
NETTEST udp-tx bytes=88873400 pkts=63481 errs=0 ms=3000 kbps=315000
NETTEST udp-rx bytes=... pkts=172761 bad=0 ... ms=3000 kbps=645000
NETTEST tcp-tx bytes=... errs=0 ms=3000 kbps=143000
NETTEST tcp-rx bytes=115143000 bad=0 ms=... kbps=304000
```

For UDP TX the peer endpoint receives the exact board packet count; for UDP RX the driver reports `dropped=0 rxe=0` and the payload check reports `bad=0`. Exact kbps varies with peer load.

### 5.2 GPU 3D and portablegl checks

**`gpucube`:**

```text
bgrun /bin/gpucube
```

Expected after bundle load (about 10–13 s):

- Serial log prints `gpucube: gpu ready` and has no `gpucube: bsp_gpu_init failed`, `gpucube: bundle load failed`, `gpucube: submit failed`, or GPU MMU page-fault lines.
- A 640×480 `GPU Cube` window appears on the xwin desktop with a shaded rotating cube on a dark background, updating at 60 display fps without tearing; ESC closes it.
- `ps` lists `/bin/gpucube` running as root. Do not add a global `/etc/cap.json` for only this app: a policy file switches the whole boot profile to uid `sys` and unlisted drivers such as `fbdisplayd` fail unless fully configured.

**portablegl GPU demos** (start each from the root shell, for example `bgrun /apps/opengl/cube/cube`):

- The demo HUD reports `Renderer: GPU` for `cube`, `teapot`, `3ddemo`, `matrix`, `Fireworks`, and `imgui_demo`.
- `teapot` uses the GPU `uNormalMat` vertex-lighting program when the GPU path is available and falls back to CPU lighting only when no GPU path exists.
- Do not run `gpucube` and the portablegl GPU demos at the same time: `g2dd` and `gpucube` both initialize the single M1000 GPU context.

---

## 6. Measured performance summary

| Path | Before optimization | Final (this baseline) |
|---|---|---|
| eMMC 1 MiB single-sector read | 4015 ms (≈511 KB/s; fixed 1 ms response sleep) → 524 ms after removing sleep → 231 ms 8-bit → 207 ms HS → **93 ms** ADMA2 (≈11 MB/s) | 93 ms, ≈11 MB/s |
| eMMC 2 MiB multi-block read | PIO 231 ms (≈8.9 MB/s) → **ADMA2 45–46 ms (≈44.5–45.5 MB/s)** | ≈45 MB/s at 8-bit HS 50 MHz (≈91% of line rate) |
| NVMe 64 MiB read | 64 KiB requests ≈40 ms (≈1.6 GB/s); 512 KiB requests 27–29 ms (**≈2.3–2.4 GB/s**) | cached 512 KiB bounce, MDTS-clamped |
| PCA9555 write+read latency | 231 µs/read (100 µs status sleep) → **≈135 µs/read** | 1000-read benchmark |
| Ethernet UDP TX | ≈237 Mbps | **≈315 Mbps**, exact packet count |
| Ethernet UDP RX | ≈190 Mbps with burst loss; 10 ms polling + 16-entry ring | **≈645 Mbps**, 172,761 packets / 3 s, `bad=0`, driver `dropped=0 rxe=0` |
| Ethernet TCP RX | ≈194–249 Mbps plus occasional IP length errors | **≈304 Mbps**, 115,143,000 bytes exact, `bad=0` |
| Ethernet TCP TX | ≈141 Mbps | **≈143 Mbps** |
| GPU cube / display | `graph_blt_fit` repaint ≈51 ms, ~14–15 fps, single-buffer scan-out tearing | **60 fps** client (submit <0.1 ms; GPU kernel 0.12 ms at 640×480; direct-present repaint ≈0.08–0.2 ms), 59–60 fps vblank-synced double-buffered flip (~1.3–1.9 ms copy), tear-free |
| portablegl GPU demos | single-pass block kernel: cube ≈120 fps, teapot ≈80 fps, 3ddemo ≈268 fps, matrix ≈40 fps | **cube ≈760 fps, teapot ≈445 fps, 3ddemo ≈750 fps** (640×480); **matrix ≈465 fps, Fireworks ≈245 fps** (1920×1080 fullscreen); `imgui_demo` ≈155–170 fps, all `Renderer: GPU` |

The Ethernet path uses 128-entry TX/RX rings, cached DMA buffers with per-frame `sys_cache_op(INVAL/CLEAN)`, asynchronous TX descriptor queueing, `NETDEV_RX_BATCH_V1` (up to 32 frames per IPC), and ~1 ms adaptive polling. The TX ceiling is dominated by per-packet socket/IPC scheduling in netd, not GEM DMA.

---

## 7. Current boundaries

These are intentionally **not** claimed as implemented:

- **GPU / display boundaries**: the third physical DP output (DPTX0 / PHY0 / DPU0 DC0, reusing U-Boot's trained DP0 link) runs the 1920×1080 xwin desktop (`xserverd` + `misa` WM + `statusbar`/`xlauncher`) and the 640×480 `gpucube` window. The EwokOS BSP starts the M1000 GPU MCU firmware, builds MTMMU v4 user page tables for the installed MUSA CDM job bundles, and renders `gpucube` and the portablegl geometry demos on the GPU. `/dev/g2d` uses the shared AArch64 NEON software 2D backend; `bsp_cl` still declines, and full-screen fragment-shader demos are not precompiled (not packaged, no CPU fallback). `gpucube` autostart is disabled in `/etc/init.rd` so `g2dd` can own the single M1000 GPU context. Other DPTX/DPU outputs and EwokOS-side DP link training/hotplug are not implemented. The GPU path is a prebuilt per-kernel job bundle, not a general MUSA driver/compiler or arbitrary GLES2 GPU offload.
- **NPU / audio**: dual NPU and audio paths are not implemented in this port.
- **Persistent storage**: eMMC and NVMe are read-only verified; no formatting, writes, partition changes, or persistent rootfs. `initramfs.img` is the rootfs (`rootfs = self`). Existing NVMe partitions were only read.
- **Ethernet eth1**: the second GEM exists in registers but is not clock/pin initialized by the boot loader and its MDIO PHY does not respond; only gem0 is registered.
- **USB devices**: PCIe3 xHCI is initialized and its command/event DMA rings work (`No-Op code=1`), but no USB device was attached during verification (`connected=0`). Bulk/MSC/BT are stubs; HID paths await a real device test.
- **Native SoC USB (usb0–usb3)**: marked disabled in the U-Boot control DTB; touching those registers hangs the board and is not implemented.
- **I2C6 / I2C11**: no responding device on the AIMODULE reference carrier; I2C7 PCA9555 and I2C5 RT5672 are probe/read verified.
- **QSPI**: read-only driver; erase/write are deliberately not exposed to avoid damaging firmware.
- **GPIO**: verified on U-Boot-DTB-designated GPIO pins 6 and 93 with level-matched output/restore; unknown carrier wiring is not driven.

---

## References

- Board details and driver overview: `hardwares/mthreads/mtt.e300/README.md`
- M1000 platform header and BSP:
  `hardwares/mthreads/mtt.e300/include/mtt_e300_platform.h`,
  `hardwares/mthreads/mtt.e300/kernel/`,
  `hardwares/mthreads/mtt.e300/system/libs/bsp/`
