# Wayland 中文正文

随 Wayland 镜像安装的 cn.ttf 由 [Google Fonts Noto Sans SC](https://github.com/google/fonts/tree/main/ofl/notosanssc) 的可变字体生成，使用完整字形和默认简体中文映射，固定为 400。原始字体版权及 SIL OFL 1.1 许可见 [OFL.txt](../../system/xwin/wayland-fonts/OFL.txt)。保留名称为 Source。不要单独销售字体。

从仓库根目录复现。脚本会核对原始 SHA-256、字重和输出 SHA-256。上游变更时先审查新版本和许可证。

```sh
set -e
t=$(mktemp -d)
python3 -m venv "$t/venv"
"$t/venv/bin/pip" install fonttools==4.69.1
curl -fsSL 'https://raw.githubusercontent.com/google/fonts/main/ofl/notosanssc/NotoSansSC%5Bwght%5D.ttf' -o "$t/vf.ttf"
"$t/venv/bin/python" tools/wayland-fonts/instantiate.py "$t/vf.ttf" "$t"
cmp "$t/cn.ttf" system/xwin/wayland-fonts/cn.ttf
```

Wayland 镜像使用 /usr/system/fonts/wl-cn.ttf。在 Gaokun3 只更新用户会话时，可将 cn.ttf 和 OFL.txt 一起放入 /home/misa/wlf。fontd 用独立别名 wl-cn-400-26305be8 注册，已有别名优先使用。字体文件丢失或服务无法加载时回退 system-cn。标题沿用 system-cn。fontd 在会话重开后仍可能持有注册记录，更新字形文件时需同时更换版本化别名。不要更改全局 fonts.json。

## P10 桌面字体与真机验收

独立桌面使用 Roboto Regular 正文、Roboto Medium 标题和按钮。中文正文使用 Noto Sans SC Regular，中文标题使用原 system-cn SemiBold。终端使用 Menlo，缺失时回退 Hack 和系统字体。便笺、桌面标题和日常应用按字形度量对齐基线，文本编辑器按实际宽度换行并定位光标。NSH 现有接口没有字重参数，采用 18 像素及以上为标题的约定，含中文的字符串整段使用同一中文字体测量和绘制。

- AArch64 QEMU 通过完整镜像校验、150% 缩放下的便笺混排、软键盘、拼音、选择和粘贴测试。test_daily.py --soft --sound 验证文件重开、比例字体光标、终端和其他日常流程。test_p4.py --font-trial 使用 8gen3 部署程序完成七应用和 --daily-apps 九应用两组回归。
- Gaokun3 使用 /home/misa/wlf 下的 ewwayd、daily、online、wlnsh、wl_status、cn.ttf、OFL.txt 和 LICENSE-FFMPEG。仍用 P9 的 palette 和 P8 壁纸。仅重开 Wayland，保留 /etc/init.rd、/etc/display.json、/usr/system/fonts.json，三项切换前后回读一致。未改系统级 system 和 system-cn 的指向。
- 首次加载约 10 MiB 字体时 SSH 和会话查询曾明显延迟，随后恢复。/bin/devcmd /dev/font list 确认注册 wl-cn-400-26305be8。最终只运行一个 2560×1600 独立合成器，便笺和终端均已启动。状态工具将字体试用路径识别为 P10。
- 现场触摸验收通过。便笺输入「WiFi 中文 123」后，中英文对齐，光标正常跟随。切到 Terminal 后确认等宽显示。
