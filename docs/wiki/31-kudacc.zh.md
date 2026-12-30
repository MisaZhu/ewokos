# 31 kudacc：全自研的跨平台 CUDA 编译器

> 语言: [English](31-kudacc.md) | **中文**
>
> 目标：读懂 `projects/kudacc`——一个 nvcc 形态的设备编译器，把**同一份**
> CUDA 源码编译成**六个目标家族**（NVIDIA GA10B / sm_87、Qualcomm
> Adreno 690、raspi5 上的 Broadcom VideoCore VII / V3D 7.1、K3 A100
> 核上的 RV64+RVV / SpacemiT IME2、Strix Halo 上的 AMD Radeon
> 8060S / gfx1151，以及 M4 上的 Apple AGX / Apple9）的设备二进制；
> 整条 CUDA 编译流水线全自研，**不依赖 NVIDIA
> 的专有工具链**（AMD 路径借助 LLVM 的 AMDGPU 设备编译）。
> 本章逐阶段走查这套统一编译架构，并给出具体架构图。
>
> **状态：仍在开发中，GA10B、raspi5、Adreno 690、AMD Strix Halo 与 Apple M4 均已板级验证。** M1 设备编译流水线
> 已实现并
> 通过宿主验证（整个在树算子子集在两个目标上都能编译，每个产物都通过其
> 加载器的结构契约）。在 GA10B（Orin Nano）上，kudacc 编译的算子集已对照
> nvcc 参考档**板级验证逐位一致**（opseq 差分套件；少数已声明的失配见
> §31.9），并驱动连贯的 LLM 解码约 19 tok/s；在 Adreno 690（8gen3 板）上
> 设备数值等价**已板级签核**：72 核 q8b 镜像的贪心解码 id 与 generate.c
> 基线逐位一致，合成模型 pp/tg 与手写基线持平（pp −0.1%、tg +0.6%；
> §31.7）。V3D 后端
> （`kudacc-v3d`，`--target raspi5`）把适配 V3D CSD CL 路径的子集
> （≤4 个 SSBO 指针、无共享内存、无 shuffle、≤256 线程）编译成 55 kernel
> 的 `ops.v3d` 镜像（略去 19 核，含无共享内存的 `argmax_f32_parts` 孪生核，
> 让贪心 argmax 留在设备端并开启 MTP 投机起草），并**已在 raspi5 上板级验证**：
> 板上正确性套件通过，14 家族基线 selftest 为 0 FAIL / 504 PASS，2026-12-26
> 复测子集均 0 FAIL（qwen35 432 PASS；llama+gemma4+qwen3 700 PASS），量化 LLM
> 解码已跑在编译产物上，q6k pad 重排、多核 CSD 发射与字索引修复 + attention
> 在线 softmax 后小合成模型约 23.4 tok/s
> （§31.7）。RV64+RVV 后端
> （`kudacc-rv`，`--target riscv64|spacemit.k3`）已经 QEMU 端到端验证
> （内置算子 + 57 个自定义 CUDA kernel，VLEN=1024 与 VLEN=256 双档），
> 并在 SpacemiT K3 上经 `k3_rvk_check` 板级验证，GGUF LLM 推理已跑在
> 编译产物上。AMD 后端（`kudacc-amdgpu`，`--target strix.halo|gfx1151`）
> 把预处理后的 CUDA TU 经 LLVM AMDGPU 设备编译（clang HIP 设备模式 +
> llvm-mc，LLVM ≥ 23）编成独立的 `ops.gfx1151` 镜像——不在默认 `all`
> 的 kfatbin 打包内——已在 Radeon 8060S 上板级验证：既驱动 native
> `llm` 解码路径，也经 g2dd 通道 KUDA BSP 驱动 torch/vLLM/SGLang
> 框架栈且 GUI 存活（[28.6](28-kuda.zh.md)）。Apple 后端（`kudacc-m4`，
> `--target apple.m4`）是第六个：它把同一份 kmeta 旁车经共享
> `pglcompiler` 前端与 vendored 的 Apple9 `agxcompiler` 编成 `m4k` 镜像，
> 现已**上板验证**——70 核 `ops.m4` 在 M4 的 AGX 上驱动 `llm` 解码，
> token id 逐位一致，经 split-K / 拆归约优化战役后 tg127 达
> 204–206 tok/s（§31.7，
> [M4 benchmark 指南](../benchmark/apple-m4-kuda-step-by-step.zh.md)）。宿主编译/发射 lowering
> 等里程碑还在后面。请把本章当作一份正在演进的设计报告，而非已完成产品。
>
> 请先读 [28 KUDA](28-kuda.zh.md) 了解本编译器喂入的 driver API 层与各
> 后端镜像格式；[27 GPU 支持](27-gpu.zh.md) 了解后端复用的在树 mesa 派生
> 着色器编译器。术语见[术语表](99-glossary.zh.md)。

## 31.1 问题：两个外部依赖

在 kudacc 之前，把 KUDA 算子集落到芯片上需要两样存在于项目自有构建
**之外**的东西：

1. **NVIDIA 的 `nvcc`**（跑在 OrbStack 虚拟机里）把 `.cu` kernel 编译成
   GA10B 路径用的 sm_87 cubin（CUDA binary，CUDA 二进制模块）。
2. [`tools/generate.c`](../../hardwares/qcom/8gen3/system/libs/kuda/tools/generate.c)
   里一张**手写的 `kernel_spec[]` 表**，逐 kernel 手工描述 Adreno 的参数，
   再配上手写的 `shaders/*.comp` GLSL——同一族算子的第二份、平行的真相源。

于是一族算子有两条编译流程、两份参数描述，还硬依赖一个专有编译器加一个
虚拟机。kudacc 的目标是把它收敛成**一份源码、一个前端、一个机器无关的
中间表示、每目标一个后端**——全部用在树源码加宿主 C/C++ 编译器构建：

```
一份 .cu  ──►  一个自研前端  ──►  一个中立 IR  ──►  N 个后端  ──►  一个容器
```

这里说的"统一编译"恰恰就是这个意思：CUDA 专属的工作（解析、
lowering、参数布局、work-group 形状）只发生**一次**，以机器无关的形式
完成；只有最后的 GLSL→ISA（Instruction Set Architecture，指令集架构）
步骤才是逐平台的。

## 31.2 架构总览

整体是一个沙漏形：许多 CUDA kernel 收窄到一个中立中间表示，再展开成
逐目标的二进制。

```
                          一份 CUDA 源码 (.cu)
                                   │
                 host cc -E -nostdinc  (include/ 桩头文件)
                                   │  预处理后的 TU (.i)
                                   ▼
                  ┌─────────────────────────────────┐
                  │  kfe — 自研 CUDA 前端            │  fork 自 opencl clc
                  │  lex / parse / types / builtins  │  → AST (kfe_program)
                  └─────────────────────────────────┘
                                   │
                                   ▼
                  ┌─────────────────────────────────┐
                  │  codegen — CUDA → GLSL ES 3.10   │  每个 __global__
                  │  + kmeta 二进制旁车              │  kernel 一份 compute
                  └─────────────────────────────────┘
                                   │
            机器无关 IR：GLSL 文本 + kmeta 记录（沙漏的腰）
                                   │
            ┌──────────────────────┼──────────────────────┐
            ▼                      ▼                      ▼
   ┌─────────────────┐   ┌─────────────────┐   ┌──────────────────┐
   │ kudacc-nv       │   │ kudacc-qc       │   │ kudacc-v3d       │
   │ pglcompiler FE  │   │ pglcompiler FE  │   │ pglcompiler FE   │
   │ → NIR           │   │ → NIR           │   │ → NIR            │
   │ gridDim →       │   │ gridDim →       │   │ gdim/bdim 保留   │
   │ num_workgroups  │   │ num_workgroups  │   │ 为 uniform       │
   │ nvcompiler →    │   │ adrenocompiler →│   │ v3dcompiler →    │
   │ sm_87 SASS      │   │ ir3/a6xx        │   │ V3D 7.1 QPU      │
   │ nv_cubin_build  │   │ pglc_program_   │   │ v3d 镜像打包     │
   │ _multi          │   │ serialize       │   │ （子集门禁）     │
   └─────────────────┘   └─────────────────┘   └──────────────────┘
            │ cubin (arch 87)     │ adreno (arch 690)  │ v3d (arch 71)
            └──────────────────────┼──────────────────────┘
                                   ▼   （+ kudacc-rv .rvk 条目, arch 900）
                  ┌─────────────────────────────────┐
                  │ kfatbin 打包 — "KFAT" 容器       │
                  │ { 87 cubin, 690 adreno, 71 v3d,  │
                  │   900 rvk }                      │
                  └─────────────────────────────────┘
                                   │ ops.kfatbin
                                   ▼
                  ┌─────────────────────────────────┐
                  │ libkuda: kfatbin_probe / select  │
                  │ 按当前后端 image_arch 选择       │
                  └─────────────────────────────────┘
                     │                  │                │
                     ▼                  ▼                ▼
           GA10B module_load   adreno module_load   v3d module_load
           (Orin Nano, sm_87)  (8gen3, Adreno)      (raspi5, V3D 7.1)
                               （+ K3 rvk module_load, RV64+RVV）
```

每个框都对应真实文件：

| 阶段 | 文件 |
|---|---|
| 驱动器 / phase 编排 | [`src/driver.c`](../../projects/kudacc/src/driver.c) |
| CUDA 前端（AST） | [`src/kfe/`](../../projects/kudacc/src/kfe/kfe.h)（`kfe_lex/parse/types/builtins`） |
| GLSL codegen + 旁车 | [`src/codegen/glsl.c`](../../projects/kudacc/src/codegen/glsl.c)、[`src/kmeta.h`](../../projects/kudacc/src/kmeta.h) |
| NVIDIA 后端 | [`backends/nv/main.c`](../../projects/kudacc/backends/nv/main.c) |
| Adreno 后端 | [`backends/qc/main.c`](../../projects/kudacc/backends/qc/main.c) |
| V3D 后端 | [`backends/v3d/main.c`](../../projects/kudacc/backends/v3d/main.c)（`kudacc-v3d`） |
| v3d 镜像格式 | [`hardwares/raspi5/system/libs/kuda/include/v3d_kuda_image.h`](../../hardwares/raspi5/system/libs/kuda/include/v3d_kuda_image.h) |
| v3d 宿主结构校验 | [`tests/verify_v3d.c`](../../projects/kudacc/tests/verify_v3d.c) |
| Apple M4 后端 | [`backends/m4/main.c`](../../projects/kudacc/backends/m4/main.c)（`kudacc-m4`） |
| m4 镜像格式 | [`hardwares/apple/m4/system/libs/kuda/include/m4_kuda_image.h`](../../hardwares/apple/m4/system/libs/kuda/include/m4_kuda_image.h)（`KAGX` magic；kfatbin kind 6 / arch 1100） |
| RV codegen + 优化 pass | [`src/codegen/rv_analysis.c`](../../projects/kudacc/src/codegen/rv_analysis.c)、`rv_emit_base.c`、`rv_pass_spmd.c`、`rv_pass_sm.c`、`rv_pass_red.c`、`rv_pass_qdot.c`、[`targets/spacemit_ime2.c`](../../projects/kudacc/src/codegen/targets/spacemit_ime2.c) |
| RISC-V 后端 | [`backends/rv/main.c`](../../projects/kudacc/backends/rv/main.c)（`kudacc-rv`） |
| RVK 镜像格式 | [`libs/kuda/src/rvk_image.h`](../../projects/kuda/libs/kuda/src/rvk_image.h)（libkuda，ABI v5） |
| 容器打包器 | [`src/kfatbin_pack.c`](../../projects/kudacc/src/kfatbin_pack.c) |
| 容器格式 + 选择 | [`libs/kuda/src/kfatbin.h`](../../projects/kuda/libs/kuda/src/kfatbin.h)（libkuda） |
| freestanding 桩头文件 | [`include/`](../../projects/kudacc/include) |

### RISC-V 分支：跳过 GLSL 的第三个目标

上面的沙漏是 GPU 路径。RV 后端把同一个“腰部”展宽到一个**CPU 向量**
目标，完全不碰 GLSL 阶段：从同一份 `kfe` AST 出发，`src/codegen/rv_*.c`
发射 freestanding 的 RV64/RVV C99 翻译单元加 `rvmeta` 旁车，跑 SPMD
lowering、共享内存 tiling、归约与量化点积优化 pass（带 SpacemiT IME2
矩阵扩展目标钩子）。`kudacc-rv` 再用 RISC-V 交叉编译器编译该 TU，用
`ld.lld` 链接成**零重定位 PIC 镜像**（`.text` + `.rodata` 位于 VA 0），
并在进程内解析 ELF 符号表回填每个 kernel 的入口偏移——即 `.rvk` 镜像
（`rvk_image` v5）。两个目标共享这条路径：

- `--target spacemit.k3`——K3 A100 档位：VLEN=1024、Zvfh、Zicbop，
  量化矩阵算子走 IME2 lowering；
- `--target riscv64`——纯 RV64GCV，零厂商指令，可移植到任何 RVV 1.0
  CPU 或 QEMU。

ABI v5 携带 `hw_caps`：镜像在加载时探测 IME2 支持，因此新 `.kfatbin`
配旧 `libkudabsp` 会安全回退到标准 RVV 而不是崩溃。K3 BSP
（[`k3_kuda_backend.c`](../../hardwares/spacemit/k3/system/libs/kuda/src/k3_kuda_backend.c)）
把这些镜像加载到 8× A100 核上，配合 FDT 发现的 TCM 与 IME2 权重 tile
缓存；`projects/llm` 接受 `.rvk`/`.kfatbin` 模块跑 GGUF 推理。端到端
流程（构建、QEMU 验证、上板部署、`k3_rvk_check`、LLM）见
[K3 快速上手](../../hardwares/spacemit/k3/docs/QUICKSTART.zh.md)。

### V3D 分支：经同一 GLSL 腰部的第四个目标

`kudacc-v3d`（[`backends/v3d/main.c`](../../projects/kudacc/backends/v3d/main.c)）
恰恰证明了"加一个 GPU 目标是新增一个后端可执行文件，而不是新增一个
前端"：它消费**同一份 kmeta 旁车**，把每个 kernel 内嵌的 GLSL 经共享
`pglcompiler` 前端加 raspi5 的 `v3dcompiler`（NIR → V3D 7.1 QPU）编译，
再把纯 compute 的程序 blob 打包成 `KVD7` magic 的 `v3d` 镜像
（[`v3d_kuda_image.h`](../../hardwares/raspi5/system/libs/kuda/include/v3d_kuda_image.h)）。
参数排布与 Adreno 后端完全一致（指针 ordinal → SSBO binding、`p<ordinal>`
标量 → 反射 uniform dword、同一个 0x160 参数窗口），所以核心的发射打包
无需改动。

真正 V3D 专属的有两点：

- **编译期子集门禁。** CSD CL 路径只有 4 个 SSBO binding 点、无共享内存、
  workgroup 上限 256 线程。子集之外的 kernel（共享/屏障、shuffle 仿真、
  >4 指针、>256 线程）**带明确提示被略去——绝不悄悄误编译**；消费方
  对 NULL 函数句柄设防。每个发射出的 kernel 都跑在 GPU 上；这不是 CPU
  降级。`verify_v3d` 把该策略与旁车双向交叉核对。算子集在要紧处补上了
  缺口：经典 `argmax_f32` 依赖共享内存归约而被略去，`argmax_f32.cu` 因此
  加了 `#ifdef KUDACC_V3D` 孪生核 `argmax_f32_parts`（`__launch_bounds__(256)`，
  无共享内存）：1024 个线程跨步扫描 logits，各自经局部 union bitcast
  （kudacc 无 `__float_as_int` 内建）写出一对 `(值比特, 索引)`；llm 引擎在
  `argmax_f32` 缺失时别名到该核，并在 host 以相同的 NaN/平局规则归约这
  1024 对——贪心解码得以留在设备端，MTP 投机起草随之开启。
- **不做 gridDim NIR 重写。** CSD 的 QUNIFORM 解释器没有
  num-workgroups / workgroup-size 槽位，所以 `u_gdim*`/`u_bdim*` 保留为
  普通 uniform：记录携带它们反射出的 dword 偏移（被死代码消除的分量记
  `0xffff`），raspi5 launcher 每次发射打包重整后的 dispatch grid /
  烘焙的 block 形状。

`v3dcompiler` 本身为 kudacc codegen 新增了三个 lowering pass
（[`v3d_backend.c`](../../hardwares/raspi5/system/libs/v3dcompiler/v3d_backend.c)）：
`ffma` 展开为 `fmul + fadd`（QPU 的 ADD/MUL 管线分离，没有融合乘加）；
`expf` 变成原生 `exp2` SFU 指令乘 log2(e)；组合的
`pack/unpack_half_2x16` opcode 拆成 QPU 实际拥有的 VFPACK /
FMOV+UNPACK_L 形式。

kernel 一侧，portable 算子新增了 `// v3d_grid_stride` pragma（在 kmeta
里记为 `grid_stride`）：launcher 可把这类 kernel 的 dispatch 折叠到 24
个常驻 workgroup，因为 CSD 每个 workgroup 收约 0.9 µs 的固定建立开销。
`KUDACC_PORTABLE` 的 q4k GEMV 还新增了整字加载 dequant 路径（同一时刻
只有一个 `uint4` 存活，循环保持 rolled 以避开 unroll 上限、防止 TMU
scratch spill）加 affine 尺度因子分解；q6k GEMV/row 核新增了整字加载
孪生核，消费引擎在上传时重排出的 212 字节 4 对齐 pad 块布局——实测
A/B 见 §31.7 与
[raspi5 基准指南](../benchmark/raspi5-kuda-step-by-step.zh.md)。

### Apple M4 分支：跑在 V3D 宏集上的第六个目标

`kudacc-m4`（[`backends/m4/main.c`](../../projects/kudacc/backends/m4/main.c)）
以 `--target apple.m4`（别名 `m4`）选择，与 AMD、Vulkan 路线一样是
**独立**目标：`--target all` 仍然是 nv + qc + rv + v3d，所以 M4 镜像不会
被误拉进默认 kfatbin 打包。它消费同一份 kmeta 旁车，把每个 kernel 内嵌的
GLSL 经共享 `pglcompiler` 前端加板上 vendored 的 Apple9 `agxcompiler`
（[`hardwares/apple/m4/system/libs/agxcompiler/`](../../hardwares/apple/m4/system/libs/agxcompiler/)，
由 `m4_pglc.c` / `m4_blob.c` 包装；`VENDORED.txt` 记录 GravityLinux mesa、
分支 `apple9-driver-split-20260912-231747`、commit `5742ecc`）编译，再打包
成 `m4k` 镜像——magic `KAGX`（`M4_KUDA_MAGIC 0x5847414B`），以 kind 6 /
arch 1100 装进 `KFAT` 容器，由 libkuda 的 `kfatbin_select` 解包后才交给
`m4_module_parse`。

**宏集。** 驱动器用 portable 宏集**外加 `KUDACC_V3D` 与 `KUDACC_M4` 两者**
预处理 M4 TU
（`run_preprocess(..., define_v3d = (t == 2 || t == 5), define_m4 = (t == 5))`），
源码注释说明了原因：*"Apple M4 (AGX Apple9) shares the V3D scalar portable
macro set (no warp shuffle / `__shared__` in the compute subset) and adds
`KUDACC_M4` for target-specific gating."*

**Apple9 子集，已用探针验证。** 把两个合成 kernel 过一遍
`--target apple.m4`，正好看出这道门禁换来了什么：

| 构造 | Apple9 结果 |
|---|---|
| `__shfl_down_sync` warp 归约 | **略去**——"warp shuffle (shared-memory emulation)" |
| `__shared__` tile + `__syncthreads()` | **略去**——"shared memory (the Apple9 compute subset declines it)" |
| `float4` 向量加载、4 个累加器 | **发射**——`main` 2372B，对照标量孪生体 3058B（AGX 代码 −22%） |

所以 `KUDACC_V3D` 门禁在 shuffle 与共享内存上是对的，但**比硬件要求更宽**：
它连只要求向量加载的函数体也一并关掉。float4 lowering 本身已经对向量化
友好——`glsl.c` 从提升出的整字基址发射
`vec4(b0[t0/4u+0u], b0[t0/4u+1u], b0[t0/4u+2u], b0[t0/4u+3u])`；在字节模型里
挡住 NIR load/store 向量化器的是 `* 4u` / `/ 4u` 这一对，而不是 Apple9 后端。

**Shuffle：编码已就位，但默认门禁关闭（板上已证实的阻塞点）。** Apple9
引擎现在带有一个 `{window}shuffle*` 编码（`AGX_APPLE9_ENC_SHUFFLE`，xor/up/down
变体），由 `agx_opcodes.py`、`agx2_disasm.c print_shuffle` 与 `agx_pack.c
agx_pack_alu` 交叉推导而来。在 M4（AGX G16）上的 lane 图案探针证实了 shuffle
仍不能上线的*原因*：交换指令从寄存器**缓存**（cache）而非寄存器堆读取源操作数。
由 load 喂入的源读到 0（空缓存行），由 ALU 喂入的源读到先前 kernel 留下的陈旧
浮点斜坡；而且源 hint 并**不**在寄存器堆与缓存之间做选择——hint 1、2、3 返回
逐字节相同的陈旧内容。tiny 引擎的 compact-ALU 与自编 load 生产者从不写该缓存
（compact 形式没有目的缓存位）。曾尝试用 full-form bitop IOR 置 `dst.cache=1`
（即完整驱动的 `agx_opt_register_cache` 机制）作为寄存器堆→缓存的桥接，在本硬件
上**未能**修复。因此 shuffle 保持默认门禁关闭（`KUDACC_M4_SHUFFLE`，默认 off；
`subset_skip` 拒绝依旧生效），直到有一条可用的缓存发布路径在板上被证实。门禁关闭
时，无论该编码是否存在，`ops.m4` 都逐字节一致，故已上线路径不受影响。

**当前算子 TU 发射了什么。** M4 TU 的 95 个 kernel 中有 70 个进入
`ops.m4`（915258 字节）；17 个被略去，各带理由——10 个因共享内存
（`attention_decode`、`attention_decode_gqa_rows`、`attention_decode_gqa2`、
`attention_decode_gqa3`、`argmax_q6k_embed`、`argmax_f32_v2`、
`rms_add_scale`、`rms_rope_qk`、`route_topk`、`idx_scores`），2 个因 warp
shuffle（`q5k_gemv`、`gemv_f32_gelu`），3 个因 Apple9 buffer 编译器不支持的
NIR 形态（`fence_probe`、`iq1m_gemv`、`ssm_conv_silu`），2 个因资源上限
（`rms_add_scale_norm`——274 字节 launch blob 超过 256 字节动态槽；
`gdn_step`——9 个 package 资源超过 8 槽窗口）。其余 8 个是 NVIDIA
inline-PTX 融合核，在前端被拒绝（三个 GPU 专用研究性 GEMM 探针——
`tiled_gemm`、`wmma_gemm`、`tf32rate_gemm`——在 kernel 计数前就按子集外
声明跳过）。与 V3D 一样，略去是编译期
提示，绝不悄悄误编译，消费方对 NULL 函数句柄设防。

**已声明的位宽收窄。** kudacc 没有 int64/fp64 降级，因此 `size_t` 权重偏移
按 32 位计算——每张张量低于 4GB 时正确，超过则溢出。

该子集带来的效率后果，以及对照 Strix Halo 的实测解码对比，见 §31.7。

## 31.3 逐阶段：一份源码如何变成两个二进制

### 阶段 0 — 用 freestanding 桩头文件预处理

驱动器跑宿主 `cc -E -nostdinc -x c++`，带 `-D__CUDACC__ -DKUDACC` 与
`-I include/`（项目自有的 freestanding 桩头文件：`stdint`、`math`、
`float`……）。`KUDA_SIM` 刻意**不**定义：kudacc 永远编译 GPU 分支，绝不
编译 CPU 孪生体。结果是一份预处理后的翻译单元（`.i`）——正是 nvcc 用的
phase 模型，所以 `-I/-D/-U/-std/-E` 的行为与 CUDA 用户的预期一致。

### 阶段 1 — kfe，自研 CUDA 前端

[`kfe`](../../projects/kudacc/src/kfe/kfe.h) fork 自项目自有的 OpenCL `clc`
前端，并为 [`ops/*.cu`](../../projects/kuda/libs/kuda/ops) kernel 用的 CUDA
子集做了扩展：`extern "C"` 的 `__global__` kernel、`__device__` 辅助函数、
`__shared__`/`__constant__`、标量与 1/2/3/4 向量算术、
`threadIdx/blockIdx/blockDim/gridDim`、CUDA 数学别名（`*f`）、warp shuffle、
`__byte_perm`、`__syncthreads`/`__syncwarp`、用作 bitcast 的 union、fp16 转换
intrinsic，以及**常量整型函数模板**（`template<int N>…`，编译期实例化）。
它产出一棵带类型的 AST（`kfe_program` → `kfe_function` →
语句/表达式）。子集之外的东西（通用模板、WMMA、`double`、动态并行）一律
**带 `file:line` 诊断拒绝**，而不是悄悄误编译。

### 阶段 2 — codegen：机器无关的腰

[`glsl.c`](../../projects/kudacc/src/codegen/glsl.c) 为每个 kernel 遍历 AST，
发射**一份 GLSL ES 3.10 compute 着色器**外加二进制 **kmeta 旁车**里的一条
记录。CUDA 语义就在这里一次性 lowering，面向所有目标：

| CUDA 构造 | GLSL lowering |
|---|---|
| 指针参数 | 一个 `std430` SSBO 里的 `uint` **字节偏移**（binding = 指针 ordinal） |
| 标量参数 | 名为 `p<ordinal>` 的 default-block uniform |
| `__shared__` 数组 | GLSL `shared` 全局 |
| `threadIdx` / `blockIdx` | `gl_LocalInvocationID` / `gl_WorkGroupID` |
| `blockDim` | 注入的 uniform `u_bdimx/y/z`（运行时块形状；`gl_WorkGroupSize` 会被常量折叠成烘焙的 `local_size`，故不用） |
| `gridDim` | 注入的 uniform `u_gdimx/y/z`（逐后端重写，见 §31.5） |
| `if (p)` / `p != NULL` | `u_null_mask` uniform 里的一个 bit（每 SSBO 一位） |
| `__device__` 辅助函数 | 内联（单一尾部 return） |
| warp shuffle | 硬件 `subgroupShuffle*`（`GL_KHR_shader_subgroup_shuffle`）；发散流中的 shuffle 需 `KUDACC_DIV_SHFL=1` |
| half | 以 `uint` 位模式承载，边界经 `packHalf2x16`/`unpackHalf2x16` 转换 |
| 内联 PTX `mma.sync` | 私有 builtin `__intrinsic_imma`/`__intrinsic_imma8` → NIR intrinsic → 后端 IMMA（仅 NV 目标） |
| 64 位整型（`size_t`） | 32 位 `int`/`uint` |

旁车（[`kmeta.h`](../../projects/kudacc/src/kmeta.h)）是一个 freestanding
二进制 blob——`kmeta_header` + 每 kernel 一条 `kmeta_kernel` 记录 + GLSL
文本 payload。每条记录带着名字、烘焙的 `local_size[3]`、静态
`shared_size`、参数窗口（ordinal/kind/size/offset/binding）、指针 ordinal，
以及标志位（`grid_dim_present`、`null_mask_present`、`rows_per_group`……）。
**后端从不重新解析 CUDA**——它们消费这份旁车，于是 CUDA 专属知识只存在
于一个地方。

### 阶段 3 — GPU 诸后端，一个共享前端

驱动器为每个目标 spawn 一个后端**可执行文件**。它们是独立进程，因为
`nvcompiler`、`adrenocompiler` 与 `v3dcompiler` 各自定义了 `pglc_*` 契约
符号，无法链进同一个
二进制——照搬 nvcc 的 `cicc`/`ptxas` phase 拆分。三者共享同样的前半段：

1. 把内嵌 GLSL 经在树
   [`pglcompiler`](../../projects/opengl/libs/gles/pglcompiler) 前端编译 →
   链接后的 NIR（`pglc_fe_compile_compute` → `pglc_fe_nir`）。
2. 把标量 uniform（`p<ordinal>`）反射到 dword 偏移
   （`pglc_fe_build_uniform_bindings`），并重映射 SSBO binding
   （`pglc_fe_ssbo_binding`）——前端会给 block 重新编号，所以必须为
   launcher 恢复出声明的 `layout(binding)`。
3. 重写 `gridDim` 的 load（§31.5）。

然后只在 ISA 步骤与容器记录上分叉：

- **kudacc-nv**：`nvcompiler` 把 NIR lowering → **sm_87 SASS**；
  `nv_cubin_build_multi` 把所有 kernel 打包成一个多 kernel cubin。参数落在
  绝对 cb0 偏移（标量 `NV_UNIFORM_BASE_OFF + dword*4`，指针基址 VA
  `NV_SSBO_BASE_OFF + linked*8`）。
- **kudacc-qc**：`adrenocompiler` 把 NIR lowering → **ir3 / a6xx**；
  `pglc_program_serialize` 排出 `adreno_prog_blob_t` 线格式，后端再围绕每个
  blob 构建一条 `q8b_kuda_record`（参数窗口 + 标量→dword 反射 + 指针
  ordinal）——与 `generate.c` 发射的**同一种**容器，只是由 kfe 元数据驱动，
  而非手写的 `kernel_spec[]`。
- **kudacc-v3d**：`v3dcompiler` 把 NIR lowering → **V3D 7.1 QPU**；后端把
  纯 compute 的 `g2d_pgl_program_blob_t` payload 打包进 `v3d_kuda_record`，
  参数 ABI 相同，套用 V3D 子集门禁（§31.2），gridDim/blockDim 保留为
  普通 uniform。

### 阶段 4 — 一个容器，运行时选择

[`kfatbin_pack.c`](../../projects/kudacc/src/kfatbin_pack.c) 把逐目标镜像
 wrap 进一个 `KFAT` 容器：一个 header 加每 arch 一个条目（`arch=87` cubin、
`arch=690` adreno、`arch=71` v3d、`arch=900` rvk），payload 按 8 字节对齐。
加载时 libkuda 的
[`kfatbin_select`](../../projects/kuda/libs/kuda/src/kfatbin.h) 选出匹配当前
后端 `image_arch` 的条目，把 payload 交给既有的 `module_load_image` 路径。
**一份 `.kfatbin` 产物能在 Orin Nano、8gen3、raspi5 与 SpacemiT K3 上跑**
——运行时唯一不同的就是这次选择。

## 31.4 所有目标共用一套参数 ABI

一份源码能喂每个加载器，靠的是一套共享的参数窗口契约：在 kmeta 里声明
一次，所有后端都遵守：

```
声明顺序 (ordinal):  p0:pointer  p1:pointer  p2:scalar  p3:scalar ...
窗口布局 (按 size 对齐): [ p0 : 8B ][ p1 : 8B ][ p2 : 4B ][ p3 : 4B ] ...
                          ^ param_base 0x160 (cubin cbank0 约定)

  nv cubin : KPARAM_INFO offset = 绝对 cb0 偏移 (param_base 0)
             标量 → NV_UNIFORM_BASE_OFF + 反射 dword*4
             指针 → NV_SSBO_BASE_OFF  + 链接后 SSBO 索引*8
  adreno 镜像 : rec.params[ordinal] = 0x160 窗口里的 {offset,size}
              rec.scalars[] 把 p<ordinal> → uniform dword（反射）
              pointer_ordinals[] → launcher 按 VA 绑定的 SSBO binding
  v3d 镜像 : 与 adreno 相同的记录布局（params/scalars/pointer_ordinals），
             另带 launcher 每次发射打包的 gdim/bdim dword 偏移
```

因为每一侧都按**同样的 ordinal/size 规则**排布参数，核心的 `kuLaunchKernel`
参数打包（`launch.c`）把每个参数恰好写到每个 kernel 读取的位置——没有
逐目标的打包代码。这条安静的不变量，才是"统一"不止于口号的原因。

## 31.5 gridDim / blockDim 无需升级格式

`gridDim` 是唯一在各目标上都真正运行时可变的 builtin。codegen 把它发射为
`u_gdimx/y/z` uniform；nv 与 qc 后端把这些 `load_uniform` op 重写成 NIR
`load_num_workgroups`，而每个后端本就从 launcher 填好的 dispatch grid 读取
它：

- **nv**：QMD（Queue Meta Data，队列元数据）的 grid 字段（`c[0][0x0c]`）。
- **qc**：ir3 的 `IR3_DP_CS(num_work_groups_x)` 驱动参数，由 `g2dd` 守护进程
  在每次 dispatch 时填入（`adreno_3d.c`：`dp[0]=grid[0] … dp[3]=3`）。
- **v3d**：完全不重写——CSD 的 QUNIFORM 解释器没有 num-workgroups 槽位，
  所以记录携带反射出的 `u_gdim*`/`u_bdim*` dword 偏移，由 raspi5 launcher
  把重塑后的 grid / 烘焙的 block 形状打进每次发射的 uniform blob（§31.2）。

`blockDim` 同样是运行时值：codegen 发射 `u_bdimx/y/z` uniform，而不用
`gl_WorkGroupSize`（后者会被常量折叠成烘焙的 `local_size`）。nv 后端把它们
重写成 `load_workgroup_size` 并置 `workgroup_size_variable = true`，从
cb0[0x00] 读取发射时的 CTA 形状；qc 后端重写成同一个 NIR op，但保持折叠
常量等于烘焙的 `local_size`（Adreno 后端拒绝变尺寸 blob，launcher 会把每次
dispatch 重塑为 `rec->local_size`）。收益是：这复用了两个目标上*既有*的
grid/block 字段——**无需升级 Adreno 记录格式、无需改发射路径**，`generate.c`
的 v1 镜像也照旧加载。（一个反射细节：`pglc_fe_build_uniform_bindings` 遍历的是 NIR uniform
*变量*，所以 load 重写后 `u_gdim` 仍留在反射里；Adreno 后端在校验 uniform
binding 数量时把它们单独计数。）

## 31.6 这里说的"全自研"是什么意思

这个宣称是具体而诚实的：

- **没有 NVIDIA 专有工具链。** 没有 `nvcc`、`ptxas`、`cicc`，没有 CUDA SDK，
  没有 OrbStack/虚拟机。唯一调用的外部工具是宿主 `cc -E` 做预处理。
- **CUDA 流水线是自研的**：`kfe` 前端、CUDA→GLSL codegen、`kmeta` 旁车、
  nvcc 形态的驱动器、`kfatbin` 打包器，以及逐目标的后端编排，都是项目
  自有代码（`projects/kudacc`）。
- **GLSL→ISA 阶段复用项目自有的在树编译器**——mesa 派生的 `pglcompiler`
  前端，以及图形栈（[27](27-gpu.zh.md)）早已交付的 `nvcompiler` /
  `adrenocompiler` / `v3dcompiler` 后端。它们是 vendored 的开源树（保留上游许可证）；
  kudacc 贡献的是 CUDA 专属前端与围绕它们的元数据驱动打包，而非一个
  从零写的 ISA 发射器。

所以"跨平台编译、全自研"的意思是：**一个自建的 CUDA 前端加一个中立 IR，
驱动项目自有的着色器编译器，为三个 GPU 家族发射二进制，回路里没有任何
专有东西。** 加一个目标是新增一个后端可执行文件，而不是新增一个前端——
V3D 后端（§31.2）正是这样落地的，复用图形栈早已交付的 raspi5
`v3dcompiler`。

## 31.7 构建、测试与当前验证状态

仅宿主 clang/gcc；kudacc 是宿主工具，**不**属于 EwokOS 目标镜像。

```sh
make -C projects/kudacc            # bin/kudacc + kudacc-nv + kudacc-qc + kudacc-v3d + kudacc-rv
make -C projects/kudacc test       # 宿主套件: kfe / scope / codegen / pack / contract / rv_contract
make -C projects/kudacc check-ops  # 对全部四个目标编译 ops_all.cu + 校验产物
make -C projects/kudacc check-passes  # RV 优化 pass 命中/健全性 CI 断言
make -C projects/kudacc check-rv   # RV 端到端 QEMU 验证（VLEN 1024 与 256）
projects/kuda/scripts/build_kfatbin.sh   # 重新生成 cubin/ops.kfatbin
```

### 产物落在哪里——宿主工具，不在设备 rootfs

kudacc 在**宿主**（macOS/Linux）上构建并运行。它被刻意排除在
`projects/Makefile` 的 `DIRS` 之外，所以从不进入 ARCH/HW 目标菜单、
交叉编译的 build-all，也不进入设备 rootfs / SDK staging 树
（`system/build_<ARCH>/<HW>/`）。**rootfs 里根本没有 `kudacc` 命令**——
别去那里找。

- **命令 → `projects/kudacc/bin/`**（`kudacc`、`kudacc-nv`、`kudacc-qc`、
  `kudacc-v3d`、`kudacc-rv`，以及 `test_*` / `verify_*` / `ops_coverage`）。
  整个 `bin/` 都被 **gitignore**，是本地构建产物、不入库。驱动器在*自身
  旁边*定位各后端（`exe_dir(argv[0])`），所以这些可执行文件必须放在一起。
  在宿主上构建并调用：`make -C projects kudacc`，然后
  `projects/kudacc/bin/kudacc …`。
- **GPU 镜像是数据，不是 rootfs 可执行文件。** 输出写到 `-o` 路径
  （默认当前目录下的 `<输入基名>.kfatbin`）；`-keep` 会把
  `.i/.kmeta/.glsl/.cubin/.q8b` 中间产物留在当前目录，否则它们放在私有的
  `/tmp/kudacc.XXXXXX` 里、退出时删除。`check-ops` 写到
  `projects/kudacc/bin/ops-check/`；`build_kfatbin.sh` 重新生成出厂的
  `projects/kuda/cubin/ops.kfatbin`。
- **在设备上**，`libkuda` 的 `kfatbin_select` 按后端 arch 选中对应条目，
  送入既有的 `module_load_image` 路径——镜像在加载时作为数据被消费，
  而不是作为命令安装。

**今天已验证的（M1）：**

- 整个在树算子 TU 在**两个全覆盖 GPU 目标**（nv/qc）上都能编译，
  **0 个翻译单元失败**，包括
  `gridDim` kernel 以及此前较难的（`attention_decode`、`ssm_conv_silu`、
  `gdn_step`）。按宏配置分档的核名单（默认 67 核、交付配置 85 核）及其
  发射/拒绝/失配口径见 §31.9（extensions 合并后默认名单为 81 核并集）。
- `bin/verify_kmeta` 对旁车判定 §31.10 语义契约（C01–C15）；`check-ops`
  在逐目标校验器之前先对 58-kernel ops TU 跑它，同一检查器还在生产者与
  三个 GPU 后端两端 fail-closed 把关。
- `bin/verify_rvmeta` 对 rvmeta 旁车判定 RV 语义契约（R01–R12）；
  `check-ops` 对 ops TU 跑它，同一检查器还在 `kudacc_rv_sidecar`
  与 `kudacc-rv` 两端 fail-closed 把关。
- `bin/verify_multi` 用**真实的** `projects/kuda` `cubin_parse` 解析 cubin，
  检查每个 kernel 的 text/reg/exit/参数窗口适配。
- `bin/verify_q8b` 把 Adreno 镜像对照 qcom8gen3 加载器（`image.c
  q8b_module_parse`）的精确结构契约校验；`gridDim` kernel 显示出已预留的
  驱动参数（`dp=0/4`），证明 `load_num_workgroups` 重写生效。
- `bin/verify_v3d` 复刻 raspi5 加载器的结构校验（`image.c
  v3d_module_parse`），并在给定旁车时双向交叉核对 V3D 子集策略：每条
  记录都能在旁车里解析，每个在子集内的旁车 kernel 都在镜像里。
- `--target all` 产出一个携带所有已构建条目的 `ops.kfatbin`。
- **V3D 路径已在 raspi5 上板级验证**（2026-12-16 实测，2026-12-26 刷新；
  完整日志见
  [raspi5 基准指南](../benchmark/raspi5-kuda-step-by-step.zh.md)）：当前
  55 核 `ops.v3d`（略去 19 核，218844 B，md5 `8c409ba4…`，新增无共享内存的
  `argmax_f32_parts` 孪生核）通过板上套件；2026-12-26 复测子集 `llm --selftest`
  为 **qwen35 432 PASS / 0 FAIL** 与 **llama+gemma4+qwen3 700 PASS / 0 FAIL**，
  MTP 投机起草已启用；而 39 核的 2026-12-16 基线通过 `/bin/kuda_vec_add`
  （独立 CPU 参照，含 q6k pad 整字加载孪生核，
  `RASPI5 V3D KUDA vec_add PASS`）与 `/bin/kuda_graph`
  （`RASPI5_V3D_GRAPH_OK`），`llm --selftest` 在
  14 个模型家族上 **0 FAIL / 504 PASS**（量化 logits 对 double 参照
  max_diff ≲ 1e-3，容差 2e-3）；流式 `vec_add` 多核 CSD 发射（`csdsgid`）
  实测约 11.1 GB/s；小型合成模型在下述 q6k pad 重排、多核发射与
  字索引修复 + attention 在线 softmax 后解码约 **23.4 tok/s**
  （prefill 约 39.1 tok/s）。
- **Adreno 路径已在 8gen3 上板级签核**（2026-12-17 实测，见
  [q8b 基准指南 §5.4](../benchmark/q8b-kuda-step-by-step.zh.md)）：
  kudacc 编译的 68 核 `ops_all.q8b` 加载成功，`llm --gen-ids` 32 token
  贪心输出与 generate.c 基线镜像**逐位一致**；合成模型（4 层 llama
  bench_c256）pp/tg 追平并反超基线（kd24：pp 1202.65 / tg 637.78 vs
  基线 1189.66 / 633.63 tok/s；extensions 合并后复测持平）。完整 68 核
  镜像要求系统 g2dd/adreno 程序槽表 ≥68（2026-12-17 起 64→128）。
  2026-12-18 以 72 核镜像（新增 4 个可选融合 AN 核）复测：pp 持平
  （1204.92 vs 1206.15）、tg +0.6%（639.62 vs 635.66）——12-17 的 pp
  优势是热偏差/跑序伪影。可选 decode 杠杆：`LLM_SPEC=1` lookup 投机
  （bench tg +18%，id 逐位一致）与 regime 门控的 `LLM_QC_AN=1` 融合
  （仅 `KUDA_Q8B_SYNC=1` / `KUDA_Q8B_BATCH=0` 下 tg +33%，批处理驱动下
  拒绝启用）；见
  [q8b 基准指南 §5.5](../benchmark/q8b-kuda-step-by-step.zh.md)。
- **RV 路径的数值验证不需要硬件**：`make check-rv` 编译真实算子 TU
  加 57 个自定义 CUDA kernel
  （[`tests/test_rv_custom.cu`](../../projects/kudacc/tests/test_rv_custom.cu)），
  在 `qemu-riscv64` 上以 VLEN=1024（A100 档位）与 VLEN=256（X100 档位）
  运行 [`verify_rv`](../../projects/kudacc/tests/verify_rv.c)，含
  `--strict-fp32` 构建与通用 `riscv64` 构建；
  [`check_rv_passes.py`](../../projects/kudacc/tests/check_rv_passes.py)
  断言优化 pass 真实命中。在 K3 板上，
  [`k3_rvk_check`](../../hardwares/spacemit/k3/system/libs/kuda/test/k3_rvk_check.c)
  在 8× A100 核上对同一批镜像复验，逐算子误差检查加微基准
  （`K3_RVK_CHECK_ALL_PASSED`）；`projects/llm` 已在编译模块上跑
  GGUF 推理。

**仍在开发/验证中的：**

- **Adreno 一侧的真模型速度指标尚未板上实测。** 设备数值等价已板级签核
  （2026-12-17：68 核镜像贪心 id 与 generate.c 基线逐位一致，合成模型
  pp/tg 追平并反超基线，见上文与下方追平战役）；板上目前只有 4 层合成
  模型，1B 级真模型的速度对比仍待测。`check-ops` 本身证明的是*编译流水线
  与加载器契约*，不是芯片上的数值等价。
- **M2 — 宿主编译 + 发射 lowering** 尚未实现：编译宿主侧、把
  `<<<grid,block,smem,stream>>>` lowering 到 `kuLaunchKernel`、生成内嵌
  kfatbin 的注册 ctor，以及在 driver API 之上的 cudart 风格桩。
- **M3 — 更广的语言覆盖**：通用模板/有限重载（常量整型模板已落地）、
  fp16 算术、`-ptx` 发射、WMMA/HMMA、更多 arch、多 arch `-gencode` 条目。

### GA10B 签核背后的算子对拍战役（2026-12-14）

上面的板级逐位一致，是一连串编译器与 kernel 修复换来的，均已合入
`projects/main`：

- **补齐整个 llama 算子集的语言覆盖**：kfe 常量整型函数模板、硬件
  `subgroupShuffle*` lowering（不再用 shared scratch）、运行时 `blockDim`、
  早退 `__device__` 辅助函数，以及 `KUDACC_PORTABLE` 标量 q4k/q6k 分支，
  让量化 GEMV 不依赖内联 PTX `mma` 快路径也能编译。
- **量化推理对拍**：修正 tensor 内联 PTX lowering 与动态 SSBO 选择、修复
  Q4_K/Q6_K 分段累加，补齐设备 router/indexer kernel，并把 Llama 发射形状
  控制在后端上限内。
- **数学算子逐位一致**：融合 FMA 贯穿前端保留、GELU 与 LayerNorm 求值顺序
  对齐参考档——opseq 套件达到 85 OK / 0 FAIL / 7 SKIP，完整 Llama 基准对照
  nvcc 通过。
- **带符号亚字读取**：int8/int16 SSBO 读取现在做符号扩展（`uint8_t*` 权重
  缓冲转成 `const int8_t*` 此前会把负权重解码成 +128..+255），并修复半字
  移位、掩码优先级与 `elem_kind` 映射，新增 `subword` 回归测试。
- **kudacc 路径的 warp-32 归约**：`q8_0_gemv` 与 `q5k_gemv` 从每行一线程
  （每 32 个发射 lane 有 31 个空转）改为每行一 warp 的 `__shfl_down_sync`
  归约，与 nvcc 分支一致。

编译器之外，KUDA 层还新增了宿主 **M0 46-API 一致性套件**
（`kuda/tests/host/test_m0_conformance.c`）、KUDA 镜像与宿主 LLM 模拟器的
可复现 out-of-tree 构建，以及 kudacc 源码的 Apache-2.0 SPDX 对齐。

请把当前状态当作一个更大、仍在演进的 nvcc 兼容工程里，一个可工作的 M1
设备编译器——所有目标均经宿主验证，GA10B、raspi5、Adreno 690、Strix Halo
与 Apple M4 已板级验证。

### raspi5 V3D kernel 优化战役（2026-12-16）

上面的板上数字，伴随着一轮针对可移植算子的 kernel 级优化战役，全部在
实体 Pi 5 上做了 A/B 验证（测量日志：
[raspi5 基准指南 §5](../benchmark/raspi5-kuda-step-by-step.zh.md)）：

- **Grid 塌缩**（`// v3d_grid_stride`）：CSD 每个 workgroup 固定约 0.9 µs
  的建立开销，让数千 group 的发射慢如爬行（约 2.5 GB/s）；塌缩成 24 个
  常驻 workgroup（每 QPU 2 个）后 `vec_add` 达到约 8.99 GB/s，逼近约
  9.9 GB/s 的 TMU 流式上限。
- **q4k 整字加载 + 仿射因式分解**（`KUDACC_PORTABLE`）：144 字节的 Q4_K
  超块是 4 字节对齐的，于是 dequant-dot 每块读 1 个 `uint4` 头 + 8 个
  `uint4` 量化字（36 次字加载，对比约 150 次逐字节抽取），配运行时边界
  的滚动循环，让同一时刻只有一个 `uint4` 存活（展开的循环体在 V3D 上会
  溢出到 TMU scratch）。仿射因式分解（`ds*sum(q*x) - dm*sum(x)`）省掉
  逐权重的 scale 乘法。算子级 A/B（两份仅 `q4k_gemv` 不同的 37-kernel
  镜像）：三个形状分别 **+5.3% / +5.1% / +3.7%**；小型合成模型解码
  11.07 → **11.20 tok/s**（+1.2%，与 `--prof` 归因吻合）。仿射分解
  保留在部署镜像中；spill = 0 B。
- **q6k——经 212 字节 pad 重排解决。** Q6_K 原生 210 字节步长只有 2 字节
  对齐；在原生布局上做整字加载 + funnel 重对齐实测*回退* 0.43 → 0.32
  GB/s（运行时移位让 TMU 操作翻倍），单独 hoist scale 中性——两者均已
  回退。解法改为动布局：引擎在上传时把每个 210 字节块重排成 **212 字节
  块**（补 2 个零字节，212 = 4×53），新的 `q6k_gemvw`/`q6k_roww` 整字
  加载孪生核按整 `uint32` 字读取、无需重对齐（rolled quad 循环、同一
  时刻 3 个量化字存活、spill = 0 B；权重字节 +0.95%；`LLM_Q6PAD=0`
  开关）。板上 ABBA A/B：gemv q6k **0.43 → 1.06 GB/s（2.47×）**，解码
  **11.18 → 15.46 tok/s（+38%）**，prefill 15.8 → 23.33 tok/s（+47%），
  q4k 对照平在 0.97 GB/s。39 核 pad 镜像为部署默认。
- **战役暴露的一个 V3D codegen 隐患**：可移植路径会丢掉作用于 `uint32`
  表达式的 `(int8_t)` 窄化 cast 的符号扩展——取出的字节保持无符号，
  于是第一版 pad 构建在主机 C/sim 上正确、只在板上数值出错（selftest
  419/85）。把 scale 字节当无符号的主机故障模型精确复现了设备输出；经
  `(const int8_t*)` 指针的有符号加载不受影响。核内以算术符号扩展绕过
  （`v - ((v & 0x80) << 1)`，`q6k_sc_w`），`kuda_vec_add` 新增 15 个板上
  差分用例，让这类误编译在 selftest 门之前就被抓住。编译器侧修复仍未
  完成。

### raspi5 V3D：多核发射 + 编译器修复 + 在线 softmax（2026-12-17）

上述战役的延续，全部在真机 Pi 5 上 A/B 验证（测量日志：
[raspi5 基准指南 §5.8–5.9](../benchmark/raspi5-kuda-step-by-step.zh.md)）：

- **多核 CSD 发射（`csdsgid`，驱动侧，默认开启）**：CL 路径原编码 CFG3
  `MAX_SG_ID=0`，grid-stride workgroup 被串行在单核上；按精确 supergroup
  数编程后 q4k_gemv 1.02 → **1.48 GB/s**（1.46×），小模型 decode
  15.37 → **18.6 tok/s**（+21%），prefill 23.10 → 30.8 tok/s（+33%），
  vec_add 9.44 → 11.1 GB/s。运行时开关 `devcmd /dev/g2d csdsgid <0|1>`，
  完全可逆。
- **编译器字索引修复（`emit_wi`）**：整字索引 lowering 把每个偏移常量除以 4，
  前提是字节根指针；浮点根算术（q4k 字点积 x 窗口）的发射索引只有正确值
  的 ¼——只在板上数值损坏。快路径按根指向字节数 == 1 门控后，q4k 字点积
  可从源码复现：独立 **2.12 GB/s**，decode profile 中 1.40 → 1.89 GB/s。
- **attention 在线 softmax**：`gqa_head_scalar` 把 max 与 exp-sum 两遍融合
  为一次运行式 (m, sum) 更新——K 点积三遍减为两遍，rescale 纯标量
  （不保留会溢出到 TMU scratch 的 hd 宽累加器）。attention
  4095 → **3194 us/call（−22%）**。
- **已交付**：合并镜像（改名前核源码 + 修复后编译器，md5 `182935e0…`）
  通过 vec_add + selftest 504/0/0；同启动周期 ABBA decode
  18.65 → **23.4 tok/s（+25.5%）**，prefill 30.85 → **39.1 tok/s（+26.7%）**，
  可逆。HEAD 的核改名（`q4k_gemvr8s1`、去掉 `q6k_gemv`）仍与引擎名字契约
  不兼容——对齐是待办。

### Adreno 690 q8b 追平战役（2026-12-17）

Adreno 一侧的板上签核同样伴随一轮 kernel 级优化战役：kudacc 编译的 q8b
镜像从最初 tg 85 / pp 97 tok/s（标量 portable 形态）追平并反超 generate.c
手写基线（同板交替 A/B，合成模型 bench_c256）：

- **批量核 QC 协作移植**：q4k_gemvc3（8 行/组分段 3 列）、q6k_gemvc3
  （32 行/组 3 列）、q4k_gemv3x2（双 warp 4 行 2 列融合 QKV）从标量
  portable 形态改为 workgroup 协作形态，prefill 调用数与基线对齐
  （q4k 3564→1884、q6k 1528→856），pp 694→1173 tok/s。
- **store 整字 hoist**：glsl.c 的 4 字节对齐 store 改整字索引发射——
  `(X*4)/4` 的移位对在无符号回绕语义下 NIR 折不掉，既冗余又阻断
  连续 store 向量化；修复后 rmsnorm/emb 单次耗时反超基线。
- **attention 协作形态**：attention_decode_gqa/gqa_rows 移植 64 线程/组
  两级归约（scores[2048]+red[64]+red2[8]、8 宽点积、4 宽 V 累加），
  通用核以 `#ifndef KUDACC_QC` 包裹。kd24 镜像同板 A/B：**pp 1202.65 /
  tg 637.78 tok/s vs 基线 1189.66 / 633.63**，双指标反超，贪心 id 逐位一致。
- **extensions 合并与 64-slot 上限解除**：kudacc-compiler-extensions 分支
  合入 main 后镜像增至 68 核，触发 adreno/g2dd 共享程序槽表 64 上限
  （kuModuleLoad unspecified launch failure）；两处上限同步 64→128
  （`ADRENO_3D_MAX_PROGS` / `G2DD_PROG_OWNERS`）并重建部署 g2dd 后，
  完整 68 核镜像加载成功、贪心 id 逐位一致、与 64 核裁剪版 bench 持平
  （4 个额外核均为 llm opt[] 可选核，零开销）。
- **decode 战役（2026-12-18）**：`q4k_gemv2` 二级归约修复（累加全部
  8 个 lane-quad）；f32 gemv 的 warp-per-row QC 门（`gemv_f32`
  1.56→40.43 GB/s，25.9×；端到端 pp/tg 不变——量化热路径已贴带宽墙）；
  bench/gen-ids 支持可选 `LLM_SPEC=1` lookup 投机（tg +18%，id 逐位
  一致）与 regime 门控的 `LLM_QC_AN=1` 融合 decode（sync/defer 驱动
  regime 下 tg +33%，批处理下拒绝启用）；镜像增至 72 核，对基线
  pp 持平 / tg +0.6%（指南 §5.5）。
- **遗留**：`KUDACC_DIV_SHFL` / `KUDACC_TENSOR` 宏配置的 nv 侧编译存在
  预存 GLSL 前端失败（向量 `?:` 条件），已归因为 extensions 分支预存
  问题，与合并无关；真模型（1B GGUF）速度板上未测。

### Apple M4 目标：已上板验证（2026-12-30）

70 核 `ops.m4`（`KFAT` 包装内 915258 字节的 `m4k` 载荷，md5
`57a3f33b…`）现已**板上实测**：板上 `kuda_vec_add` CPU 孪生套件通过，
`llm` 解码路径在 AGX 上以逐位一致的 token id 运行，合成解码形状
（E=1024、L=4、KV=4、HD=64、FF=4096、V=4096、CTX=256）下 tg127 达
**204–206 tok/s**、pp128 达 **215.8–218.2 tok/s**——相对未优化的
28.19 tok/s 起点提升 **7.2 倍**。构建、部署、预期结果与完整 ABBA 验证的
优化阶梯见 [M4 benchmark 指南](../benchmark/apple-m4-kuda-step-by-step.zh.md)。
真模型（1B GGUF）的板上速度仍未实测。

**kernel 覆盖。** M4 的 kllm 构建设 `-DKLLM_SHARED_OPS=1`，它强制
`amd_ = true`，因而走与 Strix Halo **同一条** shared-ops 绑定路径。该
分支查找 **125** 个不同的 kernel 名——15 个必需 `LOOKUP` 加 110 个可选
`LOOKUP_OPT`——其中 **22** 个存在于 `ops.m4`。15 个必需项全部解析成功，
所以初始化通过；而 AMD 的融合快路径（`q6k_gemv_v2_*` 阶梯、
`q4k_gemv_res*`、`q4k_gate_*`、`q4k_qkv_norm_rope*`、
`q4k_gemm_bt*` / `q4k_gemm_wmma*`、`prefill_*`、
`attention_prefill_gqa_h64`、`attn_o_fuse`、`q4k_gemv16` / `q6k_gemv16`……）
都是 `LOOKUP_OPT`，优雅缺席，kllm 静默走未融合回退。AMD 翻译单元带 138 个
kernel，M4 TU 只有 95 个；其中 56 个仅在 `KUDACC_AMDGPU` 下存在。

**优化战役。** 7.2 倍来自把串行的单线程归约替换为子集合规的拆分核，
每一步都经 ABBA 实测并以 token id 逐位一致为门（指南 §5.2）：

- **split-K 量化 GEMV**（`q4k_gemv_sk` / `q6k_gemv_sk` + `gemv_sk_red`）：
  28.19 → 98.58 tok/s（+250%）。基础 `q4k_gemv` / `q6k_gemv` 函数体是
  一线程一行；把 K 拆到多线程再归约部分和，正是在无共享内存、无 shuffle
  的前提下释放 AGX lane 的关键。
- **拆分 rmsnorm + 分块 argmax**（`rmsnorm_ss`/`rmsnorm_inv`/`rmsnorm_apply`、
  `argmax_f32_parts`）：→ 约 112.5 tok/s。
- **残差加法走 `vec_add` + 拆分 norm**（替换串行 thread-0 的
  `add_rmsnorm`，每 token 8 次、约 3.2 ms/token）：→ 190.20 tok/s（+69%）。
- **拆分 softmax**（并行 exp + 升序串行求和，逐位一致）：
  → 204.45 tok/s；最终干净构建 204.18–205.96。

已测试并否决（指南 §5.5）：64 路 split-K（在真实 FF=4096 形状下中性）、
多行 GEMV x 复用（两个变体都回退）、`LLM_SPEC` prompt-lookup 投机
（此负载下 0 次命中）。

**基础函数体长什么样。** 逐 kernel 看预处理后的 M4 TU（这些是 kllm 绑定的
回退核；`llm` 路径绑定上面的拆分变体）：

- `q4k_gemv` 在 `KUDACC_PORTABLE && !KUDACC_RV` 下取 `q4k_row_dot_w`
  函数体——一个 `uint4` 头加 8 次 `uint4` 量化加载加 4 个累加器——所以
  **加载是向量化的**；缺的是跨 lane 协作，不是向量化。`q4k_gemvr8s1`
  是该函数体的逐字节重复。
- `q6k_gemv` 仍按 210 字节块布局逐字节走（28698B）。212 字节 pad 的整字
  加载孪生核 `q6k_gemvw`（12794B）**确实**被发射，但 shared-ops 路径从不
  绑定它——`q6k_gemvw` 在 `kuda_backend.cpp` 里一次都没出现。
- f32 `gemv` 是彻底标量、单个累加器（1202B）——而 AMD 构建拿到的是同一个
  函数体，因为它的门禁只排除 RV/QC/VK。

**发射几何。** `amd_` 路径对 Q4_K 取 `warps = rows`、`blk = 128`、
`wpb = 4`、`max_blocks = sms × 7`。M4 BSP 把
`MULTIPROCESSOR_COUNT` 硬编码为 10，于是 2048 行时：`warps = 280`（被
封顶）、`grid = 70`、`block = 128`——8960 个线程做 2048 份工作，
**lane 利用率 22.9%**，70 个 workgroup 而其实 16 个就够。运行时的归一化
让这**安全**，而非**高效**；`llm` 的拆分核改按子集调好的形状发射。

**发射次数与批处理。** BSP 把发射延迟进每上下文的批，一次 `KLLM_SUBMIT`
固件 Work 最多链 195 个 job（[28.6](28-kuda.zh.md)）：逐 launch 提交实测
每次往返约 1.4 ms，而批处理后的边际成本仅 **~6.3 µs/job**。`llm` 解码每
token 约 123 次发射（实测 12778 次发射 / 104 token），批进大约每 token
一次往返——批处理正是让这条解码路径可用的前提。

**roofline。** 实测 `vec_add` 墙为 35.3–53.9 GB/s（随形状而变），而量化
GEMV 核的有效权重带宽约 15–17 GB/s——是 ALU/占用率受限的反量化点积，
不是拷贝墙。GEMV 占 token 的约 80%；对拷贝 roofline 剩余的约 2 倍余量
已用多行 x 复用进攻并被实测证伪（两个变体都回退）。在 Apple9 子集
（无共享内存、无 shuffle）与这一核族内，204–206 tok/s 是实测最优。

**对照 Strix Halo。** AMD 的板上数字（Llama-3.2-1B-Instruct Q4_K_M 上
247.3 tok/s，正好贴其 196.4 GB/s 拷贝 roofline 的 100%）是真 1B 模型；
M4 的 204–206 tok/s 是小得多的合成解码形状，两者不可直接相比。M4 实测
真正澄清的是旧静态推算的输入：每次发射的往返开销已被批处理摊薄
（~6.3 µs/job），而主导差距的是串行归约瓶颈——不是发射通道。同口径的
真模型对比要等板上 1B 实测。

## 31.8 从第一天起就形似 nvcc 的 CLI

驱动器接受 nvcc 的设备编译面，让既有构建行以最小改动迁移：
`-o/-I/-D/-U/-E`、`-std=c++11/14/17`、`-arch=sm_87`、
`-gencode arch=compute_87,code=sm_87`、`-cubin`、`-fatbin`，外加 kudacc 扩展
`--target qcom8gen3|orin.nano|dgx.spark|raspi5|riscv64|spacemit.k3|strix.halo|vulkan|apple.m4|gpu|all`
（默认 `all` = nv + qc + rv + v3d，构建了 `kudacc-rv` 时自动追加 RV 条目；
`strix.halo`、`vulkan` 与 `apple.m4` 是独立的单目标路线）、`--kfatbin`（默认的
多 arch 模式）与 RV 路径 flag `--rvk`、`--rv-march=<isa>`、
`--strict-fp32`、`--trace-passes`。良性 flag（`-lineinfo`、`-G`、`-w`……）警告并忽略；改变
语义的 flag（`-use_fast_math`、`--fmad=false`、`-ftz=true`……）与宿主阶段
flag（`-c`、`-rdc=true`、`-ptx`……）**带诊断拒绝**。完整矩阵见
[kudacc README](../../projects/kudacc/README.md)。

"100% nvcc" 是一个分阶段目标，而非 M1：CLI 与 phase 模型从一开始就是
nvcc 形态，于是覆盖面可以增长而无需返工。

## 31.9 能力声明与 NVIDIA 方言（审计修订；P0–P3 已落地，P2 ABI/P4 部分推进，P5 整数原子已落地）

**状态：2026-12-14 审计后方案，基线与名单（P0）、所有权诊断与目标契约（P1）已实施，
P2 目标布局单一来源／缩窄显式化／逐目标独立所有权、P3 逐目标 profile（ES 3.20）均已实施；
P4 起步（shuffle mask/width 按可证明性分档并声明）。
P5 的整数 SSBO 原子已落地并真机逐位验收（2026-12-15）：`nv_atomg` 原有三处位域错值
（opcode 应 0x3A8 而非 0x9A8、`.E` 在 bit72 而 [73:77] 是 sz、bit91 属 opcode 而非 addr64），
据 sm_87 指令规范 ENCODING 段修正后 `atomic_hist OK (bit-exact)`，codegen 的
`decline:atomics` 门控随之移除、两份核名单同步改 emit。
P2 的 int64/fp64 真实 lowering、P4 其余、P5 其余与 P6/P7 各阶段未落地。** 继续自研 kfe，分阶段扩展 CUDA/C++；
GLSL 是唯一跨后端交换语言，内部允许使用 NIR。证据与验收见
[基准文档 §8.15](../benchmark/orin-nano-step-by-step.zh.md)，设计章节见
[论文 §11](../papers/kudacc_paper_zh.pdf)。下述分层方言与 profile 切换仍为目标设计，
不代表现有实现能力。

补记（2026-12-15）：落地时漏改了**能力声明本身**——`backends/nv/main.c` 仍写着
"Atomics: no codegen emission at all"，`--caps` 里 atomics 四维全 0，与已真机逐位验收的
事实矛盾。现已按证据改正：orin.nano 的 atomics compiler/runtime/tested 全 1（依据是
覆盖门断言双目标发射 + 板端 `atomic_hist OK (bit-exact)`），qcom8gen3 只置 compiler=1
（能发射但无板可验，runtime/tested 保持 0）。`test_kcaps.sh` 原来把 atomics 归入
"只有硬件位、不得声称实现"的集合，该断言已改为**正向要求原子声明必须有真机验收支撑**，
并保留 int64/fp64/fp16/wmma 的不得越 claim 检查。浮点原子仍带归因 decline。

同一轮还查出第二处同类过期：`inline_ptx` 声明 compiler=0、注释写"kfe rejects inline asm"，
但 `kfe_parse.c` 实际接受**三种** mma.sync 模板（m16n8k64 u4/s4、m16n8k32 u8/s8、
m16n8k32 s8/s8）并 lower 成 IMMA，其余模板显式报错。该白名单子集正是量化 GEMV 的执行
路径且已真机逐位验收，故置 compiler/runtime/tested 全 1，注释写明是白名单子集而非通用
PTX。`wmma` 保持 compiler=0——mma.h 仍是 stub，C++ API 确实没有。另核对 `--report`：
81 emit / 1 decline，且该 decline 带归因（attention_decode_gqa3 shared 68608 > 48KB），
"不得静默 decline"成立。

补记（2026-12-15）：`__threadfence()` 已端到端落地。kfe 识别该 builtin，codegen 发
`memoryBarrierBuffer()`，NV 后端在 `nir_intrinsic_barrier` 里按"execution scope 为
SCOPE_NONE、memory scope 为 SCOPE_DEVICE"发 `MEMBAR`。`nv_membar` 编码器本就存在但
无人调用。编码已对 nvcc sm_87 逐位核对：opcode `0x992`、device scope=**2**、
`__threadfence_block` 为 CTA scope=**0**、标志位全清；kudacc 控制位以下与 nvcc 完全一致。
非 device 的 memory scope 显式报错而非发错 scope。能力词表新增 `threadfence` 特征：
orin.nano 置 hw/compiler/runtime/**tested**，qcom8gen3 只置 hw/compiler（ir3 自行 lower
设备级内存屏障，无板可验故 tested 保持 0）。

**真机验收已补齐（同日）**：新增 `fence_probe` 核——每线程写 `p[t]`、`__threadfence()`、
`__syncthreads()`，再读同伴槽位 `p[t^1]`，使读依赖写的全局可见性。opseq 新增该用例，
同时比对宿主参考与 nvcc，**GA10B 上两侧均 bit-exact**，全套从 86 OK 升到
**87 OK / 6 已知发散 / 7 SKIP**。nvcc 参考镜像用同一 TU 重建以带上该核（否则 A 侧 SKIP）。
契约测试对两侧都加断言，防止再漂移。覆盖门 33 项全过。



### 已落地：kcaps 声明、预期核名单与失败即整体失败

`src/kcaps.h` 是三个机器可读面的共同词汇：后端 `--caps` 导出目标身份、布局/ABI、
资源上限与逐能力四维状态（硬件具备／编译器已实现／运行契约可用／测试已验证），
`--report` 逐核记录发射或拒绝及原因，`--expect` 读入预期核名单。driver 通过
`--caps` 转发后端声明保持单一来源，不自行复制常量。

名单独立于 sidecar：driver 直接扫描预处理文本里的 `__global__`，因此前端静默跳过
或 codegen 拒绝都无法掩盖缺核。kfe 记录被丢弃声明的核名与诊断，codegen 输出逐核
拒绝原因，后端拒绝必须归因到已声明能力，否则硬错误。任一请求核未发射、拒绝原因
与名单不符、名单含不存在的核或漏登记核，整次编译失败且不写出容器。不带 `--expect`
时默认严格：TU 内每个核都必须在每个请求目标上发射。

`ops_all.cu` 的名单落在 `projects/kuda/scripts/ops_all.kernels`（本轮审计时 67 核：
NV 53 发射／14 登记拒绝，QC 54／13；extensions 合并后重生成，默认名单为 81 核并集：
NV 62 发射+1 失配+18 拒绝，QC 66+2+13，被宏裁出某目标 TU 的核登记 decline:preprocess）。`verify_multi` 由"输出是 sidecar 子集"改为精确集合相等。
验收：`make check-ops` 含 `test-coverage`（7 个门控用例：1 正例 + 6 负例，负例篡改名单
必须失败且不出容器；另 3 个缩窄声明用例）与 `test-kcaps`（声明 ABI 与 kmeta 常量一致、
warp32 与物理 subgroup 分开、硬件位不冒充已实现）。该轮产物与改动前逐字节一致。
真机 e2e（复位后同一电源周期）：opseq 全套 85 OK 全部 bit-exact／0 FAIL／7 SKIP
（7 个均为既有空转用例），llm 64 tok 四次 decode 19.22／19.26／19.25／19.25 tok/s、输出连贯。

### P2 第一步：目标布局单一来源，缩窄不再静默

`kmeta.h` 增加目标标量 ABI 常量（指针／size_t／int64／fp64 均 8 字节），kfe 的
`base_size`/`kfe_type_size`/`kfe_type_align` 与 codegen 的 `type_bytes` 一律取这些常量，
不再用宿主 `sizeof`——此前 kfe 按 8 字节排帧而 codegen 按 4 字节算步长，两者会分叉。

int64/fp64 仍无 lowering 通路，但 `(size_t)` 偏移与 `double` 累加在约 20 个已上板
bit-exact 的算子里普遍存在，一律拒绝会造成大面积能力回退。因此保留 32 位映射，
但把缩窄记入 `gctx.narrow` 并逐核输出「declared width narrowing」诊断，由 driver 打印、
`test-coverage` 断言（size_t 与 double 必须声明、纯 32 位核不得虚报）。缩窄从此是
显式声明的决定，而非静默改宽。该步产物仍逐字节一致（`a02d9276`／`8a840a37`），
交付档仍复现 `a4fd7b8b`。

### P2 第二步：逐目标独立所有权

driver 不再"解析一次、发一份 sidecar、喂两个后端"。每个请求目标各自走
kfe 解析 → 语义 AST → codegen → sidecar → 后端，互不共享：kfe/codegen 在 hoist 时
原地改写 call 节点，共享 AST 会让一个目标的 lowering 渗进另一个目标的产物。
sidecar 落为 `<base>.nv.kmeta` / `<base>.qc.kmeta`，report 与产物同样逐目标；
覆盖门控按目标各自的 AST、拒绝名单与 sidecar 判定。单目标构建只产出自己那份。
`test-coverage` 两个用例断言双目标各自成套、单目标不泄漏另一目标文件。
该步为 P3 逐目标 profile 的前置（profile 分歧必须有独立所有权才可能），
产物仍逐字节一致，`make check-ops` 12 用例全绿。

### P3：逐目标 profile 已接通，desktop 450 被 vendored 前端结构性挡住

前端新增 `pglc_fe_compile_compute_profile(src, opts, version, is_es, max_ssbo,
max_ssbo_block, ...)`，原 `pglc_fe_compile_compute` 委托为 (310, true, 0, 0)，
图形路径行为不变。profile 入口在 `shaders_create` 之后按参数覆盖 SSBO 上限：
desktop 分支会把绑定数/块大小打回 4/4096，而基础 init 是 8 / 128 MiB，
所以任何 desktop 尝试都必须显式覆盖，不能只改版本号。

**方案里的"NV desktop 450"当前不可达**：`mesa/src/mesa/main/context.h` 的
`_mesa_is_desktop_gl_core`/`_mesa_is_desktop_gl_compat` 都在 `#if HAVE_OPENGL` 内，
`#else` 直接 `return false`；而 HAVE_OPENGL 在整棵 pglcompiler 树、其 Makefile、
mesa/include 与两侧 host_config.h 中均未定义。于是 desktop 版本表分支永不进入，
即使 context 传 `API_OPENGL_CORE`、`GLSLVersion=450`，发 `#version 450` 仍报
"Supported versions are: 1.00 ES, 3.00 ES, 3.10 ES, and 3.20 ES"。这是编译期裁剪，
不是参数问题；要 desktop 必须定义 HAVE_OPENGL 并补齐未 vendored 的 desktop 路径。

因此两个目标都切到 **ES 3.20**（该前端支持的最高 ES profile）。codegen 按
`target_run.profile` 发 `#version`，kcaps 增 `language.glsl_profile` 声明，
`test-kcaps` 逐目标断言声明与实发 `#version` 一致。ES310→ES320 对当前子集是纯语言
入口推进：产物逐字节不变，印证"切 profile 只开放语言入口，不自动实现数值或硬件能力"。

### P4 起步：warp shuffle 的 mask/width 不再静默丢弃

`__shfl*_sync(mask, var, lane, width)` 此前只发 `subgroupShuffle*(var, lane)`，
mask 与 width 直接丢掉。现在按可证明性分档：常量全 mask 直接发；常量部分 mask
仅当交换可证明留在 mask 内（XOR 且每个参与 lane 的伙伴也在 mask 内）才发；
常量 width != 32 硬拒绝；运行时 mask/width 无法在编译期证明，保留原 lowering
但逐核输出「shuffle mask/width not provable」声明，与 64→32 缩窄同一纪律——
是登记在册的缺口，不是静默改语义。`test-coverage` 7 个用例覆盖各档。

交付配置里 `q4k_ffn_an`/`_2560` 用的正是运行时 mask
（`qmask = 0xffu << (threadIdx.x & 24)`，逐 lane 的 8-lane 对齐段），
属"保留并声明"档，因此交付产物仍逐字节复现 `a4fd7b8b`，未因收紧校验而回退能力。

### `__syncwarp` 已落地：两个核从拒绝转为发射

`__syncwarp()`（省略 mask 即全 mask）现 lowering 为 `subgroupBarrier()`，NV 后端
把 subgroup scope 的 barrier 发成 `WARPSYNC 0xffffffff`（此前只支持 workgroup scope，
遇到 subgroup scope 直接 fail）。部分 mask 无法用 subgroupBarrier 表达，硬拒绝；
汇聚性也要检查：新增 flow flag 位 4 标记 syncwarp，非 warp-uniform 分支与谓词化
分支里都拒绝（barrier 不能被谓词化）。prologue 增 `GL_KHR_shader_subgroup_basic`。

`route_topk`、`idx_scores` 因此从 `decline:warp_sync` 转为可发射（默认配置 NV
53→55、QC 54→56），产物随之改变（cubin `3773bb7d`、ops.q8b `29b1b1f2`）。但**真机差分
验收判定这两个核数值失配**：opseq 原本没有它们的用例（等于没审），补上 A/B 对比
用例后实测 `route_topk MISMATCH buf2`、`idx_scores MISMATCH buf2`，其余 85 核仍
全 bit-exact。根因不是 syncwarp，而是这两个核**刻意用 `double` 累加以对齐 host FP
顺序**（源码注释明写），被已声明的 fp64→float 缩窄改变了精度。

因此名单新增第三态 `diverge:<feature>`：已发射、但按声明原因数值失配，**不计入
已支持**——正是四维状态里"编译器已实现"与"测试已验证"必须分开的含义。门控要求
diverge 核确实被发射，并单独计数报告。现口径：NV 53 发射 + 2 divergent + 12 拒绝，
QC 54 + 2 + 11；交付配置 74 + 2 + 9。真机 opseq 85 OK / 2 FAIL（即这两个已知
divergent）/ 7 SKIP，llm 19.39 tok/s 无回退。

结论：syncwarp 机制本身正确且已验证，但**净可用能力增量目前为 0**——它解锁的两个
核同时卡在 fp64。全库仅 3 个核用 `double`（idx_pool/idx_scores/route_topk），
其中 idx_pool 实测 bit-exact，故不能一律拒绝 double（会回退已验证核）；
真正解法是 P2 的 fp64 真实 lowering。

负例测试也改为按核名改写名单并断言"恰好命中一条"，避免名单变动后 sed 模式
失配、测试静默变成空操作（本轮就因 route_topk 转为发射而使两个负例失效）。

### 本期不做项：硬诊断 + 能力归因（不再只是通用报错）

方案要求设备 malloc/new、动态并行、printf、RDC/device link 本期"仅硬诊断登记"。
此前 printf 落到通用的 "unsupported CUDA builtin"，malloc 落到 "unresolved
function call"，而 `<<<>>>` 根本进不了 call 路径（词法切成 `<<` `<`），只留一条
解析 warning 就把核丢掉。现在三者都带能力归因硬诊断：
`device printf not implemented (printf)`、
`device-side allocation not implemented (device_malloc)`、
`dynamic parallelism not implemented (dynamic_parallelism)`；`-rdc=true` 仍在
driver 拒绝列表。覆盖门控的报错也改为带出前端丢弃原因或 codegen 拒绝原因，
不再只说"lost before the backend"。`test-coverage` 四个用例断言归因与不出容器。

### 发散流 shuffle 由隐式 env 开关改为显式声明

`KUDACC_DIV_SHFL` 会改变编译器语义（允许在 lane 发散分支里发 shuffle），此前无任何
声明。现在：kcaps 增 `divergent_shuffle` 能力，其 compiler 维度按该 env 取值；
codegen 在实际走这条路时置 `gctx.div_shfl` 并逐核输出
「shuffle lowered in lane-divergent flow (convergence not guaranteed)」。
交付配置下 **13 个核**带此声明——此前完全不可见。`test-coverage` 三个用例断言：
默认拒绝、开启后编译并声明、kcaps 声明与 env 一致。产物逐字节不变。

### SSBO 上限 8→16 已落地（附一个既有缺陷的修复）

提升上限曾使交付配置 sidecar 77→46，真因是 codegen 六个文件作用域递归护栏
（pb_depth/ps_depth/larr_depth/pn_depth/pnull_depth/cs_depth）**从不按核复位**：
某核 decline 经早退路径展开后护栏残留高位，后续所有核 ptr_binding 一律返回 -1。
已在 kudacc_glsl_kernel 开头统一复位（独立有效的修复）。另查明前端须同时抬
`MaxShaderStorageBufferBindings`、`Program[COMPUTE].MaxShaderStorageBlocks` 与
`MaxCombinedShaderStorageBlocks` 三个上限，只抬第一个无效。

验收用同一份源码 + 交付宏重编的 nvcc 参考档 `ops_nvten.cubin`（85 核）做 A/B，
并给 opseq 补了 4 个 rope_an 用例。实测这 4 核是有界 ULP 残差
（maxULP≤128、maxrel≤1.17e-05、nbig≤1），非布局错；其余 85 核仍全 bit-exact；
llm 实际 dispatch 到 `q4k_gemv3r_rope_an`，输出连贯、19.07 tok/s。
故四宏定为 16，这 4 核记 `diverge:fp_residual`（已发射、已验证、非逐位一致）。
交付口径 74 发射 + 6 divergent + 5 拒绝，产物 `47725c93`。
注意客户端 libga10br 与守护 gpud 都含 SSBO 上限，必须一并重编。

### 名单按宏配置分档，且 mk.sh 必须查退出码

`KUDACC_TENSOR=1 KUDACC_DIV_SHFL=1` 会改变 TU 发射的核集合，所以名单必须分配置：
`ops_all.kernels`（默认，本轮审计时 67 核：53 发射/14 拒绝；extensions 合并后
为 81 核并集）与 `ops_all.tensor.kernels`
（交付，85 核：74 发射/11 拒绝）。`mk.sh` 按传入的宏自动选名单。

**已修的判据错误**：`mk.sh` 原来只看 `ops_all.cubin` 是否存在。带 `-keep` 时后端
先写出 cubin，driver 的覆盖门控随后才判定，因此门控拒绝时文件仍在——旧脚本会把
被拒绝的中间产物当成合格产物拷走。现改为查 driver 退出码。同时 driver 现在逐核
打印 codegen 拒绝及其归因（新增 `pointer_model` 能力 id），拒绝不再只是一个计数。

### 为什么需要一份后端声明的能力清单

§31.3 的腰把 CUDA 一次性 lowering 成 GLSL ES 3.10，面向隐式的"两目标公共分母"：codegen、
前端上下文与后端限制各自硬编码。词法接受 fp16 不等于后端已实现半精度；前端与 codegen 的
类型宽度、布局也不一致，静默跳过声明使覆盖率失真。CUDA 逻辑 warp32 与物理 subgroup 必须
分别建模，不能因 Adreno wave 更宽就改写源程序的 32-lane 语义。

### kcaps：单一来源，三个消费者

后端以单一入口导出目标身份与布局/ABI、硬件及资源、编译器已实现能力、运行时约束；测试证据
另行关联，不能把硬件位当作完整支持。driver 通过机器可读 `--caps` 查询消费声明，保持后端
分进程；前端据此配置 profile/扩展/上限，codegen 选择保持语义的 lowering，一致性测试校验
声明、设备表与实际实现。该声明描述离线编译目标，不是开发板实时状态或资源预留。

### 按声明生成，与分层方言

各目标独立预处理、语义检查和 AST，lowering 使用独立所有权；先统一类型布局与参数 ABI，
再扩展引用、模板和对象语义。64 位类型不得静默缩窄，CUDA warp 的 mask、width 和汇聚约束
必须贯穿全链。每目标可用独立的现有 sidecar；只有元数据契约确需变化时才升级格式。

NVIDIA 侧保留四层：第 0 层复用标准 GLSL 入口，但 int64、double、原子等仍需完整 lowering
及后端/运行库实现；第 1 层私有 builtin 补 HMMA、`ldmatrix`、`cp.async`、带 mask 的 warp
原语；第 2 层私有类型补窄整数与指针；第 3 层对未实现能力硬诊断。链路为 kfe → GLSL 公共
语义与 NVIDIA 方言 → 标准或扩展 NIR → 后端表示 → SASS，不绕过 GLSL。原生 NIR 不保证
覆盖全部 NVIDIA 特性；扩展须保留副作用、内存顺序、线程汇聚和异步完成语义，编码、寄存器
分配与调度仍归后端。WMMA 须贯通头文件、fragment 布局、动态 shared、矩阵及异步原语。

### 一个常被忽略的门控：源码与上下文必须匹配

源码 `#version` 会被解析，但必须与前端 context/profile 和扩展开关配套；当前 compute 入口
固定 ES 310。目标是 NV desktop 450、QC ES 320，分别验证切换，并在默认初始化后按声明覆盖
资源上限，避免 desktop 回落到 4 个 SSBO / 4096B。切换 profile 只开放语言入口，不自动实现
数值或硬件能力，也不自动要求 ABI 变更。

### 边界

长期完整 nvcc 兼容按版本、C++ 标准、架构与编译阶段逐项度量；私有方言可扩展标准 GLSL，
但不能代替执行机制。本期设备 malloc/new、动态并行、printf 实现、RDC/device link 仅硬诊断
并登记；递归及间接调用未实现时同样拒绝。任何请求 kernel 或目标失败，整次编译失败，不发布
残缺容器；拒绝不计入已支持。顺序为基线与名单 → 所有权/诊断及目标契约 → 类型布局/ABI →
逐目标 profile → 控制流/warp/内存 → C++ 与数值/原子 → WMMA → UR 与性能。仅同配置纯机械
重构要求字节一致；语义修复靠回归与真机对拍，覆盖率看独立预期名单，性能看正确输出与实测吞吐。

## 31.10 语义契约：kmeta C01–C15、rvmeta R01–R12、检查器与保持性论证

§31.4 给出的是*工程*契约：双方一致同意的结构体布局。本节把它升级为
**可检查的语义契约**——有限规则枚举 C01–C15，每条规则保住源 kernel 的一个
可观察量；一个在旁车**两端**强制执行的机器检查器；以及一个半形式化论证：
只要每个消费者严格遵守记录在案的语义，降级（lowering）就保持源语义。
它刻意不是机械化（Coq 式）证明，而是轻量的中间点：规范即代码、规则可枚举、
每条规则都有反例测试。RV 腰部在块函数 ABI 下执行同一纪律：自有枚举
R01–R12、自有检查器、两端闸门、变异套件与独立校验器。

### 实现地图（契约是代码，不是散文）

| 部件 | 位置 | 职责 |
|---|---|---|
| 规则表 + 检查器 | [`src/kmeta_contract.{h,c}`](../../projects/kudacc/src/kmeta_contract.c) | `kmeta_contract_rules[]` 携带每条规则的编号、规范语句与它保住的可观察量；`kmeta_contract_check()` 对整个旁车字节缓冲判定符合性（有界读取，C99/C++17 双兼容） |
| 生产者闸门 | [`glsl.c`](../../projects/kudacc/src/codegen/glsl.c) 的 `kudacc_glsl_sidecar()` | **fail-closed**：组装好的旁车必须先过检查器，驱动器才会写出 |
| 消费者闸门 | [`nv`](../../projects/kudacc/backends/nv/main.c) / [`qc`](../../projects/kudacc/backends/qc/main.c) / [`v3d`](../../projects/kudacc/backends/v3d/main.c) 后端 | 同一检查器在消费任何记录之前先跑一遍收到的字节（取代旧的临时 magic/version 检查） |
| 变异测试套件 | [`tests/test_contract.c`](../../projects/kudacc/tests/test_contract.c)（`make test`） | 5-kernel 夹具（grid-stride、shared+device 辅助、null 测试、shuffle、亚字长缓冲）：正例检查，然后**每条规则一个定向变异**——必须*被该规则*拒绝——外加覆盖断言（不允许任何规则没有反例），外加截断/字节翻转健壮性 |
| 独立校验器 | [`tests/verify_kmeta.c`](../../projects/kudacc/tests/verify_kmeta.c) → `bin/verify_kmeta <file.kmeta>`（`--list` 打印枚举） | 接入 `make check-ops`，对 58-kernel 的 ops TU 校验 |
| RV 规则表 + 检查器 | [`src/rvmeta_contract.{h,c}`](../../projects/kudacc/src/rvmeta_contract.c) | `rvmeta_contract_rules[]` R01–R12 覆盖 rvmeta 记录**与内嵌 C 翻译单元**；`rvmeta_contract_check()` 与 GPU 检查器同构（有界读取，恶意输入下安全） |
| RV 生产者闸门 | [`rv_driver.c`](../../projects/kudacc/src/codegen/rv_driver.c) 的 `kudacc_rv_sidecar()` | 与 GPU 侧同样 **fail-closed** |
| RV 消费者闸门 | [`backends/rv/main.c`](../../projects/kudacc/backends/rv/main.c)（kudacc-rv） | 消费任何记录之前先跑同一检查器 |
| RV 变异测试套件 | [`tests/test_rv_contract.c`](../../projects/kudacc/tests/test_rv_contract.c)（`make test`） | 4-kernel 夹具（grid-stride SPMD、shared+barrier、warp shuffle、分阶段归约 argmax），针对 `spacemit.k3`（非 strict FP32）构建，使 R10 有真实声明可咬：正例检查、每条规则一个定向反例、同一覆盖断言、8 处截断 + 2000 次单字节变异 |
| RV 独立校验器 | [`tests/verify_rvmeta.c`](../../projects/kudacc/tests/verify_rvmeta.c) → `bin/verify_rvmeta <file.rvmeta>`（`--list`） | 接入 `make check-ops`，对 `bin/ops-check/ops_all.rvmeta` 校验 |

旁车跨越**进程边界**（驱动器 → 后端可执行文件，经临时文件），同一份字节被
同一份代码检查两次：不符合契约的产物既发不出去也消费不进来——包括过期或
版本混用的产物。

### 规则枚举

| 规则 | 规范语句（节选；全文在 `kmeta_contract_rules[]`） | 保住什么 |
|---|---|---|
| C01 | header magic/version/size、记录数、每条记录都在缓冲内 | 产物身份与帧定界 |
| C02 | payload 按 4 字节跨步、NUL 结尾、`#version 310 es`、偏移总和 == `payload_n` | 后端编译的文本就是生产者检查过的文本 |
| C03 | kernel 名 NUL 结尾、非空、唯一 | 按名查模块是单射 |
| C04 | 参数按 ordinal 序；指针 8 B / 标量 4 B，offset = 累计末端按尺寸对齐；计数一致 | **实参对应**——`kuda_pack_params` 与记录算出同一个窗口 |
| C05 | 指针 *j* ↔ binding *j*（稠密），`pointer_ordinals` 恰为逆映射，标量不绑定，≤ `KMETA_MAX_SSBO` | **缓冲对应**——运行时第 *j* 个缓冲落在 body 读取的位置 |
| C06 | 元素类型在范围内；指针步长 ∈ {1,2,4,8,12,16}，vec4 ⇒ 16；标量为标量类型、步长 0 | std430 布局 = 源指向类型布局 |
| C07 | flags ⊆ {ROWS, READONLY}；READONLY 仅限指针；ROWS ⇒ `rows_per_group` ≠ 0；presence 字段为布尔 | 内存视图限定符、发射几何良构 |
| C08 | `local_size` 每轴 ≥ 1，乘积 ≤ 1024 | 一个 CUDA block = 一个 workgroup |
| C09 | GLSL `layout(local_size_*)` 与记录一致 | 运行时 dispatch 几何 = 编译期几何 |
| C10 | 每个指针恰有一条 `layout(std430, binding = j) [readonly] buffer Bufj { elem bj[]; };`，元素类型/限定符与记录完全一致 | SSBO 声明与运行时绑定的记录一致 |
| C11 | 每个标量恰有一条类型匹配的 `uniform <t> p<ordinal>;`；uniform 闭包 = 标量数 + 7 个保留 | **标量值**以正确的名字/类型进入 body |
| C12 | `grid_dim_present`/`block_dim_present`/`null_mask_present` ⇔ 对应注入 uniform 的使用标记 | builtin 重写与 null 降级是*显式声明*的，绝不静默 |
| C13 | 每个发出的 `u_null_mask & 0x…` 掩码非零且在指针位域内 | **null 测试**恰好读运行时设置的那些指针位 |
| C14 | 声明的 `shared` 数组字节总和 == `shared_size` | shared 内存预算；无隐藏的 shared 混叠 |
| C15 | `uses_shuffle` ⇔ `subgroupShuffle` 使用 + `GL_KHR_shader_subgroup_shuffle` require | warp↔subgroup 映射下的**lane 身份** |

### RV 镜像：rvmeta 规则 R01–R12

RV 旁车不是“换了字段名的 GPU 旁车”：记录区的思路相同，但载荷是一份由交叉
编译器编译的 freestanding C99 翻译单元，入口点则是从后端 ELF 解析出的块
函数。因此它的契约是独立的枚举，由独立的全函数检查，并在两端设闸。

| 规则 | 规范语句（节选；全文在 `rvmeta_contract_rules[]`） | 保住什么 |
|---|---|---|
| R01 | magic/version/`header_bytes`，`1 <= kernel_count <= RVK_MAX_KERNELS`，所有记录都在缓冲内，`c_offset == header_bytes + kernel_count * sizeof(rvk_kernel_record)`，`c_bytes > 0`，`total_bytes == c_offset + c_bytes` | 产物身份与帧定界 |
| R02 | 内嵌 C TU 不含 NUL 字节，以 kudacc（`rv_c`）prologue 标记开头并包含 `kudacc_rv_rt.h` | 交叉编译器收到的 TU 正是生产者发出的 TU |
| R03 | 每个名字在 `RVK_NAME_MAX` 内 NUL 结尾、非空、唯一，且仅含标识符字符 | 基于名字的入口符号查找是单射 |
| R04 | 参数按 ordinal 序；kind ∈ {POINTER, SCALAR}；WRITABLE 仅限指针；指针 8 B、标量 ≥ 1 B；`offset == 累计末端按 min(size,16) 对齐`；`param_total == align4(end)`；`nparams <= RVK_MAX_PARAMS` | **实参对应**——libkuda 的 `pack_params` 与记录算出同一个窗口 |
| R05 | 旁车阶段每条记录的 `entry_offset == 0` | 后端 ELF 符号表是入口偏移的唯一权威 |
| R06 | 低位标志 ⊆ `RVK_FLAG_*`（0x7f）；高 16 位 SoA 字节非零 ⇒ COMPACT_SOA；GRID_STRIDE / LINEAR_1D / SPLIT_RED 至多置一 | 发射切分策略与共享布局决策无歧义 |
| R07 | 未置 USES_SMEM 的记录必有 `shared_size == 0` | 不存在超出记录预算的隐式共享内存使用 |
| R08 | C TU 为每条记录恰好定义一个 `void __kuda_rv_entry_<name>(`，且入口定义总数等于 `kernel_count` | 名到代码的对应：每条记录恰好解析到一个已编译块函数 |
| R09 | 每个入口体内，每条记录的参数都出现为与记录一致的 `_pb + <offset>, <size>` 解包 | 代码恰好在记录的窗口位置读取每个实参 |
| R10 | `RVMETA_FLAG_STRICT_FP32` ⇒ TU 不包含 SpacemiT IME2 量化激活头 | 声明的 FP32 精度契约与实际发出的降低一致 |
| R11 | `RVK_FLAG_SPLIT_RED` ⇒ 入口体在 `_dim->grid[2]` 上同时测试相位标记 `0x80000001u` 与 `0x80000002u` | 发射侧驱动的两阶段归约协议确实存在 |
| R12 | `RVK_FLAG_HAS_SHUFFLE` ⇒ 入口体含 shuffle 降低标记（`_shfl` 状态机字段、`kfe_rvv_warp` 辅助、`__riscv_v` 内在函数或 `vfred` 归约） | warp shuffle 语义被降低，而非被静默丢弃 |

RV 的义务是镜像 GPU 的义务，而不是照抄：R04/R09 在两侧（记录*与*发出的
解包）钉住窗口，R05 刻意把入口偏移的权威交给后端 ELF 符号表而不是信任旁车，
R08/R09 钉住名到代码与窗口到代码的一致性，R10/R11/R12 让精度、分阶段归约与
shuffle 的降低成为*声明过*的事实，而不是静默发生的事。后端无法履行的规则
同样是拒绝，而不是近似。

保持性命题以 RV 实例化原样成立：*L_rv* = kfe + `rv_*.c` 产出 C TU + rvmeta
记录，*C_rv* = R01 ∧ … ∧ R12，*B_rv* = 忠实执行编译后的块函数的 C99/RVV
语义（交叉编译器 + K3/QEMU 运行时属 TCB），*R_rv* = libkuda 的 RV 打包器
严格按 R04 打包窗口、launcher 按 R05/R08 从后端 ELF 解析入口并按 R11 驱动
两阶段协议。于是 obs( Exec_rv( L_rv(K), a, G, B ) ) = obs( ⟦K⟧(a, G, B) )
（模同一组声明的放宽 *E*：FP 重结合/FMA；IME2 量化激活路径被 R10 的
strict-FP32 声明排除在外）。C 交叉编译器还额外判定了结构契约管不到的部分：
发出的 TU 的完整 C 作用域/类型正确性——两道闸门互补，`check-ops` 同时
检验两者。

### 保持性论证（半形式化）

**设定。** 记 ⟦K⟧ 为受支持子集（§31.2）内 kernel 的源语义：它是
（实参元组 *a*、grid *G*、block *B*）的函数，可观察量 *O* 是
（可达下标处的缓冲内容、标量结果、终止性）的元组。记 *L* 为降级
（kfe + `glsl.c`），产出 GLSL 文本 + 记录 *m*。记 *C* = C01 ∧ … ∧ C15，
由检查器判定。

其余义务全部点名，不藏：

- **B_t（后端义务）。** 忠实执行 GLSL ES 3.10 body（编译器/驱动属 TCB）；
  §31.5 的 `gridDim`/`blockDim` 重写是*保值*的：nv 降为
  `load_num_workgroups` / `load_workgroup_size`；Adreno 折叠成常量**且**
  launcher 重排 dispatch，使总 invocation 数与每个 invocation 的下标不变
  （乘积相等，§31.5）；V3D 的 launcher 把记录的几何装进保留 uniform。
- **R（运行时义务，libkuda）。** `kuda_pack_params` 严格按 C04 打包窗口
  （同一套 ordinal/size/offset 算术）；指针 *j* 绑到 binding *j*；标量上传
  到 `p<ordinal>`；`u_null_mask` 第 *j* 位 ⇔ 指针 *j* 为 NULL；dispatch
  grid 等于 launch grid。
- **E（声明的放宽集，§31.9）。** FP 重结合/FMA、`expf`→`exp2`、
  64→32 位收窄域、warp↔subgroup lane 双射。这是*唯一*允许的偏差，
  每条都有明确的适用域。

**命题。** 对每个受支持的 kernel *K*、实参 *a* 与几何 (*G*, *B*)：若
*L(K)* 通过 *C*（两端 fail-closed 强制）、后端满足 *B_t*、运行时满足 *R*，则

> obs( Exec_t( L(K), a, G, B ) ) = obs( ⟦K⟧(a, G, B) )  （模 *E*）。

**证明梗概——按可观察量划分。** GLSL body 是源 body 的*逐语句直译*，
模去记录在案的重写（该关系另行钉死：`test_codegen` 的字面断言、
`check-scope` 的 `file:line` 拒绝、以及下面的真机对拍）。在此前提下，
*O* 的每个坐标由一个规则族保住，因为每个族恰好固定了直译引入的那些
自由变量的解释：

1. *实参对应*（C03、C04、C11 + R）：第 *i* 个源实参可从窗口按记录偏移
   还原，`p<ordinal>` 命名单射——body 里每次参数读取都指称正确的实参值。
2. *缓冲对应*（C05、C06、C10 + R）：指针 ordinal *j* ↔ 稠密 binding *j*
   ↔ 声明的元素类型，std430 步长 = `elem_size`——缓冲下标表达式与源指针
   算术指称同一批内存单元（在声明的 extent 内）。
3. *线程下标空间*（C07–C09 + B_t）：`blockIdx`/`threadIdx` 降为 GLSL
   invocation ID，`gridDim`/`blockDim` 重写逐目标保值——对 dispatch
   (*G*, *B*)，每个 builtin 求值出与 CUDA 相同的元组。
4. *null 测试*（C12、C13 + R）：`p == 0` ⇔ 掩码位 ⇔ 运行时指针空性；
   掩码域检查禁止读取运行时从不设置的位。
5. *shared 内存*（C14）：声明数组之和等于记录预算，无超预算 shared 混叠；
   `barrier()` 承载 `__syncthreads` 义务（执行模型属 TCB）。
6. *lane 身份*（C15 + E）：shuffle 降为硬件 subgroup 操作，lane 双射、
   宽度 ≤ 32——即声明的 warp↔subgroup 放宽。
7. *帧定界*（C01–C03）：后端解析的字节正是生产者检查过的字节——两道闸门
   封死进程边界。

可观察量是这些坐标的元组；每个坐标都被保住，故元组被保住（模 *E*）。∎（梗概）

**这不是什么。** 检查器判定的是*记录在案*的契约，不是源→GLSL 直译关系
本身；GLSL 编译器/驱动与执行模型仍在 TCB 内。RV 路径不在本检查器范围内——
它有自有枚举 R01–R12、自有检查器、两端闸门、变异套件与独立校验器（见上），
因为它把关的载荷是块函数 ABI 下的 C 翻译单元而不是 GLSL 文本；两份契约是
按 ABI 分开的，而不是有一侧更弱。这里没有任何机械化——论证的力量来自规则
可枚举、在代码中强制、且每条都有活的反例。

### 经验佐证（回执）

- **主机（GPU 契约）**：`test_contract`——15 条规则全部拒绝各自的定向变异，
  覆盖完整，截断/翻转健壮；`verify_kmeta` 对 58-kernel ops TU：CONFORMING；
  `check-ops` 用旁车复核每个出货镜像（`verify_multi` / `verify_q8b` /
  `verify_v3d`）。
- **主机（RV 契约）**：`test_rv_contract`——真实 `rv_c` 旁车合规，12 条规则
  全部拒绝各自的定向反例，覆盖完整，截断 + 2000 次单字节变异全部存活；
  `verify_rvmeta` 对 ops TU：CONFORMING（58 kernels，12 rules）。`make test`
  跑两套套件、`make check-ops` 跑两个独立校验器，因此这套纪律检验的是生产
  产物，而不只是夹具。
- **主机（完整流水线，2026-12-17）**：`make check-ops` 在**全部四个目标**
  上通过——kmeta CONFORMING（58 kernels，15 rules）、rvmeta CONFORMING
  （60 kernels，12 rules）、cubin 57 kernels 全部校验、q8b 58 kernels 全部
  校验、v3d 39 kernels 全部校验，RV 一路用 Homebrew LLVM（`KUDACC_RV_CC` /
  `KUDACC_RV_LD`）交叉编译 + 链接出 `ops_all.rvk`（135424 B）。这次运行暴露
  并修复了一个潜伏的驱动器 bug：GLSL pass 通过**就地改写**共享 kfe AST 来
  提升 device 调用，导致 `--target all` 下 RV 流水线消费到被改写的树、发出
  带未声明结果临时变量的 C（`gelu`、`q*_row`）。驱动器现在在 GPU 目标先跑
  时为 RV 流水线重新解析一棵干净的 AST；随后重建的 raspi5 出货镜像仍与已
  部署基线逐位一致（md5 `3884187b…`），证明该修复对 GPU 中性。随后合入
  PR #26，以更干净的结构取代了该重解析——RV 始终以定义 `KUDACC_RV` 的
  独立预处理 + 解析产出自己的 TU（这也把 V3D 可移植 workaround 孪生核挡在
  RV 旁车之外，现为 58 kernels）——合并树上 `make test` + `check-ops`
  复跑全绿，raspi5 镜像仍逐位一致。
- **GA10B（sm_87）**：对 `nvcc -O0` 差分逐位一致（§31.2）。
- **raspi5 真机（192.168.0.15，2026-12-17）**：经闸门流水线重建的
  `ops.v3d` 与已部署基线**逐位一致**（165436 B，md5 `3884187b…`）——
  闸门放行真实 TU 且一个字节都没改；`kuda_vec_add` 61 项全 OK
  （`RASPI5 V3D KUDA vec_add PASS`，vec_add ≈ 9.6 GB/s）；
  `llm --selftest` 14 个模型族 **504 PASS / 0 FAIL**；设备日志干净
  （无 V3D fault/timeout）。
- **QEMU RVV**：`ops.rvfatbin` 自测 0 FAIL（§31.7 流程）。

---

回到 [28 KUDA：CUDA 兼容的计算层](28-kuda.zh.md) 看这些二进制插入的
driver API 层，或 [27 GPU 支持](27-gpu.zh.md) 看后端复用的着色器编译器；
不认识的缩写请查[术语表](99-glossary.zh.md)。