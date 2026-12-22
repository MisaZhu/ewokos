# NSH P7 多矩形局部刷新与 QEMU 验收

[逐项对照](../dist/nsh-xwin/p7/p7.html) · [逐帧数据](../dist/nsh-xwin/p7/p7-frames.csv) · [分组统计](../dist/nsh-xwin/p7/p7-summary.csv) · [复制及合成](../dist/nsh-xwin/p7/damage.csv) · [连续操作基准](../dist/nsh-xwin/p7/stages.csv) · [显示采样](../dist/nsh-xwin/p7/display.csv)

## 验收结论

两版 Gallery 均通过 75/75，108 次原生控件命中和操作一致。URL scheme 及 Standard APIs 的时间戳、UUID 等动态返回值不同。Shader、Video、DataTable、Progress、Stocks、Animations、URL scheme 和 Standard APIs 的交互后截图哈希不同。每页一条代表性操作，不声称所有 API 分支和像素均等价。两次 xprocs 各完成 14 次采样、32 个进程的暂停、恢复、内存及 PID 排序、搜索与清空、滚轮与翻页、核心过滤、详情和历史验证。

本次 P6 → P7 配对结果，时间单位为 ms。页面异步活动影响帧数，不能把帧数变化等同于去重收益。Gallery 每页结果只取一帧，分位数反映跨页面分布。

| 场景 | 帧数 | 布局 P95 | 布局最大值 | Render P95 |
|---|---:|---:|---:|---:|
| Gallery 启动 | 487 → 487 | 1.364 → 1.343 | 5.496 → 5.007 | 27.464 → 26.499 |
| Gallery 交互 | 142 → 139 | 1.019 → 0.994 | 1.815 → 1.707 | 13.903 → 16.278 |
| Gallery 每页结果 | 74 → 74 | 1.329 → 1.376 | 1.815 → 1.707 | 16.122 → 17.167 |
| Tree 连续开合 | 20 → 20 | 2.131 → 4.068 | 2.544 → 4.620 | 18.576 → 18.906 |
| Scroll 连续缩放 | 20 → 20 | 2.500 → 1.974 | 3.765 → 2.006 | 21.157 → 21.012 |
| xprocs 混合交互 | 36 → 36 | 0.638 → 0.675 | 0.695 → 0.701 | 15.371 → 15.406 |
| xprocs 连续排序 | 150 → 150 | 0.050 → 0.046 | 0.093 → 0.379 | 2.927 → 3.157 |
| Switch 连续切换 | 150 → 150 | 0.292 → 0.423 | 0.611 → 0.467 | 4.179 → 3.592 |

Gallery 交互有 2 帧布局超过 1.5 ms，分别在 Keyboard 和 Scroll。139 帧中有 92 帧 Render 超过 5 ms。Keyboard 最长 29.369 ms，其中绘制为 20.853 ms。Tree 和 Scroll 连续操作中，分别有 16 和 10 帧布局超限，40 帧 Render 全部超限。xprocs 混合操作中 33/36 帧 Render 超限。排序与 Switch 基准的 P7 样本均未超过 5 ms，窗口 CPU 三轮中位数分别为 39.67% → 40.39%、98.55% → 98.52%。单个阶段分位数不可相加。

56 个 Gallery 结果帧报告了多矩形。Widget++ 记录的 16,025,528 个脏像素比同帧外接矩形合计 31,060,311 个像素少约 48.4%。这是 P7 帧内的面积对照，不是版本间显示流量对照。P6 的部分采样与短时诊断任务重叠，两版宿主调度存在波动，小幅变化不作稳定提速结论。

### 连续操作复测

其他客体退出后，先运行 P7 再运行 P6，每页再做 20 次操作。[两轮原始统计](../dist/nsh-xwin/p7/reverse.csv) 使用同一目标和计时方式。

| 场景 | 反序布局 P95 ms | 合并 40 次布局 P95 ms | 合并 40 次 Render P95 ms | 布局超限次数 |
|---|---:|---:|---:|---:|
| Tree | 2.643 → 3.019 | 2.544 → 4.068 | 18.854 → 18.950 | 17 → 29 |
| Scroll | 2.273 → 2.278 | 2.355 → 2.135 | 20.633 → 21.061 | 22 → 22 |

Tree 两轮布局 P95 都有回退。四组中最慢两帧均为首次展开和首次收起。各组 20 次共触发 4 次原生布局，均传入 2,000 行、回写 1,980 个框、移动 1,946 个节点，未减少这部分工作量。Scroll 的首轮收益在反序复测中没有复现。不能认定两项已稳定提速。下一步应先拆分测量首对结构更新的桥接、换行和回写成本，并对照固定操作序列单独开关 JS 优化，定位回退来源。

## 第六章复核

本轮以 P6 工作区为基线。P6 已能对普通不透明窗口做受限的局部合成，也有保留画布的局部复制。问题在于 Widget++ 最后只传一个外接矩形，多个远端区域之间未变化的像素也会被复制、合成。下表来自独立测试窗口，两个 50 × 50 的色块分居两端，中间有不应改变的绿色标记。

| 6 次实际点击 | P6 | P7 |
|---|---:|---:|
| 每次 Widget++ 脏像素 | 5,000 | 5,000 |
| 每次 libx 复制像素 | 477,900 | 5,000 |
| 每次 xserverd 不透明合成面积 | 477,900 | 5,000 |
| 每次传递的矩形数 | 1 | 2 |
| 6 次客户端复制字节数 | 11,469,600 | 120,000 |
| 交接缓冲或已检查合成区域像素不一致 | 0 | 0 |

该场景复制和合成面积均减少 98.95%。[旧版记录](../dist/nsh-xwin/p7/before/regions/regions.json) 和 [新版记录](../dist/nsh-xwin/p7/after/regions/regions.json) 逐次核对按钮命中、两个颜色交换和中部颜色。外接矩形的面积没有改变。合成面积只算一次屏幕覆盖范围，带圆角窗口还要同步更新装饰缓存。P6 的 12 次大块操作走图形设备路径，P7 的 24 次小块操作走 CPU 路径。QEMU 的设备路由计数不能证明真机 G2D 执行，复制字节数也不代表面板总线流量。

## 真实页面的复制和显示

18 项独立探针交互两版均通过。从首次命中到日志结束，P6 记录 172 次主窗口发布，P7 记录 175 次。所有记录均未发现交接缓冲比对错误、可见不透明局部合成比对错误或探针解析错误。检查范围包括启动。服务端的 opaque_pixels 只统计命中不透明局部路径的面积，零值可能代表走了完整合成，不能解读为零开销。

11 个操作量一致的页面各有 21 次发布和 21 次合成。libx 总复制量从 11,976,089 像素降到 7,140,802，减少 **40.37%**。未纳入此比例的 7 个页面是 Animations、Editor、Input、Keyboard、Progress、Stocks 和 Tailwind。保留它们的逐项数据，详细计数见 [damage.csv](../dist/nsh-xwin/p7/damage.csv)。

| 代表性操作 | P6 复制像素 | P7 复制像素 | 降幅 |
|---|---:|---:|---:|
| Checkbox | 723,350 | 45,777 | 93.67% |
| Switch | 697,000 | 170,232 | 75.58% |
| Tree | 724,200 | 685,792 | 5.30% |
| Scroll | 150,508 | 150,508 | 0% |
| Terminal，9 次发布 | 5,478,624 | 5,478,624 | 0% |

| ramfb 场景 | 首次变化 ms，P6 → P7 | 拖窗内容 FPS，P6 → P7 | P7 拖窗间隔 P95 ms |
|---|---:|---:|---:|
| Animations | 5.613 → 6.141 | 59.22 → 59.26 | 16.771 |
| Tailwind | 30.302 → 7.379 | 57.31 → 57.77 | 16.850 |
| Tree | 53.824 → 46.510 | 59.20 → 59.18 | 16.817 |
| Scroll | 28.055 → 28.080 | 58.27 → 57.22 | 16.889 |
| Text | 24.563 → 21.165 | 57.71 → 58.71 | 16.906 |
| Slider | 42.957 → 38.469 | 59.24 → 58.70 | 16.863 |
| Switch | 22.442 → 21.635 | 58.21 → 58.16 | 16.953 |

Animations 内容变化率为 59.81 → 59.72 FPS，Tailwind 为 43.21 → 43.30 FPS。其余静态页面交互完成后无需持续改变画面。节省复制量并未带来稳定的全场景 60 FPS。

## 兼容和质量检查

[P7 客户端配 P6 服务](../dist/nsh-xwin/p7/modernclient/regions.json) 和 [P6 客户端配 P7 服务](../dist/nsh-xwin/p7/modernserver/regions.json) 各通过 6 次实际点击及三点颜色核验。旧服务继续按外框刷新。P7 无计时探针构建通过 [窗口和窄屏](../dist/nsh-xwin/p7/after/layout.log)、[多窗口与快捷键](../dist/nsh-xwin/p7/after/windows.log)、[22 次键盘输入](../dist/nsh-xwin/p7/after/keys.out)、[菜单树和滑块](../dist/nsh-xwin/p7/after/controls.log) 及 [稀疏提交](../dist/nsh-xwin/p7/after/abi.out)。

主机侧验证包括 5,000 组随机缓冲更新、矩形裁剪与容量溢出、无效版本与重叠回退、遮挡恢复、图形设备模拟失败、焦点和多分支同时插入删除。27 项 Node 测试与 15 项报告测试通过。另存 [QEMU AArch64 更新文件](../dist/nsh-xwin/p7/release/)，需在已有 P6 应用资源上使用。仅在 QEMU 测试，未部署到 Gaokun3。

## 实现与边界

- [Widget++ 适配](../system/xwin/apps/nsh/widgets.cpp) 保留最多 16 个不相交矩形，按区域重放相交图层。局部重绘跳过不绘制内容的空容器。底图缓存保持 8 槽，超出的区域从头合成。全画布更新和不确定的损伤仍有保守路径。
- [libx](../system/xwin/libs/x/src/damage_list.h) 在客户端累积尚未发布的区域，合并重叠或不增加面积的矩形，超出容量则收拢为包围框。首帧、工作区重建、直接提交后失去副本基线或版本不一致时完整复制。绘制与提交仍遵循原有的缓冲占用和释放协议。
- [共享协议](../system/xwin/libs/x/include/x/xcntl.h) 保留 xinfo_t 布局和单矩形字段。多矩形只在客户端分配的共享段尾部携带版本号和列表，旧服务可用非零标记及外接矩形。私有 xwin_t 增加暂存区。编译应用时需要使用配套头文件和 libx。
- [xserverd](../system/xwin/drivers/xserverd/xdamage.h) 接收时复制一次列表，检查同页可读范围、连续列表的版本、矩形边界、重叠和外框。此处依赖 EwokOS 按页映射共享内存，限制在当前 4 KiB 页内。遇到无效列表、丢帧、遮挡恢复或需要重建装饰时走保守路径。[合成](../system/xwin/drivers/xserverd/xrender.c) 对符合条件的不透明窗口逐块更新，并将矩形送至[显示刷新](../system/xwin/drivers/xserverd/xrepaint.c)。光标、阴影等其他损伤仍会加入，显示端可按容量重新合并。透明、毛玻璃等需要读取背景的路径不强制走不透明优化。
- [JS 运行时](../system/xwin/apps/nsh/res/runtime.js) 在结构编辑中直接利用已经移动的父节点位置，减少焦点和父子关系扫描。缩放复用只还原实际发生过变换的行，保留坐标和裁剪校验。

## 复现和统计口径

两版使用独立源码副本，AArch64 virt、QEMU HVF。先重建 libx 并安装头文件，再全量重编 xserverd，重新链接 NSH，同步客体程序及资源。计时、串口像素探针、ramfb 显示采样各用单独构建。所有插桩脚本只在临时副本执行。

1. 计时使用 [P5 测量流程](NSH%20P5%20布局尾延迟与%20Render%20验收.md#复现)。Gallery 每批四个客体。每页一条代表性交互，Sound 验证 PCM，不补零。P95 取排序后的第 ⌈0.95N⌉ 项。Render 包含 JS 访问、布局、绘制和提交，未覆盖屏幕呈现。
2. 额外的像素探针构建先执行 `python3 system/xwin/libs/x/tests/trace-flip.py` 和 `python3 system/xwin/drivers/xserverd/tests/probe-damage.py system/xwin/drivers/xserverd`，再重建。P6 也使用同样的测试脚本。单独运行以下命令，D 分别指向 before 和 after。

```sh
python3 porting.qemu/test_nsh_damage_regions.py --hvf --output "$D/regions"
python3 porting.qemu/test_nsh_gallery_all.py --hvf --xwin --interact --jobs 3 --timeout 95 --output "$D/trace" --pages Tree Scroll Switch Slider Text Input Terminal Editor Button Checkbox Radio Toggle Tabs Animations Tailwind Progress Stocks Keyboard
```

3. 显示诊断使用开启 VIRT_RAMFB_TRACE 的 virt fbdisplayd，运行 `test_nsh_gallery_all.py --hvf --ramfb --xwin --interact --jobs 2 --timeout 90 --output "$D/display" --pages Tailwind Animations Scroll Tree Switch Slider Text`。首次变化从 QMP 输入到采样发现内容像素变化。自主动画可能自行变化，单次首变不构成延迟分布。
4. 汇总时按工作区筛选主窗口。复制和合成统计从首次命中到日志结束，包括异步刷新。启动也检查像素差异。只有两个版本操作、发布、绘制次数和画布总面积一致时才标为 same_volume。串口日志不能将每次合成和发布逐帧一一配对。

```sh
P=dist/nsh-xwin/p7
python3 porting.qemu/report_nsh_stages.py "$P"
python3 porting.qemu/report_nsh_gallery.py "$P/after/pages"
python3 porting.qemu/report_nsh_ramfb.py "$P/before/display" "$P/after/display" --output "$P/display.csv"
python3 porting.qemu/report_nsh_damage.py "$P"
python3 porting.qemu/report_nsh_p5.py "$P" --p7
```
