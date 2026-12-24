# 35 内核 IPC 扩展：邮箱、受管内存、POSIX IPC 与调度器集成

> 语言：[English](35-kernel-ipc.md) | **中文**
>
> 目标：说明只包含内核修改的分支 `feature/kernel`——它把
> `gaokun3-desktop-v0.1.0` 中的内核侧 IPC 工作迁移到上游 `master`。
> 本章逐一说明每个新增或修改的内核文件的目的、作用、相互关系、
> 限制与不变量，记录编译与启动验证结果，并明确列出**没有迁移**的
> 用户态、驱动、测试等配套内容。
>
> 本章是 [09 IPC](09-ipc.zh.md) 的扩展，并依赖
> [21 能力系统](21-capability.zh.md)、
> [25 运行时动态加载](25-dlopen.zh.md) 与
> [33 RCU](33-rcu.zh.md)。术语汇总见
> [术语表](99-glossary.zh.md)。

下文所有引用都指向当前分支中的真实文件：

| 区域 | 文件 |
|---|---|
| 新内核系统调用 ABI | [`ipc_msg.h`](../../kernel/kernel/include/ipc_msg.h)、[`posix_ipc.h`](../../kernel/kernel/include/posix_ipc.h)、[`syscalls.h`](../../kernel/kernel/include/syscalls.h) |
| 邮箱与调度辅助头文件 | [`mailbox.h`](../../kernel/kernel/include/kernel/mailbox.h)、[`mailbox_age.h`](../../kernel/kernel/include/kernel/mailbox_age.h)、[`mailbox_budget.h`](../../kernel/kernel/include/kernel/mailbox_budget.h)、[`mailbox_region.h`](../../kernel/kernel/include/kernel/mailbox_region.h)、[`kernel/posix_ipc.h`](../../kernel/kernel/include/kernel/posix_ipc.h) |
| 核心进程/IPC 头文件 | [`kernel/ipc.h`](../../kernel/kernel/include/kernel/ipc.h)、[`kernel/proc.h`](../../kernel/kernel/include/kernel/proc.h)、[`kernel/irq.h`](../../kernel/kernel/include/kernel/irq.h)、[`kernel/system.h`](../../kernel/kernel/include/kernel/system.h)、[`mm/ipc_buffer.h`](../../kernel/kernel/include/mm/ipc_buffer.h) |
| 新增内核实现 | [`mailbox.c`](../../kernel/kernel/src/mailbox.c)、[`posix_ipc.c`](../../kernel/kernel/src/posix_ipc.c)、[`ipc_buffer.c`](../../kernel/kernel/src/mm/ipc_buffer.c) |
| 修改的内核实现 | [`ipc.c`](../../kernel/kernel/src/ipc.c)、[`proc.c`](../../kernel/kernel/src/proc.c)、[`svc.c`](../../kernel/kernel/src/svc.c)、[`irq.c`](../../kernel/kernel/src/irq.c)、[`system.c`](../../kernel/kernel/src/system.c)、[`mmu.c`](../../kernel/kernel/src/mm/mmu.c) |
| 构建集成 | [`kernel/platform/aarch64/make.rule`](../../kernel/platform/aarch64/make.rule)（以及 arm/riscv/x86）、[`system/platform/make.inc`](../../system/platform/make.inc) |
| QEMU virt 内核 BSP | [`porting.qemu/kernel/bsp/irq.c`](../../porting.qemu/kernel/bsp/irq.c)、[`porting.qemu/kernel/bsp/timer.c`](../../porting.qemu/kernel/bsp/timer.c) |
| 背景章节 | [09 IPC](09-ipc.zh.md)、[21 能力系统](21-capability.zh.md)、[25 运行时动态加载](25-dlopen.zh.md)、[33 RCU](33-rcu.zh.md) |

---

## 35.1 范围与迁移摘要

`feature/kernel` 直接基于上游 `master`（`6ef14ff4c`），只包含两个提交：

```text
f0b58c295 qemu: enable virt local timer hooks for idle IPC scheduling
a6ca96bef kernel: migrate IPC mailbox, memory objects and POSIX IPC from v0.1.0
```

第一个提交包含 **27 个文件，新增 4522 行、删除 204 行**：其中 26 个在
`kernel/` 下，另外 1 个是 `system/platform/make.inc` 中两行内核头文件
导出配置。第二个提交包含 **2 个文件，新增 30 行**，位于 QEMU virt 的
内核 BSP 中。

迁移后的文件与 `gaokun3-desktop-v0.1.0` 对应文件逐字节一致：

```sh
git diff gaokun3-desktop-v0.1.0..feature/kernel -- \
  kernel porting.qemu/kernel/bsp system/platform/make.inc
# 输出为空
```

原始分支在 2026-12-16 到 2026-12-22 之间有约 40 个非合并提交触及内核，
构成一套完整的 IPC 架构演进（原始分支文档把它划分为 15 个阶段），
涵盖内核对象、AArch64 快路径、调度器集成和诊断。本分支把内核侧压缩为
两个可审查的提交，同时保持最终代码完全一致。

### 本分支包含什么

| 层 | 包含内容 | 目的 |
|---|---|---|
| 内核 ABI 头文件 | `ipc_msg.h`、`posix_ipc.h`、`syscalls.h`、`kernel/*.h`、`mm/ipc_buffer.h` | 稳定通信 ABI 与内部原型 |
| 内核实现 | `mailbox.c`、`ipc_buffer.c`、`posix_ipc.c` | 邮箱/数据包/能力、受管内存、POSIX IPC 后端 |
| 内核集成 | `ipc.c`、`proc.c`、`svc.c`、`irq.c`、`system.c`、`mm/mmu.c` | 调度、锁、系统调用分发、IRQ/系统调用统计、虚拟窗口隔离 |
| 构建集成 | `kernel/platform/*/make.rule`、`system/platform/make.inc` | 编译链接新对象并导出头文件 |
| QEMU virt BSP 钩子 | `porting.qemu/kernel/bsp/{irq,timer}.c` | 本地定时器支持与空闲定时器退避 |

### 本分支故意不包含什么

这是一个**纯 kernel 分支**。`gaokun3-desktop-v0.1.0` 中配套的 libc 封装、
设备路由层、驱动、用户态测试、基准和文档扩展都没有迁移，详见 35.9 节。
因此本分支可以直接和未修改的上游用户态一起编译启动，而新的内核 ABI
留给后续的配套集成 PR 使用。

---

## 35.2 为什么内核需要这些修改

[第 09 章](09-ipc.zh.md)描述的现有 IPC 模型围绕 `proto_t` 字节流和
服务端固定任务槽构建。它对经典 RPC 服务很有效，但
`gaokun3-desktop-v0.1.0` 中的桌面/NSH/txiki 工作负载暴露了若干限制：

1. **没有显式的有界邮箱。** 服务无法发布一个有容量上限、带票据回复、
   绝对截止时间、取消能力和每线程多笔独立在途请求的命名队列。
2. **没有明确的内存所有权。** 大负载不得不复制或依赖共享内存约定。
   内核没有一种既能 map/unmap、按只读或读写借用、在地址空间之间转移
   所有权，又能长期注册零拷贝使用的内存对象。
3. **没有内核级 POSIX IPC 后端。** 消息队列、本地流/数据报套接字和
   AIO 事件源依赖用户态或 `netd`，缺少一个小而可审计的内核实现。
4. **全局锁和唤醒开销。** 繁忙 IPC 路径串行在全局内核锁上，唤醒逐个
   发送，跨核邮箱唤醒也没有批处理和自适应核放置。
5. **AArch64 没有同步快路径。** 即使服务线程已经在等待，每次标量往返
   仍要经历排队、唤醒/上下文切换记录和重复进入内核。
6. **没有 IPC 调度策略。** 同步请求无法把优先级或 CPU 时间借给服务
   线程，也缺少跨线程的进程运行核数限制。
7. **可观测性不足。** 系统调用计数使用一个全局自旋锁；缺少每核延迟
   直方图、分段追踪和 IPC 传输对象审计。
8. **共享虚拟窗口冲突。** 受管 IPC 缓冲区和 `dlopen` 匿名映射共用
   `DL_WINDOW`；如果不协调，`sys_mem_map`/`unmap` 或 `dl_window`
   分配可能与活着的 IPC 缓冲区重叠。
9. **若干正确性/性能缺陷。** 包括 `IRQ_TIMER0` 重复调度、定时器
   requeue 偷走邮箱收件节点、未页对齐 COW 段的首字节验证问题，以及
   副核空闲时仍频繁触发定时器中断。

迁移的内核工作解决这些问题，同时保持原有 `proto_t` IPC ABI 不变。

---

## 35.3 新系统调用 ABI 与构建集成

### 35.3.1 `SYS_IPC_MSG`

[`syscalls.h`](../../kernel/kernel/include/syscalls.h) 把保留槽位
`SYS_RESERVED1` 重命名为 `SYS_IPC_MSG`：

```c
SYS_IPC_MSG, /* previously SYS_RESERVED1, preserves SYS_CALL_NUM */
```

编号值和 `SYS_CALL_NUM` 都不变，因此既有用户态代码和系统调用计数器
保持 ABI 兼容。

[`svc.c`](../../kernel/kernel/src/svc.c) 把它分发到
`mailbox_syscall(ctx, arg0, arg1, arg2)`，其中：

- `arg0` 是 `EWOK_MB_*` 操作码；
- `arg1` 是端点/连接/缓冲区句柄或 core/index 参数；
- `arg2` 是用户指针或标量参数；
- 返回值写入 `x0`（其他架构为 `a0`）。

[`ipc_msg.h`](../../kernel/kernel/include/ipc_msg.h) 中的操作族如下：

| 族 | 操作 |
|---|---|
| 端点/连接 | `CREATE`、`CREATE_EX`、`PUBLISH`、`CONNECT`、`RESOLVE`、`DISCONNECT`、`CLOSE`、`ADVERTISE`、`SERVER_BIND`、`FOLLOW`、`ADAPT` |
| 消息/调用 | `SEND`、`TRY_SEND`、`CALL`、`CALL_UNTIL`、`ASYNC`、`WAIT`、`WAIT_UNTIL`、`TRY_WAIT`、`CANCEL`、`CANCEL_PENDING`、`REPLY`、`REPLY_RECEIVE`、`RECEIVE`、`TRY_RECEIVE` |
| 数据包/服务 | `PACKET`、`PACKET_RECV`、`PACKET_REPLY`、`PACKET_WAIT`、`PACKET_REPLY_RECV` |
| 内存所有权 | `LEND`、`LEND_ASYNC`、`MOVE`、`MOVE_ASYNC`、`GRANT`、`GRANT_ASYNC` |
| 缓冲区/区域/DMA | `BUFFER_ALLOC`、`BUFFER_ALLOC_DMA`、`BUFFER_MAP`、`BUFFER_UNMAP`、`BUFFER_FREE`、`BUFFER_INFO`、`BUFFER_PIN`、`BUFFER_UNPIN`、`REGION_REGISTER`、`REGION_UNREGISTER`、`REGION_SUBMIT`、`REGION_CALL`、`REGION_STATS`、`DMA_BEGIN`、`DMA_END`、`DMA_STATS` |
| 等待/事件 | `WAIT_ANY`、`WATCH`、`SLEEP`、`EPOCH`、`POSIX`（私有 POSIX IPC 后端，例如 `PX_PULSE`） |
| 快路径/诊断 | `REG_CALL`、`REG_RECV`、`REG_REPLY`、`REG_REPLY_RECV`、`REG_DONATE`、`FAST_STATS`、`SCHED_STATS`、`CORE_STATS`、`SHARD_STATS`、`STATS`、`BUDGET`、`PERIODIC` |

### 35.3.2 消息与事务 ABI

[`ipc_msg.h`](../../kernel/kernel/include/ipc_msg.h) 定义共享通信结构，
重点包括：

```c
typedef struct {
    uint32_t type, opcode;
    ewokos_addr_t args[4];
} ipc_message_t;

typedef struct {
    ipc_message_t msg;
    ipc_reply_t reply; /* zero for one-way messages */
    int32_t sender_pid;
    uint32_t sender_uuid;
} ipc_envelope_t;
```

- 消息类型有 `SCALAR`、`CALL`、`BORROW`、`BORROW_MUT`、`MOVE`、
  `CAP` 和 `INLINE`。
- 回复使用一次性 `ipc_reply_t` 令牌；调用方用 `ipc_ticket_t` 收取结果。
- 常见错误码为负值，例如 `AGAIN`、`TIMEOUT`、`DELIVERED`、`BUSY`、
  `DENIED`、`CLOSED`、`LIMIT`、`SELF`、`INVALID`、`NOMEM`。
- 扩展提交使用 `ipc_submit_t`（信封 + 绝对 deadline）；等待使用
  `ipc_msg_result_t`/`ipc_timed_wait_t`。
- `ipc_packet_t` 包含操作码、最多 512 字节内联数据（`IPC_INLINE_MAX`）、
  可选内存句柄与权限、结果和 deadline。
- `ipc_waitset_t` 最多 16 个票据/端点来源；`ipc_watch_t` 最多 1024 个
  `PX_*` 类型事件键。
- `ipc_buffer_t`、`ipc_region_t`、`ipc_region_request_t`、
  `ipc_dma_pin_t` 描述受管内存、注册区域和 DMA 固定凭据。

### 35.3.3 私有 POSIX IPC ABI

[`posix_ipc.h`](../../kernel/kernel/include/posix_ipc.h) 定义 libc POSIX
层（本分支未迁移）使用的内核私有请求格式：

- `px_req_t` 是定长请求/响应记录。
- 名称最多 108 字节（含开头 `/`）。
- 队列参数 `PX_MAXMSG = 64`、`PX_MSGSIZE = 8192`、优先级 `0..32767`。
- 流缓冲区初始 16 KiB（`PX_STREAM_BYTES`），可增长到 64 KiB
  （`PX_RING_MAX`）。
- 传输模式有 `PX_COPY`、`PX_SHARED`、`PX_RING`。
- 错误码是私有 `PX_*` 值（101 起），与 libc errno 编号解耦，便于翻译。

### 35.3.4 构建与头文件导出

- [`system/platform/make.inc`](../../system/platform/make.inc) 把
  `kernel/kernel/include/posix_ipc.h` 和 `ipc_msg.h` 加入 `KERNEL_H`，
  使 `make kernel_heads` 把它们复制到构建 include 目录。
- 四个平台的 `make.rule` 添加：
  - `mm/ipc_buffer.o` 到内存对象；
  - `posix_ipc.o` 和 `mailbox.o` 到核心对象。

因此所有支持架构的正常内核构建都会链接新子系统。新对象使用
`#ifdef __aarch64__` 与 `#ifdef KERNEL_SMP` 保护架构相关快路径，
arm/riscv/x86 以及单核构建保留可移植回退行为。

---

## 35.4 邮箱、票据与数据包——`mailbox.c`

[`mailbox.c`](../../kernel/kernel/src/mailbox.c) 是最大的新增文件
（1952 行），实现有界、基于句柄的消息系统，支持可选同步调用、异步票据、
截止时间、取消、能力、数据包服务、等待集合与诊断。

### 35.4.1 对象模型与生命周期

```text
proc_space_t
  ├── endpoint (owned, has queue[] of ipc_envelope_t)
  │     ├── readers[core] queue of waiter_t
  │     ├── writers queue of waiter_t
  │     └── features / name / adaptive hints
  └── connection (owned, references one endpoint)

tickets[core] shards
  └── call_t (ticket)
        ├── caller proc_t, receiver proc_t, endpoint
        ├── status/value, deadline, waiting/cancel flags
        ├── optional loan/buffer object
        ├── optional ipc_packet_t
        └── grant snapshot (capability)
```

句柄为正值、全局唯一、本次启动内不复用。低位选择 cache line 隔离的
分片，其余位选择桶。这样快路径可以在共享准入（pin）下查找对象，
无需全局锁。

主要限制：

| 资源 | 限制 |
|---|---|
| 全系统端点 | 64 |
| 每地址空间端点 | 8 |
| 每地址空间连接 | 64 |
| 端点队列容量 | 1–64 个信封 |
| 名称长度 | 31 字节 + NUL |
| 每任务在途票据 | 16 |
| 全系统在途调用 | 512 |
| WaitSet 来源 | 16 |
| Watch 键 | 1024 |
| 每核对象缓存 | 8 个调用、8 个等待者、8 个数据包 |

### 35.4.2 发送、接收与同步调用

`send_message()` 实现：

- `SEND` / `TRY_SEND`：单向标量消息；队列满时 `TRY_SEND` 返回
  `IPC_MSG_AGAIN`，不阻塞。
- `CALL` / `CALL_UNTIL` / `ASYNC`：分配票据，把信封追加到端点 FIFO，
  把票据返回调用方；`CALL`/`CALL_UNTIL` 在队列满时可以阻塞等待入队。
- `LEND`、`LEND_ASYNC`、`MOVE`、`MOVE_ASYNC`、`GRANT`、`GRANT_ASYNC`：
  携带内存所有权或能力快照的扩展消息。
- `PACKET` / `REGION_SUBMIT` / `REGION_CALL`：数据包服务消息。

`receive()` 实现：

- `RECEIVE` / `TRY_RECEIVE`：取出队首信封，填写调用方的
  `ipc_envelope_t`。
- 对调用消息，内核验证回复票据，交付待处理的借用/转移/能力，把调用
  挂到接收方以做预算/优先级记账，然后出队。
- 队列为空时登记每核读者等待者并返回 `IPC_MSG_AGAIN`，由系统调用
  封装阻塞调用方。

`collect()` 实现 `WAIT`、`WAIT_UNTIL`、`TRY_WAIT`、`CANCEL`：

- 校验票据属于调用任务。
- 调用进入终态后复制结果并销毁票据。
- `CANCEL` 的返回值语义明确：
  - `0`：交付前已从 FIFO 移除，其他消息顺序不变；
  - `IPC_MSG_DELIVERED`：已交付给接收者；内核放弃回复，但业务副作用
    仍可能发生；
  - `IPC_MSG_BUSY`：回复已提交，调用方仍须取回；
  - `IPC_MSG_TIMEOUT`：事务已超时，本次调用消费超时结果；
  - `IPC_MSG_CLOSED` / `IPC_MSG_DENIED`：票据无效或属于其他任务。
- 绝对截止时间是内核启动后的微秒数，0 表示无限。`mailbox_tick()` 在
  最近 deadline 到期时扫描票据和等待者列表，以 `IPC_MSG_TIMEOUT`
  调用 `finish()`，并唤醒等待者。

`reply()` / `reply_receive()` 实现服务回复：

- 只有接收了该调用的任务（`t->receiver == p`）能用一次性令牌回复。
- `REPLY_RECEIVE` 先尝试接收下一条消息（或登记等待），再提交回复，
  把请求/响应循环减少一次系统调用。若接收在提交前失败，原回复令牌
  仍然有效。

### 35.4.3 数据包端点、等待集合与事件

`service()` 与数据包路径实现版本化服务：

- `ADVERTISE` 把进程端点绑定到当前进程，设置 `features` 和 `pid`；
  每个地址空间最多发布一个服务端点。
- `RESOLVE` 按 pid 查找，检查能力授权（私有服务或旧服务启用
  `IPC_CAP_CHECK` 时需要 `CAP_X`），返回连接 id、服务实例 UUID 和
  feature 位。
- `PACKET` 发送 `ipc_packet_t`：最多 512 字节内联；可选已注册区域
  （`IPC_SERVICE_REGION`）或临时借用。
- `PACKET_RECV` / `PACKET_REPLY` / `PACKET_WAIT` /
  `PACKET_REPLY_RECV` 管理接收侧；`PACKET_REPLY_RECV` 复用同一缓冲区，
  并在下一次接收前清除旧回复令牌。
- 带借用的数据包使用**协作取消**：交付后 `CANCEL` 设置
  `cancel_requested` 并返回 `BUSY`；接收方查询 `CANCEL_PENDING` 并在
  安全点回复。已交付视图保留到回复或接收方退出。

事件等待：

- `mailbox_event(type, id, events, scope)` 递增全局 epoch 并唤醒匹配
  等待者。没有键的等待者接收其 scope 内所有事件；带键等待者匹配
  type/id 以及 `events & (key.events | HUP | ERROR | 16)`。
- `waiter_t` 内联存储键；`WAIT_ANY` 把票据/端点条目转换成键并调用
  `subscribe()`；`WATCH` 接受最多 1024 个 `px_key_t`，并将 POSIX
  对象句柄转换成稳定 serial。
- `SLEEP` 记录只有 deadline 的等待者并检查 epoch；`EPOCH` 让用户态
  实现“先检查再睡眠”的防丢失唤醒模式。

### 35.4.4 内存所有权与能力消息

`mailbox.c` 负责编排交付，实际页面处理委托给 `ipc_buffer.c`：

- `LEND` / `LEND_ASYNC`：`ipc_loan_begin()` 验证发送方恰好一个有效
  映射以及请求权限，撤销所有者映射，并把对象挂到调用的 `loan` 字段。
- 接收时 `ipc_loan_deliver()` 建立接收方视图。
- 回复/取消/超时/关闭/退出时，`finish()` 调用 `ipc_loan_end()` 撤销
  接收方视图并恢复所有者映射。
- `MOVE`：`ipc_move_deliver()` 检查接收方配额和虚拟地址空间，在接收方
  建立映射，分配新句柄，并在交付点把对象从发送方列表转入接收方列表。
- `GRANT`：`prepare_grant()` 从发送方 CNode 快照一个衰减后的能力
  （需要 `CAP_GRANT`，禁止 `CAP_ROOT`，权限必须是源权限的非空子集）；
  `deliver_grant()` 把它插入接收方 CNode，并在消息参数中返回槽位、
  类型和权限。

排队的数据包和调用持有借用引用；`drop_call()`、`close_endpoint()` 和
`mailbox_cleanup()` 按正确顺序清理全部资源。

### 35.4.5 AArch64 寄存器会合与分片快路径

在 `__aarch64__` 且 `KERNEL_SMP` 时，`mailbox.c` 支持 `REG_*` 操作：

| 操作 | 寄存器 / 含义 |
|---|---|
| `REG_CALL` | `x0=SYS_IPC_MSG`、`x1=REG_CALL`、`x2=连接`、`x3=opcode`、`x4..x7=参数`；返回 `AGAIN` 时 `x1` 为票据 |
| `REG_RECV` / `REG_REPLY_RECV` | `x2=端点`、`x3=信封指针`；直接交付时 `x0=1`，`x1=票据`，`x2..x8` 为发送方 pid/uuid/opcode/参数；普通出队时 `x0=0`，数据在信封中 |
| `REG_REPLY` | `x2=票据`、`x3=结果`；直接回复时调用者恢复后 `x0=0`、`x1=结果` |
| `REG_DONATE` | 标记该 `REG_CALL` 使用执行预算 |

快路径顺序：

1. `kernel_try_pin(core)` 把当前 CPU 登记为读者并验证全局锁未被持有
   （见 35.7）。
2. 在 pin 保护下查找连接/端点。
3. 获取每端点会合锁，再获取 `proc_lock`。
4. 验证任务状态、票据、配额和接收方条件。
5. 提交直接交接/回复，或回退到普通 FIFO 路径。

直接交接（`handoff_call()`）只在端点队列为空、接收线程已经阻塞在
寄存器接收帧且调度/优先级条件允许时使用；否则按 FIFO 入队，保持顺序。
`commit_reply()` 实现对称的直接回复路径，包括通过邮箱收件队列进行
跨核交付。

### 35.4.6 清理与故障隔离

`mailbox_cleanup(task, whole_space)` 在任务退出、进程退出和 exec 时执行：

- 遗忘任务等待者；
- 遍历每个票据分片：
  - 任务/空间发起、尚未交付的调用被清理或取消；若数据包借用已经交付
    给存活接收方，则把票据从调用方分离，接收方视图保留到其回复或退出；
  - 由死亡接收方持有的调用被丢弃；
- 重置每任务预算状态；
- 当 `whole_space` 为真时，调用 `px_cleanup()`，断开该空间所有连接并
  关闭其所有端点。

`mailbox_syscall()` 对注入的中断/信号/旧式服务回调上下文返回
`IPC_MSG_BUSY`；`finish()` 通过 `remove_queued()` 保证排队调用只被移除
一次且不破坏 FIFO 顺序。

### 35.4.7 诊断统计

`mailbox.c` 维护：

- `ipc_fast_stats_t`：尝试、直接/远程匹配、寄存器回复、合并操作、
  调用/数据包命中、负载字节、匹配/服务/回复 tick 和频率；
- `ipc_sched_stats_t`：直接/远程返回、优先级提升、捐赠、耗尽、计费
  微秒、绑定/跟随以及当前优先级/额度；
- `ipc_core_stats_t`：每核 posted/kick/合并/排空/峰值、本地/远程匹配、
  缓存命中/未命中、迁移/补充、pending 队列，以及 8 个阶段直方图
  （`lock`、`match`、请求唤醒/运行、`service`、回复唤醒/运行），每阶段
  17 个桶；
- `ipc_shard_stats_t`：每核快路径 `calls`、`replies`、`fallback`。

通过 `FAST_STATS`、`SCHED_STATS`、`CORE_STATS`、`SHARD_STATS` 和
`STATS` 读取。本纯内核分支没有迁移用户态 `ipcstat` 工具，但结构体属于
内核 ABI。

---

## 35.5 受管 IPC 内存——`ipc_buffer.c` 与虚拟窗口协调

### 35.5.1 对象模型与配额

[`ipc_buffer.c`](../../kernel/kernel/src/mm/ipc_buffer.c) 实现
`struct ipc_mem_object`，即由 `proc_space_t` 拥有的按页后备内存对象：

```text
proc_space_t
  ├── ipc_buffers  (owned objects)
  └── ipc_borrows  (temporary peer views of objects owned by other spaces)

object_t:
  handle, size, pages, rights, map_refs, base
  owner, peer, peer_base, next_borrow
  generation/conn/region_* (registered region state)
  dma_base, pin/device_* (DMA lease state)
  backing[] (array of kalloc page pointers)
```

每地址空间配额：

| 限制 | 值 |
|---|---|
| 对象大小 | 最大 16 MiB（`IPC_BUFFER_MAX_SIZE`） |
| 每空间对象数 | 64（`IPC_BUFFER_MAX_COUNT`） |
| 每空间总字节 | 64 MiB（`IPC_BUFFER_MAX_BYTES`） |
| 每空间注册区域 | 16 |
| 每空间注册字节 | 16 MiB |
| 全局 DMA 持有 | 64 |
| 全局 DMA 字节 | 16 MiB |
| 共享传输页池 | 512 KiB |

每页分配时清零，从页池复用时再次清零。分配时最后页超过 `size` 的
尾部也清零，避免泄漏给之后的合作方视图。

### 35.5.2 分配、映射与虚拟窗口隔离

`BUFFER_ALLOC` / `BUFFER_ALLOC_DMA`：

- 校验大小和配额，用 `dl_window_find()` 查找空闲虚拟范围，分配普通页
  或连续 DMA 页，清零，建立读写映射，并分配新句柄。

`BUFFER_MAP` / `BUFFER_UNMAP` / `BUFFER_FREE` / `BUFFER_INFO`：

- `attach()` 支持 `IPC_BUFFER_READ` 或 `IPC_BUFFER_RW`；已有映射时用
  不同权限再次映射返回 `BUSY`；相同权限递增 `map_refs`。
- `revoke()` 解除映射，用 `flush_tlb_range()` 刷新 TLB，并清除
  `rights`/`map_refs`，但保留物理页和虚拟地址预留。
- `BUFFER_FREE` 在 `map_refs > 1` 时拒绝；最终销毁时释放普通页或 DMA
  内存。

虚拟窗口协调：

- [`mmu.c`](../../kernel/kernel/src/mm/mmu.c) 让 `dl_window_alloc()`
  使用新的 `dl_window_find()`；查找同时跳过已用 `dlopen` 槽位和
  `ipc_buffer_overlaps()` 覆盖的范围。
- `dl_window_protect()` 和 `dl_window_free()` 也拒绝与 IPC 缓冲区/借用
  重叠的范围。
- [`svc.c`](../../kernel/kernel/src/svc.c) 的 `SYS_MEM_MAP` /
  `SYS_MEM_UNMAP` 拒绝与 IPC 预留重叠的地址范围。
- `ipc_buffer_overlaps()` 同时检查 `space->ipc_buffers` 和
  `space->ipc_borrows`，包括 unmap 与 remap 之间完整的 64 KiB 对齐预留。

这防止旧的 `dlopen`/`mmap` 路径破坏受管 IPC 缓冲区，同时共用同一个
虚拟地址窗口。

### 35.5.3 借用（Loan）与所有权转移

借用流程：

1. `ipc_loan_begin()` 校验发送方句柄、权限、恰好一个映射引用，以及用户
   请求缓冲区不与所借对象重叠。
2. 撤销所有者视图（`unmap_view()`），但保留虚拟地址预留和页表以便恢复。
3. 接收时 `ipc_loan_deliver()` 把对象映射到接收方地址空间，建立只读或
   读写视图（`map_peer()`），并受接收方借用配额限制。
4. `ipc_loan_end()` 撤销接收方视图，刷新 TLB，恢复所有者原权限/映射，
   清除 `owner`。

变体：

- **注册区域借用**（`generation != 0`）：首次交付时建立区域映射，之后
  复用（`region_maps`/`region_reuses`）；`inflight` 跟踪在途请求；
  断开连接时，只有 `inflight` 归零才真正撤销。
- **Move**（`ipc_move_deliver()`）：检查接收方配额和虚拟空间，在接收方
  建立读写映射，把对象在空间列表之间移动，分配新句柄，并把旧 loan
  指针置空。提交前失败则保留发送方一切状态。
- **共享页**（`ipc_shared_new/free/map/unmap/detach/adopt/io`）：POSIX
  队列/环的后备页从发送方空间分离、尾部清零、由接收方接管，通过永久
  内核别名拷贝进出，不必反复失效 TLB。

### 35.5.4 注册区域

`REGION_REGISTER`：

- 校验句柄、权限、对齐（若提供 offset/length，则需页对齐且 length
  非零），以及缓冲区未被注册或不拥有多映射；
- 递增全局 `generation`，将对象绑定到连接和所有者空间，记录
  `region_first`/`region_size`，返回 `{handle, generation}`；
- 每空间最多 16 个区域 / 16 MiB，`generation` 不回绕。

`send_message()` 对 `REGION_SUBMIT`/`REGION_CALL` 调用
`ipc_region_begin()`：校验连接、代际、权限、offset/length 和 `inflight`
计数，然后记录 `*loan = o`，直到交付时才映射。
`ipc_region_revoke()` 把连接对应的区域标记为 closing；
`ipc_region_matches()` 让连接清理取消匹配的排队调用。

这支持长期零拷贝文件/设备路径（例如原分支的 `sdfsd` Region 路径），
而不必每次请求重新映射页面。

### 35.5.5 DMA 固定与隔离

拥有 `CAP_DMA` 的 `CAP_W` 时：

- `BUFFER_ALLOC_DMA` 通过 `dma_alloc(IPC_DMA_OWNER, size)` 分配连续
  非缓存 DMA 内存。
- `BUFFER_PIN` 要求读写映射且 `map_refs == 1`，调用 `dma_pin()`，
  分配 `pin` 代际，并返回 `ipc_dma_pin_t`（`id`、`generation`、
  `phys`、`size`）。
- `DMA_BEGIN` 校验 pin 代际和物理地址，消费一次性的设备持有
  （`device_used`），检查全局 64 项 / 16 MiB 上限，再次 `dma_pin()`，
  标记 `device_active`。
- `DMA_END` 释放一个持有并清除 `device_active`。
- `device_active` 期间 `BUFFER_UNPIN` 被拒绝。
- 如果对象在 `device_active` 期间销毁，相关页计入 `quarantined`，
  不把 `dma_free()` 当成硬件已停止的证明；页面隔离到系统重启，防止
  在途 DMA 期间被复用。
- `DMA_STATS` 报告持有/字节和隔离计数。

这解决微内核驱动中的核心安全问题：进程死亡不等于设备停止。

---

## 35.6 POSIX IPC 内核后端——`posix_ipc.c`

[`posix_ipc.c`](../../kernel/kernel/src/posix_ipc.c)（783 行）通过
`EWOK_MB_POSIX` 访问，刻意独立于 libc errno/poll ABI。它目前只提供
内核侧；暴露 `mq_*`、`aio_*`、`socketpair(AF_UNIX)` 和
`ipc_wait_sources()` 的 libc 头文件与封装不在本分支中。

### 35.6.1 对象、句柄与分配

- `enum { MQ, STREAM, DGRAM }` 标识消息队列、流和数据报。
- `object_t` 保存状态：引用计数、owner/peer 链接、名称、权限、队列
  头尾、可选共享环、待接受连接链表、AIO 通知引用、计费计数。
- `description_t` 是每次打开的文件描述状态（`flags`、引用计数）；
  `ref_t` 把描述挂入进程地址空间，带句柄 id 和可选环视图。
- `install()` 每空间最多分配 192 个句柄；`px_clone()` 在 fork 时复制
  描述引用；`px_cleanup()` 在进程退出/exec 时释放句柄。
- 全局对象最多 256 个；共享活跃数据全局预算 4 MiB、每 UID 2 MiB；
  内存按页取整计费。

### 35.6.2 消息队列

- 名称以 `/` 开头，后面不能再含 `/`；支持 `PX_OPEN`、`PX_UNLINK`。
- 用 uid/gid/mode 位做权限检查（`access_ok()`）。
- `PX_SEND`/`PX_RECV` 支持优先级排序（0–32767）与同级 FIFO，保持
  消息边界（`MQ`）、阻塞/非阻塞模式。
- 通知：`PX_ARM`、`PX_DISARM`、`PX_NOTIFIED` 实现一次性空转非空通知
  （`mq_notify` 内核侧）。
- 共享消息路径：
  - `PX_SHARED` 把消息存放在 `ipc_shared` 页对象中；
  - `PX_MOVE` 把 `ipc_buffer` 对象转入队列；
  - `PX_TAKE` 在接收端把共享页接管为进程缓冲区对象。
- 队列/环预算按创建者 UID 计费；接收缓冲按端点所有者计费（与原始
  设计一致）。

### 35.6.3 本地流/数据报套接字

- `PX_SOCKET` / `PX_PAIR` 创建未绑定或已连接对；
  `PX_BIND`、`PX_LISTEN`、`PX_CONNECT`、`PX_ACCEPT`、`PX_SHUT`、
  `PX_NAME_LOCAL`、`PX_NAME_PEER` 实现本地流/数据报语义，不依赖
  `netd`。
- 监听 backlog 上限 32；待接受子对象挂在监听者上，由 `ACCEPT` 接管。
- 流数据使用可选环形缓冲：
  - 初始 16 KiB，大写入时延迟分配；
  - 饱和时翻倍，最大 64 KiB；连续四次静默且写入不超过窗口四分之一时
    减半；
  - `PX_VIEW` 映射只读视图实现零拷贝读取；`PX_CONSUME` 推进游标并校验
    视图/长度；
  - `tune_ring()` 只在空且无视图时改变容量。
- 数据报发送保留消息边界与 `PX_PEEK`/截断语义；`PX_POLL` 返回
  `PX_READ`/`PX_WRITE`/`PX_HUP` 就绪状态。

### 35.6.4 事件、AIO 与混合等待

- POSIX 操作调用 `mailbox_event()`，类型包括 `PX_OBJECT`（稳定对象
  serial）、`PX_AIO`、`PX_NODE`、`PX_PRESENT`、`PX_VIDEO` 以及
  `PX_HUP`/`WRITE`。
- `PX_PULSE` 按 type/id/mask 发出事件，让用户态 AIO 工作线程或设备
  路径无需轮询即可唤醒等待者。
- `mailbox.c` 中的 `subscribe()` 把 `PX_OBJECT`/`PX_LISTENER` 句柄解析
  为对象 serial，验证 `PX_TICKET` 与 `PX_ENDPOINT` 归属，并在等待者中
  保存键数组用于过滤唤醒。
- `WAIT_ANY` 支持票据/端点混合等待；`WATCH` 覆盖文件/描述符/事件键，
  并带 epoch 避免丢失唤醒。
- AIO 票据在内核侧表示为事件键和 `PX_PULSE` 通知；提交/收集 AIO 请求
  由未迁移的 libc 层负责。

### 35.6.5 配额、审计与清理

- `px_stats`/`snapshot()` 报告对象、句柄、消息、活跃字节、每 UID 字节、
  峰值字节、页池命中/未命中/trim、扩缩容、订阅、送达/过滤事件和
  `audit_errors`。
- `snapshot()` 重新计算每个对象的计费并与全局值比较，不一致就递增
  `audit_errors`。
- `destroy()` 向两端发送 `PX_HUP`，清理环/消息，并递归销毁 pending
  子对象。
- `release()` 清除通知与共享视图，递减引用，最后一个引用释放时销毁
  描述/对象。
- `px_overlaps()` 检查虚拟范围是否与任何已映射环视图重叠，确保
  `sys_mem_map`/`unmap` 不与 POSIX 环映射冲突。

---

## 35.7 调度器、锁、中断与系统调用集成

新 IPC 路径会触及既有内核文件，处理容量、唤醒、调度、统计、锁和架构
钩子。

### 35.7.1 `proc.h` 与 `ipc.h`：新状态

[`kernel/proc.h`](../../kernel/kernel/include/kernel/proc.h) 增加：

- `proc_space_t`：
  - `process_id`：地址空间创建时分配的 64 位唯一标识；线程和 exec
    保持不变，fork 时即使任务槽或 ASID 复用也创建新 id；
  - `px_refs`：POSIX IPC 句柄链表；
  - `region_maps`、`region_reuses` 计数；
  - `ipc_buffers`、`ipc_borrows` 链表。
- `proc_t`：
  - `mailbox_call mb_call`：每任务内嵌同步调用槽；
  - `mb_donors`、`mb_cpu_ticks`、`mb_start_ticks`、`mb_stamp`、
    `mb_credit`、`mb_priority`、`mb_quota`、`mb_period`、`mb_refill_at`、
    `mb_posted`、`mb_drained`、`mb_direction`、`mb_lent`、`mb_boosted`、
    `mb_urgent`、`mb_lock_wait`、`mb_wait`、`mb_live`、`mb_frame`。
- 邮箱调度钩子原型（`proc_mailbox_runtime`、`proc_mailbox_remote`、
  `proc_mailbox_notify`、`proc_irq_pause_and_drain`、
  `proc_mailbox_load`、`proc_mailbox_pending`、`proc_mailbox_handoff`、
  `proc_budget_lock_wait`）以及内联 `proc_process_id()` 辅助函数。

[`kernel/ipc.h`](../../kernel/kernel/include/kernel/ipc.h) 给
`ipc_task_t` 增加 `client_process_id`：旧 IPC 服务端任务统计使用共享的
进程身份而不是仅 pid/uuid，线程结束无法绕过每进程准入上限。

### 35.7.2 `ipc.c`：进程级准入与公平性

[`ipc.c`](../../kernel/kernel/src/ipc.c) 的修改：

- `ipc_server_client_busy_locked()` 同时检查每线程顺序约束和基于
  `client_process_id` 的进程级在途上限（`IPC_CLIENT_PROC_INFLIGHT_MAX
  = 2`）。多线程客户端不能再用不同 uuid 绕过上限。
- 该上限在分配、等待者重新检查和多任务唤醒路径都生效。
- `proc_ipc_task_abort()` 对非 `IPC_MULTI_CORE` 服务调用
  `proc_ipc_wakeup(serv_proc)`，被中止任务释放容量后唤醒等待配额的
  兄弟线程。
- `proc_ipc_wakeup()` 跳过仍受上限阻塞的等待者，不消耗唤醒预算也不
  旋转 FIFO；只弹出符合条件的等待者。
- `ipc_pool_pick_idle_locked()` 只在真正选中 worker 时清 `idle_sec`；
  `ipc_pool_bind_locked()` 不再每次绑定都清。
- `proc_ipc_pool_park()` 仅在存在等待者时调用 `proc_ipc_wakeup()`。
- `proc_ipc_req()` 记录 `client_process_id`。

### 35.7.3 `proc.c`：感知邮箱的调度与计费

[`proc.c`](../../kernel/kernel/src/proc.c) 的主要新增：

- **每核邮箱收件箱**：`_mail_inbox[core]` 保存远程邮箱唤醒的任务。
  它和普通就绪队列共用同一个 `ready_item` 节点，因此摘链、迁移和销毁
  沿用现有安全路径。
- **预算计费**：
  - `proc_account_running_until()` 在非内核锁等待期间根据 AArch64
    `CNTVCT` 累计 `mb_cpu_ticks`；
  - `proc_budget_lock_wait()` 在内核锁等待期间冻结捐赠计时，但普通
    利用率统计继续；
  - `proc_mailbox_runtime()` 返回累计 CPU tick 加当前活跃区间；
  - 切回任务时重置 `mb_start_ticks`。
- **唤醒批处理**：
  - `proc_mailbox_remote()` 把任务放入目标核收件箱，取消 pending IPI，
    只在收件箱从空变非空时发 IPI（或交给已装备的空闲轮询）；
  - `drain_mailbox_locked()` 把收件项转入就绪队列（紧急/提权/预算任务
    放队首，其他放队尾）并更新老化状态；
  - `proc_mailbox_notify()` 对阻塞的远程任务使用远程批处理，否则本地
    唤醒。
- **AArch64 寄存器交接与空闲轮询**：
  - `proc_mailbox_handoff()` 把调用者标记阻塞并直接切换到接收者；
  - `proc_block_by()` 在已持有 `proc_lock` 时，若本核只有一个就绪对端
    且双方处于匹配的 `WAIT`/`REG_RECV` 帧，可直接切换；
  - `proc_irq_pause_and_drain()` 在 IRQ 处理器获取 `kernel_lock` 之前
    暂停计费并排空收件箱，返回 CPU 是否空闲及是否适合本地定时器路径。
- **调度公平性**：
  - `below_run_cap()` 用 `process_id` 在跨核范围强制
    `PROC_RUN_CAP = 2`；
  - `proc_switch()` 在提交点重新检查上限，必要时改选其他任务；
  - `funded_slice()` 让被抢占的预算任务在剩余额度内回到就绪队首；
  - `age_mailbox_locked()`（配合 `mailbox_age.h`）在 1 ms 后允许提升
    首个邮箱等待者，带冷却、lookahead 8 和优先级限制。
- **优先级继承与预算**：
  - `effective()`/`reprioritize()` 根据基础优先级和活跃同步 donor 计算
    服务线程有效优先级；
  - `charge()` 扣减受资助调用额度，`accept_call()`/`release_context()`
    挂接/摘除 donor，`fund_call()` 把调用方额度移入票据；
  - `proc_ready_with_order()` 在唤醒时按提升后的优先级入队并把受资助/
    提权任务放队首，时间片到期时不重复提权。
- **正确性修复**：
  - COW：`user_range_prepare()` 在可写 ELF 段首页未对齐时，校验实际
    请求的第一个字节（`page < ptr ? ptr : page`）后再拆 COW；
  - `renew_priority_counter()` 不再对已挂在 `_mail_inbox` 中的任务调用
    `proc_ready()`，避免偷走收件节点并发重复 IPI；
  - `proc_account_pause_current()` 和 `proc_account_resume_current()` 在
    `proc_lock` 内更新计费状态。
- **生命周期钩子**：
  - `proc_terminate()` 调用 `mailbox_cleanup(proc, type == PROC)`；
  - exec/`proc_load_elf()` 在替换映像前调用
    `mailbox_cleanup(proc, true)` 和
    `ipc_buffer_release_all(proc->space)`；
  - `proc_funeral()` 在最终销毁地址空间时释放 IPC 缓冲区；
  - `kfork_raw()` 在 `proc_clone()` 后调用 `px_clone()`，为子进程复制
    POSIX IPC 描述符；
  - `renew_kernel_tic()` 调用 `mailbox_tick()`。

### 35.7.4 `svc.c`：每核计数、分发与快路径

[`svc.c`](../../kernel/kernel/src/svc.c) 的修改：

- 用 `svc_counts[CPU_MAX_CORES]` 取代全局 `_svc_counter` 和自旋锁，
  每行 64 字节对齐。每核只写自己的行；`sys_get_sys_state()` 汇总各行并
  用同一批读数计算 `svc_total`。
- 把 `SYS_IPC_MSG` 分发到 `mailbox_syscall()`。
- AArch64 SMP 下，在 `kernel_lock()` 之前尝试 `mailbox_try_shard()`，
  用于 `REG_CALL`、`REG_REPLY`、`REG_REPLY_RECV`；成功则不拿全局锁
  直接返回。
- 预算捐赠活跃时，用 `proc_budget_lock_wait(true/false)` 包裹锁获取，
  并记录锁等待阶段追踪。
- `kernel_unlock()` 之后调用 `mailbox_arm_idle()`；若存在预期的邮箱
  回合且 CPU 空闲，调用 `mailbox_poll_idle()`（最多 8 µs），收到投递
  则进入调度。
- `sys_mem_map()` / `sys_mem_unmap()` 通过 `ipc_buffer_overlaps()` 拒绝
  与 IPC 缓冲区重叠的范围。

### 35.7.5 `system.c`：读者钉住

[`system.c`](../../kernel/kernel/src/system.c) 在 AArch64 增加：

```c
static struct { unsigned active; } __attribute__((aligned(64))) pins[CPU_MAX_CORES];

int kernel_try_pin(unsigned core) {
    if(core >= CPU_MAX_CORES || core >= _sys_info.cores ||
            __atomic_load_n(&_spin, __ATOMIC_RELAXED)) return 0;
    __atomic_store_n(&pins[core].active, 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if(!__atomic_load_n(&_spin, __ATOMIC_ACQUIRE)) return 1;
    kernel_unpin(core);
    return 0;
}
```

`kernel_lock()` 取得 `_spin` 后等待其他在线 CPU 的 `pins[i].active`
清零（用 `yield`）。pin 是一种**读者准入**：邮箱快路径可以在不拿全局锁
的情况下访问句柄/票据，同时保证写者不会并发销毁对象。被 pin 的代码
不能进入 `kernel_lock()`（包括通过用户态缺页触发），acquire 存储与内存
屏障配对保证写者要么看到 pin，要么读者看到锁已关闭。

### 35.7.6 `irq.c`：本地定时器与空闲处理

[`irq.c`](../../kernel/kernel/src/irq.c)：

- 增加弱钩子 `irq_local_timer_supported()`、`irq_idle_timer_ack()`、
  `irq_idle_timer_restore()`。
- `_irq_handler()` 在 `irq == IRQ_TIMER0` 且 `need_resched` 置位时不再
  第二次调用 `schedule()`；定时器处理器已经选好任务，重复调度会把刚
  选中的任务在返回用户态前再次轮转出去。
- `irq_handler()` 在获取 `kernel_lock` 之前调用
  `proc_irq_pause_and_drain()`。对支持本地定时器的空闲副核，如无待处理
  重调度，则直接确认定时器并 EOI，不拿全局锁；否则恢复普通定时器间隔
  并在 `kernel_lock` 下走完整处理路径。

### 35.7.7 QEMU virt BSP 钩子

[`porting.qemu/kernel/bsp/irq.c`](../../porting.qemu/kernel/bsp/irq.c)
在 GICv3 上让 `irq_local_timer_supported()` 返回 true（IAR/EOIR 和
`CNTV_TVAL` 都是每核独立的）。

[`porting.qemu/kernel/bsp/timer.c`](../../porting.qemu/kernel/bsp/timer.c)
实现：

- `irq_idle_timer_ack()`：空闲 CPU 设置定时器间隔为
  `min(interval * 8, 8 ms)` 并标记 `deferred[core]`；
- `irq_idle_timer_restore()`：下一次非空闲中断时写回原 `_cntv_step`。

主核仍按正常频率推进软件 deadline；只有确认空闲的副核延迟 tick，
减少定时器 IRQ 和全局锁争用，而 IPI 仍可立即唤醒。

### 35.7.8 `mmu.c` 与 `svc.c` 的虚拟窗口修改

- `dl_window_alloc()` 改为调用 `dl_window_find()`；查找跳过
  `dl_slot_used` 槽位和与 IPC 缓冲区/借用重叠的范围。
- `dl_window_protect()` / `dl_window_free()` 拒绝重叠范围。
- `sys_mem_map()` / `sys_mem_unmap()` 拒绝 IPC 重叠。
- `proc_funeral()` / exec 路径在 `dl_window_release()` 前调用
  `ipc_buffer_release_all()`。

---

## 35.8 限制、失败语义与兼容性

### 35.8.1 资源限制速查

| 子系统 | 限制 |
|---|---|
| 邮箱端点 / 连接 | 全局 64；每空间 8 端点、64 连接；队列 1–64 |
| 邮箱票据 | 每任务 16，全局 512 |
| 数据包内联 | 512 字节 |
| IPC 缓冲区 | 每对象 16 MiB，每空间 64 对象 / 64 MiB |
| 借用配额 | 每接收空间 64 对象 / 64 MiB |
| 注册区域 | 每空间 16 个 / 16 MiB |
| DMA | 全局 64 持有 / 16 MiB；需要 `CAP_DMA` |
| 共享传输页池 | 512 KiB |
| POSIX 队列 | 64 消息 × 8192 字节，优先级 0–32767；全局 256 对象，每空间 192 句柄 |
| POSIX 数据预算 | 全局 4 MiB + 每 UID 2 MiB |
| 调度预算 | 额度 1–10000 µs；周期至少为 max(额度, 1000) µs，最大 1,000,000,000 µs |

### 35.8.2 错误与所有权规则

- 句柄仅在其所属地址空间内有意义；把句柄数值发给其他进程不会转移访问权。
  跨进程访问必须使用 `LEND`、`MOVE` 或 `REGION`。
- 只有接收任务能回复/取消已交付的数据包或归还借用。
- 交付前取消调用保持 FIFO 顺序；交付后取消仍可能已有业务副作用。
- 超时请求不保证没有执行；需要精确一次语义的调用方应使用应用层请求号。
- 借用映射会在回复/取消/关闭/退出/exec 时撤销；不得在回复或取消后继续
  解引用借用指针。
- 同地址空间同步调用返回 `IPC_MSG_SELF`，避免死锁。
- 在中断/信号注入或旧式单任务回调上下文中调用会返回 `IPC_MSG_BUSY`，
  因为替换任务等待状态或阻塞借来的执行上下文是不安全的。

### 35.8.3 与现有 EwokOS 用户态的兼容性

- 旧的 `proto_t` `ipc_call()` / `ipc_serv_run()` / `ipc_server` 路径仍然
  存在，本分支中的上游用户态继续使用它们。
- `SYS_IPC_MSG` 是增量扩展；`SYS_RESERVED1` 保持原编号，
  `SYS_CALL_NUM` 未变。
- 现有 `dlopen` 匿名映射继续工作；受管 IPC 缓冲区通过重叠检查和所有权
  分离与 `DL_WINDOW` 共存。
- 内核仍可在 arm/riscv/x86 上构建；只有 AArch64 SMP 快路径和 QEMU virt
  本地定时器钩子是架构相关的。缺少钩子时回退到原来的定时器和全局锁路径。
- 默认调度优先级、旧 IPC 的进程上限行为和 IRQ 路径保持兼容；邮箱专用
  优先级继承和预算只作用于使用这些特性的新调用。

---

## 35.9 未迁移的配套内容

本分支严格只包含编译并以现有上游用户态启动内核所需的内核修改。
`gaokun3-desktop-v0.1.0` 中的以下部分属于后续集成 PR。

### 35.9.1 libc / libewoksys 封装与 POSIX API

未迁移：

- `system/basic/libc/libewoksys/ewoksys/include/ewoksys/ipc_msg.h`
- `.../ewoksys/include/ewoksys/ipc_buffer.h`
- `.../ewoksys/include/ewoksys/posix_ipc.h`
- `.../ewoksys/include/ewoksys/ipc_router.h`
- `.../ewoksys/src/ipc_msg.c`、`ipc_buffer.c`、`posix_ipc.c`、`mqueue.c`、
  `aio.c`、`ipc_router.c`、`ipc_route_cost.h`
- libc 头文件和实现：`mqueue.h`、`aio.h`、信号扩展、`poll()` 混合等待、
  `vfs.c`、`libgloss/syscalls.c`、`umask`、`sys/socket.h`（`AF_UNIX`
  扩展）等

影响：在这些封装迁移前，用户态无法使用新的 C API（`ipc_endpoint_*`、
`ipc_buffer_*`、`mq_*`、`aio_*`、`ipc_wait_sources`、路由器模式）。
内核 ABI 头文件已导出，后续 libc PR 可以实现它们。

### 35.9.2 驱动、路由器与自适应 I/O

未迁移：

- `system/basic/sys/vfsd` 修改（混合等待、目录协作协议、vfs 描述符注册）
- `system/basic/drivers/piped` 环/共享管道修改
- `system/network`（`netd`、socket 库）的 packet/retry 和本地套接字集成
- `system/xwin/drivers/xserverd`、`system/xwin/libs/x` 的
  `PX_PRESENT`/`PX_VIDEO`/帧/路由器修改
- `porting.qemu/system/libs/arch_virt` 修改（`virtio.c`、`framebuffer.c`、
  `fw_cfg.c`、`sd.c`、Makefile trace 开关、测试）
- 媒体/摄像头/USB/块设备的 router 集成

这些驱动提供实际设备侧对端；没有它们，内核后端只能由新自定义用户态或
后续测试来触发。

### 35.9.3 测试、基准与工具

未迁移：

- `porting.qemu/test_ipc_router.py`、`test_ipc_budget.c`、
  `test_ipc_tail_analysis.py`、`analyze_ipc_tail.py`
- `system/basic/bin/test/{msgtest,buftest,lendtest,movetest,posixtest,routecheck,ipcstat,ipcstress,ipcbench,fastbench,msgcontract,memcontract,regiontest,tailprobe,...}`
- `tools/ipc_baseline.py`、`tools/ipc_regression.py`、
  `tools/test_ipc_regression.py`、`tools/tests/*ipc*`、`repro/*`
- QEMU 矩阵脚本（`test_ipc_router.py --matrix`）和板级基线工具

### 35.9.4 文档与子模块

未迁移：

- v0.1.0 向 `docs/wiki/09-ipc.zh.md` 追加的 700 多行 IPC 文档（本章是
  针对纯内核分支的说明）
- `hardwares`、`projects` 子模块指针更新及板级代码
- `porting.qemu/system/libs/arch_virt/Makefile` 对 libc 头文件的依赖
  （需与对应 libc/router 工作一起迁移）
- 硬件相关 DMA/IOMMU、摄像头、网络、音频和显示修改

### 35.9.5 v0.1.0 之后的其它内核工作

本分支也不包含 `gaokun3-desktop-v0.2.0` 中的后续内核修改
（`secure_random.h`、`core_window.h`、`syscalls.h`/`svc.c` 中的 RNDR
系统调用），因为迁移源被明确指定为 `gaokun3-desktop-v0.1.0`。

### 35.9.6 目前可用的能力

| 能力 | 本分支状态 |
|---|---|
| AArch64 QEMU virt 内核构建 | 是——`mailbox.o`、`ipc_buffer.o`、`posix_ipc.o` 已链接 |
| 现有上游用户态启动 | 是——保留旧 IPC ABI；用 NSH 镜像启动冒烟通过 |
| 旧 `proto_t` IPC | 是——未改动 |
| 新邮箱/ABI 调用 | 对内核/自定义系统调用客户端可用；尚无 libc 封装 |
| POSIX mqueue/socket/AIO 用户 API | 内核后端已存在；libc 封装缺失 |
| IPC 路由器/自适应 I/O/设备集成 | 不在本分支 |
| v0.1.0 的内核单元/矩阵测试 | 不在本分支 |

---

## 35.10 构建与验证

### 35.10.1 编译内核

```sh
export PATH="<aarch64-none-elf-toolchain-path>/bin:$PATH"
make -C porting.qemu/kernel ARCH=aarch64 PAGE_SIZE=16k QEMU_MEM=1024 -j4
```

产物：

```text
porting.qemu/kernel/kernel8.elf
porting.qemu/kernel/kernel8.img
```

链接行包含 `mm/ipc_buffer.o`、`posix_ipc.o` 和 `mailbox.o`。

### 35.10.2 启动验证

验证方式是把新内核与已有的 NSH 用户态镜像一起启动（该镜像来自独立的
`feature/nsh` 工作，会实际使用 `SYS_IPC_MSG` 数据包和 `IPC_IO_FRAME`
呈现路径）。该镜像不属于本分支，仅作为启动/IPC 验证的客户端。

两种呈现模式均通过：

- 异步呈现：`NSH_SMOKE_OK`、`present=async`、`IPC_IO_FRAME=1`、
  `audit_errors=0`；
- 同步呈现（`fps_async=0`）：`present=keyed`、`KERNEL_NSH_SYNC_OK`。

guest 内观察到的内核计数：

```text
packets since boot
submitted 1435 received 1435 replies 1435 loans 406 timeouts 0 wait sleeps 34
ipcstat: ... audit_errors=0
```

这说明新内核可在 QEMU virt（4 核 TCG）下启动，邮箱、数据包、借用、
等待/唤醒、事件通知和 `IPC_IO_FRAME` 路径均能与新 ABI 一起工作。

### 35.10.3 本验证不能证明什么

- v0.1.0 的完整用户态与 IPC 矩阵（`test_ipc_router.py --matrix`、
  `msgtest`、`lendtest`、`movetest`、`posixtest`、`ipcstress` 等）不在
  本分支，未执行。
- 由于旧 IPC 未改动，本内核预期可启动上游基础用户态，但本次只执行了
  NSH 根文件系统组合的冒烟。
- 未测试真实硬件（raspi5 等）以及平台 DMA/IOMMU 行为。

---

## 35.11 小结

`feature/kernel` 分支是对 `gaokun3-desktop-v0.1.0` IPC 重构的干净、
纯内核提取：

- 新增增量式 `SYS_IPC_MSG` ABI：有界邮箱、票据、截止时间、取消、
  等待集合/watch 事件、数据包服务、能力传递和内存所有权操作；
- 受管的按页 IPC 内存：借用、转移、注册区域、DMA 固定/隔离和共享
  传输页池；
- 内核 POSIX IPC 后端：消息队列、本地流/数据报套接字、共享/环形缓冲、
  AIO 事件与审计统计；
- 调度与锁修改：进程级准入公平性、AArch64 寄存器直接会合、读者钉住、
  批量收件箱唤醒、优先级继承、CPU 预算捐赠、每核系统调用统计、空闲
  本地定时器处理和若干正确性修复；
- QEMU virt BSP 钩子：启用本地定时器快路径与空闲 tick 退避。

旧 IPC 模型保持完整。缺失的 libc 封装、路由器、驱动、测试和文档已在
35.9 节明确列出，留待后续 PR。背景模型请阅读
[第 09 章 IPC](09-ipc.zh.md)；能力细节阅读
[第 21 章](21-capability.zh.md)；虚拟窗口细节阅读
[第 25 章](25-dlopen.zh.md)；回收任务的 RCU/生命周期模型阅读
[第 33 章](33-rcu.zh.md)。
