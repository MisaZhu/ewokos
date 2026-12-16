# 32 KUDA Graph：CUDA 兼容的发射编排

> 语言：[English](32-kuda-graph.md) | **中文**
>
> 目标：理解 `projects/kuda` 的 CUDA graph（计算图）特性——为什么它做在
> 运行时库而不是编译器里，`CUgraph` / `CUgraphExec` / `CUgraphNode` 对象
> 模型与 stream capture（流捕获）如何构建在 M0 子集之上，实例化如何预填
> 硬件发射描述符、让整张图以**一次 doorbell（门铃）**回放，以及没有
> graph 路径的后端如何诚实地优雅降级而不是把应用弄坏。
>
> 请先读 [28 KUDA](28-kuda.zh.md) 了解本章扩展的核心/BSP 分层与发射路径；
> [27 GPU 支持](27-gpu.zh.md) 解释批处理路径所依托的 GA10B 队列/门铃机器。
> 术语汇总在[术语表](99-glossary.zh.md)。

CUDA graph 把一组内核发射及其依赖关系录制一次，之后用一次调用回放整个
批次。KUDA 实现了 driver API 的 graph 面（`cuGraph*` → `kuGraph*`，类型
与错误码一致），**首要目标是接口兼容**——既有使用 graph 的 CUDA
driver API 源码只需改前缀即可编译运行。性能是受欢迎的副产品，不是设计
出发点：编译器（`kudacc`，[31 章](31-kudacc.zh.md)）**完全不动**，因为
每个内核本来就可独立发射；graph 是纯粹的发射编排。

三个决定塑造了实现：

1. **做在运行时，不做在编译器。** graph 是 `libkuda` 里的对象
   （[`graph.c`](../../projects/kuda/libs/kuda/src/graph.c)）；没有新的
   编译阶段，没有新的二进制格式。
2. **唯一捕获点。** 所有发射本来就汇聚到 `kuLaunchKernel`，所以流捕获
   只是那一个入口上的一次标志检查——不需要驱动侧的捕获机器。
3. **预填描述符，一次门铃。** 内核参数在建节点时就快照进 kmeta 参数
   窗口，实例化因此能把完整打包的发射数组交给 BSP；BSP 一次性预构建
   硬件描述符（GA10B 上是 QMD，Queue Meta Data，队列元数据），graph
   exec 只补每次发射的槽位，并为**整个批次敲一次门铃**。

下面每个代码引用都指向真实文件：

| 部件 | 文件 |
|---|---|
| graph API 与类型（`CUgraph`、`KUDA_KERNEL_NODE_PARAMS`、捕获枚举） | [`projects/kuda/libs/kuda/include/kuda.h`](../../projects/kuda/libs/kuda/include/kuda.h) |
| 对象模型、显式建图、捕获、实例化、发射 | [`projects/kuda/libs/kuda/src/graph.c`](../../projects/kuda/libs/kuda/src/graph.c) |
| 唯一发射入口上的捕获拦截 | [`projects/kuda/libs/kuda/src/launch.c`](../../projects/kuda/libs/kuda/src/launch.c) |
| event record/wait 捕获钩子、流销毁失效化 | [`projects/kuda/libs/kuda/src/stream.c`](../../projects/kuda/libs/kuda/src/stream.c) |
| memcpy/memset 捕获守卫 | [`projects/kuda/libs/kuda/src/mem.c`](../../projects/kuda/libs/kuda/src/mem.c) |
| 后端 vtable（`graph_instantiate` / `graph_exec` / `graph_exec_destroy`） | [`projects/kuda/libs/kuda/src/internal.h`](../../projects/kuda/libs/kuda/src/internal.h) |
| CPU 模拟器的 graph 回放 | [`projects/kuda/libs/kuda/src/backend_sim.c`](../../projects/kuda/libs/kuda/src/backend_sim.c) |
| Orin KUDA BSP 的 graph 胶合层 | [`hardwares/nvidia/orin.nano/system/libs/kuda/src/backend.c`](../../hardwares/nvidia/orin.nano/system/libs/kuda/src/backend.c) |
| K3 RVV BSP 的 graph 回放（有序 `k3_launch` 分发） | [`hardwares/spacemit/k3/system/libs/kuda/src/k3_kuda_backend.c`](../../hardwares/spacemit/k3/system/libs/kuda/src/k3_kuda_backend.c) |
| 驱动批处理：模板、一次门铃 exec、队列满重试 | [`ga10b_dev.c`](../../hardwares/nvidia/orin.nano/system/libs/ga10b/ga10b_dev.c)、[`ga10b_compute.c`](../../hardwares/nvidia/orin.nano/system/libs/ga10b/ga10b_compute.c) |
| 驱动 graph API 契约 | [`ga10b_dev.h`](../../hardwares/nvidia/orin.nano/system/libs/ga10b/include/ga10b/ga10b_dev.h) |
| 宿主 graph 套件（185 断言） | [`projects/kuda/tests/host/test_graph.c`](../../projects/kuda/tests/host/test_graph.c) |
| 宿主运行脚本 + sanitizer 开关 | [`projects/kuda/scripts/run_host_tests.sh`](../../projects/kuda/scripts/run_host_tests.sh) |
| Orin 驱动层桩测试（模板 / 一次门铃） | [`test_graph_tpl.c`](../../hardwares/nvidia/orin.nano/system/libs/ga10b/test/test_graph_tpl.c) |
| MMIO 侧门铃检查（受固件门禁） | [`test_integration.c`](../../hardwares/nvidia/orin.nano/system/libs/ga10b/test/test_integration.c) |
| 8gen3 graph 板载测试（不降级） | [`hardwares/qcom/8gen3/system/libs/kuda/test/graph.c`](../../hardwares/qcom/8gen3/system/libs/kuda/test/graph.c) |
| A210 TORQ 的 graph 回放（有序 TORQ 发射分发） | [`hardwares/zhihe/a210/system/libs/kuda/backend.c`](../../hardwares/zhihe/a210/system/libs/kuda/backend.c) |
| A210 TORQ graph 板载测试 | [`hardwares/zhihe/a210/system/libs/kuda/graph.c`](../../hardwares/zhihe/a210/system/libs/kuda/graph.c) |
| K3 graph 板载测试（不降级） | [`hardwares/spacemit/k3/system/libs/kuda/test/graph.c`](../../hardwares/spacemit/k3/system/libs/kuda/test/graph.c) |
| raspi5 V3D BSP 的 graph 回放（有序 `v3d_launch` 分发） | [`hardwares/raspi5/system/libs/kuda/src/backend.c`](../../hardwares/raspi5/system/libs/kuda/src/backend.c) |
| raspi5 graph 板载测试（不降级） | [`hardwares/raspi5/system/libs/kuda/test/graph.c`](../../hardwares/raspi5/system/libs/kuda/test/graph.c) |

---

## 32.1 API 面

`kuda.h` 新增三个不透明句柄类型 `CUgraph`、`CUgraphExec`、`CUgraphNode`，
并镜像 NVIDIA driver API 的 graph 函数：

| 领域 | 函数 |
|---|---|
| graph 生命周期 | `kuGraphCreate`、`kuGraphDestroy` |
| 显式建图 | `kuGraphAddKernelNode`、`kuGraphAddEmptyNode`、`kuGraphAddDependencies`、`kuGraphGetNodes`、`kuGraphKernelNodeSetParams` |
| 实例化 / 回放 | `kuGraphInstantiate`、`kuGraphExecDestroy`、`kuGraphLaunch` |
| 流捕获 | `kuStreamBeginCapture`、`kuStreamEndCapture`、`kuStreamIsCapturing`、`kuStreamGetCaptureInfo` |

配套类型同样遵循 NVIDIA：`KU_GRAPH_NODE_TYPE_KERNEL` / `_EMPTY`，三种
捕获模式（`GLOBAL` / `THREAD_LOCAL` / `RELAXED`）与状态（`NONE` /
`ACTIVE` / `INVALIDATED`），以及 `KUDA_KERNEL_NODE_PARAMS`——即
`CUDA_KERNEL_NODE_PARAMS` 的布局（`func`、grid/block 维度、
`sharedMemBytes`、`kernelParams`、`extra`）。`kernelParams` 沿用
`kuLaunchKernel` 约定（指向每个实参的指针数组），并在**调用时快照**：
之后这些指针无需保持有效。`extra` 必须为 NULL（extra 形式以
`KUDA_ERROR_NOT_SUPPORTED` 拒绝）。

**刻意不实现**（`graph.c` 里写明）：memcpy / memset / host / 子图节点、
graph clone/update、exec update。节点类型只有 kernel 与 empty——足以
表达 M0 计算子集里 CUDA graph 实际用到的 fork/join（分叉/汇合）形状。

## 32.2 对象模型与所有权

所有权基于侵入式链表，与核心其余部分完全一致（[28.2](28-kuda.zh.md)）：

- **context** 拥有它的 graph 与 graph exec；销毁 context 会级联销毁。
- **graph** 拥有它的节点和每个节点的私有参数快照。
- **exec** 拥有自己的拓扑序数组与 BSP 状态，但只*借用* graph 的节点。
  它在每次 `kuGraphLaunch` 时重新校验函数存活，所以在 instantiate 与
  launch 之间卸载模块会被拒绝（`KUDA_ERROR_INVALID_HANDLE`），绝不解
  引用。销毁 graph 会使其 exec 变陈旧：下一次 launch 返回
  `INVALID_HANDLE`，而不是触碰已释放的节点。

句柄校验从不解引用句柄本身：`kuda_graph_live` / `kuda_graph_node_live` /
`kuda_graph_exec_live` 遍历存活链表，指向已销毁对象的陈旧句柄在不触碰
已释放内存的情况下被拒绝——与 context/module/stream 同一套纪律。

## 32.3 显式建图：节点、快照、边

`kuGraphAddKernelNode` 用与 `kuLaunchKernel` *相同*的发射检查
（`kuda_check_launch`：grid/block 限制、共享内存 opt-in）校验参数块，
然后把实参打包进内核的 kmeta 参数窗口（`kuda_pack_params`，每个参数
"偏移加值"），并取一份**私有拷贝**——快照在节点销毁或重新参数化之前
稳定不变。这正是实例化能把完整打包的发射数组交给 BSP、完全不涉及调用
方内存的原因。

`kuGraphAddEmptyNode` 创建只携带依赖、不提交任何 GPU 工作的汇合点。
依赖是显式的边：

- **重复边去重**（NVIDIA 行为）。
- **环被拒绝**，返回 `KUDA_ERROR_INVALID_VALUE`：`closes_cycle` 从边的
  目标正向游走寻找其源，用迭代 DFS（无递归深度限制）。若检查连草稿
  内存都分配不出，边同样被拒——"无法证明无环"不等于"无环"。
- **全有或全无**：`kuGraphAddDependencies` 先解析两个列表里的全部句柄
  再触碰 graph，列表后段的坏句柄不会留下一半已应用的边；节点追加失败
  会回滚。

`kuGraphGetNodes` 传 NULL 数组时返回节点数；`kuGraphKernelNodeSetParams`
重新校验并替换内核节点的快照。**成文偏差**：NVIDIA 要求显式 exec
update 新参数才生效；这里 exec 不持有私有参数拷贝——它借用节点的窗口，
新快照在 exec 的*下一次 launch* 自动生效。

## 32.4 实例化：拓扑序 + 后端预构建

`kuGraphInstantiate`（flags 必须为 0）：

1. 复查每个内核节点的函数仍然存活。
2. 计算节点的 **Kahn 拓扑序**（此处若出现环返回 `INVALID_VALUE`；加边
   时已做过环检查）。
3. 按该序填充 `struct kuda_launch_cfg` 数组——cfg 借用节点的参数窗口
   ——然后调用后端的 `graph_instantiate`。

`internal.h` 里的后端契约是三个回调：`graph_instantiate`（预构建硬件
所需的一切）、`graph_exec`（把整个有序数组作为**一个批次**提交，完成
后返回）、`graph_exec_destroy`。**回调为 NULL 表示后端没有 graph 路径：
核心返回 `KUDA_ERROR_NOT_SUPPORTED`**——建图与捕获仍然可用，应用可以
可移植地构建 graph 并诚实地探测支持情况。

`kuGraphLaunch` 重新校验 exec、stream 与每个函数，从当前节点快照重建
发射数组，然后调用 `graph_exec`。向捕获中的 stream 发射会被拒绝
（`KUDA_ERROR_STREAM_CAPTURE_UNSUPPORTED`）。

## 32.5 流捕获：唯一发射入口上的一次标志检查

因为所有发射都汇聚到 `kuLaunchKernel`，捕获不需要驱动机器：校验与参数
打包之后，发射入口检查 `hStream->capture_graph`，若置位就把这次发射
录进 graph（`kuda_capture_launch`）而不是提交。打包好的窗口快照移入新
节点；调用方的指针随即自由。

捕获状态以 `capture_id` 存在 stream 上：**0 = 未捕获，1 = 已失效，
≥ 2 = 活跃捕获 id**（同时存于正在构建的 graph 上）。

- `kuStreamBeginCapture` 接受 NVIDIA 的全部三种模式（库是进程级单线程
  的，三者行为一致），拒绝已在捕获或已失效的 stream。
- 每次被捕获的发射链接在该 stream 的 `capture_tail` 之后。
- **经 event 的 fork/join**——与 CUDA 相同的契约：捕获中的 stream 上
  `kuEventRecord` 记住该 stream 当前的节点而不触碰后端；对同一捕获内
  录制的 event 做 `kuStreamWaitEvent` 会插入一个**空汇合节点**，同时
  依赖等待方的当前点与 event 的点（把 event 直接链进旧尾会成环，因为
  event 的节点本就源于那个尾）。*未捕获*的 stream 等待捕获内录制的
  event 会被拉进同一张捕获图（fork）。
- `kuStreamEndCapture` 解除该 stream 的捕获；只有**最后一个**分叉
  stream 结束时才交出 graph（在此之前 `*phGraph` 为 NULL，NVIDIA
  行为）。结束捕获把 `capture_id` 清 0，捕获图因此与显式构建的图一样
  可实例化。
- **context 内任一 stream 捕获期间，memcpy/memset 被拒绝**
  （`mem_capture_guard`）：它们在本子集里没有对应的 graph 节点，
  NVIDIA 同样拒绝。
- **失效化**遵循 NVIDIA：销毁捕获中的 stream 会使整张捕获图失效——
  共享它的每个 stream 都被标记失效（`capture_id` 1），图被释放；直接
  销毁 graph 同样解除并失效化其捕获 stream。

## 32.6 后端路径

### CPU 模拟器：有序同步回放

`backend_sim.c` 平凡地实现三个回调：instantiate 是空操作（CPU 路径无
可预构建），exec 按拓扑序同步回放——硬件的"一次门铃"在这里退化为
"按序执行"。空节点不带函数，被跳过。同一份 graph 源码因此在任何机器
上都能跑，无论有没有 GPU BSP。

### Orin GA10B：预构建 QMD 模板，每次 exec 一次门铃

Orin KUDA BSP
（[`backend.c`](../../hardwares/nvidia/orin.nano/system/libs/kuda/src/backend.c)）
在 `ga10b` 驱动之上填充三个回调：

- **Instantiate** 一次性解析每个节点的内核 id（缓存在函数句柄上），
  构建 `ga10b_dev_graph_node_t` 数组并调用
  `ga10b_dev_graph_instantiate`。驱动为**每个节点预构建一份 QMD 模板
  加一份 constant bank 0 镜像**（`ga10b_graph_tpl_build`）：kmeta 固定
  的发射状态——blockDim、gridDim、16 字节对齐的每线程栈指针——烙进
  模板的 cb0 头部，QMD 除两个字段外全部就绪。
- **Exec**（`ga10b_dev_graph_exec`）把通道的 `defer_doorbell` 置 1，
  然后对每个节点执行 `ga10b_graph_exec_node`：
  1. 把模板 cb0 拷入新队列槽，只在 `param_base` 处覆盖**参数窗口**；
  2. 拷贝模板 QMD 并恰好补两个字段——cb0 缓冲地址
     （`kuda_qmd_set_cbuf`）与 release 信号量载荷
     （`kuda_qmd_set_release0`）；
  3. 把 QMD 入队，**不敲门铃**。

  空汇合节点不入队。最后一个节点之后，通道清除 `defer_doorbell`，为
  整个批次敲**一次** `ga10b_compute_submit`，然后 drain（排空）。队列
  中途满了，驱动先 submit + drain 已入队部分再重试同一节点——批次仍
  会完成。参数尺寸与内核 kmeta 窗口不再匹配的节点在触碰任何槽位之前
  就被拒绝。
- 若驱动侧预构建失败（如分配失败），BSP 回退为逐节点异步发射加一次
  drain——驱动仍会把它们合批为一次提交/flush。

这就是设计承诺的 kmeta 红利：因为编译器已经产出固定的参数 ABI 与发射
状态布局，驱动可以预填除每次发射地址之外的一切——不重新解析、不逐节点
重建描述符、每次回放一次门铃。

### SpacemiT K3：RVV 发射路径上的有序回放

K3 KUDA BSP
（[`k3_kuda_backend.c`](../../hardwares/spacemit/k3/system/libs/kuda/src/k3_kuda_backend.c)）
以与 CPU 模拟器相同的契约填齐三个回调：instantiate 是空操作（RVV 分发
是同步的，没有什么可预构建），exec 把拓扑有序的发射逐一经由常规
`k3_launch` 入口回放——RVV 算子或 sim 孪生，与普通 `kuLaunchKernel`
跑的完全一致——跳过空 join 节点、遇首个错误即停。因此一次
`kuGraphLaunch` 按序跑完整批并在完成时返回；**这条路径上没有
`NOT_SUPPORTED` 降级**。`a100_blob` 后端变体
（[`backend_a100.c`](../../hardwares/spacemit/k3/system/libs/kuda/src/backend_a100.c)）
同样覆盖了 `graph_exec`，让回放走它自己的 A100 邮箱发射而不是继承来的
sim 发射。

### 8gen3 Adreno：经由 Adreno 分发的有序回放

Adreno 后端
（[`backend.c`](../../hardwares/qcom/8gen3/system/libs/kuda/src/backend.c)）
填齐三个回调：instantiate 是空操作（驱动本就合批小发射），exec 把拓扑
有序的发射逐一经由普通 `kuLaunchKernel` 所用的同一个 `q8b_launch` 回放
——驱动侧合批/延迟分发路径原样适用，常规同步点（`kuCtxSynchronize`、
stream/event 同步）负责 drain 整批。空 join 节点被跳过；首个错误即停。
**这条路径上没有 `NOT_SUPPORTED` 降级。**（历史注记：回调存在之前，板载
测试 `graph_notsup` 钉住的是优雅降级契约——被捕获的发射绝不触碰设备
内存、运行时照常工作；该契约在核心中对未来任何无 graph 路径的后端仍然
成立。）

### A210 TORQ：RVV tile 路径上的有序回放

TORQ 后端
（[`backend.c`](../../hardwares/zhihe/a210/system/libs/kuda/backend.c)）
从核心的 host services 拷贝虚表并用自己的 RVV tile 分发覆盖 `launch`；
它同样覆盖了 `graph_exec`，让回放走 TORQ 发射（含 span 校验）而不是继承
来的 sim 发射。instantiate 与 exec destroy 保持 host services 的空操作。
一次 `kuGraphLaunch` 按序跑完整批并在完成时返回——这里同样不降级。

### raspi5 VideoCore VII：同步 CL 路径上的有序回放

V3D 后端
（[`backend.c`](../../hardwares/raspi5/system/libs/kuda/src/backend.c)）
以同一契约填齐三个回调：instantiate 是空操作（每次 CSD 控制列表 dispatch
同步跑到完成，没有可预构建的东西），exec 把拓扑有序的发射经普通
`kuLaunchKernel` 使用的同一个 `v3d_launch` 回放——grid 塌缩与 uniform
打包路径一并生效——跳过空 join 节点，遇首个错误即停。**此路径无
`NOT_SUPPORTED` 降级**，而且与其他后端不同，它已在真芯片上验证：
实体 Pi 5 上 `/bin/kuda_graph` 打印 `RASPI5_V3D_GRAPH_OK`（§32.8）。

## 32.7 销毁顺序（一个 use-after-free 教训）

`kuda_graph_destroy` 必须**先清掉对 graph 节点的全部引用，再释放节点**：
捕获内录制的 event 指向节点（`ev->capture_node`），所以销毁路径先解除
捕获 stream，再遍历 context 的 event 链表把属于本图的 `capture_node`
置空，然后才释放节点。最初的顺序（先释放节点再扫 event）读的是已释放
内存——一个**功能测试看不见的** use-after-free（释放后使用），因为已
释放的堆内存通常仍可读。能抓住这类缺陷的回归纪律如今是运行脚本的一
部分：`KUDA_SANITIZE=1` 以 ASan + UBSan 重建两套宿主测试。

## 32.8 验证状态

| 层 | 测试 | 结果 |
|---|---|---|
| 核心（宿主，CPU sim） | `test_graph.c`：显式建图、拒环、快照、捕获 fork/join、失效/销毁路径、数值回放校验 | **185 PASS / 0 FAIL** |
| 核心（宿主） | M0 一致性，含 12 条镜像负向检查 | **46 PASS / 0 FAIL / 0 UNSUPPORTED** |
| 核心（宿主，sanitizer） | 两套套件在 `KUDA_SANITIZE=1`（ASan + UBSan）下 | 干净，无报告 |
| Orin 驱动（宿主桩） | `test_graph_tpl.c`：真链 `ga10b_dev.c` + `ga10b_compute.c` + cubin/QMD 构建器，bring-up/DMA/队列为记录型桩——断言模板 cb0 头、恰两处 QMD 补丁、**每次 exec 一次门铃**（`submit == 1`、逐节点 launch == 0）、参数窗口覆盖、坏内核索引、参数尺寸不匹配、队列满重试 | **PASS**（ASan + UBSan 下亦 PASS） |
| Orin MMIO 侧 | `test_integration.c` 的 `check_graph_doorbell`（寄存器级的延迟门铃入队 + 单次 submit） | 存在，**受固件门禁**（无签名固件则 SKIP） |
| K3 RVV 后端（宿主桩） | 真链 `k3_kuda_backend.c` + 真核心 + 真 ops 注册表，对标量 `k3ai_vec_add/mul` 与 syscall/时钟桩链接；板载测试 `test/graph.c`：显式链、拒环、空 join、回放、SetParams、捕获——instantiate/launch 成功、数值校验通过 | **`K3_GRAPH_OK`**，exit 0 |
| 8gen3 Adreno 后端（宿主桩） | 真链 `backend.c` + `image.c` + 真核心，对记录型 g2d 桩链接（probe 应答 Adreno 690）；板载测试 `test/graph.c`：instantiate/launch 成功且**每次回放都经 `q8b_launch` 分发**（发射计数断言；数值输出仅板上可验，宿主无 GPU） | **`Q8B_GRAPH_OK`**，exit 0 |
| A210 TORQ 后端（宿主桩） | 真链 `backend.c` + host services + 真核心，对标量 `toqr_rvv_vec_add/mul` 链接；板载测试 `graph.c`：显式链、拒环、空 join、回放（经 `toqr_launches` 核发射计数）、SetParams、捕获——数值校验通过 | **`TORQ_GRAPH_OK`**，exit 0 |
| raspi5 V3D 后端（真板） | 实体 Pi 5 上的板载测试 `test/graph.c`：显式链、拒环、空 join、经 `v3d_launch` 回放、SetParams、捕获——在真实 V3D 7.1 QPU 上对独立 CPU 参照做数值校验（2026-12-16，[测量日志](../benchmark/raspi5-kuda-step-by-step.zh.md)） | **`RASPI5_V3D_GRAPH_OK`**，exit 0 |
| 8gen3 板载（真机） | graph 套件 185 PASS；M0 46 PASS（JSON 回执：`backend=sim`、`machine=aarch64`）；`kuda_vec_add` 在真实 Adreno GPU 上 rc=0；历史 `kuda_graph_notsup` rc=0 回执早于 graph 回调（降级 + 捕获隔离 + 捕获后 GPU 正确性） | **全绿**（graph 板上运行待工具链/板子） |

诚实的范围说明：Orin graph 批处理路径在宿主驱动层验证（驱动写了什么、
敲了几次门铃）；寄存器级集成检查需要签名固件集。K3、8gen3 与 TORQ 的
graph 回放针对真后端对象在宿主验证（RVV 内建在 `__riscv_vector` 守卫下
编译为空，或除各测试用到的算子外打桩；Adreno 一轮因宿主无 GPU 而断言发射
计数）；板上 `/bin/k3_kuda_graph`、`/bin/kuda_graph` 与
`/bin/a210-rvv-graph` 运行需要各自的工具链与板子。raspi5 回放是已经跑过
真芯片的例外：实体 Pi 5 上 `/bin/kuda_graph` 打印 `RASPI5_V3D_GRAPH_OK`
（2026-12-16）。如今所有随附 BSP 都
填齐了 graph 回调——核心的 `NOT_SUPPORTED` 降级仍是未来任何无 graph
路径后端的契约。

## 32.9 上手试

宿主（无需交叉工具链）：

```sh
cd projects/kuda
sh scripts/run_host_tests.sh              # M0（46）+ graph 套件（185）
KUDA_SANITIZE=1 sh scripts/run_host_tests.sh   # 同上，ASan + UBSan 下
```

Orin 驱动层桩测试（在 `hardwares/nvidia/orin.nano/system/libs/ga10b`
下；构建命令见文件头注释）：

```sh
/tmp/test_graph_tpl [cubin_path]          # 缺省用 projects/kuda 的 vectorAdd
```

8gen3 板上（二进制部署于 `/bin`，fixture 在 `/home/root`）：

```sh
/bin/kuda_test_graph                      # 185 PASS / 0 FAIL
/bin/kuda_test_m0 --module vectorAdd.cubin --fatbin vectorAdd.fatbin --kfatbin ops.kfatbin
/bin/kuda_vec_add                         # 真实 GPU 数值校验，rc=0
/bin/kuda_graph                           # 显式 + 捕获，打印 Q8B_GRAPH_OK
```

K3 板上（以 `make -C hardwares/spacemit/k3/system/libs/kuda ARCH=riscv
HW=k3 test` 构建，依赖 `/lib/kuda/ops.cubin`）：

```sh
/bin/k3_kuda_graph                        # 显式 + 捕获，打印 K3_GRAPH_OK
```

A210 板上（由 `compile_torq.py` 构建，依赖 `/etc/toqr/ops.torq`）：

```sh
/bin/a210-rvv-graph                       # 显式 + 捕获，打印 TORQ_GRAPH_OK
```

raspi5 板上（用 `make -C hardwares/raspi5/system/libs/kuda
ARCH=aarch64 HW=raspi5 test` 构建，依赖 `/lib/kuda/ops.v3d`）：

```sh
/bin/kuda_graph                           # 显式 + 捕获，打印 RASPI5_V3D_GRAPH_OK
```

---

回到 [28 KUDA：CUDA 兼容计算层](28-kuda.zh.md) 看本特性插入的核心/BSP
架构；编译器侧是 [31 kudacc](31-kudacc.zh.md)（graph 未触碰它）；不认识
的缩写请查[术语表](99-glossary.zh.md)。