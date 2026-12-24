# 36 EwokOS 上的 Native Shell（NSH）：架构、Widget++ Tailwind CSS 与应用开发

> 语言：[English](36-nsh.md) | **中文**
>
> 目标：理解 Native Shell（NSH）移植给 EwokOS 带来的价值；掌握
> QuickJS/TypeScript、Rust 布局与响应式图、Widget++ 原生后端以及 EwokOS
> 各项服务如何协同；理解 Widget++ 如何把 Tailwind 风格的工具类同时用于
> TSX 和原生 C++ 应用。你将在 QEMU/AArch64 上构建并验证整套栈，然后完成
> 两个五子棋实现：运行在 NSH 内的 TSX/Canvas 应用，以及使用 Widget++
> Tailwind 工具类的独立 C++ 应用。
>
> 本章建立在 [12 编写自己的应用](12-apps.zh.md)、
> [13 图形与窗口系统](13-graphics.zh.md)、
> [16 库生态总览](16-libs-overview.zh.md)、
> [18 常用库](18-libs.zh.md)、
> [19 扩展库](19-extra-libs.zh.md) 与
> [25 运行时动态加载](25-dlopen.zh.md) 之上。术语汇总见
> [术语表](99-glossary.zh.md)。

下文每个代码引用都指向本仓库中的真实文件：

| 部件 | 文件 |
|---|---|
| NSH 宿主与构建 | [`system/xwin/apps/nsh/`](../../system/xwin/apps/nsh/)、[`Makefile`](../../system/xwin/apps/nsh/Makefile) |
| NSH 架构、API、构建与限制 | [`system/xwin/apps/nsh/README.md`](../../system/xwin/apps/nsh/README.md) |
| QuickJS-ng SDK 库 | [`system/basic/libs/quickjs/`](../../system/basic/libs/quickjs/) |
| 内置 TSX 编译器 | [`res/compiler.js`](../../system/xwin/apps/nsh/res/compiler.js)、[`compiler/README.md`](../../system/xwin/apps/nsh/compiler/README.md) |
| Rust 响应式图、布局与 WGSL | [`rust/UPSTREAM.md`](../../system/xwin/apps/nsh/rust/UPSTREAM.md)、[`rust/Cargo.toml`](../../system/xwin/apps/nsh/rust/Cargo.toml) |
| Widget++ Tailwind 工具类 | [`system/xwin/libs/widget++/README.md`](../../system/xwin/libs/widget++/README.md) |
| Widget++ 样式 API | [`Style.h`](../../system/xwin/libs/widget++/include/Widget/Style.h)、[`Selector.h`](../../system/xwin/libs/widget++/include/Widget/Selector.h) |
| Widget++ 样式冒烟测试 | [`tests/style-smoke.cc`](../../system/xwin/libs/widget++/tests/style-smoke.cc) |
| TSX 样式/特效测试 | [`widget-style.js`](../../system/xwin/apps/nsh/tests/widget-style.js)、[`widget-effects.js`](../../system/xwin/apps/nsh/tests/widget-effects.js)、[`Effects.tsx`](../../system/xwin/apps/nsh/tests/Effects.tsx) |
| NSH 五子棋（TSX/Canvas） | [`system/xwin/apps/gomoku/`](../../system/xwin/apps/gomoku/)、[`README.md`](../../system/xwin/apps/gomoku/README.md) |
| NSH 五子棋源码 | [`res/App.tsx`](../../system/xwin/apps/gomoku/res/App.tsx)、[`res/Board.tsx`](../../system/xwin/apps/gomoku/res/Board.tsx)、[`res/engine.ts`](../../system/xwin/apps/gomoku/res/engine.ts)、[`launcher.c`](../../system/xwin/apps/gomoku/launcher.c) |
| 原生五子棋（Widget++/Tailwind） | [`system/xwin/apps/GomokuNative/`](../../system/xwin/apps/GomokuNative/)、[`README.md`](../../system/xwin/apps/GomokuNative/README.md) |
| 原生五子棋源码 | [`main.cc`](../../system/xwin/apps/GomokuNative/main.cc)、[`Game.h`](../../system/xwin/apps/GomokuNative/Game.h)、[`Game.cc`](../../system/xwin/apps/GomokuNative/Game.cc)、[`tests/game.cc`](../../system/xwin/apps/GomokuNative/tests/game.cc) |
| QEMU 五子棋测试 | [`porting.qemu/test_gomoku.py`](../../porting.qemu/test_gomoku.py) |
| QEMU NSH 测试 | [`porting.qemu/test_nsh.py`](../../porting.qemu/test_nsh.py)、[`porting.qemu/test_nsh_gallery.py`](../../porting.qemu/test_nsh_gallery.py) |
| 应用构建选择 | [`system/xwin/apps/Makefile`](../../system/xwin/apps/Makefile) |

---

## 36.1 为什么要在 EwokOS 上移植 NSH

EwokOS 的用户态程序是一组静态 ELF：文件管理器、终端、设置、xterm 等应用
都链接 `libewoksys`、`libx`、`libx++` 与 `libwidget++`。这个模型很小且
可预测：应用为 AArch64 编译后直接运行在微内核上。代价是迭代速度——每改
一个界面、试验一种布局或调整一个视觉细节，都要改 C++、重新编译、重新
链接。

**Native Shell（NSH）** 增加了第二种可选的应用模型：它在一个普通的
EwokOS X 窗口里运行原始 `.tsx`/`.ts` 源码，在 guest 内部完成 TypeScript
与 JSX 编译，再通过和原生应用相同的 xserverd/Widget++ 栈渲染结果。

这次移植里实际包含的内容：

- **源自上游的 NSH 宿主。** 实现遵循
  [longbridge/nsh v0.10.1](https://github.com/longbridge/nsh/tree/b799cb02bf7b01ffec81b2d2df6b42fee56f9b74)，
  原样复用了它的上游 TSX 示例（Counter、Keyboard 以及官方 Gallery）。
  EwokOS 宿主实现了上游平台 API 的一个子集。
- **QuickJS-ng 0.18.0，作为 SDK 库构建。** 引擎是静态的
  `libquickjs.a`，与其他 EwokOS 运行时共享；NSH 运行自己的单线程 VM，
  并把引擎许可证随应用一起部署。
- **内置的 TSX 编译器。** Sucrase 3.35.0 被打包进 `res/compiler.js`，
  在 guest *内部* 执行。运行时打开 TSX 文件不需要 Node.js、npm 或浏览器，
  宿主端也不需要预先打包源码。
- **上游 Rust 基础组件。** 响应式图来自 `nsh-core`；布局使用 Taffy
  0.16.0；WGSL 着色器验证/解释使用 Naga 30.0.2。它们以
  `aarch64-unknown-none` 为目标，以 `no_std` + `alloc` 静态库形式编译。
- **Widget++ 原生后端。** TSX 控件按窗口映射到保留式（retained）的
  Widget++ 原生控件与绘制命令，使用 Taffy 矩形做布局和命中测试。
  `renderer="nsh-xwin"` 还会启用 Widget++ 的 Tailwind 风格绘制、状态变体
  与动画。
- **原生 C++ 与 TSX 共享的样式语言。** Widget++ 在 C++ 中同样解析
  Tailwind 风格工具类。原生的 `LabelButton` 与 NSH 的 `<Button>` 可以
  表达相同的设计 token 和状态变体，不需要浏览器或 CSS 引擎。

### 移植价值一览

| 价值 | 在 EwokOS 上的含义 |
|---|---|
| **更快的应用迭代** | 修改 TSX/TS 资源，与现有 `/apps/nsh` 可执行文件一起部署，关闭再打开应用即可；UI 修改不需要 C++ 重编译或打包步骤。 |
| **原生集成，而不是浏览器** | NSH 使用 xserverd 窗口、libx 输入与帧提交、EwokOS 字体、graph 绘制、Widget++ 控件，以及与原生应用相同的桌面外壳。控件位于窗口内部；增加一个按钮不会创建新的 xserverd 窗口。 |
| **TSX 与 C++ 共用设计系统** | Widget++ Tailwind 工具类同时用于 `nsh-xwin` TSX 和原生 C++ 控件：颜色、间距、圆角、排版、渐变、阴影、状态变体、响应式断点与过渡。 |
| **平台能力试验场** | 构建并运行 NSH 会实际检验 libx 帧路径（内核提供时使用 `IPC_IO_FRAME`，未修改的内核上使用共享内存遗留回退）、QuickJS 静态链接、loopback socket/WebSocket、PCM 声音、FFmpeg 视频、EWebView、Naga WGSL 解释、持久化存储代际，以及多 surface 桌面窗口。 |
| **可选且边界清晰** | 必须显式传入 `NSH=yes`，且仅支持 AArch64；普通 X 构建不依赖 Rust 工具链。宿主明确记录覆盖范围，并限制栈、堆、输入与执行预算。 |

> **范围说明。** 这是一个部分实现，不是完整的上游 NSH 发行版。响应式核心、
> 模块加载器、定时器、signals、computed，以及相当数量的控件和平台 API
> 已经具备，但上游 JIT、CLI、OS 通知服务和通用 shell 不在此移植范围内。
> 36.2.5 节会明确列出边界。

---

## 36.2 架构与运行时模型

### 36.2.1 技术栈总览

```text
                     ┌──────────────────────────────────────────────┐
  应用层             │  App.tsx / *.tsx / *.ts（原始源码文件）      │
                     └──────────────────────┬───────────────────────┘
                                            │ Sucrase compiler.js
                                            │ TS + JSX + imports
                     ┌──────────────────────▼───────────────────────┐
  JavaScript         │ QuickJS-ng VM + runtime.js / base.js         │
                     │ signals · effects · mounts · timers · APIs   │
                     └───────┬───────────────┬──────────────┬───────┘
                             │               │              │
                         响应式图           布局        平台能力调用
                         (Rust reactive)   (Taffy)     (bridge.c)
                             │               │              │
                     ┌───────▼───────────────▼──────────────▼───────┐
  C/C++ 宿主         │ main.c · bridge.c · widgets.cpp · desktop.c  │
                     │ standard.c · shader_cpu.cpp · sound.c        │
                     │ video.c · webview.c · process.c · settings.c │
                     └──────────────────────┬───────────────────────┘
                                            │ Widget++ / libx / graph
                     ┌──────────────────────▼───────────────────────┐
  EwokOS 桌面        │ xserverd · libx · libgraph · 字体 · 输入     │
                     │ 帧呈现 · netd/socket · wolfSSL · zlib      │
                     │ FFmpeg（projects）· EWebView（projects）     │
                     └──────────────────────────────────────────────┘
```

各层职责划分得较为明确：

| 层 | 主要产物 | 职责 |
|---|---|---|
| TSX 源码 | `res/*.tsx`、`res/*.ts` | 应用 UI、状态、游戏规则、绘制回调 |
| 编译器 | `res/compiler.js` | 在 guest 中去掉 TypeScript 类型、转换 JSX 与 CommonJS 导入 |
| JS 运行时 | `res/runtime.js`、`res/api.js`、`res/base.js`、`standard.js`、`plot.js`、`terminal.js`、`shader.js`、`media.js`、`desktop.js`、`webview.js` | Signals、computed/effects、组件协调、NSH API 与标准模块 |
| 原生桥接 | `bridge.c`、`widgets.cpp`、`desktop.c`、`standard.c` | 模块/宿主绑定、布局编排、原生控件、多 surface、平台服务 |
| Rust 库 | 由 `rust/` 构建的 `libnsh.a` | 响应式版本图、Taffy 布局、Naga WGSL 前端 |
| 媒体/绘制辅助 | `main.c`、`shader.c`、`shader_cpu.cpp`、`sound.c`、`video.c`、`webview.c` | Canvas 借用、损伤/裁剪/文本/矩形绘制、CPU 着色器、PCM 混音、FFmpeg 播放、内嵌 WebView |
| EwokOS 桌面 | `xserverd`、`libx`、`libx++`、`libgraph`、Widget++、字体、输入/IME、IPC | 窗口、帧缓冲、事件、呈现与绘制原语 |

### 36.2.2 在 guest 内编译 TSX

编译器是自包含的 JavaScript 文件 `res/compiler.js`，由开发机上的 Sucrase
生成并提交到仓库。因此构建或运行 EwokOS 不需要 npm。重新生成 bundle 的
方法见 [`compiler/README.md`](../../system/xwin/apps/nsh/compiler/README.md)；
生成文件内包含编译器许可证。

启动时，宿主加载入口文件（例如 `/apps/gomoku/res/App.tsx`），让 QuickJS
运行时加载并求值。相对导入在入口目录下解析；加载器会尝试 `.tsx` 与
`.ts` 后缀（或使用显式后缀），并把每个已解析模块缓存到进程结束。这带来
熟悉的组件写法：

```tsx
import { Button, Canvas, Text, View, mount, signal, windowSize } from "nsh";
import { chooseMove, winningLine } from "./engine";

mount(() => <Window id="main" renderer="nsh-xwin"><App /></Window>);
```

这里没有额外的打包步骤，也没有浏览器 DOM。组件函数由 QuickJS 求值，
`mount` 与运行时把返回的 JSX 节点与原生树进行协调。因为模块在进程内被
缓存，修改文件后需要**部署新资源并在下次启动应用时**才会生效，不会在
已经运行中的进程里热更新。

设计应用时需要留意以下资源限制：

- 普通 TSX 应用使用 1 MiB 的 AArch64 栈，QuickJS 栈预算为 512 KiB。
- Gallery 使用专用的 4 MiB 栈、2 MiB 的 QuickJS 栈预算和 64 MiB 的 JS
  堆上限。
- QuickJS 还会轮询中断预算；宿主独立于 guest 时钟限制脚本和 Promise 链的
  执行。
- 只应运行可信源码。解释器虽然限制了资源，但没有实现上游 NSH 的签名包与
  能力（capability）系统。

### 36.2.3 响应式、布局与帧流水线

NSH 不是在 JavaScript 里维护一个虚拟 DOM 再绘制。Signal 活在 JavaScript
中，Rust 响应式图跟踪它们的版本并负责失效通知：

1. 事件从 libx 到达（鼠标、键盘、定时器或内部帧请求）。
2. 宿主把事件分派给 QuickJS 回调。处理函数更新 signal，例如
   `moves.set(next)`。
3. 响应式图记录读取该 signal 的组件边界，并为受影响的 surface 请求重绘。
4. 渲染时，运行时重新求值脏组件，生成原生控件描述，并在需要时执行
   Canvas 回调。
5. Rust Taffy 根据 flexbox/grid/block 样式与文本固有尺寸计算布局。桥接层
   把得到的绝对矩形映射到原生 Widget++ 树。
6. Widget++ 尽可能原地更新保留式控件，只绘制变化的行或区域并上报损伤；
   `xserverd` 收到损伤后提交帧。

尽可能跳过了昂贵工作。宿主声明 `nativeXwinSparse === 1`：只有变化和被
触碰的行跨过 JS 边界，稳定控件原地更新，结构性变化按顺序重新绑定保留行。
`nativeXwinStats()` 会报告当前窗口的 `sparseFrames`、`sparseRows`、
`patchFrames` 以及各类活跃控件数量。只要几何、文本行、裁剪和变换保持
稳定，绘制记录可以复用；可用 `cachePaint={false}` 让某棵子树禁用绘制
复用。

显示路径同样经过设计：

- libx 通过 `/dev/x` 管理共享窗口缓冲和呈现；默认桌面使用异步交付。
- 内核提供 IPC 传输时，libx 可以协商 `IPC_IO_FRAME` 并等待 `PX_PRESENT`。
  本 `origin-kernel` 分支不修改上游内核，因此该传输不可用：兼容层报告
  legacy 模式与 `IPC_IO_FRAME=0`，libx 走共享内存回退。默认测试观察到
  `present=async`；关闭 `fps_async` 后，`test_nsh.py --sync` 观察到阻塞的
  `present=legacy`。
- Canvas 只在绘制期间借用。损伤矩形和裁剪状态按窗口暂存；干净帧可以完全
  跳过绘制。

五子棋应用的一次具体追踪如下：

```text
点击棋盘
  → libx 鼠标事件
  → widgets.cpp 把 Canvas 按压交给事件处理
  → App.tsx play() 使用 Board.tsx 计算交叉点索引
  → moves.set(next) / hint.set(-1)
  → signal 版本变化 → 组件失效
  → Taffy 重算布局，Canvas drawRects 生成棋盘绘制
  → Widget++ 绘制保留控件和 Canvas 命令
  → 上报损伤区域 → xserverd → 帧缓冲
```

### 36.2.4 宿主组件与原生后端

C/C++ 宿主按职责划分：

| 文件 | 职责 |
|---|---|
| [`main.c`](../../system/xwin/apps/nsh/main.c) | 打开主窗口、管理借用的 Canvas、裁剪、文本/图标/视频 blit、损伤暂存、输入分派、smoke/gallery 入口以及帧哈希。 |
| [`bridge.c`](../../system/xwin/apps/nsh/bridge.c) | 创建 QuickJS 运行时/上下文，注册原生函数和模块，处理定时器、模块加载、中断预算、渲染分派以及错误/测试状态。 |
| [`widgets.cpp`](../../system/xwin/apps/nsh/widgets.cpp) | Widget++ 后端：把 TSX 控件映射为原生 `View`、`Label`、`Button`、`EditLine`、`List`、`Scroll`、`Canvas`、`SwitchButton`、`Checkbox`、`Slider`、`Grid`、`Tree`、`Menu`、`Text`、各种 surface 与实时引擎。对外提供 `nativeXwin*` 函数以及 sparse/batch 协议。 |
| [`desktop.c`](../../system/xwin/apps/nsh/desktop.c) | 每进程最多 12 个 xserverd surface，管理窗口生命周期、bounds/maximize/focus/state、托盘菜单、通知和全局快捷键。 |
| [`standard.c`](../../system/xwin/apps/nsh/standard.c) | QuickJS 标准 API：Buffer/path/URL/Punycode 支持、wolfSSL 摘要/HMAC、CRC32/CRC32C、WebCrypto digest、gzip/deflate/raw deflate、进程事件、`/tmp/nsh` 下的文件、loopback TCP/WebSocket 以及子进程辅助。 |
| [`shader.c`](../../system/xwin/apps/nsh/shader.c)、[`shader_cpu.cpp`](../../system/xwin/apps/nsh/shader_cpu.cpp) | 在 guest 内使用 Naga 30 解析/校验 WGSL，CPU 解释执行已验证的 IR，并为内置着色器提供预编译 C++ 快速路径。 |
| [`sound.c`](../../system/xwin/apps/nsh/sound.c) | 解码短 16-bit PCM WAV，在 libx 事件循环中混合最多 16 路 voice。 |
| [`video.c`](../../system/xwin/apps/nsh/video.c) | 通过 projects 的 FFmpeg 移植播放本地 H.264/AAC 媒体。 |
| [`webview.c`](../../system/xwin/apps/nsh/webview.c) | 内嵌 EWebView（Gumbo/litehtml，以及用于内联内容的独立 Mario JS VM）。 |
| [`process.c`](../../system/xwin/apps/nsh/process.c)、[`settings.c`](../../system/xwin/apps/nsh/settings.c) | 为内置应用提供系统/进程信息与设置、应用启动辅助能力。 |

Widget++ 的映射刻意贴近上游 NSH 的控件模型：

| TSX 内容 | Widget++ 实现 |
|---|---|
| `View`、`Text`、`Button` | 固定容器（FIXED containers）、带样式的 `Blank`、`Label` 与 `Button` |
| `Input`、`TextView` | 单行编辑用 `EditLine`，文档用 `Text` 与带样式的子节点 |
| `Switch`、`Checkbox`、`Toggle`、`Radio` | `SwitchButton`，状态由 TSX 所有者提供 |
| `Slider` | `Slider`，带指针捕获和归一化位置 |
| `List`、`ScrollView`、`DataTable` | `List`、`Scrollable` 与按 Taffy 尺寸设置行/单元格的 `Grid` |
| `Tree` | 包含树节点模型与可点击行的 `Tree` |
| `Menu` | 内联 `List`，含菜单项模型与 Button 选择 |
| `Canvas`、`Image`、`Plot`、`Shader`、`WebView`、`Video` | 由既有引擎支撑的带样式绘制 surface |

复杂控件仍然是受控组件（controlled components）：JavaScript 负责值、回调和
组合；原生宿主为每个窗口维护独立的保留式树，并按兄弟顺序复用兼容控件。
`nativeXwinStats()` 提供当前窗口的活跃控件计数与绘制/事件统计，便于调试。

桌面集成支持：

- 多窗口（每进程最多 12 个 surface），包括 popup/tray 风格的辅助窗口；
- 托盘图标窗口与弹出菜单；
- 通过窗口最大化实现全屏；
- Ctrl+Alt 加单个字母的全局快捷键；
- guest 本地、会话级通知，带显式授权窗口；
- 存储在 guest 用户 `~/.nsh` 下交替使用两个代际（generation），一次截断
  写入不会破坏上一代可读数据。

其他值得了解的 Gallery 后端：

- **Shader**：Naga 在 guest 内解析新的 WGSL 片段，并在 CPU 上解释执行
  已验证的 IR。支持标量/向量运算、uniform、函数、分支、循环、switch、
  矩阵乘法、固定数组和纹理采样；不支持导数与部分内建函数。局部数组最多
  16 个标量分量，uniform 数组最多 256 个 `vec4f`。
- **WebView**：内嵌 EWebView 与 Gumbo、litehtml，并用独立 Mario JS VM
  处理内联内容。实时 HTTP 请求需要联网 guest 以及显式的
  `network={true}` 属性；URL 页面禁用脚本。
- **Video**：使用 projects 的 FFmpeg 移植播放本地 H.264 与 AAC 媒体。
- **Sound**：从资源或字节加载 WAV 提示音并混合 PCM voice。
- **Standard APIs**：loopback TCP/WebSocket 客户端可以连接 guest 内
  1024–65535 范围内的 8 个不同端口；WebSocket 负载限制为单个不超过
  65535 字节的帧；子进程支持 `echo` 和 `cat`，输入最多 256 字节；哈希与
  压缩输入及解压输出上限 1 MiB。

### 36.2.5 能力与明确限制

**目前可用的能力**

- 在 guest 内求值原始 TSX/TS，支持相对模块解析和缓存。
- 响应式 signals、computed、effects、条件 JSX、定时器、组件函数、
  `untracked`、`batch`、cleanup 与 mount。
- 丰富的控件集合：views、text、buttons、inputs、lists、scroll views、
  data tables、trees、menus、sliders、switches、Canvas/Image/Plot/Shader、
  WebView 与 Video surface。
- Widget++ Tailwind 风格类名、状态变体、响应式断点、组合选择器、渐变、
  阴影、动画与过渡。
- 多窗口桌面、托盘、通知、快捷键、存储代际、声音、视频、着色器、
  WebView 后端，以及上面列出的 Standard APIs。
- 可选构建，以及覆盖 smoke、异步与阻塞遗留呈现、模块加载、TSX 编辑、Gallery、
  键盘、控件、稀疏更新、loopback、视频、WGSL、声音、桌面、存储和工具
  API 的 QEMU 验证套件。

**已知限制**

- 这是对齐上游 NSH v0.10.1 的部分实现。**不提供**上游 JIT、CLI、OS 通知
  服务或 Terminal 的通用 shell。Editor 与 RichEditor 只实现上游编辑命令的
  子集。
- 嵌套文本会被扁平化。只支持 Flexbox 样式与 Canvas 操作的子集；motion
  使用 reduced-motion 行为。
- 在 Gallery 中看到某个入口，不代表对应的上游后端已经全部实现。
- 只应运行可信源码；没有实现签名包与 capability 系统。
- 不支持 Brotli 与 Zstandard。安全随机方法返回
  `ERR_FEATURE_UNAVAILABLE_ON_PLATFORM`；`crypto.randomUUID` 为兼容
  Gallery 保留了遗留的会话标识符，会话 UUID 不应作为密钥使用。
- guest 数据目录是易失的；`standard.c` 把文件操作限制在 `/tmp/nsh`。
- 宿主暴露 `nativeXwin*` 扩展，并刻意围绕 EwokOS 单线程 libx 事件循环
  设计；它不是通用 WebAssembly 或浏览器环境。
- `origin-kernel` 不修改内核：内核侧 IPC mailbox/POSIX 传输不存在，因此
  没有 keyed `IPC_IO_FRAME` 呈现与内核 IPC 审计。`libewoksys` 提供遗留兼容
  桩（legacy 路由模式、空操作的 POSIX present 通知、遗留设备路由钩子与
  DMA 缓冲区辅助），帧流水线改用共享内存呈现。

---

## 36.3 构建、运行与验证 NSH

### 36.3.1 前置条件

确保 EwokOS AArch64 工具链（`aarch64-none-elf-*`）、Python 3、Cargo 与
Rust 在 `PATH` 中。测试环境使用 GCC 14.2.1、Rust 1.96.0 与 16 KiB guest
页。NSH 是可选项并且要求 `ARCH=aarch64`；普通 X 构建不需要 Rust。

```sh
git submodule update --init projects
git -C projects submodule update --init --recursive browser/libs/ewebview
rustup target add aarch64-unknown-none
make -C porting.qemu/kernel QEMU_MEM=1024
make -C porting.qemu/system x NSH=yes -j1
```

X 构建会在 `porting.qemu/system/build_aarch64/rootfs` 下生成
`apps/nsh/nsh`、`apps/gomoku/gomoku` 以及其他 NSH 应用。构建需要 `projects`
中的嵌套 EWebView 模块与 FFmpeg。`taffy.mk` 构建 Rust 静态库；`webview.mk`
加入内嵌浏览器对象与资源。编译器已提交，因此只有重建 `compiler.js` 时
才需要 Node 与 npm。修改内核内存大小或升级 xserverd 时使用干净的构建；
全新的 SDK 构建建议 `-j1`，避免并行安装竞争生成的头文件。

### 36.3.2 在 guest 中运行

在 EwokOS X 会话内执行：

```sh
/apps/nsh/nsh
/apps/nsh/nsh /apps/nsh/res/Keyboard.tsx
/apps/nsh/nsh /apps/nsh/res/gallery/App.tsx
/apps/nsh/nsh --gallery
/apps/nsh/nsh --gallery Accordion
/apps/nsh/nsh /home/misa/App.tsx
```

默认入口是 Counter 示例：红/绿按钮改变计数并显示最近的值。Keyboard 示例
记录按键转换（试试 Tab 和 Space；因为它捕获 Escape，请用标题栏关闭）。
最后一条命令从 guest 文件系统加载用户自己的 TSX，修改后下次启动生效。

Gallery 从 `res/gallery/` 与 `res/nsh-gallery-ui/` 中未经修改的上游 TSX
加载。可选的 demo 名称会覆盖 `NSH_GALLERY_DEMO`（默认为 `Switch`）。
首次选择 Gallery 时可能会短暂显示 Stocks，等待异步懒加载完成；在 TCG 下
需要预留更多时间。

### 36.3.3 验证命令

在仓库根目录运行：

```sh
# Rust 响应式图与布局胶水的宿主测试
make -C system/xwin/apps/nsh ARCH=aarch64 HW=virt test-rust

# 交互式 QEMU 冒烟测试（默认异步呈现）
python3 porting.qemu/test_nsh.py

# 阻塞遗留呈现路径（关闭 fps_async）
python3 porting.qemu/test_nsh.py --sync

# 运行时 TSX 修改与模块解析检查
python3 porting.qemu/test_nsh.py --edit-tsx
python3 porting.qemu/test_nsh.py --modules

# Gallery、控件、键盘与专门后端
python3 porting.qemu/test_nsh_gallery.py --output /tmp/ewok-gallery
python3 porting.qemu/test_nsh_gallery_controls.py --output /tmp/ewok-controls
python3 porting.qemu/test_nsh_loopback.py --output /tmp/ewok-loopback
python3 porting.qemu/test_nsh_video.py --output /tmp/ewok-video
python3 porting.qemu/test_nsh_wgsl.py --output /tmp/ewok-wgsl
python3 porting.qemu/test_nsh_sound.py --output /tmp/ewok-sound
```

`test_nsh.py` 运行 `/apps/nsh/nsh --smoke` 与上游 `App.test.tsx`，通过
libx 依次按下 +1、+1 和 −1，并检查计数、像素哈希、帧能力与呈现模式。
在未修改的 `origin-kernel` 上，串口标记为 `IPC_IO_FRAME=0`、
`present=async`（默认）或 `present=legacy`（`--sync`）以及
`NSH_SMOKE_OK`。`--edit-tsx` 会启动第二个一次性镜像，
把初始计数改为 40 并期望 41，证明同一个二进制可以执行新的 TSX 资源；
`--modules` 会把示例拆成三个文件，覆盖相对导入、重复导入和循环导入。

在 Apple Silicon 上，对支持加速覆盖的 QEMU 测试添加 `--hvf`；运行全部
Gallery 页面矩阵时可用 `--jobs 4` 并行启动 guest。所有测试都使用根文件
系统的临时副本，且不需要网络（loopback 测试使用 guest 内部回显服务器）。

---

## 36.4 Widget++ 与 Tailwind CSS

这是移植中对**两种编程模型**都最具复用价值的部分。Widget++ 用 C++ 实现
了 Tailwind 风格工具类解析器，并通过 EwokOS graph 层绘制。原生应用不需要
QuickJS 或浏览器；`nsh-xwin` TSX 使用同一套解析器。

### 36.4.1 设计目标

- **原生 C++ 应用无需 CSS 引擎即可获得工具类样式。** 可以为原生 `Widget`
  设置类名字符串；内置控件（`RootWidget`、`Blank`、`Label`、`Button`、
  `LabelButton`）会直接绘制它，自定义控件可以调用 `paintStyle()` 和/或
  读取 `computedStyle()` 接入。
- **样式是一个值，而不是独立的样式表进程。** 布局、颜色、边框、圆角、
  排版、渐变、阴影、变换、动画与过渡都解析为紧凑的 `Style` 值，再由
  Widget++ 绘制。
- **TSX 与原生共用词汇表。** 同一组工具 token（`bg-accent`、
  `text-on-accent`、`rounded-xl`、`hover:bg-blue-600`、`md:grid-cols-4`、
  `shadow-lg`、`animate-spin` 等）在两条路径中都可用。
- **旧控件继续工作。** 未设置类名的控件沿用原有 Widget++ 绘制路径；
  `setClass(nullptr)` 可移除样式。

### 36.4.2 两条使用路径

#### 原生 C++ 路径

```cpp
#include <Widget/RootWidget.h>
#include <Widget/LabelButton.h>

Ewok::RootWidget* root = /* 你的根控件 */;
root->setClass("flex-row items-center gap-3 p-4 bg-surface");

auto* button = new Ewok::LabelButton("Save");
button->setClass(
    "w-32 h-11 rounded-xl bg-accent text-on-accent "
    "hover:bg-blue-600 active:bg-blue-700 disabled:opacity-50 "
    "transition-colors duration-150");
root->add(button);
```

- `Widget::setClass(const char* classes)` 绑定工具类字符串。解析结果按内容、
  状态、断点和调色板缓存，运行时跳过未知类。
- `Widget::computedStyle()` 返回解析后的 `Style*`；没有绑定类名/程序时返回
  `nullptr`。
- `Widget::setStyle(const StyleProgram&)` 接收预编译样式程序（见下方
  `stylec`）。程序生命周期必须长于控件。
- `RootWidget::setStyleTheme(true)` 选择深色模式。定制调色板时，从
  `StyleTheme::defaults(true)` 开始，修改其 ARGB 字段（`surface`、
  `primary`、`secondary`、`accent`、`onAccent`、`line`），再传给
  `setStyleTheme(true, &palette)`。
- 背景色过渡需要重绘 tick；调用 `WidgetWin::setTimer(60)`（或应用所需的
  timer 频率）。
- `RootWidget::setStyleSheet(const StyleSheet&)` 绑定选择器规则。规则和
  字符串是借用的，在绑定期间必须保持有效；`setStyleSheet({})` 解除绑定。

自定义原生控件在 `onRepaint` 中调用受保护的 `paintStyle()`，再绘制自己的
内容：

```cpp
class Badge : public Ewok::Widget {
    void onRepaint(graph_t* g, XTheme* theme, const grect_t& a) override {
        paintStyle(g, theme, a);  // 绘制 Tailwind 背景/边框/圆角
        /* 在样式之上绘制自定义内容 */
    }
public:
    Badge() { setClass("rounded-lg bg-[#193f36]"); }
};
```

如果自定义控件不直接使用内置绘制器，而是自己读取字段，可以在
`paintStyle()` 之后（或样式解析后的任意时刻）调用 `computedStyle()`。

#### TSX `nsh-xwin` 路径

从 `nsh/desktop` 导入 `Window`，并在最外层 `Window` 上设置
`renderer="nsh-xwin"`：

```tsx
import { View, Text, mount } from "nsh";
import { Window } from "nsh/desktop";

const sheet = {
  "#examples > View.tile:first-child": "bg-radial from-white to-blue-600",
  "#control > .caption": "text-white text-lg font-bold",
};

mount(() => (
  <Window renderer="nsh-xwin">
    <View class="flex-1 bg-slate-100" styleSheet={sheet}>
      <Text
        class="text-sm text-primary dark:text-white"
        style={{ fontSize: 16 }}
      >
        EwokOS
      </Text>
    </View>
  </Window>
));
```

- 使用 `class` 或 `className`；同时指定时 `class` 优先。显式 `style` 属性
  会覆盖类属性（上例最终字号为 16）。
- 布局使用 Taffy。原生解析器在 Taffy 测量之前就提供状态变体、调色板颜色和
  响应式规则。
- `styleSheet` 作用域为当前 `View` 及其后代。ID 来自 `id` 或 `testID`。
- 深色模式来自 NSH 的 color scheme。
- `renderer="nsh-xwin"` 为窗口启用 Widget++ 绘制与动画。未设置该选项的
  应用保持默认渲染器。两条路径共享 QuickJS signals、Taffy 布局与 XWin
  事件循环。
- TSX 负责调度以及计算颜色过渡的中间值；原生绘制器处理渐变、阴影和动态
  盒子。

### 36.4.3 支持的类名与能力

| 类别 | 示例 | 约束 |
|---|---|---|
| 尺寸与间距 | `w-full h-10 min-w-12 p-2.5 px-[11px] gap-3` | 数字间距基数为 4；方括号表示像素。负数表示未设置，但尺寸中的 `-2` 表示 100%。 |
| Flex 布局 | `flex-row flex-col flex-1 items-center justify-between` | 原生 `Container` 保留 FIXED 布局对手工定位子控件的位置控制。 |
| 网格 | `grid grid-cols-2 md:grid-cols-4` | 1–32 列。原生分配等宽等高单元格；TSX 由 Taffy 分配等宽列。 |
| 颜色 | `bg-blue-500 text-white border-line bg-[#007aff] bg-black/50` | 主题角色包括 `surface`、`primary`、`secondary`、`accent`、`on-accent`、`line`。 |
| 绘制 | `text-sm font-semibold text-center border rounded-lg bg-gradient-to-r from-indigo-500 via-blue-500 to-sky-500` | 内置绘制覆盖 `RootWidget`、`Blank`、`Label`、`Button`、`LabelButton`。 |
| 状态变体 | `hover:`、`active:`、`focus:`、`disabled:`、`dark:` | 可组合，例如 `dark:hover:bg-blue-700`。 |
| 断点 | `sm`、`md`、`lg`、`xl`、`2xl` | 对应窗口宽度 640、768、1024、1280、1536 像素。 |

优先级规则是确定的：

1. 状态条件更多的规则优先（例如 `dark:hover:` 优于 `hover:`）。
2. 状态条件相同时，依次按状态位优先级、断点、书写顺序决定属性。
3. 结果按类内容、状态、断点与调色板缓存；运行时跳过未知类。

渐变、阴影、动画与变换也由工具类驱动：

- **渐变**：`bg-radial from-white to-blue-600 to-70%` 从中心向外扩散；
  `bg-conic from-red-500 via-green-500 to-blue-500` 从正上方开始顺时针
  插值。最多支持一个中间色。
- **阴影**：`shadow-lg shadow-black/20`、`inset-shadow-sm`，或
  `shadow-[0_6px_20px_rgba(16,20,30,0.08)]` 等任意值语法。只绘制单层外
  阴影或内阴影；外阴影受祖先裁剪区域约束。
- **动画**：`animate-spin`、`animate-ping`、`animate-pulse`、
  `animate-bounce`；`animate-none` 关闭动画。
- **过渡与变换**：`transition-colors duration-300` 在状态切换时对背景、
  文字和边框颜色插值；`rotate-12 skew-x-6 scale-90` 变换控件盒子。

原生侧的重要约束：

- 原生动画/过渡依赖窗口定时器（`WidgetWin::setTimer`）。
- 变换作用于控件盒子，不会把整棵子树或字形纹理作为一张图旋转；点击检测
  仍以布局矩形为准。
- 溢出动画或阴影变化可能触发原生整窗重绘。
- 不解析自定义 CSS 关键帧。
- `stylec` 会在构建期拒绝不支持的类名，而运行时解析器会跳过未知类。

### 36.4.4 组合选择器与 `StyleSheet`

原生应用通过 `RootWidget::setStyleSheet` 绑定 `StyleSheet`；TSX 把
`styleSheet` 对象传给 `View`。匹配器实现类型、ID、类、属性、后代、子元素、
相邻/后续兄弟、结构、状态、`:is()`、`:where()`、`:not()` 选择器。匹配的
规则按权重和定义顺序合并，再追加元素自身的类列表。

| 用途 | 选择器示例 |
|---|---|
| 组合、后代、直接子元素 | `#settings .panel > LabelButton.action` |
| 相邻与后续兄弟 | `#save + Label`、`.peer:disabled ~ .caption` |
| 属性 | `[name="save"]`、`[class~="item"]`、`[id^="row-"]` |
| 结构与状态 | `.item:nth-child(2n+1)`、`:last-child`、`:checked`、`:focus` |
| 列表与过滤 | `:is(.primary,.secondary):not(:disabled)`、`:where(#tools) > *` |

还支持 `first:`、`last:`、`odd:`、`even:`、`group-hover:`、
`group-active:`、`peer-checked:` 等 group/peer 状态变体。安全上限让匹配在
小型 guest 上可预测：每个作用域最多合并 128 条规则，单个选择器最多 2048
字节，并限制递归深度和回溯次数。它只是选择器到工具类的映射器，不是浏览器
CSS 引擎，不加载 `.css` 文件。

### 36.4.5 Widget++ 是如何实现的

公开契约位于 [`Style.h`](../../system/xwin/libs/widget++/include/Widget/Style.h)
与 [`Selector.h`](../../system/xwin/libs/widget++/include/Widget/Selector.h)：

- `Style` 是解析后的值：颜色（`background`、`color`、`borderColor`）、
  几何（宽高、padding、margin、gap、flex、grid 列、字号、圆角、边框宽度、
  不透明度、阴影、绝对定位偏移）、渐变色标/方向、动画类型、变换字段以及
  建议的阴影范围。
- `StyleProgram` 是由宿主机 `stylec` 生成的 `StyleOp` 数组；
  `Style::resolve(program, state, viewport, theme)` 在请求的状态与断点上
  求值。
- `Style::resolve(const char* classes, state, viewport, theme)` 在运行时
  解析工具类字符串并缓存结果。
- `Style::sample(elapsedMs, width, height)` 生成动画帧，
  `Style::mix(from, to, elapsed, duration)` 对颜色插值。
- `StyleSheet::collect()` 按层叠顺序追加适用规则，再由 `Style::resolve()`
  得到最终值。
- `styleBox()` 与 `styleGradient()` 通过 graph 层绘制解析后的盒子/渐变。
  在具备合适 GPU 后端的平台上可以走 blob 快速路径；否则 CPU 路径绘制相同
  结果，`widget_gpu_stats()` 暴露 7 个诊断计数器。

Widget++ 样式字符串在运行时缓存且刻意保持轻量。解析器也提供宿主端工具：

```sh
make -C system/xwin/libs/widget++ ARCH=aarch64 HW=virt test-style
system/xwin/libs/widget++/aarch64/stylec PrimaryAction \
  'bg-accent hover:bg-blue-600 text-white rounded-xl px-4' > PrimaryAction.h
```

应用中：

```cpp
#include "PrimaryAction.h"
button->setStyle(PrimaryAction);
```

`stylec` 校验类列表，保留状态和断点逻辑并生成 `StyleProgram`；遇到不支持
的类或非法标识符会报错退出。样式引擎版本变化后需要重新生成头文件，并让
生成的程序在控件使用期间保持有效。预编译是可选的；下面两个五子棋实现都
使用运行时 `setClass` 路径，以便样式能反映响应式尺寸和游戏状态。

### 36.4.6 测试与示例

- `node system/xwin/apps/nsh/tests/widget-style.js` 在 mock 的原生样式
  边界上回放挂载的 TSX 窗口，检查类/状态/深色/断点转发、布局、绘制槽位与
  更新。
- `node system/xwin/apps/nsh/tests/widget-effects.js` 验证真实匹配器和动画
  桥：作用域选择器、兄弟变体、渐变、阴影、动画帧与颜色插值。
- [`Effects.tsx`](../../system/xwin/apps/nsh/tests/Effects.tsx) 是视觉示例，
  组合了径向/锥形渐变、四种内置动画、阴影和按钮颜色过渡。
- `system/xwin/libs/widget++/tests/style-smoke.cc` 在 guest 中运行，覆盖
  布局、hover/active/focus/disabled 状态、深色主题、渐变、网格/断点布局、
  选择器、过渡、动画与阴影；成功时打印 `WIDGET_STYLE_OK`。
- QEMU 特效测试（`system/xwin/apps/nsh/tests/effects_qemu.py`）把示例安装
  到一次性 guest 镜像，点击按钮并采样帧缓冲，检查移动、不透明度、颜色插值
  与阴影衰减。

构建 guest 用的样式冒烟测试：

```sh
make -C system/xwin/libs/widget++ ARCH=aarch64 HW=virt
make -C system/xwin/libs/widget++/tests ARCH=aarch64 HW=virt
# 在 guest 中运行生成的 style-smoke，期望输出：
# WIDGET_STYLE_OK
```

由于 Widget++ 为支持样式改变了对象布局，必须用同一套头文件和静态库重新
编译**所有**链接 Widget++ 的原生 C++ 应用。未设置样式的应用仍可走原有
绘制路径，但在升级库之后同样需要重编译。

---

## 36.5 教程一：用 NSH 开发五子棋应用

本教程讲解 [`system/xwin/apps/gomoku`](../../system/xwin/apps/gomoku/)：
绿色图标的五子棋应用，使用 TSX/TypeScript 编写并运行在 NSH 中。它完整
展示了：

- 无需打包器即可加载和组合 TSX；
- 用响应式 signals 与定时器管理游戏状态；
- 使用 `Canvas` 和 `drawRects` 进行自定义像素绘制；
- 在 `nsh-xwin` 下使用原生控件和 Widget++ Tailwind 类；
- 用 `windowSize()` 与显式绝对定位实现响应式布局；
- 宿主端单元测试与 QEMU 帧缓冲交互测试。

### 36.5.1 应用功能

在 Applications 中打开 **Gomoku**，或在 xterm 中运行
`/apps/gomoku/gomoku`。默认难度为中级，玩家执黑先行。点击棋盘交叉点落子。

- 15×15 自由规则：横、竖或斜向连续五子或更多即胜；无禁手。
- 低级从评分靠前的候选中随机选择；中级按攻防评分选点；高级还会预判对手
  应手和双重威胁。三档都会优先取胜和阻挡直接威胁。
- Hint 标记绿色推荐交叉点；红点标记最新一手；获胜棋子会高亮。
- Undo 退回到你上次落子之前，电脑思考时也可悔棋。选择 White 让电脑开局；
  对局中换色或点击 New game 需要 Restart 确认重开。

### 36.5.2 文件、启动路径与构建

| 文件 | 作用 |
|---|---|
| [`res/engine.ts`](../../system/xwin/apps/gomoku/res/engine.ts) | 纯规则与 AI：`winningLine()`、`evaluate()`、`chooseMove()` |
| [`res/Board.tsx`](../../system/xwin/apps/gomoku/res/Board.tsx) | 几何映射 `intersection()`、棋子/棋盘绘制与 `boardPaint()` |
| [`res/App.tsx`](../../system/xwin/apps/gomoku/res/App.tsx) | Signals、游戏动作、响应式布局、控件与 `mount()` |
| [`launcher.c`](../../system/xwin/apps/gomoku/launcher.c) | 保留应用标识并 exec NSH 的极小原生启动器 |
| [`Makefile`](../../system/xwin/apps/gomoku/Makefile) | 安装启动器并复制 TSX/TS/图标资源 |
| [`tests/engine.js`](../../system/xwin/apps/gomoku/tests/engine.js)、[`tests/game.js`](../../system/xwin/apps/gomoku/tests/game.js) | 宿主端逻辑与交互测试 |
| [`README.md`](../../system/xwin/apps/gomoku/README.md) | 用户操作与构建说明 |

启动器故意保持极简：

```c
#include <ewoksys/proc.h>
#include <stdio.h>

int main(void) {
    /* 为 Dock 和 xserverd 保留 Gomoku 标识。 */
    proc_exec_with_cmdline("/apps/nsh/nsh",
        "/apps/gomoku/gomoku /apps/gomoku/res/App.tsx");
    fprintf(stderr, "gomoku: cannot start Native Shell\n");
    return 1;
}
```

`proc_exec_with_cmdline` 用 `/apps/nsh/nsh` 替换当前进程映像，同时让桌面
看到的命令行保持为 Gomoku，因此 Dock 和 xserverd 仍把它识别为五子棋，而
不是通用的 NSH 实例。该应用依赖匹配版本的 `/apps/nsh`。

构建全部组件（AArch64 virt）：

```sh
rustup target add aarch64-unknown-none
git submodule update --init projects
git -C projects submodule update --init --recursive browser/libs/ewebview
make -C porting.qemu/kernel QEMU_MEM=1024
make -C porting.qemu/system x NSH=yes -j1
```

Gomoku 的 Makefile 安装：

```sh
# porting.qemu/system/build_aarch64/rootfs/apps/gomoku 下的概念布局
gomoku
res/App.tsx
res/Board.tsx
res/engine.ts
res/icon.png
```

在 guest 中用 `/apps/gomoku/gomoku` 启动（或从 Applications 打开）。更新时
只需要替换资源：复制新的 `res/*.tsx`/`res/*.ts`，关闭应用再打开即可。

### 36.5.3 第 1 步：在 `engine.ts` 中实现规则与 AI

模型是 225 个单元的一维数组（行优先）：`0` 为空，`1` 黑，`2` 白。这样
规则与 UI 完全解耦，也便于在 Node 或 guest 内测试。

```ts
// 自由规则五子棋。位置是行优先索引，0 空，1 黑，2 白。
const size = 15
const directions = [[1, 0], [0, 1], [1, 1], [-1, 1]]

export function winningLine(board: number[], index: number): number[] {
  const stone = board[index]
  if (!stone) return []
  for (const [dx, dy] of directions) {
    let x = index % size
    let y = Math.floor(index / size)
    const step = dy * size + dx
    while (inside(x - dx, y - dy) && board[y * size + x - step] === stone) {
      x -= dx
      y -= dy
    }
    const line = []
    while (inside(x, y) && board[y * size + x] === stone) {
      line.push(y * size + x)
      x += dx
      y += dy
    }
    if (line.length >= 5) return line
  }
  return []
}
```

`winningLine` 在四个方向上走到连续同色棋子的起点，返回整条长度至少为 5
的连线。返回所有单元而不是只返回最后五颗，是为了让 UI 能高亮长连（例如
六连）的全部棋子。

AI 使用经过每个空点的五格窗口评估。模块初始化时一次性索引所有五格窗口，
因此评估一个点只需访问经过它的窗口。同时包含两种颜色的窗口忽略不计；
否则累计：

- `attack`：`side` 己方棋子在该窗口中的分值；
- `defense`：对手棋子在该窗口中的分值；
- `forced`：己方已有 3 子且窗口只差一个空点时记录该点；若出现另一个不同
  的缺口，则 `forced === -2`，表示双重威胁。

权重刻意保持为小型整数，以提升速度：

```ts
const win = 1000000
const weights = [0, 2, 40, 1200, win]

function evaluate(board: number[], point: number, side: number) {
  let attack = 0
  let defense = 0
  let forced = -1
  const lines = windows[point]
  for (let j = 0; j < lines.length; j++) {
    const line = lines[j]
    let own = 0
    let other = 0
    let gap = -1
    for (let k = 0; k < 5; k++) {
      const p = line[k]
      if (board[p] === side) own++
      else if (board[p]) other++
      else if (p !== point) gap = p
    }
    if (!other) {
      attack += weights[own]
      // 两个不同的制胜点不可能同时被堵住。
      if (own === 3 && forced !== gap)
        forced = forced === -1 ? gap : -2
    }
    if (!own) defense += weights[other]
  }
  return { point, attack, defense, forced, score: attack + defense * 0.9 }
}
```

`chooseMove(board, side, level)` 随后执行简短的候选搜索：

1. 扫描所有空点。若有落点的攻击分达到 `win`，立即返回；若有落点能阻挡
   对手立即获胜，记为必堵点。
2. 有必堵点时先堵；若棋盘为空（或没有评分大于零的点），优先下天元
   （`112`）或第一个空点。
3. 按 `attack + 0.9 * defense` 对候选排序：
   - **低级（0）** 从最多前 8 个候选中随机选择；
   - **中级（1）** 选择评分最高的候选；
   - **高级（2）** 先检查是否存在强制双重威胁候选（`forced === -2`），有则
     直接选；否则尝试前 10 个候选，在临时副本上落子并评估对手的最佳应手；
     对手若形成双重威胁则罚 50000 分，最终得分为
     `move.score - counter`。
4. 返回最佳点（没有合法点时返回 `-1`）。

这不是完整的博弈树搜索，而是一个快速的战术评估器，并在高级档加入一层
应手检查。它足以让桌面五子棋保持响应，也能在 QuickJS 中流畅运行。因为
`engine.ts` 不导入 NSH，宿主测试可以直接用内置 Sucrase 编译器编译后在
Node 中运行。

### 36.5.4 第 2 步：把点击映射为格点并绘制棋盘

`Board.tsx` 包含全部几何与像素绘制。棋盘使用即时模式（immediate-mode）
回调绘制：

```ts
type Rect = (x: number, y: number, w: number, h: number, r: number, color: number) => void;
type Press = { x: number; y: number; width: number };
```

辅助函数 `intersection(event)` 把 Canvas 上的按压映射回棋盘索引：

```ts
const round = Math.round;
export function intersection(event?: Press) {
  if (!event) return -1;
  const pitch = event.width / 16;
  const col = round(event.x / pitch) - 1;
  const row = round(event.y / pitch) - 1;
  return col < 0 || col >= 15 || row < 0 || row >= 15 ? -1 : row * 15 + col;
}
```

棋盘有 15 条网格线，位置为 `(i + 1) * width / 16`（`i = 0..14`）。第一条和
最后一条线与 Canvas 边缘隔一个 pitch，因此按压会吸附到最近的交叉点，棋盘
外则返回 `-1`。QEMU 测试计算点击坐标时也使用同一映射。

`boardPaint(board, last, hint, win)` 返回传给 Canvas `drawRects` 的回调：

```tsx
<Canvas
  accessibilityLabel="Board"
  style={box(0, wide ? 0 : 60, size, size)}
  onPress={play}
  drawRects={boardPaint(board, last, hint(), line)}
/>
```

回调按顺序绘制：

1. 圆角木制外框/内框与木纹；
2. 15 条横竖网格线、较深的边界线和边缘刻度；
3. 索引 `[48, 56, 112, 168, 176]` 上的五个星位；
4. 提示落点的同心圆标记；
5. 每一颗棋子：向右下偏移的阴影、胜利高亮、由 `stone()` 绘制的多层明暗
   球面、最新一手/获胜棋子的中心点。

`stone()` 被导出，让 logo 和回合指示器也能在小型 Canvas 上复用同一绘制
逻辑。颜色是 ARGB 数值，例如黑色 `0xff101714`、白色 `0xffbda989`；
`disk()` 把半径钳制到至少 1 像素，并发出圆角等于半径的圆角矩形。

因为回调完全由当前 `board`、`last`、`hint` 与获胜连线数据驱动，应用不需要
额外维护位图。这些派生值变化时 Taffy/NSH 会重绘 Canvas，原生桥接层重放
该帧的 Canvas 绘制记录。

### 36.5.5 第 3 步：在 `App.tsx` 中组织 signals、动作与响应式 UI

应用挂载一个启用 Widget++ 渲染器的窗口：

```tsx
import { Button, Canvas, Text, View, mount, signal, windowSize } from "nsh";
import { Window, currentWindow } from "nsh/desktop";

mount(() => <Window id="main" renderer="nsh-xwin">{App}</Window>);
```

首次渲染时应用通过 `currentWindow?.()?.set({title: "Gomoku"})` 设置一次
标题（由模块级 `titled` 变量保护）。所有可变游戏状态放在 signals 中：

```tsx
const moves = signal<number[]>([]); // 历史；奇数手为黑，偶数手为白
const human = signal(1);            // 1 = 黑，2 = 白
const level = signal(1);            // 0 初级，1 中级，2 高级
const hint = signal(-1);
const pending = signal(0);          // 等待 Restart 确认的执子方
const timer = signal(0);            // 等待中的 AI 定时器 id
```

每次渲染从 `moves()` 推导棋盘：

```tsx
const history = moves();
const count = history.length;
const last = history[count - 1];
const board = empty();
history.forEach((i, n) => board[i] = 1 + n % 2);

const line = count ? winningLine(board, last) : [];
const over = line.length > 0 || count === 225;
const thinking = !over && count % 2 + 1 !== human();
const canUndo = count >= human();
```

只有渲染期间实际读取的 signal 才会触发失效。`moves` 数组采用整体替换而不是
原地修改，因此“陈旧回调”检查很简单：AI 回调同时捕获自己的定时器 id 和
安排它时的 moves 数组。

#### 调度 AI 应手

`reply(position, sequence)` 启动一个 360 ms 定时器，回调先检查定时器是否
仍然有效、历史是否未变：

```tsx
function reply(position: number[], sequence: number[]) {
  const id = setTimeout(() => {
    if (timer() !== id || moves() !== sequence) return;
    timer.set(0);
    const move = chooseMove(position, 3 - human(), level());
    if (move >= 0 && position[move] === 0) moves.set([...sequence, move]);
  }, 360);
  timer.set(id);
}
```

这可以避免 Restart、Undo 或换边之后，过期的 AI 落子仍然生效。`stop()` 会
清除定时器并重置 `hint`/`pending`。

#### 落子、悔棋、提示与重开

`play(event)` 是 Canvas 按压处理器：

```tsx
function play(e?: { x: number; y: number; width: number }) {
  const i = intersection(e);
  if (over || thinking || pending() || board[i] !== 0 || history !== moves()) return;
  hint.set(-1);
  const next = [...history, i], position = board.slice();
  position[i] = human();
  moves.set(next);
  if (next.length < 225 && !winningLine(position, i).length) reply(position, next);
}
```

它会拒绝棋盘外点击（`i === -1`）、已占用点、AI 回合、等待重开确认以及
陈旧渲染，并复制一份棋盘供 AI 快照使用；只有棋盘未满且该手未获胜时才调度
应手。

`undo()` 会删除一手或两手，使轮次回到玩家上次落子之前；即使 AI 正在思考
也可用：

```tsx
function undo() {
  if (!canUndo) return;
  stop();
  const n = history.length;
  moves.set(history.slice(0, n - ((n - 1) % 2 + 1 === human() ? 1 : 2)));
}
```

最后一手是玩家时（通常情况）删一手；如果 AI 已经应手则删两手。`stop()`
先取消待执行的 AI 定时器，所以思考期间 Undo 是安全的。

换边与重开使用一个很小的确认状态：

```tsx
function request(side: number) {
  if (!canUndo || over) restart(side);
  else pending.set(side);
}
function restart(side: number) {
  stop();
  const next: number[] = [];
  human.set(side);
  moves.set(next);
  if (side === 2) reply(empty(), next);
}
```

如果棋局刚开始或已经结束，换边会立即重开；否则把请求的执子方存入
`pending` 并显示 Cancel/Restart。玩家选择 White 时，`restart(2)` 会在空棋盘
上调度 AI 开局，定时器到时后落在天元。

#### 布局与样式

`windowSize()` 返回客户区尺寸；应用支持窄竖屏（480×640 设计）和宽桌面
（870×610 设计）两套布局，由 `wide = width > height * 1.1` 选择。统一缩放
因子把设计稿适配到当前窗口：

```tsx
const { width, height } = windowSize();
const wide = width > height * 1.1;
const s = Math.min(width / (wide ? 870 : 480), height / (wide ? 610 : 640));
const px = (v: number) => Math.round(v * s);
const box = (x: number, y: number, w: number, h: number) => ({
  position: "absolute", left: px(x), top: px(y), width: px(w), height: px(h)
});
```

这个游戏用显式绝对定位盒子来保证精确的像素几何，尤其适用于 Canvas。它仍
在合适的地方使用 Widget++ Tailwind 类：根节点用
`flex-1 items-center justify-center` 居中缩放后的设计，按钮用
`rounded-lg items-center justify-center` 与 `text-center font-bold`，logo
与状态面板 Canvas 使用 `rounded-lg`。类与显式 `style` 对象可以组合：两者
设置同一属性时显式 style 优先。

`button()` 辅助函数展示了无障碍标签、回调绑定与启用/禁用处理：

```tsx
function button(name: string, fn: () => void, x: number, y: number,
                w: number, h: number, bg: string, color: string, enabled = true) {
  return <Button class="rounded-lg items-center justify-center"
    accessibilityLabel={name} onPress={enabled ? fn : undefined}
    style={{ ...box(x, y, w, h), backgroundColor: enabled ? bg : "#e7e8df" }}>
    <Text class="text-center font-bold"
      style={{ fontSize: px(w < 75 ? 13 : 15), color: enabled ? color : "#98a299" }}>
      {name}
    </Text>
  </Button>;
}
```

`accessibilityLabel` 同时也是无头 TSX 测试框架中的控件名称，并为辅助技术
提供稳定标签。底部控件随状态改变：

- 普通模式：Undo、Hint/Hide hint、New game / Play again；
- 等待确认重开：Cancel、Restart；
- Hint 调用 `chooseMove(board, human(), 2)`（高级评估器）并切换显示；AI
  思考或游戏结束时禁用；
- 显示 `Move N` 计数；
- 宽布局下额外显示难度、执子方与帮助文字。

整个布局是单个根 View：棋盘阴影、棋盘 Canvas、面板上的 Canvas logo/标题/
状态条、难度与执子方分段选项组以及动作按钮。窄布局下，控件移到棋盘下方并
隐藏次要标签。整个 UI 都由 signals 重建，不需要手工调用 `setText` 或隐藏
控件。

### 36.5.6 测试 NSH 应用

#### 宿主端逻辑与交互测试

这些测试在开发机上用 Node 运行，并使用与 guest 相同的 Sucrase 编译器：

```sh
node system/xwin/apps/gomoku/tests/engine.js
node system/xwin/apps/gomoku/tests/game.js
```

覆盖内容：

- `engine.js`：四个方向的获胜连线、六连长连、边界拒绝、天元开局、立即取胜/
  阻挡、制造与防守双重威胁，以及中盘局面下高级与中级选择不同。
- `game.js`：用 `globalThis.compileTSX` 编译实际的 `Board.tsx`、`engine.ts`
  和 `App.tsx`，mock `nsh` 的 signals/定时器/控件，渲染应用并按真实 UI 的
  按压/定时器交互驱动：Hint 切换、棋盘外点击、已占用点、AI 思考时落子、
  思考时 Undo、Easy/Medium/Hard 难度选择、New game + Cancel、切换 White +
  Restart、AI 开局以及切回 Black。它还断言 UI 标签中没有中文字符（测试环境
  中 guest 字体回退能力有限）。

#### QEMU 端到端测试

[`porting.qemu/test_gomoku.py`](../../porting.qemu/test_gomoku.py) 启动一份
构建好的 rootfs 临时副本，改写 `etc/init.rd` 来启动应用，并通过 QMP 输入
驱动真实 guest：

```sh
python3 porting.qemu/test_gomoku.py --output /tmp/gomoku-test
```

测试步骤：

1. 检查 `/apps/nsh/nsh`、`/apps/gomoku/gomoku` 与 TSX 资源存在，把 rootfs
   复制到临时镜像；
2. 在 QEMU 中启动 guest，保存串口日志，等待
   `nsh: loaded /apps/gomoku/res/App.tsx`；
3. 在帧缓冲中按木头色 `#edc384` 找出棋盘，并根据检测到的边界计算格距；
4. 用 QMP 在计算出的交叉点点击，采样黑色棋子（`#2b3332`）、白色棋子
   （`#f7f5eb`）与提示标记（`#157864`）的颜色区域；
5. 验证 AI 应手、选择 Hard 并检查按钮选中色、连续三步玩家落子，再验证
   Undo、Hint、New game + Restart 确认；原生模式还会验证 White 开局以及
   最大化/宽布局；
6. 在输出目录保存 `before.png`/`reply.png`/`undo.png`/`missing-*.png`
   截图与 `serial.log`。

同一脚本加上 `--native` 测试独立的 Widget++ 五子棋，见下一节教程。它会把
NSH 和 TSX 版 Gomoku 从一次性镜像中移除后再启动，从而证明 `GomokuNative`
在运行时完全不依赖 NSH。

---

## 36.6 教程二：用 Widget++ 与 Tailwind CSS 开发原生五子棋

本教程讲解 [`system/xwin/apps/GomokuNative`](../../system/xwin/apps/GomokuNative/)：
金色图标的独立 C++ 应用。它直接作为静态 ELF 运行，不需要 QuickJS 或 NSH，
并使用 Widget++ 原生 Tailwind 风格工具类完成视觉设计。

### 36.6.1 运行形态与构建文件

| 文件 | 职责 |
|---|---|
| [`Game.h`](../../system/xwin/apps/GomokuNative/Game.h)、[`Game.cc`](../../system/xwin/apps/GomokuNative/Game.cc) | 规则、棋盘状态、AI、悔棋、提示、难度、重开确认 |
| [`main.cc`](../../system/xwin/apps/GomokuNative/main.cc) | 绘制、自定义控件、RootWidget 布局、事件处理、定时器、窗口初始化 |
| [`Makefile`](../../system/xwin/apps/GomokuNative/Makefile) | 构建 `GomokuNative` 并安装 `res/icon.png` |
| [`tests/game.cc`](../../system/xwin/apps/GomokuNative/tests/game.cc) | 宿主端规则与 AI 单元测试 |
| [`README.md`](../../system/xwin/apps/GomokuNative/README.md) | 用户操作、构建与测试命令 |

普通 X 应用构建即使不传 `NSH=yes` 也会构建 `GomokuNative`（apps Makefile
始终列出它）；`NSH=yes` 会额外构建 `nsh` 与 TSX 版 `gomoku`。原生应用运行
时只需要自身可执行文件与 `res/icon.png`。两个游戏可以同时安装，因为它们的
资源目录和启动入口不同。

构建与运行：

```sh
make -C porting.qemu/kernel QEMU_MEM=1024
make -C porting.qemu/system x -j1          # 仅原生应用
# 如果要同时包含 NSH 和 TSX 版 Gomoku：
make -C porting.qemu/system x NSH=yes -j1
```

在 guest 中从 Applications 启动 **GomokuNative**，或运行
`/apps/GomokuNative/GomokuNative`。启动时它会向标准输出/串口打印
`GOMOKU_NATIVE_READY`，供测试同步。

### 36.6.2 复用模型并保持原生语义

`Game.h` 是一个小而可测试的模型：

```cpp
class Game {
public:
    int board[225] = {};
    bool winning[225] = {};
    int count = 0, last = -1, hint = -1, level = 1;
    int human = 1, pending = 0, winner = 0;

    bool over() const { return winner != 0 || count == 225; }
    bool thinking() const { return !over() && count % 2 + 1 != human; }
    bool canUndo() const { return count >= human; }

    void play(int index);
    void reply();
    void undo();
    void toggleHint();
    void setLevel(int difficulty);
    void request(int side);
    void confirm();
    void cancel() { pending = 0; }
private:
    int history[225] = {};
    void place(int index);
    void restart(int side);
};
```

`Game.cc` 镜像了 TSX 引擎的规则与启发式：

- `markLine()` 在四个方向上行走，把长度至少为 5 的整条连线标记为获胜；一旦
  找到就返回 true。
- `evaluate()` 统计经过空点的每个五格窗口，使用相同的
  `{0, 2, 40, 1200, 1000000}` 权重和相同的 `forced` 双重威胁判定
  （`forkThreat = -2`）。
- `Move::score()` 使用定点数 `10 * attack + 9 * defense`，在热循环中避免
  浮点，等价于 TSX 的 `attack + 0.9 * defense`。
- `choose()` 用插入排序保持行优先的平局顺序：先返回立即获胜点，再阻挡立即
  失败点，然后实现 Easy（最多前 8 个中随机）、Medium（首选候选）和 Hard
  （先找双重威胁，再对前 10 个候选按对手最佳应手扣分）。
- `Game::play/reply/undo/toggleHint/setLevel/request/confirm` 实现与 TSX
  版相同的回合、悔棋、提示与确认规则。`undo()` 循环弹栈直到轮到玩家；
  `request()` 只在棋局进行中且未结束时要求确认。

这种刻意的双实现让原生应用保持自包含，同时使两套实现的玩法完全一致。如果
修改其中一个引擎，应同步修改另一个并运行两套测试。

### 36.6.3 自定义控件与原生 Tailwind 样式

原生应用有三类控件：

1. **`Badge : public Widget`** —— 小型圆角方块，绘制两颗棋子的 logo 或当前
   回合/胜者棋子；
2. **`Board : public Widget`** —— 可交互的木制棋盘与棋子；
3. **`Match : public RootWidget`** —— 持有 `Game`，组合标签、按钮、面板与
   自定义控件。

#### 用 `paintStyle` 给自定义控件上样式

`Badge` 展示了 Widget++ 的接入点：

```cpp
class Badge : public Widget {
    const Game& game;
    bool logo;
    void onRepaint(graph_t* g, XTheme* theme, const grect_t& a) override {
        if (logo) {
            paintStyle(g, theme, a); // rounded-lg bg-[#193f36]
            stone(g, a.x + rounded(.61*a.w), a.y + rounded(.39*a.h), .26*a.w, 2);
            stone(g, a.x + rounded(.38*a.w), a.y + rounded(.63*a.h), .27*a.w, 1);
        } else {
            stone(g, a.x + a.w/2, a.y + a.h/2, .45*a.w,
                  game.over() ? game.board[game.last] : 1 + game.count % 2);
        }
    }
public:
    Badge(const Game& game, bool logo) : game(game), logo(logo) {
        if (logo) setClass("rounded-lg bg-[#193f36]");
    }
};
```

`paintStyle()` 在给定矩形内绘制由控件类解析出的背景、边框、圆角、渐变或
阴影；随后运行自定义绘制代码，因此棋子位于带样式的背景之上。非 logo 的
Badge 没有设置类名，走原有路径，只绘制棋子。如果需要读取解析后的属性，
可调用 `computedStyle()`（未绑定样式时返回 `nullptr`）。

#### 自定义棋盘控件

`Board` 程序化绘制整个棋盘。与 `Badge` 不同，它不调用 `paintStyle()`，
因为其完整外观都是自定义的：

- 圆角外框 `#ab7043`、内表面 `#ffe1a4`、木纹层 `#edc384` 以及确定性纹理；
- 15 条网格线（边界 `#754b2b`，内部 `#946a40`）和边缘刻度；
- 与 TSX 棋盘相同索引的五个星位；
- 提示标记、棋子阴影、胜利高亮与最新一手圆点。

输入处理同样直接：

```cpp
bool onMouse(xevent_t*) override { return true; }
int hit(int x, int y) {
    auto p = getInsidePos(x, y);
    if (area.w < 32) return -1;
    int col = rounded(p.x * 16. / area.w) - 1;
    int row = rounded(p.y * 16. / area.w) - 1;
    return col >= 0 && col < 15 && row >= 0 && row < 15 ? row * 15 + col : -1;
}
```

`getInsidePos` 把窗口坐标转换为控件局部坐标；`area` 是 `Match::sync()` 设置
的当前控件矩形。`onMouse` 返回 `true` 以消费事件，避免 Widget++ 默认鼠标
行为干扰；`Match` 为棋盘和按钮统一绑定事件函数。

### 36.6.4 用 Tailwind 工具类组合原生 UI

`Match` 是一个 `RootWidget`，使用 Widget++ 的固定容器布局，自行实现响应式
摆放与棋盘缩放：

```cpp
class Match : public RootWidget {
    Game game;
    uint64_t due = 0;
    Board* board = new Board(game);
    Badge* logo = new Badge(game, true);
    Badge* turn = new Badge(game, false);
    Blank *shadow = new Blank, *banner = new Blank, *rule = new Blank,
          *levels = new Blank, *sides = new Blank;
    Label *title = new Label("Gomoku"), *status = new Label, *moves = new Label,
          *player = new Label, *difficulty = new Label("AI difficulty"),
          *color = new Label("Play as"), *help = new Label("Five in a row wins");
    enum Action { Easy, Medium, Hard, Black, White, Undo, Hint, NewGame,
                  Cancel, Restart, Actions };
    LabelButton* buttons[Actions];
    double scale = 1;
    int px(double n) const { return rounded(n * scale); }
    ...
};
```

构造函数用工具类设置根背景，并创建所有控件与带 ID 的按钮：

```cpp
Match() {
    setType(Container::FIXED);
    setClass("bg-[#faf8ef]");
    shadow->setClass("bg-[#d2bf9e] rounded-2xl");
    rule->setClass("bg-[#66847b]");
    levels->setClass("bg-[#e3e9df] rounded-lg");
    sides->setClass("bg-[#e3e9df] rounded-lg");
    auto event = [](Widget* w, xevent_t* e, void* context) {
        static_cast<Match*>(context)->click(w, e);
    };
    board->setEventFunc(event, this);
    Widget* widgets[] = { shadow, board, logo, title, banner, turn, status,
        moves, rule, player, difficulty, color, help, levels, sides };
    for (auto widget : widgets) add(widget);
    const char* names[] = { "Easy", "Medium", "Hard", "Black", "White",
                            "Undo", "Hint", "New game", "Cancel", "Restart" };
    for (int i = 0; i < Actions; i++) {
        buttons[i] = new LabelButton(names[i]);
        buttons[i]->setID(i);
        buttons[i]->setEventFunc(event, this);
        add(buttons[i]);
    }
}
```

#### `sync()`：响应式几何与动态工具类

每次状态改变和 resize 都会执行 `sync()`。它根据 `area.w > area.h * 1.1`
选择宽布局，按设计尺寸（宽 870×610、窄 480×640）计算统一缩放，并使用
`setArea()` 摆放控件。同一个函数也更新视觉类：

```cpp
banner->setClass(game.over() ? "rounded-lg bg-[#994324]"
                             : "rounded-lg bg-[#193f36]");
```

文本控件通过一个辅助函数，把动态像素字号拼接到类字符串：

```cpp
auto style = [&](Widget* widget, int size, const char* classes) {
    char buffer[256];
    snprintf(buffer, sizeof buffer, "text-[%dpx] %s", px(size), classes);
    widget->setClass(buffer);
};
auto label = [&](Label* item, int x, int y, int w, int size, const char* classes) {
    style(item, size, classes);
    box(item, x, y, w, size + 7);
};
```

任意值语法 `text-[Npx]` 让同一个标签在不同窗口缩放下保持合适字号。标签
使用的类包括：

```text
text-left text-[#193f36] font-bold
text-left text-[#faf8ef] font-bold
text-center text-[#ffe2a6]
text-left text-[#64756a] font-bold
```

按钮使用常规/激活/禁用状态词汇：

```cpp
auto button = [&](int i, double x, double y, double w, int h,
                  const char* classes, bool enabled = true) {
    auto b = buttons[i];
    box(b, x, y, w, h);
    enabled ? b->enable() : b->disable();
    char buf[192];
    snprintf(buf, sizeof buf, "rounded-lg text-center font-bold %s",
             enabled ? classes : "bg-[#e7e8df] text-[#98a299]");
    style(b, w < 75 ? 13 : 15, buf);
};
```

传入的工具类字符串示例：

- 次级柔和按钮：`bg-[#dceae1] text-[#193f36] hover:bg-[#cce4d6] active:bg-[#b2d8c3]`
- 主操作按钮：`bg-[#193f36] text-[#faf8ef] hover:bg-[#205b4f] active:bg-[#16755d]`
- 选中分段：`bg-[#16755d] text-[#faf8ef] active:bg-[#193f36]`
- 未选中分段：`bg-[#e3e9df] text-[#64756a] hover:bg-[#d2e1d7] active:bg-[#bdd7c7]`
- 确认重开的危险色按钮：`bg-[#a24b2a] text-[#faf8ef] active:bg-[#853718]`

`hover:` 与 `active:` 变体由 Widget++ 根据指针状态解析；`enable()`/`disable()`
切换 `Disabled` 状态位。按钮禁用时，`sync()` 还会换成灰色配色，使禁用状态
在自定义调色板下也足够明显。`RootWidget` 也支持通过 `setStyleTheme(true)`
切换深色样式；本游戏为了在默认桌面上保持稳定，使用显式浅色配色和任意颜色
值。如果应用希望颜色跟随主题，可以使用语义角色（`bg-surface`、
`text-primary`、`bg-accent`、`text-on-accent`、`border-line`），并在系统
主题变化时调用 `setStyleTheme()`。

选项组（`Easy/Medium/Hard` 与 `Black/White`）由一个小辅助函数布局，把组宽
均分为若干段，并根据选中状态调用 `button()` 传入对应类名。`sync()` 还会：

- 显示/隐藏仅宽布局使用的标签（`rule`、`player`、`difficulty`、`color`、
  `help`），并在 `game.pending` 时于普通按钮与 Cancel/Restart 之间切换；
- 根据游戏状态更新 `status`（`Restart?`、`You win!`、`AI wins`、`Draw`、
  `AI thinking`、`Hint shown` 或 `Your turn`）；
- 用 `Move N` 更新 `moves`，在 `!game.canUndo()` 时禁用 Undo；
- 调用 `update()` 请求重绘。

因为原生布局是手工驱动的，`setType(Container::FIXED)` 很重要：Widget++
会让该容器内的子控件保留显式 `setArea` 位置。Tailwind 类仍提供颜色、
圆角、排版、边框、状态变体以及渐变/过渡；如果应用让 Widget++ 排列子控件
而不是自行实现响应式棋盘布局，则应使用 flex/grid 类。

### 36.6.5 事件、定时器与窗口循环

`Match::click()` 同时处理棋盘按压与按钮动作：

```cpp
void click(Widget* widget, xevent_t* e) {
    if (e->type != XEVT_MOUSE || e->state != MOUSE_STATE_CLICK ||
        e->value.mouse.button != MOUSE_BUTTON_LEFT) return;
    if (widget == board) {
        game.play(board->hit(e->value.mouse.x, e->value.mouse.y));
    } else {
        int action = widget->getID();
        switch (action) {
            case Easy: case Medium: case Hard: game.setLevel(action); break;
            case Black: case White:
                if (game.human == action - Black + 1) game.cancel();
                else game.request(action - Black + 1);
                break;
            case Undo: game.undo(); break;
            case Hint: game.toggleHint(); break;
            case NewGame: game.request(game.human); break;
            case Cancel: game.cancel(); break;
            case Restart: game.confirm(); break;
        }
    }
    if (!game.thinking()) due = 0;
    else if (!due || (widget != board && widget->getID() == Restart))
        due = kernel_tic_ms(0) + 360;
    sync();
}
```

只接受左键点击；棋盘把窗口坐标映射为格子；按钮按 ID 分派。若正在等待
AI，则用 `kernel_tic_ms(0)` 设置 360 ms 后的截止时间；开始新的重开时可以
重置该截止时间。

窗口定时器按 `WidgetWin` 配置的频率调用 `onTimer()`：

```cpp
void onTimer(uint32_t, uint32_t) override {
    if (!due || kernel_tic_ms(0) < due) return;
    due = 0;
    if (game.thinking()) {
        game.reply();
        sync();
    }
}
```

`onResize()` 先调用 `RootWidget::onResize()` 以更新根控件的 `area`，再调用
`sync()` 重新布局响应式设计。

入口函数创建一个标准 `WidgetWin` 并运行 libx 事件循环：

```cpp
int main() {
    srand((unsigned)kernel_tic_ms(0));
    X x;
    WidgetWin win;
    grect_t d;
    if (!X::getDesktopSpace(d, 0)) return 1;
    int top = x_hidpi_size(32) - d.y;
    top = (top > 0 ? top : 0) + x_hidpi_size(40);
    int availW = d.w - 2 * x_hidpi_size(8), availH = d.h - top - 2 * x_hidpi_size(8);
    int w = availW < 480 ? availW : 480, h = availH < 640 ? availH : 640;
    if (w <= 0 || h <= 0) return 1;
    win.setRoot(new Match);
    if (!win.open(&x, -1, d.x + (d.w - w) / 2, d.y + top + (d.h - h) / 2,
                 w, h, "Gomoku Native", XWIN_STYLE_NORMAL, false)) return 1;
    win.setTimer(15);
    win.setVisible(true);
    puts("GOMOKU_NATIVE_READY");
    fflush(stdout);
    widgetXRun(&x, &win);
    return 0;
}
```

关键细节：

- 窗口在桌面顶部区域下方居中，并钳制到可用屏幕空间；初始尺寸为 480×640，
  桌面更小则相应缩小；
- `win.setTimer(15)` 驱动 AI 截止时间（`onTimer`），并为带样式控件提供
  重绘 tick。如果原生应用使用 `transition-colors` 或 `animate-*` 工具类，
  必须配置窗口定时器，过渡/动画才会推进；
- `GOMOKU_NATIVE_READY` 供 `test_gomoku.py --native` 判断 UI 已进入事件
  循环。

### 36.6.6 测试原生应用

#### 宿主端规则与 AI 测试

```sh
c++ -std=c++14 system/xwin/apps/GomokuNative/Game.cc \
    system/xwin/apps/GomokuNative/tests/game.cc -o /tmp/gomoku-rules
/tmp/gomoku-rules
# -> Native Gomoku tests passed
```

测试覆盖：

- 四个方向的五连、长连获胜、边界拒绝、平局检测与获胜后拒绝继续落子；
- Easy/Medium/Hard 的 AI 天元开局、立即取胜与立即阻挡，以及高级与中级
  选择不同的中盘局面；
- `Game` 动作：hint、非法索引、回合状态、AI 落子前后 undo、pending 换边、
  cancel/confirm 重开与重置行为。

#### QEMU 原生端到端测试

```sh
python3 porting.qemu/test_gomoku.py --native --output /tmp/gomoku-native
```

原生模式下，测试构建的一次性 rootfs 只包含：

- `apps/GomokuNative/GomokuNative`
- `apps/GomokuNative/res/icon.png`

它在启动前删除镜像中的 `apps/gomoku` 与 `apps/nsh`，因此如果原生应用意外
依赖 NSH，测试会失败。随后通过 `init.rd` 启动应用，等待
`GOMOKU_NATIVE_READY`，并用 QMP 帧缓冲采样与点击验证：

- 玩家落子与 AI 应手；
- 难度选择；
- Undo、Hint、New game + Restart 确认；
- 切换 White 后电脑开局；
- 最大化窗口后出现更大棋盘的宽布局；
- 最大化宽布局下再落一子，棋盘正确更新。

该测试在 AArch64 QEMU 上同时检验原生 Widget++ 事件循环、样式（含状态类和
动态类更新）、布局缩放、定时器驱动的 AI 以及 graph 绘制。

---

## 36.7 NSH TSX 与原生 Widget++ 如何选择

两个五子棋实现玩法相同、视觉语言一致，但面向不同的开发权衡：

| 关注点 | NSH TSX 版（`gomoku`） | 原生 Widget++ 版（`GomokuNative`） |
|---|---|---|
| 运行时 | QuickJS-ng VM + NSH 宿主 + 资源 | 静态 ELF + `libwidget++`/`libx`/libgraph；不需要 NSH |
| 源码类型 | 在 guest 中转换的 `.tsx`/`.ts` | 为 AArch64 编译的 C++ |
| 迭代 | 修改 TSX/TS 资源后重启应用，无需重新链接 | 重新编译、链接 |
| 布局 | Taffy 根据样式和显式绝对定位 `style` 盒子计算 | 在 `sync()` 中手工响应式几何；Widget++ FIXED 容器 |
| 样式 | 通过 `nsh-xwin` 使用 Widget++ Tailwind 类，外加显式样式 | 通过 `setClass` 和 `paintStyle` 使用 Widget++ Tailwind 类 |
| 自定义绘制 | `Canvas` + `drawRects` 回调 | `Widget::onRepaint` + `graph_*` 调用 |
| 状态/事件 | Signals、函数、定时器、受控控件 | `Widget` 事件回调、`RootWidget`、`WidgetWin` 定时器 |
| AI | `engine.ts` | 使用定点评分的 `Game.cc` |
| 测试 | Node VM 测试 + QEMU 帧缓冲测试 | 宿主 `Game.cc` 测试 + QEMU 帧缓冲测试 |
| 代码体积/部署 | 运行时和资源较大；UI 修改无需 C++ 重编 | 部署体积更小；编译后的二进制 |
| 适用场景 | 快速原型、丰富控件、声明式 UI、频繁变更的应用 | 小型、自包含的高性能工具与既有 Widget++ 应用 |

实践中的工作流可以是：先用 NSH 快速原型化 UI 和交互，待模型稳定后，如果
最终程序必须脱离运行时或需要更低开销，再把稳定模型或性能敏感界面移植到
原生 Widget++。共享的 Tailwind 工具类词汇让这一转换大部分是机械性的。

---

## 36.8 故障排查与设计说明

### NSH

- **构建时报找不到 `mario.o` 或 WebView 对象**：初始化嵌套子模块：
  `git -C projects submodule update --init --recursive browser/libs/ewebview`。
- **缺少 Rust 目标**：运行 `rustup target add aarch64-unknown-none`；
  `NSH=yes` 只在 `ARCH=aarch64` 下有效。
- **首次打开 Gallery 较慢**：懒加载模块在 guest 内编译，TCG 下需要预留
  时间。
- **TSX 修改没有生效**：资源在启动时读取；把所有匹配的 TSX/TS 文件复制到
  guest rootfs，并关闭/重新打开应用。不要混用旧 NSH 二进制与不同版本的
  资源。
- **应用里的类名没有效果**：确认最外层 `Window` 设置了
  `renderer="nsh-xwin"`。显式 `style` 会覆盖类属性；同时提供 `class` 与
  `className` 时 `class` 优先。
- **样式变更后必须重编原生应用**：升级 Widget++ 后，所有链接它的 C++ 应用
  都需要重编，因为 `Widget` 对象布局发生变化。未设置样式的控件仍走原有
  绘制路径，但同样需要重编。
- **动画或过渡不动**：原生控件需要窗口定时器（`WidgetWin::setTimer`）；
  TSX 应用在有活动动画/过渡时由运行时请求帧 tick。

### Widget++ Tailwind 工具类

- 用 `setClass(nullptr)` 让控件回到原有绘制方式。
- `setStyle(const StyleProgram&)` 和 `RootWidget::setStyleSheet()` 借用字符串
  或程序，绑定期间必须保持有效。
- 没有绑定样式时 `computedStyle()` 返回 `nullptr`，解引用前要检查。
- 运行时跳过未知类；可以用 `stylec` 在宿主构建期发现拼写错误或不支持的
  工具类。`stylec` 会拒绝空类列表、非法标识符和未知工具类。
- `text-[Npx]`、`bg-[#rrggbb]` 等任意值适合响应式/动态样式；运行时缓存让
  重复类字符串保持低开销。
- 原生变换作用于控件盒子，不会把整棵子树/字形纹理作为整体变换；命中测试
  使用布局矩形。不解析自定义关键帧与任意 CSS 文件；溢出或阴影变化可能
  触发整窗重绘。
- 选择器作用域有安全上限（最多合并 128 条规则、单个选择器 2048 字节）；
  在受限 guest 上保持样式表小巧。

### 游戏测试

- `test_gomoku.py` 会在帧缓冲中查找特定颜色（`#edc384` 木色、`#2b3332`
  黑棋、`#f7f5eb` 白棋、`#157864` 提示）。如果修改视觉配色，也要同步更新
  测试常量。
- QEMU 测试使用一次性镜像和 QMP，不需要宿主网络。检查失败时，查看
  `--output` 下的串口日志与 PNG 截图即可定位状态。
- 逻辑/AI 迭代先跑宿主测试；QEMU 测试较慢，但会真正走一遍 libx/xserverd/
  Widget++/QuickJS 栈。

---

## 36.9 小结

NSH 为 EwokOS 带来了可选的原生窗口 TSX 应用运行时：

- 原始 TSX 在 guest 内使用内置 Sucrase bundle 编译；
- QuickJS-ng 提供 VM，上游 NSH 提供响应式模型，Rust 提供 Taffy 布局、
  响应式版本图与 Naga WGSL 校验；
- Widget++ 把 TSX 控件映射到保留式原生控件，并作为通往 libx/xserverd、
  输入、字体与 graph 绘制的桥梁；
- 声音、视频、WebView、CPU 着色器、存储代际、loopback socket/WebSocket、
  桌面 surface、托盘、通知和快捷键等平台后端可用，同时带有明确限制；
- Widget++ 现在带有原生 Tailwind 风格样式系统，由 C++ 与 `nsh-xwin` TSX
  共享，支持工具类、状态变体、断点、选择器、渐变、阴影、动画与过渡；
- 两个五子棋应用展示了工作流的两端：完整的 TSX/Canvas/响应式应用加一个
  极小的原生启动器，以及使用 Tailwind 工具类样式的独立 C++ Widget++ 应用。

更多上游设计/API 细节见
[`system/xwin/apps/nsh/README.md`](../../system/xwin/apps/nsh/README.md)、
[`system/xwin/libs/widget++/README.md`](../../system/xwin/libs/widget++/README.md)
以及上文链接的源码文件。图形与库的背景知识见
[13 图形与窗口系统](13-graphics.zh.md)、
[18 常用库](18-libs.zh.md) 与
[19 扩展库](19-extra-libs.zh.md)。
