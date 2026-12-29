# 28 KUDA：CUDA 兼容的计算层

> 语言: [English](28-kuda.md) | **中文**
>
> 目标：读懂 `projects/kuda`——EwokOS 上的 CUDA **driver API** 兼容层：
> 它的 API 面承诺了什么（又刻意不承诺什么）、机器无关的核心如何与每机器
> BSP（Board Support Package，板级支持包）后端分层、内置 CPU 模拟器如何让
> 每个应用在没有 GPU 时照样可跑，以及已交付的 Adreno 690 后端如何把 GLSL
> compute 着色器变成一套 CUDA 形态的算子集，在真实芯片上跑 LLM（Large
> Language Model，大语言模型）推理。
>
> 请先读 [27 主流平台的 GPU 支持](27-gpu.zh.md) 了解本章依赖的守护进程/
> IPC/编译器形态；[09 IPC](09-ipc.zh.md) 与
> [05 内存管理与 MMU](05-mmu.zh.md) 解释传输通道与零拷贝缓冲。
> 术语汇总见[术语表](99-glossary.zh.md)。

KUDA 让 CUDA driver API 代码在 EwokOS 上**源码级原样**编译运行：同样的
`CUresult`/`CUcontext`/`CUmodule`/`CUstream` 类型、同样的错误码、同样的
`_v2` 命名约定——只有前缀从 `cu*`/`CU_*` 换成 `ku*`/`KU_*`（一次机械改名）。
没有 PTX（Parallel Thread Execution，NVIDIA 中间指令集）JIT（Just-In-Time，
即时编译），也不承诺超出各 BSP 接受范围的 NVIDIA 二进制兼容；契约是一个
定义清晰子集的*源码*兼容，其余地方一律诚实返回
`KUDA_ERROR_NOT_SUPPORTED`。

下面每条代码引用都指向真实文件：

| 部件 | 文件 |
|---|---|
| 公开 API 头（M0 子集） | [`projects/kuda/libs/kuda/include/kuda.h`](../../projects/kuda/libs/kuda/include/kuda.h) |
| 核心状态与后端契约 | [`projects/kuda/libs/kuda/src/internal.h`](../../projects/kuda/libs/kuda/src/internal.h) |
| 初始化 / 设备 / 上下文 / 句柄存活判定 | [`projects/kuda/libs/kuda/src/api.c`](../../projects/kuda/libs/kuda/src/api.c) |
| 模块加载与函数查询 | [`projects/kuda/libs/kuda/src/module.c`](../../projects/kuda/libs/kuda/src/module.c) |
| 发射校验与参数打包 | [`projects/kuda/libs/kuda/src/launch.c`](../../projects/kuda/libs/kuda/src/launch.c) |
| 显存 / 流 / occupancy 包装 | [`mem.c`](../../projects/kuda/libs/kuda/src/mem.c)、[`stream.c`](../../projects/kuda/libs/kuda/src/stream.c)、[`occupancy.c`](../../projects/kuda/libs/kuda/src/occupancy.c) |
| CUDA 兼容 graph（建图、捕获、实例化、回放） | [`projects/kuda/libs/kuda/src/graph.c`](../../projects/kuda/libs/kuda/src/graph.c)——专章 [32](32-kuda-graph.zh.md) |
| 内置 CPU 模拟后端 | [`projects/kuda/libs/kuda/src/backend_sim.c`](../../projects/kuda/libs/kuda/src/backend_sim.c) |
| 模拟模块描述符格式 | [`projects/kuda/libs/kuda/include/kuda_sim.h`](../../projects/kuda/libs/kuda/include/kuda_sim.h) |
| 弱符号 BSP 兜底 | [`projects/kuda/libs/kuda/src/bsp_default.c`](../../projects/kuda/libs/kuda/src/bsp_default.c) |
| Adreno 690 KUDA BSP | [`hardwares/qcom/8gen3/system/libs/kuda/src/backend.c`](../../hardwares/qcom/8gen3/system/libs/kuda/src/backend.c)、[`image.c`](../../hardwares/qcom/8gen3/system/libs/kuda/src/image.c) |
| `ops.q8b` 镜像格式 | [`hardwares/qcom/8gen3/system/libs/kuda/include/q8b_kuda_image.h`](../../hardwares/qcom/8gen3/system/libs/kuda/include/q8b_kuda_image.h) |
| 宿主端算子镜像生成器 | [`hardwares/qcom/8gen3/system/libs/kuda/tools/generate.c`](../../hardwares/qcom/8gen3/system/libs/kuda/tools/generate.c) + `shaders/*.comp` |
| 板级测试/基准应用 | [`hardwares/qcom/8gen3/system/libs/kuda/test/vec_add.c`](../../hardwares/qcom/8gen3/system/libs/kuda/test/vec_add.c) |
| GA10B 对 cubin/QMD 的复用 | [`hardwares/nvidia/orin.nano/system/libs/ga10b/ga10b_compute.c`](../../hardwares/nvidia/orin.nano/system/libs/ga10b/ga10b_compute.c) |
| raspi5 VideoCore VII KUDA BSP | [`hardwares/raspi5/system/libs/kuda/src/backend.c`](../../hardwares/raspi5/system/libs/kuda/src/backend.c)、[`image.c`](../../hardwares/raspi5/system/libs/kuda/src/image.c) |
| `ops.v3d` 镜像格式 | [`hardwares/raspi5/system/libs/kuda/include/v3d_kuda_image.h`](../../hardwares/raspi5/system/libs/kuda/include/v3d_kuda_image.h) |
| raspi5 板级测试 / graph 测试 | [`hardwares/raspi5/system/libs/kuda/test/vec_add.c`](../../hardwares/raspi5/system/libs/kuda/test/vec_add.c)、[`test/graph.c`](../../hardwares/raspi5/system/libs/kuda/test/graph.c) |
| Strix Halo gfx1151 KUDA BSP（g2dd 通道） | [`hardwares/amd/strix.halo/system/libs/kuda/src/backend_g2d.c`](../../hardwares/amd/strix.halo/system/libs/kuda/src/backend_g2d.c)、[`bsp_cl.c`](../../hardwares/amd/strix.halo/system/libs/bsp/src/bsp_cl.c) |
| Apple M4 AGX KUDA BSP（g2dd 通道） | [`hardwares/apple/m4/system/libs/kuda/src/backend.c`](../../hardwares/apple/m4/system/libs/kuda/src/backend.c)、[`image.c`](../../hardwares/apple/m4/system/libs/kuda/src/image.c) |
| `ops.m4` 镜像格式 | [`hardwares/apple/m4/system/libs/kuda/include/`](../../hardwares/apple/m4/system/libs/kuda/include/) |
| raspi5 上板流程与实测结果 | [`raspi5-kuda-step-by-step.zh.md`](../benchmark/raspi5-kuda-step-by-step.zh.md) |
| M4 上板流程与实测结果 | [`apple-m4-kuda-step-by-step.zh.md`](../benchmark/apple-m4-kuda-step-by-step.zh.md) |
| 板级测试流程与实测结果 | [`q8b-kuda-test-flow.md`](../../hardwares/qcom/8gen3/docs/q8b-kuda-test-flow.md)、[`q8b-kuda-gemv-optimization.md`](../../hardwares/qcom/8gen3/docs/q8b-kuda-gemv-optimization.md)、[`q8b-rebuild-llm-report-20261201.md`](../../hardwares/qcom/8gen3/docs/q8b-rebuild-llm-report-20261201.md) |

---

## 28.1 API 面：M0 承诺了什么

`kuda.h` 声明 `KUDA_VERSION 12000`，对 **M0 子集**镜像 NVIDIA driver API：

| 领域 | 函数 |
|---|---|
| 初始化 / 设备 | `kuInit`、`kuDriverGetVersion`、`kuDeviceGetCount/Get/GetName/TotalMem_v2/GetAttribute/ComputeCapability` |
| 上下文 | `kuCtxCreate_v2`、`kuCtxDestroy_v2`、`kuCtxSetCurrent/GetCurrent/Synchronize/GetDevice` |
| 模块 | `kuModuleLoad`（文件）、`kuModuleLoadData`（镜像）、`kuModuleUnload`、`kuModuleGetFunction` |
| 函数属性 | `kuFuncGetAttribute`、`kuFuncSetAttribute`（动态共享内存 opt-in） |
| 显存 | `kuMemAlloc_v2/Free_v2/GetInfo_v2`、`kuMemcpyHtoD/DtoH/DtoD_v2`、`kuMemsetD8/D32_v2` |
| 发射 | `kuLaunchKernel`（`kernelParams` 与 `extra` 两种形式都支持） |
| 流 / 事件 | 创建/销毁/同步/查询、`kuStreamWaitEvent`、`kuEventRecord/ElapsedTime` |
| Occupancy（占用率） | `kuOccupancyMaxActiveBlocksPerMultiprocessor[WithFlags]`、`kuOccupancyMaxPotentialBlockSize[WithFlags]` |
| Graph | `kuGraphCreate/Destroy/AddKernelNode/AddEmptyNode/AddDependencies/GetNodes/KernelNodeSetParams/Instantiate/ExecDestroy/Launch`、`kuStreamBeginCapture/EndCapture/IsCapturing/GetCaptureInfo`——见 [32 KUDA Graph](32-kuda-graph.zh.md) |
| 错误 | `kuGetErrorString`、`kuGetErrorName` |

平名别名（`#define kuMemAlloc kuMemAlloc_v2`……）与 NVIDIA 头文件一致，
所以既有 driver API 源码只需改前缀。

**刻意不实现**（头文件里写明）：PTX JIT（离线用自研 `kudacc` 或
`nvcc -cubin` 编译）、array/纹理、图形互操作、统一/托管内存、IPC 句柄。
CUDA graph **已实现**——完整的 `cuGraph*` driver API 面加流捕获，无
graph 路径的后端诚实返回 `NOT_SUPPORTED` 降级；见专章
[32 KUDA Graph](32-kuda-graph.zh.md)。

排除 PTX JIT 是**范围决策而非缺项**：KUDA 的工作负载是封闭的推理算子集，
一次离线 `kudacc`/`nvcc` 编译即以 `kfatbin` 覆盖全部目标家族；而 PTX 作为
NVIDIA 虚拟 ISA，对 Adreno、V3D 与 RVV 后端毫无意义。运行时 PTX 路径只会
在设备上重复建设离线编译器，徒增加载延迟与常驻编译器内存而无收益。这也
不是全 OS 层面对 JIT 的否定：EwokOS 其他层的动态工作负载（着色器、
JavaScript）仍走 on-device JIT。

自研替代编译器 kudacc 已远超起步阶段（见 28.8 与
[31 kudacc](31-kudacc.zh.md)）：在 GA10B（Orin Nano）上其编译的算子集已
对照 nvcc 参考档板级验证逐位一致，并驱动连贯的 LLM 解码约 19 tok/s；
在 raspi5（VideoCore VII）上编译出的 V3D 算子镜像已通过板上正确性套件
并驱动量化 LLM 解码（28.6）；Adreno 690 一侧设备数值等价已板级签核
（68 核 q8b 镜像贪心 id 与 generate.c 基线逐位一致，pp/tg 追平并反超基线）。

**与 NVIDIA 的已声明偏差**：当前上下文是*进程级*而非线程级；库不是线程
安全的；销毁上下文会连带释放其模块、流、事件与显存（CUDA 把这些留给调用者）。

## 28.2 核心/BSP 分层与链接契约

```
 libkuda.a  (projects/kuda —— 机器无关)
   api.c / module.c / mem.c / launch.c / stream.c / occupancy.c
   负责: 句柄校验、对象生命周期、参数打包
   内置: backend_sim.c (CPU 兜底，永远在场)
        │  struct kuda_backend 虚表 (internal.h)
        ▼
 libkudabsp.a  (hardwares/<vendor>/<hw>/system/libs/kuda —— 每机器一份)
   二进制镜像解析、设备模型、硬件提交、算子集
   今天: qcom/8gen3 (Adreno 690)、nvidia/orin.nano (GA10B)、
         spacemit/k3 (A100 RVV)、raspi5 (VideoCore VII V3D 7.1)、
         zhihe/a210 (TORQ RVV)、amd/strix.halo (Radeon 8060S gfx1151)、
         apple/m4 (AGX Apple9)
```

核心只通过 `struct kuda_backend` 虚表与后端对话——覆盖 probe、设备查询、
上下文创建/销毁/同步、模块加载/卸载、分配/释放/memcpy/memset、launch，
以及完整的流/事件操作集。凡触碰设备或镜像格式的代码都住在 BSP 里。

跨越边界的有四个符号：`kuda_backend_bsp`（硬件后端选择器；返回 NULL 时
`kuInit` 走模拟器）、`kuda_sim_module_ops`、`kuda_sim_device_attr` 与
`kuda_sim_arch_ok`（BSP 提供模拟设备模型，让模拟器报告与本机 GPU 路径
*相同的限制*）。`bsp_default.c` 提供**弱符号兜底**，只链核心也能活。要把
强定义从 BSP 归档里拉出来，机器 Makefile 把 BSP 库放在 `--start-group`
内、`libkuda.a` *之前*，并强制引用——下面是
`hardwares/qcom/8gen3/system/libs/kuda/Makefile` 里真实的链接行：

```make
$(LD) -Ttext=100 $< -u kuda_backend_bsp -u kuda_sim_module_ops \
        --start-group $(BSP_LIB) $(KUDA_LIB) --end-group \
        -L$(BUILD_DIR)/lib -lg2dclient -lopenlibm $(EWOK_LIBC) -o $@
```

所有权基于侵入式链表：上下文拥有其模块、流、事件；模块拥有它发出去的函数
句柄。销毁拥有者即销毁其所拥有的一切，因此没有句柄能活得比它指向的对象更久。

## 28.3 核心走查

**`api.c`——初始化与存活判定。** `kuInit` 向 `kuda_backend_bsp()` 要后端
并调用其 `probe()`；若 BSP 报告零设备（驱动节点不存在、门控未开），核心
回退到 `kuda_backend_sim()`。句柄校验从不解引用句柄本身：`kuda_ctx_live` /
`kuda_mod_live` / `kuda_func_live` / `kuda_stream_live` / `kuda_event_live`
遍历存活链表，因此指向已销毁对象的陈旧句柄会被拒绝，而不触碰已释放内存。
`kuCtxCreate_v2` 创建即置为当前上下文；`kuCtxDestroy_v2` 按
事件 → 流 → 模块级联销毁，再调后端的 `ctx_destroy`（释放上下文仍拥有的
每一笔显存分配）。

**`module.c`——一个加载器，两种镜像。** `kuModuleLoadData` 先看头四个
字节：magic 为 `KUDA_SIM_MODULE_MAGIC`（`"ESIM"`）即模拟描述符表（C kernel
孪生体）；其余一律交给 BSP 的 `module_load_image`——校验格式、接管一份
拷贝（`mod->image_copy`）、填写格式无关的 kernel 表
（`struct kuda_kernel_info`：名字、逐参数偏移/尺寸窗口、`param_base`——
cubin cbank0 为 0x160——静态共享字节数、帧尺寸、寄存器数、cbank0 尺寸）。
`kuModuleGetFunction` **每个 kernel 只发一个句柄**（重复查找返回同一对象）。
`kuFuncGetAttribute` 从这张表作答（`PTX_VERSION` 恒 0——纯二进制；
`BINARY_VERSION` 是模块的 arch 标签）；`kuFuncSetAttribute` 实现动态共享
内存 opt-in，按设备的 `MAX_SHARED_MEMORY_PER_BLOCK_OPTIN` 减去 kernel
静态共享尺寸来校验。

**`launch.c`——校验、打包、派发。** `kuLaunchKernel` 先按设备属性校验
grid/block 维度与线程总数；然后 `pack_params` 用每个参数的 BSP 声明
偏移/尺寸，把 `kernelParams` 数组打包成零填充的参数窗口（栈上
64×`uint64_t` 缓冲覆盖常见情形，更大的窗口走堆）。`extra` 形式
（`KU_LAUNCH_PARAM_BUFFER_POINTER` / `_SIZE`）同样接受。静态+动态共享内存
超过 opt-in 上限时，在任何提交之前就返回
`KUDA_ERROR_LAUNCH_OUT_OF_RESOURCES`。打包好的窗口连同 grid/block/smem/
stream 以 `struct kuda_launch_cfg` 交给后端。

**`mem.c` / `stream.c` / `occupancy.c`** 是虚表之上带校验的薄包装；
occupancy 计算使用设备属性与 kernel 的寄存器/共享占用。

## 28.4 CPU 模拟后端

`backend_sim.c` 是永远在场的兜底——与图形栈其余部分同一份"CPU 是参照"
契约：

- **显存即宿主内存**：每笔分配是一次带 16 字节跟踪头的 `malloc`；
  `sim_range` 拿存活分配表校验每一次 memcpy/memset/launch 的参数
  （重复释放会被拒绝）。模拟设备报告总量 8 GB。
- **kernel 是 GPU 算子的 C 孪生体**，经 `kuda_sim.h` 描述符表注册。
  harness 按 grid × block 循环，每线程调用一次孪生体，喂的是与 GPU 路径
  完全相同的*打包参数窗口*——参数打包因此被同样地演练。孪生体必须逐线程
  独立（无 `__syncthreads`/`__shared__`）；需要块级协作的 kernel 置
  `KUDA_SIM_KERNEL_WHOLE_LAUNCH`，一次调用算完整次发射。
- **真 cubin 可以绑定孪生体**：BSP 的镜像解析器在模拟路径上同样填 kernel
  表，`sim_abi_matches` 会拒绝发射，除非 cubin 的参数布局与孪生体的
  `param_size[]` 表一致——这是 GPU 版与 CPU 版算子之间一次廉价的
  ABI（Application Binary Interface，应用二进制接口）交叉校验。
- **流是空操作，事件是真的**：一切同步执行，但事件用 `CLOCK_MONOTONIC`
  打时间戳，`kuEventElapsedTime` 依然量得出有意义的东西。
- 模拟设备模型来自 BSP（`kuda_sim_device_attr`），所以在 8gen3 上跑模拟
  报告的是 Adreno 形态的限制，而不是泛型数值。

可选的算子树（`projects/kuda/libs/kuda/ops`，单源 `.cu` kernel：nvcc 编出
GPU 版，`-DKUDA_SIM` 编出 C 孪生体）名副其实是*可选*的：缺席时弱符号
`kuda_sim_module_ops` 兜底生效，硬件镜像路径照常工作。

## 28.5 Adreno 690 BSP：GLSL compute 上的 CUDA 形态算子

已交付的硬件后端位于 `hardwares/qcom/8gen3/system/libs/kuda`，走与 OpenCL
相同的 `g2dd` / `g2dclient` 计算路径（[27.4](27-gpu.zh.md)）。

**探测与设备模型。** `q8b_probe` 要求环境里有 `ADRENO_ENABLE` *且*
`g2d_get_version() == 690`。设备模型报告：每 block 1024 线程、warp（线程
束）尺寸 64、8 个 SM（Streaming Multiprocessor，流式多处理器）、每 block
32 KB 共享内存、compute capability 6.0、总量 8 GB——刻意套在 a6xx 计算
引擎外面的 CUDA 形态门面。

**算子镜像：`ops.q8b`。** 这个 BSP 不吃 cubin，吃一种专用镜像（magic
`0x3844514B`，`"KUDQ"`）：一个头、每 kernel 一条记录（名字、`local_size`、
共享/帧/寄存器/cbank0 尺寸、参数窗口、指针序号、标量→uniform dword 映射、
`rows_per_group`），以及序列化的 **ir3 程序 blob**。镜像在*宿主端*生成：
`tools/generate.c` + `tools/Makefile.host` 把 `shaders/*.comp`（GLSL
compute）经共享 mesa 前端与 freedreno/ir3 后端编译，再打包记录。
`image.c` 加载时严格校验（local_size 乘积 ≤ 256、blob 8 字节对齐、blob
尺寸 ≥ `adreno_prog_blob_t`、参数数量/尺寸上限），每个 blob 经
`g2d_cl_program` 上传。

**显存。** 分配来自 64 MB 物理连续 shm（shared memory，共享内存）池
（最小分配 1 MB、256 字节对齐）；一块 256 字节的 uniform shm 承载标量
参数。`CUdeviceptr` 就是池切片的宿主虚拟地址——GPU 读同一批物理页
（零拷贝，CB0（Constant Bank 0，常量 bank 0）恒等映射）。

**发射：延迟、批处理、链式。** 发射是*入队*而非提交：`q8b_launch` 把
CUDA grid 换算成 workgroup（尊重记录里的 `local_size` 与 `rows_per_group`
覆写），指针参数绑成 shm 子区间、标量绑成 uniform dword，然后调
`g2d_cl_dispatch_deferred`。小发射（≤ 128 workgroup）攒进至多
`G2D_CL_BATCH_MAX`（8）条的批次，经 `g2d_cl_dispatch_batch` 一起 flush——
一个门铃、一个 fence。flush 发生在 CPU 触碰显存之前（`memcpy`/`free`/
`ctx_sync` 都先调 `q8b_finish`），因为入队的发射可能还在跑。两个环境变量
让 A/B 测试轻而易举：`KUDA_Q8B_SYNC=1` 每次发射都跑到底；
`KUDA_Q8B_BATCH=0` 每次发射独占一次驱动往返。

提交层还做过**链式 IB**（Indirect Buffer，间接缓冲）优化（一个 decode
step 的诸发射构建进同一个 IB，且上一次提交还在执行时就开始构建）与
**ring 排队**（用第二个暂存 IB 先敲门铃，再等上一个 fence）。板级 A/B
数据见
[`q8b-kuda-gemv-optimization.md`](../../hardwares/qcom/8gen3/docs/q8b-kuda-gemv-optimization.md)。

**算子集就是一套 LLM decode 栈。** `shaders/` 里有 `vec_add`、`vec_mul`、
`gemv`（General Matrix-Vector multiply，通用矩阵-向量乘）、`rmsnorm`
（Root Mean Square Normalization，均方根归一化）、`add_rmsnorm`、`silu`、
`silu_mul`、`rope_*`（Rotary Position Embedding，旋转位置编码的各变体）、
`argmax_f32`、`attention_decode_gqa(_sc)`（Grouped-Query Attention，分组
查询注意力），以及面向 llama.cpp K-quant 权重的量化 GEMV kernel
`q4k_gemv(3)` / `q6k_gemv(3)` / `q4k_row` / `q6k_row`。新模型家族又补了四个
shader：`ssm_conv_silu`（因果卷积 + SiLU 门控）、`gdn_step`（gated
delta-net 单步）、`rope_neox_part`（部分 GPT-NeoX 旋转编码）与
`sigmoid_mul`（输出门控）；加上它们后镜像共 42 个 kernel（`ops.q8b`
210440 B，md5 `ac54ebe3…`），Q8B 上 `LLM_ONLY=qwen4exp llm --selftest
/lib/kuda/ops.q8b` 以 `selftest: 478 passed, 0 failed` 跑完该段
（`LLM_SPEC_K=2`）。在 Radxa Dragon Q8B（Adreno 690）上的实测（来自
上文链接的板级报告）：

| 负载 | 结果 |
|---|---|
| `vec_add` 流式带宽（参照） | 46.69 GB/s |
| Llama-3.2-1B Q4_K_M decode | 约 50.7 tok/s（16 token 与 96 token 两轮一致；tok/s 即每秒 token 数） |
| Qwen3-4B Q4_K_M decode | 约 15.6–15.9 tok/s |
| chain / ring A/B | 49.12 vs 48.45 tok/s；49.60 vs 49.07 tok/s |

报告明确这些是当前实现的*实测*值，不是硬件峰值宣称——量化 GEMV kernel
跑在 42–45 GB/s，对照 46.69 GB/s 的流式参照，剩余的每 step 差距在报告里
逐项列明。

## 28.6 GA10B：共用的 cubin/QMD 机器与 Orin KUDA BSP

`ga10b_compute.c` 解析真实 nvcc sm_87 cubin（CUDA binary，CUDA 二进制
模块），用来自 `projects/kuda` 的宿主验证过的 cubin 解析器与 QMD（Queue
Meta Data，队列元数据）v3.0 构建器发射（其头注释点名
`libs/kuda/src/cubin.c`、`qmd.c`），并共用 KUDA 核心也在用的 cbank0 参数
窗口约定（`param_base` 0x160）。`vectorAdd` 已板级验证
（[27.5](27-gpu.zh.md)）。

在 Orin Nano 上，这套机器现在已被真正的 **KUDA BSP** 包装
（[`hardwares/nvidia/orin.nano/system/libs/kuda/src/backend.c`](../../hardwares/nvidia/orin.nano/system/libs/kuda/src/backend.c)）：
它在 `ga10b` 驱动之上填充与 Adreno BSP 相同的后端虚表，包括 graph
回调——实例化为每个节点预构建 QMD 模板，graph exec 以一次门铃回放整个
批次（[32.6](32-kuda-graph.zh.md)）。没有任何 BSP 的机器上，KUDA 应用
仍跑内置 CPU 模拟器。

### SpacemiT K3 RVK 路径：A100 核上的编译型 CUDA

K3 BSP
（[`k3_kuda_backend.c`](../../hardwares/spacemit/k3/system/libs/kuda/src/k3_kuda_backend.c)）
增加了第三个硬件家族：它加载 **kudacc 编译的 `.rvk` / `.kfatbin`
模块**——RV64+RVV PIC（Position-Independent Code，位置无关代码）镜像，
`rvk_image` ABI v5——并在 8× A100 AI 核（RVV 1.0 VLEN=1024 + SpacemiT
IME2 矩阵扩展）上执行。内核从板卡 FDT 发现 A100 TCM（Tightly-Coupled
Memory，紧耦合内存）窗口并允许用户态映射；BSP 另带 IME2 权重 tile
缓存。ABI v5 的 `hw_caps` 让新镜像在加载时探测 IME2，配旧 BSP 时回退
到纯 RVV。`k3_rvk_check` 在板上验证算子集（逐算子误差检查 + 8× A100
微基准，`K3_RVK_CHECK_ALL_PASSED`），`projects/llm` 已在同一批编译
模块上跑 GGUF 推理。构建/QEMU/上板流程见
[K3 快速上手](../../hardwares/spacemit/k3/docs/QUICKSTART.zh.md)；
编译器一侧见 [31.2](31-kudacc.zh.md) 的 RISC-V 分支。

### raspi5 V3D 路径：VideoCore VII 上 kudacc 编译的 QPU kernel

raspi5 BSP
（[`backend.c`](../../hardwares/raspi5/system/libs/kuda/src/backend.c)）
把 VideoCore VII 的 **V3D 7.1** 计算块加为第四个硬件家族，走与 Adreno BSP
及 OpenCL/Vulkan 计算路径相同的 `g2dd` / `g2dclient` CL 传输
（[27.4](27-gpu.zh.md)）。

**探测与设备模型。** `v3d_probe` 要求 `g2d_get_version() == 71`
（`V3D_ENABLE=0` 强制走 CPU 模拟器）。设备模型如实报告 CSD 形态：
每 block 256 线程、warp 尺寸 16（QPU lane）、**零共享内存**（CL 路径
拒绝）、4 个 SSBO binding 点、总量 8 GB。

**算子镜像：`ops.v3d`。** BSP 消费 `KVD7` magic 的镜像
（[`v3d_kuda_image.h`](../../hardwares/raspi5/system/libs/kuda/include/v3d_kuda_image.h)）：
一个头、每 kernel 一条记录（名字、`local_size`、`param_base` 0x160 的参数
窗口、指针序号、标量→uniform dword 映射、`rows_per_group`、`grid_stride`、
spill 尺寸），以及纯 compute 的 QPU 程序 blob。镜像由 **kudacc 自己编译**
（`kudacc --target raspi5`，见 [31.2](31-kudacc.zh.md)）：同一份
`ops/*.cu` 源码，经共享 `pglcompiler` 前端与本机的 `v3dcompiler`
（NIR → V3D 7.1 QPU）。超出 V3D CL 子集的 kernel（共享内存、warp shuffle、
>4 个指针、>256 线程）在编译期带明确提示被略去——当前 ops 源码略去 19 核，
出货镜像含 55 个 kernel（含两个 q6k pad 布局整字加载孪生核
`q6k_gemvw`/`q6k_roww`，以及下文无共享内存的 `argmax_f32_parts`）。

**无共享内存的设备端 argmax。** 经典 `argmax_f32` 的归约依赖共享内存，
在 V3D 上被略去；`#ifdef KUDACC_V3D` 孪生核 `argmax_f32_parts`
（`__launch_bounds__(256)`，无共享内存）让 1024 个线程跨步扫描 logits，
各自经局部 union bitcast（kudacc 无 `__float_as_int` 内建）写出一对
`(值比特, 索引)`；llm 引擎在 `argmax_f32` 缺失时别名到该核，并在 host 以相同
的 NaN/平局规则归约这 1024 对。加载到 argmax 核后贪心解码留在设备端
（`gpu_greedy`），MTP 投机起草随之开启；仅有 host 贪心解码的平台，其 llm
selftest 会跳过 MTP 起草与 MTP 检查点检查，而不是报失败。

**发射：同步，带 grid 折叠。** 与 Adreno 的延迟 ring 不同，V3D CSD 引擎
是同步提交/等待引擎——每次 `g2d_cl_dispatch` 都跑到底，且本机的 `bsp_cl`
不带 `BSP_CL_DEFERRED`，所以后端从不使用 batch/defer 服务。记录里内置
两个发射形状杠杆：

- `rows_per_group`——无论调用者选了什么 grid，launcher 都按行数一遍
  覆盖来定 grid；
- `grid_stride`（源码里的 `// v3d_grid_stride` pragma）——CSD 每个
  workgroup 收约 0.9 µs 的固定建立开销，所以 grid-stride kernel 的
  dispatch 被折叠到 `V3D_GS_MAX_WG = 24` 个常驻 workgroup（每 QPU 2 个
  × 12 QPU）。vec_add 扫描实测折叠后约 8.9 GB/s，对照不折叠的数千
  workgroup 发射约 2.5 GB/s。

`gridDim`/`blockDim` 走**普通 uniform**（`u_gdim*`/`u_bdim*`）：CSD 的
QUNIFORM 解释器没有 num-workgroups 槽位，所以记录携带它们反射出的 dword
偏移，launcher 每次发射打包重整后的 grid / 烘焙的 block 形状。程序在首次
发射时惰性上传，驻留在客户端 LRU（12 个）里，因为守护进程的程序缓存是
很小的共享资源（16 槽，还要分光栅客户端）。显存来自与 Adreno BSP 相同的
64 MB 物理连续 shm 池（零拷贝；`KUDA_V3D_POOL=1` 让每笔分配都走池）。
graph 回调已填充：回放走同一条 `v3d_launch` dispatch
（[32](32-kuda-graph.zh.md)）。

**已板级验证。** `/bin/kuda_vec_add` 把子集算子集与独立 CPU 参照对拍
——含 q6k pad 整字加载孪生核的 15 个差分用例（结尾
`RASPI5 V3D KUDA vec_add PASS`），`/bin/kuda_graph` 打印
`RASPI5_V3D_GRAPH_OK`，`projects/llm` 已在同一镜像上跑 GGUF 推理：
14 家族基线为 **0 FAIL / 504 PASS**；加入无共享内存的 `argmax_f32_parts` 孪生核后
（55 核镜像，218844 B，md5 `8c409ba4…`），贪心解码留在设备端、MTP 投机起草开启——
2026-12-26 复测子集 **432/0**（`qwen35`）与 **700/0**（`llama,gemma4,qwen3`，子串
同时选中 qwen35），起草/验证与 MTP 检查点步骤全绿。引擎在上传时把
Q6_K 权重重排为 212 字节 4 对齐块布局（`LLM_Q6PAD=0` 可回退），q6k 整字
加载核因此流式达 **1.06 GB/s，对逐字节的 0.43**——小合成模型解码在重排后
约 15.5 tok/s，多核 CSD 发射窗口（`csdsgid`，默认开启）后约 **18.6 tok/s**，
kudacc 字索引修复 + attention 在线 softmax 后现约 **23.4 tok/s**
（prefill 约 39.1）。流式 `vec_add` 多核发证实测约 11.1 GB/s。
构建/SD/上板流程与完整测量日志（q4k 整字加载 + affine 因子分解的 A/B、
q6k 212 字节 pad 重排、`csdsgid`，以及编译器修复 + 在线 softmax）见
[raspi5 KUDA 分步指南](../benchmark/raspi5-kuda-step-by-step.zh.md)。

### Strix Halo gfx1151 路径：KUDA 搭乘 GUI 守护进程的 CL 通道

AMD Strix Halo BSP
（[`backend_g2d.c`](../../hardwares/amd/strix.halo/system/libs/kuda/src/backend_g2d.c)）
新增 Radeon 8060S（RDNA 3.5，gfx1151）——也是第一个**不独占 GPU** 的
KUDA 后端。板子带 GUI 启动，`g2dd` 已持有 MES compute 队列；MES 每次
启动只接受一次队列建立，第二个独占所有者不可能存在。因此该后端不重新
初始化硬件，而是搭乘守护进程已有的 CL 通道（构建时
`make KUDA_BACKEND=backend_g2d` 选择；默认 `backend` 仍是 native
`llm`/kudacc 栈使用的独占直连路径）：

- **新 verb，同一条通道。** `G2D_DEV_CNTL_CL_DISPATCH_KARG`
  （[`g2dclient.h`](../../system/gui/libs/g2dclient/include/g2dclient/g2dclient.h)）
  把原始 kernel 参数块送给 `g2dd`，其处理函数
  （[`bsp_cl_dispatch_karg`](../../hardwares/amd/strix.halo/system/libs/bsp/src/bsp_cl.c)）
  把指针基址映射进 GPU 的 GART，并在共享 CP ring 上发射——与 GUI 的
  2D/3D 工作同一条 ring。
- **客户端 VA，物理地址发射。** `kuMemAlloc` 返回由内核 **`sys_dma`
  池**（`dma_alloc`）支撑的客户端 VA：≥1MB 的分配独占一段物理连续
  run，小分配共享 32MB 的 dma bump 池，最后一个切片释放时整池归还
  内核。这块内存在 GUI 的 shm 窗口之外，容量即 `kernel.conf
  contig_phy_range` 跨度（经 `sys_get_sys_info` 运行时查询，可上调至
  接近板载 RAM）—— 足以承载设备常驻的多 GB 模型。torch 子集把原始
  dptr 直接填进 kernel 指针参数，因此后端的发射路径先经自身的分配表
  把每个指针解析到物理基址后再发送；daemon 映射的是*物理*基址。漏掉
  这步转换会让 shader 读到垃圾并卡死队列。
- **算子镜像。** `ops.gfx1151` 由 kudacc 的 AMDGPU 目标从共享
  `ops_all.cu` 编译（[31](31-kudacc.zh.md)）；BSP 解析与 native `llm`
  路径相同的记录格式。
- **共存契约。** 计算派发与 GUI 渲染共享一条队列、一把提交锁；fence
  等待停靠在定时器上（短自旋后 1ms 休眠），空闲 daemon 约 0% CPU。
  MES 状态每次启动只建立一次，更换 daemon 二进制必须 reboot，不能热重启。

**上板验证。** Strix Halo 真机、GUI 存活：torch `matmul` 结果精确
（ones(256)² = 256；arange(4)² 与纯 Python 参考一致），SGLang 子集
39 用例套件在真实 GPU 上 0.94s 通过（设备名
`AMD Radeon 8060S (gfx1151, Strix Halo)`），期间 `g2dd` 空闲 0% CPU、
窗口系统持续渲染（[34](34-sglang.zh.md)）。vLLM/SGLang 子集还把真实的
~800MB Llama-3.2-1B GGUF 完整设备常驻在这块 `sys_dma` 内存里 —— 权重、
KV cache 与 rope 表全程不进进程堆（python3 堆 43MB）—— 并从板上经
HTTP 对外服务（[30](30-vllm.zh.md)、[34](34-sglang.zh.md)）。

### Apple M4 AGX 路径：守护进程通道上的动态着色器注册

M4 BSP
（[`backend.c`](../../hardwares/apple/m4/system/libs/kuda/src/backend.c)、
[`image.c`](../../hardwares/apple/m4/system/libs/kuda/src/image.c)）是第二个
**不独占 GPU** 的后端——与 Strix Halo 一样搭乘 `g2dd`，后者自启动起就持有
AGX 提交队列。新东西在于计算着色器是**运行时注册**的，而不是烘焙进一张
固定表。

- **`m4k` 镜像。** `kudacc --target apple.m4` 产出 `ops.m4`：一个头（magic、
  版本、kernel 数）加每 kernel 一条记录，携带 main/launch blob、资源绑定、
  uniform dword 索引与编译出的 local 形状。`m4_module_parse` 在任何东西
  触及 GPU 之前先校验整个结构：记录边界、`main`/`launch` 的 8 字节对齐、
  `resource_count ≤ 7`、`uniform_dwords ≤ 64` 且每个 dword 索引落在该窗口
  内、指针/标量序号、`param_total` 之内的参数，以及 `code_entry < main_bytes`。
- **惰性注册。** `m4_shader_register` 在首次使用时经 g2dd 通道上的
  `KLLM_REGISTER` verb 为每个 kernel 分配一个 AGX 动态槽位。
  `g2dd_handle_kllm_register`
  （[`g2dd.c`](../../system/gui/drivers/g2dd/g2dd.c)）把客户端 blob 当作
  不可信输入重新校验——magic、`cmd_bytes` 落在
  `[sizeof(hdr), 1MB]`、`cmd_va` 在 `sys_dma` 窗口内、随后对取整后的尺寸做
  `g2d_dma_map`——再由 `bsp_g2d_kllm_register` 复查偏移、尺寸、对齐、
  `code_entry`、local size ≤ 1024 与 NUL 结尾的名字，最后
  `agx_shader_register` 复查 `resource_binding[i] ≤ 7`。launch blob 的形状
  必须精确等于 `82 + 24 × N`。
- **发射归一化。** `m4_launch` 把 workgroup 数重新推导为
  `ceil(grid × block / 编译出的 local_size)`，其中 `local_size` 来自
  `__launch_bounds__`（默认 **128**），并经 params UBO 暴露
  `gridDim`/`blockDim`（`u_gdim` = group 数，`u_bdim` = 编译出的 local 形状），
  使 grid-stride 体里 `gridDim × blockDim` 仍等于总线程数。
  `rows_per_group` 类 kernel 改按其 ROWS 参数定尺寸。这让调用者按 wave64
  调好的发射**安全**，但未必**高效**——见 §31.7。
- **着色器表上限：一次 daemon 生命周期 64 个不同 kernel。** 动态表有 64 个
  槽位（`AGX_DYN_SHADER_MAX`）；完全相同的重复注册按内容哈希去重，但没有
  unregister verb，因此在一次 `g2dd` 生命周期内注册超过 64 个不同 kernel
  最终会返回 `LAUNCH_OUT_OF_RESOURCES`。
- **延迟批处理：一次往返一个 token，而不是一次一个 launch。** 每次
  `kuLaunchKernel` 把 job 及其参数页追加进每上下文的批命令缓冲；队列以一次
  `g2d_kllm_submit` 刷出，单个固件 Work 里最多链 **195 个 job**
  （`M4_KLLM_BATCH_MAX`），由 `g2dd` 在其 `agx_dispatch_kllm` 内跑到完成。
  每次 sync、设备内存访问或批满时刷出。逐 launch 提交实测每次往返约
  ~1.4 ms；批处理后边际成本仅 **~6.3 µs/job**——把整个 decode token
  （~123 次 launch）批进一次往返，正是让这条计算路径可用的关键。流、事件
  与时间戳都是空操作；`m4_graph_exec` 逐节点循环 `m4_launch` 进同一个批。
- **显存。** `m4_mem_alloc` 返回 16 KiB 对齐的 `dma_alloc` 内存，
  `m4_gpu_map` 从 `0x4000000000` 处的 bump 窗口发放 GPU VA。
  `m4_module_unload` 只释放客户端 id 表。
- **已声明的位宽收窄。** kudacc 没有 int64/fp64 降级，因此 `size_t` 权重
  偏移按 32 位计算。每张张量低于 4GB 时无碍，超过则溢出。

**kllm 路由。** M4 构建使用 `-DKLLM_SHARED_OPS=1`（它强制 `amd_ = true`，
即选中 shared-ops 绑定路径）与 `-DKLLM_NO_SHARED_POOL=1`，配合
`GPU_LIBS=-lkudabsp -lg2dclient`；`ops.m4` 被装载为
`/models/kllm_ops.cubin`。该路径查找 **125** 个 kernel 名——15 个必需
`LOOKUP` 加 110 个可选 `LOOKUP_OPT`——其中 **22** 个存在于 `ops.m4`：
15 个必需项全部解析成功（所以初始化通过），但所有 AMD 融合快路径都不在，
kllm 静默走未融合的回退。

**状态：已上板验证。** 70 核 `ops.m4`（915258 字节 `m4k` 载荷）通过板上
`kuda_vec_add` CPU 孪生套件，`llm` 解码路径在 AGX 上以逐位一致的 token id
运行，tg127 达 **204–206 tok/s**（相对未优化的 28.19 tok/s 基线提升
7.2 倍）；17 个被略去的 kernel 各自带明确理由。构建、部署、预期结果与完整
优化阶梯见 [M4 benchmark 指南](../benchmark/apple-m4-kuda-step-by-step.zh.md)；
与 Strix Halo 的效率对比见 [31 kudacc](31-kudacc.zh.md)。

## 28.7 动手试试

构建（8gen3，仓库根目录下）：

```sh
# 核心 + BSP + 默认 ops.q8b 镜像
make -C hardwares/qcom/8gen3/system/libs kuda HW=8gen3 ARCH=aarch64
# 板级测试应用（在 gui 库装好 libg2dclient 之后构建）
make -C hardwares/qcom/8gen3/system/libs kuda HW=8gen3 ARCH=aarch64 test
# 改过 shaders/*.comp 后重新生成算子镜像（宿主工具链）
make -C hardwares/qcom/8gen3/system/libs/kuda -f tools/Makefile.host image
```

板上运行（[`q8b-kuda-test-flow.md`](../../hardwares/qcom/8gen3/docs/q8b-kuda-test-flow.md)
里的 `.rd` profile 会带着 `ADRENO_ENABLE=1` 启动 `g2dd`）：

```sh
kuda_vec_add /lib/kuda/ops.q8b            # 正确性: CPU 孪生体 vs GPU
kuda_vec_add /lib/kuda/ops.q8b --bench    # 逐形状 ms/iter 与 GB/s
KUDA_BENCH_FILTER=scan ...                # 只测单权重 shader
KUDA_BENCH_FILTER=k3_ ...                 # 融合 kernel（输出 GB/s）
KUDA_Q8B_SYNC=1 ...                       # 同步发射（调试/A-B）
```

测试应用经 `kuModuleLoad` 加载镜像、`kuModuleGetFunction` 查 kernel，
把 GPU 结果与 CPU 参照对拍——与 `vktest`/`cltest` 同一套纪律。没有
`ADRENO_ENABLE`（或机器没有 BSP）时，`kuInit` 透明落到模拟器，同一份
源码照样跑。

构建与运行（raspi5）：

```sh
# 核心 + BSP + ops.v3d（IMAGE 规则先构建宿主 kudacc，再用
# --target raspi5 编译 projects/kuda/scripts/ops_all.cu）
make -C hardwares/raspi5/system/libs/kuda ARCH=aarch64 HW=raspi5
make -C hardwares/raspi5/system/libs/kuda ARCH=aarch64 HW=raspi5 test
# 板上（g2dd 已运行，V3D 7.1）：
kuda_vec_add /lib/kuda/ops.v3d            # 正确性 + 性能 harness
kuda_graph                                # 打印 RASPI5_V3D_GRAPH_OK
llm --selftest /lib/kuda/ops.v3d          # GPU vs double 门禁（含 qwen35/qwen4exp）
```

该层的第一个框架级消费者是 PyTorch 兼容推理子集（`projects/PyTorch`）：
普通 `torch` Python 代码在 CPython 3.12 移植上经同一族算子 dispatch ——
见 [29 KUDA 上的 PyTorch](29-pytorch.zh.md)。

## 28.8 kudacc：自研的 nvcc 兼容设备编译器

以上各节消费的都是*预构建*的算子镜像：`generate.c` 为 Adreno BSP 编译
手写的 `shaders/*.comp`，GA10B 路径则解析 nvcc 或 kudacc 产出的 cubin。
[`projects/kudacc`](../../projects/kudacc/README.md) 把这两个外部依赖都
去掉：它把 CPU 模拟器当作 C 孪生体编译的**同一份单源 `.cu` kernel**
（`projects/kuda/libs/kuda/ops/*.cu`）直接编译成各平台 GPU 二进制，
**既不需要 NVIDIA 工具链，也不需要手写的 `kernel_spec[]` 表**。
**状态：GA10B 已板级验证，raspi5 已板级验证，Adreno 690 已板级签核，
RV64+RVV 已经 QEMU 与 K3 板级验证，AMD gfx1151 已板级验证**——编译出的算子集在
Orin Nano 上对照 nvcc 参考档逐位一致（opseq），Llama 解码约 19 tok/s；
raspi5 上 V3D 镜像通过板上正确性套件并驱动量化 LLM 解码（28.6）；
Adreno 690 一侧设备数值等价已板级签核（68 核镜像贪心 id 逐位一致、
pp/tg 追平并反超基线，真模型速度待测）；RV 路径
（`kudacc-rv`）通过 VLEN=1024/256 的 QEMU 验证加 K3 A100 核上的
`k3_rvk_check`，GGUF LLM 推理已跑在编译产物上；AMD 后端
（`kudacc-amdgpu`，`--target strix.halo|gfx1151`）把预处理后的 CUDA TU
经 LLVM AMDGPU 设备编译编成独立 `ops.gfx1151` 镜像，已在 Radeon 8060S
上板级验证，覆盖 native `llm` 路径与 g2dd 通道框架栈（28.6）；
当前验证状态详见 [31 kudacc](31-kudacc.zh.md)。

```
.cu ── host cc -E -nostdinc（include/ 桩头文件）
    ── kfe        CUDA C 解析器（fork 自 opencl clc）→ AST
    ── codegen    逐 kernel 的 GLSL ES 3.10 compute + kmeta 旁车
    ── kudacc-nv  pglcompiler FE + nvcompiler     → sm_87 SASS → cubin
    ── kudacc-qc  pglcompiler FE + adrenocompiler → ir3/a6xx  → Adreno 镜像
    ── kudacc-v3d pglcompiler FE + v3dcompiler    → V3D 7.1 QPU → v3d 镜像
    ── kudacc-rv  RV64/RVV C99 codegen + 交叉 cc + ld.lld → .rvk PIC 镜像
    ── kudacc-amdgpu  LLVM AMDGPU 设备编译（HIP 模式）+ llvm-mc → gfx1151 镜像
    ── kfatbin 打包 {sm_87 条目, adreno 条目, v3d 条目, rvk 条目}
libkuda：按后端 arch 探测/选择 kfatbin → 既有 module_load_image 路径
```

**一个前端、五个后端、一个容器。** 驱动器
（[`src/driver.c`](../../projects/kudacc/src/driver.c)）照搬 nvcc 的 phase
设计：用 freestanding 桩头文件预处理、用 `kfe` 解析 CUDA、产出 GLSL
ES 3.10 加一份二进制元数据旁车（[`src/kmeta.h`](../../projects/kudacc/src/kmeta.h)），
再为每个目标 spawn 一个后端可执行文件。后端之所以是**独立可执行文件**，
是因为 `nvcompiler`、`adrenocompiler` 与 `v3dcompiler` 各自定义了
`pglc_*` 契约符号，无法链进同一个二进制。它们从不重新解析 CUDA：而是把
内嵌的 GLSL 经
共享的 `pglcompiler` 前端编译，把标量 uniform（`p<ordinal>`）反射到 dword
偏移、重映射 SSBO binding，再打包产物。RV 后端（`kudacc-rv`）跳过
GLSL 阶段，改发射 freestanding 的 RV64/RVV C99（见 [31.2](31-kudacc.zh.md)）。
AMD 后端（`kudacc-amdgpu`）同样绕过 GLSL 腰部：把预处理后的 CUDA TU
经 LLVM AMDGPU 设备编译编成独立 `ops.gfx1151` 镜像，不在默认 `all`
打包内（28.6）。默认输出是含各目标条目的
`.kfatbin`；`libkuda` 在加载时按当前后端 arch 选择匹配的那一个，于是
一份镜像能在 Orin Nano、8gen3、raspi5 与 SpacemiT K3 上跑。

**gridDim / blockDim 无需升级格式。** codegen 把 `gridDim` 发射为
`u_gdimx/y/z` uniform，把 `blockDim` 发射为 `u_bdimx/y/z` 运行时 uniform。
nv 与 qc 后端把 `u_gdim` 的 load 重写成 `load_num_workgroups`，各自从
launcher 早已填好的 dispatch grid 读取——nv 读 QMD 的 grid 字段
（`c[0][0x0c]`），qc 读 ir3 的 `IR3_DP_CS(num_work_groups_x)` 驱动参数
（由 `g2dd` 守护进程在每次 dispatch 时填入，见 `adreno_3d.c`）。v3d 后端
保留它们为普通 uniform（CSD 没有 num-workgroups QUNIFORM），由 launcher
每次发射打包数值。这复用了两个 GPU 目标上*既有*的 grid 字段：无需改 Adreno
记录格式、无需改发射路径，`generate.c` 的 v1 镜像也照旧加载。

**构建、测试、使用**（仅宿主 clang/gcc；不属于 EwokOS 镜像）：

```sh
make -C projects/kudacc            # bin/kudacc + kudacc-nv + kudacc-qc + kudacc-v3d + kudacc-rv
make -C projects/kudacc test       # 宿主套件: kfe / scope / codegen / pack
make -C projects/kudacc check-ops  # 对各 GPU 目标编译 ops_all.cu + 校验产物
# 重新生成出货的多 arch 镜像：
projects/kuda/scripts/build_kfatbin.sh   # → projects/kuda/cubin/ops.kfatbin
```

`check-ops` 在真实 ops TU（33 个 kernel，0 个 TU 失败）上跑完整流水线，
并把每个产物对照其加载器契约校验：`verify_multi` 用**真实的**
`projects/kuda` `cubin_parse` 解析 cubin；`verify_q8b` 把 Adreno 镜像对照
`image.c q8b_module_parse` 的精确结构契约校验；`verify_v3d` 镜像 raspi5
加载器的校验，并把 V3D 子集策略与旁车双向交叉核对。Adreno 上的设备数值
等价已板级签核（2026-12-17，68 核镜像贪心 id 与基线逐位一致，见 31 章）；
v3d 镜像已在 raspi5 上板级验证（28.6）。

CLI 从第一天起就是 nvcc 形态（`-o/-I/-D/-U/-E/-std/-arch=sm_87/-gencode/
-cubin/-fatbin`，外加
`--target qcom8gen3|orin.nano|raspi5|riscv64|spacemit.k3|all` 扩展）；
改变语义的 flag（`-use_fast_math`、`--fmad=false`……）与宿主阶段 flag（`-c`、
`-rdc=true`、`-ptx`……）都带诊断信息拒绝。**M1** 是对整个在树 `extern "C"`
C 风格子集的设备编译（无模板/WMMA/double）；**M2** 加入宿主编译与
`<<<grid,block,smem,stream>>>` 到 `kuLaunchKernel` 的 lowering；**M3** 经
同一 GLSL 阶段长出模板、fp16、`-ptx`、WMMA 与更多 arch。完整 CLI 矩阵
与里程碑细节见 [kudacc README](../../projects/kudacc/README.md)；专章
[31 kudacc](31-kudacc.zh.md) 逐阶段走查这套统一编译架构（附图）及其
当前开发/验证状态。

---

回到 [27 主流平台的 GPU 支持](27-gpu.zh.md) 看同一套栈的图形侧；
CUDA 兼容 graph 特性有专章 [32 KUDA Graph](32-kuda-graph.zh.md)；
不认识的缩写请查[术语表](99-glossary.zh.md)。