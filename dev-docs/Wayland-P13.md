# Wayland P13 统一桌面服务

P13 在 [P12](Wayland-P12.md) 基础上统一应用目录、启动管理、配置读取、动作调用和状态订阅。设计背景见 [Omarchy 分析与路线图](Wayland-Omarchy.md)。本阶段由 ewwayd 承载桌面服务，复用现有连接和窗口树，没有增加常驻进程。NSH Desktop 仍按需打开。常驻 Shell 和全局命令面板留在 P15。

## 使用

- 原生 Applications、Dock、最近应用、NSH Desktop 和命令行都可以激活应用。连续点启动中的图标共享同一次启动，已有窗口会被恢复并聚焦。
- 在 Desktop 选择 Manage 后点一个应用，或长按应用块。底栏提供 Pin、Unpin 和 Done。选择终端还可以点 New window。原生应用菜单的 Terminal 行也提供 New。
- 终端运行两个窗口时，面板显示 Running × 2。普通激活仍聚焦现有窗口。其他应用暂不提供显式多开。
- 原生 Dock 显示固定或正在运行的应用。面板底栏合并最近使用与 Dock，并去重、分页。取消固定仍在运行的应用后，它会保留到最后一个窗口关闭。

在当前会话的终端执行以下命令。应用参数支持短名和完整 ID。

```sh
ewctl list
ewctl watch
ewctl launch counter
ewctl focus org.ewokos.counter
ewctl pin terminal
ewctl launch terminal
ewctl new-window terminal
ewctl unpin terminal
```

`watch` 持续输出。其他命令退出码 0 表示成功，1 表示服务未响应、不可用或拒绝，2 表示命令或应用名称错误。启动返回 accepted 只表示请求已受理。用 `list` 或 `watch` 检查 starting、running、windows、focused，确认窗口实际映射。focus 不隐式启动应用。

## 实现与边界

| 模块 | 行为 |
|---|---|
| [应用目录](../system/xwin/apps/ewwayd/app-registry.h) | 16 个应用和 Desktop 使用同一份条目。生成 ID、名称、徽标、图标、默认位置、窗口策略和初始尺寸。TSX 只接收展示数据与允许的动作 |
| [桌面服务](../system/xwin/apps/ewwayd/shell.c) | 校验可用应用和操作，维护启动预留、最近使用、固定项、面板生命周期。从窗口栈导出焦点、工作区、窗口数量与 Dock |
| [协议](../system/xwin/apps/ewwayd/desktop-api.h)与[发布端](../system/xwin/apps/ewwayd/desktop.c) | ew_text_v1 私有扩展，按版本发布完整快照，合并中间变化。状态使用 1 起始的应用 ID，位图和窗口数量数组下标为 ID 减一。最多 4 条订阅连接，含面板 |
| [客户端](../system/xwin/apps/ewwayd/desktop-client.h)与[命令行](../system/xwin/apps/ewwayd/ewctl.c) | 单次调用有超时，断开后重新订阅。无法确定送达结果时不自动重放操作，尤其是新建窗口 |
| [NSH 桥接](../system/xwin/apps/nsh/p11_desktop.c)与[桌面面板](../system/xwin/apps/nsh/res/p11/desktop.tsx) | 窗口事件循环开始后建立独立订阅，非阻塞读取。断开后清除旧状态，按 0.5～8 秒退避重连。管理动作以服务端确认的状态为准 |
| [偏好](../system/xwin/apps/ewwayd/prefs.h) | 沿用 EW2 的固定项与明暗主题，兼容 EW1。最近使用仅保留在内存。显示偏好沿用 DP1，快照反映会话实际值 |

应用目录顺序关系到已有偏好和协议。新增条目时需要一起检查位图、Desktop 的编号、EW2 的 16 位固定项、菜单分组和快照大小。当前接口供配套构建的 ewwayd、wlnsh、ewctl 使用。

### 启动与恢复

- 先核对已有窗口、启动记录和外部进程。慢启动超过 15 秒给出提示，仍存活的进程保留预留。取消时撤销注册，不凭旧 PID 杀进程。失败退出后允许重试。
- 正常点击标题栏关闭 Desktop 会停止监督。意外断开后最多自动重试两次，分别等待 300 和 600 毫秒。已有焦点时恢复的面板保持最小化。30 秒内第三次失败即在本会话移除 Desktop 入口，保留原生菜单和现有应用。
- 如需下次会话仅使用原生 Shell，以当前用户在主目录创建 `.ewwayd-native-shell`，内容严格为数字 1 和一个换行。移走该文件后重开会话恢复 Desktop。开关不影响已迁移的 NSH 应用或系统启动配置。
- 锁屏或显示待机期间，桌面快照清零，拒绝上述操作并暂停面板恢复。设置访问还要求当前焦点和指定窗口身份。Desktop 使用一次性启动标记、PID、进程 UUID、命令与原连接关联。当前平台缺少可靠的内核对端凭据，应用关联不能作为特权认证。公共接口只接受固定动作，不接受命令行、文件路径或任意程序名。
- 可恢复的范围是面板退出或订阅断连。合成器本身退出、进程仍存活但停止响应、断电后的应用内容恢复均不在此范围。

## 构建与验收

沿用 P12 的 SDK 和 AArch64 工具链。P13 随本版本构建，默认测试配置启用 P12 和 NSH。外置 ewebview SDK 可在 make 命令行传入 EWEBVIEW_DIR。

```sh
make -j8 -C porting.qemu/system wayland-sd ARCH=aarch64 NSH=yes P12=yes
make -C porting.qemu/system wayland-verify ARCH=aarch64
python3 -B porting.qemu/system/test_wayland_publish.py
node system/xwin/apps/nsh/tests/p13-desktop.js
cc -std=c11 -Wall -Wextra -Werror system/xwin/apps/ewwayd/tests/p13-prefs.c -o /tmp/p13-prefs
/tmp/p13-prefs
python3 -B porting.qemu/test_wayland_p13.py --hvf --output /tmp/p13-service
python3 -B porting.qemu/test_wayland_p13_panel.py --hvf --output /tmp/p13-panel
```

[服务测试](../porting.qemu/test_wayland_p13.py)只在临时根目录替换 wlsession，使用[访客探针](../system/xwin/apps/ewwayd/tests/p13-guest.c)检查命令输出、非法操作、订阅限额及重连。并发激活计数器后点 +1，三次终止测试面板，比较计数器像素、焦点和窗口数。切换工作区并显式打开两个终端，再锁屏检查脱敏和拒绝请求。[面板测试](../porting.qemu/test_wayland_p13_panel.py)在发布镜像快照上点按真实控件，检查固定、取消固定、窗口数刷新和最近应用激活。

Gaokun3 使用独立试用目录 `/home/misa/wlp13/`，包含 ewwayd、ewctl、wlnsh、wl_status 和 res/p11 下 15 个 TSX 文件。沿用已有字体、壁纸、NSH 公共资源和原生程序。板端 ewctl 使用该目录中的可执行文件。测试程序和触摸注入开关不进入设备包。部署前仍需检查实际剩余空间。

## 本轮结果

- 发布器的 5 项测试、镜像清单和文件系统检查通过。宿主回归覆盖非连续应用 ID、过期操作拒绝、EW1 导入、EW2 保存、原生模式标记和 Gaokun3 多终端诊断。
- QEMU virt / HVF，2560×1440。两个 P13 脚本都通过。订阅上限和拒绝路径正常。两次面板恢复后计数器像素与焦点保持，第三次回退。主动关窗没有触发重启。两个终端映射后从最近应用激活未产生第三个窗口。
- P12 回归包含三档缩放、应用入口、计算器结果、输入、触摸回放、窗口控制、设置跨会话保存和局部绘制。另在临时盘验证关闭 P11 选择和便笺资源缺失两种回退。原生应用配置通过 P8 登录和锁屏回归。
- 调试发现无终端的会话可能让应用套接字复用空闲的标准输入输出描述符。启动器现先用 /dev/null 补齐空位，保留已有重定向。面板将订阅延后至事件循环开始。旧的即时订阅路径也在隔离镜像上复测通过。
- 8gen3 设备增量包已交叉编译，19 个文件的 SHA-256 清单校验通过。尚未向 Gaokun3 推送，未验证板端冷启动、长时间运行和实际触感。
- P8 锁屏脚本等待原生便笺的 APP_READY notes。误用 NSH 便笺时它会在 P11_READY key=notes 后超时。使用关闭 P11、P12 选择的临时盘重跑通过。P13 默认配置下的锁屏快照和操作拒绝由独立服务测试验证。
