# Wayland P5 实现和复测

本轮以 P4 `566b09079` 为对照，沿用 CPU 合成与独立会话。已验证 AArch64 virt 和加载 8gen3 用户态程序的 QEMU 测试环境。Gaokun3 已完成独立会话基础实测，保留原启动配置。[路线图](Wayland-architecture-roadmap.md) 第八节的真机指标仍待验收。

## 实现边界

| 阶段 | 交付内容 | 异常处理与限制 |
|---|---|---|
| P5.0 观测 | 启动 ID 关联 Shell、NSH、窗口和帧回调。按输出记录帧号、复制量、分配、面积、等待、提交结果及空转次数。按连接记录协议 FD、映射和快照 | 默认关闭。启动阶段用单调毫秒，模块和合成耗时用微秒。报告保留缺失、取消、失败及超时。FD 计数只覆盖协议管理的描述符 |
| P5.1 启动 | 加载提示、取消、慢启动和重试。构建期将内置 TSX 转为压缩 JS，运行时按需加载编译器、终端、图表、媒体等 | 只读缓存内嵌在 wlnsh，路径、编译器、源码和解压内容参与校验。缺失或失效时回退到已安装的编译器和源码。运行时异常不会二次执行。更改 runtime.js 需要重建，未引入可写缓存或字节码 |
| P5.2 内容复制 | NSH 损伤经 libewwl 传到合成器，复用同尺寸快照，逐行复制变化区域，区分缓冲释放和帧回调 | 首次提交、尺寸变化、缺少可靠损伤等情况保留全量路径。没有提供矩形的应用仍可能整窗复制 |
| P5.3 合成输出 | 光标保存背景，按窗口新旧位置裁剪，跳过完全遮挡，按输出合并脏区。显示忙时等待，失败输出退避并全刷恢复 | 已成功的输出不重复提交同批损伤。帧回调仍共用完成条件，持续失败的输出会延迟其他窗口回调 |
| P5.4 帧调度 | 合成器和客户端用 poll 等待套接字，结合下一帧截止时间。被完全遮挡的窗口最多每 100 ms 发一批帧回调 | 无可靠通知的输入设备继续定时检查，活跃时上限 4 ms，空闲时 12 ms。配置、退出和输入仍处理 |
| P5.5 生命周期 | 应用 ID、一次性启动令牌、进程 UUID、启动预留和监听者探测。NSH 主窗与调色板可限次重连，辅助窗口断线单独处理 | 16 个连接，映射和快照各限 64 MiB，合计 96 MiB。握手超时 15 秒，发送阻塞超时 10 秒。配额按单用户会话汇总。当前 ABI 缺少 SO_PEERCRED，进程核对和令牌只用于关联，不能作为特权认证 |
| P5.6 协议与输入 | 弹窗抓取外点消耗整次点击。剪贴板 FD 随字节偏移排队。实体键区分按下和释放，失焦清除按键状态 | 过载时关闭请求方的传输 FD 并断开请求方，保护剪贴板源。沿用 EwokOS memfd 传输范围 |
| P5.7 发布 | 隔离 SDK 根目录，校验启动配置、程序、资源、权限及镜像回读。通过 current 和 previous 链接切换版本 | 校验涵盖文件内容和模式，不比较宿主属主及时间戳。不要与共享 SDK 的其他构建并发写 rootfs |

Dock、菜单和命令行优先走同一入口，例如在会话用户下运行 `/apps/ewwayd/ewwayd launch counter`。取消通过撤销登记实现，进程仍存活时保留预留，避免误杀复用的 PID。直接绕过启动器执行外部客户端没有完整的单实例保证。重连保留应用进程内状态，应用本身崩溃后的数据持久化另行处理。

## 构建和回退

参照 [桌面构建说明](Wayland-desktop.md) 准备 AArch64 工具链、virt 内核、SDK 及 NSH 的 WebView、媒体和 Rust 依赖。主机还需要 Node.js、Python 3、QEMU 和 e2fsprogs。下列命令在仓库根目录执行。

```sh
make -C porting.qemu/system wayland-sd ARCH=aarch64 NSH=yes -j8
make -C porting.qemu/system wayland-verify ARCH=aarch64
D=system/xwin/apps/ewwayd
python3 -B "$D/tests/test_p5_image.py" --hvf --output /tmp/p5-open --cycles 100
python3 -B "$D/tests/test_p5_image.py" --hvf --output /tmp/p5-repeat --repeat 100
python3 -B porting.qemu/test_wayland_native.py --hvf --split --rotate 1 --output /tmp/p5-native
python3 -B porting.qemu/test_wayland_shell.py --hvf --output /tmp/p5-shell
python3 -B porting.qemu/test_wayland_nsh.py --hvf --output /tmp/p5-nsh
sh "$D/tests/test-render.sh" /tmp/p5-render --hvf
python3 -B "$D/tests/test_p5_report.py"
python3 -B porting.qemu/system/test_wayland_publish.py
```

非 HVF 环境去掉 `--hvf`。原盘测试使用 snapshot，默认读取 `porting.qemu/system/root_aarch64_wayland.img`。发布清单为同目录的 `wayland_aarch64.manifest.json`。依次传入 NSH=yes、no、yes 重建和验证，可检查关闭时是否残留入口。回退运行 `make -C porting.qemu/system wayland-rollback ARCH=aarch64`，再执行验证。回退会交换当前和上一版本。仅在确定不需要更早版本后使用 `wayland-prune`。

追踪版在构建命令追加 `EW_P5_TRACE=yes`，全量对照追加 `EW_P5_FULL=yes`。复测时保留独立输出目录，避免覆盖前一次串口。应用源码失效、启动拒绝和重连的测试前置见 [NSH 说明](../system/xwin/apps/nsh/README.md)。

```sh
make -C porting.qemu/system wayland-sd ARCH=aarch64 NSH=yes EW_P5_TRACE=yes -j8
python3 -B "$D/tests/test_p5_image.py" --hvf --output /tmp/p5-trace --cycles 30
python3 -B "$D/tests/p5_report.py" /tmp/p5-trace/serial.log --output /tmp/p5-report
```

报告包含 startup.csv、frames.csv、resources.csv 和 summary.json。每个串口文件对应一次启动。8gen3 复测沿用 [七应用测试](../system/xwin/apps/ewwayd/tests/README.md)，传入 `--p5` 使用临时根内的 `/home/misa/wlp5`。追踪版传 `--session` 检查监听者、取消、别名、异常退出、限额和恢复。两者均无需改动真机。

## 本轮数据

QEMU HVF、4 vCPU、1 GiB、2560×1440，原始镜像临时写层。按 P4→P5、P5→P4 各跑 15 次，每轮含首次启动与后续重开。宿主单调时钟从发送 F4 计至串口出现 NSH_WL_READY，约 5 ms 轮询一次。P95 取排序后第 29 个值。数据用于比较开发阶段候选与 P4，后续修正了重连计时、调色板恢复及诊断，最终盘另做功能验证。

| 版本 | 次数 | 中位数 ms | P95 ms | 最大 ms |
|---|---:|---:|---:|---:|
| P4 | 30 | 139.57 | 219.19 | 227.04 |
| P5 默认 | 30 | 86.88 | 165.32 | 180.84 |
| P5 开追踪，另测 | 30 | 91.68 | 180.70 | 197.85 |

默认版中位耗时下降约 37.8%。追踪版中位数高约 4.8 ms，包含运行间波动。各组均无超时。这里混合首次和热启动，不能推断真实冷启动、首次可交互或面板延迟。

- 600×300 探针连续交换两块 50×50 区域六次。稳定帧快照复制从 720,000 降至 20,000 字节，分配为零，输出 5,000 像素。增量、强制全量和一次提交故障重试均通过逐帧像素检查。
- 七应用测试通过启动、粘贴、重复激活、关闭与重开。早期追踪记录 49 次缓存命中、0 次回退。单独修改源码和编译器后回退成功。五子棋落子、活动监视器搜索和 Gallery 切页通过。
- 双逻辑输出旋转、拼音、Alt+Tab、真实键事件模拟、上游客户端连续粘贴与弹窗外点通过。合成器退出后 NSH 和调色板状态恢复，主动关闭不重开。保留一个窗口时，额外 15 条未握手连接达到上限，超时回收后可再次查询。
- 受控并发测试中，12 个独立进程使用同名窗口，全部收到首帧。关闭后连接、协议 FD、映射、快照均归零。使用追踪构建运行 `python3 -B "$D/tests/test_p5_many.py" --sdk system/build_aarch64/virt --hvf --output /tmp/p5-many`。
- 原盘完成计数器 100 次打开与关闭，另一次启动后连续激活 100 次，始终只有一次启动与映射。补入调色板恢复后的发布盘另测 3 轮，每轮重复激活 3 次。
- NSH 开→关→开镜像分别使用 801、591、801 个 inode。两次回退均完成回读验证。损坏清单、错误权限和构建失败的负向测试通过。

**待验收**　Gaokun3 首帧与触控延迟量化、冷热启动分组、千次输入尾延迟、长时间拖动、物理多屏、功耗、空闲 CPU、内存水位和 24 小时稳定性。当前结果不改变默认桌面。

## Gaokun3 独立会话实测

在运行中的一次性 Wayland 环境下，将 8gen3 版 ewwayd、wlnsh、palette 和 wl_status 上传到 `/home/misa/wlp5` 并逐文件回读校验。只替换一次运行中的 P4 会话。未改内核、启动盘、启动配置或 P4 程序目录。

- P5 监听者握手成功，逻辑画面 2560×1600。多次回读均为 `native=1 p5=1 p4=0 probe=1 x=0 duplicate=0`。
- 连续两次请求启动 counter。首次加载有明显等待，随后只有一个计数器。现场触摸 +1 后重复点 Dock 两次，数字保持 1，进程 PID 始终为 420。
- 初版调色板自测带有额外命令行参数，无法按受管应用登记。改用独立测试连接后，正式路径执行 `palette --test` 返回 `EWWL_PALETTE_OK`。正常启动仍使用受管身份。自测前后画面摘要均为 `9fab9a21`，合成器 PID 383、UUID 7319 未变化。

上述记录仅覆盖本次会话，调色板测试使用临时剪贴板内容。未重启设备，未采集触摸录像或分段启动追踪。
