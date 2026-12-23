# MTT E300 手把手：构建、安装启动介质、启动测试与 GPU 基准

> 语言: [English](e300-step-by-step.md) | **中文**

板：MThreads MTT E300（M1000 “长江” SoC），EwokOS。
流程：**构建 → 安装到启动介质 → 上电启动设备 → 验证驱动与 GPU → 对照预期结果**。
本文按全新单一系统安装口径编写，只包含安装步骤与设备预期结果。

- 机器目录是 `hardwares/mthreads/mtt.e300`。
- 设备以 `initramfs.img` 作为 rootfs 启动（`rootfs = self`）；现有 eMMC 与 NVMe 内容只作只读参照，其上暂无持久 rootfs。
- 第三物理 DP 口（DPTX0 / DP0）驱动 1920×1080 xwin 桌面。载板有 4 个 DP 物理接口、无板载屏；U-Boot 在移交内核前完成 DP0 链路训练。
- M1000 GPU 固件安装于 `/etc/firmware/mthreads/mtfw-gen2_1.bin`。GPU 作业 bundle 安装于 `/etc/firmware/mthreads/cube/`（`gpucube` 渲染器）和 `/etc/firmware/mthreads/pgl_m1/`（由 `g2dd` 加载的 portablegl GPU 后端，同目录保存内核源码 `pgl_m1.mu`）。`g2dd` 独占单一 M1000 GPU 上下文；`/etc/init.rd` 中关闭了 `gpucube` 自启，需要时手动启动。
- 第 5、6 节数字为最终安装态设备实测：M1000 AIMODULE 参考载板、64 GiB 模组、U-Boot 2025.04、12 核 SMP 内核（`make -C kernel SMP=yes`）。

---

## 1. 前置条件

| 项 | 要求 |
|---|---|
| 交叉工具链 | 提供 `aarch64-none-elf-gcc`/`aarch64-none-elf-ld` 的 Arm GNU Toolchain |
| 打包工具 | e2fsprogs 提供的 `mke2fs`（ext3）与 `e2cp` |
| 目标设备 | MTT E300 模组接 M1000 AIMODULE 参考载板，4 个 DP 物理接口、无板载屏 |
| 串口控制台 | UART7，115200 8N1，用于 U-Boot 提示符与 EwokOS shell（登录 `root` / `root`） |
| 启动介质 | U-Boot 可读取的启动源，根目录放置 `kernel.bin`、`initramfs.img` 与板级 DTB `m1000-aimodule.dtb`（已验证路径为 TFTP 根目录） |
| 网络（可选） | `gem0` 千兆网口用于网络启动与 `nettest`；板卡用 DHCP 或静态地址，吞吐测试对端与板卡同网段 |
| 复位 / 安全约束 | 通过板载电源/复位控制复位设备；不要使用 U-Boot 的 `reset` 命令，不要执行 `saveenv`。现有 NVMe/eMMC 内容按只读处理。 |

---

## 2. 构建

在机器目录内执行构建：

```bash
cd hardwares/mthreads/mtt.e300

make -C kernel SMP=yes       # 12 核 PSCI 内核 -> kernel/kernel.bin
make -C system               # 用户态 + xwin 桌面 -> system/build_aarch64/
make -C system projs 3dapps  # portablegl / ImGui / 3D 示例 -> system/build_aarch64/apps/opengl/
make -C boot                 # -> boot/kernel.bin + boot/initramfs.img（80 MiB ext3）
```

- 不带 `SMP=yes` 的 `make -C kernel` 生成单核内核 `kernel/kernel_up.bin`。`boot` 默认打包 `../kernel/kernel.bin`；打包 UP 内核时用 `make -C boot KERNEL_VARIANT=_up`。
- `make -C system` 构建共享 `system/basic` 服务、本机 `libbsp`（eMMC、NVMe、GEM 网卡、风扇、I2C/PCA9555、QSPI、GPIO、xHCI/USB、DP0 显示、g2d/g3d/cl、GPU 作业 bundle 装载）、`uartd`、`net`、`fand`、`usbhostd`、`hid_keybd`、`hid_moused`、网络栈（`libsocket` + `netd`）、GUI 库、`g2dd`/`fbdisplayd`/`displaymand`/`fontd`/`consoled`、xwin 桌面（`xserverd`、`misa` WM、`statusbar`、`xlauncher`、`xmouse`、`xim_none`、`xsession`）以及板级探针/工具（`hwprobe`、`nettest`、`gpucube`）。`x` 目标安装 E300 `xwin` profile 与 `/etc/x/x.json`（`multi_task: 1`）。
- `make -C system projs 3dapps` 构建 `projects/opengl`、`projects/imgui` 与 OpenGL 3D 示例，并合并到机器 rootfs 树的 `/apps/opengl/` 下；需在 `make -C system` 之后、`make -C boot` 之前执行。
- `make -C boot` 只校验并打包已有的内核/系统产物，不重新编译。
- 机器配置已启用 portablegl GPU 后端（`PGL_G3D=yes`、`PGL_G3D_FRONTEND=no`、`libs/m1compiler`），构建无需额外手工环境设置。

### 2.1 安装前检查产物

```bash
ls -l kernel/kernel.bin boot/kernel.bin boot/initramfs.img
cmp kernel/kernel.bin boot/kernel.bin
debugfs -R 'ls -l /' boot/initramfs.img
debugfs -R 'ls -l /apps/opengl' boot/initramfs.img
debugfs -R 'ls -l /etc/firmware/mthreads' boot/initramfs.img
```

预期：

- `boot/kernel.bin` 与 `kernel/kernel.bin` 逐字节一致。
- `boot/initramfs.img` 是 80 MiB ext3 镜像，包含：
  - `/bin/hwprobe`、`/bin/nettest`、`/bin/ipcserv`、`/bin/load_font`、`/bin/gpucube`
  - `/apps/opengl/{cube,teapot,3ddemo,matrix,Fireworks,imgui_demo}/`
  - `/drivers/e300/{uartd,net,usbhostd,hid_keybd,hid_moused,fbdisplayd,g2dd}`、`/drivers/{netd,fand,displaymand,fontd,consoled}`、`/drivers/xserverd`
  - `/sbin/x/{xwm/misa,xmouse,xim_none}`、`/bin/x/{xsession,statusbar,xlauncher}`
  - `/etc/init.rd`（xwin 桌面 profile）、`/etc/x/xinit.rd`、`/etc/x/x.json`（`"multi_task": 1`）
  - `/etc/firmware/mthreads/mtfw-gen2_1.bin`（786432 字节）、`/etc/firmware/mthreads/cube/`（26 个压缩 BO 与 manifest）、`/etc/firmware/mthreads/pgl_m1/`（25 个压缩 BO、manifest、`cfg.txt` 与源码 `pgl_m1.mu`）
  - `/usr/system/fonts.json`、`/usr/system/fonts/system.ttf`，以及包含 `rootfs = self` 的 `/etc/kernel/kernel.conf`。

---

## 3. 安装到启动介质

把启动包和板级 DTB 安装到启动介质根目录。已验证的 U-Boot 网络启动路径中，启动介质就是提供给 U-Boot 的 TFTP 根目录。

```bash
cp boot/kernel.bin boot/initramfs.img m1000-aimodule.dtb <BOOT_MEDIA>/
```

U-Boot 环境提供 `${dtbaddr}`、`${kerneladdr}`、`${initrdaddr}` 与网络参数（`serverip`、`ipaddr`）。保持 `tftpblocksize=1468` 与 `tftpwindowsize=1`；该 U-Boot 提供 `tftpboot`/`bootp`/`ping`，但没有 `pxe`、`sysboot`、`wget` 或 `dhcp`。

### 3.1 进入 U-Boot 提示符

上电或复位设备，在出现 `Press <SPACE> key to stop autoboot in 2s` 时发送空格打断 autoboot，等待 `U-Boot>` 提示符。错过窗口时 U-Boot 会继续执行已配置的启动命令。

### 3.2 装载并启动

在 `U-Boot>` 提示符下：

```text
tftpboot ${dtbaddr} m1000-aimodule.dtb
tftpboot ${kerneladdr} kernel.bin
tftpboot ${initrdaddr} initramfs.img
booti ${kerneladdr} ${initrdaddr}:${filesize} ${dtbaddr}
```

U-Boot 变量预期：

| 变量 | 值 | 说明 |
|---|---|---|
| `${dtbaddr}` | `0x810100000` | `booti` 前 U-Boot 可能把 DTB 迁移到 RAM 顶部附近；内核从 `x0` 接收迁移后的地址 |
| `${kerneladdr}` | `0x810200000` | 内核 Image 头为 `text_offset = 0`、flags BIT(3) |
| `${initrdaddr}` | `0x818200000` | 使用 `${initrdaddr}`，不要写死模板默认的 `0x812200000` |
| `${filesize}` | initramfs 大小 | 最后一次装载后传给 `booti` |

initramfs 通过 DTB `/chosen/linux,initrd-start/end` 传给内核，作为启动 ext3 rootfs 挂载。

---

## 4. 启动测试

### 4.1 预期串口输出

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

`I/TC: Secondary CPU ...` 是 PSCI `CPU_ON` 唤醒从核时 OP-TEE 的正常打印。

### 4.2 登录与基础检查

在 `login:` 用 `root` / `root` 登录：

```text
[/dev/tty0:root]:/home/root# uname -a
Ewok micro-kernel OS, M1000 AIMODULE Board, V 0.01

[/dev/tty0:root]:/home/root# sysinfo
# 预期：12 cores、managed 约 63.1G、free 约 62.8G

[/dev/tty0:root]:/home/root# ps
# init / core / vfsd / sdfsd / timerd / ramfsd / logd / uartd /
# sessiond / session / shell 分布在不同 CPU 核 0-11 上
```

`ps` 还应列出 `/drivers/e300/g2dd`、`/drivers/displaymand`、`/drivers/e300/fbdisplayd`、`/drivers/fontd`、`/drivers/xserverd`、`/sbin/x/xwm/misa`、`/sbin/x/xmouse`、`/sbin/x/xim_none`、`/bin/x/statusbar`、`/bin/x/xlauncher`，以及挂在 `/dev/tty0` 上的 `/bin/session`；`ls /dev` 应包含 `g2d`、`disp0`、`x`、`displayman`、`font`。桌面开始绘制后，`devcmd /dev/g2d stat` 应返回非零的 `fill`/`blit` 计数。

`/etc/init.rd` 关闭了 `gpucube` 自启，由 `g2dd` 独占 M1000 GPU 上下文供 portablegl 使用。需要运行 `gpucube` 时在 root shell 显式启动：

```text
bgrun /bin/gpucube
```

### 4.3 显示与 GPU 检查

物理第 3 个 DP 口（从 1 起）对应 DPTX0 `0x508000` / PHY0 `0x514000` 与 DPU0 DC0 `0x300000`。U-Boot 在移交前把 DP0 链路训练到 1920×1080；`/drivers/e300/fbdisplayd` 随后使用两块 1920×1080×32、按 vblank 同步的双缓冲，保证正在扫描的缓冲不会被改写。

`/etc/init.rd` 启动 E300 xwin 桌面：`g2dd`（`/dev/g2d`，共享 AArch64 NEON 2D 后端）、`displaymand`、`fbdisplayd /dev/disp0`、`fontd`、`load_font`、串口会话、`xserverd /dev/x`、`xmouse`、`xim_none` 与 `xsession misa`（`misa` WM + `statusbar` + `xlauncher`）。第三 DP 口上的显示器显示 1920×1080 xwin 桌面；串口控制台保留在 `/dev/tty0`。

GPU 路径安装内容：

- **`gpucube`**：从 `/etc/firmware/mthreads/cube/` 装载 `cube` bundle（26 个压缩 BO），在 M1000 GPU 上渲染 640×480 旋转立方体并呈现到 xwin 窗口。启动后 bundle 装载约 10–13 s；随后窗口以 60 显示 fps 无撕裂更新，串口打印 `gpucube: gpu ready`。
- **portablegl 示例**：`g2dd` 装载 `/etc/firmware/mthreads/pgl_m1/` 的预编译 `pgl_m1` bundle（25 个压缩 BO，同目录保存源码 `pgl_m1.mu`）。`/apps/opengl/{cube,teapot,3ddemo,matrix,Fireworks,imgui_demo}/` 在 GPU 上运行，HUD 显示 `Renderer: GPU`；其中 `matrix` 与 `Fireworks` 打开 1920×1080 全屏窗口，其余为 640×480 窗口。
- 全屏片段着色器类示例（`ocean`、`grass`、`rainwin`、`colorglass`、`pixar`、`tuner`、`macgl`、`bricks`）需要任意 GLSL→GPU 计算内核，当前未预编译，不打包进 RAMFS，避免回退 CPU。
- `bsp_cl`（OpenCL 计算）仍返回不支持。当前 GPU 路径是预编译的按内核作业 bundle 实现，不是通用 MUSA 驱动/编译器。

---

## 5. 设备测试与预期结果

以下命令均在设备 root shell 中执行，除非另有说明。`hwprobe` 各模式互相独立，逐个运行即可。

| 命令 | 检查项 | 预期关键输出（最终基线） |
|---|---|---|
| `hwprobe` | GEM 寄存器、Cadence eMMC 初始化与扇区 0 读取、PCIe1/PCIe3 ECAM 扫描、NVMe identify 与 LBA 读取 | `EMMC init=0 sectors=122159104 stage=12 int=c0ff8080 err=0000`、`EMMC read0 rc=512`；`NVME init=0`、NVMe 型号串、`nsze=2000409264`、`bs=512`、LBA1 `EFI PART`、LBA802 ext magic `53ef` |
| `hwprobe bench` | eMMC PIO/ADMA 读带宽、NVMe 64 KiB / 512 KiB 读带宽 | `BENCH emmc init=0 bus=8 hs=1 adma=1`；1 MiB 单扇区 `ms=93`（约 11 MB/s）；2 MiB 连续多块 `ms=45..46`（约 45 MB/s）；NVMe 64 KiB `ms≈40`（约 1.6 GB/s）、512 KiB `ms≈27..29`（约 2.3–2.4 GB/s） |
| `hwprobe i2cprobe` | M1000 I2C host、i2c7 的 PCA9555、i2c5 的 RT5672、不存在总线/器件 | i2c7 `probe=0`，PCA9555 寄存器 `ff ff ff ff 00 00 fb ff`，写回相同配置再读回一致，1000 次读约 135 µs/次；i2c5 RT5672 `probe=0`；i2c6/i2c11 与不存在的 0x50 probe 非 0 |
| `hwprobe ethprobe` | GEM0/GEM1 寄存器与 MDIO PHY 探测 | gem0 报出 MAC 且有响应 PHY；gem1 报出 MAC 但该载板上 PHY 无响应 |
| `hwprobe qspitest` | `mt-qspi` NOR flash JEDEC ID 与读路径 | `QSPI bsp init=0 idrc=0 id=85 20 19`；`0x6a0000` 起字节与参照一致（`aa 55 bb 2a 14 00 f6 00 ...`），包括 13 字节非对齐尾段 |
| `hwprobe gpioprobe` | pin 6 / pin 93 上电平匹配的输出→输入→恢复安全测试 | `GPIO pin6 in=1 out-same=1 restored=1`；pin93 相同 |
| `hwprobe usbprobe` | PCIe3 Renesas xHCI 能力与端口状态 | `XHCI id=1912:0014`、`ver=0100`、`ports=8 slots=32`、`ac64=1 csz=1`，未接设备时所有端口 `ccs=0` |
| `hwprobe gpuprobe` | M1000 GPU 固件装载/启动、MTMMU 根页表、GP NOP 与 UQ GPU_NOP CCB 往返 | `GPU init=0 stage=9 err=0 fwsize=786432`；`GPU fwstatus=0000014d`；`GPU nop rc=0 respval=0 token=1000`；`GPU gpu_nop rc=0 respval=0 token=1001` |
| `devcmd /dev/fan speed 30` | PWM 风扇占空比控制 | `fan=30% period=10000ns raw_duty=0xb3(179/256) enabled=1`；0% → `raw=0xff`，100% → `raw=0x00`（载板 PWM 反相） |

`hwprobe gpuprobe` 使用 `/etc/firmware/mthreads/mtfw-gen2_1.bin` 与 E300 BSP `bsp_gpu.c`：装载固件、建立 MTMMU v4 固件页表与 M1000 启动序列，再提交 GP 队列 NOP 与 UQ 队列 GPU_NOP CCB 项。

### 5.1 网络吞吐测试

板子自动通过 DHCP 获得 `<board-ip>/24`。测试对端需与板卡同网段，并按测试方向提供匹配的 UDP/TCP 端点。负载测试使用字节 `0x5a` 并校验零损坏。

板端命令：

```text
nettest udp-tx <peer-ip> 5001 3 1400
nettest udp-rx 6001 3
nettest tcp-tx <peer-ip> 5002 3 1400
nettest tcp-rx 6002 3
```

板端预期输出：

```text
NETTEST udp-tx bytes=88873400 pkts=63481 errs=0 ms=3000 kbps=315000
NETTEST udp-rx bytes=... pkts=172761 bad=0 ... ms=3000 kbps=645000
NETTEST tcp-tx bytes=... errs=0 ms=3000 kbps=143000
NETTEST tcp-rx bytes=115143000 bad=0 ms=... kbps=304000
```

UDP TX 时对端收到的包数与板端完全一致；UDP RX 时驱动统计 `dropped=0 rxe=0`，负载校验 `bad=0`。具体 kbps 随对端负载波动。

### 5.2 GPU 3D 与 portablegl 检查

**`gpucube`：**

```text
bgrun /bin/gpucube
```

bundle 装载完成（约 10–13 s）后预期：

- 串口打印 `gpucube: gpu ready`，且没有 `gpucube: bsp_gpu_init failed`、`gpucube: bundle load failed`、`gpucube: submit failed` 或 GPU MMU 页错误行。
- xwin 桌面出现 640×480 `GPU Cube` 窗口，显示带光照的旋转立方体，以 60 显示 fps 无撕裂更新；ESC 关闭窗口。
- `ps` 可见 `/bin/gpucube` 以 root 运行。不要只为该应用添加全局 `/etc/cap.json`：存在策略文件时 init 会把整套启动 profile 切到 uid `sys`，未完整配置的驱动（如 `fbdisplayd`）会失败。

**portablegl GPU 示例**（在 root shell 逐个启动，例如 `bgrun /apps/opengl/cube/cube`）：

- `cube`、`teapot`、`3ddemo`、`matrix`、`Fireworks`、`imgui_demo` 的 HUD 均显示 `Renderer: GPU`。
- `teapot` 在 GPU 路径可用时使用 `uNormalMat` 顶点光照程序；仅在无 GPU 路径时回退 CPU 光照。
- 不要同时运行 `gpucube` 与 portablegl GPU 示例：`g2dd` 与 `gpucube` 会争用同一个 M1000 GPU 上下文。

---

## 6. 实测性能汇总

| 路径 | 优化前 | 最终（本基线） |
|---|---|---|
| eMMC 1 MiB 单扇区读 | 4015 ms（约 511 KB/s，含固定 1 ms 响应 sleep）→ 去 sleep 后 524 ms → 8-bit 231 ms → HS 207 ms → **ADMA2 93 ms**（约 11 MB/s） | 93 ms，约 11 MB/s |
| eMMC 2 MiB 连续多块读 | PIO 231 ms（约 8.9 MB/s）→ **ADMA2 45–46 ms（约 44.5–45.5 MB/s）** | 8-bit HS 50 MHz 下约 45 MB/s（线速约 91%） |
| NVMe 64 MiB 读 | 64 KiB 请求约 40 ms（约 1.6 GB/s）；512 KiB 请求 27–29 ms（**约 2.3–2.4 GB/s**） | cached 512 KiB bounce，按 MDTS 截断 |
| PCA9555 写+读延迟 | 231 µs/次（100 µs 状态 sleep）→ **约 135 µs/次** | 1000 次读基准 |
| Ethernet UDP TX | 约 237 Mbps | **约 315 Mbps**，包数一致 |
| Ethernet UDP RX | 约 190 Mbps 且突发丢包；10 ms 轮询 + 16 项 ring | **约 645 Mbps**，3 秒 172,761 包，`bad=0`，驱动 `dropped=0 rxe=0` |
| Ethernet TCP RX | 约 194–249 Mbps，偶发 IP 长度错误 | **约 304 Mbps**，115,143,000 字节逐字节一致，`bad=0` |
| Ethernet TCP TX | 约 141 Mbps | **约 143 Mbps** |
| GPU cube / 显示 | `graph_blt_fit` 重绘约 51 ms，约 14–15 fps，单缓冲扫描撕裂 | **60 fps** 客户端（提交 <0.1 ms；GPU 内核 640×480 0.12 ms；direct present 重绘约 0.08–0.2 ms），59–60 fps vblank 同步双缓冲翻页（拷贝约 1.3–1.9 ms），无撕裂 |
| portablegl GPU 示例 | 单遍 256 线程块内核：cube 约 120 fps，teapot 约 80 fps，3ddemo 约 268 fps，matrix 约 40 fps | **cube 约 760 fps、teapot 约 445 fps、3ddemo 约 750 fps**（640×480）；**matrix 约 465 fps、Fireworks 约 245 fps**（1920×1080 全屏）；`imgui_demo` 约 155–170 fps，均 `Renderer: GPU` |

网卡路径使用 128 项 TX/RX ring、cached DMA 缓冲 + 按帧 `sys_cache_op(INVAL/CLEAN)`、TX 描述符异步排队、`NETDEV_RX_BATCH_V1`（每 IPC 最多 32 帧）以及约 1 ms 自适应轮询。TX 上限主要来自 netd 逐包 socket/IPC 调度，而不是 GEM DMA。

---

## 7. 当前边界

以下项目明确**不**宣称已实现：

- **GPU / 显示边界**：第三物理 DP 口（DPTX0 / PHY0 / DPU0 DC0，复用 U-Boot 已训练的 DP0 链路）上运行 1920×1080 xwin 桌面（`xserverd` + `misa` WM + `statusbar`/`xlauncher`）和 640×480 `gpucube` 窗口。EwokOS BSP 启动 M1000 GPU MCU 固件、为安装的 MUSA CDM 作业 bundle 建立 MTMMU v4 用户页表，并在 GPU 上渲染 `gpucube` 与 portablegl 几何示例。`/dev/g2d` 使用共享 AArch64 NEON 软件 2D 后端；`bsp_cl` 仍不支持；全屏片段着色器类示例未预编译（未打包、无 CPU 回退）。`/etc/init.rd` 关闭了 `gpucube` 自启，由 `g2dd` 独占单一 M1000 GPU 上下文。其他 DPTX/DPU 输出与 EwokOS 侧 DP 链路训练/热插拔尚未实现。当前 GPU 路径是预编译的按内核作业 bundle，不是通用 MUSA 驱动/编译器或任意 GLES2 GPU 卸载。
- **NPU / 音频**：双核 NPU 与音频通路尚未在此移植中实现。
- **持久存储**：eMMC 与 NVMe 仅做只读验证；未格式化、未写入、未改分区、无持久 rootfs。`initramfs.img` 即 rootfs（`rootfs = self`）。现有 NVMe 分区只读访问过。
- **Ethernet eth1**：第二路 GEM 寄存器存在，但引导固件未初始化其时钟/引脚，MDIO PHY 无响应；只注册 gem0。
- **USB 设备**：PCIe3 xHCI 已初始化且命令环/事件环 DMA 正常（`No-Op code=1`），但验证期间未接 USB 设备（`connected=0`）。bulk/MSC/BT 为 stub；HID 路径待真实设备验证。
- **原生 SoC USB（usb0–usb3）**：U-Boot 控制 DTB 标为 disabled；访问其寄存器会让板子挂死，未实现。
- **I2C6 / I2C11**：AIMODULE 参考载板上无响应设备；I2C7 PCA9555 与 I2C5 RT5672 已做 probe/读取验证。
- **QSPI**：只读驱动；为避免损坏固件，刻意不暴露 erase/write。
- **GPIO**：只在 U-Boot DTB 标为 GPIO 的 pin 6 / pin 93 上做电平匹配的输出与恢复验证；未知载板走线不驱动。

---

## 参考

- 板级细节与驱动概览：`hardwares/mthreads/mtt.e300/README.md`
- M1000 平台头与 BSP：
  `hardwares/mthreads/mtt.e300/include/mtt_e300_platform.h`、
  `hardwares/mthreads/mtt.e300/kernel/`、
  `hardwares/mthreads/mtt.e300/system/libs/bsp/`
