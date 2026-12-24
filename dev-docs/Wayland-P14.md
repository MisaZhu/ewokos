# P14　智能平铺与工作区

本阶段在 ewwayd 内完成窗口布局，沿用 P13 的桌面服务和应用身份。P12 高清会话默认保留工作区 1 的浮动操作习惯。首次尝试可切到 2，依次打开便笺、文件、终端和编辑器，拖动中间分隔线，再打开设置观察水平滚动。

## 操作

| 目标 | 触屏入口 | 键盘 |
|---|---|---|
| 切换工作区 | 顶栏编号、布局菜单 Go 或 Overview 底部预览 | Alt + 1 至 0，0 代表第十个 |
| 移动当前窗口及其子窗并跟随 | 布局菜单 Move | Alt + Shift + 数字 |
| 选择布局 | 顶栏当前布局按钮的 Layout 行 | Alt + L 循环 |
| 移动焦点、交换窗口 | Focus、Swap 行 | Alt + H/J/K/分号 分别向左、下、上、右，交换时加 Shift |
| 浏览隐藏列或标签 | Previous、Next，分组标题左侧的序号 | Alt + [ 或 Alt + ] |
| 独立浮动或重新参与平铺 | Toggle float | Alt + T |
| 最大化、恢复 | 双击标题栏或点最大化按钮 | Alt + F10 |
| 增减工作区 | 布局菜单上方的加减按钮 | 直接访问较大的编号可扩展 |

旧版会话四个工作区默认均为浮动。高清会话的新用户默认如下。

| 工作区 | 模式 | 规则 |
|---|---|---|
| 1 | Floating | 独立移动、缩放，拖到左右边缘预览半屏，顶部预览最大化 |
| 2 | Smart | 单窗铺满可用区，两窗左右分屏，第三窗拆副栏，四窗尝试四宫格，五窗起水平滚动 |
| 3 | Tile | 递归划分，优先沿长边继续拆分，空间不足时在同一格分组 |
| 4 | Scroll | 按应用最小宽度、推荐比例和可用宽度计算可见列数，切焦点让目标列进入视口 |

### 命令示例

在当前图形会话的终端执行。修改默认工作区只影响新映射的主窗口，已打开的单实例仍按原位置激活。

```sh
ewctl layout
ewctl spaces 6
ewctl rename 5 Studio
ewctl assign editor 5
ewctl workspace 5
ewctl layout smart
ewctl launch editor
ewctl launch terminal
ewctl direction left
ewctl swap right
ewctl step next
ewctl float
ewctl move 2
ewctl assign editor 0
```

可创建 1 至 10 个工作区。缩减时若将移除的空间仍有窗口，操作会被拒绝。成功缩减后同步清除失效的名称和应用归属。名称最多 23 个 UTF-8 字节。

## 实现与边界

- `system/xwin/apps/ewwayd/layout.c` 与 `split.h` 按输出构建有界分割树。叶子顺序独立于前后叠放顺序。关闭、移动和最小化后按剩余窗口重建，分隔线按两侧尺寸限制夹紧。拖动仅绘制预览，松手统一发送尺寸请求。
- `app-layout.h` 登记应用最小客户区、宽高比和浮动偏好。结合客户端提交的 xdg 约束，单窗也无法容纳时回退浮动。计算器保持浮动，模态子窗跟随主窗口，弹出菜单不单独占格。
- NSH 便笺、文件、编辑器、终端和设置按实际画布收紧布局。窄工具栏可用省略号翻页，放大后恢复。分组或滚出视口保留应用内存状态。
- 分隔线限位会为整棵子树保留空间。在既定叶子顺序和拆分规则下，先尽量让更多窗口可见，再应用首选方向和比例。可用尺寸恢复后重新使用保存的比例。
- 绘制与指针命中使用相同的窗口层次，独立记录激活顺序。点击平铺窗口后，浮动计算器仍在上层。标签组按输出和组号识别，允许同组客户区因尺寸约束或键盘避让而不同。
- `~/.ewwayd-spaces-v1` 以异步方式保存工作区数、名称、模式、主分隔比例和应用默认归属，并回读校验。次级分隔比例按工作区、输出序号和拆分位置恢复。滚动位置、窗口和文档内容只在当前会话内保留。
- 没有次级比例时使用 WS1，有次级比例时写 WS2。新版读取两种记录，公开桌面接口不变。旧版无法读取 WS2，降级前应备份该偏好文件。版本、长度、归属或数值校验失败时使用默认配置。
- NSH 跨尺寸切换时，仅在可唯一识别且内容未变的受控输入框上延续选择及输入法上下文。切换到另一个字段会使旧输入请求失效。小窗口可滚动查看浏览器长提示，网络、媒体和日历页压缩标题区，图片预览回收标题空间。
- 平铺窗口启用软键盘时优先将键盘与拼音候选停靠到另一侧，必要时改到上方或临时缩小焦点窗口。收起时恢复。极小屏幕若连最小客户区都无法同时容纳，优先保留最小尺寸，仍可能遮挡部分内容。

## 构建和复测

沿用 [P13 构建环境](Wayland-P13.md)。外部 ewebview SDK 可用 `EWEBVIEW_DIR` 指定。下列命令在仓库根执行，HVF 用于 Apple Silicon。测试脚本使用临时磁盘或私有根目录。

```sh
make -j8 -C porting.qemu/system wayland-sd ARCH=aarch64 NSH=yes P12=yes
make -C porting.qemu/system wayland-verify ARCH=aarch64
cc -std=c11 -Wall -Wextra -Werror system/xwin/apps/ewwayd/tests/p14-split.c -o /tmp/p14-split
/tmp/p14-split
node system/xwin/apps/nsh/tests/p14-compact.js
node system/xwin/apps/nsh/tests/p14-resize.js
cc -std=c11 -Wall -Wextra -Werror system/xwin/apps/ewwayd/tests/p13-prefs.c -o /tmp/p14-prefs
/tmp/p14-prefs
for s in 100 150 200
do
  python3 -B porting.qemu/test_wayland_p14.py --hvf --scale "$s" --output "/tmp/p14-$s"
done
python3 -B porting.qemu/test_wayland_p14_spaces.py --hvf --output /tmp/p14-spaces
python3 -B porting.qemu/test_wayland_p14_spaces.py --hvf --compact --output /tmp/p14-compact
python3 -B porting.qemu/test_wayland_p14_input.py --hvf --output /tmp/p14-input
python3 -B porting.qemu/test_wayland_p14_lifecycle.py --hvf --output /tmp/p14-life
python3 -B porting.qemu/test_wayland_p14_lifecycle.py --hvf --group --output /tmp/p14-group
python3 -B porting.qemu/test_wayland_p14_lifecycle.py --hvf --row --output /tmp/p14-row
```

触摸回放和协议跟踪只在单独的测试构建中开启。以下示例在支持写时复制的 macOS 文件系统上使用单独的系统目录。

```sh
qa=$(mktemp -d)
cp -cR system "$qa/system"
make -j6 -C "$qa/system/xwin/apps/ewwayd" ARCH=aarch64 HW=virt EW_P5_TRACE=yes EW_P7_INJECT=yes all
server="$qa/system/build_aarch64/virt/rootfs/apps/ewwayd/ewwayd"
for s in 100 150 200
do
  python3 -B porting.qemu/test_wayland_p14.py --hvf --scale "$s" --height 1600 --inject "$server" --nested --output "$qa/touch-$s"
  python3 -B system/xwin/apps/ewwayd/tests/test_p6_protocol.py --smart --hvf --scale "$s" --sdk "$PWD/system/build_aarch64/virt" --server "$server" --output "$qa/modal-$s"
done
```

## 本轮结果

| 环境 | 已通过的检查 |
|---|---|
| 主机 | 1～32 叶子、两种拆分策略、比例限位、最小尺寸分组、无重叠、工具栏翻页和宽屏还原 |
| AArch64 QEMU，2560×1440，100%、150%、200% | 依次打开便笺、文件、终端、编辑器和设置，核对实际客户区与合成器布局，调整分隔线、交换、最大化还原、跨区移动、滚动、逐个关闭和重启恢复 |
| 三档缩放协议测试 | 主窗口、模态子窗和锚定弹窗共用一格，切走关闭弹窗，返回后恢复子窗焦点 |
| 2560×1600，三档缩放 | 触摸回放调整主分隔线，指针调整次级分隔线，重启再开相同布局。200% 下左右客户区宽 1379 和 1157 像素，间隙 24 像素，终端上沿恢复至 y=900。四格下便笺可从侧边键盘输入，单窗收起键盘后恢复尺寸 |
| 2240×1024 和 1280×1200，200% | 前者从误分组的两列恢复为宽 752、720、720 像素的三列。后者空间不足时可用标题栏切换标签、最小化并恢复 |
| 2560×1440，200% | 滚动列找回、跨区焦点、浮动计算器遮挡分隔线及点击顺序。便笺全选后在平铺与浮动间往返，输入单字符后以截图像素确认成功替换，原实例保留 |
| 2560×1440 和 1280×900，200% | 创建第十工作区、命名、应用归属、拒绝缩减非空空间、移窗、布局菜单、Overview 选择空工作区、跨启动保存及清理失效归属 |
| 回归 | P6 双输出、七应用与两子窗三轮开关、12 个协议角色，P12 标题栏与 Overview 指针和触摸恢复、应用启动、设置重启和局部绘制，P13 IPC、面板恢复与锁屏隐私 |

本轮仅做本地模拟验收。Gaokun3 的物理触摸精度、持续负载、内存和延迟仍需单独测量。未变更设备和启动配置。
