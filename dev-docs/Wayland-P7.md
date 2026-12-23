# Wayland P7 触摸、文本与显示缩放

基线为 [P6 窗口管理](Wayland-P6.md) 真机记录 `2468b1314`。本阶段覆盖[路线图](Wayland-architecture-roadmap.md)中的原生会话输入和坐标转换。下述测试使用 AArch64 QEMU 和主机程序，Gaokun3 实机仍待验收。

## 操作与预期

- 打开便笺，或点入 NSH 的 Input。点顶栏 Keyboard 或按 Ctrl+Alt+K 展开和收起软键盘。Shift 对下一个字母生效，é 和 🙂 可直接输入，Del 退格，Hide 收起键盘。
- 按 Ctrl+Space、点顶栏 ABC / Pinyin 或点软键盘的「中英」切换拼音。输入 zhong 后点「中」或按空格。数字 1–6 选本页候选，减号和等号翻页，Enter 提交拼音原文，Esc 放弃组合。候选使用现有单字表和内置短语，预编辑显示在桌面候选面板。
- 输入 `Aé中🙂`，全选复制后逐次退格，依次得到 `Aé中`、`Aé`、`A` 和空串。粘贴恢复原值。删除以 Unicode 码点为单位，组合音标和连缀表情可能含多个码点。
- 便笺对 🙂 绘制专用字形，其余补充平面字符用码点标签显示。NSH 的 16 位字体路径用 `[U+1F642]` 等标签显示补充平面字符。原始值、回调和剪贴板保留 UTF-8，密码框禁止复制。终端保持原按键处理。
- 在支持手势的 NSH 组件上，单指短触触发点击，静止约 550 ms 触发长按，双指平移滚动，双指改变间距缩放。滚动与缩放需要对应组件允许，缩放要求 Scroll 的 maximumZoomScale 大于 1。取消、多指和已识别的长按均不再补发点击。

## 客户端与合成器

1. [输入分发](../system/xwin/apps/ewwayd/input.c)保留物理键及修饰键。启用文本的编辑器通过 EwokOS 扩展 `ew_input_v1` 收到 UTF-8 提交、预编辑、粘贴和退格或回车动作。物理可打印键仍可通知按键回调，编辑器仅从提交事件插入字符。当前使用美式键盘布局。
2. [libewwl](../system/xwin/libs/ewwl/include/ewwl.h) 在每次切换编辑框时调用 `ewwl_set_input(window, token)`，使用新的非零代号，退出编辑时传 0。合成器按焦点、surface 和代号检查请求，客户端接收及应用编辑前再核对。切换窗口清空组合，旧回复无法覆盖新输入框。剪贴板上限为 2047 字节。旧接口仍可用，跨编辑框保护依赖新接口。
3. 首次轮询前调用 `ewwl_enable_touch`。原生 seat 提供 `wl_touch`，EwokOS 扩展 `ew_gesture_v1` 传递长按、双指中心位移和相对缩放。位移用 24.8 定点数，缩放值 256 表示不变。单个座席最多跟踪 10 个触点，完整帧校验后按首个目标表面派送。残帧、非法转换、设备取消或目标失效会取消序列。
4. [触摸分发](../system/xwin/apps/ewwayd/touch.c)对仅支持指针的应用推迟到单指释放再模拟按下与释放，因此拖动只在结束时交付应用。标题栏和尺寸手柄支持实时拖动。软键在抬手时还会检查最初的编辑焦点和代号。

## 显示配置

原生会话启动时读取 `/etc/display.json` 的整数 `wayland_scale`。支持 100、150、200，未设置或不支持时使用 100。保留原有分辨率、rotate 和其他字段。所有输出共用一个比例，坐标和窗口尺寸以逻辑像素表示，客户端仍按逻辑分辨率绘制，合成器按最近邻放大。带小数的缩放比例会产生不等宽的物理像素列。

[坐标转换](../system/xwin/apps/ewwayd/scale.h)用 `floor(物理位置 × 100 / 比例)` 命中，用向上取整映射逻辑脏区的两个边界，按输出原点固定采样。displayd 负责最终旋转。Gaokun3 面板绑定第一个输出。默认沿用已有触摸校准方向，改变屏幕方向且保留旧校准时，在 `/etc/x/xtouch-himax.json` 用 `calibrated_rotate` 指明校准时的 rotate 编号。当前验证的是启动时选择方向和比例。

## 复测

按 [P5 构建说明](Wayland-P5.md) 准备工具链、virt 内核、SDK 和 NSH 依赖。以下命令从仓库根目录执行，TCG 环境去掉 --hvf。测试用临时根目录，发布镜像不需要触摸回放入口。

```sh
D=system/xwin/apps/ewwayd
L=system/xwin/libs/ewwl
S="$PWD/system/build_aarch64/virt"
make -C porting.qemu/system wayland-sd ARCH=aarch64 NSH=yes -j8
make -C porting.qemu/system wayland-verify ARCH=aarch64
python3 -B porting.qemu/test_wayland_p7.py --scale 100 --hvf --output /tmp/p7-100
python3 -B porting.qemu/test_wayland_p7.py --scale 150 --hvf --output /tmp/p7-150
python3 -B porting.qemu/test_wayland_p7.py --scale 200 --rotation 1 --hvf --output /tmp/p7-200
python3 -B "$D/tests/test_p7_text.py" --sdk "$S" --hvf --output /tmp/p7-text
python3 -B porting.qemu/test_wayland_input.py --notes --hvf --output /tmp/p7-notes
cc -std=c99 -Wall -Wextra -Werror "$D/tests/test_touch_scale.c" -o /tmp/p7-scale
/tmp/p7-scale
```

回放测试单独构建带 `EW_P7_INJECT=yes` 的合成器。在临时根目录中读取 `/etc/wayland-touch.bin`，将面板事件送入与驱动共用的帧解析和分发路径。回放不覆盖真实总线、触摸控制器和固件。

```sh
R=$(mktemp -d)
cp -R porting.qemu/system/build_aarch64_wayland/. "$R/"
make -C "$L" ARCH=aarch64 HW=virt probes -j8
make -C "$D" ARCH=aarch64 ARCH_VER=v8 HW=virt BSP_LFLAGS='-lbsp -larch_virt' EW_P5_TRACE=yes EW_P7_INJECT=yes -j8
cp "$S/rootfs/apps/ewwayd/ewwayd" "$R/apps/ewwayd/"
make -C "$D" ARCH=aarch64 ARCH_VER=v8 HW=virt BSP_LFLAGS='-lbsp -larch_virt' -j8
python3 -B "$D/tests/test_p7_display.py" --root "$R" --hvf --output /tmp/p7-display
python3 -B porting.qemu/test_wayland_input.py --root "$R" --touch --hvf --output /tmp/p7-touch
python3 -B porting.qemu/test_wayland_input.py --root "$R" --touch --probe "$L/aarch64/input_test" --hvf --output /tmp/p7-ids
```

## 本轮结果

| 检查 | 结果 |
|---|---|
| 发布镜像 | AArch64 NSH 镜像通过文件系统与清单校验。原盘启动后连续四轮启动、重复点击去重、关闭通过 |
| 文本与焦点 | Shift+A 的一次按下、释放与一次文本提交通过。拼音预编辑、选词、软键动作和过期代号拒绝通过。同一连接连续发出两代编辑框的粘贴请求，应用仅收到第二代的目标值 |
| 跨应用 | NSH 两个受控编辑框和便笺间复制粘贴，检查笑脸像素、原始字符串、单码点删除和回填。100% 2560×1440、150% 1707×960、200% 旋转 90° 720×1280 均通过便笺画面对照 |
| 触点与手势 | 触点 1、2、4、8 正常释放，6 收到取消。长按一次、双指滚动和缩放通过，未产生额外鼠标按键。指针兼容应用单指点击有效，取消和多指不补点击 |
| 输出与回归 | 双逻辑输出边缘命中通过。320×428 的局部更新在 150% 和 200% 分别刷新 308160 和 547840 个物理像素。七应用、辅助窗口、工作区、窗口还原、上游客户端弹窗及剪贴板通过 |
| Gaokun3 用户态 | 8gen3 原生版及 legacy 编译通过。QEMU 使用独立路径运行七应用及会话探针，验证启动、取消、配额、超时回收和恢复。正式版未包含触摸回放入口 |

Gaokun3 支持独立目录 `/home/misa/wlp7`，保留 wlp4–wlp6 识别。四个文件为 `ewwayd`、`wlnsh`、`palette` 和 `wl_status`。对应 [QEMU 模拟部署](../system/xwin/apps/ewwayd/tests/test_p4.py)使用 `--p7`，追踪版加 `--session`。真机复测时需核对 `p7=1`、唯一合成器、触摸和旋转校准、键盘、双指操作以及启动配置保持不变。当前未推送、未重启设备或会话。
