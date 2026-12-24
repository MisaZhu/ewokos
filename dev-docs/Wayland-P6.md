# Wayland P6 窗口管理与验收

基线为 P5 真机验收提交 `4a8ea75b9`。P6 在原生桌面支持单连接多窗口、窗口状态切换、父子和模态关系、概览、双工作区及会话内位置记忆。保留 P5 的增量合成、应用启动预留、资源核算和发布校验。参见[架构路线图](Wayland-architecture-roadmap.md)。

## 桌面操作

| 目标 | 触摸与鼠标 | 键盘 |
|---|---|---|
| 最小化 | 点击标题栏右侧的横线 | Alt+F9 |
| 最大化或还原 | 双击标题栏或点击方框。拖到输出顶边可最大化 | Alt+F10 |
| 进入或退出全屏 | 全屏后可点左上角的还原按钮退出 | F11 |
| 分屏 | 拖住标题栏，在目标输出左边缘或右边缘释放 | Alt+← 或 Alt+→ |
| 查看和恢复窗口 | 点顶栏 Overview，再点缩略图。卡片显示工作区编号，最小化窗口有 [-] 标记 | Alt+O 打开或收起，Esc 退出 |
| 切换窗口 | 点击窗口或已运行应用的 Dock 图标 | Alt+Tab |
| 切换工作区 | 点击顶栏 1 或 2 | Alt+1 或 Alt+2 |
| 将当前窗口及关联窗移到另一工作区 | 使用键盘 | Alt+Shift+1 或 Alt+Shift+2 |

最大化会预留顶栏、标题栏和底部 Dock 空间。全屏覆盖目标输出，退出后恢复之前的窗口状态。分屏还原使用拖动前的正常位置和尺寸。普通窗口可拖动右下角调整大小。当前会话为每个工作区分别记住已登记应用主窗的正常位置。存在多个同 ID 独立主窗时避免互相覆盖记录。退出合成器会清除这些位置。

## 实现与约束

- [协议服务](../system/xwin/apps/ewwayd/server.c) 将连接与窗口槽分离。连接持有套接字、FD 队列、共享内存池、缓冲区、输入设备和全局对象。各窗口独立管理角色、配置序号、损伤、快照和帧回调。对象 ID 在同一连接中唯一，错误的跨窗确认会断开违规连接。
- [窗口策略](../system/xwin/apps/ewwayd/wm.c) 管理层叠、工作区、窗口族、恢复矩形和模态焦点。[场景层](../system/xwin/apps/ewwayd/scene.c) 统一绘制和命中测试。最小化及非当前工作区的窗口不参与普通输入。模态窗只阻止其父窗口族，不阻止无关应用。概览可跨工作区激活窗口。
- [客户端库](../system/xwin/libs/ewwl/README.md) 支持 `ewwl_open_child`。窗口共用事件传输，各自有队列。普通窗口状态使用 xdg_toplevel 请求，EwokOS 的 `ew_window_v1` 扩展提供模态设置、激活和最小化通知。普通上游客户端可继续使用标准协议子集。
- [NSH](../system/xwin/apps/nsh/README.md) 的 `Window.open` 可指定 `parent` 与 `modal`，父窗配置完成后再创建子窗。Wayland 构建内嵌 runtime.js 和 desktop.js，修改它们需要重建 wlnsh。XWin 保留原路径。关闭辅助窗不会终止主窗。合成器重启后由 NSH 恢复主窗口，辅助窗口需由应用重建。
- 会话上限为 16 条连接、32 个窗口槽。单连接至多 12 个窗口，单池上限 16 MiB，单连接累计映射上限 48 MiB。会话映射与快照各限 64 MiB，两者合计不超过 96 MiB。单缓冲边长最多 4096 像素，仍受字节上限约束。并发上限取决于实际缓冲占用。

## 验收结果

AArch64 QEMU virt 默认画布 2560×1440。双屏场景由一块模拟帧缓冲划分两个逻辑输出。HVF 用于联合回归，关键场景另在 TCG 下验证。

| 场景 | 验收证据 |
|---|---|
| 七应用和两个辅助窗 | 原始发布镜像同时启动七应用。另在临时副本中使用 NSH 测试入口，主窗开关两个子窗三轮，核对主窗颜色变化、九窗概览、关闭事件和连接数。七条连接保持不变 |
| 单连接十二窗 | 一个共享池、十二个角色，反序确认配置，父窗先销毁，子窗提交 2560×1440 全屏再还原，复用兄弟窗口的缓冲。断开后连接、协议 FD、映射及快照归零。错误确认的独立负例被拒绝 |
| 状态与输入 | 最大化、全屏、退出全屏后恢复最大化、还原原尺寸、最小化期间输入不改变便笺、概览恢复、模态指针和键盘路由均通过 |
| 输出与工作区 | 跨输出拖窗后仍聚焦，左右分屏后恢复拖动前位置，关窗重开位置正确，携窗移动及工作区切换通过。便笺和计算器全屏均检查了横坐标超过 2048 的像素 |
| 兼容回归 | P1/P2 嵌套桌面、上游客户端、弹窗抓取、剪贴板、拼音、旋转、NSH 应用、源码回退、辅助窗关闭和主窗重连均通过。P2 沙箱内未采集宿主 CPU 数值 |

### 复测命令

先按 [P5 环境说明](Wayland-P5.md) 准备工具链、virt 内核、SDK 和 NSH 依赖。在仓库根目录执行，TCG 环境去掉 `--hvf`。连接数与资源回收断言使用追踪版。

```sh
D=system/xwin/apps/ewwayd
make -C porting.qemu/system wayland-sd ARCH=aarch64 NSH=yes EW_P5_TRACE=yes -j8
make -C system/xwin/libs/ewwl ARCH=aarch64 HW=virt EW_P5_TRACE=yes probes -j8
python3 -B "$D/tests/test_p6_protocol.py" --sdk system/build_aarch64/virt --hvf --output /tmp/p6-protocol
python3 -B "$D/tests/test_p6_wm.py" --hvf --output /tmp/p6-wm
python3 -B porting.qemu/test_wayland_runtime.py --windows --hvf --output /tmp/p6-modal
python3 -B porting.qemu/test_wayland_p6.py --hvf --output /tmp/p6-seven
make -C porting.qemu/system wayland-sd ARCH=aarch64 NSH=yes EW_P5_TRACE=no -j8
make -C porting.qemu/system wayland-verify ARCH=aarch64
python3 -B "$D/tests/test_p5_image.py" --hvf --cycles 4 --repeat 4 --output /tmp/p6-raw
```

### Gaokun3

8gen3 构建支持独立目录 `/home/misa/wlp6`，兼容旧的 wlp4 和 wlp5 路径。配套的 `wl_status` 可识别 `p6=1`。用 [七应用脚本](../system/xwin/apps/ewwayd/tests/test_p4.py) 的 `--p6` 测试临时根目录，追踪版增加 `--session` 验证启动取消和连接超时回收。以上脚本仅在 QEMU 内执行。实机验证另见下节。

### Gaokun3 独立会话实测

以 `6d713bbc7` 构建的四个程序部署到 `/home/misa/wlp6`。上传前校验本地 SHA-256 清单，上传后逐个比对设备上的 MD5。仅退出一次 P5 合成器，待旧应用全部退出后启动 P6。原 P5 目录、内核与开机路径保留，未重启设备。切换前后 `/etc/init.rd` 校验值相同。

| 项目 | 观察结果 |
|---|---|
| 会话身份 | 监听者握手成功，`native=1 p5=0 p6=1 probe=1 x=0 duplicate=0`，逻辑画面 2560×1600 |
| 单连接多窗 | 临时客户端建三个窗口，先关闭父窗，再将子窗全屏到 2560×1600，恢复为 256×192，三个窗口均关闭。临时客户端已从设备移除 |
| 调色板与剪贴板 | `palette --test` 返回 `EWWL_PALETTE_OK`。两项自动测试前后空桌面摘要均为 `83233dc1` |
| 触控和概览 | 现场确认便笺双击标题栏最大化、点横线最小化、从 Overview 缩略图恢复均正常。恢复后保持最大化，正文背景像素数从 192,743 增至 3,541,288 |
| NSH 启动去重 | 连续两次 `ewwayd launch counter` 均收到受理响应。加载时短暂出现 `candidates=1`，完成后 `nsh=1 duplicate=0 candidates=0`，合成器 PID 和 UUID 保持不变 |
| 工作区隔离 | 现场确认计数器 +1 后切到另一工作区看不到该窗口，切回后数字仍为 1。切换前后计数器 PID 均为 396，便笺 PID 均为 328 |

首次加载 NSH 仍有明显等待。本次未开分段追踪，SSH 命令的往返时间不能用作启动延迟。工作区切换和数字由现场观察确认，回读只核验了进程连续性。未测试物理多屏、设备冷启动或长期稳定性。
