# 37 Desktop 2：EwokOS 原生 Wayland 桌面——架构、技术原理与使用说明

> 语言：[English](37-wayland.md) | **中文**
>
> 目标：理解 EwokOS 的 **Desktop 2** 原生 Wayland 会话如何工作：
> wire 协议服务端、`ewwl` 客户端库、共享内存缓冲区、软件合成与显示管线、
> 桌面 Shell 与常驻 NSH、输入/输入法/触摸/锁屏处理，以及会话安全模型。
> 同时介绍如何在 QEMU 上构建、发布、运行和测试该桌面，以及如何使用
> 启动器、窗口、工作区、设置和 `ewctl` 控制工具。
>
> 本章建立在 [12 编写自己的应用](12-apps.zh.md)、
> [13 图形与窗口系统](13-graphics.zh.md)、
> [18 常用库](18-libs.zh.md)、
> [20 xwm](20-xwm.zh.md)、
> [22 xserverd 合成器](22-xserverd-render.zh.md)、
> [35 txiki.js](35-txiki-js.zh.md) 与
> [36 Native Shell（NSH）](36-nsh.zh.md) 之上。术语汇总见
> [术语表](99-glossary.zh.md)。

下文每个代码引用都指向本仓库真实存在的文件：

| 部件 | 文件 |
|---|---|
| Wayland 合成器、Shell 与服务 | [`system/xwin/apps/ewwayd/`](../../system/xwin/apps/ewwayd/) |
| 协议帧格式与接口定义 | [`wire.h`](../../system/xwin/apps/ewwayd/wire.h)、[`server.h`](../../system/xwin/apps/ewwayd/server.h)、[`state.h`](../../system/xwin/apps/ewwayd/state.h) |
| 协议服务与对象分发 | [`server.c`](../../system/xwin/apps/ewwayd/server.c) |
| Wire 客户端库 | [`system/xwin/libs/ewwl/`](../../system/xwin/libs/ewwl/)、[`ewwl.c`](../../system/xwin/libs/ewwl/ewwl.c)、[`ewwl.h`](../../system/xwin/libs/ewwl/include/ewwl.h)、[`README.md`](../../system/xwin/libs/ewwl/README.md) |
| 场景、窗口与合成 | [`scene.c`](../../system/xwin/apps/ewwayd/scene.c)、[`wm.c`](../../system/xwin/apps/ewwayd/wm.c)、[`layout.c`](../../system/xwin/apps/ewwayd/layout.c)、[`snapshot-cache.h`](../../system/xwin/apps/ewwayd/snapshot-cache.h) |
| 桌面 Shell、启动器与面板 | [`shell.c`](../../system/xwin/apps/ewwayd/shell.c)、[`panel.c`](../../system/xwin/apps/ewwayd/panel.c)、[`desktop.c`](../../system/xwin/apps/ewwayd/desktop.c)、[`app-registry.h`](../../system/xwin/apps/ewwayd/app-registry.h) |
| 原生显示与输入后端 | [`native.c`](../../system/xwin/apps/ewwayd/native.c)、[`input.c`](../../system/xwin/apps/ewwayd/input.c)、[`touch.c`](../../system/xwin/apps/ewwayd/touch.c) |
| 会话、权限与限额 | [`wlsession.c`](../../system/xwin/apps/ewwayd/wlsession.c)、[`session.c`](../../system/xwin/apps/ewwayd/session.c)、[`lock.c`](../../system/xwin/apps/ewwayd/lock.c) |
| 常驻 Shell（P15） | [`resident.c`](../../system/xwin/apps/ewwayd/resident.c)、[`resident-client.h`](../../system/xwin/apps/ewwayd/resident-client.h)、[`resident-api.h`](../../system/xwin/apps/ewwayd/resident-api.h) |
| 桌面控制 CLI | [`ewctl.c`](../../system/xwin/apps/ewwayd/ewctl.c)、[`desktop-client.h`](../../system/xwin/apps/ewwayd/desktop-client.h) |
| NSH 原生 Wayland 后端 | [`system/xwin/apps/nsh/wayland.c`](../../system/xwin/apps/nsh/wayland.c)、[`main.c`](../../system/xwin/apps/nsh/main.c) |
| Desktop 2 应用与资源 | [`daily.c`](../../system/xwin/libs/ewwl/daily.c)、[`daily.h`](../../system/xwin/libs/ewwl/daily.h)、[`palette.c`](../../system/xwin/libs/ewwl/palette.c)、[`system/xwin/apps/online/`](../../system/xwin/apps/online/)、[`system/xwin/apps/nsh/res/p11/`](../../system/xwin/apps/nsh/res/p11/) |
| Wayland 启动配置 | [`porting.qemu/system/etc/wayland/init.rd`](../../porting.qemu/system/etc/wayland/init.rd) |
| 构建/发布与清单校验 | [`porting.qemu/system/wayland_publish.py`](../../porting.qemu/system/wayland_publish.py)、[`porting.qemu/system/Makefile`](../../porting.qemu/system/Makefile) |
| QEMU 启动与测试 | [`run_wayland_desktop.py`](../../porting.qemu/run_wayland_desktop.py)、[`test_wayland.py`](../../porting.qemu/test_wayland.py)、[`test_wayland_p15.py`](../../porting.qemu/test_wayland_p15.py)、[`test_wayland_p15_recovery.py`](../../porting.qemu/test_wayland_p15_recovery.py)、[`test_wayland_p30_matrix.py`](../../porting.qemu/test_wayland_p30_matrix.py) |
| 上游 Wayland 客户端一致性测试 | [`system/xwin/apps/ewwayd/tests/README.md`](../../system/xwin/apps/ewwayd/tests/README.md)、[`test_upstream.py`](../../system/xwin/apps/ewwayd/tests/test_upstream.py) |
| 未修改内核上的用户态 POSIX IPC 后端 | [`posix_ipc.c`](../../system/basic/libc/libewoksys/ewoksys/src/posix_ipc.c)、[`proc.c`](../../system/basic/libc/libewoksys/ewoksys/src/proc.c) |

---

## 37.1 为什么要有原生 Wayland 桌面

EwokOS 原有桌面使用 **xserverd** 作为合成器、**xwm**（MisaWM）负责窗口策略，
**libx/libx++/Widget++** 负责 X 风格客户端。这套栈紧凑且成熟，但使用自己的
窗口协议，无法直接与上游 Wayland 客户端互通。

**Desktop 2** 增加了一个独立的、可选的本地 Wayland 会话：

- **标准 Wayland wire 语义。** 一个真正的 Wayland 服务端实现了对象/版本模型
  （`wl_display`、`wl_registry`、`wl_compositor`、`wl_shm`、`xdg_wm_base`、
  `wl_output`、`wl_seat`、`wl_data_device_manager`），以及 EwokOS 扩展
  （`ew_window_v1`、`ew_text_v1`、`ew_input_v1`、`ew_gesture_v1`）。
  一致性测试把上游 `libwayland-client` 1.23.1 编译并连接到服务端，证明
  它不只是私有协议。
- **直接显示路径。** 原生模式下 `ewwayd` 直接与
  `/dev/displayman`/`displayd` 通信并输出到显示后端；`xserverd`、`xwm`
  和 `/dev/x` 均不存在。这正是 `etc/wayland/init.rd` 选择的配置。
- **面向 QEMU 与触摸屏调优的软件合成。** CPU 光栅器按输出脏矩形合成窗口、
  装饰、弹窗、Shell 面板和光标，复用快照，并支持逻辑/物理缩放
  （100%/150%/200%、旋转与拆分逻辑输出）。
- **完整的桌面 Shell。** Desktop 2 包含启动器/搜索、三段式顶栏、Dock、
  动态工作区与智能平铺、总览、控制中心、通知、设置、主题、锁屏、显示
  待机、剪贴板/拖放、插件、截图以及日常应用。
- **可选的常驻 NSH Shell。** P15 常驻 NSH worker 根据合成器快照渲染
  面板/启动器/总览 UI，而所有校验、命中测试、输入与回退都留在 `ewwayd`。
- **权限分离与有界资源。** `wlsession` 是唯一的 setuid 边界；它在 exec
  合成器前降权到桌面用户。客户端表、缓冲区大小、连接数、会话内存预算与
  超时都是固定并经过校验的。

### 范围与非目标

Desktop 2 是 Wayland **协议服务端 + 桌面环境**，不是 Linux 用户态发行版。
它不运行 Linux ELF 二进制、GTK、Qt、完整 `libwayland` 工具包，也不支持
`linux-dmabuf` 等 GPU Wayland 协议。内置 `ewwl` 客户端只实现 EwokOS 应用
和一致性探针所需的子集；完整工具包支持需要单独移植。

---

## 37.2 架构总览

```text
  应用程序 / NSH 应用 / palette / ewctl / 一致性客户端
                 │
                 │  Wayland wire 协议（word 流 + SCM_RIGHTS fd）
                 │  AF_UNIX: /tmp/wayland-0（libewwl 或上游 libwayland-client）
                 ▼
  ┌──────────────────────────────────────────────────────────────────────┐
  │ ewwayd（单合成器进程，一个事件循环）                                  │
  │                                                                      │
  │  server.c   wire 帧格式、对象表、分发、队列、fd                       │
  │  scene.c    窗口场景、装饰、裁剪、合成                                 │
  │  wm.c/layout.c  焦点、平铺、工作区、模式、标签页                       │
  │  shell.c/panel.c/desktop.c  启动器、顶栏、Dock、设置、状态             │
  │  resident.c P15 常驻 NSH 校验、快照、回退                              │
  │  input.c/touch.c  seat、指针、键盘、IME、触摸/手势                     │
  │  native.c   显示输出、缩放、脏区、present、待机                        │
  │  services.c / plugins.c / capture / lock / session                    │
  └───────┬──────────────────────────┬────────────────────┬──────────────┘
          │                          │                    │
          ▼                          ▼                    ▼
  /dev/displayman → displayd    /dev/keyb0 /dev/mouse0   /apps/nsh/wlnsh
  → fbdisplayd → ramfb/面板     evdev 输入驱动           --resident（P15）
```

### 37.2.1 桌面启动配置与会话进程

原生 Wayland 使用自己的 init 配置。它不再启动 `xserverd`、`xmouse`、
`xim_none` 和 `x/xsession`，而是由
`porting.qemu/system/etc/wayland/init.rd` 启动基础设备服务
（`displaymand`、`fbdisplayd`、`fontd`、`keybd`、`moused`、`g2dd`、`netd` 等），
最后启动：

```text
@/bin/bgrun /bin/wlsession
```

`wlsession` 是一个很小的 setuid 边界（`wayland_publish.py` 把它写入能力策略，
替代 `/bin/x/xsession`）：

1. 解析 `misa` 账户；
2. 校验 uid/gid，并使用 `setgid`/`setuid` 切换到该用户；
3. 设置 `HOME`、`USER` 以及 `WAYLAND_DISPLAY=/tmp/wayland-0`；
4. 可选地运行受监督配置（`WL_P10_BOOT` 下的 `supervisor.h`），或直接
   `proc_exec("/apps/ewwayd/ewwayd native")`。

在 `ewwayd` 内部，`native_init()` 会拒绝启动：除非进程确实对应当前会话用户，
且 `/dev/x` 不存在。这样保证 Wayland 会话独占物理显示，不会误与 X 服务
并存。

### 37.2.2 单进程、单事件循环

`ewwayd` 有意保持为单进程、单事件循环。原生路径在 `server.c` 的
`direct_session()` 中：

```text
循环:
  native_poll()            读取 evdev 输入、触摸/手势状态、显示 tick
  resize snapshot trim     限制备用快照占用
  services_tick()          时钟/网络/电池/音量/亮度更新
  iterate():
    accept_one()           接受新的 AF_UNIX 客户端连接
    drag_tick()            拖放动画
    shell_tick()           面板、启动器、通知、P15 常驻 tick
    receive()              对每个客户端链接非阻塞 recvmsg
    input_refresh()        指针/键盘/触摸事件分发
    if now >= next_frame:
      draw dirty windows / native_present()  （16 ms 预算）
      发送 frame callback 与 wl_buffer.release
    desktop_publish()      发布状态快照给观察者/NSH
    flush()                对每个客户端链接非阻塞 sendmsg
  wait_native()             poll listener + 客户端 socket（4–24 ms 超时）
```

事件循环不会在客户端请求里阻塞：`recvmsg`/`sendmsg` 均非阻塞，消息长度在
分发前校验，每个客户端有有界的输入/输出队列、对象表和缓冲区配额。客户端
卡死、超时或发送非法对象时，只断开该连接，不会连带影响其他客户端或合成器。

同时还存在 **嵌套模式**（`nested_session()`）：`ewwayd` 在已有 X server
（`xserverd`）里打开一个窗口，并在其中运行同一套协议/合成器。它便于在
不替换默认桌面的情况下测试协议；原生配置不使用它。

### 37.2.3 模块职责

| 模块 | 职责 |
|---|---|
| [`wire.h`](../../system/xwin/apps/ewwayd/wire.h) | 协议 opcode/word 帧格式、全局接口名与版本 |
| [`server.c`](../../system/xwin/apps/ewwayd/server.c) | 连接 accept/read/write、对象查找/创建/删除、请求分发、pool/buffer 生命周期、合成器循环 |
| [`state.h`](../../system/xwin/apps/ewwayd/state.h) | 固定大小的连接、pool、buffer、region、callback 与窗口表 |
| [`scene.c`](../../system/xwin/apps/ewwayd/scene.c) | 窗口场景绘制、标题栏、阴影、命区、焦点框、弹窗、裁剪 |
| [`wm.c` / `layout.c`](../../system/xwin/apps/ewwayd/wm.c) | 焦点/堆叠、工作区分配、智能平铺、浮动/平铺/滚动布局、模态规则 |
| [`shell.c` / `panel.c`](../../system/xwin/apps/ewwayd/shell.c) | 启动器搜索、顶栏、Dock、总览、控制中心、通知、键盘/输入法、应用启动 |
| [`desktop.c` / `desktop-api.h`](../../system/xwin/apps/ewwayd/desktop.c) | 供 NSH、`ewctl` 和测试使用的版本化桌面状态快照与控制动作 |
| [`resident.c` / `resident-client.h`](../../system/xwin/apps/ewwayd/resident.c) | P15 常驻 NSH 子进程生命周期、指令校验、快照交接、回退 |
| [`input.c` / `touch.c`](../../system/xwin/apps/ewwayd/input.c) | evdev 转换、焦点/抓取/seat 绑定、IME/preedit/commit、触摸转指针、手势 |
| [`native.c`](../../system/xwin/apps/ewwayd/native.c) | 显示 head、缩放/旋转/拆分输出、输出脏区、CPU present、光标/待机/输入轮询 |
| [`services.c`](../../system/xwin/apps/ewwayd/services.c) | 设备状态采样器（时钟、网络、电池、音量、亮度），运行在辅助进程 |
| [`theme.c` / `theme.h`](../../system/xwin/apps/ewwayd/theme.c) | 设计 token、配色、深色/减少动效状态、主题预览/应用/取消 |
| [`plugins.c` / `services.c`](../../system/xwin/apps/ewwayd/plugins.c) | 声明式插件元数据、状态模块、资源清理 |
| [`lock.c`](../../system/xwin/apps/ewwayd/lock.c) | 锁屏、密码验证、快捷键/菜单隔离、状态脱敏 |
| [`session.c`](../../system/xwin/apps/ewwayd/session.c) | 每会话的内存/连接预算与超时统计 |

---

## 37.3 Wayland 协议层

### 37.3.1 Wire 格式

`wire.h` 定义了 `ewwl` 与 `ewwayd` 共用的消息帧格式：

```c
typedef uint32_t word;
static inline word header(unsigned opcode, unsigned words) {
    return (words * 4u << 16) | opcode;
}
```

一条消息是本地端序的 32 位 word 数组：

```text
+----------------------+------------------------------+-------------------...
| 对象 id (uint32)     | (size_words << 16) | opcode  | 参数...
+----------------------+------------------------------+-------------------...
```

`size_words` 统计 header 与所有参数字，字符串也按 32 位对齐补齐。服务端的
`receive()` 会缓存不完整读取，检查 `bytes >= 8`、`bytes <= input buffer`、
`bytes % 4 == 0`，然后分发每条完整消息。客户端对象 ID 由客户端分配，服务端
按连接维护对象表，并在使用前校验每个 ID（未知、重复、越界或类型错误的
ID 会触发 `EWWAYD_REJECT`）。对象销毁返回 `delete_id`，客户端才可以安全
复用 ID。

### 37.3.2 Global 与 EwokOS 扩展

`wire.h` 与 `server.c` 实现下列 registry global：

| 接口 | 作用 / 关键请求 |
|---|---|
| `wl_display` | `sync`（roundtrip 回调）、`get_registry` |
| `wl_registry` | `global` 公告、`bind` |
| `wl_compositor` | `create_surface`、`create_region` |
| `wl_surface` | `attach`、`damage`、`damage_buffer`、`frame`、`commit`、变换/缩放请求 |
| `wl_shm` | `create_pool`、`create_buffer`、像素格式（`xrgb8888`/`argb8888`） |
| `wl_buffer` | 缓冲区生命周期；服务端复制/使用完成后发送 `wl_buffer.release` |
| `wl_callback` | `wl_callback.done` 帧确认 |
| `xdg_wm_base` | `ping`/`pong`、`create_positioner`、`get_xdg_surface` |
| `xdg_surface` / `xdg_toplevel` | configure/ack、title、app_id、min/max size、move/resize、set state、close |
| `wl_output` | geometry、mode、scale、transform、`enter`/`leave`、done |
| `wl_seat` / `wl_pointer` / `wl_keyboard` / `wl_touch` | 指针 enter/motion/button/axis、键盘 keymap/key/modifiers、触摸 down/up/motion/frame/cancel |
| `wl_data_device_manager` / data source/offer/device | 选择与拖放、MIME 协商、FD 传递 |
| `ew_window_v1` | EwokOS Shell 管理的子窗口、模态对话框、窗口模式/状态 |
| `ew_input_v1` | 编辑器角色、IME preedit/commit 与聚焦文本输入 |
| `ew_gesture_v1` | 触摸/手势启用与扩展手势事件 |
| `ew_text_v1` | 剪贴板、桌面控制/状态查询、主题与偏好设置接口 |

服务端实现标准握手：`wl_display.get_registry` + `wl_display.sync`、
通过 `wl_registry.bind` 绑定 global、初始 `xdg_toplevel.configure` +
`xdg_surface.ack_configure`、`xdg_wm_base.ping` → `pong`、frame callback
完成、以及合成器复制或完成使用缓冲区后的 `wl_buffer.release`。它还实现了
用于工具提示/菜单的 `xdg_popup`/`xdg_positioner`，以及 EwokOS 的
`ew_window_v1`（共享一个客户端连接的模态/子窗口）。

### 37.3.3 `ewwl` 客户端库

[`libewwl`](../../system/xwin/libs/ewwl/README.md) 是 EwokOS Wayland 应用和
NSH 原生后端使用的小型 C 客户端：

- `ewwl_open(title, w, h)` 创建独立连接和一个顶层窗口；
  `ewwl_open_app(title, w, h, app_id, token)` 添加启动身份 token，用于
  单实例/启动校验；
- `ewwl_open_child(parent, title, w, h, modal)` 创建共享父连接的子/模态
  窗口（每连接最多 12 个窗口）；
- `ewwl_poll(window, event)` 泵送一批有界非阻塞读取并返回应用事件：
  `EWWL_RESIZE`、`EWWL_FOCUS`、`EWWL_CLOSE`、`EWWL_FRAME`、`EWWL_KEY`、
  `EWWL_TEXT`、`EWWL_PREEDIT`、`EWWL_MOTION`、`EWWL_BUTTON`、`EWWL_AXIS`、
  触摸/手势事件、`EWWL_THEME`、`EWWL_SETTINGS`、`EWWL_STATE` 等；
- `ewwl_present()` / `ewwl_present_damage()` 把紧凑排列的 XRGB8888 图像
  复制到共享 `wl_shm` 缓冲区，并附带 surface damage 提交；
  `EWWL_FRAME`/buffer release 告诉客户端何时可以复用缓冲区；
- `ewwl_copy()`/`ewwl_paste()` 使用 `ew_text_v1` 文本剪贴板扩展；
- `ewwl_enable_touch()`、`ewwl_enable_theme()`、`ewwl_set_input()` 分别
  选择逻辑触摸坐标、主题快照和编辑器 IME 角色；
- `ewwl_wait()` 等待多窗口应用中任意连接有事件。

应用通常在一个事件循环线程中频繁泵送所有有效 handle。卡住的窗口最多
排队有界事件后独立失败；socket 错误影响该连接上的所有窗口。

### 37.3.4 协议一致性与上游客户端

[`system/xwin/apps/ewwayd/tests/README.md`](../../system/xwin/apps/ewwayd/tests/README.md)
中的测试框架使用官方协议扫描器构建上游 `libwayland-client` 1.23.1、
`libffi` 3.4.4 和 `wayland-protocols` 1.44 探针。它不包含 `ewwayd` 私有的
`wire.h`，而是严格使用标准 wire 协议，验证：

- registry 发现、sync、configure/ack 与 `wl_shm` 帧提交；
- `wl_buffer.release` 与 frame callbacks；
- `xdg_popup` 相对定位；
- 同一物理 ramfb 上拆分出的两个逻辑输出；
- `wl_data_device_manager` 的选择与拖放（memfd 传递）。

这把“合成器能接受手写客户端”与“合成器实现标准 Wayland 语义”区分开来。

---

## 37.4 共享内存缓冲区、脏区与合成

### 37.4.1 客户端缓冲区（`wl_shm`）

Wayland 客户端在各自的软件缓冲区中绘制像素：

```text
客户端                                  ewwayd
──────                                  ──────
memfd/SysV 共享段 ── wl_shm.create_pool ───────┐
      │                                         │
      ├── mmap RW                               ├── mmap RO（服务端）
      │                                         │
create_buffer(offset,w,h,stride,format) ── pool/buffer 表，refs++
attach(buffer) + damage(rects) + commit ── 挂起的 surface 状态
                                             │
                                  快照复制 / 合成
                                             │
       wl_buffer.release + wl_callback.done ◄─ 复制/使用完成后
```

- `wl_shm` pool 由服务端以只读方式映射；在提交新帧之前，**客户端** 是写入者。
- buffer 可以被 attach、复制，然后 release；客户端必须等待
  `wl_buffer.release`/`EWWL_FRAME` 后才能覆盖它。合成器维护快照/引用计数，
  确保 resize 或迟到的 release 不会释放仍在场景或输出中可见的 buffer。
- 每连接限额（`state.h`）：最多 **16 个 pool**、**32 个 buffer**、
  buffer 宽/高 ≤ **4096** 像素、pool ≤ **16 MiB**，另有 `session.c` 的
  会话级预算（maps 64 MiB、images 64 MiB、总计 96 MiB）。

#### 在未修改的上游内核上

当前分支的上游 EwokOS 内核没有 `SYS_IPC_MSG`，也没有内核 POSIX IPC/memfd
实现。Wayland 栈仍保持相同的 `ewwl`/`ewwayd` 协议，但使用
[`posix_ipc.c`](../../system/basic/libc/libewoksys/ewoksys/src/posix_ipc.c)
中的用户态传输层：

- AF_UNIX socket/socketpair、`bind`/`listen`/`connect`/`accept`、流式收发
  和 `poll` 由带 key 的 SysV 共享内存环模拟；
- `memfd`、`ftruncate`、`mmap`/`munmap` 与 `SCM_RIGHTS` 描述符传递由
  SysV 共享内存段和进程本地 handle 表模拟；
- `fork()` 后重新附着共享段，并使用小的父子确认握手；创建进程保持一个
  “keeper” 附着，确保段在最后一个使用者关闭前不会释放。

因此 `wl_shm` 无需修改内核即可工作，但它是模拟实现：共享段的创建/销毁在
用户态完成，`SCM_RIGHTS` 只支持这里使用的每条消息一个 fd 的子集，错误处理
偏保守。

### 37.4.2 脏区与快照

客户端可以提交最多 16 个 damage 矩形（`EWWL_MAX_DAMAGE`），或传 null/空列表
表示全帧。服务端维护：

- 由 `wl_surface.damage`/`damage_buffer` 累积的 surface damage；
- `snapshot-cache.h` 中按窗口保存的快照副本；
- 场景脏矩形（`damage.h` 的 `damage_t`），移动、resize、去装饰和关闭时同时
  加入旧几何与新几何；
- `native.c` 中每个输出的待刷脏区，裁剪到输出边界并换算成物理像素。

快照可复用时服务端跳过完整复制；光标移动只保存/恢复小光标矩形，不会重绘
壁纸或其他窗口。输出脏区成批提交；如果某个 head 忙碌，会稍后重试而不会
覆盖在途扫描缓冲区。`EW_P5_TRACE` 会记录 `P5_FRAME`/`P5_RESOURCE` 日志，
包含复制字节数、矩形数量和呈现耗时。

### 37.4.3 场景合成与显示管线

`scene_paint()` 按层绘制逻辑桌面：

1. 壁纸/背景；
2. 按堆叠顺序绘制窗口，包括圆角、阴影、标题栏和窗口控制；
3. 焦点框、覆盖层、弹窗/菜单/工具提示与拖动图标；
4. Shell 面板（顶栏、Dock、OSD、总览、锁屏），由
   `shell.c`/`panel.c`/`lock.c` 或 P15 常驻 NSH 结果绘制；
5. 软件光标（保存在场景快照之外）。

`native.c` 处理通过 `/dev/displayman` 发现的一个或多个显示 head：

- `/etc/display.json` 的 `wayland_scale` 选择 100%、150% 或 200%；
  存在 `wayland-p12` 时由 DPI profile 驱动逻辑尺寸、字体缩放和触摸目标；
- `rotate` 旋转输出，`wayland_split=2` 把同一个物理 framebuffer 拆成两个
  逻辑输出（各自作为独立 `wl_output` 暴露）；
- `display_fetch_graph()` 获取输出画布；`display_set_dirty()` +
  `display_flush()` 把脏矩形提交给 `displayd`/`fbdisplayd`；
- 合成器使用 **CPU 软件渲染**（`P20_RENDER backend=cpu`），不会将私有
  桌面像素交给 G2D；
- `native_sleeping()`/待机会熄灭输出并降低循环频率。

---

## 37.5 窗口、桌面 Shell 与常驻 NSH Shell

### 37.5.1 窗口管理

一个 Wayland 应用可有一个或多个 **surface**；顶层 surface 是
`xdg_toplevel`（或 `ew_window_v1` 子窗口）。`state.h` 的 `connection_t`
聚合客户端连接、`peer_t` 对象、surface 快照、pool/buffer 表、输入/输出队列、
选择/拖放状态和应用身份。`clients[]` 是独立窗口槽（最多 32 个），
`links[]` 是拥有 socket 与共享对象表的连接（最多 16 个）。

窗口行为在 `wm.c`、`layout.c`、`scene.c` 中实现：

- **模式**：普通、最大化、全屏、左/右平铺、平铺、浮动；桌面/平板/混合
  Shell 模式会改变间距与触摸目标尺寸；
- **工作区/space**：最多 10 个命名工作区，每个有布局模式
  （`floating`、`tile`、`scroll`、`smart`）、分割比例，以及可选的应用
  归属工作区；
- **智能平铺**：根据工作区决定新窗口平铺或浮动，支持调整分隔线、焦点循环、
  swap/direction/step 操作和标签组；
- **装饰**：Shell 绘制标题栏、标题文本、关闭/最小化/最大化控件、命中
  区域、悬停/按下反馈与阴影；合成器本身处理移动/resize 拖动和边缘吸附；
- **弹窗/模态**：xdg positioner 约束在输出内部，`xdg_popup` dismiss/grab、
  EwokOS 模态子窗口以及单一 owner/active 窗口模型；
- **总览与 Dock**：实时窗口预览、工作区预览、拖放目标、自动隐藏 Dock 与
  显示桌面。

### 37.5.2 桌面 Shell 与应用注册表

`shell.c` 拥有桌面 Shell 和应用启动策略：

- `app-registry.h` 是只追加的稳定应用 ID/命令表：`org.ewokos.notes`、
  `calc`、`counter`、`palette`、`gallery`、`gomoku`、`activity`、`files`、
  `terminal`、`settings`、`images`、`editor`、`calendar`、`network`、
  `browser`、`media`、`desktop`。启动器和 `ewctl` 只引用应用 ID，而不是
  任意命令行；
- 启动时检查已有窗口/实例、待处理启动 token、进程 PID/UUID 身份和一次性
  `EW_START_TOKEN`；重复启动会聚焦已有窗口，而不是生成重复实例；
- 启动反馈（`SHELL_LAUNCH`、`SHELL_WINDOW`、`P11_START`、`P11_READY`）与
  失败/重试计数显示在 Shell 中；
- 启动器搜索应用、中文/拼音名称、窗口、已注册命令、本地文件（有界的
  主目录一级扫描）、最近文档、设置、主题、计算表达式和插件；
- 面板与覆盖层：三段式顶栏（工作区/会话/应用菜单、时钟/状态、快捷控制）、
  Dock（固定/运行中应用、分页、自动隐藏）、spaces/工作区、总览、控制中心
  （音量、亮度、网络、主题、锁屏/待机、会话）、通知/OSD、软键盘与拼音
  候选面板；
- `desktop.c` 发布版本化快照（`desktop-api.h` 的 `desktop_state_t`），并
  接受控制动作（`DESK_LAUNCH`、`DESK_FOCUS`、`DESK_PIN`、`DESK_MODULE`、
  `DESK_THEME_*`、`DESK_SPACES_*`、`DESK_KEYS` 等）。`ewctl` 通过独立连接
  复用同一 `ew_text_v1` 控制通道。

对话框和系统 surface 由合成器绘制；NSH 常驻 Shell 被禁用或失败时，原生
回退仍可工作。

### 37.5.3 P15 常驻 NSH Shell

P15 是可选的优化与共享设计系统：与其由合成器用 C++ 绘制每个 Shell 像素，
不如由受控的 `wlnsh --resident` worker 根据合成器快照生成面板/启动器/
总览绘制命令。

**数据流**（`resident.c`、`resident-api.h`）：

1. `ewwayd` 在桌面会话内启动子进程
   `wlnsh --resident <endpoint> <parent_pid> <uuid>`（只允许确定性子进程，
   不加载第三方脚本）；
2. 合成器收集 `resident_state_t`：epoch、模块位图、工作区、Dock/总览状态、
   窗口/应用 ID、当前搜索词/OSD/主题/服务状态、最多 32 条窗口记录；
3. worker 使用与普通 NSH 应用相同的 JSX 元素构造器和配色渲染有界
   `resident_frame_t`（最多 **384** 条绘制记录）；
4. 合成器校验每条返回记录：单比特模块掩码、允许的 kind（rect/text/hit/
   icon/preview）、字号/圆角/透明度边界、坐标在快照范围内、模块归属有效、
   文本以 NUL 结尾等；只有合法记录才复制到 `rs.frame`；
5. 输入命中测试和动作分发留在 `ewwayd`；应用像素始终由合成器绘制，绝不
   暴露给 worker。

**模块**是位标志：`RS_BAR=1`、`RS_DOCK=2`、`RS_SPACES=4`、
`RS_LAUNCHER=8`、`RS_OVERVIEW=16`、`RS_CONTROL=32`、`RS_NOTICES=64`、
`RS_OSD=128`（`RS_ALL=255`）。`ewctl modules` 报告请求与生效模块；
`ewctl module <name> on|off` 在当前会话切换模块；关闭某模块后，由原生 C++
实现接管对应区域。

**故障处理**：

- 同一时间只允许一个在途快照/借用；响应截止时间 4 秒；
- 空闲时 1.5 秒存活 pulse；稳定运行 60 秒后清除失败计数；
- 连续失败在 250 ms/500 ms 后重试，第三次失败后 `resident.c` 切换原生
  Shell 回退（`P15_NATIVE reason=...`）；
- 锁屏/待机暂停 worker；`P15_START`、`P15_READY`、`P15_FRAME`、
  `P15_REJECT`、`P15_RESTART` 日志使状态对测试可见；
- 每次交付都校验发送方 PID/uuid 以及缓冲区大小/权限；非法发送方会立即收到
  被拒绝的回复（`P15_REJECT`）。

在未修改内核（`origin-kernel`/当前分支）上，内核的 `SYS_IPC_MSG` 不可用。
因此常驻邮箱改在既有应用代码中实现：
[`resident-client.h`](../../system/xwin/apps/ewwayd/resident-client.h) 与
[`resident.c`](../../system/xwin/apps/ewwayd/resident.c) 使用带 key 的
SysV 共享内存队列、本地 buffer handle、`shmget`/`shmat`/`shmdt`、PID/UUID
认证以及相同的 borrow/reply 校验。它保留了 P15 协议语义，同时只使用现有
内核能力；验证流程见 37.8 节。

---

## 37.6 输入、输入法、触摸、锁屏与待机

### 37.6.1 键盘与指针

`native.c` 打开 `/dev/keyb0` 和 `/dev/mouse0`；`input.c` 把 evdev 事件
转换为 seat 事件：

- 键盘焦点跟随聚焦 surface；绑定 `wl_keyboard` 时发送 keymap；跟踪修饰键
  （Shift/Ctrl/Alt/Caps/Super）；
- `EWWL_KEY` 为快捷键报告物理 evdev 码；`EWWL_TEXT` 报告已提交的可打印
  文本（内置 keymap 为美式布局，Shell 输入法提交还会额外以文本传递）；
  `EWWL_PREEDIT` 给编辑器提供组合反馈；
- 指针 enter/leave、motion、button、滚轮轴和 frame 事件以 surface 本地
  坐标传递；悬停状态驱动 Shell/主题反馈；
- 客户端可以被 Shell 抓取用于拖动/resize 或 popup grab；`set_focus()` 与
  `input_focus()` 在 Shell、锁屏和客户端 surface 之间仲裁。

键盘映射通过附着在 `wl_keyboard.keymap` 事件上的共享内存描述符传递。在未
修改内核上，该路径使用 37.4.1 所述的用户态 `SCM_RIGHTS`/memfd 模拟。

### 37.6.2 触摸与手势

`touch.c` 在 evdev 触摸事件（以及 virtio-tablet/触摸测试输入）之上实现
触摸状态机：

- 单指 tap、长按、拖动与甩动/滚动，带指针模拟与触摸 slop；
- 双指捏合/缩放（24.8 定点相对缩放）与双指滚动；
- 三指工作区滑动与边缘手势；与客户端 `ew_gesture_v1` 订阅进行手势仲裁；
- 触摸捕获/取消、指针所有权与 Shell 手势动作（切换工作区、总览、显示
  Dock）与键盘快捷键共用同一动作表；
- `EW_P7_INJECT` 构建可以回放录制的触摸流用于测试；生产合成器不会暴露
  该注入路径。

`ewwl_enable_touch()` 使客户端接收来自 `ew_gesture_v1` 的逻辑触摸坐标与
手势事件。

### 37.6.3 输入法、拼音与软键盘

Shell 拥有中文拼音输入法和软键盘：

- `Pinyin.inc` 提供有界词典与短语表（`nihao`、`shijie`、`zhongwen` 等）；
  组合显示为 preedit，并把 UTF-8 文本提交给聚焦编辑器；
- `ew_input_v1` 允许客户端声明编辑器角色并接收 `preedit`/`commit` 事件；
  普通应用通过 `EWWL_TEXT` 接收已提交文本；
- 软键盘是 Shell surface，包含字母/翻页/候选键，`Ctrl+Space` 切换拼音，
  焦点变化会安全取消组合；
- 锁屏和启动器搜索均可使用输入法；启动器支持中文拼音匹配。

### 37.6.4 锁屏与显示待机

`lock.c` 实现 Shell 拥有的锁屏：

- `Ctrl+Alt+L` 锁定；锁屏期间快捷键、启动器、菜单和桌面动作均被拒绝
  （P15 常驻路径打印 `P15_LOCK_ISOLATED`）；
- 锁屏通过会话/认证服务校验密码；失败和成功尝试有界记录，但不打印密码；
- 锁屏/待机期间桌面状态快照脱敏（revision 0）；
- `Ctrl+Alt+S` 进入显示待机；任意键/指针唤醒；锁屏状态保持到登录，
  应用/窗口状态保留。

### 37.6.5 快捷键

`shortcuts.h` 是帮助界面、键盘分发、`ewctl` 和测试共用的唯一动作表。默认值
包括：

| 动作 | 默认组合 | 动作 | 默认组合 |
|---|---|---|---|
| 打开终端 | `Alt+Enter` | 打开编辑器 | `Alt+E` |
| 新建终端窗口 | `Alt+Shift+Enter` | 分隔线左移/右移 | `Alt+Minus` / `Alt+Equal` |
| 上一个/下一个工作区 | `Alt+PageUp` / `Alt+PageDown` | 智能平铺 | `Alt+I` |
| 桌面/平板/混合模式 | `Ctrl+Alt+D` / `T` / `H` | 显示/隐藏平铺标题 | `Ctrl+Alt+B` |
| 切换浮动 | `Alt+T` | 切换窗口 | `Alt+Tab` |
| 关闭窗口 | `Alt+F4` | 显示 Dock | `Alt+B` |
| 应用与命令 | `Alt+Space` | 总览 | `Alt+O` |
| 显示桌面 | `Alt+D` | 通知 | `Alt+N` |
| 控制中心 | `Alt+C` | 切换软键盘 | `Ctrl+Alt+K` |
| 重载快捷键 | `Ctrl+Alt+R` | 快捷键帮助 | `Alt+F1` |
| 锁屏 | `Ctrl+Alt+L` | 显示待机 | `Ctrl+Alt+S` |

用户可在设置界面（`Ctrl+,`）修改快捷键，并检测冲突：交换两个键只有在最终
映射没有重复组合时才允许。启动器中 `Ctrl+P` 切换所选应用的固定状态；
工作区快捷切换使用顶栏或 `Alt+PageUp`/`Alt+PageDown`。

---

## 37.7 会话安全、限额与可靠性

### 37.7.1 权限模型

- 唯一的 setuid 入口是 `wlsession`（`wayland_publish.py` 在
  `etc/basic/cap.json` 中把 `xsession` 改写为 `wlsession`）；它在 exec
  `ewwayd native` 前放弃全部 root 能力。
- `native_session()`/`native_init()` 校验进程 uid/gid 与 `misa` 账户一致，
  且 `/dev/x` 不存在；Wayland 会话不能藏在 X 会话里。
- 客户端代码运行在独立进程和独立 Wayland 连接中。合成器不向普通客户端
  泄露桌面状态或私有像素；P15 Shell 状态只发给经过认证的常驻子进程。
- 启动器/`ewctl` 只操作应用 ID 和注册动作，不传入任意 Shell 命令字符串；
  文件操作限制在用户主目录和显式对话框内；主题只接受校验过的颜色/样式
  数据，不执行第三方脚本。
- `EW_P7_INJECT` / 测试触摸回放只存在于专用测试构建，不在生产配置中。

### 37.7.2 固定资源表与预算

来自 `state.h`：

```text
LINKS=16   CLIENTS=32   WINDOWS=12   OUTPUT_FDS=8
POOLS=16   BUFFERS=32   REGIONS=8    RECTS=32
CALLBACKS=16  CONFIGS=64  MAX_SIDE=4096  MAX_POOL=16 MiB
```

来自 `session.c`：每会话总量限制 `maps=64 MiB`、`images=64 MiB`、
`total=96 MiB`，以及连接/握手/卡死超时。每个 ID/参数数组在使用前都做
边界校验；未知对象、溢出长度和非法枚举只让相应请求或连接失败。客户端
崩溃会清理其连接的 pool、buffer、弹窗、offer、待处理帧和连接；卡死客户端
会被超时回收并归还会话预算。

### 37.7.3 恢复与发布校验

- `wlsession` 可构建可选的受监督配置（`WL_P10_BOOT`）；合成器自身拥有会话
  恢复状态（P10/P20），并在待机/锁屏时释放显示状态。
- P15 常驻失败被隔离：最多两次重试，之后切回原生桌面；`ewctl module all on`
  可在恢复后重新启用；卡住的渲染器在 4 秒截止后被取消，不丢失应用窗口。
- `wayland_publish.py` 对每次发布做暂存和校验：用 `WAYLAND=yes` 构建全新
  rootfs，应用 `etc/wayland/init.rd`，重写能力策略，写入 P11/P12/P15/P17
  选择文件，校验策略与文件清单，生成 1024 MiB ext3 镜像并写入
  `manifest.json`。`wayland-verify` 重新校验文件树与镜像哈希；更新通过
  原子指针切换，并保留 `previous` 回退目标；`wayland-prune` 只清理旧的
  已校验发布。

---

## 37.8 构建 Desktop 2 镜像

### 37.8.1 前置条件

- AArch64 裸机交叉工具链（`aarch64-none-elf-gcc`/`ld`）、QEMU
  （`qemu-system-aarch64`）、`mke2fs`、`debugfs`、`e2fsck`（e2fsprogs）。
- `NSH=yes` 需要 [第 36 章](36-nsh.zh.md) 所述的 NSH Rust/QuickJS/ewebview
  依赖，以及 `projects`/`hardwares` 子模块。
- macOS Apple Silicon 推荐 HVF（`--hvf`）；其他主机可使用 TCG。

### 37.8.2 构建与发布

在仓库根目录执行：

```sh
make -C porting.qemu/kernel ARCH=aarch64 PAGE_SIZE=16k QEMU_MEM=1024 -j4
make -C porting.qemu/system ARCH=aarch64 x NSH=yes WAYLAND=yes -j4

# 构建启用 P11/P12/P15/P17 的原生 Desktop 2 镜像：
make -C porting.qemu/system ARCH=aarch64 FS=ext3 \
  NSH=yes P11=yes P12=yes P15=yes P17=yes wayland-sd

# 校验发布树与镜像清单：
make -C porting.qemu/system ARCH=aarch64 wayland-verify
```

发布脚本把暂存版本放在 `porting.qemu/system/.wayland-aarch64/`，并原子地
指向：

- `porting.qemu/system/root_aarch64_wayland.img` → 当前 `root.img`
- `porting.qemu/system/build_aarch64_wayland` → 当前 `rootfs`
- `porting.qemu/system/wayland_aarch64.manifest.json` → 当前 manifest

选择器是 rootfs 中的小文件：`/etc/wayland-p11`、`/etc/wayland-p12`、
`/etc/wayland-p15`、`/etc/wayland-p17`（内容 `1\n`），含义：

- P11：日常应用/启动器集成（`notes`、`calc`、`palette`、`files`、
  `terminal`、`settings`、`images`、`editor`、`calendar`、`network`、
  `browser`、`media`）；
- P12：DPI/缩放与显示偏好处理；
- P15：常驻 NSH Shell（需要 P12 与 NSH=yes）；
- P17：扩展快捷键、触摸/手势交互与 IME/输入模式（需要 P15）。

`wayland` 只构建发布树不生成磁盘镜像；`wayland-sd` 另外生成 1024 MiB
ext3 镜像并设置 misa 主目录所有权/权限；`wayland-update`、
`wayland-rollback`、`wayland-prune` 维护发布历史。

镜像中的 `etc/init.rd` 来自
[`porting.qemu/system/etc/wayland/init.rd`](../../porting.qemu/system/etc/wayland/init.rd)，
`etc/cap.json` 把 `/bin/x/xsession` 替换为 `/bin/wlsession`。

### 37.8.3 QEMU 启动

最简单的方式是专用启动脚本：

```sh
python3 porting.qemu/run_wayland_desktop.py --hvf
# 其他主机：
python3 porting.qemu/run_wayland_desktop.py
```

它以只读基础镜像加每次运行的写时复制覆盖层（`snapshot=on`）启动内核与
发布镜像 `root_aarch64_wayland.img`，不启用网络和监听端口。选项：

```text
--kernel PATH     kernel8.img（默认 porting.qemu/kernel/kernel8.img）
--image PATH      Wayland root 镜像（默认 porting.qemu/system/root_aarch64_wayland.img）
--hvf             使用 Apple Silicon HVF 替代 TCG
--headless        等待 Desktop 2 启动标记后退出
--timeout SEC     --headless 超时时间（默认 120）
```

等价的原始 QEMU 命令为：

```sh
qemu-system-aarch64 \
  -M virt,highmem=on,gic-version=3,accel=hvf -cpu host \
  -m 1024 -smp 4 \
  -display cocoa,zoom-to-fit=on \
  -serial file:/tmp/wayland-serial.log \
  -device ramfb \
  -kernel porting.qemu/kernel/kernel8.img \
  -drive file=porting.qemu/system/root_aarch64_wayland.img,format=raw,id=blk0,if=none,snapshot=on \
  -device virtio-blk-device,drive=blk0 \
  -nic none \
  -device virtio-tablet-device -device virtio-keyboard-device
```

正常启动时的串口标记：

```text
WL_SESSION uid=100 gid=100
WL_NATIVE uid=100 xdev=absent
WL_SCALE percent=100 rotate=0
WL_OUTPUT 0 x=0 w=2560 h=1440
SHELL_READY 2560x1440
EWWAYD_READY
WL_SERVICES_READY ...
P15_START attempt=1
P15_READY modules=255 epoch=2
P15_FRAME epoch=2 overlay=0 count=51 selected=0
```

`--headless` 检查 `WL_NATIVE`、`SHELL_READY`、`P15_READY`/`P15_FRAME` 后
退出；交互测试请使用带窗口的启动方式。

---

## 37.9 测试与回归入口

所有测试都把 rootfs 复制到临时目录，并使用 QMP 截图、串口标记和临时配置；
不会修改发布镜像。

```sh
# 核心协议/传输回归（wlshmtest + demo clients + XWin quadrants）
python3 -B porting.qemu/test_wayland.py --output /tmp/wayland-test

# 原生态势启动/标记
python3 -B porting.qemu/test_wayland_native.py --hvf --output /tmp/wayland-native

# P15 常驻 Shell 交互
python3 -B porting.qemu/test_wayland_p15.py --hvf --output /tmp/p15-ui

# P15 混合原生/常驻归属以及恢复/锁屏/待机
python3 -B porting.qemu/test_wayland_p15.py --hvf --mixed --output /tmp/p15-mixed
python3 -B porting.qemu/test_wayland_p15_recovery.py --hvf --output /tmp/p15-recovery

# 显示矩阵（100%/150%/200%，横/竖屏，中/英文）
python3 -B porting.qemu/test_wayland_p30_matrix.py --hvf --output /tmp/p30-matrix

# 发布清单与策略校验
python3 -B porting.qemu/system/test_wayland_publish.py
```

P11–P30 的其他测试（设置、终端、文件、编辑器/便笺、日常应用、输入法、
锁屏、触摸注入、性能）位于 `porting.qemu/`；验收历史记录在
`dev-docs/Wayland-*.md`。

---

## 37.10 使用说明

### 37.10.1 启动与退出桌面

启动发布镜像后，`wlsession` 自动登录 `misa` 桌面用户并启动
`ewwayd native`，不会运行 X server。初始屏幕显示壁纸、顶栏与 Dock。
关闭 QEMU 窗口或通过会话菜单退出；QEMU 启动脚本的 snapshot 覆盖层会在
虚拟机退出时丢弃所有测试改动，需要持久化时请使用可写镜像。

### 37.10.2 启动器与搜索

点击顶栏 Ewok 标志/Applications，或按 `Alt+Space` 打开启动器（启动器
快捷键表中也可用 `Alt+P`）。输入应用名（`notes`、`calc`、`files`、
`terminal`、`editor`、`settings`）、中文或拼音（便笺输入 `bij`/`biji`，
计算器输入 `jisuanqi`）、窗口名、主题名、本地文件名（有界的用户主目录
扫描）、Shell 注册命令，或表达式如 `2+3*6`。用上下方向键/Tab/PageUp/
PageDown 选择，Enter 执行，Esc 关闭，`Ctrl+P` 固定/取消固定应用。
启动已运行的应用会聚焦其现有窗口。

### 37.10.3 应用与日常操作

应用由 [`app-registry.h`](../../system/xwin/apps/ewwayd/app-registry.h) 定义：

| 应用 | ID / 示例 | 说明 |
|---|---|---|
| 便笺 Notes | `org.ewokos.notes` | Markdown/纯文本便笺、自动保存、搜索、最近、删除确认；每用户 64 篇、每篇 65,535 字节 |
| 计算器 Calculator | `org.ewokos.calc` | 算术、历史、主题颜色；可复制粘贴到便笺 |
| 文件 Files | `org.ewokos.files` | 树/路径/列表/网格、缩略图、多选、拖放、改名/复制/移动/删除、属性；限制在用户主目录与显式边界内 |
| [终端 Terminal](shell-tools.zh.md) | `org.ewokos.terminal` | [Foot 默认终端](foot.zh.md)、原生字符网格、ANSI/UTF-8、标签页（每窗口最多 4 个 PTY）、选区/复制粘贴、256 行回滚；`Alt+Enter` 打开终端 |
| 设置 Settings | `org.ewokos.settings` | 可搜索的外观/主题/壁纸/字体/图标/顶栏/Dock/工作区/布局/显示/输入/快捷键/网络/电源/应用/插件/会话/关于 |
| 编辑器 Editor | `org.ewokos.editor` | 项目树、标签、行号、语法着色、查找替换、撤销重做、缩进、可选自动保存 |
| 图片 / 媒体 / 日历 / 调色板 | `org.ewokos.images/media/calendar/palette` | 图片缩放平移、媒体播放/定位、日历、调色板取色 |
| 网络 / 浏览器 | `org.ewokos.network/browser` | 网络/接口状态、在支持范围内浏览本地网页 |
| 活动监视器 | `org.ewokos.activity` | 进程/活动分页、暂停/排序/过滤/详情 |
| 五子棋 / 组件库 / 计数器 | `org.ewokos.gomoku/gallery/counter` | NSH 应用；Gallery 是 TSX Widget++ 组件库 |
| 桌面 | `org.ewokos.desktop` | 桌面面板/设置入口 |

点击选择窗口焦点；拖动标题栏移动窗口，拖动边缘 resize，使用标题栏按钮
最小化/最大化/关闭，`Alt+F4` 关闭当前窗口。窗口内容被裁剪在窗口内，所有
装饰和阴影由合成器拥有。

### 37.10.4 工作区、总览与 Dock

顶栏工作区按钮（或 `Alt+PageUp`/`Alt+PageDown`）切换工作区；工作区可使用
浮动、平铺、滚动或智能布局。`ewctl layout tile`/`float`、`ewctl step next|prev`、
`ewctl swap left|up|right|down`、`ewctl direction ...` 操作当前工作区。
`Alt+O`（或顶栏 Overview）显示实时窗口预览；点击预览激活、拖动到其他
工作区，Esc 返回。Dock 可通过 `Alt+B`/悬停显示，固定应用跨会话保留，
Dock 分页可用鼠标/触摸或设置切换。`Alt+D` 显示桌面；
`Alt+T` 切换浮动；`Alt+B` 显示 Dock。

### 37.10.5 控制中心、通知与设置

点击顶栏右侧状态区域（或 `Alt+C`）打开控制中心：深色/浅色/主题选择、
音量与亮度（设备报告时可用；不可用设备显示明确原因）、网络、工作区布局、
通知、键盘/输入法、锁屏与待机。`Alt+N` 打开通知列表。设置（`Ctrl+,` 或
`ewctl launch settings`）管理：主题预览/应用/取消、壁纸、字体、图标、顶栏、
Dock、工作区布局/命名、显示缩放/DPI、输入/快捷键、网络、电源、应用归属、
插件、会话与关于。主题预览是事务性的：取消会恢复之前的配色与减少动效状态。

### 37.10.6 锁屏、待机与键盘/输入法

- `Ctrl+Alt+L` 锁屏；密码验证前快捷键和启动器动作被禁用；解锁后恢复同一
  批窗口和应用。
- `Ctrl+Alt+S` 进入显示待机；任意键或指针唤醒，锁屏状态保持。
- `Ctrl+Alt+K` 切换软键盘；启动器/编辑器输入时 `Ctrl+Space` 切换拼音；
  空格/Enter 提交候选或点按候选；Esc 取消组合。
- 顶栏工作区按钮或 `Alt+PageUp`/`Alt+PageDown` 切换工作区；
  `Alt+Tab` 切换窗口；`Alt+F1` 显示快捷键帮助；`Ctrl+Alt+R` 重载已配置快捷键；`Ctrl+Alt+B` 切换平铺标题；
  `Ctrl+Alt+D/T/H` 切换桌面/平板/混合模式。

### 37.10.7 `ewctl` 命令

`ewctl` 在 Wayland rootfs 中安装为 `/bin/ewctl`，通过独立的 `ew_text_v1`
连接访问合成器：

```sh
ewctl list                         # 窗口/工作区/固定/运行状态快照
ewctl watch                        # 跟随桌面状态变化
ewctl launch notes                 # 按注册表 ID 启动/聚焦应用
ewctl focus calc
ewctl new-window terminal          # 在支持时显式新建窗口
ewctl pin notes | unpin notes
ewctl keys                         # 当前快捷键映射
ewctl action launcher              # 分发命名快捷键动作
ewctl theme                        # 当前主题
ewctl theme preview forest
ewctl theme apply forest | theme cancel | theme reload
ewctl modules                      # P15 请求/生效模块
ewctl module dock off | module dock on | module all on
ewctl layout smart | layout tile | float
ewctl step next | step prev
ewctl workspace 2 | move 2 | spaces 4
ewctl swap left | direction right
ewctl rename 2 Work
ewctl assign notes 1               # 绑定应用到工作区 1（0 清除）
```

只接受已注册应用 ID 和动作，不传递任意命令行。服务不可用或动作被拒绝时
返回 `EWCTL ... rejected`/`no-reply` 和非零退出码。

### 37.10.8 开发者：编写 Wayland 客户端

链接 `libewwl`（或使用适配该协议子集的上游 Wayland 工具包移植）。
一个最小的 EwokOS 客户端：

```c
#include <ewwl.h>
#include <stdint.h>
#include <stdlib.h>

int main(void) {
    ewwl_t *win = ewwl_open("Demo", 480, 320);
    if(!win) return 1;
    uint32_t *pixels = NULL;
    int pw = 0, ph = 0, dirty = 1;
    for(;;) {
        ewwl_event_t ev;
        int n = ewwl_poll(win, &ev);
        if(n < 0) break;
        if(n > 0) {
            if(ev.type == EWWL_RESIZE) dirty = 1;
            if(ev.type == EWWL_CLOSE) break;
        }
        if(dirty && ewwl_ready(win)) {
            int w = ewwl_width(win), h = ewwl_height(win);
            if(w != pw || h != ph) {
                free(pixels);
                pixels = malloc((size_t)w * (size_t)h * 4);
                if(!pixels) break;
                pw = w; ph = h;
            }
            for(int i = 0; i < pw * ph; i++) pixels[i] = 0xff182840u;
            if(ewwl_present(win, pixels) == 0) dirty = 0;
        }
    }
    free(pixels);
    ewwl_close(win);
    return 0;
}
```

`ewwl` 客户端的关键规则：单线程频繁泵送；先等待首次 `EWWL_RESIZE`/
configure 再 present；同一时间最多一个在途帧；局部刷新调用
`ewwl_present_damage()` 并传 surface 像素矩形；文本插入使用 `EWWL_TEXT`
（而不是原始按键）；遇到 `EWWL_CLOSE`/poll 负数时关闭 handle。子/模态窗口
使用 `ewwl_open_child()` 并共享父连接；一个应用主窗口通常使用一个连接。

NSH 应用通过 `wlnsh` 面向 Wayland：`/apps/nsh/wlnsh path.tsx`，它使用同一
`ewwl` 库和 `wl_shm` surface 模型。`system/xwin/apps/nsh/Makefile` 的
`WAYLAND=yes NSH=yes` 构建生成 `wlnsh` 与 P11–P30 资源。

要增加内置桌面应用，在 `app-registry.h` 追加一行，在 `shell.c` 注册
可执行文件/资源，然后运行发布流程，确保 manifest/策略校验包含其文件。

---

## 37.11 总结与限制

Desktop 2 现在是一个完整的 EwokOS 原生 Wayland 会话：

- 标准 wire 协议服务端，并覆盖上游客户端一致性测试；
- `ewwl` 客户端库与 NSH 原生 Wayland 后端；
- 支持脏矩形、快照复用、DPI 缩放、旋转与拆分逻辑输出的软件合成；
- 完整 Shell：启动器/搜索、顶栏、Dock、工作区/智能平铺、总览、控制中心、
  通知、设置、主题、锁屏、待机、截图、插件与日常应用；
- P15 常驻 NSH 渲染：认证快照、严格校验与原生回退；
- 有界资源与 setuid 最小化的会话模型。

需要了解的限制：

- 协议子集有意小于完整 Linux Wayland 栈；GTK/Qt/工具包移植和 Linux ELF
  二进制不在范围内。
- 合成为 CPU 软件渲染；没有暴露 GPU Wayland/dmabuf 路径，QEMU 结果不代表
  板级功耗/性能测量。
- 在未修改的上游内核上，POSIX IPC/Wayland 传输和 P15 常驻邮箱使用用户态
  SysV 共享内存模拟（`posix_ipc.c` 与 `resident-client.h`/`resident.c`），
  而不是内核 `SYS_IPC_MSG` 邮箱和零拷贝借用。桌面所需的语义已覆盖并有界，
  但不提供内核级零拷贝/region/DMA 特性。
- 完整的独立 Wayland 工具包栈、每块板子的硬件触摸校准和真实显示器热插拔
  是单独的移植任务；具体验收历史见 `dev-docs/` 下的 P11–P30 记录。
