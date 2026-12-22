# NSH P5 布局尾延迟与 Render 验收

[交互对照](../dist/nsh-xwin/p5/p5.html) · [逐项指标](../dist/nsh-xwin/p5/p5.csv) · [分组统计](../dist/nsh-xwin/p5/p5-summary.csv) · [逐帧计时](../dist/nsh-xwin/p5/p5-frames.csv) · [连续排序及开关基准](../dist/nsh-xwin/p5/stages.csv) · [Gallery 截图、动作与串口记录](../dist/nsh-xwin/p5/after/pages/index.html)

## 验收结果

**连续排序通过，全场景未通过。** 两版均通过 Gallery 75/75 和 xprocs。75 页的动作和 108 次原生命中记录逐条相同。URL scheme 的时间戳和 Standard APIs 的 UUID 等动态值不同。交互后 65 页截图哈希一致，另外 10 页为 Shader、Video、DataTable、Progress、Stocks、Tailwind、Animations、Reactivity、URL scheme、Standard APIs。保留这些差异，未做像素等价判定。

表中各列为 P4 → P5，耗时单位为 ms。最后一列仅计 P5。启动、首次交互结果、全部交互及独立压力测试分开统计。

| 场景 | Render 帧数 | 布局 P95 | 布局最大 | Render P95 | 布局超过 1.5 ms |
|---|---:|---:|---:|---:|---:|
| Gallery 启动 | 547 → 550 | 1.471 → 1.464 | 7.077 → 8.888 | 31.372 → 29.042 | 26 |
| Gallery 交互 | 163 → 158 | 0.903 → 0.998 | 1.742 → 1.538 | 35.537 → 14.126 | 1 |
| Gallery 每页结果 | 74 → 74 | 1.338 → 1.350 | 1.742 → 1.538 | 18.016 → 17.389 | 1 |
| Tree 连续开合 | 20 → 20 | 1.693 → 2.197 | 1.795 → 2.781 | 12.027 → 19.921 | 4 |
| Scroll 连续缩放 | 20 → 20 | 1.180 → 1.879 | 1.316 → 2.507 | 12.074 → 20.968 | 5 |
| xprocs 混合交互 | 38 → 38 | 0.951 → 0.590 | 1.040 → 0.638 | 17.860 → 15.176 | 0 |
| xprocs 连续排序 | 150 → 150 | 0.096 → 0.057 | 0.113 → 0.078 | 3.915 → 3.020 | 0 |
| Switch 连续切换 | 150 → 150 | 0.462 → 0.328 | 0.671 → 0.471 | 4.778 → 3.953 | 0 |

Gallery 单次 Tree 展开布局从 1.742 降至 1.285，Scroll 缩放从 1.338 升至 1.377。Text 是全量交互中唯一布局超限的页面。连续点击中两项都有回退。Gallery 交互里 107/158 帧 Render 超过 5 ms，结果帧中有 52/74 超过。动态页面帧数会变，合并帧的分位数受页面权重影响。Shader 的结果帧提交耗时约 16 ms，仍需减少同步绘制和提交等待。

xprocs 排序的访问、绘制、提交 P95 分别从 1.622、0.958、1.251 降到 1.183、0.825、1.077。Render P95 下降 22.86%，最大值从 4.476 降至 3.180。基准窗口 CPU 中位值从 37.63% 升至 39.16%，堆峰值中位值减少 1,196,032 字节。两版各有 14 次采样、32 个进程，覆盖暂停与恢复、内存和 PID 排序、滚轮与翻页、核心过滤、搜索与清空、详情与历史。混合交互 33/38 帧 Render 超过 5 ms。

未加入布局计时探针的构建通过 [稀疏提交与动态控件移除](../dist/nsh-xwin/p5/after/abi.out)、[22 次键盘输入](../dist/nsh-xwin/p5/after/keys.out)、[窗口、托盘与全局快捷键](../dist/nsh-xwin/p5/after/windows.log)、[菜单、树和滑块](../dist/nsh-xwin/p5/after/controls.log)、[普通窗口、最大化、还原和窄窗口](../dist/nsh-xwin/p5/after/layout.log)。[QEMU AArch64 更新文件](../dist/nsh-xwin/p5/release/) 需配合原有应用资源使用。

## 交换运行顺序复测

先测 P5 再测 P4，使用相同的客体文件。Tree、Scroll 各再运行 20 次，排序与开关各改为一次连续 150 帧。以下仍按旧版 → 新版展示。[复测汇总，单位 µs](../dist/nsh-xwin/p5/reverse.csv) 和 [旧版交互](../dist/nsh-xwin/p5/before/reverse/)、[新版交互](../dist/nsh-xwin/p5/after/reverse/)、[旧版阶段日志](../dist/nsh-xwin/p5/before/reverse-stage/)、[新版阶段日志](../dist/nsh-xwin/p5/after/reverse-stage/) 均保留。

| 场景 | 布局 P95 (ms) | Render P95 (ms) | 新版布局最大 (ms) |
|---|---:|---:|---:|
| Tree | 4.208 → 2.819 | 23.823 → 20.174 | 3.177 |
| Scroll | 2.339 → 2.407 | 21.823 → 22.079 | 2.981 |
| xprocs 连续排序 | 0.105 → 0.057 | 3.880 → 2.914 | 0.074 |
| Switch | 0.289 → 0.299 | 4.428 → 3.974 | 0.436 |

两轮合计，新版连续排序 300 帧均在 5 ms 内。Tree 与 Scroll 各 40 次，布局超限分别为 13 次和 14 次。合并两轮，Tree 布局 P95 从 4.105 降到 2.781 ms，Scroll 从 2.293 升到 2.407 ms。Tree 的改善方向随批次变化，不能据此认定稳定提速。

检查两轮序号大于零的 NSH_LAYOUT 记录，每 20 次操作两版 Tree 都有 4 次原生布局调用，累计传入 2000 行，Scroll 均为 2 次调用、2 行。仅降低原生布局调用次数的收益有限。下一步应分别计时快照比对、换行检查和几何回填，并检查是否能只处理展开分支及缩放视口内受影响的控件。Tree 和 Scroll 的 80 次新版操作全部超过 5 ms Render，组件访问、绘制与提交也需继续优化。

## 实现

- [布局与绘制](../system/xwin/apps/nsh/res/runtime.js) 合并布局参数和键的采集，减少重复的坐标写回。两遍布局基线同步时，第二遍只复查第一遍改变的槽位和前后两帧换行高度变化的槽位。保留首次布局及配对的最终布局快照。交替命中时仍按实际文本、可用宽度和行数上限检查换行。只有高度变化项和数量均一致才复用最终几何。
- [QuickJS 桥接](../system/xwin/apps/nsh/bridge.c) 直接对照节点和快照，避免仅为确认命中而构造两张新表。对小批量变化返回输入槽位。未命中时仍走正常布局，保留旧版桥接兼容路径。
- 将控件的身份与绘制槽位分开。移动后的控件沿旧槽查找，验证父节点、几何、文本与绘制状态，复用时重新绑定原生编号。平移容器重新计算位置，最终位置和裁剪一致才允许子控件复用。文字度量使用有界缓存。
- [Widget++](../system/xwin/apps/nsh/widgets.cpp) 在批量提交期间同步借用当前帧的绘制函数。对需要实时绘制的图层提交完整可见区域，并按绘制顺序重放交叠内容。全屏效果保留全屏路径。自绘回调只在本次提交期间有效。
- [xprocs](../system/xwin/apps/xprocs/res/App.tsx) 预计算各列几何，直接定位原生标签和 CPU 指示条，每行最多去掉六个定位容器。保留行键、选择状态、搜索、排序、图表和窄窗口交互。

## 测量方法

本轮使用 P4 工作区快照和 P5 修改版，AArch64 virt、QEMU HVF，同一内核与 xserverd。每版独立启动，热点重复测试、全量 Gallery、xprocs 按相同次序运行。Gallery 每批四个独立客体。开发试跑另存，结论使用配对验收批次。应用层修改包括 xprocs TSX，因此排序收益包含控件层级简化。官方 Gallery TSX 未修改。

- **布局**从首次布局调用前到必要的第二遍结束，包括快照比较、桥接、Taffy、换行与几何写回。组件访问中的文本初测计入访问阶段。严格目标按最大值判定，P95 另列。未经过布局的纯动画帧不计为零。
- **Render**从 JS render 入口至 flushDerived 后，包含布局、绘制和提交，扣除日志打印和帧观察区间。测试对 nativeXwinBatch 的包装仍有开销。未包括 xserverd 的后续合成和物理显示。各阶段分位数不可相加。
- Gallery 按首次原生命中到预期结果记录区分交互与启动。按事件序号和布局纳秒值配对结果后的 Render。结果帧每页取一次，单次观察不能说明该页长期 P95。Sound 单独检查实际 PCM，缺失的布局和 Render 不补零。xprocs 首次输入后含定时刷新。
- Tree 连续点击 views，检查展开状态和 inbox.rs 出现或消失。Scroll 点击 Tile 1，检查 1 倍和 3 倍交替。逐次验证原生控件、命中编号、重绘和状态。另跑 Switch 与 xprocs PID 排序三轮，每轮 50 次，使用最后 50 条有效 AUDIT batch 合并。P95 采用升序第 ⌈0.95 × N⌉ 项。
- 全量测试每页执行一条代表性路径。截图作为辅助证据。Canvas 的现有 IconContext 对部分裁剪、渐变调用支持有限，按钮和状态验证不能证明全部画布像素正确。

## 复现

在两份独立源码副本中分别使用 [计时探针](../porting.qemu/nsh_layout_probe.py) 生成测量版，重建 NSH 并同步二进制、runtime.js 和各自的 xprocs TSX 至客体。仅在临时副本执行探针。D 分别取结果目录下的 before 和 after。

```sh
python3 porting.qemu/test_nsh_p5_repeat.py --hvf --timeout 32 --output "$D/repeat"
python3 porting.qemu/test_nsh_gallery_all.py --hvf --xwin --interact --jobs 4 --timeout 95 --output "$D/pages" >"$D/pages.log" 2>&1
python3 porting.qemu/test_xprocs_nsh.py --hvf --output "$D/xp" >"$D/xp.log" 2>&1
```

按 [Render stages](../system/xwin/apps/nsh/tests/BENCH.md#render-stages) 在未加全量探针的源码上构建独立阶段基准。三轮分别放入每版的 stage1 至 stage3。执行以下命令重建报告。

```sh
P=dist/nsh-xwin/p5
python3 porting.qemu/report_nsh_stages.py "$P"
python3 porting.qemu/report_nsh_gallery.py "$P/after/pages"
python3 porting.qemu/report_nsh_p5.py "$P"
```
