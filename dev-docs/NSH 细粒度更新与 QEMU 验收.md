# NSH 细粒度更新与 QEMU 验收

本轮针对[原生优化建议第三节](NSH%20原生优化建议.md)中的组件重执行问题。目标平台为 EwokOS 的 nsh-xwin 批量渲染路径。使用 QEMU AArch64、HVF、QuickJS、Widget++ 和 xserverd。对照组取自任务开始时的工作区，包含此前未提交的优化。[源码摘要](../dist/nsh-xwin/p0/sources.sha256)列出两版实际输入，优化前的三份源码保存在同目录的 `baseline/`。

## 实现边界

| 项目 | 实现 | 验证重点 |
| --- | --- | --- |
| P0-1 | [组件订阅](../system/xwin/apps/nsh/res/runtime.js#L15)按窗口记录 Signal 和同步 computed 的读取者。每次执行前解除旧订阅，卸载时清理定时器和依赖 | 条件读取、跨组件共享、untracked、双窗口与卸载 |
| P0-2 | [更新区域选择](../system/xwin/apps/nsh/res/runtime.js#L1114)合并多次写入，剔除已由祖先覆盖的子区域，按页面顺序执行余下区域 | 多 Signal、父子同时变化、兄弟区域共同变化 |
| P0-3 | [受控控件](../system/xwin/apps/nsh/res/runtime.js#L1575)保留原生触碰记录，即使业务回调拒绝修改，也会把受控值回写到原生控件 | Switch 联动、Slider 拖拽和拒绝修改 |
| P0-4 | [子树重放](../system/xwin/apps/nsh/res/runtime.js#L1151)保留其他区域的 JS 节点对象和状态槽，处理索引移位，同时支持函数子节点和 JSX 组件 | 节点身份、父子关系、局部与完整渲染等价 |
| P0-5 | [派生值缓存](../system/xwin/apps/nsh/res/runtime.js#L116)按需计算，跟踪派生链并合并 effect 通知 | 普通闭包捕获变化、稳定回调、显式输入、跨兄弟组件读取 |

对于同步 `computed(() => price() * rate, [rate])`，price 是自动追踪的 Signal，rate 是普通闭包变量。可选数组应列出全部非响应式输入，按 `Object.is` 比较。没有提供数组且回调身份改变时，运行时保守地重新求值。未执行的组件可以沿用缓存。异步 computed 继续使用原有异步处理。

[xprocs 的 ProcessTable](../system/xwin/apps/xprocs/res/App.tsx#L133)拥有排序状态并在内部读取分页和选中项。排序不再执行外层 App 和 CPU 卡片构造逻辑。进程采样仍由外层管理。这里同时测量了应用拆分和运行时改动。官方 Gallery TSX 保持原样。

## 重复操作的性能

每个场景、每个版本独立启动三轮，每轮预热两次，再执行 50 次。两版交错运行。每轮校验状态、交接缓冲区像素和处理次数。下表按轮计算后取三个值的中位数。计时版关闭额外的组件工作量计数。[三轮明细](../dist/nsh-xwin/p0/benchmark/comparison.txt)

| 指标 | Switch 优化前 → 后 | xprocs PID 排序优化前 → 后 |
| --- | ---: | ---: |
| 点击分派至处理返回 P50 | 13.479 → 7.078 ms | 4.962 → 4.569 ms |
| 点击分派至处理返回 P95 | 15.016 → 7.651 ms | 5.395 → 5.017 ms |
| 单轮最大处理时间的中位数 | 23.460 → 7.888 ms | 6.701 → 7.307 ms |
| 分派至 xserverd 消费更新 P50 | 17.104 → 17.118 ms | 17.073 → 17.056 ms |
| 分派至 xserverd 消费更新 P95 | 17.847 → 18.115 ms | 18.101 → 18.102 ms |
| 启动至可操作 | 2193.035 → 2159.260 ms | 160.849 → 169.943 ms |
| 主任务 CPU 采样 | 97.69% → 98.55% | 40.03% → 40.80% |
| 采样堆峰值 | 107.97 → 92.78 MiB | 27.95 → 27.80 MiB |
| 完成交互次数每秒 | 57.43 → 57.78 | 57.48 → 57.39 |

Switch 处理返回 P50 缩短 47.5%，xprocs 缩短 7.9%。两者的交接确认中位数仍约 17 ms，CPU 采样略升。xprocs 启动耗时增加 5.7%，单轮最大处理时间的中位数增加 9.0%。进程表来自每次启动后暂停的真实快照，进程内容会变化。

CPU 使用内核主任务统计窗口，可能包含启动。堆采样不含共享缓冲区。每秒交互数包含断言和采样。交接确认只表明 xserverd 已消费窗口更新，不能推断物理屏幕帧率或触摸到显示延迟。详见[测试口径](../system/xwin/apps/nsh/tests/BENCH.md)。

## 组件工作量

用独立计数版分别预热两次，再记录五次操作。根遍历、函数子节点 App 和 JSX 函数组件分别计数。保留节点按 JS 对象身份计算。

| 每次操作 | Switch 优化前 → 后 | xprocs 排序优化前 → 后 |
| --- | ---: | ---: |
| 根遍历 | 1 → 0 | 1 → 0 |
| App | 1 → 0 | 1 → 0 |
| JSX 函数组件 | 343 → 62 | 1 → 2 |
| SidebarRow | 75 → 0 | 无 |
| 保留 JS 节点 | 0 → 347 | 0 → 49 |
| 新构建 JS 节点 | 407 → 60 | 192–193 → 144 |
| 同步 computed 求值 | 1 → 0 | 0 → 0 |

Switch 同时改变 Settings、Badges、Previews 和最近操作记录。仍会重建受影响区域内部的子组件，未达到此前建议的 30 次 JSX 调用和 50 个新节点目标。xprocs 增加了 ProcessTable 与 Fragment，原来集中在 App 的普通函数调用不计入 JSX 数量。两种情况下均需另看布局、绘制描述和原生提交成本。

保留的全量路径包括尺寸变化、文本输入焦点、弹窗、部分复杂选择器、即时绘制表面和无法安全修正索引的结构变化。即使成功重放，布局参数、绘制描述和增量提交仍可能遍历全部节点。后续应单独测量这几段，避免将组件级收益外推到整帧。

## 分段计时与剩余瓶颈

另用带分段时钟的程序各测 50 次，避免把计数开销混入正式对照。两种交互的 50 次操作均从完整遍历变为局部重放。以下为各段中位数，包含该段调用的原生函数和嵌套处理。[计时结果与探针](../dist/nsh-xwin/p0/stages/results.txt)

| 阶段 | Switch 优化前 → 后 | xprocs 优化前 → 后 |
| --- | ---: | ---: |
| 遍历或重放 | 5.835 → 1.079 ms | 1.542 → 1.402 ms |
| 布局与换行 | 1.620 → 0.426 ms | 0.265 → 0.219 ms |
| 绘制描述生成 | 5.010 → 4.606 ms | 1.582 → 1.576 ms |
| 比较和提交 | 0.812 → 0.782 ms | 1.214 → 1.175 ms |
| render 总耗时 | 14.297 → 7.040 ms | 4.893 → 4.592 ms |

Switch 的遍历和渲染仍高于 1 ms 和 5 ms 的建议目标。绘制描述生成已经是最大的单独阶段。下一步应跟踪布局、裁剪、样式和变换的版本，仅在这些输入与内容均稳定时复用绘制记录，并对动画、滚动和遮挡做像素等价回归。

## Gallery 和 xprocs 实际交互

前后版本分别通过 75/75 个示例，各记录 108 次 Widget++ 命中。每页通过 QMP 操作一个代表场景，核对预期状态、原生控件事件及画面变化。Sound 用非静音 PCM 和完整写出字节数验收。此次未穷举各页全部子功能。

在其余 74 个示例中，每页只统计首次匹配预期结果的那一帧。多次按键、动画和异步响应可能经过多帧，以下总数只反映这些选定帧的工作量。

| 74 个结果帧合计 | 优化前 | 优化后 |
| --- | ---: | ---: |
| 发生根遍历的帧 | 59 | 22 |
| JSX 函数调用 | 22,376 | 10,486 |
| SidebarRow 调用 | 4,425 | 1,650 |
| 保留 JS 节点 | 5,428 | 20,617 |
| 同步 computed 求值 | 96 | 46 |
| JS 布局处理遍数 | 111 | 111 |

JSX 调用合计减少 53.1%，42 项下降、28 项持平、4 项增加。Animations 点赞从 590 次降至 21 次，Reactivity 从 293 次降至 34 次。ColorPicker 从 368 增至 425，HoverCard 从 395 增至 396，OtpInput 从 336 增至 368，Tooltip 从 381 增至 393。这四页都发生了根遍历。后续应统计局部尝试退出原因，优先减少失败后重复执行的开销。

xprocs 两版分别记录 28 个原生事件，验证采样、暂停与恢复、内存排序、PID 正反序、翻页和滚轮、核心过滤、无匹配搜索、退格纠错、查看与关闭详情、清空及历史回看。窗口最大化、还原及窄窗另行测试通过。

额外测试发现页面和控件观察器先后读取同一批提交时，会重复累计可见控件。已修正测试观察器，保留原始校验并透传动画参数。修正后单独重跑菜单选项、树节点展开收起和音量滑块连续拖拽，全部通过。滑块依次报告 60、65、70、75、80、85，释放后确认 85。键盘测试收到全部 22 个按下与释放事件。75 页前后对照使用同一份修正前的观察器，保存在 `baseline/sweep.js`。

- [完整交互报告与截图](../dist/nsh-xwin/p0/interaction/index.html)及[按页对照表](../dist/nsh-xwin/p0/interaction/after/comparison.csv)
- [逐页计数汇总及仍触发根遍历的示例](../dist/nsh-xwin/p0/interaction/metrics.txt)
- [多步控件验证](../dist/nsh-xwin/p0/extras/controls-final/controls.jsonl)及[键盘测试](../dist/nsh-xwin/p0/extras/keys.log)
- [Node 局部更新、生命周期及等价性测试](../dist/nsh-xwin/p0/node/checks.log)

### 复测入口

在两份独立的 `NSH=yes` virt 构建中分别安装对应版本的资源，确保源码与来宾镜像一致。在仓库根目录执行以下命令。Apple Silicon 可使用 HVF，其他环境移除该参数。性能计时应与并发回归分开。

```sh
python3 porting.qemu/test_nsh_gallery_all.py --hvf --interact --xwin --work-counts --jobs 8 --timeout 75 --output /tmp/nsh-pages
python3 porting.qemu/report_nsh_gallery.py /tmp/nsh-pages
python3 porting.qemu/test_nsh_gallery_controls.py --hvf --output /tmp/nsh-controls
python3 porting.qemu/test_nsh_keys.py --hvf --log /tmp/nsh-keys.log
python3 porting.qemu/test_xprocs_nsh.py --hvf --output /tmp/xprocs
python3 porting.qemu/test_xprocs_nsh.py --hvf --layout --output /tmp/xprocs-layout
```
