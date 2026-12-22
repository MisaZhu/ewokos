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

该测试走标准 Wayland 请求和事件，限定为同一客户端、单 MIME 类型和定长 memfd。常规管道 FD、跨客户端的标准数据设备传输及拖放另需验证。桌面自带应用的 ew_text_v1 走独立路径。
