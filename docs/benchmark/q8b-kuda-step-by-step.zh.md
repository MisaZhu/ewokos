# Q8B kuda 手把手：构建、SD 卡、启动测试与预期结果

> 语言: [English](q8b-kuda-step-by-step.md) | **中文**

<img width="1707" height="1280" alt="6322204facb86a6336dd310e416331dc" src="https://github.com/user-attachments/assets/ce82d1e7-6da2-4864-8de1-61c5c747e840" />


板：Radxa Dragon Q8B（SC8280XP / Adreno 690）。流程：**构建 → 制作 SD 卡 → 上板启动 →
跑三模型 → 对照预期结果**。踩过的坑与诊断方法集中在第 8 章，主流程只写该做什么。

- 机器目录是 `hardwares/qcom/8gen3`（旧文档里的 `machines/qcom/8gen3` 已随子模块改名）。
- 第 5 节的数字来自 **2026-12-07 复测**（代码基线 hardwares `8c79323d` / projects `0ac27295`；
  其后只加了 SD 槽探测、GPU 默认开与本文档，不影响这些数字），BIOS `Target Memory Frequency
  = 4184 MT/s`（= 2092 MHz），同一块板。
- 第 3 节命令取自实际走通的制作记录（OrbStack `debian` VM）。

---

## 1. 前置条件

| 项 | 要求 |
|---|---|
| 交叉工具链 | `brew install --cask gcc-aarch64-embedded`（Arm GNU Toolchain，提供 `aarch64-none-elf-*`）；装完确认 `which aarch64-none-elf-gcc`，不在 PATH 就把它的 `bin/` 加进去（别装成 `aarch64-elf-gcc`，见 8.1） |
| 主机工具 | `python3`、`clang`/`clang++`（host 着色器生成器用） |
| SD 制作环境 | Linux（本次 OrbStack `debian` VM，SD 经 USB 透传为 `/dev/sda`）；macOS 不能挂 ext3 |
| 串口 | 115200 8N1；设备名用 `ls /dev/cu.usbserial*` 确认（`…951` 是 raspi5，勿混） |
| 模型 | `llama.gguf`(807MB) / `model.gguf`(Qwen3-4B, 2.5GB) / `g4.gguf`(Gemma4-E4B, 4.98GB)；放主机 NFS 或直接拷进 system 分区 |

---

## 2. 构建

**所有机器侧构建都在 `hardwares/qcom/8gen3` 目录内执行**（`final` 的 `FINAL_DIR = build_$(ARCH)`
相对当前目录，在别处调用产物会落错地方，`efi` 打包就找不到 `../system/build_aarch64`）。

```bash
cd hardwares/qcom/8gen3

make -C kernel HW=8gen3 ARCH=aarch64     # -> kernel/kernel.bin
make -C system x HW=8gen3 ARCH=aarch64   # 用户态；final 落到 system/build_aarch64/
make -C efi                              # -> efi/{BOOTAA64.EFI,kernel.bin,initramfs.img(+.lz4)}
```

`system` 目标递进：`basic ⊂ network ⊂ gui ⊂ x`（`x` 默认，含桌面与全部驱动）。
clean 之后 `make x` 的正确顺序见 8.1。

### 2.1 Q8B 测试栈（ops.q8b / kuda_vec_add / llm）

```bash
# 1) KUDA 核镜像 ops.q8b（GPU 核表，不是磁盘镜像）；必须 cwd=system/libs/kuda（shaders/ 是相对路径）
cd hardwares/qcom/8gen3/system/libs/kuda
make -f tools/Makefile.host image OUT=/tmp/qcom8gen3-kuda HOST_CC=clang HOST_CXX=clang++

# 2) 装镜像 + 编测试程序（回到平台目录）
cd hardwares/qcom/8gen3
cp /tmp/qcom8gen3-kuda/ops.q8b system/build_aarch64/lib/kuda/ops.q8b
make -C system/libs/kuda test HW=8gen3 ARCH=aarch64

# 3) llm：必须按 gguf -> tok -> engine -> bin 顺序（头文件由各 lib 装进 SDK）
cd projects/llm
for d in gguf tok engine; do make -C libs/$d HW=8gen3 ARCH=aarch64; done
make -C bin/llm HW=8gen3 ARCH=aarch64
```

产物需手工拷进机器构建目录（`make x` 的 `final` 不会搬这三件）：

| 产物 | 生成位置 | 拷到 |
|---|---|---|
| `ops.q8b` | `/tmp/qcom8gen3-kuda/ops.q8b` | `hardwares/qcom/8gen3/system/build_aarch64/lib/kuda/ops.q8b` |
| `kuda_vec_add` | `system/build_aarch64/8gen3/rootfs/bin/kuda_vec_add` | `hardwares/qcom/8gen3/system/build_aarch64/bin/kuda_vec_add` |
| `llm` | `system/build_aarch64/8gen3/rootfs/bin/llm` | `hardwares/qcom/8gen3/system/build_aarch64/bin/llm` |

### 2.2 编译 projects（`make projs`，可选）

```bash
cd hardwares/qcom/8gen3/system
make projs                        # 交互勾选菜单；非 tty / make -n / PROJS_NOSEL=1 = 全部构建
make projs vulkan opengl          # 只建指定项目
make clean projs [dirs]           # 只清 projects/，保留 system 产物与 staged SDK
```

- 入口在 `system/platform/make.inc:61-90`；`make -C projects list_dirs` 打印可构建清单。
- `make projs` 结尾自动 `cp -r projects/{usr,data}` 并跑 `make final`，产物直接进
  `system/build_aarch64/`；从 `projects/` 里按目录名直接 `make` 则**不会**跑 `final`。
- **`llm` / `kuda` 不在清单里**，只能按 2.1 单独构建。
- `projects/make.inc` 默认 `HW=virt` → **必须显式传 `HW=8gen3`**。

### 2.3 打包前四条检查

1. **产物必须是当前源码构建的**——`make -C efi` 只打包、不重编用户态；打包前先
   `make -C system x`（判据见 8.1）。
2. **`kernel.conf` 构建副本别陈旧**——`efi/Makefile` 取的是
   `system/build_aarch64/etc/kernel/kernel.conf`，真源是 `system/etc/basic/kernel/kernel.conf`；
   SD 启动要 `rootfs = auto`（或 `sd`）。
3. **`etc/init.rd` 保持构建原样（xwin）**——不要换成 `system/etc/basic/init.rd`（会起第二个
   uartd，switchroot 后串口卡死，见 8.4）。
4. **内核要会探测 SD 槽**——`kernel/bsp/sd.c` 的 `board_has_sd_slot()`（见 8.3）。

---

## 3. SD 卡制作

顺序：先建 EFI 分区并拷入 EFI/kernel/initramfs，再建 system 分区并拷入 `build_aarch64/`。
以下在 Linux 里执行，工作目录 `hardwares/qcom/8gen3/system`（`../efi` 是机器 efi 目录）。

### 3.1 擦除与分区

```bash
ls /dev/sd*; lsblk -o NAME,SIZE,MODEL,PTTYPE,PARTTYPE,FSTYPE,LABEL,START,MOUNTPOINTS /dev/sda
sudo wipefs -a /dev/sda                       # 清所有签名
SIZE_MB=$(sudo blockdev --getsize64 /dev/sda | awk '{print int($1/1048576)}')
sudo dd if=/dev/zero of=/dev/sda bs=1M count=16 conv=fsync                       # 抹首 16MB
sudo dd if=/dev/zero of=/dev/sda bs=1M seek=$((SIZE_MB-16)) count=16 conv=fsync  # 抹尾 16MB
sudo partprobe /dev/sda; sudo udevadm settle

sudo sfdisk --force --no-reread /dev/sda <<'EOF'
label: dos
unit: sectors

start=2048, size=262144, type=ef, bootable
start=266240, type=83
EOF
sudo partprobe /dev/sda; sudo udevadm settle
```

| 分区 | 扇区 | 文件系统 | 用途 |
|---|---|---|---|
| p1 | 2048–264191（128 MiB） | FAT32，卷标 `EFI`，MBR 类型 `0xEF` | UEFI 引导：`EFI/BOOT/BOOTAA64.EFI` + `8gen3/{KERNEL.BIN,INITRAMFS.IMG}` |
| p2 | 266240–末尾 | ext3 `-b 4096 -I 128`，MBR 类型 `0x83` | EwokOS rootfs，灌 `build_aarch64/` 全量 |

为什么是 `0xEF`、为什么 p2 起始是 266240、GPT 卡有什么坑：见 8.2。

### 3.2 EFI 分区（p1）

```bash
sudo mkfs.fat -F32 -n EFI /dev/sda1
sudo mount /dev/sda1 /mnt/efi
sudo mkdir -p /mnt/efi/EFI/BOOT /mnt/efi/8gen3
sudo cp ../efi/BOOTAA64.EFI  /mnt/efi/EFI/BOOT/BOOTAA64.EFI
sudo cp ../efi/initramfs.img /mnt/efi/8gen3/INITRAMFS.IMG
sudo cp ../efi/kernel.bin     /mnt/efi/8gen3/KERNEL.BIN
sync; sudo umount /dev/sda1
```

- `\EFI\BOOT\BOOTAA64.EFI` 是可移动介质默认路径；BIOS 默认 `Boot Device Order` 是
  **USB → SD Card → NVMe → UFS**（第 6 节）。
- loader 只读 FAT，且 `\8gen3\` 下**只有四个候选名、无回退**（见 8.2）；统一用大写文件名。
- 引导镜像就是 `make -C efi` 产出的普通 `initramfs.img`（16MB），只含引导必需组件，
  **不含 llm / kuda_vec_add / ops.q8b / g2dd / netd / nfsfsd**——这些由 system 分区提供。

### 3.3 system 分区（p2）

```bash
sudo mkfs.ext3 -b 4096 -I 128 /dev/sda2
sudo mount /dev/sda2 /mnt/system
sudo cp -rf build_aarch64/* /mnt/system/

# 可选：离线模型（三个合计 ~8.3GB）
sudo mkdir -p /mnt/system/models
sudo cp /mnt/mac/Users/tony/work/nfs-orin/{llama,model,g4}.gguf /mnt/system/models/
sync; sudo umount /dev/sda2
```

灌完确认测试栈齐全：

```
etc/init.rd  etc/kernel/kernel.conf
bin/llm  bin/kuda_vec_add  bin/devcmd  bin/sleep
lib/kuda/ops.q8b
drivers/8gen3/{g2dd,net,nfsfsd,uartd,soundd}
etc/firmware/adreno/{a660_gmu.bin,a660_sqe.fw,sc8280xp/...}
```

### 3.4 rootfs 策略

`/etc/kernel/kernel.conf` 的 `rootfs =` 可取 `sd` / `usb` / `self` / `nvme` / `auto`
（可加 `bootnet=1`）；`auto` 顺序 `self → sd → usb → nvme → net`
（`system/basic/sys/init/init.c:230-263,365-370`）。SD 启动用 `auto` 或 `sd`；
**生效的是引导镜像里那份**，不是 system 分区里那份。

### 3.5 拔卡前校验

```bash
sudo fsck.fat -n /dev/sda1; sudo fsck.ext3 -fn /dev/sda2
sudo fdisk -l /dev/sda | tail -6          # MBR、p1=ef、p2 是最后一个分区
sudo mount -o ro /dev/sda1 /mnt/efi; sudo mount -o ro /dev/sda2 /mnt/system
sudo find /mnt/efi -type f | sort         # 只有 EFI/BOOT/BOOTAA64.EFI + 8gen3/{KERNEL.BIN,INITRAMFS.IMG}
sudo mount -o loop,ro /mnt/efi/8gen3/INITRAMFS.IMG /mnt/img
sudo grep -n '^rootfs' /mnt/img/etc/kernel/kernel.conf     # 必须是 auto（或 sd）
sudo umount /mnt/img
sudo head -2 /mnt/system/etc/init.rd      # xwin（@export TZ=CST-8 开头）
sudo sha256sum /mnt/efi/EFI/BOOT/BOOTAA64.EFI /mnt/efi/8gen3/{KERNEL.BIN,INITRAMFS.IMG} \
               /mnt/system/bin/{llm,kuda_vec_add} /mnt/system/lib/kuda/ops.q8b
sudo umount /mnt/efi /mnt/system
```

本次（2026-12-07）卡上实测 sha：`BOOTAA64.EFI` `e3bd797e…`、`KERNEL.BIN` `eb114630…`、
`INITRAMFS.IMG` `53e5e599…`、`llm` `c4d35e98…`、`kuda_vec_add` `6c9f5ed4…`、
`ops.q8b` `0fcb77ea…`；`fsck` 无错误。

---

## 4. 启动测试

### 4.1 预期串口输出

```text
[uefi] platform model: Radxa Dragon Q8B
[uefi] try local \8gen3\KERNEL.BIN
[uefi]   self SFS (<src>) ok, 852392 bytes
[uefi] try local \8gen3\INITRAMFS.IMG.LZ4      # 没有 LZ4 时失败属正常
[uefi] try local \8gen3\INITRAMFS.IMG
[uefi]   self SFS (<src>) ok, 16777216 bytes
[uefi] ExitBootServices retry

=== ewokos booting ===
kernel: init kernel malloc     ... [OK]
kernel: init sd                ... sd: 4bit try          # 有槽板会真的探测，成功即 [OK]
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

### 4.2 判定

| 看到 | 结论 |
|---|---|
| `kernel: start cores ... 0 1 … 7`（无 `N:FAIL`） | SMP 正常 |
| `init: rootfs selected=sd bootnet=0` | SD rootfs 挂载成功 |
| `[/dev/tty0] login:` **只出现一次并等待输入** | 启动完成，串口输入可用 |
| 单独一行 `[FAILED]` | 某个启动项失败，**不是测试失败**（每次启动固定出现） |
| `init: no rootfs backend succeeded` | rootfs 没挂上 → 8.3 |
| `sd: probe failed stage=…` | `stage=0x0` = 内核没探测（设计如此，但会导致挂不上）→ 8.3 |
| `[/dev/tty0] login:` 连续刷屏、无回显 | 串口输入不通 → 8.4 |

`kernel: irq enabled` 不在当前内核源码里（printf 被注释），只有带调试 printf 的构建才打，别当判据。

### 4.3 跑三模型

login（`root`/`root`）后。**GPU 加速默认已开**，只需确认 g2dd 在跑：

```sh
/bin/devcmd /dev/g2d stat         # 有输出 = 在跑（xwin profile 会起）；没跑就起：
# /bin/ipcserv /drivers/8gen3/g2dd /dev/g2d
```

卡上离线模型直接跑（不需要网络）：

```sh
export KUDA_Q8B_POOL=1
export LLM_SPEC_AB=off,lk2,lk3
/bin/llm --gen /models/llama.gguf --ctx 512 --ignore-eos --tokens 96 \
  --cubin /lib/kuda/ops.q8b \
  --prompt "Explain in one paragraph why the sky appears blue during the day."
```

走主机 NFS 才需要先起网络（xwin profile 里 eth0 那两行是注释掉的、`nfsfsd` 没起）：

```sh
/bin/ipcserv /drivers/8gen3/net    /dev/eth0
/bin/ipcserv /drivers/netd         /dev/net0 /dev/eth0
/bin/sleep 5; /bin/devcmd /dev/net0 ip
/bin/ipcserv /drivers/nfsfsd /mnt/nfs 192.168.8.1:/Users/tony/work/nfs-orin
```

- Qwen 用 `model.gguf`，Gemma 用 `g4.gguf` 且必须 `export LLM_Q4F=2`；
  **`llm --selftest` 必须关掉 `LLM_Q4F`**（旋钮会量化合成模型）。
- 快速正确性复测可限 qwen4exp 子集：`LLM_ONLY=qwen4exp LLM_SPEC_K=2 /bin/llm --selftest /lib/kuda/ops.q8b`
  （2026-12-26 板测 478 passed / 0 failed，覆盖 F32 + 全部 i-quant 专家类型 + long ctx=100）。
- 每启动大块分配 ≤3 次；**Gemma 双加载同启动不可行**，Llama 双加载可行。

### 4.4 交互聊天模式

`llm` 不带模式开关就是多轮交互聊天：

```sh
/bin/llm /models/llama.gguf --cubin /lib/kuda/ops.q8b --ctx 2048
```

正常应打印 `kuda: g2d probe rc=0 version=690` → `llm: device 0: Adreno 690 (QCOM8GEN3)` →
`qcom8gen3 cl: adreno compute bring-up OK`，然后
`<模型名> (<arch>, ctx <N>) — type exit/quit to leave` 与 `user> ` 提示符。

- **`ctx` 必须 ≥ prompt + `--tokens`**（交互模式 `--tokens` 默认 512）。不够会打印
  `llm: prompt N tokens + M new > ctx K` 并**直接退出**；交互每轮重 prefill 整段历史、prompt 会增长，
  所以别用 `--ctx 512`。建议 Llama `--ctx 2048`、Qwen `--ctx 1024`、
  Gemma `--ctx 512 --tokens 128`（Gemma ctx2048 曾 OOM，`LLM_Q4F=2` 才装下）。
- 逐行读 stdin，整段历史都带上；`exit` / `quit` 或 Ctrl-D 退出，空行跳过；
- 每轮结束打印统计（开投机时含 `spec draft N, accepted M`）；
- 历史上限 32 轮 / 64 条消息，超了打印 `history full` 并退出；
- `--tokens` 不给时交互模式默认 512（其它模式默认 64）；
- 可用选项：`--cubin --system --ctx --temp --top-p --top-k --seed --stop --prof --ignore-eos`；
- `--cubin` 以 `.cubin` / `.fatbin` / `.q8b` 结尾当文件用，否则当目录并补 `/ops.cubin`；
- `export LLM_SPEC=1` 开贪心 prompt-lookup 投机；`-s [--port N]`（默认 8080）起 OpenAI 兼容服务。

---

## 5. 预期结果（2026-12-07 实测，2026-12-26 更新）

### 5.1 平台态与正确性

| 检查 | 预期 |
|---|---|
| `kuda_vec_add /lib/kuda/ops.q8b`（自检） | 全部 `... : OK`，无 `mismatch`（含 4 组 heads/kv/dim × 10 长度 × softcap 的 attention 交叉检查） |
| `llm --selftest /lib/kuda/ops.q8b`（`LLM_SPEC_K=2`） | 2026-12-26 新引擎（q4e 预取线程默认关）+ 新 `ops.q8b`，`LLM_ONLY=qwen4exp`：**478 passed / 0 failed**（F32 + IQ2_XXS/IQ2_XS/IQ2_S/IQ3_XXS/IQ3_S/IQ1_S/IQ1_M/IQ4_XS/IQ4_NL 十个变体 + long top_k=16 ctx=100；pool ON==OFF 逐位一致）。旧全量基线（2026-12-07）：865 passed / 17 failed（16 条 `batch==incr` 容差 + 1 条量化近并列 argmax） |
| `kuda_vec_add … --bench` 的 `vec_add` 行 | **55.5–55.9 GB/s**（本次 55.91） |
| 只读流（`gemv_f32` / `g4f_ple`） | 58.7–60.5 GB/s |
| `ops.q8b` | 42 核 / 210440 B / md5 `ac54ebe3`（2026-12-26；旧：38 核 / 199268 B / `0fcb77ea`） |
| attention microbench（`KUDA_BENCH_FILTER=attention`） | plen 30/128/512/1203/2048 → 0.0191 / 0.0408 / 0.1323 / 0.2987 / 0.4951 ms/iter |

> `KUDA_BENCH_FILTER` 按形状名子串过滤：填 `attention` 会把常 规 bench 的形状全跳过、带宽表静默消失。
>
> 2026-12-26 同批修复（vfs/vfsd/sdfsd/shell 重定向）后在 Q8B 上复测：PyTorch 子集套件与 SGLang 套件（含 cpu↔kuda 等价）均全绿（见 [wiki 29 章](../wiki/29-pytorch.zh.md)、[34 章](../wiki/34-sglang.zh.md)）。

### 5.2 三模型 decode（ctx512，贪心 temp 0，gemma `LLM_Q4F=2`，id 全部逐位一致）

| 模型 | 负载 | off tok/s | k2 | k3 | k3 命中 | prefill |
|---|---|---:|---:|---:|---|---:|
| Llama-3.2-1B | 散文 96 | 54.73 | 54.82 | 55.30 | 3/7 | 183 ms |
| Llama-3.2-1B | 复述×5 64 | 54.89 | 74.76 | **87.33** | 33/35 = 94% | 201 ms |
| Qwen3-4B | 散文 96 | 17.09 | 17.22 | 17.40 | 3/5 | 584 ms |
| Qwen3-4B | 复述×5 64 | 17.16 | 24.09 | **26.95** | 32/36 = 89% | 647 ms |
| Gemma4-E4B | 散文 96 | 14.11 | 13.99 | 13.99 | 0/4 | 1199 ms |
| Gemma4-E4B | 复述×5 64 | 13.90 | 20.40 | **24.07** | 34/41 = 83% | 1366 ms |

取数行格式：`spec_ab <k> <off|lookup k2|lookup k3> prefill <ms> decode <ms> <tok/s> tok/s draft <N> accepted <M> ids same|DIFFER`

### 5.3 与 2026-12-03 基线对照

| 模型 | 负载 | 12-03 off / k3 | 本次 off / k3 | 偏差 |
|---|---|---|---|---|
| Llama | 散文 / 复述 | 54.69 / — ；54.87 / 87.50 | 54.73 / 55.30 ；54.89 / 87.33 | +0.1% / −0.2%（噪声内） |
| Qwen | 散文 / 复述 | 17.16 / — ；17.27 / 27.01 | 17.09 / 17.40 ；17.16 / 26.95 | −0.4% / −0.2%（噪声内） |
| Gemma | 散文 / 复述 | 14.18 / — ；14.32 / 24.40 | 14.11 / 13.99 ；13.90 / 24.07 | −0.5%（噪声内）/ **−2.9%、−1.4%（单样本）** |

- Llama / Qwen / Gemma 散文：无回归。
- Gemma 复述偏慢是**单样本**，未坐实（同二进制另一次启动的 Gemma 散文只差 −0.5%）。
- prefill 与 12-03 文档差异较大（Llama/Qwen 变快、Gemma 变慢），**是观察不是结论**。

### 5.4 kudacc 编译镜像追平基线（2026-12-17 实测）

kudacc 编译的 q8b 镜像（extensions 合并后 68 核）已在同板完成签核：

- **数值等价**：`llm --gen-ids <model> <ids> 32 --cubin <镜像>` 的贪心
  32 token 输出与 generate.c 基线镜像**逐位一致**。
- **性能**（合成模型 bench_c256，同板交替 A/B，kd24 镜像）：

| 指标 | generate.c 基线 | kudacc kd24 |
|---|---|---|
| pp（tok/s） | 1189.66 | **1202.65** |
| tg（tok/s） | 633.63 | **637.78** |

- extensions 合并后复测持平（pp ~1203 / tg ~638）；完整 68 核镜像与
  64 核裁剪版 bench 完全持平（4 个额外核均为 llm opt[] 可选核，零开销）。
- **部署前提**：完整 68 核镜像要求系统 g2dd/adreno 程序槽表 ≥68——
  `ADRENO_3D_MAX_PROGS` 与 `G2DD_PROG_OWNERS` 已同步 64→128
  （2026-12-17）并重建部署 g2dd；旧 g2dd 上加载 68 核镜像会失败
  （kuModuleLoad unspecified launch failure）。
- A/B 方法：固定顺序跑会引入热偏差（后跑方 pp 假性偏低 2–4%），
  必须双向交替。
- 遗留：`KUDACC_DIV_SHFL`/`KUDACC_TENSOR` 宏配置的 nv 侧编译存在预存
  GLSL 前端失败（向量 `?:` 条件，extensions 分支预存问题）；真模型
  （1B GGUF）速度板上未测。

### 5.5 decode 战役复测（2026-12-18）

同板新一轮 ABBA（A = kudacc 72 核镜像，B = generate.c 基线镜像，同一
`llm` 二进制，合成 bench 模型，`--bench` pp128/tg64，A/B/B/A 交替）：

| 指标 | generate.c 基线 | kudacc（72 核） | 偏差 |
|---|---|---|---|
| pp（tok/s） | 1206.15 | 1204.92 | −0.1%（持平） |
| tg（tok/s） | 635.66 | **639.62** | **+0.62%** |

- 12-17 的"+1.09% pp 优势"复测不成立（热偏差/跑序伪影），pp 按持平计；
  tg +0.6% 的优势稳定。
- 本镜像携带的正确性修复：`q4k_gemv2` 二级归约改为累加全部 8 个
  lane-quad（此前丢 lane 16–31，logits 错误）；Adreno 上 f32 `gemv`
  改走 warp-per-row float4+shuffle 形态（不再落 V3D 标量体），
  `gemv_f32` 1.56→40.43 GB/s（25.9×）；端到端 pp/tg 不变——量化热路径
  本就贴在 ~40–45 GB/s 带宽墙上。
- **`LLM_SPEC=1`**（可选的 prompt-lookup 投机解码）现在对 `--bench` 与
  `--gen-ids` 同样生效：tg 748.1–760.8 vs 640.7 tok/s（**+18%**，
  31 草稿接受 22）；64/128 token 输出 id 与朴素跑**逐位一致**。
  `LLM_SPEC_K=2` 更慢（730.0），保持默认 k=1。
- **`LLM_QC_AN=1`**（可选 QC 融合 decode：`q4k_qk_rope_an` / `q4k_qk_an`
  + `q6k_gemv_an` + `q4q6k_ffn_an`）把每 token 调用数 44.5→31.5，
  仅当每次调用都付完整驱动往返时才有 **+33%** 收益
  （`KUDA_Q8B_SYNC=1` 或 `KUDA_Q8B_BATCH=0`：4.16→5.54 tok/s）。
  默认批处理驱动下引擎会**拒绝**融合并打印一行日志（workgroup 并行度
  坍缩在该 regime 要亏 −8%），因此任何可达配置都不慢于非融合路径；
  各 regime 下 id 均逐位一致。
- 4 个新 AN 核均为 llm `opt[]` 可选核——不用时零开销；镜像 68→72 核。

---

## 6. UEFI 修改默认 DDR 频率

```text
上电按 F2 → BIOS Setup
  ► Radxa Platform Configuration → DRAM Settings      ← 查看 / 设置 DDR 频率
  ► Boot Maintenance Manager → Boot From File / Boot Device Order
  Continue                                              ← 保存并继续启动
  Reset BIOS to default settings                        ← 恢复出厂（会自动重启）
```

键位：方向键移动、Enter 确认、ESC 返回。相关项：`Boot Device Order`（默认 **USB → SD Card →
NVMe → UFS**，SD 启动靠它）、`Auto Boot Time-out`（默认 5s）、`Debugging Settings`。

`DRAM Settings` 三个条目（本次实测）：

| 条目 | 值 | 说明 |
|---|---|---|
| `Stock Memory Frequency` | 3416 MT/s | 只读，颗粒支持频率 |
| `Current Memory Frequency` | 4184 MT/s | 只读，**改完 Target 回读这里确认** |
| `Target Memory Frequency` | `<4184 MT/s>` | 可选：`Auto` / `3110` / `3416` / `4184` MT/s |

MT/s 与 SBL 打印的 MHz 是双倍数据率关系：`4184 ÷ 2 = 2092 MHz`（= `Max enabled DDR Freq = 2092 MHz`）、
`3416 ÷ 2 = 1708 MHz`（改前）、`3110 ÷ 2 = 1555 MHz`（= SBL 那行 `DDR Frequency, 1555 MHz`）。

**SBL 的 `DDR Frequency, 1555 MHz` 不能当判据**——Target 从 3416 提到 4184 后它完全不变。
判断顺序：① BIOS 回读 `Current Memory Frequency`；② 跑 `vec_add` bench 看带宽真的变了。

| 参照 | 改前（3416 MT/s） | 改后（4184 MT/s） |
|---|---:|---:|
| `vec_add`（2 读 1 写） | 46.95–46.98 GB/s | **55.5–55.9 GB/s（+18.3%）** |
| 只读流 | — | 58.7–60.5 GB/s |
| 按频率换算峰值（MT/s × 16B） | 54.7 GB/s | 66.9 GB/s（上限，非实测） |
| 规格 LPDDR4X-4266×128bit | 68.3 GB/s | 68.3 GB/s（与设置无关） |

实测/换算峰值：改前 86%、改后 84%——效率不变，提升来自频率本身。带宽 +18% **只兑现 +4–10%**
（Llama/Qwen 已偏开销主导）。改完 DDR 后先重跑 `vec_add` bench 再比绝对值，别跨 BIOS 设置比。
注意 4184 MT/s 高于 `Stock 3416 MT/s`（超出标称频率），稳定性与散热自行评估；`Auto` 与 3110 未测。

<img width="773" height="156" alt="eb38f218a2f6a29bb7175f777dbaa16d" src="https://github.com/user-attachments/assets/eaa44ae1-059c-4453-8cdb-86a27f264d6e" />

---

## 7. 产物、备份与上板验证记录

- 结果文件：`/tmp/q8b-retest-{bw,bw2,l,qp,qr,gp,gp2,gr}.txt`（易失）
- 备份：`~/work/ewokos-backup/q8b-retest-20261207/`（复测前产物）、
  `~/work/ewokos-backup/q8b-sd-20261207/`（SD 流程前的 `sd.c` / `kernel.bin` / `efi/*`）

| 项 | 状态 | 证据 |
|---|---|---|
| EFI 分区被 UEFI 读取 | ✅ 上板确认 | `try local \8gen3\KERNEL.BIN` → `self SFS ok, 852392 bytes`；`INITRAMFS.IMG` 16777216 B |
| 内核探测物理 SD | ✅ 上板确认 | `kernel: init sd ... sd: 4bit try` |
| SD rootfs 挂载 + switchroot | ✅ 上板确认 | `init: rootfs selected=sd bootnet=0` → `switchroot: bootfs pid=12 /boot` |
| switchroot 后串口登录 | ✅ 上板确认 | 拿到 `[/dev/tty0:root]:/home/root#` |
| 卡上离线模型加载 | ✅ 上板确认 | `/bin/llm /models/llama.gguf …` 打印模型行与设备行 |
| GPU 加速默认开 | ✅ 上板确认 | `kuda: g2d probe rc=0 version=690` → `llm: device 0: Adreno 690 (QCOM8GEN3)` → `147 tensors, 0.74 GiB on device` |
| 三模型在 SD 上的速度 | ⏳ 未测 | 第 5 节数字来自 PXE 自测载荷 |

过程中修掉并已提交的三处：hardwares `adeb24d6`（SD 槽探测）、`7cf91d26`（GPU 默认开）、
`82af4ba9`（本文档）；根仓 `9e2cf29a3`（gitlink）。

---

## 8. 问题排查

### 8.1 构建

- **报 `aarch64-none-elf-gcc: No such file or directory`**：装了 `aarch64-elf-gcc`（formula）——
  它给的是 `aarch64-elf-*` 前缀，而 `system/platform/aarch64/make.rule:4-11` 写死
  `aarch64-none-elf-*`。装 `brew install --cask gcc-aarch64-embedded`；只有 `aarch64-elf-*` 时可
  在 PATH 上建 `aarch64-none-elf-*` 符号链接顶替。
- **clean 之后 `make x` 失败**：`basic_sys` 先 `make -C libs`（含 kuda 测试程序链接）再
  `make -C system/basic`，`kuda_vec_add` 链接时 `-lg2dclient -lopenlibm -lewoksys -lgloss`
  还没建出来；`make -k` 两遍无效。顺序见 `hardwares/qcom/8gen3/docs/q8b-rebuild-llm-report-20261201.md`：先
  `kernel_heads ewok_heads platform_headers firmware_install`，再单独 `make -C system/basic`
  （必须 export `BSP_LFLAGS="-lbsp -ladreno"` 等机器变量），最后 `make x`。
  `make clean` 会连 final 目录一起删（g2dd/llm/ops.q8b 全没）→ 先整目录备份。
- **`make -C system/libs kuda` 卡在 `glcpp-parse`（`yylex` 未声明）**：它的 `all` 含 `$(IMAGE)`，
  会按 `shaders/*.comp` 时间戳拉起 host 生成器。改用现成生成器出镜像后 `cp` 进去；
  `make -C system/libs/kuda test` 不依赖 `$(IMAGE)`，可放心用。
- **只改一个 host 编译器源文件时的省时做法**：`make -f tools/Makefile.host compiler` 同样会
  卡 glcpp，但 `$(OUT)/lib{frontend,backend}.a` 是现成的 → 用
  `make -n … compiler | grep '<文件>.c'` 取出编译命令单独执行，`ar r $(OUT)/libfrontend.a <新 .o>`，
  再 `clang++ $(OUT)/kuda-generate.o $(OUT)/host_support.o $(OUT)/libbackend.a $(OUT)/libfrontend.a $(OUT)/libbackend.a -pthread -lm -o $(OUT)/kuda-generate`。
- **改了库却发现二进制没变**：只重编库不会自动重链消费者。`llm`（projects 侧）与
  `kuda_vec_add` 要删掉目标二进制强制重链，并用
  `aarch64-none-elf-objdump -d <bin> | grep '<新符号>'` 确认。`make -C efi` **不重编用户态**——
  打包前必须先 `make -C system x`；判据是产物 mtime 晚于相关路径的 `git log -1 --format=%ci`。
  （实测踩过：灌了 12-03 的 rootfs，缺 12-04 的 `61c731ef4` / `8ea398c50` / `1dfe3db7` /
  `19ed9312`，导致 switchroot 后串口输入不通、且没有 `soundd`。）
- **`kernel.conf` 构建副本被污染**（真源 `rootfs = auto`，副本曾是 `nvme`）：`efi/Makefile` 取的是
  `system/build_aarch64/etc/kernel/kernel.conf` → 打包出来的引导镜像会去找 NVMe。改配置后重跑
  `make -C system`，或手工同步副本，并用 3.5 的 loop 挂载读回确认。
- **`browser` 报 `No targets specified…` / `mario.o` 找不到**：`libs/ewebview` 是嵌套子模块 →
  `git -C projects submodule update --init --recursive browser/libs/ewebview`。

### 8.2 SD 卡

- **p1 为什么用 `0xEF` 不用 `0x0C`**：UEFI 只把 EFI System 类型的 FAT 分区当 ESP，
  `\EFI\BOOT\BOOTAA64.EFI` 的可移动介质路径才稳。
- **p2 起始是 266240**（= 2048 + 262144）；`tools/makesd.sh` 注释里的 264192 会和 p1 重叠
  2048 个扇区。
- **卷标不被读**：代码不检查 `os_type`、也不读卷标；MBR 路径取**最后一个起始 LBA 非零**的分区
  （`system/basic/libs/sd/src/partition.c:280-296`），所以 p2 之后不要再加分区。
- **GPT 卡会劫持 rootfs**：GPT 路径取**第一个**类型 GUID 命中 rootfs 的分区，命中集合是
  `0FC63DAF-8483-4772-8E79-3D69D8477DE4`（Linux filesystem）+ 三个 Linux root GUID
  （`partition.c:263-278,313-323`、`include/sd/gpt.h:35`）。Radxa OS 的 GPT 卡
  （16M `config` + 1G `efi` + 28G `rootfs`）里 `config` 正是 `0FC63DAF` → rootfs 会被选到它上面。
  要么用本文的 MBR 方案，要么保证只有真正的 rootfs 分区带这些 GUID。
- **ext3 必须 `-b 4096 -I 128`**（256 字节 inode 会让 ext3 库出错）；`mke2fs` 警告
  "128-byte inodes cannot handle dates beyond 2038" 属预期。
- **loader 找不到载荷**：`\8gen3\` 下只有四个候选名且无回退（`efi/main.c:1413-1439`）——
  `KERNEL.BIN`、`INITRAMFS.IMG`（先试 `.LZ4`）、`ROOTFS.IMG`（先试 `.LZ4`）；缺了直接
  `[uefi] FATAL: … not found`。本流程不生成 `ROOTFS.IMG`。FAT 大小写不敏感，但建议统一大写。
- **`sdext_mount` 描述符**：`bootfs:ext3` 指的是**引导 initramfs 镜像**而不是 SD 分区；
  `rootfs:ext2` 说明该分区没有 journal。

### 8.3 启动 / rootfs 挂不上

- **`sd: probe failed stage=0x0 detail=0x0` + `[FAILED]`**：这行**在能正常启动的板子上也会出现**
  ——`sd_init()` 在有固件 ramdisk 时会跳过 `sdcc2_probe()`（为 TW220 无槽板避免卡在
  `load_kernel_config()` 之前）。但它意味着没人发布 `pd->sd.state`，用户态
  `bsp_sd.c` 的 `physical_init_from_kernel()` 只能冷探测，在 Q8B 上带不来卡 → SD rootfs 挂不上。
  现在 `kernel/bsp/sd.c` 加了 `board_has_sd_slot()`（固件 DTB model 含 `Q8B` 才算有槽），
  有槽板带 BOOT_ONLY initramfs 也探测；无槽板（TW220、回退名 `radxa-dragon-qcom8gen3`）保持原行为。
  **非 0 的 stage 才是真的探测失败。**
- **`init: /sbin/sdfsd [failed]!` 之后 `init: no rootfs backend succeeded`**：SD 后端失败。
  sdfsd 的 SD 分支第一句就是 `bsp_sd_init()`，失败时**不打任何诊断**直接 `return -1`。
  用户态 `sdcc2_init()` 里的 `sdinit: …` 是 `printf` 不是 `klog`，sdfsd 的 stdout 未必上串口，
  所以**看不到它不代表没跑**。
- **`qcom8gen3: no firmware rootfs, trying physical SD`**：引导镜像未带 rootfs、转走物理 SD，正常。
- **`sd: probe failed stage=<hex> detail=<hex>`**（非 0）：内核探测到具体阶段失败，按 stage 定位。
- **卡在槽里但完全没反应**：确认不是插在 USB 读卡器上（USB 后端会报 `usb device not ready!`，
  UEFI 报 `boot source=unknown`）。

### 8.4 串口 / 登录

- **switchroot 后串口卡死（输出有、输入无，`login:` 连续刷屏且无回显）**：最常见是**把
  `etc/init.rd` 换成了 `system/etc/basic/init.rd`**——它会在 switchroot 后再起一遍
  `uartd` + `sessiond` + `session`，两个 uartd 抢同一个 `/dev/tty0` 节点。保持构建原样的
  xwin profile：它的 `uartd` 与 `session -r -t /dev/tty0` 默认注释掉，串口控制台由**引导 RAMFS 的
  rescue 会话**提供，靠 `vdevice_wakeup()`（主仓 `aad1a1253` + 机器 `ec3a6f45`）在 switchroot
  后继续收输入。
- **同样的症状但 profile 没动**：多半是 rootfs 里的 `init`/`sdfsd`/`uartd` 早于后续修复
  （见 8.1 最后一条），重编用户态即可。
- **`login:` 出现但输完用户名没有 `password:` 提示**：`session_check()` 返回 `SESSION_ERR_USR`
  ——sessiond 的用户库里没有该用户（`/etc/passwd` 缺失或解析不出）。注意 **EwokOS 没有
  `/etc/shadow`**，`login` → IPC → `sessiond` 只读 `/etc/passwd` + `/etc/group`；
  `sessiond` 读不到 passwd 时若不是 `--recovery` 启动会直接退出。
- **有 `password:` 但 root/root 被拒**：说明 sessiond 找到了用户（所以 passwd 是好的），
  是密码或输入问题；`/etc/passwd` 里 root 的哈希 `63a9f0ea7bb98050796b649e85481845` = MD5("root")。
- **`Error, setgid failed!` / `setuid failed!`**：认证过了但权限设置失败。

### 8.5 GPU

- **`llm: device 0: EwokOS KUDA sim (CPU)`**：`q8b_probe()` 失败——g2dd 没起，或
  `g2d_get_version` 不是 690。正常是 `kuda: g2d probe rc=0 version=690` +
  `llm: device 0: Adreno 690 (QCOM8GEN3)`。
- **旧版本还会打 `kuda: ADRENO_ENABLE is not set`**：那是 opt-in 时代的门控；现在默认开，
  只有 `export ADRENO_ENABLE=0`（或 `/tmp/adreno.cfg` 里 `ADRENO_ENABLE=0`）才关，
  会打印 `kuda: ADRENO_ENABLE=0, staying on the CPU simulator`。
- **`qcom8gen3 cl: adreno compute bring-up DECLINED`**：compute bring-up 失败，仍会回落 CPU；
  `Adreno wedged` 则是本次会话内永久禁用 CL。
- **默认开对 TW220 同样生效**（共用这套 BSP），不想要就在它的 profile 里
  `@export ADRENO_ENABLE=0`。

### 8.6 性能偶发（都不指向代码）

- **模型上传阶段静默卡住**：串口与 NFS 同时停（NFS 服务端读速归零、最后一条 READ 之后不再有
  请求），主机网卡与 NFS 服务均正常 → 判为链路/环境，原样重跑即可（本次 Gemma 散文首轮卡死
  31 分钟，补跑同配置一次通过）。
- **网卡 endpoint 偶发缺失**：`qcom8gen3 eth: no 1179:0220 endpoint` → 板端拿 169.254 地址、
  `nfsfsd` ERR、`cannot parse GGUF`，整套几十秒就结束。
- **全核一致变慢 = 平台态**：所有 prof 类别含逐字节相同的旧核一起慢 ~4×，同镜像相邻启动正常。
  快判 = `llm --selftest` 时长（~15–25s 健康 vs ~100s 慢态）；`LLM_ONLY=qwen4exp` 子集全过基线为 478 passed / 0 failed（2026-12-26）。
- **供电不稳会静默硬复位**（单块 ~215MB、Gemma PLE 1.94GB 分配敏感），与软件无关。
- **跨启动绝对值**：任何 BIOS/环境变更后先重跑 `vec_add` bench 再比。

---

## 参考

- Radxa 官方 BIOS 说明（菜单结构、`DRAM Settings`、Boot Device Order）：
  <https://docs.radxa.com/en/dragon/q8b/low-level-dev/bios>
- Radxa BIOS 固件刷写：<https://docs.radxa.com/en/dragon/q8b/low-level-dev/spi-fw>
