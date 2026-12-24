# P15　常驻 NSH Shell

P15 在 [P13 桌面服务](Wayland-P13.md) 与 [P14 窗口布局](Wayland-P14.md) 上增加常驻桌面组件。应用仍使用各自的 Wayland 连接。桌面进程不拥有应用窗口，也不负责解锁。

## 启用与回退

在 AArch64 QEMU 工具链、NSH 和 ewebview SDK 可用的环境中，从仓库根执行。外置 SDK 可在 make 命令行传入 `EWEBVIEW_DIR`。

```sh
make -j8 -C porting.qemu/system wayland-sd ARCH=aarch64 NSH=yes P12=yes P15=yes
make -C porting.qemu/system wayland-verify ARCH=aarch64
```

新镜像使用 `/etc/wayland-p15` 选择常驻界面。省略 `P15=yes` 可构建沿用原生桌面的对照镜像。两种构建均使用原有的 wlsession，保留用户身份切换与启动权限设置。

## 进程与数据流

1. ewwayd 在桌面会话内启动受控子进程。普通 Wayland 客户端没有注册桌面绘制角色的入口。
2. 合成器收集应用、工作区、窗口、系统服务和当前交互状态。NSH 按状态生成组件布局。预览引用窗口编号，应用像素由合成器绘制。
3. 合成器检查返回内容并完成绘制、命中和动作派发。应用启动沿用 P13 的单实例激活及显式新建窗口策略。工作区操作复用 P14。搜索文本不作为命令行执行。
4. 锁屏、显示待机和常驻进程异常的处理留在合成器内。应用进程及其 Wayland 连接无需重启。

### 常驻通道

`wlnsh --resident` 运行随程序编译的 `res/resident.tsx`。它复用 NSH 的 JSX 元素构造函数，独立 QuickJS 上下文只提供桌面目录与绘制输出接口。普通 NSH 应用继续走原有渲染路径。这里没有开放第三方脚本或插件加载接口。

子进程通过 `ipc_lend_mut` 借出专用缓冲区。ewwayd 用内核提供的发送方 PID 和进程 UUID 核对直接子进程，并检查消息类型、操作码、长度与权限。每次最多一个在途快照，子进程按版本号返回最多 384 条指令。合成器校验模块归属和坐标，复制有效结果，并对过时结果停止派发输入。

桌面无状态变化时子进程阻塞等待，每 1.5 秒进行一次存活检查。连接限时 10 秒，发出快照后的响应限时 4 秒。连续失败时前两次分别延迟 250 和 500 毫秒再启动，第三次回退原生桌面。稳定运行 60 秒后清除失败计数。锁屏或待机暂停常驻进程，普通桌面动作不可用。

## 操作和模块管理

| 操作 | 入口 |
|---|---|
| 应用和命令搜索 | 左上角 Applications、窄屏左上角图标、Alt + Space 或 Alt + P |
| 输入搜索词 | 物理键盘或面板内 ABC 字母键盘。Ctrl + Space 切换拼音，空格提交检索词 |
| 选择及翻页 | 上下箭头、Tab、Shift + Tab，Page Up、Page Down 翻页，Enter 执行，Esc 关闭 |
| 总览和切换 | 顶栏 Overview、Alt + O、应用缩略图或工作区预览 |
| 控制中心和通知 | 点击顶栏状态区域，或按 Alt + C、Alt + N |
| 关闭当前应用窗口 | 标题栏关闭按钮或 Alt + F4 |

可检索 `term`、`new terminal`、`wifi`、`font`、`left`、`笔记` 等。先激活目标窗口再执行窗口操作。显示与字体设置沿用 P12 的生效时机。音量和亮度按系统服务报告的能力展示。

模块名为 `bar`、`dock`、`spaces`、`launcher`、`overview`、`control`、`notices`、`osd`。控制命令仅影响本次会话。关闭常驻模块后，相应位置由原生界面接管。原生应用菜单只提供基础启动功能。共享区域仍由合成器统一管理，工作区布局菜单沿用 P14。

```sh
ewctl modules
ewctl module dock off
ewctl module dock on
ewctl module all off
ewctl module all on
```

`requested` 为请求启用的模块位图，`active` 为已提交有效界面的模块位图，全部启用时均为 255。连续故障后可用 `ewctl module all on` 手动恢复。用户级 `~/.ewwayd-native-shell` 强制原生设置仍优先。

## 验收方法

```sh
node system/xwin/apps/nsh/tests/p15-resident.js
python3 -B porting.qemu/system/test_wayland_publish.py
python3 -B porting.qemu/test_wayland_p15.py --hvf --output /tmp/p15-ui
python3 -B porting.qemu/test_wayland_p15.py --hvf --mixed --output /tmp/p15-mixed
python3 -B porting.qemu/test_wayland_p15_scale.py --hvf --output /tmp/p15-scale
python3 -B porting.qemu/test_wayland_p15_recovery.py --hvf --output /tmp/p15-recovery
python3 -B porting.qemu/test_wayland_p15_recovery.py --hvf --stall --output /tmp/p15-stall
```

触摸回放使用单独的测试构建。以下示例适用于支持写时复制的 macOS 文件系统。测试脚本只替换临时根目录中的合成器。

```sh
qa=$(mktemp -d)
cp -cR system "$qa/system"
make -j6 -C "$qa/system/xwin/apps/ewwayd" ARCH=aarch64 HW=virt EW_P5_TRACE=yes EW_P7_INJECT=yes all
server="$qa/system/build_aarch64/virt/rootfs/apps/ewwayd/ewwayd"
python3 -B porting.qemu/test_wayland_p15.py --hvf --inject "$server" --output "$qa/touch"
```

## 本轮结果

2026-12-24，AArch64 QEMU / HVF，P15 镜像 `release-a26cmtc4` 通过发布校验。故障注入、登录测试与触摸回放使用临时副本。未在 Gaokun3 上运行。

| 验收项 | 结果 |
|---|---|
| 布局与绘制 | 主机端检查 440 个状态快照，覆盖 256 种模块组合。单帧峰值 268 条指令，上限 384 条 |
| 搜索与操作 | 键盘、指针、触摸回放通过启动、切换、关闭。拼音检索笔记、网络和字体入口、贴靠与 OSD 消退均通过 |
| 缩放 | 2560×1600 的 100%、150%、200% 及 1280×900 的 200% 均通过面板输入、启动和 Dock 单实例检查 |
| 模块与恢复 | 八项逐一开关及整体开关通过。连续崩溃两次重建、第三次原生接管，手动恢复成功。连续三次首帧超时也可回到原生菜单 |
| 会话隔离 | 拒绝非指定进程获取快照。锁屏时桌面快捷键无效，解锁、待机唤醒后仅一个常驻进程，计数器数值保留且仍可操作 |
| 空闲观察 | 3.8 秒内常驻组件未提交新帧。此结果只描述该时间段的提交计数，无法推断真机功耗 |
| 兼容性 | P12 标题栏、最小化和总览恢复及 P14 工作区持久化通过。关闭 P15 的对照镜像另通过 P12、P13 和 P14 回归 |
| 混合模式 | 原生顶栏配 NSH 启动器、NSH 顶栏配原生菜单均通过。两种情况下 `ewctl launch desktop` 均复用当前入口，未启动额外面板。紧凑模式工作区回归通过 |
