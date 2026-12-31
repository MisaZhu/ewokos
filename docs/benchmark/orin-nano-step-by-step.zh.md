# Orin Nano 手把手：构建、SD 卡、启动测试与 LLM 跑分

> 语言: [English](orin-nano-step-by-step.md) | **中文**

板：Jetson Orin Nano（6×Cortex-A78AE，GA10B / sm_87 / 8 SM），EwokOS。
流程：**构建 → 确认外部 rootfs 策略 → 制作 SD 卡 → 上板启动 → 跑 LLM → 对照预期结果**。
坑与诊断集中在第 9 章，主流程只写该做什么。

- 机器目录是 `hardwares/nvidia/orin.nano`。**README、`autoboot.py` 与 `docs/*.md` 里写的
  `machines/nvidia/orin.nano` 在当前树里不存在**（子模块已改名），照抄会报路径错误。
- 与 Q8B 那份的关键差别：Orin 的 GPU 核离线编译为 **cubin**，GPU 由常驻 **`gpud`** 独占；
  **当前树默认 `rootfs = sd`（外部持久 rootfs）**，SD rootfs 默认已启用；Orin NX 的
  `rootfs = auto` 持久 rootfs 见第 3 章，同一张卡可从板载 SD 槽或 USB 读卡器启动。
- 主流程仍使用 nvcc 编译的 cubin。自研编译器 kudacc（wiki 第 31 章）旨在去掉这一依赖，已在 GA10B、
  raspi5 和 Adreno 690 上验证。GA10B 上 Llama、Qwen、Gemma 三个用例生成的千 token 正文均与 nvcc
  逐字节一致，见 [§8.128 三模型对照](#orin-kudacc-nvcc)。[§8.132 的 nvcc 对照与 final3 单轮基准](#orin-kudacc-three-final)
  列出三模型的预填充、解码耗时和完整正文哈希。[多列核优化（§8.130）](#orin-kudacc-prefill)后，
  Gemma 和 Qwen 的 128 token 预填充耗时比 [§8.129 版本](#orin-kudacc-decode-abba)分别降低 13.20% 和 17.15%。
  固定 nvcc 镜像的预填充仍更快。[§8.136 最终 86 核对照](#orin-kudacc-final86-nvcc)记录该版制品、
  三模型正反交错结果及新旧 nvcc 的适用边界。[§8.137 完整重编检查点](#orin-kudacc-full-rebuild)
  记录清理后 88/92 核的新对照与 MTP 能力边界。正文一致不代表全部算子已通过数值验证（见 §8.125）。
- kllm（`projects/kllm`）已加入默认 `make projs` 构建；Orin 融合解码交付、最终产物哈希与三模型数据见
  [§8.142](#orin-kllm-delivery)。
- 本文按"先确认外部 rootfs 策略再刷卡"的顺序写。**凡是当前树里没有上板验证过的步骤都标了
  【待验证】**；已验证的部分在第 8 章逐项列出。

---

## 1. 前置条件

| 项 | 要求 |
|---|---|
| 交叉工具链 | `brew install --cask gcc-aarch64-embedded`（提供 `aarch64-none-elf-*`）；`system/platform/aarch64/make.rule` 把 `AR/AS/CC/CXX/LD_BIN` 写死成这个前缀 |
| 主机工具 | `python3`（`mkpefi.py` / `mklz4.py`）、`clang`/`clang++`（机器 `make.inc` 里 `PGL_G3D=yes` + `PGL_G3D_FRONTEND=yes`）、`e2fsprogs`（`mke2fs`）与 `e2tools`（`make sd` 用 `e2cp/e2mkdir`，校验用 `e2ls`） |
| cubin 构建环境 | **x86_64 Linux 主机上的 CUDA nvcc**（核是离线编的，不在板上编）：使用 CUDA toolkit 的 `nvcc` 及对应 host 库；仓库脚本 `projects/kuda/scripts/build_cubins.sh`。自研替代 kudacc 已启动、验证仍在进行中（wiki 31 章） |
| GPU 固件 | 通过 `GPU_FW_DIR` 指向 L4T BSP 的 `ga10b` 固件目录，打进 initramfs 的 `/fs/nvidia/ga10b`。**这批 blob 不在 git 里**，缺了 initramfs 就没有 GPU 固件 |
| SD 卡 | microSD（板上是 **SDMMC1**）；容量要放得下 rootfs（+ 可选模型，三个模型合计 ~8.3GB） |
| 串口 | 板载调试 UART，115200 8N1，login `root`/`root` |
| 模型 | `llama.gguf`(807MB) / `model.gguf`(Qwen3-4B, 2.5GB) / `g4.gguf`(Gemma4-E4B, 4.98GB)；走 NFS 或直接拷进 system 分区 |

---

## 2. 构建

机器目录内先构建内核、带 GPU 加速的 xwin 用户态和引导包：

```bash
export PATH="$PATH:<aarch64-none-elf-toolchain>/bin"
cd hardwares/nvidia/orin.nano              # Orin NX 用 hardwares/nvidia/orin.nx

make -C kernel HW=orin.nano ARCH=aarch64     # -> kernel/kernel.bin（SMP，6/8 核）
make -C system x HW=orin.nano ARCH=aarch64   # xwin 用户态 + GPU 加速守护；final 落到 system/build_aarch64/
make -C efi SELF_ROOT=0                      # -> efi/{BOOTAA64.EFI,kernel.bin,initramfs.img(+.lz4)}
```

- `system` 目标：`all = basic + usb`，`x` 含 GPU 加速桌面（2D 走 VIC、3D 走 GA10B）；
  `final` 把 `system/build_aarch64/orin.nano/rootfs` 拷进 `FINAL_DIR` 后**删除源目录**，
  `sd`/`efi` 打包读 `FINAL_DIR`。`make gui` 的 profile 默认不启动 `g2dd`，GPU 加速与
  3D 应用必须用 `x`。
- `system` 构建会生成 `drivers/orin.nano/{gpud,g2dd,ga10bd}`；`GPU_FW_DIR` 必须指向 L4T
  `ga10b` 固件目录，固件会装入 rootfs 的 `/fs/nvidia/ga10b`（缺失时 GPU/3D 路径退回 CPU）。

构建 **3D 应用**需要额外编 `projects/opengl`、`projects/imgui` 和目标应用，再执行一次
`final` 合并到 `FINAL_DIR`，最后才能生成包含应用的 rootfs 镜像。`projects/make.inc` 会按
`HW` 自动加载机器的 `system/make.inc`，因此直接执行 `make -C projects/... HW=orin.nano` 即
默认启用 `PGL_G3D`，无需手动 export。以下在**仓库根目录**执行（Orin NX 把 `orin.nano` 换成
`orin.nx`）：

```bash
make -C projects/opengl HW=orin.nano ARCH=aarch64
make -C projects/imgui HW=orin.nano ARCH=aarch64
make -C projects/3dapps/opengl/ocean HW=orin.nano ARCH=aarch64
make -C hardwares/nvidia/orin.nano/system final HW=orin.nano ARCH=aarch64
make -C hardwares/nvidia/orin.nano/system sd HW=orin.nano ARCH=aarch64
```

`ocean` 只是示例；推荐通过机器环境构建全部 3D 示例（3dapps 及其 opengl/vulkan/imgui
依赖）并自动 `final`：

```bash
make -C hardwares/nvidia/orin.nano/system projs 3dapps HW=orin.nano ARCH=aarch64
make -C hardwares/nvidia/orin.nano/system sd HW=orin.nano ARCH=aarch64
```

只跑 `make -C system x` 不会编入 `/apps/opengl` 下的 3D 应用。
- **UP/SMP 都只产出 `kernel.bin`**：`config.mk` 两个分支的 `KERNEL_VARIANT` 都是空，
  `make.rule` 的 objcopy 写死 `kernel.bin`；`kernel_up.bin` 只是磁盘上的陈旧手工件
  （`autoboot.py:127-129` 也记了这点）。要测 UP 就 `make -C kernel SMP=no` 之后**立刻**把
  `kernel/kernel.bin` 拷到 `efi/kernel.bin`。
- `make -C efi` 的 `kernel` 目标**只是 `cp -p ../kernel/kernel.bin kernel.bin`**，不编译内核。
- 改内核 CFLAGS（如 `WATCHDOG=1`）**不会触发重建**（dep 不跟踪 CFLAGS）→
  `rm -rf bsp/aarch64/orin.nano_up`（或对应目录）强制重编。
- **GPU 核镜像 ops.cubin**（用 nvcc 离线编译，见 1 章）：

```bash
REPO=projects/kuda
nvcc -arch=sm_87 -cubin \
  -o $REPO/cubin/ops.cubin $REPO/scripts/ops_all.cu
```

  `ops_all.cu` 是给 nvcc 的聚合 TU（`nvcc -cubin` 只吃单文件）。核数上限
  `KUDA_MAX_KERNELS 128`（`projects/kuda/libs/kuda/src/internal.h`）与
  `KUBIN_MAX_KERNELS 128`（`cubin.h:21`），超了 `kuModuleLoad` 直接失败。
  `efi` 从 `projects/kuda/cubin` 把 cubin 打进 initramfs 的 `/fs/kuda`。
- **cubin 必须用当前 `ops_all.cu` 重编。** 旧镜像会静默丢掉多 x prefill 核
  （`q4k_gemvc8r` / `q4k_gemvc6r`），引擎 prefill 回落单列——24 token 散文场景实测 186 ms vs
  76 ms，而 decode 不受影响。用 `cuobjdump -res-usage` 验：函数数不得超过 `KUDA_MAX_KERNELS`
  的 128 核上限，且不能有 `_Z…` 修饰名。系统构建会把它装成 `/models/ops.cubin`。
- **llm**：`make -C projects/llm HW=orin.nano ARCH=aarch64`（头文件顺序 gguf → tok → engine → bin）。
  构建产物进入 `system/build_aarch64/orin.nano/rootfs/bin/llm`；编完还需执行
  `make -C hardwares/nvidia/orin.nano/system final` 和 `system sd` 才会进入 rootfs 镜像。
  打包前确认 `hardwares/nvidia/orin.nano/system/build_aarch64/bin/llm` 是自己那份（按 size/mtime 认）。
- **kllm**：已加入默认 `projects/Makefile` 的 `DIRS`，`make -C hardwares/nvidia/orin.nano/system projs`
  会默认构建并安装 `rootfs/bin/kllm` 与 `rootfs/models/kllm_ops.cubin`，无需单独选项目；
  `make -C hardwares/nvidia/orin.nano/system projs kllm` 只构建 kllm，直接构建为
  `make -C projects/kllm HW=orin.nano ARCH=aarch64`，cubin 用
  `sh projects/kllm/scripts/build_cubins.sh`（nvcc sm_87）生成。Makefile 对不支持的非 KUDA
  HW 目标自动跳过，不影响默认全项目构建。
- **共享 `system/basic/**/aarch64/*.o` 不是 per-HW**：别的机器构建会覆盖（曾导致 init.o 被污染、
  启动卡在 `init: /sbin/sdfsd [ok]` 之后）。判据是看 `.d` 文件里的 `build_aarch64/<HW>/include`
  路径，并在打包前 `strings` 一下 staged 的 `sbin/init`。

---

## 3. 外部 rootfs 策略与 SD / USB 启动路径

当前树默认已经启用外部持久 rootfs，不需要再手动解除旧文档里的“三重锁定”：

- 机器源 `system/etc/basic/kernel/kernel.conf`：`rootfs = sd`（默认从外部持久介质启动；
  Orin NX 的 system 构建用 `ROOTFS_POLICY ?= auto` 覆写为 `rootfs = auto`，按启动介质
  优先尝试 SD/USB 后端）。
- `efi/Makefile`：`SELF_ROOT ?= 0`，默认把 staged 的 kernel.conf 原样打进 initramfs；
  只有 `SELF_ROOT=1` 才改写为 `rootfs = self`（RAMFS 自启动测试、不 switchroot）。
- 持久化 profile 已在树里：`system/etc/{basic,gui,xwin}/init.rd`，由对应的
  `make basic|gui|x` 拷进 `system/build_aarch64/etc/init.rd`（`make x` 是完整 xwin 桌面）。
- `sbin/sdfsd` 已在 `efi/Makefile` 的 boot-essential 清单里；SD 后端实现是
  `system/libs/bsp/src/bsp_sd.c`（`bsp_sd_init()` / `bsp_sd_init_physical()`）+
  `bsp_sdmmc.c`（Tegra234 **SDMMC1**，标准 SDHCI + Tegra vendor 寄存器，polled PIO，
  25MHz、不做 UHS/1.8V tuning，自述 hardware-unverified）。boot RAMFS profile 已启动一次性
  `sdprobe`。
- boot RAMFS profile 中的 `usbhostd` 以 `--no-msc-mount` 启动：USB rootfs 探测期间不启动
  FAT32 automount，避免与 `sdfsd` 争共享 MSC 传输；`init.c` 在 **非 USB root**（SD/NVMe/self）
  switchroot 后发送 `USBMSC_CMD_AUTOMOUNT=1` 重新启用 U 盘自动挂载。因此 SD rootfs 路径不受影响。

USB / SD 持久 rootfs（同一张卡）：

- `make -C hardwares/nvidia/orin.nx/system x`（需要 3D 应用时按第 2 章构建并 `final`）+
  `make -C .../system sd` 生成 `root_aarch64.img`（512MB ext3），
  `make -C .../efi SELF_ROOT=0` 生成 `rootfs=auto` 的 initramfs。
- rootfs 写入最后一个 MBR 分区，ESP 放置 loader、内核与 initramfs，UEFI 选择本地可移动
  设备启动；串口判据见第 5 章。
- 使用能在 USB2 根口路径上稳定枚举的 USB rootfs 介质。

---

## 4. 制作 SD 卡

分区与 Q8B 同构（MBR，p1 FAT32 ESP + p2 ext3），差别只在 **loader 找文件的路径名**。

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

### 4.1 EFI 分区（p1）

```bash
sudo mkfs.fat -F32 -n EFI /dev/sda1
sudo mount /dev/sda1 /mnt/efi
sudo mkdir -p /mnt/efi/EFI/BOOT /mnt/efi/orin
sudo cp efi/BOOTAA64.EFI   /mnt/efi/EFI/BOOT/BOOTAA64.EFI
sudo cp efi/kernel.bin     /mnt/efi/orin/KERNEL.BIN
sudo cp efi/initramfs.img  /mnt/efi/orin/INITRAMFS.IMG
sync; sudo umount /dev/sda1
```

若使用压缩版 `efi/initramfs.img.lz4`，复制为 `/mnt/efi/orin/INITRAMFS.IMG.LZ4`
（loader 先试 `.LZ4`，再试 `INITRAMFS.IMG`；两者不要同时放）。

loader 的**本地**候选（`efi/main.c` 的 `sfs_lz4_name()` / `path_name()`）按顺序是：

- 内核：`\orin\KERNEL.BIN` → `\KERNEL.BIN` → `\EFI\BOOT\KERNEL.BIN`
- ramfs：`\orin\INITRAMFS.IMG` → `\INITRAMFS.IMG` → `\EFI\BOOT\INITRAMFS.IMG`
  （`.LZ4` 变体先试）

README 的部署段（`README.md:121-131`）也是这个布局，并注明"loader 也接受 `\KERNEL.BIN` /
`\EFI\BOOT\KERNEL.BIN`"。找不到就直接 `[uefi] FATAL: KERNEL.BIN not found`。

### 4.2 system 分区（p2）

```bash
sudo mkfs.ext3 -b 4096 -I 128 /dev/sda2
sudo mount /dev/sda2 /mnt/system
# 持久 rootfs 必须带这些空挂载目录（staged 树只有文件；make sd 会自动建）
for d in boot dev tmp mnt proc sys home home/root home/misa; do
  sudo mkdir -p /mnt/system/$d
done
sudo chmod 0777 /mnt/system/tmp /mnt/system/mnt
sudo cp -rf system/build_aarch64/* /mnt/system/

# 可选：离线模型
sudo mkdir -p /mnt/system/models
sudo cp <models-dir>/{llama,model,g4}.gguf /mnt/system/models/
sync; sudo umount /dev/sda2
```

也可直接生成完整镜像：`make -C system x && make -C system sd`（`ROOTFS_MB` 默认 512，
含上述空目录），然后把 `root_aarch64.img` `dd` 到 `/dev/sda2`。

- ext3 必须 `-b 4096 -I 128`（256 字节 inode 会让 ext3 库出错）；`mke2fs` 那条 2038 警告属预期。
- **rootfs 必须是最后一个起始 LBA 非零的 MBR 分区**：选择规则在共享库
  `system/basic/libs/sd/src/partition.c`，不检查 `os_type`、**不读卷标**，所以 p2 之后不要再加分区。
  （GPT 卡会取第一个类型 GUID 命中 rootfs 的分区，Radxa OS 那种带 `config` 分区的 GPT 卡会被劫持，
  细节见 Q8B 那份的排查章节。）

### 4.3 拔卡前校验

```bash
sudo fsck.fat -n /dev/sda1; sudo fsck.ext3 -fn /dev/sda2
sudo fdisk -l /dev/sda | tail -6
sudo mount -o ro /dev/sda1 /mnt/efi; sudo mount -o ro /dev/sda2 /mnt/system
sudo find /mnt/efi -type f | sort
sudo mount -o loop,ro /mnt/efi/orin/INITRAMFS.IMG /mnt/img
sudo grep -n '^rootfs' /mnt/img/etc/kernel/kernel.conf    # sd/usb 等外部策略，不是 self
e2ls -l /mnt/img:/sbin | grep -E 'sdfsd|switchroot'      # SD 后端要在
e2ls -l /mnt/img:/drivers/orin.nano | grep -E 'gpud|ga10bd|sdprobe'
sudo umount /mnt/img
sudo head -3 /mnt/system/etc/init.rd                      # 持久化 profile 要在
ls /mnt/system/drivers/orin.nano/{gpud,g2dd,ga10bd}      # GPU 加速守护要在
ls /mnt/system/fs/nvidia/ga10b | head                    # GA10B 固件要在
ls /mnt/system/apps/opengl/ocean                         # 3D 应用（按第 2 章构建）要在
sudo sha256sum /mnt/efi/EFI/BOOT/BOOTAA64.EFI /mnt/efi/orin/{KERNEL.BIN,INITRAMFS.IMG}
sudo umount /mnt/efi /mnt/system
```

---

## 5. 启动测试

### 5.1 预期串口输出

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

init: rootfs selected=<sd|usb> bootnet=0
switchroot: bootfs pid=12 /boot
[/dev/tty0] login:
```

USB 持久 rootfs 会先出现 `[uefi] boot source=usb`、`usbhostd: msc claimed dev=...`、
`sdfsd: usb rootfs partition lba=...` 与 `init: rootfs selected=usb bootnet=0`；SD rootfs
对应 `selected=sd`。

### 5.2 判定

| 看到 | 结论 |
|---|---|
| `orin: gic boot-core=0 gicr=6/6` | GIC 亲和性完整；不满会打 `WARNING gicr affinity match incomplete`（MPIDR 表不匹配） |
| 每个从核都有 `orin: PSCI CPU_ON core N … ok` | SMP 正常；缺哪个就是那个核起不来 |
| `init: rootfs selected=sd bootnet=0`（或 USB rootfs 的 `selected=usb`） | 外部 rootfs 挂载成功；只有所有后端失败时才会落到 rescue console |
| `[/dev/tty0] login:` **只出现一次并等待输入** | 启动完成，串口输入可用 |
| `gpud: resident GA10B service at /dev/gpu (bring-up on first open)` | GPU 服务常驻就绪 |
| `orin g2d: VIC 2D path available` / `orin g3d: GA10B bring-up OK` | xwin profile 已启用 VIC 2D 与 GA10B 3D；缺 GPU 固件或未用 `x` profile 时回退 CPU |

当前树**默认** `rootfs = sd` / `SELF_ROOT = 0`：boot RAMFS profile 跑完后 init 选择外部 rootfs
并 switchroot；没有可用持久 rootfs（或显式 `SELF_ROOT=1`）时才回退到 boot RAMFS 的串口 rescue
console，`root`/`root` 登录调试串口。

---

## 6. 跑 3D 与 LLM 测试

### 6.1 GPU 服务

`gpud` 是常驻的 GA10B 独占服务（`system/drivers/gpud/gpud.c`），由 profile 起：
`@/bin/ipcserv /drivers/orin.nano/gpud /dev/gpu`；开机空闲、**第一次 OPEN 才 bring-up**，
所有请求串行、单 VM / 单 compute channel / 同步 launch，每个客户端 4GB GPU VA 窗口。
日志：`gpud: client pid N opened (idx …)` / `released (idx …)` / `died, reclaiming session`。
`devcmd /dev/gpu` 支持 `stat`、`pipeline on|off`、`memclk on|off`、`prof on|off|reset|dump`。

### 6.2 3D 测试

按第 2 章构建 3D 应用并执行 `final`/`sd` 后，rootfs 包含 `/apps/opengl/ocean/ocean` 等应用。
启动到 xwin 桌面后，在 xterm（或板端 shell）中运行：

```sh
cd /apps/opengl/ocean
./ocean fpslog
```

- 可选参数：`scale2`（1/2 分辨率渲染）、`nohud`（关闭 HUD）、`check`（冻结时间并打印固定
  frame hash）、`fpsfile:<path>`（FPS 写入文件）。
- 其他 3D 示例（按第 2 章构建全部 `3dapps` 后可用）：
  `/apps/opengl/colorglass/colorglass fpslog`、
  `/apps/opengl/teapot/teapot /tmp/teapot_fps 800 600`。
- 判定：窗口 HUD 显示 `Renderer: GPU`，画面持续渲染；`fpslog` 每秒打印 `ocean: fps=N`；
  串口/启动日志包含 `orin g2d: VIC 2D path available`、`gpud: client pid ... opened`、
  `ga10b: pgl tile rasterizer ready`、`orin g3d: GA10B bring-up OK`。
- 若 HUD 显示 `Renderer: CPU` 或日志为 `GA10B bring-up DECLINED`：检查 rootfs 是否含
  `/fs/nvidia/ga10b` 固件、`/etc/init.rd` 是否为 xwin profile（`VIC2D_ENABLE=1`、
  `GA10B_ENABLE=1`）、`/dev/g2d` 与 `/dev/gpu` 是否存在。
- 加速边界：2D 由 VIC 承担大块 1:1 blit、90/180/270 旋转与 scan-out 推送，其余操作走 NEON；
  3D 由 GA10B portablegl 编译路径承担可映射到预编译内核的三角形/RGBA8 程序，不支持的
  shader/模式回落 CPU。

完整 3D 应用实测结果（除注明外均为 3840x2160）：

| 应用 | 实测结果 | 加速路径 |
|---|---|---|
| `opengl/ocean` | 20-22 FPS | GPU compute，符合 18-23 FPS 基线 |
| `opengl/cube` | 317-341 FPS @640x480 | GPU，处于 234-401 FPS 基线范围 |
| `opengl/teapot` | 112 FPS @640x480，64 FPS @800x600 | GPU |
| `opengl/colorglass` | 23-24 FPS | GPU |
| `opengl/macgl` | 26-28 FPS | GPU（`Renderer: GPU`） |
| `opengl/grass` | 2 FPS | GPU shader；全屏重计算 |
| `opengl/pixar` | 1 FPS | GPU shader；全屏重计算 |
| `opengl/tuner` | 3-4.6 FPS | GPU（`Renderer: GPU`）；ray-march 重计算 |
| `opengl/imgui_demo` | 117 FPS @640x480 | 正常运行 |
| `opengl/3ddemo` | 520-585 FPS @640x480 | GPU（`interp_vs=0`），全部绘制在设备上 |
| `opengl/matrix` | 60.9 FPS @4K | GPU（`gpu_draws=608`，`interp_vs=0`） |
| `opengl/Fireworks` | 49.4 FPS @4K | GPU（`gpu_draws=514`，`interp_vs=0`） |
| `opengl/bricks` | 229 FPS @608x400，18.8 FPS @4K | GPU compute；砖块命中表打包进 16x16 RGBA8 纹理 |
| `opengl/rainwin` | 6 FPS @4K | GPU compute；冷启动编译约 3 s（`ga10b: MAP`，text 364592 字节） |
| `vulkan/vkinfo` | 通过 | 识别到 EwokOS GPU (V3D)、Vulkan 1.3.0 |
| `vulkan/vktest` | 90/90 API 检查通过，GPU compute PASS | GPU saxpy/matmul/math 约 0.14 ms/dispatch，CPU 约 84 ms |
| `vulkan/vkteapot`、`vktuner` | GPU | vkteapot 97-191 FPS；vktuner 1.8-2.3 FPS @4K（`renderer=GPU`） |
| `vulkan/vkfonts`、`vkmatrix`、`vkolddisp` | GPU | vkfonts/vkolddisp GPU 内核；vkmatrix 通过 compute 探测（GPU rain + HUD） |

`EWOK_VULKAN_CPU=1` 仍可强制回退 CPU Vulkan 后端。

### 6.3 模型来源

- **NFS**（`nfsfsd` 二进制已打进 initramfs，但**没有任何 profile 起它**，要手工起）：

  ```sh
  /bin/ipcserv /drivers/nfsfsd /mnt/nfs <host-ip>:/path/to/nfs-orin
  cd /mnt/nfs
  ```

- **卡上离线**：`/models/*.gguf`（第 4.2 步拷进去的）以及 `/models/ops.cubin`（系统构建安装）。

### 6.4 LLM 测试

1. 构建并写入 rootfs（在仓库根目录执行；Orin NX 将 `orin.nano` 换成 `orin.nx`）：

```sh
make -C projects/llm HW=orin.nano ARCH=aarch64
make -C hardwares/nvidia/orin.nano/system final HW=orin.nano ARCH=aarch64
make -C hardwares/nvidia/orin.nano/system sd HW=orin.nano ARCH=aarch64
```

2. 板端检查文件与 GPU 后端：

```sh
ls -l /bin/llm /models/ops.cubin /models/llama.gguf
/bin/llm --selftest /models/ops.cubin
```

`--selftest` 应输出 `selftest: N passed, 0 failed`；`--gen` 启动时应看到
`llm: device 0: Orin Nano (GA10B)`（缺 GPU 固件或 cubin 不匹配时会退回 KUDA CPU/sim）。

3. 运行单轮生成（模型放在 `/models`，或按 6.3 挂 NFS）：

```sh
export LLM_PB=8            # prefill 批大小，默认 8
export LLM_Q4F=2           # 只对 Gemma
/bin/llm --gen /models/llama.gguf --cubin /models/ops.cubin \
  --ctx 512 --ignore-eos --tokens 96 \
  --prompt "Explain in one paragraph why the sky appears blue during the day."
```

- 正常输出：生成文本 + `[N prompt tok, M gen tok, prefill ... ms, decode ... ms (... tok/s), finish=...]`；
  串口日志出现 `gpud: client pid ... opened`。
- 性能/自检：`/bin/llm --bench /models/model.gguf --cubin /models/ops.cubin --ctx 2048 --pp 128 --tg 16`
  输出 prefill/decode tok/s；交互模式 `/bin/llm /models/llama.gguf --cubin /models/ops.cubin --ctx 2048`
  用 `exit`/`quit` 退出。
- cubin 由系统构建装进 rootfs 的 `/models/ops.cubin`（取自 `projects/kuda/cubin`）；
  引导镜像自己那份仍在 `/fs/kuda`。
- **板端 shell 没有 `unset`**，而且 `export X=`（空串）会让引擎 `atoi("")==0` → 静默把配置改错；
  每轮必须**显式**设成目标值。其他旋钮：`LLM_MX`（0=强制回落单列）、
  `LLM_MXCHECK=1`（板上核自检）、`KUDA_GEMV_WARPS`（默认 1024）。
- 发送长命令前先确认串口链路能完整回显；截断时板端只会报 `not found`。

---

## 7. 预期结果

### 7.0 最终三模型基准与带宽上限

使用最终 `llm` 与 nvcc `ops.cubin`，在本板运行
`--bench <model> --cubin <cubin> --ctx 2048 --pp 128 --tg 16` 的实测结果：

| 模型 | pp128 tok/s | tg15 tok/s | 每 token 有效权重 | 有效 decode 带宽 | 占 102.4 GB/s roofline |
|---|---:|---:|---:|---:|---:|
| Llama-3.2-1B | 282.27 | 101.93 | 0.745 GiB | 81.5 GB/s | 79.6% |
| Qwen3-4B | 90.68 | 30.65 | 2.320 GiB | 76.4 GB/s | 74.6% |
| Gemma-4-E4B | 64.91 | 23.06 | 2.816 GiB | 69.7 GB/s | 68.1% |

- `tg15` 为短上下文 decode 结果；同一最终产物在 1000-token 长上下文下的结果约为
  99.2 / 29.5 / 21.5 tok/s，无性能回退。
- 有效权重包含全部 transformer 权重与绑定的输出投影；Gemma 的 1.8 GiB 逐层 embedding 表
  只按每 token 读取一行（7392 B）计入，不按整表计算。
- decode 明显受带宽限制但未达到 roofline：实测有效带宽为 102.4 GB/s HBM roofline 的
  68-80%（约 97 GB/s 单核实测上限的 72-84%）。Llama 最接近，Qwen 与 Gemma 仍有较大差距，
  主要来自 attention、norm/PLE 与 kernel launch 开销。

下面按场景统计的表为早期多 x prefill 基线，保留用于场景定义；当前最终基准以 §7.0 为准。

| 模型 | 场景 | prompt tok | prefill tok/s | decode tok/s |
|---|---|---|---|---|
| Llama-3.2-1B | 散文生成 | 24 | 282 | 99.9 |
| | 重复句 | 26 | 292 | 100.0 |
| | 数数 | 21 | 226 | 100.5 |
| | 多轮对话 | — | — | 93.9 |
| Qwen3-4B | 散文生成 | 22 | 65 | 31.6 |
| | 重复句 | 24 | 87 | 31.5 |
| | 数数 | 20 | 81 | 31.5 |
| | 多轮对话 | — | — | 31.2 |
| Gemma4-E4B | 散文生成 | 22 | 48 | 21.1 |
| | 重复句 | 25 | 60 | 21.1 |
| | 数数 | 21 | 49 | 21.2 |
| | 多轮对话 | — | — | 20.6 |

### 7.1 场景定义

| 场景 | 实际 prompt（喂给模型的就是这个） | 参数 | 测什么 |
|---|---|---|---|
| 散文生成 | "Explain in one paragraph why the sky appears blue during the day." | `--ctx 512 --tokens 96` | 高熵自由文本 |
| 重复句 | "Repeat this sentence five times: The quick brown fox jumps over the lazy dog." | `--ctx 512 --tokens 64 --ignore-eos` | 低熵重复，强制生成满 64 token |
| 数数 | "Count from 1 to 30 separated by commas." | `--ctx 2048 --tokens 16` | 短生成、长上下文 |
| 多轮对话 | 6 轮对话（`@dialog.txt`） | `--dialog --ctx 1024 --tokens 96` | 长上下文累积后的 decode |

### 7.2 相对优化前的加速

prefill 绝对耗时：Llama 197/212/174 → 85/89/93 ms（2.37×/2.41×/1.83×）；Qwen 675/735/617 →
341/276/248 ms（1.97×/2.73×/2.49×）；Gemma 830/1044 → 459/415 ms（1.91×/2.81×）。Qwen 的 decode
同启动 +5.4%。全部输出文本正确。

### 7.3 归一后可见的规律

- **decode 三个场景几乎一致**（Llama 99.9/100.0/100.5、Qwen 31.6/31.5/31.5、Gemma 21.1/21.1/21.2）
  ——每 token 读固定权重量，纯粹带宽受限，与内容无关。
- **prefill 随批次对齐波动大**：Qwen 重复句 24 token = 3 个满批（8+8+8）得 87 tok/s，散文生成
  22 token = 8+8+6（末批只有 6 列）掉到 65 tok/s。末批不满是直接损失。
- **批量只换来 2–2.9× 而非 8×**：T=8 理论上每 token 权重读取量应降到 1/8，差出的部分是多 x GEMV
  相对单列 GEMV 的带宽损失（21.0 vs 69.4 GB/s）。

### 7.4 数据说明

- 多轮对话**没有 prefill 数值**：驱动只报 decode 阶段，且三模型完成的轮数不同（Llama 到第 4 轮、
  Qwen/Gemma 只到第 1 轮），跨模型不可直接比。
- **Gemma 三个场景各自独立复位测得**（4.64GiB 模型同启动二次加载会 `device alloc failed`），故
  Gemma 三行之间不构成同启动对照；Llama 和 Qwen 是同一启动内跑完的。
- **跨启动数字不可比**（板漂移约 20%），只认同启动 A/B。

### 7.5 prefill 分项（消融法实测）

基准：Llama，24 prompt token，`LLM_PB=8`，复位后板子，79.3 ms。

| 成分 | 耗时 | 占比 | 依据 |
|---|---|---|---|
| gemv q4k | ~42.8 ms | 54% | 消融 51.0/94.0 ms（长跑板），按比例折算 |
| gemv q6k | 15.6 ms | 20% | 消融 BASE 79.3 → NOQ6 63.7 ms |
| rmsnorm | ~2.6 ms | 3% | 消融 BASE 81.3 → NONORM 78.7 ms，小于 BASE 离散 6.1% |
| 其余 | ~18.3 ms | 23% | 残差 |

**GEMV 合计约 74%，核工作量主导。** 一次 prefill 共 750 次发射：gemv q4k 336、rmsnorm 140、
gemv q6k 64、add/mul/silu 64、attention 64、rope 56、emb row 24、lm_head 1、argmax 1。

| 类别 | 发射数 | 消融节省 | 每次发射工作量 |
|---|---|---|---|
| rmsnorm | 140 | 2.6 ms | 18.6 us |
| gemv q4k | 336 | 51 ms | 152 us |
| gemv q6k | 64 | 15.6 ms | 244 us |

相差 13 倍，**不能拿单个小核的消融残差去解全局固定成本**。

### 7.6 测量方法

- **消融法（可靠）**：把某类核的入口置空（仅计时，输出错误），测非 prof 端到端 prefill 差值。
  只在 GPU 段加门（单源 `.cu` 里 SIM 段在前，首匹配正则会加错段）、**正向确认变体 md5 ≠ 基线**、
  部署到板端已缓存的文件名、非 prof 端到端 A/B 交错排列。
- **核级 A/B 禁用 `--prof`**：它每次发射都同步，开销实测约 170 us/launch，淹过待测效应；
  `--tokens 1` 可读纯 prefill 的 GB/s。
- 同一 BASE 配置在长跑板 94.0 ms、复位后 81.3 ms，差 14%。比值跨启动有效，绝对值不可比。

### 7.7 已排除的瓶颈假设

| 假设 | 排除依据 |
|---|---|
| ALU 指令数 | 探针去掉主循环 63% 指令（434→160 条，IMAD 211→1），prefill 93.3→96.7 ms，慢 3.6%，3/3 轮一致 |
| 张量管线 | T=1 单次 202 us vs T=8 单次 301 us，8 倍乘加只多 1.5 倍时间 |
| DRAM 带宽 | q4k 有效 32.2 GB/s、q6k 约 19–22 GB/s，lm_head 92.45 GB/s，上限约 97 GB/s |
| 占用率 16→20 warps | block 256/288/320 三点 A/B 全平（256: 79/80/93，288: 90，320: 91/93 ms） |
| 占用率 24 warps | PB=6（110 ms）vs PB=8（93.3 ms），但受批次数混淆，未证实也未否证 |
| digit 表构建 | 消融测得约 3% |
| 发射开销 | q6k 64 次发射省 15.6 ms；若发射主导最多值 64×57 us ≈ 3.6 ms，实测 4.3 倍 |
| 硬件计数器诊断 | BSP 的 PMU 只做 Falcon 固件/IRQ，无性能计数器 |

**GEMV 核占 74% 但瓶颈仍未定位。**

已撤回的判断：

1. "被 ALU 发射锁住"（据 SASS 6.8 指令/IMMA）——探针实测推翻。指令占比 63% 不等于时间占比 63%。
2. "prefill 发射受限，L=57 us 占 46%"——q6k 消融推翻。错误根源是把 NOQ4 剩余的 43 ms 全归给发射
   开销，其中含 414 个非 GEMV 核的真实工作量。

### 7.8 尚未检验的方向

**访问模式。** lm_head 是 T=1（无 digit 表、8016 blocks、92.45 GB/s），多 x 核是 T=8（每 block
619 条 prologue 建表、128 blocks、32.2 GB/s）。待做：同核同 T、只改 N 的扫描，N 从 2048 到 8192，
看 GB/s 是否随 blocks 数上升。若上升，说明 128 blocks 填不满 8 SM（每 SM 2 驻留 = 16 槽，仅
8 波），增加并行度即杠杆。

已知约束对：

- 减少批次数被 shared 内存卡住：BT = T·SEG·4·32·8 字节。T=8/SEG=4 已占 32,768 B；T=24/SEG=4 需
  98 KB，超 48 KB 静态上限。SEG=2 虽把 shared 降到 17,536 B，但寄存器仍 100，blocks/SM 不变
  （仍 2），且多屏障。
- `__launch_bounds__` 有两种空操作：shared 超预算时编译器不压寄存器；或压不到目标寄存器数。
  必须先算资源再编，并验 REG 是否真动。

---

## 8. 产物、备份与验证状态

| 项 | 状态 | 说明 |
|---|---|---|
| 构建链（kernel / system / efi / cubin / llm） | ✅ 已交付 | 按第 1–2 章构建 |
| loader 本地路径候选 | ✅ 已交付 | `efi/main.c` 的 `sfs_lz4_name()` / `path_name()` |
| SD 后端 | ✅ 已交付 | `sbin/sdfsd` 已打进 initramfs，后端为 `bsp_sd.c` + `bsp_sdmmc.c` |
| 外部 rootfs 启用 + switchroot | ✅ 已交付 | 默认 `rootfs = sd` / `SELF_ROOT = 0`；Orin NX 构建默认 `rootfs = auto`（SD 槽 / USB 读卡器均可启动） |
| 持久化 profile（`/etc/init.rd`） | ✅ 已交付 | `system/etc/{basic,gui,xwin}/init.rd` 由 `make basic|gui|x` 拷入 rootfs |
| GPU 服务与 cubin | ✅ 已交付 | `gpud` 常驻，cubin 从 `/models/ops.cubin` 加载 |
| 三模型基准 | ✅ 已记录 | 见第 7 章 |

备份与产物：重编前先整目录备份 `hardwares/nvidia/orin.nano/{kernel,system,efi}` 的构建输出；
GPU 固件在 `GPU_FW_DIR`（**不在 git**），cubin 在 `projects/kuda/cubin`（仓库里有已提交件，
但 A/B 基线要用 NFS 上那份 md5 `f6a201907aca312f483d957fac0ef981` 的 `ops104.cubin`）。

### 8.1 算子逐位对拍（opseq）

`projects/kuda/tests/opseq/` 是板端算子对拍器：同一组输入分别喂给两份 cubin（nvcc 与
kudacc），逐字节比较输出。

```bash
make -C projects/kuda/tests/opseq ARCH=aarch64 HW=orin.nano
# 产物落 system/build_aarch64/orin.nano/rootfs/bin/opseq，暂存到 NFS 后：
/mnt/bin/opseq <nvcc.cubin> <kudacc.cubin> [名字子串] [swap]
```

要点（都是踩过的坑）：

- **必须带宿主参考校验**。只比 A/B 会把"两边都错"判成 bit-exact：输出缓冲预置 0 而核
  根本没写时，A/B 都是 0。`ref_elem_add/ref_elem_mul/ref_scale/ref_q4k_row` 就是为此加的。
- 缓冲用 `malloc` 不要用大栈数组（板端线程栈远小于 3×32KB）。
- 每次覆盖暂存 cubin 后**重挂 `/mnt`**，否则板端 NFS 缓存的旧尺寸会让装载报 rc=200（见 9.3）。
- 报告里 `nbig(rel>1e-5)=0` 且 maxULP 个位数 = 只差超越函数近似；`nbig` 大 = 结构性错误。
  ULP 距离在跨零/异号处会失真，所以同时看 `nbig` 与 `maxrel`。
- 配套宿主工具 `projects/kudacc/tests/dump_sass.py <cubin> <kernel>`：不需要 nvdisasm 就能
  反汇编 sm_87，字段位置取自 `nv_sass.c` 并与 `nv_emu.c` 的独立解码交叉核对；未知 opcode
  打印原始字而不中断，因此 SHFL/BAR/LDS/STS 也看得见。

### 8.2 kudacc 与 nvcc 的效率差距：确证根因与实现范围

实测 A/B（Llama-3.2-1B-Instruct-Q4_K_M，模型 NVMe 直读，同一 llm 二进制，
`--gen <gguf> --cubin <path> --prompt Count --temp 0 --tokens 64 --ignore-eos`，**不带 --prof**）：

| 产物 | prefill | decode | tok/s |
|---|---|---|---|
| nvcc | 71 ms | 879 ms | 71.70 |
| kudacc（含 sticky B0 等待） | 11738 ms | 68733 ms | 0.92 |
| kudacc（移除 sticky，基线） | 3431 ms | 22426 ms | 2.81 |
| kudacc（+字节折叠+常量寄存器+字索引化简） | 2988 ms | 19595 ms | 3.22 |
| kudacc（+调度 LAT=15，仅化简独立指令） | 2903 ms | 18904 ms | 3.33 |
| kudacc（三项纯 codegen 优化） | 2988 / 2988 ms | 19595 / 19616 ms | 3.22 / 3.21 |
| **kudacc（+调度 ALU=6/PRED=13/WIDE=13，当前保留档）** | **2806 / 2774 / 2774 ms** | **18134 / 18031 / 18043 ms** | **3.47 / 3.49 / 3.49** |
| kudacc（+访存记分板 B5→B0，已回退） | 2724 ms | 18013 ms | 3.50 |

**测量可靠性说明（重要）**：基线臂在交替 A/B 中三次独立运行给出
2.80 / 2.81 / 2.81 tok/s，极稳定。优化档成功运行两次（3.47、3.50），
但随后出现**两次间歇性挂死**（一次在 `147 tensors` 之后、一次在
`load token_embd.weight` 途中），而基线臂从未挂死。
板端 md5 已核对：`abA=2b694297…`（基线）、`abB=d93112f1…`（优化档），
与宿主完全一致，**排除了产物拷错/NFS 陈旧**。
由于 B5→B0 改动把访存移到了后端注释称为"serial scoreboard"的 B0，
存在与硬件特殊语义冲突的可能，故**回退该改动，保留不含它的 3.47 档**
（md5 `330deed14b54b40d2923176028125bd0`，源码 `/tmp/nv_verified_347.c`）。
3.47 与 3.50 之差（1.009×）本就在单次测量噪声内，回退不损失可信收益。
**挂死归因的修正（重要方法论教训）**：曾一度把调度器整体回退，理由是
"含调度器的产物 4 次挂死 vs 不含 0 次"。但按**精确产物**重新分账后：
- 纯调度器档 `330deed1…`：**3 次成功（3.47 / 3.49 / 3.49），0 次挂死**
- 门控精确等待档（mio 步长 15→6）：2 次挂死 —— 已知的跨区域覆盖漏洞
- B5→B0 附加档 `d93112f1…`：1 成功 1 挂死
- 纯调度器 + 对齐掩码档：1 次挂死

即挂死来自**附加改动**，不是调度器本身。把附加改动的失败归因于基座改动
是过度回退。**分账必须按产物 md5，而不是按"含某功能"的粗粒度集合。**

**最终保留档 = 三项 codegen 优化 + 纯调度器**，md5
`330deed14b54b40d2923176028125bd0`，源码 `/tmp/nv_verified_347.c`。
**可信收益：基线三次 2.80 / 2.81 / 2.81 → 保留档三次 3.47 / 3.49 / 3.49，
≈1.24×**，对 nvcc 71.70 的差距 **≈20.6×**。
仍回退的附加项：屏障轮转、精确消费者等待+步长 6、B5→B0、`fold_align_mask`
（后者对拍通过但端到端未验证，−291 指令，实现见 `/tmp/nv_sched_m1.c`）。
另：交替 A/B 中有一次 abB 命令被串口截断（丢 `/mnt/bin/llm --gen` 前缀），
该轮无效；**脚本 grep 会取到上一轮陈旧 tok/s 行，必须按时间戳核对**。

移除 sticky 带来 **3.05×**。三项 codegen 优化（见 8.2.3）再带来 **1.146×**
（decode 22426→19595 ms）。调度后处理（见 8.2.4）再带来 **1.078×**
（19595→18134 ms），访存记分板 B5→B0 再带来 **1.009×**（18134→18013 ms），
相对原始基线累计 **1.246×**。
所有档位对拍均为 `17 OK / 14 FAIL / 0 SKIP`，且**逐核 OK/MISMATCH 名单与基线完全相同**
（调度只改时序，不改数值）。差距 78× → 25.5× → 22.3× → 20.7× → **20.5×**。
当前产物 md5 `d93112f1fcdf62137c1ee160335cdede`，源码备份 `/tmp/nv_verified_350.c`。

#### 8.2.1 差距去向：per-kernel profile 实测（`--prof`，同轮同条件）

`--prof` 会对每次 launch 做 `kuStreamSynchronize`，所以绝对值低于不带 `--prof`
的吞吐（nvcc 71.70 → 27.73 tok/s），但**分布**是可比的：

| kernel 类 | nvcc calls / ms / us每call / GB/s | kudacc calls / ms / us每call / GB/s |
|---|---|---|
| gemv q4k | 3264 / 745.8 / 228.50 / **38.91** | 7104 / 17420.0 / 2452.15 / **1.98** |
| gemv q6k | 1056 / 323.4 / 306.25 / 23.87 | 1184 / 6526.5 / 5512.27 / 1.33 |
| lm_head | 64 / 152.1 / 2376.36 / 90.67 | 64 / 2967.2 / 46362.60 / 4.65 |
| rmsnorm | 2690 / 544.6 / 202.45 | 2178 / 135.4 / 62.15 |
| attention | 1056 / 241.4 / 228.60 | 1056 / 232.7 / 220.35 |
| 合计 in-kernel | **2410.9 ms** | **27715.6 ms** |

**97.1% 的 kudacc kernel 时间集中在三个 GEMV 类**，且带宽只有 nvcc 的
1/20 ~ 1/19。q4k_gemv 每 call 慢 **10.7×**、launch 数多 **2.18×**。
rmsnorm/attention/rope 这些核 kudacc 反而更快——所以优化必须打在 GEMV 上。

**保留档（四项优化，cubin md5 `330deed14b54b40d2923176028125bd0`）复测 `--prof`**
（2026-12-13 04:46:41，同轮同条件，decode 3.25 tok/s）：

| kernel 类 | calls | ms | 占比 | us/call | GB/s |
|---|---|---|---|---|---|
| gemv q4k | 7104 | 14751.1 | **65.7%** | 2076.46 | **2.34** |
| gemv q6k | 1184 | 4511.5 | **20.1%** | 3810.41 | 1.92 |
| lm_head | 64 | 2407.5 | **10.7%** | 37617.23 | 5.73 |
| add/mul/silu | 1056 | 295.8 | 1.3% | 280.08 | |
| attention | 1056 | 218.7 | 1.0% | 207.09 | |
| rmsnorm | 2178 | 116.1 | 0.5% | 53.28 | |
| rope | 1056 | 72.5 | 0.3% | 68.70 | |
| 合计 in-kernel | | **22469.0** | | | |

in-kernel 27715.6 → 22469.0 ms（**−19%**），但 **96.5% 仍在三个 GEMV 类**，
带宽仍只有 nvcc 的 1/16.6 ~ 1/12.4。瓶颈结构没变，必须继续打访存。

**访存并行的 SASS 实证（这是带宽差 16× 的直接原因）**：统计 q4k_gemv 每条
LDG 的控制字段——

- 保留档：13 条 LDG **全部** `wr=5 rd=5 wt=0x20`，即每条 load 先等自己的
  scoreboard 再发射 ⇒ **每 warp 只有 1 个在飞 load**。
- nvcc：170 条 LDG 中 164 条 `wr=4 rd=7 wt=0x00`，且带立即数偏移
  `[R4+0x14]`/`[R4+0x18]`… ⇒ 基址只算一次，**十几个 load 同时在飞**。

按 GA10B ~600 cycle 访存延迟、每 SM 16 warp 估算，1 个在飞 load 对应
~1.3 GB/s，与实测 2.34 GB/s 同量级；把在飞数提到 12~16 即可进入 nvcc 的
38.91 GB/s 区间。**所以关键不是指令数，而是 memory-level parallelism。**

#### 8.2.2 静态 SASS 实测：调度确实是问题（修正旧结论）

用 `projects/kudacc/tests/dump_sass.py` 的字段位置统计 49 个共有核：

| 指标 | nvcc | kudacc |
|---|---|---|
| 指令总数 | 35264 | 34709 |
| stall 周期总数 | 108463 | **467991（4.31×）** |
| 平均 delay | 3.08 | 13.48 |

**指令数几乎相同，stall 却是 4.31×**——旧版"不是调度问题"的结论错误。
从 nvcc 自己的 SASS 反推固定延迟 ALU 的 producer→consumer 间隔，**众数是 4 周期**
（FFMA 3984 次@4、LOP3 2409@4、IADD3 2012@4、IMAD 3036@5/1988@4）。
nvcc 也大量使用 delay=1（普通 ALU 27121 次@1，带 scoreboard 等待的 4949 次@1），
**所以 delay=1 本身合法**，一刀切降 delay 出错另有原因（见 8.2.4）。

**64 位结果的两半延迟不同**（从 nvcc SASS 实测，这是调度建模的关键）：
`IMAD.WIDE` 低半 → 首个消费者间隔众数 **5**（806 次）、次 6（328 次）；
高半 → 首个消费者间隔分散在 **8/9/11/12/13**（219/156/75/57/89 次），
其中 `IMAD.WIDE → IADD3(读高半)` 这一特定链众数是 **13**（72 次）与 9（57 次）。
而 `IADD3(高半) → LDG/STG` 间隔是 5（44 次）。
**把高半按低半的延迟覆盖，会让地址加法读到陈旧高半 → MMU trap。**

#### 8.2.3 GEMV 的两个 codegen 缺陷（SASS 实证）

1. **字节读取被展开成 12 条指令**——**已修复并上板验证**。
   `q4k_row_dot` 里每个 `q[l]`（uint8）在 `glsl.c: emit_ptr_read` 被写成
   `(b[BA>>2] >> ((BA&3)*8)) & 0xff`，后端一律用 `NV_MT_B32` 加载，于是每字节付出：
   `IADD3 / SHF>>2 / IMAD*4 / MOV / MOV / IMAD.WIDE / IADD3高半 / LDG / LOP3&3 / IMAD*8 / SHF>>sh / LOP3&0xff`。
   修复：`nv_backend.c` 的 `fold_byte_load` / `match_extract` / `match_scaled`
   在 NIR 层识别该惯用式，折叠成单条字节/半字宽 `load_ssbo(B, BA)`
   （`load_ssbo` 的索引本来就是字节偏移），用 `align_mul=1`（字节）/`2`（半字）
   标记宽度，发射端据此选 `NV_MT_U8` / `NV_MT_U16`。
   有符号点额外包 `(int(x)<<24)>>24`，该包装保留、其内层 mask 自行折叠，
   因此不需要传递符号性（不要试图用 `align_offset` 携带枚举，会破坏
   `align_offset < align_mul`  invariant）。
   实测静态指令数：q4k_gemv 487→421、q6k_gemv 437→383、q4k_row 436→370、
   全部 iq* 核同降；**上板 opseq `17 OK / 14 FAIL / 0 SKIP`，与基线逐项一致**。
2. **每次访存重算整个 64 位地址**——**已修复**。`ssbo_addr_pair` 原本
   `MOV R0,off / MOV R1,1 / IMAD.WIDE / IADD3高半` 共 4 条，其中乘以 1 纯属浪费。
   改为把常量 1 钉在 `NV_ONE_REG`（R4，kernel 入口初始化一次，
   `esc_reg` 与 `first_alloc` 相应后移），`IMAD.WIDE R0, off, R4, cb` 直接吃
   GPR 偏移，降到 2 条。叠加后 q4k_gemv 487→**394（−19.1%）**、
   q6k_gemv 437→356、vec_add 185→156、argmax 268→257，
   49 核合计 34709→**32458（−6.5%）**。
3. **`(x>>s)*2^s` 往返——已修复**。GLSL 的字索引 `b[BA/4]` 降级成 `(BA>>2)*4`，
   恒等化简把它改写成 `BA & ~3`，两条变一条掩码。
   **注意**：该改写会破坏 `fold_byte_load` 的索引模式，所以 `match_extract` 必须
   同时接受 `iand(BA, 0xfffffffc)` 形式；否则 q4k_gemv 从 394 反弹到 446。
   补上后：q4k_gemv 487→**391（−19.7%）**，49 核合计 34709→**32144（−7.4%）**。
4. **nvcc 的结构性优势尚未追平**：nvcc 算一次 64 位基址后
   **同一基址配立即偏移复用多次**（实测 `[R38+0x0]`、`+0x10`、`+0x20` … `+0x8c`），
   而 kudacc 每个元素都重算地址。要追平需要循环展开 + 地址强度削减 +
   LDG 立即偏移折叠，是下一个最大杠杆。
5. **`qk_h2f` 半精度转浮点是软件位运算**，约 30 条指令 + 3 个分支
   （SASS 里可见 `0x7f800000 / 0x3ff / 0x1f` 掩码与 BSSY/BSYNC）。
6. `q4k_row_dot` 用**单一串行累加器** `acc`，K 个 FFMA 形成相关链，
   链延迟直接决定每行耗时。每元素还有一次 `I2F`，与访存**共用同一个 B5 scoreboard**，
   把 nvcc 用 B0/B2/B3/B4/B5 重叠起来的流水串行化了。

#### 8.2.4 确证根因：inline asm 缺失 + BAR 无 scoreboard

kudacc 前端不支持 inline asm：`make check-ops` 的拒绝信息是
`skipping template 't4_run' instantiation: 976: undeclared identifier 'asm'`
（t6_run_at 同）。因此 nvcc 81 核里的 **32 个融合/变体核**在 kudacc 49 核里缺失：

- `q4k_gemv3r_rope_an` / `q4q6k_gemv3r_rope_an`（QKV 投影 + RoPE 合一）
- `attention_decode_gqa2` / `gqa3`、`q4k_ffn_an`、`route_topk`、`idx_scores`
- `q4k_gemvr` / `q4k_gemv3*` / `q4k_gemvc*r`、q6k 同族
- `wmma_gemm` / `tiled_gemm` / `tf32rate_gemm`

引擎找不到这些核就退化成多次独立 launch + 逐行标量反量化（`KUDACC_PORTABLE` 分支），
而 nvcc 走 `IMMA.16864.u4.s4`（一个 warp 拥 16 行，量化字直接作 A operand）。

要追平必须实现 inline PTX mma 支持，范围是四层：

1. **kfe 解析**：识别 `asm volatile("..." : "=r"(c[0..3]) : "r"(a[0..3]), "r"(b.x), "r"(b.y), "r"(z))`。
   **实测确认 kfe 目前完全没有 asm 支持**（`grep '"asm"|__asm__|S_ASM' src/kfe/` 零命中）。
   精确扩展入口：语句类型枚举在 `src/kfe/kfe.h:137-138`
   （`S_BLOCK, S_DECL, S_EXPR, S_IF, S_WHILE, S_DOWHILE, S_FOR, S_RETURN, S_BREAK,
   S_CONTINUE, S_SWITCH, S_CASE, S_DEFAULT`），需新增 `S_ASM` 及其操作数字段；
   解析分派在 `src/kfe/kfe_parse.c:1593` 的 `parse_statement()` 关键字 if 链
   （`return`/`break`/`continue`/`if`/`while`/`do`/`for` 同款写法）；
   当前 `asm` 落到 `kfe_parse.c:946` 的 `undeclared identifier` 报错，
   再由 `kfe_parse.c:2090` 的 `skipping template '%s' instantiation` 吞掉整个模板。
   目标形态固定为 `mma.sync.aligned.m16n8k64.row.col.s32.u4.s4.s32`（见 `q4k_gemv.cu` 的 `T4_IMMA` 宏），
   可先只支持这一条 mnemonic，不必做通用 PTX 解析器。
2. **codegen**：映射成一个携带 10 个操作数的 NIR intrinsic（GLSL IR 无张量核表示，需旁路）。
3. **nv_backend**：发射 IMMA.16864，按 m16n8k64 的 lane→fragment 布局分配寄存器。
4. **验证**：先单核 opseq 对拍，再 llm 端到端（对拍覆盖不到融合核，见 8.1 的教训）。

已实测关闭的杠杆（不要重复尝试）：

- **依赖感知调度后处理：结构已验证正确，延迟模型是唯一的错处。**
  在 `nv_asm_finish` 之后对 `asmb->w[]` 做寄存器依赖分析，把固定延迟 ALU 的
  blanket delay=15 降为按需值。**决定性 bisect（每次都强制 1500ms 复位）**：

  | SCHED_ALU_LAT | 静态 stall（49 核） | 上板 opseq |
  |---|---|---|
  | 6 | 237838 | `0 OK / 31 SKIP`（argmax trap） |
  | 10 | 289250 | `0 OK / 31 SKIP`（argmax trap） |
  | **15（不按延迟降档）** | **351497** | **`17 OK / 14 FAIL / 0 SKIP` 通过** |

  **结论：区域划分、跨块覆盖、mio 距离覆盖、store 覆盖、寄存器/谓词依赖跟踪
  全部正确；错的是延迟模型。** 进一步用 nvcc SASS 逐 opcode 标定
  （统计"结果被**下一条**指令立即消费时，nvcc 给**生产者**的 delay"）：

  | opcode | 生产者 delay 众数（立即消费） |
  |---|---|
  | FFMA / FADD / FMUL / FMNMX / LOP3 / SHF / IADD3 / SEL | **4**（次 5） |
  | IMAD | 5（次 4） |
  | IMAD.WIDE | 5（次 6） |
  | **ISETP** | **13（1595 次）** |
  | FSETP | 2 / 4 / **13** / 1 / 11 混合 |
  | MOV | 5（次 4） |
  | LDG / LDS / SHFL / MUFU / S2R | 2（靠 scoreboard，不靠 delay） |

  **真因：谓词写入延迟远长于 GPR 写入。** ISETP 需要 13，而模型给了 6，
  于是守卫指令 / SEL 读到陈旧谓词 → 分支到错误地址 → MMU trap。
  argmax 满是链式 ISETP/SEL 比较，所以它第一个炸。
  修法：`SCHED_PRED_LAT=13` 用于 0x00c/0x00b，`SCHED_ALU_LAT=6` 用于其余固定延迟 ALU。

  **delay 字段语义已判定为"发射后停"**：nvcc 相关 FFMA→FFMA 中生产者 delay
  恒为 4（2472/2474 次），消费者 delay 各异（4/1/2/5/6/3）——stall 挂在生产者上。

  **但 nvcc 的 4 不能直接搬过来**：逐 opcode 精确档（ALU=4、IMAD/IMAD.WIDE低半/MOV=5、
  setp=13，静态 stall 1.71×）上板仍 `0 OK / 31 SKIP`。
  **已验证可用的档位是 ALU=6 / PRED=13 / WIDE=13**（静态 1.60×，端到端 3.47 tok/s，
  产物 md5 `330deed14b54b40d2923176028125bd0`）。本后端的指令形式与 nvcc 不同，
  需要比 nvcc 众数多 1~2 周期余量。

- **访存屏障轮转（消除连续 load 互相等待）**：原本 `ct_mem/ct_mio/ct_shfl/ct_store`
  一律 `wr_bar=rd_bar=5` 且 `wt_mask=0x20`，于是**每笔 LDG 都要等上一笔**，完全串行。
  nvcc 实测轮转 B0..B5 做访存（wt_mask 0x1/0x2/0x4/0x8/0x10/0x20 都出现），让多笔 load 重叠。

  **硬件位宽约束（实测编码器确认）**：`wr_bar`/`rd_bar` 是 **3 位**（`nv_set_field(w,110,113)`，
  0..6，7=none），`wt_mask` 是 **6 位**（116..122）。所以**记分板只有 B0..B5**；
  一开始试着把访存放 B9..B13，被字段截断成 B1..B5，反而与收敛屏障撞车。
  收敛屏障 id 是 4 位（bits16..20，B0..B15），可以移到高位。
  正确做法：**`NV_BSSY_BASE` 从 1 改成 6**，收敛占 B6..B13（实测本产物最深到 B13），
  访存轮转 B0..B5，两者完全不交。

  实现：`g_mem_pending` 由单标志改成**屏障掩码**，`mem_bar()` 轮转 0..5；
  新访存只在该屏障仍 outstanding 时才等它（`wt_mask = pending & (1<<b)`），
  ALU/branch/sync 等整个掩码并清零；每个 kernel 入口重置掩码与轮转计数。
  静态指令数与 stall 不变，但 **q4k_gemv 的 wt_mask 非零指令从 129 处降到 4 处**，
  全产物 wt_mask 分布变成六路均匀（0x1/0x2/0x4/0x8/0x10/0x20 各约 200 处），与 nvcc 同构。

  **上板实测：不安全，已回退。** opseq 变成 `14 OK / 13 FAIL / 4 SKIP`
  （基线 `17 OK / 14 FAIL / 0 SKIP`），即 4 个核触发 fault。
  屏障分离本身是对的（访存 B0..B5、收敛 B6..B13 实测不交），
  所以问题在**取消"每笔访存等上一笔"之后暴露的其它依赖**——
  很可能是 `ct_store` 只设 `rd_bar`（操作数已被读走）而不保证写落地，
  或跨 warp 共享归约依赖了原来的串行化。下一步要先把 store 完成也挂上写屏障，
  再逐核缩小（用 shared_size 门控定位到最小故障核）。
  回退后产物 md5 精确回到 `330deed14b54b40d2923176028125bd0`。
  注意回退时必须同时恢复 `ct_mem/ct_shfl/ct_store/ct_branch/ct_sync` 的
  **无条件 `wt_mask=0x20`**（掩码版只在 pending 时才等），否则 md5 对不上。

- **只把访存从 B5 移到 B0（不轮转）：已验证安全。** `NV_BSSY_BASE=1` 时收敛占 B1..B8，
  B0 空闲。把 `ct_*` 里的 `wr_bar/rd_bar` 5→0、`wt_mask` 0x20→0x01，
  其余语义（无条件等待、单标志 pending）完全不动。
  上板 opseq `17 OK / 14 FAIL / 0 SKIP`，与基线逐项一致。
  这说明**轮转失败的原因不是屏障编号本身，而是取消串行化后暴露的依赖**。

- **给 mio 结果的真实消费者精确补 scoreboard 等待**：调度器已跟踪每个寄存器的
  mio 生产者（`mprod`），再记录该生产者指令的 `wr_bar/rd_bar` 位（`mbar`），
  在消费者指令上 `wt_mask |= mbar[src]`。有了精确等待，就能把保守的
  距离增长覆盖步长从 15 降到 6（`g_mio_step`）。
  **必须按 `shared_size` 分档**：步长 6 时 argmax_f32 从 OK 变 MISMATCH
  （opseq `16 OK / 15 FAIL`，其余 30 例不变）——跨 warp 共享归约的消费者
  落在后续区域，`mprod` 已重置拿不到精确等待。
  改成 `g_mio_step = nir->info.shared_size ? 15 : 6` 后
  opseq 回到 `17 OK / 14 FAIL / 0 SKIP`。
  GEMV 全是 shared=0，正好吃到激进档；静态 stall 268225→245683，
  相对原始基线 467991 累计 **1.90×**。

  **但 llm 端到端在模型装载后静默挂死，且复现 2/2**（`147 tensors, 0.74 GiB on
  device` 之后 32~35s 无任何 QMD 打印；第二次是完整 1500ms 复位 + /nvme 与 /mnt
  双挂载后重跑，排除了环境假挂起），而对拍 31 例全过。
  这与历史上 sticky B0 等待的症状完全同型（opseq 全过、llm 在同一点静默），
  说明**记分板等待语义的改动格外危险：对拍覆盖不到 llm 的实际核与 grid**。

  **归因限定（必须记住）**：`147 tensors` 后静默这一症状**并非该改动独有**——
  随后在长跑未复位的板子上，**已验证的 3.50 档产物也出现同样静默**，
  符合"显存碎片化致两臂同时超时、复位即恢复"的已知环境态。
  所以判定依据是**频次对比**：门控激进档在两次完整复位后 2/2 挂死，
  而 3.47/3.50 档在多次复位后均正常跑完 64 tok。
  单次静默不足以归因，必须复位后复跑并与已知良好产物同轮对照。机理推断：`mprod/mbar` 每个区域重置，
  **跨区域的消费者拿不到精确等待**，此时步长已从 15 降到 6，覆盖不足 →
  读到陈旧值 → 循环边界错 → 死循环（无 MMU trap，所以表现为挂死而非 fault）。
  opseq 覆盖不到 llm 实际用的 `attention_decode_gqa*`、`rope_qk/rope_neox_part/
  rope_neox_scaled/rope_scaled`、`add_rmsnorm*`、`rms_add_scale*`、`idx_pool`、
  iq* 等核，也覆盖不到 lm_head 的 N=128256 大 grid。
  **教训：对拍通过 ≠ 端到端安全**，缩短覆盖类改动必须再跑一次 llm。
  要保留激进档，需让 `mprod/mbar` 跨区域存活（或给跨区域消费者补精确等待），
  而不是按 shared_size 分档。
  **已回退到端到端与对拍双验证的 3.50 档**（产物 md5
  `d93112f1fcdf62137c1ee160335cdede`，源码备份 `/tmp/nv_verified_350.c`）。
  精确等待的实现备份在 `/tmp/nv_pre_exactwait.c` 之后的改动里，
  重启该方向时先解决跨区域存活问题。

  建模时另外三处必须补的操作数（都已修，属防御性）：
  1. **STG(0x186) 的地址高半**：`nv_stg` 与 `nv_ldg` 一样 addr64 在 bit 90、
     地址 bits24..32、数据 bits32..40；只收 R0 会让 store 打到陈旧地址高半。
  2. **SHFL(0x189)**：src bits24..32、delta bits32..40、**clamp bits40..48**，
     通用 form 收集会漏 clamp（本产物里 SHFL 出现 285 次）。
  3. **ISETP/FSETP/SEL 都在 bits87..90 读 accum/selector 谓词**，不能只对 SEL 读。
  4. **IMAD.WIDE 两半延迟不同**：低半消费者间隔众数 5，高半分散 8~13，
     特定链 `IMAD.WIDE→IADD3(高半)` 众数 13。高半要单独给 `SCHED_WIDE_LAT`。

  **定位方法（可复用）**：opseq 首核 fault 后其余全 SKIP，不能停在第一个 fault 的核
  归因。按 `shared_size==0` 门控可让 argmax 通过并暴露第二个核 vec_add（仅 155 条
  指令、就是 `y[i]=a[i]+b[i]`）。故障 PC 减 `code_va` 即指令偏移，可直接定位到指令。
  但本轮证明：**即使故障 PC 处的地址链在模型里已完全覆盖，仍可能 fault**——
  所以要用"关掉某个假设"的 bisect（如 LAT=15）来分离结构错与模型错，
  不要只盯着故障 PC 推演。
  工具：`/tmp/sassverify2.py`、`/tmp/sasscmp.py`、`/tmp/latmeasure.py`。
- **opcode 必须以 `nv_sass.c` 编码器为准，不能猜。** 实测真值：
  BAR=**0x11d**、SHFL=**0x189**、LDS=**0x184**、STS=**0x188**、LDC=0x182、
  BCLEAR/BMOV=0x155/0x156、WARPSYNC=0x148、MEMBAR=0x192、UMOV=0x082、
  CS2R=0x005、R2UR=0x1c2、ATOMG=0x1a8、BREAK=0x142。
  `dump_sass.py` 原先把 BAR 猜成 0x1b8、SHFL 猜成 0x1c8，已修正。
  另外 **BCLEAR/BMOV 不是控制流**，把它们当区域边界会让每条 BCLEAR 吃满 15 周期。
- **发射出的 `BAR.SYNC` 不带 scoreboard 等待**（SASS 实测 `wt=0x00`、base delay=1），
  所以 shared store 的落地只靠时间覆盖，不靠屏障。任何缩短 delay 的改动都必须
  显式补上 store→BAR/LDS 的覆盖，否则归约读到陈旧 shared。
- `ct_make` 的 blanket delay 15→5 **和** 15→6 都会让 argmax 触发同样的 MMU 故障。
- 整数恒等式化简（x+0 / x*1 / x<<0 / x&~0 / x|0）指令数降 6–11%、对拍无回归，
  但**端到端无增益**（2.81 tok/s，与基线同）——被删的拷贝不在瓶颈核上。
  这正是"孤立指令数比 ≠ 端到端收益"的实例。
- `KFE_MAX_ARGS` 16→32 **不解锁任何新核**（"too many call arguments" 是 asm/模板
  失败的下游后果）。

#### 8.2.5 访存并行改造：scoreboard 重写与读屏障（实测）

把"每条 LDG 先等自己的 B5 再发射"改成"load 不等、只有消费者等"，需要三件事配套：

1. **循环展开**：`max_unroll_iterations_aggressive = 64`。默认
   `max_unroll_iterations = 4` 配 `LOOP_UNROLL_LIMIT = 26` 的代价上限是 104，
   而 32 次内层循环的代价约 800，直接被拒。开 aggressive 后 q4k_gemv
   391 → 1167 条指令（内层 32 次全展开）。
   注意 `nir_opt_loop_unroll` 由**前端**按 options 驱动，后端再调一次是冗余的。
2. **load 分组**：展开后 NIR 仍是"每元素一个 block"，所以分组要跨**相邻
   fallthrough block 链**（单前驱/单后继、同一 cf list、无副作用指令），
   把 load 及其地址算术整体提到前面。否则每个 block 只有 1~2 条 load，分组无效。
3. **逐寄存器 scoreboard 后处理**：`g_mem_pending` 只让**下一条**指令等 B5；
   load 分组后下一条是别的地址算术，于是每条 load 又串行化。必须按真实寄存器
   依赖重算 wt_mask。

**踩到的两个硬坑（都由上板对拍定位，不是推断）：**

- **去掉 LDG 的读屏障会读到被覆盖的地址。** 地址对 R0:R1 是 scratch，每条 load
  都重算；`rd_bar=7`（nvcc 的值）意味着下一条 `IMAD.WIDE R0` 可以在 LSU 取走地址
  前就覆盖 R0。nvcc 不需要读屏障是因为它用**持久基址 + 立即数偏移**
  （`LDG [R4+0x14]`），地址寄存器根本不复用。
  实测：`rd_bar=7` 时 vec_mul / scale_f32 / scale_g8b1024 由 OK 变 MISMATCH，
  q4k_gemv 直接 `trapped addr=80000000`；把读屏障放回**另一个计数器 B0**
  （B0 空闲，convergence 从 B1 起）后这三个核恢复 OK，q4k_gemv 不再 trap。
  **关键区分：wr_bar 等数据落地（慢），rd_bar 等地址被读走（快），必须分开。**
- **scoreboard 计数器深度**：分组后 64 条 LDG 全压在 B5 上，而 nvcc 六个屏障的
  实测最大深度是 8/9/3/13/15/12。加 `SB_BATCH=12` 封顶后**仍然 trap**，
  说明深度不是当时的真因（真因是上面的读屏障）。封顶保留作为防御。

**端到端实测**（Llama-3.2-1B-Instruct-Q4_K_M，NVMe 直读，`--prompt Count --temp 0
--tokens 64 --ignore-eos`，不带 `--prof`）：

| 产物 | decode | tok/s | opseq |
|---|---|---|---|
| 保留档（四项优化） | 18043 ms | 3.49 | 17 OK / 14 FAIL / 0 SKIP |
| + 展开/分组/scoreboard，`rd_bar=7` | — | trap | 7 OK / 15 FAIL / 9 SKIP |
| + 读屏障回 B0（R） | 15713 ms | **4.01** | 16 OK / 15 FAIL / 0 SKIP |

即 **1.15×**，距 nvcc 71.70 tok/s 仍约 **17.9×**。argmax_f32 由 OK 退化为
MISMATCH，是 scoreboard 重写尚未收敛的部分。

**已证伪的捷径**：把常量偏移折进 LDG 立即数、用持久基址对（nvcc 的形状）——
若把立即数放在**旁路表**里而 NIR 偏移被改写成同一个 base，`nir_opt_cse` 会把
不同地址的 load 合并成一条，结果错误；且实测该改动会让前端不再展开
（q4k_gemv 1167 → 404）。立即数必须留在 NIR 里才能做，已回退。

**地址算术才是当前最大的静态开销**（R 档 q4k_gemv，按 opcode 统计 stall）：

| opcode | 条数 | stall | 说明 |
|---|---|---|---|
| IADD3 | 291 | 1728 | 逐元素下标 |
| IMAD.WIDE | 138 | 1794 | 逐元素 64 位地址 |
| LOP3 | 144 | 797 | 大部分是 `& ~3` 对齐掩码 |
| LDG | 137 | 822 | |
| **FFMA** | **128** | **458** | **真正的数学** |
| I2F / SHF | 66 / 59 | 396 / 324 | 反量化 |

地址 + 对齐 ≈ **4319 stall = 54%**，而 FFMA 只占 5.7%。nvcc 同核 1464 条指令
只有 3821 stall。**下一步就是把这 4300 个地址 stall 消掉**（持久基址 + 立即数）。

**两条已回退的尝试（都以上板实测判负）：**

- **sticky 等待**（消费者不清 `reg_bar`，只在 drain 点清）+ 把 ULDC/UMOV/R2UR
  当 drain 处理：llm 在 `147 tensors` 之后**完全无 QMD 打印地挂死**，已回退。
- **SASS 层地址折叠**（RA 之后把 `IADD3 Rx,Rb,C / IMAD.WIDE / IADD3 / LDG`
  四连改成持久基址对 + `LDG [Rp+C]`，空位填 NOP 以保持分支目标）：
  137 条 LDG 只匹配到 **3** 条，stall 8021 → 7992，收益可忽略；匹配条件
  （中间寄存器的活跃区间、IMAD.WIDE 的 form 3 操作数位置）尚未调通，已回退，
  不留在树里当半成品。

**当前树的状态**：`nv_backend.c` 逐字节复现 R 档产物
（cubin md5 `0c94a7064af0ed736953953415d99c00`），无 env 开关、无调试脚手架。

#### 8.2.6 地址折叠落地：把 54% 的地址 stall 消掉（实测）

§8.2.5 里失败的立即数折叠，改成**在最后一次 `nir_opt_cse` 之后**跑就成立了：
旁路表里的立即数不会被 CSE 看见，因此不同地址的 load 不会被合并；随后只跑
`nir_opt_dce`（DCE 从不合并 load）清掉折叠后死掉的地址算术。

三个配套细节，缺一个就没有收益：

1. **对齐掩码要留在共享 base 上**：`(x+C)&~3 == (x&~3)+C`（C 是 4 的倍数），
   所以掩码剥到 base、常量进立即数。
2. **乘法要带 scale 一起剥**：lm_head 的偏移是 `(base+j)*4`，只剥 iadd 抓不到；
   把 `imul(x,K)` 记成 scale，`imm += C*scale`，最后对 base 补一个 `imul(base,scale)`。
3. **新建的 base 变换必须去重**：pass 之后没有 CSE，若每条 load 各建一个
   `iand/iMul` def，基址对缓存全部 miss，等于没折叠。
4. **基址对缓存要能淘汰**：FIFO 不淘汰会被冷 prologue base 占满，热循环退回
   scratch 逐元素重算（实测 IMAD.WIDE 138→72 卡住不动；加 round-robin 淘汰后 →11）。

**q4k_gemv 静态实测（同一 dump 工具、同一字段位置）：**

| 档 | 指令 | stall | IMAD.WIDE | IADD3 | 最长连续 LDG |
|---|---|---|---|---|---|
| R（无折叠） | 1167 | 8021 | 138 / 1794 | 291 / 1728 | 1 |
| Z（折叠+分组） | 727 | 4499 | 11 / 143 | 37 / 204 | **63** |
| W（折叠，不分组） | 729 | 4195 | — | — | 2 |
| nvcc | 1464 | 3821 | — | — | 17 |

即指令 **−38%**、stall **−44%**，LDG 形状与 nvcc 一致（持久基址 + 立即数，
`LDG [R116+0x2]` / `LDG [R92+0x4]` 交替）。lm_head 也从 225/1622 降到 207/1486。

**折叠引入的真 bug（SASS 实证，已修）**：基址对缓存按 NIR def 命中，但**缓存
不能跨控制流边**。若某 base 的第一条 load 落在 `if` 的 then 臂，基址对只在
then 臂里计算；else 臂命中缓存直接复用该寄存器，读到的是未初始化/陈旧基址。
实测 SASS：`0x1240 IMAD.WIDE R116`（then 臂）而 `0x1ee0 LDG [R116+0x0]`
（else 臂）之前没有任何 R116 的计算 ⇒ MMU trap。修法：`emit()` 遇到任何
控制流指令就把缓存条目置空（保留寄存器槽位以便复用，避免 max_reg 无限增长）。
修后逐条检查"每个 LDG 的基址对都有前置计算"= 0 违例。

#### 8.2.7 逐变量 bisect：谁让 opseq 的 q4k_gemv trap（全部上板实测）

`opseq` 的 q4k_gemv 用 **K=256 / N=64 / block=256 / grid=16**，而 llm 用更大的 K。
**R 档 llm 能跑 4.01 tok/s，但 opseq 的 q4k_gemv 会 trap**——所以"llm 跑通"
不等于一致性通过，必须两个都测。同轮对照：保留档 `17 OK / 14 FAIL / 0 SKIP`。

每个变体都强制 1500ms 复位后单独跑 opseq：

| 变体 | 展开 | 分组 | 折叠 | 基址对缓存 | scoreboard | BSSY base | opseq |
|---|---|---|---|---|---|---|---|
| 保留档 | – | – | – | – | 旧 | 1 | **17 OK / 14 FAIL / 0 SKIP** |
| R | ✓ | ✓ | – | – | 新 | 1 | trap（9 SKIP） |
| W | ✓ | – | ✓ | ✓ | 新 | 1 | trap |
| N | – | ✓ | ✓ | ✓ | 新 | 1 | trap |
| P | ✓ | ✓ | ✓ | ✓ | 旧 | 1 | trap |
| Q | ✓ | ✓ | – | – | 旧 | 1 | trap |
| G0 | – | ✓ | – | ✓ | 旧 | 6 | trap |
| H0 | – | ✓ | – | – | 旧 | 6 | trap |
| **I0** | – | **–** | – | – | 旧 | 6 | **14 OK / 17 FAIL / 0 SKIP** |
| **L0** | – | **–** | – | – | 新 | 1 | **14 OK / 17 FAIL / 0 SKIP** |
| K0 | ✓ | – | ✓ | – | 新 | 1 | trap |

**结论一：`group_loads` 是 trap 的充分原因。** H0 与 I0 只差分组，H0 trap、
I0 不 trap。跨 fallthrough block 搬指令的做法本身有问题，已整段移除。
（W/K0 说明还有第二个原因，与展开+折叠+新模型的组合有关，仍在定位。）

**结论二：新 scoreboard 模型单独用不 trap，但打坏共享归约。** L0 相对保留档
恰好退化 3 个核：**rms_add / rmsnorm / gemv**，全是含 shared 归约的核。
根因即 §8.2.5 末尾那条：`sched_stalls` 在每个 CF 边界把 `st_idx` 重置 −1，
BAR 之后的 LDS 拿不到 store→LDS 覆盖。

**结论三：`NV_BSSY_BASE` 1→6 也会打坏同样这批核**（I0 同样 14 OK/17 FAIL），
所以"把 convergence 挪到 B6+ 腾出 B0..B5"不是免费的，已回退到 1。

**结论四：之前判 X（给 STS/STG 补 wr_bar）"上板 trap"是被分组污染的归因。**
X = R + store wr_bar，而 R 含分组。移除分组后重做该修法（M0）才是干净实验。
**M0 实测：第一个核就 trap，`0 OK / 0 FAIL / 31 SKIP`** ⇒ store 的 wr_bar 确实
有害（全局 store 的写屏障可能要靠 fence 才退休），与分组无关，已回退。

**结论五：逐寄存器 scoreboard 后处理本身会打坏共享归约，与静态延迟模型无关。**
S0 = 旧 ct_mem + 旧延迟模型 + 新后处理（即"动态等待 + 保守静态覆盖"双保险），
静态 stall 与保留档逐位相同（q4k 391/3748），但 opseq 仍是 `14 OK / 17 FAIL`，
退化的还是 rms_add / rmsnorm / gemv。所以问题不在延迟模型，而在**等待掩码的
计算/清除逻辑**。

已定位并修掉一个真实误判：`sched_srcs` 把 SHFL 的 **clamp 立即数字段
（bits 40..48）当成寄存器号**，BFLY/UP/DOWN 的立即数 delta 又让 bits 32..40
留零，于是后处理会去清一个凭空捏造的寄存器号的 `reg_bar`，抹掉真实依赖。
修法：clamp 永不入 srcs，delta 仅在非 0/非 255 时入。**但修完（S1）以及改成
sticky 不清除（S2）都仍是 14 OK / 17 FAIL**，说明还有别的字段被误判，未定位。

#### 8.2.8 本轮最终状态（诚实结论，含对前面归因的更正）

**树已回退到逐字节复现保留档的状态**：`nv_backend.c` 编译产物
cubin md5 `330deed14b54b40d2923176028125bd0`，即
**3.49 tok/s、`17 OK / 14 FAIL / 0 SKIP`** 的那一档。无 env 开关、无调试脚手架。

**更正一（重要）：§8.2.7 结论五"新 scoreboard 模型打坏共享归约"是 bisect 假象。**
当时的 `NV_NO_UNROLL` 把 `max_unroll_iterations` 也清零了，连保留档本来就有的
4 次部分展开一起关掉，代码形状变了。只关 aggressive、保留 4 之后重测：

| 变体 | 内容 | opseq | llm |
|---|---|---|---|
| A0 | 加法型等待掩码 + ct_mem 不自等 + SHFL clamp 修正 | **17 OK / 14 FAIL / 0 SKIP** | 3.50 tok/s |
| A9 | A0 + 仅对 shared_size==0 的核用紧延迟模型 | **17 OK / 14 FAIL / 0 SKIP** | 3.33 tok/s |
| A10/A11/A12 | A9 + 地址折叠（缓存/无缓存/按块失效三种） | 全部 q4k_gemv trap | — |
| **F1** | **保留档 + 只加地址折叠**（不动 scoreboard） | **q4k_gemv trap** | — |

**更正二：真正的修法是把等待掩码改成"只加不减"。** 原来的后处理直接
`nv_set_field(w,116,122,need)` **覆盖**了 emitter 已经选好的保守等待，
这才是 rms_add/rmsnorm/gemv 退化的原因。改成 `need = 原掩码 | 依赖掩码`
后 A0 立刻恢复 17 OK/14 FAIL。**后处理只能增加等待，绝不能删除。**

**更正三：紧延迟模型本身无罪，但单独用没有收益。** A9 静态 stall
q4k 3748→2843（−24%）、gemv 2406→1622（−33%），端到端却 3.33 tok/s
（略低于保留档 3.49）。**没有展开/分组制造在飞 load，紧延迟只是抽掉了
原本用来掩盖访存延迟的余量**——又一次"静态指标 ≠ 端到端收益"。

**唯一未解的阻塞项：地址折叠本身会 trap。** F1 把它单独加在保留档上
（scoreboard 完全不动）仍然 trap，所以与 scoreboard 无关。已排除的可能：
- LDG 立即数编码与 nvcc **逐位一致**（0x981 / addr64=1 / bit91=1 / bit76=1，
  nvcc 同样有 mt=0(U8) 带 imm=1/2/3/4/8 的 load）；
- 折叠后的地址算式逐条核对正确（base+cb 再加 imm，与保留档先加 index 再算 pair 等价）；
- 基址对 dominance 检查 0 违例，且已按块失效；
- gprs 声明（72）覆盖实际用到的最高寄存器（61）。

下一步应从**运行时**取证而不是继续静态比对：用最小复现核（只含一条被折叠的
U8 load）在板上跑，逐步加回 q4k_row_dot 的结构，定位是哪一条折叠 load 触发
`trapped addr=80000000`。

**已定位到具体触发条件：折叠 U8（`align_mul == 1`）load 会 trap，折叠 B32 不会。**
逐变量上板实测（每个都强制 1500ms 复位）：

| 变体 | 内容 | opseq |
|---|---|---|
| F1 | 保留档 + 折叠（含 U8） | q4k_gemv trap，`11 OK/15 FAIL/9 SKIP` |
| F2 | F1 但立即数改回 scratch 相加 | 仍 trap（且 vec_add/vec_mul 退化——**这是 F2 补丁自身的 bug**：缓存命中跳过了物化，不是折叠的 bug，作废） |
| F4 | F1 但关掉基址对缓存 | 仍 trap ⇒ 与缓存无关 |
| **F3** | **折叠时跳过 `align_mul == 1`** | **`17 OK / 14 FAIL / 0 SKIP` 全绿** |
| **F6** | **F3 + aggressive 展开** | **`17 OK / 14 FAIL / 0 SKIP` 全绿** |

F1 里所有跑到的核（argmax/vec_add/vec_mul/rms_add/rmsnorm/gemv/scale 族）
结果与保留档**逐核一致**，只有 q4k_gemv trap；而 q4k_gemv 恰好是唯一含
`qk_rd16` 拆出来的 U8 字节对的核。F3 的 q4k_gemv 产物与保留档**逐字节相同**
（391 指令 / 3748 stall）且全绿，F6 在此之上加展开仍全绿。

U8 折叠的 LDG 编码与 nvcc **逐位比对只差 bits 34/35**（uniform base 寄存器号，
nvcc 用 UR12、我们用 UR0，这是保留档就有的差异，与折叠无关），
地址算式也逐条核对等价。所以 bug 不在编码或地址值，仍未定位；
**当前安全做法是折叠时跳过 `align_mul == 1`**，B32 折叠 + 展开已验证全绿。

**但 opseq 全绿不等于可交付**：F6 的 llm **挂死**（`147 tensors` 之后完全无 QMD
打印），F7（F6 + 加法型等待 + 紧模型）的 llm **trap**，而两者 opseq 都是
`17 OK/14 FAIL`。opseq 用 K=256（nb=1），llm 用更大 K，展开后的路径只有 llm
才在 nb>1 上跑到。**每个变体必须两个 workload 都过。**

#### 8.2.9 本轮全部变体的实测总表（同轮保留档对照：17 OK/14 FAIL、3.49 tok/s）

每个变体都强制 1500ms 复位后单独跑，opseq 与 llm 分别测：

| 变体 | 内容 | opseq | llm |
|---|---|---|---|
| 保留档 | 基线 | 17 OK/14 FAIL/0 SKIP | **3.49 tok/s** |
| A0 | 加法型等待 + ct_mem 不自等 + SHFL clamp 修正 | 17/14/0 | 3.50 |
| A9 | A0 + 紧延迟模型（仅 shared_size==0） | 17/14/0 | 3.33 |
| F3 | 保留档 + 只折叠 B32 | 17/14/0 | 3.14 |
| F6 | F3 + aggressive 展开 | 17/14/0 | **挂死** |
| F7 | F6 + 加法型等待 + 紧模型 | 17/14/0 | **trap** |
| R2 | 展开 + 加法型等待 + 紧模型 + 持久基址对（无折叠、无分组） | **17/14/0** | **3.67 tok/s** |
| R（上一轮） | 展开 + 分组 + 覆盖型等待 | **trap** | 4.01 |

**R2 是本轮唯一同时通过两个 workload 且跑赢保留档的变体**：
opseq `17 OK/14 FAIL/0 SKIP`（与保留档逐核一致），llm decode
**17174 / 17271 / 17128 ms = 3.67 / 3.65 / 3.68 tok/s**（三次独立复位后采样；
保留档三次 = 3.47/3.49/3.49），**≈1.05×**，差距远大于采样噪声。
其产物 cubin md5 `3d1d8c6b64746037beb2fb09eab9031b`，49 核全部通过装载校验。

**R2 的组成（全部已验证，树里无 env 开关、无死代码）：**
1. `max_unroll_iterations_aggressive = 64`（内层 32 次循环全展开）；
2. scoreboard 后处理**只加等待不减等待**（`need = 原掩码 | 依赖掩码`）；
3. `ct_mem` 让 load 不再等自己的写记分板，读屏障放空闲的 B0；
4. `sched_srcs` 修正 SHFL：clamp 是立即数不是寄存器，delta 仅在非 0/非 255 时入；
5. 紧延迟模型**只用于 `shared_size == 0` 且不含 SHFL 的核**（即一线程一行的量化 GEMV，
   占 llm kernel 时间 96.5%）；含共享内存**或跨 lane 归约**的核保持保守模型。
   加 SHFL 判据的原因：R2 只按 shared_size 门控时 lm_head（`gemv`，shared=0 但用 SHFL）
   被 `--prof` 实测从 5.73 降到 **5.01 GB/s**，尽管其静态 stall 降了 33%。
6. SSBO 基址对放在 RA 范围之上的专用寄存器（round-robin 淘汰、按 block 失效），
   不再用会被下一条地址计算覆盖的 scratch R0:R1；
7. `arms_regs_disjoint` 跳过 folded fneg/fabs（它们按设计没有寄存器）。

**不含**：地址立即数折叠（U8 折叠会 trap，未定位）、`group_loads`（trap 充分原因）。

**验证覆盖缺口（本轮实测发现）**：opseq 的 31 个核里**根本没有 attention 族**
（只有 argmax/vec/silu/gelu/sigmoid/scale/rms/layernorm/softmax/gemv/q4k/q6k/
q4k_row/q6k_row/rope_neox）。F7 的 llm trap 实际发生在
**`attention_decode_gqa_rows`**（最后一条 QMD 是它，`warp_esr=0500000f pc=10432700`），
而该核在 G1（R2+B32 折叠）与 R2 之间**指令与控制位逐字节相同**（1520 条，0 条被折叠）
⇒ 按"故障态继承"规则，这次 trap 不能归因于折叠本身，必须干净复位后单独复跑才算数。
**opseq 全绿对 attention 族没有任何覆盖力**，llm 是唯一的 attention 验证手段。

**地址折叠的完整失败矩阵（每个都干净复位后单独跑 llm）**：

| 变体 | 折叠范围 | 展开 | 基址对缓存 | 尾部 DCE | llm |
|---|---|---|---|---|---|
| F1 | 含 U8 | – | ✓ | ✓ | opseq q4k_gemv trap |
| F3 | 只 B32 | – | ✓ | ✓ | 全绿但 **3.14 tok/s**（比保留档慢） |
| F6 | 只 B32 | ✓ | ✓ | ✓ | **挂死** |
| F7 / G1 | 只 B32 | ✓ | ✓ | ✓ | **trap**（干净复位后复跑仍 trap） |
| G2 | 只 B32 | ✓ | **–** | ✓ | **trap** ⇒ 与缓存无关 |
| G3 | 只 B32 | ✓ | – | **–** | **挂死** ⇒ 与 DCE 无关 |

**结论：折叠只要与展开同时存在就不安全，与缓存/DCE 都无关；不展开时安全但更慢。**
trap 的归因核在两次运行里分别是 `attention_decode_gqa_rows` 与 `q6k_gemv`，
而这两个核在 G1 与 R2 之间**指令与控制位逐字节相同**（attention 1520 条、0 条被折叠；
q6k 351 条完全相同）⇒ 故障是**异步上报**的，真正出错的是被折叠的 q4k_gemv，
不能按"最后一条 QMD"归因。

已排除的可能：LDG 立即数编码与 nvcc 逐位一致（仅差既有的 uniform base 号）；
`(x+C)&~3 == (x&~3)+C`（C 是 4 的倍数）逐值验证成立；scale 传递
`imul(iadd(x,C),K) → imul(x,K)+C*K` 代数成立；gprs 声明覆盖实际最高寄存器。
**下一步必须用最小复现核在板上逐条 load 定位，静态比对已穷尽。**

**因此本轮交付 R2（不含任何折叠）**，树逐字节复现
cubin md5 `3d1d8c6b64746037beb2fb09eab9031b`，49 核装载校验全过，
opseq `17 OK/14 FAIL/0 SKIP`（交付前复跑确认），llm **3.67/3.65/3.68 tok/s**
（三次独立复位采样）。

**一个待复现的候选改进（H1，未交付）**：把紧延迟模型的门控从
`shared_size == 0` 收紧为 `shared_size == 0 && 不含 SHFL`。动机是 R2 的 `--prof`
显示 lm_head（`gemv`，shared=0 但用 SHFL）从 5.73 退到 **5.01 GB/s**，尽管其静态
stall 降了 33%。H1 产物 md5 `ae4c45a93b1abe46d3bb3aa787b33acb`，opseq 同样
`17 OK/14 FAIL/0 SKIP`，llm 一次干净采样 **3.66 tok/s**，但**第二次在
`147 tensors` 后静默无 QMD**。按既有归因规则单次静默不足以归因于代码，
而 R2 有 3/3 干净采样，故**按证据强度交付 R2**，H1 记为待复现候选。

**`--prof` 绝对值不可跨轮比较**：同一份 rmsnorm 代码（静态逐字节相同）在两轮
`--prof` 里分别是 53 与 557 us/call（10×），整轮 in-kernel 21361 vs 31872 ms。
只有同轮内的相对分布可信；吞吐以不带 `--prof` 的多次采样为准。

**串口归因更正（本轮踩坑）**：一度以为"长命令被当成单 token"是串口长度阈值
（74 字符 `ls` 可用、90/118/140 字符 llm 命令报 `'<整条命令>' not found`，
整机复位也救不回来）。**真因是复位后只挂了 /nvme、没挂 /mnt**，
`/mnt/bin/llm` 不存在，而 EwokOS shell 对找不到的可执行文件会把**整条命令**
加引号回显。补挂 `/bin/ipcserv /drivers/nfsfsd /mnt <host-ip>:/` 后同一条
140 字符命令立即正常执行。**判据：先 `ls /mnt/bin/llm` 确认文件在，再判串口。**
（板上也没有 `ln`，`ln -s` 静默失败；`cp` 大文件会长时间占住前台。）

**结论：静态 stall 下降与端到端吞吐没有正相关。** A9 静态 −24%/−33% 却 3.33；
F3 静态略降却 3.14。R2 的 q4k 静态 stall 反而比保留档高（7717 vs 3748，因为展开后
指令变多），端到端却更快——**收益来自访存并行与专用基址寄存器，不是静态 stall 数**。
**在正确性修好之前，任何静态收益都不能算收益。**

**已量化、待正确性修好后即可拿到的收益**（静态实测，同一 dump 工具）：

| 手段 | q4k_gemv 指令 | q4k_gemv stall | 备注 |
|---|---|---|---|
| 保留档 | 391 | 3748 | 已交付 |
| + 展开 | 1167 | 8021 | 指令变多但消掉循环开销 |
| + 展开 + 地址折叠 | 727 | 4499 | IMAD.WIDE 138→11，最长连续 LDG 63 |
| nvcc | 1464 | 3821 | 目标形状 |

**argmax_f32 退化的定位与一次失败的修法**：R 档 argmax 的指令序列与保留档
**完全相同**（256 条），只有控制位不同。保留档每条 LDS 是
`delay=15 wr=5 rd=5 wt=0x20`，R 档是 `delay=6 wr=5 rd=0 wt=0x00/0x21`。
`sched_stalls` 以 CF 为界分区并在每区开头把 `st_idx` 重置为 -1，所以
**BAR 之后的 LDS 拿不到 store→LDS 的时间覆盖**；保留档靠 blanket delay=15
偶然补上了这个覆盖，延迟收紧后就暴露了。
尝试给 STS/STG 补 `wr_bar=5`（让 BAR 等 store 落地而非只等数据被读走）：
静态看 BAR 确实变成 `wt=0x20`、q4k stall 不变，但**上板 llm 直接
`trapped addr=80000000`**，已回退。说明 GA10B 上 store 的 wr_bar 语义与
load 不同，不能照搬；argmax 的覆盖要另找机制（例如把 store-cover 状态
跨 CF 边界传递，而不是给 store 加写屏障）。

#### 8.2.10 地址立即数折叠：改在 SASS 层做，而不是 NIR 层

前面所有折叠尝试都在 NIR 层（`fold_ld_imm` + 侧表 + DCE），全部上板 trap。
本轮换了一个**结构上不同**的做法：等汇编完成、寄存器分配与分支偏移都定稿
之后，在**最终机器字**上做后处理（`nv_backend.c: fold_addr_imm`）。

为什么这样更安全：

* 不碰 RA，不删指令。冗余地址运算原地改成 `NOP`，**指令条数与所有分支
  目标偏移保持不变**，`nv_asm_finish` 已经打好的补丁不需要重算。
* 区域划分同时以 **CF 指令**和**分支目标**为界（目标集合直接取自
  `a->patch[]` / `a->label_at[]`），所以每个区域都是单入口直线代码，
  不存在"锚点没执行但被折叠的 load 执行了"的支配问题。
* **不申请任何新寄存器**：锚点保留自己的地址对，其余成员的 LDG 改指向它。
  合法性由一条显式证明保证（见下），因此 `num_gprs` 不变、占用率不变。

识别的形态（字段位置全部从 `nv_sass.c` 编码器核对，并用 `--raw` 逐位验证）：

```
IADD3     Rt, Rb, imm, RZ          ; 索引，可选
IMAD.WIDE Ra, Rt, Rs, c[0x0][0x210]  ; op=0x025 form=3, cb 在 40..64, Rs 在 64..72
IADD3     Ra+1, Ra+1, c[0x0][0x214]  ; op=0x010 form=5
LDG       Rd, [Ra+0x0]               ; op=0x181, offset 在 40..64（24 位有符号）
```

把同一区域内 `(基址寄存器集合,  scale 常量,  cb,  chi)` 相同的组归并，
锚点算一次基址，其余组的 LDG 改成 `[Ra + (off_g - off_anchor) * scale]`，
它们的 `IMAD.WIDE` 与高位 `IADD3` 改 NOP（ADI 实测共 130 条 NOP）。

**三个必须踩过的编码坑**（每一个都让 pass 静默失效、产物 md5 不变）：

1. `MOV` 的 bits 72..76 是 `quad_lanes = 0xf`，**不是** src0/src2 的
   abs/neg。用通用修饰位检查会把 `MOV R4, 0x1`（scale 常量）全部否掉，
   于是 `groups=0`。
2. `IADD3`/`LOP3` 的 **form 4** 里 bits 62..64 是立即数的高两位，不是
   src1 修饰位。`LOP3 R25, R21, 0xfffffffc` 的该字段实测为 3，按修饰位
   检查会全部否掉。
3. 线性形式遇到非线性定义的寄存器时**不能直接放弃**，要退化成"不透明
   基址寄存器"，否则 `IADD3 R23, R14, R22` 这一串会断链，每组都拿到
   不同的 opaque 寄存器，key 永不重合（实测 `off` 全为 0）。
   不透明基址的合法性由"区域内不重写 / 只写一次且在锚点之前"保证。

**实测覆盖与静态收益**（`ops_DELIVER.cubin` = R2 对照）：

| 变体 | q4k stall | 带立即数偏移的 LDG | q4k gprs | llm 实测 |
|---|---|---|---|---|
| R2 对照 | 7717 | **0** / 137 | 64 | 3.67/3.65/3.68 tok/s |
| 钉住新寄存器对（ADF） | 6901（−10.6%） | 34 | **72** | **3.22 tok/s（退化）** |
| 复用锚点寄存器对（ADI） | **6157（−20.2%）** | **65** | **64** | **3.64 tok/s（持平）** |
| nvcc 同 kernel | — | **158** / 170 | — | 71.70 tok/s |

q6k_gemv / gemv / rmsnorm / vec_add / attention_decode_gqa 在 ADI 下
指令数、stall、LDG 全部与 R2 逐位相同（复用证明不成立时整组放弃）。

**本轮最重要的一条实测教训：静态 stall 下降不等于吞吐上升，
先查 GPR 粒度。** ADF 把 q4k 的 `max_reg` 从 62 抬到 68，`num_gprs`
64 → 72。GA10B 按 8 个寄存器一个粒度分配，而 llm 的 q4k 是
`block=512x1x1`：512×64 = 32768 恰好让一个 SM 驻留 2 个 block，
512×72 = 36864 只够 1 个 —— **驻留 warp 直接减半**。
结果静态 stall 少了 10.6%，实测反而从 3.67 掉到 **3.22 tok/s**
（prefill 也从 ~2550 ms 退到 3000 ms）。

修法不是加"粒度不越界"的门槛（实测 q4k 的 `max_reg` 已经是 62，
一点余量都没有，加门槛后折叠数直接归零），而是**根本不申请新寄存器**：
实测热区里每个地址对（R30/R31、R34/R35、R46/R47、R50/R51…）
**只服务一条流**（cb 0x210/0x214 或 0x208/0x20c），写它的只有本组的
`IMAD.WIDE` + 高位 `IADD3`，读它的只有那个高位 `IADD3` 和一条 LDG。
所以只要证明"锚点之后对该寄存器对的每一次写都是本 key 成员的地址运算、
每一次读都是被改写的 LDG"，就可以**直接复用锚点自己的寄存器对**，
其余成员的地址运算改 NOP。ADI 因此 `gprs` 保持 64，折叠数反而从 34 升到 65。

**两条流的偏移语义（实测核对，别搞反）**：cb 0x210/0x214 是**权重 byte 流**
（`IADD3 R26, R24, 0x1` → `SHF` 取 nibble → `I2F` → `FFMA`），scale=1，
折叠后偏移 1/2/3/4；cb 0x208/0x20c 是**x float 流**
（`LOP3 …, 0xfffffffc` 对齐 → 直接 `FFMA`），折叠后偏移 0/4/8/12。
`R4` 实测恒为 1（`MOV R4, 0x1`；后面那条 `ULDC` 写的是 UR4 不是 R4），
索引本身已经按字节缩放。

nvcc 对照的 LDG 编码除 uniform base 索引（kudacc UR4 / nvcc UR8，既有差异）
外与 kudacc 逐位一致；`nv_emu.c:231` 独立地把偏移按
`sext(fld(w,40,64),24)` 解码，与编码器一致（ADI 里确实出现了 -8/-4 的负偏移）。

**为什么只折到 65 条**：byte 流的索引是
`LOP3 R25, R21, 0xfffffffc` 这种对齐反馈，其线性形式实测为 `r=[17,25]`，
而 **R25 正是该 LOP3 自己的目的寄存器**（区域内反复重写，
`bw=309/313/333 ≥ lo=303`）。直接展开会断链。解法是：当一个寄存器在本区域
**不被重写**、但它的展开形式里引用了**会被重写**的寄存器时，
**就在它自己这一层停止展开**，退化成不透明基址（`alin_reg` 里的
`g_ar_wrote` 判断）。这样 `R21` 变成不透明基址，`R27 = R21+4`、
`R28 = R27 & ~3` 的偏移仍是精确常量，配合
`align_down(x,k)+c == align_down(x+c,k)`（c 为 k 的倍数）即可折叠。
只加 LOP3 仿射识别而不加这条停止展开规则时，49 个 kernel 产物 md5 完全不变。

**装载校验**：`verify_multi ops_ADI.cubin` → `ALL 49 KERNELS VALIDATED`，
q4k_gemv `gprs=64`（与 R2 相同）。

**opseq 实测**：`17 OK, 14 FAIL, 0 SKIP`，与 R2 逐核一致
（q4k_gemv / q6k_gemv 仍是既有的 `MISMATCH buf2 at byte 0`），无 trap。
注意 opseq 的 q4k 用 K=256/nb=1，走不到 llm 的 nb>1 热路径，
**吞吐必须以 llm 为准**。

**ADI 的 llm 实测：decode 17324 ms = 3.64 tok/s，prefill 2892 ms**，
对照 R2 的 17174/17271/17128 ms（3.67/3.65/3.68）。**静态 stall 少 20.2%，
端到端持平（差异在采样噪声内）**。第三次印证"静态 stall 不是吞吐的代理指标"。

#### 8.2.11 真正的 MLP 瓶颈：load 与消费者交错，且目的寄存器被复用

ADI 持平的原因在 SASS 里看得很清楚：

```
1310  LDG R25, [R30+0x0]
1320  SHF R26, RZ, 0x4, -|R25|   <- 消费者紧跟其后，wt=0x20 等 B5
1330  I2F ...
1340  FFMA ...
1380  LDG R27, [R34+0x0]
1390  FFMA R25, R26, R27, R18    <- 又是紧跟
```

每条 LDG 后面立刻跟着它的消费者，消费者 `wt=0x20` 等 B5 落地，
所以**一个 warp 同时只有 1–2 条 load 在飞**。`maxLDGrun` 实测恒为 **1**
（nvcc 是 17）。地址折叠减少了指令数，但没有改变这个结构，所以吞吐不动。

**只做 hoist 不够**：分配器给相邻 load **同一个目的 GPR**
（实测 `LDG R27` 出现 59 次），后一条 load 想前移就会被前一条的消费者
（读 R27）或复用 R27 的地址 scratch 挡住。实测纯 hoist 版 `maxLDGrun` 仍是 1。

**修法：重命名 + hoist，且只用"已经声明范围内"的空洞寄存器。**
实测 q4k 的 `maxR=59`、`num_gprs=64`，而 R2/R3、R32/R33、R36/R37、R40/R41、
R44/R45、R48/R49、R52/R53、R56/R57 共 **16 个寄存器全核从未出现**，
是天然空洞。把 load 的目的改到空洞上，再把它的读者一起改，就能前移。

四条必须遵守的约束（都是实测踩出来的）：

1. **空洞必须限制在"已用最高寄存器"之下**。第一版把池开到 NV_RZ，
   结果重命名出 `LDG R104`，而 `num_gprs` 仍是 64 —— 直接越界。
2. **ISETP/FSETP 没有 src2**：bits 68..71 是 `low_cmp` 谓词（PT=7），
   按通用 form-1 规则读 bits 64..72 会得到"寄存器 112"，
   把 `hi` 抬到 113，于是第 1 条约束形同虚设。必须特判 0x00c/0x00b。
3. **只在能带来更长 hoist 时才重命名**：先用"忽略目的冲突"的
   `hoist_pos(..., ignore_dst=1)` 算出上界，只有上界严格更靠前才花一个空洞。
4. **空洞可回收**：选洞时要求该洞在本区域的最后一次读 < 当前 load 位置；
   hoist 本身也会停在任何对该洞的读之前。于是自然形成 ~npool 条一批的窗口，
   而不是一批之后全部退化。

**BK5 实测静态结果**：`maxLDGrun` **1 → 9**（权重 byte 流一批 9 条、
x float 流一批 8 条），q4k stall 6157 → **6042**，`num_gprs` 仍 **64**，
指令数仍 1167，带立即数偏移的 LDG 仍 65。
`verify_multi` → `ALL 49 KERNELS VALIDATED`。

**但 BK5 上板 trap**：opseq `16 OK/13 FAIL/2 SKIP`，
`sem timeout want=87 got=86 last=q4k_row` —— 是**挂起**而非数据错
（`warp_esr=0`、`sm1_esr=badf1100`）。归因到 **q4k_row**：
BK5 相对 R2 改了 6 个核（q4k_gemv/q4k_row/q4k_rowr/q6k_row/q5k_row/idx_pool），
而**只折叠不批量的 ADI 改的是前 5 个且 opseq 全绿**，所以病根在批量而非折叠。

**真因：活区间终点判定漏了谓词写与跨区域写。**
`rename_def` 原来把"d 的下一次写"当作活区间终点，但 q4k_row 里有
`@P0 MOV R5, 0x2` 这种**谓词写**——P0 为假时 d 并没有被重写，
装载值继续活着，可能活到区域之外；同理终点若落在区域外，
直线扫描也无法保证。修法：终点必须是**区域内、非谓词**的写，
否则整组拒绝重命名。

**BK7（加该约束）实测 opseq `17 OK, 14 FAIL, 0 SKIP`，与 R2 逐核一致，无 trap。**
静态指标与 BK5 相同（q4k `maxLDGrun=9`、stall 6042、`gprs=64`）。

**BK7 的 llm 两次采样**：第一次在 `147 tensors` 后静默无 QMD（脚本判 LLM TIMEOUT），
**干净复位后第二次跑完：decode 17519 ms = 3.60 tok/s，prefill 2644 ms**。
按既有归因规则单次静默不足以归因于代码，1/2 且复跑成功 ⇒ 记为环境态，
不是批量改动的缺陷。

**另一处必须同时修的边界**（BK6 加入，单独不足以修好）：
读改写同一条指令（`IADD3 d, d, x`）既消费装载值又结束活区间，
必须**改它的读、不改它的写**；以及地址高半是隐式操作数
（`[Rd+imm]` 的 addr64 读 Rd+1），没有自己的字段可改，
遇到就整组拒绝。实测这两处在当前 49 核里都没触发（产物 md5 不变），
但属于必须显式拒绝的情形。

**空洞计算本身的两个坑（都已实测修正）**：
`ISETP/FSETP` 无 src2，bits 68..71 是 `low_cmp` 谓词（PT=7），
按通用 form-1 规则会读成"寄存器 112"，把已用最高寄存器抬到 113，
于是"空洞必须低于已用最高寄存器"的约束形同虚设，
第一版因此生成 `LDG R104` 而 `num_gprs` 仍是 64。
修正后逐核核对：新用到的寄存器全部是 R2 里从未出现过的洞，
且 `maxR` 不升（q4k_rowr/q5k_row 反而从 51 降到 47）。

区域划分的合法性与折叠共用同一套：以 CF 指令**和分支目标**为界，
区域内单入口直线、无分支目标，且**重排不改变区域长度**，
所以 `nv_asm_finish` 打好的分支偏移全部保持有效。
重排只移动 load，不跨 store/atomic/barrier/SHFL（`mem_side_effect`），
不跨目的寄存器的读写，不跨地址生产者的写。

#### 8.2.12 本轮结论：两个编译层杠杆都实测中性，瓶颈不在调度也不在访存延迟

四个档的 llm 实测（Llama-3.2-1B-Q4_K_M，NVMe 直读，不带 `--prof`，
每次干净复位，板端 md5 逐次核对）：

| 档 | q4k 静态 stall | maxLDGrun | q4k gprs | llm decode | tok/s |
|---|---|---|---|---|---|
| **R2（交付）** | 7717 | 1 | 64 | 17174/17271/17128 ms | **3.67/3.65/3.68** |
| ADF 钉住新寄存器对 | 6901（−10.6%） | 1 | **72** | 19572 ms | **3.22（退化）** |
| ADI 复用锚点寄存器对 | 6157（−20.2%） | 1 | 64 | 17324 ms | 3.64（持平） |
| BK7 折叠+重命名批量 | 6042（−21.7%） | **9** | 64 | 17519 ms | 3.60（持平，另 1 次环境静默） |
| nvcc 对照 | — | 17 | — | — | **71.70** |

**两条独立证据链都指向同一结论**：

1. 把地址运算砍掉 20.2%（静态 stall），端到端**不动**。
2. 把每 warp 在飞 load 数从 1 提到 9（`maxLDGrun` 1→9，已超 nvcc 的 17 的一半），
   端到端**还是不动**。

所以 **q4k 既不是地址算术受限，也不是访存延迟受限**。
剩下的限制项是 portable 标量算法本身的**串行相关 FFMA 累加链**：
`q4k_row_dot` 每行一个线程、单一 `acc`，K 个 `acc += t*x` 构成
K 长的相关链（每元素另一条 `ds*q-mm` 与 acc 无关，可并行），
链延迟直接决定每行耗时。编译器**不能重结合浮点加法**（会改变求和顺序与舍入，
破坏与 nvcc 的对拍口径），所以这条链在不改 .cu 的前提下无法缩短。

nvcc 走的是 `IMMA.16864.u4.s4` 整数张量核：一个 warp 拥 16 行，
累加在整数域、由硬件并行完成，根本不存在这条浮点相关链。
**这就是 ≈19.6× 差距的来源，也是它无法靠调度/地址类优化关闭的原因。**

**因此本轮交付 R2**（`nv_backend.c` 逐字节回到 md5 `d8e31cdbfe555127f751adeae68b59b0`，
产物 md5 `3d1d8c6b64746037beb2fb09eab9031b`，`ALL 49 KERNELS VALIDATED`，
q4k `gprs=64`）。折叠与批量两套实现均已从树中移除，不留死代码；
实验源码保留在 `/tmp/nv_ADF_clean.c`（折叠）与 `/tmp/nv_BK7_batch.c`（折叠+批量），
产物保留为 `ops_ADI.cubin` / `ops_BK7.cubin` 供后续复用。

**要真正追平 nvcc，唯一路径仍是让 kfe 支持 inline PTX `mma.sync`**
（`kfe.h` 的 `S_ASM`、`kfe_parse.c` 的 statement 分派）+ 模板实例化
+ NIR intrinsic + IMMA 编码与 fragment 布局。融合核（`gemv_an.cu` 等）
没有 `KUDACC_PORTABLE` 分支，绕不过去。

#### 8.2.13 参考 CUDA 语料得到的 IMMA 完整编码规格（已用 nvcc 实际产物逐位验证）

一份 PTX/SASS 对齐研究语料包含 `impl/ptxalign.py`、`ref/sass-spec`、
`ref/cicc-ir`、`docs/nvidia/parallel-thread-execution`）。本轮从中取到并**用
nvcc 自己的 `ops.cubin` 逐位核对**了 IMMA 规格，把"需要 IMMA"从模糊阻塞项
变成可实施的编码任务。

**一手证据**：nvcc 的 `q4k_gemv` 里实测有 **8 条 IMMA**
（opcode 10 位 `0b1000110111` = `0x237`；注意低 9 位是 `0x037`，
按 9 位掩码扫会漏掉）。全部解码一致：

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

即 `IMMA.16864.U4.S4`，`col_B=1`、`row_A=0`、`Rc=RZ`（D = A*B，不加 C）、
**Rd == Ra**（结果就地写回 A 窗口）。Ra ∈ {8,12,16} 全部 4 对齐、
Rb ∈ {18,10,8,6} 全部 2 对齐，与规格的 CONDITIONS 完全吻合。
**wr=7 rd=7：IMMA 是 coupled 指令，不挂记分板**，结果靠 delay 覆盖
（与语料 `tensor-pipeline.md` 及"nvcc 对常量访存只靠短 delay"的既有实测一致）。

**位域**（`ref/sass-spec/sm_87_instructions.txt` 的 IMMA ENCODING 段，
约 62600–62620 行；记法 `BITS_n_<hi>_<lo>...` 是**高位在前**拼接）：

| 字段 | 位 | 说明 |
|---|---|---|
| opcode | 11..0（+bit91） | `0x237` |
| Pg / Pg_not | 14..12 / 15 | 谓词守卫 |
| Rd | 23..16 | 目的，4 寄存器窗口（128b/lane） |
| Ra | 31..24 | A，4 寄存器，**必须 4 对齐且 ≤ MAX_REG-4** |
| Rb | 39..32 | B，2 寄存器（64b/lane），**必须 2 对齐** |
| Rc | 71..64 | C，4 寄存器；RZ 表示不加 C |
| size | {86..85, 75} | `16864 = 6` |
| srcFmtA | {83, 77..76} | U4/S4 |
| srcFmtB | {84, 79..78} | U4/S4 |
| row_A / col_B | 73 / 74 | 布局 |
| SAT | 82 | 饱和 |
| dst_wr_sb / src_rel_sb / req | 112..110 / 115..113 / 121..116 | IMMA 实测全 7/7/0 |

**位域完整性已用往返编码验证**：把上表所有字段（含 Pg/Pg_not、row_A/col_B、
SAT、e、nan、reuse_e、wr/rd/req、pm_pred、op、opex）从 nvcc 词里解出后
重新编码，**8 条 IMMA 全部逐位复原，0 条失配**。即该位域表是完备的，
可直接用于实现 `nv_imma`。

**fragment 布局**（官方 PTX 文档 §9.7.16.5.11，
`docs/nvidia/parallel-thread-execution/txt/index.txt` 约 34124 行）：
m16n8k64 .u4/.s4 每 lane A = 4×b32、B = 2×b32，
`groupID = laneid >> 2` 等行列公式齐全。

**语料的边界（必须知道）**：`ref/sass-spec/MANIFEST.tsv` 记录 sm_87 文件与
sm_86 **逐字节相同**（nvdisasm 12.8.55 / 13.5.37 捕获），即 GA10B 是通过
GA10x 表覆盖的，不是独立 GA10B dump；`impl/ptxalign.py` 只处理 `wmma.*`
（f64 m8n8k4），**没有 mma.sync 支持**；语料里没有 q4k/GEMV 核，
也没有 sm_86/87 的 cubin。所以 IMMA 的**编码与布局可用**，
但**调度/延迟需自己在 GA10B 上标定**（语料的 IMMA 延迟探针只在 sm_89 上测过）。

**另外两条被语料一手证据否掉的方向**：

* **浮点重结合不可行**：捕获的 cicc 命令行是
  `-ftz=0 -prec_div=1 -prec_sqrt=1 -fmad=1`（`ref/nvcc-dryrun-phases.tsv` 第 24 行），
  **没有 fast-math**；`impl/ptxalign.py` 的 `reassoc_add_chains`
  只重建**整数**左折叠链（`CHAIN_OPS=("add.s32","add.u32")`）。
  即 nvcc 自己也不重结合浮点，本轮"串行 FFMA 链无法在不改 .cu 前提下缩短"
  的实测结论得到独立支持。
* **DP4A/IDP 不能替代**：`IDP.4A.U8.U8/.S8.S8` 编码齐全
  （`sm_87_instructions.txt` 53265–53510），但它是整数点积，
  无法消费 portable 分支的 float 激活而不改变算术语义。

**已完成并验证的一步：`nv_imma` 编码器（阶段④）。**
`nv_sass.h` 加 `enum nv_imma_size`（8816=0/8832=2/16816=4/16832=5/16864=6，
取自规格 1861 行的枚举表，**不是**顺序 0..4）与 `enum nv_imma_fmt`
（U8=0/S8=1/U4=4/S4=5，规格 1883 行）；`nv_sass.c` 加 `nv_imma`，
按上表写位域后走既有 `finish()`（guard + `nv_set_ctrl`）。
`tests/host/test_imma.c` 内嵌从 oracle cubin 捕获的 **8 条 nvcc IMMA 原始词**
及其控制字段，逐位比对：

```
$ make -f tests/host/Makefile.host imma
8 IMMA words checked, 0 failures
```

控制字也一并复现：nvcc 的 IMMA 是 `delay=8, yld=1, wr=7, rd=7, wt=0, reuse=2`
（reuse_b），即**coupled 指令不挂记分板、靠 delay 覆盖结果**。
新增编码器不改变任何现有调用点，交付产物 md5 仍为
`3d1d8c6b64746037beb2fb09eab9031b`（实测复现）。

**剩余工作的实测澄清（把原先的估计收窄）**：

* **模板不是阻塞项**：kfe 已支持常量整型参数的函数模板
  （`kfe_parse.c` 的 `find_template` / `instantiate_template`，
  第 47/836–858 行），`t4_run<32>` 可直接实例化。
* **fragment 布局不需要编译器做数据变换**：`.cu` 的 `t4_run` 已用标量代码
  按 mma 布局准备好每 lane 的 `a[0..3]`/`b.x,b.y`/`c[0..3]`。
  后端只需把这些值放进**对齐的连续寄存器窗口**（A/D 4 个且 4 对齐、
  B 2 个且 2 对齐），是 RA 约束而非布局重写。
* **真正的阻塞项是 GLSL 中间层没有 mma 对应物**：现有 warp 级 builtin
  走的是"映射到已有 GLSL builtin"的路子（`BI_SHFL` → `subgroupShuffle`
  → mesa 的 `nir_intrinsic_shuffle`，见 `codegen/glsl.c:1078`）。
  IMMA 在 GLSL ES 3.10 里**没有对应 builtin**，因此必须在 vendored mesa
  里新增一个 builtin 并降到新的 NIR intrinsic，不能只改 kfe。
* **kfe 完全没有 asm 支持**：`kfe_parse.c`/`kfe.h` 里 grep 不到 `asm`/`S_ASM`，
  拒绝点是第 946 行的 `undeclared identifier`。此前文档里"`kfe.h:137-138`
  有 `S_ASM`"的说法**与源码不符，已更正**。
* **coalescing 是效率差距的机制，且 .cu 自己写明了**：`q4k_gemvr` 上方注释
  "Upload-time layout: [16-row group][super-block][16 headers][4 pairs of
  256-byte lane arrays]. Both quant loads then cover 256 consecutive bytes
  per warp instead of 16 independent 32-byte row segments."
  即重排布局让每 warp 的量化 load 覆盖 256 连续字节，而不是 16 段独立的
  32 字节行片段。这解释了为什么本轮"地址折叠"和"load 批量"都中性：
  两者都不改变每 warp 触碰的 sector 数。**但重排布局的 device 核
  （`q4k_gemvr`/`q4k_gemv3r`）只在 IMMA 分支里**；portable 分支只有
  每线程一行的 `q4k_gemv`。`q4kr_row_dot`（warp 协作、coalesced 的标量点积）
  只出现在 `KUDA_SIM` 段，device 侧没有对应的 portable 核，
  所以**无法靠换核或改引擎绕过 IMMA**。

**剩余阶段**（按依赖顺序）：①kfe 解析 `asm volatile` 并把 mma 模板
desugar 成一个多输出 builtin 调用；②vendored mesa 新增该 builtin →
新 NIR intrinsic；③后端下降该 intrinsic，RA 分配对齐寄存器窗口；
④GA10B 上标定 IMMA 的 producer→consumer delay（coupled，无记分板，
nvcc 用 delay=8/yld=1）；⑤去掉 `-DKUDACC_PORTABLE` 注入
（`src/driver.c:437`）后跑 opseq + llm 对拍与 A/B。

---

#### 8.2.14 更正：portable 标量路径本身就有巨大编译层差距（推翻 8.2.12 的归因）

8.2.12 把差距归给"portable 标量算法 vs IMMA"，**这个归因被新实测推翻**。
关键实验：**用 nvcc 编译同一份 portable 标量算法**（`-DKUDACC_PORTABLE`），
与 kudacc 的产物对比——算法完全相同，只差编译器。

**工具链**：使用一套可原生执行的 aarch64 CUDA 13.5.37 sbsa 工具链
（nvcc/cudafe++/ptxas/nvlink/nvvm/include/crt）：

```
nvcc -arch=sm_87 -cubin -DKUDACC_PORTABLE -o <out> projects/kuda/scripts/ops_all.cu
```

nvcc 按 **C++** 探测宿主编译器，因此环境中需要可用的 `g++` 与 C 开发头文件。

**同算法、同源码的静态对比（q4k_gemv，实测）**：

| | 指令数 | LDG | 带立即偏移 LDG | IADD3 | IMAD.WIDE | IMAD | 静态 stall | maxLDGrun |
|---|---|---|---|---|---|---|---|---|
| kudacc R2 | 1169 | 137 | **0** | **291** | **138** | 11 | **7717** | 1 |
| **nvcc + KUDACC_PORTABLE** | **608** | 134 | **129** | **16** | **2** | 37 | **1573** | **8** |
| nvcc 默认（IMMA） | 1496 | 170 | 158 | — | — | — | 3794 | 17 |

**FFMA 两边都是 128 条**——真正的算术完全一样。差距全在**地址运算与调度**：

* nvcc 全核只有 **2 条 IMAD.WIDE**：64 位基址**算一次**，之后用 32 位
  IMAD/IADD3 维护索引 + LDG 立即偏移（129/134 条带偏移）。
  kudacc **每条 load 重算一次 64 位地址**（138 条 IMAD.WIDE + 291 条 IADD3）。
* nvcc 的 delay 实测众数（结果被下一条立即消费时）：
  **FFMA/LOP3/SHF = 4，IMAD = 5，ISETP = 13，I2F = 2，OP045 = 5，LDG 多为 1**；
  全量分布里 1 和 2 占多数（FFMA：55×1、33×2、24×4、13×3）。
  kudacc R2 用的是 ALU=6 / PRED=13 / WIDE=13 / MIO_COVER=21。
* nvcc 用 **两个写记分板**（LDG `wr=4` 与 `wr=2`，`rd=7` 不用读屏障），
  消费者按 `wt=0x04/0x08/0x10` 精确等待；kudacc 统一 `wr=5 rd=0`。
* nvcc 有 32 条 **opcode 0x045**（kudacc 从不发射），位置在整数掩码与
  消费它的 FFMA 之间，是另一条整数→浮点转换路径；另有 5 条 0x011。

**上板实测（决定性数字，推翻本节上面按静态 stall 做的推断）**：
nvcc + `KUDACC_PORTABLE` 的 llm 实测 **decode 14907 ms = 4.23 tok/s，
prefill 2385 ms**（板端 md5 `10471f92797cc1c5bbbb853d081d3279` 已核对）；
kudacc R2 四次采样 17174/17271/17128/17124 ms = **3.67/3.65/3.68/3.68**
（板端 md5 `3d1d8c6b64746037beb2fb09eab9031b`）。
交替 A/B 脚本带板端 md5 守卫，本轮两次因暂存文件被并发覆盖而判 MISMATCH 并跳过，
**没有产生被污染的数据点**。

**所以编译层空间只有 4.23 / 3.67 ≈ 1.15×，不是静态 stall 比值暗示的 4.9×。**
本节前面由"stall 7717 vs 1573"推出"还有 4–5× 空间"是**错误推断，在此更正**：
静态 stall 差 4.9× 只换来端到端 1.15×，再次印证静态 stall 不是吞吐的预测量。

**差距的正确分解（全部实测）**：

| 对比 | tok/s | 比值 | 含义 |
|---|---|---|---|
| kudacc R2（portable） | 3.67 | — | 当前交付 |
| nvcc + KUDACC_PORTABLE | **4.23** | **1.15×** | **同算法的编译层上限** |
| nvcc 默认（IMMA） | 71.70 | **17.0×** | **算法层差距** |
| 合计 | | ≈19.5× | 1.15 × 17.0 |

**因此 8.2.12 的主结论成立**：要"接近 nvcc"必须走 IMMA；
portable 路径上再怎么优化调度/地址，天花板也只有约 4.23 tok/s。
8.2.14 的价值在于**用同算法对照把这两层差距定量分开**，
并给出 nvcc portable 的具体 codegen 目标（2 条 IMAD.WIDE、129/134 立即偏移、
delay 1–5、双写记分板）——这些是争取那 1.15× 的清单，不是追平 nvcc 的路径。

**delay 降档的上板实测（单变量隔离，结论明确）**：

* `DL4`＝R2 + 只改 `SCHED_ALU_LAT` 6→4：q4k stall 7717→6727（−13%）。
* `CB1`＝BK7（折叠+批量，ALU=6，**opseq 已实测 17 OK/14 FAIL/0 SKIP**）
  + 只改 `SCHED_ALU_LAT` 6→4：q4k stall 5358、IMAD.WIDE 138→73、maxLDGrun 9、
  gprs 64、49 核装载校验全过，**但上板 opseq `0 OK, 0 FAIL, 31 SKIP`，
  第一个核就 `trapped addr=80000000`**。

BK7 与 CB1 只差这一个变量，故**归因明确：blanket ALU=4 不安全**，
`nv_backend.c` 原注释"nvcc mode 4 is too tight here"在 R2 的结构下**依然成立**
（此前以为它只适用于更早的跨区域覆盖漏洞状态，这个猜测被推翻）。
argmax_f32 满是 ISETP/SEL 链，SEL 被一并降到 4 会读到陈旧谓词/选择值。

* `DL5`＝R2 + **逐 opcode** 降档：只把 FFMA/FADD/FMUL/FMNMX/LOP3/SHF
  降到 4（nvcc 实测众数），SEL/MOV/IADD3/IMAD 保持 6、ISETP 保持 13。
  q4k stall 7717→7345（−4.8%），q6k 2388→2252，gemv 1622→1576，
  rmsnorm 4712→4654，vec_add 1096→1076。
  **上板同样 trap**：opseq `0 OK, 0 FAIL, 31 SKIP`，argmax_f32 `SKIP (A=0 B=-1)`、
  `trapped addr=80000000`（板端 md5 `9557b91d39dce12b0f6899edc7f42961` 已核对）。
  即**把 LOP3/SHF 降到 4 也不安全**，即使 SEL/IADD3/IMAD 保持 6、ISETP 保持 13。
  同轮 llm 因故障态下 /mnt 未挂成功而报 `'<整条命令>' not found`，无有效吞吐数据。

**delay 方向的最终结论**：blanket 与逐 opcode 两种降档都在 argmax_f32 上 trap，
**R2 的 ALU=6 是 load-bearing 的**，nvcc 的 4 不能直接搬过来。
结合折叠/批量的中性结果，**本轮可安全实施的编译层杠杆已全部试尽，
都没有拿到那 1.15×**。交付档维持 R2。

**下一步优先级**：追平 nvcc 的唯一路径仍是 IMMA（见 8.2.13 的规格与阶段拆解）。
若只争取 portable 路径那 1.15×，清单是：①把 64 位基址提到循环外、
循环内只做 32 位索引 + LDG 立即偏移（对标 nvcc 的 2 条 IMAD.WIDE）；
②delay 模型按上表逐 opcode 标定；③多写记分板 + 精确消费者等待；
④查清 0x045/0x011 的语义。**注意收益上限只有约 15%**，
且本轮已两次实测"静态大幅改善、端到端中性"，投入前应先估收益。

#### 8.2.15 IMMA  lowering 全链路已打通（测试核实测），剩余阻塞在 kfe 指针模型

**已完成并实测**：inline PTX `mma.sync` → kfe → GLSL `__intrinsic_imma` →
mesa NIR intrinsic → 后端 IMMA，**整条链路在一个测试核上跑通**。

改动清单（全部为增量，默认产物逐字节不变）：

| 层 | 文件 | 改动 |
|---|---|---|
| NIR | `nir_intrinsics.py/.h/.c` | 新增 `imma` intrinsic（7 源、4 分量目的），按字母序插入生成表，953 项枚举与表逐项对齐 |
| GLSL IR | `glsl/ir.h` | `ir_intrinsic_imma` |
| GLSL builtin | `glsl/builtin_functions.cpp` | `_imma_intrinsic()`（uvec4 返回、7 个 uint 参数）+ `add_function("__intrinsic_imma", ...)` |
| GLSL→NIR | `glsl/glsl_to_nir.cpp` | ir→nir 映射 + 加入通用 `emit(instr, ir)` 分支 |
| kfe | `kfe_builtins.h` / `kfe_parse.c` | `BI_IMMA`；`asm volatile` 语句解析，只认 m16n8k64 u4/s4，desugar 成 11 参数 builtin 调用（4 输出 lvalue + 7 输入） |
| codegen | `codegen/glsl.c` | `BI_IMMA` 发射 `{ uvec4 _imma = __intrinsic_imma(...); o0=_imma.x; ... }`；uniformity 归为 UNIF_DIV |
| 后端 | `nv_backend.c` | `case nir_intrinsic_imma`：分配对齐寄存器窗口、搬入 A/B/C、发 IMMA、搬出 4 分量 |
| 编码器 | `nv_sass.c/.h` | `nv_imma`（8.2.13 的位域表） |

**测试核实测**（`/tmp/mmatest/t.cu`，含一条 T4_IMMA 形式的 asm）：
发射 `IMMA.16864.U4.S4`，`Rd=R20 Ra=R16 Rb=R8 Rc=R20 colB=1`，
**Ra%4=0、Rb%2=0、Rd%4=0**，满足规格的 MISALIGNED_REG_ERROR 条件。

**踩到的坑（实测）**：窗口扫描必须从**绝对对齐**的寄存器号起
（`(first_alloc+3)&~3`），而不是从 `first_alloc` 起步长 4——
后者在 `first_alloc=5` 时给出 R17/R21，全部未对齐。

**回归验证**：默认（portable）49 核产物 md5 仍为
`3d1d8c6b64746037beb2fb09eab9031b`，`ALL 49 KERNELS VALIDATED`。
即所有改动都是增量的，未触碰现有路径。

**剩余阻塞（不在 IMMA 本身，而在 kfe 的指针模型）**：
用 `-UKUDACC_PORTABLE` 编 `q4k_gemv.cu` 时，`t4_run<32>` 内联依次触发
四个 kfe 限制，已修前三个：

1. `device pointer arg with unknown target`（`glsl.c:1991`）——
   融合入口给未使用的矩阵传 NULL。已修：`ptr_binding` 把 null 常量绑到
   SSBO 0 偏移 0（这些指针都被 `if (Wn)` 守卫，从不解引用）。
2. `unsupported pointer expression`（`emit_ptr`）——已修：null 常量发射 `0u`。
3. `symbol table full (inlining)`——`KFE_MAX_SYMS` 256→1024。
4. `pointer truth test on non-parameter pointer`——已修：新增
   `sym_isnull[]`，内联时记录 null 绑定，`emit_ptr_nonnull` 对其发射 `false`。

**当前停在**：修完上述四项后，`t4_run` 里另有一处
`unsupported pointer expression`。临时给 `emit_ptr` 的 DECLINE 加上
kind/op 打印后实测定位为 **kind=13 即 `E_COMPOUND`**，来源是
`q4k_gemv.cu:404` 的 `const uint32_t *v = (n & 1) ? od : ev;`
——两个**局部数组**退化成指针后做三元选择。`emit_ptr` 的 E_TERNARY 分支
会递归到数组符号，但局部数组不是 SSBO 也不是 shared，落到 E_COMPOUND 形态。
这是 kfe 局部数组指针模型的独立课题，与 IMMA 无关（诊断代码已移除）。
另外 q6k 的 `m16n8k32 u8/s8` asm 尚未支持（kfe 明确拒绝并跳过该模板）。

**尚未验证**：IMMA 的**数值正确性**与**性能**都还没上板——
测试核只验证了编码与对齐，没有对拍。GA10B 上 IMMA 的
producer→consumer delay 也仍需标定（nvcc 用 delay=8/yld=1、无记分板）。

#### 8.2.16 IMMA 上板执行成功但数值未对齐：已排除项与下一步探针

**已确证**：IMMA 在 GA10B 上**实际执行、无 fault**（opseq 打印 QMD、正常同步）。
新增 `mma_test` 用例（`opseq.c`，A/B 双 cubin 对拍，无宿主参考），
nvcc 与 kudacc 编同一份含一条 `mma.sync.m16n8k64.u4.s4` 的 .cu。

**实测值**：nvcc `fffff850`（= −1968，合理的 nibble 点积），
kudacc `6cacceb1`，四个 lane 全同。

**已逐项排除（每项都单独上板）**：

| 假设 | 试法 | 结果 |
|---|---|---|
| 结果时序 | IMMA delay 8 / 15 | 值不变 |
| D/C 形式 | 独立 D 窗口 + 零种子 vs nvcc 原地 `Rd==Ra, Rc=RZ` | 值不变 |
| 窗口重叠 | B 窗口重叠检查从"只比基址"改成"比整个 4 寄存器范围" | 值不变 |
| 调度未建模 IMMA | 把 0x037 加入 `sched_fixed`，`sched_srcs` 收 A×4/B×2/C×4 全窗口，`sched_defs` 写 4 寄存器 | 值不变 |
| reuse 标志 | 补 nvcc 的 `reuse=2`(reuse_b) | 值不变 |
| 编码差异 | 逐位 diff 两条 IMMA 的非寄存器位（含 size/fmt/rowA/colB/SAT） | **完全相同** |
| harness/绑定/暂存 | 同一 harness 跑一个**不含 IMMA** 的平凡核 | **bit-exact** ⇒ 排除 |
| 等于某个输入和 | 用 harness 的 xorshift 复算 a0+a1+a2+a3 等 | 不等于 |

**关键观察**：错误值在**改变寄存器号、窗口形式、延迟、reuse 之后完全不变**，
说明它不随这些量变化——指向 **IMMA 发射时刻 A/B 窗口的实际内容**，
或 **D 片段到 4 个分量的读出映射**，而不是编码或时序。

**下一步探针（尚未做）**：写一个把 **A 窗口原始 4 个字**与 **D 片段原始 4 个字**
分别直接存到 global 的核，与 nvcc 同核对比。这能把"输入错"与"读出错"一次分开，
比继续猜编码/时序有效。

**注意**：`nv_imma` 的编码器本身已对 nvcc 的 8 条真实 IMMA 逐位复现（8/8），
所以问题不在编码函数，而在**喂给它的寄存器内容或读出**。

#### 8.2.17 决定性诊断：IMMA 是空操作（哨兵原样读回）

> **本节结论已被 §8.2.19 的上板实测推翻**：IMMA 一直在执行，真因是消费者读得太早
> （delay 字段最大 15，不足以覆盖 IMMA 结果延迟）。保留本节以记录推理过程与教训。

在 D 窗口发射 MMA **之前**先写入哨兵 `0xdeadbeef`，上板实测：

```
A(nvcc): 87985aa5 155b24a3 4820f4c4 81b3ac98 | ffffff0c ffffff0c fffffd1c fffffd1c
B(kuda): 87985aa5 155b24a3 4820f4c4 81b3ac98 | deadbeef deadbeef deadbeef deadbeef
```

**A 输入四个逐位相同，D 读回哨兵原值** ⇒ **IMMA 根本没有写 D，指令等价于空操作**。
这一步把前面所有"数值不对"的猜测收敛成一个确定事实：不是算错，是**没执行/没写回**。

**此前已逐项单独上板排除**（每项都改一个变量）：delay 8/15、原地 `Rd==Ra` vs 独立 D 窗口、
语料 §3 的连续 D,A,B,C 布局、nvcc 实际排列（B 在 A 下、D 在 A 上）、
B 窗口重叠检查扩到整范围、`sched_fixed`/`sched_srcs`/`sched_defs` 全窗口建模、
`reuse=2`、`wt_mask=0x20`。两条 IMMA 的**非寄存器位逐位 diff 完全相同**，
控制字仅 delay/wt/reuse 不同（都是调度提示，非功能位）。

**已修复的真实缺陷（探针发现）**：窗口分配原先扫 `c->used` 找空洞，
但那是**活区间映射**，线性扫描结束时会 `memset(...,0)` 释放（`nv_backend.c:2109`），
所以扫出的"空洞"是别处仍活的寄存器——B 窗口压在 a3/b0 上把它们覆盖了
（实测 a3 变成 b0 的值）。改为在 `max_reg` 之上分配后 **A 输入四个逐位对齐**，
失配点从 byte 12 移到 byte 16。这是本轮唯一确证修复的缺陷。

**剩余唯一差异指向 cubin 元数据**：`e_flags` 两侧相同（`0x6005704`），
但 `.nv.info.mma_test` 内容不同——nvcc 108 字节、kudacc 64 字节，
nvcc 含 kudacc 没有的属性项（含 `0x1b`、`0x5f`）。
**下一步应比对 `.nv.info` 属性语义**，确认是否有张量管线/寄存器数相关的必需属性；
这比继续改编码或时序更有依据，因为编码已证明等价而指令仍不写回。

**语料可参考的部分（已用）**：`tensor-pipeline.md` §3 给出 D,A,B,C 连续窗口布局
（16864 U4/S4 沿用 16832 的 D=0,A=4,B=8,C=10,end=14）；
`tensor_latency_probe.py` 实测确认 HMMA/IMMA/BMMA 是 **coupled**（无写记分板，
消费者不带 wait），解释了为什么加记分板/改 delay 都无效。
但语料**没有 sm_86/87 cubin、没有 q4k/GEMV 核、ptxalign.py 不支持 mma.sync**，
所以没有现成实现可抄；且 §3 的布局与 nvcc 实际 sm_87 寄存器排列不一致
（nvcc 是 B=6,A=8,D=12），说明该表描述的是 lowering 内部窗口而非最终寄存器序。

**新增线索（已定位到具体属性，尚未上板验证）**：用 CuAssembler 的
`CuNVInfo.py` 属性表解出两侧 `.nv.info.<kernel>`：

| 属性 | nvcc q4k_gemv | nvcc mma_test | kudacc mma_test |
|---|---|---|---|
| `0x36 EIATTR_SW_WAR` | **2** | **2** | **缺失** |
| `0x37 CUDA_API_VERSION` | 130 | 135 | 缺失 |
| `0x35 SW2861232_WAR` | 0 | 0 | 缺失 |
| `0x66`（sm_75 表未收录） | — | 3 | 缺失 |
| `0x0a/0x19/0x17/0x1c` | 有 | 有 | 有 |

**`EIATTR_SW_WAR = 2` 是 nvcc 两个含 IMMA 的核都带、而 kudacc 完全没有的
软件 workaround 掩码**，曾是当前最有依据的候选。**已于 2026-12-13 上板实测排除**，见 §8.2.18。

注意 `EIATTR_WMMA_USED (0x2b)` **不是**差异项——nvcc 的两个 IMMA 核都没有它。

#### 8.2.18 SW_WAR 上板排除、串口真因、以及"读得太早"新假设

**先纠正上一节的一处错误陈述**：上一节写的"已实现 SW_WAR=2"**当时其实没有生效**。
那次 python 替换用的模式（`attr_hdr(bo, EIATTR_REGCOUNT, 4)`）与 `nv_cubin.c` 的真实结构
（`attr_u32v(kinfo, ...)` / `attr_u32v(&ginfo, ...)`）不匹配，替换静默失败，
而脚本只检查了 `#define` 是否插入就报 "applied"。当时产物 md5 变成 `462e5c21…`
是**同一轮的 IMMA 窗口分配修复**造成的，与 SW_WAR 无关。
`git diff HEAD -- nv_cubin.c` 为空证实了这一点。**教训：改完必须核验产物里真的有该属性，不能只看脚本自报。**

**本轮按真实结构实现并逐字节核验**：在 `kernel_info()` 里加
`{ uint32_t war = 2; attr_u32v(kinfo, EIATTR_SW_WAR, &war, 1); }`。
产物原始字节 `04 36 | 04 00 | 02 00 00 00`（fmt4 / id 0x36 / len 4 / val 2），
与 nvcc 的 SW_WAR 字节**逐字节相同**，49 核全部带上。
（注意 `attr_hdr` 只写 **2** 字节，不是 4；按 4 字节解析会把 len 读错、值读成空。）

**上板结果：无效。** `opseq ops_R.cubin ops_S1.cubin mma_test`：

```
A(nvcc): 87985aa5 155b24a3 4820f4c4 81b3ac98 ffffff0c ffffff0c fffffd1c fffffd1c
B(kuda): 87985aa5 155b24a3 4820f4c4 81b3ac98 00000000 00000000 00000000 00000000
==== opseq: 0 OK, 1 FAIL, 0 SKIP ====
```

**`EIATTR_SW_WAR = 2` 由此被实测排除。**

**"串口命令未送达"的真因找到了**：`serial_send` 的参数形状是
`{"command":"...","wait":N,"eol":"cr"}`，**不是** `{"data":"...\n"}`。
用错形状时 RPC 返回成功但命令根本不进串口——这正是此前多次"上板对拍未跑成"的原因，
不是硬件或 NFS 问题。可用脚本 `/tmp/mmarun.sh` 里是正确形状。

**本轮另外逐项排除的候选**（都靠实测/反汇编，不是推断）：

- **BMOV 屏障初始化前导**：nvcc 的 mma_test 开头有 `ISETP/@P0 BRA` 守卫的
  `BMOV.32 B0,0xffffffff` + `BMOV.32.CLEAR B1..B15` 链。反汇编 kudacc 产物确认
  **kudacc 也发射了 B0..B15 共 16 条 op=0x155**（只是无守卫、src 用 RZ），故不是差异项。
- **QMD 寄存器数不足导致写回被丢弃**：kudacc `.nv.info` 的 `EIATTR_REGCOUNT=64`，
  而 text 段实际引用的最高寄存器是 **R55**（D 窗口 R52..R55），64 覆盖得住，排除。
- **功能位差异**：把两边 IMMA 全 128 位取出比对，hi 的低 32 位**都是 `0x007844ff`**
  （含 Rc/size/fmtA/fmtB/rowA/colB/SAT），差异全部落在绝对位 105–126 的控制区。
  再次确证编码功能等价。

**控制字段的正确解码**（此前解错过：控制位是 **128 位指令的绝对偏移**，
hi 字只承载 bit 64..127，所以要 `(hi >> (105-64)) & 0xf`，直接 `hi>>105` 恒为 0）：

| | delay | yld | wr_bar | rd_bar | wt_mask | reuse |
|---|---|---|---|---|---|---|
| nvcc mma_test | **7** | 1 | 7 | 7 | **0x04** | **0** |
| kudacc（改前） | **6** | 1 | 7 | 7 | 0x20 | 2 |

**新假设：不是"没执行"，而是"消费者读得太早"。** IMMA 是 coupled（wr=rd=7，无写记分板），
结果只由 **delay** 覆盖。kudacc 的 IMMA 后面紧跟 4 条 `MOV R11..R14, R52..R55`，
各自 delay=1。若 IMMA 的结果延迟大于插入的空拍，MOV 读到的就是**旧值**——
哨兵原样读回与此完全一致，**不必假设指令没执行**。
此前测 delay 8/15 都是在**窗口分配修复之前**做的，结论不能沿用。

**并且找到了 delay 被谁改掉**：lowering 里写的是 `ic.delay = 8`，但产物里是 6。
原因是调度器两处覆盖——`sched_fixed(0x037)` 返回 1，于是
`if (sched_fixed(op) && d > SCHED_MIN) d = SCHED_MIN;` 钳制发射延迟，
且 `else if (sched_fixed(op)) lat = SCHED_ALU_LAT;`（=6）决定消费者就绪时间。
本轮给 IMMA 开了专用分支（豁免钳制 + `lat = 15`），产物 delay 确实变成 **15**。

**另一个反复踩到的构建坑**：改完 `nvcompiler` 只 `make` 该库**不够**，
必须回 `projects/kudacc` 重链 `make bin/kudacc bin/kudacc-nv`，否则用的还是旧编译器。
本轮第一次改 delay 后产物没变就是这个原因（`/tmp/mk.sh` 也只建 `kudacc-nv`）。

#### 8.2.19 突破：IMMA 一直在执行，"空操作"结论被推翻

**§8.2.17 的"IMMA 是空操作"结论是错的。** 真因是**消费者读得太早**，
而 delay 字段只有 4 位（最大 15），不足以覆盖 IMMA 的结果延迟。

在 IMMA 与 D 拷贝之间插入 **4 条 `nv_nop`（各 delay=15）**后上板实测：

```
A(nvcc): 87985aa5 155b24a3 4820f4c4 81b3ac98 | ffffff0c ffffff0c fffffd1c fffffd1c
B(kuda): 87985aa5 155b24a3 4820f4c4 81b3ac98 | 00000000 ffffff0c fffffd1c fffffd1c
```

**c1/c2/c3 三个值与 nvcc 逐位相同**，只有最早被读的 c0 仍是旧值。
这同时证明了三件事：

1. **IMMA 在 GA10B 上确实执行并写回 D**——编码、寄存器窗口、对齐全部正确；
2. **失配是纯时序问题**，且与读取顺序严格相关（越早读越错）；
3. 哨兵原样读回**不需要**用"指令没执行"解释——读得早就是会读到哨兵。

**为什么此前所有 delay 实验都失败**：delay 最大 15，而 IMMA 结果延迟远超 15 拍。
nvcc 之所以正确，是因为它的 IMMA 后面隔了约 6 条指令（`MOV R7,0x4`、两条 IMAD、
四条 a0..a3 的 STG）才读 D，自然凑够了拍数；kudacc 紧接着就读。
**加记分板也没用**——IMMA 是 coupled，wr=rd=7，本来就没有写记分板可用。

**同时修掉的真实功能缺陷**：此前 `Rc` 恒为 `NV_RZ`，**C 种子被完全忽略**。
现已分配独立 C 窗口（`cw = base+10`，4 个寄存器）并把 `intr->src[6]` 填进去，
窗口上界从 `base+10` 扩到 `base+14`。对 `{%10,%10,%10,%10}` 这种四路同值的 asm 形式，
把该值复制四份即语义正确。实测产物 `Rc=56`，C 窗口填充指令
（`MOV R0,0x10000000` + `MOV R56..R59,R0`）确认发射。

**已确认（8 条 NOP）**：上板实测 `mma_test OK (bit-exact)`，`==== opseq: 1 OK, 0 FAIL, 0 SKIP ====`。
**kudacc 的 IMMA 张量核路径在 GA10B 上已与 nvcc 逐位一致。**

注意全 49 核产物 md5 仍为 `7d6b30e4f005117306d58715da4757dc`（与只加 SW_WAR 时相同），
说明 `ops_all.cu` 目前**没有走到 IMMA 路径**（q4k/q6k 仍需 KUDACC_PORTABLE 才能编过），
故 NOP/C 种子改动不影响交付档。IMMA 编码器单测仍 8/8。

#### 8.2.20 让 q4k_gemv 走 IMMA：局部指针缺口（已定位，未完成，改动已回退）

**为什么产物里一条 IMMA 都没有**：`projects/kudacc/src/driver.c:437` **无条件**加
`-DKUDACC_PORTABLE`，所以 q4k/q6k 永远走可移植标量分支。本轮加了 opt-in 开关
`KUDACC_TENSOR=1`（不设则行为与产物逐字节不变）。开启后实测：产物从 49 核降到 **47 核**，
**`q4k_gemv` 与 `q6k_gemv` 整个消失**——编译失败被静默丢弃，且主日志里看不到原因。
单独编 `q4k_gemv.cu` 才拿到真实报错。

**q6k**：`m16n8k32 u8/s8` 的 asm 形式不被支持（kfe 只认 `m16n8k64 u4/s4`），模板实例化被跳过。

**q4k 的阻塞是局部指针模型，不是三元表达式本身**。用最小核实测确认：
连 `unsigned a[8]; unsigned *p = a; p[3]` 都报 `pointer index with unknown buffer binding`。
原因是局部数组发成直接 GLSL 数组 `s%d[]`，而指针用字节偏移模型，两者不互通；
`ptr_binding()` 对局部数组返回 -1。

诊断（打印实际 kind，不靠猜）：数组名在表达式里是 **`E_COMPOUND`(kind=13, ninit=1, 指针类型)**
包着一个 `E_BINOP(ADD, a=E_VAR 数组, b=…)`，即数组退化的包装。

**本轮实现过的修法**（有效但 incomplete）：
1. `emit_ptr` 对单元素 `E_COMPOUND` 递归解包；
2. gctx 加 `sym_pinit[]` 记录指针局部的初始化式，`eindex`/`eassign_stmt` 在绑定未知时
   把指针替换回初始化式再索引（`p[i]` → `a[i]`），并支持三元基址发 `cond ? b[i] : c[i]`；
3. `emit_ptr` 对指向私有局部数组的指针发 `0u`（其数值不再被使用）。

最小两例（直接局部指针、三元局部指针）**都编过了**，且 GLSL 正确化成 `s2[3] + s2[5]`。
但 q4k 仍失败：先是写侧 `assign to unknown buffer`，补上写侧替换后仍失败，
诊断显示 `basekind=E_VAR sym=59/65 **pinit=NULL**`——这些指针的初始化式没被记录，
走的是另一条声明/内联路径（`glsl.c:2037` 一带），需要补齐记录点。

**并且该改动引入了默认路径回归**：`attention_decode_gqa2.glsl:656/675` 报
`second and third operands of ?: operator must have matching types`——
回退把某些 vec4 的 SSBO 读变成了标量直索引。**故 glsl.c 的全部局部指针改动已回退**
（恢复 `/tmp/glsl_pre_ptrdiag.c`），默认产物重新逐字节等于 `7d6b30e4f005117306d58715da4757dc`。

**保留下来的**：`driver.c` 的 `KUDACC_TENSOR` opt-in（默认不改变行为）、
后端 IMMA  lowering/NOP/C 种子（已上板逐位验证）、`nv_cubin.c` 的 SW_WAR。
IMMA 探针产物 md5 `f3991e5626b7017b00430423f71ffc62` 与上板验证版一致，编码器单测 8/8。

**下一步**：补齐所有指针声明/内联路径的 `sym_pinit` 记录，并让局部指针的读写
保持原有 SSBO/vec4 类型路径（只在绑定确实未知时才走直索引回退），避免 vec4 回归。

#### 8.2.21 全算子对拍分类，并定位 softmax 跨 warp 归约的真 bug（STS 丢谓词）

**全套实测（A=nvcc 同算法 portable，B=kudacc）**：`19 OK / 12 FAIL / 1 SKIP`
（此前为 17/14）。`mma_test` 在全套里 SKIP，因为交付档不含该核；单独对拍已 bit-exact（§8.2.19）。

**12 个失配分成两类，性质完全不同**：

| 类 | 算子 | maxULP | maxrel | nbig(>1e-5) |
|---|---|---|---|---|
| ULP 级（8） | silu_mul / gelu_mul / sigmoid_mul / silu / gelu | 3–7 | ≤5.3e-07 | 0 |
| ULP 级 | layernorm | 110 | 6.76e-06 | 0 |
| ULP 级 | softmax_b32 | 4 | 2.74e-07 | 0 |
| ULP 级 | rope_neox | 416 | 4.67e-05 | 2 |
| **结构性（4）** | softmax | 25464534 | **0.877** | 3072 |
| **结构性** | softmax_b64 | 8585587 | **0.506** | 2048 |
| **结构性** | softmax_b128 | 16722532 | **0.748** | 1024 |
| **结构性** | softmax_b512 | 34505592 | **0.941** | **8192（全错）** |

**量化线索**：softmax_b512 首元素 A=0.000729098392、B=0.0121555813，
**B/A ≈ 16.67 ≈ nw=16**（block=512 → 16 个 warp）。输出被整体放大 nw 倍
⇒ `inv=1/s` 偏大 ⇒ **sum 只累加了约一个 warp 的分区**。
`softmax_b32`（nw=1）只有 ULP 差，进一步把范围锁死在**跨 warp 第二段归约**。

**逐项排除**（都靠反汇编/读产物，不靠推断）：
- GLSL 语义正确：`sh17[wid]=v`（lane==0 守卫）、`sh17[lane]`（lane<nw）、
  第二段 shuffle、`red[0]` 回写，逐行核对无误。
- **SHFL 未被谓词化**（全部 guard=7），且同阶段 5 条 SHFL 编码互不相同
  （delta 已区分），故"受守卫 shuffle 返回 0"与"delta 没区分"两个假设都排除。

**确证的根因：共享存储的守卫谓词被丢掉。** 同一核同一位置对比：

| | `red[wid]=v` | `red[0]=v` |
|---|---|---|
| nvcc-portable | **`STS guard=9`**（P1 谓词）addr=2 | **`STS guard=9`** addr=255 |
| kudacc | **`STS guard=7`（无守卫）** addr=0 | **`STS guard=7`** addr=0 |

kudacc 4 条 STS 与 4 条 LDS **全部 guard=7**，nvcc 同位置是带谓词的 STS。

**但"谓词被丢掉"这个结论下得过早，必须纠正**：进一步反汇编 STS 外围发现 kudacc
用的是**分支守卫**而非谓词：

```
/*0d70*/ ISETP  guard=7  a=R9        <- lane==0 测试
/*0d80*/ BMOV/BCLEAR
/*0d90*/ op=145 (BSSY)
/*0da0*/ op=147 (BRA) guard=8 (@P0) b=64
/*0db0..0dd0*/ 地址计算
/*0de0*/ STS   guard=7               <- 被分支围住的存储
/*0df0*/ op=141 (BSYNC)
/*0e00*/ BAR
```

即 nvcc 用 `@P1 STS`，kudacc 用 `@P0 BRA` + BSSY/BSYNC 包住无守卫 STS。
**两种形式都可能正确**，所以不能仅凭 guard=7 断定 bug。
尚未确证的是：该分支的**谓词极性**与**目标地址**是否真的让 lane!=0 跳过存储。

**下一步（精确）**：核对 0d70 ISETP 的比较码与 0da0 BRA 的目标语义，
确认 lane!=0 是否跳过 0de0 的 STS；必要时上板用只含 `if(lane==0) red[wid]=v`
的最小核对拍 nvcc。这是当前对"结果与 nvcc 一致"最高价值的修复点，
但**根因尚未确证，勿当结论**。

#### 8.2.22 最小归约核上板确证：归约算对了，但结果只到 thread 0

不再推断分支语义，直接做最小核上板对拍（`/tmp/redt/r.cu`，opseq 新增 `red_test` 用例）：
block=64、grid=1、`in[i]=1.0f`，只做 `sm_block_reduce` 的等价流程，
最后 `out[tid]=red[0]`。**正确值应为 64.0（0x42800000）全部 64 个元素。**

nvcc 对照档用 aarch64 参考环境中的 CUDA 13.5 sbsa nvcc `-arch=sm_87 -cubin` 现编。上板实测：

```
A(nvcc): 42800000 42800000 42800000 42800000 42800000 42800000 42800000 42800000
B(kuda): 42800000 00000000 00000000 00000000 00000000 00000000 00000000 00000000
63/64 differ, maxULP=1115684864 maxrel=1 nbig=63 first=1
```

**只有 thread 0 得到正确的 64.0，其余 63 个线程全为 0。**

**这推翻了 §8.2.21 的"sum 只累加一个 warp 分区"推断**：thread 0 拿到 64.0 说明
**跨 warp 归约本身算对了**（两个 warp 的 32 都累加进去了）。真正的缺陷是
**归约结果没有传播到其他线程**——`out[tid]=red[0]` 对 tid!=0 读出 0
（opseq 把 out 预置 0，所以 0 也可能是这些线程根本没执行到存储）。

**SHFL 编码已排除**：nvcc `SHFL.DOWN PT,R2,R5,0x10,0x1f` 与 kudacc 对应指令
`lo XOR=0x0c0a0000`（仅寄存器字段）、`hi XOR=0x0229da0000000000`（全部落在控制位
105–126），功能位一致。nvdisasm 报 kudacc 的 `shfl__RII opex 0x1f undefined`
（同样也报 `bmov_clear__Rd`、`exit_`），属 kudacc 把某个 don't-care 扩展字段填 0x1f
而 nvcc 填 0，**不是功能差异**——否则 b32 不可能只有 ULP 差。

**kudacc 第二个 `if(wid==0)` 的结构可疑点**（待确证，勿当结论）：
第一个 `if(lane==0)` 有完整 `BSSY(02a0) → @P0 BRA(02b0) → STS(02e0) → BSYNC(02f0)`；
第二个 `if(wid==0)` 只有 `@P0 BRA(0390)`，**没有配对的 BSSY/BSYNC**，
且块内 LDS/SHFL/STS 全为 guard=7。nvcc 同位置用 `@P1 BRA` + 块内 `@!P1 LDS`、`@!P0 STS`。
另有 `/*04e0*/ BRA guard=7 imm32=16` 与 `/*0520*/ op=14d guard=8` 两处控制流需核对。

**下一步**：用 nvdisasm 对 kudacc 探针逐条反汇编（需先绕开 opex 0x1f 报错，
例如把该字段临时置 0 再反汇编，仅用于阅读、不改交付），确认 0390/04e0/0520 三处
分支的目标与极性，定位为何 tid!=0 拿不到 red[0]。

#### 8.2.23 确证根因：`straight_exit` 误判把剩余整段核谓词化 EXIT 掉

**判别实验链（全部上板实测）**：

1. `r.cu`（完整跨 warp 归约，末尾 `out[tid]=red[0]`）：只有 thread0 得 64.0，其余 63 个全 0。
2. `r2.cu`（末尾改 `out[tid]=(float)tid+1000.0f`，**完全不读 shared**）：
   **仍然只有 thread0 写出**（A=447a0000,447a4000,…；B=447a0000 后接 63 个 0）。
   ⇒ **bug 不在 LDS/共享归约，而是线程根本没执行到末尾**。
3. `r3.cu`（只留嵌套 if，存储死代码被消除）：kudacc 产物 480 字节、**无任何分支**，
   nvcc 640 字节保留分支 ⇒ 死存储消除本身正常。
4. `r4.cu`（`out[tid]=red[0]+(float)tid`，**存储活**）：复现问题，且 SASS 对比给出决定性证据。

**op=0x14d 的身份用 nvcc 反汇编确证为 `EXIT`**（nvcc r4 的 0x260 处即 EXIT）。

| | 嵌套发散 if 的 lowering |
|---|---|
| nvcc r4 | `BSSY B0(0170) → ISETP.NE P0(0180) → @P0 BRA(0190) → STS(01d0) → BSYNC B0(01e0) → BAR(01f0)` |
| kudacc r4 | **`EXIT guard=8`(01d0) → STS(0220) → BAR(0230) → LDS(0270)**，**无 BSSY/BSYNC** |

kudacc 在 STS **之前**发了一条谓词化 EXIT，凡谓词成立的 lane 直接退出核，
后面的 STS/BAR/LDS/STG 全部不执行 ⇒ 只有 thread0 写出。**与实测症状完全吻合。**

**代码级根因**（`nv_backend.c` emit_if 的谓词化 EXIT 快路径）：

```c
bool straight_exit =
    merge_blk == nir_impl_last_block(c->impl) ||      /* ← 错误析取项 */
    (ninstr == 1 && only->type == nir_instr_type_jump && (return || halt));
```

**"merge 块是最后一个块"不等于"merge 块只含 return"**：正常情况下最后一个块
装着**剩余整段核**（r4 里是 BAR/LDS/FADD/STG/return）。该析取项因此几乎恒真，
把 `if(cond){body}` 一律发成 `@!P0 EXIT`，让本该继续的 lane 全部提前退出。

**修复**：删掉该析取项，改为 `ninstr == 0 || (ninstr==1 && 仅 return/halt 跳转)`。
即只有 merge 块确实为空或只含一条返回跳转时才允许谓词化 EXIT。

**影响面**：默认 49 核产物 md5 从 `7d6b30e4f005117306d58715da4757dc`(634760B)
变为 `a5fd01cc59cf92ceb5e440bb7de5f720`(634504B)，说明该缺陷影响多个真实核，
不只是 softmax。上板复验结果见下节。


**上板复验结果（重要：修复正确但引发回归，已回退）**：

- **`r4` 隔离核：`OK (bit-exact)`** ⇒ 根因判定与修复方向**正确**，
  谓词化 EXIT 确实是不该存在的，去掉后 64 个线程全部写出。
- **全套却变差**：`18 OK / 13 FAIL / 2 SKIP`（修复前 `19 OK / 12 FAIL / 1 SKIP`）。
  - **`argmax_f32` 从 OK 回归为 MISMATCH**（多出的 1 个 FAIL）。
  - **softmax 从部分错变成全错**：softmax 6048→8192、b64 3940→8192、b128 4821→8192
    （nbig 同步升到 8192）；b512 与 b32 不变。
  - 第 2 个 SKIP 是 `red_test`（交付档不含该核），属预期。

**已排除"继承 GPU 故障态"**：按归因规则逐核 diff SASS，
`argmax_f32` 4096→4048 **CHANGED**、`softmax` 7152→7104 **CHANGED**、
`rmsnorm` 6928→6880 CHANGED（仍 OK）、`vec_add`/`q4k_gemv` **IDENTICAL**。
即回归确由本改动引起，不是故障态继承。

**回归机理（与既有实测事实一致）**：去掉谓词化 EXIT 后，内层发散 if 改走
**BSSY/BSYNC** 路径，而**BSSY 活跃区内的 `BAR.SYNC.DEFER_BLOCKING` 不跨 warp 同步**
（见 §8.2 既有三层修复第 (2) 项）。softmax/argmax 的归约 BAR 因此落进 BSSY 区，
跨 warp 同步失效 ⇒ 比原先更错。**旧的谓词化 EXIT 虽然对 r4 是错的，
却恰好让这两个核的 BAR 留在 BSSY 区之外，掩盖了该交互问题。**

**处置**：预算内无法连带修好 BSSY/BAR 交互，故**回退本修复**
（恢复 `/tmp/nv_pre_exitfix.c`），交付档重新逐字节等于
`7d6b30e4f005117306d58715da4757dc`(634760B)，IMMA 探针仍
`f3991e5626b7017b00430423f71ffc62`。**保留 `red_test`/`r4` 探针作为回归哨兵。**

**正确的完整修法（下一步，两个条件必须同时满足）**：
1. `straight_exit` 只看块内指令（本节已确证）；
2. 保证归约用的 `BAR.SYNC` **不被圈进 BSSY 活跃区**——
   即含 BAR 的 if 必须走 uniform/plain-BRA 路径，或把 BAR 提到 BSSY 区外。
只做 (1) 会把 softmax/argmax 打得更错，本节已实测证明。

**方法论教训**：`if(cond){body}` + 空 else 的谓词化 EXIT 是 nvcc 的合法形态，
但**前提必须是 merge 之后确实直接出核**。判断"是否直接出核"要看**块内指令**，
不能看"是不是最后一个块"。此前记忆里"对拍全过但端到端挂死"的多次教训，
与本次"只有 thread0 写出"同源——都是控制流 lowering 把 lane 提前踢出。

### 8.3 IMMA 张量核路径打通到真实融合 GEMV（2026-12-13）

**方向调整（用户指示）**：不再死磕标量路径，改为在 NV 平台把 IMMA 的 GLSL 方言做实，
充分利用硬件张量核。

**已验证的基座**：`__intrinsic_imma` → NIR `nir_intrinsic_imma` → SASS `IMMA.16864.U4.S4`
全链路打通，最小核 `mma_test` 上板 **bit-exact**（§8.2.19）。

**本轮把真实 q4k GEMV 推过前端与后端，逐个消除的阻塞（全部实测定位）**：

| # | 阻塞 | 根因 | 修法 |
|---|---|---|---|
| 1 | `pointer index with unknown buffer binding` | `ptr_binding`/`ptr_shref` 不解包 `E_COMPOUND`（数组退化包装）、也不沿指针局部初始化式追 | 两者都加解包 + 沿 `sym_pinit` 追（带深度保护） |
| 2 | `byte_perm/syncwarp` | `__byte_perm` 未实现 | 前导发 GLSL `bp(a,b,s)` 辅助函数，含 PTX prmt 的 bit3 符号复制语义 |
| 3 | `deref of unknown buffer` | 同 1，`ptr_shref` 未扩展 | 同 1 |
| 4 | `local array initializer` | 局部数组由前导只发声明、丢弃初始化器 | 在 estmt 提前返回前发声明 + 逐元素赋值 |
| 5 | `device function needs single return` | 内联器要求单一尾返回 | **do{...}while(0) 包装 + 返回转 break**（非 void 先存结果槽）。注意 `S_DOWHILE` 的 body 在 **`thenb`** 而非 `sbody`；常量条件要发 `while (false)` 而非 int 0 |
| 6 | `shuffle in divergent flow` | 前端保守禁止发散流中的 shuffle | 加 `KUDACC_DIV_SHFL=1` 开关（GA10B 硬件 SHFL 尊重显式 mask，部分 warp 参与合法） |
| 7 | `pointer truth test on non-parameter pointer` | 只认 `is_param`，内联后指针参数变成局部临时量 | 改为看 `sym_binding>=0`，并沿 pinit 追 |
| 8 | 大量 uint→int/uvecN/float 类型错 | NULL 指针兜底绑到 SSBO 0（uint8 缓冲），死分支仍被 GLSL 类型检查 | 记录绑定时传播 `sym_isnull`；NULL 读发**类型正确的零值**、NULL 写直接丢弃（CUDA 中本就是 UB） |
| 9 | float 视图覆盖字节缓冲 | 只 mask 出一个字节 | 改为载入 32 位字 + `uintBitsToFloat` 重解释 |
| 10 | `Too much shared memory (35072/32768)` | 前端上限 32768 过严（sm_87 静态上限 48KB，驱动注释亦确认） | `MaxComputeSharedMemorySize` 提到 49152（两处：pglcompiler_frontend.cpp / standalone.cpp）。**注意顶层 Makefile 不依赖前端源码，须先跑 `make -f tests/host/Makefile.host compiler OUT=...` 再重链** |
| 11 | `imma: no fragment window` | q4k_gemv3 的 max_reg 已达 244/253，窗口分配在 max_reg 之上放不下 | **lowering 前扫描 NIR 是否含 imma，若有则在低位对齐处预留 14 个寄存器并推进 first_alloc**，彻底避免与任何值冲突。降展开因子（64→16/8/4）对 max_reg 无影响，已排除该方向 |
| 12 | `vector ALU op unpack_half_2x16 survived scalarization` | 水平 op 不被标量化，且 vendored NIR 表里**没有** `unpack_half_1x16`/`nir_bitcast` | 自写 pass 用整数位运算展开 half→float（normal/subnormal/inf-nan 三分支）；bitcast 用 **`nir_mov`**（该 mesa 版本里 bitcast 就是 no-op mov） |

**结果（实测）**：`q4k_gemv3` 产物含 **8 条 IMMA 指令** —— 真实融合 GEMV 核已走张量核路径。
`q4k_gemv` 的 GLSL 同样含 8 次 `__intrinsic_imma` 调用，但被 NIR 优化掉（产物 0 条），待查。
编译在第三个核（q4k_gemvr）处 abort（rc=134），尚未定位。

**开关**：`KUDACC_TENSOR=1`（走 IMMA 而非 portable）、`KUDACC_DIV_SHFL=1`（允许发散流 shuffle）、
`KUDACC_UNROLL=N`（覆盖激进展开因子，实验用）。默认不设时行为不变。


**本轮已确证的实测结果**：

- **默认产物无回归**：尽管 28 个核的 SASS 发生变化（多为分支偏移位移，如 vec_add 仅 2 条 BRA），
  上板全套仍 **19 OK / 12 FAIL / 2 SKIP**，与基线逐项一致。产物 md5 `99fe8beafa1cff90972c13f99a29e35f`（50 核，711920B）。
- **IMMA 探针改用预留窗口后仍 bit-exact**：`mma_test OK (bit-exact)`，
  产物 md5 `fcd060b10861df6e5d9822d5d8b55ec3`（窗口从 max_reg 之上改为低位预留，故 md5 变化）。
  编码器单测仍 8/8。
- **nvcc 对照的 IMMA 条数**（aarch64 参考环境中的 CUDA 13.5 `-arch=sm_87 -cubin`，不带 PORTABLE）：
  `q4k_gemv` 8 条、`q4k_gemv3` 8 条、`q4k_gemvr` 8 条、`q4k_gemv3r` 8 条、
  `q4k_gemv2r` 16、`q4k_gemvc3r` 24、`q4k_gemvc6r` 48、`q4k_gemvc7r` 56、`q4k_gemvc8r` 64。
  **kudacc 的 `q4k_gemv3` 同为 8 条，条数对齐**；`q4k_gemv` 为 0 条（GLSL 里有 8 次调用但被 NIR 优化掉），待查。
- opseq 已新增 `q4k_gemv3` 用例（N1=N2=0，W1/W2/y1/y2 用哑缓冲，路径与 NULL 等价），
  用于上板对拍这个真实含 IMMA 的核。


**q4k_gemv3 上板首测：能装载运行但输出全 0 —— 根因是运行时可变指针绑定**

首次上板（8 条 IMMA、shared=35072、regs=128、block=256、grid=16、3 次 QMD、**无 trap**）：
`A(nvcc)=44cfa169 44df7985 …`，`B(kuda)=全 0`，64/64 differ。

**逐项排除**：
- **half→float 展开正确**：专门做了 `htest` 探针（`__half2float(__ushort_as_half(...))`，
  覆盖 1.0/0.0/-2.0/次正规/最大正规/inf/nan/0.5），上板 32 个值里只有 4 个 NaN 的
  **payload** 不同（nvcc `7fffffff` vs kudacc `7fc00000`），maxrel=0、nbig=0。
  正常数/次正规/inf 全部逐位一致 ⇒ 我写的整数位展开无罪。
- 存储指令存在（9 条 STG，nvcc 5 条），不是被丢弃。

**真因**：`t4_run` 里 `float *y = y0;` 之后按运行时条件改赋 `y = y1` / `y = y2`
（q4k_gemv.cu:416-421）。SSBO 字节偏移模型里**绑定是编译期常量**，
我新加的指针赋值记录把 `sym_binding[y]` 覆盖成**最后一次**赋值，
于是 IMMA 路径的 7 处 y 存储全发到了 `b5`(y2)，`b1`(y0) 只剩 fallback 路径的 1 处。
实测计数：`b1 stores=1, b3 stores=1, b5 stores=7`。

**修法（已实现）**：运行时绑定选择器。
- gctx 加 `sym_blist[][8]` / `sym_nbl[]` / `no_dispatch`；
- 指针声明处一并声明 `uint bs<sym> = 0u;`（内联参数处同样）；
- `bind_record()` 在每次声明/赋值时把绑定按序登记，出现第二个绑定时发 `bs<sym> = <idx>;`；
- 读侧发三元链 `(bs==0 ? <read b_a> : (bs==1 ? <read b_b> : …))`，
  写侧发 `if/else if` 链，**每个分支必须加花括号**（`emit_ptr_write` 会发临时量声明+存储两条语句，
  不加括号会 `syntax error, unexpected ELSE`）；
- **NULL 检查必须在分派之前**，否则 NULL 存储被丢弃后留下空 if 体，同样报 unexpected ELSE；
- 递归分派要用 `no_dispatch` 抑制，否则无限递归 SIGSEGV。

修后计数 `b1=b3=b5=7`，分派正确。**默认产物 md5 不变**（`99fe8bea…`），
说明该改动只影响开启张量路径的核。


**第 14 个阻塞：向量读对 32 位分量误走字节提取**

绑定分派修好后 gemv3 仍全 0（含 -0.0）。查 IMMA 的 A fragment 来源发现：
`uvec2 s95 = uvec2(<字节提取>, <字节提取>)` —— 我加的"字节缓冲上的向量读"对每个分量
递归调用标量读，而标量读在 UINT8 缓冲上走的是**单字节 mask+shift**，
于是得到两个字节而不是两个 32 位字，A fragment 全错 ⇒ IMMA 结果为 0。

**修法**：向量分量的 `type_bytes` 为 4 时，直接发 `b<binding>[ba/4u + k]` 载入连续字
（float 分量再套 `uintBitsToFloat`），不要走字节提取。
修后 GLSL 为 `uvec2(b4[ba/4u+0u], b4[ba/4u+1u])`，正确。

**教训**：给"窄元素缓冲上的宽类型视图"写 lowering 时，必须按**分量字节数**分派，
不能一律递归到标量路径——标量路径会按缓冲元素宽度（1 字节）取值。


**已上板 bit-exact 验证的原语清单（逐个隔离探针对拍 nvcc）**：

| 原语 | 探针 | 结果 |
|---|---|---|
| `IMMA.16864.U4.S4` | `mma_test`（block=32） | **bit-exact** |
| half→float 整数位展开 | `htest`（1.0/0/-2/次正规/最大正规/inf/nan/0.5） | 正常数/次正规/inf 逐位一致；仅 NaN payload 不同（`7fc00000` vs `7fffffff`），maxrel=0 |
| `__byte_perm` | `bptest`（selector 0x5410/0x3210/0x7654/0x0000） | **bit-exact** |
| `t4_scale`（经 do-while(0) 返回消除变换） | `scaletest`（j=0..7） | **bit-exact** |

**gemv3 的进展**：绑定分派修好后输出**不再全 0**，变成非零错值
（`A=44cfa169…`≈1.66e3，`B=b99b83c9…`≈-2.98e-4，量级差约 5.6e6≈2^22.4）。
说明权重已读到、存储已落到正确缓冲，剩余是数值组合问题。
已核对 GLSL：uint4 deref 载入 4 个连续字正确、量化 `+0x88888888 ^0x88888888` 正确、
`QS[b]` 取自 sh14 正确、`pw` 的 1/256/65536/16777216 分支正确、
数字表 `bp()` 嵌套与 `ev/od` 三元选择正确。


**第 15 个阻塞（关键）：NULL 赋值污染活指针的绑定与判空**

`q4k_gemv` 产物曾**0 条 IMMA、只剩 1 条 STG、shared=0**——整个计算被消除。
逐开关判别（`KUDACC_NO_CS` 禁静态折叠、`KUDACC_NO_NULL` 禁 NULL 处理）定位到
**不是静态折叠，而是 NULL 处理**：

`t4_run` 里 `float *y = y0;` 之后有运行时死分支 `y = y1;` / `y = y2;`（y1/y2 传 NULL）。
我加的指针赋值记录做了三件错事：
1. `sym_binding[y]` 被覆盖成 NULL 的兜底绑定 0（只读缓冲）；
2. `sym_isnull[y]` 被传播成 1 ⇒ **所有经 y 的存储被当作 UB 丢弃**；
3. `ptr_is_null` 沿 `sym_pinit` 追到**最后一次赋值**（NULL），即使 y 只有一个绑定也判空。

**修法（三条一起）**：
- 赋值右侧 `ptr_is_null` 为真时，**整条记录跳过**（不更新 binding/shref/pinit，不登记候选）；
- `ptr_is_null` 对 E_VAR **只读声明/内联参数处记录的 `sym_isnull`**，不再沿 pinit 追后续赋值；
- 保留三元处理：两臂皆 NULL 才算 NULL（rope 的 `rcs = cond ? cs : NULL` 仍正确判空）。

**效果（实测）**：`q4k_gemv` 从 0 条 IMMA / 1 条 STG / 24400B 变为
**8 条 IMMA / 3 条 STG / 54544B**，与 nvcc 同核的 8 条 IMMA 对齐；
`q4k_gemv3` 8 条 IMMA / 9 条 STG / 112992B。默认产物 md5 不变（`ea940f23…`）。

**教训**：把"某条赋值路径的值"当成"该变量的全局属性"是错的——
运行时死分支里的赋值不能改变活指针的绑定与判空。


**里程碑（上板实测）：真实 Q4_K GEMV 已在张量核上跑出近乎逐位一致的结果**

`q4k_gemv` 与 `q4k_gemv3` 均含 8 条 IMMA（与 nvcc 同核一致），上板运行
（shared=35072、block=256、grid=16、无 trap），对拍 nvcc：

```
A(nvcc): 44cfa169 44df7985 c4dd4b5a 44b9b2d3 c3065c79 446aab52 4412f3be c43c3721
B(kuda): 44cfa169 44df7985 c4dd4b59 44b9b2d1 c3065c7a 446aab52 4412f3bd c43c3720
52/64 differ, first=2, nbig(>1e-5)=32
```

**前两个输出逐位相同**，其余差 1–2 ULP（`c4dd4b5a` vs `c4dd4b59`）。
这是**累加顺序 / FFMA 收缩**级别的差异，**不是结构性错误**——
与之前"全 0"、"量级差 2^22"的状态相比是质的变化。
`maxULP` 数值很大是因为个别输出接近 0，相对误差被放大；需按绝对误差复核。

**至此 IMMA 张量核路径在真实算子上打通**：从 inline PTX mma.sync → kfe → GLSL
`__intrinsic_imma` → NIR → SASS IMMA.16864.U4.S4，全链路在 GA10B 上执行并产出正确量级与近乎逐位的结果。


**里程碑 2（实测）：全部 10 个 Q4_K 核编译通过，248 条 IMMA，逐核条数与 nvcc 完全一致**

| 核 | kudacc IMMA | nvcc IMMA |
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
| **合计** | **248** | **248** |

**最后两个阻塞**：
- **指针解析深度不足**：packed 路径的 `*(const uint2*)(B0 + 512*p)` 其中
  `B0 = G + 256 + lane*8`、`G = W + …` 是左深算术链，`ptr_binding`/`ptr_shref`
  的深度上限 12 不够 ⇒ `deref of unknown buffer`。**提到 48 后 nk 从 2 升到 5**。
- **链式数组赋值作值**：`ra[c][0] = ra[c][1] = 0.0f;` 内层赋值被当值使用，
  原代码只接受 E_VAR 目标 ⇒ `assignment as value`。补 E_INDEX 目标分支
  （发 `(sh%d[idx] op rhs)` / `(s%d[idx] op rhs)`）后 **nk=10、first_err 空**。

**注意**：`q4k_gemvr` 等 packed 核此前记为"编译 abort(rc=134)"，
实际是**前端 decline 后进程在退出阶段 abort**，真正的阻塞是上面两条；
修好后后端 `kudacc-nv` 直接跑通（rc=0）。


**里程碑 3：q6k 也打通张量核，完整产物 63 核 / 482 条 IMMA / 全部装载校验通过**

q6k 的两种 m16n8k32 形式（`u8/s8` 与 `s8/s8`）已支持：
- 新增 NIR intrinsic `imma8`（8 源：7 操作数 + 1 变体常量），三张表 + ir.h +
  builtin_functions.cpp + glsl_to_nir.cpp 全链路；
- kfe 解析器接受两种模板；`s8/s8` 形式只写 4 个输入并在模板里重复零寄存器，
  按 `{%4,%5,%7,%7},{%6,%7},{%7,%7,%7,%7}` 展开成完整 7 输入；
- 后端按变体常量选 `NV_IMMA_16832` + `U8/S8` 或 `S8/S8`；
- **窗口预留扫描必须同时认 imma 与 imma8**（漏认会报 no fragment window）。

**另外两个真实缺陷**：
- **嵌套模板实例化用了失效下标**：`tmpls[].tok_start/tok_end` 是**原始词法流**的下标，
  但内层实例化时 `P->L` 已换成替换后的内层流（只有 87 个 token），
  于是 `t6_run_at`（span 7383..16051）越界读到 EOF ⇒ `bad declaration`。
  **修法：注册模板时保存一份 owned token 副本，实例化时用副本而非当前流下标。**
- **共享数组的向量读只支持 floatN**：`uint2 BT[]` 读 `uint2` 被拒。
  补"pointee 与共享元素类型完全相同 ⇒ 直接单下标取整个向量"分支。

**实测结果**：q6k 5 核共 **234 条 IMMA**（gemv2r 18 / gemvc3r 27 / gemvc6r 54 /
gemvc7r 63 / gemvc8r 72）。完整 ops 产物 **63 核、482 条 IMMA**（q4k 248 + q6k 234），
`ALL 63 KERNELS VALIDATED`，产物 2124288 字节。


**里程碑 4：结构体按值语义打通，完整产物 67 核 / 518 条 IMMA / 全部装载校验通过**

q6k 的 `struct t6_blk { const uint32_t *w; int sh; }` 此前完全不被 codegen 支持
（`unsupported scalar type base=15`，15=KFE_STRUCT）。本轮实现：

1. **tname**：KFE_STRUCT → GLSL 结构体名 `S<name>`，并登记待发射；
2. **前导**：为程序中所有非 union 结构体发 `struct S<name> { ... };`，
   **指针字段映射为 uint 字节偏移**（与指针模型一致）；
3. **efield**：非 union 字段访问发 `base.field`；
4. **字段赋值**：eassign_stmt 补 E_FIELD 目标分支，指针字段走 emit_ptr；
5. **字段绑定追踪**：新增 `fbind[KFE_MAX_SYMS][8]`，在字段赋值、结构体赋值、
   结构体声明初始化、**内联按值传参**四处传播；ptr_binding 补 E_FIELD 分支；
6. **emit_ptr** 补 E_FIELD 分支；
7. **内联结果临时量**：结构体返回值用 `S<name>(0u, 0, ...)` 构造器零初始化，
   不能发标量 `0`（否则 `initializer of type int cannot be assigned to Sblk`）。

**实测**：最小结构体核（open_b 返回结构体、rd 按值收结构体并读 `r.w[k] >> r.sh`）编译通过；
q6k 从 5 核 234 IMMA 升到 **9 核 270 IMMA**（base q6k_gemv 等 4 核补齐）；
完整 ops 产物 **67 核、518 条 IMMA**，`ALL 67 KERNELS VALIDATED`。
默认（portable）产物 md5 仍 `ea940f23b90c0626e7fcaf14ddce3ad5` 不变。


**逐核 IMMA 条数与 nvcc 完整产物对照（宿主静态实测）**

用 aarch64 参考环境中的 CUDA 13.5 `-arch=sm_87 -cubin` 现编 `ops_all.cu` 作参考：

| | 核数 | IMMA 总数 |
|---|---|---|
| nvcc | 81 | 634 |
| kudacc（KUDACC_TENSOR=1 KUDACC_DIV_SHFL=1） | 67 | 518 |

**19 个核的 IMMA 条数与 nvcc 逐一相同，零失配**（凡 kudacc 编出且含 IMMA 的核，条数都对）。
缺口是 **8 个尚未编出的核**（共 116 条 IMMA）：
`q4k_ffn_an`、`q4k_ffn_an_2560`、`q4k_gemv3r_rope_an`、`q4k_gemv3r_rope_an_2560`、
`q4q6k_gemv3r`、`q4q6k_gemv3r_rope`、`q4q6k_gemv3r_rope_an`、`q4q6k_gemv3r_rope_an_2560`。
即 `_an` 融合变体与 q4/q6 混合核，属后续工作。


**llm 端到端首测：张量版在推理中触发 MMU trap（尚未取到 tok/s）**

67 核张量版（md5 09a98d24d9452caaedd6ad05dff2c8b8）上板：
模型加载正常（`147 tensors, 0.74 GiB on device`），prefill 的 QMD 推进到
`q4k_gemvc8r shared=43264`、`q6k_gemvc8r shared=49728`、`rope_qk pay=256`，
随后 `trapped addr=80000000`、`warp_esr=0c06000e pc=1050a600`，
`kuLaunchKernel -> context is destroyed`。

**注意**：MMU 故障异步上报，**不能按"最后一条 QMD"归因**（既有纪律）。
且 `q6k_gemvc8r shared=49728` **超过我设的 49152 前端上限**却仍被接受，
说明该上限检查与 QMD 实际取值口径不一致，需核对。

**关键未测路径**：opseq 的 q4k 用例用 **K=256（nb=1）**，而 llm 用 **K=2048（nb=8）**。
`sb0` 外层循环与共享数组随 SEG 分段的逻辑在 nb>1 下从未对拍过。
已新增 `q4k_gemv3_k2048` 用例（N=64、K=2048、W 按 nb 缩放）正在上板对拍。

**尚未完成**：q4k_gemvr 崩溃、q6k 的 `m16n8k32 u8/s8` asm、q4k_gemv 的 IMMA 被优化掉、
以及**上板对拍 q4k_gemv3 与 nvcc 的数值一致性**（下一步最高优先）。

### 8.4 共享内存超限、bcsel 双求值越界与 PRMT（2026-12-13 实测）

**llm 端到端 trap 的第一个根因：私有数组被提升成共享切片**

`KUDACC_SHDBG` 诊断打印出 `SHARED total=49728 / priv_s81 size=8192`。`priv_s81` 来自
`lower_private_arrays`：`float s81[16]` 是每线程私有数组，被切成 `16 × 128 线程 × 4B = 8192B`
的共享切片，把 q6k_gemvc8r 从 41536 推到 49728，越过 sm_87 的 48KB 静态上限。
索引它的循环全是 `for (i = 0; i < 8; i++)` 定长循环，nvcc 靠完全展开把元素留在寄存器。

修复：`lower()` 里在 `lower_private_arrays` 之前加 `unroll_private_array_loops()`——只对
**含动态索引私有数组**的 impl，把 `exact_trip_count_known && max_trip_count <= 64` 的循环标记
`nir_loop_control_unroll`（绕过 `max_unroll_iterations=4` 的限制，且不动其它循环的部分展开，
避免 BSSY/BSYNC 屏障寄存器超预算），再跑 `nir_opt_loop_unroll` + copy-prop/常量折叠/DCE。

实测：`priv_*` 变量消失，q6k_gemvc8r 共享 **41536 = nvcc 完全一致**，q6k_gemvc7r 45416
（nvcc 45424，差 8 字节对齐），全产物最大 45416 < 49152。

**逐核 IMMA 条数对齐**：修复前只有 19 个核与 nvcc 条数相同；修复后 **71 个共有内核全部与
nvcc 逐核条数完全一致，零偏差**（kuda 584 条 / nvcc 634 条，差额全在未构建的核里）。

**第二个根因：读分派三元链被降成 bcsel，两侧都求值**

共享降到上限以内后 llm 仍失败，但现象变了：`warp_esr=0 pc=0`、`sem timeout want=256 got=214
last=rope_qk`、`batch fail done=22/64`——不是 warp 故障，是内核没跑完。

`emit_ptr_read` 的 binding 分派写成 GLSL 三元链，mesa 降成 NIR `bcsel`，而 **bcsel 两侧都求值**：
未选中的缓冲区也在同一字节偏移上被加载。rope_qk 里 Q 有 32 head、K 只有 8 head（GQA），
Q 侧偏移落到 K 缓冲区即越界；多数时候越界地址仍落在相邻已映射池内，所以是**间歇**故障。

修复：每个候选臂的字节地址包成 `((bs<sym> == k) ? (ba) : 0u)`，未选中臂只读元素 0。
写路径本来就是 if/else 链，不受影响。校验方法：扫描生成的 `.glsl`，含 `b<N>[` 的三元行数
必须等于 `? ((` 守卫数（当前 0 条可疑行）。

**PRMT：`__byte_perm`  previously 是软件模拟**

后端此前完全没有 PRMT，`__byte_perm` 在 GLSL 里展开成 4 次循环的 select/shift/mask 软件实现。
q6k_gemvc8r 里 nvcc 用 **30 条 PRMT**，kuda 用 **0 条** + 数千条 LOP3/SHF/SEL。

修复：新增 `nv_prmt()`（opcode 0x016，立即选择子走 form 4、寄存器选择子走 form 1，
与 nvcc 编码逐位一致）、NIR `nir_intrinsic_prmt`、GLSL `__intrinsic_prmt`，
`BI_BYTE_PERM` 直接发 intrinsic 并删掉 `bp()` 辅助函数。实测 PRMT 30 → 27 条（3 处被 DCE）。

**静态指令数对照（71 个共有核，nvcc 82992 条）**

| 版本 | kuda 总条数 | 比值 |
|---|---|---|
| 展开修复后 | 195994 | 2.36x |
| 关掉窄加载折叠（`KUDACC_NO_NARROW`） | 211649 | 2.55x |
| 常量偏移进 LDG 立即数 | 192902 | 2.32x |
| 再加 PRMT | 178663 | 2.15x |

**窄加载折叠是净收益**（关掉反而更差），保留。

**常量偏移进 LDG 立即数（peel_byte_offset）已移除——它是错的**：
全套对拍里 `q4k_row` 从 bit-exact 变成挂死（`sem timeout want=2 got=1`，
隔离下 nvcc 成功、kudacc 挂），`q4k_gemv3`/`q4k_gemv` 从 1-2 ULP 退化成 byte-0
结构性错误。加 `KUDACC_NO_PEEL` 关掉后 `q4k_row` 立刻 **5 OK, 0 FAIL**。
它只值 0.04x 静态指令比，却破坏正确性，已整段删除。
**教训：任何"看起来 obviously correct"的地址算术改写都必须过全套对拍，
尤其是含发散 while 循环的 row 核。**注意静态条数会高估差距：nvcc 的 q6k_gemvc8r
里有 **68 条 CALL**（把逐块反量化外联成子程序），kuda 全内联，动态条数差距小于静态比值。

**IMMA 延迟填充过度**：opcode 0x118 = NOP，kuda 576 条 vs nvcc 13 条。每条 NOP `delay=15`，
8 条 = 120 周期纯停顿/IMMA。已加 `KUDACC_IMMA_NOP` 旋钮待实测最小够用条数。

**三方端到端 A/B（同板、同模型、同驱动、同一轮会话）**

| 产物 | 结果 |
|---|---|
| nvcc tensor（`ops_nvdef`，81 核） | 11 prompt / 64 gen，prefill 105 ms，decode 852 ms，**73.96 tok/s** |
| kudacc portable（`ops_PORT`，50 核） | 11 prompt / 64 gen，prefill 2558 ms，decode 17056 ms，**3.69 tok/s** |
| kudacc tensor（71 核，含本轮全部修复） | `sem timeout want=256 got=214 last=rope_qk`，`batch fail done=22/64` |

portable 与 nvcc 都跑通，所以挂死**只出现在 kudacc 的 tensor（IMMA）路径**，
且只在 llm 的真实形状下出现：opseq 用 N=64 的融合核用例（缓冲按 T 修正后）不挂。
注意 llm 会按 cubin 里有没有融合核来选路径——portable 走 `q4k_gemv`+`silu_mul`
的非融合序列，tensor 走 `q4k_gemvc8r`/`q6k_gemvc8r`+`rope_qk` 的融合序列。

**nvcc 端到端基准（同板同模型同驱动）**：`ops_nvdef.cubin`（81 核）跑
`Llama-3.2-1B-Instruct-Q4_K_M.gguf --prompt Count --temp 0 --tokens 64 --ignore-eos`
→ **11 prompt tok / 64 gen tok / prefill 105 ms / decode 852 ms / 73.96 tok/s**。
两边 QMD 序列与共享用量完全一致（q6k_gemvc8r shared=41536 block=256 grid=4），
所以 kudacc 侧的挂死确定出自内核本身，不是驱动或 llm。

**覆盖度**：`template<bool FFN>` 之前被前端跳过（只认 int/unsigned 模板参数），
`KFE_MAX_ARGS=16` 挡住 18 参数的 `_rope_an` 调用，`KFE_MAX_SYMS=1024` 挡住 q4q6k 融合核。
三处放宽后内核数 67 → 69 → 71。剩余 declines：4 个 `_rope_an`（`KMETA_MAX_SSBO=8`，
需跨前端/kmeta/后端/驱动改 ABI）、`attention_decode_gqa3`（switch/case）、
`route_topk`/`idx_scores`（syncwarp）、3 个 gemm 探针。

**把 llm 挂死收敛成 2 分钟可复现的单核用例**

llm 侧现象是 `sem timeout want=256 got=214 last=rope_qk` / `batch fail done=22/64`，
`warp_esr=0 pc=0`（不是 warp 故障）。逐项排除：

- `rope_qk`、`add_rmsnorm_rows`、`q6k_rowr` 在 portable 与 tensor 产物里**逐字节相同**，
  所以挂死不可能出自它们的代码。
- 新增 `rope_qk_gqa` 用例（32 Q head / 8 K head / cols=128 / block=64 / grid=40，
  与 llm 完全同形）：**OK (bit-exact)**，隔离运行不挂不越界。
- 把 IMMA 后的 NOP 从 8 条降到 2 条（120→30 周期）：失败点**一字不差**
  （214/22、start=112664、bytes=150224），所以不是速度/超时预算问题。
- 关掉私有数组展开（`KUDACC_NO_UNROLL`）：同样挂死，所以与展开修复无关。
- 把 W 全部填成 0x3c3c（exp=15，全 normal half），让 `qk_h2f` 的逐 lane 次正规数
  归一化循环永不进入：**仍挂死**，发散循环假设被否定。
- 认 `(blockIdx*bdim+tid)>>5` 为 warp-uniform（BSSY 46→42，nvcc 32）：**仍挂死**。

新增 `q4k_gemvc8r` / `q6k_gemvc8r` 等融合核用例后，挂死在**单核隔离**下复现：
`sem timeout want=4 got=3 last=q6k_gemvc8r`。`q4k_gemvc8r` 与 nvcc 只差
**8 ULP（maxrel=6.78e-07，nbig=0）**，实质对齐。

**QMD 日志是限流采样，`last=<kernel>` 不能用来定位挂死核**

`ga10b_compute.c` 的 QMD klog 条件是 `qn <= 8 || (qn % 64) == 0`，所以串口上看到的
`pay=64/128/192/256` 只是第 64/128/192/256 次发射的**采样点**，不是"每组 64 次同名核"。
`ga10b_last_kernel` 记的是最后一个**构建**的 QMD（批次里第 256 次），而 drain 是在
64 个 QMD 全部入队之后才做的——所以 `last=rope_qk` **完全不指示挂死的是哪个核**。
据此推断"rope_qk 挂死"是错的，必须用 `devcmd /dev/gpu prof on` + `prof dump`
拿逐核计时才能定位。

**批量路径本身没问题**：给 opseq 加 `repeat` 字段（N 次 launch 后一次 sync），
`q6k_c8r_batch` / `q4k_c8r_batch`（真实 N=2048 K=2048，64 次一批）实测
`flush begin n=64 ... flush end rc=0 status=0 done=64`，`rope_qk_batch OK (bit-exact)`。
真实形状单次发射也不挂。所以挂死需要 llm 那种**多核混合批次**，不是单个融合核的问题。

**修正测试缓冲后融合核不再挂死**：把 x/y 按 T 放大（`qgemv_kt(..., T)`）后
`q4k_gemvc8r` / `q6k_gemvc8r` 都跑完（`0 OK, 2 FAIL, 0 SKIP`，无 trap）。
之前的挂死是**用例自己越界写**造成的，不是编译器缺陷。nvcc-vs-nvcc 自对照同样 2 OK。

**c 变体的 W 布局也不同**：`t6_runT` / `t6_run<32>` 走
`G = W + (lg*nb + sb0 + b)*3360` 的 16 行分组布局，而 opseq 现有的
`qgemv`/`q6k_gemv` 用例给的是 210 字节行主序。所以 tensor 产物下
`q6k_gemv` 全 0、`q6k_gemvc8r` 首元素就不对，**是测试数据布局不匹配，不是编译缺陷**；
不要据此去改后端。融合核的数值一致性应以 llm 端到端生成文本为准。

**注意 c 变体的 T 列语义**：`q6k_gemvc8r` 是 `t6_runT<4,8>`，读 `x[c*K]`、写 `y[c*N+i]`
（c=0..7），所以 x 要 `T*K` 个 float、y 要 `T*N` 个；W 用的是
`W + (lg*nb + sb0 + b)*3360` 的 16 行分组布局，不是 210 字节行主序。
用例按 T=1 分配缓冲会越界写，必须先按 T 放大再谈对拍。

**IMMA 编码逐位核对**：q6k_gemvc8r 两边都是 64 条 `16832.U8.S8` + 8 条 `16832.S8.S8`，
size/fmtA/fmtB/rowA/colB/sat 字段全同，寄存器窗口对齐零违规。
BAR 都是 4 条且 DEFER_BLOCKING=1。nvcc 用 66 个不同寄存器窗口、kuda 复用 1 个预留窗口。
nvcc 的 IMMA **背靠背发射、零 NOP**（`delay=8` + `wt=01/02` 记分板等待），
kuda 每条 IMMA 后垫 NOP —— 这是静态条数比值的最大单项（NOP 576 vs 13）。

**switch/case 降级已实现**：`attention_decode_gqa3` 的
`switch (heads/kv_heads) { case 1/2/default: gqa3_run<G>(...); break; }`
之前被前端整体拒掉。现在 `S_SWITCH` 在 glsl.c 里降成 if/else 链：
先把 switch 操作数求值一次到临时量，再逐 case 比较；要求无 fall-through
（每个非末组必须以 `break` 结尾）、default 必须在最后、首个 label 前无语句，
否则仍然 DECLINE。内核数 71 → **72**，逐核 IMMA 条数 **72/72 与 nvcc 全同**，
静态指令比 2.11x。剩余未构建：4 个 `_rope_an`（`KMETA_MAX_SSBO=8` 跨组件 ABI）、
`route_topk`/`idx_scores`（syncwarp）、3 个 gemm 探针。

**gqa3 暴露私有数组提升的硬上限问题**：switch 降级让 `attention_decode_gqa3`
可编译后，它的共享是 **68608B**（nvcc 32768B），超 sm_87 的 48KB 静态上限。
生成的 GLSL 只声明 `shared float sh10[8192]` = 32768B（与 nvcc 一致），
多出的 35840B 全来自 `lower_private_arrays` 把动态索引私有数组提升成共享切片；
这些数组的索引是运行期值，展开救不了。

已加**硬上限闸门**：`lower()` 在 explicit-io 之后检查 `nir->info.shared_size > 49152`
就返回 false，`nv_be_compile_compute` 置 `res->skipped=1` 并返回 true，
`backends/nv/main.c` 打印 `skipping kernel: ...` 后 `continue`，
并在 `nv_cubin_build_multi` 前把 `ks[]` 里的空洞压紧（否则 "cubin size query failed"）。
这样超限核被明确跳过而不是产出会 trap 的 cubin。产物回到 71 核。
**根治仍需**：给后端加 per-thread local（LDL/STL）通路，或对小数组用 select 链标量化，
或按生命周期做共享内存 union。

**gpud prof 表容量坑**：`GPUD_PROF_MAX` 原为 48，而 tensor 产物有 72 个核，
`prof_add` 表满返回 NULL，导致 `qprof[i]` 为 NULL——依赖它的诊断会静默失效。
已扩到 96。

**根因：寄存器数超出 llm 所用 512 线程块的寄存器文件预算**

`llm.c` 的 `w_gemvN`：
```c
int block = (warps == 128 && T <= 3) ? 512 : 256;
launch1d(f, warps * 32, block, p);
```
注释写明"寄存器文件每 SM 64K，q6k_gemvc5r/6r 需 130/136 寄存器，512 线程块会要
66.5K/69.6K 而 launch 失败；256 线程让每个 multi-x 核都在预算内"——但代码对
`warps==128 && T<=3` 仍然选 512。

实测寄存器数：kudacc `q6k_gemv2r` **gprs=136** → 136×512 = **69632 > 65536**；
nvcc 同核 **gprs=86** → 86×512 = 44032，放得下。
`q4k_gemv2r` kuda=128（128×512=65536，刚好卡线）vs nvcc=63。

所以挂死**不是控制流/共享/发散循环问题，而是寄存器分配压力问题**：
block=256 的隔离用例全部跑通（136×256=34816 放得下），
只有 llm 的 512 线程块才触发。已补 `q6k_gemv2r_b512` / `q4k_gemv2r_b512`
（grid=8 block=512）做直接复现。

**block=512 隔离复现成功**：`q6k_gemv2r_b512 SKIP (A=0 B=-1)`，
`sem timeout want=5 got=4 last=q6k_gemv2r`——**同一用例 nvcc 成功、kudacc 挂死**，
确证是寄存器预算而非控制流。

**已实施的三项寄存器/指令削减**（都对着 nvcc 的实测编码做）：
1. 零累加器走 RZ（`zero_through_casts` 跟随 uint/mov  casts 链），C 窗口不再占寄存器；
2. **IMMA 的 D 直接写进 def 自己已分配的 4 对齐寄存器run**（interval 加 `align` 字段，
   `alloc_run` 支持对齐），彻底去掉 D 窗口和每条 IMMA 的 4 条 D→dest MOV；
3. 窗口基址下移到最低合法 2-mod-4 地址（R6），A 仍 4 对齐、B 仍 2 对齐，
   其后所有分配整体下移。

实测寄存器数：`q6k_gemv2r` **136 → 128**、`q4k_gemvc3r` 136 → 128、
`q4k_gemv2r` 128 → 120、`q4k_gemvc8r` 160 → 152。
`q6k_gemvc3r` 仍 136，需再削 8。

**block=512 复现用例验证修复**：gprs 136 时 `q6k_gemv2r_b512 SKIP (A=0 B=-1)`
（nvcc 成功、kudacc 挂死）；降到 **128 后同一用例变成 `MISMATCH`（跑完了，
MISMATCH 是 W 布局差异的必然结果）**，`sem timeout` 消失。
寄存器预算就是挂死的充分原因，128×512=65536 刚好放进 64K 寄存器文件。

**A/B 片段就地读取**：若 4 个 A 源已是连续 4 对齐寄存器 run、2 个 B 源连续 2 对齐，
IMMA 直接读它们，跳过窗口拷贝（nvcc 就是这么做的）。静态指令比 2.14x → **2.09x**。

**这同时是效率问题**：把 multi-x 核的寄存器压到 nvcc 水平（86/63）既解挂死，
也正是"优化 kudacc 效率接近 nvcc"的目标本身。

**挂死核已定位：`q6k_gemv2r`**

gpud `batch_drain` 诊断实测输出 `ga10b: stall 22/64 kern=q6k_gemv2r`
（同轮 `sem timeout want=256 got=214`）。所以挂死的是 **`q6k_gemv2r`**
（`t6_runT<8, 2>`，SEG=8 T=2），**不是** rope_qk、也不是 q6k_gemvc8r——
之前根据限流 QMD 日志做的推断是错的。

它的共享是 **20752B，与 nvcc 逐字节一致**，gprs=136（nvcc 86），
text=70128B（nvcc 24320B），所以不是共享超限。
opseq 已补 `q6k_gemv2r_real` / `_rand` / `_g4` 与 `q4k_gemv2r_rand`
（T=2、N=2048、K=2048、grid=16/4、block=256）做隔离复现。

**跑通了：kudacc tensor 端到端 18.40 tok/s**

寄存器削减后 llm 完整跑完：
`[11 prompt tok, 64 gen tok, prefill 364 ms, decode 3424 ms (18.40 tok/s), finish=length]`
（6336+ 次 launch，无 trap、无 sem timeout）。

| 产物 | prefill | decode | tok/s |
|---|---|---|---|
| nvcc tensor | 105 ms | 852 ms | **73.96** |
| kudacc tensor（本轮） | 364 ms | 3424 ms | **18.40** |
| kudacc portable | 2558 ms | 17056 ms | 3.69 |

**比 portable 快 5.0 倍，距 nvcc 还差 4.0 倍。**

**移除 peel 后的全套对拍：19 OK / 40 FAIL / 6 SKIP**

T4 基线是 17 OK / 16 FAIL / 6 SKIP。现在 **19 OK**——多出的 2 个是新增的
`rope_qk_gqa` 与 `rope_qk_batch`（都 bit-exact）。`q4k_row` / `q6k_row`
恢复 **OK (bit-exact)**，`q4k_gemv3` / `q4k_gemv` 回到 ULP 级。
**原有通过项零回归。** 40 FAIL 里约 24 个是本轮新加的 c8r/gemv2r/gemvr
用例——它们的 W 用的是行主序而核要分组布局，FAIL 是必然的，不是编译缺陷。

**生成错误根因已定位到 attention 核（既有缺陷，非本轮引入）**

新增 opseq 用例覆盖两条 llm 路径共用但从未测过的核：
- `add_rms_rows` → **OK (bit-exact)**
- `gqa2`（`attention_decode_gqa2`，llm decode 实际用的）→ **MISMATCH buf3 byte 0，
  4060/4096 错，maxrel=1，nbig=3968**
- `gqa_rows` → MISMATCH（702/4096，maxrel=1.23e-4，且 hi[2048,4096)=0，
  即只有前一半 head 错）

**用 T4 产物（本轮 PRMT/IMMA 改动之前）对照，gqa2 / gqa_rows 同样 MISMATCH**，
所以是既有缺陷。argmax_f32 已用真实词表 128256 测过且 bit-exact，
所以 `!`（token 0）来自 attention 输出错误导致 logits 退化。

gqa2 的错误形态：**元素 0-3（lane 0 的 a0x..a0w）与 nvcc 只差 ULP，
元素 4+（lane 1+）全错**。已核对：SHFL.BFLY 全部 5 个 delta 的编码与 nvcc
逐位一致；`pa[8][128]` 二维共享索引正确；`qh4[lane]` / `vp[lane]` 的
GLSL 索引正确；XOR 归约循环在 GLSL 里是完整 5 次。
已加 `gqa2_p1`（plen=1，在线 softmax 退化为 out=V[0]）隔离 V 读写与 softmax。

**根因是 GA10B 的 BSSY/BSYNC 发散 if 丢 lane**：`if (lane < nd) pa[...] = ...`
的共享写只有 lane 0 落地。改用**无 BSSY 的谓词分支**（与 uniform 条件同一条路径，
判据：else 为空 + then 体内无 barrier/shuffle/IMMA/return）后，
`gqa2_p1` 错误从 **3928/4096 降到 96/4096**，首错位置从 byte 16 移到 byte 128
（head 0 全对）。剩余 96 个（每 head 3 个）来自 `if (tid < hd) { 合并循环 }`——
体含循环，第一版判据不算"直线"。已放宽为允许嵌套循环（只要无 barrier/shuffle/IMMA），
并给 exact_trip_count<=2 的发散循环标 unroll 展开成 if。

**端到端效果（RELAX 产物）**：llm 跑完，`prefill 422 ms / decode 4878 ms / 12.92 tok/s`，
生成文本从 64 个 `!` 变成含真实词片段（"con"、"be"）但仍有大量垃圾字符。
gqa2_p1 剩余 96/4096 错，坏点恰为每 head 的 tid=32/64/96（warp 1/2/3 的 lane 0）。
已加 `gqa2_p1_w1`（block=32，nwarp=1）与 `_w2`（block=64）隔离跨 warp 合并。
注意 straight-line 谓词分支有开销：tok/s 从 18.40 降到 12.92，修好后应能回升。

**踩坑**：曾尝试用全局 `guard_pred` 在 `emit()` 里给所有指令加谓词做 if-conversion，
会让 `vec_add` 报 `assembler: unbound label`，该机制不可用，已回退。

**但生成文本是 64 个 `!`（token 0），不是连贯文本。**
关键对照：**portable 产物同样输出 64 个 `!`**，而 nvcc 产物输出
"It seems like you ..."。所以端到端数值错误是 kudacc 两条路径**共有的既有问题**，
不是本轮 tensor 改动引入的。opseq 里多数核 bit-exact、GEMV 差 1-2 ULP，
但端到端 logits 退化——下一步应查输出头 gemv（`q6k_gemv` 的 tensor 版
`t6_run<32>` 在 opseq 里输出全 0）与 llm 的 q6_packed 重排是否匹配。

**当前状态与下一步（2026-12-13 本轮结束）**

已修并实测：私有数组共享超限（展开定长循环）、PRMT 硬件化、常量偏移进 LDG 立即数、
读分派守卫、`template<bool>` / 18 参数 / 符号表上限三处放宽。
逐核 IMMA 条数 71/71 与 nvcc 全同；静态指令比 2.14x。

未解：kudacc tensor 产物在 llm 真实混合批次下 `sem timeout want=256 got=214`。
已排除：共享超限、bcsel 越界、NOP 停顿时长、私有数组展开、warp-uniform 判定、
单核隔离（N=64 与 N=2048、单次与 64 次批量均不挂）。
**又排除两项（随机 W + 正确 T 缓冲 + 真实 N=2048 K=2048）**：
`q6k_c8r_rand` / `q4k_c8r_rand` / `q6k_gemvr_rand` / `q4k_gemvr_rand`
四个用例全部跑完（`0 OK, 4 FAIL, 0 SKIP`，无 trap）。所以次正规数逐 lane
发散循环**不是**挂死原因；文档早前"q4k_gemvr 崩溃"的记录也已过时。
（FAIL 是 W 布局不匹配的必然结果，见上。）

**注意 `devcmd /dev/gpu prof on` 在本板不可用**：开启后跑 llm，控制台在
"147 tensors" 之后停住超过 1 分钟不再有任何输出（QMD klog 也没有），
符合代码里"console bytes stall the whole machine at baud rate"的警告。
改用 gpud `batch_drain` 里的一行诊断：drain 失败时打印
`stall <retired>/<n> kern=<第一个未 retire 的核名>`。
`qprof[]` 无论 `_prof_on` 与否都会填，所以不需要开 profiling。
gpud 可以从 NFS 重启：`killall gpud` 后 `/bin/ipcserv /mnt/bin/gpud /dev/gpu`。

**诊断本身的两个坑**：(1) `qprof[]` 只在 `_prof_on` 时才填，所以不开 profiling
诊断恒为 `kern=?`；已改成 queued launch 无条件填一个只计数的 name-only 项
（`prof_add(name, 0, 0)`），既不计时也不加方法。(2) `GPUD_PROF_MAX` 必须 ≥ 内核数。
第一版诊断实测输出 `stall 22/64 kern=?`，证明失败发生在 batch 的第 23 个 launch
（全局第 215 次），且 `retired < n` 分支确实命中。

定位手段：`devcmd /dev/gpu prof on` → 跑 llm → `devcmd /dev/gpu prof dump`
拿逐核计时；注意 QMD klog 是 `qn<=8 || qn%64==0` 的采样，不能用来定位挂死核。
opseq 新增 `repeat`（N 次 launch 后一次 sync，复现 llm 批量路径）与
`randw`（随机 W，触发次正规数路径）两个 ctx 字段。

效率下一步：NOP 是最大单项（kuda 576 vs nvcc 13）。nvcc 背靠背发 IMMA、
靠 `delay=8` + `wt=01/02` 记分板等待；kuda 每条 IMMA 垫 8 条 delay=15 的 NOP。
`KUDACC_IMMA_NOP` 旋钮已就位，需先用 opseq 全套对拍确认减少 NOP 后仍 bit-exact。

### 8.5 谓词化 store 与两个被误判为"谓词化不可行"的真 bug（2026-12-13 实测）

nvcc 对 `if (lane < nd) { pa[wid][lane*4+k] = ... }` 的实际 lowering（nvdisasm
反汇编 `attention_decode_gqa2` 得到）是**谓词指令，无分支、无 BSSY**：

```
@!P0 SHF ... ; @!P1 LEA ...
@!P0 STS [R4.X4+0x200], R18
@!P0 STS [R4.X4+0x220], R21
@!P1 STS.128 [R0], R8
BAR.SYNC.DEFER_BLOCKING
```

kudacc 原来走 BSSY/BSYNC 分支形式，GA10B 会静默丢掉除 lane 0 外的所有 lane
（`gqa2_p1` plen=1 ⇒ out 应等于 V[0]，实测元素 0–3 正确、4+ 全 0）。改成
"直线 then 体 + 谓词化 store"后 `gqa2_p1` 从 3928/4096 降到 96/4096，
剩下的 96 个恰好是每 head 的 tid 32/64/96（warp 1/2/3 的 lane 0）。

**bug 1：`pop_scope` 在深度 0 读 `scope[-1]`。**
现象是 `vec_add: backend: assembler: unbound label or table overflow
(155 instructions)`，此前被误判为"谓词化机制本身不可行"，两次回退。
真因与谓词化无关：`vec_add` 的外层 `if ((n&3)==0 && 指针对齐)` 条件是
**warp-uniform**，走无 scope 的普通分支路径；里面的 grid-stride 循环是
divergent，于是循环的 break scope 落在 `d==0`。`pop_scope` 末尾
`if (s.escapes) e_bra_if(c, c->scope[d-1].merge, ...)` 在 `d==0` 时读到
`scope[-1].merge`（越界，实测为 -1），产生一条目标为 -1 的 BRA。

定位手段（可复用）：给 `nv_asm` 加 `bad_label`/`bad_instr`，`nv_asm_finish`
失败时回填，报错串改成 `unbound label %d at instr %u`；再在 `asm_branch`
里对 `label < 0` 打 `backtrace_symbols_fd`。实测栈为
`asm_branch ← pop_scope ← emit_cf_list(emit_loop 内联) ← emit_cf_list`，
一次命中 instr 116、一次 instr 152，直接指认 `scope[d-1]`。
修复：`if (s.escapes && d > 0)`。修完 `vec_add` **OK (bit-exact)**。
教训：`unbound label` 报 -1 就是越界读，不是标签表满；先拿到 label 值和
调用栈再下结论，不要靠"删掉新代码就好了"来归因。

**bug 2：guard 谓词被体内的比较/选择冲掉。**
第一版把 guard 放在 `c->pred_depth`（通常为 P0）。但 `pred_from_bool`、
`emit_icmp`、`emit_fcmp` 都写 `P[pred_depth]`，then 体里只要有 `fmaxf`
之类的选择就会重写 P0，store 的 guard 随之失效。实测 `gqa2_p1` 反而退化：
`trapped addr=80000000` + `sem timeout want=6 got=5`，1075/4096 differ、
first=257（比分支形式的 96 更差）。
修复：guard 独占 **P6**（`pred_from_bool_at(c, cond, 6)`），
`pred_from_bool` 的上限在 guard 生效时收紧到 P5，`emit_icmp`/`emit_fcmp`
在 `pred_depth >= 6` 时显式 decline；同时禁止 guard 嵌套
（`c->store_guard < 0` 才走该路径），避免内层覆盖外层。
实测 STG5（md5 `fd93972a160e4c6ae263094c24cbde1f`）：`gqa2_p1` / `_w1` / `_w2`
全部 **OK (bit-exact)**，`vec_add` bit-exact，全套 23 OK/44 FAIL/7 SKIP
（此前 19 OK），llm **21.47 tok/s**（prefill 348 ms / decode 2934 ms）。
但生成文本仍全是 `!`（token 0）⇒ attention 的 lane 丢失已修，生产错误另有根因。
`gqa2`/`gqa_rows` 残留为精度漂移：maxrel 3.7e-4 / 2.4e-4，>1e-5 的元素仅 21 / 16 个。

**负结果：发散循环改 plain-BRA 是回归，已回退。**
假设：`for (j = threadIdx.x; j < n; j += blockDim.x)` 这类 divergent 循环体内
无 barrier/shuffle/IMMA，似乎不需要 BSSY/BSYNC，只要每 lane 用自己的退出谓词
分支、后面的 `BAR.SYNC` 自然重新收敛。据此把 `emit_loop` 的 uniform 快路径
放宽到"无收敛需求"的发散循环（新增 `cf_needs_convergence` 递归扫描）。
产物从 2947872 缩到 2887200 字节（BSSY/BSYNC 大量消失），**上板实测回归**：
opseq 从 23 OK/44 FAIL/7 SKIP 掉到 **15 OK/43 FAIL/16 SKIP**，`q4k_row` 由
bit-exact 变 `trapped addr=80000000` + `sem timeout`，其后各核继承故障态全 SKIP。
已整段回退（`cf_needs_convergence` 一并删除），回退后产物 md5 与改动前逐字节相同
（`db6da10b4b998593dedf2d2a9f9af754`）。教训：GA10B 上发散循环的 BSSY/BSYNC
不是可选的收敛提示，去掉会破坏执行；"体内没有 barrier 就不需要收敛"这个推理不成立。

**warp-uniform 比较判定（`threadIdx.x < C`，C 为 32 的倍数）。**
`an_build` 的 `if (tid < 256)` 在 block=512 下按 warp 整齐切分（warp 0-7 全真、
warp 8-15 全假），本质 warp-uniform，但原判定不认，于是走 BSSY 而体内满是
`__shfl_sync`。新增规则：`ilt32/ige32/ult32/uge32` 一侧是 32 倍数常量、另一侧是
`threadIdx.x`（可穿 mov/i2i/u2u cast，或 `& ~31` 掩码）⇒ uniform。
两个实测坑：(1) NIR 用的是**带位宽后缀**的 `nir_op_ilt32`(275) 而非 `nir_op_ilt`(274)，
第一版写错 op 名，规则一次都没触发、产物 md5 纹丝不动；(2) 前端把
`threadIdx.x` 包成 `int(gl_LocalInvocationID.x)`，判定必须穿过 cast。
定位手段：在 `is_uniform_def` 入口打 `type/op` 直方图（实测 1800 次调用全是
ALU，op 分布 296 inot / 265 ieq32 / 275 ilt32 / 293 ine32 / 402 ult32），
再用 `nir_opcodes.h` 的顺序反查 op 名。修对后规则触发 8 次（const=256 与 const=0）。

**opseq detail 揭示的真症状：`B NONDETERMINISTIC`。**
q4k/q6k 的 gemv2r/gemvr/c8r 系列在 kudacc 侧**同一产物重复运行结果不同**
（harness 的 nondeterministic 检查命中），而 nvcc 侧稳定。首元素往往只差 1 ULP
（A=5824.03564 / B=5824.03516，45b60049 vs 45b60048），但整体 3072/4096 元素
相对误差 >1e-5。这不是舍入差，是共享内存未被全部线程写到就读取的竞态特征。
softmax（row0 和 A=0.999999987 / B=0.99999995）与 rope_neox（maxrel 4.67e-5、
nbig=2）则是 ULP 级噪声，性质不同，不要混为一谈。

**脚本坑：llm 必须跑在干净 GPU 上。** 先跑 opseq 再 `killall gpud` 重启后跑 llm，
实测报 `ga10b: GPU is in use by pid 46; one GPU process at a time` →
`kuCtxCreate ... unknown error`，该轮 llm 读数作废。改成复位后**先 llm 再 opseq**
（`/tmp/eval2.sh`），并在 llm 后 `killall llm` 再跑对拍。

### 8.6 屏障编码、私有数组切片与 BAR-in-BSSY 审计（2026-12-13 实测）

**BCLEAR 编码错误（已修，实测中性）。** nvcc 的 `BMOV.32.CLEAR B1, B0` 原始字是
`0x00017f55 / 0x00000000 / 0x00100000`：12 位 opcode=0xf55、**目的屏障号在
bits16..24**、源屏障号在 bits24..28、clear 位在 bit84。kudacc 原实现 opcode 写
0x355，并用 `set_dst` 把 NV_RZ(255) 塞进 bits16..24、屏障号写到 bits24..28 ⇒
清除的是 255 号屏障，BSSY 要武装的那个从未被清。`dump_sass.py` 当时按 bits16..20
解码，于是每条都显示 `BCLEAR B15`（255&15）——那是解码口径与编码器口径不一致的
假象。两边都改到 nvcc 口径后逐条显示 `BCLEAR B0,B0 / B1,B1 …`。
**上板实测中性**：opseq 仍 23 OK/44 FAIL/7 SKIP、llm 仍 21.47 tok/s、
GEMV 的 `B NONDETERMINISTIC` 依旧。编码错误确凿但不是病根（BSSY 自身会初始化
屏障），保留修复是出于编码正确性，不能当作已解决生成错误的依据。
已核对一致无需改动：BSSY=0x945、BSYNC=0x941、BAR=0xb1d，屏障号 bits16..20。

**A/B 互换确证 nondeterminism 属 kudacc。** 把两个 cubin 的 A/B 槽互换重跑
（`/tmp/swap.sh`），数值跟着 cubin 走而不是跟着槽走：nvcc 恒为 5824.03564、
kudacc 恒为 5824.03516（首元素 1 ULP），且只有 kudacc 在 B 槽时触发
`B NONDETERMINISTIC`。q4k_gemv3 的 kudacc 首元素跨轮变化
（642.402527 → 642.360657），nvcc 恒为 1661.04407。注意 harness 的
`A(nvcc)`/`B(kuda)` 是**固定标签**，互换后标签与真实身份相反，读结果要按槽位认。

**私有数组切片按烘焙 workgroup size 分配（已修）。** `lower_private_arrays`
的切片基址用**运行时** local_invocation_id，但共享数组长度按
`nir->info.workgroup_size`（烘焙 128）分配。llm 用 block=256/512/1024 时，
tid≥128 的线程会写到数组之外、踩坏相邻共享变量。改为按硬件上限 1024 分配
（`KUDACC_PRIV_THREADS` 可覆盖做 A/B）。实测：256 档只 decline gqa3（原本就
decline），1024 档多 decline 一个 ssm_conv_silu（shared 65536 > 48KB），
其余 70 核照常产出。**但 256 档上板实测 nondeterminism 依旧**，所以这些 GEMV
核的抖动不是切片越界引起的（它们可能根本没有被提升的私有数组）；该修复是
健全性修复，病根另在。

**BAR-in-BSSY 线性审计会假阳性（工具 `/tmp/baraudit.py`，结论已自我推翻）。**
线性扫描指令流、用 BSSY(0x145)/BSYNC(0x141) 维护"已武装屏障"集合、遇 BAR(0x11d)
集合非空即记一次：kudacc 报 **77 处**、nvcc 报 **7 处**。曾据此推断 attention 的
BAR 落在 BSSY 区内导致跨 warp 不同步。**逐核核对后该推断不成立**：
`attention_decode_gqa2` 的 BSSY/BSYNC 按屏障号计数完全配平
（B1 2/2、B2 11/11、B3 10/10；nvcc 是 B0 12/12、B1 8/8、B2 1/1），
并没有"武装后永不释放"的屏障。线性序把不同分支上的 BSSY 与 BAR 混在一起，
77 只是布局差异造成的上界，不是缺陷计数。
两个可复用教训：(1) 这类审计必须沿控制流（分支目标 + 落空）走，线性序不可信；
(2) `grep ... | head -12` 会把后面的 BSYNC 行截掉，造成"只有 BSSY 没有 BSYNC"的
错觉——先计数配平再下结论。

**GEMV nondeterminism：本轮已排除的候选（别重复怀疑）。**
1. 私有数组切片按烘焙 128 分配 → 改 256 上板实测抖动依旧（这些核可能根本没有
   被提升的私有数组）。1024 档是健全性修复，不是病根修复。
2. BCLEAR 编码错误 → 修对后抖动依旧。
3. `is_uniform_def` 的 cast 盲区（`>>5` 与 iadd 操作数）→ 修后产物 md5 逐字节
   不变，说明这些核的判定本来就没被 cast 挡住。
4. "钉住的常量 1 寄存器 R4 被 ULDC 冲掉" → **假警报**。0x120 处 opcode=0x0b9
   是 ULDC，写的是** uniform 寄存器 UR4**，不是 GPR R4；`dump_sass.py` 按通用
   dst 字段(bits16..24)打印才显示成 "ULDC R4"。全核扫描只有 0x100 的 MOV 真正
   写 GPR R4。读 dump 时 ULDC/UMOV/R2UR 的目的寄存器要按 uniform 口径认。
5. BAR 落在已武装 BSSY 区 → 见上，线性审计假阳性。

**环境态会吞掉整轮读数。** WARPUNI 首轮实测：模型加载从 16:26:11 拖到 16:32:57
（6m46s，正常约 30s），随后 llm 在 "147 tensors" 后静默、opseq 与两个 detail 用例
全部 TIMEOUT，30 分钟后才恢复跑出 q4k_gemv3。按既定归因规则这是 NVMe contention
的退化板态，单次不足以归因于产物，必须复位重跑并与已知良好档同轮对照。
复位重跑后 WARPUNI 全套 **23 OK/44 FAIL/7 SKIP**，与 BCLEAR/STG5 逐核名单一致
（q4k_row 五个变体、q6k_row、rope_qk_gqa、rope_qk_batch 仍 bit-exact）⇒
私有数组按 1024 分配是健全性修复、无回归。

### 8.7 谓词化 store 的适用边界：体必须是纯直线（GEMV nondeterminism 真因）

**真因（SASS 级证据）。** `q4k_gemv3` 的 `if (lane != 0) return;` 被 NIR 反转成
`if (lane == 0) { 整个核体 }`。`straight_safe` 允许 then 体里有循环，且只在**顶层**
拒绝嵌套 if——循环内部的 if 不算。于是 store_guard 路径命中：**不发 EXIT、不发分支**，
只把 store 用 P6 谓词化，32 个 lane 全都执行核体。

后果：本来只有 lane 0 活着的核，变成 32 lane 全活；核体内 `q4k_row_dot` 的
`if (j & 1)` 是真正的发散 if，走 BSSY/BSYNC，而 GA10B 在 BSSY 区丢 lane ⇒
**lane 0 自己的累加器被破坏**。实测 kudacc 首元素约 642 且跨轮抖动
（642.402527 → 642.360657），nvcc 恒为 1661.04407。

SASS 对照（`dump_sass.py`，0x380 起）：
```
0380 ISETP.NE P0, R23, RZ        # R23 = lane
0390 SEL   R28, RZ, 0xffffffff, P0
03a0 LOP3  R29, R28, RZ, RZ      # inot
03b0 ISETP.NE P6, R29, RZ        # P6 = (lane == 0)  ← 当成 store guard
03c0 MOV   R28, R18              # 直接进循环，全核没有一条 EXIT
```
`grep -c EXIT` 在该核为 **0**；nvcc 同核有正常的 lane 过滤。

**修法尝试：store_guard 路径额外要求 then 体是纯直线**（`then_list` 只含 block，
不含任何 if/loop 节点）。理由：谓词化只挡 store，不挡执行；只有当体是直线时
"所有 lane 都执行"才与"跳过"等价。静态效果符合预期：`q4k_gemv3` 恢复 1 条 EXIT，
`attention_decode_gqa2` 仍保留 **15 条 `@P6 STS`**。

**但上板实测是纯回归，已回退（产物 FLAT md5 `55ab8e84a3327dd3a0ac80391a5da955`）：**
- llm **21.47 → 12.63 tok/s**（prefill 415 ms / decode 4990 ms），掉回分支形式的水平；
- 全套仍 **23 OK/44 FAIL/7 SKIP**，逐核名单不变；
- `q4k_gemv3` 首元素仍是 **642.360657**，与改前**逐位相同**，`B NONDETERMINISTIC` 依旧。

即"补回 EXIT"既没修好目标缺陷，又让大量发散 if 退回 BSSY 分支形式而变慢。
回退后产物 md5 逐字节回到 `4f315f78caa45714b0ccda019e889ed3`。
**结论：`if (lane != 0) return;` 缺 EXIT 不是 GEMV 错值的病根**（至少不是唯一病根），
上面的 SASS 观察是真实现象，但因果链未被实测支持，不要据此再改。

**通用教训（仍成立）**：if-conversion / 谓词化执行的等价性前提是"体内无副作用
差异且无嵌套控制流"。只谓词化 store 而放行执行，会把"单 lane 核"变成"全 lane
发散核"。但**这个推理正确不等于它是当前缺陷的病根**——本轮实测证明补上边界
条件后目标缺陷纹丝不动。判定 straight_safe 时循环内部的嵌套 if 是否计入，
需要独立的隔离实验（例如只改 q4k_gemv3 一个核）来定因果，不能靠全核开关。

### 8.8 GEMV 错值的下一个窄假设：累加器 phi（尚未验证）

把通过/失败的核按"有没有跨循环累加器"分类，相关性非常干净：

| 核 | 结构 | 实测 |
|---|---|---|
| `q4k_row` / `_k512` / `_s32` / `_s63` / `_s10`、`q6k_row` | 同样有 `if (j & 1)` 双分支内层循环，但**每个乘积直接写 `yb[...]`，无 acc** | 全部 **bit-exact** |
| `q4k_gemv3` / `q4k_gemv` / `q4k_gemvr` / `q4k_gemv2r` / `q6k_*` 同族 | `float acc` 跨 **外层 b 循环 + `if (j&1)` merge + 内层 l 循环** 三层携带 | 全部 MISMATCH 且 `B NONDETERMINISTIC` |
| `gemv`（f32 朴素版） | `float acc` 但只有**单层平坦循环**，无 if、无外层块循环 | **bit-exact** |

加上 `gemv` 这一行后判别更锐：**不是"有 acc 就坏"，而是"acc 穿过循环内的
if-merge 才坏"**。`q4k_row` 有同样的 `if (j&1)` 嵌套但不携带 acc（各分支直接写
yb）→ 对；`gemv` 携带 acc 但无 if → 对；只有"acc + 循环内 if-merge"同时成立时错。
这把嫌疑收敛到 **if-merge 处 acc 的 phi 解析与循环回边的交互**，
而不是累加器初始化或 FFMA 编码（两者都已单独排除）。

**该假设已被最小核隔离实验证伪（2026-12-13 实测）。**
新增 `projects/kuda/tests/opseq/accprobe.cu`（4 个核，纯 float 算术，
唯一变量是控制流形状）+ opseq 的 `accprobe` 模式（单模块加载、打印 y0..y3
与宿主 double 参考、重跑 3 次判 NONDET）：

| 核 | 形状 | nvcc | kudacc |
|---|---|---|---|
| `p_flat` | 单层平坦循环 + acc | 9592330566762496 | **同值** |
| `p_if` | acc 穿过循环内 `if (j&1)` merge | 同 | **同值** |
| `p_outer` | 外层 b 循环 + if + 内层 l 循环（q4k_row_dot 全形） | 同 | **同值** |
| `p_if_warp` | 再加 `if (lane!=0) return;` + warp grid-stride | 同 | **同值** |

四核两侧**逐位相同**、均无 NONDET。且这四个核在 kudacc 侧
**BSSY 计数全为 0**（控制流全 uniform，走 plain BRA）。
⇒ "acc 穿过循环内 if-merge" 不是病根，q4k_gemv3 的错值另有原因。

**剩下的差异维度**：探针用纯 float 加载，而 q4k_gemv3 走
uint8 字节抽取（`q[l]>>4` / `&0xF`）+ 半精度转换 `qk_h2f` + 6-bit scale
`qk_scale_min`；且 q4k_gemv3 是 **11 参数**签名（三组 W/y/N），探针只有 5 参数。
已加 `p_multi11`（与 q4k_gemv3 完全同签名、但纯 float 算术）来单独隔离
**参数编组**这一维。注意 q4k_gemv3 的 harness 把 N1=N2=0 的 W1/W2 指向
16 字节 stack dummy——若循环上界取错参数槽而多迭代，就会读到该 dummy，
正好同时解释"错值"与"跨轮抖动"。

**`p_multi11` 也已实测排除参数编组。** 与 q4k_gemv3 完全同签名（11 参数、
三组 W/y/N、`if (lane!=0) return;` + warp grid-stride），但纯 float 算术：
nvcc 与 kudacc **逐位相同**（y0=9592330566762496，y1/y2/y3 亦同），无 NONDET。
kudacc 侧 text=2672 / regs=48 / params=11，nvcc 侧 text=12160 / regs=38，
展开程度不同但结果一致。⇒ 11 参数编组、N1=N2=0 的空循环、lane 过滤都不是病根。

**至此五个纯 float 探针全部通过**，剩下唯一未覆盖的维度是**量化算术路径**
（uint8 字节抽取 + `qk_h2f` 半精度转换 + `qk_scale_min` 6-bit scale）。
已加 `p_q_acc` 与 `p_q_direct`：两者算术**完全相同**（直接 include
`libs/kuda/ops/quant.h`，不改任何算子源），唯一差别是前者把乘积累加进寄存器
`acc` 后写一个 y[i]，后者把每个乘积直接写 `yb[j*32+l]`——正是
q4k_gemv3（错）与 q4k_row（对）的差别。W 用与 opseq q4k_gemv3 相同的
144 字节/块布局与 d=1.0/dmin=0 头。这一对能判定"字节抽取折叠后的值
在需要跨迭代存活时是否被破坏"。

### 8.10 最小复现核已拿到：p_q_acc 挂死（2026-12-13 实测）

**`p_q_acc` 在 kudacc 侧挂死，nvcc 侧正常。** 板端实测：
```
ga10b: sem timeout want=49 got=48 last=p_q_acc
ga10b: batch fail rpc=0 status=-1 done=0/1
  sync rc=709
  p_q_acc     LAUNCH FAIL
  p_q_direct  LAUNCH FAIL      ← 继承故障态，非独立失败
```
nvcc 侧同核正常输出 y0=71506911232 / y1=72421711872 / y2=81943658496 / y3=75793268736。
这是 q4k_gemv3 错值/抖动的**最小复现**：18352 B text、64 regs、5 参数、
无共享内存、无 shuffle，只含 quant.h 的字节抽取 + h2f + scale_min 与一个 acc。

**结构差异（静态实测，指向明确）**：

| | BSSY 总数 | 屏障号 | 最大嵌套 |
|---|---|---|---|
| nvcc `p_q_acc` | 4 | B0×2, B1×2 | 2 层 |
| kudacc `p_q_acc` | 10 | B1×2, B2×4, B3×2, B4×2 | **4 层** |

两侧 BSSY/BSYNC 计数都配平（不是漏发 BSYNC）。差别在**嵌套深度**：
nvcc 把 `qk_h2f` / `qk_scale_min` 的数据相关分支 if-convert 成谓词选择，
只留下 2 层收敛区；kudacc 给每个 helper 分支都开 BSSY，叠到 4 层
（B1 外层 → B2 → B3 → B4，0x4a0/0x510/0x560/0x580 相距仅 0x100 字节）。
`p_q_direct` 同样是 10 个 BSSY，说明这与 acc 无关，是**量化 helper 的分支
lowering** 问题；acc 只是让它表现为错值而非挂死。

`KUDACC_UNROLL=64` 实测**不改变** BSSY 数（仍 10）⇒ 这些 BSSY 不是循环产生的，
就是 helper 内的数据相关 if。`KUDACC_NO_UNROLL` 方向同理无效。

**下一步（明确且可执行）**：把 helper 里"短、无 barrier/shuffle、结果是值选择"
的发散 if 做 if-conversion（谓词化执行 + SEL 合并），对齐 nvcc 的 2 层结构。
现有 SEL 三元快路径只覆盖单 phi 的三目，覆盖不到 helper 的多语句分支；
本轮的 P6 谓词化 store 只挡 store、不挡执行，也不足以消除这些 BSSY。
复现件已就位：`projects/kuda/tests/opseq/accprobe.cu` + opseq 的 `accprobe` 模式，
产物 `<artifacts-dir>/accprobe_{nv,kd}.cubin`，
跑法 `opseq /mnt/kudacc/accprobe_kd.cubin accprobe`（单模块，无需 A/B 双件）。
改一版只需重编探针 cubin（秒级），不必重编 71 核全量产物。

**病根已确证：`qk_h2f`（半精度→浮点）的嵌套发散控制流。**
加 `p_q_noh2f`（与 `p_q_acc` 逐行相同，只把 `d`/`dmin` 换成常量 1.0/0.0，
完全绕开 `qk_h2f`），并把运行顺序改成 noh2f → acc → direct，让 noh2f 先拿到干净 GPU：

| 核 | kudacc BSSY | nvcc | kudacc |
|---|---|---|---|
| `p_q_noh2f` | **0** | y0=71506911232 | **y0=71506911232（逐位相同）** |
| `p_q_acc` | 10 | y0=71506911232 | **sem timeout want=57 got=56 → LAUNCH FAIL** |
| `p_q_direct` | 10 | 正常 | LAUNCH FAIL（继承故障态） |

⇒ 去掉 `qk_h2f` 后 BSSY 从 10 降到 **0**，且结果与 nvcc 逐位一致。
`qk_scale_min` 的 `if (j < 4)` 是 warp-uniform，不贡献任何 BSSY。
**量化 GEMV 的全部发散控制流都来自 `qk_h2f` 这一个 helper。**

机理（源码级）：`qk_h2f` 是
`if (exp == 0) { if (mant == 0) { x = sign; } else { ... while (!(mant & 0x400u)) { mant <<= 1; exp--; } ... } } else if (exp == 0x1f) {...} else {...}`。
`exp`/`mant` 来自逐 lane 不同的半字，是**真发散**；而那个 `while` 在
`mant == 0` 时**永不终止**，唯一的保护就是外层那个嵌套 `if (mant == 0)`。
一旦嵌套发散 if 的 lowering 把 lane 路由错，本该走 `mant==0` 臂的 lane
掉进 else 臂的 while → 死循环 → `sem timeout`。这同时解释了
q4k_gemv3 的挂死、错值与跨轮抖动（哪些 lane 被丢是随机的）。

现有 lowering 为何覆盖不到：`emit_if` 的 value-select 快路径要求
`exec_list_is_singular(&then_list)`（单块），而 `exp==0` 臂里有嵌套 if + while，
是多 cf 节点 ⇒ 落到 BSSY 路径。本轮的 P6 谓词化 store 只挡 store，
而这些臂里根本没有 store，所以也帮不上。

**修复方向（未实施，需单独验证）**：把 `qk_h2f` 这类"臂内纯值计算、
含嵌套控制流"的发散 if 做 if-conversion 时，**必须同时保证臂内的
数据相关循环不会被不该进入的 lane 执行**——否则 if-conversion 本身就会
制造死循环。nvcc 侧只有 2 层 BSSY，说明它保留了 while 的发散收敛区、
只把外层 exp 分支谓词化。可行做法是：外层 exp 分支 if-convert，
内层 `if (mant==0) / while` 仍走 BSSY，但把嵌套深度从 4 降到 2。
注意 `KUDACC_UNROLL=64` 实测不改变 BSSY 数，展开方向无效。

**修复已上板确证：两臂都不需要重汇聚的 if 走普通谓词分支，不开 BSSY。**

先做的最小隔离：`p_h2f_only`（每线程一次 `qk_h2f`，无循环无 acc）在 kudacc 侧
**单独就挂死**（`sem timeout want=61 got=60 last=p_h2f_only`），nvcc 侧正常返回
1.0 / 0.0 / 0.001502 / 0.001493。这是最紧的复现件。

两步改动（都在 `nv_backend.c`，未改任何 .cu 算子源）：
1. `emit_loop` 的内层（continue）scope 改为**按需**：只有
   `nir_loop_has_continue_construct(loop) || cf_has_continue(&loop->body)` 才 push。
   没有 continue 的循环不需要它，白白多一层屏障。
   单独这一步把 `p_h2f_only` 的 BSSY 从 5 降到 4、`p_q_acc` 从 10 降到 8，
   **上板仍挂死** ⇒ 减层数不够。
2. 重新引入 `cf_needs_convergence`（递归扫 barrier/shuffle/imma），
   但这次用在 **if** 上而不是 loop 上：`emit_if` 的普通谓词分支路径条件扩为
   `is_uniform_def(...) || straight_safe || (两臂都 !cf_needs_convergence)`。
   即"两臂都不含 barrier/shuffle/IMMA 的 if"不需要 BSSY/BSYNC——
   merge 处自然汇合，后续若有 BAR.SYNC 由它同步整个 CTA。
   旋钮 `KUDACC_NO_IFPLAIN` 可关掉做 A/B。

**注意这与之前失败的"发散循环改 plain-BRA"不是同一件事**：那次改的是 loop
（实测 23 OK→15 OK、q4k_row trap，已回退）；这次改的是 **if**，loop 的
BSSY/BSYNC 一律保留。循环仍然需要收敛区，if 不需要——两者不能混为一谈。

静态效果（BSSY 计数）：

| 核 | 修前 | 只减 continue scope | if 也走 plain |
|---|---|---|---|
| `p_h2f_only` | 5 | 4 | **1** |
| `p_q_acc` | 10 | 8 | **2** |
| `q4k_gemv3` | 69 | 54 | **15** |
| `attention_decode_gqa2` | 23 | 12 | **12** |
| `q4k_row` / `vec_add` | — | — | **2** |

**上板实测（2026-12-13 17:43）**：五个探针在 kudacc 侧全部跑通且与 nvcc
**逐位相同**——`p_h2f_only` 1.0/0.0/0.001502/0.001493、
`p_q_acc` 71506911232/72421711872/81943658496/75793268736，
无 LAUNCH FAIL、无 NONDET。挂死与抖动同时消失。

产物 `ops_IFPLAIN.cubin` md5 `33fcde73de577fbe2c70f0e6f6b79e1d`，
2870944 B（比交付档小 77 KB），仅 decline gqa3 一个。

**但 IFPLAIN 全量上板是回归，if-plain 部分已回退。**
探针全过 ≠ 全量可用，这一轮又验证了一次：

| 档 | md5 | opseq | llm |
|---|---|---|---|
| DELIVER（基线） | `3133a947…` | **23 OK**/44 FAIL/7 SKIP | **21.47 / 18.69** tok/s |
| CONTONLY（只按需 continue scope） | `3a40575a…` | **15 OK**/43 FAIL/**16 SKIP** | 18.50 tok/s |
| IFPLAIN（再加 if 走 plain） | `33fcde73…` | **21 OK**/46 FAIL/7 SKIP | **14.45** tok/s |

IFPLAIN 的 `q4k_gemv3` 仍 `B NONDETERMINISTIC`，生成文本从全 `!` 变成 `oun`
（仍是垃圾）。即 if-plain 在探针上修好了 h2f，却在全量上丢 2 个 OK、掉 7 tok/s。
推断原因：`cf_needs_convergence` 只扫 barrier/shuffle/IMMA，**没有把"臂内含
发散循环"计入**；去掉这类 if 的 BSSY 后，臂内循环的收敛/escape 机制失去外层
汇聚点。已回退 if-plain（`cf_needs_convergence` 一并删除，refs=0），
只保留按需 continue scope，回退后 md5 逐字节回到 `3a40575a…`。

**回归的具体核已查明（逐核名单对比，不是猜的）**：IFPLAIN 的 21 个 OK 是
add_rms_rows / argmax_f32 / gqa2_p1 三件 / q4k_row 五件 / rms_add / rmsnorm /
rope_qk_batch / rope_qk_gqa / scale_f32 / scale_g{1,8,16,64}… / vec_add / vec_mul。
与交付档 23 OK 相比，**丢的是 `gemv` 与 `q6k_row`**。这两个核的共同点正是
**if 的臂里含循环**（gemv 的 `if (vec)` 两臂各是一个循环；q6k_row 的
`if (j&1)` 两臂各是 32 次循环）。⇒ 安全条件确证为：**臂内含任何循环的 if
不能去掉 BSSY**，与循环是否发散无关。

据此又试了保守版 `cf_loop_free`（两臂都不含任何 loop 才走 plain）：
BSSY p_h2f_only 5→4、p_q_acc 10→8，**上板 p_h2f_only 仍挂死**
（`sem timeout want=61 got=60`）。原因是 qk_h2f 的关键一层正是
`if (mant==0)`，其 else 臂就是那个 while ⇒ 保守版恰好把它排除在外。
已回退（`cf_loop_free` 删除，refs=0），产物 md5 逐字节回到 `3133a947…`。

**所以这是一个真实的矛盾，不是可以两全的参数选择**：
去掉 `if(mant==0)` 的 BSSY 能修 h2f，但同一条规则会去掉 gemv/q6k_row 的
BSSY 而打坏它们。要同时满足，必须区分这两种"臂内含循环"——
h2f 的 while 是**数据相关、可为 0 次迭代**的循环，gemv/q6k_row 的是
**次数固定且 >0** 的循环。下一步应试的判据是"臂内循环的 trip count
是否逐 lane 可变/可为 0"，而不是"有没有循环"。这条尚未验证。

**nvcc 的参考形态（nvdisasm 实读 p_h2f_only）**：整个 exp 分派只有
**一个 BSSY B0**；`exp==0x1f` 那一臂被 if-convert 成谓词指令
（`@P0 LEA` / `@P0 LOP3` / `@!P0 LOP3`，无分支）；`mant==0` 只用普通
`@!P0 BRA`（自己不开 BSSY）；**只有 while 循环开 BSSY B1**。合计 2 个、嵌套 2 层。
kudacc 给每个 if 都开 BSSY 才叠到 5 个 / 4 层。

### 8.11 效率侧：IMMA 空拍减半实测中性（2026-12-13）

`KUDACC_IMMA_NOP=4`（默认 8，每条 NOP delay=15）产物 `ops_NOP4.cubin`
md5 `1823c8978f42c8688e5d56845b528352`，2910368 B（比交付档小 37 KB）。
上板同轮对照：

| 档 | opseq | llm |
|---|---|---|
| 交付档 `3133a947…`（NOP=8） | **23 OK**/44 FAIL/7 SKIP | 21.47 / 18.69 tok/s |
| NOP4 `1823c897…` | **22 OK**/45 FAIL/7 SKIP | **21.51** tok/s（prefill 356 / decode 2929） |

⇒ **空拍减半没有换来吞吐**（21.51 vs 21.47，在板端波动范围内），却丢 1 个 OK。
与既有结论一致：静态 stall 不是吞吐预测量。**不采纳**，交付档保持 NOP=8。
源码未改（纯 env 旋钮），工作树重编仍逐字节复现 `3133a947…`。

### 8.12 第三次控制流尝试 NESTPLAIN：探针全过、全量仍回归（已回退）

按 nvcc 参考形态改了判据：**只在已处于某个 BSSY scope 内（`c->nscope > 0`）
且两臂无 barrier/shuffle/IMMA 时，嵌套 if 才走普通谓词分支**；顶层 if 保留
自己的 scope。理由：gemv/q6k_row 的 if 在顶层，qk_h2f 的 mant==0 嵌套在
exp==0 的 scope 内，正好区分开。

产物 `ops_NESTPLAIN.cubin` md5 `42b592b01b02a81243a49e542b099801`（2926624 B）。
BSSY：p_h2f_only 5→3、p_q_acc 10→6。

**探针：五个全部与 nvcc 逐位相同，p_h2f_only 不再挂死。**
**全量：opseq 22 OK/45 FAIL/7 SKIP（基线 23），llm 17.83 tok/s（基线 21.47），
`q4k_gemv3` 首元素仍是 642.360657，与基线逐位相同。**

⇒ 判据方向对（探针确实修好了），但全量仍丢 1 OK、掉 3.6 tok/s，且目标核
在全量里没被修好。**已回退**（`cf_has_barrier` 删除，refs=0），
重编产物 md5 逐字节回到 `3133a94726e61ca3e2d268f3e1311c43`。

**三次尝试的共同结论**：探针核与全量核的行为不一致，说明 qk_h2f 的挂死
在全量语境里还叠加了别的因素（探针 p_q_acc 用 QK=256/nb=1、5 参数；
真 q4k_gemv3 是 11 参数、三组 W/y/N、grid=16/block=256）。
**下一步必须直接拿真 q4k_gemv3 做单核 A/B，而不是继续用探针推断。**
单核跑法已就位：`opseq /mnt/kudacc/ops_nvdef.cubin /mnt/kudacc/ops_X.cubin q4k_gemv3`。

### 8.13 屏障清除语义的两条假设也已实测排除

怀疑 `BCLEAR Bbar, Bbar`（dst==src）在硬件上是空操作、导致屏障从未被清。
按 nvcc 原始字新增两个编码器并复刻其**链式**前导：
`BMOV.32 B0, 0xffffffff` → `CLEAR B1,B0` → `CLEAR B2,B1` → … → `BMOV.32 B15, 0x0`
（dst 全程 != src）。产物 `ops_BCHAIN.cubin` md5 `8e29fddc8d5f0db4405bf8ee88f2bab1`。
**上板 p_h2f_only 仍挂死**（`sem timeout want=61 got=60`）。

再叠加去掉 `push_scope` 里的逐 scope BCLEAR（nvcc 根本不发射逐 scope 清除，
只有入口链），旋钮 `KUDACC_NO_PERCLEAR`。**仍挂死**。

⇒ 屏障清除的编码与语义都不是病根。两个旋钮默认关闭，工作树默认重编仍逐字节
复现交付档 `3133a947…`。新增的 `nv_bmov_imm` / `nv_bmov_clear` 编码器按 nvcc
原始字实现，保留备查。

**至此 qk_h2f 挂死的候选已排除**：BSSY 嵌套层数（三种改法）、循环 scope 数量、
if 是否开 BSSY（三种判据）、屏障清除编码与语义、累加器 phi、参数编组、
私有数组切片、FFMA 修饰位、寄存器 R7 被冲掉（实读确认 0x370 写入后到 0x3e0
读取之间无 R7 写）。**while 结构差异已逐条读出（这是下一个明确的修复目标）。**

nvcc 的 `p_h2f_only` while 段（nvdisasm 实读，0x320–0x3a0）：
```
0320  BSSY B1, .L_x_12      # 只在 head 之前武装一次
0330  exp = 0x71
.L_x_13:                     # head
0340  LOP3 P0, mant & 0x200  # 条件
0350  mant <<= 1
0360  exp--
0370  R4 = 旧 mant
0380  mant = 新值
0390  @!P0 BRA .L_x_13       # 谓词化回边：还要继续的 lane 跳回
03a0  BSYNC B1               # 落空即退出
.L_x_12:
```
即 **旋转成 do-while + 谓词化回边**：体内无条件执行，退出靠落空到 BSYNC。
**没有 break scope、没有 continue scope、没有 esc_reg 深度转发。**

kudacc 同一段（0x470–0x540）是：BSSY B3(break) + BSSY B4(continue) +
head + 出口 if 走 `emit_escape_guarded`（写 esc_reg、按深度逐层转发）+
无条件 `BRA head` + BSYNC B4 + BSYNC B3。**两套机制完全不同。**

⇒ 明确的修复目标：把发散循环 lower 成 nvcc 的**旋转 do-while + 谓词回边 +
单个 BSSY**，去掉 escape 深度转发。这不是调开关能做到的，需要改 `emit_loop`
的结构（并处理 `continue` 与嵌套 break 的语义）。注意此前 CONTONLY 只是
"少 push 一个 scope"、仍保留 escape 机制，实测回归——**不能把那次失败当成
"do-while 方向也不行"的证据，两者不是一回事**。

改之前必须先在真 `q4k_gemv3` 与 `gqa2` 上单核验证，再跑全量；
探针 `p_h2f_only` 只作必要条件、不作充分条件。

**分支目标解析工具与一次已证伪的排序假设。**
`dump_sass.py` 打的 `@0x..` 是**目标指令索引**（`idx+1+rel/4`，rel 是字节），
不是字节地址；直接当地址读会得出完全错误的 CFG。写了 `/tmp/cfg.py` 按
`nv_asm_finish` 的口径解析（BRA 取 bits[34:82] 48 位有符号、BSSY/BREAK 取
bits[34:64] 30 位有符号，`target = (i+1)*4 + rel`），得到 p_h2f_only 的真实 CFG：
```
00a0 EXIT @!P0                 # i>=N
00ec BSSY B1 -> 01f0           # if(exp==0)
00f0 BRA @!P0 -> 01a0          # else 臂
0104 BSSY B2 -> 0198           # if(mant==0)（NIR 已反转， fall-through 是 while）
0108 BRA @!P0 -> 0190          # mant==0 臂（x=sign，单条）
0114 BSSY B3 -> 0164           # while break scope
0118 BSSY B4 -> 0150           # while continue scope ← 原 head 绑在此处之前
0138 BRA @P0 -> 014c           # 出口
014c BSYNC B4 / 0158 转发 / 015c BRA -> 0118（回边）
0160 BSYNC B3 / 0194 BSYNC B2
```
据此提出假设：回边指向 `0118` 即 BSSY B4 本身 ⇒ 每迭代重新武装内层屏障，
把上一迭代已在 BSYNC 等待的 lane 孤儿化 → 死锁；nvcc 的回边指向 BSSY **之后**。
修法是把 `emit_loop` 里 `head` 的 bind 移到第二个 `push_scope` **之后**（2 行）。
修后回边确实指向 `0128`（BSSY B4 在 `0124`），与 nvcc 同形。
**上板 p_h2f_only 仍挂死**（`sem timeout want=61 got=60`）⇒ 该排序差异真实存在
但**不是病根**，已回退，产物 md5 逐字节回到 `3133a947…`。

**当前确证的边界**：qk_h2f 挂死不是 BSSY 数量/嵌套、不是循环 scope 数、
不是 if 是否开 BSSY、不是屏障清除编码或链式语义、不是回边与 BSSY 的先后、
不是 acc/参数/私有数组/FFMA 修饰位/寄存器冲突。escape 转发逻辑经逐条核对
（esc_reg 写目标深度、`t<depth` 转发、sentinel 复位）也自洽。
**下一步应做单核级动态追踪**（在 while 入口/出口插桩打印 lane 与 mant），
而不是继续静态比对结构。

### 8.14 效率侧真正的量级项：GPR 占用翻倍导致 occupancy 减半（实测）

逐核统计目的寄存器最高号+1（同一口径扫两侧 cubin，只数写 GPR 的 opcode，
不含 ULDC/UMOV 这类写 UR 的）：

| 核 | nvcc | kudacc | 差 |
|---|---|---|---|
| q4k_gemv3 | 54 | **128** | +74 |
| q4k_gemv3r_rope | 51 | 114 | +63 |
| q4k_gemvc3r | 66 | 124 | +58 |
| q4k_gemvc6r | 83 | 138 | +55 |
| q4k_gemv3r | 58 | 112 | +54 |
| q6k_gemv3r | 74 | 128 | +54 |
| q4k_gemv | 54 | 106 | +52 |
| q4k_gemv2r | 61 | 112 | +51 |
| q4k_gemvc8r | 98 | **144** | +46 |
| q4k_ffn_an | 58 | 96 | +38 |
| **71 核合计** | **3382** | **5248** | **1.55×** |

**占用率换算（GA10B 每 SM 65536 个 32 位 GPR）**：
`q4k_gemvc8r` block=256：kudacc 256×144=36864 ⇒ **1 block/SM**；
nvcc 256×98=25088 ⇒ **2 blocks/SM**。`q4k_gemv3` block=512：
kudacc 512×128=65536 ⇒ 恰好 1 block/SM（这也是之前 136 regs 会挂死的原因）；
nvcc 512×54=27648 ⇒ 2 blocks/SM。**主导 GEMV 的占用率差一倍。**

机理：nvcc 把 warp 内不变的值放 **uniform 寄存器 UR**（实读见
`ULDC UR4` / `UMOV UR2` / `ULOP3.LUT UR4,…`），UR 是独立寄存器堆、
不占 65536 的 GPR 池；kudacc 全部塞 GPR。这是架构级差异，不是分配器微调。

**已试无效的旋钮**：`KUDACC_BPCACHE=2`（地址对缓存 8→2）产物逐核寄存器数
**完全不变**（q4k_gemv3 仍 128、c8r 仍 144），md5 变了但尺寸相同 ⇒
地址对缓存不是额外寄存器的来源，别再调它。

**指令构成已逐 opcode 定位（q4k_gemv3，同一 dump 口径）**：

| opcode | nvcc | kudacc | 倍数 |
|---|---|---|---|
| FFMA | 410 | 394 | **1.0×（算术相同）** |
| LDG | 438 | 597 | 1.4× |
| IMAD | 288 | 855 | 3.0× |
| **IADD3** | **94** | **1435** | **15×** |
| **MOV** | **6** | **520** | **87×** |
| LOP3 | 415 | 852 | 2.1× |
| 总行数 | 2688 | 6650 | 2.5× |

⇒ **爆炸项是地址计算与寄存器搬运，不是算术**。FFMA 几乎相同说明算法 lowering
是对的；IADD3 15×、MOV 87× 说明每个元素都在重算地址并通过 scratch 对搬运。
这同时解释了 GPR 高水位（大量地址中间值同时活着）。

`KUDACC_BPCACHE=2` 对 q4k_gemv3 的**指令构成也完全无影响**
（MOV 仍 520、IADD3 仍 1435、总行数仍 6650）⇒ 该核不走地址对缓存，
别再拿这个旋钮试它。

**这是效率侧下一个明确目标**：要么实现 UR 通路（把 warp-uniform 值放 UR），
要么压低 GPR 高水位。前者是架构改动、后者要先定位是谁把高水位顶上去的
（IMMA 窗口保留、scratch、还是活区间过长）。**注意任何抬高 num_gprs 的
"优化"都会反向降占用率**，已有前例（钉新寄存器对 gprs 64→72 ⇒ 3.22 tok/s）。

这条也说明：想靠"减少 IMMA 空拍"追 nvcc 的 73.96 tok/s 是无效方向；
差距的主项在算法层（nvcc 一个 warp 拥 16 行的 IMMA 布局 vs kudacc 逐行标量），
不在空拍数。

**CONTONLY 单独也是回归，一并回退。** 只去掉"无 continue 的循环"的内层 scope，
上板 opseq **15 OK/43 FAIL/16 SKIP**，`q4k_row` 由 bit-exact 变
`trapped addr=80000000` + `sem timeout want=7350 got=7349`，其后各核继承故障态。
这与之前"发散循环改 plain-BRA"的回归签名完全一致 ⇒ **GA10B 上发散循环的
两层 scope（break + continue）都是 load-bearing 的，即使源码里没有 continue**。
内层 scope 不只是为 continue 服务，它还是每次迭代的重新汇聚点；去掉它，
循环内发散 if 的 escape/汇聚就失去落点。

两项改动全部回退后重编，产物 md5 逐字节回到 `3133a94726e61ca3e2d268f3e1311c43`
（2947872 B，71 核），即本轮交付档。**净结论：本轮在控制流 lowering 上的
两次尝试都是回归，交付档保持原样；真正的进展是把病根定位到 qk_h2f 并留下
可秒级迭代的最小复现件。**

`q4k_row_dot` 是纯标量、无共享内存、无 shuffle，所以抖动不可能来自共享竞态；
单 lane 的标量计算会抖，只能是**读到了未初始化/被破坏的寄存器**。
`acc` 初值 0 若在某条路径上丢失，结果就是 `正确值 + 垃圾`，且垃圾随 launch 变化
——与实测"642.36 附近小幅抖动、nvcc 恒为 1661.04"的形态一致。

下一步应做的隔离实验（不要再全核开关）：
1. 写一个最小核：`acc=0; for b { if (j&1) {for l acc+=...} else {for l acc+=...} } y[tid]=acc;`
   与"去掉 if、只留一条循环"的版本对拍，定位是 if-merge 的 phi 还是循环回边的 phi。
2. 检查 `emit_phi_moves` 的并行拷贝顺序化：多个 phi 互相引用时是否破环正确、
   是否会在读源之前覆盖源。
3. 检查 `acc` 的 0 初始化在 SASS 里是否真的存在（找 MOV Racc, RZ / CS2R），
   以及它是否被后续分配覆盖。

注意 `q4k_gemv3` 的 harness 已核对无误：11 个参数顺序与核签名一致
（W0,y0,N0,W1,y1,N1,W2,y2,N2,x,K），N1=N2=0 用 16 字节 dummy 占位，
grid=16/block=256 ⇒ 128 warp 中只有 warp 0..63 各写一行，无跨 warp 交互。
所以"harness 布局错"这一条对该核不成立（c8r/gemv2r 族另当别论）。
harness 的 nondeterminism 判据也已核对：快照 B 的输出 → 重跑 B → memcmp，
而 `q4k_gemv3` 是 `y0[i] = ...` 赋值（非 `+=`），幂等，重跑本应逐位相同 ⇒
抖动是真实现象，不是判据假阳性。

**又一条已排除：FFMA 的 src2 neg 修饰。** kudacc 的 q4k_gemv3 有 197/394 条
FFMA 带 src2 修饰位，nvcc 同核 0 条，曾疑似"累加器被取负"。逐字解码后排除：
该位是 **bit75 = neg**（`alu_src2_reg` 写 74=abs、75=neg），nvcc 自己的
`FFMA R5, R6, R3, -R7` 原始字 w2=0x00000807 同样 bit75=1，位置一致。
kudacc 那 197 条正是 `ds*q - mm` 下降成 `ffma(ds, q, -mm)`，**语义正确**；
紧接着的 `FFMA R46, R45, R47, R44`（乘积加 acc）不带 neg，也正确。
附带发现 `dump_sass.py` 把 bit75 标成 `|x|`（abs），应为 `-x`（neg），
读 dump 时不要据此判"多了 fabs"。

### 8.9 本轮交付档与仍未解项

**交付档 md5 `3133a94726e61ca3e2d268f3e1311c43`**（2947872 B，71 核）。
构成：pop_scope 深度守卫 + P6 谓词化 store + BCLEAR 编码对齐 +
`is_uniform_def` 的 sized-opcode/cast 修正 + 私有数组切片保持烘焙尺寸。
实测：opseq **23 OK / 44 FAIL / 7 SKIP**（原通过核零回归），
llm 同板期两次 **21.47 / 18.69 tok/s**，IMMA 逐核 **584/584 精确匹配**。

**私有数组切片按 1024 分配已回退**：虽然"运行时 local id 做基址、烘焙尺寸做
分配"在原理上不健全，但按 md5 分账的对照实测是——1024 档（`4f315f78`）
3 次里 2 次在 "147 tensors" 后静默，烘焙档（`3133a947`）同一板期两次都跑完
（21.47 / 18.69）。故保留烘焙尺寸，`KUDACC_PRIV_THREADS` 旋钮留作逐核隔离用。
这条不健全性仍是**已知 latent hazard**，需要单独定位是哪个核放大后出问题，
不能因为"原理上对"就无视实测挂死。

**仍未解（生产错误的直接原因）**：llm 生成文本仍全是 `!`（token 0）。
q4k/q6k GEMV 族错值 + nondeterminism 未修好；attention 的 lane 丢失已修
（gqa2_p1 族 bit-exact），gqa2/gqa_rows 残留 maxrel 3.7e-4 / 2.4e-4 的精度漂移。
下一步按 §8.8 的最小核隔离做，不要再全核开关。

**效率现状**：对 nvcc 73.96 tok/s 仍差约 3.4×；静态指令 2.15×、NOP 4672 vs 805，
最大单项是 IMMA 空拍（q6k_gemvc8r 576 vs 13）。一致性未收口前不动它。

**`>>5` warp-uniform 判定的 cast 盲区（已修，实测中性）。** 前端把
`threadIdx.x` 包成 `int(gl_LocalInvocationID.x)`，原判定直接看 instr 是否为
iadd/intrinsic，被 cast 挡住。已加 mov/i2i32/u2u32 剥离，并把 iadd 操作数检查
换成 `is_warp_lane_expr`。修后产物 md5 与修前逐字节相同（`4f315f78…`）⇒
gqa2 的 BSSY B1 不是来自 `>>5` 表达式（`s34 = int(gl_LocalInvocationID.x) >> 5`
本就能被原规则认出），B1 另有来源，待逐核定位。

### 8.15 能力声明驱动的中间表示与 NVIDIA 方言（审计修订；P0–P3 已落地，P4 起步）

**方向（用户指示）**：继续自研 kfe，分阶段扩展 CUDA/C++；GLSL 作为唯一跨后端交换语言，
NVIDIA 方言与标准或扩展 NIR 成对承载硬件语义，后端负责机器码。生产链不依赖 NVIDIA 编译
工具，nvcc 仅作参考验证。**P0（基线与预期核名单）与 P1（所有权诊断、kcaps 目标契约）
已实施；分层方言与 profile 切换仍是设计，不将设计能力记为已支持。**

**问题定性（2026-12-14 审计）**：codegen、前端 context 与后端限制互不知情；前端接受类型
不等于完整执行支持，类型宽度与数据布局尚不统一，声明被跳过又使产物核数掩盖缺失。CUDA
逻辑 warp32 必须映射到物理 subgroup，而非按物理 wave 宽改写源程序常量。参考产物、不同
宏配置与历史交付档不能混为同一基线。

**已核实证据**（`K` = `projects/kudacc`，`F` = `projects/opengl/libs/gles/pglcompiler`，
`N` = `hardwares/nvidia/orin.nano/system/libs/nvcompiler`）：

| # | 事实 | 证据 |
|---|---|---|
| 1 | compute 固定 ES 310 context；源码 `#version` 仍被解析并检查匹配 | `F/pglcompiler_frontend.cpp:889-918`；`F/mesa/src/compiler/glsl/glsl_parser_extras.cpp:407-515` |
| 2 | kfe 的 long/double 为 8 字节，codegen 按 4 字节处理；部分目标尺寸取宿主 sizeof | `K/src/kfe/kfe_types.c:24-60`；`K/src/codegen/glsl.c:163-217` |
| 3 | 顶层解析失败会转为 warning 并跳过声明 | `K/src/kfe/kfe_parse.c:1831-1844` |
| 4 | `projects/kuda/cubin/ops.cubin` 是 nvcc 参考构建输出路径，不是 kudacc 基线来源 | `projects/kuda/scripts/build_cubins.sh:23-30` |
| 5 | cubin 校验只要求输出核属于 sidecar，允许少核 | `K/tests/verify_multi.c:41-49` |
| 6 | shuffle 发射丢失 CUDA mask/width；现有 WARPSYNC 编码接口仅收立即数 mask | `K/src/codegen/glsl.c:1558-1570`；`N/nv_sass.c:752-757` |
| 7 | IMMA 的 NIR 源定义为 SUBGROUP_FLAGS，生成表却为 CAN_ELIMINATE 与 CAN_REORDER | `F/mesa/src/compiler/nir/nir_intrinsics.py:626-627`；`nir_intrinsics.c:5150-5177` |
| 8 | mma.h 为空壳；实际 WMMA 还依赖 fragment、引用、数组指针及异步访存 | `K/include/mma.h:11-13`；`projects/kuda/libs/kuda/ops/gpu/wmma_gemm.cu:41-113` |
| 9 | 驱动已有动态 shared launch 入口，仍需接通编译器表示与资源校验 | `hardwares/nvidia/orin.nano/system/libs/ga10b/ga10b_compute.c:214-244` |
| 10 | desktop 默认 SSBO 为 4 绑定/4096B；扩大 NV 绑定数还会移动纹理区与 cb0 大小 | `F/pglcompiler_frontend.cpp:447-448`；`N/nv_meta.h:19-34` |
| 11 | driver 目前仅生成一份 sidecar；GLSL offset/length 本身不要求多目标格式升级 | `K/src/driver.c:475-505`；`K/src/kmeta.h:64-88` |
| 12 | NIR 的跨线程依赖标记与 CAN_REORDER 不兼容；新增 intrinsic 不能只补操作码 | `F/mesa/src/compiler/nir/nir.h:2203-2225` |

**方案三层**：

1. **kcaps 单一声明**：后端单一入口导出目标身份/布局/ABI、硬件与资源、编译器已实现能力、
   运行时约束，测试证据另行关联。driver 通过机器可读 `--caps` 查询使用声明，保持分进程；
   前端、codegen 与一致性测试共同消费，不把硬件位或语言开关当作完整支持。
2. **能力驱动 codegen**：各目标独立预处理、语义 AST 与 lowering 所有权；先统一类型布局、
   参数 ABI 和最小指针路径，再扩引用/模板/对象。保留 CUDA warp32、mask/width/汇聚语义，
   禁止静默缩窄。逐目标 sidecar 可先沿用 v1，实际元数据/ABI 需求改变时再同步升级消费者。
3. **NVIDIA 分层方言**：Tier 0 复用标准 GLSL 入口，但 int64/double/原子仍需完整 lowering、
   表示与后端/运行库；Tier 1 私有 builtin 补矩阵、异步访存和带 mask 的 warp 原语；Tier 2
   私有类型补窄整数、指针；Tier 3 对未实现项硬诊断。链路为 kfe → GLSL 公共语义与 NV 方言
   → 标准或扩展 NIR → 后端表示 → SASS。原生 NIR 不承诺全部 NVIDIA 特性，扩展须保留副作用、
   内存顺序、线程汇聚与异步完成；编码、寄存器分配和调度留在后端，不能绕过 GLSL。

**profile 杠杆**：拟分别切到 NV desktop 450、QC ES 320，同步源码、前端 API/context、扩展
与资源限制，在默认初始化后覆盖上限。切 profile 不自动实现 fp16/int64/fp64/原子，也不自动
改变 ABI。长期 nvcc 兼容绑定版本、C++ 标准、架构与编译阶段；本期设备 malloc/new、动态
并行、printf 实现、RDC/device link 仅硬诊断登记，递归/间接调用未实现时同样拒绝。

**验收（P0/P1 已落地）**：先固定源码、工具版本、命令/宏配置、目标与产物哈希，建立独立预期 kernel
名单并核对解析 → GLSL → 二进制。任一请求 kernel/目标失败则整次失败，不发布残缺容器。
仅同配置纯机械重构要求字节一致；语义修复以宿主正负例、内存安全、IR/编码/ABI 检查及真机
差分验收，结构校验不代替数值验证。浮点按数学语义规定误差，端到端检查输出与多次吞吐读数。

**与现有档衔接**：历史测量不改写，也不指定旧哈希或固定核数为新基线。实施顺序为基线与名单
→ 所有权/诊断及目标契约 → 类型布局/ABI → 逐目标 profile → 控制流/warp/内存 → C++ 与数值/
原子 → WMMA → UR/性能。WMMA 须贯通头文件、fragment、动态 shared、ldmatrix/HMMA 与异步
等待；复用已有运行时。性能判断后置，完整模拟器不作为全部验证的前置条件。

**状态**：本方案已同步 wiki §31.9 与中英文论文原件 §11，不另设文档。P0/P1 已落地：
`src/kcaps.h` 统一 `--caps`／`--report`／`--expect` 三个机器可读面；预期核名单独立扫描
预处理文本而非取自 sidecar；kfe 记录被丢弃声明的核名与诊断，codegen 输出逐核拒绝原因，
后端拒绝必须归因到已声明能力；任一请求核未发射或名单不符即整次失败且不写容器。
`ops_all.kernels` 登记 67 核（NV 53 发射／14 拒绝，QC 54／13），`verify_multi` 改为精确
集合相等。`make check-ops` 现含 `test-coverage`（1 正例 + 6 负例）与 `test-kcaps`，
全绿；该轮 cubin/ops.q8b/kfatbin 与改动前逐字节一致（`a02d9276` / `8a840a37` / `39fe1ebf`），
交付配置（`KUDACC_TENSOR=1 KUDACC_DIV_SHFL=1`）产物复现板端已验证档 `a4fd7b8b`。
真机 e2e（同一电源周期，复位后）：opseq 全套 **85 OK 全部 bit-exact / 0 FAIL / 7 SKIP**，
7 个 SKIP 均为 `A=-1 B=-1` 的既有空转用例（sh2test/scaletest/bptest/htest/red_test/mma_test/gqa_sc）；
llm（Llama-3.2-1B-Instruct Q4_K_M，NVMe 直读，64 tok）四次 decode **19.22 / 19.26 / 19.25 / 19.25 tok/s**，
输出连贯、finish=length。

**本轮排除的板端阻塞（与编译器无关）**：所有 `kuMemAlloc` 报 rc=2 out of memory，
根因是板上 opseq/llm 客户端用旧 `sys_info_t` 头文件编译，内核 `sys_get_sys_info` 严格校验
尺寸失配即返回 -1 → `client_mem_vbase()` 返回 0 → 分配全失败；显存实际 free 7.1G。
重编客户端即恢复（`client_mem vbase=4868000000`）。注意 `ga10b_client_mem_alloc` 跑在
**客户端进程**（libga10br），只重编 gpud 看不到任何新增打点。已在
`ga10b_client_mem.c` 的三个失败点补 klog，把静默 OOM 变成可归因诊断。

历史实测记录与对拍名单不改写；P2 已完成第一步：`kmeta.h` 增目标标量 ABI 常量
（指针/size_t/int64/fp64 均 8 字节），kfe 与 codegen 一律取该常量而非宿主 sizeof，
消除"kfe 按 8 字节排帧、codegen 按 4 字节算步长"的分叉；int64/fp64 仍无 lowering，
但 `(size_t)` 与 `double` 在约 20 个已上板 bit-exact 算子里普遍存在，故保留 32 位映射
并把缩窄记入 `gctx.narrow`、逐核输出 declared width narrowing 诊断（`test-coverage`
三个用例断言必须声明、纯 32 位核不得虚报），缩窄不再静默。该步产物仍逐字节一致。
P2 第二步已完成：driver 改为逐目标独立所有权——每个请求目标各自 kfe 解析 → 语义 AST
→ codegen → sidecar → 后端，互不共享（kfe/codegen 在 hoist 时原地改写 call 节点，
共享 AST 会让一个目标的 lowering 渗进另一个目标的产物）；sidecar 落为
`<base>.nv.kmeta` / `<base>.qc.kmeta`，report 与产物同样逐目标，覆盖门控按目标各自的
AST/拒绝名单/sidecar 判定，单目标构建只产出自己那份。这是 P3 逐目标 profile 的前置。
`make check-ops` 12 用例全绿，产物仍逐字节一致。
P2 其余（int64/fp64 真实 lowering）仍未实施。

**P3 逐目标 profile 已接通，但方案里的 desktop 450 结构性不可达**：前端新增
`pglc_fe_compile_compute_profile(..., version, is_es, max_ssbo, max_ssbo_block, ...)`，
原入口委托为 (310, true, 0, 0) 保持图形路径不变；profile 入口在默认 init 后覆盖 SSBO
上限（desktop 分支会打回 4/4096，基础 init 是 8/128MiB）。`mesa/main/context.h` 的
`_mesa_is_desktop_gl_core`/`_compat` 都在 `#if HAVE_OPENGL` 内且 `#else return false`，
而 HAVE_OPENGL 在整棵 pglcompiler 树、Makefile、mesa/include 与两侧 host_config.h 均未定义，
故 desktop 版本表分支永不进入：即使传 `API_OPENGL_CORE`+`GLSLVersion=450`，`#version 450`
仍报 "Supported versions are: 1.00 ES, 3.00 ES, 3.10 ES, and 3.20 ES"。属编译期裁剪，
要 desktop 须定义 HAVE_OPENGL 并补齐未 vendored 的 desktop 路径。
因此两目标均切 **ES 3.20**（该前端最高 ES profile），codegen 按 `target_run.profile`
发 `#version`，kcaps 增 `language.glsl_profile`，`test-kcaps` 逐目标断言声明与实发一致。
ES310→ES320 对当前子集是纯语言入口推进：产物逐字节不变，真机 opseq 仍 85 OK/0 FAIL/7 SKIP、
llm 19.24 tok/s、交付档仍 `a4fd7b8b`。

**P4 起步：warp shuffle 的 mask/width 不再静默丢弃。** 此前 `__shfl*_sync(mask,var,lane,width)`
只发 `subgroupShuffle*(var,lane)`。现按可证明性分档：常量全 mask 直接发；常量部分 mask 仅当
交换可证明留在 mask 内（XOR 且每个参与 lane 的伙伴也参与）才发；常量 width != 32 硬拒绝；
运行时 mask/width 保留原 lowering 但逐核声明「not provable」，与缩窄同一纪律。
交付配置的 `q4k_ffn_an`/`_2560` 用运行时 mask（`0xffu << (threadIdx.x & 24)`，逐 lane 8-lane
对齐段），属"保留并声明"档，故交付产物仍逐字节复现 `a4fd7b8b`，收紧校验未回退能力。
`test-coverage` 增 7 个用例。

**`__syncwarp` 已落地**：省略 mask 即全 mask，lowering 为 `subgroupBarrier()`，NV 后端把
subgroup scope barrier 发成 `WARPSYNC 0xffffffff`（此前只支持 workgroup scope）；部分 mask
硬拒绝；新增 flow flag 位 4，非 warp-uniform 分支与谓词化分支均拒绝。`route_topk`/`idx_scores` 由此转为可发射
（默认 NV 53→55、QC 54→56，cubin `3773bb7d`、ops.q8b `29b1b1f2`）。但补上 opseq A/B 用例后
**真机实测这两个核数值失配**（其余 85 核仍全 bit-exact）：根因不是 syncwarp，而是它们
刻意用 `double` 累加对齐 host FP 顺序，被已声明的 fp64→float 缩窄改变精度。故名单新增
第三态 `diverge:<feature>`（已发射但数值失配，**不计入已支持**），门控要求其确实发射并
单独计数。现口径 NV 53+2+12、QC 54+2+11、交付 74+2+9；真机 opseq 85 OK/2 FAIL/7 SKIP、
llm 19.39 tok/s 无回退。syncwarp 机制正确，但净可用增量目前为 0——解锁的两核同时卡 fp64。
全库仅 3 核用 double 且 idx_pool 实测 bit-exact，故不能一律拒绝 double；真解是 P2 的 fp64 lowering。

**两条"低成本"路线本轮实测被证伪**：
（1）fp64 真实 lowering 当前不可达——`nir_lower_double_ops.c` 在树但
`lower_doubles_instr_to_soft` 需要 softfp64 NIR shader 且 `assert(softfp64 != NULL)`，
而 softfp64 **未 vendored**；该文件不在任何构建里；NV 后端未设 lower_doubles，
`nv_sass.h` 无任何 FP64 编码器（DADD/DMUL/DFMA 皆无）。需 vendoring + 接通 lowering
+ 写 FP64 编码器（或 float-pair 模拟），是完整里程碑。
（2）提升 SSBO 上限——四个宏同步 8→16 后交付配置 sidecar 曾 77→46，大批核报
"device pointer arg with unknown target"/"deref of unknown buffer"。
**真因已查明并修复，且不是 SSBO 本身**：codegen 有六个文件作用域递归护栏
（pb_depth/ps_depth/larr_depth/pn_depth/pnull_depth/cs_depth）**从不按核复位**，
某核 decline 经早退路径展开后护栏残留高位，后续所有核的 ptr_binding 一律返回 -1。
SSBO 提升只是让 rope_an 核走得更深从而暴露这个既有缺陷。已在 kudacc_glsl_kernel
开头统一复位六个护栏（独立有效的 bug 修复，已保留，产物逐字节不变）。
修复后 SSBO=12/16 均得 sidecar 81。另查明前端必须**同时抬三个上限**：
链接期检查用 `Program[Stage].MaxShaderStorageBlocks` 与 `MaxCombinedShaderStorageBlocks`，
只改 MaxShaderStorageBufferBindings 无效；已在 profile 入口三者同抬，交付配置 74→78 发射。
**后续已落地**：用 aarch64 参考环境中的 sbsa nvcc 13.5.37 以同一份源码 + 交付宏重编参考档
`ops_nvten.cubin`（85 核，含 4 个 rope_an），并给 opseq 补了 4 个 A/B 用例
（`rope_an_case`，注意 W2 在 q4q6k 变体里是 3360 B/块而非 2304）。实测这 4 核
**不是布局错而是有界 ULP 残差**：maxULP≤128、maxrel≤1.17e-05、nbig(>1e-5)≤1，
其余 85 核仍全 bit-exact。llm 实际会 dispatch 到 `q4k_gemv3r_rope_an`，
输出连贯、19.07 tok/s（与提升前 19.28 同量级）。故四个宏定为 16，
这 4 核记 `diverge:fp_residual`（已发射、已验证、非逐位一致），
交付口径 74 发射 + 6 divergent + 5 拒绝，产物 `47725c93`。
另需重编 libga10br 与 gpud（客户端/守护进程都含 SSBO 上限），只重编 opseq 不够。正面结论：cb0 布局只影响 kudacc 路径（`ga10b_kernel_launch_compute`
是 nvcompiler cubin 专用，nvcc 参考档走另一条 param-window 路径），故改 NV_CB0_SIZE
不破坏 opseq 的 nvcc A 侧；且各处一律用宏、无硬编码 8。另修两处构建陈旧：backend 目标补上 nv_meta.h /
q8b_kuda_image.h 依赖；libfrontend.a 不跟踪 pglcompiler_frontend.cpp，改前端后须清
nv-host 的 frontend 对象目录与归档再重编，否则跑旧前端。
负例测试改为按核名改写并断言恰好命中一条，避免名单变动后 sed 失配使测试静默空转。
`test-coverage` 共 22 用例。

**名单按宏配置分档**：`ops_all.kernels`（默认 67 核：53/14）与 `ops_all.tensor.kernels`
（交付 85 核：74/11），`mk.sh` 按宏自动选。**并修掉一个判据错误**：`mk.sh` 原来只看
cubin 是否存在，而 `-keep` 下后端先写 cubin、门控后判定，门控拒绝时文件仍在，旧脚本会把
被拒绝的中间产物当合格产物拷走；现改为查 driver 退出码。driver 现逐核打印 codegen 拒绝
及归因（新增 `pointer_model` id）。P4 其余（汇聚语义、内存）与 P5 起仍未实施。

### 8.16 e2e 覆盖边界与 shared_size 口径（2026-12-14 核实）

**e2e 覆盖边界**：宿主侧两目标都做编译 + 结构校验；Orin Nano 侧做数值对拍（opseq）
与端到端推理（llm 多次吞吐读数）。**qcom8gen3 侧只有结构校验，没有真机数值验收**——
bb 硬件控制里 `eud` 适配器未在位，环境内没有 8gen3 板。故 QC 目标的"测试已验证"
维度为 0，不能把结构校验当成数值验收。

**shared_size 口径**：sidecar 的 `shared_size` 只统计源码声明的 `__shared__`，
不含后端 lowering 追加的 scratch，因此对 3 个核低于产物真实值
（iq1m_gemv 0 vs 2048、ssm_conv_silu 0 vs 8192、route_topk 1408 vs 2176）。
**这不是分配 bug**：NV 启动路径用 cubin 里解析出的 `k->shared_size`
（launch.c/qmd.c/occupancy.c），Adreno 记录的 `shared_size` 取自后端 blob 头
`ak->shared_size`（ir3 真值），两者都不是 sidecar 那个字段。sidecar 的该字段
目前只是信息性的。另注意 iq1m_gemv/ssm_conv_silu 在 QC 侧真值就是 0——
ir3 有原生 subgroup 操作，而 NV 把 shuffle 降到 shared scratch，故 shared 需求
本就是逐目标不同的。`verify_q8b` 已加断言：记录 shared 不得小于 sidecar 声明值。

### 8.17 性能差距的修正实测（2026-12-14，交付配置 vs 同源同宏 nvcc 参考）

**先修测量工具**：`tests/dump_sass.py` 原先没有 IMMA 操作码（0x237 / 9 位 0x037），
也不解 LDG/STG/LDS/STS 的宽度字段（bits 73..76）。缺这两项时曾误判
"kudacc IMMA=0 而 nvcc=634"；补上后实测 **IMMA 634 = 634，逐核零差异**——
张量核路径已完全对齐，不是差距来源。

**真实差距（q4k_gemvr，3130 vs 1256 指令）**：

| 项 | kudacc | nvcc |
|---|---|---|
| LDG | 139×32 位 + 84×U8 = 223 | 26×32 + 15×U8 + **10×.128 + 8×.64** = 59 |
| IADD3 / LOP3 / SHF | 606 / 442 / 225 | 98 / 190 / 78 |
| MOV / SEL / I2F | 205 / 103 / 79 | 6 / 2 / 3 |
| PRMT | 0 | 50 |
| BCLEAR / NOP | 51 / 64 | 0 / 12 |
| GPR | 112 | 60 |

根因两条：nvcc **向量化加载**（.128/.64）而 kudacc 全标量；kudacc **每元素单独算
地址寄存器**（R76/R80/R84/R88…各差 4），nvcc 用单基址 + 立即偏移。
全库静态指令 151217 vs 105048 = **1.44×**（不是旧记录的 2.15×）。
后端**已有线性扫描分配器**（assign_registers + alloc_run 按活跃区间复用），
故 GPR 差距来自活跃区间更长，不是缺分配器。

**两条向量化路线本轮实测均失败并已回退**：
1. `nir_opt_load_store_vectorize` 其实**已 vendored 且已编进 libfrontend.a**
（Makefile 用 wildcard 收全部 nir/*.c），只是从未被调用。在 lower() 里以
modes=nir_var_mem_ssbo、只允许 32 位 2/4 分量、hole=0、align_mul>=4*n 的 callback
启用后，q4k_gemvr 指令 3130→2918、出现 LDG.128×7/.64×7，
**但真机 opseq 从 85 OK/6 FAIL 掉到 75 OK/16 FAIL**（仅启用 pass、未改发射）。
2. 再叠加"ncomp==2/4 且目的寄存器对齐时发单条 LDG.64/.128"后，
**掉到 49 OK/42 FAIL，连 vec_add/vec_mul 都失配**。
**根因已精确定位（第三次实测）**：`fold_byte_load` 把访问宽度**编码在 align_mul 里**
（1=字节、2=半字）作为私有标记，而 def 仍是 32 位；向量化 pass 会合法地重写
alignment，于是字节加载被当成字加载——失败集中在 q6k*/q4k_row 等字节/半字核。
这是**契约冲突**，不是 pass 的 bug。两条修法均实测不通：
(a) 宽度改放 `def.bit_size`（8/16）+ u2u32 → 后端报 `unsupported 8-bit value`，
其值模型只支持 32 位；(b) 把向量化移到 fold_byte_load 之前 → 产物与基线**逐字节相同**
（零合并），因为此时 align_mul 只有 4（每字对齐），合并 4 字需 16 字节对齐而被 callback 拒绝。
**真正阻塞是 NIR 缺少 16 字节对齐信息**：要启用须先证明/携带 SSBO 基址与索引的
16 字节对齐（索引分析，或运行时对齐检查 + 标量回退），否则宽加载错位。
全部实验已回退，交付产物恢复 `47725c93`。
另一条历史失败路线：SASS 层"基址对缓存 + 立即偏移 + LDG 分组"曾把 q4k 压到
725 指令但板端 trap、opseq 掉到 11 OK。
**已落地的安全优化：常量偏移剥离为 LDG 立即数**。后端原先每次访问都算一对完整
64 位地址（IMAD.WIDE + IADD3），即使偏移是 `base + 常量`。新增 `peel_const_offset`
剥离单个常量 iadd，基址对按剥离后的 def 缓存，常量进 LDG 的 24 位立即数。
q4k_gemvr 指令 3130→3014、IADD3 606→548，产物 3711064→3640792 字节。
真机 opseq 仍 85 OK/6 已知 divergent/8 SKIP，**但 llm 19.06 vs 19.07 tok/s 无可测收益**
——再次印证静态指令数不是吞吐预测量。改动安全且减小代码体积，已保留。

另：静态指令数不是吞吐预测量；nvcc 同硬件约 74 tok/s，kudacc 约 19，
**100 tok/s 目标意味着要超过 nvcc，不是追平即可**。`--prof` 会显著拉低吞吐
（同产物 11.29 vs 19），绝对值不可跨轮比较；串口缓存是 4MB×4 FIFO，
长跑的 QMD 计数会被轮转截断，不能用它统计每 token 的 launch 数。

### 8.18 portable 档合并访存改写与档位辨正（2026-12-15）

**先辨档位，否则对照无效**。`driver.c` 是 `if (!getenv("KUDACC_TENSOR"))
av[n++] = "-DKUDACC_PORTABLE"`：默认档走 portable 标量，交付档需要
`KUDACC_TENSOR=1 KUDACC_DIV_SHFL=1`。辨据是 `strings ops_X.cubin |
grep -c '^q4k_gemvr$'`——为 1 即 tensor 档。此前测得 19 tok/s 的
`ops_MATH10.cubin` 含 `q4k_gemvr`，**是 tensor 档而非 portable**；
llm 侧 `q4_packed = f_q4k_gemvr && f_q4k_gemv3r && f_q4k_rowr`，
portable 档的 `#ifdef KUDACC_PORTABLE` 块只重定义 `q4k_gemv`/`q6k_gemv`
各一个核，故 `q4_packed=0`、权重按标准布局上传。

**portable 档的算法缺陷与改写**。原 portable 分支是"每线程一行、逐字节
load"，相邻线程读的行相距 `nb*144`（q4k）/`nb*210`（q6k），权重流完全不合并。
改成**每 warp 一行**：q4k 的 lane L 拥有 `qs[4L,4L+4)`，一次读满 128 字节量化
与 256 个激活；q6k 的 lane L 取第 L 个元素，`ql`/`qh` 与四段激活各自连续；
末尾 `__shfl_down_sync` 归约。q4k 指令 3030→451、q6k 345，用硬件 SHFL
（无共享内存模拟），**regs 仅 60/62**，满足 512 线程块 ≤128 的约束。
真机 maxrel **1.17e-05 / 1.64e-05**、nbig=1，属浮点累加顺序残差。
宿主算法对拍先抓到一个真 bug：t=3 的低 nibble 误用 `q>>24` 未 `&0xF`。
全套 opseq（A=`ops_nvdef` tensor 档 nvcc）：**39 OK / 6 FAIL / 54 SKIP**，
6 个 FAIL 是 `route_topk`、`idx_scores`（已知 fp64 divergent）加
`q4k_gemv`、`q6k_gemv`、`q4k_head`、`q6k_head`——后四个同属上述 ~1e-5
累加顺序残差，**无结构性错误**，54 SKIP 是 portable 档不发射的 mma 核。
须如实记一笔代价：改写前 portable `q4k_gemv` 的 maxrel 是 5.95e-06（过
opseq 的 1e-5 门限），warp 归约改了求和顺序后升到 1.17e-05，**刚好越过门限**；
q6k 的 1.64e-05 则优于此前的已接受残差 1.78e-05。即这是"合并访存换略大
累加残差"的取舍，不是正确性退化。

**配套宿主几何修正**。portable 核是每 warp 一行，但 `w_gemv` 按 16 行/warp
算 warps，n=1024 时只有 64 warps ≈ 8 warps/SM。新增
`rpw = (!f_q4k_gemv3 && !f_q6k_gemv3 && (f==f_q4k_gemv||f==f_q6k_gemv)) ? 1 : 16`
（`q4k_gemv3`/`q6k_gemv3` 只存在于 mma 档，是精确判据），tensor 档行为不变。

**吞吐**：旧几何 3.99 → 新几何 **4.76 / 4.78 / 4.59 tok/s**
（repeat / counting / long），对记录的 portable 基线 3.47~3.49 约 +37%。
关键对照：**nvcc 编同一份 portable 标量算法只有 4.23 tok/s**，即 kudacc
在该算法上已略超 nvcc，编译层差距闭合；portable 与 tensor 的约 4× 差是
**算法层**（标量反量化 FFMA vs IMMA），不是编译器。

**同轮干净 A/B**（同一 llm 二进制、每档复位后独立电源周期、不带 `--prof`）：
nvcc `ops_nvten`(`c6347ffb`) **72.72 / 73.13 tok/s**；kudacc tensor
`ops_tn3`(`e54e3f14`) **19.02 / 19.52 tok/s**，差 **3.8×**。
历史记的 nvcc 97.34 是不同条件读数，跨轮不可直接引用。

**tensor 档五条已试无效路线（勿重试）**：① 地址对缓存 `bp_cap` 8→4→2，
GPR 完全不变（106/112/118）、指令数反增；② 把 `peel_const_offset` 扩成剥整条
常量链并在分配前塌链，只省 4 条指令、GPR 不变，且属 §8.17 已删除的
`peel_byte_offset` 类（会令 `q4k_row` 挂死）；③ `nir_opt_sink` 与 `nir_opt_move`
均 SIGSEGV（rc=139），先 `nir_metadata_require(block_index|instr_index)` 仍崩；
④ 本 vendored NIR 的 `load_ssbo`/`store_ssbo` **没有 OFFSET 索引**，
`nir_intrinsic_offset` 不存在；⑤ 补 `u2u32`/`i2i32` 同宽往返恒等，产物 md5
逐字节不变（`peephole_alu` 早已有整数与浮点恒等块）。

**瓶颈定位（含一处重要更正）**：在 `assign_registers` 临时打点（产物 md5
不变，证明打点惰性），`q4k_gemvr` 峰值 104 个活跃值中 **iadd 37、load_ssbo 16、
ishr 6、iand 6、imul 5、b32csel 4、mov 2**。用后端已有的 `is_uniform_def` 分类后
**uniform 仅 15、divergent 89，且 37 个 iadd 全部是 divergent（每 lane）**。
故"把 warp-uniform 值搬进 UR 是剩余差距主导项"的判断**作废**：UR 最多释放 15 个
寄存器（106→约 91），仍高于 3 blocks/SM 所需的 ≤85。GPR 106 vs nvcc 64
⇒ block=256 时 2 blocks/SM vs 4 blocks/SM。
另经诊断性实验（临时把 t4_run 第 356 行的运行期对齐守卫短路，仅宿主测量、未上板）：
去掉标量回退路径后 q4k_gemvr 2761→1562、q4k_gemv3r 6022→2445、产物 −536 KB，
但**寄存器与峰值活跃集成分完全不变**——峰值完全来自 IMMA 路径的 digit-table 段
（`xl[i]`/`xh[i]` 各 8 个标量 float 载入，nvcc 用 4 条 LDG.128），不是回退路径。

**已落地：对齐掩码下推（mask pushdown）**。`peephole_alu` 新增
`iand(iadd(X,c), 0xfffffffc) → iadd(iand(X,~3), c)`（c 为 4 的倍数且 ≤0xffffff）。
原因：word-index 往返 `(BA>>2)*4` 经既有 peephole 变成 `BA&~3`，把对齐掩码留在
常量加数**外面**，`peel_const_offset` 因此看不到常量，连续元素的每次访问都自建
一对 64 位地址。下推后常量可剥进 LDG 立即数，整段共用一个基址对。
效果：q4k_gemvr 3014→2761（**IMAD.WIDE 170→82 减半**、IADD3 548→468、
LOP3 442→357），q4k_gemv3r 6669→6022，产物 3640792→3532120。
宿主恒等式随机 + 回绕边界 4000102 例 0 失配；**全套 opseq 85 OK/6 FAIL/8 SKIP
与基线完全一致**（6 个 FAIL 恰为已知 divergent 集合），`q4k_row` 通过、无挂死。
**但 llm 19.03 vs 基线 19.02 tok/s，无可测吞吐收益**。改动安全且减小代码体积，保留。

**至此的硬结论**：连续七项实验（bp_cap、常量链剥离、sink/move、OFFSET 字段、
cast 恒等、LICM、掩码下推）都改变静态指令数或指令顺序，**没有一项改变寄存器数，
也没有一项改变吞吐**。吞吐的唯一已确证杠杆是**寄存器压力 / occupancy**，
而峰值来自 IMMA digit-table 段的每 lane 地址算术。
**自写线性 ALU sink 也失败（勿照抄重试）**：为绕开 vendored `nir_opt_move` 的
块首空指针，曾自写"延迟发射到首个使用点"的线性 sink（含终止符前冲刷、
仅移动全部使用都在本块内的 ALU 两版），两版都在**不同核**上报
`backend: use of unallocated def`（rope def 603 / gemm def 393）。
说明后端对部分构造的**发射顺序并不等于 NIR 链表顺序**，重排 NIR 会破坏
liveness 与发射的对应关系；要做 sink 必须先理清该对应关系，或改在发射层做。
可行方向仍是分配器 rematerialization（把廉价地址 iadd 在使用点重算而不占寄存器），
需把"先分配后发射"改成可延迟发射。UR 通路不再是首选。

**时间归属（--prof，21 prompt + 16 gen tok）**：核内 **2283.6 ms** vs 总墙钟
prefill 1050 + decode 1240 = **2290 ms**，即 **99.7% 在 GPU 核内**，逐 launch
flush/提交开销可忽略——优化必须打在核内。逐类：gemv q4k 1344 calls 1137.4 ms
**49.8%**（846 us/call、**8.64 GB/s**）、gemv q6k 352 calls 315.4 ms **13.8%**
（8.16 GB/s）、lm_head 16 calls 181.6 ms 8.0%（18.98 GB/s）、rmsnorm 226.0 ms 9.9%、
attention 199.6 ms 8.7%、emb row 116.5 ms 5.1%、add/mul/silu 64.7 ms、rope 40.2 ms。
三类 GEMV 合计 **71.6%**。

**机制归因的重要更正：加载宽度/在飞字节不是约束（已证伪）**。曾据 maxLDGrun 1 vs 16
与 load 宽度普查推断"在飞字节数不足"是机制，并据此做了宽加载。为检验它，给
`fold_byte_load` 加了"仅当字加载只有一个 use 才折叠"的守卫
（`exec_list_is_singular(&ld->def.uses)`）——因为 `qk_rd16`/`iq_rd32` 从同一个字取
多字节时，折叠会把 1 条 128 字节/warp 的字加载换成 2~4 条 32 字节的字节加载。
加守卫后**全库 LDG.U8 归零**（4517→0）、LDG.32 4821→8918、LDG.128 273→378，
静态"字节/warp"覆盖 28169→**41720，超过 nvcc 的 37531**，load 总条数 9611→9296
（nvcc 8761）。全套 opseq 仍 85 OK/6/8。**但 llm 18.97 vs 19.02 中性，
--prof 实测 gemv q4k 带宽 8.85 GB/s vs 基线 8.64（+2.4%）、每 call 826us vs 846us**。
⇒ 加载宽度与在飞字节**不是**约束。代价是产物 +12%、指令 +19%，守卫已回退。

**唯一与吞吐相关、且从未被任何实验改变的量是寄存器占用/occupancy**。
掩码下推、宽加载、批量发射、标量回退短路、iadd 规范化、LICM 全都改变静态指标
却**全都不改寄存器数、也全都不改吞吐**。q4k_gemvr 106 regs vs nvcc 64 ⇒
block=256 时 2 blocks/SM(16 warps) vs 4 blocks/SM(32 warps)；要 3 blocks 需
num_gprs≤80（max_reg≤78，即 −26），4 blocks 需 ≤64（−42）。
峰值 104 活跃值中 uniform 仅 15、divergent 89，37 个 iadd 全 divergent，
故 UR 最多释放 15 个、不足以到 3 blocks。16 个 load_ssbo 与 `ev[8]`/`od[8]`
（16 个数组寄存器）来自 t4_run digit-table 段。
**尚未试的减寄存器方向**：把 digit-table 拆成 ev/od 两趟（先算 ev[8] 写偶数 n 的 BT，
再算 od[8] 写奇数 n），数组峰值 16→8，但需重读 xl/xh 且 −8 仍不足；
或分配器 rematerialization（需把"先分配后发射"改成可延迟发射）。

**已试并回退：SASS 级 load 批量 pass（sched_batch_loads）**。曾插在 `nv_asm_finish`
（分支偏移已解析）之后、`sched_scoreboards`（重算全部等待掩码）之前：以
`sched_cf(op)`、STG(0x186)、ATOMG(0x1a8)、带 patch 的指令、分支目标（label_at/4）
为区域边界，区域内把 LDG 向左冒泡，只跨过无 RAW/WAR/WAW 冲突的指令，区域长度不变
故分支偏移仍有效。**只冒泡 LDG 的版本（maxLDGrun 1→2）全套 opseq 85 OK/6 已知
divergent/8 SKIP 与基线一致，但 llm 19.02/19.53/16.65 完全中性**。
进一步把**地址依赖链**也标记可提升（以 LDG 地址寄存器为种子反向扩散）后
maxLDGrun 到 3（q6k 到 7），**上板即 `trapped addr=80000000`**——地址链里有
未建模的隐式依赖（与历史记录"地址高半是隐式操作数、遇到整组拒绝"一致）。
两个实现坑记下来备查：只冒泡 LDG 时 run 只到 2（每条 load 的地址就在前一条算出，
RAW 挡住）；冒泡条件若写成"只跨过非 hoist 指令"会把 run 打回 1——hoist 标记只决定
谁被移动，不决定能跨过谁。**整个 pass 已回退**，交付产物恢复 `5f7fbce4`。
结论：批量发射单独做既不安全也无收益，必须与宽加载一起做，且需要完整的隐式
操作数模型（地址高半、谓词、read-modify-write）。

**IMMA 路径形态**：每条 IMMA 前后 5 条 MOV 把 A 片段搬进 4 连续对齐窗口、B 搬进
2 连续窗口，另有成串 delay=15 的 NOP。后端已有 a_direct/b_direct 就地读取快路径，
但分配器很少把 4 个 A 片段放成连续对齐 run，故几乎不触发；窗口按
`((first_alloc+1)&~3)+2` 预留 6 个寄存器并抬高 first_alloc，是 num_gprs 的直接加项。
历史负结果：单纯减 IMMA NOP（8→4）llm 中性且 opseq 丢 1 OK，减 NOP 不是方向。

**已落地：宽加载 LDG.128（此前三次向量化尝试均破坏数值，本次全套对拍通过）**。
成功关键是三条同时满足：
① **不用 vendored `nir_opt_load_store_vectorize`**——它对**所有** entry 重写
alignment（包括不合并的），把 `fold_byte_load` 用 `align_mul=1/2` 编码的字节/半字
宽度标记抬成 4，字节加载被当字加载。改为自写 `merge_word_loads`，**只处理
`align_mul >= 4` 的字加载，绝不触碰字节/半字加载**，契约冲突即消失；放在
`nv_peephole` 之后（字节折叠已完成）、liveness/分配之前。
② **对齐用真正的尾零分析 `off_align_bits`**，不是布尔判据：load_const 取 ctz、
iadd/isub 取 min、imul 取和、ishl 加 k、ushr/ishr 减 k、iand 取 max（掩码不会置低位，
故已对齐值任意掩码后仍对齐，覆盖 `BA&~3` 字索引形式）。布尔版 9253 个候选仅 110
通过，尾零版 1538 通过。
③ **分配器给宽加载连续对齐 run**：`touch` 里对 `load_ssbo` 的 ncomp==4 设
`iv->align=4`、ncomp==2 设 2（与 IMMA 同处理）；发射端 ncomp==4 && am>=16 发一条
`NV_MT_B128`，ncomp==2 && am>=8 发 `NV_MT_B64`。
效果：q4k_gemvr **19 条 LDG.128**、q4k_gemv3r **51 条**、q6k_gemvr 2 条；
指令 2761→2647、6022→5716；**寄存器不升**（106/112/118 不变）。
再加"常量元素尺寸缩放对常量加数的分配律"归一化（`(X+c)*4 → X*4+c*4`）
指令进一步到 2574/5612/2389，但宽加载条数不变。
**全套 opseq 85 OK/6 已知 divergent/8 SKIP 与基线一致**，宿主 32/32、两目标结构校验通过。
**但 llm 19.04/19.58/16.66 仍中性**——宽加载只覆盖约 9% 的 load 且 maxLDGrun 仍为 1，
与"必须宽加载+批量一起做"的推断一致。
**组合实测为负：宽加载 + 批量发射上板即 trap**。把已单独验证安全的"只冒泡 LDG"
批量 pass 叠加到宽加载产物（maxLDGrun 3、19 条 LDG.128），opseq 立刻
**1 OK/2 FAIL/96 SKIP**、llm 两次 `trapped addr=80000000`。说明批量 pass 的冲突模型
对**宽加载的 4 寄存器目的 run** 仍不完备（虽已按 width 字段算 4/2/1 个目的寄存器）。
**批量部分已回退，保留宽加载**；要做组合必须先补全隐式操作数模型（地址高半、谓词、
read-modify-write、宽目的 run 的部分重叠）。分配律归一化虽再降指令但不增宽加载条数、
且未经全套对拍，一并回退。当前保留产物 `6f554cdb`（3505624 B）。

**寄存器峰值归因（含一次自我更正）**：热循环里每个元素发射五指令组
`IADD3(idx+c) → IMAD(*4) → IMAD.WIDE(64位地址对) → IADD3(高半) → LDG`，
每条 load 新建一对 64 位地址寄存器（R76/R77、R80/R81、R84/R85…）；nvcc 一个基址对
服务整段、循环内只用立即偏移。基址对缓存不命中有两个已核实原因：
① `peel_const_offset` 只剥**顶层 iadd**，而 float 数组索引的偏移是
`ishl(iadd(X,k),2)`，常量埋在缩放里剥不出（BP 打点实测 bd=922/925/928/931 四条
imm 全 0 全 miss，bd=922 imm=16/32 命中；全库 9612 次访问 3461 HIT/6151 miss）；
② `emit_block` 开头无条件清空 `bp_def[]`（pair 有效性是运行期属性，块可能被从未
算过该 pair 的后沿进入），跨块不 reuse。
**更正：地址对不是峰值主因**。加分配律归一化 `(X+c)*4 → X*4+c*4` 后 HIT 升到
**4033**、IMAD.WIDE 82→60、IADD3 468→391、指令 2647→2574，**但 q4k_gemvr regs 仍 106**
（q6k_gemvr 118→110、q4k_gemv3r 112→114）⇒ 缓存命中变多、地址对变少而峰值不降，
说明**峰值来自算法自身数据流的活跃集，不是寻址**。该归一化已回退。
峰值 104 活跃值出现在 NIR pos 6683（接近末尾的 row-loop/输出段，**不是 digit-table**）。
**占用率门槛**：GA10B 65536 GPR/SM、num_gprs=round_up(max_reg+2,8)、block=256 时
2 blocks 需 ≤128、**3 blocks 需 ≤80、4 blocks 需 ≤64**。当前 106/112/118 全在
2 blocks 档，nvcc 64/64/74 在 4 blocks 档。**任何不跨越 80/64 门槛的寄存器减少
都不改变 occupancy，因而不改变吞吐**——这解释了本轮全部中性结果。
下一步须让同一地址流整段共用**一个**基址对（按规范化表达式而非 def 指针做缓存键，
并在证明后沿也计算过该 pair 时放宽块内限制），而不是仅减少 IMAD.WIDE 条数。
**循环展开也已试并回退**：`max_unroll_iterations_aggressive` 64→16 使指令
2647→2275、产物 −229KB，64→8 使指令 2647→2315、产物 −254KB，但**寄存器
106/112/118 在两个取值下都完全不变**（峰值对展开因子不敏感）；→4 与把
`max_unroll_iterations` 4→0 都让汇编器溢出（`16384 instrs` 上限，残余循环+守卫
反而更大）。两项均已恢复 4 / 64。
**只下沉 load 的 sink_loads 也已试并回退**：只移动带 `ACCESS_CAN_REORDER` 的
`load_ssbo` 到块内首个使用点，**能正常编译**（不像 ALU sink 那样报
`use of unallocated def`），但 regs 106/112/118 不变、产物仅 −128B。
**digit-table 半_pass 源码改写也已试并回退**：把 `q4k_ffn_an_body` 的
`ev[8]/od[8]` 拆成两趟（b0 只用 v[0..3]、b1 只用 v[4..7]，分别写 `BT[...].x/.y`），
语义完全等价、**kudacc 支持 shared uint2 的分量写**、SASS 确实改变，
但 **regs 仍 94/106、STS 条数仍 28**——编译器把两趟的 load 重新一起提前发射，
活跃集没压缩。故源码层拆趟无效，须在后端调度/分配层做。
另测得融合核寄存器：q4k_ffn_an 94 vs nvcc 58、q4k_gemv3r_rope 114 vs 64、
q4q6k_gemv3r_rope 118 vs 78、q6k_gemv3r 128 vs 74；**q4k_ffn_an 距 3 blocks
门槛（≤78）只差 16**，是最接近的核。
**剩余工作的明确边界**：后端分配器注释即写明 "Linear scan **without spilling**"，
且 `nv_sass.h` 只在注释里提到 LDL/STL、**并无 `nv_ldl`/`nv_stl` 编码器**。
因此占用率受限核的标准解法（寄存器溢出到 local/shared）在本后端**尚不存在**，
需要新增 LDL/STL 位域编码 + 溢出槽分配 + 分配器与发射层改造，属跨会话工程。
源码层拆趟已证无效（编译器会重新一起提前发射），故**必须在后端调度/分配层做**。

**P5 整数 SSBO 原子操作已落地并真机逐位验收（2026-12-15）**。此前 ATOMG 发射但板端
写不落地，被登记为 `decline:atomics`。查语料的 `ref/sass-spec/sm_87_instructions.txt`
的 ENCODING 段发现 `nv_sass.c nv_atomg` 有**三处位域错值**：① opcode 写 0x9A8，
规范 `ATOMG = 0b1110101000` 应为 **0x3A8**；② 把 .E 写进 [76:77]，而 **[73:77] 是 sz
字段**（U32=0），.E 只在 bit72；③ 把 addr64 写进 bit91，而 **bit91 属 opcode 最高位**，
且 `ISRC_A_SIZE = 32+(e==E)*32` 说明 .E 已隐含 64 位地址、无单独 addr64 位。
`mem=7` 原本正确（`TABLES_mem_0(STRONG=2,GPU=4,private=0) → 7`），故此前"须改用 nvcc 的
RED 形式"的猜测不成立——病根就是编码错。修正后移除 codegen 的
`DECLINE("backend atomic encoding unvalidated (atomics)")`，两份核名单的 atomic_hist
改 emit（失败关闭门控先正确报 `ledger stale`，同步后通过），test_coverage.sh 对应断言
改为断言发射。**真机 `atomic_hist OK (bit-exact)`**（A 侧须用同源重编的 nvcc 参考，
旧 ops_nvdef 不含该核会 SKIP），全套仍 85 OK/6 已知 divergent/8 SKIP，
宿主 32/32、NV 56 核 / QC 57 核结构校验通过。
**把同源重编的参考档覆盖到 ops_nvdef.cubin 后重跑全量：86 OK / 6 已知 divergent /
7 SKIP**（atomic_hist 由 SKIP 转 OK），llm 19.04 / 19.57 tok/s 不变，
q4k_gemvr/q4k_gemv3r/q6k_gemvr 的 SASS 与改动前逐字节相同。这是本会话交付档的
最终验收读数（产物 md5 `248e80ef01cf11f66dc6badbd406b0f2`、3507736 B）。

**重大归因更正（2026-12-15 实测）：occupancy 的约束是 shared memory，不是寄存器。**
verify_multi 读交付档 cubin：q4k_gemvr gprs=112 / **shared=35072 B**、
q6k_gemvr gprs=128 / **shared=41480 B**、q4q6k_gemv3r_rope gprs=128 / shared=27912 B、
q4k_ffn_an gprs=104 / shared=16960 B。GA10B 每 SM shared 上限 48 KB（49152 B），
故 q4k_gemvr 49152/35072=1.4 → **只能 1 block/SM**，q6k_gemvr 与 q4q6k_gemv3r_rope 同样 1，
q4k_ffn_an 2.9 → 2；而寄存器侧 112×256=28672 本可容 2 blocks——**shared 先于寄存器成为约束**。
⇒ 把 max_reg 降到 78 甚至 64 都不会增加 blocks/SM。**这解释了本会话全部减寄存器／减指令／
改加载宽度／改展开因子实验为何吞吐一律中性**：它们都没触碰真正的约束。也解释了 block 改 192
反而退化 26%（寄存器虽够 3 blocks，shared 仍只容 1，且 192 非 2 的幂使工作划分不均）。
**正确方向是减 shared**：q4k_gemvr 要容 2 blocks 需 ≤24576（须 −10496 B），大头是
`XN[KMAX]`、`BT[KMAX/256*4*32]`、`X/M`、`XS`、`red`；可按 super-block 分段复用而非一次驻留整个
KMAX。**须先量 nvcc 侧 shared 是否更小**：同源同数组，若相同则 shared 不是 kudacc 与 nvcc
差距的来源，须另找。另注意 `bin/ops-check/` 会被 `make check-ops`（默认档）覆盖，读交付档
shared/gprs 前须先用 `mk.sh <tag> KUDACC_TENSOR=1 KUDACC_DIV_SHFL=1` 重建。

**最终归因（两次更正后）：occupancy 两侧相同，差距在每 warp 的指令级效率/MLP。**
用 `cuobjdump -res-usage` 读 nvcc 同源参考：**q4k_gemvr nvcc REG:60 SHARED:35072，
kudacc gprs=112 shared=35072 —— shared 逐字节相同**；q4k_ffn_an 亦同
（nvcc REG:60 SHARED:16960 / kudacc 104 / 16960）。48 KB/SM 下 35072 → **两侧都只能
1 block/SM**（256 线程 = 8 warps/SM）。nvcc 寄存器虽可容 4 blocks，同样被 shared 卡在 1。
⇒ **占用率相等，不是差距来源**。此前两条判断先后作废：减寄存器跨门槛无效（shared 先卡住）；
减 shared 也不解释差距（nvcc 完全相同，两侧同等受益）。
**真正差距在每 warp 效率**：同为 8 warps/SM，nvcc 73 vs kudacc 19 tok/s；静态指令
1256 vs 2647，**maxLDGrun 16 vs 1**。只有 8 warps/SM 时延迟隐藏极差，warp 内 MLP 至关重要；
本会话把 maxLDGrun 提到 2~3 仍中性，因距 16 差一个量级。
**下一步明确**：做真正的列表调度器把 maxLDGrun 提到 ~12-16，而非冒泡。障碍已定位：
后端部分构造的发射顺序≠NIR 链表顺序；只冒泡 LDG 安全但被地址 RAW 挡住，提升地址链又因
隐式操作数（地址高半/谓词/read-modify-write）未建模而 trap；每写屏障未决须 ≤~15（SB_BATCH=12）。
须先补全隐式操作数模型，再在发射层调度。

**提 MLP 的机制链条（本轮逐层定位，全部试过并回退）**：① SASS 里 LDG.U8 交替写
R45/R46，**load 目的寄存器被复用**，后一条与前一条的消费者构成 WAR/WAW 而串行；
② 只在分配器里禁止 load 之间复用寄存器**产物 md5 不变**——load 结果被立即消费、
活跃区间极短不重叠，`active[]` 里不会同时出现两个 load，禁止集为空；
③ 把 load 区间 end+=24 后寄存器才真分离（106→110）但 maxLDGrun 仍 2；对所有值
end+=8 后 regs 118、maxLDGrun 3，load 目的确已互不相同；④ **仍不成串的真因**是
load 目的寄存器同时被**串行 FFMA 累加链**当源读（`FFMA R38,R59,R64,R20` 读 R20，
R20 又是某条 load 的目的），WAR 把 load 钉在累加链之后。
**列表调度器 sched_list**（nv_asm_finish 后、sched_scoreboards 前；完整读集含守卫谓词
[12:15]、ISETP/FSETP 的 low_cmp[68:71] 与 accum[87:90]、SEL 选择子[87:90]，谓词 +256
独立编号；写集含宽度与谓词 dst[81:84]；多前驱真 indegree；优先级 feed 链 ALU>load>其它，
未决 load≥12 降级）区域可达 212 指令/40 load，但只移动 34~56 条、maxLDGrun 仅 2~3；
**叠加延长活跃区间后上板即 trap**（71 OK/6 FAIL/22 SKIP、trapped addr=80000000、
llm 17.95）。整段已回退，产物恢复 `248e80ef`。
实现坑：backward 传播 feed 前必须先填 lastw[]；单前驱近似不安全，须真 indegree。
**历史旁证**：portable 档曾把 maxLDGrun 提到 9，端到端 3.60 vs 基线 3.67 中性偏负，
故即便做成 16 也未必有收益；投入前应先做一个能单独验证 MLP→吞吐的最小隔离核。

**板端模型与 harness 陷阱**：`/nvme/models` 现只有 `gemma-4-E4B-it-Q4_K_M.gguf`、
`llama.gguf`(807694368)、`qwen.gguf`；`Llama-3.2-1B-Instruct-Q4_K_M.gguf` 已不在板上，
`llm_full_benchmark.sh` 原硬编码该路径会让 llm 立刻 `cannot parse GGUF` 退出。
**`llama.gguf` 就是 Llama-3.2-1B**；11 vs 21/26 prompt tok 的差别来自 prompt 文本，
不是模型不同。该 harness 的失败标记列表原先缺 `cannot parse GGUF`，程序早已退出
却空转到超时——等待条件必须同时含成功与终态失败标记，已补齐。

### 8.19 地址算术与访存宽度优化（2026-12-15，逐项板上实测）

同一功耗周期内 A/B，参考基线 `ops_grp4`（md5 `dd764891`，repeat 19.84 / counting 19.99 /
long 16.98，prefill 865/774 ms）。每一项都跑完整 96 例对拍，全部维持
**86 OK / 6 已知发散 / 7 SKIP**，宿主 32/32。

| 改动 | 产物 md5 | repeat | counting | long | prefill(repeat/counting) |
|---|---|---|---|---|---|
| 基线 grp4 | dd764891 | 19.84 | 19.99 | 16.98 | 865 / 774 |
| 共享常量地址折叠 + BAR stall 修正 | b0594f8d | 19.84 | 20.46 | 17.09 | 863 / 767 |
| 谓词缓存 + inot(cmp) 反折 | 285703d5 | 20.16 | 20.57 | 17.28 | 862 / 765 |
| 常量穿透缩放 (x+C)*K | f8ba2698 | 21.31 | 21.84 | 18.43 | 840 / 741 |
| 剥离后死地址加法消除 | b3c17bc6 | 22.08 | 22.53 | 19.15 | 826 / 732 |
| abs/neg 折进 FMNMX/FSETP | 082476ef | 22.09 | 22.58 | — | 826 / 728 |
| shared 向量化 STS.64/LDS.64 | 1b2b660b | **22.25** | **22.87** | **19.32** | **816 / 720** |

累计 decode **+12.1% / +14.4%**，prefill **−5.8%**。

**真正起作用的是地址依赖链，不是指令条数。** `q4k_gemvr` 执行路径（对齐守卫分支之后）
从 1419 条降到 1105 条，nvcc 同源同宏为 820 条。逐条统计显示两边**搬运字节数完全相同**
（296 B/lane），差别只在指令条数与依赖深度：

- 优化前每个元素要 5 条指令才能发一次 LDG：`IADD3 idx+k` → `IMAD *4` →
  `IMAD.WIDE 基址` → `IADD3 高位` → `LDG`。常量被压在乘法下面，
  `peel_const_offset` 只剥顶层 iadd，看不见它。
- 把 `(x+C)*K` 改写成 `x*K + C*K`（32 位回绕，恒等）后常量浮到顶层，
  一整段连续元素共用一个 64 位基址对 + LDG 立即数，5 条变 1 条。这是单项最大增益（+5.7%）。
- 剥离后原来的 iadd 在 NIR 里仍活着（剥离发生在发射期，DCE 看不到），
  需要按"全部消费者都是被剥离的 load_ssbo"判定死定义并跳过发射，再省 3.6%。
- 相比之下 abs 折叠减了 944 条指令却几乎不动吞吐——FMNMX 链是并行的，不在关键路径上。

**顺带修掉一个既有竞态**：`nv_bar` 原先强制 `delay=1`，nvcc 是 6（其余位逐位相同）。
屏障后第一条指令几乎立刻发射，此前只是靠后面顺带的 ALU 补了延迟。删指令优化把这层
偶然掩护去掉后，rmsnorm/layernorm/softmax/rms_add 立刻部分错值（byte 512、8320），
而 GEMV 类全过——归约核集体挂而其他核全过是该缺陷的签名。已改为 6。

**共享地址编码**：LDS/STS 的 bit78 是"地址寄存器存在且按 4 缩放"。常量地址必须
`RZ + 字节立即数`（字段 [40:64]）且 bit78=0，与 nvcc 逐位一致；沿用 bit78=1 会读错地址。
另外 nvcc 相邻常量访问会合并成 .64（mt=5），不要误读成"常量形式必须 mt=5"。

**仍未关闭的差距**：执行路径 1105 vs 820，剩余超额集中在整数算术
（IADD3 158 vs 50、LOP3 199 vs 119、SHF 116 vs 55）与 MOV/SEL（45/42 vs 2/2）。
50 条标量 LDG 无法合并成 .128：源地址是 `t3 & ~3`，只有 4 字节对齐，
不满足 16 字节合并前提，属源语义限制而非编码器缺陷。

### 8.20 stall 按指令类拆分：本轮最大单项增益（2026-12-15 实测）

执行路径指令数降到 1105 vs nvcc 820（1.35 倍）后吞吐仍差 3.3 倍，差额几乎全在
**每条指令的固定 stall**。根因不是"保守"，而是 `ct_alu` 与 `ct_pred` 都走同一个
`ct_make`，而 `ct_make` 忽略传入的 delay 一律写死 15——**普通 ALU 一直在付谓词的
13 拍延迟**。

按类拆开并逐类下探（每档整机复位后跑完整 96 例对拍）：

| ALU stall | 谓词 stall | 对拍结果 |
|---|---|---|
| 15 | 15 | 86 OK / 6 已知发散 / 7 SKIP（原基线） |
| 8 | 15 | 86 / 6 / 7 |
| 6 | 15 | 86 / 6 / 7 |
| 6 | 13 | **86 / 6 / 7（定档）** |
| 5 | 15 | 40 OK / 52 FAIL（数值错） |
| 4 | 15 | 0 OK / 99 SKIP，`CONTEXT_IS_DESTROYED(709)` |
| 8 或 12 | 同 ALU | 20 OK / 8 FAIL / 71 SKIP |

**6 是所有 ALU 的硬地板**，不是乘法流水独有：按 opcode 拆分（简单 ALU 4 / 乘法 6，
或 5 / 6）同样失败。谓词 13 安全。

定档产物 `065497a65146147936a473d471da8cf8`：

| 用例 | grp4 基线 | §8.19 末 | 本档 | 相对基线 |
|---|---|---|---|---|
| repeat | 19.84 | 22.25 | **29.11** | +46.7% |
| counting | 19.99 | 22.87 | **29.70** | +48.6% |
| long | 16.98 | 19.32 | **25.46** | +49.9% |
| prefill(repeat) | 865 ms | 816 ms | **586 ms** | −32.3% |
| prefill(counting) | 774 ms | 720 ms | **536 ms** | −30.7% |

另外两项已测并否定：`ct_mem` 的 delay 6→3 对拍干净但吞吐完全不动（29.12/29.70，
访存是延迟受限不是发射受限）；只把 IADD3/LOP3 降到 4、其余保持 6 直接毁上下文——
6 确实是所有 ALU 的通用地板，不存在"某几类可以更低"的空间。

**"汇编后按到消费者距离重算 delay"的后处理 pass 已被逐档证伪**，不要再走这条路：
仅 RAW 崩上下文；补 WAR（含谓词）后 latency 8/9 得 34 OK、12/13 得 56 OK，随 margin
单调趋近 15 时的 86 OK；把访存读者保持 15、加 B0 地址握手、加 yld=1、谓词危险单独给 13，
四种组合在 latency 4/5 下全部崩上下文；改用本节实测的 6/13 仍只有 32 OK。
说明缺的是危险类，不是余量。

过程中确认的建模要点：NOP 是 IMMA 结果延迟的填充（8×delay=15），retime 它会立刻毁掉
张量核；IMMA 的 C 累加器在 bits[64:72]，不在常规三个 ALU 源槽 [24:48]；`ct_mem` 用
`rd_bar=B0` 标记 LSU 已取地址，但没有任何指令等 B0，单独补该等待在 delay=15 下安全
（86/6/7）却不使短 stall 变正确。nvcc 的距离表（距离 1 给 4、乘法 5、距离≥4 给 1、
谓词 13）只适用于 nvcc 自己的发射方式，不能直接搬到 kudacc。

### 8.21 递归剥离常量与 IMMA 填充收敛；瓶颈已转向访存并行（2026-12-15）

在 §8.20 定档（ALU 6 / 谓词 13）之上再落两项，均维持 86 OK / 6 已知发散 / 7 SKIP：

- **`peel_const_offset` 改为累积穿透嵌套 iadd**。原先只剥一层，导致同一组 4 个连续
  元素里第 0 个剥到 `base`、第 1~3 个剥到 `base+0x60`，两个不同的基址对 ⇒ 无法合并。
  累积后整组共用一个基址对，`merge_word_loads` 得以合成宽载：
  q4k_gemvr 执行路径 LDG **56→32 条，其中 LDG.128 14 条**（nvcc 为 36 条 / 10 条 .128），
  搬运字节数仍是 296 B/lane 不变。
- **IMMA 结果填充 8→5 条 NOP**（每条 delay=15，即 120→75 周期）。5 是此前实测的安全下限
  （4 会大面积错值）。

定档产物 `02e8d3cda593f1034c29196303e0dbf1`：repeat **29.30**、counting **29.91**、
long **25.64** tok/s，prefill **576 / 529 / 528 ms**。相对本轮起点 grp4
（19.84 / 19.99 / 16.98，prefill 865 / 774）为 **+47.7% / +49.6% / +51.0%**，prefill −33%。

**瓶颈已经从 stall 转到访存并行度（MLP）**，证据：
- 把 stall 再往下压反而更慢：二值独立 relaxation 中性（29.15/29.74），
  按距离缩放略降（28.83/29.40）。两者对拍都全清，说明不是正确性余量问题。
- 加宽访存（LDG.128 14 条）与减少 unroll（aggressive 64→16，少 12268 条指令）
  都只有 ≤0.4% 的变化。
- **寄存器占用是 nvcc 的近 2 倍**：板端 MAP 日志 q4k_gemvr `regs=112` vs nvcc `60`，
  q6k_gemvr `128`（正好是 512 线程/块的 65536/512 上限）vs nvcc `76`。
- 热循环里 kudacc 一次在飞约 6 条 load，nvcc 单条最长连续 LDG 串达 **16**。
  寄存器吃紧使编译器无法把更多 load 提前发射。

下一步应打**寄存器压力**（分配器合并/重算）与**load 提前发射**，而不是继续压 stall
或加宽访存。另注：引擎当前 `grid=8 block=512`，8 个 SM 各 1 块 = 16 warp/SM，
warp 占用受 grid 规模限制，也是 MLP 的上限之一。

**两条提高访存并行的尝试已实测否定（均对拍全清，但吞吐下降）**：

- **NIR 层把 load 上提过独立 ALU**：完全无效，产物结构一字不变。原因是每条 load 的地址
  运算（`IADD3`/`LOP3`/`IMAD.WIDE`/`IADD3` 高位）就紧贴在它前面，上提第一步就撞上
  "改写地址操作数"冲突。要真正上提必须连地址链一起搬，那是完整列表调度器。
- **把 B5 等待从"访存后的第一条 ALU"推迟到真正读结果的指令**（发射器目前让任何后续 ALU
  都等，哪怕它只是在算下一组地址）：对拍 86/6/7 全清，但 repeat 从 29.30 掉到 **27.90**，
  counting 29.91→29.84。

连同前面的"stall 再压低反而更慢"，三次提高并行度的尝试都让吞吐略降。说明当前节奏
已接近该核结构的局部最优，**继续加并行不是方向**；要突破得改核的几何/寄存器结构
（regs 112 vs nvcc 60、grid=8 block=512 的 16 warp/SM 上限），而不是调度。

### 8.22 占用率真瓶颈：warp/SM 被 IMMA m16 与 N 锁死（2026-12-15 实测）

§8.21 把下一步指向"寄存器压力"，本节用实测**推翻**该方向，并给出真正的约束。

**寄存器不改占用率。** q4k_gemvr block=512、shared=35072 B（BT[SEG*4*32] uint2=32768 为主）。
每 SM 65536 GPR / 49152 B shared：

| 约束 | kudacc regs=128 | nvcc regs=60 |
|---|---|---|
| 按 GPR | 1 block/SM | 2 block/SM |
| 按 shared（两侧同为 35072） | **1 block/SM** | **1 block/SM** |
| 取 min | 1 block/SM = 16 warp | 1 block/SM = 16 warp |

nvcc 的 60 寄存器在 GPR 维度确实允许 2 block，但 shared 仍卡到 1，**所以寄存器差异不改占用**。

**降 shared 也无效。** SEG 32→16 是纯 tiling 参数（rope 变体早已用 16），shared 降到 17536 B、
按 shared 可容 2 block/SM，但吞吐不动（29.22/29.84 vs 29.30/29.92）。原因是 warp 总数固定：
`warps = N/rpw`，N=2048、rpw=16 ⇒ 128 warp ⇒ block=512 ⇒ **grid=8**，8 个 SM 各 1 block，
没有第二个 block 去填新腾出的 shared。另注：SEG=16 用于 q6k 会让 `q6k_down` MISMATCH，q4k 安全。

**板端 launch 几何实测**（decode，非 prof）：

| 核 | grid | block | shared | 调用次数 |
|---|---|---|---|---|
| q4k_gemvr | **8** | 512 | 35072 | 25 |
| q4k_ffn_an | **8** | 512 | 16960 | 16 |
| q6k_gemvr | **8** | 512 | 41480 | 8 |
| q4q6k_gemv3r_rope_an | 24 | 256 | 27368 | 7 |
| attention_decode_gqa2 | 32 | 256 | 22848 | 24 |

三类 GEMV 全是 1 block/SM，而 attention 与融合核已到 3~4 block/SM。

**改分块不能提 warp/SM**：rpw=16 由 IMMA `m16n8k64` 的 M=16 行形状锁定；改 block 大小只改变
"每 block warp 数 × grid"的分配，总 warp 与 warp/SM 不变（block=256 时 grid=16，但 shared 仍只容
1 block/SM ⇒ 反而掉到 8 warp/SM）。

**寄存器峰值成分**（临时诊断，已移除）：峰值 111 活跃分量 = 19 phi + 16 load + 65 other
（含 37 iadd），位于累积循环**单次** b 迭代的 `T4_PAIR(0..3)` 四对 IMMA，**不是循环展开**——
把 runtime-bound 循环标 `dont_unroll` 对峰值零影响，b 循环本就是 rolled。

**唯一剩下的方向是 split-K**：把 K 维切给更多 block 以提高 warp/SM。但 opseq 判据是
**严格 memcmp**（`if (diffbad) bad = 1;`，`diff_stats` 只是诊断打印），任何改变求和结合顺序的
K 切分都会让现有 q4k_gemvr 用例失败。因此必须**新增独立核名**（如 `q4k_gemvr_sk`）+ 带容差的
宿主参考用例 + 名单三态登记，保留原核逐位不变。down-proj（N=2048、K 最大）是首选目标：
grid 最小而每 warp 工作量最大。

### 8.23 split-K 实测：warp 翻倍反而更慢，occupancy 不是瓶颈（2026-12-15）

§8.22 把 split-K 列为唯一剩余方向。本节把它实现并实测，**结果为负，已完整回退**。

实现：`t4_run` 加 `SPLITK` 模板参数与 `part/rowblocks/nsplit` 形参（kfe **不支持函数默认
参数**，必须显式传；模板第三参数可用）。`blockIdx.x` 高位编码 K-slice、低位是 row block，
因此 `nw` 必须按 `rowblocks` 而非 `gridDim.x` 计算，否则行跨步会跳行。新增
`q4k_gemvr_sk`（SEG=16）与 `q4k_sk_reduce`（定序求和，结果可复现），引擎加 `LLM_SK_SPLITS`
与可增长 partials 缓冲，两个新核登记进 tensor 名单（覆盖门 fail-closed，未登记直接拒编）。

板端 QMD 确认几何**真的变了**：`q4k_gemvr_sk shared=17536 block=512 grid=16`
⇒ 2 block/SM、**32 warp/SM，是基线 16 的两倍**。

| 配置 | decode | prefill |
|---|---|---|
| 基线（单 slice，16 warp/SM） | **29.30** | **576 ms** |
| split-K nsplit=2（32 warp/SM） | 28.30 | 606 ms |
| split-K nsplit=4 | 27.75 | 707 ms |

**warp 翻倍反而更慢**：多出的 reduce launch 与 partials 读写开销超过占用收益。
所以 occupancy 不是限制因素，§8.22 的方向判断也被推翻。

至此七个方向全部实测排除：寄存器、shared、stall 参数、unroll、访存宽度、load 调度、occupancy。

**剩余差距的归因**：kudacc 与 nvcc 约 2.5 倍的差距对应 nvcc 平均 stall ~1.5-3 而 kudacc
必须 6（5 数值错、4 毁上下文）。要再降 stall 必须**先缩短依赖链**——峰值处那 37 条同时
存活的地址 `iadd` 构成的长链——而不是调调度参数或提占用。

**工程陷阱**：板端 EwokOS shell **不支持 `VAR=val cmd` 前缀**（会把整串当未知命令回显），
必须先单独发 `export VAR=val` 再发命令。

### 8.24 当前 profile 与一个被同步开销伪造的瓶颈（2026-12-15）

在定档产物上跑通了完整 `--prof` 汇总（11 prompt + 3 gen，`--prompt Count --tokens 3`）：

| 类别 | calls | ms | 占比 | us/call | GB/s |
|---|---|---|---|---|---|
| gemv q4k | 336 | 212.5 | 33.6% | 632.53 | **10.59** |
| emb row | 13 | 137.5 | 21.7% | 10573.98 | — |
| attention | 208 | 102.9 | 16.2% | 494.65 | — |
| rmsnorm | 189 | 73.8 | 11.6% | 390.29 | — |
| gemv q6k | 80 | 52.3 | 8.3% | 654.18 | **11.18** |
| lm_head | 3 | 22.8 | 3.6% | 7606.21 | **28.33** |
| rope | 56 | 17.4 | 2.8% | 311.01 | — |
| add/mul/silu | 80 | 13.7 | 2.2% | 171.20 | — |

**`emb row` 的 21.7% 是假象。** `--prof` 逐 launch 插 `kuStreamSynchronize`，小核的
us/call 被同步开销放大。QMD 显示它 `grid=1 block=64`，`q6k_rowr` 源码确实串行
（一线程解一个 256 元素超块，K=2048 只用 8 线程）。据此实现 lane 并行版
`q6k_rowr_p`（每超块一个 warp，`(K/256)*32` 线程），**输出与基线逐字符相同**（正确），
但吞吐 **29.36 / 29.95 vs 基线 29.28 / 29.91——中性**，prefill 同样中性。已回退。

非 prof 运行时 launch 是流水线化的，小核真实代价被掩盖；prof 把它放大到 10 ms 级。
**判据：用 prof 选目标必须看 GB/s 与"调用次数 × 理论工作量"是否自洽，或直接用非 prof
端到端 A/B 验证。** 有带宽数字的大核（q4k 10.59、q6k 11.18、lm_head 28.33 GB/s）才是
可信目标；纯 us/call 的小核占比不可信。

harness 注意：prof 用例的 prompt 不要用需转义引号的多词串（板端 shell 会把整串当未知
命令回显），用单词 prompt；tokens 取 3 左右才能在窗口内跑到结尾的 profile 汇总。

### 8.25 split-K 的带宽实测：warp 数不是限制因素（2026-12-15 决定性测量）

§8.23 只比了端到端吞吐，无法区分"GEMV 变快但被 reduce 吃掉"与"GEMV 本来就没变快"。
本轮重建 split-K 产物（md5 `364701cf`，与上次逐字节相同）并直接跑 `--prof` 比带宽：

| 档 | gemv q4k calls | ms | GB/s |
|---|---|---|---|
| 基线（128 warp，16/SM） | 336 | 212.5 | **10.59** |
| split-K nsplit=2（256 warp，32/SM） | 408 | 284.7 | **7.91** |

**⚠️ 本节结论已于同日晚些时候被推翻，见 §8.26。** 当时误以为 split-K 把驻留 warp 翻倍；
实际 `q4k_gemvr_sk regs=112`，512×112=57344 ⇒ **按 GPR 仍只能 1 block/SM**，
SEG=16 腾出的 shared 空间没有寄存器配合，驻留仍是 16 warp/SM。grid=16 只是 2 波。
所以下表的带宽下降是"同样驻留 warp、每 warp 工作量减半、多了 reduce 与波次开销"，
**不能推出"warp 数不是限制因素"**。

**驻留 warp 翻倍，带宽反而从 10.59 掉到 7.91 GB/s。** 所以不是"reduce 吃掉了收益"，
GEMV 本身更慢了。（408 = 336 + 72 次 reduce，同记在 gemv q4k 类别里。）

另一侧对照：`KUDA_GEMV_WARPS=64`（warp 减半）→ **20.23 tok/s**，比基线 29.30 低 31%。
两侧都更差 ⇒ 当前 128 warp 是局部最优，**warp 数/占用率不是限制因素**。

对更多 block 反而更慢的解释：split-K 让两个 block 读同一批行的不同 K 半段，把原本每
block 一条长顺序流拆成两条交错流，DRAM page 局部性变差。这与 lm_head 用同一个核却拿到
28.33 GB/s 一致——它每 warp grid-stride 走 16 个行组，长时间保持顺序流。

**下一步方向改为访存顺序/DRAM 页局部性**（例如让一个 block 的多个 warp 协作同一行组、
按超块切分并用 shared 归约，使并发地址相差 2304 B 而非 73728 B），而不是继续加 warp。
本轮 split-K 已再次完整回退，产物回到 `be139539`。

### 8.26 更正：占用率由寄存器决定，warps/SM ≈ 2048/regs（2026-12-15）

**§8.23/§8.25 的"warp 数不是瓶颈"结论作废。** 板端 MAP 日志：`q4k_gemvr_sk regs=112`。
512 线程 × 112 = 57344，65536/57344 = 1 ⇒ **按 GPR 只能 1 block/SM**，SEG=16 把 shared
降到 17536（按 shared 可容 2）也没用。split-K 从未提高驻留 warp。

**占用率的真正公式**：warps/SM ≈ 65536/(regs × 32) = **2048/regs**（再取 block 粒度与
shared 的较小者）。regs 112 → 18（实际 16）；regs 64 → 32。**寄存器就是占用率杠杆**，
shared 只是必须同时满足的第二个条件。

**带宽确实随 warp 数强相关**（同一 prof 口径）：

| 核 | warp 数 | GB/s |
|---|---|---|
| decode gemv q4k | 128 | **10.59** |
| decode gemv q4k（cap 64） | 64 | **6.80** |
| lm_head（同一核） | 256 | **28.33** |
| lm_head（cap 64） | 64 | **14.57** |

两者都随 warp 减半而近似减半。同为 64 warp 时 lm_head 14.57 vs decode 6.80（2.1×），
说明 lm_head 每 warp 效率也更高（grid-stride 约 16 个行组，维持长顺序流）。

**明确的量化目标**：block=512 要拿 2 block/SM（32 warp/SM）需 **regs ≤ 64 且 shared ≤ 24576**；
block=256 要拿 3 block/SM（24 warp/SM）需 **regs ≤ 85 且 shared ≤ 16384**（SEG=14 约 15344 ✓）。
SEG=16 已给出 shared 17536，**唯一卡点是 regs 112**。nvcc regs 60 但 shared 35072，
所以它当前也只 1 block/SM——两侧占用相同，差距在每 warp 效率；kudacc 若压到 ≤64 配 SEG=16
即可在占用率上超过 nvcc。

**已试无效的降寄存器手段**：把 T4_PAIR 的 `ah[4]` 掩码推到第一个 IMMA 之后（避免 al/ah
两个四寄存器窗口同时存活）——对拍 86/6/7 全清、指令数不变、**regs 仍 112**。峰值不是
al/ah 重叠决定的，而是 **19 个循环携带 phi + 37 个同时存活的地址 iadd**（嵌套循环的归纳
变量与不变基址）。要压到 ≤85 需要**重物化**这些廉价地址而不是保留在寄存器里，
该路线此前因后端约束失败过。

**降 regs 的重物化路线已试两版，均失败并回退（2026-12-15）**：

- 第一版用后端现有的 4 条 per-instruction scratch 池（R0..R3）承载重算结果：
  `get_opnd` 里操作数读取本身已占 temp，再叠一层重物化即报
  `backend: out of scratch registers`。这就是已记录的"每指令 scratch 上限四条"约束。
- 第二版改为**在已分配 def 之上单独预留 1 条 remat 专用寄存器**，并在标记时禁止
  "操作数也是 remat"，把嵌套深度钉为 1。能编译，但**对拍 33 OK / 59 FAIL（数值错）**，
  且 **regs 仍 112、指令数反增约 1520 条**。原因：单 use + 含常量的 def 大多不是峰值
  贡献者（峰值由 19 个循环携带 phi 与 37 个地址 iadd 构成，那些 iadd 的操作数并非常量
  或 use 数 >1），所以压不动峰值；而在使用处重算又改变了发射顺序与 scratch 复用。

**结论：降 regs 需要真正的活跃区间切分/溢出（LDL/STL，后端目前无编码器），或改核算法
减少同时存活的地址与归纳变量，不是发射期重物化能解决的。**

### 8.27 峰值成分精确定位与两条新否定（2026-12-15）

用临时诊断（已移除）拿到 q4k_gemvr 峰值处的**逐 def 成分与定义块**：
峰值 111 活跃分量，**其中 65 个定义在峰值所在的同一块（blk 126）**；
按 op：iadd 37、phi 19、load_ssbo 16、ishr 6、imul 5、b32csel 4、imma8 4、其余零散。
那 37 个 iadd **以 4 个一组出现**（def 6232/6234/6236/6238，6248/…），正是四个
`T4_PAIR` 展开各自的地址；它们的定义序号远早于峰值位置，说明**四对地址被一起提前算出**，
而载荷在其后。

据此试了两条，均否定并回退：

1. **"常量 bank 读是变延迟、抬高了 stall 地板"假说**：`encode_alu` 的 form 3/5 是 cb 源
   （含 `MOV Rd,c[0x0][..]`）。把这些抬到 13 后，ALU 4 仍在 `argmax_f32` 挂
   （`sem timeout want=2 got=1`），ALU 5 仍 33 OK/59 FAIL；再加"乘法 6"的三档 profile
   同样挂。**cb 不是 6 拍地板的来源**，ALU 6 是硬地板（已 8 种变体确认）。
2. **把四个 T4_PAIR 展开改成 `for (p=0;p<4;p++)` 并在后端标记含 IMMA 的循环
   `dont_unroll`**（想让同时只有一对的地址/片段存活）：对拍 86/6/7 全清、
   指令数 **−3280**，但 **regs 反升 112→120**——变量 `p` 使 `t4_scale` 走运行时移位分支
   而非按常量抽取，新增活跃值。吞吐 29.17/29.79 vs 基线 29.29/29.91，略降。

**综合结论**：寄存器峰值对该核的这些变换都不敏感；stall、占用率、访存宽度/顺序、
重物化、展开/卷起各方向共约 15 次尝试全部无效或更差。要再上一个台阶需要
**不同的 decode 核结构**，或后端补上**活跃区间切分/溢出（LDL/STL）**这类基础设施。

### 8.28 portable 档复测与名单/qc 两处框架缺口（2026-12-15）

**portable 档在 stall 修好后复测**：`5.58 / 5.59 tok/s`（此前 4.76），prefill 3243/2764 ms。
仍比 tensor 档 29.3 低约 5 倍。portable 的 `q4k_gemv` regs=60、rpw=1，warp 数与占用率
都远高于 tensor（2048/regs ≈ 34 warp/SM 对 18），但标量反量化的指令量压过一切。
**"低寄存器高 warp 的 portable 结构"不是出路**——IMMA 结构是对的，其寄存器压力是代价。

**缺口一：名单按宏配置缺失。** `KUDACC_DIV_SHFL=1` 且 `KUDACC_TENSOR` 不开的组合
**此前根本编不出来**：失败关闭门报 `ledger stale: q4q6k_gemv3r emitted but registered
decline:warp_shuffle`。已用 `gen_ledger.py` 从 stage 证据生成 `ops_all.divshfl.kernels`
（69 核：59 emit / 6 diverge / 4 decline），并让 `build_kfatbin.sh` 按环境变量选名单。
四种组合中仍缺 "TENSOR=1 且 DIV_SHFL 不开"，现**显式报错并提示先生成**，不再静默套错名单。

生成名单的鸡生蛋解法：不带 `--expect` 跑会在合法 decline（attention_decode_gqa3
shared 68608 > 48KB）处失败，但 `-keep` 的证据已完整写出，可直接喂 gen_ledger.py。

**缺口二：qcom8gen3 编不了 tensor(IMMA) 配置。** `--target all` 跑交付 TU 时 ir3 前端在
`shared_size 35072` 的 q4k GEMV 上 abort（1169 行 MESA error）。**已确认是既有缺陷**：
移除新加的 fence.cu 后同样 abort。portable 配置在 qc 上能过。故 tensor 名单的 qc 列是
**未验证镜像**，header 已改写声明这点，不得当作证据；mk.sh 只构建 orin.nano 所以从未暴露。

**指令下沉两版：安全但不降 regs（2026-12-15）**。窄版（同块、单 use、只跨 ALU）与
放宽版（可跨纯载入 load_ssbo/load_shared/load_uniform）都让对拍保持 **87 OK / 6 / 7**，
但 q4k_gemvr **regs 仍 112**、指令数略增。峰值那 37 个地址 iadd 不满足"单 use 且可一路
跨到 user"，或峰值由**同时需要**而非提前计算决定。已回退。

**顺带定位一个编译时间陷阱（值得记住）**：在 NIR 块内边遍历边移动指令，
`nir_foreach_instr_safe` 会在**新位置再次遇到同一条指令并再移一次**，形成准二次行为——
单核编译从约 30 s 涨到 >10 min（99% CPU 持续，不是死锁）。移出 fixpoint 单独跑一次仍慢。
**必须先快照候选到数组再逐条处理**，每条最多移动一次；改完几秒编完。
此前记的"移动后全块重编号 O(n²)"主因其实是这个重复移动。
另注本 vendored NIR 没有 `nir_instr_block()`，用 `instr->block`。

### 8.29 溢出基础设施：LDL/STL 编码器落地（2026-12-15）

降 regs 的所有指令级路线都无效后，唯一剩下的是**活跃区间切分/溢出**，而它卡在"后端没有
本地内存编码器"。本轮把这块补齐。

**逼出 nvcc 参考**：普通压力 nvcc 会重排避开溢出；用 `-maxrregcount=24` 配 64 元素交叉
索引数组（`a[i]*a[(i*13+j*7)&63]` 双层 unroll）才真正溢出，得到 742 LDL / 372 STL。

**编码**（与 shared 绝对形式同形，无 .X4）：`STL` op12=`0x387`、`LDL` op12=`0x983`；
addr [24:32]、data [32:40]、字节立即数 [40:64]、mt [73:76]，另有 **cache policy
[84:87]：存 1、重载 3**（漏掉它 word2 就与 nvcc 不符）。已加 `nv_ldl`/`nv_stl` 与
`tests/host/test_ldl.c`（4 词逐位对齐，`make -f tests/host/Makefile.host ldl`）。

**基址**：nvcc prologue 为 `MOV R1, c[0x0][0x28]` 再加负偏置，即从窗口顶向下寻址。
**驱动侧本就齐备**：`CB0_STACK_PTR=0x28` 注释写明是 per-thread 栈顶，
`cb0[0x28/4]=align16(max(frame_size,min_stack))`。整条链路
`nir->scratch_size → meta.local_bytes → cubin fs[] → 驱动 frame_size → 本地分配` 已通。

**尚缺**：分配器超预算时给 def 分本地槽（def 处 STL、各 use 处 LDL）、设 scratch_size、
prologue 取 R1 并加 `-local_bytes`。注意 **R1 在 4 条 per-instruction scratch 池内**，
做持久基址必须移出该池。

**成本预期要实测**：参考里 LDL:STL ≈ 2:1（每个溢出值平均重载两次）。峰值 111 压到 64
需溢出约 47 个 ⇒ 热循环约 +94 条本地访存/迭代，很可能吃掉占用率收益。故溢出只应用于冷值。
本轮只落地编码器，产物逐字节不变（`e6cf4fcf`）。

### 8.30 调度差距的机制查明：相邻依赖对（2026-12-15）

**为什么 kudacc 必须 stall 6 而 nvcc 能 1-2**，本轮查清了机制。统计"生产者→消费者相邻"
（distance-1 依赖对）：

| 核 | kudacc | nvcc |
|---|---|---|
| argmax_f32 | 58 | 几乎没有（distance-1 生产者多是 BCLEAR/BRA/NOP/ISETP/FSETP） |
| q4k_gemvr 全核 | 838 | — |

**nvcc 交错独立指令把依赖对拉开**，所以只需 1-2 拍；kudacc 按源序发射，相邻依赖对必须付满
ALU 延迟。**不是硬件延迟不同，是调度不同。**

**据此实现块内 list scheduler（已回退）**：机械上成功——9946/9946 个 run 全部排完，
相邻依赖对 838→711（−15%）、argmax 58→46（−21%）。但板端对拍崩
（24 OK / 20 FAIL / 56 SKIP，上下文死）。

**根因**：每条指令的**控制位本身编码了原调度**（`wt_mask` 等哪个 scoreboard、
`wr_bar/rd_bar`、delay 都按原顺序算好）。重排而不重算控制位，等待就落在错位置。
**SASS 级重排必须配"重排后重新分配 scoreboard/延迟"的后处理**，这是下次的前置条件。

**已验证的索引安全边界**：只在极大可移动 run 内重排——run 内不含分支、
BSSY/BSYNC/BAR/BMOV/BCLEAR、被 branch patch 引用的指令、label 目标；长度不变，
故外部索引与 label 全部有效。

**依赖判据踩的四个坑**（都已修正，记下来避免重犯）：
1. 用"avail = ~run内所有写"做种子是错的——寄存器/谓词可能**既是 live-in 又在 run 内被重定义**。
2. 正确判据只针对**原序在前的 in-run 前驱**：RAW 与 WAR 都必须已排；live-in 无需等待。
3. WAR 不是"不能写任何未排指令要读的寄存器"——那会禁止生产者写给自己的消费者。
4. **贪心 bestscore 必须初始化 LONG_MIN**（不是 -1）：打分全为负，用 -1 会每轮只排出 index 0。
另：读槽要按 form 区分（form 1 才有 src1 寄存器；form 2/4/5 的 [32:40] 是立即数或 cb）。

**续：控制位重放 + LSU 间距，把对拍从 24 推到 48 OK（同日）**。按 §8.30 的前置条件补上
"重排后重放发射器 scoreboard 协议"，并逐步定位缺失危险，OK 数 **24 → 30 → 48**（满额 87）：

| 版本 | 对拍 |
|---|---|
| 只重排，不重算控制位 | 24 OK / 20 FAIL / 56 SKIP（上下文死） |
| + 按类重放控制位（run 入口 pending 由前一条 wr/rd==5 判定，出口修后继 wt） | 30 OK / 14 FAIL / 56 SKIP |
| + **LSU 异步取地址最小间距**（已排入 load 的地址寄存器 8 条内不得被写） | **48 OK / 43 FAIL / 9 SKIP** |
| + 出口 wt 修正扩展到所有类 | 无变化（不是残留原因） |

第三条是真实缺失危险：**LSU 取地址晚于指令发射且无人等该握手**，重排会把
"load → 地址寄存器重写"的间距压到不足，scratch 对被提前覆盖。加上间距约束后
大规模上下文死消失。

**残留 43 个数值错未定位**，下次从 48 OK 起步。候选：谓词与守卫消费者的时序、
MIO 变延迟 op 与 run 边界的交互、load 目的寄存器与写记分板顺序。全部已回退，
产物回到 `e6cf4fcf`。

**再续：两个假设被证伪，停在 48/87（同日）**。本轮又试两条，均**无变化**，记下来避免重试：
- "run 出口后继 wt 修正只覆盖 plain ALU、漏了 MIO 类" → 扩展到所有类，无变化。
- "pending 是笼统标志、被 run 内第一条 ALU 清掉，真正消费者漏等" → 改为**按寄存器追踪
  未决结果、把 B5 wait 放到真正读它的指令上**，含 load 与不含 load 两个变体都无变化。

**关键定位线索**：把 load 排除出可移动集合（只排 ALU/谓词）反而更差（30 OK / 56 SKIP），
失败集中在 **rmsnorm / layernorm / softmax 系列**（跨 warp 共享归约核，正是 BAR stall
不足的签名）。但逐条 diff rmsnorm 的 SASS：**BAR/STS/LDS/SHFL 区域完全相同**，只有几处
看起来无害的 ALU 互换。所以残留原因不在归约区本身。下一步应**按 run 起始索引二分禁用**，
定位到具体哪一次互换破坏了归约。

调度器代码已存 `/tmp/sched_fn.c`（含 no-load 开关），下次直接 splice，不必重写。
全部已回退，产物 `e6cf4fcf` 逐字节不变。

### 8.31 调度器落地：谓词触达距离，解码 +14%（2026-12-15）

**§8.30 的二分找到了残余根因，调度器现已随产品发布。** 收窄可移动 run 区间
（`HI` = 100 -> 200 -> 400 -> 300 -> 250 -> 225），把首个破坏性 run 锁定在 `[200,225)`。
对 rmsnorm 第 196-227 条指令与基线产品逐条比对，只有两处变化，其中决定性的一处是
**谓词生产者被移近了它的带守卫消费者**：

| | 219 | 220 | 221 | 222 | 223 | 224 |
|---|---|---|---|---|---|---|
| 基线 | `SEL R15` | **`ISETP.NE P6,R15,RZ`** | `IMAD R16` | `LOP3 R17` | `SHF R0` | `@P6 STS` |
| 调度后 | `IMAD R16` | `SEL R15` | `LOP3 R17` | **`ISETP.NE P6,R15,RZ`** | `SHF R0` | `@P6 STS` |

ISETP 到带守卫存储的间隔周期：基线 `13+6+6+6 = 31`，调度后 `13+6 = 19`。
**谓词要触达带守卫的消费者，需要的不只是它自身 13 周期的生产者 stall。** §8.2x 里统一测出的
`ct_pred = 13` 从未触发这一条，因为源码顺序下距离总是 >= 4。重排把它压到 2，跨 warp 归约
就在过期谓词下写了共享内存。

**修法**：禁止把读谓词 `p` 的指令放在 run 内 `p` 生产者之后 4 个槽位以内——与 LSU 地址取用
间隔约束同一形状的约束。

| 版本 | 对拍 | repeat | counting | long |
|---|---|---|---|---|
| 调度器之前的发布版（`e6cf4fcf`） | 87 OK / 6 FAIL / 7 SKIP | 29.33 | 29.92 | 25.64 |
| 仅加 LSU 间隔 | 48 OK / 43 FAIL / 9 SKIP | — | — | — |
| **再加谓词间隔（`e0177784`）** | **87 OK / 6 FAIL / 7 SKIP** | **33.49** | **34.13** | **28.83** |

**解码 +14.2% / +14.1% / +12.4%**，逐位对拍恢复。6 个 FAIL 恰好是既有失配集合
（`route_topk`、`idx_scores` 与四个融合 `*_rope_an` 变体）；7 个 SKIP 是缺参考档的用例。无回归。

现已在 `nv_backend.c` 中**无条件启用**（所有 `KUDACC_SCHED*` 环境开关删除）。回归证据：
`opseq` 87 OK、kuda 宿主 API 45 PASS / 0 FAIL、kcaps 契约 ALL PASSED、覆盖闸门 33/33，
另两个宏档也仍能构建且名单一致（portable `92abca8f`、divshfl `6c8fac25`）。

**现已测得三条延迟下限，互不可替代**：普通 ALU 6；谓词生产者 stall 13 **且到带守卫消费者
需 >= 4 槽位距离**；LSU 地址取用后 >= 8 槽位才允许改写其地址寄存器。SASS 重排必须同时满足
这三条，只满足生产者 stall 是不够的。

本轮累计解码收益：**19.84 -> 33.49 tok/s（+68.8%）**。100 tok/s 目标尚未达成，nvcc 参考为 72.72。

### 8.32 按需 stall：run 出口覆盖规则（2026-12-15）

重排生效后，每条 ALU 仍付统一 6 周期 stall。改为前向周期遍历——每条指令在
`max(前一条 + floor, 各生产者就绪时刻的最大值)` 发射，**由生产者**承担产生的间隔——
再得 **+2.7% / +2.6% / +3.5%**。

**使其正确的规则**：run 不是封闭世界。在 run 尾部写入、而在 run 之后（越过分支或屏障）
被消费的值，同样需要覆盖其延迟。缺这一条时，所试的每个 floor 都在
`q4q6k_gemv3r_rope_an` 挂死（`sem timeout want=20 got=19`）。因此出口 stall 必须取
`max(6, 各 live-out 结果的 就绪时刻 - T_last)`，上限 15。最后一条指令写谓词需 13，
倒数第二条需 7，故永不超 15。此前统一的 `ct_pred = 13` 一直在隐式覆盖这一点。

两个必须区分的模型细节：**`IMAD.WIDE` 高半就绪于 +13 而非 +6**；load 属变延迟，
其就绪时刻由记分板协议给出，不进周期模型。

**floor 扫描**（最小发射间距），每次都跑全量套件：

| floor | 对拍 | repeat |
|---|---|---|
| 4 | 87 OK / 6 FAIL / 7 SKIP | 34.00 |
| 2 | 87 OK / 6 FAIL / 7 SKIP | **34.38** |
| 1 | 87 OK / 6 FAIL / 7 SKIP | 34.34 |

**低于 2 即饱和**——残余 stall 是真实依赖延迟，不是统一值的浪费。同速下选 floor 2 而非 1，
因为 LSU（8 槽）与谓词（4 槽）约束是按*槽位*计的，floor 同时决定它们的周期含义：16 对 8。

| 产物 | repeat | counting | long |
|---|---|---|---|
| 本轮基线 | 19.84 | 19.99 | 16.98 |
| 仅调度器（`e0177784`） | 33.49 | 34.13 | 28.83 |
| **再加按需 stall（`fe29bb0f`）** | **34.38** | **35.03** | **29.83** |

累计 **+73% / +75% / +76%**。宿主套件 46 PASS + 185 PASS，对拍无变化。

### 8.33 load 的等待应落在消费者而非下一条指令（2026-12-15）

发射器把 B5 等待放在 load 之后恰好紧邻的那条指令上，于是每个 load 都与后继串行化，哪怕两者无关。
改为追踪"哪些寄存器还欠一个 load 结果"，把 `wt = 0x20` 放在**真正读它的第一条指令**上，
独立工作即可与访存延迟重叠。等 B5 会满足所有未决 load，故等待集合整体清空；非 load 的覆写
只清该寄存器。run 出口仍有未决集合时，仍照旧把等待压给后继。

此前曾把它当作*对拍*假设在 48 OK 状态下试过，结论"无变化"——那是对的，因为它不是对拍修复，
而是吞吐改动，需要先把对拍问题收口。

| 产物 | repeat | counting | long |
|---|---|---|---|
| 按需 stall（`fe29bb0f`） | 34.38 | 35.03 | 29.83 |
| **再加消费者定向 load 等待（`4c1c4a54`）** | **35.13** | — | **30.35** |

对拍 87 OK / 6 FAIL / 7 SKIP。本轮累计解码 **19.84 -> 35.13（+77%）**，long
**16.98 -> 30.35（+79%）**。nvcc 参考 72.72，差距现为 **2.07 倍**。

### 8.34 占用率硬墙与五条否定（2026-12-15）

**剩余差距在哪。** `llama.gguf` 为 807,694,368 B（770 MiB），故解码受访存带宽约束。
`--prof` 表给出决定性对照：**`gemv q4k` 只达 10.59 GB/s，而同进程同一内存上 `lm_head` 达
28.33 GB/s。** 硬件不是瓶颈，是 q4k GEMV 丢了约 2.7 倍。

**原因，以及为何是硬墙。** QMD 行显示 `q4k_gemvr shared=35072 block=512 grid=8`：
每 SM 一个 block、16 warp/SM。GA10B 每 SM 65536 个 GPR，故 **warp/SM <= 2048/regs**；
该核峰值 112 寄存器即上限 18 warp，而 512 线程 × 112 = 57344 已强制每 SM 仅 1 个 block。
以下都已核对：

- 缩小 `SEG` 让共享内存容得下两个 block 没用：寄存器仍限一个。
- 把 block 降到 256 或 128 没用：2048/regs 与 block 大小无关。
- 增加 block（split-K）同理没用——即 8.26 的更正。
- 32 warp/SM 需 32 × 32 × 112 = 114688 个 GPR，不可能。

**所以通往 nvcc 平手的唯一路径是把峰值从 112 降到约 64**（nvcc 用 60，达 34 warp/SM）。
任何发射几何改动都替代不了。推论：寄存器从 112 涨到 **128 是免费的**（512 × 128 = 65536 恰好），
这正是下面 load 上提实验值得一试的原因。

**五个实验，全部否定或中性，全部回退**（产物保持 `4c1c4a54`）：

| 实验 | 对拍 | repeat | long | 结论 |
|---|---|---|---|---|
| IMAD 融合（`iadd(imul(a,b),c)` → 单条 IMAD） | 87 OK | 33.83 | 30.43 | 中性，回退 |
| 可移动 run 上限 96 → 384 | 87 OK | 35.13 | — | 中性 |
| 周期化间隔，LSU 48 / 谓词 24 | 87 OK | 34.73 | 29.86 | 安全但更慢 |
| 周期化间隔，LSU 32 / 谓词 16 | 79 OK | 35.15 | — | 不安全 |
| 周期化间隔，LSU 16 / 谓词 8 | 30 OK | — | — | 不安全 |
| 把 4 个 pair 的 load 全上提到首条 IMMA 之前 | 87 OK | 32.94 | 28.67 | 明显更差 |
| 把 `packed` 判断提到内层循环外 | 87 OK | 34.75 | — | 略差 |

**发现的前端限制**：把指针跨循环迭代携带就是指针 phi，kudacc 以 `pointer used as a value` 拒绝。
循环不变的基址加整数偏移可以编译，直接递增指针不行。

**按槽位计的间隔约束优于同等名义值的周期下限。** floor 2 下 8 槽位意味着*至少* 16 周期，
但实际约 44（平均 delay 约 5.5）；16 周期下限不安全，48 周期安全但过保守。起作用的是
实际距离，不是名义距离。

**融合实验的可复用教训（它是对的，只是没更快）。** 融合掉一条指令不只是发射期改动：
**线性扫描分配器会复用寄存器**，被删指令的*操作数*活区间止于它，于是在融合后的消费者读取前
就被覆写（12 OK / 16 FAIL）。修法与既有 `fold[]` 机制同一套——在 `use_cb` 里把被删指令的操作数
**按消费者的位置** touch。今后任何融合都必须这样做。IMMA/IMAD 的三寄存器编码本身已用专门构造的
nvcc 参考（三个运行期值的 `a*b+c`）核对：op/form/dst/src0/src1/src2 全部一致，仅 `is_signed` 不同，
对低 32 位无害。

**另有实测**：IMMA 的 NOP 填充只占该核静态 stall 的 **5.1%**（40 条 NOP，11735 中的 600 周期），
所以裁剪它是小杠杆，不是差距所在。而该核 2139 条静态指令大部分是**永不执行的标量回退路径**
（每元素 `LDG.U8` + SHF + I2F + FFMA）——这也是静态指令数在此处不预测吞吐的又一原因。

### 8.35 权威寄存器数，以及为何减 8 个不够（2026-12-15）

**怎么读真实数字**：cubin 的 `.text.<kernel>` 节头把寄存器数放在 **`sh_info` 的最高字节**
（`cubin.c` 即用此作回退）。驱动就是把它喂给占用率计算的，所以起作用的数是它——不是反汇编里
出现的最大 `Rn`，也不是分配器内部的高水位。

| 核 | kudacc | nvcc | kudacc warp/SM | nvcc warp/SM |
|---|---|---|---|---|
| q4k_gemvr | 112 | 60 | 18 | 34 |
| q6k_gemvr | 128 | 76 | 16 | 26 |
| q4k_gemv3r_rope_an | 128 | 56 | 16 | 36 |
| q4q6k_gemv3r_rope_an | 128 | 80 | 16 | 25 |
| attention_decode_gqa2 | 104 | 58 | 19 | 35 |
| rmsnorm | 72 | 39 | 28 | 52 |
| argmax_f32 | 40 | 22 | 51 | 93 |

**膨胀是系统性的（每个核约 1.8-2.3 倍），不是 q4k 独有问题。**

**为何小幅削减没用。** 占用率是台阶式的，不是连续的。512 线程的 block 在 GPR 限制下
只有 **<= 64 寄存器**才容得下每 SM 两个 block；112 和 120 都只有一个 block、16 warp。
256 线程的 block 同样是 64 这个门槛，跨过去从两个 block 变四个。所以从 128 寄存器的核上
削掉 8 个，占用率一点不变。

**q4k_gemvr 峰值成分**（分配器诊断，峰值 111 寄存器 / 100 个活跃值）：
**37 个 `iadd`**、19 phi、16 `load_ssbo`、6 `ishr`、6 `iand`、5 `imul`、4 `b32csel`、4 `imma8`、
3 `load_workgroup_size`、3 `load_local_invocation_id`。32 个地址 `iadd` 成对出现（64 位地址的
低/高半），全部在位置 6410-6528 连续算出，每个恰好活 197 个位置直到其 load。注意*已发射*的
热路径本身是高效的——一个 `IMAD.WIDE` 基址对喂四条带立即偏移的 `LDG`——所以这些地址压力
大部分是剥离产物，虽不发射却仍占着分配器区间。

**此处两条死路，均已回退：**
- **把 peel-dead 定义排除出分配**编译失败：`def 386 has no register`。`peel_dead` 标记的含义是
  "跳过发射"，**不是**"无人引用"，故不能当作分配排除条件。
- **把系统值 load 收缩到实际被读的分量。** `threadIdx`/`blockDim` 是 `nc3` 但只用 `.x`，而
  `nir_opt_shrink_vectors` 跳过它们（它按 intrinsic 白名单工作）。自写收缩并让 `emit_s2r3` 遵守
  `ncomp` 确实降了寄存器——q6k 128->120、融合核 128->120、rmsnorm 72->64——且对拍全过（87 OK），
  但**解码从 35.13 退到 33.80**（复现两次）。两个原因：该削减没跨过任何占用率台阶，且去掉三条
  `S2R` 中的两条也去掉了顺带的延迟覆盖。记录在此，避免把寄存器数本身当成收益。

### 8.36 每 load 独立写记分板（2026-12-15）

把 nvcc 热循环与我们逐条对比，看出结构性差异：nvcc **从一个基址对连续发七条 load，各用不同写记分板**
（`wr=2,3,4,5`），并用独立 LOP3 工作而非 NOP 覆盖 IMMA 延迟。kudacc 把**所有** load 都放 B5，
于是任何一次等待都会排空整条 load 流水——批量发 load 毫无意义，因为一个消费者会等全部。

`s2retime` 现从六个屏障的池里给 load 分配不同屏障（优先取空闲的），追踪哪些寄存器还欠哪个屏障，
只把所需屏障的并集放到消费者上。run 出口返回未决掩码，后继恰好等这些。

只分配屏障是**中性**的（35.12 / 30.42）：load 仍不相邻。再给放置打分加载荷优先级
（load 候选 `+20000`，让访存在其地址操作数允许的前提下尽早开始）才兑现收益：

| 产物 | repeat | long | LDG 用到的屏障 |
|---|---|---|---|
| 单一 B5（`4c1c4a54`） | 35.13 | 30.35 | {5} |
| + 每 load 屏障 | 35.12 | 30.42 | {0..5} |
| **+ 载荷优先级（`60e2cde7`）** | **35.47** | **30.79** | {0..5} |

交付档 `60e2cde7` 三例复核：repeat **35.47**、counting **36.07**、long **30.79**；套件
87 OK / 6 既有失配 / 7 SKIP，宿主 46 + 185 PASS，kcaps ALL PASSED，覆盖闸门 33/33。

**两个后续尝试，均为否定并已回退：**

- **在多记分板版本上重试源码级 load 上提。** 先前上提是在单一 B5 版本上失败的，那时批量发 load
  本就无法获益，所以现在 load 能重叠了值得重测。结果仍然失败：**32.47** 对 35.47，对拍 87 OK。
  让八个 `uint2` 目的同时存活的寄存器代价，在**两种**记分板方案下都压过并行收益。视为已定论。
- **寄存器原地复用。** 分配器只在 `a->end < iv->start` 时释放寄存器，于是*恰好*在其消费指令处
  死亡的源无法被复用为该指令的目的——而这正是 nvcc 的做法（`LOP3 R8, R8, ...`）。放宽为 `<=`
  使 q6k 从 128 降到 120，但破坏对拍（**53 OK / 40 FAIL**）。限制为普通单分量、非分组的 ALU 值，
  并用新增的 `interval.mem` 标志排除 load 与 IMMA 后恢复 87 OK——但**没有任何**核的寄存器数下降，
  且解码退到 33.83。峰值由 load、IMMA 片段与地址值决定，它们都不符合条件，所以该放宽只扰动了布局。

全程对拍 87 OK / 6 FAIL / 7 SKIP。`maxLDGrun` 仍为 4，因为 **IMMA 不在可移动集合里、会切断 run**，
这限制了能批量发出的 load 数——那是下一个杠杆，不是这一个。

### 8.37 地址对缓存预留了实际用量的两倍（2026-12-15）

`ssbo_addr_pair_at` **只写 `r` 与 `r+1`**（`IMAD.WIDE` 产生 64 位对，再由 `IADD3` 把 SSBO 基址高半
折进 `r+1`）。但缓存每槽预留 **`r + 4`**，并把 `max_reg` 推进 4。`bp_cap = 8` 于是
**每个核白扔 16 个寄存器**——而且这些是分配在 SSA 峰值*之上*的，直接决定声明值。

改为预留 2：

| 核 | 改前 | 改后 | nvcc |
|---|---|---|---|
| q4k_gemvr | 112 | **96** | 60 |
| q6k_gemvr | 128 | **112** | 76 |
| q4k_gemv3r_rope_an | 128 | **112** | 56 |
| q4q6k_gemv3r_rope_an | 128 | **112** | 80 |
| attention_decode_gqa2 | 104 | **88** | 58 |
| rmsnorm | 72 | **56** | 39 |
| argmax_f32 | 40 | **32** | 22 |

对拍 87 OK / 6 FAIL / 7 SKIP，宿主 46 + 185 PASS。吞吐不变（35.46 / 36.08 / 30.79）。

**为何不变，以及对占用率规则的细化**：512 线程 block 下 warp/SM 按 **16 的倍数**量子化，
所以 `2048/96 = 21` 仍只是一个 block、16 warp。8.35 的 `<= 64` 才是真门槛；96 更近但没跨过。
`rmsnorm` 确实跨过了（72 -> 56），但它在解码里占比小。保留此改动因为它严格更优——修掉一个预留
 bug、回收 16 个寄存器余量——且后续削减现在才有空间起作用。

### 8.38 更正：占用率不是瓶颈（2026-12-15）

**本节推翻 8.34 的占用率归因与 8.35 的门槛推理。** `--prof` 表里的 `lm_head` 是*阶段类别*，
不是独立核——它走同一条 `w_gemv` 路径、发射同一个 `q4k_gemvr`，只是按 N=65536 分块。
按发射代码（`warps = ceil(N/16)`，上限 `gemv_warp_cap = 256`；block 取
`warps == 128 ? 512 : 256`）与实测限制（96 GPR、35072 B 共享）算两种情形的常驻 warp：

| 发射 | warps | block | grid | block/SM | **warp/SM** | 实测 GB/s |
|---|---|---|---|---|---|---|
| N=2048（q/k/v、FFN） | 128 | 512 | 8 | 1（GPR 限） | **16** | **10.59** |
| N=65536（lm_head） | 256（被截） | 256 | 32 | 1（共享限） | **8** | **28.33** |

**占用率减半，带宽反而 2.7 倍。** 此处占用率与达成带宽反相关，故它不可能是限制因素。
这也解释了为何 8.34-8.37 里每个针对寄存器/占用率的实验都测成中性：它们优化的是一个不起约束作用的量。

**真正的差别是摊销。** N=65536 时每个 warp 走很多行组
（`for (rg = warp; rg < groups; rg += nw)`），内层循环很长，访存请求持续在飞。
N=2048 时恰好 128 个行组对 128 个 warp——**每个 warp 只执行循环体一次**，于是每次发射的固定开销
（x 暂存、两次 `__syncthreads`、digit 表构建、跨 lane 归约与写回，加上发射/门铃延迟）
每 token 都要付，却没有被行迭代摊销掉。

**由此指向的方向**：降低每次发射的固定开销，或把它摊销到更多行上——把每层更多 GEMV 融进一次发射
（引擎已用 `w_gemv_n` 融合 q/k/v 与 gate/up），或缩短前奏/尾声——而不是继续追寄存器。

**过程中已测并回退**：`q4k_gemvr` 的 SEG 32 -> 8（K=2048 时 nb=8，SEG=8 仍一趟覆盖整行，
共享从 35072 免费降到 8768）配合 block 512 -> 128。几何确实按预期变了
（QMD 日志核实 `shared=8768 block=128 grid=32`），但 grid=32 摊到 8 个 SM 只有 4 block/SM，
常驻 warp 仍是 16，吞吐中性偏差（35.22 / 30.63 对 35.46 / 30.79）。与"占用率不是约束"一致。

**构建注意（KUDA Graphs 合并后必需）**：板端 `llm` 直到同步构建树头文件副本并重编驱动才链接成功。
配方：`cp hardwares/nvidia/orin.nano/system/libs/ga10b/include/ga10b/*.h system/build_aarch64/orin.nano/include/ga10b/`，
再 `make -C hardwares/nvidia/orin.nano/system/libs/{ga10b,kuda} ARCH=aarch64 HW=orin.nano`，
再 `make -C projects/llm/{libs,bin/llm} ARCH=aarch64 HW=orin.nano`。不同步头文件 BSP 会在
`nd->dyn_smem` 处失败；不重编驱动则链接缺 `ga10b_dev_graph_instantiate` / `ga10b_dev_graph_exec`。
注意 `SYS_ROOT_DIR` 解析到 `ewokos/system`，**不是** `hardwares/nvidia/orin.nano/system`——
后者的 `build_aarch64` 是陈旧残留。

### 8.39 量化 GEMV 发射统一用 512 线程 block（2026-12-15）

承接 8.38，用 `KUDA_GEMV_WARPS`（运行期覆盖，16..2048）扫描发射几何：

| warp 上限 | repeat | long | 说明 |
|---|---|---|---|
| 64 | 27.34 | — | 明显更差：延迟隐藏减半 |
| 128 | 35.63 | 30.95 | 经 `warps == 128` 规则强制 `block=512` |
| 256（默认） | 35.40 | 30.79 | 大 N 发射拿到 `block=256` |
| 512 | 35.33 | — | 中性：上限对主要发射不起约束 |

**起作用的是 block 大小规则，不是上限。** 发射器原用 `warps == 128 ? 512 : 256`，
于是 warp 数不等于 128 的发射都拿 256 线程 block。这些核**每 SM 只能驻一个 block**
（512 线程时受 96 寄存器的 GPR 限；256 线程时受 35072 B 共享限），所以单独驻留的 256 线程 block
只给 **8 warp/SM 而非 16**——延迟隐藏减半却毫无好处。把 warp 上限压到 128 恰好选中 512 才把它捞回来。

改为显式 `launch1d(f, warps * 32, 512, p)`，同样效果且不扭曲 warp 数：

| 产物 | repeat | long |
|---|---|---|
| 改前（`warps == 128 ? 512 : 256`） | 35.40 | 30.79 |
| **统一 512** | **35.62** | **30.94** |

**正确性在引擎层核验**，不只靠 opseq：`dialog` 用例对参考转录报 **`text same`**（6 轮）。
这一点重要，因为 opseq 用自己的几何发射核，抓不到引擎发射几何的回归。

注意这是*小幅*收益（+0.6% / +0.5%），与 8.38 一致：占用率在此是二阶效应，
不是先前归因所设想的 2 倍。

### 8.40 每次发射的 UART 采样吃掉 6% 解码（2026-12-15）

`kernel_qmd` 对前 8 次发射打印 QMD 行，**之后每 64 次打一行**（`qn % 64 == 0`）。
驱动自己的注释已写明代价：`SYS_KPRINT` 在关中断且持内核锁的情况下写 UART，
所以控制台字节会**按波特率拖停整机**——115200 下约 56 字符约 4.9 ms。

按每 token 约 72 次发射算，即每 token 约 1.1 行、约 5 ms 的整机停顿。去掉周期采样
（保留 8 行标识）后实测：

| 用例 | 改前 | 改后 | 收益 |
|---|---|---|---|
| repeat | 35.62 | **37.74** | **+6.0%** |
| counting | 36.08 | **38.31** | **+6.2%** |
| long（1000 tok） | 30.94 | **31.91** | +3.1% |

运行窗口内 QMD 行从 110 降到恰好 8。引擎正确性已核：`dialog` 报 **`text same`**。

**关键部署细节**：`ga10b_compute.o` 在 `libga10b.a` 里、链进 **gpud**，而不是 `llm` 链的
`libga10br.a`。所以重编并重链 `llm` 毫无作用——第一次尝试测到 35.62 不变、打印依在。
基准脚本本就先 `killall gpud` 再 `/bin/ipcserv /mnt/bin/gpud /dev/gpu`，
因此把重编的 `gpud` 放到 `nfs-llm-test/bin/gpud` 就够了，无需重打 ramfs。

**测量教训**：串口日志时间戳是 UART 打印时刻，不是 GPU 时刻，不能用来给核计时。
驱动自带正确设施——`devcmd /dev/gpu prof on|reset|dump` 用 GPU 队列时间戳，
报告 submit/drain 拆分与逐核直方图。另有 `devcmd /dev/gpu pipeline on|off` 与 `memclk on|off`。

### 8.41 GPU 侧剖面：解码时间到底花在哪（2026-12-15）

`devcmd /dev/gpu prof on` + `prof dump` 给的是 **GPU 队列时间戳**，不是 UART 打印时刻。
运行：11 prompt + 32 生成 token，`--ctx 512`，解码 825 ms（37.55 tok/s）。

批次汇总：**36 批、3244 次发射、961741 us GPU 时间**，对应 1092 ms 墙钟
（267 prefill + 825 decode）——**GPU 占墙钟 88%**。故主机/发射间隙约 12%，不是瓶颈。
每批约 90 次发射，每 token 步约 1 批。

| 核 | 次数 | 总 us | 均 us | 占 GPU |
|---|---|---|---|---|
| **q4k_ffn_an** | 512 | **354984** | 693 | **41%** |
| **q6k_gemvr** | 288 | **221646** | 770 | **25%** |
| q4k_gemvr | 768 | 106734 | 139 | 12% |
| q4k_gemv3r_rope_an | 256 | 59458 | 232 | 7% |
| q4q6k_gemv3r_rope_an | 224 | 54561 | 244 | 6% |
| attention_decode_gqa2 | 672 | 33538 | 50 | 4% |
| q4k_gemv2r | 96 | 25293 | 263 | 3% |
| rope_qk / argmax / norms / silu | — | ~11000 | — | ~1% |

**`q4k_ffn_an` 极其均匀**：512 次全落在 512-1024 us 桶，min 692224 ns、max 696320 ns。
这是稳定的带宽/计算受限核，不是发射抖动。按每次 2 × 8192 行 × 2048 K × 0.5625 B = 18.9 MB，
693 us 即 **约 27 GB/s**——已接近同一份代码在 lm_head 上达到的 28.33 GB/s。
`q6k_gemvr`（down 投影，Q6_K）约 20 GB/s。

**在主导核上测试占用率并否定。** `q4k_ffn_an` 共享=16960，*确实*容得下每 SM 两个 block，
是 88 寄存器阻止了它（nvcc 用 60，可得 32 warp）。两次尝试：
- block 352（11 warp，2 × 352 × 88 = 61952 GPR 与 2 × 16960 B 都容得下 -> 22 常驻 warp）
  并把 warp 上限提到 256：**30.16 tok/s，明显更差**。非 2 的幂 warp 数似乎破坏了该核的
  暂存/归约假设。
- warp 上限 256、block 保持 512：**37.44**，中性偏差。

两者均回退。与 8.38 一致：占用率不是此工作负载的约束。

**另移除**：`ga10b_dev_remote.c` 里周期性的 `flush begin/end` 跟踪（同样 1/64 控制台采样，
但按*批*计——每批约 90 次发射，故远比 QMD 采样稀疏）。值 +0.3% / +0.4%：
repeat 37.74 -> **37.85**，long 31.91 -> **32.03**。`dialog` 报 `text same`，套件 87 OK。

**本轮累计解码：19.84 -> 37.85 tok/s（+91%）**；long 16.98 -> 32.03（+89%）。

### 8.42 nvcc 参考实为 98.57 tok/s，以及 2.75 倍差距的分布（2026-12-15）

**对目标至关重要的更正**：本文档此前引用的 nvcc 参考（72.72 / 73.13 tok/s）**已过期**——
它早于 block-512 修复、控制台日志移除与地址对预留修复。在*当前*引擎与驱动上重测，同一份 nvcc cubin
给出 **98.57 tok/s**（repeat），32-token 剖面跑为 92.11。**故约 100 tok/s 在本板上可达，nvcc 即存在性证明。**
此前"目标高于内存带宽天花板"的推断是错的。

同一引擎、同样 3244 次发射、同样约 36 批，两侧都用 GPU 队列时间戳：

| 核 | kudacc 均 us | nvcc 均 us | 倍数 | GPU 时间差(us) |
|---|---|---|---|---|
| **q4k_ffn_an** | 693 | 212 | **3.26x** | **246216（40%）** |
| q6k_gemvr | 770 | 392 | 1.96x | 108781 |
| q4k_gemvr | 139 | 67 | 2.07x | 55352 |
| q4k_gemv3r_rope_an | 232 | 59 | 3.94x | 44378 |
| q4q6k_gemv3r_rope_an | 244 | 68 | 3.59x | 39356 |
| attention_decode_gqa2 / gqa3 | 50 | 17.5 | 2.85x | 21784 |
| q4k_gemv2r | 263 | 124 | 2.13x | 13428 |
| **GPU 合计** | **961741** | **349373** | **2.75x** | 612368 |

两侧输出文本一致。注意引擎会按产物选择*不同*的 attention/row 变体
（`gqa2` 对 `gqa3`、`q6k_rowr`、`*_gemvc8r`），故只有同名核严格可比。

**q4k_ffn_an 的静态 stall 比（12694 / 3809 = 3.33x）与运行时比（3.26x）几乎相同**——
与 portable 阶段的结论不同，此处静态 stall *确实*有预测力。IMMA 数完全相同（16 = 16），
故张量路径等价；超出部分是标量 lowering：

| 操作 | kudacc | nvcc |
|---|---|---|
| SEL | **148** | 2 |
| ISETP.NE | **88** | 15 |
| IADD3 | 261 | 89 |
| LOP3 | 336 | 208 |
| SHF | 225 | 95 |
| MOV | 130 | 33 |
| IMAD | 126 | 317 |

**看操作数形状后更正的两个假设：**
- *"nvcc 多融合了 191 个乘加"*——**错**。给 nvcc 的 IMAD 分类：111 个是 `IMAD R,RZ,RZ,R`
  （即 move）、57 个 `IMAD R,RZ,RZ,IMM`（取立即数）、19 个置零、15 个 move——
  **317 中有 202 个是 MOV/立即数惯用法**，真正的乘加只有约 73 个。本架构上 IMAD 计数不是融合度量。
- *"IADD3/LOP3/SHF 的超出是 load 地址算术"*——**错**。把 load 加宽后 IADD3/LOP3/SHF 计数*完全不变*；
  地址本就是共享基址对加立即偏移。超出部分是 digit 表构建里的反量化位运算。

**load 加宽：已实现、正确、但回退。** `merge_word_loads` 原先只合并四个一组且要求 16 字节对齐。
插桩显示 **12725 个 word load 中有 10505 个因 `alignbits=2` 被拒**：前端把每个标量 SSBO 访问
lower 成 `iand(byte_off, ~3)`，而内层偏移不可证明——其中 3332 个内层偏移是 `b32csel`
（地址三元 `packed ? A : B`），而 `off_align_bits` 不处理它。补上 `bcsel` 分支（取两臂最小）
并加 2-word/8 字节合并后，q4k_ffn_an 的 48 条窄 LDG 全部消失（→ 16 LDG.64 + 7 LDG.128），
对拍全过（87 OK）。但只省了 **2013 条中的 28 条**，且实测**更差**：repeat 37.11 对 37.85、
long 31.42 对 32.03。宽 load 需要对齐的连续寄存器段，这约束了分配器，也让调度器可重叠的独立 load 变少。已回退。

### 8.43 复用比较的谓词而非重新推导（2026-12-15）

承接 8.42，`q4k_ffn_an` 有 **88 条 `ISETP.NE P,R,RZ`**，nvcc 只有 15。这些是 `pred_from_bool`
把 0/~0 掩码再转回谓词，而比较指令*早已*产生过该谓词。后端本有对应缓存
（`pred_cache_reg` / `pred_cache_p`），但 **`emit()` 每条指令都清它**，
所以只有比较恰好是紧邻的前一条发射字时才有效。中间有任何 ALU（常态）就得在依赖链上付 13 周期重推。

改为 `pred_def[8]`：记录每个谓词当前持有哪个 def 的比较结果。只在该谓词被真正写入时失效
（`pred_from_bool_at`、硬编码 P0 的写入点、tanh 路径的 `pd`），并在 `pred_depth++/--` 时整体清空，
使跨发散边界不会复用。`pred_for_cond(c, def, opnd)` 在 `pred_def[pred_depth]` 已等于条件 def 时
跳过转换。七个消费点（`b32csel` 分支与六个 if lowering 处）现在都传入条件 def。

| | 指令 | stall | SEL | ISETP.NE |
|---|---|---|---|---|
| 改前 | 2013 | 12694 | 148 | **88** |
| 改后 | 1984 | 12113 | 148 | **59** |

全库产物缩小 100 KB。实测：

| 用例 | 改前 | 改后 |
|---|---|---|
| repeat | 37.83 | **38.22** |
| counting | 38.31 | **38.71** |
| long | 32.03 | **32.38** |

对拍 87 OK / 6 既有失配 / 7 SKIP，`dialog` **`text same`**，宿主 46 + 185 PASS，
kcaps ALL PASSED，覆盖闸门 33/33。

**下一个目标已精确定位：共享内存访问宽度。** 同一核、同一算法：

| | 窄 LDS | LDS.64 | LDS.128 | load 合计 | 窄 STS | STS.64 | STS.128 |
|---|---|---|---|---|---|---|---|
| kudacc | **43** | 8 | 0 | **51** | 9 | 8 | 0 |
| nvcc | 7 | 8 | **9** | **24** | 1 | 8 | **11** |

kudacc 多发 **2.1 倍共享 load、6 倍窄 load**。digit 表构建读 `xl[i]` / `xh[i]`（`i = 0..7`）——
十六个连续 float，本应是四条 `LDS.128`。每条窄 `LDS` 都带自己的地址计算，这构成 IADD3/SHF 超出的很大部分。
`shared_vec_mt` 在 NIR load 为 2 或 4 分量时已能发 `.64`/`.128`，所以差距在于它们以独立标量 load 到达：
通用 `nir_opt_load_store_vectorize` 被刻意禁用（它重写对齐、破坏 `fold_byte_load` 依赖的
`align_mul=1/2` 标记），而 `merge_word_loads` 只处理 `load_ssbo`。缺的就是一个共享内存合并 pass。
注意 8.42 的全局 load 加宽实测*更差*，所以此项必须实测，不能假定。

**该核仍未解决**：148 条 SEL（nvcc 2），其中 48 条是 `SEL R,RZ,0xffffffff,P` 掩码物化。
观察到一条写的寄存器被*下一条*指令覆写——完全死代码。但单独跳过掩码物化不安全：
之后的 `pred_from_bool` 会读到未写过的寄存器；需要证明掩码的使用全是谓词上下文*且*谓词必然存活。
余下 76 条 `SEL R,R,R,P` 是真实源码三元，nvcc 用谓词化规避。

**另测并回退**：`max_unroll_iterations` 4 -> 8（产物小 60 KB、对拍 87 OK，但 repeat 36.28 对 37.83）；
以及在无动态数组分支里对可证均匀的 <=8 次循环展开（无效果——digit 表的 `n` 循环本就已展开，
故 SEL 不来自它）。

### 8.44 合并共享内存 load（2026-12-15）

落实 8.43 定位的目标。`merge_word_loads` 只覆盖 `load_ssbo`，而通用
`nir_opt_load_store_vectorize` 被刻意禁用（它重写对齐、破坏 `fold_byte_load` 依赖的
`align_mul=1/2` 标记）。新增 `merge_shared_loads`，对 `load_shared` 用同一形状：
收集剥常量后基址可证 >=8 对齐的单分量 32 位 load，按基址 def **与** `nir_intrinsic_base`
分组，把连续 +4 偏移在 16 对齐时合成 4 分量、8 对齐时合成 2 分量。随后 `shared_vec_mt`
发 `.128`/`.64`，分配器按 `iv->align` 保证寄存器段对齐。

`q4k_ffn_an`：

| | 指令 | stall | 窄 LDS | LDS.64 | LDS.128 | IADD3 | SHF |
|---|---|---|---|---|---|---|---|
| 改前 | 1984 | 12113 | **43** | 8 | 0 | 261 | 225 |
| 改后 | 1909 | 11676 | **11** | 10 | 7 | 232 | 202 |
| nvcc | 1584 | 3809 | 7 | 8 | 9 | 89 | 95 |

共享 load 合计 51 -> 28（nvcc 24）。**与 8.42 的全局 load 加宽不同，这次也去掉了地址算术**——
IADD3 −29、SHF −23——因为每条窄 LDS 都带自己的地址计算，而全局 load 本就共享基址对加立即偏移。

| 用例 | 改前 | 改后 |
|---|---|---|
| repeat | 38.22 | **38.75** |
| counting | 38.71 | **39.14** |
| long | 32.38 | **32.67** |

产物小 62 KB。对拍 87 OK / 6 既有失配 / 7 SKIP，`dialog` **`text same`**，
宿主 46 + 185 PASS，覆盖闸门 33/33。

**两个后续，均为否定：**

- **store 侧合并（`merge_shared_stores`）无处可触发，已删除。** 该核 9 条窄 `STS` 各用*不同*的
  计算地址寄存器且字节立即数为零——它们是分散的标量 store（`X[j]`、`M[j]`、`QS[b]`、`red[..]`），
  不是连续字。nvcc 的 11 条 `STS.128` 来自不同的 digit 表存储结构；我们的 8 条 `STS.64` 已与它一致。
  该 pass 约 100 行值可用性与屏障 epoch 检查却零效果，故删除而非保留。
- **让 `SHFL` 可移动会破坏对拍：43 OK / 50 FAIL**，无论按 load 处理（wr=5、rd=0）
  还是保留其原有屏障分配。原因不在屏障：**无分支的 run 仍可能位于部分 lane 被屏蔽的发散区内**，
  所以重排 warp 集体 shuffle 会改变哪些 lane 在哪次 shuffle 相遇。`SHFL` 必须保持为 run 边界。
  这也解释了调度器为何修不了归约的 stall。

**重新精确表述剩余差距所在。** 经 8.43-8.44 后，`q4k_ffn_an` 为 1909 指令 / 11676 stall，
nvcc 为 1584 / 3809。指令比只有 **1.21x**，但 stall 比是 **3.07x**：平均 delay **6.11 对 2.41**。
故剩余主导因素是*每条指令的 stall*，不是指令数——调度器找不到可重叠的独立工作，
因为 `SHFL`（以及 `IMMA`、`BAR`、分支）把归约切成中位长度仅 4 的 run。
像 8.44 那样减指令数有帮助，但 2.5 倍的 stall 差需要在那些短 run *内部*有独立工作，
这与重排是不同的问题。

### 8.45 统一 stall 的指令群体，以及为何只靠 opseq 不够（2026-12-15）

**实测 stall 群体。** `q4k_ffn_an` 的 delay 直方图：**1909 条指令中 1326 条（69%）delay 恰为 6**——
即发射器统一的 `ct_alu` 值，从未被重定时。只有 240 条落在重定时后的下限 2。
nvcc：689 条 delay 1、434 条 delay 2，平均 2.40 对我们 6.12。
这 1326 条占 11676 stall 中的 7956（68%）。

**为何从未被重定时**：`nv_schedule_runs` 只重定时长度 >= 3 且完全排入的 run，
而 `SHFL` / `IMMA` / `BAR` / 分支把归约切成中位长度 4 的 run。

**思路本身是对的**：delay 赋值不做重排，所以不必在 SHFL/IMMA/BAR 处停下——
只有真正的控制流才界定直线段。实现了 `nv_retime_straight`：在仅以分支与 label/patch 目标为界的
区域上做前向周期遍历，只缩短固定延迟 ALU 生产者，且从不增大 delay。

它经过两处正确性修复才勉强达到对拍通过：
1. 同时缩短谓词生产者会崩（40 OK）；只限普通 ALU 仍未修好（41 OK）。
2. **`s2sets` 对已知类之外的操作码会错解操作数**，于是把 `[16:24]` 的垃圾字段当成被写寄存器、
   过早标为就绪。把未知操作码当作不透明——假定它可能读*任何*仍在飞的值，且只对有目的寄存器的
   操作码记目的——后恢复 **87 OK**。

结果：stall 11676 -> 10446（−10.5%），delay-6 计数 1326 -> 1014，repeat **39.64**（+2.3%）、
long **33.44**（+2.4%）、counting 40.06，宿主 46 + 185 PASS，kcaps 与覆盖闸门全绿。

**但 `dialog` 报 `text DIFFER`。** 整套核套件通过，全模型多轮转录却变了。
补 LSU 取地址周期护栏（若生产者位于某 load 与 8 槽内对其地址寄存器的改写之间则不缩短）
**并未**修好。危害未定位，故整个 pass 回退；产物回到 `1554bbe3`，`dialog` 回到
**`text same`**，因果由此确立。

**验证教训，也是本节最重要的一条**：**对时序类改动，opseq 87 OK 并不充分。**
核套件跑的是固定形状；多轮 dialog 跑的是更长上下文与 opseq 触及不到的核/形状组合。
任何改 stall、记分板或顺序的改动都必须同时过 `dialog`（`text same`），
那里的 `text DIFFER` 即使套件全绿也是真实回归。这已是第二次时序改动在 opseq 上看着干净却并非如此。

### 8.46 直线区重定时，以及使其出错的模型漂移 bug（2026-12-15）

8.45 把 pass 回退时危害未定位。**这次按区域长度二分**，以 `dialog` 转录为闸门
（opseq 全程全绿、看不见它）：

| 重定时的区域 | dialog |
|---|---|
| n <= 15 | `text same`（但无吞吐收益） |
| 16..64 | `text same`（无收益） |
| 65..128 | `text same` |
| 129..256 | `text same` |
| **n >= 257** | **`text DIFFER`** |

所以收益与危害都在极长区域——展开后的循环体。

**根因：周期模型跑到了机器前面。** pass 计算 `issue = max(T + 2, need)` 并令 `T = issue`，
但只有当生产者是普通 ALU 且值能装进 4 位时才*写入*更短的 delay。跳过时（load、谓词、
不透明操作码），真实 delay 仍是原值，而模型已按更大的期望间隔前进。
**于是模型跑在现实之前，之后每个 `need - T` 都算得偏小，后续生产者被过度缩短。**
在含 IMMA（就绪为 `T + 82`）与大量不透明操作码的长区域里，漂移会累积——
这正好解释了为何只有超过约 256 条指令的区域才失败。

**修法**：`T` 按*实际生效*的 delay 前进——写入时用缩短值，否则用原值。
一处记账改动，先前失败的群体即通过。

| | 指令 | stall | 平均 delay | delay-6 计数 |
|---|---|---|---|---|
| 改前 | 1909 | 11676 | 6.12 | 1326 |
| 改后 | 1909 | 10446 | 5.47 | 1014 |

| 用例 | 改前 | 改后 |
|---|---|---|
| repeat | 38.74 | **39.62** |
| counting | 39.14 | **40.04** |
| long | 32.67 | **33.42** |

**三例均 +2.3%。** `dialog` **`text same`**，opseq 87 OK / 6 既有失配 / 7 SKIP，
宿主 46 + 185 PASS，kcaps ALL PASSED，覆盖闸门 33/33。

8.45 的两处修复仍必需：未知操作码须当作不透明（`s2sets` 会错解其操作数），谓词生产者不可缩短。

### 8.47 下一个杠杆：谓词化累加所需的 phi 合并（2026-12-15）

8.46 之后 `q4k_ffn_an` 剩余 stall 是真实依赖链：LOP3 1212、IADD3 1142、SHF 1066 周期。
按操作码归因残余 `delay == 6` 群体：IADD3 169、SHF 161、LOP3 126、IMAD 106、MOV 80、SEL 54——
都是普通 ALU 且其消费者确实需要 6——外加 **NOP 1200 周期（11.5%）**，即 IMMA 填充，
而它已是最小（5 × 15 + IMMA 的 7 = 82，正好等于实测需求）。

**把 PRMT（`0x016`）归入 ALU** 已试：它是固定延迟三源 ALU
（`encode_alu(out, 0x016, dst, a, sel, b, 1, 1)`），`s2sets` 能正确解，两道闸门都过——
但吞吐不变（39.64 / 33.42），因为那 48 条指令的消费者本就需要 6。作为中性改动回退。

**nvcc 在归约上究竟赢在哪，已定位到源码。** `an_build` 里：

```
int base = lane & ~7;
for (int i = 1; i < 8; i++) {
    float os = __shfl_sync(0xffffffffu, sm, base + i);
    float om = __shfl_sync(0xffffffffu, m,  base + i);
    if (lane == base) { sm += os; m = fmaxf(m, om); }
}
```

我们的 `emit_if` 值选择快路径能处理它（确实支持多 phi）：两臂无条件发射，再每 phi 一条谓词 `SEL`。
于是每轮付 `FADD` + `FMNMX` + 2 `SEL` 加谓词准备。nvcc 发的是
**`@P0 FADD` / `@P0 FMNMX`，完全没有 SEL**——其归约是 `SHFL`/`FADD` 成对，
shuffle 的 `delay=1..2`、加法用 `wt=0x01` 记分板等待，且最终 store 被谓词化（`@!P0 STS`）。

**为何我们不能直接谓词化该 op**：phi 有自己的寄存器。对不走 then 臂的 lane，phi 仍须持有 live-in 值，
所以往新寄存器里谓词化写入需要先来一条无条件 `MOV phi, x`——`MOV` + 谓词 op 与 op + `SEL` 同为两条。
**nvcc 靠把 phi 与 live-in 合并规避**：其反汇编就是 `FADD R4, R4, R37`，目的等于源。

**所以杠杆是分配器里的 phi 合并**：当 phi 的 else 源是 live-in `x`、then 源是无其它使用的
`op(x, y)`、且 `x` 的最后一次使用就是该 phi 时，把 phi 分配到 `x` 的寄存器并就地谓词化发射该 op。
这在占解码 41% 的核上，每个赋值省一条 `SEL` *并*省掉发散记账。它同时触及寄存器分配与发散发射——
即有 GA10B 单 lane phi 已知怪癖的区域——所以必须过 `dialog` 闸门，不能只看 opseq。

**已实现并实测：phi 形式几乎不出现。** 加了合并 pass（识别空 else 的 `if (c) x = op(x,y)`，
校验 live-in 的每次读都是该 op 或该 phi、校验寄存器在 phi 区间内空闲，再把 phi 分配到 live-in 的
寄存器，并通过 emit_alu 里的强制目的 + 守卫就地谓词化发射该 op）。全库插桩结果：

- **39 个 phi** 进入 merge 块扫描，但只有 **1 个**通过"then 源是 then 块内白名单单分量 ALU"这一关。
- 那一个（`fadd`）被**正确拒绝**：其 live-in 还有第三个读者——*另一个块*里的一条 `ffma`，
  它会读到被谓词 op 覆写的值。
- 产物逐字节不变（`4cd031bb`），即该 pass 无处触发。已回退，不保留约 120 行惰性代码。

**诊断的细化**：NIR 已把这些发散累加大多变成 merge 块里的 `b32csel` ALU，而不是带 phi 的 if——
这正是 phi 扫描几乎找不到东西的原因。所以合并必须做在 **`b32csel(c, op(x,y), x)` 这个 ALU 模式**上，
而不是 phi 上。它有一处具体更难：op 在 select *之前*发射，所以其守卫谓词
（由 `pred_for_cond` 在 select 处建立）无法追溯施加。需要"融合掉"的形态——
标记 op 为死、在 select 位置重新谓词化发射——因而也需要活区间延长规则
（把 op 的操作数延到消费者位置）。

**也在 `b32csel` 模式上实现了，答案是确定的。** 完整配方已建：在 liveness 之前识别
`bcsel(c, op(x,y), x)`、标记该 op 跳过发射、在 `use_cb` 里把其操作数活区间延到 select 位置
（`fold[]` 那套重定向）、分配后带冲突检查地把 select 分到 live-in 的寄存器，
再在 select 处用强制目的 + 守卫把该 op 谓词化重发射到该寄存器。过程中发现并修掉一处顺序 bug：
该 pass 必须在 **`c->fold` 分配之后**（`mark_folds` 处）运行，不能紧挨 `mark_peeled_dead`，
否则解引用 NULL、后端以 status -1 死掉。

全库插桩，候选群体正好是那个累加循环：

| 模式 | 个数 | op 结果被读次数 | live-in 被读情况 |
|---|---|---|---|
| `bcsel(c, fmax(m, om), m)` | 12 | **2** | 首个读者既非该 op 也非该 select |
| `bcsel(c, fadd(sm, os), sm)` | 12 | **2** | 同上 |
| `bcsel(c, ixor(..), ..)` | 1 | 2 | 同上 |

**所以此处就地合并不安全，而不只是没实现**：op 结果还有第二个读者，live-in 除 op 与 select 外
还有别的读者。覆写 live-in 的寄存器会破坏它们。产物逐字节不变；pass 已回退。

**该方向到此关闭。** 多出来的读者是 NIR 自身 lowering 之后 SSA 图的性质，
所以发射期再巧也去不掉这条 SEL。nvcc 的不同做法（其 `FADD R4, R4, R37` 链）
是靠一种在展开链上共享同一份拷贝、而非每步一份的寄存器分配达成的——
即全局合并/拷贝传播 pass，不是局部 peephole。那比这里两次尝试大得多，
而两次尝试都已实测并记录，不会再被盲目重试。

### 8.48 把两种 6 位布局折成一个字（2026-12-15）

落实 8.42/8.47 指出的反量化整数膨胀。两个 q4_K 辅助函数都**同时算两种布局**再选择：

```
t4_min:  lo = (h.z >> sh) & 63;
         hi = ((h.w >> sh) >> 4 & 0xF) | (((h.z >> sh) >> 6 & 3) << 4);
         return t < 2 ? lo : hi;                    /* 每次约 7 op + SEL */
t4_scale: j < 4 ? (h.y >> 8j) & 63
                : ((h.w >> sh) & 0xF) | (((h.y >> sh) >> 6 & 3) << 4);
```

两种布局形状相同——每字节六位——所以各自可先折成一个字：

```
mins:   u = ((h.w >> 4) & 0x0f0f0f0f) | ((h.z >> 2) & 0x30303030);
        src = t < 2 ? h.z : u;   value = (src >> sh) & 63
scales: u = (h.w & 0x0f0f0f0f) | ((h.y >> 2) & 0x30303030);
        value = j < 4 ? (h.y >> 8j) & 63 : (u >> 8(j-4)) & 63
```

mins 的 `t` 是 lane 不变量，故 `t4_msrc(h,t)` 每个 header 只提一次，每次调用只剩一移一掩。
scales 的 `j` 是编译期常量，分支折叠，且 `u` 表达式在四个高子块间完全相同——
**NIR 的 CSE 无需改宏即可共享**，所以 scale 那处只改三行。

`q4k_ffn_an` 累计：

| | 指令 | stall | SHF | LOP3 | SEL |
|---|---|---|---|---|---|
| 改前 | 1909 | 10446 | 202 | 336 | 148 |
| 折 mins | 1869 | 10286 | 178 | 324 | 144 |
| **再折 scales** | **1821** | **10046** | **150** | **304** | 144 |

| 用例 | 改前 | 改后 |
|---|---|---|
| repeat | 39.60 | **40.23** |
| counting | 40.04 | **40.66** |
| long | 33.42 | **33.85** |

**+1.6% / +1.5% / +1.3%。** 对拍 87 OK / 6 既有失配 / 7 SKIP，`dialog` **`text same`**，
宿主 46 + 185 PASS，覆盖闸门 33/33。构造上数值完全一致——折出的字是同样的位，只是只组装一次。

**注意这是源码级改动而非编译器改动**：编译器去不掉死臂，因为 `t` 是运行期值，两臂都真的算了。
把两种布局表达成一个字是直接消除工作量，而不是指望编译器证明它可去。

### 8.49 常量掩码 select 从未被折叠：+17%（2026-12-15）

排查残余 IADD3 超额（232 对 nvcc 89，且**寄存器-寄存器加法 97 条而 nvcc 为 0**）时，
在其旁边暴露出一处无关但大得多的浪费：

```
MOV   R0, 0xffffffff
ISETP.NE P0, R0, RZ        ; delay 13
SEL   R32, R35, RZ, P0     ; 永远选 R35
```

**仅 `q4k_ffn_an` 就有 42 组这样的三连。** 条件是常量，select 本是一次拷贝——
却每次都付一条 MOV（6 周期）、一条 13 周期 ISETP 和那条 SEL。

**成因**：`nir_lower_bool_to_int32` 之后条件是 0/~0 的 **int32 掩码**，
而 `nir_opt_constant_folding` 不把它识别为 select 条件。降位后的循环本已跑
copy-prop / DCE / CSE / constant-folding，所以修法就是在该循环里加一个 peephole：
`nv_fold_const_select` 把条件为常量且单分量的 `bcsel`/`b32csel` 改写为所选臂并删除该 select。

`q4k_ffn_an`：

| | 指令 | stall | SEL | ISETP.NE | MOV |
|---|---|---|---|---|---|
| 改前 | 1821 | 10046 | 144 | 59 | 130 |
| 改后 | **1667** | **8658** | 94 | **9** | 88 |
| nvcc | 1584 | 3809 | 2 | 15 | 33 |

**指令数已与 nvcc 相差 5% 以内**（1667 对 1584）；stall 仍是 2.27 倍。全库产物小 272 KB。

| 用例 | 改前 | 改后 | 收益 |
|---|---|---|---|
| repeat | 40.23 | **47.04** | **+16.9%** |
| counting | 40.66 | **47.72** | **+17.4%** |
| long | 33.85 | **39.76** | **+17.5%** |

**本轮最大的单项收益。** 对拍 87 OK / 6 既有失配 / 7 SKIP，`dialog` **`text same`**，
宿主 46 + 185 PASS，kcaps ALL PASSED，覆盖闸门 33/33。

**教训**：此前几次去 SEL 的尝试（8.45-8.47，phi 与 `b32csel` 合并）针对的是*真实*运行期 select，
被正确阻断。而 SEL 群体的大部分根本不是运行期的——是折叠器看不穿 int32 布尔表示的常量条件。
**先按操作数形状分类群体再优化**才找到它；整轮只数操作码把它藏住了。

### 8.50 LDS/STS 本就接受字节地址：去掉元素往返（2026-12-15）

顺着操作数形状这条线索查那 97 条寄存器-寄存器 IADD3（nvcc 为 0），看到共享地址链形如
`(base + 32 + r) * 8 + 0x2020`，后面跟 `SHF R0, RZ, 0x2, -|R44|`。那条移位是 `shared_addr`
把**字节**偏移转成**元素**下标，因为 `nv_lds`/`nv_sts` 置了 **bit 78，硬件会把地址寄存器乘 4**。

**`q4k_ffn_an` 里有 52 次这种转换，nvcc 只有 4 次。** 源码按元素索引 `BT[...]`，
前端乘元素大小得到字节，`shared_addr` 又除以 4——纯往返，还带上喂给它的额外地址算术。

**清掉 bit 78 后寄存器就是字节地址**，正是 NIR 本来就提供的。于是 `shared_addr` 直接返回操作数、
移位消失；常量偏移那条路径本就用 RZ + 字节立即数且 bit 78 为 0，两种形式现在一致了。

`q4k_ffn_an`：

| | 指令 | stall | SHF |
|---|---|---|---|
| 改前 | 1667 | 8658 | 150 |
| 改后 | **1627** | **8275** | **110** |
| nvcc | 1584 | 3809 | 95 |

| 用例 | 改前 | 改后 | 收益 |
|---|---|---|---|
| repeat | 47.04 | **49.11** | **+4.4%** |
| counting | 47.72 | **49.77** | **+4.3%** |
| long | 39.76 | **41.17** | **+3.5%** |

对拍 87 OK / 6 既有失配 / 7 SKIP，`dialog` **`text same`**，宿主 46 + 185 PASS，
kcaps ALL PASSED，覆盖闸门 33/33。

**两条教训。** 旧注释说 bit 78"在绝对形式下必须为 0，否则偏移被误读"——对但不完整：
它是*缩放*控制，处处清零就不需要转换，而不只是修好 RZ 那种情形。
另外 `*8` 再 `>>2` 的往返在源码层看不见，只有读发射出的地址链才暴露——
与 8.49 同一套操作数形状检查。

### 8.51 再两处关闭，以及剩余差距的形状（2026-12-15）

经 8.49/8.50，指令数已与 nvcc 基本持平（1627 对 1584），剩余差距**全在 stall：8275 对 3809，
平均 delay 5.09 对 2.40**。720 条指令（44%）仍为 delay 6，因为消费者紧随其后；
按 >=6 的周期归因为 IADD3 940、LOP3 657、SHF 498、IMAD 486，外加 NOP 1200。

**关闭一：ALU 也不能跨越 SHFL。** 调度器只在 run 内重排，而 SHFL/IMMA/BAR 界定 run，
所以归约里的依赖对永远分不开。试了让 ALU/谓词/load 浮动、SHFL 作为*顺序固定但可被跨越*的锚
（精确 SHFL 操作数模型：读 src[24:32]、写 dst；锚按原相对顺序排入；锚保留自己的控制位与 delay）。
结果：**25 OK / 33 FAIL / 42 SKIP 并 sem timeout**。这是第三次尝试跨越 SHFL——
作为可浮动成员、保留其屏障、以及现在作为可跨越锚——三次都失败。
与"被屏蔽的发散区"解释一致：无分支的片段仍可能有 lane 被屏蔽，那里的 warp 集体时序未被建模。
**SHFL 是硬区域边界，不要再试图跨越。**

**关闭二：IMMA 填充仍恰好最小。** 在当前代码上重测 `npad = 4`（60 NOP 周期 + IMMA 的 7 = 67），
因为最初"5 安全、4 崩"的标定早于许多改动：**58 OK / 35 FAIL 且 `dialog` `text DIFFER`**。
那 1200 NOP 周期（占该核 stall 14.5%）无法靠缩短填充回收。

**未实现即否决**：逆向常量 peephole `x*K + C -> (x + C/K)*K`（C%K==0 时），
本可把常量并入更早的加法、缩短共享地址链。但它正好撤销既有的下推
`(x+C)*K -> x*K + C*K`（下推的存在是为了把加数暴露给 `peel_const_offset` 以共享全局 load 基址），
两者会无限互相改写。要做安全需先把下推限定到全局 load 上下文。

**剩余是什么，直说**：指令数既已持平，差距就是依赖链长度、以及无法跨 warp 集体边界交错。
两者都是结构性的。已实测、非猜测的剩余选项是：(a) 缩短链本身——共享地址表达式仍是 3-4 个依赖步，
nvcc 更少；(b) 全局寄存器合并 pass。都不是参数改动。

### 8.52 调度器覆盖率实测，再三处关闭（2026-12-15）

**全库插桩调度器**：12178 个 run，仅 **5145（42%）完全排入**；133849 条指令中 70497（53%）被重排，
即 **47% 完全没被重排**。长度分布：1-2 有 4238、3-8 有 4286、9-32 有 3085、33-96 有 468、**>96 有 101**。

就此做了三次尝试，均已实测：

- **上限 96 -> 384**（数组同步），使 101 个超长 run 不再被跳过：对拍 87 OK、`dialog` `text same`、
  repeat **49.15 对 49.12——中性**。那些长 run 不是解码时间所在。已回退。
- **贪心卡住时保留已排前缀**，把未排尾部按原顺序追加，而非丢弃整个 run：
  **30 OK / 14 FAIL / 56 SKIP 且 `dialog` `text DIFFER`**。尾部原有间距是对*原*前缀有效，
  对已重排的前缀无效。**丢弃整个 run 是正确性要求，不是疏漏。** 已回退。
- **此处 IMAD 融合的空间**：`IMAD dst,a,b,RZ` -> `IADD3 dst2,dst,add,RZ` 的对里，
  只有 **3 个加数是寄存器**、15 个是立即数。IMAD 只有一个立即数字段
  （nvcc 的形式是 `IMAD R,|R|,IMM,R` 与 `IMAD R,RZ,RZ,IMM`，从不同时两个立即数），
  故那 15 个融不了；而把乘数物化以腾出字段要付一条 MOV，正好抵消收益。无空间。

**另核对**：nvcc 的未知 `OP01c` 不是位段提取——仅 4 次，写 R0、读 R112/R114，形似谓词操作。
所以 79 个 `SHF -> LOP3` 对（`(x>>sh)&mask`）是固有的两步提取，nvcc 也这么做；
它的优势是在两者之间交错别的工作，而这正是 run 边界所阻止的。

**结论**：调度器的触及范围现已量化，而扩展它的两条显然路径（更大 run、部分排入）都是实测死路。
那 47% 未被重排的指令被"使排入失败的间距护栏"挡住，而那些护栏是承重的。

### 8.53 大幅收益后重测剖面：q6k_gemvr 现并列第一（2026-12-15）

8.41 的剖面早于 8.49/8.50。用 GPU 队列时间戳重测，同样 11 prompt + 32 生成 token，
解码 640 ms（48.41 tok/s），**GPU 合计 767045 us（原 961741）**：

| 核 | 次数 | 总 us | 均 us | 原均 | 变化 |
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

**q6k_gemvr 现与 q4k_ffn_an 并列最大占比（各约 28%），且几乎没动。**
编译器侧修复对 q4k 族的帮助远大于 q6k。nvcc 的 q6k_gemvr 为 392 us，我们是 1.92 倍。

q6k_gemvr 形状对比：我们 1677 指令 / 8590 stall（均 5.12）对 nvcc 1272 / 3407（2.68）。
超额为 **IADD3 291 对 82（+209）**、LOP3 274 对 144、SHF 152 对 93、MOV 108、SEL 73，
以及 53 条 IMAD.WIDE。IADD3 形状：117 立即数、116 寄存器-寄存器、53 常量 bank
（64 位地址高半修正，每条 IMAD.WIDE 一条）。

**已试并回退**：在 `T6_HALFR` 里把循环不变的 `lane*8` 与 `g*16` 提成命名基址，使共享基址在语法上显式。
IADD3 291→289、stall 8590→**8808（更差）**——CSE 本已共享了能共享的，多出的命名基址反而扰动调度。
地址链是 `(base + 512 + r41 + r42) * stride`，三个顺序加法；要减少需**重结合**
（`(base+512) + (r41+r42)` 深度为 2），而非提升，而 vendored 前端不带通用 `nir_opt_algebraic`。

**下一次尝试的优先级是 q6k_gemvr，不是 q4k_ffn_an**——成本相同、改善更少，且超额集中在一个操作码类。

**在新优先核上重试全局 load 加宽，结论是明确有害。** 8.42 曾以 q4k 证据否决 2-word/8 字节合并（−2%）。
如今 q6k_gemvr 并列第一且**44 条窄 LDG 对 nvcc 的 16 条 LDG.64**，重试有真实理由：
`T6_HALFR` 里的 `uint2` load 没被加宽，因为 `merge_word_loads` 只合并四个一组。

重新加上 2-word 合并与 `bcsel` 对齐分支（后者使 lane 相关的三元基址可证）。机制上成功：
q6k 窄 LDG **44 → 16 加 14 条 LDG.64**，指令 1677→1663。但 stall 8590→8740，
端到端 **repeat 42.25 对 49.12——退化 14%**，而对拍 87 OK、`dialog` `text same`。

**所以该效应既非边际也非某核特有：宽全局 load 的代价远超它省下的 load 条数。**
它们需要对齐的连续寄存器段，约束了分配器，又让调度器可重叠的独立 load 变少——
在重定时 pass 已生效的当下，这种相互作用比首次尝试时严重得多（当时 −2%，现在 −14%）。
**明确关闭，不要再试。**

与 8.44 的对照：**共享** load 合并有益（+1.4%），因为每条窄 LDS 自带地址算术，
而全局 load 本就共享基址对加立即偏移。区别在于窄访问是否携带地址工作，而不是宽度本身。

**q6k 另已量化**：53 条 IMAD.WIDE 基址对对 nvcc 的 16，每条付 13 周期 IMAD.WIDE 加 6 周期高半 IADD3。
其 291 条 IADD3 中 192 条位于内存操作 6 条指令内，确认超额是地址算术。
要减少基址对数量，需让剥常量后的基址在各访问间是同一个 NIR def；
显式命名不变项（8.53）并未达成。

### 8.55 基址对缓存不是杠杆，它的键才是（2026-12-15）

q6k_gemvr 发射 **53 条 IMAD.WIDE 基址对，nvcc 只有 16**，每条付 13 周期 IMAD.WIDE 加 6 周期高半 IADD3。
插桩缓存：**7164 次查找、3032 命中（42%）**，4132 次未命中涉及 2007 个不同基址 def——
且*同一个* def id 最多未命中 53 次。

三次尝试，均已实测：

- **`bp_cap` 8 -> 16**：首次尝试把板子挂死（26 OK、sem timeout）。原因是我的而非硬件：
  **`bp_reg[8]` / `bp_block[8]` / `bp_def[8]` 是定长数组**，只提上限不扩数组就越界写。
  数组扩到 16 后构建正确——但**指令数与 stall 逐字节相同**（q6k 53 IMAD.WIDE / 8590；ffn_an 29 / 8275）。
- **LRU 替换取代 round-robin**（每槽年龄计数，淘汰最旧）：对拍 87 OK、`dialog` `text same`、
  repeat 49.15 对 49.13——**中性**，计数相同。
- 两者均回退；交付缓存仍为 8 槽 round-robin。

**结论：容量与替换策略都无关，所以未命中不是抖动。** 缓存以 `bp_def[t] == bd` 即 **SSA def 身份**为键。
超块循环被展开，每次迭代为同一逻辑基址构造*新* def（`G = W + (lg*nb + sb0 + b)*3360`，b 不同），
于是每次都按构造必然未命中。要跨迭代共享，键必须是*结构性的*——识别 `同一基址 + k*stride`——
而不是更大的表或更好的替换策略。这是 q6k 的下一步具体动作，属于键的改动，不是调参。

### 8.56 重结合确实能收敛基址对——但实现不安全（2026-12-15）

承接 8.55，插桩 scale 下推以查明它为何从不暴露超块常量。所有地址算术都是 **32 位**
（`(size_t)` 转换在 NIR 里并未使其变 64 位），且 peephole *确实*看到 `scale=3360` 带顶层加法 158 次。
阻断条件是 **`src_const(ad, 1, &c2)` 为假**：下标以 `iadd(lg*nb, iadd(sb0, b))` 到达，
`sb0` 是运行期循环变量，故常量 `b` **在下一层**，不在外层加法的任一操作数上。
改为检查两个操作数（不只操作数 1）毫无变化，证实了嵌套。

**加了独立的重结合 pass** `(X + (Y + C)) -> ((X + Y) + C)`（内层加法单用），
放在主优化循环里，使下推与 `peel_const_offset` 随后能看到顶层常量。结构上完全符合 8.55 的预测：

| 核 | IMAD.WIDE | IADD3 | 指令 | stall |
|---|---|---|---|---|
| q6k_gemvr 改前 | 53 | 291 | 1677 | 8590 |
| q6k_gemvr 改后 | **39** | **237** | 1600 | **8067** |
| q4k_ffn_an 改前 | 29 | 232 | 1627 | 8275 |
| q4k_ffn_an 改后 | 29 | **206** | 1588 | 8161 |

**并列第一的核上基址对 53→39、stall −6%——共享是真实的。** 但**对拍崩了：
65 OK / 28 FAIL 且 `dialog` `text DIFFER`**，吞吐 48.78 对 49.15。已回退。

**所以方向已确认，剩下的是正确性 bug，而不是"是否有用"的问题。**
重结合对回绕 32 位加法代数上精确，故故障在与基址共享的交互——
最可能是提升常量改变了 `peel_const_offset` 返回的 def，
使两个逻辑上不同的基址在基址对缓存里相撞或取到错误的立即数。
下次尝试应逐访问核对剥出的基址/立即数对与未提升形式是否一致，而不是只信代数。

**另注**：把该改写放进 `nv_peephole` 的指令遍历*内部*会让后端崩溃（status -1）——
遍历时插入指令。必须用带 `nir_foreach_instr_safe` 的独立 pass。

### 8.57 重结合的收益与 bug 属同一群体（2026-12-15）

对 8.56 的失败做了定位而非猜测。28 个失败**全是 row 路径核**：
`q4k_row`、`q4k_row_k512`、`q4k_row_s32/s63/s10`、`q4k_gemvr_real/rand`、
`q4k_gemv2r_real/rand/b512`、`q4k_c8r_batch/rand`。`q4k_row` 在**字节 2** 就失配——极早、极小的偏移。
这些是带发散 while 循环的 strided（非 packed）核，前文已记它们对地址改写最敏感。

试了两种限制：

- **要求被提升的常量字对齐（`c & 3 == 0`）**，假设是字节级常量扰动了窄 `LDG.U8/U16` 的剥离：
  **无效，仍 65 OK / 28 FAIL**。所以不是字节级常量。
- **只在确切目标模式上触发**——外层加法单用且喂给常量 >= 16 的 `imul`/`ishl`（超块下标）：
  **对拍恢复 87 OK、`dialog` `text same`**——但 **q6k 基址对回到 53、IADD3 291、stall 8590、repeat 49.11**。
  该限制恰好排除了产生收益的那些重结合。

**所以有益的重结合与破坏正确性的重结合是同一集合。** 这比"有个 bug"更锐利：
限制模式无法把两者分开，故修法必须在*收敛后的基址如何被使用*，而不在允许哪些改写。
具体下一步是逐访问核对剥出的基址 def 与立即数对未提升形式是否一致——
尤其在 row 核里，基址随 warp 变化，被提升的常量可能落到为另一行缓存的基址对上。

已回退（受限版本正确但中性，不值其复杂度）。

### 8.58 重结合的四种门控：安全的那些都是中性（2026-12-15）

承接 8.57，试图用门控把有益的重结合与破坏性的分开。全部以全套对拍加 `dialog` 实测：

| 门控 | 对拍 | q6k 基址对 | ffn_an IADD3 | repeat |
|---|---|---|---|---|
| 无（8.56） | **65 OK**、dialog DIFFER | **39** | 206 | 48.78 |
| 被提升常量字对齐（`c & 3 == 0`） | 65 OK | — | — | — |
| 外层加法单用且喂给 `imul`/`ishl` >= 16 | 87 OK | 53 | 232 | 49.11 |
| **函数内无 `align_mul < 4` 的 `load_ssbo`** | **87 OK**、dialog same | 53 | **206** | **49.20** |
| 喂给的 stride >= 1024（仅 packed 2304/3360） | 87 OK | 53 | 232 | 中性 |

**函数级门控正确，且确实把 ffn_an 的 IADD3 从 232 降到 206（stall 8275→8161），
但端到端中性：49.20 对 49.14。** 它还完全跳过 q6k——因为 q6k 的回退路径含字节 load——
于是并列第一的核一无所获。stride >= 1024 的门控无处触发，
这否证了"有益重结合直接喂给大 stride 乘法"的假设。

**另试且无效**：把剥出的基址从 `mark_peeled_dead` 中排除（某 load 保留作基址的 def 仍须发射）。
单独无效，也修不好重结合的破坏——所以那个潜在隐患不是此处的病因。

**结论**：每个恢复正确性的门控都同时去掉了 q6k 的收益，而保留部分收益的那个吞吐中性。
q6k 的收益 specifically 要求在同时含 strided 字节 load 路径的函数内做重结合，而那正是破坏之处。
**该方向仍卡在逐访问的基址/立即数核对上，而不是找更巧的门控。** 全部回退，产物回到 `587b7633`。

**测量注意**：有一次基准超时是因为板子中途重启（串口缓存里出现 UEFI 打印）。
跨重启的读数不可比；该次在干净复位后重跑才下结论。

### 8.59 逐访问核对：每个变化的访问都是字节 load（2026-12-15）

做了 8.57/8.58 要求的核对。插桩 `load_ssbo` 发射，打印每个访问的
`(load def, offset def, 剥出基址 def, 立即数, ncomp, align_mul)`，
在基线与重结合两档各捕获 7164 个访问并比对序列。

**7164 中 1198 个不同，且首批差异全是 `nc=1 am=1`——字节 load：**

| 访问序号 | 基线 (imm, nc, am) | 重结合后 |
|---|---|---|
| 90 | (0, 1, 1) | (**4**, 1, 1) |
| 91 | (0, 1, 1) | (**4**, 1, 1) |
| 94 | (0, 1, 1) | (**16**, 1, 1) |
| 96 | (1, 1, 1) | (**17**, 1, 1) |
| 97 | (2, 1, 1) | (**18**, 1, 1) |

即重结合让原本剥不出的常量在**字节访问**上变得可剥，把其 LDG 立即数移了 4 或 16。
代数上地址不变，故故障在字节路径如何消费"剥出的基址/立即数"对——与 `q4k_row` 在字节 2 失配一致。

**试了直接修法**：当加法喂给 `align_mul < 4` 的 `load_ssbo` 时跳过重结合。
**69 OK / 24 FAIL**——比 65 好但仍崩，说明喂给关系还是*传递的*（加法经由更多加法到达窄 load）。
正确的门控需要传递的窄 load 可达性，或者直接修字节路径的基址/立即数处理。

**该方向现状**：收益确凿（q6k 基址对 53→39、stall −6%），失败群体已识别（立即数被移动的字节访问），
剩余工作有界——门控的传递可达性，或字节 load 的剥离/发射配对。两者都具体，都不是参数搜索。
已回退；产物 `587b7633`，对拍 87 OK，repeat 49.14。

### 8.60 重结合的正确性谜题已解——而收益是中性的（2026-12-15）

两个独立原因，均已找到并修好：

1. **相对字节折叠的位置。** `fold_byte_load` 靠模式匹配地址表达式来提取字节地址。
   把重结合放在同一个 8 轮优化循环*内部*，会在轮次之间重塑这些表达式，使提取失效。
   **改为在循环之前只跑一次**，对拍从 **65 OK 升到 82 OK**，且 `dialog` 报 `text same`。
2. **纯 row 核。** 剩余 5 个失败恰是 `q4k_row`、`q4k_row_k512`、`q4k_row_s32/s63/s10`——
   **不含 IMMA**、经发散 while 循环读字节的核。以"函数含 IMMA intrinsic"为门控后，
   达到 **87 OK / 6 既有失配 / 7 SKIP**，`dialog` `text same`。

所以此前"收益与 bug 同群体、无门控可分离"的结论是**错的**——那是在位置 bug 仍在时测门控的假象。
位置修好后，一个简单的张量路径门控就能干净分离。

**两处修复后的结果**（`a4dd8dfa`）：

| 核 | IMAD.WIDE | IADD3 | stall |
|---|---|---|---|
| q6k_gemvr | 53 -> **45** | 291 -> **250** | 8590 -> **8231（−4.2%）** |
| q4k_ffn_an | 29 | 232 -> **219** | 8275 -> 8247 |

产物小 24 KB。**但吞吐中性**：repeat 49.19 / 49.21 对 49.13 / 49.14、counting 49.78 对 49.77、
long 41.23 对 41.17——全在噪声内。按"不上中性改动"的纪律已回退。

**完整答案**：跨展开迭代的基址对共享是可行且正确的，在并列第一的核上值约 4% 静态 stall，
但**不转化为解码吞吐**。这与本轮反复出现的"静态 stall 不是可靠吞吐预测量"一致。
该方向现以完整解释关闭，而非留一个未解 bug；两条位置/门控教训已记录，供将来任何地址改写参考。

### 8.61 一个被拒绝的核让 attention 慢 2.6 倍：gqa3 与私有数组提升（2026-12-15）

比较两个产物的核*变体*而不只是速度：nvcc 剖面用 `attention_decode_gqa3` **17.5 us**，
我们用 `attention_decode_gqa2` **45 us**——2.6 倍。引擎在 gqa3 存在时优先选它
（`llm.c` 以 `f_gqa3` 为条件），而**我们的 cubin 里没有 gqa3**。

名单说明了原因：`attention_decode_gqa3 decline:shared_cap`，构建日志给出
`shared 68608 exceeds the 48KB sm_87 cap`。**但源码只声明 `__shared__ float sm[8192]` = 32768 B。**

导出该 shader 的共享变量：**每一项都是 `priv_*`**——被提升的私有数组——且成相同大小的对
（512/512、2048/2048、1024/1024、4096/4096、8192/8192…）。
`gqa3_run<G>` 对 G = 1,2,4 各实例化一次；内联后每份副本的小型动态下标数组都是独立变量，
`lower_private_arrays` 把**每一份**都提升为 `len * nthreads` 元素的每线程共享切片。
512 线程下一个 4-float 数组就要 8192 B，几份相加超过上限。**nvcc 把它们放在寄存器里——其 gqa3 用 72 GPR。**

**已试**：在 `lower_private_arrays` 加容量守卫（累加已有共享，若
`have + esz*len*nthreads > 49152` 则跳过提升）。计算正确但**产物逐字节不变**：
不提升后 gqa3 仍编不出来，因为动态私有下标没有寄存器/本地内存的 lowering 路径。故仅守卫不够。

**需要什么**：共享空间打包（合并生命期不相交的提升切片，或去重相同的），
或者小型动态下标私有数组的寄存器/本地内存路径。LDL/STL 编码器已有但溢出未实现。
**修好后的收益：attention 占 GPU 时间 4%，gqa3 快 2.6 倍，故约 2.4% 解码**——
同时补上一个"kudacc 拒绝而 nvcc 能编"的真实能力缺口。

**注意这是能力缺口而非调参问题**：该核不是慢，而是*不存在*，引擎静默回退。
名单诚实记录了 `decline:shared_cap`，这才让它可被发现。

### 8.62 再两处关闭：展开上限不是 gqa3 的阻断因，关键路径优先级更差（2026-12-15）

**gqa3 的拒绝不是展开问题。** 数组是 `float m[G], l[G], s[G]`，由 `for (g = 0; g < G; g++)` 索引，
G 是 <= 4 的模板常量，下标本应折叠掉。把 `.max_unroll_iterations` 4→8 重建：
**gqa3 仍以完全相同的 `shared 68608` 被拒**，核仍缺失。所以提升不是展开上限造成的；
被提升的数组在展开后确实仍是动态下标（运行期 trip count 的 `p0` 循环内的 `s[g]` 更新与 shuffle 归约）。已回退。

**调度器加关键路径优先级更差。** 加了标准 list-scheduling 启发式——
height[k] = 从 k 到 run 尾的最长依赖链，在既有载荷偏好与邻近项之上 `score += height[k]*100`。
对拍 87 OK、`dialog` `text same`，但：

| | 指令 | stall | 均 |
|---|---|---|---|
| q4k_ffn_an 改前 | 1627 | 8275 | 5.09 |
| q4k_ffn_an 改后 | 1627 | 8255 | 5.07 |
| q6k_gemvr 改前 | 1677 | 8590 | 5.12 |
| q6k_gemvr 改后 | 1677 | 8577 | 5.11 |

**stall 几乎没动（−0.2%）而吞吐下降：repeat 46.93 对 49.13（−4.5%）、long 39.60 对 41.17（−3.8%）。**
优先高链会把它们聚在一起，这与实测 stall 下限所需正相反——独立工作必须在依赖指令*之间*，而不是其后。已回退。

**stall 差距的现状**：调度器的排序启发式已两个方向都测过（仅邻近、邻近+高度），当前那个更好。
剩余 2.2 倍 stall 比不是优先级函数问题，而是 run 边界问题（SHFL/IMMA/BAR，已关闭）加上真实依赖链长度。

### 8.63 gqa3 能编出来，但没有共享打包就无利可图（2026-12-15）

8.61 认定 gqa3 的拒绝源于私有数组提升。**廉价绕法已端到端实测，净负面。**

缩小 `GQA3_SMEM` 会减少声明的共享、让核挤进 48KB。但它同时减少 warp 数，
因为引擎按 `w = (GQA3_SMEM - 3) / (G * (hd + 3))` 推导。实测：

| GQA3_SMEM | w | 共享合计 | 是否发射 | repeat |
|---|---|---|---|---|
| 8192（交付） | 16 | 68608 | **否**（回退 gqa2） | **49.11** |
| 4000 | 14 | 51840 | 否 | — |
| 3300 | 12 | 49040 | **是** | 48.71 |
| 2048 | 7 | 44032 | **是** | 48.37 |

**关键测量：提升开销是常数 35840 B，不随发射线程数变化**——切片分配用的是*烘焙*的 workgroup 尺寸，
所以缩小发射并不缩小它。这把 `GQA3_SMEM` 限在 3328、w 限在 12。

w=12 与 w=7 时 gqa3 确实编出并通过（87 OK、`dialog` `text same`），
但**比 gqa2 回退更慢**：48.71 与 48.37 对 49.11。nvcc 的 17.5us 是在 w=16 测的；
该算法的优势撑不过 warp 削减。

**所以能力缺口真实，但廉价修法不是修法。** 正解是共享空间打包——
三个 `gqa3_run<G>` 实例位于互斥分支，其提升切片本可共用一份分配，
把 35840 降到约 12000，从而保住 w=16。那是带生命期分析的编译器特性，不是源码常量。

**另值得记录**：失败关闭的覆盖闸门在此两次发挥作用——先以
`ledger stale: 'attention_decode_gqa3' emitted ... but registered decline:shared_cap` 拒绝构建，
再在 S=4000 仍不合时以 `requested ... but not emitted` 拒绝。名单让缺口与部分成功都可见。

三个文件均已回退（核源码、引擎 `w` 推导、名单）；产物 `587b7633`。

**源码级绕法同样不可用。** 把 `m/l/s` 从 `gqa3_run<G>` 提到核里（三个实例共用一份 len-4 数组）
再加 `GQA3_SMEM 6144`，合计恰好 49152B 且保住 w=16。已实现：前端以
**`device pointer arg with unknown target` 拒绝**——kudacc 不能把局部数组作为指针参数传给
`__device__` 函数，因为无法证明目标不是设备内存。已回退。

所以两条廉价路线都被实测关闭：缩小缓冲损失太多 warp（8.63），跨实例共享数组在源码里表达不出来。
**修法必须在编译器侧做共享空间打包**——合并互斥的 `gqa3_run<G>` 分支的提升切片。
这是该约 2.4% 的唯一剩余路线，且是有界特性：对提升的共享变量做生命期分析，然后复用偏移。

### 8.64 共享空间打包让 gqa3 满 warp 上线：长上下文 +11%（2026-12-16）

实现了 8.63 要求的打包，作为共享 explicit-IO  lowering 之后的一个 pass：

- 收集每个 `nir_var_mem_shared` 变量的字节偏移与自然尺寸；
- 全局编号指令，记录每个变量首/末 `load_shared`/`store_shared` 访问位置；
- 按首次访问排序并贪心分配偏移，**访问区间不相交时允许字节范围重叠**（候选按 16 字节对齐）；
- 改写每个访问的 `nir_intrinsic_base` 与每个变量的 `data.location`，再下调 `info.shared_size`。

三个互斥的 `gqa3_run<G>` 分支现在共用其提升切片，于是
**`attention_decode_gqa3` 以原始 `GQA3_SMEM = 8192`、w = 16 发射**——不改源码、不减 warp。
原本干脆不存在的核现在存在，引擎会选它。

| 用例 | 改前（gqa2 回退） | 改后（gqa3） | 收益 |
|---|---|---|---|
| repeat | 49.15 | **49.24** | +0.2% |
| counting | 49.77 | 49.69 | −0.2% |
| **long（1000 tok）** | **41.17** | **45.73** | **+11.1%** |

**长上下文收益才是重点**：attention 开销随上下文增长，gqa3 的 2.6 倍优势在 1000 token 上累积，
短用例几乎无感。这是自常量掩码 select 折叠以来最大的单项收益。

对拍 87 OK / 6 既有失配 / 7 SKIP，`dialog` **`text same`**，宿主 46 + 185 PASS，
kcaps ALL PASSED，覆盖 **33/33**。三个宏档都能构建（tensor `01080a08`、portable `a7faac5f`、
divshfl `bee5119c`）。

**三个名单文件都需要更新**，且覆盖闸门逐一拦住：先以
`ledger stale: gqa3 emitted ... but registered decline:shared_cap` 拒绝 tensor 名单，
再对 `ops_all.kernels` 同样拒绝（其 qc 列本就写 `emit`）。失败关闭的闸门让声明在各档间保持诚实。

### 8.65 gqa3 能编但比 nvcc 慢 3.9 倍；常量缓存需要前奏（2026-12-16）

打包落地后重测剖面（32 token、ctx 512）。**我们的 gqa3 均 68.3us，nvcc 17.5us——3.9 倍。**
在这个短上下文下它也慢于我们自己的 gqa2（45us），这解释了为何 32-token 的 GPU 合计升到 828674us
而 1000-token 跑改善 11%：gqa3 的 block-per-KV-head 复用要在长 `plen` 下才划算。

gqa3 形状对比：我们 4629 指令 / 22552 stall 对 nvcc 4040 / 10875。超额是
**MOV 777 对 150、SEL 679 对约 0**，外加 LDS.128 119 / STS 102 而 nvcc 用 LDG 242。
这正是同一个提升问题：小型动态数组在我们这里住**共享**、在 nvcc 住**寄存器**，
于是我们付共享流量及其周边的 move。打包解决了*被拒*；*速度*要把这些数组搬出共享。

**试了持久常量缓存**——`s_reg` 把每个常量都物化进临时 scratch，故 gqa3 里 `MOV R, 0x1` 出现 159 次。
在第二次使用时把常量缓存到 SSA 峰值之上的寄存器，使 gqa3 MOV 777→599、指令 4629→4451、
stall −4.7%、产物小 45KB。**但对拍崩到 42 OK / 51 FAIL。** 原因：持久 MOV 发射在*第二次使用处*，
于是某条路径若不经该处就到达后续使用，会读到未初始化的寄存器。正确版本必须把常量 MOV 发射在
**入口块**，这需要提前知道常量集合（一个 pre-pass），而不是在使用处惰性分配。已回退。

**净结果**：打包收益成立（long +11.1%），gqa3 的下两个杠杆现已精确——
把提升数组搬进寄存器/本地（那 3.9 倍），以及在前奏里提升重复常量（MOV 超额）。
两者都是有界编译器特性，且有实测目标。

### 8.66 两个看似收益的寄存器改动其实不成立：发射期 `c->used[]` 已失效（2026-12-16）

**同一 `repeat` 用例重测 nvcc 参考：98.44 tok/s**（26 prompt tok、64 gen tok、prefill 242 ms、
decode 640 ms、finish=length）。我们 49.27（prefill 499 / decode 1279）。差距是**prefill 与解码一致的
2.0 倍**，所以是系统性的，不是某一个核。100 tok/s 基本就是 nvcc 的水平，可达。

从 cubin 的 `.text.<kernel>` 节头（`sh_info` 高字节）读寄存器数：

| 核 | 我们 | nvcc | 共享 B | 每 SM 块数 |
|---|---|---|---|---|
| q4k_ffn_an | 88 | 60 | 16960 | 寄存器限 1（共享允许 2） |
| q4k_gemvr | 96 | 60 | 35072 | **共享**限 1 |
| q6k_gemvr | 112 | 76 | 41480 | **共享**限 1 |
| q4k_gemvc8r | 144 | 109 | 35072 | 共享限 1（block 256） |
| attention_decode_gqa3 | 80 | 72 | 512 | 寄存器限 1 |

**占用率要逐核判。** 此前"占用率不是瓶颈"来自 lm_head：它的共享把它钉在每 SM 一块，寄存器怎么降都
不变。`q4k_ffn_an` 不同：共享 16960 B 允许两块，512 x 88 = 45056 只放一个，512 x 64 = 32768 放两个。
所以对 ffn_an（和 gqa3）寄存器确实是限制项，我们只有 nvcc 一半常驻 warp。而 q4k_gemvr / q6k_gemvr /
c8r 是共享限制，**nvcc 也只有每 SM 一块**——占用率确实不是它们的差别。共享与寄存器必须一起算。

**两个分配改动看着是收益，其实不是。** 两者都把发射期的分配挪进了寄存器扫描：

1. 基址对缓存：改走 `alloc_run`，不再永远分配在 `c->max_reg` 之上——实测每核 -16 寄存器
   （ffn_an 88 -> 72、gemvr 96 -> 80、q6k 112 -> 96、c8r 144 -> 128）。
2. IMMA 片段窗口：改为在第一条 IMMA 处扫描空闲段按需放置，不再预留在 `first_alloc` 里、位于所有 SSA
   值之下——再 -8（ffn_an 72 -> **64**、gqa3 -> 64）。

**两者都不成立，已回退。** `assign_registers` 会对*所有* def 按排序后的活跃区间做一次线性扫描预分配，
区间结束即释放 `c->used[]`。等到发射期，`c->used[]` 只反映那次扫描的尾部——大多数寄存器读起来是空闲，
其实属于发射期仍要写的 def。因此任何发射期的 `alloc_run` / `used[]` 扫描都会压在活跃 SSA 值上。板端
证实了这一点：opseq 崩到 **1 OK / 0 FAIL / 101 SKIP**，第五个用例起 `sync rc=709`。寄存器数字是真的，
产物是坏的。**发射期绝不能从 `c->used[]` 分配**——要么在 `assign_registers` 之前预留（`first_alloc`
和旧的相对 `max_reg` 的基址分配正是这么做的），要么扩展区间模型让扫描看到完整活跃范围。

两个变体里 `bp_cap` 8 -> 4 都给出完全相同的寄存器数和更大的产物，所以容量不是寄存器瓶颈。

**本轮其他关闭项**（除注明外均过 opseq 87 OK / 6 既有 FAIL / 7 SKIP 与 dialog `text same`）：

- `s_reg` 对常量 1 返回 `NV_ONE_REG`（序曲已为 IMAD.WIDE 乘数物化它）：gqa3 指令 4451 -> 4096、
  MOV 777 -> 614。repeat 49.31 / long 45.70——**吞吐中性**，作为代码体积收益保留。
- `nv_retime_straight` 无关指令发射下限 2 -> 1：574 条 delay=2 变 476 条 delay=1，静态 stall -447。
  repeat 49.27 / long 45.70——**中性**，**保留**。与上一条一起说明静态 stall 不是这些核的运行期指标。
- **8 字节对齐的 2 字（LDG.64）全局加载合并**在 ffn_an 复现了 nvcc 的 `LDG.64 x 16` 模式，代价
  **-14%**（49.27 -> 42.34）。已回退。与此前关闭一致：宽 load 要对齐连续寄存器段，约束分配器并减少
  可重叠的独立 load 数。
- **NIR 层加载提升**使它触及的 20 个核静态 stall 全部上升（c8r 18296 -> 18703）。已回退。实现注记：
  `nir_builder_instr_insert` 会重跑 `add_defs_uses`、重复所有 use-list 条目；块内移动指令要用裸
  `exec_node` 重链。
- `(x + C) & M -> (x & M) + C` 掩码交换：ffn_an 无变化，别处 +71 KB。已回退。
- 常量集合除法分派：从不触发——运行期除数是核参数 intrinsic，不是常量选择。已回退。
- ffn_an 运行期 `b` 循环源码按 2 展开：我们指令 1627 -> 3351、LDG 39 -> 111，而 nvcc 该核**总共 41 条
  LDG**。nvcc 没有展开，它是更宽（528 B/线程对我们 240，指令数相同）。已回退。前端不支持
  `#pragma unroll`；宏体里声明遮蔽循环下标的局部变量会破坏 kfe 作用域（`s107 undeclared`）。
- q6k_gemvr 的 SEG 32 -> 16 把共享 41480 -> 20744，但寄存器（88）仍把它钉在每 SM 一块，而 nvcc 那里
  也是一块。已回退。
- 布尔掩码往返：ffn_an 94 条 SEL 里 48 条是 `SEL Rd, RZ, 0xffffffff, P0` 掩码物化，nvcc 约 2 条。
  对 `ine/ieq(mask, 0)` 的 NIR 折叠从不触发——往返在 `b32csel` 条件里，需要发射层"仅作条件"分析才能
  跳过 `bool_from_pred`。未继续。


**发射几何扫描（已验证产物 `fa2a8aad`，同一上电周期，`repeat`）**：基线 49.29 tok/s；
`KUDA_GEMV_WARPS=128` 49.34（中性——N=2048 本来就给 128 warp）；**64 -> 34.82（-29%）**；
**32 -> 20.90（-58%）**。损失与 SM 覆盖成正比：block 512 时 cap 64 给 grid 4、cap 32 给 grid 2，
一半 / 四分之三的 SM 空转。更少 warp 各走更多行组**换不回**损失的并行度——摊销方向在"只改 cap"
这一形式下被证伪。常驻 warp 由 `warps = N/rpw` 固定，`rpw=16` 被 IMMA m16n8k64 的 M=16 行形状锁定，
所以这里封顶占用率的不是资源而是 grid。

**块大小无关，只有总 warp 数起作用。** 让 block 旋钮真正生效后重跑（第一轮扫描的 `set -- $CB` 在
zsh 下不做词分割，四次其实都用了 block 512）：cap 128 / block 256 -> **49.35**、cap 64 / block 256 ->
**34.82**、cap 64 / block 128 -> **34.83**、cap 32 / block 128 -> **20.89**。与同 cap 下 block 512 的
读数完全一致。吞吐只是 warp 数的函数——128 warp 49.3、64 warp 34.8、32 warp 20.9——所以该核是每 warp
延迟受限，发射几何这条杠杆已完全关闭。

### 8.67 嵌套三元指针 lowering 是必要但不充分：c8r2 挂死（2026-12-16）

`q4k_gemvc8r2`（可选 int16 激活 prefill，`LLM_Q4K_I16`）原被 `pointer_model` 拒绝，因为 `eindex` 只
处理*单层*局部数组指针三元，而该核用的是 `v = (n & 1) ? ((n >> 2) ? od1 : od0) : ((n >> 2) ? ev1 : ev0)`。
加上递归处理（`larr_sel_ok` + `emit_larr_sel`）后它能出核，生成的 GLSL 也正确：
`((s61 & 1) != 0) ? (((s61 >> 2) != 0) ? s55[0] : s53[0]) : ...`。

**但出核后挂死**：`ga10b: sem timeout want=629 got=628 last=q4k_gemvc8r2`，上下文损坏后级联——opseq
掉到 77 OK / 6 FAIL / **19 SKIP**。能出核不等于能跑。已回退前端改动、台账条目（回到
`decline:pointer_model`）与两个 opseq 用例；产物回到 md5 `fa2a8aad73f1fb869f6405af795b3eb0`，
87 OK / 6 FAIL / 7 SKIP。

**对覆盖门控的教训**：台账写 `emit` 的依据必须是该核通过 opseq，而不是前端不再拒绝它。嵌套三元
lowering 本身是真实的能力缺口、值得保留，但必须与 c8r2 挂死的定位（很可能是被提升的私有数组周围的
屏障发散）一起落地，不能先于它。

### 8.68 已验证产物的干净队列时间戳剖面（2026-12-16）

`devcmd /dev/gpu prof on|reset|dump`，`--prompt Count --ctx 512 --tokens 32 --ignore-eos`，不带
`--prof`（它逐 launch 同步会放大小核并把 harness 拖到超时）。产物
`fa2a8aad73f1fb869f6405af795b3eb0`，**3244 次发射、812662 us**（submit 57700、drain wait 747348），
GPU release span 847268 us，时间戳错误 0。

| 核 | 次数 | 总 us | 均 us | 占比 |
|---|---|---|---|---|
| q4k_ffn_an | 512 | 217801 | 425.4 | 26.8% |
| q6k_gemvr | 288 | 216108 | 750.4 | 26.6% |
| q4k_gemvr | 768 | 90323 | 117.6 | 11.1% |
| q4k_gemvc8r | 96 | 89613 | 933.5 | 11.0% |
| q6k_rowr | 41 | 56103 | 1368.4 | 6.9% |
| q4k_gemv3r_rope_an | 256 | 42582 | 166.3 | 5.2% |
| q4q6k_gemv3r_rope_an | 224 | 42419 | 189.4 | 5.2% |
| attention_decode_gqa3 | 672 | 27052 | 40.3 | 3.3% |
| q4k_gemv2r | 96 | 26892 | 280.1 | 3.3% |

`q4k_ffn_an` 每次读一层的 gate+up：2 x 8192 行 x 8 个 q4_K 块 x 144 B = 18.87 MB，所以 425.4 us 是
**44.4 GB/s**，而本板 lm_head 显示的天花板约 97 GB/s（92.45）。最大的核只跑到可达带宽的 46%；
nvcc 同形状 212 us 约 89 GB/s，即贴着天花板。所以差距是在飞加载数，不是搬运字节数。

注意离群值：q6k_rowr max 5.32 ms 对均 1.37 ms、q4k_gemvc8r max 7.26 ms 对均 0.93 ms。这些长尾是
干扰不是核成本——用均值和直方图，不要用 max。

**Harness 注记**：板端测试的终态失败标记必须只作用于被测命令的输出窗口。把它用到启动窗口会被无害的
UEFI 打印（`Rail: MEMIO rail config not found`、`vrmon node not found`）误判中止；第一次剖面尝试正是
这样死的。

### 8.69 逐核差距定论：同样 3244 次发射，总计 2.06 倍（2026-12-16）

两个产物都用 `devcmd /dev/gpu prof` 在同一用例（`--prompt Count --ctx 512 --tokens 32 --ignore-eos`）、
同一引擎、同一发射次数下取剖面。**我们 812662 us，nvcc 394374 us = 2.06 倍。**

| 核 | 次数 | 我们均 us | nvcc 均 us | 比 | 差 us | 占差距 |
|---|---|---|---|---|---|---|
| q4k_ffn_an | 512 | 425.4 | 212.5 | 2.00x | 109004 | 26% |
| q6k_gemvr | 288 | 750.4 | 392.0 | 1.91x | 103220 | 25% |
| q4k_gemvc8r | 96 | 933.5 | 251.2 | 3.72x | 65501 | 16% |
| q4k_gemvr | 768 | 117.6 | 67.0 | 1.75x | 38833 | 9% |
| q4k_gemv3r_rope_an | 256 | 166.3 | 58.7 | 2.83x | 27554 | 7% |
| q4q6k_gemv3r_rope_an | 224 | 189.4 | 67.7 | 2.80x | 27265 | 7% |
| attention_decode_gqa3 | 672 | 40.3 | 17.5 | 2.30x | 15288 | 4% |
| q4k_gemv2r | 96 | 280.1 | 123.6 | 2.27x | 15026 | 4% |
| q6k_gemvc8r | 16 | 1033.7 | 289.3 | 3.57x | 11911 | 3% |
| rope_qk | 32 | 207.1 | 13.1 | **15.8x** | 6208 | 1.5% |
| q6k_rowr | 41 | 1368.4 | 1633.0 | **0.84x** | -6851 | 我们更快 |

前四个占**差距的 76%**。解码大核聚在约 2 倍；融合/c8r 的 prefill 变体更差（2.8-3.7 倍）。`rope_qk`
15.8 倍是结构性离群，值得单独查，但只占差距 1.5%。`q6k_rowr` 是我们唯一快过 nvcc 的核。

**最大核的带宽核算**：q4k_ffn_an 每次搬 18.87 MB，所以 425.4 us = 44.4 GB/s，对 nvcc 212.5 us =
88.8 GB/s，本板天花板约 97 GB/s。nvcc 贴着天花板，我们在 46%。差距是在飞加载数：ffn_an 与 q6k_gemvr 的
`maxLDGrun` 是 **2**（q4k_gemvr 是 4），因为 IMMA 不在调度器可移动集合里，把每个 run 都截断。

**地址锥提升已试并回退。** 把每条 load 连同它的传递地址锥一起移动（此前"上提无效"注记所要求的细化）
光是能编译就修了三处：use 检查必须在锥收齐*之后*做（否则互相引用的成员彼此否决）；插入锚点本身不能是
锥成员（移动它会让后续插入所依赖的节点脱链——这正是后端崩溃的原因）；共享地址必须允许喂多条 load。
三处都修好后，ffn_an 与 q6k_gemvr **逐字节不变**（该 pass 在那里不触发），q4k_gemvr 反而更差
（maxLDGrun 4 -> 2、stall 5900 -> 5970）。已回退。

同样按中性回退：按支配关系门控的跨块基址对复用（只有一个核 -2 条 IMAD.WIDE——计算块很少支配复用点），
以及 `((X+C)+Y) -> ((X+Y)+C)` 常量旋转（q6k IMAD.WIDE 53 -> 49、IADD3 291 -> 280，但 c8r IADD3
690 -> 779 且 stall 上升）。

### 8.70 剩余杠杆的精确规格：把 IMMA+NOP 作为整体调度（2026-12-16）

便宜的杠杆现在都已实测关闭（8.66-8.69）。差距是在飞加载数，原因是结构性的：`s2class` 对 IMMA(0x037)
和 NOP 都返回 -1，所以**每条 IMMA 和它五条填充 NOP 中的每一条都会截断调度器的 run**。ffn_an 与
q6k_gemvr 的 `maxLDGrun` 是 2。nvcc 把一个 q4_K 块的八条 `uint2` 读全发在第一条 IMMA 之前；我们根本
表达不出这个顺序。

**IMMA 与 SHFL 的区别。** 三次让指令跨越 SHFL 的尝试都失败（87 -> 43 -> 25 OK），因为 SHFL 是*跨 lane
通信*，而被屏蔽区域里的 warp 集体时序没有被建模。IMMA 不是通信：它读每 lane 的 A/B 片段、写每 lane 的
D。围绕它重排只改时序，不改哪些 lane 参与——**前提是该区域收敛**。

**设计**（尚未实现）：
1. 预计算分组：每条 IMMA 加它五条 delay=15 的 NOP 是一个 6 指令的不可分单元（填充存在是因为 IMMA 的
   82 周期结果延迟超出 4 位 delay 字段；拆开就破坏延迟覆盖，所以必须整组移动）。
2. 在指令流上计算 BSSY/BSYNC 嵌套深度。只有当整个 run 处于深度 0 且不含带守卫谓词的指令时，才把该组
   纳入可移动集合——这就是收敛、全 warp 的条件。
3. 给该单元 class 3，`s2sets` 取成员读写的并集（NOP 不贡献），结果就绪时间为发射 + 82。先调度单元，
   再在 `s2retime` 之前展开回指令。
4. load 保留 +20000 优先级，于是它们像 nvcc 一样成批排在张量单元之前。

**必须尊重的风险**：run 上限（96）现在数的是单元不是指令，所以一个 run 覆盖更多代码；
`nv_retime_straight` 与 run 出口 live-out 覆盖必须在展开之后运行。SHFL 的失败表明收敛条件写错会造成
大面积数值错而不是挂死，所以 opseq 必须逐核核对，不能只看总数。

**已实现并实测——被证伪（2026-12-16）。** 两种形式都构建并测过：

- *固定槽锚点*（组保持原下标，load 绕它排布，带截止期约束使喂给它的指令排在它之前）：`maxLDGrun`
  仍为 2，每个核静态 stall **上升**（ffn_an 5931 -> 6575、q6k 6392 -> 7327、q4k_gemvr 5900 -> 6357）。
  把第一条 IMMA 钉在原槽位，它前面就没有空间容纳后面的 load——组必须*移动*。
- *可移动单元*（组作为一个调度单元，重定时前展开回指令；`s2retime` 扩展了 fixed 掩码，使填充保持自身
  间距、IMMA 按 82 周期建模）：结果相同——窗口不变、stall 上升（ffn_an 6631、q6k 7327）。已回退。

**MLP 归因需要限定。** 改用"第一条张量指令之前发出的 load 数"而不是连续 LDG 数来量：q4k_ffn_an 是 9
（nvcc 28），但 **q6k_gemvr 是 48，nvcc 只有 26**——q6k 在飞 load 比 nvcc 还多，却仍慢 1.91 倍。所以
在飞 load 数不是 q6k 的约束，而且 `maxLDGrun` 本身就是错的指标（两条 load 之间夹地址算术会打断连续
run，但并不减少重叠）。

q6k 与 nvcc 的真正差别是**不同 64 位基址计算的个数**：53 条 IMAD.WIDE 对 16 条，每条付 13 周期加一条
6 周期高半 IADD3，291 条 IADD3 里 192 条落在内存操作六条指令内。nvcc 做到一个基址加 LDG 立即偏移；
我们每次访问都重建基址，因为剥常量后的基址每次都是不同的 NIR def。这是地址链的*深度与重复*，不是在飞
数量——与此前"解码吞吐跟随地址依赖深度而非指令数或搬运字节数"的结论一致。

**基址对个数：操作数顺序探测（2026-12-16）。** 逐核打点基址对缓存后问题形状很清楚：
**q6k_gemvr 140 次访问 / 122 个不同基址，几乎全部 `imm=0`**——peel 什么都剥不出来，于是每次访问都重建
64 位基址。q4k_ffn_an 是 39 / 22，八条 `uint2` 各带自己的基址，而不是一个基址加 0/512/1024/1536 偏移。

两条把埋藏常量暴露出来的 peephole 规则（`(x+C)*K -> x*K+C*K` 与 `(X+c)&~3 -> (X&~3)+c`）都只探测内层
iadd 的 `src[1]`，而 NIR 的操作数顺序并不规范。两侧都探测的结果：

- **分配律规则，两侧顺序：安全但对解码中性。** opseq 87 OK / 6 FAIL / 7 SKIP，宿主门控全绿。它改了 9 个
  核、-1..-22 条指令，但 **q4k_ffn_an、q6k_gemvr、q4k_gemvr 逐字节不变**，所以解码不可能动。再放宽
  （去掉单使用守卫，让 CSE 合并重复的加法）：q6k +1 指令、+225 stall，基址对个数不变。两版都回退。
- **掩码规则，常量在 `src[0]`：有真实削减但不成立。** q6k IMAD.WIDE 53 -> 43、q4k_gemvr 30 -> 23、
  产物小 11 KB——而 opseq 崩到 **68 OK / 25 FAIL**，q4k GEMV 全族结构性地址错（`maxrel=1`、
  maxULP ~1e8、从字节 0 就不同）。给加数加单使用守卫后产物**逐字节相同、失败也相同**，说明命中的本来就
  是单使用：是重写本身在这里不安全，不是共享加数的相互作用。该恒等式在 32 位算术里是精确的，所以缺陷在
  重写的下游（可证对齐性喂给 `merge_word_loads`，或 `mark_peeled_dead` 跳过了仍被需要的加数），未能定位。
  已回退；不找到该机理不要重新套用。

**交叉引用：MLP 是有记录的大改，不是调度补丁。** 此前那轮调查（"load 寄存器复用与 FFMA 累加链 WAR"）
已经逐层定位了 load 发不成串的原因：(1) load 目的寄存器被复用，相邻 load 带 WAR/WAW；(2) 只禁止 load
区间之间复用毫无变化，因为结果被立即消费、区间根本不会同时出现在 `active[]`；(3) 延长活跃区间确实让
寄存器分离，但 `maxLDGrun` 仍是 2-3；(4) 真正的钉子是 load 目的寄存器**同时被串行 FFMA 累加链当源读**，
WAR 把每条 load 压在该链之后。解耦要求累加器与 load 目的完全不共享寄存器——等于窗口内基本不复用。
当时构建的列表调度器加延长区间**上板即 trap**（71 OK / 6 FAIL / 22 SKIP、`trapped addr=80000000`、
llm 17.95 对 19.04）。而且 portable 档曾把 `maxLDGrun` 提到 9，端到端 3.60 对基线 3.67——**中性偏负**，
所以即便做成也未必有收益。

上面的 IMMA 分组尝试是同一问题的部分做法，失败与该记录一致。应把 MLP 视为需要"窗口内几乎不复用寄存器
+ 完整隐式操作数模型 + 发射层调度"三者同时到位，并在继续投入前先设计一个能单独验证 MLP→吞吐的最小
隔离核。

**本轮收口（2026-12-16）。** 本轮没有任何改动带来已确认的吞吐收益，因此按既定规则把代码树退回定档
基线：编译器与 `llm.c` 的 diff 为空，产物重编后与 **`01080a08ba0f2d989d874841911b3fdc`**（2752272 B，
tensor+divshfl 交付档）逐字节一致。实验记录留在文档，不进代码。

收口时在重编的定档产物上已验证：opseq **87 OK / 6 FAIL / 7 SKIP**（6 个为既有容差集）、repeat
**49.25 tok/s**（prefill 500 ms / decode 1279 ms）、long **45.74 tok/s**（1000 token、decode 21839 ms）、
dialog `text same`、宿主门控全绿（scope / codegen / pack、coverage 33/0、kcaps 契约与 profile 一致性）。
nvcc 同一 repeat 用例：**98.44 tok/s**。

**另有一条杠杆先做解析核算再放弃，未花板端时间**：q6k 单条 `acc` FFMA 链是 8 块 x 2 半 x 32 lane =
512 次串行加，按 FFMA 4 周期延迟约每行组 2048 周期。一次调用约 468750 周期（750 us @ ~625 MHz），
所以该链只占 **0.4%**——拆成独立累加器不可能推动吞吐。记录在此，避免"打断累加链"这个显而易见的想法
在错误前提上被尝试。

本轮增加的是测量而非速度：同发射次数下的逐核差距定论（8.69）、把 ffn_an 定在可达带宽 46% 的带宽核算、
占用率逐核判据（共享与寄存器一起算，8.66）、基址对打点显示 q6k 140 次访问 122 个不同基址，以及使两个
看似成立的寄存器收益作废的发射期 `c->used[]` 约束。每条试过的杠杆都连同机理与数字记录在案，下一轮从
前沿出发而不是重新推导。

### 8.71 LOP3 融合做成了、正确了，而且*更慢*——指令条数不是约束（2026-12-16）

此前的归因说 IADD3/LOP3/SHF 超出是**digit 表构建的反量化位运算**，不是地址算术。在编码器处证实：
`nv_lop3` 接受三个源加一个 LUT，但所有调用点第三源都传 `nv_zero()`——后端每个二元布尔运算发一条 LOP3，
从不融合。digit 表里满是 `(l & 0x0f0f0f0f) | ((hh<<4) & 0xf0f0f0f0)`，这本来就是*一条*以掩码为第三输入
的 LOP3。

按已有 `imma`/`prmt`/`ffma` 的同样方式向 vendored NIR 加了 `lop3` intrinsic，并加了折叠四种形状的
peephole。**两个编码陷阱，都是靠对拍失败发现的：**

1. 立即数放在**第三**源会让 `encode_alu` 交换 src1/src2（form 2），从而重排 LUT 输入。要显式把常量放
   src1。第一版：61 OK / 32 FAIL。
2. LUT 必须按"常量在 src1"的顺序置换，即下标 `a*4 + m*2 + b`，不是 `a*4 + b*2 + m`。正确表：
   `(a&m)|(b&~m)` 0xE2、`(a&m)|b` 0xEA、`(a|b)&m` 0xC8、`(a^b)&m` 0x48。用未置换的值：54 OK / 39 FAIL。

两处都修好后：**opseq 87 OK / 6 FAIL / 7 SKIP**、dialog `text same`、宿主门控全绿、产物小 76 KB。
真实削减：q4k_gemvc8r LOP3 549 -> 421、gqa3 473 -> 361、ffn_an 304 -> 264、q4k_gemvr 261 -> 224。

**而且更慢。** 单形状版：repeat 46.75 对基线 49.25（**-5%**）、long 45.91 对 45.74。通用版：
repeat **46.35（-5.9%）**、long **43.20（-5.6%）**。两版都回退，产物回到
`01080a08ba0f2d989d874841911b3fdc`。

**机理，而且可推广到本轮所有结果。** 这些核是延迟受限而非发射受限：ffn_an 每次调用约 265625 周期，
而每波发射工作量约 25600 周期——延迟约为发射的 10 倍。每条被删掉的 ALU 指令还顺带携带约 6 周期的*偶然*
间距，让在飞 load 得以完成；32 处融合就抹掉约 384 周期的这种遮蔽。调度器的周期模型**没有 load 延迟项**
（load 只为正确性由记分板跟踪），所以它既不保留也不刻意制造这种遮蔽。这与此前记录的案例一致：为省寄存器
删掉两条 S2R，同时失去它们顺带的写屏障覆盖，吞吐反而下降。

⇒ **在这个后端上，减少指令条数不是优化。** 约束是每 warp 的访存延迟，前沿是让调度器建模 load 延迟并把
独立工作放进它的阴影里——不是更少指令、更少寄存器或不同发射几何。今后任何"这能省 N 条指令"的提案，
在实测之前都应先假定中性偏负。

### 8.72 已确认收益：调度器的 load 消费者惩罚窗口只有 6 槽（2026-12-16）

8.71 确立这些核是延迟受限，且调度器周期模型没有 load 延迟项。可直接落地推论：`nv_schedule_runs` 会惩罚
把消费者排得离生产者太近，但窗口对**所有生产者类都是 6 槽**。ALU 结果 6 周期就绪，所以 6 槽对 ALU 合适
——对延迟约 400 周期的 load 则远远不够。6 槽内惩罚根本跨不过 load 阴影，调度器也就没有理由用独立工作
去填那段阴影。

**改动**：只对 load 生产者（`cls[p] == 2`）把窗口放宽到 64 槽，ALU 与谓词生产者仍为 6，惩罚随窗口缩放。
纯排布改动——指令数不变（ffn_an 1627、q6k 1677、q4k_gemvr 1546），静态 stall 基本不变（+37 / +18 / +9）。

**实测，全门控通过**（产物 `9338388e6955a663f189320d5a34fb4d`）：

| 用例 | 定档基线 | load 窗口 64 | 变化 |
|---|---|---|---|
| repeat（64 tok） | 49.25 | **52.52** | **+6.6%** |
| long（1000 tok） | 45.74 | **48.55** | **+6.1%** |
| opseq | 87 OK / 6 FAIL / 7 SKIP | 87 OK / 6 FAIL / 7 SKIP | 同一集合 |
| dialog | text same | text same | 相同 |

窗口 32 与 96 的产物与 64 **逐字节相同**：惩罚随距离单调、所有 load 共享同一窗口，所以该区间内候选
argmax 不变。起作用的是离开 6，而不是具体取值。

**为什么这条成了而别的都没成。** 本轮其他杠杆改的都是*指令数*、*寄存器数*或*发射几何*——都不是约束。
这条改的是*独立工作相对 load 的位置*，那才是约束。它是第一条直接打在每 warp 访存延迟上的改动，而且是
两行打分改动，不是重构。

**run 上限 96 -> 192 中性**（数组同步放大，opseq 87 OK）：repeat 52.51、long 48.56——与 96 相同。
热 run 本来就短于 96，所以更宽的窗口已有足够空间。回退到 96。这与此前独立关闭 96 -> 384 的结论一致。

**机理交叉核对**：已记录的调度分析指出独立工作必须在依赖指令*之间*而非其后，而关键路径优先级掉 4.5%
正是因为它把长链聚在一起。放宽 load 消费者窗口做的正相反——把消费者推开、让无关工作填进空隙——所以
它在这里有收益而优先级重排有损失。同一记录还指出 nvcc 在 79 对固有 `SHF -> LOP3` 两步提取上的优势是
在两者之间交错别的工作，而我们被 run 边界阻止；load 窗口是第一条能在 run 内制造这种交错的杠杆。

**两条细化实测中性，已回退。** 按 load 种类分窗口（LDG 64、LDS 8，物理依据是共享延迟约 30 周期对全局
约 400）：repeat 52.50、long 48.53——与单一 64 相同。把 load 排布优先级 20000 -> 60000：**产物逐字节
相同**，因为 win 64 时惩罚项可达 64000，已压过该常数。窗口取值同样饱和（32/64/96 相同）。收益来自离开
6，且已在局部最优。

**值得记录的结构性上限**：run 长度普查为 1-2: 4238、3-8: 4286、9-32: 3085、33-96: 468、>96: 101。
1-2 的 run 根本不参与调度，所以 64 槽窗口只在少数长 run 里起作用——而那些显然就是热 run，因为仍有
6.6% 收益。要再扩展就需要*更长的 run*，即跨越 SHFL/IMMA/BAR 边界，那是另一条已关闭的方向。

**与发射下限改动（无关指令 2 -> 1）组合同样中性**：repeat 52.49、long 48.54、opseq 87 OK。已回退，
下限保持 2。

**本轮出货状态**：仅 `nv_sass.c`，+10/-2 行，产物 **`9338388e6955a663f189320d5a34fb4d`**（2752272 B）。
opseq 87 OK / 6 FAIL / 7 SKIP、dialog `text same`、宿主门控 189 项全绿。**repeat 52.52 tok/s、
long 48.55 tok/s**，对定档基线 49.25 / 45.74，nvcc 98.44。

### 8.73 run 长度被错当成边界的操作码限制（2026-12-16）

8.72 的结构性上限是多数 run 只有 1-8 条指令。原因找到了：`s2class` 对许多**并非**真正边界的操作码返回
-1。仅 q4k_ffn_an 里就有 PRMT 48、I2F 21、FRND 16——纯每 lane ALU，无跨 lane 效应、无访存、无控制流，
每一条都把反量化与 expf 链切成太短的 run，短到填不进 load 阴影。

把 PRMT + F2I + I2F + FRND + S2R 按 class 0 加入可移动集合后，opseq 崩到 **1 OK / 99 SKIP**。逐个操作码
二分：

| 变体 | opseq | 吞吐 |
|---|---|---|
| 仅 PRMT | 87 OK / 6 FAIL / 7 SKIP | 52.52 / 48.56——**完全中性** |
| 仅 S2R | **1 OK / 99 SKIP** | 未跑——必须留作边界 |
| F2I/I2F/FRND 按 class 0（延迟 6） | **83 OK / 10 FAIL** | 4 个新数值失配 |

**转换类失败是延迟模型错误，不是操作数错误。** 量 nvcc 自己在 q4k_ffn_an 里 F2I 的生产者→消费者经过
周期：**众数 17**（16 个站点中 6 个），其次 15、18——不是 ALU 的 6。给 F2I/I2F/FRND 一个专用类、在
`s2retime` 与 `nv_retime_straight` 两处都按 17 建模，即恢复 **87 OK / 6 FAIL / 7 SKIP**。

**值得记录的实现陷阱**：把新 case 直接追加在已有 `case 0x019: case 0x007:` 标签下，会让*所有*普通 ALU
操作码贯穿到 `return 4`，于是 MOV / IADD3 / LOP3 / SHF / SEL 全按 17 建模并失去 `pc == 0` 的缩短——
opseq 0 OK / 99 SKIP。case 组必须各自以 `return` 收尾再开新组。

**MUFU 同样不安全**：按保守的 13 周期延迟加入后得 **35 OK / 58 FAIL**。它延迟可变、不是普通 ALU 操作，
必须留作边界。已回退。

**8.72-8.73 合并后的已验证状态**：仅 `nv_sass.c`，+15/-3 行，产物
**`6ab5edd3015c8665570e1885d7af050f`**（2752272 B）。两处改动：load 消费者惩罚窗口（load 生产者
6 -> 64），以及 F2I/I2F/FRND 以实测 17 周期延迟类进入可移动集合。

| 用例 | 定档基线 | 现在 | 变化 |
|---|---|---|---|
| repeat（64 tok） | 49.25 | **52.67** | **+6.9%** |
| long（1000 tok） | 45.74 | **48.69** | **+6.4%** |

opseq 87 OK / 6 FAIL / 7 SKIP、dialog `text same`、宿主门控 189 项全绿。nvcc 同一 repeat 用例 98.44。

**可移动集合普查至此**：PRMT 安全但完全中性；F2I/I2F/FRND 在 17 周期下安全、值 +0.3%；S2R 与 MUFU 在
试过的任何延迟下都不安全，必须留作边界。其余 class -1 操作码是 NOP（IMMA 填充，承载延迟）、
STS/STG（访存序）、SHFL/IMMA/BAR/分支（已记录的硬边界）。

### 8.74 通过把地址链排在 load 之上实现 load 成批（2026-12-16）

已记录的阻碍是 load 发不成串：贪心排成 `addr/load/addr/load`，因为 load 优先级高于喂它的地址 ALU，
于是永远只有一条 load 在飞。此前那次尝试用的是独立列表调度器加延长活跃区间，上板即 trap。

**不同机理，不新增调度器**：标记*传递地喂 load 地址*的每个 ALU 操作（在 run 的寄存器集上反向传播），
并把它排在 load **之上**（+30000 对 +20000）。于是所有地址链先算完，load 背靠背发出——nvcc 的顺序，
完全不用移动 IMMA。

对 `maxLDGrun` 的效果：**q6k_gemvr 2 -> 16、q4k_ffn_an 2 -> 4**，指令数不变。

**但它与可移动转换类相互作用。** 与 8.73 的 F2I/I2F/FRND 可移动叠加后，opseq 掉到
**79 OK / 14 FAIL**（四个 rope_an 变体更差，q6k_gemvc8r 与 q6k_c8r_norm 新失配）。两个假说已测并否定：
- 记分板池溢出（16 条 load 对 6 个写记分板）：把在飞 load 限到 5、以及硬限连续四条 load，都仍是
  79 OK / 14 FAIL。
- 成批深度本身：同上。

**已隔离**：feed 优先级*不*叠加转换类可移动时得 **87 OK / 6 FAIL / 7 SKIP**。所以 17 周期的转换模型在
旧优先级产生的排布距离下够用，在 feed 优先级产生的距离下不够。两项改动各自成立、合起来不安全；除非
按新距离重新标定转换延迟，否则只出 feed 优先级。

**实测：成批不带来收益。** feedbase（仅 feed 优先级，转换类仍为边界）：opseq
**87 OK / 6 FAIL / 7 SKIP**、dialog `text same`、q6k maxLDGrun **16**、q4k_ffn_an 4、q6k 静态 stall
7030 -> 6717。吞吐 **52.63 / 48.65**，对不加它的 52.67 / 48.69——噪声内相同。已回退。

**这决定性地否证了在飞 load 数假说。** nvcc 的成批被做到了（连续 16 条 load、对拍完好），吞吐没动。
这也印证了更早的观察：portable 档把 maxLDGrun 提到 9 时端到端中性偏负。因此 `maxLDGrun` 在本后端不是
吞吐预测量，静态 stall、指令数、寄存器数、发射几何也都不是——这些现在都被刻意改动并实测过。

对 nvcc 的 2 倍逐核差距仍无法用这些杠杆解释。已确立的是：每 lane 搬运字节相同、共享封顶处占用率相同、
发射次数相同，现在 load 成批也相同。剩余差别在 warp 内部执行，本文试过的任何排布或计数改动都触及不到。

### 8.75 ffn_an 的寄存器/占用率差别真实存在，但无法以成立的方式触及（2026-12-16）

`q4k_ffn_an` 是唯一占用率真有差别的核：共享 16960 B 允许每 SM 两块，我们 88 寄存器只允许一块，
nvcc 的 60 允许两块。两条成立的尝试，均实测后回退：

- **源码层压缩活跃集。** 把 digit 表窗口对半（ev/od[4] 两趟，保存前半字）后寄存器**仍是 88，不变**：
  前端不论源码结构如何都把十六条 x load 一次性提前发射，源码表达不出更小的活跃集。（指针强转形式
  `((uint32_t*)&BT[...])[half]` 直接被拒：`unsupported pointer expression`。）
- **在 `assign_registers` 之前预留基址对。** 就分配顺序而言成立，但它预留的是*底部*一整块，把所有 SSA
  值整体上推：寄存器 **88 -> 104、96 -> 112、112 -> 128、144 -> 160**。而且仍然不正确——预留对在首次
  访问处写、在后续访问处读，凡可不经过该访问就到达的块都读到垃圾（opseq 0 OK / 100 SKIP）。循环变体的
  基址无法上提到入口块，因为其操作数在那里还没就绪。

不成立的 `alloc_run` 版本之所以能降寄存器，正是因为它把对放进扫描中途由死值留下的*空洞*。要成立地做到
这点，必须让这些对成为分配器活跃区间模型里的区间，而不是预留块——即 8.66 记下的重构。本轮未尝试。

### 8.76 修正后的差距排序，以及寄存器峰值是真实的（2026-12-16）

**逐核均值被干扰扭曲了。** `rope_qk` 的 5.7 ms 最大值贡献了其总量的 86%，`q6k_rowr` 有 9 次调用超过
4 ms。改用 `min x 次数`（最干净的无干扰度量）重算，排序和一个符号都变了：

| 核 | 次数 | 我们 min us | nvcc min us | 比 | 占差距 |
|---|---|---|---|---|---|
| q4k_ffn_an | 512 | 422.9 | 209.9 | 2.01 | **40.5%** |
| q6k_gemvr | 288 | 294.9 | 157.7 | 1.87 | 14.7% |
| q4q6k_gemv3r_rope_an | 224 | 187.4 | 65.5 | 2.86 | 10.1% |
| q4k_gemv3r_rope_an | 256 | 162.8 | 57.3 | 2.84 | 10.0% |
| q4k_gemvr | 768 | 65.5 | 37.9 | 1.73 | 7.9% |
| q4k_gemvc8r | 96 | 191.5 | 53.2 | 3.60 | 4.9% |
| attention_decode_gqa3 | 672 | 28.7 | 9.2 | 3.11 | 4.9% |

对此前读数的更正：`rope_qk` **不是**慢 15.8 倍（其真实差距占总量 0.2%，均值被一个离群值支配），
`q6k_rowr` 是**慢 2.60 倍**而非更快——此前"这里我们赢 nvcc"是同一个假象。
**仅 q4k_ffn_an 就占差距 40.5%**，这使它的占用率差别成为最有价值的单一目标。

**而且寄存器峰值是真实的——没有空洞。** 在扫描后从分配器区间构建"从未被占用"寄存器图，并只把基址对
放进任何区间都不占用的寄存器，结果每个核的寄存器数**完全不变**（ffn_an 88、gemvr 96、q6k 112、
c8r 144）。线性扫描排得很密。这证明此前的"-16 寄存器"完全是破坏：不成立的放置把对放进了*确实被使用*
的寄存器，只是那一刻不活跃。已回退。

⇒ 要降 ffn_an 的寄存器就得降其活跃集，而前端把十六条 digit 表 x load 全部提前发射正是活跃集大的原因
（8.75）。那是剩余的前沿。

**峰值活跃集导出（ffn_an 类，n=63）**：峰值集合里每个区间的 span 都结束于同一个靠后下标（2499），
即峰值由长寿命的循环携带值构成，不是 load 的瞬时突发。组成 61 个单分量 + 2 个三分量。这与已记录的
q4k_gemvr 归因（提前发射的 digit 表 load 结果加其地址 add 加循环 phi）一致，确认目标是前端的 load 上提
/ 分配器的区间模型，不是排布微调。读取后已移除诊断；产物不变，仍为
`6ab5edd3015c8665570e1885d7af050f`。

**ffn_an 寄存器目标上再关两条。** load 优先级提到 70000（超过窗口 64000 的最大惩罚）：**产物逐字节
相同**——顺序由可行性约束（依赖、LSU 8 槽守卫、谓词 4 槽守卫）决定，不由分值大小决定。给定约束下调度器
已在局部最优。

两趟 digit 表拆分改为直接写结构成员（`BT[...].x = bx`，kfe 接受，与指针强转不同）：寄存器**仍是 88**，
指令 +24、stall +98。结合峰值导出显示所有峰值 span 都结束于函数末尾，这把 ffn_an 的峰值定位在
**主 GEMV 循环**（累加器、scale 片段、地址对、循环 phi），**不是** digit 表。因此 digit 表活跃集方向
对本核是错误目标。已回退。

另记：要到每 SM 两块需 -24 寄存器（88 -> 64），而即便 digit 表活跃集对半成功也最多约 -16——所以那条路
本来也跨不过门槛。

**最终确认运行**（产物 `6ab5edd3015c8665570e1885d7af050f`，每用例干净复位）：opseq
**87 OK / 6 FAIL / 7 SKIP**、repeat **52.65 tok/s**（prefill 497 ms / decode 1196 ms）、long
**48.65 tok/s**（1000 token、decode 20535 ms）、dialog **`text same`**。与此前 52.67 / 48.69 在噪声内
一致。宿主门控全绿。全部收益的代码改动：**`nv_sass.c` +15/-3 行**。

**最后两条关闭。** `devcmd /dev/gpu stat` 报 `pipeline=1 memclk=idle`；强制 `memclk on` 后运行前后
都仍是 `idle`，吞吐不变（52.62），所以那是上报状态而非时钟杠杆。按 nvcc 自身生产者→消费者众数取逐操作码
ALU 延迟（FFMA/LOP3/IADD3 4、IMAD 5、其余 6）得 **opseq 0 OK / 100 SKIP**——对我们的编码而言 ALU 下限
确实是 6，印证此前两轮标定。nvcc 的 4 必然依赖本模型未捕获的间距或编码细节。已回退。

### 8.77 ffn_an 的峰值是 lane 下标算术；重物化只给 -8，不是 -24（2026-12-16）

带指令身份导出峰值活跃集（def 下标 -> `nir_print_instr`）终于说清峰值*是什么*。q4k_ffn_an：
**35 个区间，其中 27 个是 lane 下标与布尔掩码算术**——`ior` 12、`iand` 6、`ishr` 5、`ixor` 2、
`b32csel` 2——每个的 span 都延伸到函数末尾，因为它们是循环不变量。不是 digit 表，也不是累加器。
（此前"digit 表 load"的归因是在 q4k_gemvr 上测的，那是另一个核。）

这些是单条廉价 ALU 推导，所以在使用点重物化应当用少量指令换掉大得多的常驻活跃集。实现为 NIR pass
（常量操作数可在任一侧、源可为 ALU 或 intrinsic、>=2 个使用、在同一块内每个使用者前插入副本）：

| 变体 | ffn_an 寄存器 | ffn_an 指令 | 产物 |
|---|---|---|---|
| 基线 | 88 | 1627 | 2752272 |
| 仅廉价常量 | **80** | 1909 | 3013392 |
| + 比较、任一侧常量 | **80** | -- | 3068560 |

**-8，不是跨过 64 所需的 -24。** 其余长寿命值不是廉价常量推导，所以扩大操作码集无益。占用率在
80 > 64 下不变，而产物增大 316 KB。已回退。

**寄存器方向至此已被成立的手段穷尽**：不存在从未占用的空洞（8.76）、源码活跃集拆分被前端 load 上提
抵消（8.75）、扫描前预留把所有 SSA 值上推（8.75）、重物化只拿回门槛所需的三分之一。要在 ffn_an 上跨过
64，必须缩减循环不变的 lane 下标集合本身，那是前端/分配器重构而不是一个 pass。

**去掉常量操作数限制反而更差。** 12 个 `ior` 是变量-变量的掩码组合，看起来同样可重物化。去掉该限制
（并加入 isub/imin/imax/umin/umax）后 ffn_an **又回到 88**（仅常量时为 80），指令 2067、产物 3.49 MB
（+740 KB）：把双变量操作在多个使用点复制会产生许多同时活跃的副本，反而抬高峰值。q6k 确实 112 -> 104，
但该核受共享限制，用不上这些寄存器。已回退。

因此仅常量变体的 **-8（88 -> 80）** 就是可得的最优，且跨不过 64 门槛。寄存器方向关闭。

**跨块重物化同样降不下峰值。** 循环不变量主要在循环体内被使用，而同块 pass 跳过了这些——所以允许跨块
使用（对源和使用者都做支配检查）是显然的修法。结果：ffn_an **88**、指令 2108、产物 3.64 MB。放进循环
内部的副本与循环自身的值同时活跃，循环体压力占主导，峰值不降。已回退。

现已实测三种重物化变体：仅常量同块 **80**、无限制同块 **88**、带支配的跨块 **88**。都跨不过 64。
寄存器方向是被实测关闭的，不是被假定关闭的。

**第四变体：仅常量 + 跨块使用。** ffn_an **80**（指令 1973），并且别处也降——q4k_gemvr 96 -> 88、
q6k 112 -> 104、c8r 144 -> 136——但那些核受共享限制，所以任何核的占用率都没变。ffn_an 的 80 仍高于 64
（512 x 80 = 40960，只放得下一块）。已回退。

已实测四个重物化变体：80 / 88 / 88 / 80。**没有一个跨过门槛。** 加上此前四次成立尝试（无空洞、源码拆分、
扫描前预留，以及只是看起来有效的不成立 alloc_run），寄存器方向由实测关闭。

**ffn_an 的占用率算术（共享 16960 B、每 SM 49152 B、65536 GPR）**——为何门槛正好是 64、为何块大小
替代不了：

| 寄存器 | block | 每 SM 块数 | 每 SM warp |
|---|---|---|---|
| 88（我们） | 512 | 1 | 16 |
| 88 | 256 | 2 | 16 |
| 80（重物化最优） | 512 | 1 | 16 |
| 80 | 256 | 2 | 16 |
| **64** | **512** | **2** | **32** |
| 60（nvcc） | 512 | 2 | 32 |
| 60 | 256 | 2 | 16 |

只有寄存器 <= 64 **且 block 512** 才把常驻 warp 翻倍。缩小块是用每块 warp 数换每 SM 块数，每次都落回
16。所以寄存器门槛是唯一路径，而它差 24 个寄存器——超出源码拆分、预留、以及四个重物化变体能拿回的量。

### 8.78 峰值是双重的：digit 表*与*主循环都需要约 88（2026-12-16）

q4k_ffn_an 的完整峰值集导出（带表达式与寄存器号，峰值在 NIR 下标 481，35 个区间）。组成现在明确：

- **12 个 `ior`** = `ev[i]`/`od[i]` 的混合结果 `(l & 0x0f0f0f0f) | ((hh<<4) & 0xf0f0f0f0)`，
  span 约 366..584——在整个 permute 循环期间活跃，因为该循环需要各八个。
- **2 个四分量 `load_shared`**（R40、R48）= 8 个寄存器，是喂它们的合并 XN 读。
- **约 10 个 lane 下标/掩码值**（`iand`/`ishr`/`ushr`/`ieq32`/`b32csel`），span 到 1459 即函数末尾
  ——循环不变量集合。
- 在飞的 digit 计算（`ixor 0x88888888`、`iand 0xf0f0f0f`、`ishl 4`、`iand 0xf0f0f0f0`）。

**这解释了为何每次单部分削减最多只给 -8。** digit 表与主 GEMV 循环各自都需要约 88 个寄存器，所以压小
一个只是把峰值挪到另一个。对半 digit 表窗口（8.75/8.77）去掉了 digit 表压力、留下主循环的；重物化 lane
下标去掉了序曲压力、留下循环体的。要跨过 64 必须**同时**压小两者——那是核重写，不是一个 pass。

作为精确前沿记录：目标是承载 40.5% 差距的那个核上的 24 个寄存器，而它被两个各自约 88寄存器的独立区域
挡住，不是一个。

### 8.79 修正峰值位置，分配器下限是 80（2026-12-16）

**此前的峰值导出跟踪的是区间个数而非寄存器用量——指标错了。** 改为跟踪真正的 `max_reg` 高水位后，
ffn_an 的峰值在 **NIR 下标 1230（主 GEMV 循环）、max_reg 64、26 个活跃区间**——不是下标 481
（digit 表，35 个区间但寄存器数更低）。加上 first_alloc 12 与其上 16 个基址对寄存器，得 gprs 88。

26 个区间约 39 个寄存器的内容却用到寄存器 64，指向**对齐碎片**而非活跃集大小，于是做了三个分配器侧实验：

| 变体 | ffn_an | q4k_gemvr | q6k | c8r |
|---|---|---|---|---|
| 基线（首次适配） | 88 | 96 | 112 | 144 |
| **最佳适配**（剩余最小的洞） | 88 | 96 | 112 | 144 |
| **离散 IMMA A 片段**（不强制连续组 run，改用窗口拷贝） | **80** | 96 | 104 | 144 |
| 离散 A + 重物化 | **80** | 88 | 104 | 128 |

最佳适配毫无变化——洞的尺寸/对齐不满足需要它们的 run，不是选得不好。去掉连续 A 组 run 确实拿回 8
（消除了 4 对齐的活跃区间并集约束），代价是窗口 MOV。重物化不叠加：两者缓解的是同一处压力。

**80 是所有成立手段的下限**——四个重物化变体、最佳适配、离散 A 片段及其组合。80 > 64，占用率始终不变。
门槛需要同时缩减主循环活跃集*与*其对齐约束，那是核与分配器重构而非一个 pass。全部回退；产物回到
`6ab5edd3015c8665570e1885d7af050f`。

### 8.80 可达性边界：64 寄存器门槛在算术上不可达（2026-12-16）

两区域分配（先排标量，再把 4 对齐的 IMMA A 组 run 放在该峰值之上，两阶段之间重置空闲图使各阶段记账
自洽）使 q6k 112 -> 104、c8r 144 -> 136，但 **ffn_an 仍 88**。所以 A 组交错不是 ffn_an 的约束。已回退。

实测分解把问题定死：

- 扫描高水位 `max_reg` **64**，**26 个活跃区间**（约 39 个寄存器的内容）
- `first_alloc` **12**（scratch 4、ONE_REG 1、esc 1、IMMA 窗口 6）
- 基址对缓存在发射期于峰值之上再加 **16** → 80 → `gprs` **88**

要 `gprs <= 64`，最终 `max_reg` 必须 <= 62：

| bp 寄存器 | 扫描峰值须 | 活跃内容须 | 实有 |
|---|---|---|---|
| **16（当前）** | <= 46 | <= **34** | 约 39——**即便完美打包也不可能** |
| 8（cap 4） | <= 54 | <= 42 | 约 39——只有近乎完美打包才可能 |
| 4 | <= 58 | <= 46 | 约 39 |
| 0 | <= 62 | <= 50 | 约 39 |

**以当前基址对缓存，门槛根本达不到**——活跃内容加固定开销在任何碎片之前就已超出。只有同时把缓存对半
*并*做到近乎完美打包才可能跨过，而单独 `bp_cap` 4 实测毫无变化，因为决定峰值的是碎片而非缓存大小。

这就是精确前沿：ffn_an 承载 40.5% 的差距、占用率是 nvcc 的一半，要闭合它需把主循环活跃内容降到约 34
以下（现约 39）、*并*缩小基址对缓存、*并*近乎完美打包——核加分配器重构，不是一个 pass。试过的每个单轴
与双轴组合都停在 80。

**取消宽加载合并（最后一条对齐轴）同样停在 80。** 禁用 `merge_word_loads` 与 `merge_shared_loads`
彻底去掉 2/4 对齐 run 要求：ffn_an 88 -> **80**，再叠加 `bp_cap` 4 **毫无变化**。所以相对约 51 的算术
下限多出的那 8 也不是对齐——80 是由活跃内容加固定开销决定的硬下限，重物化、离散 A 片段、两区域分配、
取消合并四条路各自独立地到达它。

每条轴与每个两两组合都已实测。不缩减主循环活跃内容本身，门槛不可达。

**共享缩减这条路也关闭。** ffn_an 的共享是 XN 8192 + BT 8192 + X 256 + M 256 + XS 32 + red 32
= 16960。把 BT 缩到 3/8 得 11840，按共享可容每 SM 四块——但 block 256 下四块需
`65536/(256*4)` = **64 寄存器**，block 512 下两块需 `65536/(512*2)` = **64**。**无论块大小，32 warp/SM
的门槛都是 64**，所以共享缩减替代不了它。88 寄存器（下限 80）下寄存器堆在任何配置都把占用率封在
16 warp/SM。

**性能目标的最终位置。** 承载 40.5% 差距的那个核受占用率限制、常驻 warp 是 nvcc 的一半；门槛在任何发射
几何下都是 64 寄存器；可达下限是 80；而算术下限（约 51：39 活跃内容 + 12 固定）本身就高于当前 16 寄存器
基址对缓存下门槛允许的 46。闭合它需要缩减主循环活跃内容——核重写——而不是任何分配器、调度器或几何改动。
跨每条轴及其两两组合的十三次实测全部停在 80 或更差。

**精确分解已实测（取代此前估算）。** 在 `max_reg` 高水位处对活跃区间的 `ncomp` 求和：

| 核 | max_reg | 活跃内容 | 区间数 | first_alloc | 碎片 |
|---|---|---|---|---|---|
| q4k_ffn_an | 64 | **42** | 26 | 12 | **10** |
| q4k_gemvr | 72 | 52 | 35 | 12 | 8 |
| q6k_gemvr | 88 | 68 | 57 | 12 | 8 |
| q4k_gemvc8r | 120 | 99 | 80 | 12 | 9 |

ffn_an：内容 42 + first_alloc 12 + 碎片 10 = 扫描峰值 64；基址对 +16 = 80；gprs 88。bp 为 8 时扫描峰值
须 <= 54，即内容+碎片 <= 42——正好等于内容本身，所以需要**零**碎片。取消合并去掉 10 中的 8（扫描 56），
还差 2。

**三重组合——取消合并 + bp_cap 4 + 重物化——ffn_an 仍是 80。** 三条轴缓解同一处压力，不叠加。80 就是
下限，现已由单轴、全部两两组合、以及三重组合共同确认。不把主循环活跃内容降到约 34 以下就达不到 64，
而那属于核重写。

### 8.81 主循环峰值逐项列出——以及为何源码重排缩不小它（2026-12-16）

ffn_an 峰值（NIR 下标 1230）处 42 个寄存器的活跃内容，按分量数逐项：

| 组 | 寄存器 | 内容 |
|---|---|---|
| 两个四分量 `load_ssbo` | 8 | h0/h1 的 uint4 scale 加载 |
| 同源的两个四分量 `iand` | 8 | **IMMA A 片段 `al[4]` 与 `ah[4]`**，互补掩码 `0x0f0f0f0f` / `0xf0f0f0f0` |
| 四分量 `imma` 结果 | 4 | D |
| 二分量 `mov` | 2 | B 片段 |
| 5 个标量 | 5 | 地址/掩码算术（`imul`、两个 `ior`、两个 `iadd`） |
| 6 个 phi / `fadd` | 6 | 循环携带累加器 |
| 9 个 lane 下标/掩码 | 9 | `iand`/`ishr`/`ushr`/`ieq32`/`b32csel`，活到函数末尾 |

显然的目标是那 8 个寄存器的 A 片段对：`T4_PAIR` 在第一条 IMMA **之前**同时算出 `al` 与 `ah`，所以把
`ah` 推迟到它之后应当把这 8 减半到 4——正好是所需 8 的一半。对宏做了该改动（数值完全相同：同样的运算、
同样的累加顺序）：**寄存器仍 88 不变**。编译器调度把纯 ALU 的 `ah` 又放回 IMMA 之前，源码顺序控制不了
最终排布。已回退。

这与从另一侧撞上的前端上提之墙相同：活跃集由调度器的放置决定，而非源码语句顺序，而所有缩它的尝试
——源码拆分、重物化、分配器重构、片段推迟——都停在 80。

**片段推迟确实生效——而这正是决定性的观察。** 端到端核实：GLSL 把 `ah` 保持在两条 IMMA 之间
（`s80[0..3]` 在偏移 18276 初始化，第一条 IMMA 16219、第二条 18498），SASS 里第一条 IMMA 之前只剩四条
`0xf0f0f0f` LOP3，而基线有全部八条。所以该点的活跃片段确实减半了。

**但 gprs 仍是 88。** 寄存器高水位只是挪到了另一个同样需要约 64 的点。这是决定性的结构事实：ffn_an 有
**多个共同最大点**，所以削掉其中任何一个——片段、digit 表、lane 下标——最大值都不变。这解释了为何十四次
尝试都停在 80，也意味着门槛要求*同时*压低所有共同最大点。那是带数值预算的核重写，不是一个 pass。
源码改动已回退。

**共同最大点已枚举：只有两个。** 记录每次 `max_reg` 上升（而非每次分配）得 ffn_an 28 次上升，其中只有
两次落在最终 64 的 6 以内：

| NIR 下标 | max_reg | 活跃内容 | 区域 |
|---|---|---|---|
| 668 | 60 | 39 | digit 表构建 |
| 1230 | 64 | 42 | 主 GEMV 循环 |

所以结构是两个点而非许多——但每个都需约 -10 到 -18 才能过门槛，而没有单一改动能做到。
`remat + bp_cap 4`（算术上最接近的那一对）给 ffn_an **80**，与单独 remat 相同：基址对缓存在这里不是
边际项。所有两两组合与三重组合均已实测，全部停在 80。已回退。

### 8.82 出厂产物的全套 e2e，以及除法普查（2026-12-16）

出厂产物 `6ab5edd3015c8665570e1885d7af050f` 已端到端复验，五个用例跑在同一镜像上，每个用例前都干净
复位（每次启动都重新核对 md5）：

| 用例 | 结果 |
|---|---|
| opseq 对拍 nvcc | **87 OK / 6 已知容差 FAIL / 7 SKIP** |
| prose（96 tok） | 24 prompt，prefill 477 ms，decode 1804 ms，**52.65 tok/s** |
| counting（16 tok） | 21 prompt，prefill 442 ms，decode 282 ms，**53.10 tok/s** |
| repeat（64 tok） | 26 prompt，prefill 497 ms，decode 1196 ms，**52.67 tok/s** |
| long（1000 tok） | 21 prompt，prefill 442 ms，decode 20544 ms，**48.63 tok/s** |
| dialog（6 轮） | **`text same`**，spec draft 0 / accepted 0 |

同一代码树的宿主门禁：coverage **33/33**，kcaps 契约与 codegen/profile 一致性全部 PASSED。

**gqa3 的 stall 究竟在哪。** 8.65 把 gqa3 的超出量归给 MOV 与 SEL；操作码普查给出了确切位置。
`lower_int_div` 只剥离**2 的幂常量**除数——其余除数（无论运行期还是常量）都走 `divmod_seq`，即 NIR 中
展开的 **32 步 restoring 除法**。每步约 11 条 SASS，其中含一条按实测 13 周期谓词延迟的 `ISETP.GE`。

gqa3 带有 **184 个这样的步**（`ISETP.GE` 184、`SEL` 679、`SHF` 473、`LOP3` 579）。按每步约 11 条指令、
约 60 个 stall 周期计，约合 **2000 条指令、占该核 21578 个 stall 周期的一半**。nvcc 的 SEL 计数约为 0，
因为它用倒数序列而非逐位除法。这就是 8.65 所说“3.9x”的具体内容，且属于 **lowering 差距**而非调度差距。

普查同时界定了该杠杆的范围。在全部 83 个核上，除法步**并不**局限于 attention——融合与 c8r 变体同样带有
它们，而普通 GEMV 没有：

| 核 | ISETP.GE | 指令数 | 占差距份额（8.69） |
|---|---|---|---|
| q4q6k_gemv3r_rope | 281 | 7681 | -- |
| attention_decode_gqa2 | 249 | 3822 | -- |
| q4q6k_gemv3r_rope_an | 205 | 6037 | 7% |
| attention_decode_gqa3 | 184 | 4468 | 4% |
| q4k_gemv3r_rope_an | 170 | 4584 | 7% |
| q6k_gemvc8r | 139 | 8642 | 3% |
| q4k_gemvc8r | 107 | 5206 | 16% |
| rope_qk | 96 | 1258 | 1.5% |
| q6k_gemvr / q4k_gemvr / q4k_gemv | 19 / 16 / 18 | -- | 25% / 9% / -- |

`rope_qk` **按指令数计 84% 是除法**（96 步 × 约 11 条，共 1258 条），这就是它 15.8x 离群值的全部来源。
融合 rope 核为 37-41%。所以除法涉及约三分之一的实测差距——但**不含** ffn_an 与普通 GEMV，那是另一半。

**divmod 共享：已实现、正确、但为空操作。** `idx / half` 与 `idx % half` 展开成两条独立的 32 步链，而
`divmod_seq` 本就同时产出 q 与 r，因此按块缓存 (x, y, 符号) 三元组并复用 q/r 看似能白拿一半。插桩显示
缓存**确实命中**（到处是 `div op=263 ... HIT`）。但产物**逐字节相同**——在 `lower_int_div` 之后跑 16 轮的
`nir_opt_cse` 早已把两条链合并。已回退；rope_qk 的 96 步是三个真正不同的除数，不是重复的 divmod。

任何替代实现必须遵守两条精确性约束：修正过程不得溢出 32 位；`y == 0` 必须保持现有行为。单靠 float 倒数
在 2^24 以上并不精确，而后端**没有 64 位整数 ALU**（只有 64 位 load/store 类型），所以乘高取倒数的路线
依赖尚未落地的 int64 lowering，不是一处局部改写。

### 8.83 确认收益：常量前置块，以及 CFG 元数据陷阱（2026-12-16）

8.65 曾尝试把重复常量缓存进寄存器，对拍崩到 42 OK / 51 FAIL，因为持久 MOV 发在**第二个使用点**——
某条路径到达更晚的使用点却未经过该点，就读到未初始化的寄存器。修法是位置，不是策略：

- 普查 NIR，取使用次数 >= 3 的常量；
- 把寄存器预留在**已完成的 SSA 峰值之上**，但只用 GPR 粒度本就向上取整留下的余量，从而可证明
  `num_gprs`（进而占用率）不变；
- 在**入口前置块**里发出占位槽，它支配所有使用点；
- 在首个仅寄存器使用点惰性分配寄存器，待已用集合确定后**回填前置块槽位**的 MOV。

IMMA 核被排除：其片段窗口与地址对在发射期会在 `max_reg` 之上增长，预留会把它们推过粒度边界。该门禁
自限——gqa3 峰值 60、粒度 64，恰好空出 **2** 个寄存器，给了 `0x2` 与 `0x1`。

gqa3：指令 4629 -> 4468，**MOV 777 -> 616**，stall 22552 -> 21578（-4.3%）。按使用频次给普查排序得到
**逐字节相同**的产物（那两个本就是最高频），所以排序被剥除而非作为死重保留。

| 用例 |  pinned shipD | 常量前置块 | 变化 |
|---|---|---|---|
| prose | 52.65 | **52.72** | +0.13% |
| counting | 53.10 | **53.20** | +0.19% |
| repeat | 52.67 | **52.72** | +0.09% |
| long（1000 tok） | 48.63 | **48.82** | +0.39% |

opseq **87 OK / 6 已知 FAIL / 7 SKIP**（不变），dialog **`text same`**，宿主 coverage 33/33，kcaps 契约与
profile 一致性 PASSED。产物 `e5aa11d56c95d74f0665c6d58c5e0a71`。四个用例同向移动，且 gqa3 占比最大的
long 移动最多，正是形态所预测的方向。幅度小但一致；本 bench 的跑间波动约 0.04%。

**CFG 元数据陷阱（代价：25 分钟编译器空转）。** 给运行期 2 的幂除数加快路径，意味着在 `lower_int_div`
里压入 `nir_if`。必须修掉两个不同缺陷：

1. **绝不要在活跃的 `nir_foreach_instr_safe` 下插入控制流。** 压入 if 会分裂块，保存的游标不再遍历你
   以为的内容。先收集目标指令，再 lowering。
2. **改变控制流时必须让元数据失效。** 若沿用本文件其他 pass 都用的
   `nir_progress(..., nir_metadata_control_flow)`，块索引会被沿用。dump 把症状写得很清楚：某块被列为
   **自己的前驱**，于是 `nir_opt_remove_phis` -> `nir_metadata_require` -> `nir_calc_dominance_impl`
   以 99% CPU 永久空转。**创建**控制流的 pass 必须用 `nir_metadata_none`。

定位靠对空转的 `kudacc-nv` 执行 `sample <pid>`，不是靠猜：栈直接点名 `nir_calc_dominance_impl`。构建
脚本现已带编译看门狗（120 s 后 kill），畸形 CFG 的代价从十分钟降到两分钟。

**2 的幂快路径在此结构上根本不成立——这才是可复用的结论。** 修好 CFG 后它能构建，三种宏配置都过各自
账本，形态也符合预期（rope_qk 加快路径 +101 条指令，控制流仅 +3..+7）。上板是 **70 OK / 23 FAIL**，
失败签名非常确切：`badrun [1,128)`、`[129,256)`、`[257,384)`……——**每个 128 元素块只有下标 0 正确**，
即 lane 0。

机制在 `emit_if`，不在算术。当两臂都只产值并喂 phi 时，后端走它的 *value-select* 路径：**无条件发射
两臂**，再用一条谓词 SEL 归并 phi，刻意避开 BSSY 作用域。于是：

1. 只产值的 `if (fast) { 便宜 } else { 昂贵 }` **两臂都会执行**。在本后端里靠分支做算法选择根本省不了
   时间——我设计时指望的那份收益并不存在。
2. then 臂的值必须活过整个 else 臂，但分配器在 CFG 上看到的是互不相交的分支，于是在 350 条指令的
   restoring 序列里复用了那些寄存器。`arms_regs_disjoint` 没覆盖中间值，快路径结果在 SEL 之前就被
   覆写——这正是只有 lane 0 正确的签名。

已回退；产物重建**逐字节相同**于 `e5aa11d56c95d74f0665c6d58c5e0a71`。今后任何快路径工作必须先造出真
分支（两臂不能只产值，或对它们拒绝 value-select 路径）**并且**把 then 臂活跃区间延长到 else 臂之后。
只做其中一件都不够。

### 8.84 差距不是单一成因：c8r 受指令数约束，ffn_an 受占用率约束（2026-12-16）

对同一批核同时比对寄存器数**与**指令数，把前沿干净地劈成两半，并给出占用率理论的反例：

| 核 | nvcc (gprs, 指令) | 我们 (gprs, 指令) | 指令倍数 | 时间倍数（8.69） |
|---|---|---|---|---|
| q4k_ffn_an | 60, 1584 | 80, 1627 | **1.03** | 2.00 |
| q6k_gemvr | 76, 1272 | 104, 1677 | 1.32 | 1.91 |
| q4k_gemvc8r | 109, 2504 | 136, 5206 | **2.08** | 3.72 |
| q6k_gemvc8r | 144, 2640 | 144, 8642 | **3.27** | 3.57 |
| q4k_gemvr | 60, 1256 | 88, 1546 | 1.23 | 1.75 |
| q4k_gemv3r_rope_an | 56, 3272 | 96, 4584 | 1.40 | 2.83 |

**`q6k_gemvc8r` 的寄存器数与 nvcc **完全相同**（144），却仍慢 3.57 倍**——所以占用率不是全部成因，
只把寄存器前沿关掉也到不了目标。它的指令倍数 3.27 与时间倍数 3.57 几乎一致。`q4k_ffn_an` 正相反：
指令数基本相同（1.03）却慢 2 倍，那才是占用率案例。

所以存在**两种不同瓶颈**，此前"指令数不是约束"的结论（8.71，来自 -128 条 LOP3 的 peephole）
不能外推到 2-3 倍的结构性超出。

`q4k_gemvc8r` 的操作码差分（共 +2702 条）：IADD3 **+729**、LOP3 +437、SEL **+411**、MOV +339、
NOP **+306**、SHF +305、ISETP +182、IMAD.W +135，而 **LEA nvcc 117 / 我们 0**。

三个独立成因，按量级排序：

1. **restoring 除法**。SEL +411 配 LOP3 +437、SHF +305、ISETP +182 正是 `divmod_seq` 的签名
   （107 个 `ISETP.GE` 步 × 约 11 条 ≈ 1177），接近超出量的一半。
2. **地址算术**。nvcc 发 **117 条 LEA**，我们一条没有：LEA 一条完成 `(a << k) + b`，我们用
   SHF+IADD3 或 IMAD.W+IADD3。这占了 IADD3 +729 / SHF +305 / IMAD.W +135 的大头。LEA 是 opcode
   `0x011`、form 5 带常量 bank 基址，**我们的编码器里没有**。
3. **IMMA 延迟填充**。IMMA 条数相同（64），但 nvcc 的 IMMA **不设写屏障且 delay 多为 1**，
   我们全是 delay 7 后跟五条 delay-15 NOP。nvcc 的消费者天然离得远；我们的紧挨着，只好用 320 条
   NOP 覆盖 82 周期结果延迟。这是**调度**差异不是编码差异——不移动消费者就删 NOP 会出错。

两个 IMMA 窗口实验，均为负、已回退：

- **取消前置预留**（让 IMMA 按需在 `max_reg` 之上分配）：构建失败——
  `q4k_gemvc3r: imma: no fragment window`。寄存器吃紧的核已接近 253 上限，按需路径放不下。
  这正是前置预留存在的理由。
- **只留 B 窗口（`win = 2`，假定归组后的 A 就地读）**：能构建，且省下一个完整粒度
  （ffn_an 88 -> 80、q6k_gemvr 112 -> 104、q4k_gemvr 96 -> 88），但**对拍崩到 3 OK / 3 FAIL /
  94 SKIP**。A 片段确实需要窗口。而且这些节省都没跨过 64 门槛，占用率本来也不会变。

**除法群体已精确定位。** `q4k_gemvc8r` 有 **96** 个 restoring 除法步（用 `ISETP;SEL;IADD3;SEL`
链签名确证，三条 32 步链，操作数对固定为 (39,37)、(40,38)、(40,37)）。它自身源码只除以 2 的幂常量、
已被剥离——这三条来自 `t4_runT`：

```
int ns = nb - sb0 < SEG ? nb - sb0 : SEG;      // 运行期，但循环不变且 warp 一致
int c = j / (ns * 8),  jj = j - c * ns * 8;
int c = e / ns,        b  = e - c * ns;
int c = e / (ns * 16), ee = e - c * ns * 16;
```

即**循环内除以循环不变运行期除数**，约 1000 条指令、占该核约 20%。常量 magic-multiply 不适用
（`ns` 是运行期），只产值的快/慢 `if` 在此无效（8.83）。剩下两条路线，都精确：

1. **强度削减**：`j` 是定步长归纳变量，可增量维护 `(c, jj)`，`jj >= D` 时进位。每次迭代用一次比较
   加条件减法取代 32 步。需要后端识别归纳变量。
2. **按 `ns == SEG` 做循环外提**：除最后一个不满超块外 `ns` 恒等于模板常量 `SEG`，常量除数路径
   几乎总被走到。关键是循环体**向共享数组写**，所以这样的 `if` **不是只产值**，会得到真分支——
   8.83 那堵墙对它不适用。

注意 8.71 与 feed 优先级实验的先验：小幅减指令实测中性。LEA 的约 117 处约占该核 2%，落在该区间；
除法的约 20% 才是值得投入的结构性项。

可动手且有界的项是 **LEA**：对移位加地址链的精确单指令替换，单核实测 117 处。与除法快路径不同，
它不需要分支，所以 value-select 那堵墙（8.83）不适用。

### 8.85 统一寄存器：占用率杠杆，逐核量化（2026-12-16）

GPR 差距的既有根因是：nvcc 把 warp 内不变值放**统一寄存器**（独立池，不占 GPR 预算），我们全塞 GPR。
后端已具备零件：`nv_ugpr`、`NV_URZ = 63`（UR0..UR62）、`nv_umov`、`ULDC`，以及目前只用于控制流判定的
保守 `is_uniform_def()`。

用插桩分配器实测：每核**同时活跃、且承载 warp 不变值的寄存器峰值**——正是移到 UR 能释放的量。
统一寄存器总数是错的度量：它们短命且被复用。

| 核 | max_reg | 并发统一峰值 | 释放后 max_reg | 之后 gprs | 占差距 |
|---|---|---|---|---|---|
| **q4k_ffn_an** | 64 | **12** | 52 | **56** | 26% |
| **q4k_gemvr** | 72 | **20** | 52 | **56** | 9% |
| **q4k_gemv3r_rope_an** | 82 | **25** | 57 | **64** | 7% |
| q6k_gemvr | 88 | 25 | 63 | 72 | 25% |
| q4k_gemvc8r | 120 | 30 | 90 | 96 | 16% |

**三个核会跨过 64 寄存器占用率门槛**——ffn_an、q4k_gemvr、q4k_gemv3r_rope_an，合计**占实测差距 42%**。
跨过 64 使常驻 warp 翻倍（16 -> 32），正是 ffn_an 2.00 倍的机理。另两个不跨过，占用率不会改善。

这是框架项 **P7（UR）**，是根因杠杆而非又一个 peephole。与已试过的寄存器分配器重构（8.75-8.81）不同，
它不是把同样的值挤进更少 GPR，而是把一个可证明独立的类别搬进从未被计入的池子。

避免新增 opcode 的实现形态：统一值仍先算进 scratch，然后一次 `UMOV URk, Rscratch`，所有消费者读
`nv_ugpr(k)`（encode_alu 已通过 form 6/7 支持 UGPR 源）。该值的活跃区间于是不占 GPR。分配器需要在
`used[]` 旁开一个 UR 池，且 `is_uniform_def` 对它提升的每个值都必须可靠——它已被用于省略 BSSY，
所以不可靠的提升是正确性缺陷而不只是性能问题。

### 8.86 UR 提升：消费者约束，实测（2026-12-16）

两项测量，在动手前把设计边界定住。

**统一 GPR 持有者是什么**（插桩分配器，全核，`is_uniform_def` 为真的 32 位标量 def）：以整数地址算术
为主——`iadd` 4534、`iand` 2093、`imul` 1842、`ushr` 1377、`ishr` 588、`ishl` 474——外加 `load_uniform`
与 `load_shared`。只取长命值（跨度 >= 20 条指令）：`iadd` 447、`imul` 254、`iand` 147、`ishr` 73、
`ushr` 53、`load_shared` 50、`load_uniform` 31。所以这是地址基址算术，不是常量（常量已折成立即数，
不占寄存器）。

**哪些指令能读 UR。** 全 nvcc 产物按操作数 form 计数：form 6（UR 在 src1 槽）1823、form 7（UR 在
src2 槽）2517。按 opcode 归属：IADD3 `0x010` form6 **940**；ISETP `0x00c` form6 **374**；
IMAD `0x024` form6 162 / form7 230；MOV `0x002` form6 58；UMOV `0x082` form6 130（UR 到 UR）。
SHFL `0x189` form7 949 与 BCLEAR `0x155` form7 1305 不是 UR 读，分别是 clamp/delta 字段与屏障簿记。

**`LOP3` 与 `SHF` 从不出现 form 6/7**——它们读不了统一寄存器。这是硬约束，且很关键：`iand`/`ushr`/
`ishl` 占统一群体很大比例，这些值不能简单提升后由原有消费者读回。

所以可提升集合是**所有消费者都是 IADD3 / ISETP / IMAD / MOV 或访存指令的值**。提升 pass 必须检查
全部使用点，而不只是 def 的一致性。nvcc 自身的 UR 写很少（三个最大 GEMV 合计 UMOV 8、ULDC 31），
与"UR 用于长命地址基址而非通用溢出池"一致。

实现推论：8.85 的 scratch+`UMOV` 形态仍然正确，但提升必须以**使用侧白名单**为门；喂给 LOP3/SHF 的
统一值必须留在 GPR（或拷回，那就抵消了节省）。

### 8.87 UR 提升已实现——能省寄存器但会 fault，且白名单封住了收益（2026-12-16）

按 8.85/8.86 的设计实现：liveness 之后、分配之前的提升 pass，门条件是 `is_uniform_def`、活跃跨度
>= 16、且**每个使用点都是 `iadd`/`imul`/`mov`**（可读 UR 且可交换的集合）。被提升的 def 分到 UR，
其区间缩到仅定义处以便 GPR 复用；`commute` 也会把 UR 挪到可读的第二槽；发射在producer 之后紧跟
`UMOV URk, Rdef`；`get_opnd` 返回 UGPR 操作数。

**能编译、能省寄存器，但不够**：ffn_an 88->80、q4k_gemvr 96->88、q4k_gemv3r_rope_an 104->96、
q6k_gemvr 112->104、q4k_gemvc8r 144->128，指令各增 15~73 条。**没有一个跨过 64。**
8.85 的余量估计（12 / 20 / 25）假定*所有*统一值都能搬；消费者白名单只放行一小部分，因为多数统一值
喂给 LOP3/SHF，而它们读不了 UR。所以即使这个形态实现正确，也拿不到占用率翻倍——这是对 8.85 估计的
重要修正。

**而且不正确**：上板 GPU fault——`sem timeout want=14 got=13 last=q4k_gemv3r_rope_an`、
`tpc_exc=00000002`，随后 opseq 自身 data abort。已回退；产物逐字节回到 `9cf777af`，coverage 36/36，
kcaps PASSED。

白名单经审计是构造上安全的（被提升值不可能到达 LOP3/SHF/MUFU 操作数或 intrinsic 地址操作数，
因为这些使用会阻止提升），所以 fault 更可能是 `is_uniform_def` 对某些在并非所有路径上都 warp 一致的
值返回了真——它是保守的**语法**判据，而提升把控制流提示变成了数据放置决策，要求强得多。

**下一次尝试必须先逐值在板上验证一致性**，而不是放宽白名单：一次只提升一类（例如只提升
`load_uniform` 结果，其一致性无歧义），确认对拍后再加派生算术。

### 8.88 热循环实测：除法确实占已执行循环的 27-29%（2026-12-16）

整核静态指令数会误导：prologue 只执行一次，循环执行多次。所以改用**最大回边循环体**重做对比——
真正重复执行的那段代码：

| 核 | nvcc 循环 | 我们循环 | 倍数 | IMMA | LDG nv/我们 | NOP nv/我们 | 时间倍数 |
|---|---|---|---|---|---|---|---|
| q4k_gemvc8r | 1624 | 3893 | **2.40** | 64 / 64 | 50 / 82 | 0 / 320 | 3.72 |
| q6k_gemvc8r | 1804 | 4749 | **2.63** | 72 / 72 | 50 / 78 | 0 / 360 | 3.57 |
| q4k_ffn_an | 989 | 966 | **0.98** | 16 / 16 | 20 / 36 | 0 / 80 | 2.00 |

这确定了两件事。**ffn_an 的循环与 nvcc 同样大**（0.98）却慢 2 倍——它的差距是占用率不是代码。
**c8r 的超出量在热循环内**，不是一次性 prologue，所以"受指令数约束"的判读经得起动态质疑。

在这些循环体内数 restoring 除法签名：`q4k_gemvc8r` **96 步 ≈ 1056 条 = 3893 条循环的 27%**；
`q6k_gemvc8r` **128 步 ≈ 1408 条 = 4749 条循环的 29%**。

且除数 `ns` **循环不变**：除法在超块循环内，每次迭代用同一个 `ns` 重算。（此前"循环只跑一次"的
读数只针对内层 `j` 循环；外层超块循环是要迭代的。）

**精确路线，不需要 magic number——强度削减。** `j` 是步长循环不变（`blockDim.x`）的归纳变量，
`D` 循环不变。把四次除法提到 preheader（`c0=j0/D`、`r0=j0%D`、`dq=stride/D`、`dr=stride%D`），
每次迭代只做：`c += dq; r += dr; if (r >= D) { r -= D; c++; }`。
精确性来自 `dr < D` 且 `r < D` 蕴含 `r + dr < 2D`，一次条件减法足够。这把每次除法约 350 条换成每次
迭代约 4 条，四次 hoist 的除法只付一次。需要归纳变量识别（回边为 `phi + 不变量` 的循环 phi）与 `D`
的循环不变性——都是标准分析，且都不需要分支，所以 value-select 那堵墙不适用。

同一测量还显示：c8r 循环里我们多发 **64% 的 LDG**（82 对 50）却读同样的数据，以及 320-360 条 IMMA
填充 NOP 而 nvcc 一条没有。那是另外两个较小的项。

### 8.89 UR：连无歧义的那一类也失败，所以缺陷在发射机制（2026-12-16）

8.87 的 fault 被归因于 `is_uniform_def` 可能不可靠。直接验证：把提升限制为**仅 `load_uniform` 结果**
——内核参数，构造上就是 warp 一致，不需要任何语法论证。同样的白名单、同样的 scratch+`UMOV` 发射。

两个结果，都是负的：

1. **在任何重要的核上都不触发。** q4k_ffn_an、q4k_gemvr、q6k_gemvr、q4k_gemvc8r、route_topk 的
   gprs 与指令数**逐字节不变**（88/96/112/144/32）。它们的参数加载要么跨度不够，要么消费者不在可读
   UR 的集合里。所以即使这一类实现正确，也帮不到承载差距的那些核。
2. **对拍仍然崩：78 OK / 15 FAIL / 7 SKIP。** 一致性已无疑问，fault 就不可能是一致性分析。
   **缺陷在 UR 发射机制本身**——`UMOV` 的位置、被释放 GPR 的复用，或某个其实读不了 UR 的消费者槽。

已回退；产物逐字节回到 `9cf777af`，coverage 36/36，kcaps PASSED。

**P7 结论**：UR 路线目前基于两个独立理由关闭——消费者白名单把可得节省封在占用率门槛之下（8.87），
且发射机制连最安全的一类都还不对（本节）。将来再试必须先把**单个被提升参数**在隔离下做对，再谈提升
一整类；并且要重新确认承载差距的核是否根本就在可提升范围内。

### 8.90 加载宽度差距：字节相同，事务数 1.8 倍（2026-12-16）

跟进 8.88 的"同样数据多发 64% LDG"，这次按**宽度**普查热循环而不是按条数：

| 核 | nvcc 宽度 | 我们（改前） | 每 lane 字节 |
|---|---|---|---|
| q4k_ffn_an | 16xB64 + 4xB128 = 20 | 4xB128 + **32xB32** = 36 | 均 192 |
| q6k_gemvr | 4xB128 + 12xB32 + **16xB64** + 4xU8 | 6xB128 + **36xB32** + 4xU8 | 均 244 |
| q4k_gemvc8r | 10xB128 + 32xB32 + **8xB64** | **80xB32** + 2xB128 | 均 352 |

**每 lane 字节完全相同，但我们一条 B64 都没发。** 每对相邻字变成两次独立 B32 事务，各占一个发射槽、
各有延迟与记分板——而 GA10B 只有六个写记分板。这就是 ffn_an 在同样流量下 44.4 GB/s 对 nvcc 88.8 的
具体机理。

**成因**：`merge_word_loads` 对**四元组**是全有或全无。它要求基址 16 对齐、偏移 16 对齐、四个连续字
齐备；缺任何一个就什么都不合并，从不退回二元组。

**修法**：候选按 8 字节对齐收集，先试四元组，再退回**二元组**（8 字节对齐）。结果：
**q4k_ffn_an 变成 4xB128 + 16xB64，与 nvcc 完全一致**，循环 966 -> 950（nvcc 989）；
q6k_gemvr 为 6xB128 + 16xB64 + 4xB32 + 4xU8（30 条，少于 nvcc 的 36）；
c8r 的 B64 数已追平（8），但 B32 仍是 nvcc 的两倍。

这与"全局加载加宽决定性有害"的结论不同：那次是超出可证明对齐去加宽，这次只合并邻接与对齐都已确立的字。

**结果：吞吐 -15%，已回退。** counting 45.07（原 53.21）、repeat 44.77（原 52.70）、
long 41.93（原 48.78）；prose 无结果行；dialog `text same`。

**这重试了一条已关闭的轴。** 既有规范明确写着全局 load 加宽有害、已两次实测关闭，并给出机理：
宽 load 需要对齐连续寄存器段，既约束分配器，又减少调度器可重叠的独立 load。此前一次 2 字/8 字节
合并实测 repeat 42.25 对 49.12（-14%），本次 -15%。所以**对齐 nvcc 的宽度分布不是充分目标**——
nvcc 的分配器与调度器不同，同样的宽度不带着同样的代价。

过程错误值得记录：那条关闭结论被当作"另一种变换"而没有先检索。所做的区分（可证明对齐 vs 超出对齐）
虽然真实，却与结论无关——害处来自寄存器段约束与重叠度损失，不是对齐安全性。

对拍为 **88 OK / 5 FAIL / 7 SKIP**，不变。83 个核中 24 个改变，全部指令数下降（-9 到 -16）；
ffn_an 的 -16 恰是它去掉的 16 次 B32 事务。两个 prefill 变体因对齐对要求多占 8 个 GPR
（q6k_gemv2r 112->120、q6k_gemvc6r 136->144），均未跨过占用率粒度。宿主 coverage 36/36，
kcaps 与 profile 一致性 PASSED，三种宏配置均可构建。

### 8.91 更正：占用率不是解码约束，方向是每发射固定开销（2026-12-16）

上面若干节（8.84、8.85、8.88）把 ffn_an 的 2 倍归因于占用率：常驻 16 warp 对 nvcc 32，来自 88 GPR 对 60。
**该归因此前已被一次直接实测证伪，不应被复用。**

实测：同一个 `q4k_gemvr`，N=2048 时 warps=128、block=512、grid=8 -> 16 warp/SM，**10.59 GB/s**；
N=65536 被 `gemv_warp_cap=256` 截、block=256、grid=32、共享 35072 限 1 block/SM -> **8 warp/SM**。
**占用率减半而带宽升 2.7 倍**，二者反相关，故占用率不是约束。（另注：`--prof` 里的 `lm_head` 是*阶段类别*
不是独立核，它发射同一个 `q4k_gemvr`。）

**真正机理是摊销。** 大 N 时每 warp 走很多行组、内层循环长、访存持续在飞；小 N 时 128 行组对 128 warp，
每 warp 只执行循环体**一次**，每 token 都付全部每发射固定开销：x 暂存、两次 `__syncthreads`、digit 表、
跨 lane 归约写回、门铃延迟。

**所以方向是降低/摊销每发射固定开销——更多 GEMV 融合、缩短前奏尾声——不是追寄存器。** 这也重新定位了
除法发现：带运行期除法的 scale/digit 表构建正是*那份固定开销的一部分*，每发射都付，这才是它重要的原因，
而不是因为它在稳态循环里。

同样已证伪、不要重试：删指令降寄存器（删 S2R 同时失去它们顺带的写屏障延迟覆盖，-4%）；标量寄存器原地
复用；源码级把 load 上提到首条 IMMA 前；SEG/block 几何改动；NIR 层 `hoist_loads`；减 IMMA NOP 填充。

### 8.92 融合方向在引擎里已基本实现（2026-12-16）

8.91 把"更多 GEMV 融合、缩短前奏尾声"列为方向。先查引擎已经做了什么，再提方案：

- **llama 的 FFN 是一次发射。** gate/up 为 Q4_K 且对齐守卫通过时，`llm.c` 走 `ffn_an`：
  *"add + norm, gate/up and silu*mul in one launch"*。Llama-3.2-1B（FF=8192）即 `ffg = 512` 行组配
  `warps = 128`、block 512——每 warp 四个行组。
- **回退路径也是批量的**：`w_gemv_n(wg, yg, ng, 2, ...)` 把 gate 与 up 作为一次批量调用，不是两次发射。
- **合并的 gate_up 张量**由 `ad->fused_gate_up` 处理（phi3），`w_up.row0 = n_ff`。
- **attention** 已有融合 qkv，`*_rope_an` 变体把 GEMV + rope + add + norm 融合。

所以 gate/up 融合这个最显然的候选**已经做了**。剩下的每发射固定开销是激活量化前奏（x 暂存、两次
`__syncthreads`、digit/BT 构建、跨 lane 归约写回）加门铃延迟——而前奏确实依赖 x，x 每 token 都变，
无法跨发射上提。

激活量化前奏也正是运行期除法所在（8.88），这才是它们作为*每发射固定开销*而非稳态循环工作重要的原因。

### 8.93 当前板态重测参考：差距 1.87 倍，目标可达（2026-12-16）

同板期、每用例干净复位、每次启动核对 md5。nvcc 参考 `0e5c22e7`：

| 用例 | nvcc | kudacc `9cf777af` | 倍数 |
|---|---|---|---|
| repeat（64 tok） | **98.41**（prefill 242 ms，decode 640 ms） | 52.70 | 1.87x |
| long（1000 tok） | **93.06**（prefill 249 ms，decode 10734 ms） | 48.78 | 1.91x |

所以 Orin Nano 上约 100 tok/s **已被证明可达**——nvcc 就是存在性证明——此前"目标高于内存带宽天花板"
的推断是错的，不可再用。prefill 也约 2 倍（242 对 497 ms），故差距是系统性的，不是某一阶段。

积累记录里与"剩余超出量在哪"相关的两条更正：

- **q4k_ffn_an 上静态 stall 有预测力**（静态 3.33x 对运行时 3.26x），与 portable 阶段的结论不同。
  所以 stall 对*这个核*是可用信号。
- **IADD3/LOP3/SHF 的超出不是 load 地址算术。** 加宽 load 后这些计数完全不变；地址本就是共享基址对加
  立即偏移。超出是**digit 表的反量化位运算**——激活量化前奏里的 nibble 掩码/移位/或打包。这与 8.92
  定位的固定开销位置一致。

另一条更正：本架构 IMAD 计数不是融合度量——nvcc 的 317 条 IMAD 里约 202 条是 MOV/立即数惯用法
（`IMAD R,RZ,RZ,R`、`RZ,RZ,IMM`、置零），真乘加仅约 73 条。

### 8.94 ffn_an stall 分解：2.17 倍究竟在哪（2026-12-16）

该核上静态 stall 有预测力（8.93），所以按 opcode 分解是目前最直接的信号。我们 **8267** 对 nvcc
**3809** = 2.17x，运行时 2.00x。

| opcode | nvcc stall | 我们 stall | 超出 | 占我们 |
|---|---|---|---|---|
| **NOP** | 0 | **1200** | +1200 | 14.5% |
| **IADD3** | 171 | **1125** | **+954** | 13.6% |
| LOP3 | 463 | 1040 | +577 | 12.6% |
| ISETP | 294 | 730 | +436 | 8.8% |
| IMAD | 577 | 614 | +37 | 7.4% |
| SHF | 205 | 552 | +347 | 6.7% |

两项主导，性质不同：

- **NOP 1200 无法靠减填充回收。** 16 IMMA × 5 NOP × delay 15 = 1200，精确吻合。npad=4 实测破坏正确性
  （58 OK / 35 FAIL），填充不能简单缩短。nvcc 零 NOP 是因为其 IMMA 消费者天然离得远——要回收必须
  *移动消费者*，而那正是已被固定锚与可移动单元两种形态双双证伪的调度轴。
- **IADD3 +954 是最大的可动手项。** 我们发 261 条对 nvcc 89 条，*且*每条停顿更长（平均 delay 4.3 对
  1.9）。指令更多**且**依赖停顿更深，是串行链的特征而非单纯条数。按 8.93，超出来自 digit 表反量化算术，
  不是地址。

digit 构建的每元素链是 `FMUL -> F2I(17) -> IADD3(bias) -> LOP3(xor) -> SHF/LOP3(nibble 打包) -> STS`。
八次迭代逻辑上独立，而停顿比 nvcc 长，说明它们没有充分重叠——与已记录的 WAR/复用机理一致：短命值在
迭代间共用寄存器。

**给接手者的提示**：两个显然的掩码融合都已关闭——通用 LOP3 融合实测 -5.9%，而
`(l & m) | (hh4 & ~m)` 虽是 LOP3 一条能做的三输入选择，也落在同一结论下。有产出的问题是重叠，不是条数。

### 8.95 花寄存器换 WAR 解除：在关键核上无效（2026-12-16）

8.94 指向重叠而非条数。此前所有寄存器工作都在*减*寄存器以提占用率——而 8.91 表明占用率不是解码约束。
反方向没试过：**花**寄存器阻止短命值跨迭代共用，让 digit 构建的八次独立迭代能重叠。

试了两种形态：

- **把每个值持有到块尾**：构建失败——`gemm: out of GPRs (247 values live at once)`。无界的不共用负担不起。
- **只把短命值（跨度 < 8）延长 8 个槽**：能构建。83 个核中 67 个改变，几乎全是**+8 GPR** 换 0-5 条指令。

**`q4k_ffn_an` 逐字节不变**（88 GPR、1627 条）。它的值跨度本就 >= 8，有界延长在那里根本不触发。
所以该实验无法作用于承载最大差距份额的核，却让另外 67 个核多占寄存器换微不足道的指令变化。
已回退，未花板端时间——静态证据已足够决定。

记录以免盲目重入：靠延长活跃区间解除 WAR，已在 load-MLP 形态（早前记录：分离寄存器后 maxLDGrun 仍 2-3）
和本次 ALU 链形态都试过，两次主导核都不响应。

### 8.96 乘加融合：形态正确，但破坏了偏移剥离（2026-12-16）

按**操作数形态**分解 IADD3 超出量才定位到这一点：

| | nvcc | 我们 |
|---|---|---|
| 立即数 | 68（平均 delay 1.9） | 106（平均 4.7） |
| 常量 bank | 22（平均 1.9） | 29（平均 6.0） |
| **寄存器-寄存器** | **0** | **97（平均 4.7）** |

nvcc **一条寄存器-寄存器 IADD3 都不发**。我们的是 `IMAD`（加数恒为 RZ）后跟一条读其结果的 `IADD3`
——IMAD 一条就能做的乘加。`nir_op_imad`（`src0*src1+src2`）存在，所以融合可表达。

实现为 NIR pass `iadd(imul(a,b), c) -> imad(a,b,c)`，乘法带单使用守卫，并发射。**它触发了，而且更差**：
ffn_an 1627 -> 1825 条，q4k_gemvr 1546 -> 1998，产物 +23%（2733328 -> 3351984 B），寄存器略降（88 -> 80）。

**机理**：把 `iadd` 变成 `imad` **把加数从 `peel_const_offset` 眼前藏了起来**——后者沿 iadd 链把常量拉进
LDG 立即数，并让一整段共用一个 64 位基址对。链断了，每次访问各自重建基址，多出的 IMAD.WIDE 与 IADD3
超过融合省下的。这与已记录的逆向常量 peephole 是同一个相互作用：下推 `(x+C)*K -> x*K+C*K` 存在的*目的*
就是把加数暴露给剥离器，而本融合把它撤销了。

所以融合在代数上对、在**地址上下文**里结构上错。可行版本必须排除结果流向 load/store 偏移的 iadd，
这正是早前记录说加任何逆向常量 peephole 之前必须先做的限制。

**该受限版本已实现，并就此关闭这条杠杆。** 加了传递式 `feeds_memory` 守卫，先保守（任何通往任何 intrinsic
的路径），再改为**按槽判定**——只有*地址*操作数算数，被存的*值*可以安全融合（`load_ssbo` src1、
`store_ssbo` src2、`load_shared` src0、`store_shared` src1）。结果：**只有一个核改变，`fence_probe`，
差一条指令。** 其余候选全部通往访存地址。

所以那 97 条寄存器-寄存器 IADD3 **终究是地址算术**。此前"超出来自 digit 表反量化而非地址"的说法对
**LOP3/SHF** 位打包成立，对 IADD3 索引算术不成立——它们是同一前奏里的两个不同群体。而地址链削减正是
已多次实测中性的那条轴（基址对缓存、重结合、上提）。

**关闭结论**：乘加融合在触发处有害、在安全处无效。本代码库里它没有窗口。

**这里发现两个可复用的坑：**

- **`exec_list_is_singular()` 对真正单使用的 NIR def 返回 false。** 用它做守卫时 **69943** 个候选全被拒，
  pass 看起来完全不触发。显式 `nir_foreach_use` 计数得 1，而它得 0。要显式计数。
- **在活跃的 `nir_foreach_instr_safe` 下删两条指令会让编译器空转**（100% CPU、无输出）。先收集候选再改写
  ——与插入控制流同一条规则。

### 8.97 Adreno 后端在 `--target all` 上崩溃，属既有缺陷，且阻塞交付产物（2026-12-16）

试图用 `build_kfatbin.sh` 刷新已提交的交付镜像 `projects/kuda/cubin/ops.kfatbin`（它早于 fp64 工作，
最后一次构建在 commit `d91c35e8`）失败：**`kudacc-qc` 以 status -1 死亡**，并先 dump 出问题的 NIR。

**属既有缺陷，非 fp64 工作引入。** 做了 A/B：把两个前端文件 checkout 到 `098f3d03~1`（fp64 扩展启用之前），
清空前端对象树重编 `kudacc-qc`，再跑：**同样崩溃**。随后恢复；orin.nano 产物逐字节回到 `9cf777af`。

崩溃上下文：紧接 `q4k_gemvc8r2` 的 pointer_model 拒绝之后，在 qc 真正编译的第一个核上。dump 的 shader 为
`MESA_SHADER_COMPUTE`、`workgroup_size 128,1,1`、`num_ssbos 3`、`shared_size 35072`、
`bit_sizes_float 0x20`（仅 32 位——所以没有 fp64 漏进 Adreno 路径）、`uses_wide_subgroup_intrinsics: true`。
dump 之前没有任何诊断，所以是崩溃而非被拒绝的 lowering。

**已修复（同一会话）。** `lldb` 定位到 `ir3_context_error`，消息为
**"Unhandled intrinsic type: prmt"**。`__byte_perm` 降到只有 NV 后端实现的自定义 `prmt` intrinsic；
ir3 对它**直接 trap**而不是拒绝。首个失败核：`q4k_gemv`，在 12 个核编译成功之后。

修法：codegen 里按目标的 `prmt` 门禁，由 driver 设置，拒绝时归因到 `inline_ptx`（`prmt.b32` 子集）。
随后失败关闭门禁逐条暴露陈旧账本项。**一刀切更新账本是错的**：`q4k_gemv` 在 portable 配置下对 qc 是
*发射*的，而 `q4k_gemv3r_rope_an` 在那里是因 `warp_shuffle` 拒绝、不是 `inline_ptx`。每一项都必须按
**该配置下实际上报的原因**设置。

三种宏配置现在都能为**两个**目标构建。容器已重生成：**3035040 B**，orin.nano 78 发射 / 5 divergent /
4 拒绝，qcom8gen3 54 / 2 / 31。orin.nano 的 cubin 与已上板验证的 `9cf777af` 逐字节相同，无需复测。
coverage 36/36，kcaps PASSED。

**原影响，现已解决**：此前无法为所有目标重生成已提交的 `ops.kfatbin`。orin.nano 那一半已完整验证
（`9cf777af`、对拍 88/5/7、五用例 e2e 全绿）；容器里 Adreno 那一半是陈旧的。把这记为待修缺陷，而不是提交
用 `--target orin.nano` 构建的半个容器——那会静默丢掉 q8b 镜像。

### 8.98 上游合并：四个归约核变小，账本生成器有三个潜伏缺陷（2026-12-16）

把 `origin/main` 合入 `projects`（rv/v3d 后端、`q4_0_*`/`q6k_*w` 算子）与 `hardwares`
（raspi5 kuda/v3dcompiler，与 nvidia 不相交）需要把驱动改成四 entry 的 `struct target_run`。
过程中暴露三件值得记录的事。

**rv/v3d 后端没有能力报告。** 它们既不接受 `--report` 也不产出报告文件，只有 nv 和 qc 有。
统一的 per-target argv 因此死于 `kudacc-v3d: unexpected argument --report`。已给
`target_run` 加 `has_report`。

**`--target all` 新增了 rv+v3d，在没有 RV 交叉工具链的机器上打断了交付构建。**
`build_kfatbin.sh` 与 `test_coverage.sh` 都用 `--target all`，但账本只有两列，
`enforce_coverage` 也只校验 `tr[0]`/`tr[1]`。门禁结果被一个它根本不检查的可选工具链绑住了。
已加 `--target gpu`（nv+qc，即账本的两列）并在两处使用；`check-ops` 现在用账本构建 nv+qc，
再单独构建 raspi5，三个校验器都仍然跑到。

**`gen_ledger.py` 有三个潜伏缺陷，全部由这次合并暴露：**

1. `record_size` 只做字段求和（840），但结构体最大成员是 `uint32`，编译器会补齐尾部。
   上游新增的第九个 `uint16`（`block_dim_present`）让裸和变成 842，补齐后是 **844**。
   于是第一个之后的所有名字都解成空串。现在按 4 向上取整，并加了漂移守卫：解出的名字若为空
   或不在报告里就直接失败——布局陈旧必须响亮报错，而不是把核报成"未归因"。
2. codegen 拒绝表只按核名做键，前提是"codegen 拒绝与目标无关"。per-target 的 `prmt` 门
   证伪了它：`q4q6k_gemv3r` 在 nv 上是 `warp_shuffle`、在 qc 上是 `inline_ptx`，而 qc 后跑，
   把 nv 的原因覆盖了。现在按 (目标, 核名) 做键。
3. `diverge` 表与目标无关，但 `route_topk` 在 nv 上逐位精确（原生 fp64）、在 qc 上仍然发散
   （已声明的窄化）。现在改为 per-target，带 `*` 默认值。

**产物差异只有四个核，且都变小。** 旧 cubin `9cf777af`（2733328 B）对合并后 `efc9f91a`
（2732944 B）：两边都是 83 个核，无增无减，只有

| 核 | 旧 B | 新 B |
|---|---|---|
| add_rmsnorm | 4544 | 4400 |
| add_rmsnorm_rows | 4800 | 4624 |
| gdn_step | 18800 | 18752 |
| softmax | 5776 | 5664 |

原因：上游把 TU 全域的 `prog_uses_shfl` 扫描换成了**可达性**扫描。ops_all.cu 把所有算子链进
一个 TU，旧扫描只要*任意* device 函数用了 shuffle 就给该核打标。`gdn_step` 现在是
`uses_shuffle=0, shared=0`（此前被误标）。

合并产物的板端对拍：**88 OK / 5 FAIL / 7 SKIP**，与合并前基线一致；五个失败正是已声明发散的
那组（`idx_scores` fp64 加四个 `fp_residual` rope_an 核）。门禁：`check-ops` 72 ok / 0 FAIL、
kcaps ALL PASSED、两目标各 73 核覆盖、cubin/q8b/v3d 全部校验通过。tensor 账本的 qc 列现在是
**真实 stage 证据**（来自真实 qc 运行的 54/2/31），因此删掉了"未验证镜像"的告示。

`efc9f91a` 的五用例 e2e（每用例干净复位并校验 md5）：prose **52.78**、counting **53.21**、
repeat **52.70**、long **48.77**——在噪声范围内复现 `9cf777af` 基线
（52.72 / 53.21 / 52.70 / 48.78）。这次合并对性能中性。

### 8.99 调度器跳过了热点 GEMV 循环的大部分：96 条指令的上限（2026-12-16）

在合并产物上重测，`q4k_ffn_an` 是 **1627 条指令对 nvcc 的 1584**（1.03 倍），但
**静态 stall 8267 对 3809**（2.17 倍）。差距在 stall 而不在指令数，而主导核上的 2.17 倍
正好对上端到端的 1.87–1.91 倍。

delay 直方图把它定位了。nvcc：689 条 delay 1、434 条 delay 2，只有 11 条 delay 6。
kudacc：582 条 delay 2、**712 条 delay 6**、81 条 15、63 条 13。712 条 delay 6 里有
**580 条是 class-0 ALU**——也就是说 `nv_retime_straight` 有机会缩短却没缩，因为这些 stall
是真实的相邻依赖。nvcc 靠*重排*避开它们，而重定时pass 明确不重排。

重排是 `nv_schedule_runs` 的职责，而它被跳过了。它的 run 边界是 `s2class(op) < 0`
（任何未知 class 的 opcode），然后套用：

```c
if (n < 3 || n > 96) { i = j; continue; }
```

**超过 96 条指令的 run 被整段跳过。** 在合并 cubin 上实测：

| 核 | 指令数 | 落在 >96 run 里的指令 | 占比 |
|---|---|---|---|
| q4k_ffn_an | 1627 | 510（run 166/172/172） | 31% |
| q4k_gemvc8r | 5206 | 1844（513/412/583/336） | 35% |
| q6k_gemvc8r | 8642 | 5385（3502/461/448/475/402/97） | 62% |

`q4k_ffn_an` 只有 **48%** 的指令落在调度器可用的 run 里。重定时 pass 只按真实控制流划边界，
所以它看到的平均 run 长 46.6，而调度器看到的是碎片——两个 pass 对"什么是一个 run"的理解不一致，
吃亏的是调度器。

修法：把超长 run 切成 96 条的窗口，而不是跳过。窗口保持原顺序，因此跨窗依赖仍然成立；
窗口遗留的未决 barrier 被携带下来，在下一个窗口**重排之后**OR 进它的第一条指令，
这样等待就不会被推到消费者之后。scoreboard 是更晚才分配的
（`sched_scoreboards` 在 `nv_asm_finish` 之后跑），所以在这里重排是安全的。

**实测：覆盖率这个统计量高估了这个杠杆。** 切窗改动了 31 个核，总静态 stall 从 587546 降到
572458（**-2.6%**）：`q6k_gemvc6r/c7r/c8r`、`q4k_gemv3`、`iq1m_gemv`、`q4k_gemv` 降 6–8.5%，
但多数核只降 0.2–1%，而 **`q4k_ffn_an` 逐字节不变**。也就是说主导核并不受益，这是个小收益，
不是 run 覆盖率占比暗示的 2 倍。

**对 8.94 分解的两处更正（来自对两个 cubin 的解码）：**

- **nvcc 的 `q4k_ffn_an` 同样有 16 条 IMMA。** 两个产物都走 tensor 路径，差别不在
  tensor 与 portable 之间。独立佐证：把 `KUDACC_TENSOR` 置空构建（`ops_DIV`、`ae1e2b34`），
  `q4k_ffn_an` 与 tensor 构建**逐字节相同**（`46a27cb6`），说明该宏根本不 gate 这个核。
- **nvcc 在那里有 12 条 NOP，不是零。** kudacc 有 80 条（每条 IMMA 5 条）、delay 15。
  可寻址的 padding 超出量约 1020 cycle，而不是 1200。

切窗为何漏掉 `ffn_an`：**IMMA（0x037）的 `s2class == -1`，所以它是 run 的断点。**
调度器永远看不到含 IMMA 的 run，因此无法把无关工作搬进 IMMA 的 82 cycle 阴影里——
后端改用 5 条显式 NOP 顶替。要让 IMMA 可调度，需要为它正确实现 `s2sets` 解码，
这正是 8.94 记录为"在此前形态下已被否证"的"搬动消费者"那条轴。

### 8.100 IMMA：padding 是无条件的，而消费者确实很近（2026-12-16）

对两个 cubin 里 IMMA 邻域的解码把机制定位清楚了。

**nvcc** 以 `delay=1`、`wr=7 rd=7`（无 scoreboard）连发 IMMA，中间穿插 delay 1–2 的真实
LOP3/IMAD 工作。它第一组的六条 IMMA 各自独占一个累加器：`R12、R16、R20、R24、R28、R32`，
而且每条都满足 `dst == srcA`。

**kudacc** 给每条 IMMA `delay=7`，后接 **5 条 delay 15 的 NOP**，并且在互相独立的 IMMA 之间
复用同一个累加器：十六条里有六条的目的寄存器都是 `R44`。

两个候选原因用实测分开了：

- **累加器复用确实存在，但它不是 padding 的来源。** `nv_backend.c` 在每条 IMMA 之后硬编码
  `int npad = 5;`，无条件。一个只延长 IMMA D 活跃区间的定向 pass
  （`KUDACC_IMMA_SPACING=24`，把每个 D run 多持 24 个位置，让分配器换一个）把不同累加器数
  从 4 提到 5，静态 stall 从 8267 动到 8251，而 **NOP 仍是 80**。无效；已回退，
  回退后重编逐字节一致（`487e19ad`）。这与 8.95 那个通用的 span<8 延长是*不同*机制，
  现在也一并关闭。
- **消费者确实很近。** `q4k_ffn_an` 的全部 16 条 IMMA，其 D run 的第一个读取者都只在
  **8–12 条指令**之外，提供 **15–29 cycle**，而重定时器建模的 IMMA 延迟是 82 cycle。
  所以在当前指令顺序下 padding 不可去——当 delay 字段上限为 15 时，
  5 条 NOP × 15 恰好是覆盖 82 cycle 所需的最少指令数。

因此这一项剩下的唯一杠杆是**把无关工作搬进 IMMA 的阴影**，而它被结构性地挡住了：
**IMMA（0x037）的 `s2class == -1`，所以它在 `nv_schedule_runs` 里是 run 的断点。**
调度器永远看不到含 IMMA 的 run。要让它可调度，需要为它的 A(4)/B(2)/C(4)/D(4) 寄存器 run
正确实现 `s2sets` 解码；之后 `npad` 才能变成"实际消费者距离"的函数，而不是常量。

这是具体的下一步，而且比早期记录否证的"调度那条轴"更窄：那些尝试是在 IMMA 对调度器
仍然不可见的前提下搬动消费者的。

### 8.101 四个调度/padding 实验，全部实测后回退（2026-12-16）

四个都构建、实测、回退了；代码树回到已验证的合并状态，交付产物重编**逐字节等于 `efc9f91a`**。
记录在此，避免重复进入。

| 实验 | 静态 stall | 板端 | 结论 |
|---|---|---|---|
| 把 >96 的 run 切成窗口 | 587546 → 572458（**-2.6%**） | repeat 52.75、long 48.82（对 52.70 / 48.77） | **中性**，回退 |
| 延长 IMMA D 活跃区间（+24） | 8267 → 8251，NOP 仍 80 | 未花板时 | **无效**，回退 |
| NOP 归为 class 0（空寄存器集） | 8267 → 7227（-12.6%），NOP delay 全 15 → 2 | 未花板时 | **不安全**，回退 |
| 只修正 IMMA 模型（class 5、4 寄存器 D、lat 82） | 875726 → 877318（**+0.18%**） | 未花板时 | 略变差，回退 |

**NOP 归 class 0 这个结果是个值得写清楚的陷阱。** 它看起来像 12.6% 的收益：80 条 NOP 全从
delay 15 塌到 delay 2。但这不是收益，是正确性缺陷。在 `nv_retime_straight` 里 IMMA 的
`s2class == -1`，于是落进 `cls < 0` 分支，被记成 `rdy[dst] = T + 6`——**单寄存器、6 cycle**，
而不是 4 寄存器 run、82 cycle。它上面那行 `if (op == 0x037) lat = 82;` 对该分支是死代码。
于是重定时器以为 D 几乎立刻就绪，把真正必需的 padding 剥掉了。当前唯一保住 IMMA 正确性的
就是那个无条件的 `npad = 5`。

**这整个方向的结构性障碍：** `nv_retime_straight` 只能*缩短*
（`if (pc == 0 && want < orig && want <= 15)`），从不加长，而 delay 字段上限是 15。
所以要去掉 blanket padding，必须先加一个在实际间隙不足时*插入* stall 的机制。在它存在之前，
任何让 padding 在重定时器看来"可去"的改动，产出的是静默错误而不是速度。

真正站得住的工作顺序：(1) 给 IMMA 正确的 class/操作数/延迟模型；
(2) 加按需 stall 插入，让重定时器能加长；(3) 之后才去掉常量 `npad`，让调度器去填阴影。
单独第 1 步是小幅回退（+0.18%），所以不能当作"修复"单独落地。

### 8.102 按类别的 profile：decode 时间到底花在哪（2026-12-16）

`--prof` 在每次 launch 后同步（`launch1d`），所以每个类别的时间就是该核自身时间加 launch 开销
——归因是真实的，不是排队假象。在已验证产物 `efc9f91a` 上，
`--prompt Count --ctx 256 --tokens 3`（11 prompt tok、prefill 345 ms、decode 51 ms），
核内总计 394.3 ms：

| 类别 | 调用 | ms | 占比 | us/次 | GB/s |
|---|---|---|---|---|---|
| gemv q4k | 336 | 143.7 | 36.4% | 427.67 | **15.66** |
| emb row | 13 | 137.6 | 34.9% | **10582.74** | -- |
| attention | 208 | 40.4 | 10.2% | 194.11 | -- |
| gemv q6k | 80 | 36.6 | 9.3% | 457.63 | 15.98 |
| lm_head | 3 | 13.1 | 3.3% | 4357.23 | **49.45** |
| rmsnorm | 189 | 13.9 | 3.5% | 73.73 | -- |
| rope | 56 | 6.2 | 1.6% | 110.54 | -- |
| add/mul/silu | 80 | 2.5 | 0.6% | 31.38 | -- |

有两处突出，而且指向不同方向：

- **`emb row` 的 10.6 ms/次是测量假象，不是成本。** 它的每条分派路径都极小
  （`launch1d(f_q4k_row, K/256, 64)` 在 K=2048 时是**一个 64 线程的块**），launch 轨迹也确认
  `n=8 block=64`。"一次性 setup"这个假设已实测**否证**：轨迹显示 emb row 的 #1..#7 次
  间隔 41/21/17/15/15/14 ms，即该成本每次都出现，而不是只落一次。真正原因在 `launch1d`：
  `t0 = now_ms()` 取在那条对前 20 次 launch 触发的 `printf("llm: launch #...")` **之前**，
  而该 printf 走慢速串口控制台。13 次 emb row 全落在这个窗口里，于是全被计入控制台时间；
  rmsnorm 的 189 次大多落在窗口外，所以读数是 73.73 us。已把 `t0` 移到 printf 之后修掉。
  **不要把旧 profile 里前 20 次 launch 所属类别的读数当成真实值。**
- **`gemv q4k` 跑在 15.66 GB/s，而 `lm_head` 达到 49.45 GB/s**——同一设备上两种 Q4_K GEMV
  形态之间差 3.2 倍。`lm_head` 就是"内存系统能比逐层 GEMV 快得多"的存在性证明。
  两者都走同一条 `w_gemv` 分派；差别在 N（128256 切成 65536 对 4096/1024）、核变体
  （`f_q4k_r8s1` 只在 `nr >= 4096 && K <= 2560` 时启用）、以及 `gemv_warp_cap`——
  它在 Orin 上保持 **256**（只有 `warp_size == 64`即 Adreno 时才提到 1024）。

**发现并修掉的工具缺陷**：基准脚本的 `prof` 用例在双引号命令里用了 `\\"` 而不是 `\"`，
于是板端收到 `--prompt \Count`，该行其余部分被切掉。它静默地跑了一次 64 token 生成、
**没有 `--prof`**，并报出 52.55 tok/s——看起来像有效测量，其实根本不是 profile 用例。
`prof4` 不受影响（它的 prompt 是单个词）。已改为 `\"`。

### 8.103 同用例 nvcc 对 kudacc 的 profile：GEMV 占超出量的 87%，且是带宽问题（2026-12-16）

两个产物跑完全相同的用例（`--prompt "Count from 1 to 30 separated by commas."
--ctx 512 --tokens 24 --ignore-eos --prof`），21 prompt + 24 gen token，调用次数完全一致。
nvcc `0e5c22e7`：prefill 405 ms、decode 336 ms。kudacc `efc9f91a`：prefill 490 ms、decode 601 ms。
核内总计 **732.4 ms 对 1083.3 ms = 1.48 倍**。

| 类别 | 调用 | nvcc us/次 | 我们 us/次 | 倍数 | nvcc GB/s | 我们 GB/s |
|---|---|---|---|---|---|---|
| gemv q4k | 1728 | 191.45 | 301.04 | 1.57x | **40.31** | **25.63** |
| gemv q6k | 480 | 143.83 | 281.51 | 1.96x | 50.83 | 25.97 |
| lm_head | 24 | 2274.61 | 4360.16 | 1.92x | 94.73 | 49.42 |
| attention | 704 | 82.67 | 105.29 | 1.27x | -- | -- |
| rmsnorm | 1083 | 47.73 | 68.89 | 1.44x | -- | -- |
| rope | 240 | 51.79 | 66.23 | 1.28x | -- | -- |
| add/mul/silu | 432 | 33.15 | 35.56 | 1.07x | -- | -- |
| emb row | 44 | 3164.65 | 3197.29 | **1.01x** | -- | -- |

把 350.9 ms 的超出量按类别分解：

| 类别 | 超出 ms | 占超出量 |
|---|---|---|
| gemv q4k | 189.4 | **54%** |
| gemv q6k | 66.1 | 19% |
| lm_head | 50.0 | 14% |
| rmsnorm | 22.9 | 6.5% |
| attention | 15.9 | 4.5% |
| rope | 3.5 | 1% |

**三个 GEMV 类别占超出量的 87%**，而且在相同逻辑流量下带宽都低 1.6–1.9 倍。这就是目标；
IMMA padding 那一项（8.100）是它的一个子部分，不是另一条轴。

**`emb row` 已确认是假象**：两产物之间 1.01 倍，即完全一致，正如"printf 落在计时区间内"
的解释所预测（8.102）。它不是杠杆。在 profiler 修复落地、重编二进制部署后重测
（repeat 52.74，即对吞吐中性）：emb row 是 **nvcc 2549.44 us/次 对我们 2590.31，1.02 倍**
——仍然很大，但那是两个产物共有的平台属性，因此也不属于差距的一部分。

给后续接手者的两条结构性说明：

- 该差距**不是固定的 per-launch 开销**：`add/mul/silu` 在 33 us/次上是 1.07 倍，
  若存在足以解释 gemv 的 +110 us 的常量附加成本，它也会体现在那里。
- `q4k_gemvc8r` 把 **238 条 load 中的 123 条堆在 barrier B5** 上，648 条指令带 wait mask
  0x20，而 nvcc 把 load 均匀分布在 B0–B5（24/12/28/11/19/26）。这是真实的串行化，
  但 c6r/c7r/c8r 只在 **T == 6/7/8**（prefill 批处理）时分派，因此与单 token decode 的差距无关。
  确实在 decode 路径上的 `q4k_ffn_an`，其写 scoreboard 已经分布均匀（15/12/9/9/9/13）。

### 8.104 静态 stall 不是"同产物内改动"的验收信号（2026-12-16）

又两个单变量实验，都在板端实测后回退。代码树回到已验证状态，产物重编**逐字节等于 `efc9f91a`**。

| 实验 | 静态 stall | 板端 repeat | 板端 long | 结论 |
|---|---|---|---|---|
| 基线 `efc9f91a` | 875726 | 52.70 | 48.77 | -- |
| `S2_FLOOR` 2 → 1（最小发射间隔） | 833542（**-4.8%**） | **52.54** | **48.64** | 中性/偏负，回退 |
| 从 scoreboard drain 去掉 store/LDS | 875726（**0.0%**） | 未花板时 | 未花板时 | 无效，回退 |

**floor 这个结果是要点。** nvcc 在 `q4k_ffn_an` 的 1584 条里有 689 条用 delay 1，而我们的下限是 2，
所以下调它看起来很有依据：它把 564 条指令移到 delay 1，总静态 stall 降 4.8%，
宿主门禁保持 72 ok / 0 FAIL，板端对拍 **88 OK / 5 FAIL / 7 SKIP** 不变。
但两个头条用例都**慢 0.3%**。

所以 8.93 的"静态 stall 可预测吞吐"在它当时测量的**跨产物**比较上成立
（静态 3.33 倍对运行时 3.26 倍），但**不能外推到同产物内的扰动**。
4.8% 的静态改善什么也没换来。调度/stall 类改动的验收必须是板端实测；
静态 stall 只能用来提出假设。

**drain 实验**把 `store || op == 0x184` 从 `sched_scoreboards` 的 `drain` 条件里去掉，
这样 store 或 LDS 就不再强制 `need |= outstanding`（等待*所有*未决 load barrier）。
动机：`ffn_an` 在权重 load 循环里用 STS/LDS 建 digit 表，那里的无条件 drain 会把 load 与
建表工作串行化，可能解释带宽赤字。结果：**零个核的 stall 变化**。
在 floor 为 2 时，这些额外等待已被 per-register 的 `reg_bar` 跟踪与 `SB_BATCH` 蕴含，
所以那个无条件 drain 是冗余而非有害。仍然回退，因为它在无实测收益的情况下增加风险——
该函数自己的注释就记录了"去掉保守等待曾破坏共享内存归约"。

**测量可靠性（同一产物多次重复实测）**：头条吞吐用例稳定在约 ±0.4%
（repeat 52.70 / 52.75 / 52.70 / 52.54 / 52.74；long 48.77 / 48.82 / 48.77 / 48.64），
但 **`--prof` 的类别数字并不稳定**：同一产物同一用例，rmsnorm 先 68.89 后 157.53 us/次，
attention 先 105.29 后 64.48，核内总计先 1083.3 后 1209.0 ms。
逐 launch 同步使 profile 对 IPC/控制台时序敏感。`--prof` 只用于粗粒度归因，
每个 A/B 的判定都要用吞吐用例。

### 8.105 寄存器数是 nvcc 的两倍，但 occupancy 相等——且所有静态代理量现均已被证伪（2026-12-16）

寄存器测量是真实的。取自板端自己的 kernel 加载行，同用例、同引擎、同 launch 几何，只有 cubin 不同：

| 核 | nvcc regs | 我们 regs |
|---|---|---|
| q4k_gemv | 50 | 104 |
| q4k_gemvr | 60 | 96 |
| q4k_ffn_an | 60 | 88 |
| q6k_gemv | 90 | 120 |

**"驻留 warp 减半，因此带宽减半"这个推论是错的，在此撤回。** 它忽略了 shared。
GA10B 每 SM 有 49152 B shared，而两个产物的 shared 尺寸**逐字节相同**
（q4k_gemvr 35072、q6k_gemvr 41480、q4k_ffn_an 16960、q4k_gemvc8r 35072）。
35072 B 时**两侧都只能装 1 个 block/SM**，所以无论寄存器多少，occupancy 都是 8 warp/SM：
我们的 112×256 = 28672 本可容 2 块、nvcc 的 60×256 = 15360 本可容 4 块，但 shared 把两侧都卡在 1。
因此把寄存器降到 80/64 门槛以下不改变任何东西，而降 shared 会让两侧同等受益。

`q4k_ffn_an` 是**唯一**occupancy 真有差别的核（shared 16960 允许 2 块，但 512×88 = 45056 只容 1 块，
所以寄存器是它的绑定上限）。它的寄存器门槛**已被证明在不重写核的前提下不可达**：
活跃集峰值恰有两个共同最大点（digit 表构建与主 GEMV 循环），各需 -10..-18 个寄存器，
而一长串已穷尽的尝试——重物化 ×4、离散 IMMA A 片段、两区域分配、取消宽加载合并、
源码 digit 表对半、源码片段推迟——全部落在 80 或更差。

**MLP 方向的决定性证伪（2026-12-16 已记录，勿重入）。** 在既有贪心调度器内用 feed 优先级
真的做到了成批：**q6k_gemvr maxLDGrun 2 → 16、q4k_ffn_an 2 → 4**，
opseq 87 OK / 6 既有 FAIL / 7 SKIP、`dialog text same`、q6k 静态 stall 7030 → 6717。
吞吐 **52.63 / 48.65 对不加它的 52.67 / 48.69——噪声内相同**。已回退。
所以 maxLDGrun 不是本后端的吞吐预测量，在飞 load 假说已死。

**2 倍逐核差距的状态：机制尚未查明。** 每个静态代理量都已被刻意扰动并上板实测，
没有一个能解释它：

| 代理量 | 扰动 | 吞吐 |
|---|---|---|
| 静态 stall | S2_FLOOR 2→1，-4.8% | -0.3% |
| 调度器 run 覆盖 | 切分 >96 的 run，stall -2.6% | 中性 |
| load 成批 / MLP | maxLDGrun 2→16 | 中性 |
| 加载宽度 / 在飞字节 | 字节折叠守卫、LDG.128 | 中性 |
| 静态指令数 | 标量回退短路，-43..-60% | 中性 |
| 寄存器数 | 多种变体（见上） | 中性 |
| 发射几何 | warp 上限 128/64/32、block 192/256/512 | 只随总 warp 数走 |
| 提高 warp 上限 | KUDA_GEMV_WARPS 512 / 1024 | 52.65/48.73 与 52.55/48.67——中性 |
| scoreboard drain | 去掉 store/LDS drain | 零个核变化 |

每 lane 字节相同、shared 封顶处 occupancy 相同、发射次数相同。
**下一步调查必须是动态的而非静态的**——执行指令数、发散、或 sector 级 DRAM 流量——
因为静态那一侧已经穷尽。板端暴露了 PMU（串口日志里的 `ga10b: PMU`）；
读真实计数器是直接找出 cycle 去向的办法，而不是再提一个静态代理量。

### 8.106 本栈上无法做逐核计时；发散掩码是真实值（2026-12-16）

两次尝试拿到可信的*动态*逐核数字，都失败了，原因值得记录以免后人重造。

**opseq 计时模式（已构建、部署、实测、回退）。** 加了一个模式：每个用例连发 N 次再同步一次，
然后 A/B 交替三轮各取最好。它在这里不成立：报出的 us/launch 无论是哪个核都聚在
~60、~105、~120、~200，而 `q4k_row`、`q4k_row_s32`、`q4k_row_s10`——不同形状——都读
A~105.9 / B~73.3，`q4k_row_k512` 与 `q4k_row_s63` 却读 A~64 / B~114。比值横跨 0.04x 到 25x，
连 trivial 的 `fence_probe` 都读 1.94x。**本栈每次 launch 的 IPC/doorbell 地板是几十微秒，
把核本身淹掉了**，所以加大 reps 或交替都救不回核级信号。已回退；板端 opseq 二进制已还原为已提交版本。

**对方法的结论：** 本平台上唯一可信的信号是**端到端 llm 吞吐**（重复间稳定在约 0.4%）。
`--prof` 有噪声且被同步扭曲；opseq 计时被地板支配。因此每个假设都必须用一次端到端 A/B 来买单，
任何逐核归因都不应被当作决定性证据。

**一个串口日志陷阱：** bb 串口缓存在运行中途**发生了轮转**（跑完只剩 19964 B）。
脚本若在启动前捕获字节偏移、之后用 `tail -c +off+1` 读，就会读过 EOF 而一无所获，
即使运行其实成功了。等待循环里的 `[ off -gt size ] && off=0` 守卫在等待时掩盖了这点，
但最终那次读没有守卫。当一次运行可能比日志活得更久时，按内容读日志，不要用预先捕获的偏移。

**发散掩码假说已证伪。** `q4k_ffn_an` 有 94 条 SEL 而 nvcc 为 0，每条都是
`ISETP`（13 cycle）后接 `SEL Rm, RZ, 0xffffffff, P0`。"当比较结果只用作 if/分支条件时跳过 SEL"
看起来正是记录过的"去掉固定延迟三连带来 +17%"那个杠杆。用 use 扫描实现
（`nir_src_is_if` / `nir_src_use_instr`，以及 `nir_jump_goto_if`）后，产物**逐字节相同**，
即该条件从不只用于分支。掩码是真实值——它们喂给 `LOP3` 以合并嵌套发散掩码：

```
ISETP.EQ P0, |R18|, RZ   ; SEL R21, RZ, -1, P0
ISETP.LT P0, |R19|, 0x8  ; SEL R22, RZ, -1, P0
LOP3 R24, R21, R22, RZ   ; mask1 & mask2
```

所以要去掉它们，必须把*掩码算术*换成嵌套谓词（`nv_isetp` 本就接受 `NV_SET_AND` 与一个谓词操作数）
或硬件 convergence——那是 codegen 重设计，不是 peephole。作为无效改动回退。

### 8.107 核内 cycle 计数器打通端到端：打破僵局所需的测量（2026-12-16）

静态代理量全部被证伪（8.105）、两条宿主侧动态路线都不可用（8.106）之后，
唯一的出路是在**核内**测 cycle。`NV_SR_CLOCK_LO 0x50` 早已定义在 `nv_sass.h`，
但全仓从未被引用——编码器能力存在，却没有通往它的路径。按自定义 IMMA intrinsic 的同一条路打通：

| 文件 | 改动 |
|---|---|
| `nir/nir_intrinsics.py` / `.h` / `.c` | `intrinsic("clock", src_comp=[], dest_comp=1, bit_sizes=[32])`，**不带** CAN_ELIMINATE/CAN_REORDER——它读的是会变的计数器，不能被 CSE、移动或删除 |
| `glsl/ir.h` | `ir_intrinsic_clock` |
| `glsl/builtin_functions.cpp` | `_clock_intrinsic()` + `add_function("__intrinsic_clock", ...)`，零参 uint |
| `glsl/glsl_to_nir.cpp` | 名字到 intrinsic 的映射，以及普通 `emit(instr, ir)` 分支 |
| `nv_backend.c` | `nv_s2r(w, dr, NV_SR_CLOCK_LO, ct_mem())`——S2R 是变延迟的，因此采用与 `emit_s2r3` 相同的写屏障纪律 |
| kfe `kfe_builtins.{h,c}`、`codegen/glsl.c` | `clock()` / `__clock()` → `BI_CLOCK` → `__intrinsic_clock()` |

编译侧已验证：`tests/clock_probe.cu` 能 emit，其 SASS 恰好含**两条 `S2R SR[80]`**
（0x50 = CLOCK_LO）对应两次读取，TID 读取仍在 0x21/0x22/0x23。enum 与 info 数组保持对齐
（clock 在两边都是 index 253）。宿主门禁 **72 ok / 0 FAIL**、kcaps 与 profile 一致性 PASSED、
q8b/v3d 校验通过，且**交付产物重编逐字节等于 `efc9f91a`**——新增 intrinsic 不扰动任何既有 codegen。

`opseq <cubin> clock` 在 n = 1, 4, 16, ... 4096 下跑探针并打印 t0/t1/delta/acc，
因此在用它做归因之前，可以先用已知工作量核对计数器本身。
**已在硬件验证**：n = 1 / 4 / 16 / 64 / 256 / 1024 / 4096 对应 delta =
815 / 1009 / 1798 / 4977 / 17643 / 68330 / 271081 cycle——线性，**每迭代 66.0 cycle**，
截距 815 cycle——且每个 `acc` 都精确等于 3n(n-1)/2 + n。计数器是真实的，其周边算术也正确。

**首个真实测量**（`tests/gemv_timed.cu` 用入口/出口读取包住交付用的 `t4_run<32,0>`；
`opseq <cubin> gemvtime` 以 N=2048 K=2048 grid=16 block=256 驱动）：kudacc 三次重复为
**77643 / 75937 / 76348 cycle**——稳定到 **1.1%**，而宿主侧逐核计时根本分辨不出任何东西。
两条 `S2R SR[80]` 位于 1896 条指令中的第 19 与第 1875 条，正好包住整个核。
同一份源码可用 `nvcc -arch=sm_87 -cubin` 编译出对等参照
（注意必须加 `extern "C"`，否则 nvcc 会 mangle 名字，`kuModuleGetFunction` 找不到）。

**对照结果，并就此解决了定位问题。** 同一份源码、同一形状
（N=2048 K=2048 grid=16 block=256），各三次重复，cycle 在*核内*测得：

| 产物 | 第 1 次 | 第 2 次 | 第 3 次 | 均值 |
|---|---|---|---|---|
| nvcc | 43478 | 42870 | 43034 | **43127** |
| kudacc | 77643 | 75937 | 76348 | **76643** |

**比值 1.78 倍**，对照端到端的 1.87–1.91 倍。所以差距确实在 GEMV 核*内部*——
不在 launch 开销、不在引擎分派、也不在 occupancy（8.105 已证两侧相等）。
两侧都稳定在约 1%，因此这是可用信号，不同于此前所有宿主侧尝试。

这正是前面十节所缺的测量。把入口/出口读取放在段落边界上，
1.78 倍现在可以归因到 `t4_run` 的某个*段落*，而不是靠猜。

**这对方法的意义。** 它去掉了让 8.106 失效的 launch 开销地板：核给*自己*计时，
所以每次 launch 约 60–120 us 的 IPC 成本落在测量之外。把 clock 读取放在段落边界
（入口、激活量化 prologue 之后、主 GEMV 循环之后、出口），超出量就能归因到某个*段落*，
而不是靠猜。两侧必须用同一份被插桩的源码编译——`fullab.sh` 的 A 侧固定用
`ops_nvdef.cubin`，所以插桩对照需要单独构建自己的 nvcc 参照。

### 8.108 段落归因：1.7 倍是均匀的，超出量的 84% 在主循环（2026-12-16）

计数器可用后，在 `t4_run` 的 prologue/主循环边界（digit 表构建之后的那个
`__syncthreads()`）加第三次读取，就把核切开了。同一份源码、同一形状
（N=2048 K=2048 grid=16 block=256），各三次重复：

| 段落 | nvcc（3 次均值） | kudacc（3 次均值） | 倍数 | 超出 |
|---|---|---|---|---|
| prologue（x 暂存、QS/XS、digit 表） | 7022 | 12300 | 1.75x | +5278（16%） |
| 主 GEMV 循环 | 38519 | 65904 | 1.71x | **+27385（84%）** |
| 总计 | 45541 | 78203 | 1.72x | +32662 |

nvcc 三次：46067 / 44681 / 45875。kudacc 三次：79017 / 77686 / 77906。两侧都稳定在约 1.5%。

**差距在各段落间是均匀的，不是某一个坏段落。** 这排除了"prologue 是问题所在"
（它只占超出量的 16%），指向循环内的逐指令发射效率。

在这个形状下每个 warp 恰好跑一次 `rg` 迭代（128 warp、128 row group），内层 `ns = 8` 个 `b` 迭代，
所以主循环是 8 × (2 个 `uint4` 头加载 + 4 个 `T4_PAIR` + float min/scale)。
每个 `T4_PAIR` 是 2 个 `uint2` 加载 + 1 个 shared 加载 + 8 个掩码操作 + 2 条 IMMA + 4 次
scale 提取/乘加，而**四个都喂同一对 `acc0`/`acc1`**：

```
acc0 += t4_scale(h0, 2*p)   * (c[0] + 16*c[1]);
acc1 += t4_scale(h1, 2*p)   * (c[2] + 16*c[3]);
```

于是每个 `b` 迭代的 8 条 IMMA 通过两个累加器串行化。给每个 `T4_PAIR` 各自一对累加器、
最后再求和，就能打断这条链——而且由于 occupancy 被 shared 封顶（8.105），多用的寄存器是免费的。
**注意：** 拆分累加器会改变 float 求和顺序，因此只有在用同一份源码重建 nvcc 参照、
且对拍与宿主参照都仍通过时才可采纳。

**插桩说明：** 段落读取需要给 `t4_run` 加一个指针参数。kudacc 拒绝程序作用域全局变量、
把文件作用域 `__shared__` 数组错误打包进只读局部、不支持模板默认实参、
并拒绝对非参数指针做真值测试——所以该参数是无条件的（全部 9 个调用点传 NULL），
读取本身由 `KUDACC_TIMING` 守卫。交付产物重编**逐字节等于 `efc9f91a`**。

### 8.109 主循环是访存延迟受限的，而 load 成批是 16 对 2（2026-12-16）

把段落数字换算成单位工作量就定位到了机制。在这个形状下每个 warp 跑一次 `rg` 迭代、
内层 `ns = 8` 个 `b` 迭代，一个 `b` 迭代约 80 条指令（2 个 `uint4` 头加载 + 4 个 `T4_PAIR`，
每个 2 个 `uint2` 加载 + 1 个 shared 加载 + 8 个掩码操作 + 2 条 IMMA + 4 次 scale/乘加，
再加 float min/scale 尾部）：

| | cycle / b 迭代 | 约 cycle / 指令 |
|---|---|---|
| nvcc | 38519 / 8 = 4815 | ~60 |
| kudacc | 65904 / 8 = 8238 | ~103 |

两者都远高于发射成本，所以循环是**访存延迟受限**而非发射受限——这正是 8 warp/SM
（被 shared 封顶）所意味的。差别在于这些延迟被重叠了多少。

**直接测得：`q4k_gemv` 的 `maxLDGrun` nvcc 是 16，我们是 2。** 游程直方图：
nvcc 在 170 条 LDG 上为 `{1:82, 2:16, 3:5, 4:1, 5:1, 6:1, 10:1, 16:1}`；
我们在 125 条上为 `{1:99, 2:13}`。nvcc 把一个 `b` 迭代的十六条量化字加载连发完再消费；
我们从不超过两条，于是每条加载的延迟都被暴露。

**两次源码级提升尝试，均被证伪：**

1. **拆分累加器。** 四个 `T4_PAIR` 都喂同一对 `acc0`/`acc1`，于是八条 IMMA 链串行化。
   它们是**整数**，所以四路拆分再重组求和是逐位精确的。实现后指令数**完全相同**
   （q4k_gemv 1875、ffn_an 1627），stall 9893 → 9883。编译器本就会重结合这些整数加法。已回退。
2. **把八条量化字加载全部上提到所有消费者之前。** 先写成 `_Pragma("unroll")` 循环，
   再**显式展开**（因为该 pragma 不能穿过 kfe）。两种形式都作为成批加载块进入了生成的 GLSL
   ——已在 `.glsl` 中核实——但 SASS 的 `maxLDGrun` 仍是 **2**，指令数也不变。
   所以 GLSL 到 SASS 之间有东西把加载重新下沉到其使用点。**不是** `nir_opt_sink`：
   该函数在 vendored mesa 中存在，但全仓没有任何调用者，且前端不跑优化流水线。
   剩下的嫌疑是后端自己的贪心 `nv_schedule_runs`（其 96 条指令的 run 上限，8.99，
   恰好会跳过 `b` 迭代产生的长 run）以及发射器的操作数处理。

组合改动还会让 `q4q6k_gemv3r_rope` 超出汇编器 16384 条指令上限，
所以即使成批生效，按现在这个写法也不可落地。

**下一个具体步骤：** 找出是什么把上提的加载重新下沉。dump `gemv_timed` 的 NIR，
检查加载在那里是否仍相邻；若相邻，则重排发生在 `nv_schedule_runs` 或发射器，
而 96 条指令上限是针对这个核首先要验证的东西。

### 8.110 load 成批差距的根因：地址对在每条 load 内部被惰性发射（2026-12-16）

新建 `tests/host/dump_glsl.cpp`（`dump_nir` 的同类工具，读入 `.glsl` 文件并通过
`nv_be_set_test_hook` 打印降级后的 NIR，用 `pglc_compile_compute_raw` 以免被包装）。
它确定了成批是在哪一步丢失的：

- **NIR 保住了成批。** 源码里把八条量化字加载上提后，dump 出的 NIR 在第一条 `@imma` 之前
  有 **18 条连续的 `load_ssbo`**，其间没有地址算术。
- **SASS 没有。** `maxLDGrun` 是 2。实际序列是：

```
IMAD.WIDE R80, R54, R4, cb     <- pair 0 的地址
IADD3     R81, R81, c[0x0][0x21c], RZ
LDG R53, [R80+0x0]
LDG R54, [R80+0x4]
IMAD.WIDE R82, R52, R4, cb     <- pair 1 的地址，打断游程
IADD3     R83, R83, c[0x0][0x21c], RZ
LDG R55, [R82+0x0]
LDG R52, [R82+0x4]
LOP3 ...                        <- 消费者
```

**发射器在 `load_ssbo` 发射内部惰性计算每个地址对**
（`nv_backend.c:1297`，经 `ssbo_addr_pair_at` 与 `bp_def`/`bp_reg` 基址对缓存）。
每个未命中缓存的不同基址都会就地发射自己的 `IMAD.WIDE` + `IADD3`，紧贴其 load 对之前。
所以交错是*发射器*造成的，位于 NIR 下游。

**这解释了此前所有尝试为何失败。** 源码级 load 上提、NIR 级 load 上提、
`_Pragma("unroll")`、显式展开、调度器 feed 优先级（地址链 +30000 对 load +20000）、
以及切分 96 条指令 run 上限，都针对这个核试过，**全部让 `maxLDGrun` 停在 2**——
因为它们都没有触及惰性的地址对发射。当*地址*是在 load 处才物化时，搬动*load*不可能有用。

缓存为何未命中：`peel_const_offset`（`nv_backend.c:1134`）只剥带常量操作数的顶层 `iadd`，
遇到其他就停。float 数组偏移是 `ishl(iadd(X, k), 2)`——常量埋在缩放里——
所以四个 `p` 值呈现不同基址且 `imm = 0`，全部未命中。nvcc 则共用一个基址并使用立即偏移
（`[R80+0x0]`、`[R80+0x4]`、`[R80+0x20]`、...）。

**因此修法有两个候选形式，都在后端：**
1. 让 `peel_const_offset` 看穿 `ishl(iadd(X,k), s)`，使四个对共用一个基址加立即偏移。
   这种形状的分配律归一化此前试过并因*寄存器数*没降而回退——从未测过吞吐，
   而核内计数器现在使这成为可能。
2. 在一个块的 load 之前预先物化这些 load 的地址对。这必须遵守 SSA：
   地址对只能在其基址的定义指令之后发射，所以上提目标是那条定义之后，而非块入口。

另注：源码里是 `uint2` 加载，却变成**两条 32 位 `LDG`**：`merge_word_loads` 只做四元组
（`nv_backend.c:3607`，要求 +4/+8/+12，缺任一就什么都不合并），所以二元组永不合并。
加二元回退曾测得端到端 -15% 并回退；有了逐核计数器，这个结论现在可以逐核复核而非一刀切。

### 8.111 去掉无效对齐掩码：产物 -2%，门禁全绿，成批仍为 2（2026-12-16）

在后端优化循环里实现了 `nv_norm_offsets`。量化 GEMV 把每个 SSBO 偏移都包在 `iand(X, ~3)` 里，
尽管 `X` 本已 4 对齐（`16 + 8t + 32p` 加上一个本身就是 `imul(...,144) & ~3` 的基址），
而 `peel_const_offset` 遇到 `iand` 就停，于是四个 `p` 偏移呈现不同基址，每对 load 都得到自己的地址算术。
该 pass 在 `off_align_bits(X) >= ctz(m)` 时去掉掩码。

途中发现并修掉两个实现缺陷：
- 对 `m = 0xfffffffc`，`ctz(~m)` 是 0；低位零的个数是 **`ctz(m)` = 2**。用错表达式时该分支从不触发。
- 直接给 `alu->src[i].src` 赋值会绕过 NIR 的 use 链表记账，在 `list_del` 里 **SIGSEGV**。
  必须用 `nir_src_rewrite`。

**第二种重写试过并被否决。** 把 `iadd(iadd(C,X),Y)` 重结合为 `iadd(C, iadd(X,Y))`
可将常量冒到顶层，使四个 `p` 共用一个基址。它能构建且让探针少 18 条指令，
但在完整 ops TU 上以 `q8_0_row` 的 `use of unallocated def 182` 失败：
它与 `peel_dead` 相互作用——后者标记那些唯一用途是地址剥离的 def，而该重写把这样的 def 变成了值用途。
仅掩码移除则通过 **coverage 36/36 与 check-ops 72 ok / 0 FAIL**。

**仅掩码移除的效果：** 交付产物 **2732944 → 2677360 B（-2.0%）**，三个镜像校验器全部通过，
探针 1923 → 1904 条指令。两条 `IMAD.WIDE` 地址计算现在在 SASS 中相邻。
但 **`maxLDGrun` 仍是 2**：每对的高半 `IADD3 R8x, R8x, c[0x0][0x21c]` 仍在两对之间发射，
因为它同样是在 `ssbo_addr_pair_at` 内部物化的。去掉掩码是必要但不充分的——
必须上提整个地址对（两半），而不只是让它可共享。

**板端实测（核内 cycle，N=2048 K=2048，三次重复）：** 掩码移除把主循环从
**65904 → 61252（-7.1%）**、总计从 78203 → 73490（-6.0%）。
这是整轮调查中第一个真正推动核级数字的改动。

**feed 优先级与 run 上限切分单独无效，但叠加在掩码移除之上有效。** 在其之后重测：
主循环 **61252 → 56964（再 -7.0%）**，总计 73490 → 68468。
相对最初基线即主循环 **65904 → 56964（-13.6%）**、总计 78203 → 68468（-12.5%），
且 `check-ops` 72 ok / 0 FAIL。干净重跑确认：总计 68949 / 68386 / 70068，
主循环 57409 / 56807 / 58097。

**对此前读数的更正：** 组合正确构建后 `maxLDGrun` 是 **5**，不是 2。
此前"仍是 2"的读数取自一个陈旧 cubin——当时构建正因 `nv_sass.c` 里的 C `bool` 而失败
（该文件是不带 `stdbool` 的 C，要用 `int`）。所以组合确实改善了成批，只是没到 nvcc 的 16。

**基址对缓存容量在此无效：** `KUDACC_BP_CAP` 8 / 16 / 24 给出逐字节相同的探针代码
（1904 条指令、`maxLDGrun` 5）。基址每个 `b` 迭代都变，更大的缓存无法跨迭代持有它们。该旋钮已移除。

**板端验收否决。** 组合的核内 cycle 收益没能通过真实测试：opseq **53 OK / 40 FAIL / 7 SKIP**
（基线 88/5/7），端到端 **repeat 49.42、long 45.90** 对 52.70 / 48.77——两者都更*慢*。
所以探针的核级 cycle 改善是真的，但伴随正确性破坏与端到端回退。
这最清楚地说明**单核 cycle 计数也不是验收信号**：必须与 opseq 对拍和端到端用例配对。

**仅掩码移除同样不健全：67 OK / 26 FAIL / 7 SKIP。** 所以破坏不只来自调度器组合。
宿主门禁（coverage 36/36、check-ops 72 ok / 0 FAIL）**没有**抓到它——
它们检查编译与账本语义，不检查数值。

**归因（隔离 + SASS 逐字节对比）：**
- 保留掩码移除、禁用 `merge_word_loads` 反而**更差**（57 OK / 36 FAIL），
  所以字合并不是元凶——它在别处是必需的。
- 失败核的 SASS **确实**与基线不同（`q6k_row` 5888 → 5760 B、
  `q4k_gemv2r` 52368 → 51680、`q6k_gemv2r` 62608 → 61360），所以不是继承的 GPU 故障态。
- 每个失败都报 **`B NONDETERMINISTIC`**，即竞争，而非确定性误算。

`off_align_bits` 对 iadd/imul/ishl/ushr/iand 的证明是健全的，所以掩码移除在语义上是 no-op。
它改变的是**基址对缓存的命中频率**：掩码去掉后四个 `p` 偏移剥离到共享基址，
`bp_reg` 槽被复用的次数大增。发射器自己的注释就记录了对有效性是运行期属性——
块可能由一条从未计算该对的后沿进入——且只有*在计算它的那个块内*复用才安全。
因此更多命中暴露了这个潜在的复用危险。

**结论：不先修基址对缓存的有效性，掩码移除不可落地。**
已回退；交付产物重编逐字节等于 `efc9f91a`。实测的 -7.1% 主循环收益是真的，
但属于一个当前不安全的改动。

### 8.112 出货基线里的潜在 barrier 冲突缺陷：914 条 load 共用写与地址读计数器（2026-12-16）

追查掩码移除的竞争时，发现一个**已存在于交付产物中**的缺陷。
`s2retime` 用遍历全部六个计数器的方式给 load 分配写 barrier：

```c
unsigned cand = (nextbar + b) % 6;   /* 包含 B0 */
...
wrb = nextbar; rdb = 0;              /* 地址读恒为 B0 */
```

于是只要轮转落到 B0，该 load 的**写 barrier 与地址读 barrier 就是同一个计数器**。
`ct_mem` 自己的注释恰好禁止这一点："wr_bar（数据，慢）与 rd_bar（地址读，快）不得共用计数器"——
否则消费者的等待会退掉快的地址计数器，可能在数据落地前就读到它。

扫描每个 `.text` 节中 `wr == rd != 7` 的 load：

| 产物 | 冲突 load 数 |
|---|---|
| 基线 `efc9f91a` | **914**（gemm、layernorm、softmax、rmsnorm、gemv、attention_decode...） |
| 掩码移除 `74c1749d` | 945 |
| 轮转限制到 B1..B5 | **0** |

基线能通过对拍，是因为周围的 stall 通常掩盖了这个竞争，所以它一直存活。
这也解释了掩码移除为何破坏数值：去掉掩码让更多 load 进入被调度的 run，
于是更多 load 得到轮转 barrier、更多冲突（914 → 945），把潜在竞争推过了临界点。

**修法：** 写 barrier 只在 B1..B5 上轮转，B0 留给地址读。
这是独立于掩码工作的正确性修复，也是掩码移除可落地的前提。


**已落地。** 板端验证：opseq **88 OK / 5 FAIL / 7 SKIP** 不变、`check-ops` 72 ok / 0 FAIL、
**repeat 52.70 → 54.13（+2.7%）**、**long 48.77 → 50.00（+2.5%）**。
交付容器已重生成，nv 半为 `df3fc863`。该修复去掉的是虚假等待，所以既正确性中性又更快。

**归因更正：barrier 冲突不是病根。** 在 B0 修复之上，掩码移除档的 `wr == rd` 冲突为 **0**，
却**仍然** 67 OK / 26 FAIL / 7 SKIP，吞吐 53.57 / 49.44——低于仅 B0 修复档的 54.13 / 50.00。
所以冲突修复本身是真收益，但救不了掩码移除。

剩下的候选是已记录的 **LSU 地址间距约束**：已排入的 load 的地址寄存器在 8 槽内不得被写，
因为 LSU 取地址晚于发射且无人等该握手。去掉掩码重写了地址算术，
使地址重写更靠近（粗扫在落地档计到 299 处、掩码档 423 处）。
该粗计数**不是**有效判据——落地档也有很多却是正确的——
所以必须针对*被重排的* load 专门检查，而不是所有写。掩码移除保持回退；B0 修复保持落地。

### 8.113 value-select 地址被证明为不对齐，于是每个 uint4 加载拆成四条 LDG.32（2026-12-16）

§8.111 的掩码移除打错了项。挡住宽加载的不是 `& ~3` 掩码，而是**对齐证明对 value-select 返回 0**。

证据是 `q4k_gemv3r` 降级后 NIR 里一对完全相同的加载。地址是普通表达式的那一臂，加载已经是向量：

```
32x4  %1323 = @load_ssbo (%4 (0x2), %1322) (align_mul=16, ...)
```

兄弟臂里同一个 uint4 头部加载却是四条标量加载，因为它的地址是一个 select：

```
32  %1331 = b32csel %1328, %1330, %0 (0x0)
32  %1333 = iand %1331, %1332 (0xfffffffc)
32  %1334 = @load_ssbo (%22 (0x6), %1333) (align_mul=4, ...)   /* 随后 +4、+8、+12 */
```

CUDA 里对指针做三元运算，留下的地址就是 SEL，而 `off_align_bits` 没有对应分支，
于是 `off_align16` 失败、`merge_word_loads` 跳过整组。由此有三处改动：

1. `off_align_bits` 对 `bcsel`/`b32csel` 取**两个值臂的较小对齐**。这是可靠的：
   select 的对齐恰等于较弱臂的对齐，而常量零臂证明为 32。
2. `merge_word_loads` 原先只做四元组，所以 `T4_PAIR` 的 uint2 权重加载从来不是候选。
   现在先试宽度 4 再试宽度 2，与早已两者都做的 `merge_shared_loads` 对齐。
3. 合并后的加载以"一个向量 + 每通道一条 mov"到达，而每条 mov 都被发射成真实 MOV，
   把省下的又买了回去。`group_mov_alias` 复用 IMMA 分组的 leader/slot 映射：
   只重读某个活跃分量的标量 mov 被映射到源寄存器run上，源的活跃区间扩展到覆盖该 mov 的使用，
   使分配器不会把寄存器另作他用，然后这条拷贝不再发射。
   顺着已折叠的 rename 走，拷贝链一趟即可压平。

在 `q4k_gemv3r` 的超块循环上实测（一次迭代，8 条 IMMA）：

| 产物 | 指令 | LDG | MOV | BRA | SEL |
|---|---|---|---|---|---|
| 基线 `df3fc863` | 853 | 78 | 179 | 32 | 54 |
| 本次改动 `3a23af31` | **791** | **40** | **155** | 32 | 54 |

整核 LDG 数：`q4k_gemv3r` 144 → 106、`q6k_gemv3r` 242 → 178、`q4q6k_gemv3r_rope`
268 → 218、`q4k_gemv3r_rope` 180 → 140、`q6k_gemvr` 72 → 56。
除 `q4k_gemv3r_rope`（104 → 112，block=256 下仍是每 SM 两个 block）外，各核 `num_gprs` 不变。

**已落地。** 板端核验：opseq **88 OK / 5 FAIL / 7 SKIP** 不变，`check-ops` 全绿
（coverage 36/36、kcaps PASSED、nv/qc/v3d 全部校验通过），五个端到端用例全部通过：

| 用例 | 基线 `df3fc863` | 本次改动 `3a23af31` | 变化 |
|---|---|---|---|
| prose | 52.78 | **55.45** | +5.1% |
| counting | 53.21 | **55.97** | +5.2% |
| repeat | 54.13 | **55.43** | +2.4% |
| long | 50.00 | **51.08** | +2.2% |
| dialog | text same | **text same** | — |

删掉随之失效的 `off_align16` 辅助函数后产物 md5 逐字节不变，
确认收益只来自上述三处改动。交付容器已重打：nv 半 `3a23af31`、qc 半 `cf777d39`。

**已回退的实验：常量值集折叠。** 矩阵索引是常量 0/1/2 上的 `b32csel` 树，
所以每个加载点绑定 switch 的 `>= 3` 兜底臂可证明为死代码。
但对"操作数精确值集已知"的整数边界测试做折叠会让后端崩溃
（发射期 `def_const(NULL)`）：无论第二遍优化里是否加 `nir_opt_dead_cf`、
是否排除相等测试，都崩溃。已回退，产物 md5 逐字节回到 `3a23af31`。
该死臂确实存在、值得去掉，但必须先找到 NULL def 的根因。

这里有两个测量陷阱值得记录。`dump_sass.py` 把分支目标打印为 `idx + 1 + rel/4`，
即**指令索引**而非字节地址；再除以 16 会得到完全不含 load 的循环体。
另外，剥掉地址列之后助记符就是字段的开头，所以对剩余部分匹配 `" LDG"` 会静默地一条都匹配不到。
两者都先给出了看似合理却为空的循环统计，之后才被发现。

**下一个杠杆，现已量化。** 三矩阵的 `W` select 在行组循环里计算、位于超块循环之外，
但代码生成在*每个*加载点重新物化绑定 switch。于是超块循环带着每个加载块的四份拷贝——
静态 40 条 LDG 对应大约 10 条实际执行——外加每次迭代 32 条 BRA 和约 96 条 phi MOV。
只有一臂会执行，所以代价是分支、拷贝和 I-cache，不是额外的访存流量。
去掉它需要循环 unswitching（NIR 有 unroll pass 用的 `nir_cf_list_clone_and_reinsert`）
或运行期 SSBO 基址选择；在算子源码里把循环三份化会超出
`q4q6k_gemv3r_rope` 的 16384 条汇编器上限。

### 8.114 产物差距复核与分层优化方向（2026-12-16，修订）

**本轮只做静态分析，没有重新上板。** `c8c09f97` 记录的 repeat 55.34 → 58.10 tok/s
是历史实测；nvcc 98.44 来自另一轮，不能据此宣称当前配对差距为 1.69×。
固定产物对如下，避免把旧的 ops-check 产物混入：

| 产物 | 字节数 | MD5 |
|---|---:|---|
| `/tmp/kudacc_v3.cubin` | 2489680 | `cdc714aa2ff7f3f167b8623914fd928e` |
| `.tmp-sass/nvcc_v3.cubin` | 2001056 | `11bd83147af6e9a863dae791ac7dbbce` |

两侧分别有 83 / 87 个核，必须比较共同的 83 个核：148628 / 108304 条静态指令，
即 **1.372×**，不是混用核集合得到的 1.30×。静态数包含冷分支，不能代替动态执行成本。
寄存器声明按驱动实际读取的 `.text` 节 `sh_info` 核对，与 `EIATTR_REGCOUNT` 一致。

| 核 | kudacc 指令 | nvcc 指令 | kudacc 声明 GPR | nvcc 声明 GPR |
|---|---:|---:|---:|---:|
| `q4k_ffn_an` | 1400 | 1528 | 88 | 60 |
| `q4k_gemvr` | 1119 | 1216 | 96 | 60 |
| `q6k_gemvr` | 1480 | 1240 | 112 | 80 |
| `q4k_gemv3r_rope_an` | 3694 | 3208 | 112 | 52 |
| `q4k_gemv` | 1446 | 1544 | 104 | 51 |
| `q4k_gemv3` | 2926 | 2856 | 120 | 57 |
| `q4k_gemvc8r` | 5465 | 2496 | 144 | 105 |

**撤回旧版的活跃集与单一根因结论。** `.tmp-sass/live.py` 把 load 目的寄存器误当地址基址，
漏算 IMMA 隐式寄存器组、store 的首个源和谓词写入语义；分支目标是指令索引，地址表却用字节地址。
因此 37 对 47 等活跃峰值、1.65× 分配浪费和“十三次尝试都攻错活跃集”均无效。
物理寄存器跨多次定义的首末出现位置，也不能作为单个值的活跃区间。脚本已停用。

以下代码事实仍成立，但不自动说明收益：

- 地址缓存对在 `assign_registers` 之后从 `max_reg` 顶部分配；当前 FFN 的八槽为 R64–R79。
  IMMA 的 R60 目的操作数隐含 R60–R63，不能把 R60 当成分配器带的终点。
  地址对参与统一分配值得研究，但尚未证明能省掉全部 16 个寄存器。
- `llm.c:3114–3118` 在 `warps=128` 时发射 grid=8、block=512；较小 FF 可以选择 block=256，
  并非所有尺寸都最多八块。对于八块的形状，不能把单 SM 的 1→2 块资源上限当成全 GPU 占用率翻倍。
- `ga10b_model.c:28,47–48` 的 48 KiB 是默认每块限制，模型的每 SM 上限是 164 KiB，
  且文件明确标为尚未硬件确认。不能继续用 48 KiB/SM 排除其他核的占用率差。
  `q6k_gemvr` 两侧 shared 是 41480 / 41488 B，也不是逐字节相同。
- `llm.c:2828` 的 `an_ok()` 要求 `!prof_on`，`launch1d()` 还在 profile 下逐核同步；
  **`--prof` 会改变融合路径，不仅改变计时开销**，不能据旧 profile 给生产融合核排权重。

**其他优化方向与前置约束：**

1. **指令语义与依赖先补齐。** `nv_backend.c:4614–4620` 的 IMMA 最多枚举十个源寄存器，
   而 `4670` 的数组只有八项；非零 C 路径存在越界风险，当前零 C 的 FFN 不触发这一上限。
   `nv_sass.c:1190–1195` 重排仅检查 RAW/WAR，缺少 GPR 与谓词的 WAW；最终 scoreboard 的
   宽结果跟踪也只覆盖至两个寄存器。它们是正确性前置问题，不是已证实的性能归因。
2. **I2FP 指令选择。** FFN 两侧都是 13 个整数转 float，kudacc 发 I2F，nvcc 发 I2FP；
   `nv_backend.c:969–974` 一律走 `ct_mio()`。先单独验证 S32/U32→F32 的 RN 语义、边界值与
   GA10B 依赖延迟，再比较热循环时间；不能直接照搬 nvcc 的单条 delay 字段。
3. **IMMA 等待区间填充。** 当前每条 IMMA 后固定五条 delay=15 的 NOP，连同本条 delay=7
   提供 82 周期间隔；IMMA 与 NOP 又是局部调度边界。先保持已验证的依赖间隔，把独立计算或
   独立 IMMA 放入空隙，再研究末次使用 A 与 D 的组内合并；不要直接缩短延迟。
   `nv_schedule_runs` 的 96 是整段准入上限，不是滑动窗口，简单改这个数字并非完整调度方案。
4. **只消除纯谓词用途的布尔掩码。** FFN 的 SEL 为 46 / 2，其中 kudacc 有 24 条物化 0/~0。
   `emit_icmp()` 无条件物化，尽管后续条件可能复用谓词。仅对同块、全部消费者为条件且谓词未被
   覆盖的值考虑省略；不能重复已失败的全局掩码删除，整数运算消费者必须保留。
5. **prefill 的 full-tile 特化。** `q4k_gemv.cu:719–746` 的 `j/(ns*8)`、`e/ns`、
   `e/(ns*16)` 位于 tensor 路径。把完整 SEG 块与尾块的循环分开，使完整块除数成为常量，
   尾块保留通用语义；纯值 `bcsel` 的双求值不能作为快慢路径隔离。
   当前 c8r 的 292 条 I2F 中有 272 条位于标准 block=256 跳过的标量分支，不能按全核差值预估收益。
6. **运行时资源策略单独验证。** `qmd.c:166–175` 的 shared carveout target 仅按 warp 上限估算
   驻留块数，未考虑寄存器和 grid；可能请求超过实际并发所需的 shared，影响 L1 分配。
   先核实真实拓扑及硬件行为，再测试寄存器感知的策略，不能把模型上限当成实测。

**整体顺序：** 可信生产路径计时和完整机器操作数语义 → 正确性修复 → 独立的 I2FP/谓词/full-tile
实验 → 保守的 IMMA 等待填充 → 地址对与 IMMA 组的统一分配 → 按模型和阶段调整 launch/carveout。
共同基础应是渐进引入的机器指令元数据，覆盖隐式组、谓词、内存副作用及 RAW/WAR/WAW，
供分配、重排和 scoreboard 共用，而不是重写整条编译链或继续增加互不一致的二进制猜测。

每次只改一个变量，同源同宏构建并固定产物；保持生产融合和队列行为，分开测 decode 与 prefill。
沿用已校准的 kernel clock 做局部定位，不重做被宿主开销淹没的 launch 循环计时。
验收包含独立参考数值、非确定性检查、opseq 原有失败身份不变、dialog/长跑及同期交替 A/B 的
无 `--prof` 端到端结果。静态少指令、少寄存器或少 NOP 都不是保留改动的充分理由；本轮不承诺加速比。

### 8.115 依赖模型与 I2FP 的板端 A/B（2026-12-16）

**方法。** 各臂同源同宏（`KUDACC_TENSOR=1 KUDACC_DIV_SHFL=1`，tensor 核名单），基线臂重编后与既有基准产物
md5 逐字节相同（`cdc714aa…`）。每次测量前先长复位、重新挂 `/nvme` 与 `/mnt`、
**热换到 `/mnt/bin/gpud`**、板端回读 md5 校验后才运行；tok/s 每轮反转臂顺序以抵消漂移，不加 `--prof`。

| 臂 | 内容 |
|---|---|
| `BASE` | 已提交后端（= 既有基准产物） |
| `P0` | 统一操作数解码器 `nv_insn_sets`（重排/重定时/scoreboard 共用） |
| `P1` | 只做加法：IMMA 源容量、IMMA 与 `.128` 目的宽度、重排补 WAW |
| `NEW1` | P1 + I2FP |

**统一操作数模型被证伪。** `P0` 的 opseq 从 88 OK / 5 FAIL 掉到 **82 OK / 11 FAIL**，新增 6 个失败全在行核家族
（`q4k_row`、`q4k_row_k512`、`q4k_row_s32`、`q4k_row_s63`、`q4k_row_s10`、`q6k_row`，均为
`B(kudacc) FAILS host reference`）。按名字过滤只跑行核做定向二分，四个变体各回退一处收窄：

| 变体 | 回退的那一处 | 行核结果 |
|---|---|---|
| `VA` | 谓词源读取恢复为所有操作码 | 2 OK / 6 FAIL |
| `VB` | ALU 空操作数槽恢复为按 form 读取 | 2 OK / 6 FAIL |
| `VC` | 内存/控制类指令恢复读通用槽位 | **8 OK / 0 FAIL** |
| `VD` | 加载目的宽度恢复为保守的 `dst+1` | 未取到报告（日志轮转） |

即**硬件确实会读内存/控制类指令的通用槽位**，“空槽编码为 0 ＝ 硬件不读”的假设不成立；
谓词读取、ALU 空槽、加载目的宽度三处收窄对行核无影响，但那属于未验证的收窄，一并放弃。

**落地的是 P1。** 与基线相比只有 884 条指令字不同（行核分别 3 条与 0 条），等待位净增 783、仅减少 94，
每个核的寄存器声明不变。验证：opseq 88 OK / 5 FAIL / 7 SKIP，失败与跳过的**身份**与基线逐项相同
（5 FAIL：`idx_scores`、`q4k_gemv3r_rope_an` 与 `_2560`、`q4q6k_gemv3r_rope_an` 与 `_2560`）；dialog 6 轮两遍
`text same`。

**吞吐（同口径，三轮，每次复位；引导镜像已含新 gpud，无需手工热换）。**

| 臂 | 三轮 tok/s | 均值 | 范围 |
|---|---|---:|---|
| nvcc 参考（`11bd8314…`） | 97.37 / 97.28 / 97.38 | **97.34** | 97.28–97.38 |
| `BASE` | 59.72 / 59.55 / 59.55 | 59.61 | 59.55–59.72 |
| `P1` | 59.71 / 59.65 / 59.60 | 59.65 | 59.60–59.71 |
| `NEW1` | 60.04 / 60.05 / 60.04 | **60.04** | 60.04–60.05 |

- **nvcc / kudacc = 1.63×**；`BASE` 59.61 与历史交付档 59.55 吻合，口径已对齐。
- `P1` 相对 `BASE` **+0.08%**，中性，符合“只做加法”的预期。
- `NEW1` 相对 `P1` **+0.65%**，三轮区间**完全不重叠**（`P1` 最高 59.71 < `NEW1` 最低 60.04）。

**I2FP 结论修正。** 早先在旧 gpud 下测得的中性/负值全部作废；在正确配置下 I2FP 是可复现的小幅正收益
（**三轮 +0.65%，区间不重叠**；两轮热换口径曾测到 +0.96%，以三轮为准）。编码器与 nvcc 产物中 11 个寄存器源
I2FP 原始字逐位一致，后端对 GPR 源改发 I2FP（无屏障、整数管道；立即数/cbuf 源仍走 I2F）。
**已收入工作区**，并在换驱动后重新过闸：opseq 88 OK / 5 FAIL / 7 SKIP（失败与跳过身份与基线一致）、
dialog `text same`，板端回读 md5 `5524316e…`。

**测量纪律（本轮最重要的教训）：复位后自启的 gpud 是旧版。**

| gpud | 大小 | 日期 | md5 | QMD 打印 | 同一 nvcc 产物吞吐 |
|---|---:|---|---|---|---:|
| rootfs `/drivers/orin.nano/gpud`（复位后自启） | 263,192 | 12-14 | `9b04aa9e…` | 无门限，一次 32 tok 运行 58 行 | 71.39 |
| NFS `/mnt/bin/gpud` | 267,624 | 12-15 | `14abc082…` | 有采样门限，同一运行 8 行 | **95.30** |

旧 gpud 没有 QMD 打印门限，串口洪水拖慢每次发射；热换（`killall gpud` 后 `/bin/ipcserv /mnt/bin/gpud /dev/gpu`）
后同一产物同一用例从 71.39 回到 95.30。已逐项排除的其它嫌疑：产物 md5、模型（`Llama-3.2-1B-Instruct`、
147 tensors、0.74 GiB）、用例参数（ctx 512+tokens 32 与 ctx 2048+tokens 64 读数一致）、`--ignore-eos`、
冷/热启动（同一电源周期连续三次 71.75 / 72.06 / 69.83）、电源模式与降频（GPUSYS/GPC0 均 1.02 GHz 且今天全天一致，
CPU 45.4°C / GPU 47.6°C / SOC ~45°C，thermtrip 105°C）、引擎二进制（12-14 的 `llm_old` 测同一产物得 70.96，
与当前引擎 71.39 一致）。**任何用旧 gpud 测得的吞吐都不能与历史数据互比。**

**引导镜像已更新（2026-12-16）。** 用 `debugfs` 把 `/drivers/orin.nano/gpud` 换成 12-15 版本后重新打包
（`OLZ4` 容器，解包→改→`mklz4.py` 压缩，往返校验逐字节一致），同时替换启动介质根级与 `orin/` 子目录两份
`INITRAMFS.IMG.LZ4`（网络启动实际服务的是根级那份），旧镜像保留备份。
完整复位后板端 `md5sum /drivers/orin.nano/gpud` 为 `14abc082…`，此后每次复位自动起新版 gpud，
基准脚本不再需要手工热换。构建树 `build_aarch64/drivers/orin.nano/gpud` 也已同步，避免重打镜像时回退。

**方法论要点（都已在本轮踩到并修好）：**

- 等待模式里的 `not found` 会匹配到引导固件打印（`MB1 BCT` / `vrmon`），必须限定到真正执行命令的步骤。
- 板端模型实际名为 `/nvme/models/llama.gguf`，旧脚本里的 `Llama-3.2-1B-Instruct-Q4_K_M.gguf` 不存在，
  会报 `cannot parse GGUF`。
- opseq 报告若只保留末尾若干行，会丢掉 FAIL/SKIP 名单而无法比对**身份**；必须输出完整名单。
- 串口缓存日志会轮转，报告窗口的字节偏移必须与等待循环一样夹紧，否则整段报告为空。

### 8.116 按占比的逐核差距分解（2026-12-16，新 gpud 下重测）

**口径。** 两侧各一次完整复位后跑同一用例（prompt Count、32 tok、ctx 512、ignore-eos、不带 `--prof`
以保留融合路径），用 gpud 自身的时间戳统计（`devcmd /dev/gpu prof reset|on` → 运行 → `prof dump`），
**成本按“最小时间 × 调用次数”**，不用 avg/total——后者把排队与串口等待摊进核里。两侧同为 3244 次发射、
同样的 19 个核（没有单侧独有的核），时间戳错误 0。

| 口径 | nvcc | kudacc | 比值 |
|---|---:|---:|---:|
| min × 调用次数合计 | 233.7 ms | 425.1 ms | **1.82×** |
| 批次 span（queued ns） | 393.3 ms | 677.4 ms | 1.72× |
| 端到端 decode | 97.34 tok/s | 59.61 tok/s | 1.63× |

**差距集中度：前 1 个核占 41.6%，前 4 个占 73.3%，前 7 个占 92.1%，其余 12 个核合计只有 7.9%。**

| 核 | 调用 | nv min us | kd min us | 倍数 | 差距 ms | 占比 |
|---|---:|---:|---:|---:|---:|---:|
| `q4k_ffn_an` | 512 | 208.9 | 364.5 | 1.75 | 79.7 | **41.6%** |
| `q4k_gemv3r_rope_an` | 256 | 57.3 | 139.3 | 2.43 | 21.0 | 11.0% |
| `q4q6k_gemv3r_rope_an` | 224 | 67.6 | 156.7 | 2.32 | 20.0 | 10.4% |
| `q6k_gemvr` | 288 | 157.7 | 226.3 | 1.44 | 19.8 | 10.3% |
| `attention_decode_gqa3` | 672 | 9.2 | 28.7 | 3.11 | 13.1 | 6.8% |
| `q4k_gemvr` | 768 | 37.9 | 54.3 | 1.43 | 12.6 | 6.6% |
| `q4k_gemvc8r` | 96 | 53.2 | 161.8 | 3.04 | 10.4 | 5.4% |
| `q4k_gemv2r` | 96 | 25.6 | 74.8 | 2.92 | 4.7 | 2.5% |
| `q4q6k_gemv3r_rope` | 32 | 62.5 | 152.6 | 2.44 | 2.9 | 1.5% |
| `q6k_gemvc8r` | 16 | 74.8 | 238.6 | 3.19 | 2.6 | 1.4% |
| `q6k_rowr` | 41 | 29.7 | 75.8 | 2.55 | 1.9 | 1.0% |
| 其余 8 个核合计 | — | — | — | — | 2.8 | 1.5% |

**不要按倍数挑目标。** 倍数最高的是 `q6k_gemvc8r` 3.19×、`attention_decode_gqa3` 3.11×、
`q4k_gemvc8r` 3.04×，但三者合计只占 13.6%；占比最高的 `q4k_ffn_an` 倍数只有 1.75×，靠的是调用量
（512 次 × 155.6 us 差）。

**`q4k_ffn_an`（41.6%）的根因不是占用率，而是排布。** 两侧发射形状完全相同（grid 8 / block 512 /
shared 16960，引擎同一段代码），而板端实测 `gr topology gpc=1 tpc=4 sm_total=8`——8 个 CTA 落在 8 个 SM 上，
每 SM 恰好 1 块，nvcc 靠 60 寄存器能驻留 2 块的余量在这个形状下**用不上**。真正的差别在单块效率：
kudacc 指令更少（1400 对 1528）但 stall 是 1.97×（7405 对 3762）；stall 差的 89% 来自 497 对
“纯 delay=6、不走记分板”的 ALU 生产者→消费者背靠背（nvcc 仅 5 对），即 8 条独立反量化链只做了 2 路交错，
而这些指令 79% 已落在调度器可动 run 内。带宽视角：每次调用搬 18.87 MB，kudacc 51.8 GB/s 对 nvcc 90.3 GB/s，
板级天花板约 97 GB/s——仍在可达带宽一半左右，是延迟阴影没被覆盖，不是搬不动。

**第二梯队是三个 rope/gemvr 核（31.7%）。** `q4k_gemv3r_rope_an` 与 `q4q6k_gemv3r_rope_an` 是 2.3~2.4×，
且依赖链深度 kudacc 329 对 nvcc 164，属真 ILP 差而非单纯排布；`q6k_gemvr` 只有 1.44× 但调用多。

**本轮优化点在这张表里的位置。** I2FP 只改 3444 条转换指令（占全库 2.3%），实测 +0.65%；
P1 是正确性修复，吞吐中性。两者都没有触及占比 41.6% 的那一项。

### 8.116 整数除法展开与魔数除法（2026-12-16）

**规模。** `lower_int_div` 对每个非 2 的幂的 32 位除法/取模调 `divmod_seq`，展开成 32 次串行迭代，
每步约 8 条 SASS（LOP3 取位、SHF、ISETP.GE、SEL×2、IADD3），即**每处约 256 条指令**。按 ISETP.GE
计数（每步一条，是除法步的可靠代理）：交付档全库 3787 步 ≈ 30296 条，占 148628 条的 **20.4%**；
nvcc 同口径只有 704 步。重灾区正是承载差距的核：`q4k_gemv3r_rope_an` 137 步（占该核 30%）、
`q4q6k_gemv3r_rope_an` 160 步、`attention_decode_gqa3` 160 步、`q4q6k_gemv3r_rope` 224 步。
这些除法的除数是运行期参数（`hd`、`cols/2`、`heads`、`G`），常量折叠不适用。

**实现。** 魔数除法：`m = ceil(2^32 / y)`，`q0 = mulhi(x, m)`。因为 `m >= 2^32/y` 且
`m < 2^32/y + 1`、而 `x < 2^32`，所以 `q0 ∈ {q, q+1}`，**一次条件修正即精确**：

```
q0 = mulhi(x, m);  r0 = x - q0*y;
if (r0 >= y) { q0 -= 1; r0 += y; }      /* q0 偏大 1：r0 是回绕的负数，加回除数 */
```

魔数按**原始除数 def** 缓存并插在该 def 之后（外提），因此循环外的除数只付一次 32 步序列，
每个使用点约 8 条指令。有符号除法先取绝对值再走同一条路径，符号修正保持原样。
`umul_high` 由新增的 `nir_op_umul_high` 分支发射：IMAD.WIDE 写一对暂存寄存器，再把高半搬进目的寄存器。

**两处边界必须单独处理**（都是独立验证抓出来的）：

1. `y == 1` 是唯一魔数放不下 32 位的除数（`m` 回绕成 0），用 `m == 0` 选择兜底；
2. `y > 2^31` 时回绕的负余数可能落回 `y` 以下，`r0 >= y` 检测不到——此时 `q` 只可能是 0 或 1，
   直接用 `q = (x >= y)`、`r = x - q*y` 的平凡路径。

修正后的算法在 32 位域内 **501136 组 (x, y) 零失配**（含全部小除数、2^31 两侧与随机大值）。
过程中先写出的是余数方向写反（`r0 - y`）且缺 `y > 2^31` 路径的版本，独立验证显示 24.9% 的输入
命中修正分支、其中大量余数错——opseq 没抓到，因为被测形状里这条分支很少触发。

**实测（对照当前交付档 I2FP）。**

| 指标 | I2FP | DIV3 | 变化 |
|---|---:|---:|---:|
| 全库指令 | 148628 | **134433** | **−9.6%** |
| 除法步（ISETP.GE） | 3787 | 2509 | −33.7% |
| 静态 stall 合计 | 789442 | 721043 | −8.7% |
| `q4k_gemv3r_rope_an` 指令 / 关键路径 | 3694 / 155 | 3077 / 126 | −16.7% / −18.7% |
| `attention_decode_gqa3` 指令 | 4409 | 3602 | −18.3% |

闸门：opseq 88 OK / 5 FAIL / 7 SKIP（失败与跳过身份与基线一致）、dialog `text same`、
板端回读 md5 `249fccd2…`。吞吐三轮交错、每次复位：

| 臂 | 三轮 tok/s | 均值 |
|---|---|---:|
| nvcc 参考 | 97.46 / 97.77 / 97.43 | 97.55 |
| `I2FP` | 60.16 / 60.17 / 60.16 | 60.16 |
| `DIV3` | 60.50 / 60.51 / 60.44 | **60.48** |

**DIV3 相对 I2FP +0.53%，三轮区间完全不重叠**（I2FP 最高 60.17 < DIV3 最低 60.44），
对 nvcc 的差距 1.621× → 1.613×。

**静态指标再次不是吞吐预测量**：指令少 9.6%、静态 stall 少 8.7%，端到端只换来 +0.53%——
与 8.105 记录的“4.9× stall 差 → 1.15× 端到端”同一性质。收益仍为正且可复现，故保留；
但不要用这次的指令/stall 降幅去外推其它削减类改动的收益。

### 8.117 IMMA 等待窗口填充与死指令清除：两次证伪（2026-12-16）

**窗口填充。** IMMA 后面跟的 NOP 填充用 delay 字段承载 82 周期的结果延迟。把填充 NOP 换成独立指令
（保持该 delay）、原位留一条带原 delay 的 NOP，时间线并不变；收益只能来自随后的第二次重定时——被
提前的指令结果更早就绪，留下的 NOP 才可以缩短。实现上只移动无记分板、与窗口到原位之间任何指令都
无依赖、且不碰 IMMA 四寄存器 D 窗口的指令，并把窗口槽位标记为不可缩短：重定时器里 IMMA 的
`lat = 82` 分支写在 `cls >= 0` 内，而 IMMA 的 class 是 -1，那段是死代码，原本是靠"窗口里全是 NOP、
class -1 不可缩短"才保住覆盖的。

实测五个热点核共填了 166 个槽位（`q4k_ffn_an` 窗口 NOP 80→44、`q4q6k_gemv3r_rope_an` 85→29、
`q6k_gemvr` 45→7），IMMA 覆盖不变（min-cover 84、short 0），静态 delay 降 0.5%–1.2%
（`q4k_ffn_an` 7405→7341、`q4q6k_gemv3r_rope_an` 24946→24842）。闸门通过：opseq 88 OK / 5 FAIL /
7 SKIP（身份与基线一致）、dialog `text same`。

吞吐三轮交错、每次复位：

| 臂 | 三轮 tok/s | 均值 |
|---|---|---:|
| `DIV3` | 60.62 / 60.44 / 60.52 | **60.53** |
| `GAP2` | 58.58 / 58.50 / 58.64 | 58.57 |

**−3.2%，区间完全不重叠**，而静态 delay 反而更少。已撤除。

**死指令清除。** 降低层会留下结果无人读的指令（走了另一条路径的地址链、只当谓词用的掩码）。按保守的
逆向活跃度（结尾、每条分支、每个屏障与标签处全部寄存器活跃；未建模的操作码一律当作全部活跃）在调度
之前删除纯 ALU 死指令：全库 134433 → 130107 条（**−3.22%**），`attention_decode_gqa3` 3602→3232
（−10.3%），热点核静态 delay 再降 0.5%–1.2%。

闸门直接失败：opseq 在第一个实跑核 `argmax_f32` 上 `trapped addr=80000000` / `sem timeout`，
dialog 同样在 `silu_mul` 之后 trap。按模型，`argmax_f32` 被删的三条（`MOV R4,1` 被后续 ULDC 覆盖、
两条写 R7 被后续 MOV/SEL 覆盖）都是死指令，所以这不是一次简单的误删；要么活跃度模型（与调度器共用的
`s2sets`）漏了某种读，要么删除后的下标重映射有问题——两者都没能在本次排查中定位。已撤除。

**教训。** 这两项都是"静态指标变好、端到端变差或直接崩"，与 8.116 记录的"指令少 9.6%、静态 stall
少 8.7% 只换来 +0.53%"同一性质。静态指令数与 stall 合计既不能预测吞吐，也不能论证正确性；正确性只有
opseq + dialog 的身份级比对能担保。

### 8.118 共享内存 carveout 按寄存器占用封顶（2026-12-16）

**问题。** `kuda_qmd_set_smem` 用 `max_warps_per_sm / warps` 算目标 carveout，即按 SM 能容纳的 48 个 warp
（6 个 256 线程块）预留共享内存。但寄存器早就把驻留数压低了：GA10B 每个 SM 65536 个 32 位寄存器，
88–112 个/线程只够 65536/(regs×32) = 18–23 个 warp，即 2 个块。`q4k_ffn_an`（88 寄存器、约 17 KB 共享）
的目标因此是 132 KB，而实际只需要 64 KB——多出来的 68 KB 从 L1 里扣掉了。

**改法。** 在 `kernel_qmd` 里用寄存器上限封顶 warp 预算：

```c
uint32_t warps = GA10B_WARPS_PER_SM;
uint32_t by_regs = k->reg_count ? GA10B_GPRS_PER_SM / (k->reg_count * 32u) : warps;
if (by_regs < warps) warps = by_regs;
```

最小 carveout（容纳一个块）不变，只有目标值下降。

**实测**（cubin 固定为 `DIV3`，只换 gpud；三轮交错、每次复位）：

| 臂 | 三轮 tok/s | 均值 |
|---|---|---:|
| `BASE`（引导镜像里的 gpud） | 60.63 / 60.53 / 60.49 | 60.55 |
| `CARVE`（NFS 上的新 gpud） | 60.65 / 60.86 / 60.68 | **60.73** |

**+0.30%，区间不重叠**（BASE 最高 60.63 < CARVE 最低 60.65）。改动保留在源码里；板端引导镜像仍是旧
gpud，刷新镜像后这个收益才在常规运行中生效。

### 8.119 prefill 满瓦片特化（2026-12-16）

**问题。** `t4_runT`（批量 prefill 的 q4k GEMV）每个瓦片循环里有三处按下标除以运行期 `ns`
（`j / (ns*8)`、`e / ns`、`e / (ns*16)`），走的是魔数除法序列。但 `ns = min(nb - sb0, SEG)` 在除最后
一个瓦片外的**所有**瓦片上都等于模板常量 `SEG`，所以把字面量交给循环体，这些除法就能直接折叠。

**实现。** 用宏把循环体展开两次（`T4_TILE(SEG)` 与 `T4_TILE(ns)`）。先试的是把循环体抽成
`__forceinline__` 辅助函数、共享数组按指针传入——后端直接拒绝编译（`vector store to non-float shared
array`），共享内存的身份过不了参数。

**效果。** `q4k_gemvc8r` 满瓦片副本的 ISETP 从 256 降到 89；代价是循环体复制一份，静态指令
5339 → 11520。

**实测**（dialog，pass 1 同一组提示，两轮顺序相反）：

| 回合 | DIV3 prefill | TILE prefill |
|---|---:|---:|
| 0（ctx 15） | 62 / 62 | 63 / 63 |
| 1（ctx 46） | 392 / 392 | 380 / 380 |
| 2（ctx 75） | 355 / 355 | 343 / 343 |
| 3（ctx 103） | 303 / 303 | 295 / 295 |
| 4（ctx 134） | 401 / 401 | 389 / 389 |
| 5（ctx 165） | 392 / 392 | 380 / 380 |

**两轮顺序相反、差值逐回合完全相同**：有实质 prefill 的五个回合各省 12 ms（**−3.1%**），回合 0
（提示只有 8 个新 token）不变；两轮 dialog 都是 `text same`。解码侧 60.93→60.92 … 59.26→59.18，
约 **−0.05%**，符号一致但落在 A/B 的 ±0.3% 噪声内，且解码路径并不执行被改的核。改动保留。

### 8.120 当前档的逐核差距归因与 ffn_an 结构对比（2026-12-16）

**归因**（gpud 自身时间戳、`min × calls` 口径、当前 `DIV3` 对 nvcc，32 token）：

| 核 | 调用数 | nvcc min us | kudacc min us | 比值 | 占差距 |
|---|---:|---:|---:|---:|---:|
| `q4k_ffn_an` | 512 | 208.9 | 360.4 | 1.73 | **42.0%** |
| `q4k_gemv3r_rope_an` | 256 | 57.3 | 136.2 | 2.38 | 10.9% |
| `q4q6k_gemv3r_rope_an` | 224 | 67.6 | 153.6 | 2.27 | 10.4% |
| `q6k_gemvr` | 288 | 157.7 | 224.3 | 1.42 | 10.4% |
| `q4k_gemvr` | 768 | 37.9 | 54.3 | 1.43 | 6.8% |
| `attention_decode_gqa3` | 672 | 9.2 | 26.6 | 2.89 | 6.3% |
| `q4k_gemvc8r` | 96 | 53.2 | 158.7 | 2.98 | 5.5% |

合计 `min×calls`：nvcc 233.7 ms 对 kudacc 418.3 ms（1.790×；端到端是 1.606×，差值是每发射固定开销）。

**ffn_an 不是因为指令多或链长而慢**（都取最大回边循环体）：

| 指标 | kudacc | nvcc |
|---|---:|---:|
| 循环体指令 | 758 | 933 |
| 关键路径（指令数） | 71 | 88 |
| 最内层循环跨迭代关键环 | 12 周期 | 250–571 周期 |
| IMMA | 16 | 16 |
| 循环内 BAR | 0 | 2 |
| **循环内 stall 合计** | **4388** | **2153** |

唯一劣于 nvcc 的指标是 stall（2.04×），来源分解：NOP 填充 80×15 = 1200（27%）、IADD3 141×5.4 = 762
（17%）、IMAD 97×5.4 = 520（12%）、LOP3 156×3.1 = 478（11%）。**每条指令的平均 delay 是 5.4（IADD3/IMAD）
对 nvcc 的 1.6–2.1**——kudacc 的代码几乎每条指令后面都跟着消费者，nvcc 的调度里塞满了独立工作。

寄存器 88–112 对 nvcc 52–80，但引擎对 ffn_an 的发射是 `launch1d(f, 4096, 512)` = 8 块 × 16 warp，
两块编译器都是 16 warps/SM，寄存器差异在这里不改变驻留数。

**模型推断（未实测）**：16 warp、4 调度器下，kudacc 的发射容量是 16×758/4 = 3032 周期，低于 stall 4388 →
**stall 受限**；nvcc 是 16×933/4 = 3732 高于 2153 → **发射受限**。所以杠杆在 delay 密度或驻留 warp 数，
不在指令数：要么把 ffn_an 的寄存器压到 ≤64（才有第二个 16-warp 块，32 warps/SM，容量 6064 > 4388），
要么让调度器有独立工作可填——后者正是"86.6% 回边对无候选"与寄存器重命名那条已阻塞的线。

**口径修正**：分支偏移是 dword 单位（`target_instr = instr + 1 + rel/4`）。此前按 `rel` 直接加的脚本
把 ffn_an 误读成"只有一个 148 条指令的循环、跨迭代环 418 周期"，按正确口径它的两个 331 条内层循环
跨迭代环只有 12 周期。

### 8.121 差距的真正形状：紧邻依赖密度（2026-12-16）

指令数、关键路径、跨迭代环、占用率都不是差距所在；**紧邻寄存器依赖密度**才是。整核口径
（指令 i+1 读指令 i 写的寄存器）：

| 核 | kudacc 紧邻 RAW | nvcc 紧邻 RAW |
|---|---:|---:|
| `q4k_ffn_an` | 587 / 1400（41.9%） | 166 / 1528（10.9%） |
| `q6k_gemvr` | 714 / 1480（48.2%） | 189 / 1240（15.2%） |
| `q4k_gemvr` | 479 / 1119（42.8%） | 164 / 1216（13.5%） |
| `q4k_gemv3r_rope_an` | 1308 / 3077（42.5%） | 538 / 3208（16.8%） |

**生产者到首个消费者的距离**更直观（`q4k_ffn_an`）：kudacc 587 个生产者距离为 1、109 为 2、113 为 3；
nvcc 是 166 / 155 / 109 / 125 / 80 / 72——kudacc 的分布堆在距离 1（62%），nvcc 摊在 1–6（21%）。
全库的 delay 字段分布同向：kudacc 55% 的指令 delay = 6（紧邻消费者），nvcc 60% 在 delay 1–2。

**不是工作量差异**：`q4k_ffn_an` 循环里 kudacc 的 IADD3 + IMAD 是 238 条，nvcc 是 245 条；kudacc 循环体
758 条、关键路径 71，nvcc 933 条、关键路径 88。**同样的地址算术，kudacc 串着排、nvcc 交错排。**

典型链条（`q4k_ffn_an`，一次 SSBO 字节地址）：`IMAD R19=R15*R13 → IADD3 R20=R19+R18 → IMAD R19=R20*4
→ IMAD R20=R22*16 → IADD3 R21=R19+R20 → LOP3 R20=R21&0xFC → IMAD.WIDE`，6 条、约 32 周期延迟，
全程复用 R19–R21。紧邻依赖对里地址算术占 228 / 831（IMAD→IADD3 86、SHF→LOP3 62、IADD3→IMAD 53、
IADD3→LOP3 27），其次是 PRMT→PRMT 40（量化打包）。

**调度器为什么排不开**：`nv_schedule_runs` 对非 load 生产者用 6 条指令的惩罚窗，本应把消费者推开；
但候选必须与"所有未排且下标更小的指令"无冲突，而地址链复用同一组 R19–R21，插进去的指令会撞上
WAR/WAW，于是消费者只能紧跟生产者。可调度区间本身不是瓶颈（kudacc 中位 5、p90 37，nvcc 中位 2、
p90 11——kudacc 的区间反而更长）。

**与既有结论的张力**："花寄存器拆 WAR" 在 ffn_an 上实测无收益已回退。本轮数据说明方向是对的，
但那次实验要么没把复用降在热点循环里，要么占用率损失抵消了收益——重新做之前应先量化
"地址链临时寄存器不复用" 能把紧邻 RAW 降多少。

### 8.122 量化：地址链临时寄存器不复用能把紧邻 RAW 降多少（2026-12-16，纯静态）

**方法。** 取交付档 cubin 的每个可调度区间（class≥0、不含分支与标签，与 `nv_schedule_runs` 同口径），
用同一个贪心 + 惩罚打分重排，只改冲突模型，然后做一次"只缩不长"的重定时（与 `nv_retime_straight`
同形），量紧邻 RAW 与 stall 合计：

- `full`：RAW + WAR + WAW（现状）
- `addr`：只在**喂访存地址的那批寄存器**上丢弃 WAR/WAW（即假设它们被重命名、不再复用）
- `none`：全部丢弃 WAR/WAW（寄存器无限的上界）

**保真度。** `full` 重排在 `q4k_ffn_an` 上得到 545 对紧邻（交付档 587，stall −3.0%）——本模型没有
真实调度器的三条额外约束（LSU 地址间距 8、谓词间距 4 槽、记分板重放），所以略偏乐观。

| 核 | 交付档紧邻 RAW | `addr` | `none` | stall `addr` | stall `none` |
|---|---:|---:|---:|---:|---:|
| `q4k_ffn_an` | 587（41.9%） | 479（−18%） | 453（−23%） | **−8.0%** | −9.5% |
| `q6k_gemvr` | 714（48.2%） | 596（−17%） | 575（−19%） | **−8.3%** | −9.7% |
| `q4k_gemvr` | 479（42.8%） | 414（−14%） | 374（−22%） | −6.7% | −9.4% |
| `q4k_gemv3r_rope_an` | 1308（42.5%） | 1224（−6%） | 1171（−10%） | −5.1% | −7.4% |
| `q4q6k_gemv3r_rope_an` | 2059（45.3%） | 1824（−11%） | 1763（−14%） | −6.7% | −8.3% |
| `attention_decode_gqa3` | 1436（39.9%） | 1330（−7%） | 1320（−8%） | −4.2% | −4.7% |
| `q4k_gemvc8r` | 2847（53.3%） | 2694（−5%） | 2636（−7%） | −1.9% | −2.5% |

**结论。** 地址链临时寄存器占可达收益的 55%–80%，但**天花板本身只有 stall 的 2%–10%**：即使寄存器
无限，紧邻 RAW 的下限仍是 32%–50%，而 nvcc 是 11%–17%。8.121 里"42% 对 11%"的差距**大部分是真实
RAW 链，重命名关不掉**。

按占比折算：`q4k_ffn_an` 占差距 42%，stall −8.0% → 端到端上限约 **3%**。这条线不值得按"能消掉假依赖"
的预期重做；而"把喂 load 的地址链整体提前"早已实测中性（maxLDGrun 2→16、静态 stall 7030→6717，
吞吐 52.63/48.65 对 52.67/48.69）。

**真正的剩余量在 lowering**：一次 SSBO 字节地址要 6 条串行指令（IMAD→IADD3→IMAD→IMAD→IADD3→LOP3），
nvcc 的同类算术条数相近但被交错开——要降的是"每个地址的串行步数"和"这些步之间有没有别的独立工作"，
不是寄存器复用。

### 8.123 这 6 条能不能压：缺 LEA 编码器（2026-12-16，纯静态）

**那 6 条的真实形态**（立即数是 32 位宽，`alu_src1_imm` 写 bits[32:64]，此前按 8 位读错过）：

```
650 IMAD      R19 = R15 * R13          寄存器×寄存器，LEA 折不了
651 IADD3     R20 = R19 + R18
652 IMAD      R19 = R20 * 2304         2304 = 9×256，不是 2 的幂，LEA 折不了
653 IMAD      R20 = R22 * 16           16 = 2^4  ← 可折
654 IADD3     R21 = R19 + R20                     ← 与 653 合并
655 LOP3      R20 = R21 & 0xFFFFFFFC   对齐掩码
656 IMAD.WIDE R70:R71 = R20 * c[bank] + (R4 << 2)  64 位地址
657 IADD3     R20 = R21 + 128          高半进位
```

**GA10B 的 LEA（opcode 0x011）单条完成 `(a << k) + b`**：目的 bits[16:24]、src0 bits[24:32]、
src1 bits[32:40]、src2 bits[64:72]、形态 bits[9:12]、移位量 bits[72:76]。nvcc 全库 **3352 条
（占其 114696 条的 2.92%）**，形态分布 form 5 计 2281（**直接以常量 bank 作基址**）、form 1 计 770、
form 4 计 249、form 6 计 52；**kudacc 一条都没有**——等价地址链被展开成两条。

**kudacc 里可折的对**（生产者移位/乘数是 2 的幂、消费者是读它的 IADD3、该目的寄存器在下一个写之前
没有别的读者）：全库 **2831 对（2.11%）**，其中 2739 是 `IMAD(a×2^k) → IADD3`、92 是 `SHF → IADD3`。
2 的幂分布：4 计 1100、16 计 844、8 计 431、256 计 119、32 计 117、2 计 93、512 计 29、128 计 5。
**折不了的大头**：1778 对 `IMAD → IADD3` 的乘数是寄存器（form 1），以及 ×2304 这类非 2 的幂步长。

**静态效果**（把可折对替换成真实 LEA 字，再按需重排；紧邻 RAW 与重定时后的 stall）：

| 核 | 指令 | 原地紧邻 RAW | 原地 stall | 折叠+重排紧邻 RAW | 折叠+重排 stall |
|---|---:|---:|---:|---:|---:|
| `q4k_ffn_an` | 1400→1351 | 587→538（−8.3%） | 5267→4986（−5.3%） | 494（−15.8%） | 4839（−8.1%） |
| `q6k_gemvr` | 1480→1449 | 714→683（−4.3%） | 5912→5726（−3.1%） | 639（−10.5%） | 5572（−5.8%） |
| `q4k_gemvr` | 1119→1089 | 479→448（−6.5%） | 4220→4049（−4.1%） | 422（−11.9%） | 3886（−7.9%） |
| `q4k_gemv3r_rope_an` | 3077→3007 | 1308→1234（−5.7%） | 11423→10995（−3.7%） | 1161（−11.2%） | 10644（−6.8%） |
| `attention_decode_gqa3` | 3602→3549 | 1436→1383（−3.7%） | 13118→12802（−2.4%） | 1290（−10.2%） | 12468（−5.0%） |
| `q4k_gemvc8r` | 5339→5139 | 2847→2647（−7.0%） | 22976→21776（−5.2%） | 2608（−8.4%） | 21654（−5.8%） |

**结论。** 这 6 条能压到 5（653+654 折成一条 LEA），全库少 2.1% 指令、紧邻 RAW 少 4%–8%（配重排
8%–16%）、stall 少 2.4%–5.3%。这是**唯一一条同时降指令数与降紧邻 RAW 的 lowering 改动**——8.122 里
"寄存器无限"的上界是 stall −7.4%…−9.7%，LEA 一项就拿到其中约一半，且它缩短的是真实链，与重命名
（消假依赖）互补。

**另一处同源差异**：nvcc 的 LEA 有 2281 条以常量 bank 作基址，即缓冲区基址取自 `c[bank][off]`；
kudacc 把基址留在 GPR 里参与每条地址链——这既多占寄存器，也让基址进了依赖链。

### 8.124 补 LEA 编码器与 IMAD+IADD3 折叠：编码器落地，折叠证伪（2026-12-16）

**编码口径**（nvdisasm 反汇编 + 24 个 nvcc 参考字逐位对拍确认）

- `LEA Rd, Ra, Rb, shift` = `(Ra << shift) + Rb`，opcode 9 位 `0x011`。
- 目的 bits[16:24]、src0 bits[24:32]、src1 bits[32:40]、src2 bits[64:72]、形态 bits[9:12]。
- **移位量在 bits[75:80)**（5 位），与其它 ALU 形态里 src2 的取负修饰位重叠，必须在 `encode_alu`
  之后写；src2 恒 RZ（nvcc 只在 `.HI.X` 变体上填它）。
- **bit 80 选 `.HI` 变体**：普通 `LEA` 恒 0，`LEA.HI` 恒 1。形态 4（立即数 src1）在这个 opcode 上
  与 `.HI` 混用、nvcc 两侧都有，因此折叠只取形态 1。
- 谓词字段（src bits[87:90]、目的 bits[81:84]）在 nvcc 自己的 LEA 上就取值不一（src 0/1/2/3/7、
  目的 0/1/3/7），不构成编码契约，测试里屏蔽后要求其余位逐位一致。

落地：`nv_sass.c` 的 `nv_lea`、`s2class` 把 `0x011` 归入 ALU 类、宿主模拟器的解码/反汇编/执行，
以及 `tests/test_lea.c`（24 个参考字，0 失败）。

**折叠过程中定位到的三处真 bug**

1. 生产者的目的寄存器在消费者里多数位于 **src1**（3860 例）而非 src0（793 例）——第一版把 LEA 的
   src1 指向了被删掉的寄存器。
2. **bit 80**：原先把 IADD3 的字复制过来只改操作码，把 `.HI` 选择位一起带过去；改为用 `nv_lea`
   从零构造。
3. **消费者读取 pd 的那个槽位可能带修饰符**（31 例，in1 情形是取负）——合并后的指令没有地方放它，
   加守卫后不再 trap。

**活跃性判据**也不能直接用 `s2sets`：它把 BCLEAR 的屏障号、ULDC 的常量 bank 源当寄存器读写，
会伪造定义/使用；改成逐指令精确判定（`lea_touch`，含 IMMA 窗口与 SHFL 的 delta），向后扫描还要
越过读者继续找"支配它的写"才算安全。

**结果：折叠不通过闸门，已撤除。** 最好一版 3677 处折叠，opseq **77 OK / 16 FAIL / 7 SKIP**——
除既有 5 个失配外新增 11 个（`gqa2` 三档、`q4v_actual`、`q4k_ffn_an` 与六个 c8r 变体）；dialog
`text same`。静态上折叠本身是对的：逐条核对 3752 处折叠的操作数、修饰位、守卫、谓词源、移位、
src2、bit80 全部与预期一致（0 处不一致），静态收益 `q4k_ffn_an` 紧邻 RAW −7.2%、stall −4.2%。
失败既不在编码也不在构造，仍未定位。

**保留**：`nv_lea` 编码器、`s2class` 归类、模拟器支持与 `test_lea.c`。折叠 pass 与 `lea_touch`
已删除，重编 md5 与折叠前基线一致。

### 8.125 Orin Nano：紧凑参数与 SASS 调度的生产对照（2026-12-18）

**Llama 性能基线 compact318**（Qwen 正确性修复见 §8.126）。同一台 GA10B、同一次启动，固定推理程序和 NVMe 上的 `llama.gguf`，关闭 profiling。
用 `--gen /nvme/models/llama.gguf --prompt Count --ctx 2048 --temp 0 --tokens 1000 --ignore-eos`，
只切换 `--cubin`。A 为 safe228，B 为 compact318，N 为 nvcc。两批按镜像顺序运行，单元格为 **decode ms / tok/s**。

| 批次 | 第 1 次 | 第 2 次 | 第 3 次 | 第 4 次 | 第 5 次 |
|---|---|---|---|---|---|
| 1 | A 11080 / 90.16 | B 10955 / 91.19 | N 10743 / 92.99 | B 11056 / 90.36 | A 11083 / 90.14 |
| 2 | B 11066 / 90.28 | A 11074 / 90.21 | N 10744 / 92.98 | A 11079 / 90.17 | B 10952 / 91.22 |

| 版本 | 次数 | 平均 prefill ms | 平均 decode ms | 平均 tok/s | 原始 cubin MD5（未填充） |
|---|---:|---:|---:|---:|---|
| safe228 | 4 | 171 | 11079 | 90.1700 | `a90ad67398207be56537cf1afbca7a36` |
| compact318 | 4 | 170 | 11007.25 | 90.7625 | `669f56eea0ba9ffee97cd1276a082c1b` |
| nvcc | 2 | 140.5 | 10743.5 | 92.9850 | `210480756aea753cc0e0aff9219629ff` |

B 两批均值分别为 90.775 和 90.750，均高于 A 的 90.150 和 90.190。合并后 B 吞吐 **+0.66%**，
每千 token 少用 71.75 ms，达到 nvcc 的 **97.61%**，仍差 263.75 ms。B 的四次结果分布在约 90.3 和
91.2 两档，不能用峰值代表稳定吞吐。这里只报告组合收益，未拆分各项贡献。

- **寻址与发射**：`IMAD.WIDE.U32` 已读整个 64 位 CB0 加数，再加高半会把 4 GiB 以上的基址算错。
  删除重复补加；仅对匹配的同址直连 `LDG.E` 用 6 拍，存储和原子路径保留 13 拍。独立移位前移时保留原等待。
- **谓词与控制流**：按控制流活跃性删除死掩码，101 个区间用 P0/P2 直接供 `SEL` 读取，压缩后重定位跳转。
  两条独立 `FSETP` 在第 0、6 拍发射，首个 `SEL` 不早于第 19 拍，真实谓词依赖仍有 13 拍。
- **启动参数**：72 核使用 `param_base=0x40`、CB0 288 字节；按链接后的指针顺序重定位 3404 条宽乘加和
  22 条 `MOV`，保留 `0x118..0x11f` 为零。另 11 核需要 NULL 绑定，保留基址 0 和 640 字节的完整槽区。
- **静态与实测**：固定 Tensor 输入（MD5 `b7576b0fed4feec42a2cb09fea585ee7`）下，83 核指令数从
  113865 降至 107536，编码 delay 总和从 612677 降至 570928（−6.81%）。这是静态计数，不是实测加速比。

**正确性与制品身份**：宿主模拟器对 101 个区间的 206848 组输入逐位核对活跃出口和 P0，另测 48 个守卫用例。
板端完整 opseq 为 **97 OK / 7 FAIL / 28 SKIP**，125 条诊断与基线相同，仍有 7 项既有失败。三个词表核逐位一致，
六轮对话 `text same`。十次均为 11 个提示 token、1000 个生成 token、`finish=length`，正文均为 4250 字节，
SHA-256 `ff87d6da59bb7158529f30aabe49af3441b10d70e6c4124bab158286bb78a37e`。
逐次比对板端实际加载的 `.text` 长度和 FNV-1a 与宿主 ELF，`83×4 + 83×4 + 87×2 = 838` 条全部匹配。

**复验口径**：`make -C projects/kudacc check-ops` 的 39 项覆盖检查和 kcaps 均通过；该默认构建验证的是
63 个 NV 核。复现上表须另用 `kudacc-nv` 编译上述固定 Tensor 输入。正式源码重建的 83 核 cubin 为
1796320 字节，与上机版逐字节一致。宿主另跑 `Makefile.host` 的 `control-flow`、`imma`、`ssbo` 目标。

### 8.126 Orin Nano：Qwen3-4B 空指针修复（2026-12-18）

compact318 在 Qwen3-4B 上连续生成 1000 个 `!`。前端用 `u_null_mask` 表示指针是否为空，但 NV 后端读到的始终是零。
Qwen 需要先做 Q/K 归一化，融合 QKV 核收到 `cs=NULL` 时应跳过旋转；没有频率表时 `rope_qk` 应跳过除法。
16 token 隔离实验中，只修一处都不能匹配 nvcc，两处一起修正才一致。**qmask319** 在编译器中按链接后的完整 64 位地址
恢复掩码，无需修改推理程序或关闭融合。判空保留一个 SSBO 槽，最多支持 15 个指针；不判空仍支持 16 个。

同一次启动，关闭 profiling，固定 `--prompt Count --ctx 2048 --temp 0 --tokens 1000 --ignore-eos`。仅切换 cubin，按表中顺序执行：

| Qwen3-4B | prefill ms | decode ms | tok/s |
|---|---:|---:|---:|
| nvcc | 221 | 36747 | 27.19 |
| qmask319 | 315 | 40015 | 24.97 |
| qmask319 | 316 | 39704 | 25.16 |
| nvcc | 222 | 36771 | 27.17 |

四次正文均为 4260 字节，逐字节一致，SHA-256 `69f1052bcce73cd4e133f652b3f1c831d23d823201efcfb28b361bae745de97c`。
平均吞吐 **25.065 vs 27.180 tok/s（92.22%）**。另用 Llama-3.2-1B 各跑一次，非空 `cs` 路径的 4250 字节正文也一致（91.27 vs 92.93 tok/s）。

固定 §8.125 的 Tensor 输入重建得到 1797984 字节，MD5 `137070e49b200d26285b070394f6090e`，与上机版逐字节一致。
仅 11 个判空核的 `.text` 改变。`make -C projects/kudacc test-nv-null` 的 8 个宿主用例全部通过，旧后端在双 NULL 时失败。
另修复了图执行覆盖启动参数和 NULL 绑定的问题，11 核均通过宿主图模板测试；上述真机使用原驱动的批量提交路径，未验证新图执行代码。

### 8.127 Orin Nano：Gemma-4-E4B-It 输出与加载（2026-12-18）

**输出错误。** qmask319 与 nvcc 的首个采样差异出现在第 0 层 GELU，之前的 gate 仍相同。
`tanhf` 在 `abs(x) >= 9.010914f` 时应取 1 再恢复符号。旧 `SEL` 把立即数放在不支持它的 `src0`，
实际选中了 R0 中的绝对值。**tanh320** 交换源操作数并反转谓词，得到 `SEL R1, R1, 0x3f800000, !P0`。
宿主饱和边界用例在旧后端失败、修复后通过；真机首批预填充的 66 个张量采样指纹均与 nvcc 一致。
固定 §8.125 的 Tensor 输入，83 个核中仅 `gelu`、`gelu_mul` 和 `attention_decode_gqa_sc` 共 7 条指令改变。
产物 1797984 字节，MD5 `4b731e9dfd033eab8cb5f7a5c624956a`。

**重复加载。** `gemma-4-E4B-it-Q4_K_M.gguf` 的逐层词嵌入表（PLE）为 1848 MiB，现按实际 token
从文件读取每行 7392 字节的原始 Q5_K，整批上传，仍由原 GPU 核解量化。仅改 PLE 后，有一轮主嵌入表
从 `read ok` 到 `dev ok` 间隔 457.885 秒，随后自行完成推理。日志不足以判定具体哪个调用耗时。
现在先为 360 MiB 的 Q4_K 主嵌入表申请完整设备缓冲，再按 4096 行一批读取、重排和上传。
该表的宿主临时缓冲从 720 降到 11.25 MiB；逐字节比对整表重排结果一致。设备仍驻留 665 个张量，共 2.83 GiB。

同一次启动，固定推理程序（MD5 `c8f098ce0a9195fd0fae2ffc878a1935`）及 §8.126 的参数，关闭 profiling，仅切换 cubin。
加载时间取串口 `load token_embd.weight` 至 `dev ok token_embd.weight`，不计入 decode。

| Gemma-4-E4B-It | 主嵌入加载 ms | prefill ms | decode ms | tok/s |
|---|---:|---:|---:|---:|
| nvcc | 661 | 411 | 58136 | 17.18 |
| tanh320 | 660 | 522 | 85193 | 11.73 |
| tanh320 | 658 | 522 | 85307 | 11.71 |
| nvcc | 658 | 410 | 58148 | 17.18 |

四轮均为 10 个提示 token、1000 个生成 token。3938 字节正文逐字节一致，SHA-256 `a249b4cbc9855495d4c75f30f5426308c43730ac5fdce5c6553e5f284c2fb1a3`。
平均 **11.72 vs 17.18 tok/s（68.22%）**。`--ignore-eos` 会在自然结束后继续生成，两端均重复输出结束标记。

<a id="orin-kudacc-nvcc"></a>

### 8.128 Orin Nano：kudacc 与 nvcc 三模型真机对照（2026-12-18）

固定 §8.127 的推理程序，关闭 profiling，使用 `--prompt Count --ctx 2048 --temp 0 --tokens 1000 --ignore-eos`。
每个模型只切换 cubin：A 为 nvcc（87 核），B 为 kudacc tanh320（83 核）。Llama、Qwen 按 AB 各跑一对，
Gemma 取 §8.127 的 ABBA 四轮。吞吐按 `999 / 解码秒数` 计算，重复测量取各轮 tok/s 的算术平均，不含加载和预填充。

| 模型 | 顺序 | kudacc tok/s | nvcc tok/s | 相对 nvcc | 逐字节一致的正文字节数 |
|---|---|---:|---:|---:|---:|
| Llama-3.2-1B-Instruct | AB | 91.25 | 92.79 | 98.34% | 4250 |
| Qwen3-4B-Instruct-2507 | AB | 25.02 | 27.18 | 92.05% | 4260 |
| Gemma-4-E4B-It | ABBA | 11.72 | 17.18 | 68.22% | 3938 |

八轮均以 `finish=length` 结束。剔除穿插的 GPU 驱动日志后，每个模型的正文均与 nvcc 逐字节一致。
Gemma 的吞吐差距最大，平均每轮解码比 nvcc 多用 27.108 秒。

分块上传仅用于 Gemma。Qwen 首轮主嵌入表从 `read ok` 到 `dev ok` 相隔 141.847 秒，随后自行恢复；
该停顿发生在推理前，未计入吞吐，不能据此归因于编译器。Llama 两轮均在启动前预留并释放 215470080 字节连续物理内存。

<a id="orin-kudacc-decode-abba"></a>

### 8.129 Orin Nano：算子优化后的 Gemma 与 Qwen 解码对照（2026-12-19）

**优化内容。** Gemma 的大头维注意力改用对齐向量加载，每次累加 8 行 V；Qwen 在头维 128 时使用四头一组的 GQA 路径。
两个模型的 2560 列融合 RMSNorm 都缓存并复用输入。重排后的 Q4_K 路径由每个 warp 一次读入激活值，通过 shuffle 完成打包。
GA10B 后端将独立加载和指数运算分组发射，并直接编码 shuffle 距离，修正了距离 3 的编码错误。
`q4k_gemvr` 每线程寄存器从 80 降至 64，每块共享内存从 35072 降至 33920 字节。

**测试方法。** 与 §8.128 的字母定义相反，本节 **A 为优化后的 kudacc，B 为固定的 nvcc 对照镜像**。
每个模型在同一块板上按 A → B → B → A 运行，固定 §8.127 的推理程序（MD5 `c8f098ce0a9195fd0fae2ffc878a1935`）、
`pipeline=1`、`prof=0` 及 `--prompt Count --ctx 2048 --temp 0 --tokens 1000 --ignore-eos`，只切换 cubin。
比较的是两个实际部署的镜像，不是用两种编译器重新编译同一份优化后源码。本轮未重测 Llama。

| 镜像 | 核数 | 字节数 | MD5 |
|---|---:|---:|---|
| A · kudacc（`KUDACC_DIV_SHFL=1 KUDACC_TENSOR=1`） | 83 | 1826912 | `56588020d35d2092bf7f61cbf16386f1` |
| B · nvcc | 87 | 2098848 | `210480756aea753cc0e0aff9219629ff` |

**复现 A 镜像。** 使用 `projects` 提交 `eb02e1a6` 和 `hardwares` 提交 `dbda0781`，在主仓根目录执行：

```sh
make -C projects/kudacc ewokos="$PWD" bin/kudacc bin/kudacc-nv
KUDACC_DIV_SHFL=1 KUDACC_TENSOR=1 projects/kudacc/bin/kudacc -cubin \
  --expect projects/kuda/scripts/ops_all.tensor.kernels \
  -o orin-abba.cubin projects/kuda/scripts/ops_all.cu
```

在板端用 `llm` 的 `--cubin <板端目录>/orin-abba.cubin` 指定新镜像。B 使用上表 MD5 对应的固定对照，
不是仓库预置的 `ops.cubin`。单独编译的 A 镜像与 Tensor 双 GPU 构建中的 NV 镜像逐字节一致。
与 §8.128 的 tanh320 相比，83 个核中有 75 个的代码长度和指纹不变；变化的是 4 个 GQA、2 个融合 RMSNorm
和 2 个重排 Q4_K 核。核名单中仍有 5 个核标有已知数值差异，正文一致不代表所有算子逐位一致。

首个 token 由预填充生成，每轮实际解码 999 个 token。对每份镜像合并两轮用时计算
`tok/s = 1998000 / (decode_ms_1 + decode_ms_2)`，领先幅度为 `100 × (B 解码总毫秒数 / A 解码总毫秒数 − 1)`，
不对各轮显示的吞吐取平均。下文推理时间只含预填充与解码，不含启动和模型加载。

**Gemma-4-E4B-It**（`gemma-4-E4B-it-Q4_K_M.gguf`，10 个提示 token）。解码 **17.93 对 17.19 tok/s（+4.33%）**。
平均预填充仍较慢（485.5 对 410.5 ms），但平均推理时间从 58537 降至 56199.5 ms。

| 轮次 | 镜像 | 预填充 ms | 解码 ms | 显示值 tok/s |
|---|---|---:|---:|---:|
| 1 | A · kudacc | 485 | 55687 | 17.94 |
| 2 | B · nvcc | 410 | 58130 | 17.19 |
| 3 | B · nvcc | 411 | 58123 | 17.19 |
| 4 | A · kudacc | 486 | 55741 | 17.92 |

剔除穿插的驱动日志后，四轮正文均为 3938 字节，逐字节一致，
SHA-256 `a249b4cbc9855495d4c75f30f5426308c43730ac5fdce5c6553e5f284c2fb1a3`。

**Qwen3-4B-Instruct-2507**（`qwen.gguf`，9 个提示 token）。解码 **27.55 对 27.18 tok/s（+1.34%）**。
平均预填充仍较慢（310.5 对 221 ms），但平均推理时间从 36972.5 降至 36575 ms。

| 轮次 | 镜像 | 预填充 ms | 解码 ms | 显示值 tok/s |
|---|---|---:|---:|---:|
| 1 | A · kudacc | 310 | 36262 | 27.55 |
| 2 | B · nvcc | 221 | 36757 | 27.18 |
| 3 | B · nvcc | 221 | 36746 | 27.19 |
| 4 | A · kudacc | 311 | 36267 | 27.55 |

剔除穿插的驱动日志后，四轮正文均为 4260 字节，逐字节一致，
SHA-256 `69f1052bcce73cd4e133f652b3f1c831d23d823201efcfb28b361bae745de97c`。
第 3 轮从第 20 秒到第 350 秒，加载日志一直停在 `read ok token_embd.weight`，随后自行恢复。
停顿发生在预填充之前，不计入预填充或解码时间，本轮数据完整保留。

八轮均以 `finish=length` 结束。对两个模型，kudacc 较慢一轮的解码用时也短于 nvcc 较快的一轮。

<a id="orin-kudacc-prefill"></a>

### 8.130 Orin Nano：Gemma 与 Qwen 多列预填充（2026-12-19）

**保留算子改动，不改后端时序。** 相比同批重测的 §8.129 kudacc，128 token 预填充耗时在
Gemma-4-E4B-It 上降低 **13.20%**，在 Qwen3-4B-Instruct-2507 上降低 **17.15%**。
这两项耗时仍比固定 nvcc 镜像分别高 32.78% 和 47.73%。

重排 Q4_K、Q6_K 的 2、3、6、7、8 列核改为每个 warp 一次读取 256 个激活，在寄存器中用 shuffle
完成归约和打包，保留 int32 量化及浮点求和顺序。Q6_K 共享表改用基址加固定列偏移。
八列 Q4_K 核每块共享内存从 35072 降到 33920 字节，八列 Q6_K 核从 41536 降到 37184 字节。
P 相比 B 只有上述 10 个核的机器码变化，其余 73 个不变。

| 镜像 | 核数 | 字节数 | MD5 |
|---|---:|---:|---|
| P · 本次保留的算子优化 | 83 | 1533152 | `3ea5401d426446eca5ce4a3e154fcef3` |
| B · §8.129 的 kudacc | 83 | 1826912 | `56588020d35d2092bf7f61cbf16386f1` |
| N · 固定 nvcc | 87 | 2098848 | `210480756aea753cc0e0aff9219629ff` |
| X · P 加缩短 IMMA 等待的实验后端（未采用） | 83 | 1511648 | `27d5cffc369a660e94e41fa021d1a16e` |

复现 P 时以 §8.129 的 `projects`（`eb02e1a6`，包括该版 GQA 和 Tensor 核名单）与 `hardwares`（`dbda0781`）为基线，
只加入本节的 `q4k_gemv.cu` 和 `q6k_gemv.cu` 多列改动。沿用 §8.129 的构建命令，隔离重建的 cubin 与
双 GPU 容器中的 NV 镜像均与上板产物逐字节相同。N 不是用新算子重新编译的镜像。

**128 token 合成提示：每模型 X → P → B → N → N → B → P → X。** 同一程序运行
`llm --bench <模型> --cubin <镜像> --ctx 2048 --pp 128 --tg 16`，输入为 token ID 100 至 227。
只取 `pp128`，不计模型加载和后续 15 步解码。吞吐为 `128000 / 平均预填充毫秒数`，不与下面的短提示合并。

| 模型 | 镜像 | 预填充 ms | 均值 ms | 预填充 tok/s |
|---|---|---:|---:|---:|
| Gemma | P | 2941.4 / 2942.7 | 2942.05 | 43.51 |
| Gemma | B | 3390.5 / 3388.1 | 3389.30 | 37.77 |
| Gemma | N | 2215.9 / 2215.6 | 2215.75 | 57.77 |
| Gemma | X | 2975.7 / 2976.0 | 2975.85 | 43.01 |
| Qwen | P | 2129.2 / 2127.9 | 2128.55 | 60.13 |
| Qwen | B | 2570.0 / 2568.6 | 2569.30 | 49.82 |
| Qwen | N | 1441.5 / 1440.2 | 1440.85 | 88.84 |
| Qwen | X | 2159.8 / 2156.8 | 2158.30 | 59.31 |

X 和 P 的算子源码相同，只有 X 缩短 GA10B 多列整数矩阵乘加（IMMA）的等待。
虽然空操作指令减少，X 在两个模型的正、逆序测试中都慢于 P，平均耗时分别增加 1.15% 和 1.40%。

**Count 短提示：每模型 P → B → N → N → B → P。** 固定 `llm`（MD5 `c8f098ce0a9195fd0fae2ffc878a1935`）、
`pipeline=1`、`prof=0` 和 `--prompt Count --ctx 2048 --temp 0 --tokens 1000 --ignore-eos`。
Gemma 和 Qwen 分别有 10 和 9 个提示 token。下表斜线两侧按运行先后排列，不含加载时间。
首个生成 token 来自预填充，合并解码吞吐为 `1998000 / (decode_ms_1 + decode_ms_2)`。

| 模型 | 镜像 | 预填充 ms | 均值 ms | 解码 ms | 解码 tok/s |
|---|---|---:|---:|---:|---:|
| Gemma | P | 459 / 458 | 458.5 | 55704 / 55846 | 17.91 |
| Gemma | B | 485 / 485 | 485.0 | 55735 / 55750 | 17.92 |
| Gemma | N | 411 / 413 | 412.0 | 58360 / 58244 | 17.13 |
| Qwen | P | 282 / 282 | 282.0 | 36275 / 36283 | 27.54 |
| Qwen | B | 310 / 310 | 310.0 | 36257 / 36257 | 27.55 |
| Qwen | N | 221 / 221 | 221.0 | 36767 / 36765 | 27.17 |

P 比 B 的短提示预填充耗时分别降低 **5.46% 和 9.03%**，但仍比 N 多用 46.5 和 61 ms。
解码吞吐比 B 均低约 0.06%，比 N 分别高 **4.53% 和 1.34%**。百分比按未取整的吞吐计算。

12 轮均以 `finish=length` 结束。剔除驱动日志后，各模型六轮正文均与 §8.129 逐字节一致：

- Gemma：3938 字节，SHA-256 `a249b4cbc9855495d4c75f30f5426308c43730ac5fdce5c6553e5f284c2fb1a3`。
- Qwen：4260 字节，SHA-256 `69f1052bcce73cd4e133f652b3f1c831d23d823201efcfb28b361bae745de97c`。

**正确性范围。** 宿主对拍覆盖 80 组共 20203 个输出，与原模板逐位一致；另有 90 组标量回退测试通过。
真机 P 与 N 的 26 项定向 `opseq` 对拍均逐位一致（0 失败、0 跳过），P 的 Llama 六轮对话返回 `text same`。
这不是全量算子验证，§8.129 的已知数值差异仍需单独处理。

<a id="orin-kudacc-final-opt"></a>

### 8.131 Orin Nano：启动 trace 门控、Gemma 注意力与解码 warp 上限（2026-12-19）

**改动。**
1. `llm` 原本把前 20 次启动的 `llm: launch #N ...` 打到 115200 波特串口，约 900 字节、拖慢
   预填充约 80 ms。现在改为 `LLM_TRACE=1` 才打印，默认关闭。
2. Gemma 4 的 `hd=256` 注意力在 `plen <= 64` 时走按头分块的向量化路径，长上下文仍走既有
   large-hd 路径；按头分块路径的输出累加按 8 展开，保持顺序浮点加法顺序。16-token Gemma
   profile（`devcmd /dev/gpu prof`）中 `attention_decode_gqa` 总计/最小值从
   56371/18432 us（1050 次调用）降到 45576/10240 us。256-token 解码旧/新为 19.90/19.86 tok/s，
   长上下文吞吐不变。
3. 解码 GEMV 启动上限改为 `gemv_warp_cap=512`（多列预填充保持 256）。同一可执行文件在 16-token
   Gemma 上 A/B：`KUDA_GEMV_WARPS=256` 19.42 tok/s，512 为 20.25 tok/s（+4.3%）；Llama、Qwen
   基本不变（93.5/93.7、29.26/29.25 tok/s）。实验性的 F32 `gemv` 加载展开没有收益，已回退。
4. `ga10b_client_mem.c` 先用旧版 504 字节大小调用 `SYS_GET_SYS_INFO`（失败再走完整调用），
   只读取包含 `sys_dma` 的前缀。这只兼容该调用，不保证新旧内核和 libc 可以混用。

**从源码构建。** 使用本节对应的主仓版本及其子模块（`projects` `c3343100`、`hardwares` `9470118a`），
在干净检出的仓库根目录执行。使用 Arm GNU Toolchain 15.3.Rel2；不要复用其他板型或旧 SDK 的对象文件。
以下两种构建都使用同一份 cubin。运行时显式指定 `--cubin`，不要使用 rootfs 自带的默认镜像。

```sh
git submodule update --init projects hardwares
R=$PWD
make -C projects/kudacc ewokos="$R" bin/kudacc bin/kudacc-nv
KUDACC_DIV_SHFL=1 KUDACC_TENSOR=1 projects/kudacc/bin/kudacc -cubin \
  --expect projects/kuda/scripts/ops_all.tensor.kernels \
  -o ops_final3.cubin projects/kuda/scripts/ops_all.cu
```

**新主线系统**（已交叉编译，未在旧板上混用）：上游 `be4c377e3` 更改了 `vsyscall_info_t` 布局，
内核、libc 和用户态必须配套更新。程序在 `system/build_aarch64/orin.nano/rootfs/bin/llm`；其哈希不同于旧板实测版。

```sh
make -j6 -C hardwares/nvidia/orin.nano/system ewokos="$R" basic_sys
make -C projects/llm ewokos="$R" HW=orin.nano ARCH=aarch64
```

**复现旧板 final3**（需要完整 Git 历史）：实测 SDK 使用 `679d335ac` 的系统接口、`391415ada` 的
`vfs_write` 和 16 核上限。以下命令只在临时目录组装这一历史环境，不回退当前工作树。只取生成的
`llm` 配合上述 cubin 在原测试系统上运行，不要用这套历史 SDK 替换新主线系统。

```sh
O=$(mktemp -d)
mkdir "$O/projects" "$O/hardwares"
git archive 679d335ac kernel system | tar -xf - -C "$O"
git archive 391415ada system/basic/libc/libewoksys/ewoksys/src/vfs.c | tar -xf - -C "$O"
git -C projects archive c3343100 make.inc kuda llm | tar -xf - -C "$O/projects"
git -C hardwares archive 9470118a nvidia/orin.nano | tar -xf - -C "$O/hardwares"
make -j6 -C "$O/hardwares/nvidia/orin.nano/system" ewokos="$O" \
  CC='aarch64-none-elf-gcc -DMAX_CORE_NUM=16' basic_sys
make -C "$O/projects/llm" ewokos="$O" HW=orin.nano ARCH=aarch64
md5 "$O/system/build_aarch64/orin.nano/rootfs/bin/llm" ops_final3.cubin
```

**旧板实测产物（重编后逐字节一致）。** `llm` MD5 `c788efa24448a974d44f00f7bf2f8442`（733472 B）；kudacc cubin
`ops_final3.cubin` MD5 `e437d237598623ea0e32bc01b91d2f6a`（1538912 B，83 个核）。命令：
`llm --gen <model.gguf> --cubin ops_final3.cubin --prompt Count --ctx 2048 --temp 0
--tokens 1000 --ignore-eos`。

| 模型 | 提示 token | 预填充 ms | 解码 ms | 解码 tok/s | 输出字节 / SHA-256 |
|---|---:|---:|---:|---:|---|
| Llama-3.2-1B | 11 | 129 | 10888 | **91.75** | 4250 / `ff87d6da...78a37e` |
| Qwen3-4B | 9 | 204 | 36252 | **27.56** | 4260 / `69f1052b...5de97c` |
| Gemma-4-E4B | 10 | 467 | 53708 | **18.60** | 3938 / `a249b4cb...2fb1a3` |

三个输出 SHA-256 与 §8.125/§8.130 完全一致。相对 §8.129/§8.130 的 P 基线，解码为
91.75 对 90.76（Llama）、27.56 对 27.54（Qwen）、18.60 对 17.91（Gemma）tok/s；短提示预填充
也更低（Llama 129 对 170 ms，Qwen 204 对 282 ms）。

**验证。** 本次提交的 `test`、`test-nv-null`、`test-coverage`（36/36）和 `test-kcaps` 通过；
双 GPU 构建通过 83 个 NV 核和 60 个 Adreno 核的装载格式校验，Adreno 镜像与 §8.130 逐字节一致。
KUDA 宿主 ASan/UBSan 测试通过 46 项 API、185 项图执行检查。未做 RISC-V 链接验证。板端
`opseq` 使用最终 cubin：**88 OK、5 个已知容差 FAIL、7 SKIP**。Gemma 256-token A/B：旧
19.90 对最终 19.86 tok/s；Gemma 1000-token 输出哈希逐字节一致。

<a id="orin-kudacc-three-final"></a>

### 8.132 Orin Nano：三模型 kudacc / nvcc 对照与 final3 单轮基准（2026-12-19）

**已有同程序对照：`Count` 生成 1000 个 token。** 每行比较同一轮实验中的两份镜像，差值为
`(kudacc 吞吐 / nvcc 吞吐 − 1) × 100%`。三模型的生成正文均与各自的 nvcc 对照逐字节一致。

| 模型 | kudacc 版本与数据来源 | kudacc 解码 tok/s | nvcc 解码 tok/s | 相对 nvcc | kudacc / nvcc 预填充 tok/s（128 token） |
|---|---|---:|---:|---:|---:|
| Llama-3.2-1B-Instruct | [tanh320 · §8.128](#orin-kudacc-nvcc) | 91.25 | 92.79 | −1.66% | — |
| Qwen3-4B-Instruct-2507 | [P · §8.130](#orin-kudacc-prefill) | 27.54 | 27.17 | +1.34% | 60.13 / 88.84 |
| Gemma-4-E4B-It | [P · §8.130](#orin-kudacc-prefill) | 17.91 | 17.13 | +4.53% | 43.51 / 57.77 |

Llama 为单对测量；Qwen 和 Gemma 按每份镜像两轮解码总耗时计算，百分比在吞吐取整前计算。
后两者的解码更快，但 128 token 预填充仍慢于 nvcc。`—` 表示该组没有对应数据。
**以上不是 final3 的相对性能**：§8.131 更换了推理程序，不能用旧程序的 nvcc 结果计算 final3 的增益。

**单轮基准。** 以下数据取自 §8.131 的三份 kudacc 原始日志（05:28–05:31），不是新一轮交错测试的均值。
三次 `Count` 均以 `finish=length` 结束，加载的 83 个核的代码长度和 FNV 指纹与 K 一致。
首个 token 来自预填充，解码吞吐按 999 步计算。合计为预填充加解码，不含模型加载。

| 模型 | 提示 token | 预填充 ms | 解码 ms | 合计 ms | 解码 tok/s |
|---|---:|---:|---:|---:|---:|
| Llama-3.2-1B-Instruct | 11 | 129 | 10888 | 11017 | 91.75 |
| Qwen3-4B-Instruct-2507 | 9 | 204 | 36252 | 36456 | 27.56 |
| Gemma-4-E4B-It | 10 | 467 | 53708 | 54175 | 18.60 |

| 1000 token 正文 | 字节数 | SHA-256 |
|---|---:|---|
| Llama | 4250 | `ff87d6da59bb7158529f30aabe49af3441b10d70e6c4124bab158286bb78a37e` |
| Qwen | 4260 | `69f1052bcce73cd4e133f652b3f1c831d23d823201efcfb28b361bae745de97c` |
| Gemma | 3938 | `a249b4cbc9855495d4c75f30f5426308c43730ac5fdce5c6553e5f284c2fb1a3` |

**交错对照方法（待实测）。** 两组共用 §8.131 的推理程序，只切换 cubin。N 是固定的 nvcc 对照，未用 K 的新版算子重编，
因此比较的是两份镜像，不单独衡量编译器后端。不要拿 §8.130 的旧程序耗时做分母。

| 产物（板端路径） | 核数 | 字节数 | MD5 |
|---|---:|---:|---|
| `/mnt/bin/llm_final` | — | 733472 | `c788efa24448a974d44f00f7bf2f8442` |
| K · kudacc `/mnt/kudacc/ab87dec17/final3.cubin` | 83 | 1538912 | `e437d237598623ea0e32bc01b91d2f6a` |
| N · nvcc `/mnt/kudacc/ops_AB_NVNOW1217.cubin` | 87 | 2098848 | `210480756aea753cc0e0aff9219629ff` |

`<model>` 分别替换为 `llama.gguf`、`qwen.gguf`、`gemma-4-E4B-it-Q4_K_M.gguf`，`<image>` 使用表中的完整路径。
先测生成，再独立测预填充；每项、每模型按 **K → N → N → K** 运行，保持 `pipeline=1 prof=0`，关闭启动 trace。
不要设置 `KUDA_GEMV_WARPS`：手动设置会同时覆盖解码和多列预填充上限，即使设为 512 也不同于默认的 512/256。

```sh
/mnt/bin/llm_final --gen /nvme/models/<model> --cubin <image> --prompt Count --ctx 2048 --temp 0 --tokens 1000 --ignore-eos
/mnt/bin/llm_final --bench /nvme/models/<model> --cubin <image> --ctx 2048 --pp 128 --tg 16
```

### 8.133 Orin Nano：Gemma/Qwen 解码融合与 SM 均衡启动几何（2026-12-19）

**目标.** 在不改变贪心输出的前提下，让三模型解码继续逼近 102.4 GB/s 内存带宽上限。所有改动
都在常驻解码路径；预填充路径除共用 launch helper 外未改。

**落地改动.**

- **Qwen K=2560 单轮 AN 表.** `q4k_gemv3r_rope_an_2560` 与 `q4q6k_gemv3r_rope_an_2560`
  将 super-block 分段特化为 `SEG=10`（K=2560 正好 10 个 super-block），去掉原先 SEG=8 带来的
  第二轮外层建表/同步。
- **独立 Q6 split-K 内核.** 新增 `q6k_gemvrs`，对打包 Q6_K 的 `groups` 144..256（Gemma/Qwen 的
  N=2560 down 投影）做 grid.y=2 split-K；共享部分和只在它内部。AN 与 Q4/Q6 混合内核改用干净的
  `t6_run_at_an`，把 split 代码从 AN 内核移出后其寄存器/占用率恢复（内联版本曾让 Llama 的
  `q4q6k_gemv3r_rope_an` 慢约 0.19 ms/token）。
- **512 线程 RMS+残差+缩放+归约.** `rms_add` / `rms_add_scale_norm` 增加 `cols=2560` 的
  512 线程、每线程 5 元素展开路径（其余 4 的倍数走标量回退）；旧的 64 线程特化路径删除，单 token
  解码时它只在一个 SM 上跑单 block，每次约 27 us。
- **融合 per-head RMS norm + rope.** 新内核 `rms_rope_qk` 一次 launch 完成 query/key 的 per-head
  RMS norm 与 NeoX rope，Qwen（`qk_norm`，含可选 freq scaling）和 Gemma（q/k 生成层）共用；
  block 按 pair 数选择（hd512=256，hd256=128，hd128=64）。
- **Gemma GELU FFN 与 PLE GELU 融合.** `q4k_ffn_an_2560` 用 `eps < 0` 选择 GELU，使 Gemma 稠密
  gate/up + silu-mul/FFN norm 走融合 AN 内核；`gemv_f32_gelu` 将 Gemma `inp_gate` 的 F32 GEMV
  与 PLE GELU 乘融合。F32 `gemv` 解码改用 128 线程 block、warp 上限 384。
- **启动几何.** FFN AN 在 `ffg` 576..1024（Qwen 608、Gemma 640）用 160 warps / block320，其余
  维持 192/256；纯 Q4 QKV AN warp 上限改为 192；Gemma 注意力在 hd256/512 短上下文用 512 线程
  block-per-head（plen>64 保留 large-hd 路径，1000 token A/B 证明长上下文该路径更慢）；
  `q6k_rowr` 改为按 K 个输出并行（K 线程，block64），不再每个 super-block 单线程。

**解码速度（1000 token，prompt Count，ctx2048，temp 0，无 profile）.**

| 模型 | 旧（§8.132/final3） | 新（final4） | 提升 | 输出 SHA-256 |
|---|---:|---:|---:|---|
| Llama-3.2-1B | 10888 ms / 91.75 tok/s | **10841 ms / 92.15 tok/s** | +0.4% | 4250 / `ff87d6da...78a37e` |
| Qwen3-4B | 36252 ms / 27.56 tok/s | **35247 ms / 28.34 tok/s** | +2.8% | 4260 / `69f1052b...5de97c` |
| Gemma-4-E4B | 53708 ms / 18.60 tok/s | **48430 ms / 20.63 tok/s** | **+10.9%** | 3938 / `a249b4cb...2fb1a3` |

短上下文（32 token，ctx512）重复测量：Llama ~95.6 tok/s，Qwen ~31.5 tok/s，Gemma ~22.4 tok/s。
三模型 1000 token 输出 SHA-256 均与参照完全一致（去除 CLI 计时行后的解码文本字节）；Gemma 与
Qwen 的长输出哈希在最终 cubin 重建后已复核。

**制品.** `llm` MD5 `cefecde118f1a16ef31b7b63dda4ef52`（733696 B）；cubin
`ops_final4.cubin` MD5 `90a6b56bfe0b89430663d2b3a643705f`（1607368 B；内核账本新增
`q6k_gemvrs`、`rms_rope_qk`、`gemv_f32_gelu`）。板上 `opseq_pool1218` 对 nvcc 参照：
**97 OK / 7 FAIL / 28 SKIP**，7 个失败身份与既有记录相同（`idx_scores`、四个 AN fp-residual
用例、`gqa3_llama`、`gqa3_llama_w8`）；宿主 `test`、`test-nv-null`、`test-coverage` 39/39 与
`test-kcaps` 全通过。

**撤回/否决的实验.** Gemma 全上下文 block-per-head 路径只有 17.9 tok/s（撤回）；hd256 注意力
输出拆两个 position 组更慢（19.0 tok/s，已回退到单组向量化循环）；Q6 split 放宽到 Llama 的
groups=128 会回退（收紧到 groups>=144）；q4k_gemv block640 慢于 512/320。

### 8.134 Orin Nano：GQA3 占用率与长上下文注意力输出拆分（2026-12-19）

**改动.** `attention_decode_gqa3` 在 NV 上改用 10240 个 float 共享内存（40 KB；QC 目标保持
8192 以通过 Adreno shader 编译），使 Qwen hd128/G4 每个 KV head 可启动 19 warps（608 线程）而非
15；Llama hd64 保持原来的 16-warp 上限。Gemma hd256 注意力使用 768 线程 block（24 warps），
大上下文 hd 路径把输出累加按连续位置切成 `blockDim/hd` 份，保持完整 8 路 `gqa_v8` 展开并在
shared 中合并部分和。三模型 1000-token 参照哈希仍全部一致。

**长上下文解码（1000 token，Count，ctx2048，temp 0）.**

| 模型 | final3 | final4 | final5 | 相对 final3 | SHA-256 |
|---|---:|---:|---:|---:|---|
| Llama-3.2-1B | 91.75 tok/s | 92.15 | 91.4–92.2 | 基本持平 | `ff87d6da...` |
| Qwen3-4B | 27.56 tok/s | 28.34 | **29.40 tok/s** | +6.7% | `69f1052b...` |
| Gemma-4-E4B | 18.60 tok/s | 20.63 | **21.00 tok/s** | +12.9% | `a249b4cb...` |

短上下文 32 token 解码保持 Llama ~95.6、Qwen ~31.4、Gemma ~22.4 tok/s。

**制品.** `llm_final5` MD5 `05be7e73ba28cbcf191307146b6a5d5a`（733696 B）；
`ops_final5.cubin` MD5 `674dc0f8492ff35ea2e1c41c11820b75`（1624264 B）。板上
`opseq_pool1218`：**97 OK / 7 FAIL / 28 SKIP**，七个失败身份不变；宿主 `test`、
`test-nv-null`、`test-coverage` 39/39 与 `test-kcaps` 全部通过。

### 8.135 Orin Nano：去除 Gemma 融合 FFN 的冗余输入 norm（2026-12-19）

Gemma 融合 FFN 分支（`g4_an`）原先用 `k_rms_add_scale_norm` 计算出 FFN 输入归一化，
但随后 `q4k_ffn_an_2560` 内部的 `an_build` 已从残差 `bx2` 与 `ffn_norm` 重新构造归一化。
现在该分支只用 `k_rms_add` 计算 post-attention 残差；post-FFN 残差与层尾归一化保持不变。
短上下文 32 token 解码 1382 ms（22.43 tok/s），Gemma 1000 token 长上下文 47560 ms
（21.00 tok/s），SHA-256 `a249b4cb...2fb1a3` 仍一致。`llm_final6` MD5
`4d91e2b5465fefa4c79873f06ede1962`（733696 B）替换 `llm_final5`；cubin
`ops_final5.cubin` 未变。板上 opseq 仍为 97 OK / 7 FAIL / 28 SKIP；宿主 `test`、
`test-nv-null`、`test-coverage` 39/39 与 `test-kcaps` 全部通过。

<a id="orin-kudacc-final86-nvcc"></a>

### 8.136 Orin Nano：最终 86 核制品与 nvcc 对照（2026-12-19）

最终版使用 `llm_final6`，并合入 incoming-phi 活跃期修复、Q6 原始布局权重地址绑定与
首段直写、Q4 FFN/QKV 单 warp 构表。没有通过降低量化精度或改变累加顺序取得收益。
最终生产镜像包含 86 核；相比已验证的 85 核组合，只新增 `attention_decode_gqa2w`，
原核代码、常量及资源声明相同。

**制品身份。**

| 制品 | 大小（B） | 核数 | MD5 |
|---|---:|---:|---|
| `llm_final6`（本轮实测） | 733648 | — | `4d91e2b5465fefa4c79873f06ede1962` |
| 最终 kudacc `v.cubin` | 1643784 | 86 | `443e29ee00e2420f5143636c35c099c6` |
| 历史固定 nvcc `ops_AB_NVNOW1217.cubin`（T） | 2098848 | 87 | `210480756aea753cc0e0aff9219629ff` |
| 从最终算子源码重建的 nvcc `t.cubin`（t） | 2168992 | 90 | `baaa077bd12cf10a8e645eb386a72c22` |

新 nvcc 使用 CUDA 13.5.37，命令为 `nvcc -arch=sm_87 -cubin --resource-usage -o ops.cubin scripts/ops_all.cu`。
其源码来自最终算子的冻结快照，包含 kudacc 的全部 86 个入口；额外四核为
`q4k_gemvc8r2`、`tf32rate_gemm`、`tiled_gemm`、`wmma_gemm`。
新旧 nvcc 是不同制品，必须分别统计，不能沿用 T 的成绩作为 t 的成绩。
由于入口集合及目标预处理分支仍有差别，本节比较完整生产镜像，不将结果解释为完全相同核路径的纯编译器差距。

**最终三模型正式对照（v 对新 nvcc t）。** 每模型完成 `vttv`、`tvvt` 两组，
每个镜像各 4 轮，共 24 轮。全部使用 Count、ctx2048、temp 0、1000 token、`--ignore-eos`，
同一个 `llm_final6`，`pipeline=1 prof=0`，不启用 `llm --prof`。
首 token 来自 prefill，decode 实际计 999 步；吞吐为 `3996000 / 四轮 decode 总毫秒`，
相对收益为 `100 × (nvcc 总毫秒 / kudacc 总毫秒 − 1)`，不平均已取整的 tok/s。

| 模型 | kudacc 平均 decode（ms） | nvcc 平均 decode（ms） | kudacc（tok/s） | nvcc（tok/s） | kudacc 相对 nvcc |
|---|---:|---:|---:|---:|---:|
| Llama-3.2-1B | 10704.25 | 10274.25 | **93.327** | **97.233** | **−4.017%** |
| Qwen3-4B | 33743.75 | 33814.00 | **29.605** | **29.544** | **+0.208%** |
| Gemma-4-E4B | 47216.00 | 46967.75 | **21.158** | **21.270** | **−0.526%** |

新对照下 Llama、Gemma 尚未反超；Qwen 两组均略快，但 0.208% 是本轮观测差值，
不是统计显著性结论。下面保留的“Llama 领先 0.238%”仅适用于历史固定 T，不能移用于新 t。

**原始交错轮次（decode ms，按执行顺序）。**

| 模型 | 顺序 | 四轮耗时 | 该组相对收益 |
|---|---|---|---:|
| Llama | `vttv` | 10703, 10275, 10273, 10704 | −4.013% |
| Llama | `tvvt` | 10271, 10706, 10704, 10278 | −4.021% |
| Qwen | `vttv` | 33750, 33806, 33816, 33738 | +0.199% |
| Qwen | `tvvt` | 33801, 33744, 33743, 33833 | +0.218% |
| Gemma | `vttv` | 47179, 46976, 46973, 47194 | −0.449% |
| Gemma | `tvvt` | 46973, 47300, 47191, 46949 | −0.602% |

同轮短 prompt prefill 的四轮均值如下；这不是 128-token prefill benchmark，不与 §8.130 的 pp128 混算。

| 模型 | prompt token 数 | kudacc prefill（ms） | nvcc prefill（ms） |
|---|---:|---:|---:|
| Llama | 11 | 78.50 | 66.25 |
| Qwen | 9 | 227.25 | 194.75 |
| Gemma | 10 | 354.50 | 313.25 |

全部 24 轮均验证应用/镜像 MD5、实际加载核 text 长度/FNV、前后 GPU 空闲与客户端释放，
两侧正文均逐字节匹配固定参考；没有使用旧 T 数据或失败半组。

| 模型 | 正文字节数 | SHA-256 |
|---|---:|---|
| Llama | 4250 | `ff87d6da59bb7158529f30aabe49af3441b10d70e6c4124bab158286bb78a37e` |
| Qwen | 4260 | `69f1052bcce73cd4e133f652b3f1c831d23d823201efcfb28b361bae745de97c` |
| Gemma | 3938 | `a249b4cbc9855495d4c75f30f5426308c43730ac5fdce5c6553e5f284c2fb1a3` |

**历史固定 nvcc 对照与最终版单轮回归（不计入上表）。**

| 模型 | 最终 kudacc（tok/s） | 历史固定 nvcc T（tok/s） | 相对 T | 验证范围 |
|---|---:|---:|---:|---|
| Llama-3.2-1B | **93.323** | 93.101 | **+0.238%** | 两个完整正反交错组，每镜像 4 轮 |
| Qwen3-4B | 29.61 | — | — | 最终版单轮 33743 ms，正文通过；没有有效 T 对照 |
| Gemma-4-E4B | 21.18 | — | — | 最终版单轮 47164 ms，正文通过；没有有效 T 对照 |

Llama 原始 decode 毫秒：`vTTv = 10702, 10728, 10735, 10712`，
`TvvT = 10725, 10703, 10702, 10733`。两组分别领先 0.229% / 0.248%，
汇总每步减少 25.526 µs。Qwen/Gemma 的单轮回归不参与这两组汇总，也不与 §8.132 的旧应用成绩拼接。

**旧 T 的 Qwen 补测无效。** `llm_final6` 按 10240 个 float（40 KB）scratch 为
hd128/G4 选择 19 warps，而 T 的 `attention_decode_gqa3` 仅声明 8192 个 float（32 KB）。
核内 `W * G * (hd + 3) + 3 <= GQA3_SMEM` 不满足，落入标量回退，正文分叉且触发运行器
230 秒总超时；板端随后自然退出并释放 GPU，但正文为 5039 B，不等于参考的 4260 B。
该轮不计性能，也不拼接未完成的交错组；新 nvcc 已核对 GQA3 为 40960 B、
GQA2 为 44352 B，以匹配最终应用契约。不能把这次异常慢速当作 kudacc 收益。

**正确性边界。** 85 核优化组合的 94 项针对性数值测试通过；最终 86 核镜像的六轮 dialog
正文一致，三模型各 1000-token 正文与固定参考逐字节一致，加载核 text 长度/FNV 与制品身份匹配。
这不等于历史全算子套件的已知失败已消失；新 nvcc 本轮完成的是上述三模型端到端验证，并非全算子数值套件重测。

<a id="orin-kudacc-full-rebuild"></a>

### 8.137 Orin Nano：完整重编检查点与 decode / MTP K=3 能力边界（2026-12-19）

**本轮身份独立于 §8.136 与未清理检查点。** 编译器、全部算子聚合 TU、LLM 的 gguf/tok/engine/CLI、KUDA core/BSP
及远程 GPU 客户端均从冻结源码重建，不使用单核拼接镜像。CUDA 参考使用 aarch64 环境中的
sbsa CUDA 13.5.37。用户态沿用正在运行的旧板系统所匹配的 SDK；未升级内核、libc 或 gpud。
GPU 客户端必须使用该 SDK 的完整 `ewoksys` 头文件，不能混入新主线的 `sys_klock_stats` 声明。

| 制品 | 大小（B） | 核数 | MD5 |
|---|---:|---:|---|
| 清理版完整重编 `llm` | 742288 | — | `e50227c1750efacaa72634c1a29bd82c` |
| 清理版 kudacc `kudacc.cubin` | 1621456 | 88 | `99a285a51c9bad6af607f18c65b05f96` |
| 清理后同源 nvcc `nvcc.cubin` | 2229728 | 92 | `ffc6b9c37789da24a61d3c3c8fed6f7b` |

制品、源码/SDK 快照、构建日志与核 text 长度/FNV/SHA-256 清单保存在交付归档
`<artifacts-dir>/final1219-clean/`，板端对应 `/mnt/kudacc/final1219-clean/`。仓库制品同步为 `projects/kuda/cubin/ops.cubin`
（nvcc）、`ops.fatbin`（nvcc，2774664 B，MD5 `6ab4a7fe285d6f49c522e6c03c4f7659`）与
`ops.orin.cubin`（kudacc）。默认镜像仍是 nvcc，测试显式选择文件，不通过目录或旧 `ops.kfatbin`
解析。原始日志采用独立身份，不沿用此前候选的性能数字。
完整聚合构建发现 FFN 的 `T4_PACK_WARP` 已被前一个包含文件取消定义；现在直接调用
`T4_PACK_WARP_STRIDE(..., 32)`，与默认包装宏具有相同构表布局，未改变数学路径。

**复现完整重编。** 解压本检查点的源码/SDK 快照到 `R`，使用 Arm GNU Toolchain 15.3.Rel2，
在新目录执行下列命令；不要从主工作树复制旧 `.o`。第一条复制只在这个临时快照中进行，
不修改当前主线的系统接口。

```sh
R=/path/to/frozen-source-sdk
mkdir -p "$R/images"
cp "$R/system/build_aarch64/orin.nano/include/ewoksys/sys.h" "$R/system/basic/libc/libewoksys/ewoksys/include/ewoksys/sys.h"
make -j6 -C "$R/projects/kudacc" ewokos="$R" bin/kudacc bin/kudacc-nv
KUDACC_TENSOR=1 KUDACC_DIV_SHFL=1 "$R/projects/kudacc/bin/kudacc" -cubin --expect "$R/projects/kuda/scripts/ops_all.tensor.kernels" -o "$R/images/kudacc.cubin" "$R/projects/kuda/scripts/ops_all.cu"
make -C "$R/hardwares/nvidia/orin.nano/system/libs/ga10b" ewokos="$R" HW=orin.nano ARCH=aarch64 "$R/system/build_aarch64/orin.nano/lib/libga10br.a"
make -C "$R/projects/llm" ewokos="$R" HW=orin.nano ARCH=aarch64
```

nvcc 使用同一冻结 TU，`-arch=sm_87 -cubin --resource-usage`；另独立重建 `-fatbin`。

**实测协议。** Count、ctx2048、temp 0、1000 token、`--ignore-eos`，两侧使用同一完整重编 `llm`。
每模型执行 `knnk`、`nkkn`，每镜像四轮；开始每个模型前冷复位并重挂 NVMe/NFS，
先用 nvcc、kudacc 各生成 32 token 暖机（不计入正式数据），前后检查 GPU 客户端为空，`pipeline=1 prof=0`，不传 `--prof`，不设置 `LLM_PHASE`、`LLM_TRACE` 或
`KUDA_GEMV_WARPS`。吞吐按 `3996000 / 四轮 decode 总毫秒`，不用已取整的 tok/s 求平均。
板端应用/镜像 MD5、实际装载的每个核的 text/FNV、自然退出与完整正文 SHA-256 均须通过。

**清理版正式 decode 对照。** 每镜像四轮，24 次生成均自然结束，全部核装载指纹与
三模型 1000-token 正文 SHA-256 通过。本轮比较完整生产镜像，入口集合与目标预处理分支
仍有差别，不解释为完全相同核路径的纯编译器差距。

| 模型 | kudacc 平均 decode（ms） | nvcc 平均 decode（ms） | kudacc（tok/s） | nvcc（tok/s） | kudacc 相对 nvcc |
|---|---:|---:|---:|---:|---:|
| Llama-3.2-1B | 10477.25 | 10070.00 | **95.349** | **99.206** | **−3.887%** |
| Qwen3-4B | 33886.25 | 33829.00 | **29.481** | **29.531** | **−0.169%** |
| Gemma-4-E4B | 47887.50 | 46430.00 | **20.861** | **21.516** | **−3.044%** |

| 模型 | `knnk` decode ms | `nkkn` decode ms | kudacc / nvcc 短提示 prefill 均值（ms） |
|---|---|---|---|
| Llama | 10603, 10068, 10074, 10398 | 10067, 10503, 10405, 10071 | 74.25 / 64.25 |
| Qwen | 33880, 33826, 33830, 33891 | 33831, 33876, 33898, 33829 | 198.00 / 194.00 |
| Gemma | 47878, 46425, 46431, 47895 | 46417, 47886, 47891, 46447 | 323.00 / 284.50 |

Qwen 的 nvcc prefill 四轮为 169, 269, 169, 169 ms，均值保留这次波动，不剔除单轮异常；
这些是 Count 短提示，不是 pp128。0.169% 是本轮观测差值，不作统计显著性判断。
三模型此制品均未反超本轮新 nvcc。此前 88 核候选的 Gemma 21.486 对 21.343 tok/s
属于另一组程序/镜像，不能覆盖本次完整重编结果。

**MTP 不是通用的三 token 验证开关。** CLI 无 `--mtp` 参数，原生 MTP 的请求方式为
`export LLM_SPEC=mtp`；只有带 MTP 块的 qwen35 模型才会启用草稿器。当前 Llama-3.2-1B、
Qwen3-4B 与 Gemma-4-E4B 三个模型不带该块，CLI 明确打印
`llm: LLM_SPEC=mtp: the model has no MTP block`，随后回到普通 decode。
`LLM_SPEC_K` 只支持草稿数 1/2，设为 3 会回退为 1；三 token 验证对应两个草稿，不能混称 K=3。
即使设置了环境变量，没有非零 `spec draft`/`accepted` 统计也不能记为 MTP 性能或加速。

**配置上板验证已完成。** 两镜像分别设置 `LLM_SPEC=mtp`、`LLM_SPEC_K=3`、
`LLM_SPEC_FORCE=0`，每模型按 nvcc → kudacc 各运行一次 1000 token，共六次。六次均打印
“the model has no MTP block”，草稿数/接受数均为 0，正文 SHA-256 与普通 decode 相同。
因此本场景的有效 MTP 吞吐与加速比均为 **N/A**；下面只保留回退日志耗时，不当作 MTP 基准，
也不与正式四轮均值计算“开启 MTP 的收益”。

| 模型 | 请求 MTP 后的实际行为 | kudacc / nvcc 回退 decode（ms） | 草稿 / 接受 |
|---|---|---|---|
| Llama | 普通 decode，MTP 未启用 | 10415 / 10080 | 0 / 0 |
| Qwen | 普通 decode，MTP 未启用 | 33883 / 33814 | 0 / 0 |
| Gemma | 普通 decode，MTP 未启用 | 47951 / 46409 | 0 / 0 |

**六轮对话验证已完成。** 每模型、每镜像都执行六轮对话的普通/lookup 两个 pass，
各 12 个 turn 记录，六次均为 `text same`；最大提示长度分别为 Llama 390、Qwen 388、
Gemma 387 token，覆盖超过 257 token 的上下文。草稿/接受仍为 0，不能据此声称投机路径生效。
这是各镜像内部两 pass 的文本一致性检查，不是两镜像对话输出互相比对。
30 次 1000-token 生成（正式 decode 24 次 + MTP 请求六次）正文均匹配固定参考。

**完整重编揭示并清理的残留。** 未清理检查点的 `llm`/kudacc/nvcc MD5 分别为
`6b36ce231090b3a6a3adfcb1539ff6db` / `a0345c95436d9c279bab522fceb487a9` /
`980f1f6035fafacfc5af0f10f4bb574b`，其 Llama/Qwen 完整交错组通过，但 Gemma 冷启 prefill
在 `rms_add` 处失败（`trapped addr=80000000`、`sem timeout`），不计性能。
根因是残留的 64 线程/40 元素 RMS 特化扩大了整个核的静态寄存器声明：
`rms_add` 168、`rms_add_scale_norm` 184 GPR；512 线程分别需要 86016/94208 个寄存器，
超过 SM 的 65536。删除这两个未使用的特化，保持实际 512 线程计算与归约顺序不变；清理后为 56/64 GPR，
512 线程占用 28672/32768 个寄存器，均可合法启动。

s17 删除冗余掩码后，`pair_byte_rows` 原先只接受带掩码的地址，导致 8 条配对/展开 STG
退化成 4 条。现在 matcher 也接受已对齐的无掩码地址，仍须通过 `row_increment` 的
512 字节基址、4×iv、iv<32 证明；原有六模式断言及完整控制流回归通过，未放宽测试。
对齐删除只处理 trivial ALU source，避免在返回 false 时隐式插入 MOV。
同时撤回 s11 与 FFN 的指针提升，恢复循环内计算地址，消除末次构造越界指针的风险；
删除未证实收益的 FFN64 启动自适应。失败检查点保留在独立目录，不拼接其成绩。

**当前验证边界。** 清理版完整 NV 88 核覆盖门禁、无重定位装载格式、kmeta 契约、NULL 指针
8 次启动、SASS 24 项金标、前端/代码生成/打包与 C/RV 契约宿主测试、原控制流回归均通过。
NV/QC 正负覆盖门禁 39/39 与 kcaps 声明/ES320 profile 一致性检查通过，
并用确切 Orin 冻结快照复核，避免并行 gfx1151 入口影响该结果。
主工作树的 NV 重编同样逐字节复现此镜像；并行 gfx1151 入口改动不进入本次 Orin 提交。
从归档解压到无旧对象的全新目录再次完整重编，清理版 `llm` 与 kudacc 镜像逐字节复现上述 MD5。
完整三模型 24 轮正式 decode、六次 MTP 请求配置检查与六次六轮对话检查均完成。
不沿用此前 Gemma 候选的领先数字，全算子历史数值差异仍不在此宣称消除。

<a id="orin-kudacc-regression-fix"></a>

### 8.138 Orin Nano：完整重编性能回退定位与修复（2026-12-20）

**定位。** 固定 §8.137 的同一个 `llm`（MD5 `e50227c1750efacaa72634c1a29bd82c`），
旧候选 cubin 仍为 21.49、回退 cubin 为 20.86 tok/s，排除程序变更与缺核为主因。
两侧 GPU 队列剖面均为 499489 次启动，timestamp errors=0；新增累计排队耗时主要为
`attention_decode_gqa` 864505 us、`q6k_gemvr` 331934 us、`rms_add` 165304 us、
`rms_add_scale_norm` 69145 us。FFN 累计耗时基本相同。队列时间包含 WFI/间隙，不视作纯指令周期。

**两处修复。** 撤回上下文对齐证明驱动的冗余掩码消除，保留低成本的字对齐寻址形式；
此前少了 LOP3，却增加 IMAD.WIDE/IADD3，并使 RMS 寄存器数升高。单变量恢复该策略使
Gemma 20.80→21.03 tok/s。非 tensor 核的 shared-load 合并不得越过已存在的消费者、同步或
内存副作用；tensor fragment 保持既有合并。只换注意力核、其余 87 核字节不变，Gemma
21.09→21.44 tok/s，解释剩余损失。恢复旧 IMMA 等待无收益；fragment 预取门控变更的产物
逐字节不变，两者均未并入修复。未采用全局关闭 shared 合并或未经实测的 phi 合并回退。

**制品。** 修复 cubin 1642096 B、88 核，MD5 `a865df388938a36796734fef5572ade3`；
源码主工作树完整重编逐字节复现。基线仍是 §8.137 的 `99a285a51c9bad6af607f18c65b05f96`，
nvcc 参考仍为 `ffc6b9c37789da24a61d3c3c8fed6f7b`。原始记录位于交付归档
`<artifacts-dir>/orin-regression1219/`。

| 模型 | 修复前 tok/s | 修复后 tok/s | 同轮提升 | nvcc 单轮参考 tok/s |
|---|---:|---:|---:|---:|
| Llama | 95.965 | 96.183 | +0.226% | 99.127 |
| Qwen | 29.495 | 29.646 | +0.512% | 29.541 |
| Gemma | 20.833 | 21.476 | **+3.088%** | 21.430 |

同一个程序、Count、ctx2048、temp0、1000 token、ignore-eos、prof0/pipeline1；
每模型修复前后各四轮，顺序 `fkkf`、`kffk`，再测 nvcc 一轮。27 段完整正文及装载核指纹
全部通过；吞吐按四轮总 decode 毫秒计算。nvcc 仅单轮，不用它宣称正式反超；
本轮数据不与 §8.137 的另一电源周期拼接。Gemma 已恢复旧候选约 21.49 tok/s 的水平。

新增编译器测试覆盖可合并连续加载、早消费、volatile 与中间共享写入，原控制流断言保留且通过；
新增 GPU 用例覆盖 Gemma hd256/512 的 plen1/512/513。修复前生产镜像与修复镜像的
15 项 GPU 对拍逐位一致（Gemma 六项、GQA2 六项、softcap/RMS/Q6 down 各一项），
0 FAIL、0 SKIP、无 NONDETERMINISTIC；这不是以 nvcc 为 A 侧的全算子验收。
三个模型各六轮对话的两 pass 均为 `text same`。旧 softcap 用例漏传 cap，已补齐测试参数。
仓库 `projects/kuda/cubin/ops.orin.cubin` 已更新为本修复的 `a865df...`；§8.137 的
`99a285...` 是此前提交检查点和本轮修复前基线，完整制品仍保存在其独立目录。
不据此宣称历史全算子差异已消失。本次修复按独立范围交付，不包含并行模块改动。

<a id="orin-kudacc-hd64-sequential"></a>

### 8.139 Orin Nano：HD64 顺序归约交付数据（2026-12-20）

将现有五项顺序归约展开用于 `HD == 64`，每组先加载 15 个共享标量，再按原顺序累加，
改善加载重叠和循环开销，不改变浮点累加顺序。以下为相对修复基线 `a865df...` 的最终验证数据。

| 模型，每侧四轮 | 基线 tok/s | 顺序展开 tok/s | 变化 |
|---|---:|---:|---:|
| Llama | 96.164 | 96.681 | +0.537% |
| Qwen | 29.685 | 29.689 | +0.014% |
| Gemma | 21.520 | 21.518 | -0.012% |

独立 GPU 队列剖面中，每侧两轮、每轮 16160 次 HD64 调用，累计耗时均值
724.289→690.513 ms（-4.663%），最小耗时 15.360→13.312 µs。GPR 保持 96，
text 为 13248 B；原始 nvcc 为 72 GPR，驻留与发射几何不同，不能只按静态指令数比较效率。

9728 组顺序访问映射、9/3/9 项 GPU 对拍及三模型六轮对话通过，零失败、零跳过。
顺序展开镜像 MD5 为 `f3566ac31f51d94906d36d6b7849e250`；当前交付镜像在此基础上叠加
§8.140 的 Q4 优化，两节收益分别验证，不能直接相加。

### 8.140 Orin Nano：Q4 优化最终交付数据（2026-12-20）

**交付实现。** `t4_packed<32,1>` 的 SINGLE 路径每次预取两个共享 digit，复用临时量处理
下一组；BT 下标因式重排使活跃区间与 IMMA 后的 X/XS 地址分离。整数 MMA 和浮点累加顺序
不变，不增加访存或同步操作。Q4 保持 64 GPR、11584 B text、724 个指令槽。

**相对 `f3566ac...` 的最终性能。** Count、ctx2048、temp0、1000 token、ignore-eos、pipeline1；
每个实际镜像先预热 32 token，保留全部慢样本。吞吐按总 decode 毫秒计算，不使用 profiling；
GPU 队列剖面单独计量。

| 验证集 | 每侧轮数 | 基线 tok/s | 交付版 tok/s | 变化 |
|---|---:|---:|---:|---:|
| Llama，三个周期汇总 | 20 | 96.567 | 96.755 | +0.194% |
| Qwen，两个周期汇总 | 10 | 29.479 | 29.496 | +0.059% |
| Gemma，当前应用 | 2 | 21.492 | 21.517 | +0.117% |

汇总描述多个电源周期，不代表单周期测量。当前生产应用的 Llama 独立检查为
96.606→96.760 tok/s（+0.160%）。Qwen 汇总保留负样本；Qwen/Gemma 变化较小，
不宣称稳定性能改善。

| Q4 GPU 队列指标，每侧两轮 | 基线 | 交付版 | 原始 nvcc |
|---|---:|---:|---:|
| 每轮调用次数 | 24000 | 24000 | 24000 |
| 累计耗时均值，ms | 1604.933 | 1584.960 | 1510.777 |
| 最小耗时，µs | 37.888 | 36.864 | 34.816 |

Q4 累计耗时下降 **1.245%**，少 19.974 ms。同源 nvcc 的 IMMA 热循环为 185 槽、35 条 IMAD，
kudacc 为 194 槽、45 条 IMAD：残余差距仍涉及地址运算和依赖调度，不能归结为全核体积或
GPR 数。原始 nvcc 的 Llama 两轮参考为 99.068 tok/s，交付版尚未追平 nvcc。

**验证范围。** 135168 组 BT 地址映射逐项等价；实验程序 46 项、主仓程序 42 项真实 GPU
对拍全部零失败、零跳过，覆盖随机量化数据、非零 scale/min、subnormal、段边界、尾行、
零输入及多种线程块，并使用原始和同源 nvcc 独立参照。三模型十五次完整生成的正文 SHA-256
及装载 text/FNV 指纹全部通过；各六轮、两 pass 的 72 帧完整回复逐条哈希一致。
已有数值差异声明保持不变，不宣称历史全部算子逐位一致。

**最终产物。** `projects/kuda/cubin/ops.orin.cubin` 为 **1643632 B、88 核**，MD5
`adc986f1a5cef82e8949ea295f206e31`。当前源码及生成的 NV/QC 三列台账严格重编逐字节复现，
满足 15 条语义规则。相对 §8.139 镜像只改变 `q4k_gemvr`，其余 87 核 text 不变；原始
`ops.cubin` / `ops.fatbin` 保持不变。交付仅包含 HD64 与 Q4 源码优化、对应数值测试和
重编镜像，不包含实验性 NV 编译器改动或诊断代码。

### 8.141 Orin Nano：硬件 profile 与 nvcc 四轮对照（2026-12-20）

**硬件模型。** `kudacc --target orin.nano --hardware-profile` 查询 GA10B/sm_87 的资源、时序和
调度策略，身份与 `--caps` 的 GLSL/语义能力分开。模型用于共享内存门控、GPR 声明与分配、
循环展开、IMMA 加载分组、加载优先级及全局/共享访存调度窗口。8 槽 LSU 地址保护、
4 槽谓词保护和 13-cycle 宽地址高半等待保持不变；未确认的硬件容量不用于放宽门控。
能力声明、SASS、控制流、SSBO 和 IMMA 回归通过，默认全库重编与 §8.140 交付镜像逐字节一致。

**最终对照数据。** 同一生产应用，每模型两侧各四轮交错；每个镜像等量预热 32 token，
Count、ctx2048、temp0、1000 token、ignore-eos、pipeline1，不启用 profiling，保留全部慢样本。
吞吐由总 decode 毫秒计算，预填充列为四轮均值。

| 模型 | nvcc tok/s | kudacc profile tok/s | kudacc 相对差异 | 预填充 nvcc / kudacc，ms |
|---|---:|---:|---:|---:|
| Llama | 99.115 | 96.529 | -2.609% | 64.25 / 76.00 |
| Qwen | 29.532 | 29.688 | +0.527% | 194.50 / 203.00 |
| Gemma E4B | 21.473 | 21.510 | +0.172% | 313.25 / 352.00 |

24 次完整生成的正文 SHA-256 与实际装载 text/FNV 指纹全部通过。Llama 仍未追平 nvcc；
Qwen/Gemma 在本轮解码略快，不能据单个电源周期宣称稳定领先；三模型平均预填充均较慢。
profile 默认产物不变，因此本轮差异是现有交付版本与 nvcc 的对照，不是 profile 新增收益。
未保留任何未生效的调参或诊断代码。

kudacc 镜像：`adc986f1a5cef82e8949ea295f206e31`（88 核）；原始 nvcc 镜像：
`ffc6b9c37789da24a61d3c3c8fed6f7b`（92 核）；同一应用 MD5：
`1aa8bcf24520c28ac173d425d01d189b`。

<a id="orin-kllm-delivery"></a>
### 8.142 Orin Nano：kllm 默认构建与融合解码交付（2026-12-23）

**默认构建与产物。** `kllm` 已登记进 `projects/Makefile` 的 `DIRS`，
`make -C hardwares/nvidia/orin.nano/system projs`（默认全项目，含 kllm）会构建并安装
`rootfs/bin/kllm` 与 `rootfs/models/kllm_ops.cubin`；`... projs kllm` 只编 kllm；
直接构建等价命令为 `make -C projects/kllm HW=orin.nano ARCH=aarch64`。cubin 由
`sh projects/kllm/scripts/build_cubins.sh` 离线生成（nvcc sm_87）。不支持的非 KUDA HW
目标在其 Makefile 中跳过，不阻断默认全项目构建。

| 产物 | 字节数 | 入口数 | MD5 |
|---|---:|---:|---|
| `rootfs/bin/kllm`（安装到 `/bin/kllm`） | 1023952 | — | `cdd8b1cfd09b31c15c5e8dba1229cca3` |
| `rootfs/models/kllm_ops.cubin` | 2195168 | 95 | `8446feb8b7c7e49d81a3dc64c36608db` |

**测量口径。** Orin Nano（GA10B，8 SM），NVMe 模型
`/nvme/models/{llama,qwen,gemma-4-E4B-it-Q4_K_M}.gguf`，命令：
`kllm <model> --raw -p Count -n 64 --temp 0 --ignore-eos --quiet --cubin /models/kllm_ops.cubin`。
解码速率按 `64 / decode_ms` 计算，有效权重带宽按设备实际驻留权重字节数除以解码耗时计算。

| 模型 | 设备权重 / 张量 | 加载 | 预填充 | 解码 | 有效带宽 |
| --- | --- | ---: | ---: | ---: | ---: |
| **Llama-3.2-1B Q4_K_M** | 0.745 GiB / 146 | 4.6 s | 2 tok 36.0 ms（55.5 tok/s） | 64 tok 649 ms（**98.6 tok/s**，10.14 ms/tok） | 78.9 GB/s |
| **Qwen3-4B Q4_K_M** | 2.320 GiB / 398 | 9.3 s | 1 tok 54.2 ms（18.5 tok/s） | 64 tok 1928 ms（**33.2 tok/s**，30.12 ms/tok） | 82.7 GB/s |
| **Gemma-4-E4B Q4_K_M** | 2.784 GiB / 622 | 11.2 s | 2 tok 103.9 ms（19.2 tok/s） | 64 tok 2342 ms（**27.3 tok/s**，36.60 ms/tok） | 81.7 GB/s |

GA10B 理论 HBM roofline 为 102.4 GB/s（单大 GEMV 实测上限约 97 GB/s）；三个模型达到理论值的
77–81%，剩余差距在小矩阵 QKV 建表、非权重 attention/norm 与逐次 launch 开销。同机交错 A/B
相对上一版 kllm 的 64 token 解码为：Llama 654.0 -> 649.6 ms、Qwen 1928.7 -> 1927.9 ms、
Gemma 2386.3 -> 2341.3 ms；收益来自融合 `qkv_an`/`ffn_an` 的 384 线程/16 block 几何、
混合 Q4/Q6 `q4q6k_gemv3r` 的 `__launch_bounds__(256,3)`，以及 Gemma 融合 post-attention/
post-FFN RMSNorm 的 `gemma_ffn_an_2560`/`gemma_ple_gate_2560`。三模型 raw `Count`
贪心输出均与旧 kllm 基线逐 token 一致（Llama `ing the number of times a word appears...`，
Qwen ` the number of ways to select 3 distinct numbers...`，Gemma `CountCount...`）。

**交付的解码路径。** Orin 稠密路径已融合：residual add + RMSNorm + packed QKV（含 RoPE）为一次
launch，gate/up + 激活 + residual norm 为一次 launch，per-head Q/K/V norm + RoPE 为一次 launch
（`rms_rope_qk`/`rms_rope_qkv`）；head_dim ≤128 选择 `attention_decode_gqa3` / `gqa3_hd64`，
Gemma head_dim 256/512 使用 block-per-head `attention_decode_gqa`；设备端 `argmax_f32`；packed
`q4k_gemvr`/`q6k_gemvr` 使用 SM 均衡 block 几何；packed `qkv_an`/`ffn_an`（Gemma 用负 eps 选择
GELU）。Gemma 另用 `gemma_ffn_an_2560` 融合 post-attention RMSNorm + GELU FFN、
`gemma_ple_gate_2560` 融合 post-FFN RMSNorm + PLE GELU 门控、原生 BF16 GEMV 计算
`per_layer_model_proj`，并以设备并行 Q5_K PLE 行反量化（`kllm_q5k_row_fast`）加主机行缓存。
详细布局与实测数据维护在
`projects/kllm/README.md`。

### 8.143 Orin Nano：USB2 大容量存储吞吐优化（2026-12-23）

范围：`usbhostd` bulk-only transport 路径与 `sdfsd` USB rootfs 路径；载板 USB2 hub（root
port 6，high-speed 480 Mbit/s），通用 USB2 U 盘 `346d:5678`（7.5 GiB）。USB2 high-speed bulk
接口上限约 53 MiB/s，而该 U 盘实测数据阶段上限约为读 17 MiB/s、写 7.7 MiB/s。

**交付改动。**
- xHCI bulk 使用 64KB、64KB 对齐 DMA 槽位，并在 Orin BSP 增加 cached-DMA 直连传输：
  提交 OUT 前用 `sys_cache_op` clean，IN 完成后 invalidate，去掉了 uncached bounce 拷贝；
  AArch64 `memcpy` 增加任意对齐的 128-bit NEON 快速路径，消除 IPC/shm 字节循环拷贝。
- 一次 IPC 请求内使用设备安全分片：READ10 最大 256KB（512 扇区），WRITE10 32KB（64 扇区；
  该桥接芯片在 64KB WRITE10 下会卡死）。`usbhostd` 将 4 个 READ10 / 16 个 WRITE10 合成一次
  `USBMSC_CMD_READ/WRITE` 请求或应答，并通过 `USBMSC_CMD_INFO` 上报
  `max_read=2048`、`max_write=1024` 扇区。`sdfsd` 将连续 ext3 块合并为大扇区区间，写失败时
  逐级减半分片，不再逐 512B 扇区下发命令；未上报可选 INFO 字段的旧后端保持 8 扇区与 bounce
  兼容路径。

| 测量（16MiB，同机，USB ext3 rootfs 挂载到 `/mnt`） | 基线：8 扇区读 / 512B 逐扇区写 | 优化后 |
| --- | ---: | ---: |
| `filebench /mnt/usb_bench.tmp 16 1024 wr` 写 | 0.1 MiB/s（135.7 s） | **7.7 MiB/s**（2.09 s） |
| `filebench ...` 读 | 4.9 MiB/s（3.28 s） | **15.1 MiB/s**（1.06 s） |
| 校验 | MATCHES | **MATCHES（0 bad bytes）** |
| 原始 MSC 读（16MiB，1MB IPC / 256KB READ10） | — | **15.7 MiB/s**（服务侧 17.2 MiB/s） |
| 原始 MSC 写 + 回读（16MiB，512KB IPC / 32KB WRITE10） | — | **7.14 / 14.7 MiB/s，PASS** |

优化后 close（flush+commit）耗时 2.1–3.4 ms，USB 错误计数为 0。xHCI 等待阶段（主机等待设备）
吞吐约为读 17.3 MiB/s、写 7.7 MiB/s，交付的文件路径达到实测设备/传输上限的约 87%（读）和
91%（写）；剩余差距来自固定 CBW/CSW 等待与 `vfsd`/`sdfsd`/IPC 拷贝链。相对基线文件级读提升
3.1 倍、写提升约 65 倍。

### 8.144 Orin Nano：USB 大容量存储 I/O 期间的 HID/鼠标延迟（2026-12-23）

MSC 读写一次批量请求期间，`usbhostd` 曾整段持有共享 `usb_lock`（最高 1MB 读 / 512KB
写，在该介质上约 65–70ms），阻塞 `usb_step`、HID 端点排空/重挂与消费者读取；xHCI 还把
中断 IN 间隔底限钳在 8ms。

- Orin xHCI 将中断 IN 间隔底限从 8ms 降到 2ms（`INT_IN_MIN_EXP 4`），匹配 2ms 鼠标。
- 直连 DMA bulk 读拆成 16KB TD（写保持单 32KB TD，因为该桥接芯片会拒绝被拆分的
  WRITE10 数据阶段），每个 TD 后调用让行钩子。
- `usbhostd` 注册该钩子：先排空/重挂 HID 端点并唤醒消费者（`bsp_usb_poll` +
  `usb_poll_inputs`），再释放 `usb_lock`、执行 `SYS_YIELD` 并重新加锁。读期间持锁时间
  被限制到约 1ms、写期间约 4ms（原为 65–70ms），存储 I/O 继续期间 HID 报告可被及时
  重挂与分发，消费者读回调也可运行。

新建文件 16MiB `filebench` 吞吐保持不变（读 14.9 MiB/s 对 15.1，写 7.6 MiB/s 对 7.7，
`verify MATCHES`）；原始 MSC 写/回读仍为 7.08/14.35 MiB/s，`PASS` 且 USB 错误数为 0。

### 8.145 Orin Nano：xwin 默认 xterm 自动运行 Llama-3.2-1B Q4 benchmark（2026-12-24）

目标：USB rootfs 启动进入 xwin 后，默认在 xterm 中运行 Llama-3.2-1B Q4 的 `llm --bench`，结束后保留窗口和交互 shell。

**落盘改动**

- `system/xwin/apps/xterm/xterm.cc`：支持可选 `argv[1]`，存在时执行 `/bin/shell <脚本>`，无参数时保持原有交互 shell。
- `hardwares/nvidia/orin.nano/system/etc/xwin/x/llm_bench.rd`：
  ```sh
  export LLM_PB=8
  /bin/llm --bench /models/llama.gguf --cubin /models/ops.cubin --ctx 2048 --pp 128 --tg 16
  /bin/shell
  ```
- `hardwares/nvidia/orin.nano/system/etc/xwin/init.rd`：在 `xserverd`/`xsession` 之后追加
  ```sh
  @/bin/bgrun /apps/xterm/xterm /etc/x/llm_bench.rd
  ```
  该行放在 root 的 `/etc/init.rd`，不要放进 misa 的 `/etc/x/xinit.rd`。
- rootfs 需包含 `/bin/llm`、`/models/ops.cubin`、`/fs/nvidia/ga10b` 与 `/models/llama.gguf`
  （Llama-3.2-1B-Instruct Q4，770MiB / 807,694,368 B）。512MB rootfs 放不下模型，需用 2GB
  ext3 rootfs 镜像（或更大）并将模型拷入 `/models/llama.gguf`。

**步骤**

1. 正常执行 `make -C hardwares/nvidia/orin.nano/system x HW=orin.nano ARCH=aarch64` 构建 xwin 与 llm。
2. 生成至少 2GB 的 rootfs 镜像（`ROOTFS_MB=2048`），将 `llama.gguf` 放到镜像的 `/models/llama.gguf`；
   确认 initramfs 的 `/etc/kernel/kernel.conf` 为 `rootfs = usb`。
3. 将 `BOOTAA64.EFI`、`kernel.bin`、`initramfs.img` 写到 U 盘 ESP，将含模型的 rootfs 镜像写到
   rootfs 分区；`fsck.ext3 -fn` 校验通过后 sync。
4. 上电后串口应出现 `gpud: client pid ... opened (idx 1...)`、`ga10b: flush ... rc=0` 与
   `gpud: client pid ... released (idx 1)`，且没有 `client_mem ALLOC_PHY_CONTIG failed`；
   xterm 窗口显示 benchmark 输出并停在交互 shell。

**两个踩坑点**

- `llm` 以 `misa` 在 xterm 中运行时首次 GPU 显存分配会失败：
  `ga10b: client_mem ALLOC_PHY_CONTIG failed size=67108864`，随后 `gpud: client ... released`。
  `misa` 的 cnode 为空、没有 `CAP_DMA`，而 `ga10b_client_mem_alloc()` 走
  `SYS_ALLOC_PHY_CONTIG` 需要 `CAP_DMA`；因此 benchmark xterm 必须由 root profile 启动。
- 脚本模式 shell 退出会触发 `proc_terminate` 回收同父 xterm 的窗口子进程，表现为窗口闪退；
  在 `llm_bench.rd` 末尾补 `/bin/shell` 可在 benchmark 结束后保持窗口和结果可见。

### 8.146 Orin Nano：kllm 运行 Llama-3.2-1B Q4 下载、安装与自动测试（2026-12-24）

镜像已含 `/bin/kllm`、`/models/kllm_ops.cubin` 和支持脚本参数的 xterm，不含模型。

**下载模型**（`Llama-3.2-1B-Instruct-Q4_K_M.gguf`）：

```sh
curl -L --fail -o llama.gguf \
  https://huggingface.co/unsloth/Llama-3.2-1B-Instruct-GGUF/resolve/main/Llama-3.2-1B-Instruct-Q4_K_M.gguf
sha256sum llama.gguf  # 3f5a22426976ab26cfe84dba63c1d08391717abb1af893e10f1b2968d862dcc1
```

**安装到 U 盘 rootfs**（`/dev/sdX2` 为 16GB ext3 分区）：

```sh
sudo mount -t ext3 /dev/sdX2 /mnt
sudo install -m 0644 llama.gguf /mnt/models/llama.gguf
sudo sync && sudo umount /mnt
```

**手动测试**：进入桌面 xterm，以 root 运行（`misa` 无 `CAP_DMA`，用 `sudo`）：

```sh
sudo /bin/kllm /models/llama.gguf --raw -p Count -n 64 --temp 0 --ignore-eos --quiet --cubin /models/kllm_ops.cubin
```

预期可见 `uploaded 0.745 GiB in 146 tensors`、`prefill:`、`decode: 64 tokens ...`（约 98 tok/s），
串口无 `ALLOC_PHY_CONTIG failed`。

**自动启动**：在 U 盘 rootfs 写入 `/etc/x/kllm_bench.rd`：

```sh
/bin/kllm /models/llama.gguf --raw -p Count -n 64 --temp 0 --ignore-eos --quiet --cubin /models/kllm_ops.cubin
/bin/shell
```

在 root 的 `/etc/init.rd` 的 xsession 行后追加：

```sh
@/bin/bgrun /apps/xterm/xterm /etc/x/kllm_bench.rd
```

`/bin/shell` 用于 benchmark 结束后保持 xterm 窗口；`sync` 后重启即可。

## 9. 问题排查

### 9.1 构建

- **路径写成 `machines/nvidia/orin.nano` 报不存在**：当前树是 `hardwares/nvidia/orin.nano`
  （README / `autoboot.py:87` / `docs/*.md` 都是旧路径）。
- **以为编出了 `kernel_up.bin`**：两个分支都只写 `kernel.bin`；UP 测完要立刻 cp。
- **改了 CFLAGS 但没重编**（如 `WATCHDOG=1`）：dep 不跟踪 CFLAGS，删 `bsp/aarch64/orin.nano*` 强制。
- **`final` 把自己刚编的产物搬走**：`system/build_aarch64/orin.nano/rootfs` 会被拷进
  `FINAL_DIR` 后删除；打包前按 size/mtime 确认 `FINAL_DIR/bin` 里是自己的件。
- **跨机器 `.o` 污染**：`system/basic/**/aarch64/*.o` 不是 per-HW，别的机器构建会覆盖
  （曾导致 init.o 缺 `rootfs=self` 逻辑、启动挂在 `init: /sbin/sdfsd [ok]` 之后）。
  判据：看 `.d` 里的 `build_aarch64/<HW>/include`，并在打包前 `strings` staged 的 `sbin/init`。
- **`autoboot.py` 不能用于本流程**：它依赖网络调试服务，且 `Rig.machine` 指向已不存在的
  `machines/...`。
- **cubin 报 `invalid cubin image` / 核找不到**：核数上限 `KUDA_MAX_KERNELS 128` /
  `KUBIN_MAX_KERNELS 128`；入口必须写在 GPU 分支的 `extern "C" {` 内部，否则符号被 C++ 修饰。
  SASS 分析必须核对该轮制品 MD5；§8.137 已同步更新仓库 `ops.cubin`/`ops.orin.cubin`，
  历史目录与旧 `ops.kfatbin` 不能当作当前基线。
- **`KUDACC_TENSOR=0` 并不能关掉 tensor**：`driver.c` 判的是 `getenv("KUDACC_TENSOR")` 是否**存在**，
  不是取值，所以设成 `0` 仍走 IMMA lowering。要构建 portable 或 divshfl 配置必须**unset**
  （`env -u KUDACC_TENSOR`）。传 `=0` 会得到 tensor 的核集合去对非 tensor 的账本，门禁报出误导性的
  `shuffle in divergent flow` / `not registered in ...kernels`——看起来完全像 codegen 回归，其实只是
  调用方式错了。（`KUDACC_DIV_SHFL` **是**按值判的，`e[0]=='1'`。）
- **zsh 不对未加引号的 `$VAR` 做分词**：配置循环里的 `set -- $cfg` 会把整串赋给 `$1`，于是每轮都在
  静默测同一个配置。要显式传 env 字符串，或用 `${spec%%:*}` 切分。

### 9.2 SD / 启动

- **`[uefi] FATAL: KERNEL.BIN not found`**：本地候选只有 `\orin\KERNEL.BIN` / `\KERNEL.BIN` /
  `\EFI\BOOT\KERNEL.BIN`（ramfs 同构，先试 `.LZ4`）；FAT 大小写不敏感，但建议统一大写。
- **起来了但不会 switchroot**：检查 staged `system/build_aarch64/etc/kernel/kernel.conf` 是否
  外部策略（`rootfs = sd`、`usb` 或 `auto`，不是 `self`）、是否误用 `SELF_ROOT=1`、rootfs 是否有
  `/etc/init.rd` 和 `/boot /dev /tmp` 等空挂载目录；USB rootfs 还要确认 `usbhostd` 枚举到
  MSC 且 `sdfsd -u` 成功（见 9.5）。
- **`sdprobe` 有输出但 rootfs 挂不上**：看 `init:` 行；`sdfsd` 的 SD 分支失败时**不打诊断**直接
  `return -1`（与 Q8B 同源）。`bsp_sdmmc.c` 注释自述 hardware-unverified，25MHz / 无 UHS。
- **BPMP 相关**：`pcied` / `i2cd` / `gpiod` 在 boot RAMFS profile 里是**注释掉的**——BPMP HSP
  doorbell（`0x03c50300`）访问会触发 RAS bus error / 核掉电，未时钟使能的 I2C/GPIO 寄存器访问会
  SError → EL3 crash。`net`（RTL8168 on PCIe C8）、`fand`、`usbhostd` 是开着的。
- **GPT 卡会劫持 rootfs**：GPT 取第一个类型 GUID 命中 rootfs 的分区；用本文的 MBR 布局最稳。

### 9.3 串口 / 登录

- **登录提示符反复刷屏、输入无回显**：多半是持久化 profile 里起了第二个 `uartd`/`sessiond`/
  `session`（与 RAMFS 阶段的抢同一个 `/dev/tty0`）；串口控制台只应由一处提供。
- **长命令被静默截断**（板端只报 `not found`）：确认串口链路能完整回显后再发送长命令。
- **板端 shell 没有 `unset`**；`export X=` 空串会让 `atoi("")=0` 静默改错配置。
- **前台串口命令卡死后必须复位再干净执行**：一条命令在前台跑挂（GPU launch 不 retire、
  模型加载 hang、或命令被截断后 shell 停在半行）之后，控制台与 GPU 单实例都留在脏状态——
  残留输入会和新命令拼接，`gpud` 的会话/显存也可能没释放。此时**不要接着敲下一条命令重试**，
  先复位板子，重挂存储，确认回显完整后再重跑那条命令。判据：复位前 `gpud: client pid N
  released` 没出现，就说明上一轮没退干净。
- **串口日志轮转/截断后按字节偏移等待的脚本会空转**：缓存的偏移大于当前日志长度时，
  增量读取永远返回空，**看起来像板子卡死，其实板子在 login 提示符上好好的**。按日志轮转
  重置偏移，并确认直接发送命令仍能拿到回显。
- **GPU 故障后短复位可能不足**：核触发 MMU 故障后上下文被销毁，之后**所有**客户端都
  `launch/sync rc=709 (CONTEXT_IS_DESTROYED)`，连 nvcc 产物和 llm 也一样——用 nvcc cubin
  对照同样失败即可排除编译产物。短复位后系统能起来、模块能装载，但 GPU 仍不工作；需要
  足够长的断电/长复位周期，并重新挂载存储。
- **复位后板子可能停在 UEFI Shell 而不是引导 EwokOS**：串口出现 `Shell>` 提示符、
  日志不再增长。在 Shell 里发送一条 `exit` 可继续引导。自动化脚本应在等待循环里检测
  `Shell>` 并自动发送 `exit`，不要盲目再复位。
- **串口长命令会丢前缀**：紧接上一条命令发送长命令时前缀可能被截掉。发送前先确认出现
  shell 提示符并等待上一条命令结束；异步发送接口返回时板子可能尚未跑完，脚本必须重新
  读取日志，否则会拿到上一轮的陈旧结果。
- **覆盖暂存产物后 `kuModuleLoad` 报 `invalid cubin image`（rc=200），但宿主校验全绿**：
  板端 NFS 客户端缓存的是**上一版文件的尺寸**。实测 `DBG imgsize=0 hint=627248`，而新文件
  是 628400 字节——`cubin_image_size()` 按 ELF 段 extent 校验，发现 extent 超出 probe 尺寸就
  返回 0，于是报 INVALID_IMAGE。`md5sum` 能读全并对上，**不能**用来排除这个问题（它和
  `kuModuleLoad` 的 `fseek/ftell` 走的取值路径不同）。处置：覆盖产物后**重挂 `/mnt`**
  （`/bin/ipcserv /drivers/nfsfsd /mnt <host-ip>:/`）再加载。定位手段：在
  `libs/kuda/src/image.c` 的每个 INVALID_IMAGE 分支打印 `size_hint`/`cubin_parse` rc/`nkernels`，
  一次就能分清是尺寸、解析还是核数上限。注意宿主 `verify_multi` 只调 `cubin_parse`，
  从不调 `cubin_image_size`，所以它全绿也覆盖不到这条路径。


**登录时密码输入偶尔不送达**：`login:` 发用户名成功、板端回 `password:` 之后，第二条
密码 RPC 可能不送达，日志停在 `password:` 不动。此时补发一次密码即可登录成功；迟到的那条
会被 shell 当命令执行并回 `'root' not found!`，无害。判据是看 `password:` 之后是否还有
新行，不要复位重来。

### 9.4 模型 / 性能
- **新 cubin / 二进制在板上 `not found`，主机 `ls` 却有**：NFS 目录缓存陈旧 → 在同一挂载点重跑
  `/bin/ipcserv /drivers/nfsfsd /mnt/nfs …` 再 `ls -l` 确认；仍不行就把变体覆盖到**板端已成功
  加载过的文件名**上（对 cubin 有效；对可执行文件可能读到新旧混合的损坏件 → 复位板子最可靠）。
- **`device alloc failed`**：两种不同故障——① Gemma（4.64GiB）同启动二次加载失败 → **每个场景
  单独复位**；② 长跑（上百次 run）后显存碎片化，两臂同时超时（含此前稳定的 BASE）→ 复位一次即可，
  判据是日志里那行 `device alloc failed` 的张量名与字节数。
- **同启动第 3 次模型加载撞 215MB 分配失败**：平台限制，Llama 四场景要拆两次启动。
- **两臂数字逐位相同**：去重失效（用 `tail -c` 字符偏移会随日志增长变）→ 用块内 `prompt tok`
  行的时间戳作键，并只接受**晚于本轮发送时刻**的块。
- **`profile (` 行没有时间戳**：按时间戳前缀匹配会永远失配 → 先直接 grep 原始 serial-cache 里的
  `profile (` 与 `prompt tok`，别只信 driver 的结论。
- **热换 `gpud`**：`bgrun ipcserv /mnt/nfs/<新>` 会失败；改成 `cp` 到 `/tmp`（ramfs 可写）再
  `killall gpud` + `bgrun /tmp/gpudnew /dev/gpu`。NFS export 是**只读**的，别往上面备份。

### 9.5 USB host

- **出现两条 `bsp_usb: init ready`，`ps` 里有两个 `usbhostd`**：switchroot 之后 `init` 又起了一个
  host。boot profile（`system/etc/init.ramfs.rd`）已经起过第一个，switchroot 只是把它 **remount**
  进持久根；但 `select_rootfs()` 的 `rootfs = sd` 分支从不设置 `usb_host`，于是 `init.c` 又调了一次
  `start_usb_host()`。第二个进程跑 `bsp_usb_init()`，会把第一个正在用的 xHCI 控制器复位——这就是
  本板 USB 坏掉的原因。现在 `start_usb_host()` 在 `/dev/usb0` 已有属主时直接返回，并打印
  `init: usb host already running`。只有 Orin 会在 boot profile 里起 host，其他平台行为不变。
- **`root port=6 reset` / `xhci attach failed` 刷屏，且每 ~10 秒一条 `xhci up root ports=8`**：
  未走线/未上电的端口（例如 bring-up 早期 port 6 只报 CCS=1、PED=0 的假连接）会让扫描不断
  reset + attach，每次失败又升级到 `bsp_usb_reinit()`，把本来能用的设备一起清掉。现在端口被隔离
  期间 `bsp_usb_root_port_connected()` 返回 `false`（扫描看的是它，不是变化位掩码），
  没走线的端口一次探测失败就重新隔离，退避从 30 秒翻倍到 10 分钟。注意：正常上电后板上
  hub 所在的 USB2 根口应看到 `bsp_usb: attached ...` 与 hub 枚举，不应把它当成永远无设备。
- **启动后该看到什么**：`ps` 里只有一个 `usbhostd`；switchroot 之后日志有
  `init: usb host already running`；插入设备能正常枚举，之后不再出现 `xhci up root ports=` 重新
  初始化。
- **USB rootfs 介质要求**：介质需能在 USB2 根口路径上稳定枚举；若设备在 hub 端口复位后
  掉线（`Address Device` 报 `code=4`），改用其他 USB2 介质。
- **SD rootfs 启动后 U 盘自动挂载**：boot profile 里 `usbhostd` 带 `--no-msc-mount`；
  `init.c` 在非 USB root switchroot 后发 `USBMSC_CMD_AUTOMOUNT=1`，`bsp_usb_set_msc_auto_mount()`
  会置 `_msc_mount_pending` 并在 `bsp_usb_poll()` 里拉 `usbfat32fsd`，SD 启动仍可自动挂载 U 盘。

### 9.6 卡容量、ESP 与 bootfs 挂载

- **32GB 卡报 `card ready SDHC/SDXC, 16 MB`**：CSD 解析把响应字序搞错了。SDHCI 把 136 位 R2 响应
  右对齐放进 RESPONSE0..3，8 位头把 CSD 整体压低了一个字节——CSD 第 N 个字是
  `(resp[N] << 8) | (resp[N-1] >> 24)`。修正后 `sdprobe` 报 `61074432 sectors (29821 MB)`，与最后
  一个分区的末端完全一致。此前只是**上报容量**错，寻址一直用块地址，挂载并不依赖它。
- **在板端挂 ESP**：`sdfat32fsd` 只认 `0x0B`/`0x0C` 分区类型，而 EFI 系统分区是 `0xEF`——它会
  静默退化成"无分区表"再去解析扇区 0 而失败。传入分区号即可（`sdfat32fsd /mnt/esp 0`），显式
  指定分区号时不再检查类型。
- **`/boot/fs/kuda/ops.cubin` 不存在、llm 回落到 `EwokOS KUDA sim (CPU)`**：switchroot 会把引导
  镜像 remount 到 `/boot`，所以**rootfs 里必须有 `/boot` 目录**。构建产物不会创建它——刷卡时补
  `mkdir -p /mnt/system/boot`（或在运行中的系统里 `mkdir /boot` 后重启）。
- **给了合法 `--cubin` 仍然是 `llm: device 0: EwokOS KUDA sim (CPU)`**：`ga10b_probe()` 用目录
  `/fs/nvidia/ga10b`（GA10B 固件集，`GPU_FW_DIR`，放在仓库外）作为 GPU 后端的开关。`../efi` 只把它
  打进引导镜像，持久 rootfs 也必须有，否则 `kuInit()` 找不到 GPU 会静默回落到 CPU 后端。现在系统
  构建会把 `/fs/nvidia/ga10b` 与 `/models/ops.cubin` 一起装进 rootfs；到位后日志是
  `llm: device 0: Orin Nano (GA10B)`，随后是 `ga10b: kernel …` 枚举与 `gpud: client … opened`。

---

## 显示热插拔（HPD，Orin Nano DP / Orin NX HDMI）

`fbdisplayd` 在两平台统一接管 DCE 显示（loader 不再对 NX 复用 UEFI 扫描输出），drain 线程每秒
轮询 `SYSTEM_GET_CONNECT_STATE`：拔掉时关闭 head，重插时重读 EDID/DPCD 并重做 modeset。
NX（HDMI/TMDS_A，displayId 0x200）走 `GET_EDID_V2` 读 EDID，在 head shutdown 前
`SET_HDMI_ENABLE`，SOR 协议设 `SINGLE_TMDS_A (0x101)`，窗口 flip 后经 `SET_OD_PACKET` 发送
AVI InfoFrame（实测 3840x2160@297MHz / VIC 95）；Nano（DP_A，displayId 0x100）沿用原 DP 链路
训练与 modeset 路径。NX 已板级验证亮屏、拔插恢复与多次拔插；Nano 复用同一框架但暂无硬件实测。
详见 `hardwares/nvidia/orin.nano/docs/display-hotplug.md`。


---

## 参考

- `hardwares/nvidia/orin.nano/README.md`（构建/部署/预期串口/看门狗）
- `hardwares/nvidia/orin.nano/docs/`：`ga10b-3d-handover.md`、`nvcompiler-handover.md`、
  `vic-2d-handover.md`、`display-4k-handover.md`、`gpu-accel-research.md`、`ga10bd-audit/`
- `projects/kuda/scripts/build_cubins.sh`、`projects/kuda/scripts/ops_all.cu`
- `docs/wiki/27-gpu.md`、`docs/wiki/28-kuda.md`（及 `.zh.md`）
