# Wayland P8 桌面交互与验收

P8 在 P7 独立桌面上增加 Dock 状态、控制中心、设备服务、主题、登录和锁屏。沿用 ewok-endor 壁纸和现有启动方式。自动验收运行在 QEMU 和主机上，Gaokun3 实机结果见文末。

## 桌面操作

- 从左上角 Applications 用 Pin / Unpin 固定或取消固定。Dock 默认保留 NSH、便笺、计算器和调色板。未固定的应用运行时仍可见，退出后移除。蓝色标记表示运行，橙色表示最小化。点图标可切换或恢复已有窗口。菜单右侧列出本次会话最近使用的三个应用。
- 点顶栏 ABC 左侧的状态区打开控制中心。可查看时间、日期、电池、充电和 IP 状态，切换桌面明暗主题、锁屏和查看通知。主题作用于桌面外壳，应用自行绘制的内容保持原样。
- 音量、亮度每次调节 10 个百分点，读回驱动状态后显示。背光保留下限 8/255。支持写入但尚无读数时显示 Unset，可用两个按钮选 25% 或 75% 作为初值。Unavailable 表示缺少可用服务，相关操作禁用。
- 本地通知保留最近八条，支持未读提示、翻页和清空。事件包括启动失败或超时、电量低至 15% 且未充电、充电状态或地址变化、设置保存和设备操作失败。当前没有跨应用通知总线。
- 当前账户的 ~/.ewwayd-shell-v1 仅保存七个固定标志和主题位。读取时检查文件属主、格式和 13 字节长度，异常时使用默认值。异步写入后回读。最近应用、通知和密码均不写入该文件。QEMU 发布工具在镜像内按账户设置用户主目录属主及 0750 权限。

## 登录和锁屏

按 Ctrl+Alt+L、Super+L 或点 Lock screen。进入锁屏时撤销应用焦点、触摸和弹出菜单，阻断应用输入和启动器操作。解锁时通过 sessiond 校验当前用户名、UID、GID 与密码，恢复原窗口或另一个可见窗口。失败后清空输入并等待一秒。密码框使用独立触摸键盘，支持美式可打印 ASCII，最多 SESSION_PSWD_MAX − 1 字节，不使用拼音或剪贴板。

默认沿用已有登录方式。在 /etc/display.json 中将整数字段 `"wayland_login": 1` 加入现有对象，可要求每次启动独立桌面先认证。启用前确认账户有可输入的非空密码。无法认证或账户无密码时，手动锁屏不可用，强制登录则拒绝进入桌面。该功能只隔离 Wayland 会话的本地交互，不限制 SSH 或直接设备访问。

## 服务和绘制

| 数据 | 来源与行为 |
| --- | --- |
| 日期与时间 | /dev/time，virt 配置启动 timed |
| 电池与充电 | /dev/power0，过滤无效读数 |
| 网络 | /dev/net0 的 ip 查询，仅显示地址状态，不触发 DHCP |
| 音量 | /dev/sound0 混音器控制，不抢占播放。virt 声卡按设备权限和播放者身份限制操作，不开放其他进程的 PCM 和录音接口 |
| 背光 | /dev/disp0 的 brightness 命令，读数为驱动状态 |

ewwayd 在监听前启动独立服务进程，通过私有共享内存交换采样和请求。通常每两秒采样一次。超过七秒未更新时撤销旧值，采样线程长时间无进展时由服务进程自行退出，桌面异步回收。服务进程退出后，重开 Wayland 会话可重新启动采样。旧版 Gaokun3 声卡驱动若拒绝独立混音控制，音量显示不可用。

控制中心打开时，仅在连续两次提交均小于 10 ms 时更新 96×3 逻辑像素的强调线，最多六步、约 96 ms。提交变慢时直接显示最终状态。

## 复测

在已准备好 AArch64 工具链、virt 内核和 SDK 的仓库根目录执行。以下示例使用 macOS HVF，普通 TCG 环境可移除 --hvf。镜像交互测试使用临时快照，重置仅作用于测试虚拟机。

```sh
set -e
D=system/xwin/apps/ewwayd
P=porting.qemu
R=$P/system/build_aarch64_wayland
I=$P/system/root_aarch64_wayland.img
T=$(mktemp -d)
make -C "$P/system" wayland-sd ARCH=aarch64 NSH=yes
make -C "$P/system" wayland-verify ARCH=aarch64
python3 -B "$P/system/test_wayland_publish.py"
cc -std=c11 -Wall -Wextra -Werror "$D/tests/services_host.c" -o "$T/services"
"$T/services"
python3 -B "$P/test_wayland_services.py" --root "$R" --output "$T/drivers"
python3 -B "$D/tests/test_p8_shell.py" --image "$I" --hvf --output "$T/panel"
python3 -B "$D/tests/test_p8_shell.py" --image "$I" --hvf --sound --output "$T/audio"
python3 -B "$D/tests/test_p8_lock.py" --root "$R" --hvf --output "$T/login"
python3 -B "$D/tests/test_p8_lock.py" --root "$R" --hvf --no-password --output "$T/no-password"
python3 -B "$D/tests/test_p5_image.py" --image "$I" --kernel "$P/kernel/kernel8.img" --hvf --repeat 4 --cycles 4 --output "$T/raw"
```

- 发布镜像覆盖固定、最小化与恢复、最近应用、通知、主题、重启后读回偏好、启动去重和退出。virtio-snd 验证音量 100% → 90% → 100%，独立服务测试检查播放连续性、权限、无设备降级和卡死回收。主机样例覆盖电池、网络、背光下限和异常数据。
- 登录测试只在临时根目录设置测试密码，覆盖错误密码、无密码账户、锁屏期间输入隔离、触摸键盘解锁及焦点和文本恢复。
- 触摸回放使用独立构建的 EW_P7_INJECT=yes、EW_P5_TRACE=yes 测试版 ewwayd，覆盖到临时根目录后运行 `python3 -B "$D/tests/test_p8_touch.py" --hvf --root "$T/root" --output "$T/touch"`。200% 竖屏验证恢复、取消固定、重新固定、主题和锁屏解锁。发布包关闭注入和跟踪。
- Gaokun3 包用 test_p4.py 的 --p8 模式在 QEMU 验证独立桌面启动、会话握手、窗口切换、剪贴板和重启。操作前保存临时窗口内容，仅重开 Wayland 即可，不需要更改默认启动项。

## Gaokun3 实机验收

将 `af6c603ad` 的五个文件部署到 `/home/misa/wlp8`，逐一比对 MD5。保留 P7 目录，仅重开一次 Wayland。设备未重启，切换前后 `/etc/init.rd` 和 `/etc/display.json` 校验值一致。

- 屏幕回读为 2560×1600，顶栏和 Dock 均有输出。连续两次请求启动便笺，只有一个实例，画面回读确认便笺已显示。后续检测仍为同一合成器，便笺和五子棋各一个实例。
- 用户在屏幕上确认控制中心能打开、明暗主题能切换、电量可见。切换后读到 13 字节偏好文件 `EW1:11110000`，权限为 0600。未再次重开会话，跨会话恢复仅在 QEMU 验证。
- 系统时间和 IP 地址可从设备服务读取。当前会话缺少 `/dev/sound0`，`/dev/disp0` 的 `brightness` 查询返回 `no_reply`。用户确认两项均显示不可用。已验证缺失服务时的显示，尚未验证实际音量和背光调节。
- P8 真机触摸锁屏与解锁、Dock 固定和取消固定仍待验证。
