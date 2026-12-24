# Wayland P11 应用界面迁移和桌面面板

P11 把 12 个原生应用的界面迁移到 NSH TSX，新增独立的 Desktop 面板。选择 P11 后，原有菜单和 Dock 也会启动新版应用。已有的计数器、组件库、五子棋、活动监视器沿用原 NSH 入口，共 16 个应用。

## 使用和回退

在已配置 AArch64 工具链、NSH 和 ewebview SDK 的工作树根目录执行以下命令。若使用外部 SDK，在构建命令上指定 EWEBVIEW_DIR。

```sh
make -j8 -C porting.qemu/system wayland-sd ARCH=aarch64 NSH=yes P11=yes
make -C porting.qemu/system wayland-verify ARCH=aarch64
```

- 发布器将精确内容为 `1\n` 的 `/etc/wayland-p11`、入口和共享模块一起纳入校验。P11 要求 NSH=yes。省略 P11 或传入 P11=no 可以重新发布原生应用组合。
- 在无文本输入焦点时点击顶栏右侧 Desktop，或从 Applications 的 ONLINE 页第四项打开。应用网格按可用空间分页。下方 Dock 记录本次面板使用的最近应用。Controls 可切换主题、查看与调整可用设备、进入显示待机。
- 面板是普通 Wayland 窗口。原生顶栏、底部 Dock、控制中心、窗口管理、输入法和锁屏仍由 ewwayd 提供。关闭面板不会终止桌面。面板最近列表与原生固定列表分别维护。
- 启动器按应用检查资源。缺文件时仅受影响的入口使用已安装的原生版本。启动失败时有原生备份的入口在下次点击时回退。Desktop 自身无独立原生副本，原生菜单可继续使用。

## 实现分工

[启动器](../system/xwin/apps/ewwayd/shell.c) 维护固定 ID、单实例和启动状态，命令为 `wlnsh --p11 <key>`。每个应用进程独立运行 QuickJS。面板通过固定编号请求启动，设置接口检查焦点、应用身份、锁屏状态和参数范围。

[公共组件](../system/xwin/apps/nsh/res/p11/ui.tsx) 提供页面、行、卡片、按钮、输入框和标签，统一字号、间距、明暗色及颜色过渡。使用逻辑像素，缩放和输入坐标由合成器处理。应用启动时读取语言环境，NSH_LANG 优先于 LANG，zh 前缀选择中文。英文默认。系统返回的消息和部分原生标题可能仍为英文。切换主题后，其他应用在重新获得焦点时读取偏好。

| 模块 | NSH 负责 | 原生实现与范围 |
|---|---|---|
| desktop | 应用网格、最近 Dock、控制中心 | 会话管理、显示待机、设备服务 |
| notes、calc、calendar | 多行编辑、按键与表达式求值、月历和日期选择 | 剪贴板、系统日期 |
| files、images、editor | 目录、文件与目录创建、缩放、编辑、另存和未保存提示 | 文件访问、冲突检查、图片解码与绘制，UTF-8 文档上限 65535 字节 |
| terminal、settings | 命令行、回看输出、恢复设置 | Shell 子进程、等宽字体、桌面设置。终端使用单行命令输入 |
| palette、network | 选色复制、扫描和连接界面 | 剪贴板、网络服务 |
| browser、media | 地址、历史、翻页、播放器及进度 | 复用本地 HTML 和 HTTP 文本阅读器、FFmpeg 视频及 PCM WAV 播放。浏览器未扩展为完整网页引擎 |

入口源码见 [res/p11](../system/xwin/apps/nsh/res/p11)。[日常服务](../system/xwin/apps/nsh/p11_daily.c)、[在线服务](../system/xwin/apps/nsh/p11_online.c) 和 [面板接口](../system/xwin/apps/nsh/p11_desktop.c) 按应用注册。共享模块与入口一起预编译，编译器摘要改为分块校验，避免一次性读入整个编译器。保留源代码失配时的运行时编译路径。日志分别记录模块命中、首帧耗时、JS 堆、画布大小和局部提交。JS 堆与画布不能代表进程总内存。

## Gaokun3 增量包

本地构建的 device 目录包含 ewwayd、wlnsh、wl_status 和 res/p11。部署路径约定为 `/home/misa/wlp11/`，由该路径下的 `ewwayd gk-native` 选择试用模式。复用已有的 /apps/nsh/res 公共资源、字体版目录 wlf 和历史原生应用。部署前需检查磁盘空间、公共资源和校验清单。切回原字体版会话即可回退。包内没有内核、启动项或自启脚本。本阶段未部署到真机。

## 验收与复现

在 AArch64 QEMU virt、HVF、2560×1440 下执行。下面各脚本保留截图或串口记录。日常应用和回退测试在临时根目录中写入样本，发布盘保持不变。

```sh
python3 -B porting.qemu/system/test_wayland_publish.py
python3 -B porting.qemu/test_wayland_p11.py --hvf --output /tmp/p11-apps
python3 -B porting.qemu/test_wayland_p11_daily.py --hvf --output /tmp/p11-daily
python3 -B porting.qemu/test_wayland_p11_panel.py --hvf --output /tmp/p11-panel
python3 -B porting.qemu/test_wayland_p11_fallback.py --hvf --output /tmp/p11-fallback
```

| 验收项 | 结果 |
|---|---|
| 启动、缓存、画面和退出 | 13 个入口通过。最终镜像分三组运行，29 次模块命中，0 次未命中，0 次提交重试 |
| 面板 | 明暗主题双向像素检查、网格启动便笺、最近 Dock 重复激活、单实例和退出通过 |
| 日常应用 | 便笺输入、计算器按键、终端 echo、文件写入再打开、图片缩放与残影、主题恢复、日历翻月通过。独立编辑器验证启动和关闭，保存通过共享编辑界面测试 |
| 在线与媒体 | 调色板复制、无网卡时重新扫描、内置指南跳转和返回、MP4 播放与 PCM 切换通过。视频按解码尺寸等比显示 |
| 回退 | 未启用时使用原生便笺与计算器。临时删除便笺入口后仅便笺回退，另 12 个入口仍注册，计算器走 NSH |
| 兼容性 | 4 项发布测试、11 个 NSH 脚本、NSH=no 构建校验、关闭 P11 的 P10 两轮待机和唤醒回归通过 |

最终镜像的应用内首帧计时范围为 37–69 ms，中位数 41 ms。首帧 JS 堆记录约 1.48–1.93 MiB。每个入口各取一次，不包括完整的启动器派发和进程加载。设置页将首次查询限制为只调度一次后，同一约 5.75 秒测试流程中的画面提交从 67 次降至 16 次。

未覆盖真机触摸、真实无线网络连接、扬声器出声、全套中文与缩放组合或长期稳定性。亮度和音量继续依赖现有设备服务。

### 同一计数器启动对照

用 `system/xwin/apps/ewwayd/tests/test_p5_image.py --cycles 10 --repeat 1 --hvf` 分别测量旧字体版和 P11 发布镜像，从 F4 到计数器就绪。每版 1 次首次启动、9 次后续启动。首次启动分别为 91.68 和 89.86 ms，后续启动中位数分别为 97.26 和 93.24 ms。样本量较小，仅用于检查明显回归，无法推断真机提速幅度。
