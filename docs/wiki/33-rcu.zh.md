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
保护的范围，而*没有*引入新的锁序规则。33.6/33.7 是「先量」这一步的实例：
内置持锁直方图找到了真正的长路径（压缩，而不是调度器），并把它圈进了界内。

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

1. 发起者（持有 BKL）递增会合**代号（generation）**、置位 active，向其他
   每个活跃核发 IPI。
2. 每个参与者到达安全停靠点——内核锁*之前*的 IRQ 入口、内核锁*之后*的
   内核→用户返回、或 idle 入口——上报 QS、刷*本地* TLB、按自己看到的代号
   ack，然后自旋等待会合关闭*或新代号开启*。
3. 发起者**在等 ack 期间放下 BKL**。这是关键一手：正在自旋等 BKL 的核进
   trap 时关了中断，拿不到锁就收不了 IPI。让它进锁、干完活、走到返回点停靠，
   是收到它 ack 的唯一办法。在所有核 ack、重新拿锁之前，谁也不碰页面。
4. 发起者执行压缩（每次 `page_move` 以本地 TLB 刷新收尾），然后关闭会合；
   参与者恢复前再刷一次 TLB，丢掉投机页表遍历可能缓存的任何陈旧翻译。

安全阀：

- **有界等待**：100ms 超时；失败即关闭会合，压缩退化为旧的「没有连续段」
  答案——绝不损坏数据。
- **拒绝嵌套**：会合进行中再次 `rcu_expedite_begin()` 立即返回 false。
- **代号戳 ack**：`ack[cid]` 记录的是该核 ack 的会合代号，不是裸 0/1 标志。
  背靠背的两个压缩量子之间，一个核可能还停在上一个停靠循环里，新会合就
  开了：旧 ack 不能被误认为对新会合的 ack，新会合也不能把该核永远困在旧
  停靠循环里。递增代号让所有旧 ack 立即失效（`begin` 等待
  `ack[c] == gen`）、让所有旧停靠者退出——无需清零 ack，也没有跨量子 ABA
  竞争。修复前这个竞争表现为分块压缩下偶发的会合超时。
- **`flush_tlb_local()` 是新的每 arch 原语**，契约严格：只刷本核，其他核
  停靠时也安全。
  - aarch64：常规 `tlbi`（硬件广播完成即可——停靠的核不需要软件应答）。
  - ARM v5/v6/v7：D-cache 清扫 + 本地 TLB 失效（这些核上页表发布需要清扫；
    不做 icache 维护）。
  - riscv：只做本地 `sfence.vma`——完整的 `flush_tlb()` 会发*同步 SBI 远端
    fence*，停靠的 hart 永远无法应答：立即死锁。
  - x86：只做本地失效——完整的 `flush_tlb()` 走 IPI shootdown，同样死锁。

## 33.6 BKL 观测：`SYS_KLOCK_STATS` 与 `klockstat`

上面拆解顺序的第 1 步（「先量」）现在内建了。
[`system.c`](../../kernel/kernel/src/system.c) 里的
`kernel_lock()`/`kernel_unlock()` 对每次拿锁记账：

- **acquires / contended**：总拿锁次数，以及实测等待 ≥1µs 的次数
  （计时器粒度的近似，仅作诊断）。
- **wait / hold 总量**：累计自旋等待与持锁时长（µs）。
- **最长持锁 + _site_**：最长单次持锁以及*是谁*拿的——svc 慢路径打上的
  系统调用号；中断与 abort 入口保持 `SYS_CALL_NUM` 哨兵值，报告为
  「IRQ/other」。标签会随刻意的 unlock/lock 对（会合等待、压缩量子让出）
  一起保存恢复，归因不会断。
- **直方图**：16 个 log2-µs 桶——桶 0 是 <1µs，桶 *b*（1..14）覆盖
  [2^(b-1), 2^b) µs，桶 15 是 ≥16384µs。

所有计数都在持锁期间更新，因此持锁取下的快照天然一致，无需原子操作。
`SYS_KLOCK_STATS` 把整个 `klock_stats_t`
（[`sysinfo.h`](../../kernel/kernel/include/sysinfo.h)）拷到用户态，可选
清零；libewoksys 封装为 `sys_klock_stats()`。guest 工具
[`klockstat`](../../system/basic/bin/test/klockstat.c) 打印报告：

```
klockstat          # 自启动（或上次 -r）以来的快照
klockstat -r       # 快照并清零
klockstat -w 10    # 清零、等 10 秒、取窗口快照
```

首批测量说了什么（QEMU virt SMP 4、16K 页）：空闲与 fork/exit churn 下
BKL 平均只持 **~2µs**——调度路径不是瓶颈。但 `dmafrag` + churn 窗口暴露出
**255ms** 的最长持锁，site 标签直接点名：`SYS_DMA_ALLOC`——是压缩扫描，
不是调度器。就这一个数字，让整个第 2 步改了方向。

## 33.7 分块压缩：给 BKL 持锁圈界

33.5 的会合让 SMP 压缩*可行*了，但整个扫描仍在一次持锁里跑完。在几乎占满
的竞技场上滑一个 npages 宽的窗口，是 O(range × npages) 的页检查加
`page_move` 拷贝——实测为 251ms 的 BKL 持锁，其他核全程自旋。

扫描现在是**可重启、按工作量计费**的
（[`kalloc.c`](../../kernel/kernel/src/mm/kalloc.c)）：

- 游标记住当前窗口；每量子预算按抽象工作量单位计费：窗口校验**每实际
  检查一页计 1 单位**（多数窗口在第一个不可移动页上就失败——按窗口平摊
  npages 会把扫描饿死），**每次 `page_move` 尝试计
  `COMPACT_MOVE_WORK`（512）单位**，失败的目的地抽取也算（它要遍历空闲
  链表）。只计搬移是不够的：在几乎占满的竞技场里，光是不设界的校验和
  失败抽取就跑了 251ms。
- 每量子预算 `COMPACT_SCAN_WORK`（32768）+ npages，保证新量子至少完整
  校验一个窗口，游标必然前进；实际每量子持锁约 3–8ms。
- 量子之间发起者关闭会合（`rcu_expedite_end()`）、**放下再重拿 BKL**，
  然后开下一个量子。页空闲链表有自己的关中断锁，每个窗口都在新会合下
  重新校验，所以间隙两侧不假设任何状态稳定。`COMPACT_MAX_QUANTA`（512）
  限制重试上限，防止别的核不断回填被搬空的洞；耗尽即退化为「没有段」。
- **`may_yield` 契约**：调用中途放下 BKL，只有当调用方*没有跨调用持有
  次级自旋锁*时才合法。`shm_phys_alloc()` 在 `_shm_spin` 之下调
  `mm_alloc_contig()`；在那里做量子让出会造成锁序反转——另一个核拿到
  BKL 后自旋等 `_shm_spin`，而锁的主人需要 BKL 才能干完活释放它。
  这曾被实测为活死锁（三个核等 BKL，一个持 BKL 的核自旋等 `_shm_spin`）。
  这类调用方传 `may_yield == 0`，走**单次有界扫描**：会合照旧停靠其他核
  （`page_move` 只刷本地 TLB），但工作量预算封顶为
  `COMPACT_SINGLE_SCAN_WORK`（16 × `COMPACT_SCAN_WORK`）外加 npages 次
  搬移的余量。BKL 中途放不下，这个预算*就是*持锁时长的上界：对散落着不可移动
  内核页的区间做无望扫描，曾一次走过 ~61K 个窗口、持锁 1.1s；上限把这类
  扫描截断在几个量子的量级，同时仍够完成一次整窗搬空。`dma_alloc()` 与
  `sys_alloc_phy_contig()` 只持 BKL，传 1。UP 构建始终走单次扫描。

实测效果（同一平台，dmafrag + 300 轮 churn）：压缩持锁从长尾里消失——
量子落在 4–8ms 桶里，全会话平均等待 55→44µs，churn 300/300 完成于
153.9s（基线 154.0s），dmafrag 依旧 **PASS**、1920 个保留块全部完好。
剩下的 93ms 最长持锁标记为 IRQ/other（中断路径上的批量回收，本次改动之前
就存在）；纯 churn 对照窗口最长只有 2.7ms。

## 33.8 让保留区间重新可压缩

分块给压缩尝试的*成本*圈了界，但没有让它在真正要紧的区间里*赢得下来*。
连续段的申领方有两个：每个 shm 段都是从 shm 区间动态领出的连续段
（由 `arch_relocate_dma_high()` 放在 RAM 顶端），`dma_alloc` 则从低位
`sys_dma` 窗口领段。碎片化探针（`shmfrag`）显示 shm 区间里的压缩总是失败，
原因是结构性的：

- 页空闲链表是 LIFO，启动时按地址升序挂入，所以分配头就是 **RAM 顶端——
  恰好是 shm 区间**。所有通用分配都先落在那里。
- 页表页**不可移动**：它们被父级 TABLE 描述符引用，而不是叶子 PTE，
  `page_move` 搬不走它们（`refs == 0`）。一页页表就能毒死覆盖它的每一个
  压缩窗口。接近占满 RAM 的负载下，分配头下行穿过 shm 区间，把页表
  插进每一个窗口——压缩永远赢不了。

两层修复：

1. **reserve 分区**（`kalloc_reserve_range()`）：`dma_init()` 与
   `shm_init()` 在启动填充*之前*注册各自区间，空闲链表直接按
   **[general | shm-reserve | dma-reserve]** 构建（启动追加时逐页就地
   路由；事后每次注册都全表重分区，在大内存机器上要耗费数秒启动延迟）。
   通用分配先消耗 general 段，其次 shm-reserve，最后 dma-reserve——只要
   还有 general RAM，不可移动的通用页就进不了这两个区间。顺序很重要：
   只把 shm 从 general 里摘出去，分配头会一路下压穿过 DMA 区间，
   改把*它*撒满页表（实测为 dmafrag
   回归）。释放路径把页路由回各自分段；`_dma_res_head` 标记 dma 后缀的
   起点。
2. **专用页表池**（`kalloc_pt_pool_init()`）：光有分区赢不了——general
   RAM 一旦吃紧，分配头先够到哪个 reserve，哪个就被页表撒满。页表池在
   启动时从 general 空闲链表头部切出 `max(128, pages/128)` 页（8GB virt
   平台上约 64MB），所有页表分配走 `kalloc_page_table()` /
   `kfree_page_table()`：aarch64/riscv/x86 的 `map_page` 各级表、x86
   `proc_pdpt`、单页根页表（`vm_root_alloc`，第 05 章 §5.8）。池页在占用
   位图里永久置忙，连续段扫描和压缩目的地永远看不到它们；每页一个归属
   位，释放时据此路由回池。池耗尽则回退 `kalloc_page()`——这对 riscv
   是必需的：它的弱符号 `arch_set_proc_vm` 每进程重建内核半区，任何固定
   大小的池都可能被抽干。ARM32 的页表走 1KB `kalloc1k`，不启用池。

两者就位后，页表页不再进入 shm/dma 区间：那里的窗口不再被散落的不可移动
页表毒死，空闲页和可移动用户叶子页都能搬空，区间重新可压缩（活着的
shm/DMA 段本身依旧按设计不可移动——覆盖它们的窗口照旧跳过）。

## 33.9 刻意没做的事

最初的勘察还考虑过给读多写少的内核表（IRQ 处理表、capability 策略）做
发布-订阅 + 延迟释放。检查后发现两者都是**静态数组**
（`_interrupts[SYS_INT_MAX]`、`_cap_policy[32]`），没有动态分配——根本没有
需要延迟释放的东西，RCU 只会增加成本。33.4 的任务表发布才是真正的
发布-订阅应用。只要 BKL 还串行化所有写者，改造更多表没有收益；等某条实测
热路径离开 BKL 时再重新评估。

## 33.10 验证（QEMU virt，SMP 4）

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
- 分块压缩复测（33.7），同一平台上 dmafrag + 300 轮 churn：dmafrag
  **PASS**（4 段 64MB 由压缩赢得，1920 个保留块逐字校验完好），churn
  300/300 完成于 153.9s。全会话 `klockstat` 前后对比：

  | 指标 | 分块前 | 分块后 |
  | --- | --- | --- |
  | 最长持锁 | 255508µs（`SYS_DMA_ALLOC`） | 93488µs（IRQ/other，既有长尾） |
  | 平均等待 | 55µs | 44µs |
  | 平均持锁 | 7µs | 5µs |
  | ≥16ms 持锁 | 以压缩为主 | 14 次（最长者标记 IRQ/other） |

  纯 churn 对照窗口（不跑 dmafrag）最长仅 2763µs，确认剩余长尾与压缩
  路径无关。
- reserve 分区 + 页表池复测（33.8），探针修正为**每 4 块释放 3 块**：
  libc 的 trunk 分配器只在堆以空闲为主（`free_bytes > used_bytes`）时才
  把内部页还给内核，旧的隔块释放（恰好 50%）根本到不了物理 RAM——之前
  那些 PASS 其实是直接空闲段领取，不是压缩。有了真实的 6MB 空洞后：
  `shmfrag` **PASS**（4 段 64MB shm 段在 `_shm_spin` 下由压缩赢得——
  `may_yield == 0` 有界单遍），`dmafrag` **PASS**（14–15 段 64MB），
  两者各 960 个保留块（1920MB）逐字校验完好。背靠背三轮 dmafrag +
  300 轮 churn：每轮 fails=0（~164s），内核日志 17 条
  `won by compaction`，会合零超时，无 panic/fault。每轮 `klockstat`
  最长持锁 185–384ms，标记为 `SYS_PROC_SHM_GET` / `SYS_DMA_ALLOC`——
  正是执行压缩的连续分配系统调用本身（shm 单遍按设计就是一次有界持锁，
  探针还要拆掉数 GB 的竞技场）；平均等待保持在 92–468µs。

## 33.11 源码地图

| 文件 | 角色 |
| --- | --- |
| [`kernel/kernel/include/kernel/rcu.h`](../../kernel/kernel/include/kernel/rcu.h) | 契约、`rcu_head_t`、acquire/release 助手、UP 空操作 |
| [`kernel/kernel/src/rcu.c`](../../kernel/kernel/src/rcu.c) | 代号宽限期、回调队列、QS 上报、代号戳加速会合 |
| [`kernel/kernel/src/proc.c`](../../kernel/kernel/src/proc.c) | 发布/查找、funeral + reaper 延迟释放、切换 QS、1Hz `rcu_advance` |
| [`kernel/kernel/src/kevqueue.c`](../../kernel/kernel/src/kevqueue.c) | 孤儿释放 + 回调中解除 pid 预留 |
| [`kernel/kernel/src/svc.c`](../../kernel/kernel/src/svc.c) | 每个出口的 `svc_return_to_user()` 门 + QS |
| [`kernel/kernel/src/irq.c`](../../kernel/kernel/src/irq.c) | IRQ 入口/出口门、idle QS |
| [`kernel/kernel/src/mm/kalloc.c`](../../kernel/kernel/src/mm/kalloc.c) | 会合量子中的压缩：可重启工作量计费扫描、BKL 让出、`may_yield`；reserve 分区 + 专用页表池 |
| [`kernel/kernel/src/mm/mmu.c`](../../kernel/kernel/src/mm/mmu.c) | 会合下的 `page_move`、`flush_tlb_local`、`mm_alloc_contig` |
| [`kernel/kernel/src/mm/shm.c`](../../kernel/kernel/src/mm/shm.c) / [`dma.c`](../../kernel/kernel/src/mm/dma.c) | `may_yield` 调用方：shm 持 `_shm_spin`（0）、DMA 只持 BKL（1）；reserve 区间注册 |
| `kernel/platform/{aarch64,riscv,x86}/arch/common/src/mmu_arch.c` | 页表分配/释放走 `kalloc_page_table()` / `kfree_page_table()` |
| [`kernel/kernel/src/system.c`](../../kernel/kernel/src/system.c) | 记账 BKL：计数、log2 直方图、持锁 site 标签 |
| [`kernel/kernel/include/sysinfo.h`](../../kernel/kernel/include/sysinfo.h) | `klock_stats_t` 快照布局 |
| [`system/basic/bin/test/klockstat.c`](../../system/basic/bin/test/klockstat.c) | guest 报告工具（`-r` 清零、`-w` 窗口） |
| `kernel/platform/*/arch/*/system_arch.c` | 每 arch 的 `flush_tlb_local()` |

---

下一章：[术语表](99-glossary.zh.md)收录了本章用到的名词（QS、宽限期、BKL、
TLB shootdown）。