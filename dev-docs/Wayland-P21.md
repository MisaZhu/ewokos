# P21　Ewok Desktop 2.0 设计系统

## 体验

在 P17 完整镜像中打开「设置」。第一行的「界面组件」展示控件、列表和搜索三页，支持切换、滑块、图标、菜单、输入框和确认对话框。第二个入口「主题」支持预览、取消、应用和重载。按 Tab 或 Shift + Tab 移动按钮焦点，Enter 或空格执行。鼠标悬停图标按钮可查看提示。

P17 新会话没有 EW1/EW2 明暗偏好或主题配置时采用深色 Ewok Endor。已有用户继续使用自己的配置。安全模式保留原生后备。预览期间保留编辑焦点和草稿，点「应用」后才保存。

| 主题 | ewctl 名称 | 界面底色 | 强调色 |
|---|---|---|---|
| Ewok Endor | forest | #171E1A | #9CCFA6 |
| Tokyo Night | tokyo | #1A1B26 | #7AA2F7 |
| Catppuccin Mocha | mocha | #1E1E2E | #CBA6F7 |
| Gruvbox | gruvbox | #282828 | #FABD2F |
| Nord | nord | #2E3440 | #88C0D0 |
| Light | default | #F6F8FC | #2462BE |
| 高对比度 | contrast | #000000 | #FFFF00 |
| 旧版 Endor | endor | #FAF6E9 | #136246 |
| 旧版深色 | dark | #192B40 | #87BDFF |

这些是桌面调色方案，不涉及第三方可执行文件。历史编号 0～3 和 P16 线协议保持不变。

## 导入颜色

将用户自己的颜色表放在 `~/.config/ewdesktop/colors.toml`。只支持扁平、双引号、六位十六进制颜色及单行注释，文件上限 1024 字节。最小示例如下。

```toml
background = "#101010"
foreground = "#f0f0f0"
accent = "#d7eabc"
cursor = "#88ffff"
selection_background = "#686868"
selection_foreground = "#ffffff"
```

前三项必填，其他项可选。可保留 `color0` 到 `color15`，本阶段只验证它们。额外字段、重复、区块、非本人的文件、非法值和对比度不足均拒绝。选区前景参与校验，P16 线协议下客户区独立选择对比度较高的黑色或白色，按钮前景从强调色计算。只接收颜色数据，不读取主题目录中的脚本、字体路径或应用命令。

```sh
ewctl theme preview custom
ewctl theme cancel
ewctl theme apply custom
ewctl theme apply forest
```

应用时再次读取并校验，结果写入原有的主题 JSON 和备份。删除源 TOML 不影响下次登录。切回内置主题会移除此次导入的颜色。

## 应用界面

`@ewok/ui` 指向系统资源 `/apps/nsh/res/p11/ui.tsx`。旧 P11 入口的 `./ui` 指向同一模块缓存。普通应用可导入同一个包，模块加载器只放行固定系统路径。不要将响应式的 `colors()` 结果缓存到模块顶层。

```tsx
import { signal } from "nsh";
import { Page, Switch, Button, tr } from "@ewok/ui";

export function Preferences() {
  const enabled = signal(true);
  return <Page title={tr("Notifications", "通知")}>
    <Switch label={tr("Enabled", "启用")} checked={enabled()} onChange={enabled.set}/>
    <Button label={tr("Restore", "恢复默认")} onPress={()=>enabled.set(true)}/>
  </Page>;
}
```

| 分组 | 可用组件 |
|---|---|
| 文本和布局 | Page、Label、Row、Card、Toolbar、Sidebar、WindowHeader、StatusBar |
| 操作 | Button、Icon、IconButton、Switch、Checkbox、Radio、Slider |
| 编辑 | Field、Input、SearchField、TextArea |
| 选择与导航 | Tabs、ListItem、Menu、ContextMenu、Dropdown、Select、CommandPalette |
| 反馈 | Dialog、Toast、Tooltip、Popover、EmptyState、Progress、Avatar |

Page 的 title 提供可访问性标签，默认不再重复绘制窗口标题。仅子页面需要明确页头时传 heading。按钮使用 onPress，选择类和表单类组件的 onChange 直接收到新值。弹窗由调用端持有 open 状态。菜单项包含 value、label 和可选 icon。通用命令面板会过滤传入的项目，不查询系统文件或执行命令。

### 文字、图标和布局

- 字体沿用 P12 的中英文与终端等宽字体链，逻辑字号由现有缩放器统一转换。触控开启时正文 16 dp、辅助 14 dp、标题 24 dp、控件 44 dp，紧凑时分别为 15、13、22、34 dp。应用仍由 P12 触控偏好决定密度，桌面模式由 Shell 管理。
- 使用 4 dp 间距单位、8 dp 常规间距。跟随主题圆角，高对比度可使用直角。窗口状态、活动边框、工作区由 P23 管理。
- 24 单位线性图标使用 Canvas、Path2D 和 NSH 原有矢量绘制缓存，不依赖图标字体。IconButton 必须提供 label。图标名见 ui.tsx 的 paths。
- `bg-ew-surface`、`text-ew-ink`、`text-ew-muted`、`border-ew-focus` 等语义类在查样式缓存之前替换成调色板值，保留 hover、active、focus、disabled 等原生变体。可用语义值包含 bg、surface、ink、muted、accent、on-accent、focus、border、selection、cursor、editor-bg、editor-fg、terminal-bg、terminal-fg。TSX 内联 style 仍有更高优先级。

## 回归入口

```sh
cd system/xwin/apps/ewwayd
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined tests/p21-theme.c -o /tmp/p21-theme
/tmp/p21-theme
cd ../nsh
node tests/p21-design.js
node tests/p14-resize.js
node tests/p16-theme.js
node tests/widget-style.js
cd ../../../..
python3 porting.qemu/test_wayland_p21.py --hvf --output /tmp/ew-p21-qa
```

主机校验导入边界、颜色对比、持久化、组件状态、选区和语义类。QEMU 专测从发布根目录制作一次性磁盘，读取实际应用窗口坐标，点击调色板并比对客户区颜色及组件页截图。仅在 QEMU 运行，不连接真机。
