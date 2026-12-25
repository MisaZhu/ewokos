# Desktop 2 的默认终端 Foot

在 Wayland Desktop 2 按 **Alt+Enter** 或从启动器打开“终端”。
窗口标题为 Foot，桌面仍使用 `org.ewokos.terminal` 标识，已有固定项和快捷键继续生效。
在已登录的 Wayland 会话中也可以运行 `/bin/foot`。需要新窗口时可运行
`ewctl new-window terminal`。默认命令解释器为 `/bin/shell`，支持
[Shell 工具](shell-tools.zh.md)，包括 `ff` 和 Ctrl+R。

需要分屏或在关闭终端后保留会话时，参阅 [tmux 使用指南](tmux.zh.md)。
图形 Shell 默认使用 [Starship 彩色提示符](starship.zh.md)，可自定义配色和模块。

| 操作 | 按键 |
| --- | --- |
| 新建、关闭标签 | Ctrl+Shift+T、Ctrl+Shift+W |
| 切换标签 | Ctrl+Tab、Ctrl+Shift+Tab |
| 复制、粘贴 | Ctrl+Shift+C、Ctrl+Shift+V |
| 回滚 | PageUp、PageDown，也可按住 Shift |
| 放大、缩小、还原 | Ctrl+=、Ctrl+-、Ctrl+0 |

每个窗口有 4 个 PTY 槽位，回滚缓冲区保留 256 行。
输入支持中文输入法和宽字符。功能键、方向键和数字键盘按程序模式发送转义序列。
带修饰键的桌面全局快捷键仍有优先权。

## 配置

在用户主目录创建 `.config/foot/foot.ini`，然后重新打开终端。
示例使用蓝黑背景和 16 像素字号。

```ini
[main]
font=monospace:size=16

[colors]
foreground=ffffff
background=182532
```

当前读取最多 16 KiB 的普通文件。支持 `[colors]` 或 `[colors-dark]` 的六位 RGB
前景色和背景色，`font` 只读取 12–26 像素的整数字号，字体由系统提供。
未配置时使用白色文字、`242424` 背景和 16 像素字号。

## 构建与兼容

使用 [Desktop 2 构建流程](37-wayland.zh.md#378-构建-desktop-2-镜像)，启用
`NSH=yes WAYLAND=yes`，在发布镜像时启用 P11、P12、P15、P17。
镜像包含独立的 `/bin/foot` 和 `/apps/foot/LICENSE`。
旧镜像缺少 Foot 时仍可运行原来的 `/apps/nsh/wlnsh --p11 terminal`。
如果 Foot 进程在显示窗口前失败，下一次打开会重试旧后端。
XWin 的 xterm 和板级维护启动路径保持原样。

[上游 foot](https://codeberg.org/dnkl/foot) 的 VT 状态机、UTF-8 解码、部分
CSI/SGR 和按键映射移植到 EwokOS，使用本地的 NSH、Widget++、Wayland 和 PTY。
只支持无参数启动和帮助选项。未移植 foot server、完整配置、图形协议和终端查询回复。
源码版本、MIT 授权和具体范围见 [移植记录](../../system/xwin/apps/foot/VT-PORT.md)。

## 验收

在仓库根目录运行。QEMU 用例使用临时磁盘，覆盖应用启动、像素、按键字节、
退出和缺少 Foot 时的回退。需要已编译的内核、Wayland 发布树和 AArch64 SDK。

```sh
sh system/xwin/apps/foot/tests/run-vt.sh
sh system/xwin/apps/foot/tests/keys.sh
python3 -B porting.qemu/test_wayland_foot.py --output /tmp/foot-check
python3 -B porting.qemu/test_wayland_p26.py --output /tmp/foot-grid
python3 -B porting.qemu/test_wayland_p26_shell.py --output /tmp/foot-shell
```
