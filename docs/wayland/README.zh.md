# Ewok Wayland Desktop

> 语言： [English](README.md) | **中文**

![原生 Wayland](https://img.shields.io/badge/Wayland-native%20server-2f6f5b?style=flat-square)
![显示](https://img.shields.io/badge/display-CPU%20software%20composition-2f6f5b?style=flat-square)
![内核](https://img.shields.io/badge/kernel-unmodified-2f6f5b?style=flat-square)

**为 EwokOS 微内核从零打造的原生 Wayland 桌面环境。**

Ewok Wayland Desktop 用真正的 Wayland 合成器（`ewwayd`）、原生客户端库（`ewwl`）、完整的桌面 Shell 和一系列精致的日常应用取代了 X 风格会话。它运行在 EwokOS 上，不需要 X 服务器，不依赖 Linux 用户态，也**不修改内核**；可在 QEMU AArch64 上直接进入 Wayland 会话，使用标准 Wayland wire 协议与上游 `libwayland-client` 通信，并通过可移植的 CPU 软件合成器渲染窗口、面板、对话框和光标。

[亮点](#亮点) · [架构设计](#架构设计) · [实现方式](#实现方式) · [快速上手](#快速上手) · [界面截图](#界面截图) · [使用说明](#使用说明) · [开发者指南](#开发者指南) · [测试](#测试) · [范围与限制](#范围与限制)

![QEMU 中运行的 Ewok Wayland Desktop](images/desktop-home.jpg)

*QEMU 中的 Ewok Wayland Desktop —— AArch64，2560×1440，CPU 软件合成，以 `misa` 桌面用户身份运行。*

---

## 亮点

- **真正的 Wayland 服务端，而不是私有窗口协议。** `ewwayd` 实现标准对象模型：`wl_display`、`wl_registry`、`wl_compositor`、`wl_shm`、`xdg_wm_base`、`wl_output`、`wl_seat` 和 `wl_data_device_manager`，并扩展了 EwokOS 桌面协议。仓库内置并运行了基于上游 `libwayland-client` 1.23.1 的一致性探针。
- **直接显示路径。** 原生模式下 `ewwayd` 直接驱动 `/dev/displayman` → `displayd` → `fbdisplayd` → `ramfb`，完全不涉及 `xserverd`、`xwm` 和 `/dev/x`。
- **高效的软件合成。** CPU 光栅器通过脏区矩形、快照复用、每输出 100% / 150% / 200% 缩放、旋转和拆分逻辑输出完成场景合成。
- **完整的桌面 Shell。** 启动器与搜索、顶栏、Dock、支持浮动 / 平铺 / 滚动 / 智能布局的动态工作区、总览、控制中心、通知、设置、主题、锁屏、显示待机、剪贴板和拖放。
- **原生应用与 NSH 应用同台运行。** 便笺、计算器、文件、终端、编辑器、图片、媒体、日历、调色板、网络、浏览器、活动监视器等日常应用，与通过 `wlnsh` 运行的 NSH/TSX 应用以及 Widget++ 组件库一起使用。
- **带严格校验的常驻 NSH Shell。** 可选 worker 将 Shell 界面渲染为声明式绘制记录；合成器逐条校验，始终掌握命中测试与输入处理，并在 worker 失败时自动回退到原生面板。
- **安全与有界资源设计。** `wlsession` 是唯一的 setuid 边界，在启动合成器前降权到桌面用户。客户端表、缓冲、共享内存池和会话内存都有固定上限，卡死或发送畸形请求的客户端不会拖垮桌面。
- **内核零修改。** Ewok Wayland Desktop 运行在未修改的上游 EwokOS 内核上。Wayland 传输所需的 POSIX IPC 支持在用户态实现（`posix_ipc.c`、`resident-client.h` / `resident.c`），不触碰 `kernel/`。

---

## 架构设计

![Ewok Wayland Desktop 架构图](images/architecture.svg)

Ewok Wayland Desktop 有意保持为小而清晰的分层结构：

| 层次 | 职责 |
|---|---|
| **客户端** | `ewwl` 应用、`wlnsh`（Wayland 上的 NSH/TSX）、日常应用、`ewctl` 和上游 `libwayland-client` 一致性探针 |
| **Wire 协议** | 基于 `AF_UNIX /tmp/wayland-0` 的 Wayland word-stream 帧格式，通过 `SCM_RIGHTS` 传递文件描述符 |
| **`ewwayd`** | 单个合成器进程、单个非阻塞事件循环：协议分发、场景与合成、窗口管理、Shell、输入、常驻 Shell 校验和显示提交 |
| **资源与设备** | `displayd` / `fbdisplayd` / `ramfb`、evdev 输入驱动、显示与输入设备，以及可选的 `wlnsh --resident` worker |

### 会话与权限模型

![会话模型与安全边界](images/session.svg)

原生 Wayland 配置**不会**启动 X 栈。`porting.qemu/system/etc/wayland/init.rd` 先启动基础设备服务，随后启动 `/bin/wlsession`：

1. `wlsession` 是唯一的 setuid 入口。它解析 `misa` 桌面账户（uid 100），降低组和用户权限，并导出 `HOME`、`USER` 和 `WAYLAND_DISPLAY=/tmp/wayland-0`；
2. 然后 exec `/apps/ewwayd/ewwayd native`；
3. `ewwayd` 在原生模式下检查自己确实以会话用户身份运行且 `/dev/x` 不存在，否则拒绝启动 —— 保证 Wayland 会话独占物理显示，不会与 X 服务器意外并存；
4. 客户端以普通非特权进程身份连接 `/tmp/wayland-0`。

### 源码地图

| 区域 | 位置 |
|---|---|
| 合成器、协议服务、Shell、窗口管理 | [`system/xwin/apps/ewwayd/`](../../system/xwin/apps/ewwayd/) |
| Wire 帧格式、对象分发、队列 | [`wire.h`](../../system/xwin/apps/ewwayd/wire.h)、[`server.h`](../../system/xwin/apps/ewwayd/server.h)、[`server.c`](../../system/xwin/apps/ewwayd/server.c)、[`state.h`](../../system/xwin/apps/ewwayd/state.h) |
| 场景、快照与合成 | [`scene.c`](../../system/xwin/apps/ewwayd/scene.c)、[`snapshot-cache.h`](../../system/xwin/apps/ewwayd/snapshot-cache.h)、[`wm.c`](../../system/xwin/apps/ewwayd/wm.c)、[`layout.c`](../../system/xwin/apps/ewwayd/layout.c) |
| Shell、面板、启动器、应用注册表 | [`shell.c`](../../system/xwin/apps/ewwayd/shell.c)、[`panel.c`](../../system/xwin/apps/ewwayd/panel.c)、[`desktop.c`](../../system/xwin/apps/ewwayd/desktop.c)、[`app-registry.h`](../../system/xwin/apps/ewwayd/app-registry.h) |
| 常驻 NSH Shell 与校验 | [`resident.c`](../../system/xwin/apps/ewwayd/resident.c)、[`resident-client.h`](../../system/xwin/apps/ewwayd/resident-client.h)、[`resident-api.h`](../../system/xwin/apps/ewwayd/resident-api.h) |
| 输入、触摸、输入法、锁屏、待机 | [`input.c`](../../system/xwin/apps/ewwayd/input.c)、[`touch.c`](../../system/xwin/apps/ewwayd/touch.c)、[`lock.c`](../../system/xwin/apps/ewwayd/lock.c) |
| 原生显示后端 | [`native.c`](../../system/xwin/apps/ewwayd/native.c)、[`services.c`](../../system/xwin/apps/ewwayd/services.c) |
| 会话启动器与控制 CLI | [`wlsession.c`](../../system/xwin/apps/ewwayd/wlsession.c)、[`ewctl.c`](../../system/xwin/apps/ewwayd/ewctl.c)、[`desktop-client.h`](../../system/xwin/apps/ewwayd/desktop-client.h) |
| 客户端库与 Wayland 应用 | [`system/xwin/libs/ewwl/`](../../system/xwin/libs/ewwl/)、[`system/xwin/apps/nsh/wayland.c`](../../system/xwin/apps/nsh/wayland.c) |
| 构建、发布与 QEMU 启动器 | [`porting.qemu/system/wayland_publish.py`](../../porting.qemu/system/wayland_publish.py)、[`porting.qemu/run_wayland_desktop.py`](../../porting.qemu/run_wayland_desktop.py) |
| 内核兼容的用户态 POSIX IPC | [`posix_ipc.c`](../../system/basic/libc/libewoksys/ewoksys/src/posix_ipc.c)、[`proc.c`](../../system/basic/libc/libewoksys/ewoksys/src/proc.c) |

完整技术参考与验收记录见 [Wiki 第 37 章 — EwokOS 原生 Wayland](../wiki/37-wayland.zh.md)。

---

## 实现方式

### 1. Wayland Wire 协议与对象图

![Wayland wire 帧格式与对象图](images/protocol.svg)

请求和事件采用标准 Wayland word-stream 帧格式：连接内唯一的 32 位 `object_id`、打包的 `size_words << 16 | opcode`，以及类型化参数。文件描述符（例如共享内存池 fd）通过 `SCM_RIGHTS` 带外传递。服务端使用非阻塞 `recvmsg`/`sendmsg`，分发前检查消息长度、接口和 opcode，并隔离畸形或失去响应的客户端。

在标准全局对象之外，Ewok Wayland Desktop 定义了四个桌面扩展：

- `ew_window_v1` —— 窗口角色、状态、边界和工作区元数据；
- `ew_text_v1` —— 文本/输入法提交、预编辑与候选词列表；
- `ew_input_v1` —— 键盘模式和软键盘提示；
- `ew_gesture_v1` —— 触摸手势与边缘导航。

### 2. 共享内存、脏区与帧流水线

![帧流水线](images/pipeline.svg)

客户端在 `wl_shm` 共享内存池中分配像素，并作为缓冲提交到 surface。即使使用软件渲染，合成依然高效：

- 提交时客户端可上报最多 16 个脏区矩形；帧完成通过 `wl_callback.done` 通知，缓冲复用通过 `wl_buffer.release` 通知；
- 没有变化的 surface 直接复用缓存快照，不需要每帧重新复制或光栅化；
- 合成器只在 16 ms 帧预算内重绘脏区，将客户端窗口、装饰、面板、弹出窗口和光标组装成场景；
- 场景按逻辑输出进行缩放、旋转和拆分，再以脏区方式提交给 `/dev/displayman`，依次经过 `displayd`、`fbdisplayd` 和 `ramfb`。

### 3. 桌面 Shell、窗口管理与常驻 NSH Shell

`ewwayd` 拥有桌面 Shell：带工作区切换和布局指示的顶栏、Dock、启动器与搜索、通知、控制中心、设置页面，以及带实时窗口预览的总览。窗口管理支持浮动、平铺、滚动和智能布局、焦点切换、标签页、跨工作区移动窗口，以及由合成器统一绘制的标题栏最小化、最大化和关闭。

**常驻 NSH Shell** 是可选优化路径，将原生性能与 NSH 组件模型结合起来。合成器发布桌面快照，`wlnsh --resident` worker 将界面模块渲染为声明式绘制记录（最多 384 条）。每条记录都要按模块掩码、边界和类型校验，并核对已认证 worker 的 PID/UUID 后才能进入合成。输入、命中测试、焦点和工作区状态始终留在 `ewwayd`。worker 超过 4 秒响应期限会以 250/500 ms 间隔重试；连续失败 3 次后切换到原生面板，稳定运行 60 秒后重置失败计数。

### 4. 输入、输入法、触摸、锁屏与待机

- 键盘和指针事件由 evdev 驱动经合成器分发；seat 提供 `wl_keyboard`、`wl_pointer` 和 `wl_touch`，并维护 keymap 与修饰键状态。
- 文本输入支持 Unicode、拼音组合、候选词选择和软键盘（文本框中 `Ctrl+Space` 切换拼音输入，`Ctrl+Alt+K` 切换软键盘）。
- 触摸通过 `ew_gesture_v1` 支持点击、拖动、滚动、长按和边缘手势；触摸目标大小和大控件可在设置中调整。
- `Ctrl+Alt+L` 锁定屏幕。锁屏期间快捷键和启动器操作被禁用，验证桌面密码后才能解锁，解锁后恢复原有窗口。`Ctrl+Alt+S` 进入显示待机；任意按键或指针操作可唤醒，并保持锁屏状态。

### 5. 在未修改内核上运行

Ewok Wayland Desktop **不修改** `kernel/` 或 `porting.qemu/kernel/`。上游内核提供原有的 IPC、共享内存、进程和中断原语，Wayland 会话在用户态适配这些能力：

- [`posix_ipc.c`](../../system/basic/libc/libewoksys/ewoksys/src/posix_ipc.c) 在文件内实现了 Wayland 所需 POSIX IPC 子集的 SysV 共享内存支持 —— `AF_UNIX` socket 与 `socketpair`、`memfd`、`ftruncate`、`mmap`/`munmap`、`SCM_RIGHTS` 描述符传递，以及 fork 后通过父子握手重新附着共享内存段；
- [`resident-client.h`](../../system/xwin/apps/ewwayd/resident-client.h) 和 [`resident.c`](../../system/xwin/apps/ewwayd/resident.c) 直接在应用层用带 key 的共享内存、PID/UUID 认证和轮询实现常驻 Shell 邮箱；
- 没有额外增加兼容源文件：改动位于现有合成器/常驻协议文件和现有 libc POSIX IPC 实现中。

这让内核树保持整洁，也让分支更容易审查。相应的取舍见[范围与限制](#范围与限制)：本分支不具备内核级零拷贝内存借用和消息邮箱，但桌面依赖的语义已由有界的用户态实现覆盖。

---

## 快速上手

### 前置条件

- AArch64 裸机交叉工具链（`aarch64-none-elf-gcc` / `ld`）
- `qemu-system-aarch64`
- e2fsprogs 提供的 `mke2fs`、`debugfs`、`e2fsck`
- 已初始化 `projects` 和 `hardwares` 子模块
- macOS Apple Silicon 建议使用 HVF（`--hvf`），其他主机可用 TCG

### 构建内核与桌面镜像

在仓库根目录执行：

```sh
# 1. 内核（未修改的上游内核）
make -C porting.qemu/kernel ARCH=aarch64 PAGE_SIZE=16k QEMU_MEM=1024 -j4

# 2. 用户态、X/Wayland 库、NSH 与应用
make -C porting.qemu/system ARCH=aarch64 x NSH=yes WAYLAND=yes -j4

# 3. 构建并发布原生 Wayland 镜像
make -C porting.qemu/system ARCH=aarch64 FS=ext3 \
  NSH=yes WAYLAND=yes wayland-sd

# 可选：校验发布镜像与 manifest
make -C porting.qemu/system ARCH=aarch64 wayland-verify
```

发布步骤接受 `porting.qemu/system/Makefile` 中定义的桌面选项开关。要构建与本文介绍的全部功能一致的镜像，请在发布时启用完整桌面配置 —— 日常应用、显示缩放、常驻 Shell、扩展输入与快捷键。

构建会原子发布到 `porting.qemu/system/.wayland-aarch64/`，并把 `root_aarch64_wayland.img`、`build_aarch64_wayland/` 和 `wayland_aarch64.manifest.json` 指向当前发布版本。`wayland-sd` 生成 ext3 镜像；`wayland-update`、`wayland-rollback` 和 `wayland-prune` 用于管理发布版本。

### 在 QEMU 中运行

```sh
python3 porting.qemu/run_wayland_desktop.py --hvf
# 非 HVF 主机：
python3 porting.qemu/run_wayland_desktop.py
```

启动器使用临时写时复制覆盖层（`snapshot=on`），不会修改已发布镜像。常用参数：

| 参数 | 含义 |
|---|---|
| `--kernel PATH` | 内核镜像（默认 `porting.qemu/kernel/kernel8.img`） |
| `--image PATH` | Wayland 根镜像（默认 `porting.qemu/system/root_aarch64_wayland.img`） |
| `--hvf` | 使用 Apple Silicon HVF 而不是 TCG |
| `--headless` | 等待启动标记后退出 |
| `--timeout SEC` | `--headless` 超时（默认 120 秒） |

正常启动时串口会输出：

```text
WL_SESSION uid=100 gid=100
WL_NATIVE uid=100 xdev=absent
WL_SCALE percent=100 rotate=0
WL_OUTPUT 0 x=0 w=2560 h=1440
SHELL_READY 2560x1440
EWWAYD_READY
WL_SERVICES_READY ...
```

QEMU 窗口会直接显示 Ewok Wayland Desktop 主界面。由于启动器使用快照覆盖层，运行期间的修改会在退出 QEMU 后丢弃；如需持久保存，请使用可写镜像。

---

## 界面截图

<table>
<tr>
<td width="50%"><img src="images/launcher.jpg" alt="带搜索和终端入口的 Ewok Wayland Desktop 启动器"><br><b>启动器与搜索</b> —— 一个搜索框查找应用、文件、计算器表达式和命令</td>
<td width="50%"><img src="images/tiling.jpg" alt="终端和编辑器左右平铺"><br><b>智能平铺</b> —— 内置 Foot 终端和编辑器并排，标题栏由合成器绘制</td>
</tr>
<tr>
<td width="50%"><img src="images/overview.jpg" alt="带实时窗口预览和工作区条的总览"><br><b>总览</b> —— 实时窗口预览、工作区切换与窗口激活</td>
<td width="50%"><img src="images/control-center.jpg" alt="控制中心面板：主题、模式、音量、亮度和会话操作"><br><b>控制中心</b> —— 主题、混合/桌面/平板模式、通知、锁屏、睡眠与设置</td>
</tr>
<tr>
<td width="50%"><img src="images/appearance.jpg" alt="外观设置：主题卡片和壁纸选项"><br><b>外观</b> —— 内置主题、壁纸、图标、字重与 TOML 主题导入</td>
<td width="50%"><img src="images/display-scaling.jpg" alt="显示与字体设置：缩放、文字大小和触摸目标"><br><b>显示与字体</b> —— 100/150/200% 缩放、文字大小、触摸目标和大控件</td>
</tr>
<tr>
<td width="50%"><img src="images/editor.jpg" alt="带项目树、标签页、语法着色和查找替换的编辑器"><br><b>编辑器</b> —— 项目树、标签页、查找替换、撤销重做和语法着色</td>
<td width="50%"><img src="images/notes-ime.jpg" alt="便笺应用与拼音输入模式"><br><b>便笺与拼音输入法</b> —— 自动保存的便笺与中文/拼音输入</td>
</tr>
<tr>
<td width="50%"><img src="images/activity.jpg" alt="活动监视器：进程列表和进程详情面板"><br><b>活动监视器</b> —— 进程 CPU、内存、线程、网络视图与进程详情</td>
<td width="50%"><img src="images/desktop-home.jpg" alt="Ewok Wayland Desktop 主界面"><br><b>主界面</b> —— 森林壁纸、工作区切换、时钟、控制图标和 Dock</td>
</tr>
</table>

所有截图均直接取自 QEMU 中运行的 Ewok Wayland Desktop（EwokOS AArch64，2560×1440）。

---

## 使用说明

### 启动与退出桌面

启动已发布的 Wayland 镜像。`wlsession` 会自动以 `misa` 桌面用户身份进入并启动 `ewwayd native` —— 没有登录提示，也没有 X 服务器。主界面会显示壁纸、顶栏和 Dock。关闭 QEMU 窗口或通过会话菜单退出。

### 桌面一览

- **顶栏（从左到右）：** Ewok 启动器按钮、工作区按钮（`1 2 3 4`）、布局指示（`Smart`、`Tile`、`Floating`、`Scroll`）、时钟、状态与总览控制、控制中心图标、键盘/输入法指示（`ABC` / `Keyboard`）以及通知/会话图标。
- **Dock：** 固定在底部的常用和运行中应用；鼠标悬停或按 `Alt+B` 显示。固定更多应用时会分页显示。
- **工作区：** 默认 4 个动态工作区；点击数字或按 `Alt+PageUp` / `Alt+PageDown` 切换。

### 启动器与搜索

点击 Ewok 图标 / Applications 按钮，或按 `Alt+Space`（默认键位下 `Alt+P` 也可以）打开启动器。

一个搜索框即可查找：

- 应用名 —— `notes`、`calc`、`files`、`terminal`、`editor`、`settings`、`activity`、`gomoku`；
- 中文名或拼音 —— 例如便笺输入 `biji`，计算器输入 `jisuanqi`；
- 已打开的窗口和主题名；
- 用户主目录下的本地文件（有界扫描）；
- 计算器表达式，例如 `2+3*6`。

启动器中的键盘操作：`Up` / `Down` / `Tab` / `PageUp` / `PageDown` 选择项，`Enter` 运行，`Esc` 关闭，`Ctrl+P` 固定或取消固定选中应用。启动已运行的应用会聚焦其现有窗口。搜索框还会显示 **New Terminal**、**Unpin** 等操作项。

### 窗口、工作区与布局

- 点击窗口获得焦点；拖动标题栏移动窗口，拖动边缘或角落调整大小。
- 标题栏按钮可最小化、最大化和关闭窗口；`Alt+F4` 关闭当前焦点窗口。
- `Alt+Tab` 切换窗口，`Alt+T` 切换当前窗口的浮动模式，`Alt+D` 显示桌面。
- 每个工作区可使用**浮动**、**平铺**、**滚动**或**智能**布局。可通过顶栏布局指示或 `ewctl layout <mode>` 切换策略。
- 平铺窗口时顶栏的启动器和工作区按钮仍然可用；合成器统一负责窗口装饰、阴影和裁剪。
- 智能或平铺布局下，`Alt+Minus` / `Alt+Equal` 左右移动分隔线，`Alt+Shift+Enter` 新建终端，`Ctrl+Alt+B` 显示或隐藏平铺标题栏。

### 总览

按 `Alt+O` 或点击顶栏的总览按钮。总览按工作区展示打开窗口的实时预览，底部是工作区条，右上角有 **Close** 操作。点击预览可聚焦对应窗口，拖动预览可把窗口移到其他工作区，按 `Esc` 返回桌面。

### 应用

| 应用 | 功能 |
|---|---|
| **便笺（Notes）** | Markdown 与纯文本便笺，自动保存、搜索、最近列表和删除确认（每用户最多 64 条，单条最长 65,535 字节） |
| **计算器（Calculator）** | 四则运算、历史记录和随主题变化的配色；与便笺互相复制粘贴 |
| **文件（Files）** | 树形、路径、列表和网格视图，缩略图、多选、拖放、重命名/复制/移动/删除和属性 —— 范围限制在用户主目录 |
| **终端（Terminal）** | 内置 **Foot** 终端：原生字符网格、ANSI/UTF-8、标签页（每窗口最多四个 PTY）、选择/复制/粘贴和 256 行回滚 |
| **编辑器（Editor）** | 项目树、标签页、行号、语法着色、查找替换、撤销重做和自动保存选项 |
| **图片 / 媒体（Images / Media）** | 图片查看器支持缩放和平移；媒体播放器支持进度跳转 |
| **日历（Calendar）** | 日历与日程视图 |
| **调色板（Palette）** | 取色器和调色板工具 |
| **网络 / 浏览器（Network / Browser）** | 网络状态以及受支持范围内的本地用途浏览器 |
| **活动监视器（Activity Monitor）** | 进程列表，含 CPU、内存、网络和详情面板；常驻 `wlnsh` worker 也会显示在这里 |
| **五子棋 / 组件库 / 计数器（Gomoku / Gallery / Counter）** | 通过 `wlnsh` 在 Wayland 上运行的 NSH/TSX 应用；Gallery 展示 Widget++ 组件 |
| **设置（Settings）** | 主题、壁纸、字体、显示、工作区、输入、快捷键、网络、电源、应用、插件和会话设置 |

### 控制中心、通知与设置

点击顶栏右侧或按 `Alt+C` 打开**控制中心**：

- 浅色/深色主题切换与设备模式（`Hybrid`、`Desktop`、`Tablet`）；
- 音量与亮度控制 —— 对应设备服务不可用时会明确显示 **Unavailable**，而不是显示无效滑块；
- 通知列表（也可按 `Alt+N` 打开）；
- **Settings**（设置）、**Sleep**（睡眠）和 **Lock**（锁屏）快捷操作。

从启动器、控制中心或执行 `ewctl launch settings` 打开**设置**。设置页面包括：

- **外观（Appearance）** —— 主题卡片、壁纸（Endor、Dawn、Solid）、中性或强调色图标、字重、样式重置，以及从 `~/.config/ewdesktop/colors.toml` 导入 TOML 主题。主题预览是事务式的：**Cancel** 恢复之前的配色和减少动态效果状态，**Apply** 提交预览，**Reload** 重新读取当前主题。
- **显示与字体（Display and fonts）** —— 100% / 150% / 200% 缩放、90%–130% 文字大小、触摸目标和大控件。修改在下一次登录 Wayland 会话时生效。
- **桌面 / 工作区（Desktop / Workspaces）** —— 各工作区布局策略、工作区名称与数量，以及应用到工作区的绑定。
- **输入 / 快捷键（Input / Shortcuts）** —— 键盘、指针和触摸设置，绑定到 `keyboard.json` 的快捷键编辑器以及快捷键帮助。
- **网络 / 电源与声音 / 应用 / 插件 / 关于** —— 网络接口、电源与音频状态、应用分配、插件状态和会话信息。

### 键盘快捷键

| 快捷键 | 操作 |
|---|---|
| `Alt+Space`（或 `Alt+P`） | 打开启动器 / 命令搜索 |
| `Alt+Enter` | 打开终端 |
| `Alt+Shift+Enter` | 新建终端窗口 |
| `Alt+E` | 打开编辑器 |
| `Alt+O` | 总览 |
| `Alt+C` | 控制中心 |
| `Alt+N` | 通知中心 |
| `Alt+B` | 显示 Dock |
| `Alt+D` | 显示桌面 |
| `Alt+T` | 切换当前窗口浮动 |
| `Alt+I` | 智能平铺 |
| `Alt+Tab` | 切换窗口 |
| `Alt+F4` | 关闭当前焦点窗口 |
| `Alt+PageUp` / `Alt+PageDown` | 上一 / 下一工作区 |
| `Alt+Minus` / `Alt+Equal` | 分隔线左移 / 右移 |
| `Alt+F1` | 快捷键帮助 |
| `Ctrl+Alt+B` | 显示/隐藏平铺标题栏 |
| `Ctrl+Alt+D` / `T` / `H` | 桌面 / 平板 / 混合模式 |
| `Ctrl+Alt+K` | 切换软键盘 |
| `Ctrl+Space` | 在文本框中切换拼音输入法 |
| `Ctrl+Alt+L` | 锁屏 |
| `Ctrl+Alt+S` | 显示待机 |
| `Ctrl+Alt+R` | 从 `keyboard.json` 重新加载快捷键 |

普通快捷键可在**设置 → 快捷键**或键盘配置文件中重新映射。`Ctrl+Alt+L` 和 `Ctrl+Alt+S` 是安全保留键，不可重映射。

### 锁屏、待机与输入法

- **锁屏（`Ctrl+Alt+L`）：** 锁屏界面禁用启动器操作和快捷键，直到验证桌面密码。解锁后恢复原来的窗口和应用。
- **待机（`Ctrl+Alt+S`）：** 关闭显示；任意按键或指针操作可唤醒，并保持锁屏状态。
- **拼音输入（`Ctrl+Space`）：** 在启动器、便笺、编辑器或其他可输入文本的应用中输入拼音字母（例如 `nihao`）可显示候选词面板。`Space` 或 `Enter` 提交，`Esc` 取消组合，数字键 `1`–`6` 选择候选词，`<` / `>` 控件（或 `-` / `=`）翻页。顶栏显示 `ABC` / `Keyboard`。
- **软键盘（`Ctrl+Alt+K`）：** 为纯触摸设备显示屏幕键盘。

### `ewctl` —— 桌面控制 CLI

`/bin/ewctl` 通过独立客户端连接与合成器通信。它只接受已注册的应用 ID 和动作，不会透传任意命令行。

```sh
ewctl list                         # 窗口 / 工作区 / 固定 / 运行状态快照
ewctl watch                        # 持续跟随桌面状态变化

ewctl launch notes                 # 启动或聚焦已注册应用
ewctl focus calc
ewctl new-window terminal          # 支持时显式新建窗口
ewctl pin notes | unpin notes

ewctl keys                         # 当前快捷键表
ewctl action launcher              # 触发命名快捷键动作

ewctl theme                        # 查看当前主题
ewctl theme preview forest         # 预览主题
ewctl theme apply forest           # 应用主题
ewctl theme cancel | theme reload

ewctl modules                      # 查看已请求/激活的常驻 Shell 模块
ewctl module dock off              # bar|dock|spaces|launcher|overview|control|notices|osd|all
ewctl module all on

ewctl layout                       # 列出工作区及布局
ewctl layout smart                 # floating|tile|scroll|smart
ewctl float
ewctl step next | step prev

ewctl workspace 2                  # 切换工作区
ewctl move 2                       # 将当前焦点窗口移到工作区 2
ewctl spaces 4                     # 设置工作区数量
ewctl swap left | direction right
ewctl rename 2 Work                # 重命名工作区 2
ewctl assign notes 1               # 将应用固定到工作区 1（0 清除）
```

可用主题名包括 `default`、`endor`、`dark`、`contrast`、`forest`、`tokyo`、`mocha`、`gruvbox`、`nord` 和 `custom`。动作执行后打印 `EWCTL ... accepted` 或 `rejected`；服务不可用时返回非零状态码。

---

## 开发者指南

### 用 `ewwl` 编写客户端

链接 [`system/xwin/libs/ewwl/`](../../system/xwin/libs/ewwl/) 中的 `libewwl`。最小窗口示例：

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

客户端规则：

- 在单线程中驱动事件和渲染；
- 首次呈现前等待 `EWWL_RESIZE` / configure；
- 同一时刻最多保留一个未完成帧；
- 局部更新使用 `ewwl_present_damage()`，坐标是 surface 像素矩形；
- 文本输入使用 `EWWL_TEXT` 事件，不要直接插入原始按键码；
- 收到 `EWWL_CLOSE` 或 poll 返回负值时关闭句柄；
- 子窗口或模态窗口使用 `ewwl_open_child()`，与父窗口共享连接。

### 在 Wayland 上运行 NSH / TSX 应用

NSH 应用通过 `wlnsh` 后端运行在 Wayland 上：

```sh
/apps/nsh/wlnsh /apps/gomoku/res/App.tsx
```

`wlnsh` 使用与原生日常应用相同的 `ewwl` 库和 `wl_shm` surface 模型。在 `system/xwin/apps/nsh/Makefile` 中使用 `WAYLAND=yes NSH=yes` 构建。合成器可以通过同一应用注册表启动并聚焦 NSH 应用，常驻 worker 则是 Shell UI 模块的可选快速路径。

### 添加内置桌面应用

1. 在 [`app-registry.h`](../../system/xwin/apps/ewwayd/app-registry.h) 追加一行（key、标题、徽标、颜色、可执行文件/资源、Dock 默认偏移、是否支持新建窗口以及初始窗口尺寸）；
2. 在 [`shell.c`](../../system/xwin/apps/ewwayd/shell.c) 中接入可执行文件和资源；
3. 运行 `wayland-sd` 和 `wayland-verify`，确保 manifest 与策略检查包含新文件。

### 目录速查

| 路径 | 内容 |
|---|---|
| `system/xwin/apps/ewwayd/` | 合成器、Shell、面板、场景、输入、常驻 Shell、`wlsession` 和 `ewctl` |
| `system/xwin/libs/ewwl/` | 客户端库、头文件、日常应用和调色板 |
| `system/xwin/apps/nsh/` | NSH、`wayland.c` 和 TSX 资源 |
| `system/xwin/apps/foot/` | 终端应用使用的 Foot 终端移植 |
| `porting.qemu/system/etc/wayland/` | 原生 Wayland init 配置 |
| `porting.qemu/run_wayland_desktop.py` | QEMU 启动器 |
| `porting.qemu/system/wayland_publish.py` | 发布暂存、manifest 与回滚 |
| `docs/wiki/37-wayland.zh.md` | 完整架构与使用说明章节 |
| `dev-docs/Wayland-*.md` | 设计文档与验收历史 |

---

## 测试

所有测试都会把 rootfs 复制到临时目录，并通过 QMP 截图、串口标记和临时配置驱动 QEMU；不会修改已发布镜像。

```sh
# 核心 Wayland 协议、传输与 wl_shm 回归
python3 -B porting.qemu/test_wayland.py --output /tmp/wayland-test

# 原生会话启动标记
python3 -B porting.qemu/test_wayland_native.py --hvf --output /tmp/wayland-native

# 发布 manifest 与策略校验
python3 -B porting.qemu/system/test_wayland_publish.py
```

Shell 交互、常驻 Shell 恢复、锁屏与待机、显示缩放、触摸、输入法和日常应用等更多测试位于 `porting.qemu/test_wayland_*.py`，同样接受 `--hvf --output <dir>`。上游客户端一致性测试位于 [`system/xwin/apps/ewwayd/tests/`](../../system/xwin/apps/ewwayd/tests/)：该目录会为 EwokOS 构建 `libwayland-client` 1.23.1，并针对 `ewwayd` 运行一致性探针。

---

## 范围与限制

Ewok Wayland Desktop 是一个 Wayland **协议服务端与桌面环境**，不是 Linux 用户态发行版。请注意以下边界：

- **协议子集，而非完整工具包：** 覆盖标准 Wayland 核心和 EwokOS 桌面扩展。Linux ELF 二进制、GTK、Qt、完整 `libwayland` 工具包以及 `linux-dmabuf` 等 GPU Wayland 协议不在范围内。
- **CPU 软件合成：** 渲染使用可移植的软件合成，本分支没有 GPU Wayland/dmabuf 路径；QEMU 结果不代表板卡功耗或性能。
- **内核未修改：** 因为不修改 `kernel/`，Wayland 传输所需的 POSIX IPC 和常驻 Shell 邮箱采用有界的用户态 SysV 共享内存模拟（`posix_ipc.c` 以及 `resident-client.h` / `resident.c`）。本分支不包含内核级消息邮箱、零拷贝借用、Region 和 DMA 固定；保留了桌面语义，而不是内核快路径。
- **设备不可用时明确提示：** 音量和亮度控件在对应设备服务缺失时显示 `Unavailable`，不会伪造可用状态。各板卡的真实触摸校准和显示热插拔仍需单独适配。
- **QEMU 运行为临时状态：** `run_wayland_desktop.py` 使用快照覆盖层；如需保留设置和文件，请使用可写镜像。

---

## 延伸阅读

- [Wiki 第 37 章 —— EwokOS 原生 Wayland](../wiki/37-wayland.zh.md)（[English](../wiki/37-wayland.md)）—— 架构、协议、常驻 Shell 与验收参考
- [EwokOS 根 README](../../README.zh.md)（[English](../../README.md)）
- `dev-docs/Wayland-*.md` —— 设计说明与功能验收历史
- [上游 Wayland 客户端一致性测试](../../system/xwin/apps/ewwayd/tests/README.md)

---

*Ewok Wayland Desktop 是 [EwokOS](https://github.com/MisaZhu/ewokos) 项目的一部分。欢迎贡献代码、反馈问题或提交板卡 bring-up 结果。*
