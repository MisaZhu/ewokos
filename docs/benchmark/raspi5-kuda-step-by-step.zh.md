# raspi5 kuda 手把手：构建、SD 卡、启动测试与预期结果

> 语言: [English](raspi5-kuda-step-by-step.md) | **中文**

板：Raspberry Pi 5（BCM2712，4×Cortex-A76 / VideoCore VII **V3D 7.1**），EwokOS。流程：
**构建 → 制作 SD 卡 → 上板启动 → 跑 kuda 自检与 llm 基准 → 对照预期结果**。踩过的坑与诊断方法
集中在第 8 章，主流程只写该做什么。

- 机器目录是 `hardwares/raspi5`（子模块；旧文档里的 `machines/raspi5` 已改名）。
  `system/make.inc` 导出 `HW=raspi5 ARCH=aarch64 ARCH_VER=v8`，多数子 make 会自动带上；
  顶层 `kernel` / `system` / `projects` 调用仍显式传 `HW=raspi5 ARCH=aarch64`。
- Pi 5 由 **Raspberry Pi GPU 固件**（`start4.elf` / `fixup4.dat` / `bootcode.bin` + `config.txt` +
  `bcm2712` 设备树）在 FAT32 分区上引导，随后把我们的内核以 `kernel8.img` 之名加载到 `0x80000`
  （`kernel/config.mk`）。第 3 章据此编写。
- 第 5 章数字来自 **2026-12-16 在运行中的板子上的实测**（代码基线 hardwares `859947b` /
  projects `9ef0cc98`，加上同日 §5.5 的 q6k pad 重排改动），经 SSH `192.168.0.15` 访问；
  **2026-12-17 经 SSH `10.91.8.147` 用最新 kudacc 镜像 + uniform canvas attach-cache 修复复测刷新，
  见 §5.7**（§5.1–5.6 保留 12-16 历史口径）。
  第 3–4 章的 SD 卡 / 串口启动流程依据 wiki 第 14 章
  （[14-raspi-image.zh.md](../wiki/14-raspi-image.zh.md)）与 [tools/makesd.sh](../../tools/makesd.sh)；
  第 5 章所用板子已刷好系统、通过网络访问，故本次未重跑的刷机步骤标注 **【待新卡验证】**。
- GPU 核是 **由自研 `kudacc` 编译的可移植 V3D QPU 镜像（`ops.v3d`）**（wiki 第 31 章），既不是 nvcc
  cubin，也不是板上着色器编译器。`kudacc --target raspi5` 打包 QPU 镜像；同一份 `ops/*.cu` 源码还能
  编出 CPU sim 孪生体（`-DKUDA_SIM`）。

---

## 1. 前置条件

| 项 | 要求 |
|---|---|
| 交叉工具链 | `brew install --cask gcc-aarch64-embedded`（Arm GNU Toolchain，提供 `aarch64-none-elf-*`）；`kernel/platform/aarch64/make.rule` 硬编码该前缀。确认 `which aarch64-none-elf-gcc`，不在 PATH 就把它的 `bin/` 加进去 |
| 主机工具 | `python3`、`clang`/`clang++`（或 `gcc`/`g++`）——`kudacc` 是**主机**工具；机器 `kuda/Makefile` 钉住 `HOST_CC`/`HOST_CXX`，交叉编译器不会漏进去 |
| SD 制作环境 | macOS 可分区 + 格式化 FAT32 bootfs（`tools/makesd.sh`，需 `brew install e2fsprogs` 提供 `mke2fs`）；**ext3 rootfs 必须在 Linux 下写入**（VM/QEMU 或真实 Linux 主机）——macOS 挂不了 ext3 |
| 串口 | 115200 8N1，接 Pi 5 调试 UART（GPIO14/15，排针 8/10）；`ls /dev/cu.usbserial*` 找线。登录 `root`/`root` |
| 网络（可选） | 本次板子跑 `sshd`（12-16 于 `192.168.0.15`，12-17 复测于 `10.91.8.147`）；`scp`/`ssh` 是换 `ops.v3d`、跑 `llm` 的便捷路径，无需串口线 |
| 模型 | 基准模型是 **llama 架构**的合成 GGUF（随机权重，Q4_K/Q6_K 量化），用 `llm --synth` 在板上生成（无需下载）；真实 `*.gguf` 可拷进 rootfs，但加载任何 ≥0.3 GB 之前先看**大分配冻结**坑（8.5） |

---

## 2. 构建

**所有机器侧构建都在 `hardwares/raspi5` 目录内执行**（`final` 的 `FINAL_DIR = build_$(ARCH)`
相对当前目录，在别处调用产物会落错地方，`make sd` 就会打包错误的树）。

```bash
cd hardwares/raspi5

make -C kernel HW=raspi5 ARCH=aarch64     # -> kernel/kernel_2712.img  (BUILD_DIR = .)
make -C system x HW=raspi5 ARCH=aarch64   # 用户态；final 落到 system/build_aarch64/
```

`system` 目标递进：`basic ⊂ network ⊂ gui ⊂ x`（`x` 默认，含桌面与全部驱动）。
**`kuda_vec_add` / `kuda_graph` 只能在 `gui` 阶段链接**——它们需要 `libg2dclient`，由 `gui/libs`
在 `make -C libs/kuda test` 之前刚好装好（`system/Makefile` 的 `gui_sys`）。全新 SDK 上只编 `basic`
是链不出来的。

### 2.1 raspi5 测试栈（ops.v3d / kuda_vec_add / llm）

```bash
# 1) KUDA 核镜像 ops.v3d + sim/bsp 库。IMAGE 规则先编 kudacc（主机），
#    再把 projects/kuda/scripts/ops_all.cu 编成 V3D 镜像。
cd hardwares/raspi5
make -C system/libs/kuda HW=raspi5 ARCH=aarch64
#    -> system/build_aarch64/raspi5/rootfs/lib/kuda/ops.v3d

# 2) 测试程序（kuda_vec_add, kuda_graph）-> rootfs/bin/
make -C system/libs/kuda test HW=raspi5 ARCH=aarch64

# 3) llm：必须按 gguf -> tok -> engine -> bin 顺序（头文件由各 lib 装进 SDK）
cd projects/llm
for d in gguf tok engine; do make -C libs/$d HW=raspi5 ARCH=aarch64; done
make -C bin/llm HW=raspi5 ARCH=aarch64
```

`make -C system x` 已在 `gui_sys` 里跑了 kuda `test` 链接，`final` 又把 `rootfs/*` 拷进
`system/build_aarch64/`，所以完整 `x` 构建后三个产物通常已在 final 树里。若单独构建，确认它们落位：

| 产物 | 生成于 | final 位置 |
|---|---|---|
| `ops.v3d` | `system/build_aarch64/raspi5/rootfs/lib/kuda/ops.v3d` | `system/build_aarch64/lib/kuda/ops.v3d` |
| `kuda_vec_add` | `system/build_aarch64/raspi5/rootfs/bin/kuda_vec_add` | `system/build_aarch64/bin/kuda_vec_add` |
| `kuda_graph` | `system/build_aarch64/raspi5/rootfs/bin/kuda_graph` | `system/build_aarch64/bin/kuda_graph` |
| `llm` | `system/build_aarch64/raspi5/rootfs/bin/llm` | `system/build_aarch64/bin/llm` |

### 2.2 只重编核镜像（kudacc）

只改了 `projects/kuda/libs/kuda/ops/*.cu` 某个核时，不必全量构建系统：

```bash
# 先编一次主机编译器（优先 clang，缺则 gcc）
make -C projects/kudacc bin/kudacc bin/kudacc-v3d CC=cc HOST_CC=clang HOST_CXX=clang++ AR=ar

# 把整个 ops TU 编成 V3D 镜像
projects/kudacc/bin/kudacc --target raspi5 -o /tmp/ops.v3d projects/kuda/scripts/ops_all.cu
```

镜像是 `KVD7` 容器（魔数 `0x3744564b`）；raspi5 载荷是 V3D QPU 核表。要证明改动**只隔离到一个核**
（第 5 章用的 A/B 纪律），应逐核 diff 两个镜像——blob 字节、spill 字节、代码是否相同——而不是只信
源码 diff。本次用的辅助脚本会打印 `kernel / blobA / blobB / spillA / spillB / code` 与 `differing=N`
计数；目标是**只有所改/新增的核不同**（单核改动 `differing=1`，新增两个 q6k pad 孪生核则
`differing=2`）且 `spill=0`。

### 2.3 打包 rootfs 镜像（`make sd`）

```bash
cd hardwares/raspi5/system
make sd HW=raspi5 ARCH=aarch64        # -> root_aarch64.img（512 MB ext3，-b 4096 -I 128）
```

`make sd` 造一个 512 MB ext3 镜像，再把整个 `FINAL_DIR`（`build_aarch64/`）`e2cp` 进去。
**只编单个驱动/app 目录只更新 `build_aarch64/raspi5/rootfs/`，不会重打 `root_aarch64.img`。**
刷机前必须重跑 `make sd`，否则刷的是旧系统（wiki 14.2）。拿不准就比 mtime：`root_aarch64.img`
必须比刚编的二进制新。

---

## 3. SD 卡制作

Pi 5 SD 卡有两个 MBR 分区（wiki 14.1）：

```
SD 卡
├── 分区 1（FAT32，卷标 bootfs，MBR 类型 0x0C）   ← GPU 固件只读 FAT32
│   ├── bootcode.bin / start4.elf / fixup4.dat      GPU 固件（Pi 5 用带 *4 的文件）
│   ├── bcm2712-rpi-5-b.dtb（+ 其它型号 dtb）        设备树
│   ├── config.txt                                  启动配置（[pi5] 段）
│   └── kernel8.img                                 ★ 我们的内核（kernel_2712.img 改名）
│
└── 分区 2（ext3，卷标 rootfs，MBR 类型 0x83）
    └── 完整根文件系统（build_aarch64/ 的拷贝或 root_aarch64.img）
```

各型号 Pi 的固件与 `config.txt` 都在 [tools/bootfs/raspix/](../../tools/bootfs/raspix/)，开箱即用。
**内核在卡上必须叫 `kernel8.img`**：`config.txt` 设了 `arm_64bit=1` 且无 `kernel=` 覆盖，固件按默认
`kernel8.img` 加载到 `0x80000`——把 `kernel/kernel_2712.img` 以该名拷过去。

### 3.1 分区 + 格式化（macOS）

```bash
diskutil list                              # 务必确认盘号——别选成硬盘
sudo tools/makesd.sh /dev/disk4
```

`makesd.sh` 卸载卡、用 `fdisk` 写新 MBR（p1 FAT32/LBA `0x0C` start 2048 size 262144 = 128 MiB；
p2 Linux `0x83` start 264192 到末尾），p1 用 `newfs_msdos -F 32 -v bootfs`、p2 用
`mke2fs -t ext3 -b 4096 -I 128` 格式化。它刻意避开 `diskutil partitionDisk`（本机会在
DiskArbitration 上死锁），并拒绝操作 `/dev/disk0`。

### 3.2 bootfs（p1，macOS 直接挂 FAT32）

```bash
cp tools/bootfs/raspix/* /Volumes/bootfs/
cp hardwares/raspi5/kernel/kernel_2712.img /Volumes/bootfs/kernel8.img   # ★ 改名
sync; diskutil unmountDisk /dev/disk4
```

`config.txt` `[pi5]` 带 `disable_fw_kms_setup=1`、`max_framebuffers=2`、`dtparam=pciex1`、
`gpu_freq=1150`、`over_voltage_delta=25000`；`[all]` 带 `arm_64bit=1`、`enable_uart=1`、
`force_turbo=1`。GPU 频率 / 电压旋钮是 raspi5 的调优面（第 6 章）。

### 3.3 rootfs（p2，必须从 Linux 写入）

macOS 挂不了 ext3——**别**用第三方 ext3 驱动（会破坏权限、符号链接、设备节点）。在 Linux VM / 主机里
把卡透传为 `/dev/sdX`：

```bash
# 方法 A（推荐）：把打包镜像直接 dd 进分区 2
sudo dd if=root_aarch64.img of=/dev/sdX2 bs=1M conv=fsync
sudo e2fsck -f /dev/sdX2

# 方法 B：用 e2cp 把 final 树拷进去
sudo e2cp -rap build_aarch64/* /dev/sdX2:/
```

拷完确认 p2 上测试栈齐全：

```
etc/init.rd  etc/kernel/kernel.conf
bin/llm  bin/kuda_vec_add  bin/kuda_graph
lib/kuda/ops.v3d
drivers/raspi5/{g2dd,net,uartd,...}
```

### 3.4 拔卡前校验 **【待新卡验证】**

```bash
sudo fsck.vfat -n /dev/sdX1; sudo e2fsck -fn /dev/sdX2
sudo fdisk -l /dev/sdX | tail -6           # MBR，p1=0x0C，p2=0x83 在最后
# bootfs 必须含 kernel8.img（不是 kernel_2712.img）+ start4.elf + config.txt + 一个 bcm2712 dtb
```

---

## 4. 启动测试

### 4.1 串口控制台

上电前接好 USB-TTL 线（交叉：线 RX → Pi TX，线 TX → Pi RX）：

```
USB-TTL 线            Pi 5 40-pin 排针
─────────────────────────────────────
GND（黑）  ──────────► Pin 6  (GND)
RXD（白）  ──────────► Pin 8  (GPIO14 TXD)
TXD（绿）  ──────────► Pin 10 (GPIO15 RXD)
```

```bash
screen /dev/cu.usbserial-XXXX 115200      # macOS，Ctrl-A K 退出
# 或：minicom -D /dev/ttyUSB0 -b 115200   # Linux
```

### 4.2 预期串口输出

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

### 4.3 判定

| 看到 | 含义 |
|---|---|
| `kernel: start cores ... 0 1 2 3`（无 `N:FAIL`） | SMP 正常 |
| `init: rootfs selected=sd bootnet=0` | SD rootfs 挂上了 |
| `[/dev/tty0] login:` 出现一次并等待输入 | 启动完成，串口输入可用 |
| `init: no rootfs backend succeeded` | rootfs 没挂上 → 8.3 |
| 串口完全无输出 | 查 `enable_uart=1`、RX/TX 交叉、内核是否名为 `kernel8.img` → 8.2 |

### 4.4 跑 kuda 自检与 llm 基准

登录后（`root`/`root`）或经 SSH。V3D 后端经 `g2dd` 探测；健康的 `kuda_vec_add` 打印
`device: VideoCore VII (V3D 7.1)`，以 `RASPI5 V3D KUDA vec_add PASS` 结束。

```sh
# 正确性 + 性能：61 项检查（vec_add / eltwise / rope / gelu / q4k / q6k / q6k pad 整字加载
# 孪生核 q6k_gemvw+q6k_roww / q8_0 / q4_0 / silu_mul / rope_qk），随后 perf_vec_add、
# perf_q4k_gemv、perf_copy_latency。
/bin/kuda_vec_add                       # 默认 /lib/kuda/ops.v3d
/bin/kuda_vec_add /lib/kuda/ops.v3d     # 显式镜像路径（argv[1]）

# llm 正确性门：14 个模型族 GPU logits 对 double 参考
/bin/llm --selftest /lib/kuda/ops.v3d

# 生成小型合成 llama 模型（ramfs /tmp，重启即失）并基准 decode
/bin/llm --synth /tmp/small.gguf E=1024 L=4 KV=4 HD=64 FF=4096 V=4096 CTX=256
/bin/llm --bench /tmp/small.gguf --pp 16 --tg 127 --cubin /lib/kuda/ops.v3d --prof

# CL 多核 supergroup 发射窗口（默认开；0 = 旧版串行回退）
devcmd /dev/g2d csdsgid              # 查询 -> "csdsgid 1"
devcmd /dev/g2d csdsgid 0            # A/B 回退；下一次派发即生效
```

- **`llm` 必须显式 `--cubin /lib/kuda/ops.v3d`。** 默认 cubin 串是 `ops.cubin`，`resolve_cubin`
  把它变成*相对*路径 → `kuModuleLoad ... file not found`（`projects/llm/bin/llm/llm.c`）。
  以 `.v3d`/`.cubin`/`.fatbin`/`.q8b` 结尾的路径按文件用。
- **`--bench` 把 ctx 钳到模型训练的 `n_ctx`。** `CTX=128` 时会以
  `prompt 16 tokens + 127 new > ctx 128` 中止；用 `CTX=256` 合成让 `pp16+tg127` 放得下。
  省略 `--ctx` 会自动取 `pp+tg+64`（这里 =207）。
- `--prof` 打印按类别的核时占比（rmsnorm / attention / gemv q4k / gemv q6k / lm_head / …），
  权重流式类别带 GB/s——即 5.4–5.5 的归因表。
- **`LLM_Q6PAD=0` 关闭 q6k pad 重排**（§5.5），回退到逐字节 q6k 核——A/B 的开关。设备 shell 会
  丢弃 `VAR=x cmd` 前缀，须经上传脚本设置（8.7）。
- **`csdsgid` 默认开启**（§5.8）：CL 计算派发写入 CFG3 `MAX_SG_ID`，让一个作业的 supergroup
  并发发射到 3 个 V3D 核。`devcmd /dev/g2d csdsgid 0` 恢复旧版串行发射用于 A/B——开关按派发读取，
  无需重启守护进程或重编。
- 板上诊断用 **`slog`** 而非 `klog`，且**没有 `/proc/meminfo`**（这是 EwokOS，不是 Linux）；见 8.5。

---

## 5. 预期结果（2026-12-16 实测；2026-12-17 复测刷新见 §5.7，多核派发见 §5.8，编译器修复 + attention 在线 softmax 见 §5.9，设备端 argmax + MTP 起草见 §5.10）

### 5.1 平台状态与正确性

| 检查 | 预期 |
|---|---|
| `kuda_vec_add /lib/kuda/ops.v3d` | 全部检查 OK，以 `RASPI5 V3D KUDA vec_add PASS` 结束，无 `mismatch` |
| `llm --selftest /lib/kuda/ops.v3d` | **0 FAIL / 504 PASS**，14 族（llama / mistral / qwen2 / qwen3 / gemma / gemma2 / phi3 × F32 / 量化）；量化 logits `max_diff ≲ 1e-3`（容差 `2e-3`），F32 `≈ 1e-6` |
| `ops.v3d`（部署镜像） | **39 核 / 153348 B / md5 `182935e0…`**（12-17 编译器修复 + attention 在线 softmax，§5.9）；此前 pad 镜像 165436 B / md5 `3884187b…`（12-16）；最新 kudacc 复测镜像 md5 `911f3f42…`（§5.7） |
| `llm` | 715944 B / md5 `373f98fa…`（12-16）；12-17 构建 719880 B / md5 `e0bfe491…` |
| `kuda_vec_add` | 319112 B / md5 `99f6cc7a…`（12-16）；12-17 构建 md5 `b982aeac…`（尺寸同） |

> **2026-12-26 刷新（§5.10）：** 部署的 `ops.v3d` 现为 55 核（略去 19 核）/ 218844 B /
> md5 `8c409ba4…`，含无共享内存的 `argmax_f32_parts` 孪生核；llm selftest 也已覆盖
> qwen35 / qwen4exp。argmax 修复后复测子集：`LLM_ONLY=qwen35` **432 passed / 0 failed**，
> `LLM_ONLY=llama,gemma4,qwen3`（子串也命中 qwen35）**700 passed / 0 failed**——MTP 投机起草
> 已真实起草并验证。

> `--selftest` 末尾的 `gemma4` 合成在 GPU 物理区碎片化时可能打印 `device alloc failed … rc=2`（8.5）；
> 那是分配失败，**不是**核正确性失败——看 14 族的 PASS/FAIL 集合，别看末尾那次加载。

### 5.2 流式带宽（`perf_vec_add`）

| 形状 | 结果（12-16） | 12-17 复测（§5.7） |
|---|---|---|
| `vec_add n=1048576`（2 读 1 写） | **≈1.40 ms/launch，≈8.99 GB/s** | **1.20 ms/launch，10.51 GB/s** |
| workgroup 扫描，`wg=3`（6 CSD 组） | **≈9.9 GB/s**——TMU 流式天花板 | **11.50 GB/s** |

启动器的 `// v3d_grid_stride` pragma 把 dispatch 收敛到 `V3D_GS_MAX_WG=24` 个 CSD 组；
`local_size=128`、`block=256` ⇒ CSD 组 = 2×grid，故 `wg=3/6` 探到帽以下。组少 = 每 workgroup 固定
CSD 建立成本主导；组多 = TMU 流式天花板。这 ~10–11.5 GB/s 就是量化 gemv 核对照的**硬件总线天花板**。
12-17 另测：launch floor（1 wg×256）**0.020 ms/launch**（attach cache 命中；关缓存为 0.233 ms），
memcpy 4MB HtoD **3.34 GB/s** / DtoH 0.69 GB/s。

### 5.3 q4k gemv 算子级 A/B（`perf_q4k_gemv`，反序复跑）

两个 37 核镜像**仅** `q4k_gemv` 不同（逐核 codegen diff 证明隔离）：pre-affine md5 `77f5d651…`
（156156 B）vs affine md5 `2c98bbce…`（155516 B）。affine 变体在 `q4k_quad_dot`（PORTABLE）里把
每权重 scale 提出点积：`ds*sum(q*x) - dm*sum(x)`；blob 8836→8196 B，spill=0。

| 形状 (N, K) | pre-affine | affine | 差 |
|---|---|---|---|
| 4096, 4096 | 9.831 ms / 0.96 GB/s | 9.305–9.310 ms / 1.01 GB/s | **+5.3%** |
| 14336, 4096 | 34.258 ms | 32.50 ms | **+5.1%** |
| 4096, 14336 | 37.40 ms | 36.04 ms | **+3.7%** |

正确性全 PASS；反序复跑计时稳定到 <0.1%。

12-17 最新镜像（md5 `911f3f42…`）复测：4096×4096 **7.97 ms / 1.18 GB/s**、14336×4096
**27.87 ms / 1.19 GB/s**、4096×14336 **31.18 ms / 1.06 GB/s**——较 affine 基线再 +17% 左右
（最新 kudacc codegen + attach cache 命中，§5.7）。

### 5.4 q4k affine decode A/B + 归因（历史，q6k pad 重排之前）

模型：合成 **llama** GGUF（随机权重，Q4_K/Q6_K 量化），
`E=1024 L=4 KV=4 HD=64 FF=4096 V=4096`（设备上 0.04 GiB，可靠加载），`--pp 16 --tg 127`，
greedy temp 0，反序复跑：

| 镜像 | tg126 decode | tok/s |
|---|---|---|
| pre-affine | 11468.5 / 11475.1 ms | 11.07 |
| **affine（部署）** | 11343.6 / 11336.6 ms | **11.20** |

**+1.2% decode**，与下面 `--prof` 归因一致（gemv q4k 占核时 28.8% × 5.3% 算子增益 ≈ 1.5%）。

`--prof` 分解（affine 镜像，q6k pad 重排之前，核内 ≈12.25 s）：

| 类别 | 占比 | GB/s | 备注 |
|---|---:|---:|---|
| gemv q6k | **39.3%** | 0.43 | 剩余主要成本 |
| gemv q4k | 28.8% | 0.97 | affine 分解后 |
| attention | 19.1% | — | 次大目标 |
| lm_head | 8.2% | 0.44 | q6k 行点积 |
| rmsnorm | 3.9% | — | |
| add/mul/silu、rope、emb、logits d2h、argmax | 各 <1% | — | |

### 5.5 q6k 212 字节 pad 重排——已解决（算子 2.47×，decode +38%）

**历史（负面结果）。** q6k（gemv q6k 39.3% + lm_head 8.2% ≈ decode 的 47%，~0.43 GB/s，每字节比
q4k 慢 ~2.3×）最初两条原地尝试都失败：仅提 scale（`s*sum(q*x)`）中性（4833.6 ms，11.17 tok/s）；
整字加载 + funnel 重对齐**回退** 0.43 → 0.32 GB/s（6461.4 ms，9.67 tok/s）。机理：Q6_K 超块步长
**210 B = 2 字节对齐**（Q4_K 是 144 B = 4 对齐），在原布局上整字加载需运行时 funnel 重对齐
`(w[q]>>sh)|(w[q+1]<<(32-sh))`，额外的 `w[q+1]` 加载使 TMU 操作约翻倍。瓶颈是逐字节 TMU 加载而非
算术——解法必须消掉重对齐，而不是因式分解。

**解法：重排到 4 对齐布局。** 引擎现在在上传时重排每个 Q6_K 张量（`projects/llm/libs/engine/src/llm.c`
的 `q6k_repack_pad`）：每个 210 字节块拷成 **212 字节块**（补 2 个零字节）。212 = 4×53，在 256 对齐的
设备分配上每个块都保持 4 字节对齐，`ql`/`qh`/scales/`d` 全部按整 `uint32` 字加载——无需 funnel 移位。
两个新的可移植核消费 pad 布局：`q6k_gemvw`（gemv）与 `q6k_roww`（embedding/lm_head 行点积），
运行时定界的滚动循环按 4 权重 quad 走，同一时刻只有 3 个量化字存活（展开的整字点积体在 V3D 上会
spill 到 TMU scratch）。代价：权重字节 +0.95%。重排以两个核都在镜像中为门，且 **`LLM_Q6PAD=0` 是
开关**，回退到逐字节基线核（须经上传脚本设置——设备 shell 丢弃 env 前缀，8.7）。

**顺带发现一个 kudacc codegen 隐患。** 第一版 pad 构建过了主机差分与 sim，却在板上失败
（selftest 419 PASS / 85 FAIL；`kuda_vec_add` `q6k_gemvw` N=1, K=256 得 5447.91 对期望 501.99）。
根因：**kudacc V3D 可移植路径丢掉作用于 `uint32` 表达式的 `(int8_t)` 窄化 cast 的符号扩展**——
取出的 scale 字节保持无符号。把 scale 当无符号的主机故障模型精确复现了设备输出。经
`(const int8_t*)` 指针的有符号加载不受影响（基线核通过）。核内绕过：算术符号扩展
`v - ((v & 0x80) << 1)`（`q6k_gemv.cu` 的 `q6k_sc_w`）。见 8.7；任何从整字加载提取有符号亚字字段的新
可移植核都必须避开窄化有符号 cast，并在真实 V3D 后端上验证。

**验证链（全部在修复后的构建上）。** 主机差分 `bad=0`（最差行相对误差 9.2e-5）；对 affine 基线
逐核镜像 diff：`differing=2`——只有两个新增核，37 个基线核逐字节相同；`verify_v3d` 全部通过，
`q6k_gemvw` blob 4324 B / `q6k_roww` 4428 B，两者 **spill = 0 B**；`kuda_vec_add` 为孪生核新增 15 个
差分用例（11 个 `q6k_gemvw` + 4 个 `q6k_roww`）——全 OK，`RASPI5 V3D KUDA vec_add PASS`；
`llm --selftest` **504 PASS / 0 FAIL**——与关 pad 运行及 affine 基线二进制+镜像完全一致
（末尾 gemma4 分配提示三者都有，属既有问题）。

**A/B 基准（同一二进制 + 镜像，经 `LLM_Q6PAD` 按 ABBA 顺序 OFF/ON/ON/OFF）：**

| 轮次 | gemv q6k us/call | GB/s | lm_head us/call | pp16 tok/s | tg126 tok/s |
|---|---:|---:|---:|---:|---:|
| OFF1 | 4236.01 | 0.43 | 7913.78 | 15.82 | 11.18 |
| **ON1** | **1743.60** | **1.06** | **3242.38** | **23.33** | **15.46** |
| ON2 | 1743.55 | 1.06 | 3246.55 | 23.32 | 15.47 |
| OFF2 | 4236.30 | 0.43 | 7899.18 | 15.78 | 11.18 |

- **gemv q6k 快 2.47×**（1136 次调用，4812 → 1981 ms），lm_head 2.44×（127 次，1005 → 412 ms）；
  **decode +38%**（11.18 → 15.46 tok/s），**prefill +47%**（15.8 → 23.33 tok/s）。
- q4k 对照组四轮都平在 **0.97 GB/s**——增益隔离在 q6k。
- `--prof` 的 GB/s 计入 pad 字节（+0.95%），故有效载荷速率 ~1.05 GB/s——q6k 现在与 q4k 每字节同速。

`--prof` 分解（pad ON，核内 ≈8.83 s）：

| 类别 | 占比 | GB/s | 备注 |
|---|---:|---:|---|
| gemv q4k | **40.1%** | 0.97 | 现为最大成本 |
| attention | 26.6% | — | 次大的非流式目标 |
| gemv q6k | 22.4% | 1.06 | 原 39.3% @ 0.43 |
| rmsnorm | 5.4% | — | |
| lm_head | 4.7% | 1.07 | 原 8.2% @ 0.44 |
| add/mul/silu、rope、emb、logits d2h、argmax | 各 <1% | — | |

pad 镜像（39 核）为部署默认；§5.3–5.4 的 q4k affine 分解在其中保持不变。

### 5.6 背景：raspi5 对比 8gen3

1B 形状合成模型（V=8192）在 **raspi5 上 ~1.0 tok/s**，而 **8gen3 上 ~55 tok/s**
（Llama-3.2-1B Q4_K_M，wiki 第 28 章）。差距分解为 ~6× 不可约硬件带宽（~9 GB/s V3D vec_add vs
~56 GB/s Adreno）加 ~10× 未完成的核优化（q4k 与——pad 重排之后——q6k 有效均 ~1.0 GB/s 对
~9 GB/s 总线天花板）。完全优化后的 raspi5 在该形状上**预计 ~14 tok/s**——是预估，不是实测；
完整 1B decode A/B 被大分配冻结（8.5）挡住，故 5.3–5.5 的可复现基准用小型模型
（其 decode 在 q6k pad 重排后已达 15.46 tok/s，12-17 复测 18.19 tok/s，§5.7；
多核发射窗口默认开启后 18.6 tok/s，§5.8；编译器字索引修复 + attention 在线 softmax 后
23.4 tok/s，§5.9）。

### 5.7 2026-12-17 复测基线（最新 kudacc + uniform canvas attach-cache 修复）

环境：同一块 raspi5（经 SSH `10.91.8.147`），最新 kudacc 重编的 `ops.v3d`
（**39 核 / 165436 B / md5 `911f3f42…`**；对 12-16 基线镜像逐核 diff 仅 2 个 GQA record
元数据不同，blob 相同），`kuda_vec_add` md5 `b982aeac…`、`llm` 719880 B / md5 `e0bfe491…`。
**默认 attach cache 开启**（真实环境，非 `cache 0` 降级路径）。

**修复了一个 launch 失败 bug（8.8）。** g2dd 的 attach cache 按 shm id 冻结首次填充的字节数；
kuda backend 的 uniform canvas 此前按每 kernel 的 `uniform_dwords*4` 声明 size（vec_add 12B 先入
缓存 → rope_neox 24B 被静默拒绝），导致首个小 uniform 核之后所有 launch 报
`unspecified launch failure (719)` / rc=-1。修复：`v3d_launch` 的 `req.unif` 恒发段容量
`V3D_UNIFORM_BYTES`（`hardwares/raspi5/system/libs/kuda/src/backend.c`），w 保持 dword 数。

**正确性**：`kuda_vec_add` 全部检查 OK（`RASPI5 V3D KUDA vec_add PASS`）；`llm --selftest`
**504 PASS / 0 FAIL**（末尾 gemma4 分配提示同 12-16，属既有碎片化现象，8.5）。

**小模型 bench**（同一合成命令，`--pp 16 --tg 127 --prof`，两次复跑一致）：

| 指标 | 12-16 基线 | 12-17 复测 | 变化 |
|---|---:|---:|---|
| tg126 decode | 15.46 tok/s | **18.19 tok/s**（6925 ms） | **+17.7%** |
| pp16 prefill | 23.33 tok/s | **27.19 tok/s**（588 ms） | +16.5% |
| vec_add n=1M | 1.40 ms / 8.99 GB/s | **1.20 ms / 10.51 GB/s** | +17% |
| vec_add wg=3 峰值 | ≈9.9 GB/s | **11.50 GB/s** | +16% |
| q4k_gemv 大 N | 0.97–1.01 GB/s | **1.18–1.19 GB/s** | +18% |
| launch floor | —（关缓存 0.233 ms） | **0.020 ms** | cache 命中红利 |
| memcpy 4MB HtoD | —（关缓存 2.56 GB/s） | **3.34 GB/s** | +30% |

`--prof` 分解（核内 ≈7.51 s，12-16 pad ON 为 ≈8.83 s）：

| 类别 | 占比 | GB/s | us/call |
|---|---:|---:|---:|
| gemv q4k | **40.4%** | 1.13 | 1068 |
| attention | 26.0% | — | 3440 |
| gemv q6k | 22.5% | 1.24 | 1486 |
| rmsnorm | 5.4% | — | 349 |
| lm_head | 4.6% | 1.27 | 2745 |
| add/mul/silu、rope、emb、logits d2h、argmax | 各 <1% | — | |

**增益归因**：两部分叠加——最新 kudacc 镜像的核效率（q4k/q6k 每字节速率 0.97/1.06 →
1.13/1.24 GB/s），以及修复后 attach cache 正常命中省掉的每次 launch shmat/shmdt 页表开销
（launch floor 0.233 → 0.020 ms，小核受益最大）。q6k 仍计入 pad 字节（+0.95%）。

### 5.8 多核 CSD 发射：`csdsgid` MAX_SG_ID，默认开启（2026-12-17）

**机理。** CL 计算路由按每 supergroup 一个 workgroup 派发（`wgs_per_sg=1`），此前 CFG3
`MAX_SG_ID=0` 把并发 supergroup 发射数钳在 1——grid-stride 核的 24 个 workgroup 在单核上串行。
修复对 CL 作业写入 `MAX_SG_ID = num_sgs - 1`（精确计数，护栏 `num_sgs ≤ 64` 以 fit 6-bit 字段；
更大的派发保持旧版 0），见 `hardwares/raspi5/system/libs/videocore/src/v3d_g2d.c`。
2D/GLES 核已编码 `MAX_SG_ID=15`，不受影响。运行时开关：`devcmd /dev/g2d csdsgid <0|1>`，
**默认 1**，每次派发读取一次——写入只改变下一个作业，无需重启。

**被证伪的假设。** 先探了清 CFG5 `SINGLE_SEG`：正确性 PASS 但吞吐零变化。它是线程段生成提示
（`start_in_final_thread_section` 语义），不是核约束位；探针已回退。

**算子级 ABBA**（同一产品守护进程，运行时开关，顺序 0→1→1→0）：

| 负载 | csdsgid 0 | csdsgid 1 | 增益 |
|---|---:|---:|---:|
| q4k_gemv 4096×4096 | 9.290 / 9.288 ms（1.02 GB/s） | 6.376 / 6.366 ms（**1.48 GB/s**） | **1.46×** |
| q4k_gemv 14336×4096 | — | 21.95 ms | 1.48× |
| q4k_gemv 4096×14336 | — | 24.90 ms | 1.45× |
| vec_add 4M | 1.332 ms（9.44 GB/s） | 1.133 / 1.130 ms（**11.1 GB/s**） | 已达 ~11.5 GB/s 总线天花板 |

完全可逆，无热漂移/顺序漂移；全部轮次正确性 PASS，819 次派发，timeout 0，无故障。

**小模型 bench A/B/A**（同一启动周期、同一二进制，`--pp 16 --tg 127 --prof`）：

| 指标 | csdsgid 0 | csdsgid 1 | csdsgid 1 复跑 | 增益 |
|---|---:|---:|---:|---:|
| tg126 decode | 15.37 tok/s（8197 ms） | **18.61 tok/s**（6771 ms） | **18.65 tok/s**（6755 ms） | **+21%** |
| pp16 prefill | 23.10 tok/s（693 ms） | **30.70 tok/s**（521 ms） | **30.82 tok/s**（519 ms） | **+33%** |

`--prof` 归因（OFF → ON 每次调用）：gemv q4k 1263→865 us（0.96→**1.40 GB/s**，1.46×——
与独立 gemv A/B 一致），gemv q6k 1746→1416 us（1.06→1.30 GB/s，1.23×），lm_head
3237→2624 us（1.23×）；attention（4130→4101 us）与 rmsnorm 持平——非 CL-gemv 瓶颈。
核内总时长 8887→7289 ms。decode 增益（+21%）小于 q4k gemv 裸增益（1.46×），因为
attention（32%）与 rmsnorm（6.6%）不受益——Amdahl 定律。

**正确性**：每轮 ABBA `kuda_vec_add` 全检查 PASS；产品守护进程上 `llm --selftest`
**504 PASS / 0 FAIL / 0 advisory**。

**环境**：产品 `g2dd` md5 `e5ee6a22…`、`ops.v3d` md5 `3884187b…`（12-16 pad 镜像）、
`llm` md5 `7567d3ad…`（HEAD 重编）、`kuda_vec_add` md5 `b982aeac…`。此处 OFF 对照
（15.37 tok/s）是 HEAD 重编 `llm` 的同启动周期实测；§5.7 的 18.19 用的是更早的
`e0bfe491…` 构建——绝对 decode 数字依赖环境，归因依据是单启动周期的运行时开关 A/B。

### 5.9 编译器字索引修复 + attention 在线 softmax（2026-12-17）

两项源码级提升，合并为一个重编的 `ops.v3d` 交付：用**修复后的** HEAD kudacc 编译改名前的
核源码（`908b2756`，与引擎的 39 核名字契约兼容）。两项都先在真机过门再部署。

**编译器修复（`kudacc/src/codegen/glsl.c`，`emit_wi`）。** `f834108d` 引入的整字索引 lowering
把每个指针偏移常量除以 4，前提是**字节根**指针。而**浮点根**指针的算术（q4k 字点积的
`x + b*256 + (q>>1)*64 + …`）本身已是字单位，生成的 GLSL 于是按正确窗口的 ¼ 索引 x
（`b*64` 而非 `b*256`，`x1` 在 `+8` 而非 `+32`）——q4k_gemv 只在板上静默出错
（vec_add `got=-23138.5 expected=3435.9`）。修复：`word_form` 快路径仅在根指向类型字节数
== 1 时启用；float/uint 根走精确的 `emit_ptr(base) / 4u` 路径。这使 q4k 字点积优化（此前只存在
于旧编译器编出的 12-16 pad 镜像）可以从源码复现：**q4k_gemv 2.12 GB/s**，对比部署版
1.40–1.48 GB/s（~1.4×）。

**attention 在线 softmax（`attention_decode_gqa.cu`，`gqa_head_scalar`）。** 可移植标量路径
原来对 K 走三遍（max / exp-sum / 加权 V），每遍都重算完整 hd 点积。max 与 exp-sum 两遍融合
为一次运行式 `(m, sum)` 更新——**点积从三遍减到两遍**。rescale 只做标量运算：不保留 hd 宽
的本地累加器（CSD CL 路径无共享内存、无 shuffle，本地数组会溢出到 TMU scratch）。attention
单次调用 **4095 → 3194 us（−22%）**。

**端到端 ABBA**（同启动周期，csdsgid 1，`--pp 16 --tg 127 --prof`；A = 部署版
`3884187b…`，B = 编译器修复 `7acb8025…`，C = 修复 + attention `182935e0…`）：

| 指标 | A 部署版 | B 修复 | C 修复+attn | 总增益 |
|---|---:|---:|---:|---:|
| tg126 decode | 18.65 tok/s | 21.41 / 21.39 | **23.39 / 23.41** | **+25.5%** |
| pp16 prefill | 30.85 / 30.82 | 38.43 / 38.44 | **39.12 / 39.08** | **+26.7%** |

`--prof` 归因 A → C（单次调用）：gemv q4k 864→640 us（1.40→**1.89 GB/s**）、gemv q6k
1414→1175 us（1.30→1.57 GB/s）、lm_head 2620→2170 us（1.33→1.60 GB/s）、attention
4101→3194 us（−22%）、rmsnorm 持平。核内总时间 7271→5793 ms。可逆：C 之后复跑 B 精确复现
（21.39 tok/s，attention 4095 us）。

**正确性**：B、C 均 `kuda_vec_add` 全套 PASS、`llm --selftest` **504 PASS / 0 FAIL /
0 advisory**（gemma4 rc=2 分配失败是已记录的既有 GPU 池上限，与派发无关）。**已部署**：
canonical `/lib/kuda/ops.v3d` = `182935e0…`；canonical 路径 bench 确认 23.42 tok/s decode /
39.82 tok/s prefill。

**命名遗留（后续）**：HEAD `ops_all.cu` 把 `q4k_gemv` 改名为 `q4k_gemvr8s1` 并去掉
`q6k_gemv`（`f834108d`），HEAD 源码镜像与引擎名字不兼容（`kuModuleGetFunction … named item
not found`）。因此交付镜像用改名前的源码快照构建；核名与引擎契约的对齐是待办。

---

### 5.10 V3D 设备端 argmax 孪生核 + 启用 MTP 起草（2026-12-26）

没有设备端 argmax 核时，llm 引擎把贪心解码留在 host（`gpu_greedy = 0`），MTP 投机
起草从不触发：修复前的完整 `--selftest` 结果为 **1528 passed / 10 failed**，10 条失败全是
MTP 起草（0 drafted）或依赖起草的 MTP 检查点检查。经典 `argmax_f32` 的归约依赖共享
内存，被 V3D 子集门禁拒绝，因此 `ops.v3d` 此前略去了它。

**修复。** `argmax_f32.cu` 新增 `#ifdef KUDACC_V3D` 孪生核 `argmax_f32_parts`：
`__launch_bounds__(256)`、无共享内存（1024 线程发射 = 4 workgroup × 256），1024 线程
跨步扫描 logits，每线程经局部 union bitcast（kudacc 无 `__float_as_int` 内建）写出一对
`(值比特, 索引)`。llm 引擎查找 `argmax_f32_parts`，在经典 `argmax_f32` 缺失时把
`f_argmax` 别名到它（`argmax_parts = 1`），按 2×1024 个 int 扩每行贪心缓冲，并在 host
以相同的 NaN/平局规则归约这 1024 对；有设备 argmax 后 `gpu_greedy = 1`，MTP 投机起草
随之开启。`llm_has_device_argmax()` 还让 selftest 在贪心解码仅走 host 的平台（如
`LLM_HOST_ARGMAX=1`）跳过 MTP 起草与 MTP 检查点检查，而不是误报失败。

**产物。** `ops.v3d` = **55 核（略去 19 核）/ 218844 B / md5
`8c409ba43b5c3bba97d73862ae7a8a05`**；`llm` = 748784 B / md5
`2ebd882583f247f6d549dce7ff033291`；已部署到 `/lib/kuda/ops.v3d` 与
`/home/root/llm_v3d`（旧版备份 `/home/root/ops_v3d.bak`、`/home/root/llm_v3d.bak`；
两处 md5 均在设备上核验）。

**板端验证（raspi5，2026-12-26）。**

| 运行 | 结果 |
|---|---|
| `LLM_ONLY=qwen35 /home/root/llm_argmax --selftest /home/root/ops_argmax.v3d` | **432 passed / 0 failed**；MTP 起草实际运行（`mtp drafts k=1: verified (23 drafted, 0 accepted)`、`replayed drafts k=1, catch-up on: ids same (9/14 accepted)`），MTP 检查点步骤全部通过 |
| `LLM_ONLY=llama,gemma4,qwen3 ... --selftest /home/root/ops_argmax.v3d`（子串同时选中 qwen35） | **700 passed / 0 failed**——覆盖所有改写的 argmax 调用点 |

测试副本 `/home/root/llm_argmax` 与 `/home/root/ops_argmax.v3d` 与部署文件逐字节一致
（md5 相同）。修复后未重跑完整的 16 分钟套件；这两个子集已覆盖全部改动路径（修复前
失败均在 qwen35 的 MTP 段落）。

---

## 6. 调优面：config.txt GPU 频率与核镜像 A/B 方法

### 6.1 config.txt GPU 频率

Pi 5 的 GPU 频率 / 电压在 `config.txt` `[pi5]` 里设置：

| 键 | 本次值 | 作用 |
|---|---|---|
| `gpu_freq` | 1150 | V3D 时钟（MHz） |
| `over_voltage_delta` | 25000 | 额外 GPU 电压（µV）以维持该时钟 |
| `force_turbo` | 1（`[all]`） | 钉住时钟，关闭动态调频 |

**【待验证】** 本次未测不同 `gpu_freq` 下的带宽扫描，故不要引用时钟→GB/s 曲线。
任何时钟/电压改动后，先重跑 `kuda_vec_add` 确认 `vec_add` GB/s 真的变了，再比较绝对 decode 数字，
且绝不跨时钟设置比较。抬高 `over_voltage_delta` 时自行判断散热与稳定性。

### 6.2 核镜像 A/B 纪律（本次已验证）

把一次 decode 变化归因到单个核的可复现做法：

1. **特性范围正确性门**——对改动的核体做主机差分（随机块、两种对齐）→ `bad=0`；再跑板上
   **核差分**（`kuda_vec_add` 对 CPU 参考——能抓住主机/sim 抓不到的 V3D codegen 隐患，8.7）；
   再板上 `llm --selftest` → 0 FAIL。
2. **codegen 隔离证明**——构建镜像，逐核 diff 对基线镜像；要求只有所改/新增的核不同且 `spill=0`
   （一处源码编辑可能扰动无关核）。
3. **先部署再跑**——`scp` 镜像到 `/lib/kuda/ops.v3d`，板上确认 md5。
4. **预热 + 反序**——跑 优化→基线→优化→基线；算子级 <0.1% 漂移当噪声。
5. **若优化更慢，定位机理并重构或回退**——不上线回退（210 B 整字加载变体正是这样回退的；
   212 B pad 重排随后消掉了该机理并上线，5.5）。

---

## 7. 产物、备份与板上验证

- 主机备份：`.tmp/q6k_gemv.cu.bak`（基线 q6k 源码，md5 `559773f4…`）、
  `.tmp/ops_affine.v3d`（affine 基线镜像，md5 `2c98bbce…`）、`.tmp/ops_preaffine.v3d`
  （md5 `77f5d651…`）、`.tmp/ops_q6pad.v3d`（部署的 pad 镜像，md5 `3884187b…`）；主机差分
  harness `.tmp/q6k_host_diff.c` / `.tmp/q6pad_host_diff.c`，故障模型探针 `.tmp/q6pad_fault.c`
  （复现 int8 cast 隐患，8.7）。
- 设备辅助：`.tmp/dscp9.sh`（scp）、`.tmp/rsh15.py`（25 s）/ `.tmp/rsh15_long.py`（280 s）、
  `.tmp/v3d_diff.py`（逐核镜像 diff）。

| 项 | 状态 | 证据 |
|---|---|---|
| V3D 后端探测 | ✅ 板上确认 | `kuda_vec_add` 打印 `device: VideoCore VII (V3D 7.1)` → `RASPI5 V3D KUDA vec_add PASS` |
| ops.v3d 加载 + 14 族自检 | ✅ 板上确认 | `llm --selftest` 0 FAIL / 504 PASS |
| q4k affine 算子增益 | ✅ 板上确认 | 反序 `perf_q4k_gemv` +5.3% / +5.1% / +3.7% |
| q4k affine decode 增益 | ✅ 板上确认 | 小模型 tg126 11.07→11.20 tok/s（+1.2%） |
| q6k pad 重排加速 | ✅ 板上确认，已部署 | 经 `LLM_Q6PAD` ABBA：gemv q6k 0.43→1.06 GB/s（2.47×），decode 11.18→15.46 tok/s（+38%），prefill 15.8→23.33 tok/s；q4k 对照持平（5.5） |
| kudacc int8 窄化 cast 隐患 | ✅ 已定位根因 + 绕过 | 无符号 scale 故障模型精确匹配设备；`q6k_sc_w` 算术符号扩展；`kuda_vec_add` 新增 15 用例（5.5、8.7） |
| uniform canvas attach-cache 冻结拒绝 | ✅ 已修复 + 板上验证 | `req.unif` 恒发段容量；61 项全 PASS，decode 15.46→18.19 tok/s（5.7、8.8） |
| 多核 CSD 发射（`csdsgid`） | ✅ 板上确认，默认开启 | 运行时开关 ABBA：q4k_gemv 1.02→1.48 GB/s（1.46×），小模型 decode 15.37→18.6 tok/s（+21%），prefill 23.10→30.8 tok/s（+33%）；504 PASS / 0 FAIL（5.8） |
| 编译器字索引修复 + attention 在线 softmax | ✅ 板上确认，已部署 | 镜像 ABBA：q4k_gemv 1.40→1.89 GB/s，attention 4095→3194 us（−22%），decode 18.65→23.4 tok/s（+25.5%），prefill 30.85→39.1 tok/s（+26.7%）；vec_add PASS + 504 PASS / 0 FAIL；canonical `ops.v3d` md5 `182935e0…`（5.9） |
| 本次 SD 刷机 + 串口启动 | ⏳ 未重跑 | 板子经 SSH 访问；流程依 wiki 第 14 章 + makesd.sh |
| 完整 1B 模型 decode A/B | ⏳ 受阻 | ≥0.3 GB 连续加载冻结板子（8.5） |

---

## 8. 排错

### 8.1 构建

- **`aarch64-none-elf-gcc: No such file or directory`**：装成了 `aarch64-elf-gcc`（formula，
  `aarch64-elf-*` 前缀）；make.rule 硬编码 `aarch64-none-elf-*`。装
  `brew install --cask gcc-aarch64-embedded`，或在 PATH 上软链该前缀。
- **`basic` 构建里 `kuda_vec_add` 链不出**：它需要 `gui` 阶段才装的 `libg2dclient`。
  编 `make -C system x`（至少 `gui`），再 `make -C system/libs/kuda test`。
- **`make -C system/libs/kuda` 用交叉编译器编 kudacc**：IMAGE 规则把 `CC=cc HOST_CC/HOST_CXX`
  钉到主机编译器；手动调 kudacc 也照做——交叉 `aarch64-none-elf-gcc` 绝不能编主机工具。
- **库变了二进制没变**：重编库不会重链消费者。删 `llm` / `kuda_vec_add` 目标二进制强制重链；
  用 `aarch64-none-elf-objdump -d <bin> | grep '<新符号>'` 确认。
- **`make sd` 打了旧系统**：`make sd` 读 `FINAL_DIR`（`build_aarch64/`），不是逐目录 `rootfs/`。
  重跑 `make -C system x`（或 `final`）再 `make sd`；比 mtime。
- **手动编 kuda 测试报 `kuda.h: No such file or directory`**：`make.inc` 里
  `ewokos=~/work/ewokos`，波浪号在 `-I` 后不展开。在 make 命令行传绝对路径：
  `make ... ewokos=/绝对路径/ewokos test`。

### 8.2 SD 卡 / 固件

- **内核不加载**：固件默认加载 `kernel8.img`（`arm_64bit=1`，无 `kernel=` 覆盖）。我们的构建产物是
  `kernel_2712.img`——**在 bootfs 上改名为 `kernel8.img`**。
- **Pi 5 要带 `*4` 的固件**：`start4.elf` / `fixup4.dat`（不是 Pi 3/4 的 `start.elf` / `fixup.dat`）。
  `tools/bootfs/raspix/` 两套都带；全拷过去。
- **串口无输出**：确认 `enable_uart=1`、RX/TX 交叉、115200 8N1、对的 `cu.usbserial*` 设备
  （Q8B 的线是另一根——别混）。
- **从 macOS 拷完 ext3 损坏**：别在 macOS 用第三方驱动挂 ext3；从 Linux 写 p2（`dd` 镜像或 `e2cp`）。

### 8.3 启动 / rootfs 挂不上

- **`init: no rootfs backend succeeded`**：SD rootfs 没挂上。raspi5 直接从 SD 启动，交给 `sdfsd` 的
  固件 bootfs 为空（`bsp_bootfs_map()` 恒失败，`bsp_init_has_bootfs()` 返回 0 → init 走传统物理 SD
  路径）。检查 ext3 分区是 `-b 4096 -I 128`，且 `kernel.conf` `rootfs =` 选了 `sd`/`auto`。
- **`rootfs =` 策略**：`sd` / `usb` / `self` / `nvme` / `auto`；`auto` 试
  `self → sd → usb → nvme → net`。SD 启动用 `auto` 或 `sd`。

### 8.4 llm / kuda 运行时

- **`kuModuleLoad ... file not found`**：漏了 `--cubin`；默认 `ops.cubin` 解析成相对路径。
  显式传 `--cubin /lib/kuda/ops.v3d`。
- **`prompt N tokens + M new > ctx K` 后退出**：`--bench`/交互 ctx 钳到模型 `n_ctx`；
  用更大 `CTX`（如 256）合成，或减小 `--pp`/`--tg`。
- **重启后立刻 `cannot parse GGUF`**：`/tmp` 是 ramfs，合成模型没了；重跑
  `llm --synth /tmp/small.gguf …`。
- **`device count != 1 (V3D probe declined?)`**：`g2dd` 没跑或 V3D 探测失败；跑 `kuda_vec_add` /
  `llm` 前确认 g2d 守护进程在。

### 8.5 GPU 物理内存冻结（最大的坑）

- **症状**：加载 ≥0.3 GB 模型（或往 `/data` 写 ~600 MB 文件）打印
  `device alloc failed <tensor> (<N> B), rc=2`，随后**整板冻结**——SSH 超时，不**物理断电重启**
  无法恢复。
- **根因**（引擎注释，`projects/llm/libs/engine/src/llm.c` ~L1779）：每个设备缓冲是独立的
  **物理连续** `g2d_shm_alloc_phy` 段。主机缓存长到几 GiB 后碎片化 GPU 物理区；下一个连续请求落入
  内核**页迁移压缩，它持内核锁并冻结整板**。没有 `/proc/meminfo` 可查（EwokOS，不是 Linux）。
- **应对**：用**小型合成模型**（0.04 GiB）与算子级 `kuda_vec_add` harness（~33 MB 分配）做基准，
  它们可靠加载。`llm_free` 正常退出会释放设备内存（`dev_free(1)` + `kuCtxDestroy`）；CHECK 中止退出
  会泄漏 shm 直到重启。
- **出错即停**：加载失败或板子无响应时，停下来报告——别在长 sleep/重试循环里轮询。

### 8.6 性能抖动

- **所有核一致变慢 = 平台状态**，不是代码：重跑 `kuda_vec_add` 看 `vec_add` GB/s（健康 ~10.5 GB/s，
  12-16 口径 ~9 GB/s），再信 decode 数字。
- **跨启动 / 跨时钟设置的绝对数字**：任何 `config.txt` 改动后重跑带宽基准；绝不跨 `gpu_freq` 比较。
- **单样本差值**：一次性 decode 变慢是观察，不是结论——用反序复跑确认（q4k +1.2% 与 q6k pad
  +38% 都复跑过）。

### 8.7 kudacc V3D codegen 隐患 + 设备 shell 怪癖

- **整字索引 lowering 假定字节根指针（12-17 已修，§5.9）。** `emit_wi` 的 `word_form` 快路径
  把偏移常量除以 4；浮点根指针（`x + b*256`）的偏移本身已是字单位，发射出的索引只有正确值
  的 ¼——q4k 字点积只在板上数值损坏。修复把快路径限制在根指向字节数 == 1。**检测**：任何
  codegen 改动后先从源码重编镜像、跑板上 `kuda_vec_add` 差分再采信；核数值只在设备上出错时
  检查 `-keep` 生成的 GLSL。
- **`(int8_t)` 窄化 cast 在 V3D 路径丢符号扩展。** `(int8_t)((word >> (8*i)) & 0xffu)` 这类 cast
  在主机 C / sim 里编译正确，但 kudacc V3D 可移植路径让该字节保持**无符号**——只在板上数值悄悄
  出错（q6k pad 核：selftest 419/85，`q6k_gemvw` 偏差 ~10×）。经 `(const int8_t*)` 指针的有符号
  加载没问题。**绕过**：算术符号扩展 `v - ((v & 0x80) << 1)`。**检测**：主机 sim 抓不到——先跑
  板上核差分（`kuda_vec_add` 对 CPU 参考）再过 `llm --selftest` 门；把字节当无符号的主机故障模型
  （`.tmp/q6pad_fault.c`）精确复现设备输出即为确证（5.5）。
- **env 前缀被丢弃**：`LLM_Q6PAD=0 /bin/llm …` 运行时变量*未设置*（空输出或基线行为）。
  `bash -c '…'` 也不可靠——设备 shell 弄乱引号（`unexpected EOF while looking for matching '`）。
  **把 env export + 命令写进脚本文件，`scp` 到 `/tmp`，跑 `bash /tmp/x.sh`。**
- **每次远程调用一条纯命令**：`&&` 链、重定向、带引号的 grep 参数都会被设备 shell 弄乱；
  每次 rsh 调用只发一条纯命令。

### 8.8 g2dd attach cache 冻结字节数：uniform canvas 静默拒绝（12-17 已修）

- **症状**：`kuda_vec_add` 前几项（vec_add / eltwise）OK，随后某个核（如 rope_neox）报
  `unspecified launch failure (719)`；`/dev/log` 只有客户端 `kuda: launch … rc=-1`，无 g2dd 失败行。
- **根因**：g2dd attach cache 按 shm id 冻结**首次填充**的字节数，命中时请求 size 更大即静默拒绝
  （-1，无 slog）。kuda 的 uniform shm 每 ctx 只分配一次，但旧代码按每 kernel 的 uniform 跨度声明
  size（12B → 24B → …），首个小核之后全部被拒。失败走 klog（UART），远程不可见。
- **取证**：`devcmd /dev/g2d stat reset` → 复现 → `devcmd /dev/g2d stat`：`cl_dispatch` 计数比
  `v3d dispatch` 多出的部分就是死在 g2dd 校验层的请求；`devcmd /dev/g2d cache 0` 关缓存复跑若转
  PASS 即锁定缓存拒绝（验毕记得 `cache 1` 恢复）。
- **修复契约**：凡持久复用的 staging/uniform 画布，size 必须发**段容量**而非本次逻辑跨度
  （`req.unif` 恒发 `V3D_UNIFORM_BYTES`，w 保持 dword 数——g2dd 几何门只查 `w == num_uniforms`）。
  同类前例：vkclient fb/z staging 的 `.cap` 契约。

---

## 参考

- Wiki 第 14 章——构建镜像并刷到 Raspberry Pi：
  [14-raspi-image.zh.md](../wiki/14-raspi-image.zh.md)（[English](../wiki/14-raspi-image.md)）
- Wiki 第 28 章——KUDA LLM decode 栈与 8gen3 数字：
  [28-kuda.zh.md](../wiki/28-kuda.zh.md)（[English](../wiki/28-kuda.md)）
- Wiki 第 31 章——自研 kudacc 编译器：
  [31-kudacc.zh.md](../wiki/31-kudacc.zh.md)（[English](../wiki/31-kudacc.md)）
- 兄弟板指南：[q8b-kuda-step-by-step.zh.md](q8b-kuda-step-by-step.zh.md)（Adreno 690）、
  [orin-nano-step-by-step.zh.md](orin-nano-step-by-step.zh.md)（GA10B）
- SD 分区脚本：[tools/makesd.sh](../../tools/makesd.sh)；固件 + config.txt：
  [tools/bootfs/raspix/](../../tools/bootfs/raspix/)