# 35. Widget++、Tailwind CSS 与 EWUI 构建器：应用与核心控件开发

> 语言: [English](35-widget-tailwind.md) | **中文**

本章是 **Widget++**（EwokOS 原生 C++ GUI 工具包）及构建在其上的两层的开发教程：

- **Tailwind CSS 样式引擎** —— `ewui/Style.h`、`ewui/Style.cc`；
- **EWUI 声明式构建器** —— `ewui/Ewui.h`。

本章逐一介绍 EWUI 工作之前就存在的所有基础控件（头文件、关键 API 与使用片段）。EWUI
新增的 59 个 Tailwind 风格 **EWUI Kit** 组件在
[第 36 章](36-ewui-kit.zh.md)单独讲解。

源码地图：

| 路径 | 作用 |
| --- | --- |
| `projects/ewuikit/libs/ewuikit/include/ewui/` | 公共头文件（`Widget.h`、`Container.h`、`RootWidget.h`、`Style.h`、`Ewui.h`、`ScrollView.h`、`Markdown.h` 等） |
| `projects/ewuikit/libs/ewuikit/src/` | 实现（`Style.cc`、`Markdown.cc`、`MarkdownMath.cc`、核心控件等） |
| `projects/ewuikit/` | 独立 EWUI 项目：`libs/ewuikit`（扩展工具包 + EWUI Kit → `libewuikit.a`）、`docs/`、`demo/`（全部 5 个 demo 应用） |
| `system/xwin/libs/widget++/` | 原版上游 Widget++（与 master 完全一致、未修改；EWUI 应用不链接） |
| `system/xwin/libs/widget++/include/WidgetEx/` | 传统扩展控件（对话框、弹出层、菜单、文件浏览、JSON 布局） |
| `projects/ewuikit/demo/tailwindDemo/` | 最小 Tailwind + EWUI 示例 |
| `projects/ewuikit/demo/widgetGallery/` | 核心控件总览 |
| `projects/ewuikit/demo/widgetLab/` | 所有核心控件的交互式参考：实时预览、代码、属性、样式、事件与组合说明 |
| `projects/ewuikit/demo/markdownDemo/` | Markdown 控件示例 |
| `projects/ewuikit/demo/ewuiKitDemo/` | 全部 EWUI Kit 组件展示（见第 36 章） |
| `projects/ewuikit/docs/ewui-core.md` | 样式引擎、构建器与核心控件速查 |
| `projects/ewuikit/docs/README.md` | EWUI Kit 组件参考 |

---

## 35.1 架构总览

```
          ┌──────────────────────────────────────────────┐
 apps     │ widgetLab · ewuiKitDemo · markdownDemo       │
          │ tailwindDemo · widgetGallery · 你的应用      │
          └───────────────────────┬──────────────────────┘
                                  │ EWUI Element 构建器 (Ewui.h)
                                  │ setClass()/addClass()  (Tailwind)
          ┌───────────────────────▼──────────────────────┐
          │ Widget++ 控件树                              │
          │   RootWidget ─ Container ─ Widget            │
          │   WidgetWin (XWin 窗口与事件循环)            │
          └───────────────────────┬──────────────────────┘
                                  │ paintStyle / layoutStyled
          ┌───────────────────────▼──────────────────────┐
          │ 样式引擎  Style::resolve()  (Style.cc)       │
          │ Tailwind 类名 → Style 结构体                 │
          └───────────────────────┬──────────────────────┘
                                  │
          ┌───────────────────────▼──────────────────────┐
          │ libgraph (绘制) · libfont (FreeType 文字)    │
          │ x++/XWin (窗口协议)                          │
          └──────────────────────────────────────────────┘
```

核心运行机制：

1. **`Widget`** 是基类，保存 `area`、可见/禁用状态、焦点/主题指针、可选的
   Tailwind `classes` 字符串、`paintClip` 裁剪矩形与 `onClickFunc` 回调。
2. **`Container`** 继承自 `Blank`（进而继承 `Widget`），拥有子控件链表、浮层
   链表和布局类型（`FIXED`、`VERTICAL`、`HORIZONTAL`、`OVERLAP`）。只要子树中
   有任何控件带 Tailwind class，容器就改用**样式驱动布局**（`layoutStyled()`），
   从 `computedStyle()` 读取 `flex-row`/`flex-col`、`gap-*`、padding、边框、
   宽高、`flex-1`、对齐与两端分布。
3. **`RootWidget`** 是顶层容器，保存焦点控件、正在拖拽的控件、多点触摸归属以及
   调色板（`setStyleTheme(bool, const StyleTheme*)`）。它由 **`WidgetWin`**
   驱动：`WidgetWin` 从 X 服务器接收鼠标/键盘/输入法事件并通过
   `RootWidget::sendEvent()` 分发。
4. **事件路由**：`Container::onEvent()` 先遍历**浮层（后添加的先）**，再遍历
   **普通子控件（后添加的先）**，调用每个子控件的虚函数 `onEvent()`。叶子控件
   只在指针位于自身屏幕矩形内时处理鼠标按下（`Widget::onEvent`）并调用
   `onMouse()`，按下后的拖拽/抬起事件交给被按下的控件
   （`RootWidget::getDraged()`）。键盘/输入法事件（`XEVT_IM`）只送给焦点控件
   （`RootWidget::getFocused()`）。
5. **绘制**是软件立即模式：`Widget::repaint()` 将根区域与 `paintClip` 求交（若
   有裁剪），调用虚函数 `onRepaint(g, theme, r)`；`Container::repaint()` 递归
   绘制普通子控件后再绘制浮层。`RootWidget` 支持全量或按脏区部分重绘；
   `update()` 标记控件脏并安排重绘。
6. **定时器**：`WidgetWin::setTimer(fps)` 启动事件循环定时器；动画控件重写
   `onTimer()`/`doTimer()`（如 `Spinner`、`Shimmer`、`Toast`、`SpeechButton`）。

---

## 35.2 最小 EWUI 应用

每个 EWUI 应用都是普通 EwokOS 用户态程序，链接 `libewuikit.a`（自包含的 EWUI
工具包）以及标准 SDK 库 `libx++`、`libx`、`libfont`、`libgraph`、`libewoksys`、
`libewokstl`、`libtinyjson`、`libclipboard` 与 `libcxx`；**不**链接系统
`libwidget++`。

### `projects/ewuikit/demo/helloWidget/Makefile`

```make
TASK = helloWidget
include ../demo.mk
```

把应用目录放到 `projects/ewuikit/demo/` 下，在 `projects/ewuikit/demo/Makefile`
的 `DIRS` 中加入 `helloWidget`，然后从项目顶层构建：

```sh
make -C projects/ewuikit ARCH=aarch64 HW=virt
# QEMU 中运行：/apps/helloWidget/helloWidget
```

`demo/demo.mk` 提供共享构建规则：`include make.inc`、使用 SDK 的 `<ewui/...>`
头文件编译、链接 `libewuikit.a`（以 `-lx++ -lx -ltinyjson -lclipboard -lewokstl`
替代 `-lwidget++`），以及安装到 `$(SDK_DIR)/rootfs/apps/$(TASK)/$(TASK)` 并复制
`res/`。

### `helloWidget.cc`

```cpp
#include <ewui/Ewui.h>
#include <ewui/WidgetWin.h>
#include <ewui/WidgetX.h>
#include <x++/X.h>
#include <cstdio>

using namespace Ewok;

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    X x;
    WidgetWin win;

    Element view = root().flex().flex_col().size_full().p_8().gap_4()
        .bg("slate-100");

    Element title = label("Hello, Widget++").text_2xl().font_bold()
        .text_color("slate-800");
    Element value = label("0").text_4xl().font_bold().text_color("indigo-600");
    Label* valueLabel = value.widgetAs<Label>();

    Element button = Ewok::button("Increment").h_10().px_4().rounded_xl()
        .bg("indigo-500").text_color("white").font_semibold()
        .hover([](Tw& s) { s.bg("indigo-400"); })
        .active([](Tw& s) { s.bg("indigo-600"); });

    static int count = 0;
    button.on_click([valueLabel]() {
        char buf[16];
        count++;
        snprintf(buf, sizeof(buf), "%d", count);
        valueLabel->setLabel(buf);
    });

    view.children(title, value, button);
    win.setRoot(static_cast<RootWidget*>(view.release()));
    win.open(&x, -1, -1, -1, X::hidpiSize(360), X::hidpiSize(240),
             "Hello Widget++", XWIN_STYLE_NORMAL | XWIN_STYLE_NO_BG_EFFECT);
    win.setTimer(16);
    widgetXRun(&x, &win);
    return 0;
}
```

构建并运行：

```sh
make -C projects/ewuikit ARCH=aarch64 HW=virt
make -C porting.qemu/system ARCH=aarch64 x -j8
# QEMU 中执行：/apps/helloWidget/helloWidget
```

`Element` 的两条所有权规则：

- `Element` 是轻量句柄（共享节点带 `adopted` 标志）；
- `parent.child(elem)` / `parent.children(...)` 把子控件移交给 `Container`；
  `view.release()` 标记根节点并交给 `WidgetWin::setRoot()`。

---

## 35.3 使用 Tailwind CSS 编写样式

### 在控件上启用样式

```cpp
label->setClass("h-10 px-3 rounded-xl bg-white border border-slate-200 text-sm text-slate-700");
label->addClass("hover:bg-slate-50");   // 追加工具类
const Style* s = label->computedStyle(); // 按当前状态解析
bool styled = label->hasStyle();        // class 非空？
```

**没有** class 的控件保持传统绘制（主题色、`paintCaption` 等）；带 class 的控件
通常在 `onRepaint` 开头先调用 `paintStyle(g, theme, r)`，再用 `computedStyle()`
里的颜色绘制内容（例如 `s->hasBackground ? s->background : ...`）。

### 支持的工具类

| 类别 | 示例 |
| --- | --- |
| 尺寸与间距 | `p-4 px-2.5 pt-[7px] m-1 gap-2 w-full h-[31px] min-w-12 max-h-64 size-5 w-[112px]` |
| 排列 | `flex flex-row flex-col flex-wrap flex-1 flex-none items-center justify-between gap-3 grid grid-cols-3` |
| 颜色 | `bg-slate-900 text-white border-slate-700 bg-[#505050ff] bg-black/50` |
| 绘制 | `rounded-2xl rounded-full border border-2 shadow-lg shadow-black/20 opacity-40` |
| 排版 | `text-xs … text-6xl text-left text-center text-right font-normal font-medium font-semibold font-bold leading-6` |
| 渐变与变换 | `bg-gradient-to-r from-indigo-500 via-violet-500 to-sky-500 bg-gradient-to-br rotate-45 scale-110 translate-x-2` |
| 状态 | `hover:bg-blue-600 active:bg-blue-700 focus:border-2 disabled:opacity-40 dark:bg-slate-800` |
| 控件状态 | `checked:bg-indigo-500 selected:bg-indigo-50 pressed:bg-indigo-500 aria-expanded:bg-slate-50 indeterminate:...` |
| 响应式断点 | `sm:flex-row md:grid-cols-2 lg:p-8 xl:text-lg 2xl:text-xl` |

深色模式：`RootWidget::setStyleTheme(true)` 打开深色标志并使用默认深色调色板
（`StyleTheme::defaults(true)`）；`bg-surface`、`text-primary`、`border-line`
等语义颜色从当前调色板解析。可通过 `setStyleTheme(true, &palette)` 传入自定义
`StyleTheme`。

### 构建器中的样式闭包

```cpp
Element b = button("Save")
    .bg("indigo-500").text_color("white")
    .hover([](Tw& s) { s.bg("indigo-400"); })
    .disabled([](Tw& s) { s.opacity(40); })
    .dark([](Tw& s) { s.bg("indigo-400"); });
```

`Tw` 是样式写入器：lambda 内用对应变体前缀追加工具类。断点变体有 `.sm(...)`、
`.md(...)`、`.lg(...)`、`.xl(...)`、`.xxl(...)`。

### 任意值与颜色

- `h-[320px]`、`w-[112px]`、`text-[10px]` 接受任意像素值；
- `bg-[#0f172a]`、`bg-[#0f172aff]`、`bg-white/80` 接受十六进制与不透明度；
- 代码中：`rgb(0x6366f1)`（不透明）、`rgba(0x6366f180)`（带 alpha）返回 `Color`，
  可直接传给 `.bg(...)` / `.text_color(...)`。

### 传统布局与样式布局

只要子树内任一控件有 class，容器就使用 `layoutStyled()`。经验规则：

- 容器需要 `flex flex-row` 或 `flex flex-col`，可选 `gap-*`、`p-*`、`items-*`、
  `justify-*`；
- 子控件给出显式 `w-[...]`/`h-[...]`（或 `h_10`、`w_full` 等）时使用该尺寸；
  `flex-1` 表示按权重 1 分剩余空间；
- 没有任何 class 的子控件平分剩余空间；
- `grid grid-cols-N` 将子控件排成 N 等分列；
- 完全没有 class 的传统容器保持 `VERTICAL` / `HORIZONTAL` / `OVERLAP` 或手动
  `onLayout()` 行为。

---

## 35.4 EWUI 声明式构建器（`ewui/Ewui.h`）

`ewui/Ewui.h` 提供类似 EWUI 声明式写法的流畅链式 API：

```cpp
#include <ewui/Ewui.h>
using namespace Ewok;

Element rootEl = root().flex().flex_col().size_full().p_6().gap_4()
    .bg("slate-50").dark([](Tw& s) { s.bg("slate-900"); });
```

### `Element` 操作

| 方法 | 含义 |
| --- | --- |
| `.child(Element)` / `.children(...)` | 向 `Container` 添加子控件（接管所有权） |
| `.widget()` / `.widgetAs<T>()` | 获取底层 `Widget*` / 转成具体类型 |
| `.raw_class("...")` | 追加原始 Tailwind 类名 |
| `.when(cond, fn)` | 条件添加子控件/样式 |
| `.styled(fn)` | 回调传入 `Element&`，在其中设置属性 |
| `.on_click(fn)` | 安装 `Widget::setOnClick`（叶子控件） |
| `.disable()` / `.enable()` | 切换禁用状态 |
| `.release()` | 把所有权交给 `WidgetWin` / 手动容器 |

`Element` 还支持所有工具类方法：`.flex()`、`.flex_row()`、`.flex_col()`、
`.flex_1()`、`.items_center()`、`.justify_center()`、`.gap_2()`、`.p_4()`、
`.px_3()`、`.w_full()`、`.h_10()`、`.size_full()`、`.bg("indigo-500")`、
`.text_color("white")`、`.text_sm()`、`.font_bold()`、`.rounded_xl()`、
`.border()`、`.border_color("slate-200")`、`.shadow_sm()`、
`.bg_gradient_to_br()`、`.from("indigo-500")`、`.to("violet-500")`，以及所有
数字型 `w_N` / `h_N` / `p_N` / `m_N` / `gap_N` / `text_N` / `rounded_N`。

### EWUI 工厂函数

| 工厂 | 创建控件 |
| --- | --- |
| `div()`、`root()`、`blank()` | `Container`、`RootWidget`、`Blank` |
| `label(text)` | `Label` |
| `button(text)` | `LabelButton`（可点击文字按钮） |
| `input(text)` | `EditLine` |
| `checkbox(text)`、`radio(text)`、`radioGroup()` | `Checkbox`、`Radio`、`RadioGroup` |
| `toggle(text)`、`toggleGroup()` | `Toggle`、`ToggleGroup` |
| `progress(value)` | `Progress` |
| `collapsible()`、`accordion()`、`accordionItem(...)` | `Collapsible`、`Accordion`、`AccordionItem` |
| `tabs()`、`tab(text)` | `Tabs`、`Tab` |
| `avatar(name, ...)`、`avatarGroup()` | `Avatar`、`AvatarGroup` |
| `link(text, ...)` | `Link` |
| `numberInput(value, min, max, step)` | `NumberInput` |
| `otpInput(count, value)` | `OtpInput` |
| `pagination(pages, page)` | `Pagination` |
| `toolbar()`、`toolbarGroup()`、`toolbarSeparator(horizontal)` | `Toolbar*` |
| `titleBar(title, subtitle)` | `TitleBar` |
| `toast(msg, lifeMs)`、`toastStack(limit)` | `Toast`、`ToastStack` |
| `canvas()` | `Canvas` |
| `markdown(text)` | `Markdown` |

示例 —— 左侧栏加计数器的两列布局：

```cpp
Element view = root().flex().flex_row().size_full().p_4().gap_4().bg("slate-100");
Element side = div().flex().flex_col().gap_2().w_48().h_full().p_3()
    .rounded_2xl().bg("white").border().border_color("slate-200");
side.children(
    label("Dashboard").h_8().text_left().text_lg().font_bold().text_color("slate-800"),
    label("42 items").h_6().text_left().text_sm().text_color("slate-500"));
Element main = div().flex().flex_col().gap_3().flex_1().h_full();
main.child(label("Welcome back").h_10().text_left().text_2xl().font_bold());
view.children(side, main);
win.setRoot(static_cast<RootWidget*>(view.release()));
```

---

## 35.5 布局、裁剪与滚动

### Container 布局类型

| 类型 | 行为 |
| --- | --- |
| `Container::FIXED` | 调用子类的 `onLayout()`；子控件手动定位 |
| `Container::VERTICAL` | 传统纵向布局（有样式时为 `flex-col`） |
| `Container::HORIZONTAL` | 传统横向布局（有样式时为 `flex-row`） |
| `Container::OVERLAP` | 每个子控件铺满父矩形 |

`setType(Container::FIXED)` 是自定义容器（`Dock`、`Carousel`、`Resizable`、
`GridLayout`、`ScrollView`）接管子控件几何位置的方式：它们重写 `onLayout()` 并
对子控件调用 `child->setArea(x, y, w, h)`。

### 裁剪

`Container::setClipChildren(true)` 把后代所有绘制裁剪到容器矩形内。
`Widget::repaint()` 通过 `paintClip`/`hasPaintClip` 向下传递，`paintStyle` 会将
阴影与渐变与裁剪区求交。用于视口与滚动区域。

### `ScrollView`（`ewui/ScrollView.h`）

`ScrollView` 是一个 `Container`：带裁剪视口、内容控件、可拖动滚动条以及滚轮/拖拽
滚动。

```cpp
ScrollView* scroll = new ScrollView();
Element scrollEl(scroll);
scrollEl.flex_1().h_full();

Element col = div().flex().flex_col().gap_3().p_4().w_full();
col.child(card1);
col.child(card2);

scroll->clearContent();                 // 替换内容前清空旧页面
scroll->setContent(col.release());      // 接管内容控件
scroll->setContentHeight(16 + 16 + h1 + 12 + h2);  // 需与 p-4 + gap-3 一致
scroll->layout();
scroll->update();
```

规则：

- 内容控件定位在 `(0, -scrollY)`，宽度为 `area.w - 14`（滚动条条带），高度为
  `contentHeight`；
- 内容尺寸变化时（例如 `Accordion` 展开/收起）调用 `setContentHeight()`；
- `scrollTo(y)` 会夹紧到 `[0, contentHeight - area.h]`；`scrollBy(dy)` 基于它；
- 交互：滚轮上下（每格 56 px）、在内容空白处按住拖动、拖动滚动条滑块或点击轨道。

### 其他滚动与分隔控件

| 控件 | 头文件 | 作用 |
| --- | --- | --- |
| `Scrollable` | `ewui/Scrollable.h` | 抽象滚动基类；子类实现 `onScroll()` 与 `updateScroller()` |
| `Scroller` | `ewui/Scroller.h` | 独立滚动条，通过 `setScrollerV()/setScrollerH()` 挂接 |
| `List` / `ListBase` | `ewui/List.h` | 虚拟化列表（`setItemNum`、子类 `drawItem`、`select(index)`） |
| `Grid` | `ewui/Grid.h` | 网格（`setItemSize(w, h)`） |
| `Tree` | `ewui/Tree.h` | 树控件基类（自定义 `TreeNode::draw`） |
| `Columns` | `ewui/Columns.h` | 表格型虚拟化列（`add(title, width)`、`drawItem`） |
| `Splitter` / `Split` | `ewui/Splitter.h` | 可拖动分隔条与分栏 |
| `Stage` | `ewui/Stage.h` | 只显示一个活动子控件的容器（`active(widget)`） |

---

## 35.6 核心控件教程（EWUI Kit 之前的所有控件）

每节给出头文件、`styleType()`、关键 API 和示例。

### Label

头文件：`ewui/Label.h` · `styleType() == "Label"`。

```cpp
Label* l = new Label("Status: ready");
l->setClass("h-6 text-left text-sm text-slate-700");
l->setLabel("Status: updated");         // 更新文本
const std::string& text = l->getLabel();
```

常用类：`h-*`、`text-left/center/right`、`text-xs…text-6xl`、
`font-semibold/bold`、`text-slate-*`、`p-*`。

> `Label` 里的中文使用标签自身 `XTheme` 的字体。在缺少 CJK 字形的主题容器里新建
> `Label` 时，要么使用 `system-cn` 主题（`theme->dup()`），要么使用
> `RichText`/`Markdown`，要么用 `Kit::text()` 绘制文字。

### Button、LabelButton、RoundButton、RoundLabelButton

头文件：`ewui/Button.h`、`ewui/LabelButton.h`、`ewui/RoundButton.h`、
`ewui/RoundLabelButton.h`。

`Button` 是可按下控件基类；`LabelButton` 在其上绘制文字；
`RoundButton`/`RoundLabelButton` 是圆形变体。

| API | 含义 |
| --- | --- |
| `LabelButton(const string& label)` | 带标题的按钮 |
| `setLabel(text)` | 修改文字 |
| `setSelected(bool)`、`setBusy(bool)`、`setExpanded(bool)`、`setHasPopup(bool)` | 状态标志，对应 `selected:` / `aria-expanded:` 等变体 |
| `setOnClick(std::function<void()>)` | 继承自 `Widget`；点击触发 |

```cpp
Button* b = new Button();
b->setClass("w-10 h-10 rounded-full bg-indigo-500");
b->setOnClick([]() { /* 动作 */ });

LabelButton* save = new LabelButton("Save");
save->setClass("h-10 px-4 rounded-lg bg-indigo-500 text-white text-sm font-semibold");
save->setOnClick([]() { /* ... */ });

RoundButton* round = new RoundButton();
round->setRound(22, 2);          // 圆角半径、轮廓宽度
round->setClass("w-11 h-11 bg-indigo-500");
```

### EditLine（Input）

头文件：`ewui/EditLine.h` · `styleType() == "Input"`。

```cpp
EditLine* e = new EditLine();
e->setClass("h-10 w-full px-3 rounded-lg bg-white border border-slate-300 text-sm");
e->setPlaceholder("Type a note...");
e->setMaxLength(64);
e->setOnChange([](const std::string& s) { /* 实时内容 */ });
e->setOnSubmit([](const std::string& s) { /* 回车提交 */ });
```

其他 API：`setContent()`、`getContent()`、`setReadonly(true)`、
`setMasked(true)`（密码）、`submit()`。点击获取焦点，文字键经 `onIM` 与根控件
焦点路由到达。

### Checkbox

头文件：`ewui/Checkbox.h`。

```cpp
Checkbox* c = new Checkbox();
c->setLabel("Enable notifications");
c->setClass("w-64 h-10 text-sm text-slate-700");
c->setChecked(true);
c->setOnChange([](bool on) { /* ... */ });
```

支持 `setIndeterminate(true)`、`setInvalid(true)`；聚焦后键盘可切换；样式变体
`checked:bg-indigo-500`、`indeterminate:...`。

### Radio 与 RadioGroup

头文件：`ewui/Radio.h`。

```cpp
RadioGroup* g = new RadioGroup();
g->setAxis(true);              // 横向
Radio* a = new Radio(); a->setLabel("Alpha");
Radio* b = new Radio(); b->setLabel("Beta");
g->add(a); g->add(b);
g->setSelected(0);
g->setOnChange([](int index) { /* ... */ });
```

`RadioGroup::setSelected(index)`、`getSelected()`；聚焦后方向键切换。

### Toggle 与 ToggleGroup

头文件：`ewui/Toggle.h`。

```cpp
ToggleGroup* group = new ToggleGroup();
group->setExclusive(true);
Toggle* bold = new Toggle();
bold->setLabel("Bold");
bold->setClass("h-9 px-3 rounded-lg bg-slate-100 text-slate-700 pressed:bg-indigo-500 pressed:text-white");
group->add(bold);
```

单个 `Toggle` 提供 `setPressed(bool)`、`isPressed()`、`setOnChange(bool)`；
`ToggleGroup` 支持 `setExclusive(bool)` 与 `setOnChange(Toggle*, bool)`。

### SwitchButton

头文件：`ewui/SwitchButton.h` · `styleType() == "SwitchButton"`。

```cpp
SwitchButton* sw = new SwitchButton();
sw->setClass("w-16 h-8 rounded-full bg-slate-300 checked:bg-indigo-500");
sw->setOn(true);
sw->setOnSwitch([](bool on) { /* ... */ });  // 子类或 setSwitchFunc()
```

`checked:` 变体通过 `styleChecked()` 映射到开关状态。

### Slider

头文件：`ewui/Slider.h`。

```cpp
Slider* s = new Slider(true);      // true = 横向
s->setRange(100);
s->setValue(38);
s->setClass("h-7");
```

子类钩子：`drawBG()`、`drawPos()`、`onPosChange()`。

### Progress

头文件：`ewui/Progress.h`。

```cpp
Progress* p = new Progress(0.62f);  // 0..1
p->setClass("w-full h-4 rounded-full bg-slate-200");
p->setIndicatorClass("bg-indigo-500 rounded-full");
p->setIndeterminate(true);          // 不确定状态动画
```

### NumberInput

头文件：`ewui/NumberInput.h`（包含减号按钮、EditLine、加号按钮的容器）。

```cpp
NumberInput* n = new NumberInput();
n->fix(...) or setClass("w-36 h-10");
n->setRange(0, 100, 5);
n->setValue(10);
n->setOnChange([](int v) { /* ... */ });
n->getMinusButton()->setClass("w-10 h-full bg-slate-200");
n->getPlusButton()->setClass("w-10 h-full bg-slate-200");
```

### OtpInput

头文件：`ewui/OtpInput.h`。

```cpp
OtpInput* o = new OtpInput();
o->setCount(6);
o->setValue("123456");
o->setOnChange([](const std::string& v) { /* ... */ });
```

点击聚焦输入数字；`setCount` 控制方框数量。

### Pagination

头文件：`ewui/Pagination.h`。

```cpp
Pagination* pg = new Pagination();
pg->setPages(12);
pg->setPage(3);
pg->setSiblings(1);
pg->setOnChange([](int page) { /* ... */ });
```

### Tabs 与 Tab

头文件：`ewui/Tabs.h`。

```cpp
Tabs* tabs = new Tabs();
Tab* t1 = new Tab(); t1->setLabel("Overview");
t1->setClass("flex-1 h-10 rounded-lg text-sm font-semibold bg-slate-100 text-slate-600 selected:bg-indigo-500 selected:text-white");
tabs->add(t1);
tabs->setSelected(0);
tabs->setOnChange([](int index) { /* 切换页面 */ });
```

### Accordion 与 AccordionItem

头文件：`ewui/Accordion.h`。

```cpp
Accordion* acc = new Accordion();
acc->setMultiple(true);
AccordionItem* item = new AccordionItem();  // 或 widgetLab 里的 SectionItem
item->setValue("props");
item->setTitle("Properties");
item->setContent(myContentWidget);
item->setExpanded(true);
acc->add(item);
acc->setOnChange([](const std::vector<std::string>& open) { /* ... */ });
```

`setHeaderHeight(h)`、`setContentHeight(h)` 控制项尺寸；`getHeaderButton()`
获取可点击标题控件以便设置样式。标题本身是 `LabelButton`，中文标题需要
`system-cn` 主题。

### Collapsible

头文件：`ewui/Collapsible.h`。

```cpp
Collapsible* col = new Collapsible();
col->setContent(panelWidget);
col->setOpen(true);
col->setOnChange([](bool open) { /* ... */ });
```

### Avatar 与 AvatarGroup

头文件：`ewui/Avatar.h`。

```cpp
Avatar* av = new Avatar();
av->setName("Ewok");
av->setSrc("/usr/system/icons/ewok.png"); // 缺失时回退为首字母
av->setFallbackText("EW");
av->setClass("w-8 h-8 rounded-full");

AvatarGroup* group = new AvatarGroup();
group->setLimit(3);
group->setOverflowText("+2");
group->add(av);
```

### Link

头文件：`ewui/Link.h`。

```cpp
Link* l = new Link();
l->setText("Documentation");
l->setHref("/docs");
l->setClass("h-6 text-left text-sm text-indigo-600");
l->setOnOpen([](const std::string& href) { /* 打开 */ });
l->setOnPress([]() { /* 点击 */ });
```

### Canvas

头文件：`ewui/Canvas.h` —— 自定义绘制回调。

```cpp
Element cv = canvas().w_full().h_32();
cv.widgetAs<Canvas>()->setPainter([](graph_t* g, XTheme* theme, const grect_t& r) {
    graph_fill_round(g, r.x, r.y, r.w, r.h, 8, 0xffeef2ff);
    // 用 libgraph 任意绘制
});
```

### Toolbar、ToolbarGroup、ToolbarSeparator

头文件：`ewui/Toolbar.h`。工具栏容器与 1px 分隔线。

```cpp
Element tb = toolbar().flex().flex_row().items_center().gap_1().h_10().px_2()
    .rounded_lg().bg("white").border().border_color("slate-200");
Element group = toolbarGroup().flex().flex_row().gap_1();
group.children(button("New"), button("Open"));
tb.children(group, toolbarSeparator(), button("Help"));
```

### TitleBar

头文件：`ewui/TitleBar.h`。

```cpp
TitleBar* tb = new TitleBar();
tb->setTitle("Widget Lab");
tb->setSubtitle("22 widgets · A-Z");
tb->setClass("w-full h-12");
```

### Toast 与 ToastStack

头文件：`ewui/Toast.h`。

```cpp
ToastStack* stack = new ToastStack(3);
stack->setOnDismiss([](Toast* t) { /* 清理 */ });
Toast* t = stack->push("Saved", 3000);   // 消息与存活毫秒数
t->setClass("h-8 px-3 rounded-lg bg-emerald-500 text-white text-sm");
```

### List、ListBase、Grid、Tree、Columns

传统虚拟化列表控件：

- **`List`**：子类重写 `drawItem(g, theme, index, r)`；调用 `setItemNum(n)`、
  `setItemSize(h)`、`select(i)`；基类负责滚动、鼠标与键盘选择。
- **`Grid`**：网格版 `List`，`setItemSize(w, h)`。
- **`ListBase`**：公共滚动/选择行为（`onSelect`、`onEnter`）。
- **`Tree`**：`TreeNode` 子类实现 `draw()`；树负责展开/折叠、滚动与选择。
- **`Columns`**：表格型控件；`add(title, width)` 并重写
  `drawItem(g, theme, row, col, r)`。

```cpp
class MyList : public List {
protected:
    void drawItem(graph_t* g, XTheme* theme, int32_t i, const grect_t& r) override {
        // 在 r 内绘制第 i 行
    }
public:
    MyList() { setItemNum(20); setItemSize(28); }
};
```

### Image

头文件：`ewui/Image.h`。

```cpp
Image* img = new Image();
img->loadImage("/usr/system/icons/ewok.png");
img->setClass("w-24 h-24 rounded-xl bg-slate-100");
```

### Text 与 RichText

- `ewui/Text.h` —— 可滚动的多行文本（`setContent`、`setFont`、
  `setFontSize`、`setClass`）。
- 同文件还提供 `RichText`（widgetLab 用于富文本内联文本与代码卡片）。

### Markdown

头文件：`ewui/Markdown.h`，实现为 `Markdown.cc` + `MarkdownMath.cc`。
完整的 CommonMark/GFM 子集渲染器，支持数学公式与 SVG。完整语法与 API 见
widget++ README 与 `projects/ewuikit/demo/markdownDemo/README.md`：

```cpp
Element mdEl = markdown(doc).flex_1().w_full().rounded_2xl().bg("white").p_6();
Markdown* md = mdEl.widgetAs<Markdown>();
md->setBasePath(resDir);   // 相对图片 / SVG 路径的基准目录
md->setFontSize(15);
md->setMarkdown(newDoc);
```

### Splitter、Split、Stage、SpriteAnim、SpriteWin

| 控件 | 头文件 | 说明 |
| --- | --- | --- |
| `Splitter` | `ewui/Splitter.h` | 可拖动分隔条：`attach(widget, after)`、`setWidth()`、`setBarSize()`、`setStep()` |
| `Split` | `ewui/Split.h` | 固定宽度的简单分栏 |
| `Stage` | `ewui/Stage.h` | 只显示一个活动子控件：`active(widget)` |
| `SpriteAnim` | `ewui/SpriteAnim.h` | 动画精灵控件（`setSprite(file, steps, zoom, fps)`、`setSpriteByScript(file)`） |
| `SpriteWin` | `ewui/SpriteWin.h` | 精灵类应用的窗口基类 |

### WidgetEx 传统扩展控件

| 类 | 头文件 | 用途 / 关键 API |
| --- | --- | --- |
| `Dialog`、`Popup` | `WidgetEx/Dialog.h`、`Popup.h` | 弹出窗口基类（`popup(owner, x, y, w, h, title, style)`、`submit(res)`） |
| `ConfirmDialog` | `WidgetEx/ConfirmDialog.h` | 消息 + 确定/取消（`setMessage()`） |
| `FileDialog` | `WidgetEx/FileDialog.h` | 文件选择（`setInitPath()`、`getResult()`） |
| `ColorDialog` | `WidgetEx/ColorDialog.h` | 颜色选择（`setColor()`） |
| `FontDialog` | `WidgetEx/FontDialog.h` | 字体选择（`getResult()`） |
| `FileWidget` | `WidgetEx/FileWidget.h` | 文件浏览器容器（`loadDir()`、`onFile/onSelect` 钩子） |
| `ConsoleWidget` | `WidgetEx/ConsoleWidget.h` | 类终端文本控制台（`push(buf, len)`、`flash()`、`setMaxRows()`） |
| `Menu`、`Menubar` | `WidgetEx/Menu.h`、`Menubar.h` | 弹出菜单与菜单栏（`add(id, title, icon, submenu, func, arg)`） |
| `ComboBox` | `WidgetEx/ComboBox.h` | 传统下拉框（`addItem`、`setItems`、浮层弹出） |
| `LayoutWidget`、`LayoutWin` | `WidgetEx/LayoutWidget.h`、`LayoutWin.h` | JSON 驱动的界面布局（`loadConfig(file)`、`createByType()`） |

新应用建议优先使用 EWUI 的 `Select` / `Combobox` / `DialogBox` / `Sheet` /
`MenuList` 组件（第 36 章）；WidgetEx 保留给已有应用和 JSON 布局。

---

## 35.7 事件、焦点、键盘、浮层与定时器

### 鼠标事件

```cpp
bool MyWidget::onMouse(xevent_t* ev) {
    if(ev->state == MOUSE_STATE_CLICK) {
        gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
        if(p.x >= 0 && p.x < area.w && p.y >= 0 && p.y < area.h) { /* 点击 */ }
        return true;
    }
    if(ev->state == MOUSE_STATE_MOVE &&
            ev->value.mouse.button == MOUSE_BUTTON_SCROLL_DOWN) { /* 滚轮 */ }
    return Widget::onMouse(ev);
}
```

- `ev->value.mouse.x/y` 是**屏幕坐标**；`getInsidePos()` 转换为控件内局部坐标
  （受保护的 `area` 使用局部坐标）。
- 状态有 `MOUSE_STATE_DOWN/UP/DRAG/CLICK/MOVE`；`MOUSE_STATE_MOVE` 携带滚轮键。
- 叶子控件返回 `true` 表示消费事件；容器随即停止向更后面的子控件分发。
- 点击控件时，只有调用 `getRoot()->focus(this)` 才会让它获得焦点。

### 键盘 / 输入法事件

```cpp
bool MyInput::onIM(xevent_t* ev) {
    if(ev->state != XIM_STATE_PRESS)
        return false;
    uint32_t k = ev->value.im.value;   // ASCII、KEY_UP/DOWN/LEFT/RIGHT 等
    ...
    return true;
}
```

`XEVT_IM` **只**送到焦点控件（`RootWidget::getFocused()`）。点击时调用
`root->focus(this)` 使其可聚焦。按键常量来自 `<ewoksys/keydef.h>`（`KEY_UP`、
`KEY_DOWN`、`KEY_ENTER`、`KEY_TAB`、`KEY_ESC`、`KEY_BACKSPACE`、`KEY_HOME`、
`KEY_END` 等）。

### 浮层（窗口内弹出层、模态框）

```cpp
Container* root = getRootContainer();     // RootWidget 本身是 Container
root->addOverlay(popupWidget);            // 浮在所有普通子控件之上
popupWidget->setArea(0, 0, root->getRootArea(false).w, root->getRootArea(false).h);
...
root->removeOverlay(popupWidget);         // 仅摘除，不删除
```

- 浮层比普通子控件**更早**收到鼠标事件（后添加的先）。
- 需要一个全窗口不可见的 `ChoiceCatcher` 式控件来响应“点击外部关闭”（参考
  第 36 章的 `projects/ewuikit/libs/ewuikit/src/KitChoice.h`）。
- `Container::clear()` 会删除普通子控件**和**浮层；若浮层由其他对象持有，务必
  自行先移除。

### 定时器与动画

```cpp
win.setTimer(16);                  // 约 60 fps 的 tick 分发给控件
void MyWidget::doTimer(uint32_t fps, uint32_t timerSteps) {
    phase++;                       // 推进状态
    update();                      // 安排重绘
    Widget::doTimer(fps, timerSteps);
}
```

### 强制整窗重绘

`update()` 标记控件脏。结构变化（切换页面、关闭浮层、切换主题）后需要调用
`root->markFull()`；`RootWidget::setStyleTheme()` 内部已经调用。

---

## 35.8 编写自定义控件

新控件有两种选择：继承 `Widget`（叶子）或 `Container`（可含子控件）。可参照
EWUI Kit 组件的约定：

```cpp
// include/ewui/Chip.h
#ifndef MY_CHIP_HH
#define MY_CHIP_HH
#include <ewui/Widget.h>
#include <ewui/ControlUtil.h>
namespace Ewok {
class Chip: public Widget {
    std::string text;
    std::function<void()> onRemove;
public:
    const char* styleType() const override { return "Chip"; }
    Chip(const std::string& t = ""): text(t) { alpha = true; }
    void setText(const std::string& t) { text = t; update(); }
    void setOnRemove(const std::function<void()>& fn) { onRemove = fn; }
protected:
    void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override {
        if(hasStyle())
            paintStyle(g, theme, r, false);
        const Style* s = computedStyle();
        if(s == NULL || !s->hasBackground)
            ControlUtil::fillRound(g, r.x, r.y, r.w, r.h, 999, 0xffeef2ff);
        uint32_t fg = (s != NULL && s->hasColor) ? s->color : 0xff4338ca;
        int fs = (s != NULL && s->fontSize > 0) ? s->fontSize : 12;
        // 用 libfont 或 Kit::text() 绘制文字 / 关闭图标
    }
    bool onMouse(xevent_t* ev) override {
        if(ev->state == MOUSE_STATE_CLICK) {
            gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
            if(p.x >= area.w - 22 && onRemove) onRemove();
            return true;
        }
        return Widget::onMouse(ev);
    }
};
}
#endif
```

检查清单：

1. `styleType()` 返回唯一名称（用于诊断和状态辅助）。
2. 绘制不覆盖整个矩形时（圆角、纯文字）构造函数设置 `alpha = true`，让父控件
   在你的透明区域下方重绘。
3. `onRepaint` 先调用 `if(hasStyle()) paintStyle(g, theme, r, false);`，并且只在
   `s == NULL || !s->hasBackground` 时绘制默认背景。
4. 若要支持 Tailwind padding，用 `ControlUtil::insetLeft/insetTop/...` 读取内边距。
5. `Container` 子类按需重写 `onLayout()`（配合 `setType(Container::FIXED)`）做子
   控件定位，重写 `onRepaint()` 绘制边框；别忘了为子控件调用
   `Container::onEvent(ev)`。
6. 可键盘操作的控件在 `onMouse` 中 `getRoot()->focus(this)` 并实现 `onIM`。
7. 把 `.cc` 放入 `projects/ewuikit/libs/ewuikit/src/`，头文件放入
   `projects/ewuikit/libs/ewuikit/include/ewui/`；Makefile 会自动编译
   `src/*.cc` 并安装 `include/ewui/*.h`。
8. 如有需要，在 `include/ewui/Ewui.h` 注册 EWUI 工厂：

```cpp
inline Element chip(const std::string& text = std::string()) { return Element(new Chip(text)); }
```

自定义容器示例 —— 带固定标题栏的纵向面板：

```cpp
class Panel: public Container {
public:
    Panel() { setType(Container::FIXED); alpha = true; }
protected:
    void onLayout() override {
        int headerH = 32;
        Widget* wd = children;
        if(wd != NULL) { wd->setArea(0, 0, area.w, headerH); wd = wd->getNext(); }
        for(; wd != NULL; wd = wd->getNext())
            wd->setArea(0, headerH, area.w, area.h - headerH);
    }
    void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override {
        if(hasStyle()) paintStyle(g, theme, r, false);
    }
};
```

---

## 35.9 完整示例应用

| 应用 | 路径 | 展示内容 |
| --- | --- | --- |
| `tailwindDemo` | `projects/ewuikit/demo/tailwindDemo` | 计数器、调色板、渐变、阴影、hover/active/disabled 状态、浅色/深色主题 |
| `widgetGallery` | `projects/ewuikit/demo/widgetGallery` | 核心 Widget++ 控件总览 |
| `widgetLab` | `projects/ewuikit/demo/widgetLab` | 22 个核心控件：按字母排序的侧栏、实时预览、代码示例、属性 / 样式 / 事件 / 组合说明手风琴、可滚动详情页、组合工作台 |
| `markdownDemo` | `projects/ewuikit/demo/markdownDemo` | 完整 Markdown 渲染：标题、列表、表格、代码、图片、SVG 流程图、数学公式 |
| `ewuiKitDemo` | `projects/ewuikit/demo/ewuiKitDemo` | 四大分类的全部 59 个 EWUI Kit 组件（第 36 章） |

构建并验证：

```sh
make -C projects/ewuikit/libs/ewuikit ARCH=aarch64 HW=virt test-style
make -C porting.qemu/system ARCH=aarch64 x -j8
make -C projects/ewuikit ARCH=aarch64 HW=virt     # EWUI 工具包 + 全部 5 个 demo
# 之后启动 QEMU，从 xapps 打开应用，或在 xterm 中运行：
#   /apps/widgetLab/widgetLab
#   /apps/widgetGallery/widgetGallery
#   /apps/ewuiKitDemo/ewuiKitDemo
#   /apps/markdownDemo/markdownDemo
#   /apps/tailwindDemo/tailwindDemo
```

开发时 widgetLab 的详情页是很好的实时参考：左侧选中一个控件，右侧即可查看
**代码示例**、**支持的属性**、**支持的样式**、**支持的事件**、**组合使用说明**。

---

## 35.10 测试与排错

- **主机端样式测试**：
  `make -C projects/ewuikit/libs/ewuikit ARCH=aarch64 HW=virt test-style` 输出
  `WIDGET_STYLE_OK`。
- **交叉构建**：`make -C porting.qemu/system ARCH=aarch64 x -j8` 构建系统 SDK
  （含原版 widget++）；`make -C projects/ewuikit ARCH=aarch64 HW=virt` 构建
  `libewuikit.a` 与 5 个 demo。`system/xwin/libs/widget++` 与 master 完全一致
  （`git diff master -- system/xwin/libs/widget++` 为空）。
- **QEMU**：运行标准桌面镜像（`porting.qemu/system/root.img`），从 `xapps` /
  `xterm` 启动应用；路径为 `/apps/<task>/<task>`。
- **切换页面后出现旧像素残留**：替换内容前先 `scroll->clearContent()`；发生结构
  变化后调用 `root->markFull()`。
- **flex 行中的控件平分了剩余宽度**：给每个子控件显式的 `w-[...]`、`flex-1`
  或包装盒；不要依赖固有宽度。
- **`layoutStyled` 不生效**：只有子树中存在 class 时才启用样式布局；显式给容器
  设置 class（`flex flex-col gap-3 p-4 w-full`）。
- **滚动页面空白区域不重绘**：内容列本身是透明的，`ScrollView` 裁剪子控件，页面
  背景来自根容器。替换页面后调用 `markFull()`。
- **带样式的 `LabelButton` 中文不显示**：其主题字体可能缺少 CJK 字形；使用
  `XTheme::dup()` 换成 `system-cn`，或用 `Kit::text()`/`RichText` 绘制。
- **打开着的浮层控件被销毁**：析构函数中应调用 `host->removeOverlay(this)`
  （参考 `DialogBox`/`Sheet`）。
- **`Container::clear()` 会删除子控件**：不要在清空后继续使用旧的子控件指针；
  重新构建整棵子树。
- **坐标空间**：`ev->value.mouse.x/y` 是屏幕坐标；用 `getInsidePos()` 转局部
  坐标，受保护的 `area` 是局部坐标；`getRootArea(false)` 得到根坐标。

继续阅读 [第 36 章](36-ewui-kit.zh.md)了解 EWUI Kit 组件。
