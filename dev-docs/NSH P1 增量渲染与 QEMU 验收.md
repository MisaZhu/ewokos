# NSH P1 增量渲染与 QEMU 验收

2026-12-21，EwokOS AArch64 virt，QEMU HVF，QuickJS、Taffy、Widget++ 和 xserverd。基线为本次改动前的 [P0 工作区](NSH%20细粒度更新与%20QEMU%20验收.md)，保留官方 Gallery TSX 和 xprocs App.tsx。使用两套独立构建和相同交互脚本。可查阅[生产代码差异](../dist/nsh-xwin/p1/p0-p1.patch)、[逐页操作和画面](../dist/nsh-xwin/p1/interaction/index.html)及[交互和工作量对照表](../dist/nsh-xwin/p1/interaction/after/comparison.csv)。

## 改动范围

- **局部重放**　将根级浮层、焦点和滚动更新关联到对应组件。合并不重叠区域，依文档顺序重放，重建输入索引并修正节点位置。即时绘制控件也可以局部执行组件。根依赖失效、窗口改变和无法可靠定位的结构变化仍保留完整路径。
- **两阶段布局**　比较局部区域的布局输入，分别判断初次尺寸和文本换行后的布局能否复用。Rust 端保留 Taffy 树和节点 ID，仅在样式或测量上下文变化时更新节点。父子关系变化或节点减少时重建，切换渲染面时清理。布局桥调用次数与 Taffy 内部重新计算的节点数分开看。
- **绘制描述**　按节点复用控件描述，检查父链、几何、裁剪、焦点、动效和文本行。新增回归覆盖同一外框内换行变化。Canvas 继续执行动态回调，复用相同矩形和 SVG 片段。限制颜色缓存大小，减少临时数组和闭包。
- **原生提交**　协商 nativeXwinSparse 能力后，仅传更改行。拓扑稳定时原位更新，其他情况结合保留记录重建顺序。校验异常索引和缓存状态，旧宿主和失效路径仍可全量同步。原有时钟动画通道保留。局部更新仍有线性扫描和原生损伤判定成本。

## 为什么还要修复一次长帧

初版 P1 的 xprocs 排序每隔约 8 帧出现长帧。局部重放中的递归闭包通过索引转换函数保留了上一帧节点树，QuickJS 需要周期性回收循环引用。将递归移到独立函数，显式传参，保持自动 GC 和 64 MiB 限额不变。隔离诊断中，修复前 60 次操作触发 8 次自动回收，修复后 100 次操作未触发自动回收。采样不含启动，[诊断日志和探针](../dist/nsh-xwin/p1/gc-evidence/)单独保存，未进入正式计时版本。

## 功能验收

QMP 向来宾发送鼠标或键盘输入，检查原生控件命中和交互后的预期响应，另存操作前后画面及内容区像素摘要。P0 和 P1 各通过 75/75 项，分别记录 108 次命中。每个示例选取一个代表场景，未穷举全部控件和分支。Sound 检查非静音 PCM 输出，未接物理扬声器。其余 74 项各取首次观测到预期响应的一帧计数，多步交互的中间帧未计入。动画和时间相关页面不要求跨版本像素完全相同。

| 74 个结果帧合计 | P0 | P1 |
|---|---:|---:|
| 根遍历 / App 调用 | 22 / 22 | 0 / 0 |
| SidebarRow 调用 | 1,650 | 0 |
| 函数组件 JSX 调用 | 10,463 | 3,074 |
| 同一 JS 对象复用 | 20,679 | 29,385 |
| computed 求值 | 46 | 28 |
| JS 布局阶段次数（含缓存） | 111 | 111 |

22 个场景的 JSX 调用下降，其余 52 个持平。解决回退的场景为 Collapsing header、ColorPicker、Command、Editor、HoverCard、Input、Keyboard、OtpInput、Physics、Plot、RichEditor、Scroll、Shader、Storage、System、Tabs、Terminal、Toggle、Toolbar、Tooltip、Video 和 WebView。示例 Input 从 740 次降到 34 次。

P1 在 63 个结果帧调用布局桥共 93 次，首次布局缓存命中 9 帧。59 帧合计复用 15,272 条绘制描述。69 帧采用稀疏提交，共传 4,945 / 33,068 行，省去 85.0% 的行，其中 22 帧原位更新。WebView、Shader、Video、Plot 和 Terminal 保留即时绘制路径。行数不等于字节数或 GPU 工作量。独立的 Switch 稳态 5 次操作共提交 60 行、保留 1,980 行，布局桥调用 0 次。三种渲染模式的开关像素摘要均为 d018b72d 和 cb8c1ec1。

[xprocs 交互日志](../dist/nsh-xwin/p1/interaction/after-xprocs.log)记录 14 次采样、32 个进程、28 次控件事件。验证切换视图、PID 双向排序、内存排序、暂停恢复、翻页、滚轮、核筛选、搜索与退格、详情开关和历史更新，另测[最大化、还原与窄窗口](../dist/nsh-xwin/p1/interaction/after-layout.log)。44 个批处理帧包含 43 个稀疏帧，24 帧原位更新。

[附加回归](../dist/nsh-xwin/p1/finalextra/)覆盖 Menu、Tree、Slider、Windows、Tray、Global shortcut、22 项键盘检查以及稀疏提交异常输入和缓存恢复。[Node 测试](../dist/nsh-xwin/p1/node/checks.log)通过 22 组，Tailwind、Animations 各 8 次局部更新与完整重放一致。[Rust 测试](../dist/nsh-xwin/p1/rust-tests.log)通过 55 项，1 项基准默认忽略。

## 性能测量方法

功能回归结束后独占运行 QEMU 基准。对 Gallery Switch 连续切换和 xprocs 暂停后按 PID 双向排序，每个版本、每个场景分别进行三轮，每轮预热后计 50 次。P0 和 P1 按 AB、BA、AB 顺序交错。每次核验控件状态或排序结果。75 页的单次交互计数用于比较执行量，只有上述两个场景做了重复耗时采样。

[Render 分段计时](../dist/nsh-xwin/p1/stages/results.txt)使用来宾时钟，覆盖 render 入口到 flushDerived 完成，包括 Widget++ 提交。按 150 次样本合并统计，中位数取中间两项平均，P95 取升序第 143 项。另用[无探针基准](../dist/nsh-xwin/p1/benchmark/comparison.txt)测量事件派发返回和 xserverd 消费确认，取三轮各项指标的中位数。两批数据独立采集。CPU 为包含启动影响的进程统计窗口，堆峰值不是 RSS，吞吐量和消费确认均不能证明屏幕实际显示帧率。

### Render 结果

| 交互 | 中位数 ms | P95 ms | 最慢 ms | ≤ 5 ms |
|---|---:|---:|---:|---:|
| Switch | 7.163 → 4.258 | 8.598 → 4.927 | 19.654 → 5.376 | 0 → 146 / 150 |
| xprocs PID 排序 | 4.348 → 3.503 | 6.217 → 3.916 | 11.836 → 4.314 | 134 → 150 / 150 |

两个场景的 P95 都低于 5 ms。Switch 还有 4 次超标，分别为 5.044、5.109、5.270 和 5.376 ms。峰值帧的组件访问、布局和绘制准备分别耗时 1.503、0.642 和 2.520 ms。要继续压低最慢帧，优先减少未改变区域的遍历和绘制准备，再检查提交波动。

| 分段中位数，μs | 组件访问 | 布局及换行 | 绘制准备 | Widget++ 提交 |
|---|---:|---:|---:|---:|
| Switch | 1,136.5 → 1,177.5 | 414 → 439 | 4,579 → 1,961.5 | 810 → 475 |
| xprocs | 1,179 → 1,180.5 | 211 → 222 | 1,560 → 858.5 | 1,159 → 1,015.5 |

主要收益来自绘制描述复用和原生提交。两个稳态场景原先已有布局缓存，布局阶段中位数略增。不能据此推断动态布局已提速。各段单独取中位数，直接相加不会得到总耗时中位数。

P0 已用空位表示不变行，P1 将带空位的整长数组改为紧凑的变更行列表。上文的 85.0% 是稀疏帧省去的数组槽位占比。以 Switch 的 5 次稳态操作为例，两版的有效变更行都是 60，P1 省去了传递和检查 1,980 个占位的工作。

### 无探针交互基准

| 三轮中位数 | Switch | xprocs |
|---|---:|---:|
| 派发返回 P50，ms | 7.226 → 3.888 | 4.508 → 3.574 |
| 派发返回 P95，ms | 8.013 → 4.468 | 5.216 → 4.091 |
| 消费确认 P50，ms | 17.125 → 17.078 | 17.052 → 17.064 |
| 消费确认 P95，ms | 18.116 → 18.199 | 18.116 → 18.120 |
| 启动，ms | 2,140.727 → 2,122.956 | 166.620 → 164.489 |
| CPU 窗口均值 | 98.36% → 98.64% | 40.89% → 40.56% |
| 进程堆峰值，字节 | 97,288,192 → 82,411,520 | 29,147,136 → 28,147,712 |
| 每秒完成操作 | 57.93 → 58.21 | 57.46 → 57.48 |

派发返回中位数分别下降 46.2% 和 20.7%，堆峰值分别下降 15.3% 和 3.4%。消费确认仍约 17 ms，CPU 和吞吐变化很小。若目标是进一步降低实际显示延迟，需要单独测量 xserverd 的消费、合成和翻页时间。

## 复测

在已构建 NSH=yes 的 AArch64 virt 环境中，同步来宾二进制和应用资源。先在仓库根目录运行以下命令。并发回归结束后再按 [BENCH.md](../system/xwin/apps/nsh/tests/BENCH.md) 分别构建默认、count 和 stages 三种程序，分别用于交互延迟、工作量和 Render 分段。分段日志取每个成功进程的最后 50 条 AUDIT batch，末列单位为 μs。

```sh
python3 porting.qemu/test_nsh_gallery_all.py --hvf --xwin --interact --work-counts --jobs 8 --timeout 75 --output /tmp/nsh-p1-pages
python3 porting.qemu/report_nsh_gallery.py /tmp/nsh-p1-pages
python3 porting.qemu/test_xprocs_nsh.py --hvf --output /tmp/nsh-p1-xprocs
python3 porting.qemu/test_xprocs_nsh.py --hvf --layout --output /tmp/nsh-p1-layout
python3 porting.qemu/test_nsh_gallery_controls.py --hvf --output /tmp/nsh-p1-controls
python3 porting.qemu/test_nsh_desktop.py --hvf --output /tmp/nsh-p1-desktop
python3 porting.qemu/test_nsh_keys.py --hvf --log /tmp/nsh-p1-keys.log
python3 porting.qemu/test_nsh_sparse.py --hvf --log /tmp/nsh-p1-sparse.log
```
