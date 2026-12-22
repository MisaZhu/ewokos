# NSH P4 端到端增量布局与 QEMU 验收

[76 项交互对照](../dist/nsh-xwin/p4/index.html) · [逐项 CSV](../dist/nsh-xwin/p4/layout.csv) · [全部布局样本](../dist/nsh-xwin/p4/layout-frames.csv) · [重复操作](../dist/nsh-xwin/p4/stages.csv) · [Gallery 逐页证据](../dist/nsh-xwin/p4/after/pages/index.html)

## 验收结论

**在本次 QEMU 对照中，布局 P95 达到 1.5 ms 目标。** 优化前后 Gallery 各通过 75/75，每版记录 108 次原生命中。xprocs 两版均完成混合操作。这里衡量布局阶段，屏幕响应和完整 Render 需要分别解读。

| 布局样本 | 样本数，旧 → 新 | 旧版 P95，ms | 新版 P95，ms | 超过 1.5 ms，旧 → 新 |
|---|---:|---:|---:|---:|
| Gallery 命中前 | 542 → 545 | 4.191 | 1.435 | 139 → 23 |
| Gallery 交互区间 | 156 → 160 | 3.463 | 1.036 | 49 → 2 |
| Gallery 每页结果帧 | 74 → 74 | 4.495 | 1.389 | 39 → 2 |
| xprocs 首次输入前 | 6 → 6 | 2.656 | 0.746 | 1 → 0 |
| xprocs 输入后 | 38 → 38 | 1.726 | 0.791 | 5 → 0 |

结果帧是交互样本的子集。74 页中 70 页更快，跨页 P95 降低 69.1%。布局调用仍为 93 次，送往 Rust 的行数从 44,418 降到 6,166，输出矩形从 44,418 降到 7,067。新版采样没有补丁拒绝或原生场景全量重建。首次创建、局部替换和 JS 全表比较另计。详细口径见[原始汇总](../dist/nsh-xwin/p4/layout-summary.csv)。

| 代表性交互 | 旧 → 新，ms | 提交行数，旧 → 新 |
|---|---:|---:|
| Text 点击普通文本 | 2.876 → 0.550 | 1,040 → 2 |
| Styles 关闭交互 | 5.919 → 0.508 | 1,660 → 7 |
| Scroll 缩放到 3 倍 | 4.495 → 2.227 | 1,742 → 2 |
| Tree 展开目录显示 compose.rs | 5.351 → 1.938 | 1,632 → 1,006 |

Scroll 和 Tree 仍超标。前者更新两条输入后返回 242 个矩形，后者出现 972 次节点移动。下一步可分别缩小变换影响范围、按稳定键复用连续移位区间。另有四页单次结果变慢，Animations 从 276 增至 415 µs，Image 从 45 增至 86 µs，Terminal 从 4 增至 5 µs，Video 从 44 增至 46 µs。这四页两版都没有原生布局提交。启动组最大样本仍达 7.312 ms。

65 页结果截图哈希相同。Animations、DataTable、Progress、Reactivity、Shader、Standard APIs、Stocks、Tailwind、URL scheme、Video 的截图有差异，交互状态均通过，未据此认定像素完全一致。DataTable 两版均跳至 Tesla 500000，Tailwind 显示 Pressed 1×，Video 播放到 0:01。Sound 两版均输出 6,474 帧、25,896 字节，峰值 7,189。

## xprocs 与重复交互

[xprocs 操作日志](../dist/nsh-xwin/p4/after/xp.log)记录了实时采样、暂停与恢复、内存排序、PID 正反排序、翻页、滚轮、核心筛选、输入错误后退格、搜索 xserverd、打开与关闭详情、清空和历史游标切换。两版各 38 个输入后样本，布局 P95 从 1.726 降至 0.791 ms，超过 1.5 ms 的样本从 5 个降至 0 个。原生布局调用仍为 29 次，提交行数从 4,674 降至 1,924，输出矩形从 4,674 降至 1,907。求解 P95 约 0.139 ms，变化很小。

| 重复操作，每版各 150 次 | Switch 旧版 | Switch 新版 | xprocs 排序旧版 | xprocs 排序新版 |
|---|---:|---:|---:|---:|
| 布局 P50，ms | 0.481 | 0.309 | 0.221 | 0.079 |
| 布局 P95，ms | 0.723 | 0.438 | 0.275 | 0.099 |
| 总 Render P95，ms | 5.610 | 5.238 | 4.119 | 4.451 |
| 启动，ms | 2,210 | 2,305 | 164 | 178 |
| 采样堆峰值，MiB | 78.84 | 79.58 | 26.83 | 27.63 |
| CPU 窗口采样，% | 96.19 | 96.75 | 37.38 | 40.13 |
| 每秒完成操作数 | 60.01 | 59.98 | 60.02 | 60.03 |

两项重复操作原本就有快照命中，布局 P95 分别再降 39.4% 和 64.0%。xprocs 排序的总 Render P95 上升 8.1%，组件访问阶段 P95 从 1.502 增至 1.875 ms。需要单独测量布局身份生成和 Map 分配的开销，不能把各阶段 P95 相加。新版第一轮与排障客体短时重叠，[逐轮数据](../dist/nsh-xwin/p4/stage-runs.csv)可用于识别宿主调度影响。以上数据带阶段插桩，仅用于同口径比较。

### 暂停崩溃的回归

初版点击暂停会从 195 个节点变为 193 个。图标删除最后两个绝对定位子节点后，容器变为叶子。Taffy 0.16 的取整遍历仍读取缓存的子节点，触发 [Rust panic](../dist/nsh-xwin/p4/diagnostics/panic.log)。现在仅在变为叶子且仍有此类缓存时替换该节点的 NodeId，保留稳定键及上次边界。专项测试连续三次增删并对照全新树，检查根和兄弟身份不变。失败日志独立保存，不纳入修复版统计。

## 实现与边界

| 任务 | 实现 | 验收关注点 |
|---|---|---|
| P4-1 分段观测 | 在隔离副本中用客体纳秒时钟记录布局总时长、输入、求解、输出、节点增删移动、重建、测量及拒绝数。生产版不打印逐帧日志 | 旧版缺少结构操作计数，表中对应零值代表未采集 |
| P4-2 增量输入 | 固定区间与已确认的原生快照同步时，仅比较修改区间。小补丁用 Float64Array，每条包含槽位、稳定键和 29 个输入。大区间或结构变更由 C 比较行引用和数值 | 只有普通紧密数值数组走 QuickJS 快速读写。混合类型、访问器等走通用路径 |
| P4-3 几何差量 | Rust 比较绝对坐标，连同受影响的兄弟、后代和移位节点回传。密集路径复用未变化的坐标对象，稀疏路径只发槽位与矩形 | 父节点移动即使子节点局部坐标不变也需要更新。不同步时重发当前遍 |
| P4-4 两遍布局 | 初测和换行各持独立场景及输入快照。按可用宽度、文本、字号与行数限制复用换行结果 | 第二遍消失时恢复第一遍几何。JS 交替快照命中不推进原生基线 |
| P4-5 结构变化 | 组件键与逻辑父级生成布局身份，绘制仍用紧密槽位。按键复用 NodeId，先断开有变化的子列表再连接 | 无显式键的同级项沿用位置语义。插入、删除、换父、重排与从头建树对照 |
| P4-6 窗口隔离 | 按 12 个窗口槽位惰性分配，每窗最多两棵树，关闭只释放对应槽位，进程退出统一清理 | 子窗口关闭并重用窗口号，主窗口继续增量更新 |
| P4-7 滚动与动画 | 单纯偏移更新裁剪、绘制和命中，纯变换及透明度动画沿用已有几何 | 虚拟列表、滚动回调、离屏时钟、结构选择器及弹层等保留正常更新。缩放可能改变布局 |

[JS 更新与换行](../system/xwin/apps/nsh/res/runtime.js) · [桥接](../system/xwin/apps/nsh/bridge.c) · [QuickJS](../system/xwin/apps/nsh/qjs/quickjs.c) · [Taffy 场景](../system/xwin/apps/nsh/rust/ffi.rs)

增量传输没有消除所有线性工作。结构变化时仍要对键排序、比较子列表，槽位整体后移可能产生大量输出。原生求解之后仍按父先子后遍历布局以更新绝对坐标。密集路径会检查行表并创建结果数组。输入行数表示实际提交给 Rust 的记录数，不等于 JS 或 C 访问的节点数。

## 统计口径与复现

两版来自本次修改前冻结的工作区和最终源码。采用 AArch64 virt、QEMU HVF、相同内核、xserverd 和应用资源。每页在独立客体中通过 nsh-xwin 运行官方 TSX，每次四个并发实例。对比 [旧版哈希](../dist/nsh-xwin/p4/before/hashes.txt) 和 [新版哈希](../dist/nsh-xwin/p4/after/hashes.txt)。插桩与生产二进制分别记录。

- 布局计时从调用首次布局之前开始，到 JS 换行及必要的第二遍结束。包含快照比较、编解码、Taffy 与回写。组件执行、前置文本测量、选择器、绘制、Widget++ 提交和显示扫描在区间外。完全绕开该区间的帧不补零。
- Gallery 使用首次 NSH_HIT 到首次 NSH_RESULT 之间的样本。结果帧取区间内最后一次布局，每页最多一个，跨页计算 P95。全部交互样本另计。启动组包含命中前的初始展示、异步加载和刷新。Sound 校验原生事件与非静音立体声 PCM，没有对应结果帧。
- xprocs 按首个输入事件前后分组，输入后包含后续定时刷新。另在两个应用各执行三轮 50 次连续操作，按每轮最后 50 条有效 AUDIT batch 合并统计。P95 取升序第 ceil(0.95 × N) 项。微基准吞吐、堆峰值、启动耗时取三轮指标中位数，不能据此推断屏幕刷新率或 RSS。
- 每页测试覆盖一个代表性交互路径。按原生控件命中、预期内容或输出断言判定成功。截图哈希用于排查差异，动态内容可能随时间变化。QEMU 调度会影响尾延迟，单页的一次观察无法代表该页长期分布。

在各版本的临时源码副本中执行 [nsh_layout_probe.py](../porting.qemu/nsh_layout_probe.py)，重建 NSH，将二进制和配套 runtime.js 一起放入该副本的客体文件树。生产树不要运行插桩。对 before 和 after 分别运行以下命令，目录变量 D 指向对应结果目录。

```sh
python3 porting.qemu/test_nsh_gallery_all.py --hvf --xwin --interact --jobs 4 --timeout 95 --output "$D/pages" >"$D/pages.log" 2>&1
python3 porting.qemu/test_xprocs_nsh.py --hvf --output "$D/xp" >"$D/xp.log" 2>&1
```

用未插桩源码按 [Render stages](../system/xwin/apps/nsh/tests/BENCH.md#render-stages) 构建阶段基准，三轮分别输出至 D 下的 stage1、stage2、stage3。两版都完成后运行以下命令重建报告。

```sh
P=dist/nsh-xwin/p4
python3 porting.qemu/report_nsh_layout.py "$P"
python3 porting.qemu/report_nsh_stages.py "$P"
python3 porting.qemu/report_nsh_gallery.py "$P/after/pages"
python3 porting.qemu/report_nsh_layout_html.py "$P"
```

## 独立回归与构建产物

- [Rust](../dist/nsh-xwin/p4/after/rusttests.log) 58 项通过，1 项基准默认忽略。[Node](../dist/nsh-xwin/p4/after/node.log) 24 项通过，包含 1,000 帧几何与换行压力测试、纯动画零额外布局提交、滚动命中与窗口号复用。统计脚本 5 项单测通过。
- 未插桩的 AArch64 virt 版本在 QEMU 通过 [ABI 与异常恢复](../dist/nsh-xwin/p4/after/abi.log)、[22 次按键](../dist/nsh-xwin/p4/after/keys.out)、[菜单、树、滑块](../dist/nsh-xwin/p4/after/controls.log)、[多窗口、托盘与全局快捷键](../dist/nsh-xwin/p4/after/windows.log) 以及 [xprocs 最大化、还原与窄窗口](../dist/nsh-xwin/p4/after/layout.log)。
- [运行文件](../dist/nsh-xwin/p4/release/apps/nsh/nsh) 与 [runtime.js](../dist/nsh-xwin/p4/release/apps/nsh/res/runtime.js) 为配套更新，依赖已有 NSH 应用资源。[构建哈希](../dist/nsh-xwin/p4/after/production.txt) 可供复核。未改动 Gaokun3 或其显示配置。
