# P17　快捷键与触摸交互

## 目标与验收

在 [P14 工作区和布局](Wayland-P14.md)、[P15 常驻 Shell](Wayland-P15.md) 与 [P16 主题](Wayland-P16.md) 上提供键盘和触屏两套操作路径。核心场景取自 [Omarchy 架构分析](Wayland-Omarchy.md) 第 1 节。

1. 打开终端，再次激活时不重复启动。
2. 打开编辑器，确认两个窗口并排显示。
3. 调整分隔比例，显式新建第二个终端。
4. 切换工作区再返回，检查应用数量、焦点与布局。
5. 验证 Shell 异常恢复、锁屏和显示待机，检查普通手势不会穿透锁屏或在唤醒时误触应用。

## 启用方式

从 Wayland 分支根目录运行。外置 ewebview SDK 可通过 `EWEBVIEW_DIR` 指定。

```sh
make -j8 -C porting.qemu/system wayland-sd ARCH=aarch64 NSH=yes P12=yes P15=yes P17=yes
make -C porting.qemu/system wayland-verify ARCH=aarch64
```

发布工具校验 `/etc/wayland-p17` 为仅包含 `1` 和换行符的普通文件，并要求启用 P15 常驻桌面。省略 `P17=yes` 可构建沿用 P16 交互方式的对照镜像。以下测试均使用私有 QEMU 磁盘。

## 模式与交互

| 模式 | 快捷键 | 行为 |
|---|---|---|
| 混合 | Ctrl + Alt + H | 首次使用默认智能平铺，支持浮动，保留 44 dp 顶栏和常驻 Dock |
| 桌面 | Ctrl + Alt + D | 自动平铺，36 dp 顶栏，自动隐藏 Dock，Ctrl + Alt + B 切换平铺标题栏 |
| 平板 | Ctrl + Alt + T | 52 dp 标题栏和更大的 Dock，优先单窗或双栏，空间不足时分组 |

模式和桌面标题栏偏好写入当前用户的 `~/.ewwayd-mode-v1`。首次启用时优先读取 P14 工作区设置。主动切换模式会把各工作区调整为相应布局。已有固定应用偏好继续生效，新用户的 Dock 默认固定终端。

桌面模式下 Dock 浮在窗口上方，默认在 2.8 秒后收起。隐藏标题栏只影响桌面模式的平铺窗口。切换到平板模式会恢复触摸所需的标题栏。双窗从标题栏拖向左右边缘时，预览使用分隔比例和两窗的最小宽度。松手确认后重排窗口。浮动工具窗及更大的窗口组继续采用常规贴靠。

## 快捷键与单击入口

按 Alt + F1 或点左上角问号打开操作面板。上下方向键、Tab 和 Shift + Tab 移动选择，左右方向键或 Page Up、Page Down 翻页，Enter 执行，Esc 关闭。也可直接点操作行和底部翻页按钮。例如无法使用多指手势时，可从面板切换工作区、打开总览或调整分隔线。

| 操作 | 默认按键 | 配置名 |
|---|---|---|
| 打开或激活终端、编辑器 | Alt + Enter，Alt + E | `terminal`、`editor` |
| 明确新建终端 | Alt + Shift + Enter | `new-terminal` |
| 减小、增大主分区比例 | Alt + -，Alt + = | `shrink`、`grow` |
| 上一个、下一个工作区 | Alt + Page Up，Alt + Page Down | `prev`、`next` |
| 智能平铺、切换浮动 | Alt + I，Alt + T | `smart`、`float` |
| 切换、关闭窗口 | Alt + Tab，Alt + F4 | `cycle`、`close` |
| 启动器、总览、显示桌面 | Alt + Space，Alt + O，Alt + D | `launcher`、`overview`、`show-desktop` |
| 显示 Dock、通知、控制中心 | Alt + B，Alt + N，Alt + C | `dock`、`notices`、`control` |
| 切换软键盘、重载配置、帮助 | Ctrl + Alt + K，Ctrl + Alt + R，Alt + F1 | `keyboard`、`reload`、`help` |

### 用户覆盖

在 `~/.config/ewdesktop/keyboard.json` 中保存平面 JSON。只写需要修改的项目。模式相关配置名为 `hybrid`、`desktop`、`tablet`、`titles`。

```json
{"terminal":"Alt+U","editor":"Super+E","show-desktop":"None"}
```

键名区分大小写。至少使用 Alt 或 Super，可叠加 Ctrl 与 Shift。使用 `None` 取消该项按键绑定，面板仍可执行操作。文件最大 2048 字节。整份配置解析完再检查冲突，因此两项可互换快捷键。重复配置、保留键、无效组合或冲突会拒绝整份配置。启动时使用默认映射，运行时保留上次有效映射。

可用主键包括大写字母 A–Z、`Enter`、`Space`、`Tab`、`Minus`、`Equal`、`PageUp`、`PageDown`、`F1`、`F4` 和 `F12`。锁屏、待机、输入法及部分现有窗口导航组合保留。按键映射和帮助菜单共用 [动作表](../system/xwin/apps/ewwayd/shortcuts.h)。命令行只接受预定义动作名。

```sh
ewctl keys
ewctl action reload
ewctl action help
ewctl action new-terminal
```

## 触摸操作

| 手势 | 结果 | 单击或键盘替代 |
|---|---|---|
| 三指左滑、右滑 | 下一个、上一个工作区 | 点工作区编号，或在帮助面板切换 |
| 三指上滑、下滑 | 总览、显示桌面 | 帮助面板，或 Alt + O、Alt + D |
| 从底部向上滑 | 显示桌面模式下隐藏的 Dock | Alt + B，或将指针移到底边 4 dp 内 |
| 顶部左半区、右半区向下滑 | 通知、控制中心 | 帮助面板，或 Alt + N、Alt + C |
| 长按窗口标题栏 | 最小化、最大化或恢复、浮动或平铺、关闭 | 标题栏按钮、窗口菜单及快捷键 |
| 长按 Dock 应用图标 | 打开或聚焦、固定或取消固定，终端另可新建窗口 | 启动器和帮助面板 |
| 将标题栏拖向屏幕边缘 | 预览贴靠区域，松手确认。两窗可并排时按落点重新排序 | 窗口布局操作 |
| 拖动平铺分隔线 | 调整比例 | 帮助面板的分隔线操作或 Alt + -、Alt + = |

长按阈值 550 ms。三指须在 320 ms 内加入，各自初始移动不超过 16 dp，1250 ms 内同方向滑动至少 48 dp。边缘手势起点在顶部或底部 16 dp 内，900 ms 内向内滑动至少 48 dp。主轴位移须超过另一轴的两倍。

系统接管时向原先接收触摸的应用发送取消事件，吞掉后续抬手，避免触发点击。已进入长按或明显双指移动的应用序列保留给应用处理。锁屏期间禁止普通桌面手势，唤醒屏幕的接触不应激活下方按钮。

## QEMU 复测

发布镜像与触摸注入版本分开构建。在具备写时复制能力的 macOS 文件系统上，可在仓库根目录执行下列命令。先用上面的发布步骤生成镜像和 SDK。

```sh
qa=$(mktemp -d)
for suite in p17_keys p17_modes p17_ime p15_scale p15_recovery p16 p16_settings
do
    python3 -B "porting.qemu/test_wayland_$suite.py" --hvf --output "$qa/$suite" || exit 1
done
cp -cR system "$qa/system"
make -j6 -C "$qa/system/xwin/apps/ewwayd" ARCH=aarch64 HW=virt EW_P5_TRACE=yes EW_P7_INJECT=yes all
python3 -B porting.qemu/test_wayland_p17_touch.py --hvf \
    --inject "$qa/system/build_aarch64/virt/rootfs/apps/ewwayd/ewwayd" --output "$qa/touch"
cc -std=c11 -Wall -Wextra -Werror system/xwin/apps/ewwayd/tests/p17-keys.c -o "$qa/keys"
"$qa/keys"
```

触摸测试在私有副本中设置一次性测试密码并从桌面启动时开始回放触摸帧。普通发布版不包含注入入口。键盘测试使用私有磁盘上的自定义快捷键文件，分别验证有效覆盖和冲突配置。QEMU 使用 HVF，触摸回放经过合成器帧解析和手势分发，不覆盖真机总线、触摸控制器和固件。

## 2026-12-24 验收结果

AArch64 QEMU / HVF，`release-cdqjn_kb` 通过发布校验。触摸回放使用同一版源码构建的独立测试合成器。未连接真机。

| 验收项 | 结果 |
|---|---|
| 仅键盘 | 自定义键、配置冲突回退与重载通过。帮助面板启动终端，打开编辑器并调整到 55%，新建终端后切换工作区再返回，关闭的是先前聚焦的右下终端 |
| 仅触摸 | Dock 启动、菜单启动编辑器、软键盘拼音输入、拖动至 55.7%、长按新建终端、工作区往返及分隔比例保留通过 |
| 手势仲裁 | 应用长按、双指滚动与缩放，系统接管取消、三指四向、上下边缘、标题栏及 Dock 操作菜单通过 |
| 模式 | 平板双栏与标签、桌面标题栏开关、Dock 自动收起与唤回、重启恢复、双窗边缘预览与松手交换通过 |
| 缩放 | 2560×1600 的 100%、150%、200% 和 1280×900、1200×900 的 200% 通过。窄屏分别验证帮助和启动器 |
| 隔离及回归 | 触摸唤醒、锁屏手势拦截、解锁、命令行、常驻进程重建和回退、P16 主题和设置通过。另用关闭新版选择项的临时副本回归 P7 输入与剪贴板 |

快速连点测试保留了间隔 95 ms 的第二次点击。当新的 Dock 布局尚未提交时，过期坐标会被忽略。并行测试中曾有一次只记录到首次激活。测试还在标题栏菜单关闭后再次点按，独立确认稳定画面能正常激活。最终回放三次激活均有记录，显式新建前只有一个终端窗口，新建后共两个。
