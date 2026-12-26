# Widget++ Tailwind CSS 与 EWUI 风格构建器

Widget++ 在 C++ 控件内部解析 Tailwind 风格的工具类。原生应用只需要链接
`libwidget++`，不需要 QuickJS、HTML 或外部样式表。未设置 `class` 的控件继续
使用原有绘制路径。

特点：

- **EWUI 风格的声明式链式 API**（`Widget/Ewui.h`）：`div()`、`label()`、
  `button()`、`input()` 以及 `.flex().flex_col().gap_4().bg("slate-900")`；
  `.hover([](Tw& s) { s.bg("blue-600"); })` 接受样式闭包，和 EWUI 的
  `.hover(|style| ...)` 一致。
- **Tailwind 工具类**：尺寸、间距、flex、grid、颜色（含完整调色板和
  `rgb()`/`rgba()`）、圆角、边框、阴影、渐变、透明度、字号/对齐/粗细。
- **状态与响应式变体**：`hover:`、`active:`、`focus:`、`disabled:`、`dark:`、
  `checked:`、`sm/md/lg/xl/2xl:`，可在闭包中嵌套组合。
- **直接集成到 Widget++ 控件**：`Container`（flex/grid 布局）、`Blank`、
  `RootWidget`、`Label`、`Button`、`LabelButton`、`EditLine`、`SwitchButton`。
- **主题**：`RootWidget::setStyleTheme(true)` 切换深色，并支持 semantic 颜色
  （`surface`、`primary`、`secondary`、`accent`、`on-accent`、`line` 等）和
  自定义 `StyleTheme` 调色板。

## 使用方式

```cpp
#include <Widget/Ewui.h>
using namespace Ewok;

Element view = root().flex().flex_col().size_full().p_8().gap_4()
    .bg("slate-100").dark([](Tw& s) { s.bg("slate-900"); });
RootWidget* rw = static_cast<RootWidget*>(view.widget());

Element counter = label("0").text_6xl().font_bold().text_color("indigo-600");
Label* value = counter.widgetAs<Label>();

Element plus = button("+").px_6().py_2().rounded_xl()
    .bg("indigo-500").text_color("white").font_semibold()
    .hover([](Tw& s) { s.bg("indigo-400"); })
    .active([](Tw& s) { s.bg("indigo-600"); })
    .on_click([value]() { value->setLabel("1"); });

view.child(plus);
win.setRoot(static_cast<RootWidget*>(view.release()));
```

`Element` 负责构建阶段的控件所有权；`child()` 将控件移交给容器，
`release()` 将根节点交给 `WidgetWin`/`RootWidget`。元素对象可作为轻量句柄
复制，同一底层控件被容器接管后不会重复释放。

等价于传统方式的 `setClass()`：

```cpp
root->setClass("flex-col gap-4 p-8 bg-slate-100 dark:bg-slate-900");
button->setClass("px-6 py-2 rounded-xl bg-indigo-500 hover:bg-indigo-400");
```

## 示例 Demo

完整示例位于 [`system/xwin/apps/tailwindDemo`](../../apps/tailwindDemo)：
一个带计数器、调色板、渐变、阴影、禁用/悬停按钮和深浅主题切换的窗口。
窗口打开后会在 Applications（xapps）中以 **tailwindDemo** 图标出现，也可以在
xterm 中运行：

```sh
/apps/tailwindDemo/tailwindDemo
```

构建：

```sh
make -C system/xwin/libs/widget++ ARCH=aarch64 HW=virt
make -C system/xwin/apps/tailwindDemo ARCH=aarch64 HW=virt
```

或在 QEMU 中重建 X 根文件系统：

```sh
make -C porting.qemu/system ARCH=aarch64 x
```

## 支持的样式范围

`Style::resolve()`（`Widget/Style.cc`）解析常见的 Tailwind 类名：

| 类别 | 示例 |
| --- | --- |
| 尺寸与间距 | `p-4 px-2.5 pt-[7px] m-1 gap-2 w-full h-[31px] min-w-12 max-h-64 size-5` |
| 排列 | `flex-row flex-col flex-1 flex-wrap items-center justify-between grid grid-cols-2` |
| 颜色 | `bg-slate-900 text-white border-slate-700 bg-[#505050ff] bg-black/50` |
| 绘制 | `rounded-2xl border border-2 shadow-lg shadow-black/20 opacity-40` |
| 排版 | `text-xs … text-6xl text-left/center/right font-normal/medium/semibold/bold` |
| 渐变与变换 | `bg-gradient-to-r from-indigo-500 via-violet-500 to-sky-500` |
| 变体 | `hover:bg-blue-600 active:bg-blue-700 focus:border-2 disabled:opacity-40 dark:bg-slate-800 md:flex-row` |

样式在控件绘制和布局时按当前状态（指针悬停、按下、焦点、禁用、深色、
视口宽度）解析，因此无需重建控件树即可切换主题或响应状态。

## 测试

主机端样式解析器测试：

```sh
make -C system/xwin/libs/widget++ ARCH=aarch64 HW=virt test-style
```

输出 `WIDGET_STYLE_OK` 表示解析器检查通过。完整界面行为可通过构建
`tailwindDemo` 并在 QEMU 的 X 桌面中交互验证。

## 对齐 NSH 元素参考的控件

参考 <https://nsh.dev/zh-CN/elements/> 后新增或完善了以下原生控件（头文件位于
`include/Widget/`）：

| 控件 | 说明 | 主要 API |
| --- | --- | --- |
| `Checkbox` | 勾选 / 未勾选 / 半选，支持禁用和标签 | `setChecked()`、`setIndeterminate()`、`setOnChange()` |
| `Radio`、`RadioGroup` | 单选按钮与单分组，支持方向键切换 | `setChecked()`、`RadioGroup::setSelected()`、`setAxis()` |
| `Toggle`、`ToggleGroup` | 开 / 关可按压按钮，支持互斥组 | `setPressed()`、`setExclusive()`、`setOnChange()` |
| `Progress` | 0–100 线性进度条或不确定状态 | `setValue()`、`setIndeterminate()`、`setIndicatorClass()` |
| `Collapsible` | 可展开内容区（header 子控件 + content） | `setOpen()`、`setContent()`、`setOnChange()` |
| `Accordion`、`AccordionItem` | 单项 / 多项手风琴分区 | `setMultiple()`、`setExpanded()`、`setTitle()` |
| `Tabs`、`Tab` | 标签列表，支持选中状态和方向键切换 | `Tabs::setSelected()`、`Tab::setOnPress()` |
| `Avatar`、`AvatarGroup` | 图片 / 首字母头像及带数量限制的头像组 | `setSrc()`、`setName()`、`setLimit()`、`setOverflowText()` |
| `Link` | 可点击文字链接，支持 `href` / `onOpen` | `setHref()`、`setOnOpen()`、`setOnPress()` |
| `Canvas` | 自定义绘制回调画布 | `setPainter()` |
| `NumberInput` | 加减按钮 + 文本输入的数字框 | `setValue()`、`setRange()`、`setOnChange()` |
| `OtpInput` | 固定位数验证码输入框 | `setCount()`、`setValue()`、`setOnChange()` |
| `Pagination` | 上一页 / 页码 / 下一页 | `setPages()`、`setPage()`、`setOnChange()` |
| `Toolbar`、`ToolbarGroup`、`ToolbarSeparator` | 工具栏容器、分组和分隔线 | 容器/分隔控件 |
| `TitleBar` | 应用自绘标题栏（标题 + 副标题） | `setTitle()`、`setSubtitle()` |
| `Toast`、`ToastStack` | 可关闭 / 定时消失的提示栈 | `ToastStack::push()`、`Toast::dismiss()` |

已有控件同步完善：

- `EditLine`：增加 `placeholder`、`readonly`、`masked`、`maxLength`、
  `onChange`、`onSubmit`，点击时获取焦点；`styleType()` 对应参考的 `Input`。
- `Button` / `LabelButton`：增加 `selected`、`busy`、`expanded`、`hasPopup`
  状态及 `selected:` / `aria-expanded:` 样式解析。
- 样式状态扩展：`indeterminate:`、`selected:`、`expanded:` / `aria-expanded:`、
  `pressed:` / `aria-pressed:`、`focus-visible:`、`focus-within:`。
- `Widget` 增加 `computedState()`、`resolveStyle()`、`setVisible()` 与
  `setOnClick()`，新的状态样式按参考的 `AccessibilityState` 语义解析。

EWUI 风格工厂也已补齐：`checkbox()`、`radio()`、`radioGroup()`、`toggle()`、
`toggleGroup()`、`progress()`、`collapsible()`、`accordion()`、
`accordionItem()`、`tabs()`、`tab()`、`avatar()`、`link()`、`numberInput()`、
`otpInput()`、`pagination()`、`toolbar()`、`toolbarGroup()`、
`toolbarSeparator()`、`titleBar()`、`toast()`、`toastStack()`、`canvas()`。

控件总览示例位于 [`system/xwin/apps/widgetGallery`](../../apps/widgetGallery)。

带有控件列表、实时预览、C++ 代码、中文开发教程以及多控件组合工作台案例的
完整示例与教程见 [`system/xwin/apps/widgetLab`](../../apps/widgetLab/README.md)
（其中 `Markdown` 页展示 Markdown 控件并附使用说明）。

裁剪扩展：`Container::setClipChildren(bool)` 会在重绘时把子控件绘制裁剪到容器自身矩形，
`Widget` 内部通过 `paintClip`/`hasPaintClip` 沿容器树传递该裁剪；可用来实现滚动视口
（`ScrollView` 已提升为通用控件，见 `include/Widget/ScrollView.h`）。

## Markdown 控件

`Markdown`（`include/Widget/Markdown.h`，实现于 `src/Widget/Markdown.cc`）是原生
C++ Markdown 渲染控件，基于 FreeType / graph 与 Tailwind 样式；数学公式由自研
TeX 排版模块 `MarkdownMath`（`src/Widget/MarkdownMath.*`）完成，SVG 由
`libsvg`（plutosvg/plutovg）渲染。

支持的语法：

| 类别 | 支持内容 |
| --- | --- |
| 块级 | ATX / setext 标题、段落、引用、有序 / 无序 / 任务（复选框）/ 嵌套列表、围栏与缩进代码块（语言标签）、GFM 表格（表头、对齐、斑马纹）、分隔线 |
| 行内 | `**粗体**`、`*斜体*`、`***粗斜体***`、`~~删除线~~`、`` `行内代码` ``、链接、图片、自动链接、`<br>`、反斜杠转义 |
| 数学 | 行内 `$...$` / `\(...\)`，块级 `$$...$$` / `\[...\]` / ```` ```math ````；分数、根号、上下标、撇号、`\sum`/`\prod`/`\int`/`\lim` 上下限、`\left...\right` 自动缩放括号、矩阵（matrix/pmatrix/bmatrix/Bmatrix/vmatrix）、`\vec`/`\bar`/`\hat`/`\tilde`/`\dot` 等重音、希腊字母与常用运算符 |
| 图片与 SVG | `![alt](path)` 自动加载 PNG/JPEG/GIF/SVG；```` ```svg ```` 围栏块与 `<svg>...</svg>` 原始块直接渲染 SVG 流程图 |
| 滚动 | 鼠标滚轮、拖拽页面、内置滚动条、聚焦后方向键 / 空格 / Home / End |

用法：

```cpp
#include <Widget/Ewui.h>
#include <Widget/Markdown.h>
using namespace Ewok;

Element mdEl = markdown(doc).flex_1().w_full().bg("white").rounded_2xl().p_6();
Markdown* md = mdEl.widgetAs<Markdown>();
md->setBasePath(resDir);        // 相对图片 / SVG 路径的基准目录
md->setFontSize(15);           // 正文字号（默认 15）
md->setTextColor(0xff1e293b);  // 可选；否则取样式 color 或直接用 slate-800
md->setMarkdown(newDoc);       // 重新解析、布局并回到顶部
```

- 正文使用 `system-cn`（覆盖 Latin、中文、希腊字母与常用数学符号），代码使用
  `Hack-Regular`；粗体、斜体通过 libfont 新增的
  `graph_draw_unicode_font_ex()`（1px 重绘 + 斜切字形位图）合成，不需要额外字体文件；
- 背景、圆角、内边距与文字颜色可由 `setClass()`/EWUI 的 Tailwind 工具类控制
  （`bg-white p-6 rounded-2xl` 等）；
- 图片路径解析顺序：绝对路径 → `setBasePath()` 目录 → 当前目录 → 应用 `res/`；
- 完整示例见 [`system/xwin/apps/markdownDemo`](../../apps/markdownDemo/README.md)。


## EWUI Kit 组件

参考 <https://gpui-kit.com/zh-CN/component/> 的组件目录，把原页面中的所有组件都
对应实现为 Tailwind CSS 风格的 Widget++ 控件。新增组件声明在 `include/Widget/Kit.h`，
实现分布在：

| 文件 | 内容 |
| --- | --- |
| `src/Widget/KitInternal.h` | 公共配色常量、`system-cn` 字体绘制、圆角填充 / 描边、开关轨道等绘制辅助 |
| `src/Widget/KitChoice.h` | `ChoicePopup` / `ChoiceCatcher` / `ChoiceController` 通用的下拉浮层基础设施 |
| `src/Widget/KitBasic.cc` | `kitDrawIcon()` 矢量图标库及基础显示组件 |
| `src/Widget/KitForm.cc` | 表单类组件 |
| `src/Widget/KitLayout.cc` | 布局与高级组件 |

### 组件总览（EWUI Kit → Widget++）

| EWUI Kit 组件 | Widget++ 实现 | 说明 |
| --- | --- | --- |
| Accordion | `Accordion` / `AccordionItem` | 已有控件 |
| AlertDialog | `AlertDialogBox` | 新增，可带图标变体（info / success / warning / error） |
| Alert | `Alert` | 新增，`KitAlertVariant` 四种语义 + 可关闭 |
| Attachment | `Attachment` | 新增，文件名 + 大小 + 可移除 |
| Avatar | `Avatar` / `AvatarGroup` | 已有控件 |
| Badge | `Badge` | 新增，可带状态圆点 |
| Bubble | `Bubble` | 新增，左右对齐聊天气泡 |
| Button | `Button` / `LabelButton` | 已有控件（EWUI `button()`） |
| Calendar | `Calendar` | 新增，月份切换、日期选择 |
| Carousel | `Carousel` | 新增，翻页箭头 / 圆点指示 / `onChange` |
| Chart | `Chart` | 新增，柱状图 / 折线图（`setMode(0/1)`） |
| Checkbox | `Checkbox` | 已有控件 |
| Clipboard | `Clipboard` | 新增，复制按钮 + 已复制状态 |
| Collapsible | `Collapsible` | 已有控件 |
| ColorPicker | `ColorPicker` | 新增，12 色调色板 |
| Combobox | `Combobox` | 新增，可输入过滤的下拉选择（浮层） |
| Command | `CommandPalette` | 新增，搜索过滤 + 高亮 + 回调 |
| DataTable | `DataTable` | 新增，`Table` 的可排序子类 |
| DatePicker | `DatePicker` | 新增，日期显示 + 点击弹出 `Calendar` 浮层 |
| DescriptionList | `DescriptionList` | 新增，键值对列表 |
| Dialog | `DialogBox` | 新增，全窗口模态浮层，带遮罩、确认 / 取消按钮，Esc 关闭 |
| Diff | `DiffView` | 新增，新增行 / 删除行 / 上下文着色 |
| Dock | `Dock` | 新增，标签页容器，切换多个页面 |
| DropdownButton | `DropdownButton` | 新增，点击弹出 `ChoiceController` 菜单 |
| Editor | `Editor` | 新增，深色代码编辑器（只读），轻量语法着色 + 行号 + 滚动 |
| Empty | `Empty` | 新增，图标 + 标题 + 描述 |
| Focus Trap | `FocusTrap` | 新增，Tab 键在子控件间循环焦点 |
| Form | `Form` / `FormItem` | 新增，表单容器 + 标签 / 描述 / 控件宿主 |
| GridLayout | `GridLayout` | 新增，固定列数网格容器 |
| GroupBox | `GroupBox` | 新增，带标题的分组框容器 |
| HoverCard | `HoverCard` | 新增，浮层卡片样式 |
| Icon | `Icon` / `kitDrawIcon()` | 新增，40 个内置矢量图标 |
| Image | `Image` | 已有控件 |
| Input Group | `InputGroup` | 新增，前缀 / 输入框 / 后缀组合 |
| Input | `EditLine` | 已有控件（EWUI `input()`） |
| Kbd | `Kbd` | 新增，键盘按键帽 |
| Label | `Label` | 已有控件 |
| List | `ItemList` / `VirtualList` | 新增，普通列表 / 虚拟滚动列表 |
| Marker | `Marker` | 新增，章节标记 |
| Menu | `MenuList` | 新增，菜单列表（`WidgetEx/Menu` 保留） |
| MessageScroller | `MessageScroller` | 新增，可滚动消息列表 |
| Message | `Message` | 新增，头像气泡消息 |
| Notification | `Notification` | 新增，通知卡片（带变体图标与关闭） |
| NumberInput | `NumberInput` | 已有控件 |
| OtpInput | `OtpInput` | 已有控件 |
| Pagination | `Pagination` | 已有控件 |
| Plot | `Plot` | 新增，散点 / 折线坐标图 |
| Popover | `Popover` | 新增，标题 + 正文浮层卡片 |
| Progress | `Progress` | 已有控件 |
| Questionnaire | `Questionnaire` | 新增，分步问卷 |
| Radio | `Radio` / `RadioGroup` | 已有控件 |
| Rating | `Rating` | 新增，星级评分 |
| Resizable | `Resizable` | 新增，可拖动分隔条的双面板容器 |
| Root View | `RootWidget` | 已有控件（EWUI `root()`） |
| Scrollable | `ScrollView` | 提升为通用控件（`include/Widget/ScrollView.h`） |
| Select | `Select` | 新增，下拉选择（浮层） |
| Settings | `Settings` | 新增，设置行列表（开关 / 值 / 跳转） |
| Sheet | `Sheet` | 新增，右侧滑出面板，带遮罩与关闭回调 |
| Shimmer | `Shimmer` | 新增，扫光占位动画 |
| Sidebar | `Sidebar` | 新增，侧边导航列表 |
| Skeleton | `Skeleton` | 新增，骨架屏占位 |
| Slider | `Slider` | 已有控件 |
| Speech | `SpeechButton` | 新增，录音状态与计时（UI 演示） |
| Spinner | `Spinner` | 新增，旋转加载动画 |
| StatusBar | `StatusBar` | 新增，左 / 中 / 右三段状态栏 |
| Stepper | `Stepper` | 新增，步骤条 |
| Switch | `SwitchButton` | 已有控件（EWUI `switch` 样式） |
| Table | `Table` | 新增，表头 / 列宽 / 排序 / 选中行 |
| Tabs | `Tabs` / `Tab` | 已有控件 |
| Tag | `Tag` | 新增，可关闭标签 |
| TextView | `Markdown` / `Text` | 已有控件 |
| Textarea | `Textarea` | 新增，多行文本编辑 |
| Theme | `ThemeSwitcher` | 新增，切换 `RootWidget::setStyleTheme()` |
| TimeField | `TimeField` | 新增，时 / 分 / 秒调节 |
| TitleBar | `TitleBar` | 已有控件 |
| Toggle | `Toggle` / `ToggleGroup` | 已有控件 |
| Toolbar | `Toolbar` | 已有控件 |
| Tooltip | `Tooltip` | 新增，深色气泡提示 |
| Tree | `TreeView` | 新增，可展开树（`Widget/Tree.h` 保留） |
| VirtualList | `VirtualList` | 新增，仅绘制可见行 |

### 使用方式

```cpp
#include <Widget/Ewui.h>
#include <Widget/Kit.h>
#include <Widget/ScrollView.h>
using namespace Ewok;

/* 直接创建并设置 Tailwind 尺寸 / 外观 */
Badge* badge = new Badge("New");
badge->setClass("w-16 h-6 rounded-full bg-indigo-500 text-white text-xs");

Select* sel = new Select("Pick one");
std::vector<std::string> opts;
opts.push_back("Apple");
opts.push_back("Banana");
sel->setOptions(opts);
sel->setOnChange([](int idx) { /* ... */ });

/* 模态对话框：打开时添加到 RootWidget overlay 之上 */
DialogBox* dlg = new DialogBox("Delete project?", "This cannot be undone.");
dlg->setButtons("Delete", "Cancel");
dlg->setOnConfirm([]() { /* ... */ });
dlg->open(rootWidget);   /* 关闭或析构时自动移除 overlay */
```

通用约定：

- 所有新组件继承 `Widget` / `Container`，`styleType()` 返回对应组件名；
- 默认采用 slate / indigo 配色；若通过 `setClass()` 传入 Tailwind 背景、文字色、
  圆角、边框等，绘制前会先调用 `paintStyle()`；
- 可变状态通过 `setOnChange` / `setOnSelect` / `setOnPick` / `setOnClick` 等回调通知；
- 交互状态通过 `MOUSE_STATE_CLICK`、`MOUSE_STATE_MOVE`（含滚轮）处理；可编辑控件
  通过 `RootWidget::focus()` + `onIM()` 接收键盘输入；
- 下拉 / 日期选择等浮层使用 `Container::addOverlay()` / `removeOverlay()` 挂到
  RootWidget 上，点击空白处的 `ChoiceCatcher` 自动关闭。

完整展示应用、四个分类页面和交互说明见
[`system/xwin/apps/ewuiKitDemo`](../../apps/ewuiKitDemo/README.md)。
