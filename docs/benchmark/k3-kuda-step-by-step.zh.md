# SpacemiT K3 kuda 手把手：构建、无板回归、灌板启动与算子/LLM 基准

> 语言: [English](k3-kuda-step-by-step.md) | **中文**

板：SpacemiT K3（`k3_com260_ifx`，8× X100 调度核 + 8× A100 AI 核，RVV 1.0
VLEN=1024 + IME2 + 8×384 KiB TCM），EwokOS。流程：
**构建 → 主机 QEMU 无板回归 → fastboot 灌板启动 → `k3_rvk_check` / `k3ai_bench` /
`llm` 基准 → 对照预期结果**。与 raspi5/q8b 两篇同构；K3 的差异是**没有 GPU 参与**：
算子跑在 A100 向量核上，镜像是 `kudacc --target spacemit.k3` 产出的 RV64+RVV PIC
（`.rvk` / `.kfatbin`），不是 cubin/着色器。

- 机器目录是 `hardwares/spacemit/k3`（子模块）。状态口径（README / wiki 28、31）：
  **已在硬件上点亮**——16 核 HMP、KUDA + kudacc 编译的 CUDA 跑在 A100 核、
  `k3_rvk_check` 算子套件板级验证（`K3_RVK_CHECK_ALL_PASSED`）、GGUF LLM 推理已跑在
  同一批编译模块上。
- 灌板链路的实测记录在 [K3_HW_DEBUG_FLOW.zh.md](../../hardwares/spacemit/k3/docs/K3_HW_DEBUG_FLOW.zh.md)
  （2026-12-09/10：Linux blob 对照、EwokOS 起到 root shell §23、NVMe 800 MB/s §24）。
  本文第 4 章的 blob 布局与启动命令取自该文件 §7.2 的**实测**记录。
- **真机测试已通过（2026-12-18）**：`k3_rvk_check` 算子套件板上全 OK，LLM pp/tg 吞吐
  基线已归档（§5.4：Qwen3-0.6B / Qwen3.5-2B，Q4_0）；算子级微基准（BENCH 块
  GB/s / GFLOP/s）数字待从板端日志转录，表中对应行仍留占位，不要引用未测数字。
- 无板也能做完整正确性回归：`make -C projects/kudacc check-rv` 在 QEMU 上以
  VLEN=1024（A100 档）与 VLEN=256（X100 档）双profile 跑内置算子 + 57 个自定义
  CUDA 算子（含 `--strict-fp32` 与通用 `riscv64` 构建）。

---

## 1. 前置条件

| 项 | 要求 |
|---|---|
| 交叉工具链 | `riscv64-unknown-linux-gnu-gcc`（内核与用户态）；确认在 PATH |
| 主机编译器 | `clang` 18+（`kudacc-rv` 编 RV64GCV/Zvfh/IME2）；`python3`（打包与 Pass 检查） |
| 无板回归（可选但推荐） | `qemu-riscv64` 8.2+（`rva23s64,vlen=1024/256,zfh=true,zvfh=true`） |
| 灌板链路 | Type-C **peripheral** 口（`dwc3@cad00000`，Type-A 是 host 口不能互换）+ 主机 `fastboot`；串口 115200 8N1（实测链路为 Pico UART+GPIO bridge，见调试流程 §1） |
| 网络（可选） | 板上 `sshd` + `nfsfsd` 挂载主机目录，传 `.kfatbin` 与 GGUF 模型比串口快几个数量级 |
| 模型 | 任意 llama 架构 GGUF；64 MiB initrd 装不下大模型（770M 的 llama.gguf 实测超界），走 NFS/NVMe |

## 2. 构建

命令均在仓库根执行（与 QUICKSTART 一致；K3 的 `make.inc` 自行推导根路径）。

```bash
# 1) 内核：16 核 HMP + RVV 上下文切换；产物带 RISC-V Image 头（U-Boot booti 必需）
make -C hardwares/spacemit/k3/kernel
#    -> hardwares/spacemit/k3/kernel/kernel7.img / kernel7.elf

# 2) 用户态 rootfs（含 libk3ai / libkuda / libkudabsp）
make -C hardwares/spacemit/k3/system

# 3) KUDA 板端校验与基准程序 + 算子镜像
make -C hardwares/spacemit/k3/system/libs/kuda test
make -C hardwares/spacemit/k3/system/libs/kuda rvk
#    -> system/build_riscv/k3/rootfs/bin/{k3_rvk_check,k3ai_bench,k3_kuda_check,...}
#    -> system/build_riscv/k3/rootfs/lib/kuda/ops_rv.kfatbin

# 4) llm（Makefile 的 HW=k3 分支会先递归 llm libs 与 K3 kuda BSP）
make -C projects/llm/bin/llm HW=k3 ARCH=riscv
#    -> projects/llm/bin/llm/build/llm（拷进 rootfs 的 /bin/llm）

# 5) 打包 ext3 rootfs（默认 64M；大模型先移出 rootfs 再打包）
hardwares/spacemit/k3/tools/pack_rootfs.sh
```

| 产物 | 位置 | 用途 |
|---|---|---|
| `kernel7.img` | `hardwares/spacemit/k3/kernel/` | U-Boot `booti` 加载（Image 头见 §4.1） |
| `rootfs.ext3` | `system/build_riscv/k3/` | initrd（64 MiB） |
| `ops_rv.kfatbin` | `system/build_riscv/k3/rootfs/lib/kuda/` | kudacc 编译的算子集（RVK ABI v5） |
| `k3_rvk_check` / `k3ai_bench` | 同上 `rootfs/bin/` | 算子误差门 + 微基准 / libk3ai 1c-vs-Nc 基准 |
| `llm` | `projects/llm/bin/llm/build/llm` | GGUF 推理与 pp/tg 基准 |

### 2.1 只重编算子镜像（kudacc，主机工具）

```bash
make -C projects/kudacc rv          # bin/kudacc + bin/kudacc-rv（必须同目录）
./projects/kudacc/bin/kudacc --target spacemit.k3 \
    -o ops_rv.kfatbin projects/kuda/scripts/ops_all.cu
# 自定义算子集（k3_rvk_check 的第 2 参数）
./projects/kudacc/bin/kudacc --target spacemit.k3 \
    -o custom_rv.kfatbin projects/kudacc/tests/test_rv_custom.cu
# 看每个 kernel 命中的优化 Pass 与回退原因
./projects/kudacc/bin/kudacc --target spacemit.k3 --trace-passes -o t.kfatbin my.cu
```

`--target riscv64 --rvk` 出零厂商扩展的通用 RVV 镜像（任何 RVV 1.0 芯片/QEMU 可跑）；
`--strict-fp32` 走精确 libm 路径。`kudacc` 是**主机**工具，rootfs 里没有也不该有它。

## 3. 无板回归（主机 QEMU）

```bash
make -C projects/kudacc test check-passes   # 前端/作用域/打包单测 + Pass 命中断言
make -C projects/kudacc check-rv            # 双 VLEN 数值回归
```

`check-rv` 的实际动作（Makefile）：`ops_all.cu` 与 `test_rv_custom.cu` 各编
`spacemit.k3` 档，`verify_rv` 在 `qemu-riscv64 -cpu rva23s64,vlen=1024` 与
`vlen=256` 下逐算子对拍；另加 `--strict-fp32` 与通用 `riscv64` 两个构建。
**这一步证明的是编译产物在 RVV 语义下的数值正确性，不是板级性能**；
板级复验由 §5.1 的 `k3_rvk_check` 完成（同一批镜像）。

## 4. 灌板与启动

### 4.1 内核 Image 头与 blob 布局

这版 U-Boot（2022.10）的 `booti` 只认 RISC-V Image 头（magic2 `0x05435352`、
非零 `image_size`），板级 `kernel/bsp/k3_image_header.S` 已链入；**`go` 命令不能用**
（a0/a1 不是 hartid/FDT）。blob 三段布局（调试流程 §7.2 实测）：

| 段 | blob 偏移 | 板子地址 | 说明 |
|---|---|---|---|
| `kernel7.img` | `0x0` | `0x140000000` | U-Boot 搬到 `0x104000000` |
| `rootfs.ext3` | `0x1000000` | `0x141000000` | 64 MiB，`addr:size` = `141000000:4000000` |
| `k3_com260_ifx.dtb` | `0x5000000` | `0x145000000` | 必须放在 initrd 之后 |

### 4.2 灌入与启动命令

```text
# 串口：复位后 5s autoboot 窗口内连发 "s" 打断（Pico 软 UART 节流下用 12 个）
i2c dev 6; i2c mw 0x4c 0x4c 0x17; fastboot usb 0
# 主机：fastboot stage blob 0x140000000；完成后串口发 Ctrl-C 释放 fastboot 循环
booti 140000000 141000000:4000000 145000000
```

预期串口（12-09 实测示例，当时 8 核口径；当前内核为 16 核 HMP）：

```text
Moving Image from 0x140000000 to 0x104000000, end=1040bf000
[K3] early entry / [K3] fdt copied / [K3] mmu on
[K3] model=SpacemiT K3 Com260 IFX hart=0 fdt=0x3f7d53000
[K3] ram base=0x102000000 size=0x3fe000000 timebase=24000000 uart=0xd4017000
[K3] initrd=0x3f7d7b000..0x3fbd7b000 cores=8
[K3] rootfs source=initrd
...
login: root          # 标准 init 全链路（§23 实测）；uname -a =
                     # Ewok micro-kernel OS, spacemit-k3, V 0.01
```

判定：起到交互 root shell 即灌板成功。NVMe（PCIe port3，Gen3 x1）已 bring-up：
16/64 MB 流式读 **800 MB/s**（§24.5 实测）；`rootfs=nvme` 尚未接线，当前 initrd 启动。

### 4.3 网络通道（传镜像与模型）

```sh
/bin/ipconfig
/bin/devcmd /dev/eth0 status
/bin/ipcserv /drivers/nfsfsd <MOUNT_DIR> <NFS_SERVER_IP>:<NFS_EXPORT>
/bin/bgrun /sbin/sshd <SSH_PORT>
```

主机侧 `ssh -p <PORT> root@<BOARD_IP>`、`scp -O` 传 `ops_rv.kfatbin` / `custom_rv.kfatbin`
/ GGUF。**NFS 覆盖同名大文件后客户端可能缓存旧目录项**：放新建子目录或重挂（§6）。

## 5. 板端验证与基准

### 5.1 `k3_rvk_check`：算子误差门 + 8×A100 微基准

```sh
/bin/k3_rvk_check /lib/kuda/ops_rv.kfatbin                     # 内置算子集
/bin/k3_rvk_check /lib/kuda/ops_rv.kfatbin /lib/kuda/custom_rv.kfatbin
K3_RVK_FAST_QUANT=0 /bin/k3_rvk_check ...                      # 量化也纯走编译产物
```

误差门（源码 `k3_rvk_check.c`，逐算子打印 `OK/FAIL ... max_err=`）：

| 算子 | 形状/特征 | 门 |
|---|---|---|
| `vec_add` | 4096，16x64 | max_err < 1e-6 |
| `silu_mul` / `gemm`(NULL bias) / `rmsnorm` / `softmax` / `layernorm` | 1024~16x256，含 shfl+barrier / SPMD | < 1e-5 |
| `gemv` | 37x128 warp-stride SPMD | < 1e-4 |
| `attention_decode_gqa` / `gqa3` | 8/2x64，switch+shfl_xor / SPMD | < 1e-5 |
| `argmax_f32` | 1024 线程 | 索引逐位相等 |
| `q4_0/q8_0/q6k/q4k_gemv` | 多形状 | max_err + rel 双门 |
| custom：`hist_u32` / `atomics_all`(17 种) / `warp_vote` | 8 核 RV64A | bad == 0 |
| custom：`block_dot`(vfredusum) / `fp16_scale`(Zvfh) / `dyn_smem_rev` / `tiled_gemm_2d` / `axpby_silu` / `bits_and_half2` / `argmin_offset` / `warp_dot_bias` | — | 1e-6~1e-4 分档 |

随后打印 `--- BENCH (N iters, FORCE_COMPILED=...) ---` 块，格式固定：

```text
  BENCH vec_add(512K)                 :   x.xxx ms  (xx.xx GB/s)
  BENCH gemm(128x128x128)             :   x.xxx ms  (xx.xx GFLOP/s)
  BENCH gemv(256x2048)                :   x.xxx ms  (xx.xx GB/s, xx.xx GFLOP/s)
  BENCH attention_decode_gqa(32/8,256):   x.xxx ms  (xx.xx GFLOP/s)
  BENCH q4k_gemv  (1024x1024,g=8)     :   x.xxx ms  (xx.xx GB/s)
  ...（silu_mul/gelu/rmsnorm/layernorm/softmax/argmax/gqa3/custom 同格式）
```

全过以 **`K3_RVK_CHECK_ALL_PASSED`** 结束——这是板级正确性的唯一签核行。

### 5.2 `k3ai_bench`：libk3ai 原生 1c-vs-Nc 与 IME2 A/B

```sh
/bin/k3ai_bench 8 --a100 --ime2        # 8 线程、A100 域、开 IME2
/bin/k3ai_bench 8 --a100 --no-ime2     # 同负载关 IME2 对照
/bin/k3ai_bench 1 --x100               # X100 域单核参照
```

输出两段：`=== 1. Numerical Self-Tests (RVV 1.0 + Zvfh) ===`（`Self-tests: N passed,
M failed`，M 必须 0）与 `=== 2. Native EwokOS Performance (... 1c vs Nc ...) ===`
（每行 `1c: ms (GB/s) | Nc: ms (GB/s) | x.xx x` 扩展比）。环境变量：
`K3_AI_CORES` / `K3_AI_MASK`（核域掩码）、`K3_IME2`。

### 5.3 `llm`：GGUF 推理与 pp/tg 基准

```sh
/bin/llm --gen <MODEL.gguf> --cubin /lib/kuda/ops_rv.kfatbin \
    --prompt "Explain RISC-V vector extension in two sentences." --tokens 64 --temp 0
/bin/llm --bench <MODEL.gguf> --cubin /lib/kuda/ops_rv.kfatbin --pp 128 --tg 64
/bin/llm --bench <MODEL.gguf> --cubin /lib/kuda/ops_rv.kfatbin --pp 10240 --tg 64  # 长上下文档
K3_KUDA_FORCE_COMPILED=1 /bin/llm --bench ...   # 全算子走编译产物（对拍手写快路径）
```

EwokOS shell **不剥单引号**：含空格的 `--prompt` 用双引号。

### 5.4 预期结果与基线表

正确性门（**真机已通过**）：`k3_rvk_check` 全 OK 且
`K3_RVK_CHECK_ALL_PASSED`；`k3ai_bench` self-tests 0 failed；`llm --gen` 连贯文本。

LLM 吞吐基线（**2026-12-18 真机实测**，项目方提供，板 `k3_com260_ifx`）：

| 模型 | 负载 | prefill tok/s | decode tok/s |
|---|---|---|---|
| Qwen3-0.6B-Q4_0 | pp128/tg64 | 703.66 | 55.84 |
| Qwen3.5-2B-Q4_0 | pp128/tg64 | 378.75 | 19.15 |
| Qwen3.5-2B-Q4_0 | pp10240/tg64 | 383.16 | 17.47 |

读法：长上下文（pp10240）decode 17.47 对短上下文 19.15 约 -8.8%，prefill 基本持平
（383.16 对 378.75）。复测纪律：每项跑两遍取一致值，记录镜像与 llm 的 md5 作为
基线指纹，更新本表。

算子级微基准 **【待板端日志转录】**——BENCH 块输出格式见 §5.1，取数后填写：

| 项 | 命令 | 基线 |
|---|---|---|
| `vec_add` 512K 流式 | `k3_rvk_check` BENCH 块 | 【待转录】GB/s |
| `q4k_gemv` 1024x1024 | 同上 | 【待转录】GB/s |
| `gemm` 128³ | 同上 | 【待转录】GFLOP/s |
| IME2 增益 | `k3ai_bench --ime2` vs `--no-ime2` | 【待转录】× |
| TCM 增益 | `K3_RVK_TCM=1` vs `=0` 复跑 BENCH | 【待转录】× |
| 8 核扩展比 | `k3ai_bench 8` 的 `x.xx x` 列 | 【待转录】× |
| 编译 vs 手写快路径 | `K3_KUDA_FORCE_COMPILED=1` vs 默认 | 【待转录】 |

跨板参照（模型/量化口径不同，不作直接跨板结论）：8gen3 Llama-3.2-1B Q4_K_M decode
约 50.7 tok/s、raspi5 小合成模型约 23.4 tok/s；K3 本机 NVMe 流式 800 MB/s（§24.5）。
K3 的 DRAM 峰值约 51 GB/s（datasheet），流式算子实测应显著低于该值。

### 5.5 A/B 旋钮

| 旋钮 | 默认 | 作用 |
|---|---|---|
| `K3_KUDA_THREADS` | 8 | A100 工作线程（绑 hart 8..15） |
| `K3_KUDA_FORCE_COMPILED` | 0 | 1 = 全算子走 kudacc 产物（`k3_rvk_check` 自动开） |
| `K3_RVK_FAST_QUANT` | 1 | 0 = 量化算子也纯走编译 RVK 代码 |
| `K3_RVK_TCM` | 1 | 0 = 禁 TCM 全回退 DRAM（A/B 用） |
| `K3_RVK_TILE_MAX_MB` | 256 | IME2 权重 tile cache 配额（MiB） |
| `K3_AI_CORES` / `K3_AI_MASK` / `K3_IME2` | — | `k3ai_bench` 核域与 IME2 开关 |
| `--strict-fp32` / `--trace-passes` | — | 编译期：精确 libm / Pass 命中诊断 |

## 6. 排错

**构建 / 编译**
1. `kudacc` 与 `kudacc-rv` 必须同在 `bin/`（驱动按自身位置找后端）；rootfs 里找
   `kudacc` 是方向错误——它是主机工具。
2. 新镜像配旧 `libkudabsp`：ABI v5 `hw_caps` 探测不到 IME2 时**安全回退纯 RVV**，
   不崩溃但也没有 IME2 增益；A/B 前先确认 BSP 与镜像同批编译（md5 对拍）。
3. 自定义算子没命中优化：`--trace-passes` 看拒绝原因，而不是猜。

**灌板 / 启动**（全部真机实测踩过的坑，详见调试流程对应章节）
4. `booti` 报 magic 错：内核没包 Image 头（§4.1）；`go` 永远不能用。
5. `fdt missing` 回退 QEMU 默认值：FDT 缓冲曾只有 128 KiB，U-Boot 传 162,500 字节；
   现 256 KiB（§7.3）。
6. 启动即挂死且 `cores=64`：`fdt_count_cpus` 曾把 cpu 子节点计入；现只认
   `/cpus/cpu@N` 且夹到 `K3_HART_MAX`（§7.3）。
7. **panic 之后复位脚失效**：GPIO 复位脉冲不再重启、Type-C 不枚举——只能断电重启
   （§7.4）。异常路径要尽快有串口输出，别停在无输出死循环。
8. 串口单字节丢：Pico 软 UART 20 ms/字节节流下打断 autoboot 用 12 个 "s"、释放
   fastboot 用 5 个 `0x03`（§4 坑清单）。
9. UART 突然停发：IER 的 `UUE(0x40)` 位被清会关掉 UART 单元；板级已加每字节 100 µs
   节流（§10）。
10. 64 MiB initrd 装不下模型：770M llama.gguf 打包前移出，模型走 NFS/NVMe（§24.4）。

**运行时**
11. NFS 覆盖同名大文件后行为像旧文件：客户端目录项缓存；放新子目录或重挂。
12. EwokOS shell 不剥单引号：`--prompt '...'` 会把引号带进参数；用双引号。
13. `llm` 链接缺 BSP：`HW=k3` 分支链接 `-lkudabsp -lk3ai`；确认 §2 第 3 步先跑过。

## 参考

- [K3 QUICKSTART.zh.md](../../hardwares/spacemit/k3/docs/QUICKSTART.zh.md) — 构建/部署/环境变量权威入口
- [K3_HW_DEBUG_FLOW.zh.md](../../hardwares/spacemit/k3/docs/K3_HW_DEBUG_FLOW.zh.md) — 灌板链路与全部真机坑
- [wiki 28-kuda](../wiki/28-kuda.zh.md) §K3 RVK 路径、[wiki 31-kudacc](../wiki/31-kudacc.zh.md) §RV 分支
- [kudacc README](../../projects/kudacc/README.md) — `check-rv` / 契约校验器清单
- 同构基准文档：[raspi5](raspi5-kuda-step-by-step.zh.md)、[q8b](q8b-kuda-step-by-step.zh.md)、[orin-nano](orin-nano-step-by-step.zh.md)