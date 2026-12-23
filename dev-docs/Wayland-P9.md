# Wayland P9 日常应用和跨进程数据交换

P9 从 P8 的 `b8d189d5f` 开始实现。九个应用都能从 Applications 打开，无需在桌面外启动命令。自动验收使用 AArch64 QEMU，包含 Gaokun3 交叉编译程序的模拟部署。Gaokun3 真机部署和验收范围见末节。未修改亮度、音量驱动或 Gaokun3 启动配置。

## 使用入口

打开 Applications，底部右箭头进入 DAILY，左箭头从首页循环到 ONLINE。点应用名启动，点右侧 Pin / Unpin 固定或取消固定。中间仍可切换窗口。Dock 保留原四个图标的锚点，空间不足时对新增项分页。最近应用限当前会话。

| 页面 | 应用与启动参数 | 操作及边界 |
| --- | --- | --- |
| DAILY | Files · `files` | 浏览主目录和根目录，输入路径，新建文件或文件夹，刷新，点文件在当前窗口查看或编辑。Back 返回目录，未保存时提示确认 |
| DAILY | Terminal · `terminal` | 在当前用户的持续运行的 /bin/shell 内执行逐行命令。可用软键盘、Enter、Run、Recall 和滚动。输入输出走管道，交互式全屏程序所需的完整 PTY 尚未提供 |
| DAILY | Settings · `settings` | 切换主题，读写设备支持的音量和背光。Restore 恢复打开窗口时读到的值。设备不可用时禁用相应项 |
| DAILY | Images · `images` | 浏览壁纸目录，查看 PNG、JPEG、GIF、TGA，支持适应窗口、缩放和双指操作 |
| DAILY | Text Editor · `editor` | 默认打开主目录的 Notes.txt，支持 UTF-8、选取全部、复制粘贴、保存和另存。上限 65,535 字节。原文件变化时拒绝覆盖，写入后读回校验。保存不保证断电原子性 |
| DAILY | Calendar · `calendar` | 通过时间服务显示今天，前后翻月，选择日期和回到今天。无时钟时可手动浏览 |
| ONLINE | Network · `network` | 查看 IP、无线状态，扫描、选网、连接并回读结果。依赖 /dev/wl0 和 /dev/net0。当前口令 8–63 字节，驱动命令不支持含空白的 SSID 或口令 |
| ONLINE | Browser · `browser` | Ctrl+L 或点地址框，打开本地 HTML 或 HTTP 网址。支持文字、链接、返回和主页。限 256 KiB，不执行脚本，不支持 HTTPS、重定向、分块及压缩响应。仅用于可信的非敏感内容 |
| ONLINE | Media · `media` | 输入本地绝对路径，播放、暂停和定位。支持 16 位单声道或双声道 PCM WAV，最大 32 MiB。带 FFmpeg 的版本另有 MP4 静音预览。空路径提供试听音 |

### 运行方式与兼容性

两组客户端分别安装为 `/apps/daily/daily` 和 `/apps/online/online`。启动参数决定应用身份，每个菜单入口独立运行，重复点击恢复已有窗口。可在已登录的 Wayland 桌面中用 `/apps/ewwayd/ewwayd launch editor` 等命令交给会话启动器。设置读写只对未锁屏且持有焦点的 Settings 窗口生效。编辑器沿用原有的桌面文本剪贴板，单次最多 2047 字节。

新版偏好文件 `~/.ewwayd-shell-v2` 存 16 个固定标志和主题位。首次使用可导入 P8 的 v1 格式，保留旧文件供 P8 回退。QEMU 的 Wayland 配置加入 virtio-net 与后台 netd，未启动 SSH 或 Telnet 服务。发布检查要求两个应用包均存在且可执行，并保留旧镜像校验兼容性。

## 协议范围

两套独立进程使用上游 libwayland-client 1.23.1 和扫描器生成的协议绑定。验证 wl_compositor v4 的 damage_buffer、缓冲缩放和旋转，wl_seat v4、wl_output v2、xdg_wm_base v1 和 wl_data_device_manager v3。保留旧版选择传输及弹出菜单抓取测试。

- 选择传输逐字节核对 UTF-8 和二进制数据，拖放传递 URI 列表，检查图标像素、COPY / MOVE 协商及完成信号。MOVE 的实际文件操作由应用决定。
- 检查无效序列号、过期 offer、未声明 MIME、锁屏取消和接收端断开。跟踪版回读所有对端退出后连接、关联描述符、映射及快照均为零。
- 每连接最多 8 个源、8 个未销毁的 offer，每源 8 种 MIME，名称最长 127 字节。依赖现有 memfd 和单描述符 SCM_RIGHTS 通道。尚未验证普通管道传输或完整 GTK、Qt 运行。此处是协议互操作测试，九个客户端不都提供文件拖入操作。

## 自动复测

准备 AArch64 工具链、virt 内核和 SDK、e2fsprogs 及 QEMU。完整构建需要已有 NSH 工具链和 projects 依赖。精简版可用 `NSH=no VIDEO=no` 构建，媒体保留 WAV。以下从仓库根执行，非 macOS 环境可去掉 --hvf。每个测试使用快照或临时磁盘。

```sh
set -e
P=porting.qemu
D=system/xwin/apps/ewwayd/tests
T=$(mktemp -d)
I=$P/system/root_aarch64_wayland.img
R=$P/system/build_aarch64_wayland
make -C "$P/system" wayland-sd ARCH=aarch64 NSH=yes
make -C "$P/system" wayland-verify ARCH=aarch64
python3 -B "$P/system/test_wayland_publish.py"
python3 -B "$D/test_p9_apps.py" --image "$I" --hvf --output "$T/normal"
python3 -B "$D/test_p9_apps.py" --root "$R" --hvf --output "$T/lifetime"
python3 -B "$D/test_p9_pins.py" --hvf --output "$T/pins"
python3 -B system/xwin/libs/ewwl/tests/test_daily.py --hvf --sound --soft --output "$T/daily"
python3 -B system/xwin/apps/online/test_online.py --hvf --output "$T/online"
python3 -B "$P/test_wayland_http.py" --hvf --output "$T/http"
sh "$D/build-upstream.sh" "$T/waytest"
python3 -B "$D/test_upstream.py" "$T/waytest" --native --grab --split --hvf --output "$T/v1"
python3 -B "$D/test_p9_data.py" "$T/waytest" --hvf --output "$T/v3"
```

上游依赖包及校验方法见 [协议测试说明](../system/xwin/apps/ewwayd/tests/README.md)。HTTP 测试使用受限虚拟网卡和本地固定响应程序，需要宿主允许创建 socketpair，不访问公开网站。若使用无 FFmpeg 版，给 test_online.py 加 --wav-only。

| 测试 | 结果 |
| --- | --- |
| 九个应用 | 原盘快照逐一启动关闭。独立诊断构建运行正常关闭、强制断线、重新打开共 27 项。每次检查连接、窗口、描述符、池、映射、缓冲和快照归零。发布版不含断线快捷键 |
| 日常流程 | 新建、保存、重开、光标位置，执行 echo ok 并比较输出像素，回收 shell，桌面明暗切换与恢复，虚拟声卡 100% → 90% → 100%，图片缩放、日历跨年 |
| 网络与媒体 | 无无线设备时显示不可用，HTTP 两页跳转，本地 HTML 返回，WAV 播放、暂停、定位和结束，MP4 两帧像素变化及播放控制 |
| 偏好与发布 | 导入 P8 深色主题，固定第 16 项 Media，重启虚拟机后从 Dock 打开，回读 v1 未变。完整和精简版镜像验证通过，从精简版回退后完整镜像逐字节一致 |
| Gaokun3 程序 | test_p4.py 配合 --p9 --daily-apps 在模拟环境逐个启动和关闭九项，未替代真机验收 |

## Gaokun3 验收步骤

单独部署时使用 `/home/misa/wlp9`，保留 P8 目录。完整部署包包含 ewwayd、wl_status、daily、online、wlnsh、palette、ewok-endor.png 和 LICENSE-FFMPEG。只重开 Wayland 即可，不改默认启动项。进入桌面后按下面流程触摸操作，无需从 SSH 启动应用。

1. 在 Files 主目录新建一个未使用的文件名，输入文字、保存，返回列表再打开，确认文字一致。
2. 在 Terminal 调出软键盘，执行 `echo ok`，确认有单独一行输出。关闭后重新打开。
3. 在 Settings 切换主题，点 Restore，确认顶栏和菜单恢复。没有设备服务时相应项应显示不可用。
4. 浏览图片、日历和本地 HTML，检查网络状态，播放本地样例。需要接入真实 Wi-Fi 时由设备使用者选网和输入口令。
5. 逐个关闭应用，检查无重复窗口、桌面仍能响应。记录真机与 QEMU 的差异。

## Gaokun3 本次实测

以 `8d271921a` 为基础，在 Gaokun3 的 P9 版本增加壁纸回退。优先加载 P9 目录的 ewok-endor.png，加载失败时读取 /home/misa/wlp8/ewok-endor.png。本机 P8 图片与部署原图校验一致，精简部署依赖该文件，请保留 P8 目录。

传输完整包时 wlnsh 多次停在 9,175,040 字节。设备 df 仅报告使用量，无法确定剩余空间。为减少占用，省去重复图片，并用 `aarch64-none-elf-strip --strip-all` 处理 wlnsh。精简后为 9,688,760 字节，前后用 objcopy -O binary 导出的内容逐字节一致。部署目录为 `dist/gaokun3-wayland-p9/device`，在上级目录用 `shasum -a 256 -c device.sha256` 复核。七个文件均与真机 MD5 回读一致。该组合通过 QEMU 原有七项应用回归和九个新增应用的启动关闭测试。

仅结束原 Wayland 会话，手动启动 `/home/misa/wlp9/ewwayd gk-native`。真机回读为单个 P9 合成器，2560×1600，顶栏和 Dock 有绘制。切换前后 /etc/init.rd 和 /etc/display.json 的 MD5 分别保持为 `38f814906c9791694cf12f6f19c1669f` 和 `06ee473cff442bff3e8905a6ee2d3870`。未将 P9 设置为开机默认桌面。

通过 SSH 向本次会话分别发送两次 Browser 和两次 Calendar 启动请求，四次均受理，回读 browser=1、calendar=1、duplicate=0。此项只验证进程单实例，不覆盖公网浏览、无线连接或媒体播放。
