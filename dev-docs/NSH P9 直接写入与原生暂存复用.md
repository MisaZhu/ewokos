# NSH P9 直接写入与原生暂存复用

[交互对照](../dist/nsh-xwin/p9/p9.html) · [逐帧数据](../dist/nsh-xwin/p9/p9-frames.csv) · [分组统计](../dist/nsh-xwin/p9/p9-summary.csv) · [命令与复用计数](../dist/nsh-xwin/p9/commands.csv) · [连续操作](../dist/nsh-xwin/p9/stages.csv) · [反序复测](../dist/nsh-xwin/p9/reverse/stages.csv)

## 连续排序和切换

P9 两轮合计 600 帧、28,350 条命令全部直接提交。计时区间内观察快照数、命令暂存扩容次数、持久槽扩容次数均为零。xprocs 和 Switch 预热后的暂存容量分别为 54 KiB、92 KiB。窗口堆峰值中位数分别下降 80 KiB 和约 1.1 MiB。

以下按 P8 → P9 列出各轮 150 次操作的 P95，单位 ms。反序轮先运行 P9。

| 应用与顺序 | 提交 | 绘制准备＋提交 | Render | Render 超过 5 ms |
|---|---:|---:|---:|---:|
| xprocs 正序 | 1.571 → 1.144 | 2.251 → 2.036 | 3.296 → 2.994 | 0 → 0 |
| xprocs 反序 | 1.280 → 1.206 | 1.916 → 2.142 | 2.868 → 3.200 | 0 → 2 |
| Switch 正序 | 0.329 → 0.252 | 1.958 → 2.225 | 3.352 → 3.830 | 1 → 3 |
| Switch 反序 | 0.534 → 0.464 | 1.955 → 2.269 | 3.297 → 3.591 | 0 → 3 |

两轮的提交 P95 均下降。xprocs 的整帧收益没有稳定复现，Switch 计入绘制准备后两轮均回退。窗口 CPU 中位数，xprocs 两轮分别为 39.99% → 39.61%、40.22% → 39.50%，Switch 为 97.46% → 98.24%、98.21% → 98.58%。两组事件消费 P95 的三轮中位数变化均不足 0.1 ms。下一步应单独测量直接路径中逐属性比较、槽位更新和绘制列表构建，优先定位 Switch 的可复现回退。

## 功能与存储

两版均通过 Gallery 75/75。Sound 验证音频写入，其余 74 页的结果重绘均命中直接写入。操作目标和预期相同。Collapsing header 长按时，P8 收到 6 次滚动，P9 收到 5 次，均命中同一个 Scroll 并收起到 44 px。URL scheme 和 Standard APIs 的动态返回值不同。Shader、DataTable、Progress、Stocks、Tailwind、Animations、Collapsing header、URL scheme 和 Standard APIs 的结果采样哈希不同。每页代表性操作通过，未验证所有分支或逐像素等价。

74 个结果帧中有 12 页发生持久槽扩容，合计新增 26 块。AI Chat 同时有一次暂存扩容。Tree 的 20 次开合提交 10,131 条记录，Scroll 的 20 次缩放提交 4,860 条记录，两个序列的暂存区和槽位均未扩容。xprocs 混合操作覆盖暂停恢复、PID 和内存排序、搜索清空、滚动、翻页、核心过滤、详情和历史。P8、P9 分别采样 15 和 14 次，均有 32 个进程。

## QEMU 性能

表内均为 P8 → P9 的 P95，单位 ms。交互期包含异步帧，每页结果只取对应的结果帧。

| 场景 | 帧数 | 布局 | 提交 | 绘制准备＋提交 | Render |
|---|---:|---:|---:|---:|---:|
| Gallery 启动 | 489 → 475 | 1.344 → 1.456 | 11.623 → 9.975 | 13.794 → 14.324 | 27.168 → 27.780 |
| Gallery 交互 | 139 → 141 | 1.101 → 1.162 | 5.266 → 4.958 | 10.578 → 9.796 | 15.580 → 12.601 |
| Gallery 结果 | 74 → 74 | 1.229 → 1.324 | 3.334 → 2.279 | 10.883 → 11.110 | 16.589 → 16.894 |
| Tree 开合 | 20 → 20 | 2.785 → 4.437 | 4.573 → 2.237 | 9.667 → 10.086 | 19.536 → 20.134 |
| Scroll 缩放 | 20 → 20 | 2.701 → 2.212 | 2.871 → 1.579 | 13.183 → 13.087 | 21.298 → 20.433 |
| xprocs 混合操作 | 37 → 36 | 0.620 → 0.658 | 5.428 → 5.536 | 9.589 → 10.577 | 16.685 → 17.901 |

本轮 Gallery 交互的 Render P95 降低约 19%，但 141 帧中仍有 97 帧超过 5 ms。Tree 和 Scroll 共 40 帧均超过 5 ms，分别有 18 和 13 帧布局超过 1.5 ms。Tree 的提交时间明显下降，计入提前执行的编码后合计时间略升。布局和组件执行仍值得优先跟踪。

P9 [xprocs 原始日志](../dist/nsh-xwin/p9/after/xp/serial.log) 的第 35 帧耗时 190.952 ms，遍历阶段 188.317 ms，绘制准备 1.614 ms，提交 0.730 ms。该样本保留在原始统计中。阶段计时包含被抢占的时间，单凭此记录无法区分组件计算、GC 或调度等待。

[单独复测 xprocs](../dist/nsh-xwin/p9/after/xp-check/serial.log) 通过同一组交互，采样 14 次、32 个进程，全部 Render 记录最大值为 17.680 ms。未复现 190 ms 长帧，原因仍未确定。复测未混入配对统计。

## 实现与边界

[运行时](../system/xwin/apps/nsh/res/runtime.js) 在宿主同时提供直接提交、二进制命令和稀疏更新能力时启用新路径。绘制一个控件时，立即与该位置的保留记录比较，并将 ID、掩码、变化的数值和引用写入 P8 缓冲区。常规提交只补齐头部和长度。生产路径省掉原先每次生成的 15 项元组、收集变化元组的数组和第二遍对这些元组的编码。

保留记录会跨帧复用。移位时若后续节点还要读取旧记录，会为当前位置另建记录。动画在覆盖裁剪框前记录变化，失败时丢弃不完整基线。宿主缓存失效会从保留记录重新发全帧。旧宿主仍可走原有路径。测试观察器调用 `snapshot()` 才会重建变化行，`snapshot(true)` 重建整帧，须在下一次写入前读取。

[原生端](../system/xwin/apps/nsh/widgets.cpp) 由原有防重入保护串行使用命令快照和连续解码区，按容量翻倍扩展。保留对有效命令区的一次复制，防止读取 JS 引用时源缓冲被篡改或分离。解码失败释放尚未转交的引用。每个窗口按 32 个槽位一块扩容，树缩小时释放多余引用并保留空块，销毁缓存时释放块，关闭运行时释放暂存区。

这里的零扩容仅指预热后命令快照、解码区和持久槽位。JS 绘制描述、首次出现的控件、复杂多行绘制数据和 Widget++ 其他对象仍可能分配，暂存容量会保留到运行时关闭。旧版测试观察器若直接遍历提交参数，需要像 [Gallery](../system/xwin/apps/nsh/tests/sweep.js) 和 [xprocs](../porting.qemu/test_xprocs_nsh.py) 一样按需获取快照。

## 验证口径

使用 AArch64 QEMU HVF，基线为本次改动前的 P8 工作区。每版各自构建，使用相同内核、显示服务和 xprocs TSX。两版的 xprocs 状态核对均移至计时结束后。Gallery 采用 4 个并发客体，每页一条代表性操作，观察器在计时后获取数据。连续基准另用阶段计时构建，按版本顺序 P8、P9 和反序 P9、P8，各做三轮，每轮排序和切换各 50 次。

直接写入把部分编码工作从提交阶段提前到绘制准备阶段。报告先在每帧内把两段时间相加，再对样本取分位数。单独的提交降幅不能解释为整体收益。窗口 CPU 与堆峰值取同组三轮中位数。基准吞吐不等同于屏幕显示帧率。

[直接写入差分测试](../system/xwin/apps/nsh/tests/widget-direct.js) 比较新旧命令字、引用和观察结果，覆盖空更新、中文、表情、结构增删和失效重试。[原生 ABI 测试](../porting.qemu/test_nsh_sparse.py) 在 137 个和 2 个槽之间反复切换，检验预热后扩容次数及错误包恢复。

另通过 [29 项 Node 测试和直接模式的时钟、槽位移动检查](../dist/nsh-xwin/p9/qa/node.log)、4 项报告测试、[QEMU 协议检查](../dist/nsh-xwin/p9/qa/abi.out)、[22 项键盘检查](../dist/nsh-xwin/p9/qa/keys.out)、[菜单、树、滑块](../dist/nsh-xwin/p9/qa/controls.log)、[窗口、托盘和快捷键](../dist/nsh-xwin/p9/qa/windows.log)、[xprocs 布局](../dist/nsh-xwin/p9/qa/layout.log)、[独立 TSX 功能](../dist/nsh-xwin/p9/qa/custom.log) 和 [6 次双区域更新](../dist/nsh-xwin/p9/qa/regions.log)。

## 复测

在 NSH 应用目录运行以下测试。连续基准使用 `tests/bench.mk` 的 `BENCH_TRACE=stages` 构建和 `tests/bench_qemu.py --hvf --order batch-only --repeats 50`，传入对应的二进制和输出目录。

```sh
node tests/widget-direct.js
node tests/quiet-clock.js --direct
node tests/layout-retained.js --direct
```

在独立镜像副本的仓库根目录使用普通构建测试 ABI。Gallery、Tree、Scroll 和 xprocs 按 [P8 复测方法](NSH%20P8%20二进制命令缓冲与%20QEMU%20验收.md) 加入布局探针并重新构建。整理两版数据后运行汇总脚本。

```sh
python3 porting.qemu/test_nsh_sparse.py --direct --hvf --log abi.log
python3 porting.qemu/test_nsh_p5_reports.py
P=dist/nsh-xwin/p9
python3 porting.qemu/report_nsh_stages.py "$P"
python3 porting.qemu/report_nsh_stages.py "$P/reverse"
python3 porting.qemu/report_nsh_gallery.py "$P/before/pages"
python3 porting.qemu/report_nsh_gallery.py "$P/after/pages"
python3 porting.qemu/report_nsh_p5.py "$P" --p9
```
