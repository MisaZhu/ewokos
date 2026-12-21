# MTT E300 手把手：构建、TFTP 启动、驱动测试与预期结果

> 语言: [English](e300-step-by-step.md) | **中文**

板：MThreads MTT E300（M1000 “长江” SoC），插在 M1000 AIMODULE 参考载板上。
流程：**构建 → 打包内核与 initramfs → 通过 U-Boot TFTP 装载 → 串口登录 →
验证驱动与吞吐**。踩过的坑与诊断方法集中在第 8 章，主流程只写该做什么。

- 机器目录是 `hardwares/mthreads/mtt.e300`。
- 第 5、6 节的数字来自 **2026-12-21/22 真机验证**：M1000 AIMODULE 参考板、
  64 GiB 模组、U-Boot 2025.04、SMP 内核（`make -C kernel SMP=yes`）、
  U-Boot TFTP 启动。
- 当前移植是纯串口控制台，并且从 TFTP initrd 启动（`rootfs = self`）；
  eMMC/NVMe 上还没有持久 rootfs。板级细节见
  `hardwares/mthreads/mtt.e300/README.md`。

---

## 1. 前置条件

| 项 | 要求 |
|---|---|
| 交叉工具链 | 提供 `aarch64-none-elf-gcc` 的 Arm GNU Toolchain（同 8gen3）；用 `which aarch64-none-elf-gcc` 确认 |
| 主机打包工具 | `mke2fs`（ext3）与 `e2cp`（e2fsprogs）；如果通过调试服务操作板子还需要 `python3` |
| 目标板 | MTT E300 模组接 M1000 AIMODULE 参考载板，已上电并接好串口与千兆网口 |
| 串口 / 调试主机 | 树莓派调试主机（`raspi-mcp`，`192.168.8.1`）：CP2102N 串口 `/dev/ttyUSB0`，115200 8N1；`board-pxe-mcp` 服务在 TCP 8899；TFTP 根目录 `/home/tony/board-pxe-mcp/pxe/tftp/` |
| TFTP 文件 | 构建出的 `kernel.bin`、`initramfs.img`，以及 M1000 BSP 的板级 DTB `m1000-aimodule.dtb` |
| 复位 / 安全约束 | 通过调试主机复位目标（`hw_reset {"via":"gpio"}`，Pi GPIO BCM19）；不要用 U-Boot 的 `reset` 命令，不要执行 `saveenv`。stock NVMe/eMMC 内容只作只读测试，禁止写入。 |

调试主机服务是逐行 JSON-RPC。最小调用脚本 `/tmp/mcpq.py` 见
`hardwares/mthreads/mtt.e300/README.md` 的 “MCP debug workflow” 一节；
下文以 `python3 /tmp/mcpq.py <tool> <json-args>` 调用。本地使用时先建隧道：
`ssh -N -L 127.0.0.1:18899:127.0.0.1:8899 raspi-mcp`。

---

## 2. 构建

所有构建都在机器目录内执行。

```bash
cd hardwares/mthreads/mtt.e300

make -C kernel SMP=yes    # 12 核 PSCI 内核 -> kernel/kernel.bin
make -C system            # 用户态 -> system/build_aarch64/
make -C boot              # -> boot/kernel.bin + boot/initramfs.img（16 MiB ext3）
```

- 不带 `SMP=yes` 的 `make -C kernel` 构建单核内核
  `kernel/kernel_up.bin`。`boot` 默认取 `../kernel/kernel.bin`；要打包 UP
  内核请用 `make -C boot KERNEL_VARIANT=_up`。
- `make -C system` 构建共享 `system/basic`、本机 `libbsp`（eMMC、NVMe、
  GEM 网卡、风扇、I2C/PCA9555、QSPI、GPIO、xHCI/USB）、`uartd`、`net`、
  `fand`、`usbhostd`、`hid_keybd`、`hid_moused`，以及共享网络栈
  （`libsocket` + `netd`），最后编入 `hwprobe` 和 `nettest`。
- `make -C boot` 只校验并打包已构建产物，不会重编内核或用户态。

### 2.1 TFTP 前检查产物

```bash
ls -l kernel/kernel.bin boot/kernel.bin boot/initramfs.img
cmp kernel/kernel.bin boot/kernel.bin
debugfs -R 'ls -l /' boot/initramfs.img
debugfs -R 'ls -l /bin' boot/initramfs.img
debugfs -R 'ls -l /drivers' boot/initramfs.img
```

预期：`boot/kernel.bin` 与 `kernel/kernel.bin` 完全一致；`initramfs.img`
是 16 MiB ext3 镜像，含 `/bin/hwprobe`、`/bin/nettest`、`/bin/ipcserv`、
`/drivers/e300/{uartd,net,usbhostd,hid_keybd,hid_moused}`、
`/drivers/netd`、`/drivers/fand`，以及 `/etc/kernel/kernel.conf` 中的
`rootfs = self`。

---

## 3. U-Boot TFTP 部署

把启动包拷到树莓派 TFTP 根目录，DTB 也要放在同一目录。

```bash
scp boot/kernel.bin boot/initramfs.img raspi-mcp:/home/tony/board-pxe-mcp/pxe/tftp/
# m1000-aimodule.dtb 也必须存在于该目录
```

调试 Pi 的 `eth0` 在 `192.168.8.1` 提供 TFTP；该 U-Boot 有
`tftpboot`/`bootp`/`ping`，但没有 `pxe`、`sysboot`、`wget` 或 `dhcp`。
把载板的 `gem0` 网口（`ethernet@734000`）接到 Pi。U-Boot 已配置好静态
`ipaddr=192.168.8.10`、`serverip=192.168.8.1` 以及
`tftpblocksize=1468` / `tftpwindowsize=1`（默认 512 字节块慢到不可用）。

### 3.1 进入 U-Boot 提示符

```bash
python3 /tmp/mcpq.py hw_status '{}'
python3 /tmp/mcpq.py hw_reset '{"via":"gpio"}'
# 轮询串口缓存，一旦出现
# "Press <SPACE> key to stop autoboot in  2s" 立即发送空格：
python3 /tmp/mcpq.py serial_control '{"action":"write","text":" ","eol":"none"}'
python3 /tmp/mcpq.py serial_log '{"action":"read","lines":50}'
```

串口日志约每 40 ms 轮询一次；autoboot 停止窗口只有 2 秒。终止条件要同时
识别成功标记 `U-Boot>` 和终态失败标记（`Starting kernel`、`Kernel panic`、
`Bad Linux ARM64 Image magic!`、`TFTP error` 等）。不要用 U-Boot 的
`reset` 命令：它会让这块板挂住，只能再走 GPIO 复位。

### 3.2 装载并启动

在 `U-Boot>` 提示符下：

```text
tftpboot ${dtbaddr} m1000-aimodule.dtb
tftpboot ${kerneladdr} kernel.bin
tftpboot ${initrdaddr} initramfs.img
booti ${kerneladdr} ${initrdaddr}:${filesize} ${dtbaddr}
```

U-Boot 地址与行为预期：

| 变量 | 值 | 说明 |
|---|---|---|
| `${dtbaddr}` | `0x810100000` | `booti` 前 U-Boot 可能把 DTB 迁移到高地址（实测 `0x17bebbe000`）；内核从 `x0` 拿到迁移后的地址并在早期启动时拷贝 |
| `${kerneladdr}` | `0x810200000` | 内核 Image 头为 `text_offset = 0` 且 flags BIT(3)，U-Boot 将其留在该地址（不搬移到 DRAM 基址） |
| `${initrdaddr}` | `0x818200000` | 始终用 `${initrdaddr}`，不要写死模板默认的 `0x812200000` |
| `${filesize}` | initramfs 大小 | 最后一次 `tftpboot` 后，U-Boot 把 initramfs 字节数传给 `booti` |

initramfs 通过 DTB `/chosen/linux,initrd-start/end` 传给内核，作为启动
ext3 rootfs 挂载。

---

## 4. 启动测试

### 4.1 预期串口输出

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

`I/TC: Secondary CPU ...` 是 PSCI `CPU_ON` 唤醒从核时 OP-TEE 的正常打印。
MAC、PHY ID 和 DHCP 租约随板卡/网络而变。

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

在调试 Pi 上验证连通性：

```bash
ping -c 2 192.168.8.10
```

---

## 5. 驱动测试与预期结果

以下命令均在串口 shell 中执行，除非注明是主机侧。板上的 `hwprobe` 各模式
互相独立，逐个运行即可。

| 命令 | 检查项 | 预期关键输出（2026-12-21/22 板端实测） |
|---|---|---|
| `hwprobe` | GEM 寄存器、Cadence eMMC 初始化与扇区 0 读取、PCIe1/PCIe3 ECAM 扫描、NVMe identify 与 LBA 读取 | `EMMC init=0 sectors=122159104 stage=12 int=c0ff8080 err=0000`、`EMMC read0 rc=512`；`NVME init=0`、`Lexar SSD NQ7A1 1TB`、`nsze=2000409264`、`bs=512`、LBA1 `EFI PART`、LBA802 ext magic `53ef` |
| `hwprobe bench` | eMMC PIO/ADMA 读带宽、NVMe 64 KiB / 512 KiB 读带宽 | `BENCH emmc init=0 bus=8 hs=1 adma=1`；1 MiB 单扇区 `ms=93`（约 11 MB/s）；2 MiB 连续多块 `ms=45..46`（约 45 MB/s）；NVMe 64 KiB `ms≈40`（约 1.6 GB/s）、512 KiB `ms≈27..29`（约 2.3–2.4 GB/s） |
| `hwprobe i2cprobe` | M1000 I2C host、i2c7 的 PCA9555、i2c5 的 RT5672、不存在总线/器件 | i2c7 `probe=0`，PCA9555 寄存器 `ff ff ff ff 00 00 fb ff`，写回相同配置再读回一致，1000 次读约 135 µs/次；i2c5 RT5672 `probe=0`；i2c6/i2c11 与不存在的 0x50 probe 非 0 |
| `hwprobe ethprobe` | GEM0/GEM1 寄存器与 MDIO PHY 探测 | gem0 报 MAC `ac:86:d1:10:0e:36` 且有 PHY；gem1 报 MAC `ac:86:d1:10:0e:37` 但该载板上 PHY 无响应 |
| `hwprobe qspitest` | `mt-qspi` NOR flash JEDEC ID 与读路径 | `QSPI bsp init=0 idrc=0 id=85 20 19`；`0x6a0000` 起字节与 U-Boot 参照一致（`aa 55 bb 2a 14 00 f6 00 ...`），包括 13 字节非对齐尾段 |
| `hwprobe gpioprobe` | pin 6 / pin 93 上电平匹配的输出→输入→恢复安全测试 | `GPIO pin6 in=1 out-same=1 restored=1`；pin93 相同 |
| `hwprobe usbprobe` | PCIe3 Renesas xHCI 能力与端口状态 | `XHCI id=1912:0014`、`ver=0100`、`ports=8 slots=32`、`ac64=1 csz=1`，未接设备时所有端口 `ccs=0` |
| `devcmd /dev/fan speed 30` | PWM 风扇占空比控制 | `fan=30% period=10000ns raw_duty=0xb3(179/256) enabled=1`；0% → `raw=0xff`，100% → `raw=0x00`（载板 PWM 反相） |
| `nettest ...` | UDP/TCP 吞吐与负载完整性 | 见 5.1 |

### 5.1 网络基准

板子自动通过 DHCP 获得 `192.168.8.10/24`；Pi 调试主机是 `192.168.8.1`。
所有负载测试使用字节 `0x5a` 并校验零损坏。先在 Pi 上起好对应端口的
`0x5a` UDP/TCP sink 或 source，再从板端发起。

板端命令：

```text
nettest udp-tx 192.168.8.1 5001 3 1400
nettest udp-rx 6001 3
nettest tcp-tx 192.168.8.1 5002 3 1400
nettest tcp-rx 6002 3
```

主机侧准备：

- `udp-tx`：Pi 在 5001 端口起 UDP sink 至少 4 秒，和板端 `pkts` 对账。
- `udp-rx`：Pi 向 `192.168.8.10:6001` 以线速发送 `0x5a` 负载 3 秒（高速
  突发数字用 C 发送器测得）。
- `tcp-tx`：Pi 在 5002 端口起 TCP server 读到 EOF；核对字节数完全一致且
  负载正确。
- `tcp-rx`：Pi TCP client 连接 `192.168.8.10:6002` 发送 `0x5a`；板端打印
  接收字节数且 `bad=0`。

板端预期输出（实测）：

```text
NETTEST udp-tx bytes=88873400 pkts=63481 errs=0 ms=3000 kbps=315000
NETTEST udp-rx bytes=... pkts=172761 bad=0 ... ms=3000 kbps=645000
NETTEST tcp-tx bytes=... errs=0 ms=3000 kbps=143000
NETTEST tcp-rx bytes=115143000 bad=0 ms=... kbps=304000
```

UDP TX 时 Pi sink 收到的包数与板端完全一致（315 Mbps 那轮
84,380/84,380 包，零丢包）。UDP RX 时驱动统计 `dropped=0 rxe=0`；主机
超速突发下的剩余丢包发生在 netd socket 队列，而不是 GEM 驱动。具体 kbps
随主机负载波动。

---

## 6. 实测性能汇总

| 路径 | 优化前 | 最终（本基线） |
|---|---|---|
| eMMC 1 MiB 单扇区读 | 4015 ms（约 511 KB/s，含固定 1 ms 响应 sleep）→ 去 sleep 后 524 ms → 8-bit 231 ms → HS 207 ms → **ADMA2 93 ms**（约 11 MB/s） | 93 ms，约 11 MB/s |
| eMMC 2 MiB 连续多块读 | PIO 231 ms（约 8.9 MB/s）→ **ADMA2 45–46 ms（约 44.5–45.5 MB/s）** | 8-bit HS 50 MHz 下约 45 MB/s（线速 50 MB/s 的约 91%） |
| NVMe 64 MiB 读 | 64 KiB 请求约 40 ms（约 1.6 GB/s）；512 KiB 请求 27–29 ms（**约 2.3–2.4 GB/s**） | cached 512 KiB bounce，按 MDTS 截断 |
| PCA9555 写+读延迟 | 231 µs/次（100 µs 状态轮询 sleep）→ **约 135 µs/次**（短自旋 + 10 µs） | 1000 次读基准 |
| Ethernet UDP TX | 约 237 Mbps | **约 315 Mbps**，Pi sink 收齐包数 |
| Ethernet UDP RX | 约 190 Mbps 且突发丢包；10 ms 轮询 + 16 项 ring | **约 645 Mbps**，3 秒 172,761 包，`bad=0`，驱动 `dropped=0 rxe=0` |
| Ethernet TCP RX | 约 194–249 Mbps，偶发 IP 长度错误 | **约 304 Mbps**，115,143,000 字节逐字节一致，`bad=0` |
| Ethernet TCP TX | 约 141 Mbps | **约 143 Mbps** |

网卡优化：128 项 TX/RX ring、cached DMA 缓冲 + 按帧
`sys_cache_op(INVAL/CLEAN)`、TX 描述符异步排队、`NETDEV_RX_BATCH_V1`
（每 IPC 最多 32 帧）以及约 1 ms 自适应轮询。当前 TX 上限主要来自 netd
逐包 socket/IPC 调度，而不是 GEM DMA。

---

## 7. 当前边界

以下项目明确**不**宣称已实现：

- **GPU / DPU / 显示**：MUSA GPU 内核驱动与显示 DRM/安全固件闭源；U-Boot
  自带的 `m1000_dc_probe` 在同一板卡上返回 `ret=1`。当前仅做安全的
  GPU/DPU 寄存器探查，没有 g2d、计算或帧缓冲输出。
- **NPU / 音频**：双核 NPU 与音频通路尚未在此移植中实现。
- **持久存储**：eMMC 与 NVMe 仅做只读验证；未格式化、未写入、未改分区、
  无持久 rootfs。`initramfs.img` 就是 rootfs（`rootfs = self`）。stock
  NVMe 分区只读访问过。
- **Ethernet eth1**：第二路 GEM 寄存器存在，但 stock U-Boot 未初始化其
  时钟/引脚，MDIO PHY 无响应；只注册 gem0。
- **USB 设备**：PCIe3 xHCI 已初始化且命令环/事件环 DMA 正常
  （`No-Op code=1`），但验证期间未接 USB 设备（`connected=0`）。
  bulk/MSC/BT 为 stub；HID 路径待真实设备验证。
- **原生 SoC USB（usb0–usb3）**：U-Boot 控制 DTB 标为 disabled；读其
  寄存器会让板子挂住，未实现。
- **I2C6 / I2C11**：AIMODULE 参考载板上无响应设备；I2C7 PCA9555 与 I2C5
  RT5672 已做 probe/读取验证。
- **QSPI**：只读驱动；为避免损坏固件，刻意不暴露 erase/write。
- **GPIO**：只在 U-Boot DTB 标为 GPIO 的 pin 6 / pin 93 上做电平匹配的
  输出与恢复验证；未知载板走线不驱动。

---

## 8. 问题排查

### 8.1 构建与打包

- **`boot` 报 `missing ../kernel/kernel.bin`**：`make -C kernel` 生成的是
  `kernel_up.bin`；运行 `make -C kernel SMP=yes`，或
  `make -C boot KERNEL_VARIANT=_up`。
- **`make -C boot` 报缺少 system 产物**：先跑 `make -C system`；`boot` 只
  打包已有产物。
- **缺少 `mke2fs` / `e2cp`**：安装 e2fsprogs（macOS：
  `brew install e2fsprogs`），打包用其 `mke2fs` 和 `e2cp` 创建 16 MiB ext3
  initramfs。
- **开 MMU 后 `.init` 代码挂住**：`-fPIC` 下 `.init` 里默认可见性的全局
  变量可能经高半区 GOT 访问，而物理早期窗口未映射这些高地址。早期启动
  数据必须 hidden 或放固定物理暂存（见 `kernel/bsp/start.c` 与
  `e300_image_header.S`）。

### 8.2 U-Boot、TFTP 与复位

- **`resetting ...` 后板子挂住**：U-Boot `reset` 命令在这块板上会挂起；
  始终用 MCP `hw_reset {"via":"gpio"}`（Pi GPIO BCM19）复位。
- **错过 autoboot 停止窗口**：`Press <SPACE> key to stop autoboot in 2s`
  很短；约每 40 ms 轮询串口，一出现就发不带 EOL 的空格。不停下时 U-Boot
  会走已配置的 TFTP/NVMe 启动。
- **TFTP 极慢**：需要 U-Boot 的 `tftpblocksize=1468`、
  `tftpwindowsize=1`；默认 512 字节块实测约 18.6 KiB/s。
- **`Bad Linux ARM64 Image magic!`**：TFTP 失败或装载了错误文件；检查 Pi
  TFTP 根目录、网线是否接 `gem0`、`kernel.bin` 是否为打包后的 ARM64
  Image。不要 `saveenv`，直接使用现有环境变量。
- **initrd 地址错或 rootfs 损坏**：使用 `${initrdaddr}`（已保存为
  `0x818200000`），不要用模板默认 `0x812200000`，并把最后一次 TFTP 的
  `${filesize}` 传给 `booti`。

### 8.3 设备树与启动内存

- **FDT 解析失败或内存大小不对**：进入内核前 U-Boot 会把 DTB 迁到 64 GiB
  内存顶部附近；内核必须使用 `x0` 传入的地址，不能假设仍在 `${dtbaddr}`。
  模组 DT 的 memory 节点由 U-Boot 按实际 64 GiB 模组修正。
- **只有 1 个核在线**：启动了 UP 镜像，或 U-Boot 装了错误的 `kernel.bin`；
  用 `make -C kernel SMP=yes` 重编并确认 `sysinfo` 显示 12 cores。
- **超过 4 GiB 地址溢出**：所有内存/地址运算必须 64 位安全
  （`RAM_BASE = 0x802000000`）；内核使用 16 KiB 页。

### 8.4 DMA、缓存与 USB 探查

- **映射设备 MMIO 时外部中止 / SError**：不要对设备 BAR 用
  `SYS_MEM_MAP_NOCACHE`，要用 `SYS_MEM_MAP`（device 属性）。PCIe3 xHCI
  BAR 就要求这样映射。
- **偶发 Ethernet IP 长度错误或混帧**：原因是网卡还在写时对整段 cached RX
  区域做 invalidate。每完成一帧，在拷贝前立即对它做
  `sys_cache_op(INVAL)`；TX 则每帧 clean 后再交给 GEM 描述符。
- **网络改动后 DHCP 卡住或失效**：不要在 vdevice 的 read/write/dcntl 回调
  里调用 `ipc_disable`（回调运行在 IPC upcall 上下文，等待 IPC 关闭会
  死锁）。只把它保留在主 `net_loop_step` 路径中。
- **原生 USB SoC 寄存器导致挂死**：U-Boot 控制 DTB 中 `usb0`–`usb3` 均
  disabled 且时钟门控；只支持 PCIe3 Renesas xHCI 控制器。

### 8.5 存储、风扇与 GPIO

- **eMMC 初始化失败或 OCR/CMD2 CRC 错**：Cadence SD4HC PHY 需要 HRS
  legacy 更新序列（`HRS04/HRS05`、`HRS09 ready`，再写
  HRS09/HRS10/HRS16/HRS07）；只直接写最终 HRS 值会得到损坏的识别结果。
  切 HS 模式沿用同一序列，仅 `HRS10=0x30000` 并置 `HC1.HISPD`。
- **eMMC CMD6 SWITCH 不生效**：CMD6 参数里的 access 模式是 `3 << 24`，
  不是 `3 << 26`。
- **读写风扇寄存器触发 SError**：`0x701000` 的 PWM 块只能用 32 位 MMIO
  读改写；8/16 位访问会 fault。占空比反相：
  `raw = round((100 - percent) * 256 / 100)`。
- **GPIO 测试改动了板卡信号**：只对确认是 GPIO 的引脚做电平匹配的输出→
  恢复测试；pin 6/93 已验证安全，其他载板引脚可能接着器件。
- **NVMe/eMMC stock 数据**：bring-up 期间禁止写入或重新分区 stock 设备；
  用只读探查并保留现有 GPT/ext 内容。

---

## 参考

- 板级细节、bring-up 记录、MCP 流程与完整驱动日志：
  `hardwares/mthreads/mtt.e300/README.md`
- 同级移植流程与文档风格：
  `docs/benchmark/q8b-kuda-step-by-step.zh.md`
- M1000 平台头与 BSP：
  `hardwares/mthreads/mtt.e300/include/mtt_e300_platform.h`、
  `hardwares/mthreads/mtt.e300/kernel/`、
  `hardwares/mthreads/mtt.e300/system/libs/bsp/`
