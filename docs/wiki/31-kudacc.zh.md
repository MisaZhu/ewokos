# 31 kudacc：全自研的跨平台 CUDA 编译器

> 语言: [English](31-kudacc.md) | **中文**
>
> 目标：读懂 `projects/kudacc`——一个 nvcc 形态的设备编译器，把**同一份**
> CUDA 源码编译成**两个不同 GPU 家族**（NVIDIA GA10B / sm_87 与 Qualcomm
> Adreno 690）的 GPU 二进制；整条 CUDA 编译流水线全自研，**不依赖 NVIDIA
> 的专有工具链**。本章逐阶段走查这套统一编译架构，并给出具体架构图。
>
> **状态：仍在开发与验证中。** M1 设备编译流水线已实现并通过宿主验证
> （整个在树算子子集在两个目标上都能编译，每个产物都通过其加载器的结构
> 契约）；设备上的数值对拍受硬件限制、尚未签核，宿主编译/发射 lowering
> 等里程碑还在后面。请把本章当作一份正在演进的设计报告，而非已完成产品。
>
> 请先读 [28 KUDA](28-kuda.zh.md) 了解本编译器喂入的 driver API 层与两种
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
                  ┌────────────────┴─────────────────┐
                  ▼                                   ▼
   ┌───────────────────────────┐      ┌───────────────────────────┐
   │ kudacc-nv (可执行文件)    │      │ kudacc-qc (可执行文件)    │
   │ pglcompiler FE → NIR      │      │ pglcompiler FE → NIR      │
   │ gridDim → num_workgroups  │      │ gridDim → num_workgroups  │
   │ nvcompiler → sm_87 SASS   │      │ adrenocompiler → ir3/a6xx │
   │ nv_cubin_build_multi      │      │ pglc_program_serialize    │
   └───────────────────────────┘      └───────────────────────────┘
                  │ cubin (arch 87)                   │ q8b 镜像 (arch 690)
                  └────────────────┬─────────────────┘
                                   ▼
                  ┌─────────────────────────────────┐
                  │ kfatbin 打包 — "KFAT" 容器       │
                  │ { 条目 arch=87, 条目 arch=690 }  │
                  └─────────────────────────────────┘
                                   │ ops.kfatbin
                                   ▼
                  ┌─────────────────────────────────┐
                  │ libkuda: kfatbin_probe / select  │
                  │ 按当前后端 image_arch 选择       │
                  └─────────────────────────────────┘
                     │                        │
                     ▼                        ▼
           GA10B module_load_image    q8b module_load_image
           (Orin Nano, sm_87)         (8gen3, Adreno 690)
```

每个框都对应真实文件：

| 阶段 | 文件 |
|---|---|
| 驱动器 / phase 编排 | [`src/driver.c`](../../projects/kudacc/src/driver.c) |
| CUDA 前端（AST） | [`src/kfe/`](../../projects/kudacc/src/kfe/kfe.h)（`kfe_lex/parse/types/builtins`） |
| GLSL codegen + 旁车 | [`src/codegen/glsl.c`](../../projects/kudacc/src/codegen/glsl.c)、[`src/kmeta.h`](../../projects/kudacc/src/kmeta.h) |
| NVIDIA 后端 | [`backends/nv/main.c`](../../projects/kudacc/backends/nv/main.c) |
| Adreno 后端 | [`backends/qc/main.c`](../../projects/kudacc/backends/qc/main.c) |
| 容器打包器 | [`src/kfatbin_pack.c`](../../projects/kudacc/src/kfatbin_pack.c) |
| 容器格式 + 选择 | [`libs/kuda/src/kfatbin.h`](../../projects/kuda/libs/kuda/src/kfatbin.h)（libkuda） |
| freestanding 桩头文件 | [`include/`](../../projects/kudacc/include) |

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
`__byte_perm`、`__syncthreads`、用作 bitcast 的 union，以及 fp16 转换
intrinsic。它产出一棵带类型的 AST（`kfe_program` → `kfe_function` →
语句/表达式）。子集之外的东西（模板、WMMA、`double`、动态并行）一律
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

### 阶段 3 — 两个后端，一个共享前端

驱动器为每个目标 spawn 一个后端**可执行文件**。它们是独立进程，因为
`nvcompiler` 与 `adrenocompiler` 都定义了 `pglc_*` 契约符号，无法链进同一个
二进制——照搬 nvcc 的 `cicc`/`ptxas` phase 拆分。两者共享同样的前半段：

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

### 阶段 4 — 一个容器，运行时选择

[`kfatbin_pack.c`](../../projects/kudacc/src/kfatbin_pack.c) 把逐目标镜像
 wrap 进一个 `KFAT` 容器：一个 header 加每 arch 一个条目（`arch=87` cubin、
`arch=690` q8b），payload 按 8 字节对齐。加载时 libkuda 的
[`kfatbin_select`](../../projects/kuda/libs/kuda/src/kfatbin.h) 选出匹配当前
后端 `image_arch` 的条目，把 payload 交给既有的 `module_load_image` 路径。
**一份 `.kfatbin` 产物既能在 Orin Nano 上跑、也能在 8gen3 上跑**——运行时
唯一不同的就是这次选择。

## 31.4 两个目标共用一套参数 ABI

一份源码能喂两个加载器，靠的是一套共享的参数窗口契约：在 kmeta 里声明
一次，两个后端都遵守：

```
声明顺序 (ordinal):  p0:pointer  p1:pointer  p2:scalar  p3:scalar ...
窗口布局 (按 size 对齐): [ p0 : 8B ][ p1 : 8B ][ p2 : 4B ][ p3 : 4B ] ...
                          ^ param_base 0x160 (cubin cbank0 约定)

  nv cubin : KPARAM_INFO offset = 绝对 cb0 偏移 (param_base 0)
             标量 → NV_UNIFORM_BASE_OFF + 反射 dword*4
             指针 → NV_SSBO_BASE_OFF  + 链接后 SSBO 索引*8
  q8b 镜像 : rec.params[ordinal] = 0x160 窗口里的 {offset,size}
             rec.scalars[] 把 p<ordinal> → uniform dword（反射）
             pointer_ordinals[] → launcher 按 VA 绑定的 SSBO binding
```

因为两侧都按**同样的 ordinal/size 规则**排布参数，核心的 `kuLaunchKernel`
参数打包（`launch.c`）把每个参数恰好写到每个 kernel 读取的位置——没有
逐目标的打包代码。这条安静的不变量，才是"统一"不止于口号的原因。

## 31.5 gridDim / blockDim 无需升级格式

`gridDim` 是唯一真正运行时可变的 builtin。codegen 把它发射为
`u_gdimx/y/z` uniform；**两个**后端都把这些 `load_uniform` op 重写成 NIR
`load_num_workgroups`，而每个后端本就从 launcher 填好的 dispatch grid 读取
它：

- **nv**：QMD（Queue Meta Data，队列元数据）的 grid 字段（`c[0][0x0c]`）。
- **qc**：ir3 的 `IR3_DP_CS(num_work_groups_x)` 驱动参数，由 `g2dd` 守护进程
  在每次 dispatch 时填入（`adreno_3d.c`：`dp[0]=grid[0] … dp[3]=3`）。

`blockDim`（`gl_WorkGroupSize`）从烘焙的 `local_size` 常量折叠，所以根本
不需要运行时接线。收益是：这复用了两个目标上*既有*的 grid 字段——
**无需升级 q8b 记录格式、无需改发射路径**，`generate.c` 的 v1 镜像也照旧
加载。（一个反射细节：`pglc_fe_build_uniform_bindings` 遍历的是 NIR uniform
*变量*，所以 load 重写后 `u_gdim` 仍留在反射里；q8b 后端在校验 uniform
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
  `adrenocompiler` 后端。它们是 vendored 的开源树（保留上游许可证）；
  kudacc 贡献的是 CUDA 专属前端与围绕它们的元数据驱动打包，而非一个
  从零写的 ISA 发射器。

所以"跨平台编译、全自研"的意思是：**一个自建的 CUDA 前端加一个中立 IR，
驱动项目自有的着色器编译器，为两个 GPU 家族发射二进制，回路里没有任何
专有东西。** 加第三个目标（例如经同一 GLSL 阶段的 VideoCore）是新增一个
后端可执行文件，而不是新增一个前端。

## 31.7 构建、测试与当前验证状态

仅宿主 clang/gcc；kudacc 是宿主工具，**不**属于 EwokOS 目标镜像。

```sh
make -C projects/kudacc            # bin/kudacc + kudacc-nv + kudacc-qc
make -C projects/kudacc test       # 宿主套件: kfe / scope / codegen / pack
make -C projects/kudacc check-ops  # 对两个目标编译 ops_all.cu + 校验产物
projects/kuda/scripts/build_kfatbin.sh   # 重新生成 cubin/ops.kfatbin
```

### 产物落在哪里——宿主工具，不在设备 rootfs

kudacc 在**宿主**（macOS/Linux）上构建并运行。它被刻意排除在
`projects/Makefile` 的 `DIRS` 之外，所以从不进入 ARCH/HW 目标菜单、
交叉编译的 build-all，也不进入设备 rootfs / SDK staging 树
（`system/build_<ARCH>/<HW>/`）。**rootfs 里根本没有 `kudacc` 命令**——
别去那里找。

- **命令 → `projects/kudacc/bin/`**（`kudacc`、`kudacc-nv`、`kudacc-qc`，
  以及 `test_*` / `verify_*` / `ops_coverage`）。整个 `bin/` 都被
  **gitignore**，是本地构建产物、不入库。驱动器在*自身旁边*定位两个
  后端（`exe_dir(argv[0])`），所以这三个可执行文件必须放在一起。在宿主上
  构建并调用：`make -C projects kudacc`，然后 `projects/kudacc/bin/kudacc …`。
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

- 整个在树算子 TU 在**两个**目标上都能编译：**33 个 kernel，0 个翻译单元
  失败**，包括 `gridDim` kernel 以及此前较难的（`attention_decode`、
  `ssm_conv_silu`、`gdn_step`）。
- `bin/verify_multi` 用**真实的** `projects/kuda` `cubin_parse` 解析 cubin，
  检查每个 kernel 的 text/reg/exit/参数窗口适配。
- `bin/verify_q8b` 把 q8b 镜像对照 qcom8gen3 加载器（`image.c
  q8b_module_parse`）的精确结构契约校验；`gridDim` kernel 显示出已预留的
  驱动参数（`dp=0/4`），证明 `load_num_workgroups` 重写生效。
- `--target all` 产出一个同时含两个条目的 `ops.kfatbin`。

**仍在开发/验证中的：**

- **设备上的数值对拍受硬件限制。** QEMU 没有 Adreno 模型，q8b 板没有宿主
  ssh 通路，所以 GPU-vs-CPU 的逐位结果尚未签核；GA10B 路径经 `projects/llm`
  在 Orin Nano 上跑。`check-ops` 证明的是*编译流水线与加载器契约*，不是
  芯片上的数值等价。
- **M2 — 宿主编译 + 发射 lowering** 尚未实现：编译宿主侧、把
  `<<<grid,block,smem,stream>>>` lowering 到 `kuLaunchKernel`、生成内嵌
  kfatbin 的注册 ctor，以及在 driver API 之上的 cudart 风格桩。
- **M3 — 更广的语言覆盖**：模板/有限重载、fp16 算术、`-ptx` 发射、
  WMMA/HMMA、更多 arch、多 arch `-gencode` 条目。

请把当前状态当作一个更大、仍在演进的 nvcc 兼容工程里，一个可工作、
经宿主验证的 M1 设备编译器。

## 31.8 从第一天起就形似 nvcc 的 CLI

驱动器接受 nvcc 的设备编译面，让既有构建行以最小改动迁移：
`-o/-I/-D/-U/-E`、`-std=c++11/14/17`、`-arch=sm_87`、
`-gencode arch=compute_87,code=sm_87`、`-cubin`、`-fatbin`，外加 kudacc 扩展
`--target qcom8gen3|orin.nano|all`（默认 `all`）与 `--kfatbin`（默认的
多 arch 模式）。良性 flag（`-lineinfo`、`-G`、`-w`……）警告并忽略；改变
语义的 flag（`-use_fast_math`、`--fmad=false`、`-ftz=true`……）与宿主阶段
flag（`-c`、`-rdc=true`、`-ptx`……）**带诊断拒绝**。完整矩阵见
[kudacc README](../../projects/kudacc/README.md)。

"100% nvcc" 是一个分阶段目标，而非 M1：CLI 与 phase 模型从一开始就是
nvcc 形态，于是覆盖面可以增长而无需返工。

## 31.9 能力声明与 NVIDIA 方言（审计修订；P0/P1 已落地）

**状态：2026-12-14 审计后方案，基线与名单（P0）、所有权诊断与目标契约（P1）已实施，
其余阶段未落地。** 继续自研 kfe，分阶段扩展 CUDA/C++；
GLSL 是唯一跨后端交换语言，内部允许使用 NIR。证据与验收见
[基准文档 §8.15](../benchmark/orin-nano-step-by-step.zh.md)，设计章节见
[论文 §11](../papers/kudacc_paper_zh.pdf)。下述分层方言与 profile 切换仍为目标设计，
不代表现有实现能力。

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

`ops_all.cu` 的名单落在 `projects/kuda/scripts/ops_all.kernels`（67 核：NV 53 发射
／14 登记拒绝，QC 54／13）。`verify_multi` 由"输出是 sidecar 子集"改为精确集合相等。
验收：`make check-ops` 含 `test-coverage`（1 正例 + 6 负例，负例篡改名单必须失败
且不出容器）与 `test-kcaps`（声明 ABI 与 kmeta 常量一致、warp32 与物理 subgroup
分开、硬件位不冒充已实现）。该轮产物与改动前逐字节一致。真机 e2e（复位后同一电源周期）：
opseq 全套 85 OK 全部 bit-exact／0 FAIL／7 SKIP（7 个均为既有空转用例），llm 64 tok
四次 decode 19.22／19.26／19.25／19.25 tok/s、输出连贯。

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

---

回到 [28 KUDA：CUDA 兼容的计算层](28-kuda.zh.md) 看这些二进制插入的
driver API 层，或 [27 GPU 支持](27-gpu.zh.md) 看后端复用的着色器编译器；
不认识的缩写请查[术语表](99-glossary.zh.md)。