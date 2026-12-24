# 09 IPC 进程间通信

> 语言: [English](09-ipc.md) | **中文**
>
> 本章目标：理解微内核的血液——IPC。看懂一次 `open("/a.txt")`
> 背后客户端、内核、服务端三方的完整协作。这是理解 EwokOS 一切
> 上层设施（文件系统、窗口系统、网络）的钥匙。
> 本章对应实验主线的"第 7 套代码"：微内核操作系统的精华。
> 本章术语（IPC/RPC/proto_t/ipc_task_t/shm/DMA…）见 [附录·术语表](99-glossary.zh.md)。

## 9.1 微内核为什么必须解决通信问题

第 01 章说过：文件系统、驱动、窗口系统都是独立的用户态进程。
它们之间必须互相调用，比如：

- `shell` 要调用 `vfsd` 读文件；
- `vfsd` 要调用 `sdfsd` 读 SD 卡；
- 窗口程序要调用 `xserverd` 画图。

### 进程间通信的实现方法有哪些

进程被页表隔离在不同内存世界里（第 05 章），想交换数据，经典路子有这些：

| 方法 | 原理 | 特点 |
|---|---|---|
| 共享内存 | 双方页表映射同一块物理页，直接读写 | 最快（零拷贝），但要自己解决同步 |
| 管道/消息队列 | 内核维护一块缓冲，一方写一方读 | 简单，但"何时该来取货"需要额外通知 |
| 信号 | 一发一收的简短通知 | 只能传几十字节的"事件"，不能传数据 |
| 消息传递（RPC，Remote Procedure Call，远程过程调用） | 一方发请求阻塞等，另一方处理完回复 | 天然同步、天然带服务语义 |

注意一个事实：**这些方法全都绕不开内核**——只有内核能同时看到两个
进程的页表，也只有内核能唤醒/阻塞进程。所以"进程间通信"本质上是
**借内核之手传递**，区别只在传什么、怎么传。

EwokOS 的选择：**消息传递 + 同步语义的远程过程调用（RPC）**。
它不额外提供端口、管道、消息队列这些设施——内核自己**就是**消息中介。

```
┌─────────────────────┐                        ┌──────────────────────────────┐
│ 客户端进程           │                        │ 服务端进程                    │
│                     │  SYS_IPC_CALL          │                              │
│ ipc_call(pid, cmd,  │ ─────────────────────► │ ipc 入口函数                 │
│        in, out)     │     内核分配 ipc 任务    │   ipc_get_arg(uid)           │
│                     │                        │   ... 处理 cmd ...           │
│ 阻塞，等待回复        │                        │   ipc_set_return(uid, out)   │
│                     │ ◄───────────────────── │   ipc_end()                  │
│ ipc_get_return()    │  内核唤醒客户端           │                              │
└─────────────────────┘                        └──────────────────────────────┘
```

一次调用 = 客户端阻塞 + 服务端执行 + 客户端被唤醒。简单、可预测，
像本地函数调用一样用。

## 9.2 服务端：如何成为一个服务

任何进程调用 `ipc_serv_run()` 主循环就能变成服务器
（[ipc_serv.c](../../system/basic/libc/libewoksys/ewoksys/src/ipc_serv.c)）。
框架大致是：

```c
// 伪代码：一个服务进程的主循环
void ipc_serv_run(ipc_serv_t* serv, void(*handler)(ipc_serv_t*, int32_t uid)) {
    while(1) {
        uid = ipc_serv_wait();       // 睡眠，直到有请求到来
        handler(serv, uid);          // 处理请求
        ipc_end(uid);                // 通知内核：这个请求结束了
    }
}
```

**请求是怎么"到来"的？** 回忆第 07 章的上下文劫持：
客户端发起调用后，内核把服务端进程标记为待处理，
服务端下次被调度时直接从注册的 **ipc 入口函数** 开始执行，
参数（任务号 `uid`）通过寄存器传入。处理完 `ipc_end()`，
内核恢复它原来的上下文，继续主循环——它根本感知不到切换发生过。

### 单任务模式与多任务模式

- **单任务模式（默认）**：整个进程同时只处理一个请求，
  处理期间其他客户端的请求排队（内核让调用方进入等待，
  返回 `IPC_ERROR_RETRY` 语义）。简单，但慢请求会阻塞所有人；
- **多任务模式（`IPC_MULTI_TASK`）**：内核为服务维护一个
  **工作线程池**，多个请求被分配到不同线程并行处理。
  文件系统、窗口服务器这类高并发服务用它。

## 9.3 客户端：如何调用一个服务

客户端用库函数 `ipc_call`（[ipc.c](../../system/basic/libc/libewoksys/ewoksys/src/ipc.c)）：

```c
proto_t in, out;
proto_init(&in, buf_in, sizeof(buf_in));
proto_init(&out, buf_out, sizeof(buf_out));

proto_add_int(&in, 参数1);              // 打包参数
int res = ipc_call(服务进程pid, 命令号, &in, &out);  // ★同步等待结果
if(res == 0) {
    int value = proto_read_int(&out);   // 解包结果
}
```

数据打包用 `proto_t`（[proto.c](../../system/basic/libc/libewoksys/ewoksys/src/proto.c)）：
一个带长度前缀的字节包，支持整数、字符串、二进制块。
为什么不用结构体直接传？因为两个进程的内存空间互相不可见，
必须先把数据**拷贝到内核中转区**再复制到对方空间——
打包成字节流最简单可靠。

### 进程间数据交换的效率

诚实面对代价：一次普通 `ipc_call` 的数据要经历
**用户 → 内核 → 用户**的至少两次拷贝，外加两次上下文切换。
对"打开文件"这类小请求，开销可以忽略；
但对"把 800×480 位图发给显示驱动"这种大数据，拷贝就是灾难。

EwokOS 的答案是**分级**：

| 数据规模 | 手段 | 拷贝次数 |
|---|---|---|
| 几十字节的参数 | `proto_t` 消息 | 2 次，无所谓 |
| 大块数据（图像/缓冲） | **共享内存**（`SYS_PROC_SHM_*`）：
  双方页表映射同一块物理页，IPC 只传一个"句柄" | 0 次 |
| 需要内核/设备直达的缓冲 | 连续物理内存映射（DMA 场景） | 0 次 |

记住微内核的效率法则：**控制信令走消息，大块数据走共享内存**。
第 13 章的图形系统（xwin）正是把这两条用到极致——
窗口画面全部放在共享内存里，IPC 只传"哪块画布脏了"这样的短消息。

## 9.4 内核侧：IPC 的真实数据结构

现在深入到 [ipc.c](../../kernel/kernel/src/ipc.c) 的内脏。
微内核的精华不在"消息"这个概念，而在**内核为每个服务进程维护的一套状态机**。
看懂下面三个结构体，你就真正读懂了 EwokOS 的 IPC。

### ① 一次请求 = 一个任务槽（ipc_task_t）

客户端每发起一次调用，内核就在服务端占一个**任务槽**：

```c
typedef struct {
    uint32_t  uid;          // 本次调用的全局编号（内核递增分配）
    uint32_t  counter;
    uint32_t  state;        // IPC_BUSY：正在被处理
    proto_t   arg_ret;      // ★参数与返回值共用的一块缓冲
    int32_t   client_pid;   // 是谁调用的我
    uint32_t  client_uuid;  // 防 pid 复用的二次校验
    uint8_t   client_intr;  // 调用方是否在中断上下文里
    int32_t   call_id;      // 命令号（含 IPC_LAZY 等标志位）
    int32_t   handler_pid;  // 多任务模式：哪个工作线程在伺候我
    uint32_t  handler_uuid;
} ipc_task_t;
```

关键点：`arg_ret` 这块缓冲**先装客户端传来的参数，处理完后被结果覆盖**。
也就是说"参数"和"返回值"复用同一块内存，靠 `state` 区分阶段。

### ② 一个服务的总账本（ipc_server_t）

每个注册为服务的进程，其 `space` 里都嵌着一个 `ipc_server_t`：

```c
typedef struct {
    int32_t       lock;          // SMP 自旋锁（多核同时调用时用）
    bool          disabled;      // 暂停接客（升级/维护时暂时不收新请求）
    bool          multi_task;    // 单任务？多线程池？
    ewokos_addr_t entry;         // ★ipc 入口函数的地址（上下文劫持的跳板）
    ipc_task_t    tasks[IPC_CTX_MAX];  // 任务槽数组，IPC_CTX_MAX = 16
    uint8_t       task_head, task_tail, task_num;   // 环形队列头尾
    ipc_pool_worker_t* pool;     // 多任务模式的工作线程池
    uint32_t      pool_num;      // 已分配的池槽数（IPC_MULTI_TASK：最多 IPC_POOL_MAX）
    bool          do_switch;     // 单任务模式：内核已劫持上下文，待切换
    ewokos_addr_t stack;         // 劫持时用的独立内核栈
    saved_state_t saved_state;   // ★被劫持前的原始上下文快照
    ipc_queue_item_t* wait_head, wait_tail;  // 服务端忙时，客户端排队
} ipc_server_t;
```

三件事值得记牢：

1. **任务槽是定长数组**（16 个，`IPC_CTX_MAX`），不是动态分配——避免服务忙时内核还得
   `kmalloc`；满了就让后来的客户端排队；
2. **`entry` 是劫持跳板**：客户端调用后，内核让服务进程从 `entry`
   地址开始执行，而不是继续它原来的 `main` 循环；
3. **`saved_state` 是还原点**：劫持前把服务原来的寄存器现场存这里，
   `ipc_end()` 时再还原回去——这就是第 07 章"上下文劫持"的具体实现。

### ③ 参数怎么跨进程：proto_t 字节包

两个进程的内存互相不可见，参数必须**拷贝过内核**。`proto_t`
（[proto.c](../../system/basic/libc/libewoksys/ewoksys/src/proto.c)）
就是一段"自描述字节流"：

```c
typedef struct {
    void*    data;        // 数据缓冲（小数据用内置 buffer，大数据才 malloc）
    uint32_t size;        // 当前已写入字节数
    uint32_t total_size;
    uint32_t offset;      // 读到哪了
} proto_t;
```

- 写入：`proto_add_int(&p, x)` 把整数按定长追加到 `data` 尾部；
- 读取：`proto_read_int(&p)` 从 `offset` 处顺序取出并推进偏移；
- **跨进程时**内核用 `proto_copy` 把整段 `data` 复制到对方空间。

为什么不用结构体直接传？因为结构体里的指针在对方地址空间里是无效的，
必须摊平成"纯数据"的字节流。打包成字节流最简单、最可靠、也最可移植。

## 9.5 内核侧：一次调用的完整旅程

现在把数据结构串成流程。`SYS_IPC_CALL` 进入内核的
`proc_ipc_call`（[ipc.c](../../kernel/kernel/src/ipc.c)），分两种模式走。

### 单任务模式（默认，多数驱动）

```
A: SYS_IPC_CALL(B, cmd, arg)
   ├─ 内核 proc_ipc_req：在 B 的任务槽环形队列尾部占一个槽，
   │   proto_copy 把 A 的参数复制进槽；槽满则把 A 挂到 wait 队列
   ├─ 内核 proc_ipc_do_task：
   │   ① 把 B 当前上下文存进 B->saved_state（存还原点）
   │   ② 置 B->do_switch = true
   │   ③ proc_switch 直接把 CPU 切给 B
   └─ A 阻塞等回复
B: 被调度 → 从 entry（ipc 入口）开始执行，寄存器里是任务号 uid
   ├─ 处理请求…
   ├─ SYS_IPC_SET_RETURN：把结果写进任务槽的 arg_ret
   └─ SYS_IPC_END → proc_ipc_end：
       ① 从 saved_state 还原 B 原来的上下文（B 回到自己的 main 循环）
       ② 关闭任务槽、把结果复制给 A、唤醒 A
       ③ 若队列里还有请求，直接继续处理下一个
A: 从阻塞处醒来，ipc_get_return 拿到结果
```

**注意单任务模式的代价**：B 的整个进程一次只伺候一个请求，
慢请求会阻塞后面所有人。驱动这类"快进快出"的服务用它正好。

### 多任务模式（`IPC_MULTI_TASK`，xserverd/文件系统）

高并发服务不能串行等待。内核给它维护一个**工作线程池**：

```
A: SYS_IPC_CALL(B, cmd, arg)
   ├─ proc_ipc_req：在 B 的任务槽里随便找一个空槽（不要求顺序）
   ├─ ipc_pool_assign：找一个绑在 A 所在核上的空闲工作线程；
   │   没有就按需孵化一个新线程（池上限 = IPC_POOL_MAX = 64）
   └─ proc_switch 直接把 CPU 交给那个工作线程 → 请求立刻开跑
B 的工作线程: 执行 entry → 处理 → ipc_end → 线程"泊车"待复用
   └─ 空闲 3 秒还没活，线程自动退出，释放自己的 proc 槽与栈
A: 被唤醒拿到结果
```

两个变体要分清：

- **`IPC_MULTI_TASK`**：可孵化多个工作线程并行处理，客户端排队等线程；
- **`IPC_MULTI_CORE`**：每个 CPU 核**最多一个**工作线程，核忙了立刻
  返回 `IPC_ERROR_RETRY` 让调用方重试——更省线程、更适合"每核独立"的场景。

线程池的设计哲学（源码注释里写得很清楚）：**池从空开始，按需孵化，
用完泊车复用，闲了自动缩回空**。既不浪费内存，也不预热无关线程。

工作线程不再受"每进程线程槽数"限制：每个线程的栈是独立的 `kmalloc_vm`
块，`IPC_POOL_MAX`（64）只约束池数组本身。池满时调用方在内核里阻塞，
直到有工作线程重新泊车。阻塞/泊车的客户端**不占**任务槽，所以一个服务的
连接上限由它自己的资源表决定（如 netd 的 `TCP_PCB_SIZE`/`SOCKS_MAX`），
而不是 `IPC_CTX_MAX`。

### 错误码

[syscalls.h](../../kernel/kernel/include/syscalls.h) 定义三个哨兵值，
都通过 `ctx->gpr[0]` 传回用户态：

```c
#define IPC_ERROR_RETRY      -1   // 服务端忙/禁用，内核阻塞调用方稍后重试
#define IPC_ERROR_SELF       -2   // 不能调用自己（会死锁）
#define IPC_ERROR_NO_READY   -3   // 对方还没注册 ipc 服务
```

`IPC_ERROR_RETRY` 不是"失败"，而是"等一下再来"——
libc 会在被唤醒后自动重发这次调用。这是微内核里最常见的流控协议。

## 9.6 如何找到服务：名字服务（core）

调用需要对方进程的 pid，但"文件系统服务的 pid 是多少？"
每次开机可能不同。EwokOS 用 `core` 进程做**名字服务**：

```
服务启动时：  ipc_serv_reg("vfs", 服务id)  → core 记下 "vfs → pid 3"
客户端调用：  get_serv_pid("vfs")          → 向 core 查询 → 拿到 pid 3
```

`core` 还负责系统级协调（如当前目录、主机名），所以它必须是
**第二个启动的进程**——这正是第 11 章 `init` 先启动 `/sbin/core` 的原因。

## 9.7 用 IPC 的视角重看"读文件"

现在你能完整解释第 01 章那张图了：

```
应用: open("/etc/passwd")
  → libc: ipc_call(vfsd_pid, VFS_CMD_OPEN, ...)      【IPC 第 1 跳】
  → vfsd: 查挂载表，发现 "/" 由 sdfsd 提供
  → vfsd: ipc_call(sdfsd_pid, FS_CMD_OPEN, ...)      【IPC 第 2 跳】
  → sdfsd: 通过 SYS_MEM_MAP_NOCACHE 访问 SD 卡控制器读扇区，
           解析 ext2 目录，找到 inode
  → 结果原路返回，应用拿到一个文件句柄
```

**内核全程只搬运消息。** 文件系统代码哪怕全是 bug，崩溃的也只是 `sdfsd` 一个进程。

## 9.8 微内核，通信即服务

学到这里，可以提炼出微内核的世界观了：

> **在微内核里，"服务"不是内核里的一段代码，而是"一个可以被调用的进程"。
> 想用什么能力，就给那个进程发一次消息。通信即服务。**

推论一：**一切上层设施都是同一个模式**。文件系统是 `vfsd` 这个进程，
窗口系统是 `xserverd` 这个进程，网络是 `netd` 这个进程——
它们的"API"统统是一次 `ipc_call`。学会第 09 章，等于同时学会了
第 10、13 章和（下册的）网络章的骨架。

推论二：**服务可以崩溃、可以重启、甚至可以升级**。
客户端调用时服务端挂了，内核只会返回一个错误码，客户端自己决定重试还是放弃；
系统不跟着陪葬。这是宏内核做不到的弹性。

推论三：**服务也可以被替换**。只要协议（命令号与参数格式）不变，
`vfsd` 的实现可以整个换掉，其他进程毫无察觉。
这就是"面向消息的架构"带来的解耦。

回头看整个教程：第 03~08 章造出的进程、特权级、系统调用、调度，
都是为了支撑这一章的一句话——**让互相隔离的进程能安全地互相服务**。
这就是微内核操作系统的精华。

## 9.9 动手练习

1. 启动系统后运行 `svcinfo`（或 `ps` 对照启动日志），
   找出系统中所有的服务进程（`uartd`、`vfsd`、`timerd`…）；
2. 在 [core.c](../../system/basic/sys/core/core.c) 中找到服务注册表，
   看看 `vfs`、`sd` 这些名字如何映射到 pid；
3. 思考题：客户端调用服务端时如果服务端进程崩溃了，会发生什么？
   （提示：内核会唤醒等待的客户端并返回错误——在 `ipc.c` 里找找这段逻辑。）

## 9.10 本章小结

- IPC 的实现方法有共享内存/管道/信号/消息传递，全都借内核之手完成；
- EwokOS IPC 是同步 RPC：客户端阻塞、内核中转、服务端执行、结果唤醒；
- 内核为每个服务维护 `ipc_server_t`：定长 16 个任务槽、劫持跳板 `entry`、
  还原点 `saved_state`、忙时等待队列；一次请求就是一个 `ipc_task_t` 槽；
- 单任务模式靠"上下文劫持"串行处理，`IPC_MULTI_TASK`/`IPC_MULTI_CORE`
  用按需孵化、泊车复用的工作线程池并行；
- 参数用 `proto_t` 自描述字节流中转；效率法则：小数据走消息，大数据走共享内存；
- `core` 进程提供名字服务，让服务发现与 pid 解耦；
- 微内核的世界观：通信即服务——文件系统、窗口、网络全建立在它之上。

## 9.11 标量消息邮箱

在需要显式事件循环的服务中，可以用 `<ewoksys/ipc_msg.h>` 收发标量消息。它通过 `SYS_IPC_MSG` 工作，与原来的 `ipc_call()` 和 `ipc_serv_run()` 并存。消息包含一个 32 位操作码和四个本机字长的值。参数按值复制，传入指针不会映射对应的内存。

下面的服务只接受一个同步请求，回复后关闭。实际应用应按协议检查操作码并处理错误。

```c
#include <ewoksys/ipc_msg.h>

int serve_once(void) {
    ipc_endpoint_t ep;
    int rc = ipc_endpoint_create(8, &ep);
    if (rc) return rc;
    rc = ipc_publish(ep, "example.sum");
    if (!rc) {
        ipc_envelope_t env;
        rc = ipc_receive(ep, &env);
        if (!rc && env.msg.type == IPC_MSG_CALL)
            rc = ipc_reply_scalar(env.reply, env.msg.args[0] + env.msg.args[1]);
    }
    ipc_endpoint_close(ep);
    return rc;
}
```

在另一个进程中调用已发布的服务。

```c
int sum(ewokos_addr_t* result) {
    ipc_conn_t conn;
    int rc = ipc_connect("example.sum", &conn);
    if (rc) return rc;
    rc = ipc_call_scalar(conn, 1, 20, 22, 0, 0, result);
    ipc_disconnect(conn);
    return rc;
}
```

### 队列与回复语义

- `ipc_send_scalar()` 等待入队，成功仅代表内核已接收。队列满时 `ipc_try_send()` 返回 `IPC_MSG_AGAIN`。单向消息的回复令牌为零。
- `ipc_receive()` 等待消息，`ipc_try_receive()` 在空队列上返回 `IPC_MSG_AGAIN`。FIFO 按成功入队顺序排列，多个等待者之间不保证先来先服务。信封中的发送方任务 PID 和 UUID 由内核填写。
- `ipc_call_scalar()` 入队后只等待该次回复。它和异步调用共用事务配额。同一地址空间的同步自调用返回 `IPC_MSG_SELF`。只有实际接收的任务能使用一次性回复令牌。回复可以是任意机器字，错误通过函数返回值报告。
- `ipc_disconnect()` 关闭连接，不撤回已接收的消息。`ipc_endpoint_close()` 丢弃未消费的消息，移除发布名，使旧连接失效。服务进程退出或成功 exec 同样关闭端点。接收线程退出会中止它尚未回复的调用。已提交的回复仍可由调用者取走。
- 发送任务退出会撤销尚未交付的同步调用，已入队的单向通知保留。若同步请求已经交付，退出不会撤销业务副作用。
- 未指定截止时间的阻塞操作可以无限等待。对端存活但不响应时会持续等待。不要持锁跨服务同步调用，也不要在注入的中断、信号或旧式单任务 IPC 回调中使用邮箱，这些上下文返回 `IPC_MSG_BUSY`。

### 范围与限制

端点按需分配，容量 1 至 64 条。系统最多 64 个端点，每个地址空间最多 8 个端点和 64 个连接。线程共享本地址空间的句柄，fork 后子进程需要重新连接。名称为 1 至 31 字节，位于独立的全局公开命名空间，先发布者占用。名称不认证服务身份，内存借用与能力传递另见 9.14 和 9.15。句柄和回复令牌在本次启动内不复用。

### 验证

重新编译用户空间和内核，在 QEMU 的 shell 中执行 `/bin/msgtest`。测试通过时输出 `msgtest: PASS`。它使用真实父子进程，覆盖小容量队列反复回绕、非阻塞空满、句柄归属、重复回复、端点关闭、服务退出和已提交回复的保留。

## 9.12 异步事务、截止时间和合并接收

一个任务可以向同一服务或多个服务发出多笔标量请求。客户端用 `ipc_ticket_t` 收取结果，服务端用信封中的 `ipc_reply_t` 回复。两个值关联同一笔内核事务，但内核分别校验调用任务和实际接收任务。其他线程即使知道票据值也不能代收、取消或回复。

### 同时查询两个服务

```c
#include <ewoksys/ipc_msg.h>
#include <ewoksys/kernel_tic.h>

int query_pair(ipc_conn_t a, ipc_conn_t b, ewokos_addr_t values[2]) {
    uint64_t now;
    if (kernel_tic(NULL, &now) != 0)
        return IPC_MSG_INVALID;
    uint64_t deadline = now + 100000;  /* 两笔请求共用 100 ms */
    ipc_message_t query = {.opcode = 1};
    ipc_ticket_t first, second;
    int rc = ipc_call_async_until(a, &query, deadline, &first);
    if (rc) return rc;
    rc = ipc_call_async_until(b, &query, deadline, &second);
    if (rc) {
        if (ipc_cancel(first) == IPC_MSG_BUSY)
            ipc_try_wait(first, &values[0]);
        return rc;
    }
    int rb = ipc_wait(second, &values[1], deadline);
    int ra = ipc_wait(first, &values[0], deadline);
    return ra ? ra : rb;
}
```

- `ipc_call_async(conn, &msg, &ticket)` 和 `ipc_call_async_until()` 只尝试入队一次。队列满返回 `IPC_MSG_AGAIN`，没有创建票据。成功后按票据收取结果。重新提交会产生新请求，应用层应自行处理业务去重。
- `ipc_call_until(conn, &msg, deadline, &value)` 在队列满时阻塞，等待入队和等待回复共用一个绝对截止时间。入队后，唤醒重试只查询原事务。超过截止时间的排队请求不会再投递。
- 所有截止时间都是 `kernel_tic(NULL, &now)` 返回的启动后微秒数，0 表示无限期。内核按时钟 tick 判定到期，实际恢复执行还受调度延迟影响。已提交的回复优先保留，即使客户端在截止时间后才取回。
- `ipc_wait(ticket, &value, deadline)` 可以缩短事务的剩余期限。超时会终止事务并消费票据。只想检查进度时用 `ipc_try_wait()`，返回 `IPC_MSG_AGAIN` 时票据仍有效。
- 每个任务最多持有 16 笔事务，全系统最多 512 笔，达到上限返回 `IPC_MSG_LIMIT`。已完成或已超时但尚未收取的结果也占配额。调用任务退出时内核清理剩余事务。

### 取消与迟到回复

| `ipc_cancel(ticket)` 返回值 | 含义 |
|---|---|
| 0 | 已从 FIFO 撤回，其他消息顺序不变 |
| `IPC_MSG_DELIVERED` | 已经交付，服务端可能仍在执行。内核放弃回复，业务副作用仍可能发生 |
| `IPC_MSG_BUSY` | 回复已提交，仍须取回结果 |
| `IPC_MSG_TIMEOUT` | 事务已超时，本次调用消费超时结果 |
| `IPC_MSG_CLOSED` | 票据已失效或对端已经关闭 |
| `IPC_MSG_DENIED` | 票据属于其他任务 |

服务端对已取消、超时或已回复的令牌再次回复会得到 `IPC_MSG_CLOSED`。超时不说明操作一定没有执行。外部写入等操作应使用业务请求号确认结果。

### 合并回复与接收

`ipc_reply_receive(ep, current.reply, value, &next)` 在同一次系统调用内提交回复并接收下一条消息。若队列为空，内核先登记等待，再提交回复。唤醒后用户库只重试接收，避免重复回复。若登记等待时内存不足，原回复令牌仍有效。若等待期间端点被关闭，接收可能失败，先前提交的回复仍有效。遇到失效的旧令牌，服务端应改用 `ipc_receive()` 继续接收。

### 与现有驱动的关系

`/bin/msgtest` 中的双端点测试模拟同一调度线程同时访问快慢两个服务，验证快服务的回复可独立收取，以及关闭慢服务时未交付和已交付请求都能结束。真实 `vfsd/driver_async.c` 的目录查询还要传递 `fsinfo_t` 和变长目录列表，第六阶段已接入组合消息并为较大列表保留原有 `proto_t` 协议，详见 9.16。

## 9.13 IPC 内存对象

`<ewoksys/ipc_buffer.h>` 提供进程私有、由内核管理的缓冲区。缓冲区拥有独立的物理页，用户态看到一段连续、按页对齐的虚拟地址。分配时内核清零每个物理页，包括最后一页中请求范围以外的部分。物理页可以分散，使用普通 CPU 缓存属性。需要设备可访问的连续物理内存时仍应使用 DMA 接口。

### 分配、取消映射和只读重映射

```c
#include <ewoksys/ipc_buffer.h>

int buffer_example(void) {
    ipc_buffer_t buf;
    int rc = ipc_buffer_alloc(65537, &buf);
    if (rc) return rc;
    ipc_mem_t handle = buf.handle;
    ((unsigned char*)buf.addr)[65536] = 42;

    rc = ipc_buffer_unmap(handle);
    if (!rc) {
        /* 此时旧的 buf.addr 已经失效。重新映射保留原有内容。 */
        rc = ipc_buffer_map(handle, IPC_BUFFER_READ, &buf);
        if (!rc && ((const unsigned char*)buf.addr)[65536] != 42)
            rc = IPC_MSG_INVALID;
    }
    int released = ipc_buffer_free(handle);
    return rc ? rc : released;
}
```

| 操作 | 结果 |
|---|---|
| `ipc_buffer_alloc(size, &buf)` | 创建对象并建立读写映射，初始 `map_refs` 为 1 |
| `ipc_buffer_info(handle, &buf)` | 返回描述符快照，不增加引用。没有映射时 `addr` 为空，`rights` 和 `map_refs` 为 0 |
| `ipc_buffer_map(handle, rights, &buf)` | 只接受 `IPC_BUFFER_READ` 或 `IPC_BUFFER_RW`。相同权限复用地址并增加引用，已有映射的权限不同时返回 `IPC_MSG_BUSY` |
| `ipc_buffer_unmap(handle)` | 减少一次映射引用。最后一次解除映射时撤销页表项并刷新 TLB，保留物理页和虚拟地址范围 |
| `ipc_buffer_free(handle)` | 释放对象及其至多一个剩余映射。存在多个映射引用时返回 `IPC_MSG_BUSY`。旧句柄之后返回 `IPC_MSG_CLOSED` |

`size` 是请求字节数，`capacity` 按当前内核页面大小向上取整。应用应使用 `size` 确定有效范围。复制描述符不会增加引用。使用完视图后丢弃旧指针，不能依赖该地址一直空闲。同一进程的线程共享句柄和页表，调用方需同步访问与释放。只读约束作用于当前映射，所有者解除全部映射后可以重新申请读写映射。

### 所有权和内存回收

每个地址空间最多 64 个对象，每个对象最多 16 MiB，所有对象的物理页合计最多 64 MiB。未映射的页仍计入限额。达到配额返回 `IPC_MSG_LIMIT`，物理页、页表或可用虚拟空间不足时返回 `IPC_MSG_NOMEM`。申请途中失败会撤掉已建立的对象映射，回收已取得的后备页。

- 内核用所属地址空间的对象表解析句柄。线程退出不释放整个进程的对象。`fork` 后子进程不继承对象或映射。成功替换进程映像及进程回收时统一释放。
- IPC 和普通匿名映射共用虚拟地址窗口。IPC 对象按 64 KiB 槽位保留虚拟空间，只为实际需要的页分配物理内存。匿名映射的复制、改权限和回收逻辑与 IPC 独立。
- 句柄没有跨进程授权效果。通过标量消息发送句柄数值不会让接收方获得访问权。跨进程借用和所有权转移分别见 9.14 和 9.15。长期注册与 DMA 固定见 9.25。

在重新编译内核及基础用户空间后执行 `/bin/buftest`。测试覆盖多页读写、只读映射、线程引用、匿名映射共存、fork 隔离、exec 清理、旧句柄和配额。空闲物理内存不足 128 MiB 时跳过大容量配额测试。也可执行 `/bin/msgtest` 回归验证前两阶段的消息接口。

## 9.14 随消息借用内存页

第四阶段提供只读借用 `IPC_MSG_BORROW` 和可写借用 `IPC_MSG_BORROW_MUT`。两者都独占整个 IPC 内存对象。内核通过切换同一组物理页的映射传递数据，邮箱只存放消息元数据。发送方保留所有权，接收方只能获得临时视图。原有标量消息的布局和调用方式保持不变。

### 同步调用

下面的客户端把已有读写缓冲区 `b` 借给服务端修改。双方包含 `<ewoksys/ipc_buffer.h>` 和 `<ewoksys/ipc_msg.h>`。

```c
ewokos_addr_t result;
int rc = ipc_lend_mut(conn, 21, b.handle, 0, &result);
if (rc == 0) {
    /* 原地址已恢复，可以读取服务端写入的内容。 */
    unsigned char value = ((unsigned char*)b.addr)[0];
    printf("%u\n", (unsigned)value);
}
```

服务端在接收循环中处理借用消息。只读调用使用 `ipc_lend`，服务端根据内核给出的权限决定是否写入。

```c
ipc_borrow_view_t view;
if (ipc_borrow_view(&env, &view) == 0) {
    unsigned char* data = view.addr;
    if (view.rights == IPC_BUFFER_RW)
        data[0] = 42;
    return ipc_return_memory(env.reply, data[0]);
}
```

`ipc_return_memory` 通过一次性回复令牌归还映射并返回一个标量。只有取出消息的任务可以回复，也可以使用 `ipc_reply_scalar` 或 `ipc_reply_receive`。合并操作若在提交回复前因下一条消息映射失败而返回错误，旧令牌仍可单独回复。

### 入队、交付和回收

1. 调用方需要恰好一个有效映射引用。只读映射不能申请可写借用。异步接口 `ipc_lend_async(conn, opcode, handle, rights, deadline, &ticket)` 接受 `IPC_BUFFER_READ` 或 `IPC_BUFFER_RW`。截止时间为 `kernel_tic` 的绝对微秒数，零表示不限时。队列满时异步提交返回 `IPC_MSG_AGAIN`，保留原映射。
2. 成功入队时内核撤销发送进程全部线程对该对象的访问，保留地址和原权限。借出期间查询、映射、解除映射、释放或再次借出返回 `IPC_MSG_BUSY`。提交前同步其他线程，将票据和结果放在缓冲区之外。
3. 接收时内核在接收进程中建立临时映射。每个地址空间同时借入最多 64 个对象、合计最多 64 MiB，按整页计算。映射失败会移除该请求并向双方返回错误。接收方应按 `size` 处理数据，物理上整个 `capacity` 都可见，复用前需清除不应外泄的尾部数据。
4. 回复、取消、超时、端点关闭、相关任务退出或成功执行新程序都会结束借用。内核先撤销借入映射并刷新 TLB，再恢复所有者映射。异步调用方使用 `ipc_wait`、`ipc_try_wait` 或 `ipc_cancel` 收尾。取消返回 `IPC_MSG_DELIVERED` 表示已交付，已发生的写入仍然可见。若回复先完成，取消返回 `IPC_MSG_BUSY`，仍须收取结果。

**撤销可以发生在服务端处理期间。** `ipc_borrow_view` 只解码消息，不延长映射寿命。归还后或事务失效后继续解引用可能触发缺页异常或访问已复用的地址。需要持续访问的服务应协调取消时机，避免在处理期间主动取消或设置过短的截止时间。不要在回复后缓存指针。

重新构建内核和基础用户空间后运行 `/bin/lendtest`。它用父子进程验证多页借用、权限、队列满、排队和交付后的取消及超时、迟到回复、端点关闭、进程退出和 exec。配合 `/bin/msgtest`、`/bin/buftest` 验证标量事务与内存对象的兼容性。

## 9.15 转移内存所有权与传递能力

第五阶段为邮箱增加两种交付即完成的消息。接收服务使用 `ipc_endpoint_create_ex(capacity, accepts, &ep)`，按需选择 `IPC_ACCEPT_MOVE`、`IPC_ACCEPT_CAP` 或两者按位或。普通 `ipc_endpoint_create` 创建的端点默认拒绝这两类消息，发送方得到 `IPC_MSG_DENIED`。同一地址空间内的转移返回 `IPC_MSG_SELF`。

| 操作 | 发送方交付后 | 接收方交付后 |
|---|---|---|
| `ipc_move(conn, opcode, handle, deadline)` | 旧句柄、旧指针失效 | 获得同一组物理页、新句柄和读写映射 |
| `ipc_grant(conn, opcode, slot, rights, deadline)` | 保留原能力和权限 | 自己的 CNode 增加一个拥有指定权限的槽位 |

同步接口等待对方取出消息，返回 0 只说明内核交付成功。服务端收到的 `env.reply` 为零，业务结果需要另行传回。异步接口 `ipc_move_async` 和 `ipc_grant_async` 追加一个 `ipc_ticket_t* ticket` 参数，满队列返回 `IPC_MSG_AGAIN`。用 `ipc_wait` 或 `ipc_try_wait` 收取交付结果，成功时标量结果为零。截止时间为绝对内核微秒数，零表示不限时。

### Move 的提交点

发送者需持有恰好一个读写映射引用。成功入队时暂停整个对象的访问，等待期间不能重新映射、借出或释放。先同步其他线程，并把票据保存在对象以外。整个对象连同页尾都会交付，发送前应清除不应传递的数据。

收到 `IPC_MSG_MOVE` 时，内核已检查接收方的对象数、物理页配额和地址空间，完成新映射并把对象移入接收方列表。接收方调用 `ipc_moved_buffer` 获取描述符，不增加映射引用，可继续映射、借出、转移或释放。交付成功后即使接收方马上退出，资源也由接收方负责回收。

排队中取消、超时或端点关闭时，内核恢复发送方的映射。接收方配额不足等交付错误会移除失败的队首消息，双方都可观察到错误。已交付后调用 `ipc_cancel` 返回 `IPC_MSG_BUSY`，此时仍需收取结果，所有权不会退回。

### 传递 CNode 能力

`ipc_grant` 使用现有 `<ewoksys/cap.h>` 的能力类型和权限位。源槽位必须具有 `CAP_GRANT`，禁止传递 `CAP_ROOT`。权限参数必须是源权限的非空子集，显式包含 `CAP_GRANT` 才允许继续转授。内核入队时按值保存对象标识和削减后的权限。源槽位之后被释放或复用都不会替换在途能力。需要撤回时应取消未交付的票据，已交付的副本独立存在。

接收方可按以下方式检查并释放收到的资源。这里假定 `env` 已由 `ipc_receive` 成功填充。

```c
if (env.msg.type == IPC_MSG_MOVE) {
    ipc_buffer_t b;
    if (ipc_moved_buffer(&env, &b) == 0) {
        /* 仅处理 b.size 个有效字节。 */
        ipc_buffer_free(b.handle);
    }
} else if (env.msg.type == IPC_MSG_CAP) {
    uint32_t slot = env.msg.args[0];  /* 槽位 0 也有效 */
    cap_info_t info;
    if (cap_get(slot, &info) == 0) {
        /* 核对 info.cap.type、rights 和 obj 后使用。 */
        cap_revoke(slot);
    }
}
```

`IPC_MSG_CAP` 的 `args[1]` 和 `args[2]` 分别给出能力类型与权限。接收时 CNode 已生效，进程内线程共享它。公开端点启用转移后，任意能连接的客户端都可提交符合条件的资源。服务应限制接收范围并及时释放不用的对象或槽位。进程类能力沿用 PID 与 UUID 校验，交付不会延长目标进程寿命。

### 回归测试

在具有 `CAP_ROOT` 的测试环境中执行 `/bin/movetest`。测试需要创建初始能力，随后主动放弃根权限验证转授。它覆盖多页移动、旧地址和句柄失效、取消、超时、关闭、队列满、配额回滚、槽位复用、权限削减和 CNode 满后恢复。无需修改生产启动策略。与 `/bin/lendtest`、`/bin/buftest`、`/bin/msgtest` 一起运行可验证前四阶段。

## 9.16 自适应 I/O 路由

第六阶段把现有 `read()`、`write()`、`dev_read_block()` 接入 libewoksys 的 [IPC Router](../../system/basic/libc/libewoksys/ewoksys/src/ipc_router.c)。POSIX 调用者保留原缓冲区所有权，路由器不会把普通写入隐式转换成 Move。原生 Move 和能力传递仍是显式操作。此处没有新增 POSIX 消息队列或 AIO 接口。

### 选择与回退

| 条件 | 决策 |
|---|---|
| 管道 | 保留持久共享环形缓冲区和原有唤醒协议 |
| 普通设备读写满足原 DMA 检查且至少 4 MiB | 保留 DMA 直传 |
| 服务支持内联并且请求可放入数据区 | 请求头和小数据一起传输，读操作在回复中携带数据 |
| 独占 I/O 对象、服务支持借用 | 读操作提供可写视图，写操作提供只读视图，初始阈值 16 KiB |
| 旧服务、普通内存或新路径提交前失败 | 原协议按读大于 256 B、写至少 256 B 选择复用 SHM，其余使用 Proto，普通 SHM 单次上限 1 MiB |
| 块读取 | 支持时可内联或借用，其他情况保留临时 SHM |

应用传给 `read` 的任意指针都可能与其他数据共享一个页面。路由器只对 `io_alloc` 分配的对象启用独占借用，并检查地址、请求长度、读写权限、映射引用数。调用方承诺整个同步请求期间不并发访问或释放对象，包括其他线程。子进程不继承父进程的 I/O 对象。使用 `io_free` 释放，不能与 `free`、手动解除映射、Move 或手动销毁混用。

```c
#include <ewoksys/ipc_router.h>
#include <unistd.h>

int consume_block(int fd) {
    void* buf = io_alloc(32768);
    if (!buf)
        return -1;
    ssize_t n = read(fd, buf, 32768);
    /* 这里只能使用实际读到的 n 个字节。 */
    io_free(buf);
    return (int)n;
}
```

每个进程最多缓存 4 个容量不超过 1 MiB 的空闲对象，空闲时解除映射，复用时清零整页。缓存对象仍占 IPC 对象配额。对于会被借给服务端的缓冲区，整个页尾都可见，不要在里面存放其他数据。

只有提交前确认未交付才允许读写回退。成功入队后遇到端点关闭、回复错误或短读写均直接报告结果，绝不重放写入。原协议与新协议并存时，调用方仍应自行同步需要顺序的并发请求。

### 服务协商和组合消息

- `ipc_advertise` 将一个未命名端点绑定到当前进程，每个进程至多一个。客户端用 `ipc_resolve` 按 PID 请求版本、实例 UUID、特性和连接。路由缓存按 fd 索引，内核逐次确认连接仍属于当前服务实例。重启会使旧连接失效。需要身份连续性的调用方还应比较 UUID。
- 特性描述协议支持范围。端点可指定 `IPC_SERVICE_PRIVATE`，内核在连接和发送时检查 `CAP_EP` 的 `CAP_X` 权限，也遵守旧服务的 `IPC_CAP_CHECK`。文件权限和资源范围仍由驱动检查。
- `ipc_packet_t` 包含操作码、最多 512 字节的内联数据以及可选的一个内存对象。设备协议头占用其中一部分，实际小数据上限是 `IPC_IO_INLINE_MAX`。调用方将结构清零，设置 `length`、数据和可选的 `handle`、`rights`，再调用 `ipc_packet_submit`。成功后 `env.reply` 是票据。接收方用 `ipc_packet_receive` 取出并通过 `ipc_packet_reply` 返回可变长度结果。调用方用 `ipc_packet_wait` 取回结果，函数返回值描述传输状态，`result` 是业务结果。
- `ipc_wait_any` 一次最多等待 16 个票据或端点。每个索引恰好填写一个来源。返回首个就绪或已关闭的索引，等待截止时间是绝对内核微秒数，零表示无限等待。等待本身不消费结果，仍需接收或收取票据。
- **组合消息的借用采用协作取消。** 排队时可取消或超时。交付时带借用的消息停止计时。交付后 `ipc_cancel` 标记取消意图并返回 `IPC_MSG_BUSY`，处理者可在安全点查询 `ipc_packet_cancel_pending` 并回复。即使发送者退出或端点关闭，活跃视图仍保留至处理者回复或退出。若处理者一直不归还，资源可能长期占用。需要限制等待时间的调用者应使用 WaitSet 并另行安排收尾。9.14 的旧借用接口仍保留立即撤销行为。

### 实际接入范围

并发驱动在 `device_run` 前显式调用 `device_enable_router`，接收线程沿用设备回调。根文件系统 sdfsd 支持文件读写和目录查询，netd 支持设备读写，usbhostd 支持输入数据的内联读取。PNG 文件加载使用 32 KiB 可复用 I/O 缓冲区，分配失败时继续使用流式读取。现有设备 DMA、管道和窗口共享像素的实现保留。

vfsd 对可信且支持该协议的挂载服务先尝试小目录查询，在原有驱动等待预算内用 WaitSet 等待。收到明确的列表过大提示后，使用剩余预算查询旧格式的变长目录列表。原有驱动隔离、每驱动线程及不可信服务预算仍然生效。

### 采样与验证

内联与原小消息路径、4 KiB 至 1 MiB 独占缓冲区的 SHM 与借用路径可以动态选择。按连接、读写方向和大小区间保存最近成本。每种候选至少采集 4 个完整成功样本，较快路径超过约 12.5% 的切换门槛后才改变偏好，每 32 次重新尝试另一条路径。每次请求只执行一次，采样包含驱动等待时间。该策略可能受负载波动影响，不保证全局最优。可调用 `ipc_router_threshold` 重设进程的初始借用阈值和学习记录。

- `ipc_router_stats` 返回进程级路由计数，`/bin/ipcstat` 展示本次启动以来的内核组合消息总量。统计为 32 位计数，可能回绕。
- `/bin/ipcbench [文件]` 重复读取不少于 64 KiB 的可读文件，默认使用 `/bin/msgtest`，报告中位数、最大耗时和各路径的命中次数。它测量的是重复文件读取，不代表裸 IPC、DMA 或真实硬件的峰值。
- `/bin/routecheck` 验证乱序回复、超时、协作取消、发送端退出、模拟块服务和真实文件读取。若根卷存在可写的 `/route-scratch`，还会创建独占临时文件，验证两种写入、回读与 EOF 后删除。
- 在仓库根目录执行以下命令。脚本仅在临时镜像中给 movetest 提供创建初始能力的权限，禁用模拟网络，退出后删除镜像。需要 AArch64 交叉工具链、Python 3、mke2fs 和 qemu-system-aarch64。

```sh
make -C porting.qemu/system -j6 basic
python3 porting.qemu/test_ipc_router.py --matrix
```

矩阵强制构建 1 GiB 内存的 4 KiB、64 KiB 和 16 KiB 内核，16 KiB 还验证单核。已有对应的 16 KiB 内核与基础用户空间时，可省略 `--matrix` 运行一次四核测试。

## 9.17 POSIX IPC 兼容层

第七阶段提供一组可移植接口。应用根据通信语义选择入口。普通文件的异步读写沿用第六阶段的路由策略。套接字和消息队列由内核维护，按值复制，不会隐式转移调用方的页或能力。

| 场景 | 接口 | 行为 |
| --- | --- | --- |
| 多个生产者提交有优先级的任务 | `<mqueue.h>` 的 `mq_*` | 高优先级先取，同优先级先进先出，收发各保留一条消息边界 |
| 事件循环同时处理多类事件 | `<ewoksys/posix_ipc.h>` 的 `ipc_wait_sources` | 按项返回 `revents`，调用方自行取消息、领取回复或收集结果 |
| 后台读取文件、写入后刷新 | `<aio.h>` 的 `aio_*` 和 `lio_listio` | 每进程按需启动一个工作线程，顺序执行，最多保留 32 项未领取请求 |
| 父子进程双向通信、本地服务 | `<sys/un.h>`、`<sys/socket.h>`，链接 `-lsocket` | `socketpair` 支持流和数据报，具名服务支持流，运行时无需 netd |

### 队列与通知

名称形如 `/jobs`，斜杠后不可再含斜杠，全名最多 107 字节。创建时应用 umask，按所有者、组和其他用户检查打开权限。每个队列最多 64 条，每条上限 8192 字节，优先级 0 到 32767。默认容量为 10 条。缓冲区小于 `mq_msgsize` 时接收返回 `EMSGSIZE` 并保留队首。队列满或空时，非阻塞调用返回 `EAGAIN`，限时收发接受 `CLOCK_REALTIME` 绝对时间。

`mq_unlink` 释放名称，旧描述符可继续读写，最后一个描述符关闭后释放已取消命名的对象。仍有名称的队列可跨进程退出保留。fork 继承打开描述及其非阻塞状态，exec 清理队列句柄。`mqd_t` 只交给队列接口和等待源使用。

`mq_notify` 支持单次空转非空通知，可选 `SIGEV_NONE` 或 `SIGEV_THREAD`。当前内核没有携带 sigval 的信号投递，`SIGEV_SIGNAL` 返回 `ENOTSUP`。线程属性未应用。存在阻塞接收者时仍可能触发通知，应用应在回调中使用非阻塞接收并处理 `EAGAIN`。

### 等待和完成

```c
ipc_source_t sources[] = {
    {.type=IPC_SOURCE_QUEUE, .source.queue=jobs, .events=POLLIN},
    {.type=IPC_SOURCE_FD, .source.fd=fd, .events=POLLIN},
    {.type=IPC_SOURCE_AIO, .source.aio=&request, .events=POLLIN}
};
int ready = ipc_wait_sources(sources, 3, 500);
```

超时单位为毫秒，0 立即检查，负值无限等待。返回就绪项数，超时返回 0，错误返回 -1。还支持 `IPC_SOURCE_TICKET` 和 `IPC_SOURCE_ENDPOINT`，沿用原始票据的任务归属。内核在检查前记录变化序号，睡眠前再次核对，避免在检查与入睡之间丢失唤醒。唤醒会让共享等待通道上的其他任务重新检查条件。普通 VFS 描述符使用独立的事件通道，第七阶段混合等待时每隔最多 2 ms 计划一次复查，第八阶段改为事件通知。仅对普通描述符调用 poll 时沿用原路径。

异步文件请求将 `aio_reqprio` 置 0。控制块、缓冲区和文件描述符应保留至操作完成。用 `aio_error` 查看进度，`aio_suspend` 接受相对时间，完成后用 `aio_return` 领取一次结果。取消只撤销排队中的操作。列表支持 WAIT 和 NOWAIT，整批通知仅支持 SIGEV_NONE。文件定位沿用 libc 的 pread/pwrite 模拟，同一文件描述符上并发的普通 seek/read/write 仍需调用方协调。

### 本地套接字和资源边界

具名流使用内核名称表，名称按原始字节匹配，不创建文件系统节点，关闭最后一个绑定描述符后可重新绑定。监听积压上限 32。流接收窗口 16 KiB，写入可能返回短计数。数据报向量收发保留边界，截断通过 `MSG_TRUNC` 报告。支持 `MSG_PEEK`、`MSG_DONTWAIT`、半关闭和 dup。暂不支持具名数据报、SCM_RIGHTS、MSG_WAITALL 和跨 exec 保留连接。libc 用 /dev/null 预留 VFS 描述符，数据在内核套接字之间传递，依赖底层文件类型的工具可能看到占位设备。

队列和本地套接字共享 256 个内核对象、每地址空间 192 个句柄，以及 4 MiB 消息存储预算（含消息头）。本地套接字还占用普通描述符配额。大块数据需要显式借用或转移时，仍可使用前几节的原生 IPC。

上节回归脚本会编译 unixsocktest 并复制进临时镜像。posixtest 验证消息队列与 AIO，routecheck 覆盖管道和票据混合等待，unixsocktest 在禁网环境验证本地连接。内核和 libc 需一起重建。

## 9.18 Phase 8 自适应传输和显式零拷贝

第八阶段保留第七阶段的 POSIX 调用方式。普通收发仍然复制调用方指定的字节，立即复用发送缓冲区是安全的。应用若能移交内存所有权或直接处理环形缓冲区，可选用 `<ewoksys/posix_ipc.h>` 中的扩展。

### 路由规则

| 操作 | 初始选择 | 运行时约束 |
| --- | --- | --- |
| 消息队列 | 小于 1024 字节随队列项保存，较大消息用 IPC 共享页 | 保持优先级与同级 FIFO。共享页不足时尝试紧凑复制 |
| Unix 流 | 小于 4096 字节使用普通队列，较大写入按方向延迟分配 16 KiB 环 | 当前方向排空前不切换，保证顺序。已映射的环在视图关闭前保留 |
| Unix 数据报 | 整条消息保存 | 不拆分边界，接收端仍可用 MSG_TRUNC 检测截断 |
| AIO 普通文件 | 按驱动协商结果提交 inline 或借页包 | 写入和刷新按提交顺序执行，设备未支持或未接收请求时走兼容路径 |

队列和流的普通发送按进程、句柄和长度分桶，至多缓存 16 组句柄。512 字节以内不试探，较大请求优先使用初始选择。每条可行路径收集 4 次完整成功的发送耗时，以后每 32 次尝试一次另一条路径。新样本占移动平均的 1/8，另一条路径快超过 12.5% 才切换。只采集实际调用，排除阻塞等待和短写。不会为了比较速度而重复发送。学习目标是发送耗时，消费端延迟和端到端吞吐需另测。页按实际页大小计入 4 MiB 预算，低内存时可退回复制。

`ipc_router_stats` 的 INLINE 统计短消息，PROTO 包含较大的普通复制，SHM 包含共享页，RING 包含管道和本地流。统计按进程汇总，建议在负载前后做差。用户空间没有固定的最佳阈值，QEMU 计时也不能当作真机基准。

### 消息页所有权

已有非空消息队列描述符 `q` 时可按下面的方式传递一个独立的 IPC 缓冲区。队列的 mq_msgsize 至少为 4096。

```c
ipc_buffer_t b;
if (ipc_buffer_alloc(4096, &b) == 0) {
    memset(b.addr, 0x5a, b.size);
    if (ipc_mq_move(q, b.handle, b.size, 3) < 0)
        ipc_buffer_free(b.handle);
    /* 成功后发送方不能再访问 b.addr 或使用 b.handle。 */
}
```

接收进程使用新句柄，并负责释放。

```c
ipc_buffer_t b;
unsigned priority;
if (ipc_mq_take(q, &b, &priority) == 0) {
    process_bytes(b.addr, b.size);
    ipc_buffer_free(b.handle);
}
```

move 只接受 ipc_buffer_alloc 创建的完整独占可写对象。不要传入 io_alloc 池管理的对象。内核先预留队列项，再撤销旧映射并清零末页填充。失败时原对象仍归发送方。take 在映射成功后出队，地址空间或配额不足时原消息留在队首。两端均使用扩展时无需复制有效载荷。也可以混用 mq_send 和 mq_receive，take 遇到普通复制消息会创建页并复制，零长度消息由 mq_receive 收取。

### 直接读取流

`ipc_stream_view(fd, &ptr)` 返回从读游标到环尾之间的连续可读字节数，0 表示 EOF。使用 `ipc_stream_consume(fd, ptr, n)` 前进 n 字节。跨环尾时分两次处理。返回 ENOTSUP 表示当前方向仍有普通队列数据，调用 read 排空。映射只读，内核持有读写游标。调用方需独占读取，同一连接的其他线程和重复描述符在视图使用期间不可读取消费。视图在消费、读取或关闭后不再有效。fork 后子进程要重新取得视图。映射只在首次访问时建立，关闭对应描述符或退出时撤销。

### 票据与通知

AIO 由同一调度线程调用 ipc_router_begin 和 ipc_router_finish，最多同时持有 16 个读票据，按就绪顺序收集。写入与 fsync 等待之前的读完成。每进程未领取请求仍限制为 32 个。已提交的请求不会因回复异常被重放。普通大缓冲区、追加写和未协商设备仍可经过原同步接口。ipc_aio_ticket_count 返回该进程直接提交成功的 AIO 票据数。

混合等待移除了 2 ms 周期复查。vfsd 发布节点事件、共享管道读写和关闭、AIO 完成及消息状态变化都会通知内核等待通道。等待者在探测之前读取序号，睡眠前由内核原子比较。只有显式超时会设置截止时间。第八阶段通道按变化广播，第九阶段增加按源过滤。驱动改变就绪状态后必须发布 VFS 事件。普通文件描述符单独使用 poll 时仍遵循 VFS 原有策略。

在 9.16 节的矩阵脚本中，posixtest 检查两条传输路径的真实采样、消息移交失败回滚、跨进程取页和尾部清零、管道唤醒及原生 AIO 计数。unixsocktest 检查环形回绕、短写、背压、窥视、跨进程只读视图和消费边界。

## 9.19 Phase 9 性能与稳定性

### 页池、配额与故障回收

传输层把不再映射的消息页和环形缓冲页放回内核页池。最多保留 512 KiB，按页大小分别可容纳 128、32 或 8 页。再次分配时先清零。低内存时在传输分配或释放路径回收缓存，也可通过 `ipc_transport_trim()` 主动释放全部空闲页。已交给接收进程的页由该进程的 IPC 缓冲区配额管理。

队列与套接字共享 4 MiB 活跃数据预算，每个对象创建者 UID 最多承担 2 MiB。计费包括队列项头部、复制内容和按实际页取整的共享页。服务器接收缓冲按对应端点创建者计算。命名队列在关闭后依照 POSIX 语义继续存在，临时队列应在创建后立即 unlink。最后一个描述符关闭、进程异常退出或 exec 都会清理失去引用的对象。配额不足时普通发送可退回较紧凑的路径，仍放不下时返回 ENOMEM。显式 move 在扣费和预留成功前保留原映射。

`/bin/ipcstat` 以及 `ipc_transport_stats()` 可读取以下指标。

- objects、handles、queued、live、uid 和 peak 分别是对象数、描述符数、排队项数、当前活跃字节、当前用户活跃字节和全局峰值。
- cached 统计空闲缓存，hits、misses、trimmed 按页累计。denied 表示预算拒绝次数。
- audit_errors 通过重新遍历活动对象核对计费、消息数和有效载荷长度。它能发现记账不一致。仍有合法引用的长期积压需结合工作负载前后的快照判断。
- grow、shrink、watches、delivered 和 filtered 分别统计扩缩容、订阅、匹配唤醒以及跳过的不匹配等待项。

### 等待与流量变化

等待者把事件类型、对象标识和方向掩码交给内核。描述符转换为稳定对象编号，重复打开和 fork 继承都能收到同一对象的变化。票据按任务校验，AIO 以地址空间和控制块地址区分，管道两端共用环的节点标识。内核仍在入睡之前核对变化序号，在持锁状态下复制订阅集合。发生变化时扫描等待项，只唤醒匹配者。多个消费者竞争同一消息时仍要复查条件。第七阶段的旧无筛选等待接口保留兼容行为。

本地流每个方向初始为 16 KiB。写满后，下一次排空并继续请求环形传输时尝试扩大一倍，最大 64 KiB。连续四次在排空后写入不超过当前窗口四分之一的数据时尝试减半，最小 16 KiB。未读数据和只读视图会阻止搬迁。扩大失败保留原窗口，写入仍可返回短计数。

### 压力回归与 ARM 基准

运行 9.16 的矩阵脚本会在隔离镜像内启动 `ipcstress`。程序通过三个生产进程和三个消费进程核对 384 条带优先级消息的内容和唯一编号，验证无关队列事件被过滤，再故意用满用户配额并让持有队列的子进程退出。测试比较前后对象、句柄、消息和活跃字节。完整压力模式会占满配额并清空页池，请在独立测试环境使用。

树莓派 5 的交叉构建命令如下。IMAGE 设为空可跳过 KUDA 的 GPU 运算镜像，适用于只验证基础系统 IPC 的 x86 构建主机。

```sh
make -C hardwares/raspi5/kernel ewokos="$PWD" -j6
make -C hardwares/raspi5/system ewokos="$PWD" IMAGE= basic -j6
```

在实际运行上述内核与用户空间的树莓派 5 或 CM5 上，通过串口执行 `/bin/ipcstress --bench` 至少五次，保存完整终端日志。该模式只测试同一进程内 POSIX 队列发送和接收，不施加配额压力。每种载荷预热 12 次，再采样 100 次。用硬件计数器测量一次完整收发，报告纳秒单位的 P50、P95、P99。固定页大小、核心数、频率策略和后台负载。文件 I/O 可单独运行 `/bin/ipcbench`，用 `/bin/ipcstat` 核对资源状态。

```sh
python3 tools/ipc_baseline.py --target raspi5 serial.log > raspi5.json
python3 tools/ipc_baseline.py --target qemu matrix.log > qemu.json
```

工具按设备、架构、核心数、页大小和计时器分组，报告各轮百分位数的中位数。真机模式要求正确的板型、高精度时钟和每组至少五次完整记录。QEMU 数据仅用于回归检查。

## 9.20 Phase 10 系统服务接入

### 进程内切换与性能对照

在需要对照的调用前保存当前模式，调用结束后恢复。切换对本进程各线程后续的设备 Router 选择生效，不改变已提交的票据，也不切换其他服务进程、POSIX 队列或本地 socketpair 的传输方式。

```c
#include <ewoksys/ipc_router.h>

int previous = ipc_router_set_mode(IPC_MODE_LEGACY);
/* 在这里用相同的文件、偏移和长度进行读写 */
ipc_router_set_mode(previous);
```

| 模式 | 选择方式 |
| --- | --- |
| `IPC_MODE_AUTO` | 默认。小请求可内联，普通文件缓冲区达到阈值后可尝试暂存借页。阈值初始为 16 KiB，可通过 `ipc_router_threshold` 修改。 |
| `IPC_MODE_LEGACY` | 跳过设备消息协商，沿用 proto、SHM 或既有 DMA 路径。 |
| `IPC_MODE_PACKET` | 优先使用对端支持的消息路径，仍允许提交前回退。 |

`ipc_router_get_mode()` 读取模式。设置成功返回旧模式，非法值返回 -1 并设置 EINVAL。文件 I/O 在 9.16 的采样区间内分别记录直接借页与暂存借页的耗时。流设备、块设备和目录有独立规则。服务声明 `IPC_IO_STAGE` 后，普通内存才可使用受管暂存对象。写入前复制有效载荷，服务只读。读取后仅复制实际返回的字节数。暂存有复制成本，直接借页仍要求独占且大小完全匹配的 `io_alloc` 对象。

### 服务路径

| 场景 | 行为与兼容性 |
| --- | --- |
| 文件和目录 | sdfsd、ramfsd、usbfat32fsd 接入文件读写。客户端通过 `IPC_IO_LIST` 借给 vfsd 最多 64 KiB 的目录输出区。vfsd 依据发送者和真实节点检查权限，保留驱动隔离。结果过大时允许重新执行只读目录查询。 |
| 网络 | netd 为 `send/recv` 复用读写回调。遇到 `VFS_ERR_RETRY`，阻塞调用等待 fd 就绪，非阻塞调用返回 EAGAIN。保留接收超时处理。携带地址的报文和不支持的标志沿用原控制接口。 |
| 音频 | QEMU virtio-snd 用 `IPC_IO_STREAM` 传递 PCM 数据。原控制接口仍负责配置。设备回调与轮询共享互斥锁，睡眠前解锁。 |
| 窗口 | X 事件出队、事件节点和指针位置使用白名单内联查询。阻塞提交保留共享像素，协商成功后用线程 ID 对应的 `PX_PRESENT` 等待合成完成。异步双缓冲不变。将 x.json 的 `multi_task` 设为 0 可关闭服务端消息通道。 |
| 摄像头 | Orin Nano 和 NX 的 UVC 生产者沿用 v1 双缓冲布局，利用保留字段公布通知能力和奇偶写入序号。camera 复制前后校验序号、帧号和索引，按共享段 ID 等待 `PX_VIDEO`，约 33 ms 后重新检查界面和设备。旧驱动继续定时轮询。 |
| 块设备 | 读写分别用 `IPC_IO_BLOCK` 和 `IPC_IO_BLOCK_WRITE`。sdfsd 与 usbfat32fsd 检查 USB 特性后再向 usbhostd 提交。保留分区偏移、扇区数限制、USB 锁和 BSP 控制接口，未把物理地址传给客户端。 |

事件只是唤醒提示。先取得 epoch，再检查共享状态，最后订阅匹配的事件，以覆盖检查和睡眠之间的竞争。收到唤醒后仍以共享状态为准。驱动通过 `device_route_queries` 注册无输入且结果可内联的命令。只有明确表示尚未执行的拒绝才允许改用原控制接口。事件已出队或写请求已提交后，连接断开和异常应答均不得触发重放。

### 回归与验收

在 9.16 的 AArch64 basic 镜像上运行 `python3 porting.qemu/test_ipc_router.py --matrix`。测试镜像额外挂载临时设备 /dev/teststream。servicecheck 用真实 socket 库和 vdevice 回调检查收发、短读、非阻塞、查询白名单与回退次数。routecheck 检查块写只读授权、两种模式下文件和目录结果以及 RAMFS 暂存读写。ipcstress 验证同一 ID 的两类帧事件互相隔离。

`/bin/ipcbench` 末尾按 AUTO、LEGACY、PACKET 各执行 32 次 32 KiB 文件读取，分别报告堆内存和受管对象的中位数、最大耗时与路径计数。应同时检查实际命中次数。模拟器结果不能推断真机吞吐。网卡收发、USB 介质写回、声卡播放录音、窗口合成和摄像头连续采集还需要相应设备的端到端验收。构建摄像头时需同步更新 hardwares 与 projects 子模块。

## 9.21 Phase 11 同核标量 RPC 快路径

同步短请求可直接使用 `ipc_call_scalar`，它调用 `ipc_fast_call`。服务端继续使用 `ipc_receive` 和 `ipc_reply_scalar` 或 `ipc_reply_receive`。内核和 libewoksys 需配套构建。AArch64 支持寄存器会合，其他架构保留 CALL 和 WAIT。带截止时间、异步提交、借页、能力传递和 Packet 各自保留原有协议。

### AArch64 寄存器约定

| 操作 | 参数与结果 |
|---|---|
| REG_CALL | x0 为 SYS_IPC_MSG，x1 为 EWOK_MB_REG_CALL，x2 为连接，x3 为操作码，x4 到 x7 为四个机器字 |
| REG_RECV 和 REG_REPLY_RECV | x2 为端点，x3 为信封地址。直接交付时 x0 为 1，x1 为回复票据，x2 和 x3 为发送方 PID 和 UUID，x4 为操作码，x5 到 x8 为四个参数。普通出队时 x0 为 0，数据在信封内 |
| REG_REPLY | x2 为票据，x3 为结果。直接回复时调用者恢复后 x0 为 0，x1 为结果 |

端点队列为空、接收线程已在寄存器接收操作中阻塞、双方同核同优先级时，内核才考虑直接交付。还需检查调用者的同步槽、待处理唤醒和就绪队首优先级。命中后把请求写入接收线程的上下文，阻塞调用者并切换到接收线程。回复时检查调用者仍在等待对应票据，写回结果并唤醒，返回客户端由调度器决定。

队列已有请求、跨核或无法直接交付时，内核可从寄存器构造请求入队，保持 FIFO。REG_CALL 返回 IPC_MSG_AGAIN 时 x1 已有票据，调用方只能等待该票据。直接切换后若提前唤醒也按此约定收取结果。仅在尚未提交且返回 IPC_MSG_BUSY 时才尝试原 CALL 的阻塞路径。

### 对象与 Packet

端点、连接和票据各有 128 桶哈希索引，查找时比对完整标识并保留原有权限校验。每个线程内嵌一个同步调用槽。额外调用对象、Packet 和无事件键的等待对象各最多缓存 16 个。缓存占用内核内存，哈希碰撞时仍需遍历桶内链表。

`ipc_packet_reply_receive(ep, &pkt)` 复用同一缓冲区。回复提交时清除旧的 `env.reply`，下一次接收成功后填入新票据。若需阻塞，库只重试接收。调用方应使用在借页归还后仍有效的缓冲区。收发仅复制头部与有效载荷，`data[length]` 及后续字节没有清零保证。vdevice 已使用该接口。

### 测量与回归

运行 `python3 porting.qemu/test_ipc_router.py --matrix`，或在系统内运行 `/bin/fastbench`。服务端绑定核 0，客户端先绑定核 0，多核时再绑定核 1。对同一服务端比较原 CALL 加 WAIT 与自动路径。每组预热 12 次，再取 100 次往返的 P50、P95 和 P99。direct、replies 和 remote 为含预热的全系统计数差值，remote 只统计匹配到异核等待者的情况。应在空闲环境下测量，避免其他客户端影响计数。

`ipc_fast_stats` 与 `/bin/ipcstat` 可用于检查命中情况。match_ticks 累计成功会合到切换前的时间，service_ticks 从切换前持续到处理寄存器回复，包含调度和用户态服务，reply_ticks 包含结果交付与票据回收。累计值除以 frequency 得到秒数。发生回退时各段样本数可能不同，端到端延迟以客户端计时为准。QEMU 数据仅用于回归，实际收益需在目标硬件上验证。

## 9.22 Phase 12 同步 RPC 调度与预算

本节更新 9.21 的同优先级限制、回复方向和跨核路径。原有标量 API 继续可用。新增接口声明在 `<ewoksys/ipc_msg.h>` 中，内核与 libewoksys 一起构建。

### 同核回复与跨核交付

在 AArch64 上，服务端回复时会检查客户端的阻塞状态、寄存器帧和票据。双方同核、没有更紧急的就绪队首、服务线程可切换时，内核直接恢复客户端。普通回复把服务线程放回就绪队列。如果 `ipc_reply_receive` 已登记下一次等待，服务线程直接阻塞，恢复后仅重试接收。如果下一条消息已经出队，则继续运行服务线程。高频循环建议优先使用合并操作，避免客户端发起下一次调用时服务端仍未进入接收状态。

队列为空且异核接收线程已在寄存器接收中阻塞时，内核可直接填充其保存的寄存器帧，发布就绪状态并通过现有的核间中断唤醒目标核。回复可对等待原票据的客户端做同样处理。目标核仍由本核调度器选择线程。条件不满足时继续使用 FIFO 或票据收取，已接受的请求不会重发。

### 服务线程亲和性

| API | 行为 |
|---|---|
| `ipc_server_bind(ep, core)` | 端点所属进程的调用线程绑定到指定可用核，成功后发布端点的首选核 |
| `ipc_follow_service(conn)` | 客户端主动绑定到首选核，未发布时返回 IPC_MSG_DENIED |

两者成功时返回核号，核 1 及以上也表示成功。只迁移发起操作的线程。端点记录最后一次发布的核号，服务线程改用其他方式迁移或换班后需重新发布。单个串行服务可以让高频调用方跟随，计算密集型服务宜保留并行度。

### 优先级继承和执行预算

优先级数值越小越紧急。同步标量请求记录提交时的有效优先级，交付后服务线程取自身与有效请求中的最高优先级。继承影响唤醒时的排队、优先级计数与直接切换条件。基础优先级由原进程接口管理。异步提交、单向通知和 Packet 不参与继承。

```c
ipc_sched_stats_t state;
ewokos_addr_t value;
int rc = ipc_set_budget(2000);
if (rc == 0)
    rc = ipc_call_donate(conn, opcode, a, b, c, d, &value);
if (rc == 0)
    rc = ipc_sched_stats(&state);
```

- 每线程可通过 `ipc_set_budget` 设置 0 至 10000 微秒的软预算。0 清空余额。出借中重设返回 IPC_MSG_BUSY。普通标量调用不转移余额。
- AArch64 的 `ipc_call_donate` 在成功提交时将可用余额移入该票据。无额度返回 IPC_MSG_LIMIT，队满返回 IPC_MSG_BUSY，其他架构返回 IPC_MSG_DENIED。提交失败不消耗额度。
- 服务线程从接收开始按 CPU 运行时间付费。阻塞和切出期间不扣费。多笔在途时仅最近接收且未结束的同步请求承担当前执行时间。带预算的服务线程被抢占后，在余额内可回到就绪队首，已选中的下一线程照常运行。
- 在时钟节拍、查询和请求状态转换时结算。耗尽后撤销该请求的优先级提升和预算排队待遇，允许服务按正常调度完成。回复、端点关闭或任务退出时撤销继承，剩余额度归还仍存活的调用方。该机制没有周期补充、硬截止时间或实时准入保证。

### 诊断与复测

`ipc_sched_stats` 保持原 `ipc_fast_stats` 的 ABI 大小不变。base_priority、effective_priority、available_us、borrowed_us 描述当前线程，其余为全系统累计值。`/bin/ipcstat` 输出直接回复、跨核交付与回复、优先级提升、捐赠、耗尽、扣费和绑核计数。remote_calls 只计成功跨核交付，Phase 11 的 remote 也包含发现异核接收者后回退的情况。

`python3 porting.qemu/test_ipc_router.py --matrix` 在临时测试镜像中为 fastbench 授予设置进程优先级所需的 root 能力，正式镜像保持原策略。独立运行调度测试也需要相应权限。测试检查直接回复、远端唤醒、优先级恢复、剩余预算返还、耗尽和队列交付后关闭端点。

两组基准的服务端均使用合并回复接收，最后一笔单独回复。每组 100 个正式样本，另有 12 次预热。P99 为排序后的第 99 个样本，max_ns 单列最大样本，over_1ms 为超过 1 毫秒的次数。命中计数包含预热。比较同一轮、相同页大小和核数下的 queued 与 auto。较低的 P50 仍可能伴随较大的最大值，评估尾延迟时应同时检查 P95、P99、最大值和慢请求次数。

保留日志后可重复分析。百分比按 (auto / queued − 1) × 100 计算，负值表示延迟降低。最后一列依次列出原路径和自动路径的慢请求数。

```sh
python3 porting.qemu/test_ipc_router.py --matrix > /tmp/ipc-matrix.log 2>&1 &&
python3 porting.qemu/analyze_ipc_tail.py /tmp/ipc-matrix.log
```

## 9.23 Phase 13 多核接收、唤醒合并与周期预算

### 端点如何选择接收线程

每个端点按核维护接收等待队列，另设一条写入等待队列。线程阻塞时用内嵌节点登记，唤醒、超时、退出时同步摘除。AArch64 标量会合优先选择当前核的队首，其他核之间轮询。已有排队消息时继续走端点的公共 FIFO，避免新请求超过旧请求。发送者的连接权限、回复票据、超时和对象生命周期仍由内核全局锁保护。

每个核分别缓存最多 8 个额外调用对象、8 个 Packet 和 8 个不附带事件键的等待对象。对象回收到执行释放操作的核，超过容量直接释放。线程内嵌的同步调用槽单独计算，不计入核缓存命中。

### 跨核唤醒

内核先填好目标线程上下文，再在调度锁保护下把线程的 ready_item 链入目标核收件队列。空队列收到第一项时设置调度标志并发 IPI，后续项复用这次通知。目标核可在中断入口取得内核全局锁前批量转入就绪队列，本地调度也会检查收件队列。两种路径都在调度锁下进行，且进入全局锁前先释放调度锁。由于收件队列与就绪队列复用同一个节点，普通唤醒、迁移和进程退出沿用原来的摘链操作。

每核统计中 posted 等于 kicks 加 coalesced。drained 记录批量转入就绪队列的次数，pending 是当前深度，peak 是历史最大深度。任务被其他路径唤醒或撤销时可提前摘链。计数只覆盖邮箱收件队列。单客户端同步往返时通常只有一个在途唤醒，合并收益主要出现在多个等待线程同时获准继续执行的场景。

### 自适应亲和性

在服务线程调用 `ipc_server_adaptive(ep, 1)` 开启，传 0 关闭。AArch64 标量端点将调用线程的 UUID 记录为可迁移对象。连续 8 次符合条件的异核会合来自同一核时，内核比较两核就绪和待唤醒线程总数。当请求核负载不超过原核加一且无优先级冲突时，可将已阻塞的服务线程移到请求核并更新首选核。待处理唤醒、其他在途服务或已进入就绪队列都会阻止这次迁移。显式 `ipc_server_bind` 关闭自适应。已有客户端不会被强制迁移，可用 `ipc_follow_service` 重新跟随。

### 周期预算

```c
ewokos_addr_t result;
int rc = ipc_set_periodic_budget(2000, 10000);
if (rc == 0)
    rc = ipc_call_donate(conn, opcode, a, b, c, d, &result);
```

示例每 10 毫秒将本线程可捐赠的执行时间恢复到 2 毫秒。参数均为微秒。额度范围 1 至 10000，周期范围 1000 至 1000000000，额度不能超过周期。出借期间重设返回 IPC_MSG_BUSY。调用 `ipc_set_budget(0)` 关闭并清空余额，设置其他合法单次额度也会退出周期模式。

周期从配置时开始，跨过多个周期只恢复一份额度。空闲时在查询或下一次调用时补充。在途时由时钟节拍先结算已运行时间，再更新票据中的额度和服务线程的继承状态。余额返回时不会重复补充。refills 记录跨过的周期数。补充受内核时钟粒度限制，仍属软预算。

### 分阶段观察尾延迟

用 `ipc_core_stats(core, &stats)` 读取单核快照，或运行 `/bin/ipcstat`。在 9.22 生成的完整日志上执行 `python3 porting.qemu/analyze_ipc_tail.py /tmp/ipc-matrix.log --stages`。

| 指标 | 测量区间 |
|---|---|
| lock | 邮箱系统调用开始获取内核全局锁至取得锁 |
| match | 寄存器调用进入匹配至成功提交会合 |
| request_wake、reply_wake | 远程请求或回复投递到目标核收件队列至目标核取出 |
| request_run、reply_run | 目标核取出至目标线程恢复执行 |
| service | 服务线程恢复到处理对应的寄存器回复，包含中途调度和合并操作的接收准备 |

AArch64 使用 CNTVCT 计数，frequency 表示每秒计数。每阶段有 17 个直方图桶，前 16 个上界依次为 1 至 32768 微秒的二次幂，最后一个记录所有更大值。工具报告 P99 所在桶的界限及最大值。阶段计数从启动开始累计，包含其他系统服务。普通远程端点唤醒也计入请求方向。各阶段样本集合不同，不能把各自 P99 相加来估算往返 P99。

矩阵测试用多个发送者争用单槽端点检查合并和消息完整性，并验证自适应迁移、固定绑定、在途补充、空闲补充、关闭周期模式和直方图样本总数。比较性能时需要同时检查各路径的实际命中次数。

### 跨核尾延迟与重复测量

当副核本地定时器中断与远程唤醒重叠时，定时器路径已经完成一次调度。中断返回前清除本次重调度标志，避免刚选中的线程尚未回到用户态就再次被轮转出去。中断入口把运行时间结算和收件队列处理放在同一次调度锁获取中。系统调用计数由各核独立维护，读取 SYS_GET_SYS_STATE 时逐项汇总，并用同一批读数计算总数。并发读数可能覆盖略有差异的采样时刻。

QEMU virt 的 GICv3 中断确认、虚拟定时器重装及中断结束操作使用每核寄存器。空闲副核在调度锁下处理完收件队列且无就绪任务、无调度请求时，可在全局锁外确认本地定时器中断。确认前再次检查调度标志，保留并发到达的远程唤醒。主核、设备中断和 IPI 仍走正常路径。其他平台默认关闭此优化。

在已构建的 16 KiB 四核镜像上，可以在一次启动内重复测量。下列命令运行七轮 fastbench 和一次 ipcstat。去掉 --bench-runs 可恢复完整回归。

```sh
python3 porting.qemu/test_ipc_router.py --bench-runs 7 > /tmp/ipc-series.log 2>&1 &&
python3 porting.qemu/analyze_ipc_tail.py /tmp/ipc-series.log --stages
```

每轮仍包括 12 次预热和 100 个正式样本。按页大小、核数、同核或跨核、queued 或 auto 分组，分别列出各轮 P99 的中位数、中位绝对偏差（MAD）、最差一轮 P99 和累计超过 1 毫秒的请求数。MAD 是每轮 P99 与中位数之差的绝对值的中位数。单轮最大请求耗时另见 max_ns。各轮 P99 的中位数不能当作合并全部请求后的 P99。

评估内核改动应比较前后版本相同路径的多轮结果。表中 auto vs queued 衡量同一版本的路径差异。QEMU 的宿主机调度和 CPU 限额会影响尾部样本，需要结合目标硬件上的多轮数据判断。

### 空闲副核、预算与宿主机观测

QEMU virt 上，主核继续按原频率推进系统时间、超时和周期预算。只有确认没有就绪工作、没有待处理调度请求的空闲副核才延长下一次本地定时器间隔，取原间隔的 8 倍与 8 毫秒中的较小值。IPI 仍可立即唤醒目标核。退出空闲定时器路径时，先恢复正常抢占周期，再处理调度。其他平台默认沿用原来的定时器重装方式。若唤醒 IPI 丢失，延长间隔可能增加等待下一次时钟检查的时间。

有预算出借时，服务线程进入需要全局锁的系统调用会暂时冻结捐赠计时，获取锁后恢复。普通 CPU 利用率继续累计。主核在等待期间结算预算也使用冻结的计时值。虚拟机在用户代码中被宿主机抢占仍可能消耗来宾观察到的执行时间。

在 Linux 上可用同一份 AArch64 basic 根文件系统、相同页大小和核数，对比两份 16 KiB 内核。分别运行以下命令，避免多个模拟器同时争用宿主机 CPU。

```sh
python3 porting.qemu/test_ipc_router.py --bench-runs 7 --host-stats --kernel /tmp/before.img > /tmp/before.log 2>&1
python3 porting.qemu/test_ipc_router.py --bench-runs 7 --host-stats > /tmp/after.log 2>&1
python3 porting.qemu/analyze_ipc_tail.py /tmp/before.log --host --stages
python3 porting.qemu/analyze_ipc_tail.py /tmp/after.log --host --stages
```

观测脚本按串口输出划分每组窗口，包含预热与输出开销，轮询间隔约 10 毫秒。wall 表示宿主机经过时间。cpuN_run 和 cpuN_wait 来自 QEMU 虚拟 CPU 线程的 Linux schedstat，分别表示实际执行时间和可运行但未得到调度的时间。nr_throttled 和 throttled_usec 来自脚本可见的 cgroup v2 cpu.stat，可能包含同组其他进程。时间单位均为微秒。时间窗重叠或计数器不可读时，分析工具显示短横线。各核等待和限流时间可以重叠，不能从单次请求延迟中直接扣除。比较各组时应同时保留限流和未限流样本。

## 9.24 Phase 14 端点并发与性能回归

### 生命周期和锁顺序

端点和连接按句柄分片。每个 CPU 有独立的票据哈希表和清理链表。票据由本核递增序号乘以编译期核数上限，再加签发核编号组成。线程迁移不改变签发核。查找仍比较完整票据并检查调用方或接收方身份。序号耗尽时拒绝新调用。关闭、退出、超时和预算结算遍历各分片，保留原有全局及每线程配额。

AArch64 SMP 的寄存器调用、回复及合并回复接收可以绕过 `kernel_lock`。快路径在关中断状态下按以下顺序执行。

1. 当前核登记正在访问内核对象，用内存屏障和第二次检查排除并发写者。写者先取得原内核锁阻止新读者，再等待其他在线核结束访问，之后才能修改映射或销毁对象。
2. 调用或合并回复尝试取得一个端点锁，查询等待队列。普通寄存器回复通过票据定位接收方。不同端点可以并行匹配。
3. 取得 `proc_lock` 后确认任务状态、票据及配额，提交请求或回复并调度。提交仍受调度锁串行保护。按相反顺序释放，任何回退都在提交前完成，禁止持有读者登记去等待内核全局锁。

端点忙、已有排队消息、未找到可直接交付的接收者或需要捐赠预算等情况走原路径。合并回复仅在同端点、已缓存等待节点、用户栈上的信封位于一个已驻留且可写的普通内存页时尝试快路径，设备映射和写时复制页交给原路径。直接交付用过的等待节点优先回收到接收核，方便下一次合并回复接收复用。

`ipcstat` 通过可选的 `EWOK_MB_SHARD_STATS` 查询各核快路径提交数 `shard_calls`、`shard_replies` 及尝试后回退数 `fallback`。这些值是开机累计值，包含预热和其他测试。回退不代表请求失败。

### 跨核等待与路由

有非紧急跨核唤醒且就绪队列拥塞时，调度器最多检查前 8 项。首个邮箱候选等待满 1 ms 后可以提前执行，不能越过更高优先级、正待注入中断、继承提升或预算保护的任务。提升后跳过 3 次调度决策，仍执行原有进程并行度限制。1 ms 是触发条件，不保证最坏时延。

用户态 I/O 路由分别跟踪平均耗时及高于先前均值的正偏差，二者均按 1/8 权重更新。只有备选路径的分数低于当前路径的 7/8 才切换。保留每 32 次选择的探索机会，按服务代际、方向、暂存方式和大小分组，仅使用实际完整传输结果，绝不为测量而重复写入。

### 回归步骤

在仓库根目录准备 AArch64 工具链、QEMU 和 `mke2fs`。修改用户态组件后先重建 basic。矩阵会重编内核，最后保留 16 KiB 版本。记录历史性能时请事先另存旧镜像和日志。

```sh
make -C porting.qemu/system basic -j6
python3 -B porting.qemu/test_ipc_router.py --matrix > matrix.log 2>&1
python3 -B porting.qemu/test_ipc_router.py --bench-runs 7 > after.log 2>&1
python3 -B porting.qemu/analyze_ipc_tail.py after.log --stages \
    --baseline before.log --max-p99-regression-pct 10
```

矩阵要求每核计数齐全、全机至少有一次快路径调用和回复、资源审计零错误。新版 `msgtest` 让 4 个客户端分别访问 1 个和 2 个端点，每组 512 次 RPC，检查逐客户端顺序、来源和回复。另有 8 轮取消与关闭竞争，最后让客户端带在途票据退出，检查旧票据失效和队列清理。

板端按 9.19 采集至少 5 轮相同配置的串口数据后执行以下命令。板端工具比较的是队列收发，QEMU 上面的工具比较的是 RPC。

```sh
python3 -B tools/ipc_baseline.py --target raspi5 board-after.log \
    --baseline board-before.log --max-p99-regression-pct 10
```

两种工具都比较各组逐轮 P99 的中位数。10% 为示例阈值，按实际环境指定。退出码 0 表示通过，1 表示有组超过阈值，2 表示输入或参数错误。新旧配置及轮次必须匹配，比较前还要确认宿主负载、加速方式和运行条件一致。

## 9.25 Phase 15 注册内存与 DMA 固定

### 从注册到撤销

服务端以 `IPC_SERVICE_REGION` 声明支持长期共享。客户端通过 `ipc_resolve` 获取连接，在 `<ewoksys/ipc_buffer.h>` 中使用以下接口。

1. `ipc_buffer_alloc` 分配专用缓冲区，保留一个本地映射。用 `ipc_region_register` 授权整个缓冲区，或用 `ipc_region_register_range` 授权其中连续的整页。后者要求起点和非零长度都按来宾页大小对齐。权限可以是只读或读写，受原映射权限限制。
2. 保存返回的 ID 和代际号。凭据只对注册者的地址空间和原连接有效。同一对象重新注册后旧代际失效。每个地址空间最多注册 16 项、合计 16 MiB，按授权页计费。服务端还受接收映射配额限制。
3. 将 packet 的 handle 置零、rights 设为注册权限，调用 `ipc_region_submit`。偏移相对于授权起点，长度以字节计，必须非零且完全落在授权内。成功后用 `ipc_packet_wait` 取回结果。服务端用 `ipc_packet_receive` 和 `ipc_borrow_view` 得到本次区间，完成后调用 `ipc_packet_reply`。
4. 首次交付时建立服务端映射，后续请求复用。用 `ipc_region_stats` 查看当前注册数、字节数、在途数、固定数及累计映射和复用次数。最后先 `ipc_region_unregister`，再 `ipc_buffer_free`。

**权限边界是注册的页。** 请求的字节范围描述本次工作。服务端能持续访问已经授权的页，包括整缓冲区注册的尾页。内核在整缓冲区注册时清零页尾。客户和服务同时持有映射，应自行同步并发操作，处理不可信输入前先复制到私有内存。需要临时独占时使用原有 Borrow。

排队和已交付请求各自持有引用。仍有引用时注销返回 `IPC_MSG_BUSY`，原注册继续有效。排队请求可取消，断连时从队列移除并返回关闭状态。已交付的视图保留到回复或接收方退出，发送方先退出也不会提前回收物理页。最后一次引用释放后完成待处理的撤销。

### 同步 Region 调用

只需一问一答的客户端可以用 `ipc_region_call(conn, packet, region, offset, length)`。参数和权限要求与 `ipc_region_submit` 一致。内核将入队和第一次等待合并，唤醒后由库按原票据收取结果，服务端仍用原有 packet 接口。成功时检查 `packet->result`。调用报错且 `packet->env.reply` 非零表示请求已经入队，不能再次发送，尤其不能切换到旧路径重写。队满时同步和异步提交均立即返回 `IPC_MSG_AGAIN`，不会新建票据或持有额外引用。异步 I/O 仍分开提交和收取结果。

同步文件读取若命中同一连接、权限和长度的空闲注册槽，可以复用已缓存的服务信息。内核在提交时仍校验活连接、端点权限、注册代际和范围。写入在填充服务端已可见的页之前仍先解析服务。运行新客户端前应更新内核，旧内核没有新增的同步操作。

AArch64 多核下，文件系统 sdfsd 在 `device_run` 之前调用 `device_route_adaptive()`，仅允许其 packet 接收线程跟随频繁请求的 CPU。内核要求队列此前为空、只有一个已阻塞的接收者且身份匹配。来自同一连接和同一远端核的两次连续合格同步 Region 调用即可尝试迁移。连接或核改变、插入其他 packet、出现竞争都会打断计数。迁移仍需通过负载、优先级和唤醒状态检查。成功后跳过六次同步 Region 调用再重新计数，两次成功迁移至少相隔八次调用。客户端核位置、FIFO 顺序和 AUTO 的八次预热窗口保持不变。其他服务默认不启用，要求固定线程位置的驱动应保留默认设置。

### Router 与设备

普通应用使用默认 AUTO 调用 `read()` 即可。静态链接的应用需要重新链接新版 libewoksys。服务须支持暂存借页和 Region。策略仅对普通文件的同步读单独采样，适用于达到暂存阈值（默认 16 KiB）且不超过 64 KiB 的普通缓冲区。写、AIO、流、块设备、DMA 和池内直接借页不参加这组采样。

按连接代际和精确长度分别记录耗时。先用 SHM 读 4 次，去掉第一笔。随后连续试用 Region，预留 8 次给注册和服务线程调度，再比较两条路径各 3 次的中位数。只统计成功读满且计时有效的请求，不额外发起 I/O。

Region 更快时继续复用，每 128 个有效样本用 3 次 SHM 读刷新基准。若连续 3 次超过 SHM 基准的 112.5%，或最近 3 次中至少 2 次超过基准的两倍，提前刷新。Region 的中位数仍超过新基准的 112.5% 时才切回 SHM。使用 SHM 满 64 个有效样本后重新试用 Region。已有历史样本且映射仍可复用时，先用 2 次调用让服务线程适应核位置，再采集 3 次。映射未命中则恢复完整预热。注册或提交失败时退回 SHM 并延后重试。更改阈值、清理注册缓存或 fork 后子进程会重置学习记录。

`routecheck` 检查默认路径、相邻长度隔离、内核复用及清理。`ipcbench-auto-region` 记录 AUTO 的注册、提交、命中和失败次数。`ipcbench-window` 分别给出最后 15 次的中位数和全部 32 次的平均耗时，后者包含预热和试用成本。

AUTO 选择暂存借页且服务支持 Region 时，可为不超过 64 KiB 的普通缓冲区复用注册。四个缓存槽按连接、精确长度和权限匹配，在途槽独占。写入时复制输入并给服务只读权限，读取时清空暂存区，收到回复后只复制实际返回的字节。应用堆页和 `io_alloc` 页不会因此被长期共享。文件服务、网络服务、音频流和块读写共用这套接口。提交成功后禁止因错误重放写入。

`IPC_MODE_REGION` 优先注册暂存，`IPC_MODE_PACKET` 保留临时借页对照。两者的借页调用均记入 `IPC_ROUTE_BORROW`，注册次数、提交次数、命中及失败另查 `ipc_router_region_stats`。用 `ipc_router_trim_regions` 释放空闲项，在途项在完成后释放。子进程不继承注册缓存。

具有 DMA 写权限的驱动可以用 `ipc_buffer_alloc_dma` 分配连续的非缓存专用页，再用 `ipc_buffer_pin` 取得代际凭据和物理地址。普通缓冲区不可固定。固定期间禁止释放、重新映射或注册。设备开始访问前用 `ipc_dma_begin` 取得独立引用。每次固定只能开始一次。确认完成或复位后依次调用 `ipc_dma_end`、`ipc_buffer_unpin`、`ipc_buffer_free`。

驱动退出不能证明设备已停机。缺少结束确认的页隔离至系统重启，仍占用全局 64 项和 16 MiB 限额。驱动通过 `ipc_dma_stats` 查询占用和隔离量。QEMU virt 的 virtio-blk 将描述符队列和数据区一起固定，使用来宾物理地址。申请设备引用失败时初始化失败。升级时应先更新内核，再更新驱动。旧内核无法启动新版块驱动。有 IOMMU 的设备需要平台自己的地址转换。

### 跨核队列与计费

在 AArch64 多核上，普通同步标量请求等待远端接收者回复，或服务端回复远端后等待下一次接收时，如果本核切到空闲线程且没有调度请求或收件箱积压，可在系统调用返回前短暂检查远端投递。单次轮询不持有内核锁或进程锁，以虚拟计数器控制 8 µs 时间预算，发现投递或调度请求则提前结束。另设 16,384 次检查上限以防计数器停滞。轮询期间本地中断仍屏蔽，可能增加中断延迟和空闲功耗。预算仅针对轮询，无法限制宿主抢占或锁等待时间。

轮询的登记、投递和撤销通过进程锁串行化。收件箱从空变为非空时，若目标核已登记，发送方标记已投递并计入合并唤醒。目标核撤销登记时再次检查，若已投递则进入正常调度并排空收件箱。其余情况沿用原有 IPI 唤醒机制。

AArch64 多核下，普通 CALL 仍先分配票据并入队。仅当队列中只有本次请求，且唯一读者已阻塞在可用的寄存器接收帧、调度条件允许时，内核从队首完成接收。同核读者通过普通唤醒进入就绪队列，省去重试 RECEIVE 时再次进入内核的成本。调用方仍通过 WAIT 收取回复。多个读者、已有积压或不兼容的帧继续走原队列。远端同步回复可合并唤醒。

同核同步请求需要阻塞等待回复时，内核标记 WAIT 帧。若当前任务已按正常流程阻塞，本核就绪队列只有一个任务，且它与当前任务分别持有 WAIT 和寄存器接收帧，调度器可以在已持有的进程锁内切换到该就绪任务。切换要求跨核收件箱为空、任务在本核就绪且符合进程并发上限。其余情况继续常规调度。该优化保留票据收取、CPU 计费和队列老化处理，不计入寄存器直接调用。

预算按 AArch64 虚拟计数器的运行增量累计，跨结算点保留不足一微秒的部分。阻塞、切出及等待全局系统调用锁期间不扣费。返还整微秒余额时只对有余数的消耗向上取整一次。周期补充清空上周期余数。虚拟机被宿主抢占仍可能影响观测。

### 验收

按 9.24 构建 basic 后运行 `python3 -B porting.qemu/test_ipc_router.py --matrix`。检查四组配置里的 regiontest、routecheck、servicecheck、实际 virtio-blk 传输、完整 fastbench 和资源审计。流式设备测试使用模拟回调。ipcbench 的 32 KiB 普通堆对照先用 LEGACY 读取一份参考数据，四条路径各测 32 次，计时外预填并逐次比对内容。请使用测试期间内容不变的文件。`first_ns` 是各模式的第一次调用，文件可能已缓存。`warm_median_ns` 是其余 31 次的中位数，`verified=32` 表示全部比对通过。强制 Region 期望一次注册、31 次命中。独立重复标量 RPC 测试可用 `--bench-runs 7`，与同一加速器、页大小和核数的日志比较。

下一章：沿着 `sdfsd` 的路径往下看——SD 卡与文件系统是怎么实现的。
