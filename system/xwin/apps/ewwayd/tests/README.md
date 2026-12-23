# 用上游 libwayland-client 验证 ewwayd

目标环境为 AArch64 virt X。先按仓库说明用 `WAYLAND=yes` 构建系统和镜像，确认 `porting.qemu/system/build_aarch64/apps/ewwayd/ewwayd` 已更新。宿主需有 cc、Expat、shasum、make、Python 3、QEMU、mke2fs，并将 aarch64-none-elf 工具链加入 PATH。

从仓库根目录执行下列命令。构建脚本先用内置 SHA256 清单校验三个 Debian 源码包，再在临时目录中运行官方 scanner 和交叉编译器。可用 ARCHIVES 指定本地压缩包目录，默认 /tmp。仅在缺少源码包时执行下载。

```sh
curl -fLsS https://deb.debian.org/debian/pool/main/w/wayland/wayland_1.23.1.orig.tar.gz -o /tmp/ew-p2-wayland.tar.gz
curl -fLsS https://deb.debian.org/debian/pool/main/libf/libffi/libffi_3.4.4.orig.tar.gz -o /tmp/ew-p2-ffi.tar.gz
curl -fLsS https://deb.debian.org/debian/pool/main/w/wayland-protocols/wayland-protocols_1.44.orig.tar.xz -o /tmp/ew-p2-protocols.tar.xz
T=system/xwin/apps/ewwayd/tests
sh "$T/build-upstream.sh" /tmp/waytest
python3 -B "$T/test_upstream.py" /tmp/waytest --output /tmp/ew-upstream-proof
```

测试只修改临时 rootfs 副本。QEMU 默认使用 TCG，支持 `--hvf`。通过条件为串口依次可见 UPSTREAM_REGISTRY_OK、UPSTREAM_CONFIGURE_OK、UPSTREAM_FRAME_OK，并由 QMP 读到四个指定颜色区域。日志和截图保存为 serial.log、upstream.png。

程序在 guest 内运行两个独立进程。客户端直接使用 Wayland 1.23.1 的 wayland-client.c、connection.c、wayland-util.c 和 libffi 3.4.4，协议代码由 scanner 从核心 XML 和 wayland-protocols 1.44 stable xdg-shell 生成。客户端不包含 ewwayd 的 wire.h。适配仅限单线程探针需要的 socket、dup、recvmsg 和 CLOEXEC 处理，缺失的 open_memstream 使 WAYLAND_DEBUG 跟踪不可用。该测试覆盖 registry、sync、ping/pong、首个 configure/ack、wl_shm FD、buffer.release 和 frame 回调。完整工具包支持需单独验证。

## 独立会话、弹窗和双逻辑输出

另准备 `porting.qemu/system/build_aarch64_wayland` 和上文的客户端。下面两条命令分别测试单输出和双逻辑输出。

```sh
python3 -B "$T/test_upstream.py" /tmp/waytest --native --output /tmp/ew-native-proof
python3 -B "$T/test_upstream.py" /tmp/waytest --native --split --output /tmp/ew-split-proof
```

独立模式保持 wlsession 和权限配置不变。在临时副本中，探针先作为 wlsession 降权后的启动器运行，然后以同一用户分别执行原合成器和上游客户端。测试要求 /dev/x 缺席、收到 wl_output.geometry 和当前模式、主表面进入输出。加上 `--split` 后，仅在临时副本设置 wayland_split=2，检查一个 2560×1440 ramfb 上两个 1280×1440 逻辑输出的位置及两个 wl_surface.enter。该测试没有覆盖两台物理显示器。

独立模式还通过 xdg_positioner 创建同连接的 xdg_popup，验证父表面相对位置 (32,32)、96×48 尺寸以及第二个共享缓冲的 release 和回调。QMP 在弹窗可见时采样三条完整色带并保存 popup.png。客户端销毁弹窗并进行 roundtrip，QMP 检查相同位置恢复父窗口颜色并保存 upstream.png。嵌套模式增加 `--popup` 也可启用此检查。

## 标准数据设备与剪贴板

`--native` 自动验证 wl_data_device_manager v1。探针收到 wl_keyboard.keymap 和主表面 enter 后，QMP 注入 A 键。客户端先尝试错误序列号并确认未产生 offer，再用实际的按键序列号设置选择内容。客户端同时担任发送方与接收方。接收方通过 wl_data_offer.receive 传入一个 4096 字节 memfd，合成器将 FD 随 wl_data_source.send 转发，发送方映射并写入 UTF-8 文本，接收方重新映射原 FD 并逐字节核对。每轮清空选择、检查 cancelled 和空 selection、销毁 source 和 offer，再做 roundtrip。最后一次直接销毁当前选中的 source，确认收到空 selection 并释放旧 offer。成功标识为 `UPSTREAM_SOURCE_DROP_OK` 和 `UPSTREAM_SELECTION_OK transfers=2 cancelled=2`。

这条 v1 回归覆盖同客户端、单 MIME 类型和定长 memfd。桌面自带应用的 ew_text_v1 仍走独立路径。

## P9 跨进程剪贴板与拖放

按上节重新构建上游探针，在独立会话镜像中运行以下两项。测试用临时镜像设定临时账户密码，镜像原件不变。使用 EW_P5_TRACE=yes 构建合成器还会核对两个连接均已释放，FD、映射和快照统计归零。

```sh
python3 -B "$T/test_upstream.py" /tmp/waytest --native --grab --split --output /tmp/ew-upstream-v1
python3 -B "$T/test_p9_data.py" /tmp/waytest --output /tmp/ew-upstream-p9
```

P9 运行两个独立的上游 libwayland-client 进程。它们绑定 wl_compositor v4、wl_seat v4、wl_output v2、wl_data_device_manager v3 和 xdg_wm_base v1。测试检查 2 倍缓冲缩放、damage_buffer、销毁 wl_buffer 后旋转原有内容、键盘重复策略和输出属性。剪贴板逐字节比较 UTF-8 和二进制数据。拖放验证 URI 列表、拖动图标位置与移除、COPY 和 MOVE 协商、锁屏和对端突然退出时取消。测试还尝试错误序列号、过期 offer 和未声明 MIME，检测额外传输。这里的 MOVE 只验证协议协商和完成信号，文件移动由应用决定。

每个连接限 8 个数据源和 8 个未销毁的 offer，每个源最多 8 种 MIME，每种不超过 127 字节。当前依赖 EwokOS memfd，每次 sendmsg 仅传一个文件描述符。探针在发送 receive 后显式 flush，普通管道和完整 GTK、Qt 工具包启动均未验证。拖放使用指针的实际按下序列号，协商 COPY 或 MOVE。桌面沿用系统指针主题。

## P4 应用验收

在 `system/xwin/apps/ewwayd` 下运行。准备已构建的独立 virt 镜像，AArch64 SDK 目录 `SDK`，包含 `ewwayd`、`wlnsh`、`palette` 三个可执行文件的目录 `BIN`，以及包含 nsh、activity、gomoku、xprocs、settings 各自 res 子目录的 `APPS`。脚本只写临时镜像和指定证据目录，默认 TCG，可选 `--hvf`。两种模式使用同一个 wlsession 权限配置。下列第一条在临时镜像中模拟板端 P4 目录，第二条使用常规 native 的 /apps 路径。

```sh
python3 -B tests/test_p4.py --sdk "$SDK" --apps "$APPS" --bin-dir "$BIN" --output /tmp/p4-gk
python3 -B tests/test_p4.py --sdk "$SDK" --apps "$APPS" --bin-dir "$BIN" --native "$VIRT_EWWAYD" --output /tmp/p4-virt
```

普通会话检查 `/apps/nsh/wlnsh` 与 `/apps/palette/palette`。仅以 `/home/misa/wlp4/ewwayd gk-native` 启动的板端测试会话使用同目录的 wlnsh 和 palette，复用 /apps 下已安装的应用资源。P3 入口 `/home/misa/wlnative/ewwayd gk-native` 保持两个内置应用。应用列表在合成器启动时生成。全量菜单依次为 Notes、Calculator、NSH、Palette、NSH Gallery、Gomoku、Activity Monitor，普通会话可使用 F2 至 F8。Dock 左右两侧分别启动 NSH 计数器和调色板。菜单最下面一行可点按切换窗口。

验收检查调色板颜色变化、跨进程粘贴到便笺、焦点切换、窗口关闭与重开、重复启动抑制、计数器操作及其重绘，并验证 Gallery、Gomoku 和 Activity Monitor 的内容像素和关闭。该测试使用 QEMU 指针，未覆盖物理触摸屏采样。若只验证 Palette 和两个内置应用，附加 `--palette-only`。

板端只读命令 `ewwayd capture` 输出逻辑画布的统计量，`nsh`、`plus`、`minus` 表示计数器背景和按钮的颜色像素数量，`red`、`orange` 表示调色板前两色的像素数量。这些数值受遮挡和桌面其他内容影响。`tests/gaokun3/wl_status.c` 保留一次性启动检查，并统计每个应用实例。仅当检查通过、合成器唯一且账号匹配时打印 WL_PIDS。PID 和 UUID 只代表采样时刻，进程退出后 PID 可能被复用。
