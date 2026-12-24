# 35 EwokOS 上的 txiki.js：架构、能力与应用开发

> 语言：[English](35-txiki-js.md) | **中文**
>
> 目标：理解 txiki.js 为 EwokOS 带来了什么；静态 `/bin/tjs` 运行时如何
> 分层构建在 QuickJS-ng、libuv、libwebsockets、EwokOS 的
> libc/socket/netd 服务以及 `tjsXwin` 图形绑定之上；如何在 QEMU/AArch64
> 上构建并验证它；以及如何用 JavaScript 开发 EwokOS 图形应用。教程以
> 两个游戏为主线：纯 txiki.js 实现的**贪吃蛇**
>（`projects/txiki/tests/snake.js`）和原生 C++/widget++ 实现的**俄罗斯
> 方块**（`system/xwin/apps/tetris/tetris.cc`），并给出把俄罗斯方块游戏
> 模型移植到 txiki.js 的完整映射。
>
> 本章建立在 [12 编写自己的应用](12-apps.zh.md)、
> [13 图形与窗口系统](13-graphics.zh.md)、
> [16 库生态总览](16-libs-overview.zh.md)、
> [18 常用库](18-libs.zh.md) 与
> [25 运行时动态加载](25-dlopen.zh.md) 之上。术语汇总见
> [术语表](99-glossary.zh.md)。

下面每个代码引用都指向本仓库中的真实文件：

| 部件 | 文件 |
|---|---|
| 可选项目构建规则 | [`projects/txiki/Makefile`](../../projects/txiki/Makefile) |
| 构建指南与 QEMU/Gaokun3 命令 | [`docs/txiki.md`](../../docs/txiki.md) |
| 运行时能力细节与限制 | [`projects/txiki/README.md`](../../projects/txiki/README.md) |
| 固定依赖拉取（libuv、txiki.js） | [`projects/txiki/scripts/fetch_deps.sh`](../../projects/txiki/scripts/fetch_deps.sh) |
| EwokOS 补丁 | [`projects/txiki/patches/libuv-ewokos.patch`](../../projects/txiki/patches/libuv-ewokos.patch)、[`projects/txiki/patches/txiki-ewokos.patch`](../../projects/txiki/patches/txiki-ewokos.patch) |
| EwokOS ↔ POSIX 兼容层 | [`projects/txiki/compat/`](../../projects/txiki/compat/) |
| XWin 绑定（`globalThis.tjsXwin`） | [`projects/txiki/src/mod_xwin.c`](../../projects/txiki/src/mod_xwin.c) |
| QuickJS-ng SDK 库 | [`system/basic/libs/quickjs/`](../../system/basic/libs/quickjs/) |
| 上游 libwebsockets v5.1.0 移植 | [`system/network/libs/libwebsockets-upstream/UPSTREAM.md`](../../system/network/libs/libwebsockets-upstream/UPSTREAM.md) |
| POSIX socket 层 | [`system/network/libs/socket/src/socket.c`](../../system/network/libs/socket/src/socket.c) |
| netd 协议栈与任务 ABI | [`system/network/drivers/netd/stack/sock.c`](../../system/network/drivers/netd/stack/sock.c)、[`system/network/drivers/netd/task.c`](../../system/network/drivers/netd/task.c) |
| 贪吃蛇示例（纯 txiki.js 游戏） | [`projects/txiki/tests/snake.js`](../../projects/txiki/tests/snake.js) |
| 俄罗斯方块应用（原生 C++/widget++ 游戏） | [`system/xwin/apps/tetris/tetris.cc`](../../system/xwin/apps/tetris/tetris.cc)、[`system/xwin/apps/tetris/Makefile`](../../system/xwin/apps/tetris/Makefile) |
| 桌面应用发现机制 | [`system/xwin/apps/xapps/xapps.cc`](../../system/xwin/apps/xapps/xapps.cc) |
| QEMU 冒烟测试 | [`porting.qemu/test_txiki.py`](../../porting.qemu/test_txiki.py) |

---

## 35.1 为什么要在微内核上放一个 JavaScript 运行时

EwokOS 普通用户态程序都是由交叉工具链构建出来的静态 ELF 镜像：文件管理器、
终端、Setup 或俄罗斯方块这类原生桌面应用，都是链接 `libewoksys`、
`libx`、`libx++`、`libwidget++` 的 C/C++ 程序。这个模型快速且可预测，
但每尝试一个新想法都要走一遍 C/C++ 编译链接，并为每种架构分别构建。

**txiki.js** 增加了第二种可选的应用模型：把真实的上游 JavaScript
运行时编进一个静态 `/bin/tjs` 二进制。

- **它是上游 txiki.js，不是自研解释器。** CLI、ES 模块加载器、`tjs`
  核心对象、定时器、文件系统、流、URL、TCP/UDP、Worker/MessageChannel、
  子进程和 REPL 都是上游实现（固定提交 `4cf1ecce`）；只有平台部分
  （libuv、少量模块补丁和 EwokOS 的 XWin 绑定）是 EwokOS 特有的。
- **引擎是 QuickJS-ng。** JavaScript 引擎为 QuickJS-ng 0.18.0，构建成
  AArch64 SDK 共享归档 `libquickjs.a`，保留 EwokOS 的堆计账和两个稠密
  数值数组辅助函数。
- **它像其他 EwokOS 程序一样静态链接。** 没有 `ld.so`，也不依赖宿主
  JavaScript 运行时：`/bin/tjs` 把引擎、libuv、libwebsockets、wolfSSL、
  Ada URL 解析器、txiki.js 内置 JS bundle 和 EwokOS socket/胶水代码装在
  同一个 ELF 中。
- **它是可选的。** `txiki` 不在默认 `projects` 列表里；构建目标显式
  编译可选的 `libwebsockets-upstream`，再编译 `projects/txiki`。不显式
  调用它时，现有镜像和应用构建不受影响。
- **仍然需要图形 SDK。** 因为 `/bin/tjs` 链接了 `tjsXwin` 绑定，即使
  只跑控制台脚本也需要 `x_sys`（图形 + XWin）SDK。控制台冒烟测试仍在
  文本会话运行；只有打开 `tjsXwin` 窗口时才需要 X 会话。

同一套 X 桌面上并存两种应用风格：

| 风格 | 示例 | 运行方式 | 逻辑位置 |
|---|---|---|---|
| **txiki.js 应用** | [`projects/txiki/tests/snake.js`](../../projects/txiki/tests/snake.js) | 在 X 终端里 `/bin/tjs run /bin/snake.js`（或任意 `.js` 路径） | JavaScript；通过 `tjsXwin` 画到 CPU ARGB 画布 |
| **原生 XWin 应用** | [`system/xwin/apps/tetris/tetris.cc`](../../system/xwin/apps/tetris/tetris.cc) | 从桌面应用网格（`xapps`）启动 `/apps/tetris/tetris`，或在 X 终端直接运行 | C++ widget++/x++ `Widget`，接收原生事件并重绘到 `graph_t` |

因此这两个游戏正好互为补充：贪吃蛇是完整的 **txiki.js** 应用；俄罗斯
方块是完整的**原生**应用，我们会在 §35.7 把它的游戏模型翻译成
txiki.js。两者共用同一个 X 服务器、合成器和键值码，所以移植主要是
API 映射，而不是重新设计。

---

## 35.2 技术栈总览

```
 ┌──────────────────────────── /bin/tjs（静态 ELF）────────────────────────────┐
 │  JavaScript 应用（ES 模块、tjs.*、tjsXwin、Web API）                        │
 │  Worker / MessageChannel / SharedArrayBuffer / Atomics                     │
 ├─────────────────────────────────────────────────────────────────────────────┤
 │  上游 txiki.js 核心（4cf1ecce + EwokOS 补丁）                               │
 │  CLI · VM · modules · timers · streams · fs · process · worker · URL(Ada)   │
 │  fetch / WebSocket / tjs.serve（上游 lws 模块）                             │
 ├───────────────┬───────────────────────────┬─────────────────────────────────┤
 │ QuickJS-ng    │ libuv dd9f081c            │ libwebsockets v5.1.0 + wolfSSL  │
 │ 0.18.0        │ + libuv-ewokos.patch      │ (libwebsockets-upstream.a)      │
 │ libquickjs.a  │ + compat 胶水/桩          │ + 挂到 libuv 上的自定义 lws 事件库 │
 ├───────────────┴───────────────────────────┴─────────────────────────────────┤
 │ EwokOS libc + POSIX socket 层 + netd + vfsd + XWin/xserverd                 │
 └─────────────────────────────────────────────────────────────────────────────┘
```

### 组件与职责

| 组件 | 版本 / 来源 | 路径 | 职责 |
|---|---|---|---|
| **QuickJS-ng** | 0.18.0（`d7215b0a`），核心、regexp、unicode、dtoa | [`system/basic/libs/quickjs/`](../../system/basic/libs/quickjs/) | JavaScript 引擎；为 AArch64 SDK 安装 `include/quickjs.h` 与 `lib/libquickjs.a` |
| **libuv** | `dd9f081c`（txiki.js 固定版本）+ EwokOS 平台补丁 | [`projects/txiki/patches/libuv-ewokos.patch`](../../projects/txiki/patches/libuv-ewokos.patch)、[`projects/txiki/compat/`](../../projects/txiki/compat/) | 事件循环、定时器、poll、流、文件系统、线程、子进程 |
| **txiki.js 核心** | `4cf1ecce` + EwokOS 补丁 | [`projects/txiki/Makefile`](../../projects/txiki/Makefile)、[`projects/txiki/patches/txiki-ewokos.patch`](../../projects/txiki/patches/txiki-ewokos.patch) | CLI/REPL、模块加载、`tjs` API、worker、各模块、miniz、内嵌 CA 证书 |
| **Ada URL 解析器** | 随 txiki.js `deps/ada` 提供 | 由 `projects/txiki/Makefile` 编译 | WHATWG `URL`/`URLSearchParams`；`/bin/tjs` 中唯一的 C++ 代码，C++20 编译并关闭异常/RTTI |
| **libwebsockets** | 上游 v5.1.0（`5f39aa48`） | [`system/network/libs/libwebsockets-upstream/`](../../system/network/libs/libwebsockets-upstream/) | HTTP/1.1、HTTP/2（已编译未测）、WebSocket 客户端/服务端、wolfSSL TLS、SOCKS5、Netscape cookie jar |
| **lws ↔ libuv 事件库** | txiki.js `lws-evlib.c` / `lws-utils.c` 模块 | 由 `projects/txiki/third_party/txiki.js` 编译 | 用 `event_lib_custom` 让上游 lws 跑在现有 libuv 循环上，不另起事件线程 |
| **wolfSSL** | EwokOS SDK wolfSSL，启用 `WOLFSSL_USER_IO` 回调与 `WOLFSSL_SHA224` | [`system/network/libs/wolfssl/`](../../system/network/libs/wolfssl/) | TLS（`https:`、`wss:`）与 `tjs:hashing` 哈希 |
| **EwokOS socket 层** | POSIX 形态头文件 + `netd` 协议栈 | [`system/network/libs/socket/`](../../system/network/libs/socket/)、[`system/network/drivers/netd/`](../../system/network/drivers/netd/) | libuv 与 `tjs:posix-socket` 使用的 IPv4 流/数据报 socket |
| **EwokOS libc/VFS 修复** | 小而集中的补丁 | [`system/basic/libc/libewoksys/`](../../system/basic/libc/libewoksys/)、[`system/basic/sys/vfsd/handlers.c`](../../system/basic/sys/vfsd/handlers.c) | libuv/lws 依赖的 POSIX 语义（见 §35.2.3） |
| **`tjsXwin` 绑定** | `mod_xwin.c`（334 行） | [`projects/txiki/src/mod_xwin.c`](../../projects/txiki/src/mod_xwin.c) | 一个 X 窗口 + CPU ARGB 画布 + 按键队列；唯一的 EwokOS 专用 JS 图形 API |

### 35.2.1 QuickJS-ng 作为可复用的 SDK 库

引擎刻意做成**独立的 SDK 库**，而不是只塞进 txiki：

- `system/basic/libs/quickjs/Makefile` 编译 `quickjs.c`、`libregexp.c`、
  `libunicode.c`、`dtoa.c` 成 `libquickjs.a` 并安装 `quickjs.h`；在
  [`system/basic/libs/Makefile`](../../system/basic/libs/Makefile) 中仅对
  `ARCH=aarch64` 启用。
- 由于 EwokOS libc 缺少 `malloc_usable_size`，`quickjs.c` 中的 EwokOS
  分配器用 8 字节前缀记录请求大小，让 GC 和 `JS_SetMemoryLimit()` 能准确
  计账。`tests/host.c` 断言释放后堆预算会恢复。
- EwokOS 扩展 `JS_CopyNumberArray()` 与 `JS_CompareNumberArray()` 为稠密
  数值数组提供快路径，遇到稀疏数组、非数值元素、长度不一致或 Proxy 时
  返回回退结果；宿主测试同样覆盖快路径与回退行为。
- 消费者代码与任何缓存字节码都必须基于同一个引擎版本构建。

QuickJS-ng 也是这个运行时适合微内核用户态的原因：没有基线 JIT，也没有
隐藏的宿主依赖。

### 35.2.2 libuv 与兼容层

`libuv-ewokos.patch` 让 libuv 了解 `__ewokos__`：选择 Unix 后端；因为
EwokOS 没有 `SIGCHLD`，增加 `child_reaper` 定时器轮询
`waitpid(WNOHANG)`；进程 spawn 使用普通 `pipe()` 而非 `socketpair()`；
并调整若干平台判断。

`compat/` 目录补齐其余 POSIX 接口：

| 文件 | 作用 |
|---|---|
| [`compat/uv_ewokos_compat.h`](../../projects/txiki/compat/uv_ewokos_compat.h) | 缺失的 POSIX 声明；修正 EwokOS errno 符号，确保 libuv 的 `#if EDOM > 0` 判断正确；线程/条件变量辅助 |
| [`compat/uv_ewokos_glue.c`](../../projects/txiki/compat/uv_ewokos_glue.c) | `uv_exepath()`（读取 `procinfo.cmd`、PATH 查找、规范化回退）、`uv__random_ewokos()`（用时钟/pid/地址/原子计数器的 SplitMix64）、内存/CPU/uptime 查询 |
| [`compat/uv_ewokos_stubs.c`](../../projects/txiki/compat/uv_ewokos_stubs.c) | Ada 解析器 libstdc++ 目标文件需要的少量 C++ 运行时符号（`__cxa_atexit`、`__dso_handle`、`__xpg_strerror_r`、`_impure_ptr`）以及 libc/pthread 桩 |
| [`compat/txiki_ewokos_config.h`](../../projects/txiki/compat/txiki_ewokos_config.h) | 设置 `TJS__PLATFORM="ewokos"` |
| [`compat/include/`](../../projects/txiki/compat/include/) | `spawn.h`（空实现 `posix_spawn*`，EwokOS 上强制关闭探测）、`ifaddrs.h`、`sys/statfs.h`、`mbedtls/*` 占位 |

`uv__random_ewokos()` 明确**不是 CSPRNG**：它只用于 libuv 随机测试和非
密码学用途。在 EwokOS 提供真正的熵设备之前，密码学随机/TLS 熵是已知
限制；wolfSSL/lws 的 TLS 走自己的 RNG 路径。

### 35.2.3 txiki.js 所需的 EwokOS libc、VFS 与网络修改

让 POSIX 形态的运行时跑在微内核上，`projects/txiki` 之外还有一组紧凑的
修复：

| 领域 | 改动 | 源码 |
|---|---|---|
| 进程 exec | `proc_exec_with_cmdline()` 设置 `errno`（`EINVAL`/`ENOENT`/`ENOMEM`/`EIO`），镜像未加载成功时返回 `-1` 与 `ENOEXEC`，不再假装成功；libuv 依赖它让 `uv_spawn` 正确失败 | [`system/basic/libc/libewoksys/ewoksys/src/proc.c`](../../system/basic/libc/libewoksys/ewoksys/src/proc.c) |
| `poll()` 计时与多 fd 等待 | `vfs_poll()` 用细粒度时钟（`kernel_tic_nsec`）计算有限超时，对多 fd 等待用增长的分片/退避上限，并重查共享内存管道，保证 vfsd 每 pid 只保留一个 waiter 时 libuv 事件循环仍能推进 | [`system/basic/libc/libewoksys/ewoksys/src/vfs.c`](../../system/basic/libc/libewoksys/ewoksys/src/vfs.c) |
| 条件变量 | 支持 `pthread_condattr_setclock(CLOCK_MONOTONIC)`；未使用的 `signaled` 槽位保存 `clock_id`；定时等待按指定时钟计算剩余时间；`nanosleep()` 接受 `req == rem` | [`pthread.h`](../../system/basic/libc/libewoksys/include/pthread.h)、[`pthread_cond.c`](../../system/basic/libc/libewoksys/src/pthread/pthread_cond.c)、[`nanosleep.c`](../../system/basic/libc/libewoksys/src/time/nanosleep.c) |
| 信号 | `kill()` 返回 `ESRCH`，`signal()` 返回 `EINVAL`，不再泄漏内核原始负值；检查 `NSIG` 边界 | [`kill.c`](../../system/basic/libc/libewoksys/src/signal/kill.c)、[`signal.c`](../../system/basic/libc/libewoksys/src/signal/signal.c) |
| 描述符与文件 | `dup3()` 校验 flags 并应用 `O_CLOEXEC`；`pipe2()` 正确处理 `O_NONBLOCK`/`O_CLOEXEC`（未请求的位要清掉）；`ftruncate()` 保留当前偏移并检查写权限；`realpath()` 相对路径按 cwd 规范化并处理 `..`/`.` | [`dup3.c`](../../system/basic/libc/libewoksys/src/unistd/dup3.c)、[`ftruncate.c`](../../system/basic/libc/libewoksys/src/unistd/ftruncate.c)、[`realpath.c`](../../system/basic/libc/libewoksys/src/stdlib/realpath.c) |
| VFS 权限 | 无权限打开文件返回 `EACCES` 而非 `EPERM` | [`system/basic/sys/vfsd/handlers.c`](../../system/basic/sys/vfsd/handlers.c) |
| socket 头文件 | POSIX `AF_LOCAL`/`PF_UNIX`/`PF_*` 别名、`SO_TYPE`、`SO_REUSEPORT`、`SO_KEEPALIVE`、`SO_BROADCAST`、`SO_LINGER`、`SO_RCVBUF`、`SO_SNDBUF`、TCP keepalive 选项、`cmsghdr`/`CMSG_*` 宏、`SOCK_NONBLOCK`/`SOCK_CLOEXEC`/`SOCK_TYPE_MASK`、`in6addr_any`、`sys/uio.h` 包含与 `sys/un.h` | [`system/network/libs/socket/include/`](../../system/network/libs/socket/include/) |
| socket 运行时 | `socket()` 校验 `AF_INET`/类型/协议并应用 `SOCK_NONBLOCK`/`SOCK_CLOEXEC`；实现 `getsockname()`/`getpeername()`；`sendmsg()`/`recvmsg()` 通过现有路径聚合/分散 iovec；POSIX 错误映射（`sock_fail`）、非阻塞 `EAGAIN`/`EINPROGRESS`、接纳常用选项与 `SO_REUSE*` | [`system/network/libs/socket/src/socket.c`](../../system/network/libs/socket/src/socket.c) |
| netd 协议栈 | `SOCK_GETNAME`/`SOCK_GETPEER` 命令、复用选项状态、UDP 已连接/接收语义、保留批量接收 ABI、任务侧响应整理 | [`system/network/drivers/netd/stack/`](../../system/network/drivers/netd/stack/)、[`task.c`](../../system/network/drivers/netd/task.c) |
| lws 构建前置 | `sys/un.h`、`sys/uio.h`、POSIX socket 常量、`WOLFSSL_SHA224` | [`system/network/libs/socket/include/`](../../system/network/libs/socket/include/)、[`wolfssl/include/user_settings.h`](../../system/network/libs/wolfssl/include/user_settings.h) |

注意本分支的 socket 运行时是**纯 IPv4**：`socket()` 对其他域返回
`EAFNOSUPPORT`（IPv6 未实现；`AF_UNIX` 常量与 `sockaddr_un` 为源码兼容
而存在，但没有 Unix 域传输）。`socketpair(SOCK_STREAM)` 在 socket 库
里用 loopback TCP 连接模拟。

### 35.2.4 跑在 libuv 循环上的上游 libwebsockets

`system/network/libs/libwebsockets-upstream` 是独立、可选的真实上游
libwebsockets v5.1.0（提交 `5f39aa48`）移植，区别于 `ws_test` 使用的
最小 `system/network/libs/libwebsockets`。`UPSTREAM.md` 记录完整配置与
EwokOS 的小补丁：

- wolfSSL 后端通过 `WOLFSSL_USER_IO` 回调做客户端/服务端 TLS；数字主机
  名用 `wolfSSL_check_ip_address()` 校验，其余主机名用
  `wolfSSL_check_domain_name()`；
- 因为 EwokOS 没有 `/dev/urandom`，`lws_plat_get_random()` 转发到
  `lws_ewokos_get_random()`；
- cookie jar 重命名适配 EwokOS VFS 的 rename 语义；
- SHA-1 改用 wolfSSL，因为上游内置 SHA-1 在 EwokOS 上摘要错误，会破坏
  WebSocket `Sec-WebSocket-Accept` 校验；
- EwokOS wolfSSL 以 `NO_FILESYSTEM` 构译，因此 wolfSSL 文件 API 改用
  缓冲区 API 实现；
- HTTP/1.1 与 WebSocket 已有测试覆盖；HTTP/2 已编入但还没有测试服务器；
  HTTP/3 关闭（EwokOS wolfSSL 无 QUIC method）。

txiki.js 通过 lws 的公开 `event_lib_custom` API 提供自己的 lws 事件
后端（`lws-evlib.c`），让 lws socket、定时器和 wsi 超时由**现有的 libuv
循环**驱动——`/bin/tjs` 不启动第二个 lws 事件线程。`lws-utils.c` 与上游
`httpclient.c`/`httpserver.c`/`ws.c` 实现 `fetch`、`WebSocket` 和
`tjs.serve`。

### 35.2.5 `tjsXwin` 图形绑定

`mod_xwin.c` 是 JavaScript 与 EwokOS 原生 X 窗口栈之间的桥。每个主线程
运行时只拥有**一个**窗口和一块 CPU ARGB 画布（`uint32_t`，
`0xAARRGGBB`）。它在 Worker 的运行时里不初始化，因此 Worker 中按设计
没有 `globalThis.tjsXwin`。

| API | 行为 |
|---|---|
| `tjsXwin.open(width, height, title)` | 校验 `64 ≤ width,height ≤ 4096`，清理旧窗口，分配清零的 `width × height` ARGB 画布，在 `(64, 48)` 创建 `XWIN_STYLE_NORMAL \| XWIN_STYLE_NO_RESIZE` 的 `xwin`，启用 XIM 输入路由（`xwin_call_xim(true)`）、设为可见并安装 repaint/event/close 回调；窗口无法打开时抛异常 |
| `tjsXwin.clear(argb)` | 用 `argb`（默认不透明黑）填满整个画布 |
| `tjsXwin.fillRect(x, y, w, h, argb)` | 裁剪后的矩形填充；默认白色；负坐标和越界部分被裁剪 |
| `tjsXwin.pixel(x, y, argb)` | 在边界内设置单个画布像素 |
| `tjsXwin.present()` | 对原生窗口调用 `xwin_repaint()`；原生 repaint 回调随后把画布拷进窗口的 `graph_t`（限制为 `min(window, canvas)` 尺寸） |
| `tjsXwin.poll()` | 泵送待处理 X 事件（`x_poll_event` → `xwin_dispatch_event`），重试挂起的 present，返回队列中下一个键值码；队列空返回 `-1`，窗口已关闭返回 `-2` |
| `tjsXwin.focus()` | 用 `XWIN_CNTL_TRY_FOCUS` 请求键盘焦点。原生鼠标处理里点击窗口也会请求焦点 |
| `tjsXwin.close()` | 关闭销毁窗口、释放画布并复位状态 |
| `tjsXwin.size()` | 返回当前画布的 `{ width, height }` |

应用作者需要记住的关键性质：

- **没有单独的 UI 线程。** 绑定不使用 `x_run()` 线程；由 JavaScript
  定时器周期性调用 `poll()`，因此 libuv 事件循环继续掌管定时器、文件、
  网络和 Worker。这与 xterm 的 `callXIM(true)` 路由思路一致，只是搬到
  JS 侧。
- **输入队列。** 最多缓存 64 个键值码，队列满时丢弃最新按键。`Esc`
  由原生事件回调处理：标记窗口关闭并关闭窗口，因此队列排空后下一次
  `poll()` 返回 `-2`。
- **事件驱动的呈现。** JS 绘制只修改 CPU 画布；`present()` 请求重绘，
  原生的 `on_repaint` 回调把画布拷进窗口 graph，由 xserverd 合成。
- **仅主线程可用。** Worker 不能调用 `tjsXwin`；把渲染留在主运行时，
  Worker 用于游戏 AI、压缩、网络或计算。

---

## 35.3 运行时模型：生命周期与数据路径

### 35.3.1 进程与事件循环

```
/bin/tjs run app.js
  └─ CLI 把脚本作为 ES 模块加载并在 QuickJS-ng 中求值
       ├─ setTimeout/setInterval/await Promise  ──▶ libuv 定时器回调
       ├─ await tjs.readFile()/writeFile()      ──▶ libuv fs + 线程池
       ├─ fetch()/WebSocket/tjs.serve()         ──▶ lws 模块 ─▶ lws-evlib ─▶ libuv poll
       │                                              └─▶ wolfSSL ─▶ EwokOS socket ─▶ netd
       └─ tjsXwin.open()                        ──▶ xwin_open ─▶ xserverd 窗口
```

- 主 JS 运行时栈上限为 **384 KiB**，与 EwokOS 主线程 512 KiB 栈匹配；
  由 `txiki-ewokos.patch` 强制，失控递归会变成 JavaScript 异常而不是
  打爆 C 栈。
- `Worker` 运行在真实 pthread 上（内核栈 1 MiB），JS 栈同样是 384 KiB。
  消息使用上游进程内 `MessageChannel`/结构化克隆实现，经 `uv_async`
  投递；支持 128 KiB 负载、`SharedArrayBuffer`、`Atomics` 和
  `MessagePort`。
- `tjs.spawn()` 走 libuv 的 `fork()`/`execve()` 路径，stdio 使用普通
  管道；因为 EwokOS 没有 `SIGCHLD`，libuv 用内部 20 ms `uv_timer_t`
  调 `waitpid(WNOHANG)` 回收子进程。EwokOS 对所有子进程都报告状态
  `0`，所以 `exit_status` 恒为 `0`、`term_signal` 恒为 `null`；但生命
  周期完成仍可靠。
- `tjs.exec()` 替换进程镜像（`execvp`），成功时不返回。
- `uv_signal` / `tjs.addSignalListener()` 返回 `ENOSYS`，因为 EwokOS
  没有把 `sigaction` 投递到 libuv self-pipe 的机制；`subprocess.kill()`
  通过 EwokOS 信号系统调用可用。
- `tjs.watch()` 报 `ENOSYS`（`uv_fs_event` 未实现）。

### 35.3.2 贪吃蛇的一帧如何穿过整个栈

这张图是每个 `tjsXwin` 游戏的心智模型：

```
 每 33 ms（libuv 上的 setInterval）：
   tjsXwin.poll()
      ├─ x_poll_event()  ─── 读取待处理 X 事件
      ├─ xwin_dispatch_event() ── 把按键事件推进 64 项 JS 按键队列
      └─ 返回下一个键值码（-1 无，-2 已关闭）
   JS 游戏逻辑（贪吃蛇/俄罗斯方块状态、碰撞、计分）
   JS 绘制：tjsXwin.clear/fillRect/pixel ── 写入 CPU ARGB 画布
   tjsXwin.present()
      └─ xwin_repaint() ──▶ xserverd 计算脏矩形
           └─ 原生 on_repaint 回调 memcpy(canvas → window graph)
                └─ xserverd 合成到 framebuffer
```

原生 repaint 回调在 X 服务器请求重绘时于 txiki.js 进程内运行；它逐行
`memcpy`，因此 `present()` 的成本只有画布拷贝加 X 重绘请求。游戏因此
会选较小的画布（贪吃蛇为 560×440），并只在状态变化或固定 tick 时重绘。

---

## 35.4 能力与边界

### 35.4.1 目前可用的能力

| 领域 | 接口 | 实现 |
|---|---|---|
| **引擎** | 现代 ECMAScript、ES 模块、`import.meta.url`、384 KiB 栈、内存上限 | QuickJS-ng 0.18.0，`system/basic/libs/quickjs/`（`libquickjs.a`、`quickjs.h`） |
| **CLI / 生命周期** | `/bin/tjs --version`、`tjs eval "…"`、`tjs run FILE`、REPL、`tjs.version`、`tjs.cwd`、`tjs.exit()` | 上游 txiki.js CLI + 内置 `run-main`/`run-repl` |
| **异步核心** | `setTimeout`、`setInterval`、`clearTimeout`、Promise/async-await、`AbortController` | libuv + 内置核心 JS |
| **文件系统与流** | `tjs.readFile` / `tjs.writeFile`（异步）、上游 fs API、`TextEncoder`/`TextDecoder`、`CompressionStream`/`DecompressionStream`（`gzip`、`deflate`、`deflate-raw`） | `mod_fs.c`、`miniz.c`（`txiki-ewokos.patch` 增加 raw-deflate 探测） |
| **URL** | `URL`、`URLSearchParams` | Ada 解析器（`deps/ada`） |
| **哈希** | `import { createHash } from 'tjs:hashing'`：md5、sha1、sha224、sha256、sha384、sha512、sha512_224/256、sha3_* | wolfSSL（`src/txiki_hashing.c`） |
| **TCP / UDP / 原生 POSIX socket** | `tjs.listen('tcp', …)`、`tjs.connect('tcp'\|'udp', …)`、`tjs:posix-socket` `PosixSocket` 的 UDP `sendmsg`/`recvmsg`、TCP listen/accept、`uv_poll` | libuv + EwokOS `libsocket`/netd + `mod_posix-socket.c` |
| **HTTP / HTTPS** | 全局 `fetch`，支持流式请求体、重定向、Cookie（`$TJS_HOME/cookies.txt`）、gzip/deflate 解码、`AbortController`、经 lws 的 HTTP(S) 代理/SOCKS5 | 上游 `httpclient.c`、`lws-evlib.c`、libwebsockets-upstream + wolfSSL |
| **WebSocket** | 全局 `WebSocket`（`ws://`、`wss://`），文本/二进制/关闭握手；CA bundle 或 `--tls-ca FILE` / `TJS_CA_BUNDLE` / `SSL_CERT_FILE` 校验证书，`fetch(..., { allowInsecure: true })` | 上游 `ws.c`、lws + wolfSSL |
| **HTTP/WS 服务端** | `tjs.serve({ port, listenIp, fetch, websocket })`，HTTP GET/POST/404 与 `ctx.server.upgrade(req)` WebSocket 升级 | 上游 `httpserver.c` + lws |
| **并发** | `Worker`、`MessageChannel`、结构化克隆、128 KiB 负载、`SharedArrayBuffer` + `Atomics` | pthread + `uv_async` |
| **进程** | `tjs.spawn()` 管道捕获 stdout/stderr；`tjs.exec()` 替换进程镜像 | libuv 进程 + EwokOS `proc_exec` 修复 |
| **图形** | `globalThis.tjsXwin`——一个 X 窗口、32 位 ARGB 画布、裁剪矩形填充、像素、按键队列、`present`、`focus`、`size`、`close` | `projects/txiki/src/mod_xwin.c` |

可选测试及其源码见 [`projects/txiki/README.md`](../../projects/txiki/README.md)：
`hello.js`、`worker-main.js`/`worker-sab.js`、`process.js`、`net-tcp.js`、
`http-fetch.js`、`ws-echo.js`、`serve.js`、`compression.js`、
`hashing.js`、`posix-socket.js`、`snake.js`、TLS 夹具，以及选定的上游
libuv 测试运行器（`uv_tests`）。

### 35.4.2 已知限制与诚实边界

| 限制 | 实际影响 |
|---|---|
| **纯 IPv4 socket 栈** | `socket(AF_INET6, …)` / `AF_UNIX` 返回 `EAFNOSUPPORT`；没有 Unix 域 socket 或控制消息。`socketpair(SOCK_STREAM)` 用 loopback TCP 模拟。 |
| **无动态加载 / 无 FFI / 无 WASM / 无 SQLite** | 只能使用编进 `/bin/tjs` 的模块；添加原生模块意味着往 `projects/txiki` 加源码或扩展 `mod_xwin.c`。 |
| **`tjs.connect('tls')` 是桩** | 没有通用 TLS socket；用 lws 的 `https://`/`wss://`。 |
| **WebCrypto（`crypto.subtle`）是桩** | 仅提供 polyfill 启动时读取的常量，调用会抛“not available”；哈希用 `tjs:hashing`。 |
| **`tjs.watch()` / `uv_signal` 返回 `ENOSYS`** | 没有文件监视和 JS 信号监听；替代方案是轮询或子进程 kill。 |
| **子进程退出状态恒为 0** | `subprocess.wait()` 报 `exit_status: 0` / `term_signal: null`；需要判断失败时要自己检查子进程输出。 |
| **非 CSPRNG 的 `uv__random_ewokos()`** | 仅用于非密码学随机；密码学/TLS 熵需要真正的熵源（见 §35.2.2） |
| **网络协议限制** | HTTP/2 已编入但未测试；HTTP/3/QUIC 关闭；wolfSSL 单线程构建并由互斥锁串行化，因此并发 TLS 可用但加密不并行；Gaokun3 工厂镜像复测中外部 HTTPS/WSS 未测。 |
| **主线程单窗口** | `tjsXwin` 在主 JS 线程拥有一个窗口和一块画布；JS 侧没有原生控件、字体、菜单或对话框。需要完整桌面控件时用原生 C++/widget++。 |
| **栈与帧限制** | 主线程/Worker JS 栈 384 KiB；受 EwokOS 512 KiB 主栈与 pthread 限制；深递归抛 `RangeError`。 |

---

## 35.5 构建、安装与测试

把 EwokOS AArch64 交叉工具链放到 `PATH`。可选项目会把两个固定上游
checkout 拉取到被忽略的 `projects/txiki/third_party/` 目录，并应用
EwokOS 补丁：

```sh
git submodule update --init --recursive
make -C projects/txiki fetch
```

### AArch64 virt

```sh
make -C porting.qemu/kernel ARCH=aarch64 PAGE_SIZE=16k QEMU_MEM=1024
make -C porting.qemu/system ARCH=aarch64 x_sys
make -C projects/txiki ARCH=aarch64 HW=virt js-tests-install uv-tests-install snake-install
make -C porting.qemu/system ARCH=aarch64 projs txiki
python3 porting.qemu/test_txiki.py --workers --process --loopback
```

- `x_sys` 构建图形 SDK（QuickJS-ng 作为 AArch64 基础库的一部分被编译，
  XWin 库也会安装）。
- `make -C projects/txiki … js-tests-install snake-install` 把 JS 测试
  放到 `/home/root`，把贪吃蛇放到 `/bin/snake.js`；`uv-tests-install`
  可选。
- `projs txiki` 运行顶层 `projects/txiki` 目标，先构建
  `libwebsockets-upstream`，再构建 `/bin/tjs`，最后整理最终 rootfs。
- 冒烟测试从 `porting.qemu/system/build_aarch64` 复制一份一次性控制台
  依赖子集到临时 ext3 镜像，并以 `virt`/TCG 启动 QEMU。它检查 CLI
  版本、相对/绝对脚本路径、`import.meta.url`、定时器和 `/tmp` 文件
  I/O；`--workers` 增加 Worker/SharedArrayBuffer/MessageChannel，
  `--process` 增加子进程 spawn 与缺失二进制失败，`--loopback` 增加通过
  guest `netd` 的隔离 hubport TCP 往返（不通宿主或局域网）。

成功标志：`txiki.js smoke test PASS`。

### Gaokun3

```sh
make -C hardwares/qcom/8gen3/system ewokos="$PWD" GAOKUN3=1 x_sys
make -C projects/txiki ARCH=aarch64 HW=8gen3 snake-install
make -C hardwares/qcom/8gen3/system ewokos="$PWD" GAOKUN3=1 projs txiki
```

[`docs/txiki.md`](../../docs/txiki.md) 记录的 Gaokun3 工厂镜像复测中，
`/bin/tjs --version` 报告 `v26.11.0` 与 QuickJS-ng 0.18.0；相对/父目录
路径的定时器与文件往返、Worker/MessageChannel/SAB/Atomics、子进程、
压缩，以及 loopback TCP/UDP/poll/HTTP fetch/WebSocket 都通过。用板卡
常规打包烧写流程安装暂存 rootfs。

### 宿主侧单元测试

两个脚本无需启动系统即可在宿主运行：

```sh
sh system/basic/libs/quickjs/tests/run-host.sh
sh system/basic/libc/libewoksys/tests/run_realpath.sh
```

QuickJS 宿主测试检查 `JS_CopyNumberArray`、`JS_CompareNumberArray`
和 EwokOS 堆上限计账；realpath 宿主测试用 ASan/UBSan 在替身 VFS 上
编译运行 libc 实现。

### 在 QEMU guest 中运行

在 guest 控制台（`login:` → shell）：

```text
/bin/tjs --version
/bin/tjs eval "console.log('hi')"
/bin/tjs run /home/root/hello.js
/bin/tjs run /home/root/worker-main.js
/bin/tjs run /home/root/net-tcp.js
```

图形应用需要先启动 X 会话（`x_sys` 镜像里的 `misa` 桌面），在其终端
运行 `/bin/tjs run /bin/snake.js`；原生俄罗斯方块可从应用网格启动
`Tetris`，或在 X 终端运行 `/apps/tetris/tetris`。

---

## 35.6 教程一：贪吃蛇——完整的 txiki.js 应用

[`projects/txiki/tests/snake.js`](../../projects/txiki/tests/snake.js)
是 329 行纯 JavaScript，除 `tjsXwin` 外没有自己的原生模块。它展示了
完整的 `tjsXwin` 应用循环：窗口、画布、输入队列、固定速率游戏时钟、
渲染和游戏状态。

### 操作与安装

```sh
make -C projects/txiki ARCH=aarch64 HW=virt snake-install
```

然后在 X 会话中：

```text
/bin/tjs run /bin/snake.js
```

- 方向键控制；第一下方向键开始游戏。
- `P` 暂停/继续。
- 游戏结束后 `Enter` 或 `Space` 重开。
- `Esc` 或窗口关闭按钮退出。
- 如果键盘焦点还在 xterm 上，点击游戏窗口（或 Alt-Tab）；`tjsXwin.open()`
  也会请求焦点并在 300 ms 后重试。

### 35.6.1 常量与棋盘几何

```js
const COLS = 28, ROWS = 20, CELL = 20, HUD_H = 40;
const WIDTH = COLS * CELL;              // 560
const HEIGHT = ROWS * CELL + HUD_H;     // 440
const COLOR_BG = 0xff0b1310;            // 0xAARRGGBB
```

贪吃蛇自己画 5×7 位图字体：每个字形是 5 个列字节（bit 0 为顶行），
`drawText()` 把位展开成 `fillRect` 调用。画布拥有每个像素，因此不需要
链接字体或文本 API。同一辅助函数也能在俄罗斯方块移植（§35.7）里显示
分数、等级、HOLD/NEXT 标签等。

### 35.6.2 打开窗口与事件泵

```js
const xwin = globalThis.tjsXwin;
xwin.open(WIDTH, HEIGHT, 'Snake - txiki.js');
xwin.focus();
setTimeout(() => xwin.focus(), 300);   // 映射后补一次焦点
```

主循环是 libuv 循环上的 33 ms `setInterval`。每个 tick 先排空按键队列，
再按固定 `tickMs` 推进游戏：

```js
setInterval(() => {
    for (;;) {
        const key = xwin.poll();
        if (key === -1) break;          // 队列空
        if (key === -2) tjs.exit(0);    // 窗口已关闭
        handleKey(key);
    }

    const now = Date.now();
    if (gameOver || paused || !started) {
        last = now;
        return;
    }
    acc += now - last;
    last = now;

    let moved = false;
    while (acc >= tickMs && !gameOver) {
        acc -= tickMs;
        step();
        moved = true;
    }
    if (moved) draw();
}, 33);
```

为什么用累加器而不是每个定时器 tick 都移动？`setInterval` 是呈现节拍
（约 30 Hz），`tickMs` 是游戏规则速度（从 140 ms 开始，随分数降到
70 ms）。累加器让移动速度不受定时器抖动影响；暂停/结束时把
`last = now` 复位，避免恢复后瞬间补一堆步。

键值码就是
[`ewoksys/keydef.h`](../../system/basic/libc/libewoksys/ewoksys/include/ewoksys/keydef.h)
中的数字：`KEY_RIGHT=4`、`KEY_UP=5`、`KEY_LEFT=19`、`KEY_DOWN=24`、
`KEY_ENTER=13`、`KEY_SPACE=32`，字符键（如 `'p' = 112`）以 ASCII 值
到达。`handleKey()` 忽略直接反向
（`d.x === -dir.x && d.y === -dir.y`），把下一个方向缓存在 `nextDir`，
在 `step()` 中生效，因此两个 tick 之间的多次按键不会让蛇掉头撞自己。

### 35.6.3 游戏状态与规则

状态就是几个普通变量：`snake`（`{x,y}` 数组，头在前）、
`dir`/`nextDir`、`food`、`score`、`best`、`gameOver`、`paused`、
`started`、`tickMs`、`acc`、`last`。

- `reset()` 在中央放一条长度 4、朝右的蛇，清零分数并放置食物。
- `placeFood()` 随机尝试 2000 个空闲格，棋盘几乎满时做确定性扫描；
  没有空格则结束游戏。
- `step()` 移动蛇头，检查撞墙/撞自己，吃到食物（`+10` 分、生成新食物、
  每 50 分加速：`tickMs = Math.max(70, 140 - Math.floor(score / 50) * 10)`），
  否则弹出尾巴。
- `endGame()` 设置 `gameOver` 并更新内存里的最高分。

### 35.6.4 绘制与呈现

每次重绘：

1. `xwin.clear(COLOR_BG)` 清空整块画布；
2. 画棋盘背景、网格线和围墙；
3. 用位图字体画 HUD（`SCORE`、`SNAKE`）；
4. 画食物（两个嵌套方块）和从尾到头的蛇格（`drawCell()` 带内边距）；
5. 画 GAME OVER / PRESS ARROW / PAUSED 覆盖层；
6. 末尾只调用一次 `xwin.present()`。

`present()` 必须在画布完成后调用，因为 xserverd 请求重绘时原生
`on_repaint` 回调会把画布同步拷进窗口 graph。第一次 `present()` 之前
的绘制无成本；只画不 `present()` 则窗口保持空白。

### 35.6.5 可复用的 `tjsXwin` 应用骨架

任意 EwokOS JavaScript 游戏的最小事件循环骨架：

```js
const xwin = globalThis.tjsXwin;
if (!xwin) throw new Error('tjsXwin is not available in this build');

xwin.open(320, 240, 'My EwokOS app');
xwin.focus();
setTimeout(() => xwin.focus(), 300);

setInterval(() => {
    for (;;) {
        const key = xwin.poll();
        if (key === -1) break;
        if (key === -2) tjs.exit(0);
        onKey(key);
    }
    update();
    render();          // xwin.clear/fillRect/pixel...
    xwin.present();
}, 33);
```

学习时可以继续做的扩展：

- **最高分持久化**：异步
  `await tjs.writeFile('/home/root/snake.best', String(best))` 和
  `new TextDecoder().decode(await tjs.readFile(...))`。
- **寻路 AI**：在 `Worker` 里为第二条蛇或自动寻路计算路径；Worker
  不能碰 `tjsXwin`，用 `postMessage` 把选好的方向发回主线程。
- **联机对战**：`tjs.listen('tcp', ...)` / `tjs.connect('tcp', ...)`
  配合 `Uint8Array` 流，在 loopback 与 netd 上可用；见
  `tests/net-tcp.js`。
- **常见坑**：忘记 `present()`（空白窗口）；在 Worker 里调用
  `tjsXwin`（undefined）；用同步死循环阻塞主循环（输入和重绘停住）；
  不点击窗口就假设已有键盘焦点。

---

## 35.7 教程二：俄罗斯方块——原生参考实现与 txiki.js 移植

仓库里的俄罗斯方块是**原生 C++/widget++ 应用**，
[`system/xwin/apps/tetris/tetris.cc`](../../system/xwin/apps/tetris/tetris.cc)
（794 行），由 `x_sys` 构建，连同启动图标安装到 `/apps/tetris`。它是
很好的第二个教程，因为：

1. 它展示了原生 `x++`/`widget++` 应用模型（`WidgetWin`、`RootWidget`、
   `Widget`、`widgetXRun`）；
2. 它完整的游戏模型可以作为移植到 txiki.js 的蓝图，复用贪吃蛇的画布和
   事件循环模式。

### 35.7.1 构建、安装与启动

`system/xwin/apps/Makefile` 在 `DIRS` 中列出 `tetris`，正常图形构建
会编译它：

```sh
make -C porting.qemu/system ARCH=aarch64 x_sys
```

应用 Makefile 把 `res/`（含 `res/icon.png`）拷到
`rootfs/apps/tetris`，并用 EwokOS C++ 工具链编译 `tetris.cc` 后链接
`/apps/tetris/tetris`，链接参数为
`$(EWOK_LIB_X) $(EWOK_LIB_GRAPH) $(EWOK_LIBC) -lcxx`。桌面启动器
（`xapps`，[`system/xwin/apps/xapps/xapps.cc`](../../system/xwin/apps/xapps/xapps.cc)）
扫描 `/apps`：目录里存在与目录同名的可执行文件
（`/apps/tetris/tetris`）就视为应用，图标使用 `res/icon.png`（或主题
覆盖）。可从应用网格启动，或在 X 终端运行 `/apps/tetris/tetris`。

操作：`Left`/`Right` 移动，`Down` 软降，`Up`/`X` 顺时针旋转，`Z` 逆
时针旋转，`Space` 硬降，`C` 暂存/交换，`P` 暂停，`R` 重开。点击窗口
获取焦点并启用 XIM 输入。

### 35.7.2 原生架构走查

```cpp
X x;
WidgetWin win;
RootWidget* root = new RootWidget();
win.setRoot(root);
root->setType(Container::VERTICAL);
root->setAlpha(false);
TetrisWidget* game = new TetrisWidget();
root->add(game);
root->focus(game);
win.open(&x, -1, -1, -1, 420, 640, "Tetris",
         XWIN_STYLE_NORMAL | XWIN_STYLE_NO_BG_EFFECT);
win.callXIM(true);
win.setTimer(30);
widgetXRun(&x, &win);
```

- `TetrisWidget` 继承 `Widget`，重写三个回调：
  `onRepaint(graph_t*, XTheme*, const grect_t&)`、`onIM(xevent_t*)` 与
  `onTimer(timerFPS, timerSteps)`。`widgetXRun()` 驱动事件循环；
  `win.setTimer(30)` 请求 30 FPS 定时回调；`callXIM(true)` 把键盘输入
  经输入法代理路由。
- **类内状态**：`board_[20][10]`、旋转掩码 `masks_[7][4]`、当前
  `curType_`/`curRot_`/`px_`/`py_`、预览队列 `nextQ_[3]`、
  `holdType_`/`holdUsed_`、`score_`/`lines_`/`level_`、
  `paused_`/`gameOver_`/`grounded_`、`lastGravity_`/`lockStart_`/
  `lockResets_`，以及 7-bag 的 `bag_`/`bagIdx_`。
- **方块**：`kCols = 10`、`kRows = 20`、`kTypes = 7`；每种四格骨牌是
  4×4 位掩码（`rotateMask()` 旋转；O 块不旋转）；`collides()` 用当前
  掩码检查墙壁、地板和已锁定格；`tryMove()` 与 `tryRotate()` 应用六项
  踢墙表 `kKicks`；`spawn()` 从 `x=3, y=0` 开始，被挡则置
  `gameOver_`。
- **随机发生器**：`refillBag()` 对类型 0–6 做 Fisher–Yates 洗牌；
  `bagNext()`/`takeNext()` 维护 3 个 NEXT 预览。
- **锁定延迟与重力**：`refreshGround()` 在方块落地时启动 500 ms 锁定
  计时（`kLockDelayMs`），每块最多允许 15 次锁定重置
  （`kMaxLockResets`）；`onTimer()` 按等级表 `gravityMs()`（1 级
  800 ms 到 ≥15 级 50 ms）推进重力，并在延迟后锁定。`softDrop()` 每格
  1 分；`hardDrop()` 每格 2 分并立即锁定。
- **消行与计分**：`lockPiece()` 写入方块并消行（`clearLines()`），
  1/2/3/4 行分别得 `100/300/500/800 × level_`，更新 `lines_` 与
  `level_ = lines_ / 10 + 1`；顶部溢出置 `gameOver_`。`doHold()` 每块
  只能暂存一次。
- **渲染**：`drawBlock()` 用暗/亮边画出倒角方块；`drawGhostBlock()`
  用 `mixColor` 画落点虚影；`drawBoard()` 画网格、锁定块、虚影和当前
  方块；`drawPanel()` 画 HOLD、NEXT、SCORE、LINES、LEVEL 与操作提示；
  `drawOverlay()` 画 PAUSED/GAME OVER。`onRepaint()` 根据控件矩形计算
  布局：`cell = min(availW / 10, availH / 20)`，面板宽度限制在
  110–180 px，最小格 6 px，因此棋盘会随 420×640 窗口缩放。

### 35.7.3 把游戏模型移植到 txiki.js

思路是把**规则**留在 JavaScript 里，用 §35.6 的 `tjsXwin` 循环替换
原生控件层。下表是翻译对照：

| 原生（`tetris.cc`） | txiki.js / `tjsXwin` 对应 |
|---|---|
| `WidgetWin` + `RootWidget` + `widgetXRun()` | `tjsXwin.open(width, height, title)` + `setInterval(..., 33)` 泵 |
| `win.setTimer(30)` + `Widget::onTimer()` | `setInterval(..., 33)` + 用 `Date.now()` 调重力与锁定延迟 |
| `kernel_tic_ms(0)` | `Date.now()`（毫秒） |
| `Widget::onIM()` | `tjsXwin.poll()` 键值码（同一套 `keydef.h` 数字） |
| `graph_fill_rect()` | `tjsXwin.fillRect()` |
| `graph_draw_text_font()` / `XTheme` 字体 | 贪吃蛇的 5×7 位图字体辅助函数（`drawText`）或矩形数字 |
| `graph_get_dark_color()` / `graph_get_bright_color()` | 用于方块倒角的小型 JS 颜色明暗辅助 |
| `Widget::onRepaint()` + `update()` | 用 `fillRect` 重画 CPU 画布并调用 `tjsXwin.present()` |
| `res/icon.png` + `/apps/tetris/tetris` | 桌面应用约定（原生）；JS 游戏安装为脚本（如 `/bin/snake.js`），用 `/bin/tjs run` 启动 |

#### 1. 常量、掩码与碰撞

把原生表直接抄进 JavaScript：

```js
const COLS = 10, ROWS = 20, TYPES = 7, NEXT = 3;
const LOCK_MS = 500, MAX_LOCK_RESETS = 15;
const COLORS = [
    0xff00e5ff, 0xffffd400, 0xffb14cff, 0xff3ddc5a,
    0xffff3b30, 0xff2f6bff, 0xffff9800,
];
const BASE_MASKS = [0x00f0, 0x0066, 0x0072, 0x0036, 0x0063, 0x0071, 0x0074];

function rotateMask(m) {
    let r = 0;
    for (let y = 0; y < 4; y++) {
        for (let x = 0; x < 4; x++) {
            if (m & (1 << (y * 4 + x)))
                r |= 1 << (x * 4 + (3 - y));
        }
    }
    return r;
}

const MASKS = BASE_MASKS.map((base, type) => {
    const rots = [base];
    for (let r = 1; r < 4; r++) rots.push(rotateMask(rots[r - 1]));
    if (type === 1) return [base, base, base, base]; // O 块
    return rots;
});

function collides(board, type, rot, x, y) {
    const m = MASKS[type][rot];
    for (let cy = 0; cy < 4; cy++) {
        for (let cx = 0; cx < 4; cx++) {
            if (!(m & (1 << (cy * 4 + cx)))) continue;
            const bx = x + cx, by = y + cy;
            if (bx < 0 || bx >= COLS || by >= ROWS) return true;
            if (by >= 0 && board[by][bx]) return true;
        }
    }
    return false;
}
```

同一套 4×4 掩码表示让移动、旋转、落点虚影和消行都能直接对照原生方法
翻译。

#### 2. 7-bag 随机发生器与预览队列

```js
let bag = [];
function bagNext() {
    if (bag.length === 0) {
        bag = [0, 1, 2, 3, 4, 5, 6];
        for (let i = bag.length - 1; i > 0; i--) {
            const j = Math.floor(Math.random() * (i + 1));
            [bag[i], bag[j]] = [bag[j], bag[i]];
        }
    }
    return bag.pop();
}
```

像原生类一样维护 3 元素 `nextQ` 和 `holdType`/`holdUsed`。QuickJS
的 `random` 对游戏足够；需要确定性回放时再改用 `tjs`。

#### 3. 主循环里的重力、锁定延迟与输入

原生 `onTimer` + `onIM` 合成一个 33 ms 定时器：先排空按键，再检查
锁定/重力截止时间：

```js
const KICKS = [[0, 0], [-1, 0], [1, 0], [-2, 0], [2, 0], [0, -1]];
const GRAVITY_MS = [800, 720, 630, 550, 470, 380, 300, 220,
                    160, 120, 100, 85, 70, 60, 50];

setInterval(() => {
    for (;;) {
        const key = xwin.poll();
        if (key === -1) break;
        if (key === -2) tjs.exit(0);
        handleKey(key);               // Left/Right/Down、Up/X、Z、Space、C、P、R
    }

    const t = Date.now();
    if (paused || gameOver) { return; }

    if (grounded) {
        if (t - lockStart >= LOCK_MS) { lockPiece(); draw(); }
    } else if (t - lastGravity >= GRAVITY_MS[Math.min(level, 15) - 1]) {
        lastGravity = t;
        if (!collides(board, cur.type, cur.rot, cur.x, cur.y + 1)) cur.y++;
        if (collides(board, cur.type, cur.rot, cur.x, cur.y + 1)) {
            grounded = true;
            lockStart = t;
            lockResets = 0;
        }
        draw();
    }
}, 33);
```

`tryRotate(dir)` 完全照搬 `tryRotate()`：按六项 `KICKS` 依次尝试
`(px + kx, py + ky)` 与旋转后的掩码，提交第一个无碰撞候选。只有落地
且移动/旋转成功、且 `lockResets < MAX_LOCK_RESETS` 时才重置锁定计时，
与 `refreshGround(true)` 一致。

#### 4. 绘制方块、虚影与面板

JavaScript 里的紧凑倒角方块，配合一个小的 ARGB 明暗辅助函数：

```js
function shade(color, f) {
    const a = (color >>> 24) & 0xff;
    const ch = c => Math.max(0, Math.min(255, Math.round(c * f)));
    return ((a << 24) | (ch((color >>> 16) & 0xff) << 16) |
            (ch((color >>> 8) & 0xff) << 8) | ch(color & 0xff)) >>> 0;
}

function drawBlock(x, y, s, color) {
    const dark = shade(color, 0.62), bright = shade(color, 1.25);
    const bevel = Math.max(2, Math.floor(s / 6));
    xwin.fillRect(x, y, s, s, dark);
    xwin.fillRect(x + 1, y + 1, s - 2, s - 2, color);
    xwin.fillRect(x + 1, y + 1, s - 2, bevel, bright);
    xwin.fillRect(x + 1, y + 1, bevel, s - 2, bright);
    xwin.fillRect(x + 1, y + s - 1 - bevel, s - 2, bevel, dark);
    xwin.fillRect(x + s - 1 - bevel, y + 1, bevel, s - 2, dark);
}
```

其余一一对应：网格线用 `fillRect(..., 1)`，虚影用低对比矩形，面板文字
用贪吃蛇的位图字体。420×640 画布的简单布局：`pad = 12`，棋盘
`cell = Math.min((width - panel - 3 * pad) / COLS, (height - 2 * pad) / ROWS)`，
左侧棋盘、右侧面板、暂停/结束时在棋盘上画覆盖层；`draw()` 末尾调用
`xwin.present()`。

#### 5. 得到什么、放弃什么

- **得到**：整个游戏都是 JavaScript；改动规则无需 C++ 重新构建；可
  直接复用 `tjs` 网络（排行榜或联机）、Worker（AI）等能力；与原生应用
  共用同一窗口管理器、合成器、XIM 和键值码。
- **放弃**：`tjsXwin` 只是一块原始画布——没有原生控件、系统字体引擎、
  菜单、对话框、主题集成或独立 UI 线程。带 widget++/主题的精美桌面
  应用仍应选原生 `tetris.cc`；txiki.js 移植更适合快速脚本、原型、教学
  以及需要 JS 网络/压缩/Worker 的应用。

---

## 35.8 测试、验证与调试

### 本分支的自动检查

| 检查 | 命令 | 证明什么 |
|---|---|---|
| QEMU 冒烟 | `python3 porting.qemu/test_txiki.py --workers --process --loopback` | 版本、相对/绝对脚本、模块 URL、定时器、文件 I/O、Worker+SAB+MessageChannel、子进程 spawn 失败、经 netd 的隔离 loopback TCP——输出以 `txiki.js smoke test PASS` 结束 |
| QuickJS 宿主 | `sh system/basic/libs/quickjs/tests/run-host.sh` | EwokOS 数组辅助函数与堆上限计账 |
| realpath 宿主 | `sh system/basic/libc/libewoksys/tests/run_realpath.sh` | 相对 cwd 与 `..` 规范化（ASan/UBSan） |
| 可选 libuv | `make -C projects/txiki ARCH=aarch64 HW=virt uv-tests-install`，然后在 guest 跑 `/bin/uv_tests` | 选定的上游 libuv loop/timer/fs/TCP/UDP/线程测试，每个测试 fork 隔离 |

上面的构建与 QEMU 测试在 AArch64 `virt` QEMU 目标上运行；
[`docs/txiki.md`](../../docs/txiki.md) 记录的 Gaokun3 工厂镜像复测则把
同一运行时跑在真实板卡上（txiki.js 26.11.0 / QuickJS-ng 0.18.0）。

### 在 guest 中调试应用

- `/bin/tjs --version` 证明二进制和引擎已就位。
- `/bin/tjs eval "console.log(tjs.version)"` 在不创建文件的情况下检查
  运行时。
- 从 `/home/root` 运行脚本，让相对路径走到 `realpath()`；冒烟测试专门
  检查 `hello.js`、`./meta.js` 和绝对路径。
- 用 `make -C projects/txiki ARCH=aarch64 HW=virt js-tests-install`
  安装可选测试脚本，逐个运行（`/bin/tjs run /home/root/hashing.js`、
  `serve.js`、`compression.js`、`posix-socket.js`、`http-fetch.js`、
  `ws-echo.js`）。
- 图形应用：确认 X 会话已启动（带 `misa` 桌面的 `x_sys` 镜像），在
  终端运行 `/bin/tjs run /bin/snake.js`，按键无响应时点击游戏窗口；若
  提示 `tjsXwin is not available in this build`，说明没有用图形 SDK
  链接绑定。
- 原生应用：`make -C porting.qemu/system ARCH=aarch64 x_sys` 同时构建
  `/apps/tetris/tetris` 和桌面；确认可执行文件旁边有
  `apps/tetris/res/icon.png` 供启动器显示图标。

### 延伸阅读

- [`docs/txiki.md`](../../docs/txiki.md)——构建命令（virt 与 Gaokun3）、
  AArch64 冒烟测试、工厂镜像复测记录。
- [`projects/txiki/README.md`](../../projects/txiki/README.md)——完整
  能力说明、测试输出、兼容性细节与剩余工作（HTTP/2 互操作、通用 TLS
  模块、WebCrypto）。
- [`system/network/libs/libwebsockets-upstream/UPSTREAM.md`](../../system/network/libs/libwebsockets-upstream/UPSTREAM.md)
  ——上游 lws 配置与 EwokOS 补丁清单。
- [`system/basic/libs/quickjs/README.md`](../../system/basic/libs/quickjs/README.md)
  ——QuickJS-ng 版本、EwokOS 分配器计账与数组辅助函数。

---

## 35.9 小结

- EwokOS 上的 txiki.js 是一个**完整的静态 JavaScript 应用运行时**：
  QuickJS-ng 0.18.0 + 上游 txiki.js 26.11.0 + libuv +
  libwebsockets v5.1.0 + wolfSSL + EwokOS libc/socket/netd/XWin 服务，
  安装为 `/bin/tjs`。
- 它的**能力**覆盖 ES 模块、定时器/文件/流、URL、哈希/压缩、TCP/UDP
  （IPv4）、HTTP(S)/WebSocket 客户端与服务端、
  Worker/MessageChannel/SAB/Atomics、子进程，以及单窗口 ARGB 画布绑定
  `tjsXwin`。
- 它的**限制是明确的**：纯 IPv4 socket、通用 TLS 与 WebCrypto 为桩、
  无 WASM/SQLite/FFI、无文件监视/信号监听、子进程退出状态恒为 0，且
  图形绑定是主线程单画布。
- **贪吃蛇**展示了完整的 txiki.js 游戏循环：`tjsXwin` 窗口 + ARGB
  画布 + `poll()` 按键队列 + 33 ms libuv 定时器 + 固定步长规则 +
  `present()`。
- **俄罗斯方块**展示了原生侧（`Widget`/`WidgetWin`/`widgetXRun`），
  并给出完整规则蓝图——7-bag、预览/暂存、踢墙、锁定延迟、计分与响应式
  绘制——可按 §35.7 的映射转写成 `tjsXwin` JavaScript 游戏。
