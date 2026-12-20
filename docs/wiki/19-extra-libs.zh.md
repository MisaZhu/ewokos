# 19 EwokOS 扩展库（projects）

> 语言: [English](19-extra-libs.md) | **中文**
>
> 本章目标：盘点核心系统之外的"扩展"子模块——`projects`（更多应用）——里
> 都带了哪些库：SDL2、HTML 引擎、3D、多媒体框架……
> 这是"ewokos 系列"的第四篇，接续 [18](18-libs.zh.md) 的核心库。

过去还有第二个扩展子模块 `sw.extra`，现已被**移除**：有用的部分并入了主树
（curses 进了 `system/gui/libs/`，SDL2/浏览器/git 进了 `projects/`），
其余（旧版计算器/日历移植、doom、mario_vm）被舍弃——计算器与日历后来以
持续维护的原生应用形式回归到 `projects/apps/`。剩下的 `projects` 是
**独立的 git 子模块**，不属于核心 `system/` 构建链，按需启用，
里面 vendored 了一批"重量级"第三方库，供进阶应用（浏览器、视频播放器、3D、模拟器）使用。

## 19.1 扩展子模块

| 子模块 | 目录 | 定位 | 默认是否构建 |
|--------|------|------|--------------|
| **ewokos.projects** | [projects/](../../projects/) | 更多应用：浏览器、视频、屏保、软 3D、GPU API 栈，以及一堆模拟器与游戏 | `projects/Makefile` 的 `DIRS` 列出哪些就建哪些（由 `make projs` 驱动） |

它遵循 [16](16-libs-overview.zh.md) 章讲的"手动源码级依赖管理"：
第三方库以源码 vendored 进目录，用定制 Makefile 针对 EwokOS SDK 交叉编译成静态 `.a`，
再链接进各自的应用。它们**编译时依赖核心系统已装好的 SDK**
（`system/build_<arch>/<hw>/{include,lib}`），所以必须先构建完 `system/` 才能构建扩展。

> 与核心库的关键区别：核心库（`system/*/libs`）随 `make` 全量构建、进 rootfs；
> 扩展库是"选装件"，只有你要跑对应应用时才需要编。

## 19.2 sw.extra 的库去哪了

`sw.extra` 移除时，它的库被重新安置：

| 旧位置 | 新位置 | 现状 |
|---|---|---|
| `sw.extra/libs/curses` | [system/gui/libs/curses/](../../system/gui/libs/curses/) | 成为**核心** gui 库，随系统一起构建 |
| `sw.extra` 的 SDL2 家族 | [projects/sdl2/](../../projects/sdl2/) | 随 `projects` 阶段构建 |
| `sw.extra` 的浏览器（ewebrowser） | [projects/browser/](../../projects/browser/) | 随 `projects` 阶段构建 |
| `sw.extra` 的 git | [projects/git/](../../projects/git/) | 随 `projects` 阶段构建 |
| `sw.extra/bin/vim` | [system/gui/bin/vim/](../../system/gui/bin/vim/) | 重写为自包含的小型 vim（不再依赖 curses） |

### curses——文本终端 UI（现为核心库）

[system/gui/libs/curses/](../../system/gui/libs/curses/) 是 NetBSD curses 的移植，
让你能在终端里画"字符界面"（菜单、面板、彩色文本）。它由两个静态库组成：

| 库 | 用途 |
|----|------|
| **libcurses** | 屏幕绘制：窗口、光标、属性、按键输入 |
| **libterminfo** | 终端能力处理：解析 terminfo 数据库、`tparm`/`tputs` 输出转义序列；并提供 termcap 兼容层（`tgetent`/`tgetstr`/`tgoto` 等） |

它现在位于 `system/gui/libs`，随常规系统构建一起编译并装进 SDK，
不再需要单独的扩展构建步骤。

### SDL2 家族——跨平台多媒体层

[projects/sdl2/](../../projects/sdl2/) 来自"Raspberry Pi Baremetal"移植，
是一整套 SDL2 及其官方扩展库，现已随 `projects` 阶段一起构建：

| 库 | 链接名 | 用途 |
|----|--------|------|
| **SDL2** | `-lSDL2` | Simple DirectMedia Layer：统一的窗口/输入/音频/定时/线程抽象，游戏与多媒体程序的地基 |
| **SDL2_image** | `-lSDL2_image` | 图像加载：BMP/GIF/JPG/PNG/TGA/TIF/WEBP |
| **SDL2_mixer** | `-lSDL2_mixer` | 音频混音：多通道播放，支持 MP3/OGG/AIFF/VOC 等 |
| **SDL2_ttf** | `-lSDL2_ttf` | TrueType 字体渲染（基于 FreeType） |
| **SDL2_gfx** | `-lSDL2_gfx` | 图形图元（画线/圆/多边形）、rotozoom 缩放旋转、帧率控制 |

> SDL2 在 EwokOS 上把"窗口/输入/音频"映射到系统的 xwin、键鼠驱动与音频服务上，
> 让原本为 Linux/Windows 写的 SDL 程序得以移植运行。库与头文件安装到系统 SDK
> （`system/build_$(ARCH)/$(HW)/{lib,include/SDL2}`）。

## 19.3 projects 的库

`projects`（[projects/](../../projects/)）里每个应用往往自带一个 `libs/`，
放它专属的第三方库。这些库**不在核心构建链里**，跟着各自应用一起编。

> 注意：`projects/Makefile` 的 `DIRS` 列出了默认构建的全部项目
> （sdl2、minivmac、macemu、nesemu、opengl、opencl、vulkan、imgui、3dapps、games、
> apps、ereader、video、camera、browser、git、lighttpd、bash、nx11、re3、
> Python、PyTorch、vLLM）。只构建或清理其中几个，
> 可在机器的 `system/` 目录用 `make projs <目录> ...` / `make clean projs <目录> ...`（见 19.5）。

### browser——网页浏览

[projects/browser/libs/](../../projects/browser/libs/)：

| 库 | 用途 |
|----|------|
| **litehtml** | 轻量 HTML/CSS 渲染引擎：解析并排版网页，输出可绘制的文档树 |
| **gumbo** | Google 的 HTML5 解析器（随 litehtml 一起，负责把 HTML 文本解析成树） |
| **widget++** | 浏览器项目本地的控件变体（配合 litehtml 做网页视图） |

对应应用：[projects/browser/apps/xBrowser](../../projects/browser/apps/)。

### opengl——软件 3D 渲染

[projects/opengl/libs/](../../projects/opengl/libs/)：

| 库 | 用途 |
|----|------|
| **portablegl** | 用纯 C 实现的 OpenGL 3.x 核心轮廓"软渲染器"——没有 GPU 也能跑 3D |
| **imgui** | Dear ImGui：即时模式 GUI，常用于 3D 程序的调试面板/工具界面 |
| **glcommon** | 配合 portablegl 的通用 GL 辅助（数学、mesh、纹理加载等） |

对应应用（[projects/3dapps/opengl/](../../projects/3dapps/opengl/)）：`3ddemo`、`gears`、`matrix`、
`Fireworks`、`imgui_demo` 等经典 3D 演示。

### video——视频播放

[projects/video/libs/](../../projects/video/libs/)：

| 库 | 用途 |
|----|------|
| **ffmpeg** | 业界标准多媒体框架：解封装、解码音视频（`lib/` 是完整 ffmpeg 源码 + EwokOS 定制构建 `ewok.mk`） |
| **widget++** | 视频项目本地的控件变体：在核心 `widget++`（见 [18](18-libs.zh.md).3）之上补充两个"重量级"控件——**WidgetWebview**（网页视图，嵌入浏览器内核渲染网页）与 **WidgetVideo**（视频播放） |

对应应用：[projects/video/apps/VideoPlayer](../../projects/video/apps/)、
库自带的 [bin/mp4player.c](../../projects/video/libs/ffmpeg/bin/)。

### 桌面应用、模拟器与游戏（无独立 libs）

[projects/apps/](../../projects/apps/) 收纳了从 `system/xwin/apps/`
迁出的桌面应用：`calculator` 计算器、`calendar` 日历、`clock` 时钟，
以及音频播放器 `SndPlayer`（链接 SDK 里的 minimp3/vorbis/ogg）。

`projects` 里的 **macemu / nesemu / minivmac**（模拟器）与
**games**（`cards` 纸牌、`mine` 扫雷）同样**不自带 `libs/` 目录**：它们直接链接核心库
（`EWOK_LIBC` / `EWOK_LIB_GRAPH` / `EWOK_LIB_X`），个别需要多媒体能力的
再额外链 `projects/sdl2` 的 SDL2 家族。
它们的源码本身就是“移植 + 适配 EwokOS”的范例，适合进阶阅读。

### lighttpd——Web 服务器与 Web 控制台

[projects/lighttpd/](../../projects/lighttpd/) 是上游 lighttpd 1.4.85 的静态移植
（`upstream/` 保持零本地改动）。TLS 由原生 `mod_wolfssl` 模块对接树内 wolfSSL
（`system/network/libs/wolfssl`）提供，全程无 OpenSSL。移植层（`port/ewokos/`）
提供 `config.h`、静态模块注册，以及 `sysinfo`/`top`/`svcinfo` 的 ELF CGI
封装（页面由它们的 `-j` JSON 输出模式供数）。自带 `www/` 根目录是一个小型
Web 控制台：实时系统仪表盘、进程 top、服务列表和浏览器内终端。

### PyTorch——KUDA 上的 torch 兼容推理

[projects/PyTorch/](../../projects/PyTorch/) 是一个推理优先的 PyTorch 兼容
`torch` 子集：`libtorch.a` C 核心、静态 `_torch` CPython builtin 与纯 Python
`torch`/`torch.nn` 包，算子在 CPython 3.12 移植上经 KUDA（[28](28-kuda.zh.md)）
dispatch。项目重大节点 —— 计算层上的第一个框架级 API；见
[29 KUDA 上的 PyTorch](29-pytorch.zh.md)。

## 19.4 扩展库速查表

| 我想…… | 用这个库 | 在哪 |
|--------|----------|------|
| 做全屏文本/字符 UI（菜单、面板） | curses（libcurses + libterminfo） | `system/gui/libs/curses`（核心） |
| 用 SDL 写游戏/多媒体（跨平台） | SDL2 + image/mixer/ttf/gfx | `projects/sdl2` |
| 在窗口里嵌网页/视频控件 | widget++（WidgetWebview/WidgetVideo） | `projects/video/libs/widget++` |
| 渲染 HTML/CSS 网页 | litehtml + gumbo | `projects/browser/libs` |
| 无 GPU 跑 3D（软件 OpenGL） | portablegl + glcommon | `projects/opengl/libs` |
| 给 3D 程序加调试 UI | imgui（Dear ImGui） | `projects/opengl/libs` |
| 解码/播放音视频 | ffmpeg | `projects/video/libs` |
| 通过 HTTP(S) 提供网页/实时 Web 控制台 | lighttpd + wolfSSL | `projects/lighttpd` |

## 19.5 怎么用扩展库

扩展库不进核心 rootfs，用法是"针对 SDK 交叉编译 + 链接进你的应用"：

1. **先构建核心系统**，确保 SDK（`system/build_<arch>/<hw>/{include,lib}`）已就绪；
2. **进入对应库/应用目录 `make`**：扩展库的 Makefile 会 `include` 平台的 `make.rule`，
   用 `-isystem $(SDK_DIR)/include` 找核心头、`-L $(SDK_DIR)/lib` 找核心库；
3. **链接时把扩展库的 `.a` 加进去**，例如 SDL 程序在 `EWOK_LIB_GRAPH`/`EWOK_LIB_X`
   之外再链 `-lSDL2 -lSDL2_image -lSDL2_mixer ...`。

> `projects` 由机器 `system/` 构建目录里的 `make projs` 驱动：构建
> `projects/Makefile` 的 `DIRS`
> 列出的全部目录，把应用装进 rootfs 并刷新 `build_<arch>/`。构建和清理都可以
> 跟上项目名，只作用于指定的子集：
>
> ```bash
> make projs                 # 构建全部 projects
> make projs vulkan opengl   # 只构建 vulkan 和 opengl
> make clean projs           # 只清理 projects/，保留系统构建产物
> make clean projs vulkan    # 只清理指定的项目
> ```
>
> 指定构建仍遵循 `projects/Makefile` 的依赖顺序（如 `vulkan: opengl`），
> 项目链接的已暂存库会先做一遍增量检查。务必在机器的 `system/` 目录执行
> `make projs`，而不是直接在 `projects/` 里：机器的 `make.inc` 会导出
> GPU 后端所依赖的能力开关（ARCH/HW、`PGL_G3D` 等）。

## 19.6 本章小结

- 原来的 **sw.extra** 子模块已移除：`curses`（文本 UI）成为核心 gui 库，
  `SDL2` 家族（SDL2/image/mixer/ttf/gfx 多媒体）、浏览器与 git 进了 `projects`，
  vim 则重写为 `system/gui/bin` 里的小型独立编辑器；
- **projects**（ewokos.projects 子模块）：库随应用走——browser 用 `litehtml`+`gumbo`，
  opengl 用 `portablegl`+`imgui`+`glcommon`，video 用 `ffmpeg`
  与 `widget++` 扩展控件（WidgetWebview/WidgetVideo）；模拟器与游戏则直接链接核心库；
- 扩展库是**选装件**：不进核心构建链，针对已装好的 SDK 交叉编译，按需链接；
- 至此"ewokos 系列"覆盖了从 libc、核心库到扩展库的完整库版图。

想动手？挑一个扩展应用（比如 `opengl` 的 `gears`）读它的 Makefile 和源码，
看它是怎么把 portablegl 接到 EwokOS 的 graph/xwin 上的——这是理解"库如何落地"的最好例子。
