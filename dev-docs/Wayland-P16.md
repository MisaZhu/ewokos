# P16　全局主题与视觉规范

## 目标

将 [P15 常驻 Shell](Wayland-P15.md)、原生桌面和应用的外观选择统一到当前桌面会话。切换时保留窗口、焦点、输入内容和工作区。沿用 [P12](Wayland-P12.md) 的字号与缩放规则，避免在输入过程中改变窗口尺寸。

| 主题 | 命令名称 | 用途 |
|---|---|---|
| Ewok Default | `default` | 保留熟悉的浅色界面 |
| Endor | `endor` | 与 Endor 壁纸搭配 |
| 深色 | `dark` | 深色背景和浅色文字 |
| 高对比度 | `contrast` | 强调文字、焦点、选区和光标 |

## 操作

以下命令在已登录的 EwokOS Wayland 会话中运行。预览只影响当前会话。取消预览恢复已应用的外观。应用主题会保存选择。

```sh
ewctl theme
ewctl theme preview endor
ewctl theme cancel
ewctl theme apply dark
ewctl theme reload
```

## 构建和验收

沿用 AArch64 QEMU 工具链、NSH 和 ewebview SDK。使用外置 SDK 时给构建命令追加 `EWEBVIEW_DIR`。

```sh
make -j8 -C porting.qemu/system wayland-sd ARCH=aarch64 NSH=yes P12=yes P15=yes
make -C porting.qemu/system wayland-verify ARCH=aarch64
```

## 设计与接口

- 合成器管理已保存的选择和会话预览。应用通过原有 `ew_text_v1` 连接发送 `DESK_THEME_WATCH`，获取完整的 `ew_theme_t`，不占 P13 的桌面观察者名额。未订阅的旧客户端不会收到额外事件。
- `DESK_THEME_INFO` 查询当前主题。`DESK_THEME_PREVIEW`、`DESK_THEME_APPLY` 接受预定义编号。`DESK_THEME_CANCEL` 和 `DESK_THEME_RELOAD` 不接受自定义路径。锁屏及显示待机时禁止主题操作。
- 常驻 Shell 的快照包含同一组字段。应用根据语义使用文字、背景、选区和光标颜色。应用图标可加主题底板，图标位置及触摸范围不变。

## 用户覆盖

系统可在 `/usr/share/ewdesktop/defaults/theme.json` 提供默认值。当前用户在 `~/.config/ewdesktop/theme.json` 放置平面 JSON 对象，保存后运行 `ewctl theme reload`。示例使用 Endor 和自定义强调色。

```json
{
  "theme": "endor",
  "accent": "#226644",
  "gap": 10,
  "radius": 12,
  "icons": 1,
  "wallpaper": 0
}
```

| 字段 | 可用值 |
|---|---|
| `theme` | `default`、`endor`、`dark`、`contrast` |
| `bg`、`surface`、`ink`、`muted`、`accent`、`on_accent`、`focus`、`border` | `#RRGGBB` |
| `terminal_bg`、`terminal_fg`、`cursor`、`selection`、`editor_bg`、`editor_fg` | `#RRGGBB` |
| `gap`、`radius`、`shadow` | 间距 4–16，圆角 0–18，阴影透明度 0–255 |
| `icons`、`font` | 0 使用常规样式，1 分别启用强调底板和加重字形 |
| `wallpaper` | 0 优先使用 Endor 壁纸，1 使用 Dawn，2 使用纯色背景 |

文件上限为 1024 字节。重复键、未知字段、越界数值及未通过对比度检查的组合会被拒绝。切换时用户覆盖仍然有效，因此某组覆盖可能只适合浅色或深色主题。可以移除相应字段并重载。

保存前先回读验证已提交主题的备份。由于 EwokOS 的文件重命名采用复制后删除的方式，保存时先写入并校验 `theme.next.json`，再写入并回读 `theme.json`，最后更新 `theme.last.json`。这套机制提供损坏恢复，不保证断电时的原子替换。运行中重载失败会保留当前外观。启动时首先读取有效的用户配置，失败则尝试备份，再使用系统默认值或安全预设。

## 复测步骤

```sh
cc -std=c11 -Wall -Wextra -Werror system/xwin/apps/ewwayd/tests/p16-theme.c -o /tmp/p16-theme
/tmp/p16-theme
node system/xwin/apps/nsh/tests/p16-theme.js
node system/xwin/apps/nsh/tests/p15-resident.js
python3 -B porting.qemu/test_wayland_p16.py --hvf --output /tmp/p16-live
python3 -B porting.qemu/test_wayland_p16_settings.py --hvf --output /tmp/p16-settings
python3 -B porting.qemu/test_wayland_p16_fallback.py --hvf --output /tmp/p16-fallback
python3 -B porting.qemu/test_wayland_p15_recovery.py --hvf --output /tmp/p16-recovery
```

在设置应用点“主题”，点选主题可实时预览。点“取消”或在预览时点“返回”可恢复先前外观，点“应用”保存。手工修改用户文件后点“重载”。预览是会话状态，关闭设置窗口后可通过 `ewctl theme cancel` 恢复。

四窗口测试在临时镜像中移除 NSH 便笺入口以触发原生后备，使用测试会话进程同步截图。常规镜像继续默认启动 NSH 便笺。测试通过切换工作区同步各阶段，切回后重新全选编辑器文字，分别检查光标与选区。设置页测试则在正常会话中操作真实按钮。

## 2026-12-24 验收记录

AArch64 QEMU / HVF 集成镜像 `release-6v4exnp2` 通过发布校验。本轮未连接或部署到真机。

| 验收项 | 观察结果 |
|---|---|
| 四窗口换肤 | 原生便笺、NSH 文件管理器、终端和编辑器同时平铺，四套主题的应用背景、顶栏、焦点和选区符合预期，窗口均未重建。预览并取消后，编辑器草稿区像素与原始状态一致 |
| 设置与恢复 | 设置页点选预览、取消、应用、重载均通过。损坏 JSON 可进入桌面，运行中拒绝错误重载。重启后保留 Endor 与自定义强调色。切回原生 Shell 后继续使用当前配色 |
| 原生后备 | 200% 下便笺 1120×800、计算器 640×856。复制粘贴改变正文，按键计算 1+2 与直接输入 3 的结果区像素一致 |
| 文字与对比度 | 主机测试验证 NSH 便笺、终端、编辑器的中英文输入、光标、选中文字和输入焦点。QEMU 截图另检查中文界面与编辑器选区 |
| 回归 | P12 标题栏与触摸回放、P14 工作区、P15 启动器、三档缩放及窄屏、Shell 崩溃恢复和锁屏待机隔离通过。主机端常驻 Shell 检查 455 个状态快照 |

主题字段用于桌面、内置应用以及订阅主题的客户端。自定义绘制的内容和未订阅的外部应用可保留自己的颜色。字体和图标选项使用现有资源，不加载任意路径。
