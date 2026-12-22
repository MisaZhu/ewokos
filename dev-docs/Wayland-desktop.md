# EwokOS 上的 Wayland 桌面可行性研究

调研基线为 `a2f2d132e`，首个目标平台为 AArch64 QEMU。这里的“兼容”指在 EwokOS 上重新编译的客户端能通过标准 Wayland 协议互通。运行 Linux ELF、完整 GNOME/KDE 或现有 GTK/Qt 应用还需要独立的运行时和工具包移植。

## P0 / P1 实现与复现

本分支新增 [ewwayd](../system/xwin/apps/ewwayd) 和 [QEMU 验收脚本](../porting.qemu/test_wayland.py)。独立服务端与演示客户端分别运行在两个进程内，手写 Wayland 二进制协议子集。双方共享消息头及接口描述辅助函数，尚未通过第三方 libwayland 客户端互通验证。下文的源码缺口描述保留为实施前基线。

使用 AArch64 裸机 GCC 工具链、QEMU、Python 3 和 e2fsprogs，在仓库根目录执行以下命令。测试虚拟机使用 1024 MiB 内存，内核需要按同样大小强制重编。

```sh
make -B -C porting.qemu/kernel ARCH=aarch64 PAGE_SIZE=16k QEMU_MEM=1024 -j8
make -C porting.qemu/system x ARCH=aarch64 WAYLAND=yes -j8
python3 -B porting.qemu/test_wayland.py --output /tmp/ew-wayland-proof
python3 -B porting.qemu/test_desktop.py
```

测试复制 rootfs，只在副本中修改启动脚本。检查 serial.log 中的 wlshmtest: PASS、EWWAYD_READY、EWWAYD_NEGATIVE_OK、EWWAYD_SYNC_OK 和 EWWAYD_FRAME_OK，并从 QMP 截屏独立校验 320×200 测试图的四块颜色。wayland.png 保存整个桌面。负例会产生预期的 EWWAYD_REJECT 日志。日常启动配置保持原样，手工演示时先运行 `/bin/bgrun /apps/ewwayd/ewwayd`，再运行 `/apps/ewwayd/ewwayd client`。

| 范围 | 本版行为 |
|---|---|
| P0 | 固定 AF_UNIX 路径 `/tmp/wayland-0`，registry、bind、sync、delete_id，支持消息分片和客户端重连。 |
| P1 传输 | 每次 sendmsg 只带一个已定长的 memfd，附带至少一个字节。每方向最多排队 32 个 FD。单文件最大 16 MiB，全局 64 MiB。仅支持零偏移整段 MAP_SHARED，允许只读或读写。关闭 FD 后映射仍有效，fork 继承映射。 |
| P1 显示 | 版本 1 的部分请求，单连接、单表面、单池、单缓冲区。池最大 4 MiB，每边最多 1024 像素。支持 XRGB8888 和预乘 ARGB8888 叠在黑底。完成首次空提交、configure、ack、提交快照、release 和 frame 回调。 |
| 使用限制 | 仅限测试环境。固定地址未提供多用户会话隔离。池不能增长，带 FD 的控制边界不支持 MSG_PEEK。未支持完整接口、通用文件映射、多窗口和输入。回调不保证物理显示完成。 |

## 建议

先在 Misa 中开一个普通 XWin 窗口，运行一个用户态嵌套合成器（暂称 `ewwayd`）。让两个独立客户端在其中显示、重叠、移动、切换焦点和退出。首版用 CPU 合成和 wl_shm。原生 XWin 应用和 NSH 继续在外层运行。这样能先验证应用协议和桌面交互，并沿用现有显示、输入和窗口提交路径。

    客户端 A、B → AF_UNIX 字节流及 FD → 协议对象和待提交状态
                                            ↓ commit
    宿主鼠标 → 命中测试和焦点 → 场景树、窗口策略、像素快照
                                            ↓
                    软件合成 → 一个 XWin 窗口 → xserverd → 显示设备

Wayland 规定客户端和合成器如何交换对象、缓冲区和输入事件。窗口边框、布局、启动器、任务切换和快捷键仍由桌面实现。第一版由合成器画标题栏、管理层序和拖动，暂不开放专用 shell 协议。

| 方案 | 首次可验证的结果 | 主要代价 |
|---|---|---|
| 嵌套合成器，推荐 | 同一宿主内两个标准协议客户端交互 | 多一次合成，外层任务栏只看见一个宿主 |
| 给 xserverd 增加 Wayland 前端 | 每个顶层融入现有桌面 | 协议错误和慢客户端影响主桌面，需协调两套窗口生命周期 |
| 独立合成器接管显示 | 可独立登录的原生会话 | 需重建输入、显示所有权和旧应用过渡方案 |
| 双端定制 IPC 传 shmid | 快速验证合成算法 | 仅适合内部实验，不能据此声称 wl_shm 互通 |

若最终目标是让每个应用直接出现在现有 Dock 中，可在嵌套验证后试验每个 xdg_toplevel 对应一个 XWin 窗口，单独解决弹窗、缩放与焦点同步。直接移植 Weston 或 wlroots 也要先解决传输和映射问题，之后再按具体后端评估依赖。

## 源码核对与工程边界

| 基线证据 | 对设计的影响 |
|---|---|
| `system/network/libs/socket/src/socket.c` 的 socket 和 vector_io | 有 AF_UNIX 流。发送控制数据返回 ENOTSUP，接收清空控制长度，向量 I/O 单次上限 16384 字节。无 FD 的握手可以先做，读写要保留未完成部分。 |
| `kernel/kernel/src/posix_ipc.c` 的 perform、stream_view | PX_DUP 在本进程安装引用，PX_MOVE 面向消息队列。流式 FD 传递要覆盖普通读取与 PX_VIEW/PX_CONSUME 两条路径，避免消费字节后遗留控制数据。 |
| `system/basic/libc/libgloss/compat.c` 的 mmap 和 `kernel/kernel/src/mm/shm.c` | 文件映射返回 ENODEV。可评估复用现有共享页管理，在其上提供可持有、可查询长度的共享内存 FD。裸段号没有 FD 的引用语义。 |
| `system/basic/libc/libewoksys/src/poll/poll.c` 和 `system/xwin/libs/x/include/x/x.h` | 本地 FD 可走 ipc_wait_sources。先用 poll 和最近定时器截止时间，限制单轮处理量，交替驱动 x_poll_event、xwin_dispatch_event 和客户端。每轮检查退出并调用 xwin_retry_pending_presents。 |
| `system/xwin/apps/xDemo/xDemo.c`、`system/xwin/libs/x/include/x/xwin.h` | 参考 xwin_open 和 on_repaint。回调只画已有快照，避免在绘制锁内等待客户端。用 xwin_set_damage 标记宿主工作区损伤，首帧和尺寸改变时全刷。 |
| `porting.qemu/system/etc/xwin/init.rd`、`system/xwin/apps/Makefile` | 保留 /dev/x、xserverd 和 xsession misa。建议新增可选构建开关 WAYLAND=yes，测试时在临时镜像启动。 |

### 实现路径与验收

**1. 先证明协议能通。** 在开发机固定 Wayland 和 wayland-protocols 版本，由宿主 wayland-scanner 生成绑定，目标端做最小编译探针。优先复用 libwayland 的对象管理和编解码。上游构建涉及 libffi、线程和 epoll，服务端事件循环需评估 poll 适配，同时核对非阻塞、凭据、时钟和关闭继承语义。若库移植尚未完成，可用小型测试端发送标准 get_registry 和 sync 消息验证底层，单独记录库移植状态。

- 用会话私有套接字和 WAYLAND_DISPLAY 定位服务。先验证路径权限及连接身份，未验证前仅限隔离测试镜像。
- 检查 registry.global、callback.done 和 delete_id 顺序。覆盖拆包、粘包、短写、断连和重连。握手通过只证明字节流可用。

**2. 独立验收 FD 与共享内存。** 扩展 `system/network/libs/socket/unixsocktest.c`。先限定可传递的内存对象类型，验证后再扩展。队列持有对象引用，接收进程安装自己的 FD。控制数据与字节流按顺序关联，短写后只发送一次引用。覆盖发送端立即关闭、接收端表满、控制区截断、普通 read 丢弃控制数据及断连清理。用跨进程写入与回读证明 MAP_SHARED 可见性，映射应在关闭 FD 后保持有效。

- 支持创建、查询长度、扩容、映射和解除映射。明确禁止或安全处理映射期间的缩小，防止客户端使合成器访问失效页面。
- wl_shm 先支持 XRGB8888 和预乘 alpha 的 ARGB8888。用防溢出运算检查正尺寸、stride 至少为宽度乘四、偏移及末行末字节不越池。限制每连接对象数、映射字节和待发事件。销毁 pool 后已有 buffer 仍须可用。

**3. 从一帧走到双窗口桌面。** 仅声明实际支持的接口版本。先做 wl_compositor、wl_surface、wl_region、wl_shm、wl_shm_pool、wl_buffer、wl_callback、xdg_wm_base、xdg_surface 和 xdg_toplevel 的测试子集，再补 wl_output、wl_seat 和 wl_pointer。缺少弹窗等请求时应标明子集，不宣称完整版本兼容。

1. 创建角色，首次空提交。服务端发 toplevel.configure 和 xdg_surface.configure，客户端 ack_configure 后才附加首个 buffer 并 commit。测试过期序列号、提前附加、取消映射后重新配置和 ping/pong。
2. commit 原子切换待提交状态。首版完整复制客户端像素到自有快照，停止读取且无其他引用后发 wl_buffer.release。按重绘节奏完成 frame 回调，遮挡时可节流。release 仅表示缓冲可复用，frame 回调也不证明物理显示完成。
3. 移动和关闭时重绘新旧矩形并重算遮挡。鼠标先经 xwin_get_inside_pos，再按层序和输入区域转换成表面坐标。按下后保持拖动目标直到释放。宿主失焦时清理交互状态。键盘另验原始键码、修饰键、重复和 XKB keymap FD，不能把 XEVT_IM 的文本直接当键码。
4. 在 QEMU 临时镜像中参考 `porting.qemu/test_desktop.py` 注入输入，保存串口日志与截图。让两个单独进程绘制不同图案，验证遮挡、拖动、缩放窗口、焦点、异常退出和重新连接。用重新编译、未修改协议逻辑的 libwayland 客户端复验，避免自研两端共享错误。比较相同分辨率和负载下的空闲 CPU、峰值内存、输入到画面变化的 P50/P99 及丢帧，区分提交与屏幕采样时间。

**4. 再决定是否独立启动。** 分离协议、场景、输入和输出后端。单独启动配置中由合成器独占显示和输入，先验证分辨率、stride、旋转和光标，保留 Misa 启动项。补齐应用启动器、任务切换、剪贴板、弹窗、输入法及多输出。现有 XWin 客户端需要保留 xserverd 并开发嵌套输出后端，或逐个移植。Xwayland 服务于 X11 客户端，不能直接承接 EwokOS 的 /dev/x 协议。

## 已做的基线检查

三个宿主测试分别返回 EVENT_WAKE_OK、PRESENT_OK、SERVER_DAMAGE_OK。AArch64 QEMU TCG 四核、16 KiB 页、1 GiB 内存下，P0/P1 串口与像素断言通过，原桌面测试返回 DESKTOP_OK。另用独立 basic rootfs 运行 test_ipc_router.py 默认四核配置通过，结束时 objects、handles、queued、audit_errors 均为零。未上板。

```sh
sh system/xwin/libs/x/tests/test-event-wake.sh
sh system/xwin/drivers/xserverd/tests/test-present.sh
sh system/xwin/drivers/xserverd/tests/test-damage.sh
```

## 协议与上游依据

- [Wayland 传输与对象模型](https://wayland.freedesktop.org/docs/html/ch04.html) 和 [连接实现](https://raw.githubusercontent.com/wayland-mirror/wayland/main/src/connection.c) 说明流内消息和带外 FD 的关系。
- [核心协议](https://wayland.freedesktop.org/docs/html/apa.html) 和 [xdg-shell](https://wayland.app/protocols/xdg-shell) 定义缓冲、帧回调与首帧配置流程。
- [上游构建依赖](https://raw.githubusercontent.com/wayland-mirror/wayland/main/src/meson.build) 和 [事件循环](https://raw.githubusercontent.com/wayland-mirror/wayland/main/src/event-loop.c) 为调研时参考的 main 分支，移植前需锁定版本。
