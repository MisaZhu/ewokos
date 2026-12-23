# EwokOS 上的 Wayland 桌面可行性研究

P9 的九个日常应用、标准剪贴板和拖放见 [Wayland P9 日常应用和跨进程数据交换](Wayland-P9.md)。

P8 的 Dock、控制中心、设备服务和登录锁屏见 [Wayland P8 桌面交互与验收](Wayland-P8.md)。

P7 的软键盘、拼音、触点和缩放配置见 [Wayland P7 触摸、文本与显示缩放](Wayland-P7.md)。

P6 的窗口操作、客户端接口、资源限制和回归方法见 [Wayland P6 窗口管理与验收](Wayland-P6.md)。

P5 的构建、原盘回归、实测数据和已知限制见 [Wayland P5 实现和复测](Wayland-P5.md)。

后续开发见 [Wayland 桌面目标架构与实施路线](Wayland-architecture-roadmap.md)，涵盖 P5 优化步骤、P6–P10 依赖、真机验收指标和回退方案。

调研基线为 `a2f2d132e`，首个目标平台为 AArch64 QEMU。这里的“兼容”指在 EwokOS 上重新编译的客户端能通过标准 Wayland 协议互通。运行 Linux ELF、完整 GNOME/KDE 或现有 GTK/Qt 应用还需要独立的运行时和工具包移植。

## P4 原生 NSH 应用

在下文 P3 的 AArch64 内核与工具链基础上，按 [NSH 构建要求](../system/xwin/apps/nsh/README.md) 准备 Rust、FFmpeg、Web 引擎及 projects 子模块。完整镜像用 `make -C porting.qemu/system wayland-sd ARCH=aarch64 NSH=yes -j1`。不启用 NSH 时仍可使用调色板、便笺和计算器。普通会话只从系统应用目录启动程序，板端测试目录只供专用 GK 构建使用。

| 入口 | 操作 |
|---|---|
| Dock 从左到右 | NSH 计数器、便笺、计算器、Palette 调色板 |
| Applications | 另可启动 NSH Gallery、Gomoku 五子棋和 Activity Monitor 活动监视器。再次选择已运行的应用会切回其窗口。 |
| 调色板 | 点按色块或按 1–6 选择颜色，再到便笺粘贴颜色值。 |
| NSH | 默认加载 App.tsx，另有 `--gallery`、`--gomoku` 和 `--activity`。可传入其他 TSX 文件路径，依赖 XWin 专有接口的应用需单独适配。 |

[libewwl](../system/xwin/libs/ewwl/README.md) 为每个顶层窗口建立独立连接。wlnsh 沿用 QuickJS、Taffy 和软件控件，使用 wl_shm 提交整帧。当前使用固定美式键盘映射，支持已提交的常用汉字和可打印 ASCII，聚焦的单行编辑框支持复制全文和粘贴。尚未实现 NSH 内联预编辑、指定窗口绝对位置、程序请求最大化和注册全局快捷键。

按 [P4 验收说明](../system/xwin/apps/ewwayd/tests/README.md) 运行两种路径的七项应用测试。在带有 P4 应用的普通根目录上运行 `python3 -B porting.qemu/test_wayland_nsh.py` 验证落子和电脑应手、搜索框复制粘贴、画廊换页。真机的 `wl_status` 只能校验进程和会话，`ewwayd capture` 只统计逻辑画布，实物显示和触摸需另行确认。

启动器优先查找已经显示的窗口。窗口尚未出现时，先核对自身启动记录，再按同一用户、组、可执行路径和参数检查已经进入应用的进程。关闭窗口后会忽略上一次映射的进程 UUID，允许立即重新打开。这个检查不能阻止另一条 SSH 命令在检查后独立启动应用。板端测试建议只从桌面启动，等待 TSX 加载完成。启动较慢时，刚 fork 的子进程可能暂时沿用合成器命令名，需等加载完成后再判断实例数。

## P3 独立 Wayland 桌面

在仓库根目录使用 AArch64 裸机 GCC、e2fsprogs 和 QEMU 构建。独立镜像固定以 misa 自动登录，仅供本地实验。默认构建仍启动 Misa。两种构建共享 SDK 和暂存目录，需依次执行。生成的根目录和磁盘镜像分别存放。

```sh
make -B -C porting.qemu/kernel ARCH=aarch64 PAGE_SIZE=16k QEMU_MEM=1024 -j8
make -C porting.qemu/system wayland-sd ARCH=aarch64 -j8
qemu-system-aarch64 -M virt,highmem=on,gic-version=3,accel=tcg -cpu max \
  -m 1024 -smp 4 -device ramfb -kernel porting.qemu/kernel/kernel8.img \
  -drive file=porting.qemu/system/root_aarch64_wayland.img,format=raw,id=blk0,if=none,snapshot=on \
  -device virtio-blk-device,drive=blk0 -nic none -device virtio-tablet-device \
  -device virtio-keyboard-device -serial stdio -monitor none
```

Apple Silicon 可改用 `accel=hvf -cpu host`。只生成目录时使用 `wayland` 目标。启动后检查串口中的 WL_SESSION、WL_NATIVE、WL_OUTPUT 和 SHELL_READY。独立配置由 wlsession 切到普通用户后执行 ewwayd，不启动 xserverd、xsession、虚拟键盘或网络服务。需要旧 XWin 应用时，按下节使用 Misa 镜像，Wayland 应用可在其中嵌套运行。

| 操作 | 用法 |
|---|---|
| 启动或切换 | 左上角 Applications 菜单、底部图标、F2 便笺、F3 计算器。Alt+Tab 切换窗口。 |
| 编辑 | 便笺仅在内存中保存。Ctrl+A 全选，Ctrl+C 复制全文或算式结果，Ctrl+V 粘贴。计算器支持两个操作数的四则运算，回车求值，Esc 清空。 |
| 拼音 | 在便笺按 Ctrl+空格切换，输入 nihao 后按空格得到“你好”。数字 1–6 选字，减号和等号翻页，回车提交拼音，Esc 取消。使用现有单字表和少量常用短语。 |

原生后端通过 displayman 枚举显示器并横向排列。displayd 处理物理行距和旋转，合成器使用紧密排列的逻辑画布、软件光标和 CPU 全屏重绘。单屏时按 `/etc/display.json` 的 rotate 反向映射绝对指针。设置 `"wayland_split": 2` 可在单块 ramfb 模拟两个 wl_output，测试跨屏 enter/leave。未验证物理多屏、热插拔或非默认硬件行距。

独立模式支持每个顶层窗口一个 xdg_popup 和对应的定位、抓取及关闭流程。内置应用使用 ew_text_v1 传递预编辑、提交和最长 2047 字节的 UTF-8 剪贴板文本。P9 已将独立于该文本缓存的标准选择传输扩展至 wl_data_device_manager v3，支持多 MIME 和拖放，传输仍依赖 memfd。

以下测试使用临时镜像。原生脚本检查会话身份、鼠标、键盘、旋转及窗口跨屏，桌面脚本比较候选字形、计算结果和跨应用粘贴的像素。另见[上游客户端与弹窗测试](../system/xwin/apps/ewwayd/tests/README.md)。

```sh
python3 -B porting.qemu/test_wayland_native.py --output /tmp/ew-native
python3 -B porting.qemu/test_wayland_native.py --rotate 1 --split --output /tmp/ew-rotated
python3 -B porting.qemu/test_wayland_shell.py --output /tmp/ew-shell
```

### Gaokun3 独立桌面

实机使用 USB 启动。保留 v6 原板级 BSP 和 `bddb82be2` 内核基线，仅回移 `git diff 4149e6f75 9007262e3 -- kernel` 涉及的四个文件。保留原调度器、16 KiB 页和设备初始化。编译前复建的旧内核必须与实际 ESP 文件一致。本次旧版与新版均为 967104 字节。

| 文件 | SHA-256 |
|---|---|
| 原始 8GEN3/KERNEL.BIN | `b62ff0a2c2467aff65405167323596fb9f539c46e0e46b39b2efb76e68b508d2` |
| 带共享内存传输的内核 | `b5e437ef0db3a3566bbfced17b91ed23dfd4234094c2bb0eb14d77ad1ea22ba9` |

以下命令在仓库根目录运行。SDK 指向使用当前 P3 用户态构建的 8gen3 SDK 绝对路径。原生版使用标准 wl_shm 和 SCM_RIGHTS，独占桌面直接读取面板、USB 和蓝牙输入。键盘驱动提供翻译后的字符，无法完整还原物理按键时序。

```sh
D=system/xwin/apps/ewwayd
make -B -C "$D" ARCH=aarch64 HW=8gen3 BUILD_DIR="$SDK" WAYLAND_GK_NATIVE=yes
SDK="$SDK" sh "$D/tests/build-upstream.sh" "$D/aarch64/gk-native/waytest"
cc -std=c99 -Wall -Wextra -Werror "$D/tests/gk-input.c" -o /tmp/gk-input && /tmp/gk-input
python3 -B "$D/tests/test_gk_native.py" --sdk "$SDK" --port "$PWD/porting.qemu"
```

先用原桌面启动新内核并验证 wlshmtest，再按[一次性会话说明](../system/xwin/apps/ewwayd/tests/gaokun3/README.md)准备用户态。一次性入口会在启动服务前自行删除，后续开机使用原 init.rd，保留新内核。原内核需通过外部主机单独恢复。保留 SSH，禁止在 XWin 已接管显示时再启动该原生会话。

#### 2026-12-23 真机结果

EFI 分区先做本地备份，只更新内核簇链中的 363 个扇区，写后完整回读 64 MiB 与目标一致。原版 wlshmtest 在旧内核第 103 行失败，更新后同一程序在 Misa 和独立 Wayland 会话均通过。板端原 /etc/init.rd 校验值未变。

独立启动后 wl_status 返回 ok=1、consumed=1、guard=1、x=0、native=1、wrong_user=0，/dev/x 不存在。SSH 保持可用，逻辑显示为 2560×1600。现场确认桌面可见、触摸能打开便笺。便笺与计算器同屏时两个进程及画布特征均已确认。

上游客户端 waytest popup 完成注册、首个配置、输出进入、首帧、弹窗显示与销毁。96×48 弹窗覆盖 4608 个像素，关闭后对应色块采样从 11392 恢复到 16000。退出上游客户端后两应用画面恢复。显示计数来自逻辑画布。标准数据设备选择传输的两轮回归在 QEMU 中通过，实体键盘、蓝牙输入和标准选择传输未在本次实机中验证。

### Gaokun3 旧内核上的嵌套测试

已在运行 Misa 的 8gen3 真机以普通账户测试。板端标准版可以启动宿主，wlshmtest 却在第 103 行失败，发送不受支持的套接字 FD 时没有得到预期的拒绝。标准演示客户端随即退出。对应的旧内核源码没有 PX_MEMFD 等操作。不要将 QEMU 的 virt 镜像直接用于该硬件。

为保留真机当前会话，另设 `WAYLAND_LEGACY=yes` 构建。它在 XWin 内显示 1280×800 桌面，使用专用 AF_UNIX 端点和合成器分配的 SysV 共享内存。ew_gk_pool_v1 和 ew_gk_seat_v1 仅与同一构建的客户端配套使用。旧版 xim_none 仅提供翻译后的字符，gk 模式忽略未定义的 evdev 字段。左上菜单可切换任务，点击右上 ABC 切换拼音。

在已构建 8gen3 用户态 SDK 的工作树根目录运行。LEGACY_LIB_DIR 指向与在用桌面匹配的旧版静态库目录，SDK 为本次交叉编译目录。两套构建产物相互独立。

```sh
D=system/xwin/apps/ewwayd
make -C "$D" ARCH=aarch64 HW=8gen3 BUILD_DIR="$SDK" LEGACY_LIB_DIR="$LEGACY_LIB_DIR" WAYLAND_LEGACY=yes
make -f "$D/tests/wlverify.mk" SDK="$SDK" wlverify check-wlverify
python3 -B "$D/tests/test_legacy.py" --repo "$OLD_QEMU_REPO" --binary "$D/aarch64/legacy/ewwayd"
```

OLD_QEMU_REPO 为已构建 1 GiB 内核和 Misa 根目录的 P1 之前的工作树。将兼容版 ewwayd 与 SDK 下 rootfs/bin/wlverify 传到板端专用目录，核对摘要和执行权限。启动器按以下路径查找应用。

```sh
/bin/bgrun /home/misa/wlp3e890/ewwayd gk
/bin/bgrun /home/misa/wlp3e890/ewwayd app notes
/bin/bgrun /home/misa/wlp3e890/ewwayd app calc
/home/misa/wlp3e890/wlverify both
```

2026-12-23 真机验证覆盖顶栏、Dock、四色图、便笺和计算器同屏。wlverify 连续两次读取 XWin 合成缓冲区，只输出匹配计数。测试未替换系统文件、重启或接管物理显示，不能据此推断标准 FD 传输、面板扫描输出或独立启动已通过。

## P2 嵌套多窗口桌面

在 Misa 中启动一个 640×440 的 [ewwayd](../system/xwin/apps/ewwayd) 宿主。每个客户端是独立进程。点击窗口可置顶并切换键盘焦点，按住标题栏拖动，拖动右下角调整大小，点右上角关闭。客户区按下后，指针保持抓取到松开。宿主失焦时取消拖动和按键状态。原有桌面的启动配置保持不变。

在下方构建完成后，可以在 EwokOS 终端中运行以下命令。等待服务窗口出现后再启动客户端。

```sh
/bin/bgrun /apps/ewwayd/ewwayd
/bin/bgrun /apps/ewwayd/ewwayd client
/bin/bgrun /apps/ewwayd/ewwayd client 2
```

按 M 让第一个演示窗口取消映射并重新配置。按 Esc 让第二个客户端直接退出，用于检查资源清理。再运行 `/bin/bgrun /apps/ewwayd/ewwayd client 3` 验证新连接。

| 模块 | 实现与界限 |
|---|---|
| server.c | 最多 8 个并发连接，每连接一个顶层表面，4 个定长池合计最多 16 MiB，16 个缓冲区，每边最多 2048 像素。协议对象按连接隔离。拒绝越界、首次配置前提交图像、重复确认序号和错误 pong。 |
| scene.c | 层序和命中测试共用窗口栈，按提交生效的输入区域处理穿透。CPU 合成支持预乘透明度。保守地重绘整个宿主以恢复被遮挡区域。 |
| input.c | 提供 wl_seat、wl_pointer 和 wl_keyboard，发送 US XKB 键盘映射 FD。QEMU virtio、vkeybd、libkeyb 和 xim_none 协商传送物理键码。v1 由客户端决定重复节奏，服务端过滤宿主合成的重复按下。其他设备须先接入物理键码通路。 |
| 测试范围 | 只实现所用的 v1 请求子集，不含弹窗、子表面、自定义光标、完整输入法和同一连接多顶层。套接字仍用于单用户实验。尚未上板。 |

## 构建与复现

服务端与演示客户端手写 Wayland 二进制协议子集。为避免两端共享相同编码错误，另用 [独立客户端](../system/xwin/apps/ewwayd/tests/upstream-client.c) 通过上游 libwayland-client 和 scanner 生成的 xdg-shell 绑定复验。适配代码处理平台相关的套接字与 FD 接口。独立探针覆盖 registry、ping/pong、配置、共享缓冲区、释放和帧回调，键鼠测试由双客户端脚本负责。

使用 AArch64 裸机 GCC 工具链、QEMU、Python 3 和 e2fsprogs，在仓库根目录执行以下命令。测试虚拟机使用 1024 MiB 内存，内核需要按同样大小强制重编。

```sh
make -B -C porting.qemu/kernel ARCH=aarch64 PAGE_SIZE=16k QEMU_MEM=1024 -j8
make -C porting.qemu/system x ARCH=aarch64 WAYLAND=yes -j8
python3 -B porting.qemu/test_wayland.py --output /tmp/ew-wayland-proof
python3 -B porting.qemu/test_wayland_p2.py --samples 50 --timeout 240 --output /tmp/ew-wayland-p2
python3 -B porting.qemu/test_desktop.py
python3 -B porting.qemu/test_desktop_ime.py
```

[上游互通复现说明](../system/xwin/apps/ewwayd/tests/README.md) 列出三个源码包和独立构建命令。测试采用 Wayland 1.23.1、wayland-protocols 1.44 和 libffi 3.4.4。原始键码回归可按 [test_evdev.c](../system/gui/libs/keyb/tests/test_evdev.c) 文件头的宿主命令执行，验证 P 与 F1 具有相同转换字节时仍能独立释放。

[双客户端测试](../porting.qemu/test_wayland_p2.py) 默认在 TCG 运行，Apple Silicon 可加 `--hvf`。每个样本从注入鼠标按下计时到首次读回预期层序。每次等待画面匹配后才发起下一次切换。latency.json 中的旧画面采样数不能推算实际丢帧率。空闲 CPU 按宿主 QEMU 进程计，100% 表示一个逻辑核，无法读取进程计时时记为 null。峰值 RSS 取构建、制盘和模拟器子进程中的最大值。两者均不能直接归因于 guest 中的合成器。

测试复制 rootfs，只在副本中修改启动脚本。检查 serial.log 中的 wlshmtest: PASS、EWWAYD_READY、EWWAYD_NEGATIVE_OK、EWWAYD_SYNC_OK 和 EWWAYD_FRAME_OK，并从 QMP 截屏独立校验 320×200 测试图的四块颜色。wayland.png 保存整个桌面。负例会产生预期的 EWWAYD_REJECT 日志。日常启动配置保持原样，手工演示时先运行 `/bin/bgrun /apps/ewwayd/ewwayd`，再运行 `/apps/ewwayd/ewwayd client`。

| 范围 | 本版行为 |
|---|---|
| P0 | 固定 AF_UNIX 路径 `/tmp/wayland-0`，registry、bind、sync、delete_id，支持消息分片和客户端重连。 |
| P1 传输 | 每次 sendmsg 只带一个已定长的 memfd，附带至少一个字节。每方向最多排队 32 个 FD。单文件最大 16 MiB，全局 64 MiB。仅支持零偏移整段 MAP_SHARED，允许只读或读写。关闭 FD 后映射仍有效，fork 继承映射。 |
| P1 显示 | XRGB8888 和预乘 ARGB8888。完成首次空提交、configure、ack、提交快照、release 和 frame 回调。回调不保证物理显示完成。 |
| 使用限制 | 固定地址未提供多用户会话隔离。池不能增长，带 FD 的控制边界不支持 MSG_PEEK。未支持通用文件映射。 |

## 初始调研与方案比较（实施前基线）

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

## P3 验收记录

AArch64 virt 在 2560×1440 ramfb 上启动独立镜像，串口确认 uid/gid 均为 100 且没有 /dev/x。TCG 覆盖四种旋转，HVF 复验默认方向及 90° 下两块 720×2560 逻辑输出。跨屏便笺拖回左屏后，客户端收到右屏 leave。桌面回归输入“你好”，将 12+3 的结果与直接输入的 15 比较，再复制到便笺，与手工输入逐像素比较。

上游客户端在 HVF 和 TCG 下验证双输出、弹窗显示与底图恢复，以及同一客户端的两轮标准数据设备传输。直接销毁活动数据源的用例在修复前未收到空 selection，修复后通过。跨应用复制粘贴由内置应用的文本扩展单独验证。Misa 的 P1 共享内存、P2 双窗口和原桌面回归通过。

## P2 验收记录

在 AArch64 virt、4 核、16 KiB 页、1 GiB 内存和 2560×1440 桌面上，双客户端通过 Shift+A 长按、鼠标抓取、区域穿透、窗口切换、移动、缩放、断连重接、关闭与重新映射。原桌面和中文输入法在 HVF 和 TCG 下均有通过记录。TCG 首次贴边取消等待超时，原脚本独立复跑通过。拼音测试曾在仅出现 zho 时保存第一页，现等待完整输入和首个候选出现后才翻页。

HVF 的一轮 100 次切换均从截图观察到，P50 为 40.9 ms，P99 为 70.5 ms，约 3 秒空闲采样中 QEMU 平均占用一个逻辑核的 17.3%，宿主子进程峰值 RSS 为 1088.5 MiB。此次测量期间另有 TCG 测试运行。随后并入失焦和隐藏窗口清理改动的构建通过了 TCG 双客户端、P1 及上游客户端测试。性能数据只作开发参照。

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
