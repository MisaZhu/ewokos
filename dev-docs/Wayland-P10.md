# Wayland P10 图形试点、显示待机与可选启动

从 P9 的 `e91ae8eab` 继续开发。默认桌面和板端启动文件保持原样。当前可交付 CPU 合成的独立会话。真机 GPU 收益、冷启动、整机休眠和 24 小时稳定性尚未验收。

## 功能入口

- [图形试点](Wayland-P10-render.md)保留标量合成，构建参数 `EW_P10_NEON=yes` 启用 AArch64 透明混合优化。NEON 使用 CPU。独立 wlblit 仅用合成图案对照 1:1 Blit，结合服务计数器排除内部 CPU 回放。报告支持配对延迟、外部功率和内存采样。无导入和 Fence 释放保证时，桌面不提交 GPU 作业或直接扫描客户端缓冲。
- [待机与长期测试](Wayland-P10-resume.md)支持控制中心 Sleep、Ctrl+Alt+S 和同一用户的 ewwayd sleep、ewwayd wake。待机时提交黑帧并暂停合成，保留应用。按键或触摸唤醒后全刷。需要保护内容时先使用锁屏。黑帧不能保证面板、背光或 SoC 断电。
- [启动与回退](Wayland-P10-boot.md)提供 Misa、一次性 Wayland 和持续试用选择。启动失败或进程退出后继续运行原桌面命令。握手成功后不做超时重启。离线包不包含固件或内核恢复机制。

## 可重复验收

使用已有完整 AArch64 virt SDK、NSH 依赖、内核和 e2fsprogs。以下命令在仓库根目录运行。具体的 Gaokun3 SDK、离线包构建与选择文件要求见上面的分项说明。

```sh
set -e
P=porting.qemu
D=system/xwin/apps/ewwayd
T=$(mktemp -d)
make -C "$P/system" wayland-sd ARCH=aarch64 NSH=yes
make -C "$P/system" wayland-verify ARCH=aarch64
python3 -B "$P/test_wayland_boot.py" --hvf
python3 -B "$D/tests/test_p10_blit.py" --port "$P" --sdk system/build_aarch64/virt --hvf --output "$T/blit"
python3 -B "$P/test_wayland_p10.py" --cycles 8 --hvf --output "$T/standby"
python3 -B "$D/tests/test_p9_apps.py" --image "$P/system/root_aarch64_wayland.img" --hvf --output "$T/apps"
```

本轮复用了 P9 本地 FFmpeg SDK 和 ewebview 源码副本，未下载新依赖。AArch64 QEMU HVF 集成结果如下。

| 项目 | 实测范围 |
| --- | --- |
| 标量和 NEON | 宿主 ASan/UBSan 逐像素对照通过。另编译 NEON 合成器，确认存在向量指令，旋转 90°、双逻辑输出 1440×2560 测试通过 |
| Blit | 虚拟机 CPU 32 次复制逐字节一致，非 690 后端拒绝提交。模拟统计拒绝 CPU 回放、少一个样本和像素不符。未取得 GPU、功耗或实际 RSS 对照数据 |
| 启动 | 正常握手保持前台。程序缺失或超时后执行下一条标志命令。未在虚拟机中运行 Gaokun3 原版 X 桌面 |
| 待机恢复 | 诊断盘八轮共约 61 秒。每轮验证黑帧、便笺像素保留、唤醒键未输入、日历异常断开和便笺正常关闭。恢复提交为 9、3、5、2、3、3、3、4 ms，不含实际面板扫描 |
| 资源 | 每轮末合成器堆 28,114,944 字节，共享内存 29,523,968 字节，连接、窗口、协议 FD、池、映射、缓冲和快照均归零 |
| 应用 | 完整发布镜像九个日常应用逐一启动关闭。8gen3 程序模拟部署使用 test_p4.py 的 --p10 --reuse-p9，原七应用和新增九应用均通过，确认实际选择第 9 版应用组 |

## Gaokun3 交付与尚未验收的项目

本地输出在 `dist/gaokun3-wayland-p10`。device 仅含 ewwayd 和 wl_status，目标目录为 /home/misa/wlp10。此精简包依赖已经校验的 P9 应用组和 P8 壁纸。完整独立部署还需在 P10 目录放置对应的 wlnsh、palette、daily、online、许可证和壁纸。trial 为独立图形工具，once 和 persistent 为离线启动包，logs 包含本轮摘要和 cycles.jsonl。只测试会话时不安装任何启动包。

启动前必须核对[原板端基线](../system/xwin/apps/ewwayd/tests/gaokun3/README.md)的 staging checks，特别是 /etc/cap.json 应不存在。若存在权限策略，停止套用此基线，不应删除或放宽策略。启动测试须另行授权。先验证一次性启动、失败回退到可交互的 Misa 和下一次冷启动，再评估持续试用。保留原启动介质与恢复路径。

按路线图继续记录板端图形对照、真实休眠前后输入和显示状态、长时间资源趋势与崩溃证据。使用 --hours 24 可运行虚拟机长测。真机条件未满足前保持 CPU 合成和原默认桌面。

## Gaokun3 独立会话实测

在 P9 会话运行期间新建 /home/misa/wlp10，仅上传 ewwayd 和 wl_status。本地 SHA-256 校验通过，两项程序与 P9 的 daily、online、palette、wlnsh 和 P8 壁纸均通过真机 MD5 回读。仅结束已核实的 P9 合成器，原应用随连接关闭退出。用普通用户启动 P10 的 gk-native 模式，未安装启动包、替换驱动或重启设备。/etc/init.rd 与 /etc/display.json 的 MD5 在切换前后分别保持为 `38f814906c9791694cf12f6f19c1669f` 和 `06ee473cff442bff3e8905a6ee2d3870`。

通过 P10 启动 NSH 计数器，首次加载时有明显等待。显示稳定后执行 ewwayd sleep 和 ewwayd wake。2560×1600 帧缓冲的非黑像素数依次为 4,096,000、0、4,096,000。恢复前后 NSH 特征像素数均为 188,619，加减按钮分别为 2,995 和 3,027。全屏哈希不同，未判定整帧逐像素相同。合成器 PID 436、UUID 18014 和计数器 PID 498 均保持，状态查询返回 native=1、p10=1、duplicate=0。此项验证显示待机，未测物理背光、电源状态或整机挂起。

现场触摸复测通过。计数器加 1 后在控制中心点 Sleep，黑屏后轻触唤醒，数字仍然保留，再次点加 1 正常递增。随后复查合成器和计数器身份未变，仍为单实例，两份配置的校验值也未变。
