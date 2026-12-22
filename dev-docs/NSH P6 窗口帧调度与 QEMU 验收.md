# NSH P6 窗口帧调度与 QEMU 验收

[逐项交互与性能](../dist/nsh-xwin/p6/p6.html) · [分组统计](../dist/nsh-xwin/p6/p6-summary.csv) · [逐帧数据](../dist/nsh-xwin/p6/p6-frames.csv) · [排序和开关](../dist/nsh-xwin/p6/stages.csv) · [窗口回调](../dist/nsh-xwin/p6/scheduler.csv) · [隔离复测](../dist/nsh-xwin/p6/isolated.csv) · [ramfb](../dist/nsh-xwin/p6/display.csv)

## 验收结论

**多窗口重复重绘问题在测试路径中消除。全场景布局和 Render 目标仍未通过。** 官方 Gallery 两版均通过 75/75，108 次原生控件命中和动作逐条相同。URL scheme 和 Standard APIs 的时间戳、UUID 等动态返回值不同。Shader、Video、DataTable、Progress、Stocks、Tailwind、Animations、URL scheme、Standard APIs 的交互后截图哈希不同。每页只覆盖一个代表性操作，不声称逐像素一致或所有 API 分支均已覆盖。

下面用本次重新测得的 P5 基线对比最终 P6。单位为 ms，每列按 P5 → P6 排列。先前失败的候选版不参与统计。

| 场景 | 计时帧数 | 布局 P95 | 布局最大值 | Render P95 |
|---|---:|---:|---:|---:|
| Gallery 启动 | 549 → 475 | 1.334 → 1.362 | 4.959 → 5.221 | 28.574 → 28.228 |
| Gallery 交互 | 161 → 138 | 0.961 → 0.972 | 1.495 → 1.417 | 14.180 → 14.159 |
| Gallery 每页结果 | 74 → 74 | 1.207 → 1.077 | 1.495 → 1.417 | 14.162 → 16.219 |
| Tree 连续开合 | 20 → 20 | 2.673 → 2.206 | 3.365 → 2.433 | 20.283 → 19.410 |
| Scroll 连续缩放 | 20 → 20 | 1.817 → 1.910 | 1.912 → 2.139 | 20.560 → 19.750 |
| xprocs 混合交互 | 38 → 36 | 0.609 → 0.679 | 0.673 → 0.744 | 15.500 → 16.061 |
| xprocs PID 排序 | 150 → 150 | 0.071 → 0.063 | 0.265 → 0.240 | 3.616 → 3.104 |
| Switch 连续切换 | 150 → 150 | 0.341 → 0.313 | 0.565 → 0.460 | 4.175 → 4.114 |

- Sound 单独验证 PCM。其余 74 页的交互区间共 138 个布局样本，均在 1.5 ms 内，Render 超过 5 ms 的有 95 个。各页面帧数受异步更新影响，帧数之差不能全部归因于去重。每页结果只取一帧，单页的一次观察不能代表长期 P95。
- Tree 和 Scroll 分别有 5 帧、3 帧布局超限，40 帧 Render 全部超过 5 ms。Gallery 启动有 18 帧布局超限。Tree 组件访问 P95 为 7.549 ms，Scroll 绘制 P95 为 10.782 ms。下一步优先缩小树展开时重放的组件范围，对缩放时绘制和裁剪单独计时。
- xprocs 两版均完成 14 次采样、32 个进程的暂停、恢复、排序、滚轮、翻页、过滤、搜索、清空、详情和历史验证。连续排序 Render P95 降低 14.16%，窗口 CPU 三轮中位数从 37.62% 增至 38.76%。混合交互中 34/36 帧超过 5 ms，提交 P95 为 5.652 ms。连续排序和开关使用独立阶段基准，不能替代生产事件循环的延迟测量。
- [正常窗口及窄窗口](../dist/nsh-xwin/p6/after/layout.log)、[多窗口与快捷键](../dist/nsh-xwin/p6/after/windows.log)、[菜单树和滑块](../dist/nsh-xwin/p6/after/controls.log)、[22 次键盘输入](../dist/nsh-xwin/p6/after/keys.out)、[稀疏提交](../dist/nsh-xwin/p6/after/abi.out) 通过。宿主机通过 27 项 JS 测试、12 项报告测试、帧时钟、调度器和事件作用域测试。另存 [QEMU AArch64 更新文件](../dist/nsh-xwin/p6/release/)，需已有的应用资源。

## 第五章问题复核

单窗口下，P5 的 desktop_refresh_others 已避免无条件全局刷新。存在另一可见窗口时，输入处理先同步绘制源窗口，再设置全局刷新，desktop_pump 又遍历全部可见窗口。用真实 QMP 鼠标点击 Switch 的 Notifications 开关，核对原生事件、开关文字、绘制回调和脏像素，复现了主窗口重复绘制和无关窗口刷新。

| 测试 | 操作 | 回调 P5 → P6 | 空批次 P5 → P6 |
|---|---|---:|---:|
| 单窗口 | 6 次开关 | 6 → 6 | 0 → 0 |
| 无关副窗口 | 6 次开关 | 18 → 6 | 12 → 0 |
| 单窗口连续写入 | 4 次点击，每次 8 次写入 | 4 → 4 | 0 → 0 |
| 共享 Signal 双窗口 | 4 次点击，每次 8 次写入 | 12 → 8 | 4 → 0 |

共享测试使用独立 TSX 夹具，两窗口均须依次显示 8、16、24、32。开关测试在每次点击后等待 350 ms，另观察 350 ms 空闲期，两版本该空闲期均未出现回调。多窗口点击序号生效前的回调单独记录为 preceding，P5 有 2 次，P6 有 1 次。结果仅覆盖采样窗口。空批次指 Widget++ 接受批次时脏像素为零，不能由此推断显示器刷新次数。

### 串行复测和显示

另一次在同一宿主机先运行 P6 再运行 P5，每版每场景各点击 10 次，不与其他客体并行。单窗口两版都有 10 次回调。独立副窗口场景回调从 30 降到 10，空批次从 20 降到 0。点击到首次有效绘制回调内 nsh_render 返回的中位数，单窗口 13.719 → 12.847 ms，双窗口 14.787 → 15.366 ms。含日志和调度开销。去重降低了总工作量，未证实双窗口首次响应提速。

以下为 QEMU virt ramfb 客体发布后的内容像素变化。首次变化每页只测一次，带自主动画的页面可能在未处理点击时就有新画面。拖窗约 2 秒，包含开始等待。P5 显示专项有部分时间与调度探针并行，P6 显示专项独立运行，宿主调度和负载可能影响结果。

| 页面 | 首次内容变化 ms，P5 → P6 | 拖窗内容 FPS，P5 → P6 | P6 拖窗间隔 P95 ms |
|---|---:|---:|---:|
| Animations | 13.152 → 13.107 | 59.76 → 58.74 | 16.826 |
| Tailwind | 10.312 → 5.316 | 59.28 → 57.78 | 16.985 |
| Scroll | 23.834 → 28.755 | 57.69 → 56.76 | 26.944 |
| Tree | 36.455 → 49.823 | 59.30 → 58.78 | 17.973 |
| Switch | 44.455 → 44.490 | 58.75 → 58.23 | 17.059 |

Animations 和 Tailwind 内容变化率分别为 60.13 → 60.29 FPS 和 39.19 → 44.47 FPS。其余三页点击后的稳定内容不应持续重绘。五页都观察到超过 33 ms 的拖窗间隔。这里没有显示器物理垂直同步或真机测量。

## 调度机制

- [main.c](../system/xwin/apps/nsh/main.c) 对事件队列排空和连续输入使用同一个单调时钟。输入处理先收集更新，队列排空时提交。持续输入跨越截止时间时推进计时器并提交，避免等待队列一直清空。沿用 16,666,667 ns 周期，跳过已经错过的时隙。
- [desktop.c](../system/xwin/apps/nsh/desktop.c) 和 [frame_scheduler.h](../system/xwin/apps/nsh/frame_scheduler.h) 逐窗口合并标记。仅在进入绘制回调后确认消费。隐藏或交接缓冲忙时保留请求，libx 正在交接时缩短等待。显示、调整尺寸、最大化可能同步触发绘制，已绘制窗口本时隙不再主动提交。服务器强制重绘仍遵守 libx 协议。
- [runtime.js](../system/xwin/apps/nsh/res/runtime.js) 区分组件、布局、运动、绘制及未订阅写入。每个窗口独立安排动画。几何、内容或组件依赖变化时不能只重放动画。满足条件的 Scroll 缩放复用未受影响区域，仍更新子控件裁剪和点击坐标。分类用于定向调度，不能独立证明任意变换都能绕过布局。
- [desktop.js](../system/xwin/apps/nsh/res/desktop.js) 让窗口状态依赖跨局部重放保留，条件订阅解除后停止通知。旧句柄不可操作复用同一编号的新窗口。[bridge.c](../system/xwin/apps/nsh/bridge.c) 在桌面回调、滚轮和关闭键盘事件内消费本次变化，避免遗留到下一轮定时器。激活窗口保留外层渲染所需的后续更新。

- 候选版在 Terminal 收到全部按键但未显示 echo hello 结果。原有终端通过版本号通知字符网格变化，却未在组件内读取该信号。改为显式订阅，并检查编辑器、富文本、WebView、视频控件和着色器时钟的同类路径。独立 [Terminal 复测](../dist/nsh-xwin/p6/after/terminal.log) 和新增 [组件订阅测试](../system/xwin/apps/nsh/tests/view-revisions.js) 检查这种回归。

## 测量和复现

P5 基线与 P6 分别在独立源码副本运行，使用 AArch64 virt、QEMU HVF、同一内核与 xserverd。计时、事件探针、显示诊断和无计时探针构建分开。官方 Gallery 全量回归使用原示例，每页验证一条代表性路径。单独的信号测试仅在临时镜像注入夹具。

在临时源码副本根目录先执行 `python3 porting.qemu/test_nsh_scheduler.py --instrument`，再重建 NSH 并同步 nsh、runtime.js、desktop.js 到客体。每版分别设置 D 为 before、after 的输出目录。使用同版本测试脚本。

```sh
python3 porting.qemu/test_nsh_scheduler.py --hvf --output "$D/scheduler"
python3 porting.qemu/test_nsh_scheduler_shared.py --hvf --output "$D/shared"
python3 porting.qemu/test_nsh_scheduler.py --hvf --clicks 10 --output "$D/isolated"
```

全量计时构建使用另一份干净副本，执行 [P5 计时与阶段基准步骤](NSH%20P5%20布局尾延迟与%20Render%20验收.md#复现)。Gallery 每批 4 个客体。布局按最大值判定，P95 用升序第 ⌈0.95N⌉ 项。纯动画未经过布局的帧不补零。Render 包含 JS 更新、布局、绘制及提交，不含后续合成。显示诊断启用 virt 的 VIRT_RAMFB_TRACE，使用 `test_nsh_gallery_all.py --hvf --ramfb --xwin --interact --jobs 2 --timeout 90 --output "$D/display" --pages Tailwind Animations Scroll Tree Switch`。

```sh
P=dist/nsh-xwin/p6
python3 porting.qemu/report_nsh_scheduler.py "$P/before/scheduler" "$P/after/scheduler" --output "$P/scheduler.csv" --strict
python3 porting.qemu/report_nsh_scheduler.py "$P/before/isolated" "$P/after/isolated" --output "$P/isolated.csv" --strict
python3 porting.qemu/report_nsh_stages.py "$P"
python3 porting.qemu/report_nsh_ramfb.py "$P/before/display" "$P/after/display" --output "$P/display.csv"
python3 porting.qemu/report_nsh_gallery.py "$P/after/pages"
python3 porting.qemu/report_nsh_p5.py "$P" --p6
```
