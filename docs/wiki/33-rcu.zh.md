# 33. RCU-lite 与大内核锁

> 语言: [English](33-rcu.md) | **中文**

本章解释 EwokOS 内核里两个相关的设计决策：

1. **为什么微内核可以长期保留一把大内核锁（BKL）**——Linux 花了 15 年才拆掉
   自己的那把，而 EwokOS 为什么不用拆，以及这把锁仍然会在哪里咬人。
2. **EwokOS 从 Linux RCU（Read-Copy-Update）借鉴了什么**：一个小型
   "RCU-lite"，把进程结构的释放推迟到每个核都经过静止态（quiescent state）
   之后；以及一个*加速会合*（expedited rendezvous），终于解锁了 SMP 上的
   物理页压缩（compaction）。

全部内容对应真实源码：
[`kernel/kernel/src/rcu.c`](../../kernel/kernel/src/rcu.c)、
[`kernel/kernel/include/kernel/rcu.h`](../../kernel/kernel/include/kernel/rcu.h)，
以及文末列出的集成点。

## 33.1 为什么 EwokOS 保留 BKL

内核锁（[`system.c`](../../kernel/kernel/src/system.c) 的 `kernel_lock()`）
是一把全局 test-and-test-and-set 自旋锁（`mcore_lock`，带持有者跟踪用于诊断）。
每条系统调用慢路径和每个中断处理都拿它。Linux 在 2011 年移除了 BKL；
EwokOS 为什么留着？

**1. 临界区天然短。**
Linux 当年 BKL 的痛点是它罩住了 VFS、inode、页缓存、块层——一次持有可能是
几百微秒到毫秒级。EwokOS 把文件系统、网络、驱动全挪到用户态服务，内核里
剩下的只有：调度、IPC 转发、页表/shm 操作。这些是**微秒级**动作。同一把锁，
罩 5µs 和罩 5ms 是完全不同的东西。

**2. 内核里没有那些历史上最爱打架的共享结构。**
没有内核页缓存、没有 inode 哈希表、没有 dentry 缓存锁链。Linux BKL 真正
难拆的原因，是它和这些子系统纠缠在一起；微内核结构上就不存在这些对象。

**3. 内核态时间占比（f）本来就低。**
CPU 大部分时间在用户态跑应用和用户态服务。BKL 只在进内核时争用，而 IPC
频率远低于普通 Linux 的 syscall 频率。

**4. 目标负载不是多核 CPU 密集型。**
边缘推理、单路视频、音频、GUI——GPU 干重活，CPU 只做编排和同步。而 LLM
decode 是**带宽受限**，不是 CPU 受限，BKL 根本不在关键路径上。

**5. 低争用时一把锁的代价几乎为零。**
无竞争时一次 spinlock 加解锁是几十纳秒，比一次 syscall 本身便宜。所以
「一把锁」和「十把锁」的差别，在争用率低时测不出来。

### 量化一下：Amdahl 视角

设内核态占比为 f（这部分被 BKL 串行化），n 核加速上限：

\[S(n) = \frac{1}{f + \frac{1-f}{n}}\]

| 内核态占比 f | 4 核 | 8 核 | 16 核 | 理论上限 1/f |
| --- | --- | --- | --- | --- |
| 5% | 3.48× | 5.93× | 9.15× | 20× |
| 10% | 3.08× | 4.71× | 6.40× | 10× |
| 20% | 2.50× | 3.33× | 4.00× | 5× |

微内核把 f 压到 5% 量级，所以在 8 核上 BKL 只让你损失约 25% 的扩展性；
而 Linux 当年 f 常在 20–40%，8 核直接砍半。**这就是「同样一把锁，一个能用、
一个要拆 15 年」的全部原因。**

### 但它会在这些地方咬你（要主动去测）

1. **加核不加速**：固定负载，4→8 核测吞吐，若饱和就是 BKL；
2. **p99 延迟尖峰**：平均值好看，p999 可能是几十毫秒的持锁等待——BKL 的
   典型症状；
3. **高 syscall/IPC 频率的 CPU 密集负载**：GUI 合成、网络包处理、大量进程
   创建/退出、缺页风暴；
4. **GPU 提交路径**：如果 BKL 罩住了 kernel launch / 命令缓冲提交这类
   ioctl 风格操作，GPU 高频小提交时会直接卡成串行，这是最值得单独拆出来
   的地方。

### 建议的拆解顺序（只拆真正热的）

不要全面细粒度化，按 ROI 排：

1. **先量**：给 BKL 加持锁时长直方图，找出 top 3 长路径；
2. **把长路径移出去**：凡是可能阻塞的（等 GPU、等 DMA、等磁盘），一律不能
   在锁内；
3. **按对象分锁**：GPU 提交队列、shm 映射表、进程表各一把，其余保持 BKL；
4. **per-CPU 化**：调度器、统计计数这类天然可分区的东西最先受益。

**性能问题从来不是「锁不够细」，而是「共享面不够小」。**EwokOS 现在之所以
还行，正是因为结构上共享面本来就小——所以只要守住「锁内不做阻塞操作」这条
线，BKL 可以长期留着。下面的 RCU-lite 就是这个纲领的第一步：它缩小了锁必须
保护的范围，而*没有*引入新的锁序规则。

## 33.2 一段话说清 RCU

Linux RCU 让读者**不加任何锁**地解引用共享指针；写者发布新版本后，把旧版本
的释放推迟到每个 CPU 都经过一个*静止态*（QS）——即可以证明它不再持有旧版本
引用的点（上下文切换、返回用户态、进入 idle）。这段等待窗口就是*宽限期*
（grace period）。EwokOS 借鉴的正是这份契约，实现刻意保持小巧。

## 33.3 RCU-lite 核心

### 读侧纪律

EwokOS 里的 RCU 读侧临界段就是任何解引用已发布指针的内核路径，纪律与 svc
查询快路径完全一致：

- 中断关闭（每条 syscall/IRQ 入口都这么做）；
- 路径内绝不 park（不做任何阻塞等待）；
- 绝不写用户内存（一次缺页就会让读侧临界段离开内核）。

读侧没有锁。正在用户态执行、或正在自旋等内核锁的核，不持有任何内核引用——
它的下一个 QS 就能关闭此前开启的任何宽限期。

### 静止态上报点

| 点 | 位置 |
| --- | --- |
| 上下文切换 | [`proc.c`](../../kernel/kernel/src/proc.c) 的 `proc_switch_done:` |
| 内核 → 用户返回 | `svc_return_to_user()`——`svc_handler` 的全部四个出口 |
| IRQ 退出（非 idle 任务） | [`irq.c`](../../kernel/kernel/src/irq.c) `irq_handler` 尾部 |
| 进入 idle（`wfi`）前 | `irq_handler` 的 idle 分支 |
| 加速会合停靠门 | `rcu_expedite_gate()`（见 33.5） |

### 基于代号的宽限期

`call_rcu(head, func)` 给回调打上一个新的全局代号（`_rcu_gp`，在 RCU 链表锁
内自增）并入队。每个核在每个 QS 把当前代号 stamped 进
`_cpu_cores[cid].rcu_gp_seen`。`rcu_advance()`——由 1Hz 僵尸清扫
（`proc_zombie_funeral`）驱动——一旦**所有活跃核**都上报了 ≥ 该代号的 QS
（回绕安全的有符号比较），就释放对应的回调。落后的核（比如跑着用户态任务的
无 tick 从核）会被 IPI 踢一下，让它下一次进内核就上报。

两个值得知道的实现取舍：

- **用代号计数器，不用每核快照数组。**`MAX_CORE_NUM` 是 64；若每个
  `rcu_head_t` 里带快照数组，每个延迟释放对象都会膨胀。一个全局计数器加每核
  一个 `uint32_t`，让 `rcu_head_t` 在 32 位上只有 16 字节。
- **不用原子 read-modify-write 内建函数。**内核是 freestanding，不链接
  libgcc/libatomic 辅助函数。aarch64 无 LSE 时 `__atomic_add_fetch` 会落到
  库外调用 `__aarch64_ldadd4_acq_rel`，链接期不存在；所以代号自增搭乘已有的
  RCU 自旋锁，只用普通原子 load/store（`ldar`/`stlr` 一类）。ARMv5 板
  （lego.ev3）由 arch 后端在已有的 `__sync_synchronize` 兜底旁边提供
  `__atomic_load_4`/`__atomic_store_4`。

**UP 构建**：不存在别的核持有引用，`call_rcu()` 立即执行回调，会合机制是
空操作。

## 33.4 进程回收收编到宽限期

在 RCU-lite 之前，内核已经有手工的延迟回收：僵尸等 1Hz funeral、kev 孤儿
`proc_t` 等 `kev_pop`、pid 预留防止埋藏块存活期间 pid 被复用。RCU-lite 把
它们统一到一份契约下：

- **发布**：`proc_create()` 在*表外*构建完整 `proc_t`，完全初始化后才用
  release 存储发布（`rcu_assign_pointer(_task_table[index], proc)`）。
  失败路径绝不触碰槽位。
- **查找**：`proc_get()` / `proc_get_by_uuid()` 用 acquire load
  （`rcu_dereference`）读槽位。看到活指针的读者，必然看到发布前完成的
  全部初始化。
- **撤发布 + 延迟释放**：funeral 和两个 reaper 用 release 存储把槽位置
  NULL，然后 `proc_free_struct()` 经 `call_rcu()` 排队释放 `proc_t`；
  `proc_space_t` 走同一个宽限期。槽位变 NULL 之后，被指内存至少再存活一个
  完整宽限期——拿着旧指针的无锁读者永远不会解引用已释放内存。
- **kev 孤儿**：埋藏孤儿由 `kev_pop()` 经 `call_rcu()` 释放；回调同时清掉
  `_kev_pid_reserved[pid]`——只要还可能有旧读者握着埋藏的 `proc_t`，这个
  pid 就绝不会指向新任务。

**诚实的边界**：*深层*资源（页表、vm run、IPC 载荷）仍在 funeral 内、宽限期
之前释放。走这些深层结构依然只能在kernel lock / `proc_lock` 下进行——现有
所有 walker 都持有它们。宽限期保护的是无锁读者会触碰的浅层
`proc_t`/`proc_space_t` 外壳。

## 33.5 加速会合：解锁 SMP 页压缩

物理页压缩（`kalloc_contig_compact` →
[`page_move`](../../kernel/kernel/src/mm/mmu.c)）把 PTE 从一个物理页改指到
另一个，从而腾出连续段。它需要全系统静止：没有并发的 alloc/free，也没有对
被改指页面的陈旧 TLB 翻译。旧代码在 SMP 上直接拒绝
（`if(get_cpu_cores() > 1) return NULL;`）。

RCU-lite 增加了一个 **stop-machine-lite** 会合
（`rcu_expedite_begin()/end()`）：

1. 发起者（持有 BKL）置位会合标志、清空 ack 数组，向其他每个活跃核发 IPI。
2. 每个参与者到达安全停靠点——内核锁*之前*的 IRQ 入口、内核锁*之后*的
   内核→用户返回、或 idle 入口——上报 QS、刷*本地* TLB、ack，然后自旋等待
   会合关闭。
3. 发起者**在等 ack 期间放下 BKL**。这是关键一手：正在自旋等 BKL 的核进
   trap 时关了中断，拿不到锁就收不了 IPI。让它进锁、干完活、走到返回点停靠，
   是收到它 ack 的唯一办法。在所有核 ack、重新拿锁之前，谁也不碰页面。
4. 发起者执行压缩（每次 `page_move` 以本地 TLB 刷新收尾），然后关闭会合；
   参与者恢复前再刷一次 TLB，丢掉投机页表遍历可能缓存的任何陈旧翻译。

安全阀：

- **有界等待**：100ms 超时；失败即关闭会合，压缩退化为旧的「没有连续段」
  答案——绝不损坏数据。
- **拒绝嵌套**：会合进行中再次 `rcu_expedite_begin()` 立即返回 false。
- **`flush_tlb_local()` 是新的每 arch 原语**，契约严格：只刷本核，其他核
  停靠时也安全。
  - aarch64：常规 `tlbi`（硬件广播完成即可——停靠的核不需要软件应答）。
  - ARM v5/v6/v7：D-cache 清扫 + 本地 TLB 失效（这些核上页表发布需要清扫；
    不做 icache 维护）。
  - riscv：只做本地 `sfence.vma`——完整的 `flush_tlb()` 会发*同步 SBI 远端
    fence*，停靠的 hart 永远无法应答：立即死锁。
  - x86：只做本地失效——完整的 `flush_tlb()` 走 IPI shootdown，同样死锁。

## 33.6 刻意没做的事

最初的勘察还考虑过给读多写少的内核表（IRQ 处理表、capability 策略）做
发布-订阅 + 延迟释放。检查后发现两者都是**静态数组**
（`_interrupts[SYS_INT_MAX]`、`_cap_policy[32]`），没有动态分配——根本没有
需要延迟释放的东西，RCU 只会增加成本。33.4 的任务表发布才是真正的
发布-订阅应用。只要 BKL 还串行化所有写者，改造更多表没有收益；等某条实测
热路径离开 BKL 时再重新评估。

## 33.7 验证（QEMU virt，SMP 4）

在 `porting.qemu`（aarch64、16K 页、`-smp 4`、hvf）上：

- 4 核全部干净启动；登录、守护进程、GUI 会话正常。
- `dmatest 64` / `dmatest 128`：sys_dma 范围内分配连续 DMA 段，逐字写入
  图案并校验、释放后再分配——**PASS**。
- 碎片化探针（`dmafrag`）用带图案的 2MB 块竞技场（7.5GB）占满几乎全部
  RAM，隔块释放（只剩 2MB 空洞），再请求 64MB 连续段：内核日志累计出现
  13 次 `kalloc: contig run won by compaction (RCU rendezvous)`——加速
  路径真的跑起来了——同时另外几个核被 fork/exec/exit churn 敲打
  （80 轮与 120 轮两组，零失败）。完整留存输出的那一轮里，3 段 64MB
  由压缩赢得，搬移之后全部 1920 个保留竞技场块（3.8GB）逐字校验完好：
  **没有丢 store，没有改错 PTE**。
- 全会话 300 轮 fork/exit；任务数回到基线（无僵尸/孤儿泄漏）；会合零超时；
  无 panic、无 fault、无挂死。

## 33.8 源码地图

| 文件 | 角色 |
| --- | --- |
| [`kernel/kernel/include/kernel/rcu.h`](../../kernel/kernel/include/kernel/rcu.h) | 契约、`rcu_head_t`、acquire/release 助手、UP 空操作 |
| [`kernel/kernel/src/rcu.c`](../../kernel/kernel/src/rcu.c) | 代号宽限期、回调队列、QS 上报、加速会合 |
| [`kernel/kernel/src/proc.c`](../../kernel/kernel/src/proc.c) | 发布/查找、funeral + reaper 延迟释放、切换 QS、1Hz `rcu_advance` |
| [`kernel/kernel/src/kevqueue.c`](../../kernel/kernel/src/kevqueue.c) | 孤儿释放 + 回调中解除 pid 预留 |
| [`kernel/kernel/src/svc.c`](../../kernel/kernel/src/svc.c) | 每个出口的 `svc_return_to_user()` 门 + QS |
| [`kernel/kernel/src/irq.c`](../../kernel/kernel/src/irq.c) | IRQ 入口/出口门、idle QS |
| [`kernel/kernel/src/mm/kalloc.c`](../../kernel/kernel/src/mm/kalloc.c) | 压缩包在 `rcu_expedite_begin/end` 内 |
| [`kernel/kernel/src/mm/mmu.c`](../../kernel/kernel/src/mm/mmu.c) | 会合下的 `page_move`、`flush_tlb_local` |
| `kernel/platform/*/arch/*/system_arch.c` | 每 arch 的 `flush_tlb_local()` |

---

下一章：[术语表](99-glossary.zh.md)收录了本章用到的名词（QS、宽限期、BKL、
TLB shootdown）。