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

## 31.9 能力声明与 NVIDIA 方言（设计定稿，未落地）

**状态：方案已定稿、代码未动，仍在测试阶段。** 证据与验收口径见
[基准文档 §8.15](../benchmark/orin-nano-step-by-step.zh.md)，设计章节见
[论文 §12](../papers/kudacc_paper_zh.pdf)（设计增补，追加页）。

### 为什么需要一份设备自报的能力清单

§31.3 的腰把 CUDA 一次性 lowering 成 GLSL ES 3.10，面向"两目标公共分母"。但这个分母目前
是隐式的：codegen 写死版本与扩展、前端写死开关与上限、权威设备表只在后端。三者互不知情，
于是已具备的能力被闲置——前端早已认得 fp16 类型、subgroup 算术归约与位域内建，产物却仍用
位模式模拟 half、用 shuffle 树做归约；跨目标常量也可能错——Adreno 690 一个 wave 是 64
线程，产物却按 32 写死掩码与归约轮数。

### kcaps：单一来源，三个消费者

每颗芯片的后端从它已有的设备表派生一份能力声明，分三面：语言面（GLSL 版本与 profile、
扩展集合、subgroup 特性位）、资源面（shared 上限、SSBO 绑定数与块尺寸、wave 宽度）、
硬件面（张量核变体、整数点积及其 compliant 位、fp16 算术、64 位与浮点原子、uniform
寄存器、硬件 shuffle、窄元素 load）。声明只有一个来源、三个消费者：前端据此开开关与设
上限，codegen 据此选 lowering，一个宿主一致性测试盯着声明别和设备表漂移。新芯片接入要补
的从此只有后端与这份声明——正是 §31.1 那笔"软件入场税"最想减的部分。

### 按声明生成，与分层方言

codegen 里所有写死的决定改查声明：half 用真类型还是位模式、归约用 subgroup 指令还是
shuffle 树、掩码与轮数按 wave 宽度、nibble 用位域内建、点积与张量核按硬件位选变体。
"最优"由离线标定给出；验收看端到端吞吐与逐核对拍，不看静态指令数。

NVIDIA 侧的方言分四层。第 0 层直接用桌面 GLSL 4.50 映射 int64、double、显式 fma 与浮点
原子；第 1 层私有 builtin 补 HMMA、`ldmatrix`、`cp.async`、带显式掩码的 warp 同步、UR
标注；第 2 层私有类型补 int8/int16 向量、点积、真指针；第 3 层对递归、函数指针、设备端
分配明确拒绝并报错——把现在静默跳过模板的做法改成硬诊断。每条私有原语沿用 §31.3 阶段 3
已验证的五点链路：kfe 识别 → 私有 builtin → GLSL 发射 → mesa 内建与 NIR 映射 → 后端发
机器码。

### 一个常被忽略的门控：profile 由源码后缀决定

扩展能否使用 = 上下文开关 && 语言版本 ≥ 能力表里对应 profile 列的值；而 profile 由源码的
`es` 后缀强制决定。能力表里 int64、double、浮点原子的 ES 列是"无穷大"，ES 下永远不可用，
开开关也没用；桌面列是 0，恒真。GLSL 在本链路只是私有中间码（§31.3），没有外部 GLES 驱动
需要接受它，所以 NV 目标可以发桌面 450、QC 留 ES 320，公共分母变成两份声明的显式交集。
注意桌面默认分支会把 SSBO 上限打回 4 绑定 / 4096B，必须按声明覆盖。

### 边界

GLSL 禁止递归、union、模板与函数指针，shared 尺寸必须编译期常量且前端不解析特化常量——
这些是语言本质约束，与版本无关，只能脱糖或拒绝，不能靠方言"覆盖"。覆盖率因此定义为三层
可测目标（ops 实际子集全覆盖、通用计算子集覆盖、其余拒绝并给诊断），而非 CUDA 语法全集。

---

回到 [28 KUDA：CUDA 兼容的计算层](28-kuda.zh.md) 看这些二进制插入的
driver API 层，或 [27 GPU 支持](27-gpu.zh.md) 看后端复用的着色器编译器；
不认识的缩写请查[术语表](99-glossary.zh.md)。