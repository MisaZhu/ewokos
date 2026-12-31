# 附录：专业术语速查表

> 语言: [English](99-glossary.md) | **中文**
>
> 本表收录教程中出现的全部缩写与专业名词。
> 每个词条给出：**英文全称 → 中文含义 → 一句话解释 → 首次出现的章节**。
> 阅读正文时遇到不认识的词，回来查这里；也可当手册用。

## 一、硬件与总线类

| 术语 | 英文全称 | 含义与解释 | 出现于 |
|---|---|---|---|
| **UART** | Universal Asynchronous Receiver/Transmitter | 通用异步收发器，即"串口"。按固定波特率逐位发送/接收字符，无需时钟线，只需 TX/RX/GND 三根线。 | 02/03 章 |
| **MMIO** | Memory-Mapped I/O | 内存映射 I/O。把设备控制寄存器映射成一段内存地址，读写该地址即操作硬件，是 ARM 控制外设的标准方式。 | 03 章 |
| **GPIO** | General Purpose Input/Output | 通用输入输出引脚，软件可配置为输入或输出。串口的 TX/RX 即复用自两个 GPIO。 | 02 章 |
| **FIFO** | First In First Out | 先入先出缓冲。串口收发各带一个小 FIFO，避免 CPU 逐字节等待。 | 03 章 |
| **Baud rate** | — | 波特率，串口每秒传输的位数。本教程统一 115200。 | 02 章 |
| **SD / SDHC** | Secure Digital | 安全数字卡，树莓派的存储介质，按 512 字节扇区读写。 | 10 章 |
| **EMMC** | Embedded MultiMediaCard | 嵌入式多媒体卡控制器，Pi2/Pi3 上 SD 卡所挂的控制器。 | 10 章 |
| **Mailbox** | — | 邮箱，树莓派 CPU 与 GPU 之间的硬件消息队列，用于申请帧缓冲、查询时钟等。 | 13 章 |
| **Framebuffer** | — | 帧缓冲，一块按行存放像素颜色的内存，写入即显示。 | 13 章 |
| **DMA** | Direct Memory Access | 直接内存访问。硬件引擎不经过 CPU 直接在内存与设备间搬数据。 | 09/13 章 |
| **Timer** | — | 定时器，周期性产生中断，是操作系统"时间"的来源。 | 06 章 |
| **IRQ / FIQ** | Interrupt Request / Fast Interrupt Request | 中断请求 / 快速中断请求，ARM 两类硬件中断。 | 06 章 |
| **GIC** | Generic Interrupt Controller | 通用中断控制器，ARM 标准的中断分发硬件，负责仲裁与路由中断到各核。 | 06 章 |
| **EOI** | End Of Interrupt | 中断结束。处理完中断必须向控制器发送的信号，否则该中断不会再上报。 | 06 章 |
| **Watchdog** | — | 看门狗定时器，超时未喂则复位系统。EwokOS 用它兜底"IPC 服务卡死"。 | 09 章 |

## 二、CPU 架构与运行状态

| 术语 | 英文全称 | 含义与解释 | 出现于 |
|---|---|---|---|
| **AArch64 / ARMv8** | — | ARM 64 位架构。本教程主要目标（Pi3/Pi4）。 | 01 章 |
| **EL0~EL3** | Exception Level 0~3 | 异常级别，即 ARM 的四个特权级。EL0=用户态，EL1=内核（OS）,EL2=虚拟化，EL3=安全监控。 | 04 章 |
| **SPSR / ELR** | Saved Program Status Register / Exception Link Register | 保存的程序状态寄存器 / 异常链接寄存器。异常发生时自动保存现场、记录返回地址。 | 04 章 |
| **VBAR** | Vector Base Address Register | 向量基址寄存器，指向异常向量表。 | 04 章 |
| **eret** | Exception Return | 异常返回指令，恢复现场并回到触发异常的代码（或进入用户态）。 | 04 章 |
| **svc** | Supervisor Call | 系统调用指令，用户态主动陷入内核的唯一入口。 | 08 章 |
| **AAPCS64** | ARM Architecture Procedure Call Standard | ARM 64 位函数调用约定：参数放 x0~x7，返回值在 x0。 | 03 章 |
| **LR / FP** | Link Register / Frame Pointer | 链接寄存器（x30，存返回地址）/ 帧指针（x29，标记栈帧）。 | 03 章 |
| **context** | — | 上下文，一个执行流的完整寄存器快照，是调度与切换的基本单位。 | 07 章 |
| **SMP** | Symmetric Multi-Processing | 对称多处理，多个对等 CPU 核心同时运行。Pi3/Pi4 为 4 核。 | 07 章 |

## 三、内存管理

| 术语 | 英文全称 | 含义与解释 | 出现于 |
|---|---|---|---|
| **MMU** | Memory Management Unit | 内存管理单元，CPU 内把虚拟地址翻译成物理地址的硬件。 | 05 章 |
| **VA / PA** | Virtual / Physical Address | 虚拟地址 / 物理地址。 | 05 章 |
| **Page / 页** | — | 内存管理的最小单位；ARM32/x86/RISC-V 固定 4KB，AArch64 可选 4/16/64KB（raspi5/8gen3/orin/machine.virt 用 16KB，raspix 限 4KB）。 | 05 章 |
| **Page Table / 页表** | — | 记录"虚拟页 → 物理页 + 权限"的翻译表，由内核维护。 | 05 章 |
| **PTE** | Page Table Entry | 页表项，一条"虚拟页→物理页"的映射记录，含权限与属性位。 | 05 章 |
| **TLB** | Translation Lookaside Buffer | 页表翻译缓存，硬件缓存最近的地址翻译以加速。 | 05 章 |
| **TTBR0/TTBR1** | Translation Table Base Register | 页表基址寄存器。TTBR0 管低地址（用户），TTBR1 管高地址（内核）。 | 05 章 |
| **SCTLR** | System Control Register | 系统控制寄存器，含开关 MMU/缓存的位。 | 05 章 |
| **MAIR** | Memory Attribute Indirection Register | 内存属性间接寄存器，定义"可缓存内存/设备内存"等属性。 | 05 章 |
| **CoW** | Copy-On-Write | 写时复制。fork 时父子共享物理页，谁先写谁才复制，靠页引用计数实现。 | 05/07 章 |
| **页引用计数** | — | `_pages_ref` 数组，记录每个物理页被几个页表引用，是 CoW 的依据。 | 05 章 |
| **kalloc** | — | 内核物理页分配器，以物理页（PAGE_SIZE）为单位，兼管 1KB 小块。 | 05 章 |
| **kmalloc** | — | 内核堆，分配任意大小小对象，类似用户态 malloc。 | 05 章 |
| **shm** | Shared Memory | 共享内存，两进程映射同一物理页，用于零拷贝传大数据。 | 09/13 章 |
| **缺页异常** | Page Fault | 访问了无映射的虚拟页触发的异常，内核借此按需分配物理页。 | 05 章 |

## 三之二、缓存与一致性

| 术语 | 英文全称 | 含义与解释 | 出现于 |
|---|---|---|---|
| **D-cache / I-cache** | Data / Instruction Cache | 数据缓存与指令缓存，两者分离；写进 D-cache 的字节不会自动被 I-cache 取指看到。 | 23 章 |
| **Clean（清）** | — | 把脏行写回下一级，但保留在缓存中。 | 23 章 |
| **Invalidate（失效）** | — | 不写回就丢弃缓存行（脏数据丢失）。 | 23 章 |
| **Flush（刷）** | — | clean + invalidate：既写回又丢弃该行。 | 23 章 |
| **PoU** | Point of Unification | 统一点，D-cache、I-cache 与走查器在此一致；代码 clean 到此供取指。 | 23 章 |
| **PoC** | Point of Coherency | 一致性点，所有观察者（CPU、DMA、各核）在此看到相同字节；设备数据 flush 到此。 | 23 章 |
| **set/way** | — | 按组/路几何式寻址缓存行；是命中整缓存的唯一办法，慢且摧毁工作集。 | 23 章 |
| **按 VA** | by Virtual Address | 按地址一次操作一条缓存行；便宜精准，热路径使用。 | 23 章 |
| **ASID** | Address Space Identifier | 地址空间标识符，给 TLB 表项打标签，让每个空间保留自己的温热表项，切换无需 TLBI。 | 23 章 |
| **nG** | non-global | 一个 PTE 位，把用户页标为带 ASID 标记而非全局。 | 23 章 |
| **inner-shareable（IS）** | — | SMP 上缓存/TLB 维护的广播域；`tlbi`/`ic` 操作上的 `is` 后缀。 | 23 章 |
| **MESI** | Modified/Exclusive/Shared/Invalid | x86 硬件缓存一致性协议；使 ARM 式软件 clean/invalidate 变得多余。 | 23 章 |
| **wbinvd** | Write Back and Invalidate Cache | x86 整缓存刷写；EwokOS 中除改 MTRR/PAT 外降级为 `mfence`。 | 23 章 |

## 四、进程与调度

| 术语 | 英文全称 | 含义与解释 | 出现于 |
|---|---|---|---|
| **进程 / Process** | — | 一个正在运行的程序实例，=代码+数据+上下文。 | 07 章 |
| **pid / uid / uuid** | process/user id, universal unique id | 进程号 / 用户号 / 全局唯一标识（进程号会复用，uuid 不会）。 | 07 章 |
| **READY/RUNNING/BLOCK/SLEEP/ZOMBIE** | — | 进程状态机：就绪/运行/阻塞/睡眠/僵尸。 | 07 章 |
| **fork** | — | 复制当前进程生成子进程，返回两次（父得子 pid，子得 0）。 | 07 章 |
| **exec** | — | 用新程序替换当前进程的代码与数据。 | 11 章 |
| **调度器 / scheduler** | — | 决定下一个上 CPU 的进程。EwokOS 用简单轮转。 | 07 章 |
| **上下文切换** | Context Switch | 保存当前进程寄存器、装载另一进程寄存器的过程。 | 07 章 |
| **Zombie / 僵尸** | — | 已退出但未被父进程回收的进程，占一个进程表项。 | 07 章 |
| **内核劫持** | — | 单任务 IPC 模式下，内核直接借用服务进程的主上下文执行回调。 | 09 章 |

## 四之二、SMP 锁与 RCU

| 术语 | 英文全称 | 含义与解释 | 出现于 |
|---|---|---|---|
| **BKL / 大内核锁** | Big Kernel Lock | 串行化所有内核入口的一把全局自旋锁。EwokOS 保留它：微内核临界区是微秒级，争用很低。 | 33 章 |
| **RCU** | Read-Copy-Update | 读者无锁解引用已发布指针；写者把旧版本的释放推迟到每个核都经过静止态之后。EwokOS 实现了一个小巧的 "RCU-lite"。 | 33 章 |
| **QS / 静止态** | Quiescent State | 可以证明本核不再持有 RCU 保护引用的点：上下文切换、返回用户态、进入 idle。 | 33 章 |
| **宽限期** | Grace Period | 从撤发布到所有核都上报 QS 的窗口；延迟释放要等它结束。EwokOS 用代号计数器，由 1Hz 僵尸清扫推进。 | 33 章 |
| **call_rcu** | — | 把"一个宽限期后释放对象"的回调排队；UP 构建立即执行。 | 33 章 |
| **加速会合** | Expedited Rendezvous | stop-machine-lite：IPI 把所有核停到停靠点（刷本地 TLB + 代号戳 ack），发起者才能安全改指 PTE——解锁 SMP 页压缩。代号戳让背靠背量子间的旧 ack 立即失效（无 ABA 竞争）。 | 33 章 |
| **TLB shootdown** | — | 改映射后的跨核 TLB 失效。完整 `flush_tlb()` 走 IPI/SBI 远端 fence；会合内只能用 `flush_tlb_local()`，否则停靠的核让它死锁。 | 23/33 章 |
| **klockstat** | — | 基于 `SYS_KLOCK_STATS` 的 guest 工具：BKL 拿锁/争用计数、等待/持锁总量、最长持锁及其系统调用 site、log2-µs 持锁直方图；`-r` 清零、`-w` 测窗口。 | 33 章 |
| **压缩量子** | Compaction Quantum | 可重启压缩扫描的一个工作量计费切片（校验检查 + `page_move` 尝试）；量子之间放下 BKL 与会合，大型搬移不再全程卡死其他核。 | 33 章 |
| **reserve 分区** | Reserve Partition | 页空闲链表分段为 [general \| shm-reserve \| dma-reserve]：通用分配先耗 general RAM，其次 shm-reserve，最后 dma-reserve，不可移动的内核页进不了压缩必须赢得窗口的区间。 | 05/33 章 |
| **页表池** | Page-Table Pool | 启动时切出的固定物理区域（`kalloc_pt_pool_init`），所有页表页经 `kalloc_page_table`/`kfree_page_table` 供应；页表不可移动（被 TABLE 描述符引用，refs==0），圈在一处才能保住 shm/dma 压缩窗口可赢。池耗尽回退 `kalloc_page`。 | 05/07/33 章 |

## 五、IPC 与微内核

| 术语 | 英文全称 | 含义与解释 | 出现于 |
|---|---|---|---|
| **IPC** | Inter-Process Communication | 进程间通信，微内核的核心机制。 | 09 章 |
| **RPC** | Remote Procedure Call | 远程过程调用，IPC 的"请求-应答"模型即本地化的 RPC。 | 09 章 |
| **proto_t** | protocol | EwokOS 的 IPC 数据打包结构，变长、自描述、可跨进程拷贝。 | 09 章 |
| **ipc_task_t** | — | 一次 IPC 请求在内核的槽位，含调用方信息、参数、状态。 | 09 章 |
| **ipc_server_t** | — | 服务进程的 IPC 状态：入口地址、任务槽数组、等待队列、线程池。 | 09 章 |
| **call_id** | — | IPC 命令号，标识调用的是服务的哪个功能。 | 09 章 |
| **IPC_LAZY / IPC_NON_RETURN** | — | 调用修饰位：懒调度 / 无需返回值（单向通知）。 | 09 章 |
| **IPC_MULTI_TASK / MULTI_CORE** | — | 多线程/多核服务标志，决定用线程池并发处理请求。 | 09 章 |
| **IPC_FAST** | — | 寄存器参数会合快速路径：4 个请求字坐系统调用寄存器，回复写回调用方寄存器——零负载拷贝、同核直接交接（aarch64）。 | 09 章 |
| **IPC_FAST_BUF / IPC_NO_FAST_BUF** | — | 折叠等待同步快速路径：回复单拷贝进 CALL 时捕获的客户端缓冲，GET_RETURN 折进 CALL / 逐调用退出标志。 | 09 章 |
| **单任务服务** | — | 内核劫持主上下文串行处理请求的服务（如多数驱动）。 | 09 章 |
| **线程池 / pool** | — | 多线程服务按需孵化、复用的一组工作线程。 | 09 章 |
| **微内核 / Microkernel** | — | 内核只保留最小功能（调度/内存/中断/IPC），其余全放用户态。 | 01 章 |
| **宏内核 / Monolithic** | — | 驱动、文件系统都编译进内核的传统架构（如 Linux）。 | 01 章 |
| **用户态驱动** | — | 以普通进程形式运行、通过 IPC 对外提供服务的驱动。 | 01/09 章 |
| **Capability / 能力** | — | 一张"对象类型+权限位+对象标识"的票据，进程凭它才能执行对应特权操作；微内核的细粒度权限机制。 | 21 章 |
| **cnode** | capability node | 每个进程的能力表（64 槽），内核在特权操作时逐槽验票。 | 21 章 |
| **CAP_ROOT** | — | 根权限通票，持有一切能力检查直接通过；只发给内核进程与 login 等信任边界。 | 21 章 |
| **CAP_SHM** | — | 活 shm 段上由主人铸造的票（id + 实例 uuid）；持有者经 SYS_PROC_SHM_MAP_CAP 附着，W 选择可写视图。 | 21 章 |
| **mint / grant / revoke** | — | 能力的铸造/转发/回收三系统调用；铸造集中于 CAP_ROOT，转发只能衰减（attenuation），给出的是拷贝。 | 21 章 |
| **cap.json** | — | `/etc` 下的声明式权限策略：init 灌进内核，内核在每次 exec 按 cmd 匹配自动授 cap。 | 21 章 |
| **最小权限原则** | Principle of Least Privilege | 每个组件只拿完成工作所必需的最小权限，出错时损失也被圈在最小范围。 | 21 章 |

## 六、文件系统

| 术语 | 英文全称 | 含义与解释 | 出现于 |
|---|---|---|---|
| **VFS** | Virtual File System | 虚拟文件系统，统一"一切皆文件"的抽象层（路径→服务）。 | 10 章 |
| **inode** | index node | 索引节点，文件的"档案"：大小、权限、数据块指针，不含文件名。 | 10 章 |
| **ext2 / ext3** | Second/Third Extended filesystem | 经典 Linux 文件系统格式。EwokOS 用它组织 SD 卡。 | 10 章 |
| **超级块 / superblock** | — | 文件系统的全局元信息：块大小、inode 数、魔数等。 | 10 章 |
| **块组 / block group** | — | ext2 把磁盘分成的管理单元，各含位图、inode 表、数据块。 | 10 章 |
| **块位图 / inode 位图** | — | 标记哪些块/ inode 已被占用的位数组。 | 10 章 |
| **目录项 / dir entry** | — | 目录文件里的一条"文件名 → inode 号"记录。 | 10 章 |
| **扇区 / sector** | — | 块设备读写的最小单位，SD 卡为 512 字节。 | 10 章 |
| **块 / block** | — | 文件系统读写的最小单位，ext2 常为 1KB/4KB。 | 10 章 |
| **MBR / GPT** | Master Boot Record / GUID Partition Table | 两种磁盘分区表格式，记录分区起始位置。 | 10 章 |
| **挂载点 / mount** | — | 把一个文件系统服务接到目录树某节点。 | 10 章 |
| **vfsd / sdfsd / ramfsd** | — | 路由器 / SD-ext2 服务 / 内存盘服务。 | 10 章 |

## 七、图形与窗口

| 术语 | 英文全称 | 含义与解释 | 出现于 |
|---|---|---|---|
| **graph_t** | — | 画布结构：像素缓冲（常为共享内存）+ 宽高 + 裁剪区。 | 13 章 |
| **g2d** | 2D Graphics Engine | 2D 图形加速，把填充/位图拷贝等操作交给专用引擎。 | 13 章 |
| **blt / blit** | Block Transfer | 块传送，把一块像素从源画布拷到目标画布。 | 13 章 |
| **合成 / compositing** | — | 把多个窗口画布按层级叠加成最终屏幕画面的过程。 | 13 章 |
| **xserverd** | — | X 风格窗口服务器：维护窗口树、合成、分发输入事件。 | 13 章 |
| **xwm** | X Window Manager | 窗口管理器，独立用户态进程，负责标题栏、边框、拖动、主题。 | 13、20 章 |
| **机制与策略分离** | mechanism vs policy | 稳定规则（合成/分发）留在服务器，可变外观（装饰/主题）交给可替换的 xwm。 | 20 章 |
| **wsr / winr** | Workspace / Window Rect | 工作区矩形（应用绘制区）/ 窗口外框矩形（含标题栏、边框、阴影，由 xwm 计算）。 | 20 章 |
| **frame_g** | Frame Graph | 每窗口的装饰层共享内存画布，xwm 在其上绘制标题栏/按钮/边框。 | 20 章 |
| **热区 / frame areas** | — | 标题栏、关闭/最大化/最小化按钮、缩放角的命中测试矩形，xwm 计算、xserverd 缓存。 | 20 章 |
| **主题 / theme** | — | 窗口外观风格包（ewokwm、misawm、openlook 等），由 `/etc/x/x.json` 的 `"theme"` 键选择。 | 13 章 |
| **ARGB** | Alpha-Red-Green-Blue | 每像素 32 位：8 位透明度+三通道颜色。 | 13 章 |
| **字体渲染 / font** | — | 把字符轮廓转成像素点阵，由 fontd 服务提供。 | 13 章 |

## 七之二、GPU 与计算

| 术语 | 英文全称 | 含义与解释 | 出现于 |
|---|---|---|---|
| **BSP** | Board Support Package | 板级支持包：点亮特定板子芯片的每机器库/代码层；EwokOS 每个 GPU 家族在 `hardwares/<vendor>/<hw>` 下各有自己的 BSP。 | 27/28 章 |
| **V3D** | — | Broadcom VideoCore 的 3D/计算块；版本 2.1（Pi 3）、4.2（Pi 4）、7.1（Pi 5）。 | 27 章 |
| **QPU** | — | V3D 的 SIMD 向量处理单元；kernel 即 QPU 指令流。 | 27 章 |
| **CSD** | Compute Shader Dispatch | 计算着色器派发：V3D 4.2+ 启动 compute kernel 的机制（Pi 5 的全部 GPU 工作都走它）。 | 27 章 |
| **SRQ** | — | V3D 2.1 时代的 QPU 启动器（Pi 3 路径）。 | 27 章 |
| **GMU** | Graphics Management Unit | 图形管理单元：Adreno 片上管理微控制器，经 RPMh 电源域启动。 | 27 章 |
| **CP** | Command Processor | 命令处理器：Adreno 前端；驱动拥有其 ring 并提交 IB。 | 27/28 章 |
| **RPMh** | Resource Power Manager hardened | Qualcomm 的电源域/时钟资源管理器固件接口。 | 27 章 |
| **NIR** | New Intermediate Representation | mesa 的编译器中间表示；共享前端把 GLSL 降为 NIR，各机器后端消费它。 | 27 章 |
| **ir3** | — | mesa freedreno 面向 Adreno 的着色器编译器后端（a6xx 目标）。 | 27/28 章 |
| **SASS** | Shader ASSembly | NVIDIA 原生 GPU 机器指令集（GA10B 上为 sm_87）。 | 27 章 |
| **cubin** | CUDA binary | CUDA 二进制：装着编译好的 NVIDIA GPU 代码（SASS）与 kernel 元数据的 ELF 容器。 | 27/28 章 |
| **PTX** | Parallel Thread Execution | NVIDIA 虚拟指令集；KUDA 刻意不做 JIT——算子集封闭，离线用 `kudacc` 或 `nvcc -cubin` 编译（31 章；GA10B、raspi5 与 Adreno 690 已板级验证）。 | 28/31 章 |
| **JIT** | Just-In-Time compilation | 即时编译：加载/运行时才编译，而非提前编译。 | 28 章 |
| **QMD** | Queue Meta Data | 队列元数据：NVIDIA 的发射描述符（GA10B 上为 v3.0），描述 compute 发射的 grid/block/参数。 | 27/28/32 章 |
| **CUDA Graph** | — | 计算图：录制一组内核发射及其依赖、之后一次调用回放；KUDA 实现 `cuGraph*` driver API 面（`kuGraph*`），节点只有 kernel/empty 两种。 | 32 章 |
| **graph 实例化 / exec** | Graph instantiation / executable graph | 把建好/捕获的图变成可回放对象（`kuGraphInstantiate` → `CUgraphExec`）：拓扑序 + 后端预构建；`kuGraphLaunch` 回放 exec。 | 32 章 |
| **流捕获 / stream capture** | — | 把发射录进 graph 而不提交（`kuStreamBeginCapture`/`EndCapture`）；KUDA 里是 `kuLaunchKernel` 上的一次标志检查，经 event fork/join（分叉/汇合）。 | 32 章 |
| **门铃 / doorbell** | — | 通知 GPU 有新工作入队的寄存器写；GA10B 上 KUDA graph exec 为**整个批次只敲一次**（`defer_doorbell`）。 | 27/32 章 |
| **QMD 模板 / QMD template** | — | GA10B 上 graph 实例化时为每个节点预构建的 QMD + cb0 镜像；exec 把它拷入队列槽，只补 cb0 地址与 release 载荷两个字段。 | 32 章 |
| **CE** | Copy Engine | 拷贝引擎：NVIDIA 的 DMA 拷贝引擎，无需 GR falcon 即可 blit。 | 27 章 |
| **VIC** | Video Image Compositor | 视频图像合成器：Tegra 的独立 2D 引擎（填充/blit/缩放/旋转），已集成进 xwin。 | 27 章 |
| **GMMU** | Graphics Memory Management Unit | 图形内存管理单元：GPU 的 MMU；GA10B 有真的（v2），VideoCore 没有（直接用物理地址）。 | 27 章 |
| **SM** | Streaming Multiprocessor | 流式多处理器：NVIDIA 的计算簇单元（GA10B：8 个 SM）。 | 27/28 章 |
| **GPC / TPC** | Graphics / Texture Processing Cluster | 图形/纹理处理簇：NVIDIA 在 SM 之上的层级（GA10B：1 GPC / 4 TPC）。 | 27 章 |
| **UAV** | Unordered Access View | 无序访问视图：compute 着色器的可读写缓冲绑定（Adreno 的 SSBO 形态描述符）。 | 27 章 |
| **CB0** | Constant Bank 0 | 常量 bank 0：Adreno 上恒等映射（`pa == iova`），NVIDIA 上 0x160 处放发射参数。 | 27/28 章 |
| **IB** | Indirect Buffer | 间接缓冲：ring 引用的 GPU 命令缓冲；链式 IB 把多个发射合进一次提交。 | 28 章 |
| **SSBO** | Shader Storage Buffer Object | 着色器存储缓冲对象：GLSL compute 的可读写缓冲绑定。 | 28 章 |
| **warp** | — | 线程束：NVIDIA 的 32 线程调度单位；Adreno 的 wave 是 64（KUDA 在那里报告 warp 尺寸 64）。 | 28 章 |
| **occupancy** | — | 占用率：给定寄存器/共享内存占用时每 SM 能装多少 block/warp；即 `kuOccupancy*` API。 | 28 章 |
| **NDRange** | N-Dimensional Range | N 维执行范围：OpenCL 的 work-item 网格；每个 NDRange 一次 GPU 派发。 | 27 章 |
| **KUDA** | — | EwokOS 的 CUDA driver API 兼容层（`ku*`/`KU_*` 前缀，保留 `CU*` 类型）。 | 28 章 |
| **PyTorch 子集** | — | EwokOS 推理优先的 torch 兼容 API（`projects/PyTorch`）：tensor/nn/npz I/O 经 KUDA dispatch。 | 29 章 |
| **libtorch.a** | — | 子集的 C 核心：tensor 生命周期/视图、CPU 算子、KUDA 设备胶水、算子→kernel dispatch。 | 29 章 |
| **_torch** | — | 把 torch C 核心暴露给 Python 的静态 CPython builtin 扩展（本移植无 dlopen）。 | 29 章 |
| **npz** | NumPy Zip archive | `.npy` 成员组成的非压缩 zip；子集的 save/load 格式（绝不用 pickle）。 | 29 章 |
| **GEMV** | General Matrix-Vector multiply | 通用矩阵-向量乘：LLM decode 的带宽受限核心运算。 | 28 章 |
| **RMSNorm** | Root Mean Square Normalization | 均方根归一化：Llama 系模型使用的归一化层。 | 28 章 |
| **RoPE** | Rotary Position Embedding | 旋转位置编码：通过旋转 query/key 对施加的位置编码。 | 28 章 |
| **SiLU** | Sigmoid Linear Unit | Sigmoid 线性单元：激活函数 x·sigmoid(x)，用于 Llama MLP。 | 28 章 |
| **GQA** | Grouped-Query Attention | 分组查询注意力：多个 query 头共享 key/value 头的注意力变体。 | 28 章 |
| **LLM** | Large Language Model | 大语言模型：Transformer 文本模型；KUDA 算子集在 Adreno 690 上跑它们的 decode。 | 27/28 章 |
| **tok/s** | tokens per second | 每秒 token 数：decode 吞吐度量。 | 28 章 |
| **Q4_K_M / Q6_K** | — | llama.cpp 的 K-quant 权重格式（4/6 位、按张量混合精度）。 | 28/29/30 章 |
| **vLLM 子集** | — | EwokOS 的 vLLM 兼容服务层（`projects/vLLM`）：torch 子集之上的 continuous-batching 引擎 + OpenAI 兼容 HTTP 服务器。 | 30 章 |
| **_vllm** | — | 把 `projects/llm` 的 GGUF 解析/反量化与 tokenizer C 库桥接进 vllm 包的静态 CPython builtin。 | 30 章 |
| **GGUF** | GPT-Generated Unified Format | llama.cpp 的模型容器：元数据 + 张量（含 K-quant）；vLLM 的加载格式之一。 | 30 章 |
| **safetensors** | — | HuggingFace 的张量容器（JSON 头 + 原始数据，不用 pickle）；vLLM 的加载格式之一。 | 30 章 |
| **KV cache** | Key/Value cache | 键/值缓存：缓存每 token 的 attention key/value，decode 无需重算前缀。 | 30 章 |
| **paged KV / 块表** | — | 把 KV cache 切成固定大小的块；块表把逻辑块映射到引用计数的物理块，支撑 CoW 共享与前缀缓存。 | 30 章 |
| **continuous batching** | — | 连续批处理：一次引擎 step 内混合 prefill 与 decode，新请求无需等待即可加入运行中的 batch。 | 30 章 |
| **prefill / decode** | — | 预填充（一次处理全部 prompt token）与逐 token 生成两个阶段。 | 30 章 |
| **SSE** | Server-Sent Events | 服务器推送事件：以 `data:` 行流式返回的 HTTP 格式；OpenAI `"stream": true` 的传输格式，以 `data: [DONE]` 收尾。 | 30 章 |
| **FCFS** | First Come, First Served | 先来先服务：vLLM 子集的调度顺序。 | 30 章 |
| **SGLang 子集** | — | EwokOS 的 SGLang 兼容服务层（`projects/SGLang`）：RadixAttention 前缀缓存 + 缓存感知调度器 + `Engine`/`launch_server`，导入 vllm 包的纯 Python。 | 34 章 |
| **RadixAttention** | — | SGLang 的 KV 前缀缓存：token id 上的基数树，跨请求、跨轮次共享已算页，带 lock 引用与 LRU 驱逐；EwokOS 的树是页粒度。 | 34 章 |
| **LPM** | Longest Prefix Match | 最长前缀匹配：SGLang 子集的缓存感知准入顺序，缓存前缀最长者优先，FCFS 打破平局。 | 34 章 |
| **retract 抢占** | — | 页不够时把运行中请求退回等待队列，其已算整页留在缓存，再准入命中自己的前缀。 | 34 章 |
| **chunked prefill** | — | 分块预填充：把长 prompt 的 prefill 预算摊到多个引擎 step，而非一次巨型 step。 | 34 章 |
| **WPR** | Write Protected Region | 写保护区：GA10B 固件启动所用的安全 carve-out（WPR1）。 | 27 章 |
| **PMU** | Power Management Unit | 电源管理单元：GA10B 上跑 RTOS 的电源微控制器；其 dmesg 环必须被 ack。 | 27 章 |
| **FECS / GPCCS** | Front End / GPC Context Switch | 前端/GPC 上下文切换：负责上下文切换的 GR falcon 微控制器，启动时做 HS 签名。 | 27 章 |
| **ACR-GSP** | Access Control Region – GPU System Processor | 访问控制区–GPU 系统处理器：NVIDIA 把 GPU 带出复位的安全启动路径。 | 27 章 |
| **BPMP** | Boot and Power Management Processor | 启动与电源管理处理器：Tegra 上控制 GPU 时钟/复位的启动/电源协处理器。 | 27 章 |

## 八、通用概念

| 术语 | 英文全称 | 含义与解释 | 出现于 |
|---|---|---|---|
| **ELF** | Executable and Linkable Format | 可执行与可链接格式，Linux/Unix 通用的程序二进制格式。 | 07 章 |
| **BSS** | Block Started by Symbol | 未初始化全局数据段，加载时清零，不占镜像空间。 | 03 章 |
| **链接脚本 / lds** | linker script | 告诉链接器各段放内存何处的配置文件。 | 03 章 |
| **交叉编译** | Cross-compile | 在一种机器（如 Mac）上编译出另一种机器（ARM）能跑的程序。 | 02 章 |
| **工具链 / toolchain** | — | 交叉编译器+汇编器+链接器的集合（如 aarch64-none-elf-gcc）。 | 02 章 |
| **QEMU** | Quick Emulator | 开源硬件模拟器，免真机即可运行系统。 | 02 章 |
| **rootfs** | Root Filesystem | 根文件系统镜像，含系统所有文件，烧进 SD 卡。 | 12 章 |
| **init** | — | 0 号进程（EwokOS 的进程编号从 0 开始），所有用户进程的祖先，负责拉起整个系统。 | 11 章 |
| **shell** | — | 命令行解释器，读取用户输入并执行命令。 | 11 章 |
| **自旋锁 / spinlock** | — | 忙等待式互斥锁，适合内核短临界区（尤其 SMP）。 | 07/09 章 |
| **临界区** | Critical Section | 同一时刻只允许一个执行流进入的代码段。 | 07 章 |
| **原子操作** | Atomic | 不可被中断、要么全做完要么不做的操作。 | 07 章 |

---

> **使用建议**：第一次通读正文时遇到缩写先猜大意继续往下读，
> 读完一章回来对照本表，很快就能把术语内化。
> 各章正文的关键术语首次出现处也已就地标注，可就近查看。
