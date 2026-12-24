# P22 无窗口原生控件

## 架构

旧版 `WidgetWin` 继承 `XWin`。它负责系统窗口、窗口消息和重绘调度。原有
`RootWidget` 本身允许没有 `WidgetWin`，NSH 的 `WidgetTree` 早已持有这样的根。
本次沿用这棵树处理布局后的命中、裁剪、滚动和焦点，不创建嵌套窗口或第二套输入法。
已有的 Widget++ 控件和风格绘制仍链接兼容库。普通 XWin 应用及其窗口 API 保持兼容。

[NativeSurface.h](../system/xwin/libs/widget++/include/Widget/NativeSurface.h)
只依赖标准整型，不引入 XWin、Wayland 或 JS。这里放置了可复用的编辑操作、文本换行、
视口滚动、惯性、虚拟列表及脏矩形合并。无窗口调用方提供字符宽度、行范围回调和目标矩形。
每个桌面应用仍由自己的 Wayland 连接分配缓冲区。QuickJS 绑定在
[native-surface.inc](../system/xwin/apps/nsh/native-surface.inc) 中，借用字符串只在同步调用内有效。

- 编辑模型按 UTF-8 读取标量，返回与 TSX 字符串一一对应的 UTF-16 边界。退格、删除、
  左右移动和选区替换不会切断代理对。选中部分可独立复制。暂无组合字素级移动。
- NSH 应用继续持有受控文本。按文档、字体和宽度缓存行范围，保留前导空格、空行和 Tab。
  编辑区只生成可见行的绘制记录。焦点和输入法沿用现有窗口内代次，失焦清理选区，
  旧代次的异步回复由 Wayland 客户端拒绝。
- 原生滚动按物理像素计算，单次惯性步长受限。焦点变化、滚轮、新触摸、按键和视图切换
  均可停止惯性。QEMU 的 virtio moused 保留旧 XWin 的垂直滚轮方向，独立桌面在
  `HW=virt` 的输入适配层转换方向，Gaokun3 的 HID 及触摸路径不变。
- 虚拟列表只构造视口范围及前后各六行，空白占位维持总高度。当前 Files 的目录读取上限
  为 4096 项，仍保留翻页按钮。行高由应用指定，适用于固定高度列表。
- 局部刷新以变化的控件矩形为单位。最多保留 16 个互不重叠的区域，超出时按最小附加面积合并。
  现有缓存重新合成所有相交层，最后通过 `ewwl_present_damage` 提交。长文本的编辑仍会重新
  计算行范围，不能保证逐行编辑的固定时间。

## NSH 接口与体验

从 `nsh` 导入下列组件。

| 组件 | 接口 | 体验方式 |
|---|---|---|
| NativeTextEditor | 受控 `value`、`onChange`、`onSelectionChange`、`onLimit` 和 `readOnly` | 便笺和编辑器直接通过同等的 `<Field nativeEditor multiline>` 启用。在中间插入字符，使用 Shift + 方向键选取，拖选、复制、粘贴或滚轮浏览 |
| NativeScrollView | `touchScroll` 和 `inertia` 默认开启，可分别关闭 | 通过视口滚动任意子控件，原生列表复用相同的手势调度 |
| NativeVirtualList | `each`、`estimatedItemSize`、`itemStyle`、`resetKey`、`initialIndex`、`ref`、`onScroll` | 在文件管理器打开长目录，使用滚轮、拖动及翻页按钮浏览。切换目录恢复起始位置 |

单文档上限为 65535 个 UTF-8 字节，与 P18 的读写校验相符。超限、无效或空提交不会删除选区。
换行统一为 LF，Tab 在界面显示为四个空格，原值保留。补充平面字符沿用现有字体回退。
原生文本控件需使用 Wayland 运行时及匹配的 NSH 资源。XWin 与旧工具链继续使用普通 Input。
本阶段不含 P28 的撤销历史、语法高亮和自动保存。

## 复测

在源码根目录执行以下命令，QEMU 使用随 P17 桌面构建的独立 rootfs 和内核。
测试脚本只在临时副本创建 440 个文件。

```sh
c++ -std=c++14 -Wall -Wextra -Werror system/xwin/apps/nsh/tests/p22-surface.cpp -o /tmp/p22-surface
/tmp/p22-surface
node system/xwin/apps/nsh/tests/p22-controls.js
node system/xwin/apps/nsh/tests/p22-inertia.js
python3 system/xwin/apps/nsh/tests/damage-region.py
python3 porting.qemu/test_wayland_p22.py --hvf --output /tmp/ew-p22-verify
```

QEMU 初测中，档案列表在顶端接收向下滚轮后没有变化，反向滚轮反而向下滚动。
在 P22 测试盘单独替换修正方向后的合成器，便笺行中编辑、Shift 选区、复制粘贴、拼音、
单字符退格、焦点释放、文件滚动和回到首屏的像素检查通过。此轮覆盖真实 QMP 滚轮，
不含真机触摸，惯性衰减与停止行为由主机测试单独验证。
