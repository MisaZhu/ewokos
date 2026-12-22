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

程序在 guest 内运行两个独立进程。客户端直接使用 Wayland 1.23.1 的 wayland-client.c、connection.c、wayland-util.c 和 libffi 3.4.4，协议代码由 scanner 从核心 XML 和 wayland-protocols 1.44 stable xdg-shell 生成。客户端不包含 ewwayd 的 wire.h。适配仅限单线程探针需要的 socket、dup、recvmsg 和 CLOEXEC 处理，缺失的 open_memstream 使 WAYLAND_DEBUG 跟踪不可用。该测试覆盖 registry、sync、ping/pong、首个 configure/ack、wl_shm FD、buffer.release 和 frame 回调。输入、第二窗口以及完整工具包支持需单独验证。
