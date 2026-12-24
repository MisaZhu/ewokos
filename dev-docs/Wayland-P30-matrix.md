# P30 显示验收与 QEMU 体验

## 本地体验

在 Desktop 2.0 集成树中，准备 AArch64 virt 内核和启用 NSH、P12、P15、P17 的 Wayland 发布镜像。Apple Silicon 可执行以下命令。

```sh
python3 porting.qemu/run_wayland_desktop.py --hvf
```

在 QEMU 窗口左上角点 Ewok 图标，输入 `notes` 后回车打开便笺。在正文中点击、输入文字并查看底栏的保存状态。再次点图标搜索 `files` 可体验平铺与切换窗口。按 Alt + 空格打开搜索，Esc 返回，Alt + F1 查看快捷键。在 Mac 上通常用 Option 作为 Alt。退出 QEMU 时会丢弃这个临时桌面的一切改动，勿在其中保存重要文件。

启动入口使用当前发布内核与镜像，可分别用 `--kernel` 和 `--image` 指定。每次启动使用独立写时复制层和临时串口日志，关闭网卡和监视器，不连接已有虚拟机。没有 HVF 时省略 `--hvf`，改由 TCG 模拟。以下命令不打开图形窗口，检测独立会话、桌面装饰、常驻 Shell 和首帧标记后自动退出。此项只验证启动链路。

```sh
python3 porting.qemu/run_wayland_desktop.py --hvf --headless --timeout 40
```

## 显示和交互验收

保证 `qemu-system-aarch64` 和 e2fsprogs 的 `debugfs` 位于 PATH。在独立临时目录中运行。

```sh
out="$(mktemp -d)"
python3 porting.qemu/test_wayland_p30_matrix.py --hvf --timeout 40 --output "$out"
python3 porting.qemu/test_wayland_p16_fallback.py --hvf --timeout 40 --output "$out/fallback"
```

| 物理 ramfb 像素 | 缩放 | 逻辑尺寸 dp |
| --- | --- | --- |
| 1280 × 720 | 100% | 1280 × 720 |
| 1920 × 1080 | 150% | 1280 × 720 |
| 2560 × 1440 | 200% | 1280 × 720 |
| 2560 × 1600 | 200% | 1280 × 800 |
| 1080 × 1920 | 150% | 720 × 1280 |

可用 `--mode 1080x1920` 等参数单测一组。每组分别使用英文和中文环境，在磁盘副本设置 display.json、DPI 和 NSH_LANG。通过串口确认显示输出、缩放和窗口提交，再检查 QMP 输出的 PPM 实际像素尺寸。竖屏为原生竖向 framebuffer，rotate 为 0，不覆盖传感器转屏或运行时横竖切换。

脚本移动 QEMU 绝对指针点击顶栏、关闭启动器、点击 Dock、聚焦正文并输入字符。核对便笺落盘、窗口范围、单实例与两种语言的标题和底栏差异。每组输出 desktop.png、launcher.png、saved.png 与 serial.log。像素检查只能验证区域有内容且发生变化，文字含义与字形完整度需对照截图。实际手指触控及手势需另行测试。

P16 后备验证在单独的根目录副本移除两个 NSH 入口，再验证原生便笺复制粘贴和计算器点击结果。在 P17 镜像使用当前 Dock 和平铺提交后的坐标，旧版 P15 仍使用初始悬浮窗口坐标。
