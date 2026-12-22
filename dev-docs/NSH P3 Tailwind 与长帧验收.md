# NSH P3 Tailwind 与长帧验收

[交互式 76 项对照](../dist/nsh-xwin/p3/index.html) · [原始指标 CSV](../dist/nsh-xwin/p3/comparison.csv) · [统计明细](../dist/nsh-xwin/p3/details.txt) · [逐页交互证据](../dist/nsh-xwin/p3/after/pages/index.html)

**稳定 60 FPS 未达成。** 两版均通过 Gallery 75/75 个代表性交互，各记录 108 次原生控件命中。所有窗口均完成拖动和位移验证。新版 49 页拖动变化帧率上升、26 页下降，两个版本都没有页面在完整拖动窗口内达到 60 FPS。帧率按实际观测到的像素变化计算。

| 场景与指标 | P2 同批复测 | P3 |
|---|---:|---:|
| 75 页拖动变化 FPS 中位数 | 57.77 | 58.26 |
| 拖动前台页发布 FPS 中位数 | 59.27 | 59.26 |
| 拖动首变中位数 ms | 35.169 | 33.752 |
| 各页拖动变化间隔 P95 的中位数 ms | 16.875 | 16.834 |
| 拖动超过 25 ms 的间隔总数 | 211 | 166 |
| 67 页首次内容变化中位数 ms | 27.865 | 25.005 |
| 67 页首次内容变化 P95 ms | 49.258 | 51.679 |
| Animations 内容变化 FPS | 59.20 | 59.31 |
| Tailwind 默认视口内容变化 FPS | 37.19 | 30.06 |
| Tailwind 拖动变化 FPS | 56.75 | 54.69 |
| xprocs 拖动变化 FPS | 55.23 | 57.74 |
| xprocs 拖动变化间隔 P95 ms | 33.223 | 16.958 |
| xprocs 拖动首变 ms | 41.699 | 43.092 |
| xprocs 混合操作 16 次松开首变中位数 ms | 11.555 | 13.434 |

67 页首次变化中有 47 页变快、20 页变慢。Button、Image 和 Sound 没有可配对的首变，保留操作状态或音频验证。Animations、DataTable、Plot、Stocks 和 Tailwind 输入前已存在自主刷新，无法把下一次变化归因于输入。

[重绘统计](../dist/nsh-xwin/p3/damage.txt)中，69 页有配对的交互损伤面积，总计从 39,861,556 降到 19,866,637 像素。Switch 从 918,000 降到 456,994 像素，重画控件从 231 降到 207。74 页有可配对的重画控件数，总计从 12,384 降到 9,103。以上仅统计各页捕获的结果帧。不同页面的动画相位和实时数据可能不同。

## xprocs 与连续操作

[新版流程日志](../dist/nsh-xwin/p3/after/xp.log)覆盖暂停恢复、内存排序、分页、滚动、按核筛选、搜索退格、进程详情、历史和实时视图。拖动超过 25 ms 的间隔由 6 次降至 1 次，两版均未漏采。混合流程内容变化为 0.86 → 0.89 FPS，含静止等待。

[重复操作](../dist/nsh-xwin/p3/repeated.txt)每轮热身两次后测 20 次，共两轮。计时从松开到首次匹配稳定目标区域 CRC，同时验证状态和可逆性。xprocs 暂停自动采样后反转 PID 排序，Switch 连续切换 Notifications。

| 操作 | 中位数 ms | P95 ms | 最大值 ms |
|---|---:|---:|---:|
| xprocs PID 排序 | 10.145 → 10.362 | 28.233 → 16.959 | 137.271 → 17.866 |
| Switch | 10.285 → 9.989 | 20.338 → 22.100 | 32.923 → 49.814 |

## Tailwind 单机复核

主测两版默认视口各有一次采样中断，438 ms 区间漏采 23 帧，487 ms 区间漏采 28 帧。保留原测下降值，无法用这两个区间判断应用停顿。另按 P2、P3、P3、P2 顺序单独运行 QEMU，真实点击确认 Pressed 计数变为 1，验证原动画起点未重置，采集默认 Ping 区域 4 秒，再滚动 12 次至四种动画可见，单独测量连续旋转图标 10 秒。[四轮数据](../dist/nsh-xwin/p3/tailwind.txt)均无漏采。

| 指标 | P2 | P3 |
|---|---:|---:|
| Ping 两轮可见变化 FPS | 39.99 / 39.95 | 40.46 / 39.70 |
| Ping 两轮发布总数 | 481 | 381 |
| Ping 区域无像素变化的发布 | 161 | 60 |
| 旋转两轮合计变化 FPS | 60.02 | 59.97 |
| 旋转两轮 P95 间隔 ms | 16.780 / 17.263 | 16.763 / 16.789 |
| 旋转最大间隔 ms | 18.539 | 33.503 |
| 旋转超过 25 ms 次数 | 0 | 2 |

Ping 每个周期末四分之一完全透明，保留官方动画节奏。重复发布减少 62.7%，变化次数 320 → 321，尚无证据表明旋转帧率提高。短窗口首尾计数会使平均值略高于 60。新版第一轮[旋转时间线](../dist/nsh-xwin/p3/after/spin1/serial.ramfb.json)序号 803、1047 分别距前次发布 16.694、16.745 ms，但图标区域像素未变，形成两个约 33 ms 的可见间隔。应继续核查时钟采样与帧发布相位。

## 16 个首次响应回退场景

[三次冷启动明细](../dist/nsh-xwin/p3/first16.csv)每版每页测三次，取各页中位数后再跨页取中位数，31.557 → 31.954 ms，8 项变快、8 项变慢。[轻量交叉验证](../dist/nsh-xwin/p3/light.csv)在确定交互目标后撤下 JS 控件统计和结果探针，每版每页另测一次，31.577 → 30.350 ms，9 项变快、7 项变慢，无漏采。该组只测首变，功能判定来自主测。加粗的两项在两种测法中均变慢。† 表示至少一轮内容捕获有漏采，未必发生于输入响应时。未修改 HoverCard 原有 200 ms 悬停等待。

| 场景 | 三轮中位数 ms | 轻量单次 ms |
|---|---:|---:|
| Collapsing header | 27.904 → 33.182 | 25.383 → 25.34 |
| ColorPicker † | 30.215 → 27.683 | 28.916 → 29.831 |
| HoverCard | 253.748 → 252.111 | 235.558 → 242.137 |
| Notifications † | 50.144 → 47.371 | 36.898 → 43.449 |
| Pagination | 27.129 → 29.773 | 22.45 → 21.786 |
| Popover | 32.898 → 30.633 | 26.498 → 30.868 |
| Progress † | 25.575 → 23.922 | 25.765 → 25.311 |
| SplitView | 29.078 → 25.265 | 28.127 → 30.876 |
| Storage | 25.628 → 21.28 | 23.009 → 15.806 |
| **Styles** | 26.775 → 27.944 | 17.827 → 22.812 |
| Switch | 26.025 → 32.13 | 49.356 → 25.744 |
| Tray | 37.546 → 48.052 | 34.238 → 29.508 |
| Tree † | 33.814 → 31.778 | 40.157 → 35.219 |
| Video † | 48.21 → 49.845 | 57.102 → 36.41 |
| WebView | 49.81 → 51.679 | 39.218 → 32.918 |
| **Windows** † | 41.189 → 49.083 | 47.89 → 58.627 |

不能据此认定 16 项已全部修复。Progress、Storage 和 Tree 两组均变快，11 项方向不一致。优先跟踪 Windows 新窗口创建到首次发布及 Styles 交互后的布局和绘制耗时。需要在同等负载下增加独立样本才能判定小幅差异。

## 拖动长帧

[逐页计数](../dist/nsh-xwin/p3/drag-gaps.csv) · [各次长间隔](../dist/nsh-xwin/p3/drag-gaps-detail.csv)

可见变化间隔超过 25 ms 的次数减少 21.3%。按优先级分组，区间内有漏采的从 40 增至 46，中间有发布但采样区域像素相同的从 139 减至 69，其余相邻发布间隔从 32 增至 51。拖动漏采的发布序号总数为 45 → 50。重复画面减少与跨过按下原点时继续更新位置一致。

**发布端长帧仍在增加。** 包含上述混合区间在内，能用连续序号确认的超过 25 ms 发布间隔从 34 增至 51。当前测量无法区分输入源停顿、应用没有新帧、合成等待或显示驱动等待。下一步需要用同一帧号关联事件入队、JS 完成、窗口发布、合成和前台页切换时间，单独对照交接重试策略。

## 实现与测量边界

- [运行时](../system/xwin/apps/nsh/res/runtime.js)与 [Widget++ 适配层](../system/xwin/apps/nsh/widgets.cpp)协商 `nativeXwinMotion`，时钟帧仅传递变化行。旧后端继续使用原接口。移动集合变化会使背景缓存失效。仅单窗口中所有可见时钟均进入 Ping 透明尾段时暂停无效绘制，保留计时器、输入和周期相位。
- 空布局 View 仅在确认没有矩形、线、图标和自绘内容时免除自身损伤。子控件仍按各自裁剪区重画，有内容变空时仍清理原区域。滚动条按滑块实际像素裁剪。
- [libx](../system/xwin/libs/x/src/x.c)等待到可读通知后再清除标志，避免在检查队列与阻塞之间清掉刚到的事件。[xserverd](../system/xwin/drivers/xserverd/xinput.c)只在拖动开始时使用 3 像素阈值，越过原点和松开时仍跟踪实际位置。[异步交接](../system/xwin/drivers/xserverd/xpace.h)碰撞时在半个刷新周期内按 1、1、2、2 ms 退避。保留读写互斥和超时保护。
- 基线与[上一轮 P2](NSH%20P2%20显示调度与%20QEMU%20验收.md)产物哈希一致。本轮重新测量，见[基线清单](../dist/nsh-xwin/p3/before/hashes.txt)、[新版清单](../dist/nsh-xwin/p3/after/hashes.txt)、[生产代码差异](../dist/nsh-xwin/p3/p2-p3.patch)。官方 TSX 未修改。两版均使用 QEMU virt AArch64、HVF、4 vCPU、1024 MiB、2560 × 1440、60 Hz 和同一诊断版 fbdisplayd。virt G2D 使用 NEON 软件实现，数据反映虚拟前台页变化，不能推断 Adreno 性能或物理屏幕触控到发光延迟。
- Gallery 每页独立启动，选择一个代表性交互，核对模块、原生控件命中、预期状态或声音输出，再以约 120 Hz 注入 240 次移动，确认标题栏发生实际位移。约 2 秒的拖动窗口包含开始等待。内容 FPS 包含静止和等待。首变按鼠标松开、首次按键或悬停移动至下一输入前的首次内容像素变化计时，包含探针开销。应用状态完成与首变分开判断。主测每批最多并行三个来宾，部分时段另有回归测试。各版本分批测量，微小差异可能来自调度波动。
- [主机测试](../dist/nsh-xwin/p3/checks.log)覆盖事件等待、单页和双页各一万帧随机损伤、合成、交接与节拍。[JS 测试](../dist/nsh-xwin/p3/node/checks.log)通过 23 项，Tailwind 和 Animations 各 8 次局部更新匹配完整重放。[稀疏 ABI 与遮挡测试](../dist/nsh-xwin/p3/after/abi.log)检查空容器显隐、裁剪子项、层叠顺序及移除遮挡层。两版各暂停来宾对照 16 帧 QMP 全屏像素，均零差异。关闭探针后新版通过 10 次桌面切换、Dock 与窗口动画及 xprocs 布局测试，桌面切换采样 784 帧未发现被测边缘分裂。

## 复核

两版在独立构建目录运行相同的测试脚本。使用已启用 ramfb 诊断的 virt 镜像和对应的工具链环境。在每个版本目录中执行以下命令，输出路径分别指向对应版本的数据目录。额外两轮 `early1` 和 `early2` 使用同一 Gallery 命令并增加 `--pages`，选择上表 16 项以及 Tailwind、Animations。单机 Tailwind 再测第二轮写入 `spin2`。

```sh
python3 porting.qemu/test_nsh_gallery_all.py --hvf --ramfb --xwin --interact --jobs 3 --timeout 90 --output pages
python3 porting.qemu/test_xprocs_nsh.py --hvf --ramfb --output xp
python3 porting.qemu/test_nsh_tailwind.py --hvf --seconds 10 --output spin1
python3 porting.qemu/test_nsh_first.py --hvf --output lite --pages "Collapsing header" ColorPicker HoverCard Notifications Pagination Popover Progress SplitView Storage Styles Switch Tray Tree Video WebView Windows
```

本轮轻量测试将两个键盘场景单独放在 `litekey`，其余 14 项放在 `lite`。首次构建交接时有一批测试与编译时间重叠，已整批排除并用最终版重跑。汇总时在仓库根目录执行以下命令。

```sh
P=dist/nsh-xwin/p3
python3 porting.qemu/report_nsh_ramfb.py "$P/before/pages" "$P/after/pages" --xp-before "$P/before/xp" --xp-after "$P/after/xp" --output "$P/comparison.csv"
python3 porting.qemu/report_nsh_display.py "$P"
python3 porting.qemu/report_nsh_p3.py "$P"
```
