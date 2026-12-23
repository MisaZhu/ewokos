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
