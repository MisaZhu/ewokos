# DGX Spark (GB10) 手把手：构建、安装、回归验证与性能基线

> 语言: [English](dgx-spark-step-by-step.md) | **中文**

板：NVIDIA DGX Spark（GB10 Grace Blackwell，20 核 Arm v9.2 + Blackwell GPU，
128 GiB 统一 LPDDR5x），EwokOS。  
流程：**构建 → 打包 EFI bundle → 安装到启动介质 → 引导 → 取回日志并回归检查 → 记录性能基线**。

- 机器目录：`hardwares/nvidia/dgx.spark`。
- 启动方式：ACPI-only UEFI；`rootfs = self`（160 MiB ext3 RAMFS）；`init.ramfs.rd` 只保留启动关键路径，显示/网络/存储/蓝牙/热管理与回归测试由后台 `/etc/init.ramfs.bg.rd` 启动；
  SBSA 硬件看门狗在失败或生命周期结束时通过固件/PSCI 复位板卡。
- 所有路径均相对仓库根目录；GB10 无外露串口，控制台在 HDMI/GOP 帧缓冲镜像。

---

## 1. 前置条件

| 项 | 要求 |
|---|---|
| 交叉工具链 | 提供 `aarch64-none-elf-gcc` / `aarch64-none-elf-ld` / binutils |
| 打包工具 | Python 3、e2fsprogs（`mke2fs`、`e2cp`）、`openssl` |
| GPU 守护依赖 | OpenRM 580 源码树（通过 `NVSRC=...` 指定）；`gpu/nv-kernel-aarch64.o` 已在仓库内 |
| GB10 GSP 固件 | `gsp_ga10x.bin`（NVIDIA 专有，不入库）；通过 `GSP_FW=...` 指定或放入 `firmware/` |
| WiFi 凭据 | 仓库内 `system/drivers/wlan/network.json` 为空模板；本地准备含真实 SSID/口令的 json，通过 `WLAN_CFG=...` 传入 |
| 设备 | 带 FAT32 ESP 的启动介质（`<esp>`），可在构建/恢复环境中挂载；开发镜像未签名，启用 Secure Boot 验证时须先用平台密钥签名 |
| 守卫 | 保留恢复引导路径（UEFI Shell 或可移动启动介质）；在目标启动介质上安装 EwokOS 引导项 |

---

## 2. 构建

使用板级分层入口 `build.sh`（等价于直接 `make -C ...`）：

```sh
cd hardwares/nvidia/dgx.spark

./build.sh kernel                         # kernel/kernel.bin（SMP，20 核）
./build.sh kernel SMP=no                  # kernel/kernel_up.bin（UP）
./build.sh system all \
    NVSRC=<openrm580-tree> \
    WLAN_CFG=<network.json>               # 分层 basic→network→gui→x→apps→gpu→final
./build.sh projects                       # opengl/vulkan/imgui/opencl/llm/kllm
./build.sh kudacc                         # 宿主原生设备编译器
./build.sh tools                          # tools/glsl2cu 转换器
./build.sh dist GSP_FW=<gsp_ga10x.bin>
```

产物与配置：

- 内核：`kernel/kernel.bin` / `kernel/kernel_up.bin`；
  `LOAD_ADDRESS=0x80080000`、`PAGE_SIZE=16k`、`ARCH=aarch64`、`SMP=yes|no`，
  `__entry` 固定为镜像首字节。
- 用户态 SDK：`system/build_aarch64/dgx.spark/`（共享库、头文件、`rootfs/`）。
- 板级 final 暂存：`hardwares/nvidia/dgx.spark/system/build_aarch64/`，
  由 `final` 目标生成并做权限规范化，供 `efi/Makefile` 打包。
- 启动包：`efi/dist/EFI/ewokos/{BOOTAA64.EFI,KERNEL.BIN,ROOTFS.IMG}`；
  `ROOTFS.IMG` 默认 160 MiB（可用 `INITRAMFS_MB=...` 覆盖）。
- `build.sh` 支持 `kernel|system|projects|kudacc|tools|gpu|all|dist|clean`，
  额外 `make` 变量（如 `NVSRC=...`、`WLAN_CFG=...`、`GSP_FW=...`）原样透传。
  仓库预置 `projects/kuda/cubin/ops.dgx.cubin` 与 `projects/kllm/kllm_ops.dgx.cubin`
  （由原生 `kudacc` `dgx.spark` 目标生成），安装为 `/models/{ops,kllm_ops}.cubin`。

---

## 3. 安装与从启动介质引导

安装只写 `<esp>/EFI/ewokos/`，不改其他引导项或数据分区（`.new` 后原子 rename；
`SPARK.LOG`/`LOADER.LOG` 首次预分配、升级不截断）：

```sh
sudo hardwares/nvidia/dgx.spark/tools/install-esp.sh <esp>   # 已挂载的 ESP
```

启动选择（任选其一）：

- UEFI Shell：`fs0:\EFI\ewokos\BOOTAA64.EFI`
- 或为 `\EFI\ewokos\BOOTAA64.EFI` 添加固件引导项（例如
  `efibootmgr -c -d <disk> -p 1 -L "EwokOS Debug" -l "\\EFI\\ewokos\\BOOTAA64.EFI"`）。

看门狗与回退：

- loader 启动阶段 120 s UEFI watchdog；内核 `.init` 武装 SBSA GWDT 120 s。
- `boot-watchdog` 在 `/dev/tty0` + `/bin/session` 就绪后接管喂狗
  （30 s 超时、10 s 喂狗、profile 配置 3600 s 生命周期）。
- 任何阶段失败或生命周期到期都会通过固件/PSCI 复位回固件默认引导路径。
- 恢复/回退：profile 失败落到 `/dev/tty0` 救援 shell；保留 UEFI Shell 或可移动
  恢复启动介质，升级后复查引导项，卸载删除 `<esp>/EFI/ewokos` 即可。

---

## 4. 回归验证

在恢复环境中挂载 ESP 后取回日志：

```sh
mkdir -p hardwares/nvidia/dgx.spark/build
python3 hardwares/nvidia/dgx.spark/tools/read-log.py \
    <esp>/EFI/ewokos/SPARK.LOG > hardwares/nvidia/dgx.spark/build/SPARK.txt
python3 hardwares/nvidia/dgx.spark/tools/check-boot-log.py \
    hardwares/nvidia/dgx.spark/build/SPARK.txt
```

预期（2026-12-27 GB10 真机启动；2026-12-28 重命名辅助程序后的重建镜像尚待重新跑 57/57 检查）：

```text
hardwares/nvidia/dgx.spark/build/SPARK.txt: PASS (57/57 checks)
```

覆盖的关键路径（均写入 `SPARK.LOG` 并由检查脚本校验）：

- 启动/平台：20 核 SMP、`kernel: start cores ... 0..19`、ACPI/GICv3、
  通过 FADT 指针复制 DSDT 并解析平台设备资源（`NVDA2014` HDA、
  `NVDA8000`/`NVDA8001` xHCI、`NVDA8800` 热管理、`_CPC` CPPC 基址）、
  `init: starting rescue shell`、`watchdog: boot_ms=`、
  `watchdog: boot ready ... lifetime=3600s`。
- 存储：`pciprobe: 13 function(s)`、`ext4probe`、`hostchk`、`fatchk`、`nvmesmart`。
- 网络/时钟：`netchk: done wlan=1 ip=1 ping=1 remote_tcp=1 local_tcp=1`（DHCP、
  ICMP、TCP、DNS、HTTP 200、本地 `sshd` banner）、`timechk: synced epoch=`。
- 蓝牙/USB：`btusbd: acpi NVDA8000:5 ...` / `btusbd: connected port3` /
  `btusbd: ready 13d3:3630 chip=0x00007925`、`btchk: state powered=1 ready=1`、扫描设备数；
  外部 xHCI 主机由 ACPI `NVDA8000`/`NVDA8001` 动态发现（USB0–4），
  `dgx usb: ready hcs=5 ports=10`，共享 `usbhostd` 注册 `/dev/usb0`；
  内部蓝牙控制器按 ACPI 身份保留并自动选择已连接的 root port。
- GPU/计算/图形：`gputest: info/copy/fill/rectcopy/compute`、
  `pgltest: clear/program/draw`、`fsbench` 全块尺寸 `rc=0`、
  `clprobe: ... ok=1`、`g2dcheck: blt_phy/scale`、`[gpud] gpuinit OK`、`GSP-RM adapter fully initialized`。
- 平台服务：`cpufreq`/`freqchk`（2808 MHz）、`cpufreqd` 自检 + 热保护、
  `memchk`、`nvbench`（32 MiB 顺序 + 4 KiB NVMe 读基准）、`randchk`、`zerchk`、
  `wdtchk`、`kmsgchk`、`powerchk`、`tempchk`。
- 音频：`hdad: ready gcap=` / `hdad: started`、`hdad: caps pcm=000e07f0 fmt=00000005 wcap=000062b1`、
  `hdachk: done ok=1` 与 `hdachk: formats=15/15`（`/dev/sound0` PCM 参数/准备/写入/
  LPIB 推进，覆盖 10 组 codec 支持配置——16/20/24-bit、1/2/8 声道、
  24/32/44.1/48/88.2/96/176.4 kHz——以及 32-bit/8-bit/8 kHz/192 kHz/9 声道
  被 codec 能力拒绝 `hw=-1`）、`hdaprobe` 保留运行流的 codec/DMA 检查；
  实时 SSH 下标准 `wavplayer` 播放 16-bit mono 44.1 kHz、16-bit stereo 24/32 kHz、
  20/24-bit stereo 48 kHz、24-bit stereo 88.2/96/176.4 kHz 与 8 声道
  16-bit 48 kHz WAV（`hdaprobe` 运行后）均返回 0。

失败判据：检查脚本报告任一缺失 marker 或命中禁止项（`init: switchroot failed`、
`init: /sbin/sessiond [failed]!`、`kernel panic`、`FATAL`）即失败；看门狗复位后
读取最新 active `SPARK.LOG` 槽与 `LOADER.LOG` 定位，不盲目重跑。详细排障见
`hardwares/nvidia/dgx.spark/docs/debug-notes.zh.md`。

---

## 5. 性能基线（真机实测）

实测条件：DGX Spark（GB10，`NVIDIA_DGX_Spark`，DMI BIOS `5.36_0ACUM018`），
20 核 SMP、`PAGE_SIZE=16k`、160 MiB ext3 RAMFS、GSP-RM `580.126.09`、
后台负载为默认回归 profile；数据取自 2026-12-26–28 真机启动的
`SPARK.LOG`（`memchk` / `fsbench` / `gputest` / `g2dcheck` / `netchk`），
包含 ACPI 资源发现改动后的 USB `hcs=5/ports=10` 与 2026-12-28 KLLM 解码实测。

### 5.1 启动与内存

| 指标 | 实测值 |
|---|---|
| 复位到救援控制台/看门狗就绪（`watchdog: boot_ms`） | ~11.7 s（多次实测 11686–12097 ms；后台 profile + 50 ms 看门狗轮询，此前 15.8 s） |
| 总可用物理内存（`memchk: usable`） | 137404809216 B（127.97 GiB） |
| 空闲页（`free` / `kfree` / `free_1k`） | 130354970624 B（121.40 GiB）/ 568560 B / 0 |
| 共享内存（`shared`） | 18104320 B（17.3 MiB） |
| DMA 占用（`dma_used`） | 11878400 B（11.3 MiB，含 2 MiB xHCI DMA 池） |
| 可分配堆（`allocable_ram`） | 133023596544 B（123.89 GiB） |
| 内核核心占用（`kernel_ram`） | 107986944 B（103.0 MiB） |
| 页大小 / 核数 / max_task | 16384 B / 20 / 512 |
| 外部 USB 主机接入（`usbhostd`） | 后台 profile 从 ACPI `NVDA8000`/`NVDA8001` 发现 5 个 xHCI 控制器 / 10 个 root port（USB0–4，`dgx usb: ready hcs=5 ports=10`，2 MiB xHCI DMA 池）；HID/hub/MSC 类路径已就绪，无外接设备 |

### 5.2 CPU、GPU 与图形

| 指标 | 实测值 |
|---|---|
| CPU 频率锁定（`cpufreq max`） | 10 个核心寄存器块 desired=108 → 2808 MHz（低档 338 MHz） |
| GPU GSP-RM / VBIOS | GSP `580.126.09`，VBIOS `9a.0b.1e.00.00`，GPU 温度 ~50 °C |
| `pgltest` | clear `ret=0 match=4096/4096`；program `handle=0`；draw `ret=0 center=0xffffffff` |
| `gputest compute` | `match=1024/1024 out0=0x40000000`；copy/fill `4096/4096`；rectcopy `512/512` |
| `clprobe`（bsp_cl 计算代理） | `prog=0 dispatch=0 match=1024/1024 ok=1` |
| `g2dcheck` | blt_phy/clean `4096/4096`；GPU scale `corners=4/4 pixels=4096/4096` |
| GPU 系统内存池 | 3.75 GiB 连续池（`0x400000000`，4 KiB SMMU 页）+ free-list 复用；回归日志无 `pool exhausted` |
| LLM / KLLM（GB10 GPU） | `llmchk: selftest: 124 passed, 0 failed`（`DGX Spark (GB10, sm_121)`）；`kllmchk: f32 gemv max_diff=0.000e+00 PASS`（`kuda sm_121 x 48 SMs`），通过 `/tmp/llmchk.done` 串行执行 |
| KLLM NVFP4 解码（`llama1b_nvfp4.gguf`，16 层、embd 2048、ff 8192、vocab 256、greedy、prompt `hello`、`--quiet --raw --tokens 16`、`KLLM_WARMUP=2`） | 优化前 3.94 ms/token（8 tokens 时 254.07 tok/s；此前 16 tokens 约 4.0–4.3 ms/token）；确认路径后 **3.16 ms/token（316.56 tok/s）**；`prefill 5 tokens` 6.2 ms（基线 5.6–6.0 ms，未提升） |
| KUDACC DGX 目标 | 原生 `kudacc-nv --arch sm_121a` 后端（不依赖宿主 `nvcc`）：96 kernel 的 ops cubin 与 123 kernel 的 `kllm_ops.dgx.cubin`（1 个注册 decline）均由共享 `cubin_parse` 解析通过；u4/s4 IMMA 展开为两条 u8/s8；仅实验性 `tiled_gemm`/`wmma_gemm`/`tf32rate_gemm` 与 opt-in `q4k_gemvc8r2` 作为 ops ledger decline |
| HDA PCM（`hdachk`） | 15/15 配置：接受 16/48k/2、16/44.1k/1、20/48k/2、24/48k/2、24/96k/2、16/24k/2、16/32k/2、24/88.2k/2、24/176.4k/2、16/48k/8；经 codec 能力拒绝 32/48k/2、8/8k/1、16/8k/1、16ch9/48k、16/192k/2 |
| `fsbench` 全屏计算 1024×768（best/worst 块尺寸） | `4x32`: 4110–4209 us = 186–191 MP/s；`16x16`/`8x32`: 4221–4224 us = 186 MP/s；`1x512`: 6789 us = 115 MP/s |
| GPU 守护启动（`gpud: init_took_ms`） | ≈6.0–6.5 s（5960–6477 ms，移除固件 FNV 哈希与调试转储后）；后台 profile 首位启动后 `pgltest` 等待从约 67 次降到约 39 次 100 ms 轮询 |
| Vulkan / OpenCL 运行时（此前同镜像验证） | `vkinfo`/`vktest` 90/90 API checks；`cltest` 225/225；`tuner`/`vktuner` 320×180 GPU 渲染 |

### 5.3 网络、存储与热

| 指标 | 实测值 |
|---|---|
| WiFi | MT7925：双频扫描表 64 项（实测 46 个 AP，优先 5 GHz `ch=40 bw=2`）、WPA2 连接、DHCP、网关 ICMP RTT 多次 93–310 ms、TCP、DNS、HTTP 200；实时 SSH `scp` 4 MiB 字节一致：下载约 1.3 MiB/s，上传 0.15–0.82 MiB/s；安静窗口 2 MiB 实测 1.00/0.61 MiB/s（端到端 SSH 路径吞吐，并非 WiFi 空口速率上限） |
| NVMe | SAMSUNG MZALC4T0HBL1-00B07（4 TB），SMART temp 51 °C，`pct_used=0`，`media_err=0`，`power_hours≈204` |
| NVMe 读吞吐（`nvbench`，20 s 静默窗口） | 32 MiB 顺序 1339–1581 MiB/s（39–46 us/64 KiB）；4 KiB 读 396–451 MiB/s（8–9 us）——64 KiB PRP-list 批处理优化前 A/B 为 676 / 358 MiB/s |
| 文件系统路径 | FAT32 ESP 读写（`fatchk`）、ext4 只读挂载（`ext4probe`/`hostchk`，写被拒绝） |
| 温度 | 7 个 ACPI 温区 52–56 °C；WLAN 52 °C；RM GPU 50 °C；`cpufreqd` 保护阈值 90 °C/80 °C |
| 说明 | NVMe 吞吐由 `nvbench 20` 在 20 s 静默窗口测量；WiFi `scp` 由主机侧实时 SSH 脚本测量（不在默认回归 profile 内），反映端到端 SSH 路径吞吐而非 MT7925 空口上限；NVMe 128 KiB 块大小 A/B 为中性（86 µs/128 KiB vs 39–46 µs/64 KiB），已回退保持 64 KiB |

### 5.4 已知未测项 / 阻塞项

- RTL8127 有线网卡：根端口 `0007:00:00.0` 处于 `2.5GT/s x1`、`DLActive-`、
  `PresDet-`、`CommClk-` 且 `SltCap PwrCtrl-`，无端点枚举，ACPI 未提供 RP0
  电源/复位方法；属于固件/硬件电源与时钟状态而非 EwokOS 驱动缺口，仍需物理
  断电重启（或固件开启时钟）后再测 `rtl8127probe`/`ethd`。
- ConnectX-7（`15b3:1021` ×4）：可枚举但 link-down，无驱动。
- 显示模式设置（DCE/DRM modeset）：无头板、无物理显示接口，未实现/未验证。
- 外部 USB 主机：共享 `usbhostd` 从 ACPI 枚举 xHCI 平台设备
  （`NVDA8000`/`NVDA8001`，USB0–4），通过 polled xHCI 驱动
  （`bsp_usb.c` + `xhci.c`）接入；5 个控制器 / 10 个 root port 注册成功且
  `/dev/usb0` 就绪；内部 `NVDA8000` UID 5 控制器由 `btusbd` 从 ACPI 发现并
  自动选择已连接的 root port。HID/hub 与 bulk-only MSC 传输（事务式
  bulk IN/OUT、SCSI CBW/CSW、`usbfat32fsd` 自动挂载按需挂载点 `/mnt/udisk0`
  + 挂载表 busy 检查）已实现并打包，但无外接设备未做物理验证。
- WiFi 空口速率上限：无同网段对端，无法把纯 WiFi/TCP 吞吐从端到端 SSH 路径中隔离；`scp` 数字不代表空口速率上限。
- HDA 音频：`hdad` 从 ACPI DSDT（`NVDA2014` UID 0，`hdad: acpi base=...`）
  自动发现 MMIO 基址/大小/IRQ，实现 `/dev/sound0` PCM 播放驱动，并查询
  converter 能力
  （`AC_PAR_PCM=0x000e07f0`、`AC_PAR_STREAM=0x5`、widget caps `0x000062b1`（8 声道））：接受 codec 支持的 16/20/24-bit、
  1–8 声道以及 24/32/44.1/48/88.2/96/176.4 kHz 速率，拒绝 8-bit、32-bit 与 8 kHz 等不支持
  配置（`hw=-1`）（64 KiB 环形 BDL，converter 0x08→pin 0x04；`close` 先排空队列）。
  `hdachk` 端到端验证 15 组配置（10 接受 + 5 拒绝）通过，实时 SSH 下标准 `wavplayer`
  播放受支持的 16-bit mono 44.1 kHz、16-bit stereo 24/32 kHz、20/24-bit stereo 48 kHz、
  24-bit stereo 88.2/96/176.4 kHz 与 8 声道 16-bit 48 kHz WAV 返回 0（`hdaprobe` 运行后）；`hdaprobe` 恢复 CORB/RIRB
  并观察运行流。无物理 HDMI/DP 输出端，仍未验证可闻播放。
