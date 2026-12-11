# Orin Nano 手把手：构建、SD 卡、启动测试与 LLM 跑分

> 语言: [English](orin-nano-step-by-step.md) | **中文**

板：Jetson Orin Nano（6×Cortex-A78AE，GA10B / sm_87 / 8 SM），EwokOS。
流程：**构建 → 启用 SD rootfs → 制作 SD 卡 → 上板启动 → 跑 LLM → 对照预期结果**。
坑与诊断集中在第 9 章，主流程只写该做什么。

- 机器目录是 `hardwares/nvidia/orin.nano`。**README、`autoboot.py` 与 `docs/*.md` 里写的
  `machines/nvidia/orin.nano` 在当前树里不存在**（子模块已改名），照抄会报路径错误。
- 与 Q8B 那份的关键差别：Orin 的 GPU 核是 **nvcc 离线编的 cubin**（没有板上着色器编译器），
  GPU 由常驻 **`gpud`** 独占；并且**当前树默认不启用 SD rootfs**，见第 3 章。
  自研编译器 kudacc（wiki 31 章）已经启动、目标是去掉 nvcc 依赖，验证仍在进行中
  （设备数值对拍未完成），所以本文仍用 nvcc 编译。
- 本文按"先把 SD rootfs 启用起来再刷卡"的顺序写。**凡是当前树里没有上板验证过的步骤都标了
  【待验证】**；已验证的部分在第 8 章逐项列出。

---

## 1. 前置条件

| 项 | 要求 |
|---|---|
| 交叉工具链 | `brew install --cask gcc-aarch64-embedded`（提供 `aarch64-none-elf-*`）；`system/platform/aarch64/make.rule` 把 `AR/AS/CC/CXX/LD_BIN` 写死成这个前缀 |
| 主机工具 | `python3`（`mkpefi.py` / `mklz4.py`）、`clang`/`clang++`（机器 `make.inc` 里 `PGL_G3D=yes` + `PGL_G3D_FRONTEND=yes`） |
| cubin 构建环境 | **x86_64 Linux 主机上的 CUDA nvcc**（核是离线编的，不在板上编）：`$HOME/kuda-nvcc-full/nvidia/cu13/bin/nvcc` + `LD_LIBRARY_PATH=$HOME/amd64-libs/usr/lib/x86_64-linux-gnu`；仓库脚本 `projects/kuda/scripts/build_cubins.sh`。自研替代 kudacc 已启动、验证仍在进行中（wiki 31 章） |
| GPU 固件 | `efi/Makefile` 的 `GPU_FW_DIR ?= /Users/tony/work/gpu-fw/ga10b` → 打进 initramfs 的 `/fs/nvidia/ga10b`。**这批 blob 不在 git 里**，缺了 initramfs 就没有 GPU 固件 |
| SD 卡 | microSD（板上是 **SDMMC1**）；容量要放得下 rootfs（+ 可选模型，三个模型合计 ~8.3GB） |
| 串口 | **J14 debug UART，115200 8N1**，login `root`/`root` |
| 模型 | `llama.gguf`(807MB) / `model.gguf`(Qwen3-4B, 2.5GB) / `g4.gguf`(Gemma4-E4B, 4.98GB)；走 NFS 或直接拷进 system 分区 |

---

## 2. 构建（都在机器目录内执行）

```bash
export PATH="$PATH:$HOME/toolchain/arm-gnu-toolchain-14.3.rel1-darwin-arm64-aarch64-none-elf/bin"
cd hardwares/nvidia/orin.nano

make -C kernel HW=orin.nano ARCH=aarch64     # -> kernel/kernel.bin（SMP，6 核）
make -C system x HW=orin.nano ARCH=aarch64   # 用户态；final 落到 system/build_aarch64/
make -C efi                                  # -> efi/{BOOTAA64.EFI,kernel.bin,initramfs.img(+.lz4)}
```

- `system` 目标：`all = basic + usb`，`x` 含桌面；`final` 把 `system/build_aarch64/orin.nano/rootfs`
  拷进 `system/build_aarch64`（`FINAL_DIR`）后**删除源目录**，`efi` 打包读的就是 `FINAL_DIR`。
- **UP/SMP 都只产出 `kernel.bin`**：`config.mk` 两个分支的 `KERNEL_VARIANT` 都是空，
  `make.rule` 的 objcopy 写死 `kernel.bin`；`kernel_up.bin` 只是磁盘上的陈旧手工件
  （`autoboot.py:127-129` 也记了这点）。要测 UP 就 `make -C kernel SMP=no` 之后**立刻**把
  `kernel/kernel.bin` 拷到 `efi/kernel.bin`。
- `make -C efi` 的 `kernel` 目标**只是 `cp -p ../kernel/kernel.bin kernel.bin`**，不编译内核。
- 改内核 CFLAGS（如 `WATCHDOG=1`）**不会触发重建**（dep 不跟踪 CFLAGS）→
  `rm -rf bsp/aarch64/orin.nano_up`（或对应目录）强制重编。
- **GPU 核镜像 ops.cubin**（用 nvcc 离线编译，见 1 章）：

```bash
export LD_LIBRARY_PATH=$HOME/amd64-libs/usr/lib/x86_64-linux-gnu
REPO=$HOME/work/ewokos/projects/kuda
$HOME/kuda-nvcc-full/nvidia/cu13/bin/nvcc -arch=sm_87 -cubin \
  -o $REPO/cubin/ops.cubin $REPO/scripts/ops_all.cu
```

  `ops_all.cu` 是给 nvcc 的聚合 TU（`nvcc -cubin` 只吃单文件）。核数上限
  `KUDA_MAX_KERNELS 64`（`projects/kuda/libs/kuda/src/internal.h:30`）与
  `KUBIN_MAX_KERNELS 64`（`cubin.h:21`），超了 `kuModuleLoad` 直接失败。
  `efi` 从 `projects/kuda/cubin` 把 cubin 打进 initramfs 的 `/fs/kuda`。
- **cubin 必须用当前 `ops_all.cu` 重编。** 旧镜像会静默丢掉多 x prefill 核
  （`q4k_gemvc8r` / `q4k_gemvc6r`），引擎 prefill 回落单列——24 token 散文场景实测 186 ms vs
  76 ms，而 decode 不受影响。用 `cuobjdump -res-usage` 验：64 个函数即 `KUDA_MAX_KERNELS`
  上限，且不能有 `_Z…` 修饰名。系统构建会把它装成 `/models/ops.cubin`。
- **llm**：`make -C projects/llm HW=orin.nano ARCH=aarch64`（头文件顺序 gguf → tok → engine → bin）。
  因为 `final` 会搬走并删掉 `rootfs`，**打包前先确认 `system/build_aarch64/bin/llm` 是自己那份**
  （按 size/mtime 认），别急着重编。
- **共享 `system/basic/**/aarch64/*.o` 不是 per-HW**：别的机器构建会覆盖（曾导致 init.o 被污染、
  启动卡在 `init: /sbin/sdfsd [ok]` 之后）。判据是看 `.d` 文件里的 `build_aarch64/<HW>/include`
  路径，并在打包前 `strings` 一下 staged 的 `sbin/init`。

---

## 3. 启用 SD rootfs（Orin 特有；当前树默认不做）

当前树有**三重锁定**，照默认构建出来的镜像不会 switchroot：

1. 机器源 `system/etc/basic/kernel/kernel.conf` 写着 `rootfs = self`，注释明说
   "no persistent-disk driver is packed yet, so switchroot never runs"；
2. `efi/Makefile:26` 的 `SELF_ROOT ?= 1` 会在打包时把 staged 的 kernel.conf **再改写回**
   `rootfs = self`（`:215-218` 的 sed + grep 校验）；
3. 镜像里**没有 `/etc/init.rd`**——`system/etc/` 只有 `basic/ gui/ xwin/ init.ramfs.rd`，
   而 boot RAMFS profile 的注释写着 "the image ships no /etc/init.rd"；switchroot 之后
   init 只跑 `/etc/init.rd`，没有它就没有持久化 profile。

要启用，按顺序做这四件事：

1. **改策略**：机器源 `system/etc/basic/kernel/kernel.conf` → `rootfs = auto`（或 `sd`）。
2. **别让打包改回去**：`make -C efi SELF_ROOT=0`（跳过 `:215-218` 那段 sed）。
3. **给 rootfs 一个持久化 profile**：在 `system/build_aarch64/etc/init.rd` 放一份，最小可用是
   串口控制台 + GPU 服务：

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

   【待验证】RAMFS 阶段已经起过的 `net`/`netd`/`fand`/`usbhostd`/`hid_*` 在 switchroot 之后是否
   还可用、还是必须在持久化 profile 里重起一遍，没有上板验证过。
4. **确认 SD 后端在镜像里**：`sbin/sdfsd` 已经在 `efi/Makefile` 的清单里（`:46` 预检、`:225-227`
   拷贝），SD 后端实现是 `system/libs/bsp/src/bsp_sd.c`（`bsp_sd_init()` / `bsp_sd_init_physical()`）
   + `bsp_sdmmc.c`（Tegra234 **SDMMC1**，标准 SDHCI + Tegra vendor 寄存器，polled PIO，
   25MHz、不做 UHS/1.8V tuning，注释写"足够跑 rootfs"，但**自述 hardware-unverified**）。
   上板前可以先用 boot RAMFS profile 里已经有的 `@/drivers/orin.nano/sdprobe`（一次性：跑 SD init
   序列并 dump sector 0，结果走 klog 打串口）确认控制器与卡能被认出来。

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

loader 的**本地**候选（`efi/main.c:786-810`）按顺序是：

- 内核：`\orin\KERNEL.BIN` → `\KERNEL.BIN` → `\EFI\BOOT\KERNEL.BIN`
- ramfs：`\orin\INITRAMFS.IMG` → `\INITRAMFS.IMG` → `\EFI\BOOT\INITRAMFS.IMG`
  （`.LZ4` 变体先试）

README 的部署段（`README.md:121-131`）也是这个布局，并注明"loader 也接受 `\KERNEL.BIN` /
`\EFI\BOOT\KERNEL.BIN`"。找不到就直接 `[uefi] FATAL: KERNEL.BIN not found`。

### 4.2 system 分区（p2）

```bash
sudo mkfs.ext3 -b 4096 -I 128 /dev/sda2
sudo mount /dev/sda2 /mnt/system
sudo cp -rf system/build_aarch64/* /mnt/system/

# 可选：离线模型
sudo mkdir -p /mnt/system/models
sudo cp $HOME/work/nfs-orin/{llama,model,g4}.gguf /mnt/system/models/
sync; sudo umount /dev/sda2
```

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
sudo grep -n '^rootfs' /mnt/img/etc/kernel/kernel.conf    # 必须是 auto（或 sd），不是 self
e2ls -l /mnt/img:/sbin | grep -E 'sdfsd|switchroot'      # SD 后端要在
e2ls -l /mnt/img:/drivers/orin.nano | grep -E 'gpud|sdprobe'
sudo umount /mnt/img
sudo head -3 /mnt/system/etc/init.rd                      # 持久化 profile 要在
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

init: rootfs selected=sd bootnet=0
switchroot: bootfs pid=12 /boot
[/dev/tty0] login:
```

### 5.2 判定

| 看到 | 结论 |
|---|---|
| `orin: gic boot-core=0 gicr=6/6` | GIC 亲和性完整；不满会打 `WARNING gicr affinity match incomplete`（MPIDR 表不匹配） |
| 每个从核都有 `orin: PSCI CPU_ON core N … ok` | SMP 正常；缺哪个就是那个核起不来 |
| `init: rootfs selected=sd bootnet=0` | SD rootfs 挂载成功（第 3 章没做对时这里会是 self / 没有这行） |
| `[/dev/tty0] login:` **只出现一次并等待输入** | 启动完成，串口输入可用 |
| `gpud: resident GA10B service at /dev/gpu (bring-up on first open)` | GPU 服务常驻就绪 |

当前树**默认**（不做第 3 章）的行为是：boot RAMFS profile 跑完 → init 走 self-root 路径落到
串口 rescue console，`uartd`/`sessiond`/`session` 只起一次，`root`/`root` 登录 J14 UART。

---

## 6. 跑 LLM

### 6.1 GPU 服务

`gpud` 是常驻的 GA10B 独占服务（`system/drivers/gpud/gpud.c`），由 profile 起：
`@/bin/ipcserv /drivers/orin.nano/gpud /dev/gpu`；开机空闲、**第一次 OPEN 才 bring-up**，
所有请求串行、单 VM / 单 compute channel / 同步 launch，每个客户端 4GB GPU VA 窗口。
日志：`gpud: client pid N opened (idx …)` / `released (idx …)` / `died, reclaiming session`。
`devcmd /dev/gpu` 支持 `stat`、`pipeline on|off`、`memclk on|off`、`prof on|off|reset|dump`。

### 6.2 模型来源

- **NFS**（`nfsfsd` 二进制已打进 initramfs，但**没有任何 profile 起它**，要手工起）：

  ```sh
  /bin/ipcserv /drivers/nfsfsd /mnt/nfs 192.168.8.1:/Users/tony/work/nfs-orin
  cd /mnt/nfs
  ```

- **卡上离线**：`/models/*.gguf`（第 4.2 步拷进去的）以及 `/models/ops.cubin`（系统构建安装）。

### 6.3 命令

```sh
export LLM_PB=8            # prefill 批大小，默认 8
export LLM_Q4F=2           # 只对 Gemma
/bin/llm --gen /mnt/nfs/llama.gguf --cubin /models/ops.cubin \
  --ctx 512 --ignore-eos --tokens 96 \
  --prompt "Explain in one paragraph why the sky appears blue during the day."
```

- cubin 由系统构建装进 rootfs 的 `/models/ops.cubin`（取自 `projects/kuda/cubin`）；
  引导镜像自己那份仍在 `/fs/kuda`。
- **板端 shell 没有 `unset`**，而且 `export X=`（空串）会让引擎 `atoi("")==0` → 静默把配置改错；
  每轮必须**显式**设成目标值。
- 其它旋钮：`LLM_MX`（0=强制回落单列）、`LLM_MXCHECK=1`（板上核自检）、
  `KUDA_GEMV_WARPS`（上限已放宽到 2048，实测 2048 无益，默认 1024）。
- 交互模式：`/bin/llm /mnt/nfs/llama.gguf --cubin /models/ops.cubin --ctx 2048`
  （`ctx` 必须 ≥ prompt + `--tokens`，交互默认 `--tokens 512`）。
- 发长命令前（若走 Pico 串口桥）：`pico_gpio {"action":"set","tx_delay_us":20000}`，再用
  `echo READY_MARKER` 确认完整回显；**截断是静默的**，板端只会报 `not found`。

---

## 7. 预期结果

本板在批量多 x prefill GEMM 之后的实测，按每 token 归一。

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

| 项 | 状态 | 依据 |
|---|---|---|
| 构建链（kernel / system / efi / cubin / llm） | ✅ 已验证 | README 构建段 + `build_cubins.sh`；README 自述"Verified (build-only, no Orin hardware attached)"（`README.md:144-176`） |
| loader 本地路径候选 | ✅ 源码确认 | `efi/main.c:786-810`；README 部署段一致 |
| SD 后端存在且打进 initramfs | ✅ 源码确认 | `efi/Makefile:46,225`（`sbin/sdfsd`）、`bsp_sd.c` + `bsp_sdmmc.c` |
| SD 控制器能被认出 | ⏳ 待验证 | `sdprobe` 一行已在 boot RAMFS profile；`bsp_sdmmc.c` 自述 hardware-unverified |
| **SD rootfs 启用 + switchroot** | ⏳ **待验证** | 需按第 3 章改 4 处；当前树默认 `rootfs = self` 且无 `/etc/init.rd` |
| 持久化 profile（`/etc/init.rd`） | ⏳ 待验证 | 树里没有，需自备（第 3 章给了最小版） |
| GPU 服务与 cubin 跑通 | ✅ 历史上板验证 | `gpud` 日志与第 7 章的实测数据（PXE 时代） |
| SD 上的三模型速度 | ⏳ 未测 | 第 7 章数字来自 PXE/NFS 路径；SD 上未复测 |

备份与产物：重编前先整目录备份 `hardwares/nvidia/orin.nano/{kernel,system,efi}` 的构建输出；
GPU 固件在 `GPU_FW_DIR`（**不在 git**），cubin 在 `projects/kuda/cubin`（仓库里有已提交件，
但 A/B 基线要用 NFS 上那份 md5 `f6a201907aca312f483d957fac0ef981` 的 `ops104.cubin`）。

---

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
- **`autoboot.py` 不能用于本流程**：它是 PXE/MCP 驱动的（要求 board-pxe MCP 8899 + 板在 PXE），
  且 `Rig.machine` 指向已不存在的 `machines/...`。
- **cubin 报 `invalid cubin image` / 核找不到**：核数上限 `KUDA_MAX_KERNELS 64` /
  `KUBIN_MAX_KERNELS 64`；入口必须写在 GPU 分支的 `extern "C" {` 内部，否则符号被 C++ 修饰。
  SASS 分析要用 NFS 上那份基线 cubin，仓库 `projects/kuda/cubin/ops.cubin` 是旧件。

### 9.2 SD / 启动

- **`[uefi] FATAL: KERNEL.BIN not found`**：本地候选只有 `\orin\KERNEL.BIN` / `\KERNEL.BIN` /
  `\EFI\BOOT\KERNEL.BIN`（ramfs 同构，先试 `.LZ4`）；FAT 大小写不敏感，但建议统一大写。
- **起来了但不会 switchroot**：几乎一定是第 3 章那三重锁定之一——机器源 `rootfs = self`、
  `SELF_ROOT ?= 1` 打包时改写回 self、或 rootfs 里没有 `/etc/init.rd`。
- **`sdprobe` 有输出但 rootfs 挂不上**：看 `init:` 行；`sdfsd` 的 SD 分支失败时**不打诊断**直接
  `return -1`（与 Q8B 同源）。`bsp_sdmmc.c` 注释自述 hardware-unverified，25MHz / 无 UHS。
- **BPMP 相关**：`pcied` / `i2cd` / `gpiod` 在 boot RAMFS profile 里是**注释掉的**——BPMP HSP
  doorbell（`0x03c50300`）访问会触发 RAS bus error / 核掉电，未时钟使能的 I2C/GPIO 寄存器访问会
  SError → EL3 crash。`net`（RTL8168 on PCIe C8）、`fand`、`usbhostd` 是开着的。
- **GPT 卡会劫持 rootfs**：GPT 取第一个类型 GUID 命中 rootfs 的分区；用本文的 MBR 布局最稳。

### 9.3 串口 / 登录

- **登录提示符反复刷屏、输入无回显**：多半是持久化 profile 里起了第二个 `uartd`/`sessiond`/
  `session`（与 RAMFS 阶段的抢同一个 `/dev/tty0`）；串口控制台只应由一处提供。
- **长命令被静默截断**（板端只报 `not found`，轮询器白等到超时）：先
  `pico_gpio {"action":"set","tx_delay_us":20000}`，**每次复位后都要重设**（固件设置会回默认
  1000），再用 `echo READY_MARKER` 验证完整回显。
- **板端 shell 没有 `unset`**；`export X=` 空串会让 `atoi("")=0` 静默改错配置。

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
  root port 6 是没走线的 USB3 端口，没接东西也会锁存 CCS=1。扫描会一直 reset + attach 它，每次
  失败又升级到 `bsp_usb_reinit()`，把本来能用的设备一起清掉。现在端口被隔离期间
  `bsp_usb_root_port_connected()` 返回 `false`（扫描看的是它，不是变化位掩码），已证明没走线的
  端口一次探测失败就重新隔离，退避从 30 秒翻倍到 10 分钟。
- **实测端口 dump**（首次扫描时一次性打印）：

  | 端口 | portsc | ccs | ped |
  |---|---|---|---|
  | 1–5、7、8 | `000002a0` | 0 | 0 |
  | 6 | `000202e1` | 1 | 0 |

  只有 port 6 声称有连接，且它的 PORTSC 带 USB3 warm-reset 位，而 `bsp_xusb.c` 只给 USB2-1 pad
  上电——那条端口后面什么都没有。
- **启动后该看到什么**：`ps` 里只有一个 `usbhostd`；switchroot 之后日志有
  `init: usb host already running`；插入设备能正常枚举，之后不再出现 `xhci up root ports=` 重新
  初始化。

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

## 参考

- `hardwares/nvidia/orin.nano/README.md`（构建/部署/预期串口/看门狗）
- `hardwares/nvidia/orin.nano/docs/`：`ga10b-3d-handover.md`、`nvcompiler-handover.md`、
  `vic-2d-handover.md`、`display-4k-handover.md`、`gpu-accel-research.md`、`ga10bd-audit/`
- `projects/kuda/scripts/build_cubins.sh`、`projects/kuda/scripts/ops_all.cu`
- `docs/wiki/27-gpu.md`、`docs/wiki/28-kuda.md`（及 `.zh.md`）
