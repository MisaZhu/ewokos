# Strix Halo 手把手：构建、启动盘、GPU 验证与 LLM 跑分

板：AMD Ryzen AI Max+ 395 / Radeon 8060S（gfx1151），EwokOS x86-64。
流程：**构建 → 制作启动盘 → 启动测试 → GPU 算子校验 → 跑 LLM → 对照预期结果**。
问题排查集中在第 8 章。

机器目录：`hardwares/amd/strix.halo`。

## 1. 前置条件

- x86-64 Linux 构建主机，具备 `gcc`、`binutils`、`make`、`python3` 与
  `sha256sum`。板级构建为原生构建，不使用交叉前缀。
- 目标板具备 UEFI 固件（Legacy BIOS 仅用于 QEMU 回归）。
  本文的 1B 模型在 16 GB 内存机器上即可运行。
- 可选：带 OVMF 的 QEMU，用于 `kernel` 下的运行目标。
- 模型：`Llama-3.2-1B-Instruct` GGUF Q4_K_M，板端约占 0.74 GiB。
- 显示或串口控制台。无串口的机器用 GOP/VGA 控制台查看早期日志。

以下命令均在机器目录内执行，另有说明除外。

## 2. 构建

### 2.1 内核与用户态

```bash
cd hardwares/amd/strix.halo

./build.sh kernel            # kernel/kernel.elf, kernel/kernel.img
./build.sh system            # 完整 rootfs 暂存到 system/build_x86/
```

`build.sh` 会 undefine 构建主机的 `__linux__` 系列宏，使共享代码走
EwokOS 分支。`basic` 为纯控制台 profile，默认 `xwin` 为完整系统。

### 2.2 GPU 算子镜像

KUDA 镜像由共享源码树生成：

```text
projects/kuda/scripts/ops_all.cu
```

板级规则先暂存为：

```text
system/build_x86/strix.halo/rootfs/lib/kuda/ops.gfx1151
```

`./build.sh system` 末尾会执行 `final`，把暂存 rootfs 复制到
`system/build_x86/`；下文检查均以该最终目录为准。

默认行为：

- `projects/kudacc/bin/kudacc` 存在时，从 `ops_all.cu` 重新生成；
- 否则安装仓库内的 `projects/kuda/cubin/ops.gfx1151`，并在构建输出中
  标明使用的是预编译镜像。

显式重新生成：

```bash
make -C projects/kudacc
make -C hardwares/amd/strix.halo/system/libs/kuda image \
     KUDACC="$PWD/projects/kudacc/bin/kudacc"
```

校验与仓库镜像逐字节一致：

```bash
sha256sum projects/kuda/cubin/ops.gfx1151 \
          system/build_x86/lib/kuda/ops.gfx1151
```

不一致说明编译器或 `KUDACC_AMDGPU` 输入集合发生变化；不要拿新镜像与
旧镜像上的性能数据混比。

### 2.3 LLM 程序

```bash
./build.sh projects
./build.sh tools             # 可选板级测试工具
./build.sh system final     # 把刷新后的暂存 rootfs 复制到 system/build_x86
make -C system initramfs     # system/initramfs.img（16 MB bootstrap）
```

该目标先构建 `projects/kuda`，再构建 `projects/llm`，产物进入同一
rootfs 暂存树；`final` 后进入可部署目录。

### 2.4 打包前四项检查

```bash
ls -l kernel/kernel.elf
ls -l system/initramfs.img
ls -l system/build_x86/bin/llm
ls -l system/build_x86/lib/kuda/ops.gfx1151
```

四项都存在后再制作启动盘。

## 3. 启动盘

参考布局为一块盘两个分区：

| 分区 | 大小 | 文件系统 | 内容 |
|---|---|---|---|
| p1 | 256 MB | FAT32 | `EFI/ewokos/BOOTX64.EFI`、`KERNEL.ELF`、`ROOTFS.IMG` |
| p2 | >= 512 MB | ext3 | 完整 rootfs |

`ROOTFS.IMG` 是 `system/initramfs.img`（16 MB bootstrap）。持久根来自
p2，由 `/etc/kernel/kernel.conf` 中的 `rootfs = nvme` 选择。

需要打包镜像时：

```bash
./build.sh system sd ROOTFS_MB=256   # -> system/root_x86.img
```

复制并校验：

```bash
sha256sum kernel/kernel.elf system/initramfs.img system/root_x86.img
```

`tools/install-grub.sh` 与 `tools/install-esp.sh` 给出参考安装流程。
任何能把 `KERNEL.ELF` 与 `ROOTFS.IMG` 传给内核的引导器都等价。

## 4. 启动测试

以 UEFI 模式启动，早期输出应包含：

```text
kuda: gfx1151 probe rc=0
```

进入 shell 后执行算子校验：

```bash
/bin/kuda_op_check /lib/kuda/ops.gfx1151
```

健康板卡上每项均为 `PASS`，最后一行是：

```text
opcheck: DONE fails=0
```

末尾的 launch/带宽探针只作参考；性能判断以 LLM 和 profile 表为准。

无串口的机器通过 GOP/VGA 控制台查看同样输出，或把输出重定向到 rootfs
上的文件。

## 5. 运行 LLM

把 GGUF 文件放到 rootfs（例如 `/llama.gguf`），执行：

```bash
/bin/llm --raw /llama.gguf --prompt France --tokens 32 --ctx 128 \
         --cubin /lib/kuda/ops.gfx1151
```

profile 模式：

```bash
/bin/llm --raw /llama.gguf --prof --prompt France --tokens 32 --ctx 128 \
         --cubin /lib/kuda/ops.gfx1151
```

`--prof` 会逐 launch 同步，适合核级归因；其 decode 绝对值不能与非 prof
档直接比较。生成 token 数至少取 8，decode 读数才有意义。

常用开关：

| 变量 | 含义 |
|---|---|
| `KUDA_GEMV3=0/1` | 关闭/开启融合 Q4K 多矩阵 launch |
| `KUDA_GEMV_WARPS` | GEMV warp 上限（32..4096） |
| `KUDA_GEMV_BLOCK` | 线程块大小（64..1024，32 的倍数） |
| `LLM_PACKED_GEMV=0` | 镜像支持时关闭 Q4K/Q6K packed 布局 |

## 6. 预期结果

当前默认配置为 64 KiB GART fragment 的非 prof 运行：

| 配置 | decode |
|---|---:|
| `GART_FRAG=4`（默认） | 146 tok/s（213 ms / 32 token） |
| `GART_FRAG=0`（4 KiB） | 82 tok/s |
| `GART_FRAG=9`（2 MiB） | 140-150 tok/s |

decode 会随板卡时钟状态在 135 到 146 tok/s 之间波动，低于约 10% 的差异应视为
噪声。

下面的分类表是较早的 4 KiB `--prof` 参考，用于核级归因，早于当前提交路径，
不代表当前默认吞吐。

| 类别 | 调用 | 耗时 | 单次 | 带宽 |
|---|---:|---:|---:|---:|
| rmsnorm | 1089 | 38.4 ms | 35.3 us | - |
| add/mul/silu | 528 | 19.8 ms | 37.6 us | - |
| rope | 528 | 9.6 ms | 18.2 us | - |
| attention | 528 | 10.8 ms | 20.5 us | - |
| gemv q4k（融合） | 1888 | 207.3 ms | 109.8 us | 74.4 GB/s |
| gemv q6k | 528 | 65.5 ms | 124.0 us | 59.0 GB/s |
| lm_head | 32 | 45.6 ms | 1425 us | 151.2 GB/s |
| decode | 32 tok | 381 ms | - | 81.5 tok/s |

同板纯拷贝带宽约 196.4 GB/s。q4k/q6k 与拷贝上限的差距属于核内优化空间，
不是主机或 launch 假象。

1 GiB GART 孔径让权重常驻，64 KiB fragment 让地址翻译留在 L1 TLB 内。
融合 Q4K 把 q/k/v 与 gate/up 合成一次 launch，q4k 调用数由 3168 降到
1888；旧的 512 MiB 孔径基线约 70.5 tok/s。

kernel 逐个提交，前一个 dispatch 退役后才启动下一个，但 CPU 在 GPU 执行
当前 kernel 时就已写好下一次提交：完整 CPU 往返的 launch 实测 14.1 us，
而 GPU 侧 dispatch 为 8.8 us，把这段工作重叠起来约值 25% 的 decode。

## 7. 产物与验证

- 每个性能数字都要同时记录 `kernel.elf`、`initramfs.img`、`root_x86.img`
  与 `ops.gfx1151` 的哈希。
- 修改 BSP、GART 或算子镜像后重跑 `kuda_op_check`。
- `tools/tco_guard.c` 可构建可选硬件看门狗，用于无人值守测试启动；
  测试 init 未结束时由 FCH TCO 复位板卡。
- GPU 镜像可从 `ops_all.cu` 复现；源码或镜像哈希变化会使跨版本比较失效。

## 8. 问题排查

### 8.1 构建

- 找不到 `x86_64-elf-*`：使用本板的 `build.sh`，它选择原生编译器，只
  改预定义 OS 宏。
- 缺 `libkudabsp.a`：确认 `bsp` 已安装后重新执行 `./build.sh system`。
- 镜像构建输出 “prebuilt”：安装或构建 `kudacc`，或给 image 目标显式
  传 `KUDACC=`。

### 8.2 GPU 初始化

- `MES set_hw_rsrc failed` 或 `kiq timeout`：本次启动已经冷初始化过 GPU。
  每个启动只跑一个 LLM/测试进程，切换配置要重启。
- `set_resources ok=0` 是该固件的已知非致命结果。
- 映射大量张量后失败：检查 GART 容量、`GART_FRAG` 与其他 GPU 客户端映射。

### 8.3 启动 / rootfs

- init 前 panic：确认 `ROOTFS.IMG` 是 16 MB bootstrap，而不是完整盘镜像。
- 只进 shell 没有完整 profile：检查 `/etc/kernel/kernel.conf`，以及 p2
  是否为 ext3（创建时使用 `-I 128`）。
- 无显示：改用 GOP/VGA 控制台；DCN 交接需要有效的 GOP 帧缓冲。

### 8.4 LLM

- `cannot parse GGUF: --prof`：`--raw` 会把下一个参数当模型路径，模型
  必须紧跟 `--raw`。
- 输出乱码：核对 `ops.gfx1151` 与仓库镜像一致，并重跑 `kuda_op_check`；
  不支持旧镜像配新引擎。
- decode 异常偏低：确认没有开 `--prof`，并检查 `GART_FRAG` 是否偏离默认 4。

## 参考

- 本机目录下的 `README.md`。
- `docs/benchmark/q8b-kuda-step-by-step.zh.md`（Q8B 同结构文档）。
- `docs/benchmark/orin-nano-step-by-step.zh.md`（Orin Nano 同结构文档）。