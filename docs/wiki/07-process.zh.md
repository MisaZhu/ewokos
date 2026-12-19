# 07 进程与调度器

> 语言: [English](07-process.md) | **中文**
>
> 本章目标：理解"进程"在内核里就是一个结构体，看懂上下文切换
> 与调度算法的完整实现，理解 fork / exec / exit 的生命周期。
> 本章承载实验主线的三个里程碑："第 4 套代码"（第一个用户态进程）、
> "第 6 套代码"（进程调度）、"第 8 套代码"（fork）。
> 本章术语（pid/ELF/fork/exec/ZOMBIE/SMP/上下文…）见 [附录·术语表](99-glossary.zh.md)。

## 7.1 什么是进程

程序（Program）是躺在磁盘上的死代码；**进程（Process）**是运行中的代码：
它有当前的执行位置（程序计数器）、数据（寄存器、栈、堆）、自己的内存空间。

打个比方：程序是菜谱，进程是正在做菜的那次烹饪——
同样的菜谱可以同时进行多份（同一个程序跑多个进程），
每一份都有自己的进度、食材和灶台。

所以内核描述一个进程，只需要三样东西：

```c
// kernel/kernel/include/kernel/proc.h（简化）
typedef struct st_proc {
    proc_info_t   info;      // 身份与状态：pid、父进程、uid、状态、所在核心...
    proc_space_t* space;     // 内存空间：页表、堆、共享内存表、IPC 服务端...
    context_t     ctx;       // 上下文：全部寄存器的快照（CPU 现场的存档）
    ...
} proc_t;
```

其中 `context_t` 就是第 04 章异常处理时压栈保存的那份寄存器快照——
**进程被暂停 = 把寄存器存进 `ctx`；进程恢复 = 把 `ctx` 装回寄存器**。
上下文切换的全部魔法仅此而已。

这就是**进程的三要素**，缺一不可：

| 要素 | 回答的问题 | 没有它会怎样 |
|---|---|---|
| `info`（身份与状态） | 它是谁？现在什么状态？ | 内核无从管理 |
| `space`（内存空间） | 它住在哪里？ | 无法隔离，互相踩踏 |
| `ctx`（寄存器现场） | 它干到哪了？ | 无法暂停和恢复 |

进程（以及线程——它们同样是任务）在内核里存放在一张**任务表**
`_task_table` 里：一个 `kmalloc` 出来的 `proc_t*` 指针数组，每个 pid 一个
槽位，启动时由 `procs_init()` 按唯一的配置项 `max_task_num` 定大小
（钳制在 `[MIN_TASK_NUM=256, MAX_TASK_NUM=4096]`，两者都定义在
[kernel/kernel.h](../../kernel/kernel/include/kernel/kernel.h)）。预先
只预留指针数组；每个 `proc_t` 本体在任务出生时按需分配、回收时释放，
所以即便把上限设得很大，空闲系统也只为自己真正用到的槽位付费。

## 7.2 操作系统的第一个孩子：进程是如何创建的

理论都在了，现在看一次真实的"造人"。内核启动的最后一步
（[kernel.c](../../kernel/kernel/src/kernel.c)）：

```c
load_init_proc();   // 创建第一个用户进程 /sbin/init
```

这一步浓缩了创建一个进程的**全部工序**，共六步：

```
① 在进程表里找一个空槽位，分配 pid，状态置为 READY
② 造内存空间：clone 一份页表（第 05 章 5.8），高半部共享内核，低半部留空
③ 装内容：把 /sbin/init 的程序镜像读进来（启动期靠内核内置的精简
   ext2 驱动直接读 SD 卡，第 10 章详述），映射进低半部
④ 配上下文：ctx 的 pc ← 程序入口，sp ← 栈顶，
   spsr ← EL0（第 04 章 4.6 的"穿越五件套"）
⑤ 放进就绪队列
⑥ 等调度器选中它，proc_switch 恢复 ctx + eret —— 孩子出生，活在用户态
```

注意第 ③ 步的鸡生蛋：此时文件系统还没启动，`/sbin/init` 是**内核自己
从 SD 卡上读出来**的。这就是为什么内核里保留了一小段精简的
ext2 读代码（[kernel/lib/ext2](../../kernel/lib/ext2)）——
仅仅为了把第一个孩子生下来。孩子出生后（init 启动 `vfsd`/`sdfsd`），
这段代码就功成身退，之后再也没人用它加载程序。

从这里开始，系统里每一个新进程都由**已有进程**通过 `fork`/`exec` 诞生，
沿着父子链一路追溯到 init——进程世界和生命世界一样，有自己的谱系。

## 7.3 进程状态机

每个进程有一个状态（[procinfo.h](../../kernel/kernel/include/procinfo.h)）：

```
              fork/唤醒
                 │
                 ▼
   ┌──────► READY（就绪：排队等 CPU）
   │            │ 被调度器选中
   │            ▼
   │        RUNNING（运行中）
   │            │
   │            ├── 时间片到 ───────────┐
   │            ├── 等待事件(等待/睡眠)  │
   │            │        ▼              │
   │            │      WAIT（阻塞）─────┘ 事件到达，唤醒
   │            ├── 正常结束
   │            │        ▼
   │            └──► ZOMBIE（僵尸：等父进程收尸）
   │                         │ 父进程 wait
   └─────────────────────────┴──► UNUSED（释放）
```

## 7.4 就绪队列与调度器

每个 CPU 核心有一条**就绪队列** `_ready_queue[core]`，
状态为 READY 的进程排在里面。调度器代码出乎意料地短
（[schedule.c](../../kernel/kernel/src/schedule.c)）：

```c
int32_t schedule(context_t* ctx) {
    uint32_t core = get_core_id();
    proc_t* idle_proc = _cpu_cores[core].idle_proc;
    if(idle_proc != NULL) {
        idle_proc->info.state = WAIT;      // idle 进程平时挂起
    }

    proc_t* next = proc_get_next_ready();  // 从就绪队列取下一个进程
    if(next == NULL && idle_proc != NULL)
        next = idle_proc;                  // 没人可跑 → 跑 idle（空转）

    if(next != NULL) {
        next->info.state = RUNNING;
        proc_switch(ctx, next, false);     // ★切换过去
        return 0;
    }
    halt();                                // 连 idle 都没有 = 内核出大事了
}
```

`proc_get_next_ready()` 按优先级和轮转规则从队列里挑进程
（EwokOS 支持 `SYS_PROC_PRIORITY` 调整优先级）。

**谁来调用 `schedule()`？** 回顾第 06 章：每次定时器中断都会调用它。
所以调度发生在两个时机：
1. **时间片耗尽**（定时器中断，强制）；
2. **进程主动让出**：阻塞（等数据）、`SYS_YIELD`、退出。

**idle 进程**：每个核心有一个特殊进程，里面就是死循环休眠。
它是"永远有活可干"的保底，也是统计"CPU 空闲时间"的依据。

## 7.5 上下文切换：proc_switch 逐行理解

看 [proc.c](../../kernel/kernel/src/proc.c) 的 `proc_switch`（简化）：

```c
void proc_switch(context_t* ctx, proc_t* to, bool quick){
    proc_t* cproc = get_current_proc();     // 当前进程

    // ① 保存当前进程的寄存器现场
    memcpy(&cproc->ctx, ctx, sizeof(context_t));

    // ② 换页表（如果两个任务不共享内存空间）。
    //    同一进程的线程共享空间，线程间切换沿用当前页表；
    //    只有跨空间切换才重载 TTBR0，并带上目标空间的 ASID（第 05/23 章）
    if(cproc != to && cproc->space != to->space) {
        proc_space_activate(to->space);   // 置 TTBR0 | (asid<<48)
    }

    // ③ 如果新进程有待处理的中断/信号/IPC 请求，
    //    把它的上下文"劫持"到对应的处理函数（7.7 节详解）
    ...

    // ④ 原进程若仍可运行，丢回就绪队列
    if(cproc->info.state == RUNNING) {
        cproc->info.state = READY;
        queue_push(&_ready_queue[cproc->info.core], cproc);
    }

    // ⑤ 返回后，异常出口用 to->ctx 恢复寄存器 —— 新进程开始运行
}
```

关键在第 ⑤ 步：`proc_switch` 是在异常处理路径里被调用的，
它把 `to->ctx` 放到恢复现场的位置，`eret` 一执行，
CPU 就带着新进程的寄存器和页表"醒来"了——
**对新进程而言，它只是从上次被暂停的那条指令继续执行**，完全无感。

## 7.6 进程的一生：生命在繁殖

7.2 节的第一个进程是内核亲手造的特殊个案。常态下，进程像生命一样
**由已有进程繁殖**：`fork` 生出一个和自己一样的孩子，`exec` 让孩子变成
另一个人，`exit` 谢幕。对应实验主线的"第 8 套代码"。

### fork：进程裂变繁殖

`fork()` 的语义简单到粗暴：**复制自己，得到一个一模一样的副本**。
代码、数据、堆栈、打开的文件、执行到哪一行——全部一样。
连"下一条要执行的指令"都一样。那父子怎么区分？

约定藏在**返回值**里：`fork()` 在父子进程里各返回一次——

```c
int32_t pid = fork();
if(pid == 0) {
    // 我是孩子：fork() 返回 0
} else if(pid > 0) {
    // 我是父亲：fork() 返回孩子的 pid
} else {
    // 负数：创建失败
}
```

同一个函数，两个世界，靠返回值分身份。这是操作系统史上最著名的设计之一。

### 分道扬镳的父子关系

裂变完成后，父子就是**两个完全独立的进程**：

- 各有一份寄存器现场，各自被调度，谁也不等谁；
- 各自独立的内存视图——之后一方写自己的变量，另一方完全不受影响；
- 联系只剩两条血缘记录：孩子的 `parent` 指向父亲（为了收尸与信号传递），
  父亲的 `children` 挂着孩子。

典型的分工模式是"父亲等结果、孩子干活"，或配合 `exec`——
孩子一出生就变身成新程序（第 11 章的 shell 执行命令就是这个套路：
fork 出一个孩子，孩子立刻 exec 成 `ls`，父亲 `wait` 收尸）。

### fork 的实现方法：写时复制

朴素做法是把父亲的全部内存复制一份给孩子——慢，而且浪费：
很多孩子一出生就 `exec`，刚复制的内存整个扔掉。

EwokOS 用**写时复制（Copy-on-Write，CoW）**，[proc.c](../../kernel/kernel/src/proc.c)
中的 `kfork()` 流程：

```
① 进程表找空槽，分配新 pid，记好父子关系
② 复制父亲的页表结构——但只复制"表"，不动"页"：
   父子页表项指向同一批物理页，同时把双方页表项的
   权限改为只读
③ 物理页引用计数 +1（第 05 章的 _pages_ref）
④ 孩子的 ctx 直接拷父亲的，只把 fork 的返回值改成 0
⑤ 孩子进就绪队列，等调度
```

此时父子真的"一模一样"，共享全部物理内存。分裂发生在第一次写入：

```
子进程写某一页 → 页表项是只读 → 触发异常 → 内核发现是 CoW 页
→ 分配一个新物理页、拷贝内容、把写方的页表项换成新页并恢复可写
→ 返回用户态，写操作重新执行，成功
```

**复制被推迟到真正需要的那一刻，而且只复制被写的那一页**。
对程序来说一切无感；对内核来说，一次 `fork` 的开销从
"复制几十 MB 内存"降到"复制几页页表"。

> 顺带理解：`_pages_ref` 引用计数在这里还防止内存泄漏——
> 任何一方退出释放内存时，引用计数大于 1 的页不能真正释放，只减计数。

### exec：加载新程序

`SYS_EXEC_ELF` 系统调用把当前进程的内存空间替换为一个
**ELF 文件**（可执行文件的标准格式）的内容：
解析 ELF 头 → 把代码段、数据段映射进进程内存 → 把入口地址写进 `ctx.pc`。
shell 执行命令就是 `fork()` + `exec()` 的组合（第 11 章）。

### exit：谢幕

进程退出时不能立即销毁——父进程可能还要读它的退出码。
所以先变 **ZOMBIE**，保留最小信息；父进程 `wait()` 收尸后才释放。
若父进程先死了，子进程会被过继给 `init`，由 init 负责收尸
（这就是 init 永远存在的原因之一）。

## 7.7 微内核的高级技巧：上下文劫持

`proc_switch` 的第 ③ 步藏着一个贯穿全书的机制。当内核需要让某个进程
"插队执行"一段代码时（比如：硬件中断来了要叫驱动进程处理、
IPC 请求到达要叫服务端处理），它不唤醒新线程，而是**直接改写该进程
即将恢复的上下文**：

```c
// 以"给进程注入一次硬件中断处理"为例：
to->ctx.gpr[0] = interrupt_no;              // 参数1：中断号
to->ctx.gpr[1] = data;                      // 参数2：附加数据
to->ctx.pc = to->ctx.lr = entry;            // ★程序计数器指向处理函数
to->ctx.sp = 新分配的栈;                     // 给处理函数一个干净的栈
```

该进程下次被调度时，会"莫名其妙"地从 `entry` 函数开始执行，
就好像它自己调用了一次 `entry(interrupt_no, data)`。
处理完（调用 `SYS_INTR_END`/`SYS_IPC_END`）后，
内核再把它保存的原始上下文还原回去——进程继续原来的工作，无感无痕。

**微内核的全部驱动和服务器都靠这个机制被"叫醒"**。
第 09 章讲 IPC 时你会再次见到它。

## 7.8 多核（SMP）

树莓派 3B/4B 有 4 个核。EwokOS 的做法：

- 每个核一条就绪队列、一个 idle 进程；
- 核间用 **IPI（核间中断）** 互相踢一脚："喂，有新任务了/该调度了"；
- 共享数据结构用自旋锁保护（`mcore_lock`）。

内核启动日志里 `kernel: start cores ... 0 1 2 3` 就是主核把 3 个从核唤醒的过程。

### 每个核的内核栈从哪来

进程陷入内核（系统调用/中断）时要切到内核栈执行，每个核都得有自己的一份——
否则两个核同时陷入就会互相踩栈。这份栈叫 **SVC 栈**。

早期做法是在链接脚本（如 [raspi5 的 mkos.lds.S](../../hardwares/raspi5/kernel/mkos.lds.S)）里
按 `0x4000 × (核数上限 - 1)` 静态预留。问题是那个"核数"其实是编译期上限
`MAX_CORE_NUM`，跟启动时探测到的真实核数无关：4 核的板子也按上限预留，
白白占掉镜像空间。现在改成**按真实核数运行时分配**，分两级：

1. **共享 boot 栈**：链接脚本只留一个 16K 的静态 `_ap_boot_stack`，所有从核
   （AP）刚醒来时都踩在它上面。敢共享是因为主核的唤醒循环会等上一个 AP
   报告 `actived` 才唤醒下一个——同一时刻只有一个 AP 在用。
2. **每核正式栈**：主核在唤醒从核之前，按探测到的真实核数 `_sys_info.cores`
   逐核 `kmalloc` 一块 16K（`CORE_SVC_STACK_SIZE`），把栈顶发布到
   [_core_svc_stacks](../../kernel/kernel/include/kernel/core.h) 数组；
   0 号核继续用静态 `_svc_stack`。

```c
// kernel.c：主核在 start cores 循环之前
for(uint32_t i=1; i<_sys_info.cores; i++) {
    char* stk = kmalloc(CORE_SVC_STACK_SIZE);  // 16K，16 字节对齐
    ...
    _core_svc_stacks[i] = (ewokos_addr_t)(stk + CORE_SVC_STACK_SIZE); // 栈顶
}
```

AP 醒来后不能立刻用这块 kmalloc 栈：它的早期页表只映射内核镜像区，堆不在
映射里，一踩就缺页。所以 [_slave_kernel_entry_c](../../kernel/kernel/src/kernel.c)
先切到完整内核页表，再调 `arch_ap_stack_handoff(cid, cont)` 换栈并尾调后续
流程。aarch64 的强覆盖只有四条指令（[system.S](../../kernel/platform/aarch64/arch/v8/system.S)）：

```asm
arch_ap_stack_handoff:
    ldr x2, =_core_svc_stacks
    ldr x2, [x2, x0, lsl #3]   // 取本核栈顶
    mov sp, x2                 // 换栈
    br x1                      // 尾调 cont(cid)
```

x86 同理（`mov rsp` + `jmp`，见 [x64 system.S](../../kernel/platform/x86/arch/x64/system.S)）。
两个关键时序：换栈必须发生在 `actived = true` **之前**（否则主核会唤醒下一个
AP，踩掉还在用的共享 boot 栈）；换栈必须在完整页表生效**之后**。

arm v7 也已接入同一机制，强覆盖在
[v7 system.S](../../kernel/platform/arm/arch/v7/system.S)（`ldr sp` + `bx`）。
至此四个 SMP 架构（aarch64/x86/riscv/arm v7）全部走运行时换栈，
[kernel.c](../../kernel/kernel/src/kernel.c) 里的 weak 默认只是无覆盖平台的
兜底。v7 有两处板级适配：

- SVC 栈只是四条 banked 栈之一：IRQ/ABT/UND 模式各有独立 SP，异常入口
  （如 [interrupt.S](../../kernel/platform/arm/arch/v7/interrupt.S) 的
  `irq_entry`）直接用对应模式的栈，不经过 SVC 栈——所以这三组栈保持
  静态每核一份，运行时换栈只覆盖 SVC；
- 从核进 `__entry` 时 MMU 是关的，先在低地址 init 段的
  `_svc_start_stack` 缓冲上跑早期启动，开 MMU 后才切到镜像内的共享
  `_ap_boot_stack`；核号读 MPIDR 即权威，不需要 resolve 钩子。

riscv rv64（k3）同样走运行时方案，强覆盖在
[rv64 system.S](../../kernel/platform/riscv/arch/rv64/system.S)（`ld sp` + `jr`）。
k3 有三处板级适配：

- 它的 `__core_id()` 靠 SP 落在哪个栈区间反推核号，改为查
  `_core_svc_stacks` 的栈顶区间（外加静态 IRQ 栈区间）；
- 从核入口时 SP 还在共享 boot 栈上，SP 反推会把所有 AP 认成 0 号核，
  所以 `arch_slave_resolve_core` 强覆盖直接返回 SBI 传入的核号；
- IRQ 栈与 boot 页表在 trap 入口就要用（先于分配器），仍按**物理 hart
  上限**静态保留；非 RVV 配置下不进调度器的 A100 AI hart（8-15）并发跑
  mailbox worker，到不了换栈钩子，保留静态栈、由
  [core_entry.S](../../hardwares/spacemit/k3/kernel/bsp/core_entry.S)
  按 hart 号分支换栈。

## 7.9 动态创建详解：fork/exec 背后的每一笔内存分配

7.6 节讲了语义，这一节打开引擎盖：一个任务诞生时，**哪个分配器交出哪些
字节**、按什么顺序、任何一步说"不"时会怎样？除特别注明外，代码都在
[proc.c](../../kernel/kernel/src/proc.c)。

### 一次诞生要碰的四个分配器

| 分配器 | 交出什么 | 诞生时用来做什么 |
|---|---|---|
| `kmalloc`（[kmalloc.c](../../kernel/kernel/src/mm/kmalloc.c)） | 内核小对象 | `proc_t`、`proc_space_t`、ELF 段表 |
| `kalloc`（[kalloc.c](../../kernel/kernel/src/mm/kalloc.c)） | 物理页（+1KB 小块） | 堆页、栈页 |
| `kalloc_page_table`（同一文件） | 专用页表池里的页（第 05 章 §5.7） | 页表页、单页根页表 |
| `kalloc_contig`（同一文件） | 物理连续的页段 | ARM32 的多页根页段 |
| `kmalloc_vm`（[kmalloc_vm.c](../../kernel/kernel/src/mm/kmalloc_vm.c)） | 映射进**某个进程**虚拟地址的页块 | 线程栈、注入式处理函数栈、fork 栈副本 |

`kmalloc` 本身跑**两条 trunk**：一小块 bootstrap 保留区
（`[KMALLOC_BOOT_BASE, KMALLOC_BOOT_END)`，唯一物理预留的 kmalloc 区域，
启动时恒等映射——连页分配器自己的 refs+bitmap 元数据都由它供养）；
以及主窗口 `[KMALLOC_BASE, KMALLOC_END)`——**纯虚拟地址上限（最大
512MB），不是预留**。主窗口按需向通用内存要页（`km_expand` =
`kalloc_page` + `map_page`），尾部收缩时归还（`km_shrink`）；`kfree` 按
地址范围分流；每个核都会在进程/系统调用/中断上下文里调用它，所以自由
链表用关中断自旋锁保护。布局常量见
[mmu.h](../../kernel/kernel/include/mm/mmu.h)。

### proc_create：槽位、结构体、地址空间

`proc_create(type, parent)` 是唯一入口——init、idle 任务、fork、线程创建
全部经过它：

```
① 扫槽：从 _last_create_pid 起轮转扫 _task_table，跳过被内核事件
  预留的槽（kev_pid_reserved）。pid == 槽下标。结构体本身
  kmalloc(sizeof(proc_t))——指针数组启动时定长（7.1 节），
  但每个任务的结构体只在诞生时才付钱。
② memset 结构体；uuid = ++_proc_uuid；状态 CREATED。（x86 还要播一个
  干净的 FPU 镜像，免得第一次 fxrstor 因 MXCSR=0 触发异常。）
③ 能力引导（第 21 章）：新 sid；内核亲手造的任务（parent == NULL）
  拿根能力集；fork 的孩子原样继承属主进程的 cnode——exec 时再按
  uid 重定基准。
④ 地址空间：
  - PROC：proc_init_space() → vm_root_alloc() 从页表池领根页表
    （kalloc_page_table，多数架构 1 页；ARM32 的 16KB L1 在 4KB 页下要
    28KB kalloc_contig 连续段，段内对齐到自身尺寸供 TTBR 用——第 05 章
    5.8 节）；
    kmalloc(proc_space_t)；set_vm() 共享内核高半部；asid_alloc() 从
    128 个 id 的位图领 TLB 标签（耗尽 → ASID 0 = 全刷 TLB 的切换
    兜底路径，没有硬上限）；flush_tlb_asid()。
  - THREAD：完全不建新空间——parent->space->refs++，线程活在
    创建者的地址空间里。
⑤ 继承 father_pid / uid / gid / cmd。
⑥ 用户栈：
  - PROC：map_stack() 在 USER_STACK_TOP（= KERNEL_BASE - PAGE_SIZE）
    下方映射 STACK_PAGES = 32 页：逐页 kalloc_page + 清零 +
    map_page_ref + 不可执行 PTE 标记。事务式：OOM 时把已映射的页
    全部撤掉，创建失败。
  - THREAD：thread_stack_alloc() 在 KMALLOC_VM 窗口里拿一块
    THREAD_STACK_PAGES = 64 页的 kmalloc_vm 块——没有每进程槽表、
    没有每进程线程数上限；耗尽就失败。
⑦ CONTEXT_INIT + 发布 vsyscall 页；等 kfork / proc_load_elf 填内容。
```

**每一步都可逆**。任何分配返回 NULL，代码都会回滚已领的资源——释放
页表、归还根页段（`vm_root_free`）、退回 ASID（`asid_free`）、`kfree`
space 和结构体、清空槽位——然后返回 NULL。顺序规则是*先分配 → 再加
共享引用计数 → 最后发布*：半成品任务绝不占着槽位或引用。这是刻意为之：
内核里不查返回值的分配会把 OOM 变成对地址 0 的 NULL `memset`，踩坏映射
在那里的任何东西——在没有串口的板子上看起来和调度 bug 一模一样。
在这里 OOM 只会表现为**一次失败的 fork/线程创建**，不会更糟。

### kfork：重试、CoW 克隆与 core 守护进程的握手

`kfork_raw()` 在 `proc_create` 外面包了一层诞生策略：

- **表满了？** 已终止的任务通常以僵尸身份等 1Hz 的收尸扫描；
  突发创建可能先把表耗尽。所以返回 NULL 时先调
  `proc_zombie_funeral(true)` **立刻**埋掉等待中的僵尸，再重试一次，
  才报告失败。
- 孩子的 `ctx` 从父亲的陷阱帧拷来；`gpr[0] = 0` 让 `fork()` 在孩子里
  返回 0（7.6 节）。
- **PROC 孩子** → `proc_clone()`：
  - 每个已映射物理页的堆页用 `map_page_ref` 共享给孩子（只读，
    `_pages_ref`++），父亲的 PTE 也降为只读——就是 7.6 节的 CoW 布局。
    已预留但未映射物理页的空洞跳过；父亲真实的 break（`heap_used`）
    原样保留，用户态分配器才不会失同步；
  - **用户栈是立即逐页拷贝的**——它很小，孩子马上就会写，CoW 只会
    白添缺页；
  - **从 IPC 工作线程 fork**：孩子是新 PROC，只映射了主栈，但继承的
    `ctx.sp` 还指在调用线程的栈里。`kmalloc_vm_clone` 把那块栈按同一
    虚拟地址复制到孩子空间（`fork_stack_base`），让它能撑到 exec；
  - `dl_window_clone` 带上父亲 dlopen 的对象（第 25 章）——刚拷进
    孩子的插件指针还指着那些地址；
  - 克隆中途页表内存耗尽则 fork **失败**：孩子被 detached 终止，
    收尸时把它加过的引用全部退掉。
- **THREAD 孩子** → `sp` 设为新线程栈顶，`tls_base` 清零（全新的
  thread_locals，第 17 章）。

然后 `kfork()` 给孩子挂核。**core 守护进程**（`cored`，第 11 章）起来
之后，进程 fork 是两阶段握手：孩子保持 CREATED，`sys_fork`
（[svc.c](../../kernel/kernel/src/svc.c)）把父子**双双** park 在孩子 pid
的 token 上，发布 `KEV_PROC_CREATED`。守护进程
（[core.c](../../system/basic/sys/core/core.c)）通知 vfsd 克隆 fd 表
（`VFS_PROC_CLONE`——按 pid 索引的槽位表与惰性分配的 fd 数组见
[第 10 章](10-filesystem.zh.md)），把 cwd 和环境变量克隆进自己的每进程表，再用
`proc_wakeup_by` 唤醒父子。至此父子才带着一致的用户态元数据从
`fork()` 返回。线程和启动早期的 fork 直接进就绪队列。

### exec：ELF 坐 shm 段进来

用户侧（[libewoksys proc.c](../../system/basic/libc/libewoksys/ewoksys/src/proc.c)）
从不把文件路径递给内核：`proc_exec_with_cmdline` 先把环境存进 cored，
`shmget` 一个文件大小的段，`shmat` 上来，经 vfsd 把文件**直接读进段里**，
关掉 `FD_CLOEXEC` 的 fd，然后 `SYS_EXEC_ELF(cmd_line, shm_id, size)`。

`sys_load_elf` 只准地址空间的**属主** exec（线程 exec 会释放兄弟姐妹
正在跑的堆），并先把 `cmd` 拷进内核缓冲——旧镜像（包括 cmd 字符串）
马上要消失。随后 `proc_load_elf` 分四段：

```
① 校验（旧镜像还完好——这里失败无害）：
  shm_proc_map 映射段（零拷贝）；size 不得超出段；proc_elf_parse 检查
  ELF32/64 魔数、ET_EXEC、phnum ≤ 64、每个头偏移都在镜像内、
  entry < DL_WINDOW_BASE。段表 kmalloc 后从 shm 里拷出来——调用者
  还能写这个段，所以校验过的必须就是加载的。
② 不归点：重置 irq/信号/IPC 处理函数，换新 uuid，proc_free_heap()
  把每个堆页走 unmap_page_ref 释放（尊重 CoW 引用——fork 父亲的页
  活下来），释放 dlopen 窗口，释放继承的 fork 栈副本。
③ 逐段加载：proc_expand_mem() 把 break 推到 ALIGN_UP(vaddr + span)
  ——逐页 kalloc_page + 清零 + map_page_ref；再经内核别名拷入文件
  字节（bss 清零），可执行页 D-cache 清到 PoU，只读段重映射为
  AP_RW_R 并刷 TLB。
④ 收尾：malloc_base = heap_size（堆紧跟镜像之上），sp = 主栈顶，
  pc = lr = entry，tls_base = 0，全核 I-cache 失效，proc_cap_on_exec
  （uid ≤ 0 → 根能力集，用户镜像 → 空 cnode），proc_ready，
  解除 shm 映射。
```

`proc_expand_mem` 也是用户态 `malloc`（`SYS_MALLOC_EXPAND`）背后的同一
台引擎，它对不可能的请求**当面拒绝**（增量 > 剩余内存、break 越过
`DL_WINDOW_BASE`、或 DMA 范围在 4GB 以上时撞进去），而不是持着内核锁
把页分配器抽干。诞生之后内存继续按需生长：没碰过的堆/栈页经
`proc_fault_in_page` 缺页补入，堆内部完全空闲的页可用
`SYS_MALLOC_RELEASE` 归还（第 05 章 5.8 节）。

失败契约写得明白：`-1` 表示镜像在**拆旧之前**被拒——调用者原封不动，
exec 失败返回即可；`PROC_LOAD_ELF_FATAL` 表示旧镜像已经没了，
`sys_load_elf` 直接结束进程，绝不让它在已释放的页上继续跑。

### 诞生账本

一张表总结谁付什么钱（尺寸按 4KB 页）：

| 对象 | 分配器 | 尺寸 | 何时释放 |
|---|---|---|---|
| 任务表指针数组 | 启动时 `kmalloc` | `max_task_num × sizeof(proc_t*)` | 不释放（启动定长） |
| `proc_t` | `kmalloc` | 一个结构体 | 收尸（wait/1Hz 扫描） |
| `proc_space_t` | `kmalloc` | 一个结构体 | 收尸 |
| 根页表页段 | `kalloc_page_table`（ARM32：`kalloc_contig`） | 1 页（ARM32：28KB） | 收尸（`vm_root_free`） |
| ASID | 128-id 位图 | — | 收尸（`asid_free`） |
| 主用户栈 | `kalloc_page` ×32 | 128KB | 收尸 |
| 线程栈 | `kmalloc_vm` | 64 页 = 256KB | 线程退出；exec 丢掉 fork 副本 |
| 镜像 + 堆页 | 逐页 `kalloc_page`，`map_page_ref` | 按需 | exec 拆旧 / 退出 / CoW 分裂 |
| ELF 运输 | shm 段 | 文件大小 | exec 后调用者 `IPC_RMID` |

`proc_t` / `proc_space_t` 的释放其实是*延迟*的：收尸先把任务表槽位置
NULL，再把结构体经 `call_rcu()` 排队——内存至少再存活一个完整的 RCU
宽限期，握着旧指针的无锁读者绝不会解引用到被复用的内存
（[第 33 章](33-rcu.zh.md)）。

没有任何"以防万一"的预留：4096 任务上限的空闲系统只为指针数组和
真正活着的任务付钱——和内核堆、dma/shm 范围同一个按需哲学（第 05 章）。

## 7.10 动手练习

1. 启动系统运行 `ps`，对照 7.3 节的状态机解释每个进程的状态；
2. 运行两个 `sleep 10` 后台任务 + 一个 `graphbench` 之类的忙任务，
   观察它们"同时"运行——每秒 1024 次切换下毫无破绽；
3. 阅读 [schedule.c](../../kernel/kernel/src/schedule.c) 全文（只有 35 行），
   然后在 [proc.c](../../kernel/kernel/src/proc.c) 中定位 `proc_switch`，
   找到"保存现场 / 换页表 / 放回队列"三步。

## 7.11 本章小结

- 进程三要素 = 身份信息 + 内存空间 + 寄存器现场（`proc_t`）；
- 任务表是运行时定长的指针数组（唯一 `max_task_num` 配置项，256–4096）；
  每个任务的根页表与 ASID 按需分配、退出时释放，容量不用到就不花钱；
- 第一个进程由内核六步工序造出（load_init_proc），之后的进程都由已有进程繁殖；
- 状态机：READY → RUNNING → WAIT/ZOMBIE → 释放；
- 调度 = 从就绪队列取下一个进程；抢占由定时器中断触发；
- 上下文切换 = 保存旧 `ctx`、换页表、恢复新 `ctx`、`eret`；
- fork 用写时复制，exec 换掉整个内存空间，exit 先变僵尸；
- 一次诞生是一本按需分配的账（7.9 节）：内核结构体走 `kmalloc`，根页表走
  页表池，栈/堆页走 `kalloc_page`，线程栈走 `kmalloc_vm`——每一步
  都查 NULL、都可回滚，OOM 只会让 fork 失败，不会挂死系统；
- 微内核用"上下文劫持"把中断/IPC 请求注入目标进程执行；
- 每核 SVC 栈按真实核数运行时 kmalloc：AP 先共用静态 boot 栈，切完整页表后换栈。

下一章：用户程序如何敲开内核的大门——系统调用。
