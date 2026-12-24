# Gaokun3 v030 离线镜像组装

这里只处理备份中的普通文件。工具不会访问块设备、写入分区表或挂载磁盘。不适用于旧版 perf6 测试盘、通用安装 U 盘或 QEMU 镜像。

在工作区根目录运行。将 `B` 指向权限为 0700 的本地私有目录，`APP_STAGE` 与 `BOOT_STAGE` 指向与新内核同一 ABI 的应用和启动覆盖树。使用 e2fsprogs 1.47.4 和 macOS 的 fsck_msdos。输出路径必须不存在。

```sh
D=system/xwin/apps/ewwayd/tests/gaokun3
export PATH=/opt/homebrew/opt/e2fsprogs/sbin:$PATH
python3 -B "$D/desktop_esp.py" "$B/esp.img" "$B/kernel-new.bin" "$B/esp-new.img"
python3 -B "$D/desktop_root.py" "$B/root-original.img" "$APP_STAGE" "$BOOT_STAGE" "$B/root-new.img"
```

- ESP 需匹配 v030 的 64 MiB 快照指纹，并且新旧内核等长。脚本逐簇核对原始文件、目录、两份 FAT 和空闲簇计数，仅替换 KERNEL.BIN 实际字节。完成后以只读模式检查 FAT32，再回读整个结果，比对其他文件的 SHA-256、目录入口和簇链。原盘内核范围是相对 ESP 起点的半开区间 [19852800, 20836344)。
- 根文件是 512 MiB ext3、4096 字节块、128 字节 inode。预检和日志回放只作用于临时副本。要求原有 init.rd 和 shell 完全匹配指定 BSP，没有冲突的维护入口。覆盖安装来自本地可信构建的系统程序，保留原有用户主目录和系统服务。按文件回读安装内容、属主和权限，并执行 e2fsck -fn，剩余空间须至少 16 MiB。生成的根文件包含原有私有数据，按原盘同等保护，勿提交或公开发布。
- 两个输出都是分区镜像，均不是整盘镜像。文件系统校验不代表原板冷启动成功。应用、启动守护、服务、内核必须使用兼容的系统调用编号。QEMU 验证应使用对应 virt 内核并使构建参数 QEMU_MEM 等于启动实际内存，本仓库的 Wayland 脚本为 1024 MiB。QEMU 的 native 输出和输入无法替代 gk-native 触摸与板端驱动验收。
