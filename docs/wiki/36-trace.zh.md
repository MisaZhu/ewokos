# 36 Trace：tracefs、内核调度事件与用户埋点

> Language: **中文** | [English](36-trace.md)
>
> 本章目标：理解 EwokOS 的 trace 能力（参考 TranquilOS 的 trace 设计移植），
> 它通过 `/sys/kernel/tracing` 暴露的 Linux 风格 tracefs 文件，以及如何导出
> 可被 Perfetto 打开的 ftrace 文本。

## 36.1 用户接口：/sys/kernel/tracing 下的 tracefs

[system/basic/drivers/tracefsd](../../system/basic/drivers/tracefsd) 是一个
vdevice 驱动。`/sbin/init` 会在所有启动 profile（basic / gui / xwin）执行
`/etc/init*.rd` 之前，只要 `/drivers/tracefsd` 存在且
`/sys/kernel/tracing/tracing_on` 尚未挂载，就自动启动它。也可以手动执行
`/drivers/tracefsd /sys/kernel/tracing`（或指定其他挂载点）。

它把内核 trace ring 以标准 ftrace 文本的形式暴露出来：

| 文件 | 行为 |
| --- | --- |
| `trace_marker` | 写入原始 marker 文本（如 `echo hello > trace_marker`，或 atrace 风格的 `B\|pid\|name` / `E\|pid`） |
| `trace` | 读取不消费的快照（带 ftrace 头）；任意写入都会清空缓冲 |
| `trace_pipe` | 消费式流读取；无数据时阻塞（类似管道） |
| `tracing_on` | `1`/`0`；开启时记录用户 marker，并采集已启用的调度事件 |
| `events/sched/enable` | `1`/`0`，控制 `sched_switch`、`sched_wakeup`、`sched_waking`（三者共用一个掩码位） |
| `events/sched/sched_switch/enable` | 兼容 Linux 的逐事件 enable 路径（实际共享同一个调度位） |
| `events/sched/sched_wakeup/enable`、`sched_waking/enable` | 同上 |
| `events/enable` | 调度事件 enable 的别名 |
| `set_event` | 写 `sched:sched_switch` / `sched:*` 等启用调度事件，写 `none` 关闭；读取列出已启用事件 |
| `current_tracer` | `nop`（当前仅支持 nop） |
| `available_tracers` | `nop` |
| `trace_clock` | `mono`（自启动起的单调时钟） |
| `buffer_size_kb` | 内核 ring 可用大小（只读） |

典型 Linux 风格用法：

```sh
echo 1 > /sys/kernel/tracing/events/sched/enable
echo 1 > /sys/kernel/tracing/tracing_on
echo hello > /sys/kernel/tracing/trace_marker
# ... 运行负载 ...
echo 0 > /sys/kernel/tracing/tracing_on
cat /sys/kernel/tracing/trace
head -n 3 /sys/kernel/tracing/trace_pipe
```

`tracing_on` 控制用户 marker；`events/sched` 下的文件控制调度事件。向 `trace`
写入即可清空快照。也可以把启动行的挂载点改成 `/sys/kernel/debug/tracing`
（`tracefsd [mount-point]` 使用传入的第一个参数作为挂载路径），EwokOS 没有
独立的 debugfs；`trace` 命令行会自动识别这两个路径。

## 36.2 记录内容

内核 ring 使用两个类别（掩码位）：

| 掩码 | 值 | 记录 |
| --- | --- | --- |
| `TRACE_MASK_USER` | `1` | `tracing_mark_write: B\|pid\|name` / `E\|pid` 用户埋点，以及原始 `trace_marker` 文本 |
| `TRACE_MASK_SCHED` | `2` | `sched_switch`、`sched_waking`、`sched_wakeup` |

采集掩码从 0 变为非 0 时会追加 `# trace_session_start`。每行以标准 ftrace
前缀开头：

```
trace-54 (54) [001] ...1 10.245013000: tracing_mark_write: B|54|trace.record
trace-54 (54) [001] ...1 10.245013000: sched_switch: prev_comm=trace prev_pid=54 prev_prio=0 prev_state=S ==> next_comm=idle next_pid=0 next_prio=0 prev_queued=0 prev_sctx_state=2
idle-0 (0) [000] ...1 10.246368000: sched_waking: comm=ttyd pid=28 prio=0 target_cpu=002 target_queued=1
```

调度埋点位于 `proc_switch()` 和统一的唤醒入队点 `proc_ready_with_order()`；
掩码关闭时不做任何格式化（快速路径只是一次无锁 32 位掩码读取）。

## 36.3 tracefsd 与内核的交互

内核侧源码：[kernel/kernel/src/trace.c](../../kernel/kernel/src/trace.c)，头文件
[kernel/kernel/include/trace_ring.h](../../kernel/kernel/include/trace_ring.h)
和 [kernel/kernel/include/trace_abi.h](../../kernel/kernel/include/trace_abi.h)。

- 启动时 `trace_init()` 分配 2 MiB 页对齐 ring（失败回退 512 KiB / 128 KiB；
  QEMU 实测 4088 条 512 字节记录）。每条记录独立发布序号，读端逐条校验，
  其他槽位的新写入不会使整批读取失效。分配失败只禁用 trace，不影响启动。
- 写端和读端都持有 trace 自旋锁并关闭本地 IRQ。锁顺序是 BKL/proc 锁 ->
  trace 锁；trace 路径从不获取 BKL，因此在调度钩子内调用是安全的。
- `tracefsd` 每 10 ms 通过内部 `SYS_TRACE` 操作（`INFO`、`SET_MASK`、
  `GET_MASK`、`PENDING`、`MARK`、`MARK_RAW`、`READ`、`ACK`、`CLEAR`）拉取
  kernel ring。`READ` 复制完整记录但不推进游标，`ACK(cursor)` 在记录进入
  tracefsd 自己的缓冲后才推进。`SYS_TRACE` 是 tracefs 驱动与 lib 埋点的
  内部通道，不是 Linux ABI（Linux 本身没有 `SYS_TRACE`）；用户接口是
  tracefs 文件。
- tracefsd 维护 128 MiB 文本缓冲（内存不足时回退到更小容量）。`trace` 读取
  时不消费，`trace_pipe` 消费并在为空时阻塞。kernel ring 或本地缓冲覆盖
  旧数据时会出现缺口注释（`# trace_ring overwritten_records=...` 或
  `# trace_buffer overwritten_bytes=...`），丢弃位置对齐到完整行。
- 掩码控制、ring 读取与确认需要 root 或 `sys` 服务用户（uid <= 1，或
  `CAP_ROOT`）；任意进程都可以发出 marker。`trace_marker` 写入会归属于实际
  写入的任务（shell/echo 进程），与 Linux trace_marker 行为一致。

## 36.4 用户 API 与 `trace` 命令

头文件：[system/basic/libc/libewoksys/ewoksys/include/ewoksys/trace.h](../../system/basic/libc/libewoksys/ewoksys/include/ewoksys/trace.h)
（编入 `libewoksys`）：

```c
#include <ewoksys/trace.h>

trace_begin("app.load");      /* user 掩码开启时写入 B|pid|app.load */
/* ... 工作 ... */
trace_end();

TRACE_SCOPE("wms.frame");     /* 成对 B/E，提前 return 也会闭合 */

trace_set_enabled(0);         /* 进程本地快闸：连系统调用都跳过 */
trace_mark_raw("B|4242|job", 9);   /* 原始 trace_marker 文本 */
```

`trace_begin()` 成功追加返回 `1`，类别关闭返回 `0`，出错返回 `-1`。本地快闸
默认开启；对延迟敏感的服务可调用 `trace_set_enabled(0)`。`trace_get_info/read/ack/clear`
实现 tracefsd 的生产/消费协议，通常仅由驱动使用。

`trace`（安装为 `/bin/trace`，源码见
[system/basic/bin/trace](../../system/basic/bin/trace/trace.c)）现在通过
tracefs 文件工作：

```sh
trace info                          # tracing_on、sched 事件、tracer、缓冲/trace 大小
trace start [all|user|sched]        # 停止、清空、配置调度事件、tracing_on=1
trace stop                          # tracing_on=0
trace clear                         # 写 trace 清空快照/ring
trace dump [file]                   # 把 /sys/kernel/tracing/trace 复制到文件/stdout
trace record [seconds] [file]       # 清空、采集、停止并保存
                                    # 默认 3 秒 -> /tmp/trace.txt
```

需要 root 运行。QEMU 上 `trace record 1 /tmp/trace.txt` 得到约 500 KB 文件，
包含约 1900 条 `sched_switch`、900 条 `sched_wakeup`，以及工具自身
`trace.record` 作用域产生的一对 `tracing_mark_write` B/E：

```sh
head -n 4 /tmp/trace.txt
# tracer: nop
# EwokOS ftrace text v1; clock: monotonic
# trace_session_start
...
```

## 36.5 限制与验证

- 当前是调度事件与用户埋点的文本追踪，不包含 PMU / Perf 采样或调用栈采样；
  只有 `nop` tracer，调度事件共用一个 enable 位。
- kernel ring 与 tracefsd 缓冲都位于易失性 RAM；读取前被覆盖的记录会丢弃并
  报告；`trace_pipe` 无数据时会阻塞等待。
- 主机 ring 单测覆盖完整记录读取、覆盖缺口、序号校验、错误版本号和
  session 边界：

  ```sh
  make -C kernel/tests run     # trace ring test: passed
  ```
- QEMU 验证（`porting.qemu`、aarch64 `HW=virt`、16 KiB 页、4 核）：内核打印
  `kernel: trace ring ready, 4088 records (2048 KB)`；`ls /sys/kernel/tracing`
  列出上述文件；执行 `echo 1 > tracing_on`、`echo hello > trace_marker`、
  `echo 0 > tracing_on` 后，`grep tracing_mark_write /sys/kernel/tracing/trace`
  得到 `tracing_mark_write: hello`；`events/sched/enable=1` 采到约 1.5 万条
  `sched_switch`；写 `trace` 后只剩两行头部；`head -n 3 trace_pipe` 消费了
  最旧的若干行。
