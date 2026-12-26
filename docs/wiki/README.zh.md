# EwokOS 操作系统教学：从零到属于自己的操作系统

> 语言: [English](README.md) | **中文**

这是一套写给**完全没有操作系统基础**的读者的教程。我们会从"操作系统到底是什么"讲起，
一步步读懂并亲手搭建 EwokOS 的每一个部分，最终把一套自己参与构建的操作系统跑在 QEMU
模拟器或真实硬件上。

EwokOS 是一个真实存在的、可运行的微内核操作系统，**完全从零编写** —— 不是 Linux 或任何其他现有
操作系统的改造或分支 —— 并且**为 AI 时代的边缘计算而生**。它已适配众多平台
（ARM32 / AArch64 / RISC-V / x86：QEMU、Raspberry Pi 家族、Qualcomm 8gen3、NVIDIA Jetson Orin Nano、
掌机等），代码量适中、结构清晰，非常适合作为学习对象。本教程的所有代码讲解都直接对应本仓库的真实源码，
不是玩具示例。

**→ [EwokOS 在线封面](https://misazhu.github.io/ewokos/webpages/)** —— 数据驱动的双入口封面页：运行中系统的截图画廊，以及 kuda/kudacc 平台全景（第 6 部分）：5 个 BSP、4 个编译器后端、编译/加载管线与上层工具集。

## 导读：操作系统没那么难

很多人说操作系统难，其实难的不是知识本身，而是跨度太大——从"会写 hello world"
到"看懂一个真实内核"中间隔着十万八千里。本教程的办法是把跨度切成若干小步，
每一步都能看见结果：第一次打印、第一次中断、第一次穿越到用户态、第一次两个进程
交替运行……你会逐渐发现：中断不过是一张函数指针表，虚拟内存不过是一张翻译表，
系统调用不过是一次受控的跳转，fork 不过是复制一份数据结构。

教程有一条**实验主线**：八个里程碑（"八套代码"），从裸机串口打印一路进化到
多进程、可通信、可繁殖的迷你微内核，每一步都与 EwokOS 的真实实现一一对应：

| 套数 | 里程碑 | 所在章节 |
|---|---|---|
| 第 1 套 | 裸机串口打印：没什么比第一次顺利运行更让人开心 | [03](03-baremetal.zh.md) |
| —（解读） | 初步了解 ARM 指令与开发板；不要犹豫，汇编其实很简单；C 与汇编混合、参数传递；首次解读设备接口（串口）与寄存器 | [03](03-baremetal.zh.md) |
| 第 2 套 | 中断与时钟：操作系统的心跳，赋予它生命 | [06](06-interrupt.zh.md) |
| 第 3 套 | 内存与地址：虚拟地址的意义与实现；ARM 运行状态和权限 | [05](05-mmu.zh.md)、[04](04-exception.zh.md) |
| —（穿越） | 一次奇妙的时空穿梭：从内核态穿越到用户态，以及穿越时发生了什么 | [04](04-exception.zh.md)（4.6 节） |
| 第 4 套 | 操作系统的第一个孩子：进程三要素与创建 | [07](07-process.zh.md)（7.1~7.2 节） |
| 第 5 套 | 时空旅行的虫洞：系统调用；中断与系统调用的异同 | [08](08-syscall.zh.md) |
| 第 6 套 | 上帝之手：进程运行状态、时钟中断与调度 | [07](07-process.zh.md)（7.3~7.5 节）、[06](06-interrupt.zh.md) |
| 第 7 套 | 微内核的精华：进程间通信实现方法、数据交换效率、通信即服务 | [09](09-ipc.zh.md) |
| 第 8 套 | 生命在繁殖：fork 裂变、分道扬镳的父子关系、写时复制实现 | [07](07-process.zh.md)（7.6 节） |

## 学习路线总览

```
第 1 部分  起步（理解 + 环境 + 第一个裸机程序 + 汇编入门）
   │
第 2 部分  内核（异常 → 内存 → 中断 → 进程 → 系统调用 → IPC → Capability）
   │
第 3 部分  用户态（文件系统 → init/shell → 写自己的应用）
   │
第 4 部分  完整系统（图形界面 → 制作镜像 → 烧录真实硬件）
   │
第 5 部分  ewokos 系列（库生态总览 → libc → 常用库 → 扩展库 → dlopen）
   │
第 6 部分  GPU 与计算（主流平台 GPU 支持 → KUDA CUDA 兼容层 → KUDA 上的 PyTorch → KUDA 上的 vLLM 服务 → vLLM 子集上的 SGLang RadixAttention 服务 → 全自研 kudacc 编译器 → KUDA graph）
```

## 章节目录

### 第 1 部分：起步

| 章节 | 内容 | 你将获得 |
|------|------|----------|
| [01 认识操作系统](01-intro.zh.md) | 什么是/为什么需要 OS、微内核与宏内核之争、为什么写微内核、EwokOS 源码地图 | 对整个系统的心智模型 |
| [02 开发环境搭建](02-setup.zh.md) | 交叉编译工具链、QEMU、可选的硬件准备（开发板/SD 卡/USB-TTL 接线）、首次编译运行 | 第一次看到 EwokOS 启动 |
| [03 第一个裸机程序](03-baremetal.zh.md) | 开发板启动原理、MMIO、手写串口程序；ARM 指令与寄存器解读、C/汇编混合编程 | 第一套代码：属于自己的第一行内核代码 |

### 第 2 部分：内核

| 章节 | 内容 | 对应源码 |
|------|------|----------|
| [04 CPU 特权级与异常](04-exception.zh.md) | EL0~EL3、异常向量表、上下文保存、从内核态穿越到用户态 | `kernel/platform/aarch64/arch/v8/boot.S`、`interrupt.S` |
| [05 内存管理与 MMU](05-mmu.zh.md) | 虚拟地址的意义、页表、内核内存布局、物理页分配 | `kernel/kernel/src/mm/` |
| [23 缓存维护](23-cache.zh.md) | 缓存为何破坏一致性；clean/invalidate/flush、PoC/PoU、按 set/way 与按 VA；可移植缓存 API 及其 AArch64/ARMv7/x86 实现；TLB/ASID、代码加载与 DMA 交接；SMP 广播 | `kernel/platform/<arch>/arch/<ver>/system_arch.c`、`system.S` |
| [06 中断与定时器](06-interrupt.zh.md) | 开发板中断源、中断处理四步法、时钟心跳 | `kernel/kernel/src/irq.c`、`interrupt.c`、`kernel/platform/<arch>/arch/common/src/irq.c` |
| [07 进程与调度器](07-process.zh.md) | 进程三要素、第一个进程的创建、上下文切换、调度、fork 与写时复制 | `kernel/kernel/src/proc.c`、`schedule.c` |
| [08 系统调用](08-syscall.zh.md) | 系统调用的意义、`svc #0`、分发、与中断的异同 | `kernel/kernel/src/svc.c` |
| [09 IPC 进程间通信](09-ipc.zh.md) | IPC 实现方法、数据交换效率、同步 RPC、通信即服务 | `kernel/kernel/src/ipc.c` |
| [21 Capability 权限机制](21-capability.zh.md) | 能力票据、cnode、内核检查点、mint/grant 委派、`/etc/cap.json` 声明式策略 | `kernel/kernel/src/cap.c`、`system/basic/sys/init/cap_policy.c` |
| [33 RCU-lite 与大内核锁](33-rcu.zh.md) | 微内核为什么保留 BKL（Amdahl 视角、哪里会咬人）；进程回收的 RCU-lite 宽限期、任务表 acquire/release 发布、解锁 SMP 页压缩的加速会合 | `kernel/kernel/src/rcu.c`、`kernel/kernel/src/proc.c`、`kernel/kernel/src/mm/kalloc.c` |

### 第 3 部分：用户态

| 章节 | 内容 | 对应源码 |
|------|------|----------|
| [10 文件系统与存储](10-filesystem.zh.md) | SD 卡驱动、ext2、VFS 守护进程、覆盖截断与缓存一致性 | `kernel/lib/ext2/`、`system/basic/sys/vfsd/` |
| [11 启动流程 init 与 shell](11-init.zh.md) | init 进程、`.rd` 启动脚本、终端会话 | `system/basic/sys/init/init.c` |
| [12 编写自己的应用](12-apps.zh.md) | 用户态构建体系、写一个自己的命令并跑起来 | `system/basic/bin/` |

### 第 4 部分：完整系统

| 章节 | 内容 | 对应源码 |
|------|------|----------|
| [13 图形系统](13-graphics.zh.md) | Framebuffer、图形库、X 风格窗口系统 | `system/gui/`、`system/xwin/` |
| [20 xwm 窗口管理器](20-xwm.zh.md) | 机制/策略分离、xwm↔xserverd IPC 协议、共享内存装饰绘制、写一个自己的 WM | `system/xwin/xwm/`、`system/xwin/libs/x/src/xwm.c` |
| [22 xserverd 合成器：绘制流程与脏区机制](22-xserverd-render.zh.md) | 共享内存 UPDATE 握手、两级脏标记、`x_repaint` 逐步拆解、`draw_win` 合成路径、脏矩形打包与 flush、光标/拖拽快速路径 | `system/xwin/drivers/xserverd/` |
| [14 烧录到树莓派](14-raspi-image.zh.md) | SD 卡镜像、分区、烧录、真机启动（以树莓派为实操示例） | `tools/makesd.sh`、`tools/bootfs/` |
| [15 调试与进阶](15-debug.zh.md) | GDB 调试、日志体系、接下来做什么 | — |

### 第 5 部分：EwokOS 库生态（ewokos 系列）

一个独立的“系列”，专门盘点 EwokOS 的库：从 libc（C 运行时）到各类常用库。
想写真实应用、想知道“干某件事该用哪个库”时，从这里查。

| 章节 | 内容 | 对应源码 |
|------|------|----------|
| [16 库生态总览](16-libs-overview.zh.md) | 库为何自建、五层地图、目录结构、`EWOK_LIBC`/`EWOK_LIB_GRAPH`/`EWOK_LIB_X` 链接、构建安装流 | `system/platform/*/make.rule` |
| [17 EwokOS 的 libc](17-libc.zh.md) | C 运行时拼图：newlib + libgloss + libewoksys + openlibm + softfloat；`printf` 的完整调用链；errno | `system/basic/libc/` |
| [18 EwokOS 常用库](18-libs.zh.md) | 基础库/图形库/窗口库/网络库速查；“我想干什么→用哪个库”对照表 | `system/*/libs/` |
| [19 EwokOS 扩展库](19-extra-libs.zh.md) | `projects`（SDL2/litehtml/portablegl/imgui/ffmpeg/widget++ 扩展控件）等选装库；原 `sw.extra` 已移除，curses 现为核心 gui 库 | `projects/` |
| [25 运行时动态加载（dlopen）](25-dlopen.zh.md) | 为什么静态操作系统没有 `ld.so`；三部件设计——具备真正 W^X 的内核匿名窗口 + 缓存同步系统调用、`libdl` ELF 加载器、编译期生成的宿主 ABI 导出表；对象图、作用域与搜索路径；构建插件；`dltest` 自测 | `system/basic/libs/dl/`、`kernel/kernel/src/mm/mmu.c` |

### GUI 工具包：Widget++、Tailwind CSS 与 EWUI Kit

| 章节 | 内容 | 对应源码 |
|------|------|----------|
| [35 Widget++、Tailwind CSS 与 EWUI 构建器：应用与核心控件开发](35-widget-tailwind.zh.md) | 原生 C++ GUI 工具包架构（`Widget`/`Container`/`RootWidget`/`WidgetWin`）、Tailwind 样式引擎（`Style::resolve`、工具类、状态变体、主题）、EWUI 声明式 `Element` 构建器（`Widget/Ewui.h` 与全部工厂函数）、布局/裁剪/`ScrollView`、所有 EWUI Kit 之前核心控件的教程（Label、Button/LabelButton/RoundButton、EditLine、Checkbox、Radio/RadioGroup、Toggle/ToggleGroup、SwitchButton、Slider、Progress、NumberInput、OtpInput、Pagination、Tabs/Tab、Accordion/AccordionItem、Collapsible、Avatar/AvatarGroup、Link、Canvas、Toolbar*、TitleBar、Toast/ToastStack、List/Tree/Grid/Columns、Image、Text/RichText、Markdown、Splitter/Split/Stage/SpriteAnim、WidgetEx 对话框/弹出层/菜单/ComboBox/LayoutWin）、事件/焦点/浮层/定时器、自定义控件编写、示例应用与排错 | `system/xwin/libs/widget++/`、`projects/ewuikit/` |
| [36 EWUI Kit 组件参考与开发教程](36-ewui-kit.zh.md) | 全部 59 个 Tailwind 风格 EWUI Kit 组件（`ewuikit/Kit.h`、`libs/ewuikit/src/KitBasic.cc`、`KitForm.cc`、`KitLayout.cc`）：矢量图标、基础显示组件、表单组件（Select/Combobox/Calendar/DatePicker 浮层、FormItem、Settings、Questionnaire）、布局组件（ItemList/VirtualList、Table/DataTable、TreeView、Dock、GridLayout、Carousel、Resizable、Chart、Plot）与高级组件（MessageScroller、Notification、DialogBox/AlertDialogBox/Sheet 模态框、MenuList、DropdownButton、CommandPalette、Popover/HoverCard、Tooltip、FocusTrap、ThemeSwitcher、Editor）；公共约定、组合页面示例、`ewuiKitDemo` 走查与扩展指南 | `projects/ewuikit/` |

### 第 6 部分：GPU 与计算

[13](13-graphics.zh.md) 的图形栈在这里继续深入：同一套用户态栈如何驱动四个
真实 GPU 家族，一个 CUDA 兼容的计算层如何在手机级 GPU 上跑 LLM 推理，
一个 PyTorch 兼容的 torch 子集如何把框架级推理带到同一层上，一个
vLLM 兼容的服务子集与一个 SGLang 兼容的 RadixAttention 层如何把推理
变成 batching 的 HTTP 服务，一个全自研编译器如何把一份 CUDA 源码变成
两个 GPU 家族的二进制，以及 CUDA 兼容的 graph 如何以一次门铃编排整批发射。

| 章节 | 内容 | 对应源码 |
|------|------|----------|
| [27 主流平台的 GPU 支持](27-gpu.zh.md) | 一套守护进程/IPC 形态驱动 VideoCore IV/VI/VII、Adreno 690 与 GA10B；零拷贝、粘性诚实 CPU 回退、缓存纪律；每机器着色器编译器与 `PGL_G3D`；各平台板级验证现状 | `system/gui/drivers/g2dd/`、`hardwares/*/system/libs/{videocore,adreno,ga10b,*compiler}` |
| [28 KUDA：CUDA 兼容的计算层](28-kuda.zh.md) | `ku*`/`KU_*` driver API 子集（M0）；核心/BSP 分层与链接契约；模块/发射走查；内置 CPU 模拟器；Adreno 690 `ops.q8b` 后端的延迟批处理与 LLM 算子集（42 核，含 qwen35/qwen4exp 算子）；GA10B、SpacemiT K3 RVV、raspi5 VideoCore VII（`ops.v3d`）与 AMD Strix Halo gfx1151（g2dd 通道、GUI 共存、`sys_dma` 设备内存）的 BSP 路径；实测 decode 吞吐 | `projects/kuda/libs/kuda/`、`hardwares/{qcom/8gen3,nvidia/orin.nano,spacemit/k3,raspi5,amd/strix.halo}/system/libs/kuda/` |
| [29 KUDA 上的 PyTorch：推理优先的 torch 子集](29-pytorch.zh.md) | **重大节点**：`torch`/`torch.nn` 推理面（libtorch.a C 核心 + 静态 `_torch` builtin + 纯 Python 包）在 CPython 3.12 移植上经 KUDA dispatch；host-master tensor 加面向设备常驻模型的 device-only 存储、npz save/load、仅权重 Q4_K/Q6_K dtype、与上游的偏差；构建运行与 109 断言 C 自测 + 23 用例 guest 套件；8gen3 真机（可移植 CPU 模拟后端，2026-12-26 复测）与 Strix Halo 真 GPU 板测 | `projects/PyTorch/`、`projects/python/3.12/` |
| [30 KUDA 上的 vLLM：vLLM 兼容的推理服务子集](30-vllm.zh.md) | **重大节点**：vLLM 服务面（`LLM`/`SamplingParams` 离线 API、带 paged KV 块 + CoW + 前缀缓存的 continuous-batching 引擎、GGUF/HF/npz 加载（KUDA 设备上分块设备常驻上传 + 设备 KV）、带 SSE 的 OpenAI 兼容 HTTP 服务器）以纯 Python 构建在 torch 子集之上；构建运行与 82 用例宿主 / 67 用例 guest 套件 + 13 项 OpenAI 协议检查 | `projects/vLLM/` |
| [34 vLLM 子集上的 SGLang：EwokOS 上的 RadixAttention 服务](34-sglang.zh.md) | **重大节点**：SGLang 服务面（RadixAttention 页粒度基数树 KV 前缀缓存：lock 引用 + LRU 驱逐 + 去重；带 chunked prefill 与 retract 抢占的缓存感知 LPM 调度器；报告 `cached_tokens` 的 `sglang.Engine` 离线 API；`python3 -m sglang.launch_server` 原生 `/generate` + OpenAI 路由与 SSE）以纯 Python 导入 vLLM 子集 —— 没有任何自己的 C 模块；构建运行与 39 用例宿主/guest 套件 + 16 项 HTTP 协议检查，guest 服务器经 QEMU hostfwd 以宿主→guest 方式验证，并在 8gen3 真机以宿主→真机方式验证（39 用例套件 + 17 项 HTTP 检查，可移植 CPU 模拟后端；2026-12-26 修复后复测全过），以及在 AMD Strix Halo 真 GPU 上验证（39 用例 0.94s OK，GUI 存活，g2dd 通道 KUDA BSP；设备常驻 1B GGUF 端到端 + HTTP `/generate` 与原生参照一致，python 堆 43MB） | `projects/SGLang/` |
| [31 kudacc：全自研的跨平台 CUDA 编译器](31-kudacc.zh.md) | **开发中，GA10B、raspi5、Adreno 690 与 AMD Strix Halo 已板级验证**：一份 CUDA 源码 → sm_87 cubin + Adreno 690 `ops.q8b` + V3D 7.1 `ops.v3d` + RV64/RVV rvk + AMD gfx1151 `ops.gfx1151`（独立镜像，LLVM AMDGPU 设备路径），经自研前端（`kfe`）→ GLSL ES 3.10 + `kmeta` 旁车（RV 分支改发 RVV C）→ 逐目标后端 → `kfatbin`；统一编译架构、所有目标共用一套参数 ABI、无需升级格式的 gridDim/blockDim、“全自研”的诚实含义；构建测试、GA10B 板级验证的算子逐位对拍（LLM 约 19 tok/s）、raspi5 板级验证的 39-kernel `ops.v3d`（selftest 0 FAIL / 504 PASS，q6k 212 字节 pad 重排后解码约 15.5 tok/s）、QEMU 与 K3 板上验证的 RV 路径，以及 kcaps 能力声明／失败即整体失败的覆盖设计 | `projects/kudacc/`、`projects/kuda/libs/kuda/src/kfatbin.h` |
| [32 KUDA Graph：CUDA 兼容的发射编排](32-kuda-graph.zh.md) | M0 之上的 CUDA graph 面：`CUgraph`/`CUgraphExec`/`CUgraphNode` 对象模型、带参数快照与拒环的显式建图、唯一发射入口上的流捕获与 event fork/join、实例化预构建 GA10B QMD 模板实现一次门铃的批次回放、各 BSP 的有序回放路径（K3、8gen3、A210 TORQ、raspi5 V3D）、无 graph 路径后端的诚实 `NOT_SUPPORTED` 降级；宿主 + sanitizer + 8gen3 板载验证，raspi5 graph 回放已板级验证（`RASPI5_V3D_GRAPH_OK`） | `projects/kuda/libs/kuda/src/graph.c`、`hardwares/nvidia/orin.nano/system/libs/{kuda,ga10b}/` |

### 附录

| 章节 | 内容 |
|------|------|
| [99 术语表·专业名词速查](99-glossary.zh.md) | 全部缩写与专业名词：英文全称、含义、首次出现章节 |
| [Q8B 手把手：构建、SD 卡、启动测试与预期结果](../../docs/benchmark/q8b-kuda-step-by-step.zh.md) | 在平台目录内手工构建、MBR SD 布局（EFI 分区 + ext3 system 分区）、带预期串口输出的启动测试、三模型实测数字、UEFI DDR 频率设置，排查集中在最后一章 | `hardwares/qcom/8gen3/` |
| [MTT E300 手把手：构建、启动介质、驱动测试与预期结果](../../docs/benchmark/e300-step-by-step.zh.md) | SMP 内核、用户态与 16 MiB ext3 initramfs 打包；启动介质（U-Boot TFTP 启动包）安装及已保存装载地址；串口登录与 12 核 PSCI 预期；eMMC/NVMe/GEM/I2C/QSPI/GPIO/xHCI/风扇测试命令与实测吞吐；当前硬件边界与问题排查 | `hardwares/mthreads/mtt.e300/` |

## 硬件要求

- **不需要任何硬件**：全程可以用 QEMU 模拟器完成学习（推荐从 `porting.qemu` 入手）
- 想体验真机时，任选一个受支持的目标即可——例如树莓派 2B / 3B / 3B+ / Zero 2W / 4B
  （`hardwares/raspix`）、树莓派 5（`hardwares/raspi5`），或项目 README 目标支持矩阵中
  列出的其他开发板
- 一张 >= 4GB 的 SD 卡（真机目标需要）
- 一根 USB 转 TTL 串口线（用于在真机上观察启动日志，强烈推荐）

## 如何使用本教程

1. **按顺序读**。每一章都默认你读懂了前面所有章节。
2. **动手做每一章的"跟着做"**。所有代码都可以直接编译验证。
3. **对照源码读**。文中所有文件链接都指向本仓库真实文件，请打开对照。
4. 遇到不懂的缩写/术语，先查 **[99 术语表](99-glossary.zh.md)**——
   收录了全部专业名词的英文全称与一句话解释；正文关键术语首次出现处也有就地标注。
5. 遇到不懂的 ARM 汇编指令不必逐条查手册，教程会解释关键指令的作用。

## 约定

- `> ` 开头的行表示在终端里输入的命令
- 代码块中的注释是教程的一部分，请认真阅读
- 本教程以 **AArch64（64 位 ARM）** 为主线讲解，32 位差异会单独说明

祝学习愉快。当你完成全部章节时，你对"计算机是怎么工作的"的理解将彻底不同。
