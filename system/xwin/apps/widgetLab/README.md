# Widget Lab：Widget++ 控件展示与开发教程

Widget Lab 是一个完整的原生 Widget++ 示例应用，用来：

- **浏览控件列表**：左侧按字母顺序列出全部示例控件，右侧显示当前控件的信息；
- **查看实时效果**：每个控件页面都有一张真正可交互的预览卡片；
- **查看编程代码**：每页给出一段可以直接复制使用的 C++ 代码；
- **阅读控件说明**：右侧可滚动查看，用 `Accordion` 折叠面板竖排展示 **支持的属性**、**支持的样式**、**支持的事件** 和 **组合使用说明**；
- **学习多控件组合**：最后提供一个 `Composite Demo`（复合工作台）案例，把 15+ 个控件组合成一个可交互的任务看板。

整个应用只依赖 `libwidget++` 和 EwokOS XWin，界面全部由 [`Widget/Ewui.h`](../../libs/widget++/include/Widget/Ewui.h) 的 EWUI 风格构建器和 Tailwind 工具类开发，不需要 QuickJS、HTML 或任何外部样式表。

---

## 1. 界面结构

```
┌────────────────────────────────────────────────────────────────┐
│  Widget Lab                                                    │
├───────────────┬────────────────────────────────────────────────┤
│  W  Widget Lab│ [01] Accordion                    Tailwind CSS │  ← 编号 + 名称/摘要 + 标签
│     ++ Tail.. │                                                │
│ ┌───────────┐ │  LIVE PREVIEW                         Accordion│
│ │ Accordion │ │  ┌──────────────────────────────────────────┐  │
│ │ Avatar    │ │  │             实时预览卡片（可交互）       │  │
│ │ Button    │ │  └──────────────────────────────────────────┘  │
│ │ ...       │ │  ┌──────────────────────────────────────────┐  │
│ │ Toolbar   │ │  │ 代码示例                                  │  │
│ └───────────┘ │  │   C++ 代码（深色框，可滚动）             │  │
│               │  └──────────────────────────────────────────┘  │
│ 22 widgets ·  │  ┌──────────────────────────────────────────┐  │
│ click to...   │  │ 支持的属性 v                             │  │  ← Accordion 竖排折叠面板
│               │  ├──────────────────────────────────────────┤  │
│               │  │ 支持的样式 v                             │  │
│               │  ├──────────────────────────────────────────┤  │
│               │  │ 支持的事件 v                             │  │
│               │  ├──────────────────────────────────────────┤  │
│               │  │ 组合使用说明 v                           │  │
│               │  └──────────────────────────────────────────┘  │
│               │                    ▐ ← 可滚动区域 + 滚动条     │
└───────────────┴────────────────────────────────────────────────┘
```

- 左侧的控件条目按名称 **A → Z 排序**（运行时用 `lessAlpha()` 排序，`Composite Demo` 作为组合案例固定放在最后）；
- 右侧详情页顶部展示序号（`01`…`22`）、控件名、英文摘要和 `Tailwind CSS` 标签；
- 详情页整体放在可滚动的 `ScrollView` 中：**鼠标滚轮**、**在空白/卡片区域按住拖动**、**拖拽右侧滚动条** 均可上下浏览；
- 预览卡片与代码框下方用 `Accordion` 竖排四个折叠面板，各自用不同色系的小标题区分，点击标题即可展开/收起：
  - **支持的属性**（indigo）——控件公开的 setter/getter 与构造参数；
  - **支持的样式**（sky）——可用的 Tailwind 类与状态变体；
  - **支持的事件**（emerald）——回调、鼠标/键盘交互行为；
  - **组合使用说明**（amber）——与其他控件如何搭配、常见场景与注意事项。
- 四个面板默认全部展开；折叠/展开后页面高度自动重新计算，滚动范围与滚动条滑块同步更新；
- 代码框和信息卡内部的 `RichText` 也各自支持滚轮滚动（`Text` 继承自 `Scrollable`）。

---

## 2. 目录结构

```
system/xwin/apps/widgetLab/
├── widgetLab.cc      # 应用全部代码：RichText、NavList、预览、文档页、组合案例、main
├── Makefile          # 构建脚本，安装到 rootfs/apps/widgetLab
├── res/icon.png      # 应用图标（xapps 列表显示）
├── aarch64/          # 构建中间文件（忽略）
└── README.md         # 本文档
```

依赖的库：

| 库 | 用途 |
| --- | --- |
| `libwidget++` | 控件、Tailwind 样式引擎、EWUI 构建器 |
| `libx++` / `libx` | 窗口、事件循环（`X`、`WidgetWin`、`widgetXRun`） |
| `libgraph` | 字体、图形绘制（`graph_draw_unicode_font`、`graph_fill_round` 等） |
| `libcxx` / `libewokstl` | 标准 C++ 容器与字符串 |

---

## 3. 构建与运行

### 3.1 在开发机上先构建依赖库

```sh
make -C system/xwin/libs/widget++ ARCH=aarch64 HW=virt
```

（可选）运行主机端样式解析测试：

```sh
make -C system/xwin/libs/widget++ ARCH=aarch64 HW=virt test-style
# 输出 WIDGET_STYLE_OK
```

### 3.2 单独构建 Widget Lab

```sh
make -C system/xwin/apps/widgetLab ARCH=aarch64 HW=virt
```

产物会安装到 `system/build_aarch64/virt/rootfs/apps/widgetLab/widgetLab`。

### 3.3 构建完整 QEMU X 根文件系统

```sh
make -C porting.qemu/system ARCH=aarch64 x -j8
```

这会重新构建 `widget++` 与所有 X 应用并安装到 `porting.qemu/system/build_aarch64`。由于 `xapps` 是动态扫描 `/apps` 目录，`widgetLab` 会自动出现在应用列表里。

### 3.4 运行

在 QEMU 的 X 桌面中，可以从 `xapps` 应用列表点击 **widgetLab** 图标，或者在 `xterm` 中直接运行：

```sh
/apps/widgetLab/widgetLab
```

窗口大小为 `1200×840`（`X::hidpiSize(600) x X::hidpiSize(420)`），每秒约 60 次定时器刷新（`win.setTimer(16)`），用于 Toast 自动消失和状态重绘。

---

## 4. 代码结构解析

`widgetLab.cc` 自上而下分成五个部分：

1. **`RichText`**：样式化多行文本，用于绘制代码框、中文教程与信息卡；
2. **`NavList`**：继承 `List` 的侧边栏导航；
3. **helper 与 `previewXxx()`**：每个控件的实时预览构造函数；
4. **`DocPage pages[]` + `showDocPage()`**：控件文档数据表与详情页渲染；
5. **`showComposite()` + `main()`**：多控件组合案例与窗口入口。

### 4.1 `RichText`：带样式的多行文本

`Widget++` 自带的 `Label` 只支持单行；代码框和信息卡需要按 `\n` 自动换行并滚动，所以 Widget Lab 定义了一个轻量的 `RichText : public Text`：

```cpp
class RichText: public Text {
    font_t* textFont;
public:
    RichText(const string& text = "", const char* fontName = NULL) : textFont(NULL) {
        if(fontName != NULL && *fontName != 0)
            textFont = font_new(fontName, true);
        setText(text);
    }
    ...
    void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override {
        if(hasStyle())
            paintStyle(g, theme, r, false);     // 背景、圆角、边框、阴影、内边距
        ...
        graph_draw_unicode_font(g, ..., c, ft, size, color, &w, &h);
        ...
        pageSize = shown;
        updateScroller();
    }
};
```

要点：

- `paintStyle()` 绘制 Tailwind 背景/圆角/边框/内边距；没有背景类时保持透明，直接透出卡片底色；
- `computedStyle()` 提供 `fontSize`、`color`、`opacity`、`bold`、`lineHeight` 与四边内边距（`ControlUtil::insetLeft/Right/Top/Bottom`）；
- `font-semibold` / `font-bold` 通过字符横向重绘 1px 模拟粗体；
- `leading-*` 可覆盖行高（默认 `size + 3`）；
- 逐字符计算宽度，遇到 `\n` 或超出可用宽度自动换行，超出可用高度停止，并调用 `updateScroller()` 支持滚动；
- 构造函数第二个参数可以指定字体名，例如 `"system-cn"`（安装于 `/usr/system/fonts/system-cn.ttf`），用于正确显示中文标题、教程与信息卡；
- 代码块使用 `text-sm` + `slate-100` 文字，标题使用 `text-xs font-semibold`。

### 4.2 `NavList`：继承 `List` 的侧边栏

`NavList` 是最小的自定义控件示例：继承 `List`，覆盖三个虚函数即可：

```cpp
class NavList: public List {
    vector<string> names;
    std::function<void(int)> onPick;
protected:
    void drawBG(graph_t* g, XTheme* theme, const grect_t& r) override { ... }
    void drawItem(graph_t* g, XTheme* theme, int32_t index, const grect_t& r) override { ... }
    void onSelect(int sel) override { if(onPick) onPick(sel); }
public:
    NavList() { setItemSize(30); }
    void setNames(const vector<string>& list) { ... }
    void setOnPick(const std::function<void(int)>& fn) { onPick = fn; }
};
```

- `drawBG()` 优先使用 Tailwind 样式（`paintStyle`），绘制圆角白色背景；
- `drawItem()` 自己绘制选中高亮（`graph_fill_round`，indigo 圆角胶囊）和文字；
- `onSelect()` 把选中索引通过 `onPick` 回调抛给 `main()`；
- 因为继承 `List`，鼠标滚轮、拖拽滚动、点击命中全部沿用 `List` 的内置行为；
- 侧边栏整体由 Tailwind 构建：品牌头部（渐变图标 + 标题/副标题）、列表区域（`flex-1`）和底部提示行（`22 widgets · A-Z`）。

### 4.3 `ScrollView` 与 `SectionItem`：可滚动详情区 + Accordion 折叠面板

#### `ScrollView`

`ScrollView` 定义在 `widgetLab.cc` 中，继承 `Container`，是一个固定视口的纵向滚动容器：

- `setType(Container::FIXED)`：`Container::layout()` 不再自动布局其子控件，而是进入 `onLayout()`，由 `ScrollView` 自己把唯一的内容容器放到 `(0, -scrollY)`，宽为 `area.w - 14`（右侧为滚动条留白），高为内容总高度 `contentHeight`；
- `setClipChildren(true)`：让 Widget++ 在重绘子控件时把绘制裁剪到本视口矩形内（见下方「Widget++ 裁剪支持」）；
- `setContent(widget)` / `clearContent()` / `setContentHeight(h)`：挂载内容、重置状态、更新内容高度并钳制滚动位置；
- 交互（`onEvent()`）：

  | 操作 | 行为 |
  | --- | --- |
  | 滚轮 | 指针对在视口内且 `MOUSE_STATE_MOVE` + `SCROLL_UP/DOWN` 时，按 `scrollStep`（56px）滚动 |
  | 拖动内容 | 在未被下级控件消费的 `DOWN` 处开始追踪，`DRAG` 时按指针位移 1:1 滚动（`scrollTo(dragStartScroll - dy)`） |
  | 滚动条 | 在右侧 14px 热区内按下：落在滑块上则记住抓取偏移，否则以滑块中心跳到指针位置；拖动时按轨道比例映射到 `scrollY` |
  | 其他事件 | 原样交给 `Container::onEvent()` 派发给内部控件（预览、按钮、Accordion 等） |

- 绘制（`onRepaint()`）：`paintStyle()` 之后，当 `contentHeight > area.h` 时绘制 6px 圆角滚动条（轨道 `slate-200`、滑块 `slate-400`），滑块高度按 `视口/内容` 比例计算，最小 32px；
- 每次滚动或内容高度变化后调用 `root->markFull()` 触发整窗重绘，避免裁剪移动后残留旧像素。

`ScrollView` 需要 Widget++ 的最小裁剪支持（已加入 `libwidget++`）：

- `Widget` 新增受保护的 `paintClip` / `hasPaintClip`：`Widget::repaint()` 将绘制裁剪到 `area ∩ paintClip`；
- `Container` 新增 `setClipChildren(bool)`：开启后 `repaintChild()` 把当前容器的可见矩形写入每个子控件的 `paintClip`，并沿容器树继续向下传递；
- `Widget::paintStyle()` 的复杂绘制路径（阴影、渐变、变换）在取 `father` 区域时与父级裁剪区域求交，保证带阴影的卡片滚出视口时不会溢出到外部。

#### `SectionItem`

信息区的四个折叠面板由 `SectionItem : public AccordionItem` 生成：

```cpp
class SectionItem: public AccordionItem {
    int32_t bodyHeight;
    void ensureHeaderTheme(XTheme* theme) {          // 首次绘制时给标题按钮换 CJK 字体
        ...
        XTheme* copy = XTheme::dup(theme);
        copy->setFont("system-cn", copy->basic.fontSize);
        getHeaderButton()->dupTheme(copy);
        delete copy;
    }
public:
    SectionItem(const string& value, const string& title,
                const char* headerClass, const char* bodyText)
            : AccordionItem(value, title) {
        bodyHeight = sectionBodyHeight(bodyText);
        setHeaderHeight(SECTION_HEADER_H);           // 32 = h-8
        setContentHeight(bodyHeight);
        getHeaderButton()->setClass(headerClass);    // Tailwind 标题卡样式
        getBody()->setClass("w-full pt-1");
        RichText* body = new RichText(bodyText, "system-cn");
        body->setClass("w-full h-full text-sm text-slate-600 px-4 py-2 rounded-xl bg-white border border-slate-200");
        setContent(body);
    }
    int32_t itemHeight() const {
        return SECTION_HEADER_H + (isExpanded() ? bodyHeight : 0);
    }
protected:
    void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override {
        Blank::onRepaint(g, theme, r);
        ensureHeaderTheme(theme);                    // 首帧设置私有 CJK 主题
    }
};
```

要点：

- `AccordionItem` 自带 `LabelButton` 标题按钮并负责展开/收起状态、`v`/`>` 指示符和 `onChange`；但其默认使用主题字体 `system`，不含中文字形，因此 `SectionItem` 在首帧重绘时通过 `XTheme::dup()` + `setFont("system-cn", ...)` 给标题按钮设置私有主题，使中文标题正常显示；
- 标题按钮的 Tailwind 类为 `h-8 px-4 rounded-xl bg-white border border-slate-200 text-sm font-semibold text-left hover:bg-slate-50 aria-expanded:bg-slate-50` 加各自的强调色（`text-indigo-500` / `text-sky-600` / `text-emerald-600` / `text-amber-600`）；`aria-expanded:` 变体会在展开时给标题加浅底色；
- 内容正文 `RichText` 使用 `system-cn` 字体，卡片样式 `rounded-xl bg-white border`；`getBody()->setClass("w-full pt-1")` 在标题与正文卡片之间留出 4px 间隙；
- `sectionBodyHeight()` 通过 `wrappedLines()` 估算换行后的行数（14px 中文按 14px、ASCII 按 7px 计算，每行宽 820px），`行数 × 17 + 28` 即为内容区高度，保证 `AccordionItem` 的固定高度与正文完整显示匹配。

### 4.4 `DocPage` 数据表

每个控件页是一条 `DocPage`：

```cpp
struct DocPage {
    const char* name;       // 侧栏显示名，也是页面标题
    const char* summary;    // 页面副标题
    const char* code;       // 展示在深色代码框里的 C++ 代码
    const char* props;      // 支持的属性
    const char* styles;     // 支持的样式
    const char* events;     // 支持的事件
    const char* compose;    // 组合使用说明
    Element (*preview)();   // 返回实时预览控件的工厂函数
};
```

`pages[]` 包含 22 个控件（源文件顺序与运行时排序结果一致，均为字母顺序）：

| # | 页面 | 分类 | 预览演示内容 |
| --- | --- | --- | --- |
| 1 | `Accordion` | 布局 | 多节手风琴，`setExpanded` 默认展开第一节 |
| 2 | `Avatar` | 展示 | `AvatarGroup` + 彩色首字母头像 |
| 3 | `Button` | 交互 | Primary（hover/active）、Disabled、Selected 按钮 |
| 4 | `Canvas` | 绘制 | `setPainter` 回调内用 `graph_*` 绘制 |
| 5 | `Checkbox` | 选择 | 选中、未选中、半选（indeterminate） |
| 6 | `Collapsible` | 布局 | header 按钮 + `setContent` 展开/收起 |
| 7 | `EditLine` | 输入 | placeholder、maxLength、`onSubmit` |
| 8 | `Label` | 文本 | `text_2xl` / `font_bold` / `text_color` / `text_left` 排版 |
| 9 | `Link` | 导航 | 可点击的文字链接（打开 `href` 或回调） |
| 10 | `Markdown` | 文档 | 13px 小型 Markdown 文档预览（标题、强调、行内代码、任务列表、行内/块级公式），预览卡片高 320px 完整展示 |
| 11 | `NumberInput` | 输入 | `numberInput(6, 0, 10, 1)` 加减步进 |
| 12 | `OtpInput` | 输入 | 6 位验证码输入格 |
| 13 | `Pagination` | 导航 | 10 页、当前第 3 页、省略号与上一页/下一页 |
| 14 | `Progress` | 反馈 | 62% 进度条 + `setIndicatorClass` 指示条 |
| 15 | `RadioGroup` | 选择 | 互斥单选与键盘方向切换 |
| 16 | `Slider` | 输入 | 水平滑块（`Slider(true)`、`setRange`、`setValue`） |
| 17 | `SwitchButton` | 选择 | `checked:bg-indigo-500` 轨道样式与滑块 |
| 18 | `Tabs` | 导航 | 三个 Tab，`selected:` 样式与 `setSelected` |
| 19 | `TitleBar` | 布局 | 主标题 + 副标题的标题栏 |
| 20 | `Toast` | 反馈 | emerald 提示条 |
| 21 | `ToggleGroup` | 选择 | `pressed:` 状态按压缩放 |
| 22 | `Toolbar` | 布局 | 工具栏 + `ToolbarSeparator` + Toggle |

第 23 项 `Composite Demo` 不是单个控件，见第 6 节。

### 4.5 `showDocPage()`：渲染一页文档

```cpp
static void showDocPage(ScrollView* scroll, const DocPage& page, int index, int total) {
    scroll->clearContent();                            // 1. 清空内容并重置滚动

    Element contentEl = div().flex().flex_col().gap_2().w_full();

    // 2. 顶部信息条：序号 chip + 名称/摘要 + 标签
    Element chip = div().w_10().h_10().rounded_xl().bg("indigo-50")
        .flex().items_center().justify_center();
    chip.child(label(idx).w_full().h_full().text_base().font_bold().text_color("indigo-600"));
    ...
    Element header = div().flex().flex_row().items_center().gap_3().px_4().h_16().rounded_2xl()
        .bg("white").border().border_color("slate-200").shadow_sm().w_full();
    header.children(chip, titleCol, tag);

    // 3. 预览卡片 + 代码卡片（与之前相同，宽 w-full）
    ...

    // 4. 四个 Accordion 面板（默认全部展开）
    Element accordionEl = Ewok::accordion().flex().flex_col().gap_2().w_full();
    Accordion* accordion = accordionEl.widgetAs<Accordion>();
    accordion->setMultiple(true);
    ...
    SectionItem* sections[4];
    for(int i = 0; i < 4; i++) {
        sections[i] = new SectionItem(values[i], titles[i], cls.c_str(), bodies[i]);
        accordionEl.child(Element(sections[i]));
        sections[i]->setExpanded(true);
        accordionH += sections[i]->itemHeight() + (i > 0 ? 8 : 0);
    }
    const int32_t fixedH = 64 + 160 + 192 + 3 * 8;  /* header, preview, code + gaps */
    accordion->setOnChange([sections, scroll, fixedH](const std::vector<string>&) {
        int32_t h = 0;
        for(int i = 0; i < 4; i++)
            h += sections[i]->itemHeight() + (i > 0 ? 8 : 0);
        scroll->setContentHeight(fixedH + h);          // 5. 展开/收起后重算内容高度
    });

    contentEl.children(header, previewCard, codeCard, accordionEl);
    scroll->setContent(contentEl.release());           // 6. 挂载内容
    scroll->setContentHeight(fixedH + accordionH);     // 7. 设置总高度（超出视口即可滚动）
    scroll->layout();
    scroll->update();
    if(RootWidget* root = scroll->getRoot())
        root->markFull();                              // 8. 整窗刷新
}
```

布局说明：

| 区域 | 高度 |
| --- | --- |
| 顶部信息条 | `h-16` (64) |
| 预览卡片 | `h-40` (160) |
| 代码卡片 | `h-48` (192) |
| 间距 | 3 × `gap-2` = 24 → `fixedH = 440` |
| 四个 Accordion 面板 | 动态：`Σ(header 32 + expanded ? bodyHeight : 0) + 3×8` |
| 内容总高度 | `fixedH + accordionH`，超过视口（808）时出现滚动条 |

### 4.6 主入口 `main()`

```cpp
const size_t pageCount = sizeof(pages) / sizeof(pages[0]);
vector<const DocPage*> order;
for(size_t i = 0; i < pageCount; i++)
    order.push_back(&pages[i]);
std::sort(order.begin(), order.end(), lessAlpha);      // 按 name 字母排序

...

ScrollView* scroll = new ScrollView();                 // 右侧可滚动详情区
Element detailEl(scroll);
detailEl.flex_1().h_full();
view.children(sidebar, detailEl);

nav->setOnPick([scroll, order, pageCount](int index) {
    if(index >= 0 && (size_t)index < pageCount)
        showDocPage(scroll, *order[(size_t)index], index, (int)pageCount);
    else if((size_t)index == pageCount)
        showComposite(scroll);
});
```

`lessAlpha()` 逐字符忽略大小写比较控件名，保证侧栏列表始终按字母顺序展示；`showDocPage` 接收排序后的索引用于页面编号 chip（`01`…`22`）。

---

## 5. 开发教程：新增一个 Widget 展示页

下面以新增一个自定义控件页面为例，完整走一遍流程。假设要在 `Widget++` 中新增控件 `Badge`，或者给现有控件补一页示例，都可以照此操作。

### Step 1：确认控件与头文件

新控件需要：

- 头文件放在 `system/xwin/libs/widget++/include/Widget/<Name>.h`；
- 源文件放在 `src/Widget/<Name>.cc`，并在 `system/xwin/libs/widget++/Makefile` 的 `OBJS` 中登记；
- 如需 EWUI 风格工厂，在 `include/Widget/Ewui.h` 中加一个 `inline Element xxx(...)` 工厂（参考 `checkbox()`、`progress()` 的写法）；
- 如果控件支持 Tailwind 样式，在 `onRepaint()` 里判断 `hasStyle()` 并调用 `paintStyle()`；布局由 `Container` 统一处理时只需从 `Container` 继承。

### Step 2：写一个 `previewXxx()` 预览函数

预览函数必须返回一个自包含的 `Element`，并且要显式给定高度（预览主体可用高度约 112px，父容器是 `flex_row items_center justify_center`）：

```cpp
static Element previewBadge() {
    Element row = div().flex().flex_row().gap_2().items_center().w_full().h_10().justify_center();
    Element a = Ewok::badge("New").w_16().h_6().rounded_full()
        .bg("indigo-500").text_color("white").text_sm();
    Element b = Ewok::badge("Beta").w_16().h_6().rounded_full()
        .bg("amber-100").text_color("amber-700").text_sm();
    row.children(a, b);
    return row;
}
```

常用技巧：

- 多控件并排时用 `div().flex().flex_row()`（注意 `flex()` 默认列向）；
- 固定容器宽度优先用 `w_64` / `w_80` 这类已生成的类；如果某个任意的 `w-XX` 没有生成宏方法，使用 `.raw_class("w-80")` 直接传 Tailwind 类名；
- 需要拿到控件指针做编程设置时，用 `widgetAs<T>()`：

  ```cpp
  Element p = Ewok::progress(62).w_full().h_4().rounded_full().bg("slate-200");
  p.widgetAs<Progress>()->setIndicatorClass("bg-indigo-500 rounded-full");
  ```

- 需要订阅事件时，在构建阶段捕获控件指针：

  ```cpp
  Element t = Ewok::tabs().flex().flex_row().gap_2().w_full().h_10();
  ...
  Tabs* tabsW = t.widgetAs<Tabs>();
  tabsW->setSelected(0);
  ```

  **注意**：构建阶段 `Element` 仍然是占位句柄，`widgetAs<T>()` 返回的裸指针要在 `child()`/`children()` 之后一直有效，因为底层控件生命周期由容器持有。

### Step 3：在 `pages[]` 中添加一条记录

按字母顺序插入，注意 `preview` 函数要在 `pages[]` 之前声明：

```cpp
{"Badge", "Small status labels",
R"CPP(Element b = Ewok::badge("New")
    .w_16().h_6().rounded_full()
    .bg("indigo-500").text_color("white").text_sm());)CPP",
"- Ewok::badge(text)：标签文字\n"
"- setText(text) / getText()\n"
"- setTone(enum)：语义色枚举",
"- rounded_full 做胶囊外观\n"
"- bg / text_color 区分语义色\n"
"- text_xs / text_sm 控制字号",
"- 无事件回调，仅作展示\n"
"- 文本变化调用 setText() 自动重绘",
"- 与 Avatar / Label 放在 flex_row 中\n"
"- 放在卡片标题右侧显示状态\n"
"- 与 Toast 组合表示操作结果",
previewBadge},
```

要点：

- `name` 会直接成为侧栏文字和详情页标题，也会参与字母排序，所以**命名要与控件类名一致**；
- `code` 使用原始字符串 `R"CPP(...)CPP"`，避免转义引号；属性/样式/事件/组合四段用 `\n` 分行，每行建议以 `- ` 开头；
- 新增页面后，`main()` 中的 `names` 列表通过遍历 `pages[]` 自动生成并排序，无需其他改动；
- 若想在最后追加新的组合案例，在 `showComposite` 旁边写 `showXxx()`，并在 `nav->setOnPick` 的分支里增加一个索引即可（当前判断逻辑是 `index == pages 数量` 时打开 Composite）。

### Step 4：重新构建并验证

```sh
make -C system/xwin/libs/widget++ ARCH=aarch64 HW=virt
make -C system/xwin/apps/widgetLab ARCH=aarch64 HW=virt
make -C porting.qemu/system ARCH=aarch64 x -j8
```

### 编写新控件页面时的注意事项

1. **高度必须显式**：预览主体只有约 112px 可用高度，`Label`/`Button`/`EditLine` 等都应写 `h_10` 之类的固定高度，复杂预览（如 Collapsible）控制在 100px 以内；
2. **`w-full` 用于父容器内撑满**：在 `previewBody` 里如果要让进度条、Tabs、OtpInput 占满宽度，使用 `w_full()`；
3. **信息卡内容长度**：折叠面板正文高度由 `wrappedLines()` 自动估算（每行 820px、`text-sm`），无需手工指定高度，但建议每段保持 4–6 行、每行不超过视口宽度；
4. **状态样式写法**：`hover([](Tw& s) { s.bg("indigo-400"); })`、`checked:bg-indigo-500`（直接写类名字符串也行，`Style::resolve` 会按状态解析）；
5. **`markFull()`**：`showDocPage` 末尾调用 `root->markFull()` 是为了在页面切换后整窗刷新，避免旧页面残影；
6. **中文字体**：默认主题字体 `system` 不含中文字形，中文文本要像 `sectionCard` 和代码标题那样用 `RichText` 并指定 `"system-cn"`；纯英文 UI 文字继续用 `label()`；
7. **代码/信息框滚动**：`RichText` 继承自 `Text`，自带滚动条；若需要显示很长的代码，直接增加字符串内容即可。

---

## 6. 复合案例：`Composite Demo` 工作台

`showComposite()` 演示如何把多个控件组合成一个完整、可交互的任务看板。

### 6.1 布局树

```
detail (flex_col gap_2)
├── TitleBar             "Widget Lab Workspace" / "Composite workspace demo"
├── Tabs                 Workspace | Tasks | Settings
├── mainRow (flex_row gap_3 flex_1)
│   ├── leftCol (flex_col gap_6 flex_1)
│   │   ├── formCard (flex_col gap_2 p_4 rounded-2xl white shadow-lg)
│   │   │   ├── Label           "New task"
│   │   │   ├── EditLine        标题输入（placeholder "Task title..."）
│   │   │   ├── rowA (flex_row gap_2 h_10)
│   │   │   │   ├── NumberInput 优先级数字（0..8）
│   │   │   │   └── OtpInput    4 位验证码格
│   │   │   ├── Checkbox        "Notify team"（默认勾选）
│   │   │   ├── RadioGroup      Low | Med | High（默认 Med）
│   │   │   ├── Label           表单提示
│   │   │   ├── buttonsRow      Add task（primary） | Clear
│   │   │   └── ToastStack      最多 3 条 Toast
│   │   └── progressCard
│   │       ├── Label           "Sprint progress"
│   │       └── Progress        初始 35%
│   └── rightCol (flex_col flex_1)
│       └── tasksCard (flex_col gap_3 p_4 rounded-2xl white shadow-lg)
│           ├── profileRow      Avatar（首字母 M）+ "Misa Chen · Sprint board"
│           ├── Label           statusEl："Viewing: Workspace · ready"
│           ├── Container       taskList：3 个初始 Checkbox 任务
│           └── Pagination      5 页、当前第 2 页
```

### 6.2 控件之间的状态联动

所有联动都通过回调函数完成，没有额外的状态库：

| 触发 | 回调 | 效果 |
| --- | --- | --- |
| 点击任一 Tab | `tabsW->setOnChange` | `setSelected(index)` + 更新 `statusEl` 为 `Viewing: Tasks` 等 |
| 点击页码 / 上一页 / 下一页 | `paginationW->setOnChange` | 更新 `statusEl` 为 `Last action: switched to page N` |
| 点击 `Add task` 且标题为空 | `addBtn.on_click` | `statusEl` 显示校验失败，`ToastStack::push` 弹出 amber Toast `Please enter a task title.` |
| 点击 `Add task` 且标题非空 | `addBtn.on_click` | 动态 `new Checkbox(title)` 并 `taskList->add()`、`layout()`、`update()`；`Progress::setValue(value + 8)`；弹出 emerald Toast；清空输入框 |
| 点击 `Clear` | `clearBtn.on_click` | 清空输入框，弹出 slate Toast，更新状态文本 |
| Toast 存活时间到期 / 被点击 | 窗口 16 ms 定时器 + `Toast` 内部计时 | 自动从 `ToastStack` 移除（`limit=3`，超出时隐藏最旧） |

### 6.3 动态添加任务的代码要点

```cpp
addBtn.on_click([titleEdit, statusLabel, taskList, progress, toastStack]() {
    string title = titleEdit->getContent();
    if(title.empty()) {
        statusLabel->setLabel("Last action: validation failed");
        pushToast(toastStack, "Please enter a task title.", "bg-amber-500");
        return;
    }
    Checkbox* task = new Checkbox(title);
    task->setClass("w-full h-8 text-sm text-slate-700");
    taskList->add(task);
    taskList->layout();
    taskList->update();
    float next = progress->getValue() + 8.0f;
    if(next > 100.0f) next = 100.0f;
    progress->setValue(next);
    pushToast(toastStack, "Task added: " + title, "bg-emerald-500");
    statusLabel->setLabel("Last action: task added");
    titleEdit->setContent("");
    titleEdit->update();
});
```

注意：

- **Lambda 捕获裸指针**（`titleEdit`、`statusLabel`、`taskList`、`progress`、`toastStack`），这些都是由容器树持有生命周期、不会在页面存活期间销毁的控件；`titleEl`、`statusEl` 等 `Element` 本地变量只在构建时用来取指针；
- **动态增删子控件后必须调用 `layout()` + `update()`**，否则新 Checkbox 不会排版；
- `pushToast()` 是对 `ToastStack::push()` 的封装，统一套上 `h-6 rounded-lg px-3 text-sm text-white` 加语义色类，并重新 `layout()/update()`；
- 输入框内容变化时不需要手动刷新状态，`EditLine::getContent()` 在点击回调里实时读取即可。

### 6.4 `styleNumberInput()`：对复合控件内部子控件设置样式

`NumberInput` 是「减号按钮 + 输入框 + 加号按钮」的复合控件，内部子控件通过访问器拿到后单独设置 Tailwind 类：

```cpp
static void styleNumberInput(NumberInput* ni) {
    ni->getMinusButton()->setClass("w-10 h-full rounded-l-lg bg-slate-200 text-slate-700");
    ni->getEdit()->setClass("flex-1 h-full bg-white text-slate-800 text-sm px-2 border border-slate-300");
    ni->getPlusButton()->setClass("w-10 h-full rounded-r-lg bg-slate-200 text-slate-700");
}
```

同样的模式也适用于给 `Collapsible` 的 `getHeader()` / `getContent()`、`AccordionItem::setContent()` 设置样式。

### 6.5 把这个模式用在自己的应用里

1. 用 `root().flex()...` 搭建顶层容器；
2. 用 `div().flex().flex_col().gap_N().p_N().rounded_2xl().bg("white").border().border_color("slate-200").shadow_lg()` 作为卡片；
3. 每个交互控件先 `widgetAs<T>()` 取指针，再把回调里需要读写的控件指针捕获进 lambda；
4. 页面切换 / 动态内容变化时 `clear()` → 重新 `children()` → `layout()` → `update()` → `root->markFull()`；
5. 用 `ToastStack` 承担所有操作反馈，避免给每个控件单独做弹窗。

---

## 7. EWUI 风格构建器与 Tailwind 速查

```cpp
#include <Widget/Ewui.h>
using namespace Ewok;

Element view = root().flex().flex_row().p_4().gap_3().size_full().bg("slate-100");
Element ok = button("Save").px_4().py_2().rounded_lg()
    .bg("indigo-500").text_color("white")
    .hover([](Tw& s) { s.bg("indigo-400"); })
    .active([](Tw& s) { s.bg("indigo-600"); })
    .on_click([&] { save(); });
view.child(ok);
win.setRoot(static_cast<RootWidget*>(view.release()));
```

- **工厂**：`div()`、`root()`、`blank()`、`label()`、`button()`、`input()`、`checkbox()`、`radio()`、`radioGroup()`、`toggle()`、`toggleGroup()`、`progress()`、`collapsible()`、`accordion()`、`accordionItem()`、`tabs()`、`tab()`、`avatar()`、`avatarGroup()`、`link()`、`numberInput()`、`otpInput()`、`pagination()`、`toolbar()`、`toolbarGroup()`、`toolbarSeparator()`、`titleBar()`、`toast()`、`toastStack()`、`canvas()`；
- **容器**：`.child(e)`、`.children(a, b, ...)`、`.when(cond, fn)`、`.styled(fn)`；
- **事件**：`.on_click(fn)`、`.disable()` / `.enable()`、`.id(...)`；
- **布局**：`flex`、`flex_row`、`flex_col`、`flex_1`、`flex_wrap`、`items_*`、`justify_*`、`gap_*`、`grid`、`grid_cols(n)`；
- **尺寸**：`w_*`、`h_*`、`size_full`、`min_w_*`、`max_w_*`；
- **外观**：`p_*`、`px_*`、`py_*`、`m_*`、`rounded_*`、`border`、`border_color`、`shadow_*`、`opacity_*`、`bg`、`text_color`、`from`/`via`/`to`（渐变）；
- **字体**：`text_xs` … `text_6xl`、`font_normal` … `font_bold`、`text_left` / `text_center` / `text_right`；
- **状态/响应式**：`hover/active/focus/disabled/dark/checked/indeterminate/selected/expanded/pressed/focus_visible/focus_within/sm/md/lg/xl/xxl`，每个都接受样式闭包，如 `.hover([](Tw& s) { s.bg("blue-600"); })`；
- **颜色辅助**：`rgb(0xRRGGBB)`、`rgba(0xRRGGBBAA)`；
- 任意不在宏列表中的 Tailwind 类可以传给 `.raw_class("...")` 或 `setClass("...")`（如 `text-[10px]`、`h-[14px]`）。

完整样式解析范围见 [`system/xwin/libs/widget++/README.md`](../../libs/widget++/README.md)。

---

## 8. 在 QEMU 中验证

构建镜像并启动带 X 桌面的 QEMU 后，打开 `/apps/widgetLab/widgetLab`，可以按以下清单逐项验证：

1. 侧栏按字母顺序显示 22 个控件（`Accordion` … `Toolbar`）和末尾的 `Composite Demo`；
2. 点击左侧每个条目，确认顶部编号 chip、标题/摘要、`Tailwind CSS` 标签、实时预览卡片、代码卡片以及竖排的四个 Accordion 面板正确渲染；
3. 页面内容超过视口时，右侧出现滚动条；测试滚动方式：
   - 在详情区滚动鼠标滚轮；
   - 在卡片间隙或空白处按住并上下拖动；
   - 拖动右侧滚动条滑块或点击轨道跳转；
4. 点击 Accordion 标题（如「支持的样式」「组合使用说明」）折叠/展开对应面板，确认下方内容上移/下移、滚动条滑块比例随之变化；全部折叠后滚动条消失；
5. 点击侧栏 `Markdown`：预览卡片高 320px，完整显示一个 13px 字号的小型 Markdown 文档（标题、粗斜体、行内代码、任务列表、行内公式 E=mc²、块级分数/根号公式）；窗口变窄或内容更长时仍可在预览内按住拖动滚动；
6. 在 `Button` 页点击 Primary 按钮（无回调，仅 hover/active 视觉）；在 `Checkbox`、`RadioGroup`、`ToggleGroup`、`SwitchButton` 页点击切换状态；
7. 在 `NumberInput` 页点击 `-`/`+`，在 `OtpInput` 页点击输入数字，在 `Pagination` 页翻页，在 `Link` 页点击链接；
8. 在 `Collapsible` 页点击 "Show storage details" 展开/收起；在 `Accordion` 页点击两节标题切换；
9. 进入 `Composite Demo`：
   - 不填标题点击 `Add task` → 出现 amber Toast `Please enter a task title.`，状态文本变为 `Last action: validation failed`；
   - 在标题框输入文字（通过 `xterm`/键盘输入法输入）后点击 `Add task` → 任务列表出现新 Checkbox，进度条 +8，出现 emerald Toast，输入框清空；
   - 点击 `Clear` → 输入框清空并出现 slate Toast；
   - 点击 Tabs 与 Pagination → `Viewing:` / `Last action:` 状态文本更新；
   - Toast 约 3.5 秒后自动消失；连续添加超过 3 条时最早的 Toast 被隐藏。

---

## 9. Markdown 控件使用教程

`Markdown` 是 Widget++ 内置的 Markdown 渲染控件，支持 CommonMark/GFM 语法、
TeX 数学公式、图片与 SVG 流程图，并自带滚动。Widget Lab 的 `Markdown` 页面展示
了一个 13px 字号的小型文档预览（预览卡片高 320px，完整显示全部内容），`markdownDemo` 应用展示了完整效果。

### 9.1 在 Widget Lab 中查看

1. 启动 `/apps/widgetLab/widgetLab`；
2. 点击侧栏 `Markdown`（位于 `Link` 与 `NumberInput` 之间，按字母排序第 10 项）；
3. 预览卡片高 320px，内嵌一个真实的 `Markdown` 控件（13px）：`## Markdown Widget` 标题、**粗体**、*斜体*、`code`、行内公式 $E=mc^2$、任务列表和 `$$\frac{a}{b} + \sqrt{x}$$` 公式全部完整可见；
4. 当窗口变窄、内容变长时预览内会出现滚动条，可按住预览内容向上/向下拖拽（或滚轮）滚动；
5. 下方代码卡片给出最小用法，四个 Accordion 面板列出属性、样式、事件和组合建议。

### 9.2 在自己的应用中使用

步骤：

1. 在应用 `Makefile` 中链接 `libwidget++`（与 `tailwindDemo`/`widgetLab` 相同）；
2. 引入 `#include <Widget/Ewui.h>`（已包含 `Markdown.h`）或 `#include <Widget/Markdown.h>`；
3. 创建控件并设置 Tailwind 类：

```cpp
#include <Widget/Ewui.h>
#include <Widget/Markdown.h>
using namespace Ewok;

string doc = readTextFile(X::getResFullName("demo.md"));
Element mdEl = markdown(doc)
    .flex_1().w_full()
    .bg("white").rounded_2xl().p_6();
Markdown* md = mdEl.widgetAs<Markdown>();
md->setBasePath(resDir);     // 图片 / SVG 相对路径的基准目录
md->setFontSize(15);         // 正文 15px
view.child(mdEl);
```

也可以通过 `auto* md = new Markdown(doc); md->setClass("flex-1 w-full bg-white rounded-2xl p-6");` 直接创建。

4. 动态更新文档：

```cpp
md->setMarkdown(newDoc);     // 重新解析、回到顶部并重绘
```

5. 可选接口：`setBasePath(dir)`（图片/SVG 基准目录）、`setFontSize(px)`、
   `setTextColor(argb)`、`getMarkdown()`、`render()`（宽高或样式变化后强制重排）。

### 9.3 文档语法速查

| 语法 | 写法 | 渲染效果 |
| --- | --- | --- |
| 标题 | `# H1` … `###### H6`、`===` / `---` | 分级字号 + 粗体，`#`/`##` 带下划线 |
| 强调 | `**bold**`、`*italic*`、`***both***`、`~~del~~` | 合成粗体 / 斜切字形 / 删除线 |
| 行内代码 | `` `code` `` | 等宽字体 + 浅灰圆角底 + 粉色文字 |
| 链接 | `[text](url)`、`<https://...>` | 蓝色下划线 |
| 列表 | `- item`、`1. item`、缩进嵌套 | `•` / `–` / `·` 分级符号、编号右对齐 |
| 任务列表 | `- [x] done`、`- [ ] todo` | 13px 圆角复选框（indigo 勾选） |
| 引用 | `> quoted text` | 左侧 indigo 圆角竖条 + 灰色文字 |
| 代码块 | ```` ```cpp ... ``` ```` | 深色 `slate-900` 圆角块 + 语言标签 |
| 表格 | `\| a \| b \|` + 分隔行 | 表头加粗、斑马纹、可对齐 |
| 分隔线 | `---`、`***` | 1px 浅灰横线 |
| 图片 | `![alt](res-name.png)` | 等比缩放居中；失败显示占位框 + alt |
| SVG 文件 | `![flow](flowchart.svg)` | 由 libsvg 矢量渲染 |
| 内联 SVG | ```` ```svg ... ``` ```` 或直接 `<svg>...</svg>` | 直接矢量渲染流程图 |
| 行内公式 | `$E = mc^2$`、`\(a+b\)` | 与文本基线对齐 |
| 块级公式 | `$$ ... $$`、`\[ ... \]`、```` ```math ```` | 居中显示，字号自动加大 |

数学公式由控件内置的 `MarkdownMath` 排版引擎绘制，支持：

- `\frac{a}{b}`、`\dfrac`、`\tfrac`、`\binom{n}{k}`；
- `\sqrt{x}`、`\sqrt[n]{x}`（矢量根号与上划线）；
- 上标 `x^2`、下标 `x_i`、撇号 `f'`；
- `\sum_{i=1}^{n}`、`\prod`、`\lim` 等显示上下限；`\int_0^\infty`、`\oint` 侧标；
- `\left( ... \right)` 自动缩放括号；
- 矩阵：`\begin{matrix}` / `pmatrix` / `bmatrix` / `Bmatrix` / `vmatrix`（`&` 分列、`\\` 换行）；
- 重音：`\vec`、`\bar`、`\overline`、`\underline`、`\hat`、`\tilde`、`\dot`、`\ddot`；
- `\text`、`\mathrm`、`\mathbf`、`\mathit`、`\operatorname`；
- 希腊字母与常用运算符：`\alpha`、`\beta`、`\pi`、`\times`、`\cdot`、`\le`、`\ge`、`\ne`、`\approx`、`\to`、`\Rightarrow`、`\in`、`\subset`、`\infty`、`\partial`、`\nabla`、`\forall`、`\exists`、`\ldots` 等；
- 间距：`\,`、`\:`、`\;`、`\!`、`\quad`、`\qquad`。

### 9.4 图片与 SVG 资源

- 图片路径解析顺序：绝对路径 → `setBasePath()` 目录 → 当前目录 → 应用 `res/` 目录
  （即 `X::getResFullName(name)` 得到的 `/apps/<app>/res/<name>`）；
- 应用 `Makefile` 会把 `res/` 复制到 `/apps/<app>/res/`，图片、`.svg`、`.md`
  都放在这里即可；
- 由于 `libsvg`（plutosvg）不携带字体，SVG 中的文字建议使用 `<path>` 描边字形
  （参见 `markdownDemo/res/flowchart.svg`）或改用位图。

### 9.5 滚动与交互

- 滚轮：每格滚动 56px；
- 拖拽：在控件内按下并拖动，1:1 跟随指针；
- 滚动条：右侧 6px 圆角滑块，可拖动或点击轨道；
- 键盘：点击控件获取焦点后，`↑` / `↓` 滚动 60px、`Space` 翻页、`Home` / `End` 到首尾；
- 内容宽度变化时自动重新排版并钳制滚动位置。

### 9.6 完整示例

完整文档与资源见 `system/xwin/apps/markdownDemo/`：

- `res/demo.md`：覆盖标题、强调、列表、任务、引用、表格、代码块、图片、SVG 流程图与多组数学公式；
- `res/flowchart.svg`：`MARKDOWN → PARSE → LAYOUT → RENDER` 渐变流程图；
- `res/ewok.png`：PNG 图片示例；
- `README.md`：逐节讲解每种语法的用法与实现要点。

---

## 10. 相关文档

- Widget++ Tailwind 样式与 EWUI 构建器说明：[`system/xwin/libs/widget++/README.md`](../../libs/widget++/README.md)
- Tailwind 入门 Demo：`system/xwin/apps/tailwindDemo/`
- Markdown 完整示例：`system/xwin/apps/markdownDemo/`（见其 `README.md`）
- 控件总览应用：`system/xwin/apps/widgetGallery/`
- NSH 元素参考（控件语义对齐来源）：<https://nsh.dev/zh-CN/elements/>
