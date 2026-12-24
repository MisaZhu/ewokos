# 旧内核兼容桌面

此构建用于旧 XWin 会话内运行随附的 Notes 和 Calculator。普通 P3 构建使用标准 Wayland 的共享缓冲和 FD 传递。兼容构建单独开启，在自己的 AF_UNIX 地址上使用私有的 ew_gk_pool_v1 和 ew_gk_seat_v1，不能用于验证上游客户端互通。

## 离线检查

从本目录运行 `python3 -B tests/check_kernel_transport.py /path/to/kernel-source-checkout`。脚本只核对给定检出中的 syscall 表、mailbox 分发、POSIX IPC 和 SysV 共享内存源文件。它不会执行目标系统位于 SYS_IPC_MSG 下的任何子命令。遇到未知或缺失文件即返回非零。LEGACY_ONLY 表示匹配的源码只有旧传输，P3_SOURCE 表示匹配支持 memfd 和 SCM_RIGHTS 的源码。结果无法证明某个运行中的内核与该源码一致。

旧板级基线 bddb82be2 与虚拟机基线 a2f2d132e 的 PX 枚举截止 PX_TRIM。P1 提交 9007262e3 将 PX_MEMFD 等操作追加在后面，并为流新增 PX_RIGHT。直接试发控制数据还可能导致旧内核只消费字节、丢失描述符，因此兼容程序不做自动在线探测。

## 构建和回归

使用 P3 的 8gen3 SDK 头文件和已确认匹配旧板级系统的静态库。构建前将目标工具链加入 PATH。LEGACY_LIB_DIR 必须指向旧库目录。不同版本 SDK 切换时使用 -B 重新编译。

```sh
make -B ARCH=aarch64 HW=8gen3 WAYLAND_LEGACY=yes \
  BUILD_DIR=/path/to/p3/system/build_aarch64/8gen3 \
  LEGACY_LIB_DIR=/path/to/old/system/build_aarch64/8gen3/lib
python3 -B tests/test_legacy.py --repo /path/to/pre-p1/checkout \
  --binary aarch64/legacy/ewwayd --output /tmp/gk-legacy-proof
```

兼容目标只生成本目录下的 `aarch64/legacy/ewwayd`，不替换默认镜像。测试在临时 rootfs 副本中放入该 ELF，使用给定旧仓库自带的 kernel8.img 和 2560×1440 virt X 会话。命令 `/home/misa/wlp3e890/ewwayd gk` 打开 1280×800 宿主窗口。内部 Dock 从同一绝对路径拉起两个子进程。测试在 QEMU 中点击 Notes，输入 A 并检查提示文字消失，再点击 Calculator，验证应用首帧日志及背景像素。

## 传输边界

- 旧系统 AF_UNIX 在内核对象名空间解析 `/tmp/ewwayd-legacy`，不依赖创建文件。保留原有顶层配置、表面提交、合成和 EW_TEXT。禁用直接显示和 wl_data_device_manager。
- 服务端按尺寸分配 IPC_CREAT | IPC_EXCL | 0600 的 SysV 段，并始终保留自己的映射。旧内核不支持通过 IPC_STAT 可靠查询大小，服务端不接受客户端提供的 shmid。客户端仅连接受信任的同账号服务端，接收标识及长度后附加、绘制、分离，随后按原有缓冲生命周期提交。最后一个映射分离后释放。此方案没有 FD 隔离，不能将同账号下不受信任的程序视作隔离边界。
- 旧 xim_none 只写翻译字符。其事件联合体中对应新 evdev 的字节可能未初始化，gk 模式始终按旧字符解释。该路径不能还原物理按键时序。工具栏输入法区域可点击切换。
