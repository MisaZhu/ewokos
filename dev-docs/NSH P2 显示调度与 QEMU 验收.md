# NSH P2 显示调度与 QEMU 验收

本次基线是 [P1 验收版本](NSH%20P1%20增量渲染与%20QEMU%20验收.md)。测试在 QEMU AArch64 virt、HVF、4 vCPU、1024 MiB、2560 × 1440 环境中进行，xserverd 配置为 60 Hz、异步更新、多线程。两版使用相同的内核、NSH 程序、运行时和官方 TSX 资源。可查阅[基线](../dist/nsh-xwin/p2/before/hashes.txt)和[新版](../dist/nsh-xwin/p2/after/hashes.txt)的 SHA-256。

## 验收结果

[交互式逐页报告](../dist/nsh-xwin/p2/index.html) · [76 项 CSV](../dist/nsh-xwin/p2/comparison.csv) · [统计明细](../dist/nsh-xwin/p2/details.txt)

**实际画面更新更快，稳定 60 FPS 未达成。** 两版 Gallery 均通过 75/75 个代表性交互，各记录 108 次原生控件命中，75 个窗口全部验证了拖动后的位移。xprocs 的完整交互流程也通过。下表前三行和最后一行按页面取中位数，第四行先取每页 P95，再取 75 页中位数。

| 指标 | P1 | P2 |
|---|---:|---:|
| Gallery 拖动画面变化 FPS | 53.21 | 57.69 |
| Gallery 拖动前台页发布 FPS | 55.75 | 59.24 |
| 开始拖动到首次可见位移 ms | 47.448 | 34.075 |
| 拖动变化帧间隔 P95 ms | 18.745 | 17.016 |
| 67 页可配对输入到首次内容变化 ms | 32.743 | 27.779 |

75 个拖动场景的画面变化 FPS 均提高，但没有一个在整个约 2 秒的移动窗口中达到 60。拖动序号漏采由 50 增至 62，实际观察到的变化帧由 7,914 增至 8,559，超过 25 ms 的间隔由 300 降至 292。部分长间隔可能受漏采影响。xprocs 的拖动变化帧率从 55.24 升至 56.73 FPS，拖动首帧从 45.376 降至 43.932 ms，两版都没有漏采拖动帧。

内容自身的变化率与拖动负载分开看。Animations 从 54.07 升至 59.35 FPS，Tailwind 从 35.84 升至 40.83 FPS，Video 从 22.61 升至 23.59 FPS，Stocks 从 9.49 降至 6.97 FPS。xprocs 混合交互时为 0.89 → 0.87 FPS，包含暂停和历史采样等待，不能用作连续动画能力的估值。

首次内容变化有 51 页变快，16 页变慢，跨页面 P95 从 54.783 增至 56.467 ms。变慢的是 Collapsing header、ColorPicker、HoverCard、Notifications、Pagination、Popover、Progress、SplitView、Storage、Styles、Switch、Tray、Tree、Video、WebView 和 Windows。该组每页只有一次操作，无法判断每个差异是否可重复。Button、Image 和 Sound 没有可配对的内容变化，保留语义或 PCM 验证及拖动测量。Animations、DataTable、Plot、Stocks 和 Tailwind 至少一版在输入前已有变化，单列数据，不归因于点击。

下一步优先排查 Tailwind 的内容刷新、长间隔对应的漏采和首次响应回退。建议在串行虚拟机中重复测量这 16 个操作，并给输入、异步发布和合成增加关联序号，以区分应用首次执行、合成等待和显示等待。

## 优化了哪段路径

1. **合成**　对保留装饰的不透明窗口，按实际窗口和内容区坐标判断损伤是否触及圆角。标题栏已包住圆角时允许上沿局部更新。矩形装饰窗口不再把同一工作区重复拷到未使用的装饰层。通过 x_blit 沿用现有 G2D 路由，透明、背景特效、遮挡或几何不安全时保留原路径。
2. **输入到合成**　空闲时接收按键或按钮事件可唤醒显示线程。在原始帧截止时间内检查焦点窗口是否完成异步发布，最短检查间隔 1 ms。持续动画仍按原周期推进。静止 PNG 指针不再因按键单独推送一帧，拖动指针与窗口预览合成后一起提交。
3. **缓冲交接**　窗口异步请求使用 release 归还，显示端用 acquire 检查忙标志。等待超时后保留待提交状态，设备释放后全帧重试，避免覆盖仍在读取的共享缓冲。
4. **显示驱动**　displayd 新增可选批量损伤回调。virt 在后台页合并本帧和上一帧的损伤，逐行合并重叠区，只切换一次前台页。每页独立维护有效性，首次使用、画布切换、重设和提交失败后按需全量恢复。
5. **帧调度**　把固定 17 ms 后再复制改为纳秒绝对截止时间，估算复制和提交耗时，预留上限约 0.667 ms，保留 16 ms 页复用下限。错过周期或长时间静止后重设相位。精确等待可能增加短暂的 CPU 忙等，本次未单独量化该成本。

virt 的 [G2D 实现](../porting.qemu/system/libs/bsp/src/bsp_g2d.c)是 NEON 软件后端。QEMU 可测通用合成、驱动交接和 ramfb 更新。Adreno 690 的硬件命令执行、面板垂直同步及真实触摸到发光延迟需要真机测量。

## 采样和判定

- 每个示例各执行一个代表操作，保留原测试的 Widget++ 命中、预期响应和画面校验。随后在标题栏按 120 Hz 发送 240 次移动，用约 1.99 秒的统一负载比较静态和动态窗口。该阶段测量桌面合成的拖动预览，应用本身的动画另计。
- 使用开关 VIRT_RAMFB_TRACE 记录成功切换的页地址、序号和来宾时间。宿主从共享内存读取前台页，仅以窗口边缘实际像素变化计拖动帧，排除位于另一侧的鼠标。内容区采样与拖动分离。发布 FPS 可包含重复画面。内容 FPS 使用完整操作窗口，静态页面按需刷新，单次点击后只变化一次是合理结果。
- 用宿主单调时钟测量发送 QMP 事件到首次观察到像素变化的时间。普通点击取首次松开，文本输入或长按取按键，悬停取移动，限于下一次输入之前。xprocs 取可配对的鼠标松开延迟中位数。独立动画可能早于操作结果，故将操作前 500 ms 内已有变化的场景从静态配对汇总中剔除。空值表示没有可配对的可见变化，不能记为 0 ms。
- 拖动首帧延迟包含系统拖动阈值。间隔按来宾发布时间计算，FPS 分母使用宿主观测窗口。脚本记录序号跳跃，漏采会低估变化帧率。两版各使用 3 个并发来宾，另有独立检查时部分重叠，宿主调度和采样开销会带来抖动。每页单次结果不能代替长期稳定性测试。
- 另开虚拟机暂停来宾，在 Switch 和 Animations 的操作前后分别进行 4 次 2560 × 1440 的 QMP PPM 与前台物理页全屏 RGB 对照。[优化前](../dist/nsh-xwin/p2/before/cross/crosscheck.jsonl)和[优化后](../dist/nsh-xwin/p2/after/cross/crosscheck.jsonl)共 32 次，117,964,800 个像素全部一致。暂停过程不进入性能计时。

## 构建与复测

- [生产路径和诊断开关的增量补丁](../dist/nsh-xwin/p2/p1-p2.patch)相对本轮开始时的工作区生成。两套独立的 P1、P2 工作目录都要使用本轮的 Python 测试。P1 仅应用[等价的诊断开关补丁](../dist/nsh-xwin/p2/trace-baseline.patch)。
- 在已完成 virt 系统构建的环境中，重新构建 libdisplay、libdisplayd、libarch_virt、fbdisplayd 和 xserverd，再将对应程序安装到测试镜像目录。正式构建省略 VIRT_RAMFB_TRACE 或设为 0。诊断模式仅增加成功发布后的观测记录。请勿把带探针的程序当作生产版本。
- 两套工作目录分别运行以下命令，将各自 OUT 设置到不同目录。两版的原始日志和截图需保留在对应的 before 和 after 目录中。

```sh
for dir in system/gui/libs/display system/gui/libs/displayd porting.qemu/system/libs/arch_virt porting.qemu/system/drivers/fbdisplayd system/xwin/drivers/xserverd
do
  make -C "$dir" ARCH=aarch64 HW=virt CCACHE= VIRT_RAMFB_TRACE=1
done
cp system/build_aarch64/virt/rootfs/drivers/xserverd porting.qemu/system/build_aarch64/drivers/
cp system/build_aarch64/virt/rootfs/drivers/virt/fbdisplayd porting.qemu/system/build_aarch64/drivers/virt/
python3 porting.qemu/test_nsh_gallery_all.py --hvf --xwin --interact --ramfb --jobs 3 --timeout 90 --output "$OUT/pages"
python3 porting.qemu/report_nsh_gallery.py "$OUT/pages"
python3 porting.qemu/test_xprocs_nsh.py --hvf --ramfb --output "$OUT/xp" >"$OUT/xp.log" 2>&1
python3 porting.qemu/test_nsh_repeat.py --hvf --output "$OUT/repeated"
python3 porting.qemu/check_nsh_ramfb.py --hvf --output "$OUT/cross"
```

汇总命令如下。

```sh
P=dist/nsh-xwin/p2
python3 porting.qemu/report_nsh_ramfb.py "$P/before/pages" "$P/after/pages" --xp-before "$P/before/xp" --xp-after "$P/after/xp" --output "$P/comparison.csv"
python3 porting.qemu/report_nsh_display.py "$P"
```

[主机回归日志](../dist/nsh-xwin/p2/checks.log)包含单页和双页各 10,000 帧随机损伤与全帧比较、计时恢复、忙时跳过、超时保护、指针、异步提交、GPU 路由和节拍测试。关闭探针后的 [P1 桌面切换](../dist/nsh-xwin/p2/before/flip.log) 与 [P2 桌面切换](../dist/nsh-xwin/p2/after/flip.log)各切换 10 次，分别采样 767 和 823 帧，均未发现被测窗口边缘分裂。另通过 [Dock 和窗口动画](../dist/nsh-xwin/p2/after/motion.log)及 [xprocs 窗口尺寸](../dist/nsh-xwin/p2/after/layout.log)测试。

## 定点交互延迟

[重复操作汇总](../dist/nsh-xwin/p2/repeated.txt)取两轮各 20 次，剔除每轮开头两次热身。每轮保持同一窗口，对 Switch 连续反转 Notifications，对 xprocs 暂停采样后反转 PID 排序。每次用 QMP 实际按下、松开，以首次与稳定目标区域 CRC 相同的帧为终点。检查连续两次结果不同、隔次结果可逆、开关状态和可见 PID 序列正确。P95 取 40 个延迟升序第 38 项。该测试含观测脚本开销，前后版本分批采集，测试时有并行来宾，结果适用于本次环境。

| 操作 | 中位数 ms | P95 ms | 最大值 ms |
|---|---:|---:|---:|
| Switch | 21.285 → 10.350 | 28.154 → 17.445 | 30.369 → 19.759 |
| xprocs PID 排序 | 21.689 → 11.079 | 29.439 → 20.691 | 57.771 → 22.808 |

xprocs 完整流程还覆盖了暂停恢复、内存排序、分页与滚动、核筛选、输入和退格、进程详情、历史和实时视图。[基线](../dist/nsh-xwin/p2/before/xp.log)和[新版](../dist/nsh-xwin/p2/after/xp.log)各有 16 次可配对的鼠标松开，首个画面变化中位数从 23.966 ms 降至 12.835 ms。该混合流程与上表的固定排序负载分开统计。

### 调度方案的取舍

[第一轮方案](../dist/nsh-xwin/p2/first-schedule.csv)把提前探测限定在输入所在刷新周期。拖动变化帧率中位数从 53.21 升至 57.26 FPS，但 66 个可配对页面的首次变化延迟中位数从 32.132 增至 34.413 ms。检查发现，应用若跨过当前周期才发布，提前探测会失效。最终版本把离散输入提示保留至首个焦点窗口发布、焦点失效或 50 ms 截止，期间只在空闲时探测。随后重新跑了 75 页和 xprocs。Windows 打开子窗口后主窗口失去焦点，采样工具在保存交互证据后重新聚焦主窗口再测试拖动。基线这项独立复测的原始记录保存在 [original-window](../dist/nsh-xwin/p2/before/original-window/)。
