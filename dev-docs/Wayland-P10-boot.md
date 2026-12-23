# Gaokun3 桌面启动选择和回退

默认继续使用原 Misa 配置。以下离线构建只适配 [P3 记录的早期 PCIe USB 基线](../system/xwin/apps/ewwayd/tests/gaokun3/README.md)。BASE 指向该 BSP 和固定 init.original，SDK 指向匹配的 8gen3 构建目录。OUT 必须是全新目录。

```sh
python3 -B system/xwin/apps/ewwayd/tests/gaokun3/prepare.py \
    --baseline "$BASE" --sdk "$SDK" --out "$OUT" --p10 once
(cd "$OUT" && shasum -a 256 -c SHA256SUMS)
```

| 选择 | 生效方式 |
| --- | --- |
| Misa | 不安装入口，照常运行 /etc/init.rd |
| once | 仅安装一次性入口，不存在 /etc/wl_keep。启动前注释、同步、回读、删除并复核入口。下一次正常启动恢复 Misa |
| persistent | 构建时将 once 改成 persistent，另带 /etc/wl_keep。只有入口和选择文件都匹配、属主与权限合规，才保留入口跨启动试用。选择文件内容或权限错误时跳过试用 |

仅在获准的测试盘上安装。事先确认原 Misa 可启动，核实旧 shell 指纹、内核和根分区，保留已知可启动介质。先部署普通用户的 /home/misa/wlp10/ewwayd 和应用包、wl_status。确保没有旧的 init0.rd、wl_keep 或其他维护入口，任何名称冲突均停止。用 root 权限将 wl_boot 放到 /sbin、wl_session10 放到 /bin（均 0755），wl_boot.rd 和可选 wl_keep 放到 /etc（0644），逐项回读验证。最后安装 /etc/init0.rd（root 0644）。恢复 Misa 时只撤销本次已核对身份的入口和选择文件，保留原 init.rd。移除选择文件但保留入口将再试用一次。

前台守护先校验父进程、过滤副本和固定脚本。公共驱动、字体、SSH 仅启动一套。wl_session10 降权至 misa 后启动子进程，60 秒内等待 Wayland 应答并验证 PID 和 UUID。启动超时只向身份核对通过的子进程发停止信号。启动失败或退出后，前台命令结束，同一脚本继续执行原 XServer、输入和 Misa 命令。若进程无法退出，继续等待以避免争用显示。正常握手后不因待机期间无响应终止桌面。此机制无法处理固件、内核、公共驱动阻塞，也无法保证 Misa 自身成功启动。

离线构建执行守护、进程身份和超时单测。完成独立 Wayland 虚拟镜像构建后，运行 `python3 -B porting.qemu/test_wayland_boot.py`。TCG 使用独立临时磁盘，分别验证缺少程序、挂起（虚拟机缩短为 5 秒）后 shell 继续执行标志程序，以及正常握手时保持前台。此测试未运行真实 Misa，也未验证真机冷启动。不能据此更换默认桌面。
