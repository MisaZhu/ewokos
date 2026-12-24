# NSH + GPUI 在 EwokOS 上的移植分析

**建议保留现有 NSH，另建实验宿主，先让 GPUI Fast 在一个 EwokOS 窗口中绘制，再嵌入上游 AppView。** 最先要证明的是 Rust 运行时能可靠地创建、唤醒和回收引擎线程。图形端先用软件路径验证正确性，独立评估本地 Vulkan。只有两条路径都拿到实际数据，才决定是否替换现有应用的渲染方式。

分析基于 EwokOS `bddb82be2` 加当前工作区未提交改动、projects 子模块 `87cdeeae8`，以及与[本地来源记录](../system/xwin/apps/nsh/rust/UPSTREAM.md)一致的 [NSH v0.10.1](https://github.com/longbridge/nsh/tree/b799cb02bf7b01ffec81b2d2df6b42fee56f9b74)。首个目标假定为 AArch64 QEMU virt，未指定实机型号。本文是静态分析，未构建或运行新后端。

## 1. 先定义交付物

按[官方 GPUI 指南](https://nsh.dev/zh-CN/docs/gpui/)，NSH 以 GPUI Fast 的视图嵌入宿主。宿主管理应用、窗口和系统服务。NSH 负责内容、响应式更新、布局和交互。GPUI Kit 是可选的上层组件库。官方开发宿主支持 macOS、Windows、Linux，选择 `--target gpui` 只能在受支持的平台运行它，不能生成 EwokOS 可执行文件。

| 目标 | 实现选择 | 能证明什么 |
|---|---|---|
| 现有 TSX 应用更流畅 | 继续优化 nsh-xwin、Widget++ 和显示链路 | 兼容层性能变化 |
| 一个 EwokOS 应用同时显示原生 GPUI 控件与 NSH 内容 | 移植 GPUI Fast 的平台层和绘制层，链接 nsh-platform-gpui | GPUI 与上游 AppView 真实集成，本文主线 |
| 进一步使用 GPU 加速 | 在同一宿主下验证硬件设备、图形管线和显示成本 | 指定设备上的实际加速范围 |

第一版以一个窗口为例。顶部是 GPUI 自绘的标题和重载按钮，下部是 NSH 计数器。点击计数器只改变下部内容，点击重载只替换下部引擎内容，标题状态保留。随后将下部分成两个独立的 AppView，验证嵌入、焦点和销毁。这比先启动完整 Gallery 更容易定位哪一层失效。

## 2. 两条运行路径在哪里分开

**当前实现。** [本地 README](../system/xwin/apps/nsh/README.md)、[构建清单](../system/xwin/apps/nsh/Makefile)和[JS 运行时](../system/xwin/apps/nsh/res/runtime.js)显示，EwokOS 在来宾内用 Sucrase 转换 TSX，QuickJS-NG 执行应用，JS 保存值，Rust 跟踪响应式变化并用 Taffy 布局。默认绘制和 nsh-xwin 共用窗口事件循环。Gallery 自动选用后者，向 [Widget++ 桥](../system/xwin/apps/nsh/widgets.cpp)批量提交控件。已有局部更新、布局复用和稀疏提交可用作性能对照。

**目标实现。** 根据[上游后端源码](https://github.com/longbridge/nsh/tree/b799cb02bf7b01ffec81b2d2df6b42fee56f9b74/crates/gpui/nsh-platform-gpui/src)，一次点击应经过以下路径。

1. EwokOS 宿主通过 libx 接收客户区事件，转换为 GPUI 输入。GPUI 先确定宿主元素和焦点，AppView 再处理 NSH 内部命中、滚动和编辑。
2. 引擎线程处理状态变化和布局。GPUI 文字系统提供字形排版，NSH 决定断行。每次提交由 `surface.rs` 的 MountSink 将批次交给主线程，避免每个控件单独跨线程或跨进程。
3. 主线程更新保留的 NshView。一块 NSH surface 对应一个 `SurfaceElement`，与宿主其他 GPUI 元素一起生成绘制图元。一个按钮无需单独的 X 窗口。
4. EwokOS 绘制后端消费场景，窗口经 libx 发布，由 xserverd 合成，再交显示驱动。显式新窗口另建映射。

建议把新增边界放在 **GPUI 与 EwokOS 之间**。保留上游引擎、AppView 和元素绘制语义，复用本地窗口、字体资源、像素操作与合成服务。若把现有 JS 控件批次直接转成新画布指令，仍需自行维护 NSH 语义，也无法提供上游 Rust 视图嵌入能力。首版独立进程还能避免同时链接两份 JS 引擎、分配器和 panic 处理器。

## 3. 首要障碍在构建与线程

| 已核实的约束 | 移植动作与通过条件 |
|---|---|
| [本地 taffy.mk](../system/xwin/apps/nsh/taffy.mk) 构建 `aarch64-unknown-none` 的 [no_std 静态库](../system/xwin/apps/nsh/rust/lib.rs) | 为 EwokOS 用户态确定目标 ABI、链接脚本、启动入口与 Rust 标准库适配方案。先用目标 ELF 验证分配、TLS、时钟、文件、互斥、条件等待、线程退出和唤醒。仅能编译 alloc 不足以运行上游。 |
| [后端清单](https://github.com/longbridge/nsh/blob/b799cb02bf7b01ffec81b2d2df6b42fee56f9b74/crates/gpui/nsh-platform-gpui/Cargo.toml)和 [lib.rs](https://github.com/longbridge/nsh/blob/b799cb02bf7b01ffec81b2d2df6b42fee56f9b74/crates/gpui/nsh-platform-gpui/src/lib.rs) 同时限制桌面目标 | 增加 EwokOS 条件依赖和模块分支，检查 system、window、剪贴板和平台识别。用实际引用 AppView 的目标程序完成链接，避免空 crate 编译成功造成误判。 |
| [GPUI 子工作区](https://github.com/longbridge/nsh/blob/b799cb02bf7b01ffec81b2d2df6b42fee56f9b74/crates/gpui/Cargo.toml)独立于主工作区，显式开启 font-kit、Wayland、X11 | 从该工作区的[锁文件](https://github.com/longbridge/nsh/blob/b799cb02bf7b01ffec81b2d2df6b42fee56f9b74/crates/gpui/Cargo.lock)固定 gpui-fast、gpui-fast-platform 0.1.23。另设目标依赖组合，核对平台工厂、调度器和字体后端。EwokOS 的 xserverd 使用自身协议，不能直接接 Linux X11。 |

**线程栈是具体的容量冲突。** [nsh-engine](https://github.com/longbridge/nsh/blob/b799cb02bf7b01ffec81b2d2df6b42fee56f9b74/crates/nsh-engine/src/lib.rs#L128) 为 QuickJS 递归和深组件树请求 8 MiB。[pthread_create](../system/basic/libc/libewoksys/src/pthread/pthread_create.c) 忽略 attr，[内核](../kernel/kernel/include/kernel/proc.h)给每个普通线程 64 页，按 [AArch64 默认页](../kernel/platform/aarch64/arch/common/include/mm/mmudef.h) 4 KiB 计算只有 256 KiB，相差 32 倍。8 MiB 是上游请求值，实际峰值尚待测量。

先检查目标页大小和实际栈边界，在深组件、异常、重载和双视图下记录高水位。若余量不足，优先评估仅为引擎线程提供可配置栈，连同[栈地址分配和释放](../kernel/kernel/src/proc.c)、保护边界及[用户态栈大小查询](../system/basic/libc/libewoksys/src/pthread/pthread_get_stacksize_np.c)一起验收。避免全局放大所有线程和 IPC worker 的栈。这个问题解决前，Rust 根视图可验证绘制，不能据此放行任意 TSX。

## 4. 平台适配如何划分

| 边界 | 首版行为 | 容易遗漏的故障 |
|---|---|---|
| 主循环与任务队列 | 参考 [x.h](../system/xwin/libs/x/include/x/x.h) 和 [x_run](../system/xwin/libs/x/src/x.c)，由 GPUI 主线程驱动 x_poll_event、xwin_dispatch_event 和定时任务。引擎提交应唤醒主循环，无法统一唤醒时先用有界等待验证 | 没有鼠标输入时定时器仍要工作。每轮重试 xwin_retry_pending_presents，有欠帧时限制等待时间，否则最后一次松手画面可能永远不发布 |
| 窗口与缓冲 | 以 [xwin.c](../system/xwin/libs/x/src/xwin.c) 的重绘回调为边界。首版保留自有帧，在回调内复制到有效画布。缩放和 resize 后重建尺寸相关资源，丢弃旧尺寸帧 | 不跨回调持有 graph_t。按顺序应用增量批次，只合并重绘请求。关闭后拒绝迟到的任务 |
| 输入和焦点 | 参照[本地事件处理](../system/xwin/apps/nsh/main.c)，统一屏幕、客户区、嵌入区和逻辑点转换。映射按下、抬起、滚轮、按键与修饰键 | 避免 UP 与合成 CLICK 触发两次。区分物理键、提交文本、预编辑和候选框位置，验证 UTF-16 范围与本地编码转换 |
| 文字系统 | 先固定一套字体，验证引擎线程测量与主线程字形缓存共用字体标识、字号、缩放和基线。再验证中文回退、组合字符、双向文字和 emoji | 仅能输出字符串不足以支持选区、光标与折行。检查字体接口的线程安全，避免主线程等待引擎时引擎同步请求主线程 |
| 桌面能力 | 宿主管理窗口装饰、退出、菜单和通知。显式定义 EwokOS 的平台标识和 desktop 属性选择。未接入的剪贴板、无障碍、WebView、视频等逐项声明 | 上游系统枚举与应用条件分支也需核对。不要伪装 Linux 或默默吞掉新窗口请求 |

首个宿主只注册需要的 UI 集合，关闭默认可选功能，先以 Rust 根组件验证嵌入，再开启 `js`。在开发机把普通 `mount(App)` 应用构建为源码 bundle，随资源目录装入镜像，设置 `asset_base` 并启用 `inline_root`。默认普通根可能另开窗口，显式 Window 仍会独立开窗。以[官方嵌入示例](https://github.com/longbridge/nsh/tree/b799cb02bf7b01ffec81b2d2df6b42fee56f9b74/examples/embed-gpui)为参照验证 load、stop 和销毁。首轮避开字节码版本与信任边界，也不依赖来宾端 Sucrase。关闭 NSH 的 shader 功能只裁掉应用着色器，GPUI 自身仍需要绘制后端。

## 5. 图形路线与成本

**先做有限的软件绘制验证。** 先核对锁定版 GPUI Fast 的场景访问权限和平台窗口绘制入口。若关键类型私有，需要在固定版本内维护适配补丁。首轮只支持实色矩形、裁剪、透明混合和字形蒙版，随后补图片、圆角、阴影和路径。使用本地 [graph](../system/gui/libs/graph/include/graph/graph.h) 可覆盖的像素操作，缺少的图元显式记录。无需在 Widget++ 再建一棵控件树。此路线需要开发新的场景绘制器，尚未验证工作量。

**同步评估 Vulkan 复用价值。** [本地 Vulkan](../projects/vulkan/README.md) 提供静态库和软件设备，部分板型有条件启用 GPU 后端。[WSI](../projects/vulkan/libs/vulkan/src/api/wsi.c) 已有交换链和自定义 `vkCreateEwokOSSurfaceVK`，默认 BGRA8_UNORM，通过回调提交主存图像。[软件设备限制](../projects/vulkan/libs/vulkan/src/runtime/runtime.c)包括二维纹理边长上限 4096、颜色和深度附件单采样。上游锁定的 gpui-fast-wgpu 使用 wgpu 31.0.1。复用前依次检查以下问题。

1. 静态函数入口、设备枚举、所需扩展和队列是否满足该版 wgpu。先跑离屏矩形与纹理采样，对比像素，隔离窗口系统问题。
2. 用实际 GPUI 图元验证路径抗锯齿、图集尺寸、着色器、混合和同步。若要求多采样或更大图集，评估替代算法或分片的成本。
3. 在自定义 surface 和离屏复制之间选择，验证颜色通道、行距、透明度、缩放和窗口销毁。若适配 wgpu 的代价过高，保留软件基准，再评估直接消费 GPUI 图元的本地后端。
4. 用设备执行记录区分软件光栅化、GPU 绘制和 [xserverd 合成加速](../system/xwin/drivers/xserverd/xgpu.c)。后两者可独立发生，不能仅凭 Vulkan 初始化成功或窗口拖动流畅判断。

以 2560 × 1440、每像素 4 字节计，一张全屏帧约 14.06 MiB，三张约 42.19 MiB。60 Hz 下每增加一次整帧复制，每秒复制约 844 MiB 数据，读写合计约 1.65 GiB/s，尚未计入合成和缓存行为。首版全帧便于核对像素，后续应先测复制耗时，再决定是否传递脏区和共享缓冲。局部更新须验证交替缓冲中未重绘区域仍然正确。

## 6. 实施顺序与验收

| 阶段 | 通过标准 | 未通过时的处理 |
|---|---|---|
| A　桌面参照与目标运行时 | 桌面端保存最小应用的布局和事件序列。EwokOS 端独立完成线程、栈、定时器、跨线程唤醒和退出测试 | 先解决标准库和线程约束，暂停整套依赖移植 |
| B　纯 GPUI 窗口 | 禁用现有 NSH 回退后，目标程序能画标题、响应按钮、调整大小、空闲休眠并显示末帧 | 分开排查场景输出、像素复制和窗口发布 |
| C　上游 AppView | Rust 根和 JS bundle 先后通过，两个视图可独立更新、重载和关闭，宿主控件保持工作 | 用提交序号区分引擎、视图生命周期和输入路由错误 |
| D　应用与设备 | 验证文字编辑、多窗口、资源和代表性应用，按板型单独报告 CPU、GPU、内存与尾延迟 | 保留原启动入口，按功能列出不支持项，不切换默认后端 |

1. **先保住现有应用。** 按 [NSH 基准说明](../system/xwin/apps/nsh/tests/BENCH.md) 在同一版镜像中复测 xprocs 排序和 Gallery Switch，比较 legacy、full、batch 三种模式的结果及开关像素哈希。再按 [P2 验收记录](NSH%20P2%20显示调度与%20QEMU%20验收.md) 复测 75 页交互和拖动。通过这些测试仅说明原兼容层仍可用。
2. **独立证明 GPUI Fast 路径。** 留存目标程序依赖版本、窗口与绘制日志，在 EwokOS 内先让 GPUI 自绘背景和文字，再嵌入上游 nsh-platform-gpui 的 AppView。用同一份 TSX 源码分别构建桌面参考和目标包，验证点击计数、中文换行、滚动裁剪与缩放后的命中位置。并排打开两个视图，重载和停止其一，另一侧应保留焦点切换能力和独立状态。禁用原兼容层回退后仍须通过。软件绘制与 GPU 提交分别标注，硬件加速另需设备执行证据。
3. **分开量交互和显示。** 固定分辨率、刷新率、虚拟化模式和负载，串行重复同一操作。关联输入、引擎提交、窗口发布和前台画面变化，报告输入到首次可见变化的 P50、P95、P99、样本数和漏采数。分列窗口拖动、内容动画和空闲唤醒。QEMU 的前台页变化只能说明虚拟显示链路进度，实机另验输入法、驱动及持续负载。

[P2 历史记录](NSH%20P2%20显示调度与%20QEMU%20验收.md)中，Gallery 拖动画面变化率的页面中位数为 57.69 FPS，同轮 Stocks 内容变化率为 6.97 FPS。前者主要反映移动已有窗口的能力，无法预测重绘复杂内容的收益。对新宿主应另选同一份计数器、长列表、连续动画与动态图表做配对测试。桌面端作为功能参照，性能比较在同一 EwokOS 环境内完成。官方已说明模糊、圆角裁剪和透明度有差异，截图验收应分别记录上游限制与移植缺陷。

**立项判断。** 若核心需求是复用 GPUI Rust 组件和官方 NSH 引擎，建议先批准 A、B 的可行性验证，以能否可靠运行目标线程、取得场景并显示可交互窗口决定后续投入。若唯一目标是提升现有桌面帧率，优先测量现有应用的内容更新和拷贝开销，目前没有证据表明换用 GPUI 会更快。
