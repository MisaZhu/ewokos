# 36. EWUI Kit 组件参考与开发教程

> 语言: [English](36-ewui-kit.md) | **中文**

**EWUI Kit** 是构建在 Widget++ 与 EWUI 构建器之上的 Tailwind 风格组件集。
它新增 59 个类，覆盖 EWUI 组件目录中原有 Widget++ 控件尚未提供的全部类别：
基础显示、表单、布局容器、浮层与高级控件。

- 公共头文件：[`projects/ewuikit/libs/ewuikit/include/ewui/Kit.h`](../../projects/ewuikit/libs/ewuikit/include/ewui/Kit.h)
- 公共绘制辅助：[`src/ewui/KitInternal.h`](../../projects/ewuikit/libs/ewuikit/src/KitInternal.h)
- 下拉浮层基础设施：[`src/ewui/KitChoice.h`](../../projects/ewuikit/libs/ewuikit/src/KitChoice.h)
- 实现：`projects/ewuikit/libs/ewuikit/src/KitBasic.cc`、`KitForm.cc`、`KitLayout.cc`
- 展示应用：[`projects/ewuikit/demo/ewuiKitDemo`](../../projects/ewuikit/demo/ewuiKitDemo/README.md)
- 未在本章重复的核心 Widget++ 控件：[第 35 章](35-widget-tailwind.zh.md)

第 35 章中的所有概念（EWUI `Element` 构建器、Tailwind 类、事件路由、
`update()`、`focus()`、浮层）对 EWUI Kit 控件同样适用。

---

## 36.1 所有 EWUI Kit 组件共有的约定

### 文件与编译

Kit 类编译进独立的 `libewuikit.a`（项目 `projects/ewuikit`，库目录 `libs/ewuikit`）。
应用链接 `libewuikit.a`（不链接系统 `libwidget++`，见 `demo/demo.mk`），并包含：

```cpp
#include <ewui/Ewui.h>     // Element 构建器、Label、Button 等
#include <ewui/Kit.h>      // 全部 EWUI Kit 组件
#include <ewui/ScrollView.h>
using namespace Ewok;
```

`Kit.h` 已包含 `<ewui/Widget.h>`、`<ewui/Container.h>`、`<ewui/LabelButton.h>`、
`<ewui/EditLine.h>`、`<ewui/Button.h>` 与 `<ewui/Label.h>`。

### 视觉约定

- 默认配色沿用 Tailwind slate / indigo 调色板，语义强调色（sky、emerald、
  amber、rose、violet）用于状态变体。`KitInternal.h` 中的常量：

  | 角色 | 颜色 |
  | --- | --- |
  | 文字 | `slate-900 0xff0f172a`、正文 `slate-800 0xff1e293b`、次要 `slate-500 0xff64748b`、淡化 `slate-400 0xff94a3b8` |
  | 表面 | 白色 `0xffffffff`、soft `slate-100 0xfff1f5f9`、soft2 `slate-50 0xfff8fafc` |
  | 线条 | `slate-200 0xffe2e8f0` |
  | 主色 | `indigo-500 0xff6366f1`、深色 `indigo-700 0xff4338ca`、浅色 `indigo-50 0xffeef2ff` |
  | 状态 | Sky、Emerald、Amber、Rose（各含深/浅色对）、Violet |

- 文字使用 `system-cn` 字体（Noto Sans SC），覆盖 Latin、中文与常用符号。
  `Editor` 的代码绘制使用同一字形缓存与等宽间距。
- 所有组件在 `hasStyle()` 为真时先调用 `paintStyle(g, theme, r, false)`，只有当
  样式里没有 `background` 时才绘制默认背景。因此可以用
  `setClass("bg-white rounded-xl border border-slate-200")` 或任意 Tailwind 工具类
  覆盖内置外观。
- 大多数叶子控件在构造函数中设置 `alpha = true`，让父控件在圆角与纯文字区域
  下方负责重绘。
- 状态变化调用 `update()` 标记控件脏；容器的结构变化还会调用 `layout()`。

### 交互约定

| 事件模式 | 处理位置 |
| --- | --- |
| 点击 | `onMouse()` 的 `MOUSE_STATE_CLICK`；坐标由 `getInsidePos()` 获取 |
| 悬停 | `MOUSE_STATE_MOVE`（`MenuList`、`ChoicePopup`） |
| 滚轮 | `MOUSE_STATE_MOVE` + `MOUSE_BUTTON_SCROLL_UP/DOWN`（列表、编辑器、消息滚动） |
| 拖拽 | `MOUSE_STATE_DOWN` → `MOUSE_STATE_DRAG` → `MOUSE_STATE_UP`（滚动条、`Resizable`） |
| 键盘输入 | 点击时 `RootWidget::focus(this)` + `onIM()`（Textarea、CommandPalette） |
| 回调 | `std::function` setter：`setOnChange`、`setOnSelect`、`setOnPick`、`setOnRowClick`、`setOnRun`、`setOnDismiss` 等 |

### 浮层模式（`Select`、`Combobox`、`DropdownButton`、`DatePicker`）

下拉框与日期选择器在 **RootWidget** 之上打开浮层控件：

1. `ChoiceController::open(items, selected, searchable, onPick, onClose)`
   （定义于 `KitChoice.h`）按需创建：
   - 全窗口不可见的 `ChoiceCatcher`（鼠标按下即关闭），以及
   - `ChoicePopup` 卡片（`searchable` 时带搜索头、过滤列表、悬停/选中高亮、
     勾选图标、滚轮滚动、键盘上下/回车）；
2. 两者通过 `Container::addOverlay()` 加入根容器，并定位到宿主控件下方（空间
   不足时翻到上方）；
3. 点击项目先回调 `onPick(index)` 再隐藏两个浮层；点击其他位置命中 catcher
   并关闭；
4. `DatePicker` 使用专用的 `DateCatcher` 与 `Calendar` 浮层。

---

## 36.2 图标

头文件：`Kit.h`。

```cpp
enum KitIcon {
    IconNone = 0,
    IconCheck, IconClose, IconPlus, IconMinus, IconSearch,
    IconChevronUp, IconChevronDown, IconChevronLeft, IconChevronRight,
    IconInfo, IconWarning, IconError, IconSuccess,
    IconStar, IconHeart, IconSettings, IconUser, IconHome, IconBell,
    IconCalendar, IconClock, IconCopy, IconTrash, IconFolder, IconFile,
    IconPlay, IconPause, IconArrowUp, IconArrowDown, IconArrowLeft,
    IconArrowRight, IconMenu, IconMore, IconEdit, IconMic, IconSend,
    IconDownload, IconUpload, IconMail, IconLock, IconEye
};

void kitDrawIcon(graph_t* g, KitIcon icon, int x, int y, int size, uint32_t color);

class Icon: public Widget {
public:
    Icon(KitIcon ic = IconNone);
    void setIcon(KitIcon ic);
    KitIcon getIcon() const;
    const char* styleType() const override; // "Icon"
};
```

`kitDrawIcon` 在 24×24 网格中按 `size` 像素缩放绘制矢量线条；`Icon` 是包装控件，
颜色取自 Tailwind 文字色（`styleTextColor(s, C_BODY)`）。

```cpp
Icon* ic = new Icon(IconFolder);
ic->setClass("w-6 h-6 text-indigo-500");

// 或在 Canvas 的绘制回调中：
kitDrawIcon(g, IconCheck, r.x, r.y, 16, 0xff10b981);
```

---

## 36.3 基础组件

### Badge

可带前置圆点的状态胶囊。

```cpp
Badge* b = new Badge("New");
b->setDot(true);                    // 文字前加一个小圆点
b->setText("Active");
b->setClass("w-20 h-6 rounded-full bg-indigo-500 text-white");
```

API：`Badge(text = "", withDot = false)`、`setText`、`setDot`、`getText`。
默认：indigo 背景，白色 11px 粗体文字。

### Tag

可关闭标签。关闭“×”的命中区为最右侧 22px。

```cpp
Tag* t = new Tag("design", true);
t->setOnClose([]() { /* 移除标签 */ });
t->setClass("w-24 h-7 rounded-md bg-slate-100 text-slate-700");
```

API：`Tag(text = "", closeable = false)`、`setText`、`setClosable`、`setOnClose`。

### Kbd

键盘按键帽。

```cpp
Kbd* k = new Kbd("Ctrl");
k->setClass("w-12 h-6 rounded bg-slate-100 text-slate-700");
```

API：`Kbd(text = "")`、`setText`。默认：soft 背景、1px `slate-300` 边框、11px
粗体居中文字。

### Alert

内联提示条，四种语义变体。

```cpp
Alert* a = new Alert("Saved", "Your changes were stored.", AlertSuccess);
a->setVariant(AlertWarning);
a->setDismissible(true);
a->setOnDismiss([]() { /* 隐藏 / 移除 */ });
a->setClass("w-full h-10");
```

API：`Alert(title = "", message = "", variant = AlertInfo)`、`setTitle`、
`setMessage`、`setVariant`、`setDismissible`、`setOnDismiss`。
`KitAlertVariant`：`AlertInfo`、`AlertSuccess`、`AlertWarning`、`AlertError`。

### Spinner

由 `doTimer()` 驱动的旋转圆弧动画。

```cpp
Spinner* sp = new Spinner();
sp->setClass("w-8 h-8");
```

### Skeleton

静态圆角占位块。

```cpp
Skeleton* sk = new Skeleton();
sk->setClass("w-32 h-5 rounded-md bg-slate-200");
```

### Shimmer

扫光占位动画；光带位置在 `doTimer()` 中前进。

```cpp
Shimmer* sh = new Shimmer();
sh->setClass("w-40 h-6 rounded-md bg-slate-200");
```

### Empty

空状态占位：soft 圆形图标 + 标题 + 描述。

```cpp
Empty* e = new Empty("No files", "Upload to get started", IconFolder);
e->setIcon(IconMail);
e->setClass("w-64 h-28");
```

API：`Empty(title = "", description = "", icon = IconFolder)`、`setTitle`、
`setDescription`、`setIcon`。

### Marker

高亮的章节标记 / 小标签。

```cpp
Marker* m = new Marker("Chapter 1");
m->setClass("w-28 h-8");
```

API：`Marker(text = "")`、`setText`。

### Bubble

聊天气泡：左对齐（对方）或右对齐（己方，indigo）。

```cpp
Bubble* b = new Bubble("Hello! How are you?", false);
b->setRightAligned(true);
b->setText("Great, thanks!");
b->setClass("w-44 h-11");
```

API：`Bubble(text = "", rightSide = false)`、`setText`、`setRightAligned`。

### Attachment

文件附件卡片：文件图标、文件名、大小文字与可选移除“×”。

```cpp
Attachment* a = new Attachment("report.pdf", "2.4 MB");
a->setRemovable(true);
a->setOnRemove([]() { /* 移除 */ });
a->setClass("w-44 h-11");
```

API：`Attachment(name = "", sizeText = "")`、`setName`、`setSizeText`、
`setRemovable`、`setOnRemove`。

### Clipboard

复制按钮，短暂显示已复制状态。

```cpp
Clipboard* c = new Clipboard("npm i widget++", "Copy");
c->setOnCopied([](const std::string& v) { /* 放入剪贴板 */ });
c->setClass("w-36 h-9 rounded-lg bg-indigo-500 text-white");
```

API：`Clipboard(value = "", caption = "Copy")`、`setText`、`setLabel`、
`setOnCopied`。点击时调用 `onCopied(text)` 并短暂显示“Copied”（内部定时器）。

### GroupBox

带标题的容器边框；子控件在框内布局。

```cpp
GroupBox* gb = new GroupBox("Account");
Element gbEl(gb);
gbEl.child(label("Ewok · Developer").w_full().h_full().text_center()
    .text_sm().text_color("slate-600"));
gbEl.setClass("w-56 h-28");
```

API：`GroupBox(title = "")`、`setTitle`；继承 `Container`（默认纵向，样式
`pt-3`）。默认画圆角边框，标题打断上边框。

### DescriptionList

两列键值列表，30px 行高并带分隔线。

```cpp
DescriptionList* dl = new DescriptionList();
dl->addItem("Name", "EwokOS");
dl->addItem("Version", "0.2.0");
dl->addItem("Platform", "AArch64 / QEMU");
dl->setClass("w-72 h-24");
```

API：`addItem(key, value)`、`clear()`。键左对齐为次要色；值右对齐加粗。

### DiffView

行级差异展示。

```cpp
DiffView* dv = new DiffView();
dv->addLine(0, "void init() {");   // 0 上下文，1 新增，2 删除
dv->addLine(2, "    setup_old();");
dv->addLine(1, "    setup_new();");
dv->addLine(0, "}");
dv->setShowNumbers(true);
dv->setClass("w-full h-24");
```

API：`addLine(kind, text)`、`clear()`、`setShowNumbers(bool)`。新增行 emerald
背景、删除行 rose、上下文行白色；行高 20px。

### Rating

星级评分，可点击设定。

```cpp
Rating* r = new Rating(4, 5);
r->setOnChange([](int v) { /* 1..5 */ });
r->setClass("w-32 h-8");
```

API：`Rating(value = 0, maxValue = 5)`、`setValue(v, notify = false)`、
`getValue`、`setOnChange`。

### Stepper

带编号的步骤条，当前步骤高亮。

```cpp
Stepper* st = new Stepper();
std::vector<std::string> steps;
steps.push_back("Account");
steps.push_back("Profile");
steps.push_back("Done");
st->setSteps(steps);
st->setActive(1);
st->setOnChange([](int i) { /* 点击步骤 */ });
st->setClass("w-80 h-14");
```

API：`setSteps(vector<string>)`、`setActive(i, notify = false)`、`getActive`、
`setOnChange`。点击步骤可切换。

### StatusBar

左 / 中 / 右三段状态栏。

```cpp
StatusBar* sb = new StatusBar("Ready", "line 12", "UTF-8");
sb->setLeft("Saving...");
sb->setClass("w-56 h-7");
```

API：`StatusBar(left = "", center = "", right = "")`、`setLeft`、`setCenter`、
`setRight`。

### Sidebar

带图标与 indigo 选中胶囊的纵向导航列表。

```cpp
Sidebar* nav = new Sidebar();
nav->addItem("Basics", IconStar);
nav->addItem("Forms", IconEdit);
nav->addItem("Layout", IconFolder);
nav->addItem("Advanced", IconSettings);
nav->setSelected(0);
nav->setItemHeight(32);
nav->setOnChange([](int index) { /* 切换页面 */ });
nav->setClass("w-full flex-1");
```

API：`addItem(label, icon = IconNone)`、`setSelected(i, notify = false)`、
`getSelected`、`setItemHeight(h)`、`setOnChange`。

---

## 36.4 表单组件

### Textarea

多行可编辑文本框；支持焦点、光标、输入与回车。

```cpp
Textarea* ta = new Textarea("Write a message...", "Your message");
ta->setClass("w-72 h-24");
ta->setOnChange([](const std::string& value) { /* ... */ });
```

API：`Textarea(initial = "", placeholder = "")`、`setContent`、`getContent`、
`setPlaceholder`、`setOnChange`。点击获取焦点，文字键、退格与回车经 `onIM()`
到达。

### InputGroup

由前缀标签、`EditLine` 与后缀标签组成的容器。

```cpp
InputGroup* ig = new InputGroup("Search...");
ig->setPrefix("$");
ig->setSuffix(".com");
ig->setClass("w-72 h-10");
EditLine* edit = ig->getEdit();   // 获取内部 EditLine 进一步定制
```

API：`InputGroup(placeholder = "")`、`setPrefix`、`setSuffix`、`getEdit`。
默认布局为 `flex flex-row w-full h-10 rounded-lg border overflow-hidden`，
内部 `EditLine` 为 `flex-1`。

### Select

单选下拉框，浮层列表。

```cpp
Select* sel = new Select("Pick a fruit");
std::vector<std::string> opts;
opts.push_back("Apple");
opts.push_back("Banana");
opts.push_back("Cherry");
sel->setOptions(opts);
sel->setSelected(0);
sel->setOnChange([](int index) { /* 选中 */ });
sel->setClass("w-40 h-10");
```

API：`Select(placeholder = "Select...")`、`setOptions`、`setSelected(index, notify = false)`、
`getSelected`、`getSelectedText`、`setOnChange`。点击在控件下方打开
`ChoiceController` 浮层。

### Combobox

可搜索下拉框：浮层带搜索头，输入即过滤。

```cpp
Combobox* cb = new Combobox("Search language");
std::vector<std::string> langs;
langs.push_back("C++");
langs.push_back("JavaScript");
langs.push_back("Python");
cb->setOptions(langs);
cb->setValue("C++");
cb->setOnChange([](const std::string& value) { /* ... */ });
cb->setClass("w-44 h-10");
```

API：`Combobox(placeholder = "Search...")`、`setOptions`、`setValue(v, notify = false)`、
`getValue`、`setOnChange`。

### Calendar

月历网格，带上一月/下一月箭头与日期选择。

```cpp
Calendar* cal = new Calendar(2026, 12, 26);
cal->setOnSelect([](int year, int month, int day) { /* ... */ });
cal->setDate(2026, 12, 26);
cal->setClass("w-64 h-[220px]");
```

API：`Calendar(y = 2026, m = 12, d = 0)`（`day == 0` 表示未选中）、
`setDate(y, m, d)`、`getDate(y, m, d)`、`setOnSelect(y, m, d)`；
静态函数 `daysInMonth(y, m)` 与 `weekdayOf(y, m, d)`（0 = 周日）。

### DatePicker

日期显示框，点击打开 `Calendar` 浮层。

```cpp
DatePicker* dp = new DatePicker(2026, 12, 26);
dp->setOnChange([](int y, int m, int d) { /* ... */ });
dp->setClass("w-40 h-10");
```

API：`DatePicker(y = 2026, m = 12, d = 26)`、`setDate`、`getDate`、
`setOnChange`。日历浮层显示在控件下方（空间不足时上方），点击其他区域关闭。

### TimeField

时 / 分 / 秒三格时间编辑器；点击格子上半部分加一，下半部分减一。

```cpp
TimeField* tf = new TimeField(9, 30, 0);
tf->setOnChange([](int h, int m, int s) { /* ... */ });
tf->setTime(9, 30, 0);
tf->setClass("w-48 h-10");
```

API：`TimeField(h = 0, m = 0, s = 0)`、`setTime`、`setOnChange`。

### ColorPicker

色板网格；默认 12 色。

```cpp
ColorPicker* cp = new ColorPicker();
cp->setSelected(0);
cp->setOnChange([](uint32_t argb) { /* 0xAARRGGBB */ });
cp->setClass("w-80 h-20");
```

API：`ColorPicker()`、`setColors(vector<uint32_t>)`、`setSelected(index, notify = false)`、
`getSelected`、`getColor`、`setOnChange`。

### Form 与 FormItem

表单容器 + 带标签的字段包装（标签、控件宿主、提示）。

```cpp
Form* form = new Form();
FormItem* email = new FormItem("Email", "We'll never share your email");
email->setControl(new InputGroup("you@example.com"));
FormItem* plan = new FormItem("Plan", "Choose a subscription tier");
Select* sel = new Select("Choose plan");
/* sel->setOptions(...) */
plan->setControl(sel);
Element formEl(form);
formEl.child(Element(email));
formEl.child(Element(plan));
formEl.setClass("w-[440px] h-[200px]");
```

API：`Form()`（纵向容器，类 `flex flex-col gap-4 w-full`）、
`FormItem(label = "", description = "")`、`setLabel`、`setDescription`、
`setControl(Widget*)`、`getControlHost()`。

### SpeechButton

语音输入风格按钮：切换录音状态并在定时器 tick 中累加秒数（界面演示，不采集音频）。

```cpp
SpeechButton* sb = new SpeechButton("Hold to talk");
sb->setOnStateChange([](bool recording) { /* ... */ });
sb->setClass("w-52 h-10");
```

API：`SpeechButton(text = "Hold to talk")`、`isRecording()`、
`setOnStateChange(bool)`。点击切换；录音时显示 “Recording Ns”。

### Settings

设置列表，支持三种行类型：开关、数值、跳转箭头。

```cpp
Settings* st = new Settings();
st->addRow(SettingsRow("Dark mode", "Use dark colors", 0, true));
st->addRow(SettingsRow("Language", "Display language", 1, false, "English"));
st->addRow(SettingsRow("About", "Version 0.2.0", 2));
st->setOnToggle([](int row, bool on) { /* ... */ });
st->setOnActivate([](int row) { /* ... */ });
st->setClass("w-96 h-44");
```

API：`addRow(const SettingsRow&)`、`clear()`、`setOnToggle(row, on)`、
`setOnActivate(row)`。`SettingsRow(title, description, kind, on, value)`，
`kind`：`0` 开关、`1` 数值 + 箭头、`2` 箭头。行高 56px。

### Questionnaire

分步问卷卡片：进度条、问题标题、选项行；选择选项后自动进入下一题，最后一题
触发 `onComplete`。

```cpp
Questionnaire* q = new Questionnaire();
std::vector<std::string> opts;
opts.push_back("Search engine");
opts.push_back("Friend recommendation");
q->addQuestion("How did you hear about us?", opts);
q->setOnComplete([](const std::vector<int>& answers) { /* ... */ });
q->setClass("w-[440px] h-[220px]");
```

API：`addQuestion(title, options)`、`setOnComplete`。

---

## 36.5 布局组件

### ItemList

可滚动的单列列表，支持选中高亮与滚轮滚动。

```cpp
ItemList* il = new ItemList();
il->addItem("Inbox");
il->addItem("Starred");
il->addItem("Sent");
il->setSelected(2);
il->setItemHeight(30);
il->setOnSelect([](int index) { /* ... */ });
il->setClass("w-64 h-44");
```

API：`addItem`、`clear`、`setSelected(i, notify = false)`、`getSelected`、
`setItemHeight(h)`、`setOnSelect`。仅当内容超出区域时显示滚动条。

### VirtualList

只绘制可见行的虚拟化列表（大数据集推荐）。

```cpp
VirtualList* vl = new VirtualList();
for(int i = 0; i < 500; i++) {
    char buf[32];
    snprintf(buf, sizeof(buf), "Item #%d", i + 1);
    vl->addItem(buf);
}
vl->setOnSelect([](int index) { /* ... */ });
vl->setClass("w-64 h-44");
```

API：`setItems`、`addItem`、`count()`、`setItemHeight(h)`、
`setSelected(i, notify = false)`、`getSelected`、`setOnSelect`。

### Table 与 DataTable

列表格：表头、按自然宽度等比分配列宽、斑马纹行、选中行高亮、可选排序。

```cpp
DataTable* dt = new DataTable();
std::vector<std::string> cols;
cols.push_back("Component");
cols.push_back("Category");
cols.push_back("Score");
dt->setColumns(cols);
std::vector<std::string> r;
r.push_back("Alert"); r.push_back("Basic"); r.push_back("98");
dt->addRow(r);
dt->setSortable(true);
dt->setOnRowClick([](int row) { /* ... */ });
dt->setOnSort([](int col, bool asc) { /* ... */ });
dt->setClass("w-full h-48");
```

API：`setColumns`、`addRow`、`clear`、`setSelectedRow(r, notify = false)`、
`getSelectedRow`、`setSortable`、`setOnRowClick`、`setOnSort`。列宽按文字宽度
比例分配并填满控件宽度。排序时数字按数值、文字按字典序比较；`Table` 再次点击
同一表头会切换升降序，`DataTable` 每次从升序开始。

### TreeView

可展开的树：缩进、箭头、文件图标与选中行。

```cpp
TreeView* tv = new TreeView();
int src = tv->addNode("src");
int lib = tv->addNode("widget++", src);
tv->addNode("KitBasic.cc", lib);
tv->addNode("KitForm.cc", lib);
tv->addNode("KitLayout.cc", lib);
tv->setSelected(2);
tv->setOnSelect([](int index) { /* 节点索引 */ });
tv->setClass("w-72 h-44");
```

API：`addNode(label, parent = -1)` 返回新节点索引；`clear`、
`setSelected(i, notify = false)`、`getSelected`、`setOnSelect`。点击箭头展开/
折叠；点击行选中。

### Dock

带标签页的页面容器：顶部标签栏 + 下方一个可见页面。

```cpp
Dock* dock = new Dock();
Label* p1 = new Label("Overview");
p1->setClass("w-full h-full text-center text-sm text-slate-600");
Label* p2 = new Label("Details");
p2->setClass("w-full h-full text-center text-sm text-slate-600");
dock->addPage("Overview", p1);
dock->addPage("Details", p2);
dock->setOnChange([](int index) { /* 切换标签 */ });
dock->setClass("w-full h-36");
```

API：`addPage(title, Widget* page)`（接管页面）、`setActive(index, notify = false)`、
`getActive`、`setOnChange`。标签栏高度 36px。

### GridLayout

固定列数的网格容器；可见子控件按行优先顺序排列。

```cpp
GridLayout* grid = new GridLayout(3, 8);   // 3 列，间距 8px
for(int i = 0; i < 6; i++) {
    char buf[16];
    snprintf(buf, sizeof(buf), "Cell %d", i + 1);
    grid->add(label(buf).w_full().h_full().rounded_lg().bg("indigo-50")
        .text_center().text_sm().text_color("indigo-700").release());
}
grid->setClass("w-full h-36");
```

API：`GridLayout(columns = 3, gap = 8)`、`setColumns(n)`、`setGap(px)`。
只参与布局可见子控件。

### Carousel

分页容器：左右箭头、圆点与 `onChange`。

```cpp
Carousel* car = new Carousel();
Label* s1 = new Label("Slide 1");
s1->setClass("w-full h-full text-center bg-indigo-50 text-indigo-700 rounded-xl");
Label* s2 = new Label("Slide 2");
s2->setClass("w-full h-full text-center bg-sky-50 text-sky-700 rounded-xl");
car->addPage(s1);
car->addPage(s2);
car->setOnChange([](int index) { /* ... */ });
car->setClass("w-full h-36");
```

API：`addPage(Widget*)`、`setCurrent(index, notify = false)`、`getCurrent`、
`pageCount`、`setOnChange`。底部栏高度 34px。

### Resizable

带可拖动 6px 分隔条的双面板容器。

```cpp
Resizable* res = new Resizable(NULL, NULL, true, 40);  // 左右分栏，40%
Label* left = new Label("Left pane");
left->setClass("w-full h-full text-center bg-indigo-50 text-indigo-700 rounded-xl");
Label* right = new Label("Right pane");
right->setClass("w-full h-full text-center bg-sky-50 text-sky-700 rounded-xl");
res->setPanels(left, right);
res->setClass("w-full h-32");
```

API：`Resizable(first = NULL, second = NULL, horizontalSplit = true, percent = 50)`、
`setPanels(a, b)`、`setRatio(percent)`、`getRatio`。拖动时比例限制在 10%–90%。

### Chart

柱状图或折线图，带网格线与坐标标签。

```cpp
Chart* chart = new Chart("Weekly downloads", 0);  // 0 柱状，1 折线
std::vector<float> vals;
vals.push_back(12); vals.push_back(18); vals.push_back(9); vals.push_back(22);
chart->setValues(vals);
std::vector<std::string> labels;
labels.push_back("A"); labels.push_back("B"); labels.push_back("C"); labels.push_back("D");
chart->setLabels(labels);
chart->setMode(1);                 // 切换折线模式
chart->setClass("w-80 h-44");
```

API：`Chart(title = "", mode = 0)`、`setValues`、`setLabels`、`setMode`。

### Plot

自动缩放的 XY 折线图，带网格与坐标范围标签。

```cpp
Plot* plot = new Plot("Temperature");
std::vector<float> xs, ys;
for(int i = 0; i < 7; i++) { xs.push_back((float)i); ys.push_back(14.0f + (i * 3) % 11); }
plot->setPoints(xs, ys);
plot->setClass("w-80 h-44");
```

API：`Plot(title = "")`、`setPoints(xs, ys)`。

---

## 36.6 高级组件

### Message 与 MessageScroller

聊天气泡控件；`MessageScroller` 负责可滚动的多消息会话布局。

```cpp
Message* msg = new Message("Alice", "10:24", "Hey! Ready for the review?", false);
msg->setData(MessageData("Alice", "10:24", "Updated text", false));

MessageScroller* ms = new MessageScroller();
ms->addMessage(MessageData("Alice", "10:24", "Hey! Ready for the review?", false));
ms->addMessage(MessageData("You", "10:25", "Sure, give me 5 minutes.", true));
ms->addMessage(MessageData("Alice", "10:26", "Great, I'll share the link.", false));
ms->scrollToEnd();
ms->setClass("w-80 h-48");
```

API：`Message(name = "", time = "", body = "", own = false)`、`setData`；
`MessageScroller::addMessage`、`setMessages`、`scrollToEnd()`、`clear()`。己方
消息为右对齐 indigo 气泡；对方为左对齐 soft 气泡。文字按控件宽度的 3/4 自动
换行，滚动区支持滚轮与滚动条。

### Notification

通知卡片：变体图标、强调条、标题、正文与关闭“×”。

```cpp
Notification* n = new Notification("Build succeeded", "All targets compiled.",
    AlertSuccess);
n->setOnDismiss([]() { /* 从父容器移除 */ });
n->setClass("w-full h-16");
```

API：`Notification(title = "", body = "", variant = AlertInfo)`、`setTitle`、
`setBody`、`setVariant`、`setOnDismiss`。点击右上关闭图标调用 `onDismiss`。

### DialogBox 与 AlertDialogBox

模态对话框：全窗口浮层，含半透明遮罩、居中卡片、标题、换行正文、确认与可选
取消按钮。点击卡片外部、取消按钮或按 Esc 均视为取消。

```cpp
std::shared_ptr<DialogBox> dlg = std::make_shared<DialogBox>(
    "Delete project?",
    "This will permanently remove the project and all of its files.");
dlg->setButtons("Delete", "Cancel");
dlg->setOnConfirm([]() { /* 删除 */ });
dlg->setOnCancel([]() { /* 取消 */ });

button("Dialog").on_click([dlg, root]() { dlg->open(root); });

std::shared_ptr<AlertDialogBox> adlg = std::make_shared<AlertDialogBox>(
    "Unsaved changes", "You have unsaved changes. Discard them?", AlertWarning);
adlg->setButtons("Discard", "Keep editing");
```

API：`DialogBox(title = "", message = "")`、`setButtons(confirm, cancel = "")`
（`cancel` 为空则隐藏取消按钮）、`setOnConfirm`、`setOnCancel`、
`open(RootWidget*)`、`close()`、`isOpen()`。
`AlertDialogBox(title, message, variant = AlertWarning)` 额外绘制变体色的图标
圆底（info/success/warning/error）。两者在 `open()` 时把自己挂到根容器浮层
列表，在 `close()` / 析构时移除；通过 `onIM` 处理 Esc。

### Sheet

右侧滑出面板，带半透明遮罩。

```cpp
Sheet* sheet = new Sheet("Notifications",
    "You're all caught up. New alerts will appear here as they arrive.");
sheet->setOnClose([]() { /* ... */ });
sheet->open(root);                     // 点击遮罩、X 图标或 Esc 关闭
```

API：`Sheet(title = "", message = "")`、`setOnClose`、`open(RootWidget*)`、
`close()`。面板宽度为窗口的 42%，最大 380px（最小 220px）。

### MenuList

内联纵向菜单，悬停高亮。

```cpp
MenuList* menu = new MenuList();
menu->addItem("New file");
menu->addItem("Open...");
menu->addItem("Save");
menu->setOnPick([](int index) { /* ... */ });
menu->setClass("w-36 h-36");
```

API：`addItem`、`setItems`、`setOnPick`。

### DropdownButton

带箭头的按钮，点击在下方打开 `ChoiceController` 菜单。

```cpp
DropdownButton* dd = new DropdownButton("Actions");
dd->addItem("Rename");
dd->addItem("Duplicate");
dd->addItem("Delete");
dd->setOnPick([](int index) { /* ... */ });
dd->setClass("w-32 h-10");
```

API：`DropdownButton(label = "Actions")`、`addItem`、`setItems`、`setOnPick`。

### CommandPalette

可搜索命令面板：搜索框、过滤结果与高亮行。

```cpp
CommandPalette* cp = new CommandPalette();
cp->addCommand("Open settings");
cp->addCommand("Toggle dark mode");
cp->addCommand("Reload window");
cp->setOnRun([](int index) { /* 执行命令 */ });
cp->setClass("w-80 h-48");
```

API：`addCommand`、`setCommands`、`setOnRun`。点击搜索行获取焦点后输入过滤，
上下键移动高亮，回车执行 `onRun`，退格删除；直接点击某行也会立即执行。

### Popover 与 HoverCard

用于展示上下文信息的浮层卡片外观。

```cpp
Popover* pop = new Popover("Popover", "Contextual information shown in a floating card.");
pop->setTitle("Title");
pop->setText("Body text");
pop->setClass("w-44 h-28");

HoverCard* hc = new HoverCard("Hover Card", "Rich preview with title and description.");
```

API：`Popover(title = "", text = "")`、`setTitle`、`setText`；`HoverCard` 增加
浅色边框。两者都绘制投影、圆角白卡片、加粗标题（13px）与自动换行的次要正文
（12px）。

### Tooltip

深色圆角气泡 + 居中浅色文字。

```cpp
Tooltip* tip = new Tooltip("Tooltip");
tip->setText("Copy to clipboard");
tip->setClass("w-28 h-7");
```

API：`Tooltip(text = "")`、`setText`。

### FocusTrap

把键盘焦点限制在子树内的容器：按 Tab 在直接可见子控件间循环焦点。

```cpp
FocusTrap* trap = new FocusTrap();
trap->setClass("w-full h-[72px] flex flex-row gap-2 items-center");
trap->add(button("Button A").raw_class("w-[112px] h-9").rounded_lg()
    .bg("indigo-500").text_color("white").text_sm().font_semibold().release());
trap->add(button("Button B").raw_class("w-[112px] h-9").rounded_lg()
    .bg("sky-500").text_color("white").text_sm().font_semibold().release());
```

API：`FocusTrap()`（继承 `Container`）。仅当焦点位于本子树内或未设置时才拦截
Tab，其余事件交给 `Container::onEvent()`。

### ThemeSwitcher

标签 + 开关行，切换 `RootWidget::setStyleTheme()`（深色 / 浅色）。

```cpp
ThemeSwitcher* ts = new ThemeSwitcher("Dark mode");
ts->setOnChange([](bool dark) { /* ... */ });
ts->setClass("w-full h-11");
```

API：`ThemeSwitcher(label = "Dark mode")`、`setOnChange(bool)`。配合布局类上的
`dark:` 变体可看到明显的主题变化。

### Editor

只读深色代码编辑器：行号、轻量语法着色、语言标签与滚轮滚动。

```cpp
Editor* ed = new Editor("cpp");
ed->setText(
    "// EWUI Kit Editor\n"
    "int main() {\n"
    "    Widget* w = new Editor(\"cpp\");\n"
    "    w->setClass(\"w-full h-full rounded-xl\");\n"
    "    return 0; // done\n"
    "}\n");
ed->setClass("w-full h-48");
```

API：`Editor(lang = "cpp")`、`setText(code)`（按行拆分并重置滚动）、
`setLanguage(lang)`。着色规则：注释（`//`、`#`）slate、字符串 emerald、数字
amber、关键字 violet、其他代码 slate-200、标点 slate-400。标题栏显示三个圆点
与语言标签。

---

## 36.7 组合示例：用 EWUI Kit 搭建页面

下面是 `ewuiKitDemo` 使用的核心模式（简化版）：

```cpp
#include <ewui/Ewui.h>
#include <ewui/Kit.h>
#include <ewui/ScrollView.h>
#include <ewui/WidgetWin.h>
#include <ewui/WidgetX.h>
#include <x++/X.h>
using namespace Ewok;

int main(int argc, char** argv) {
    (void)argc; (void)argv;
    X x;
    WidgetWin win;

    Element view = root().flex().flex_row().p_4().gap_4().size_full().bg("slate-100");
    RootWidget* rootWidget = static_cast<RootWidget*>(view.widget());

    /* 左侧导航 */
    Sidebar* nav = new Sidebar();
    nav->addItem("Basics", IconStar);
    nav->addItem("Forms", IconEdit);
    nav->setSelected(0);
    nav->setClass("flex-1 w-full");
    Element navEl(nav);

    Element sidebar = div().flex().flex_col().gap_2().w_48().h_full().p_2()
        .rounded_2xl().bg("white").border().border_color("slate-200");
    Element brand = label("EWUI Kit").h_10().w_full().text_left()
        .text_sm().font_bold().text_color("slate-800");
    Element navBox = div().flex().flex_col().flex_1().w_full();
    navBox.child(navEl);
    sidebar.children(brand, navBox);

    /* 右侧可滚动区域 */
    ScrollView* scroll = new ScrollView();
    Element scrollEl(scroll);
    scrollEl.flex_1().h_full();
    view.children(sidebar, scrollEl);

    /* 一张卡片 */
    Element content = div().flex().flex_col().gap_3().p_4().w_full();
    Element card = div().flex().flex_col().gap_2().p_4().w_full()
        .rounded_2xl().bg("white").border().border_color("slate-200")
        .raw_class("h-[120px]");
    card.child(label("Settings").h_5().text_left().text_sm().font_semibold()
        .text_color("slate-800"));
    Settings* st = new Settings();
    st->addRow(SettingsRow("Dark mode", "Use dark colors", 0, true));
    st->addRow(SettingsRow("Language", "Display language", 1, false, "English"));
    Element stEl(st);
    stEl.flex_1().w_full();
    card.child(stEl);
    content.child(card);

    Element col = content;
    scroll->clearContent();
    scroll->setContent(col.release());
    scroll->setContentHeight(16 + 16 + 120);   // p-4 上下 + 卡片高度
    scroll->layout();
    scroll->update();

    win.setRoot(rootWidget);
    win.open(&x, -1, -1, -1, X::hidpiSize(620), X::hidpiSize(440),
             "EWUI Kit", XWIN_STYLE_NORMAL | XWIN_STYLE_NO_BG_EFFECT);
    win.setTimer(16);
    widgetXRun(&x, &win);
    return 0;
}
```

要点：

- `Sidebar` 通过 `setOnChange` 切换页面；每次切换先调用 `scroll->clearContent()`
  再重建内容；
- 滚动内容高度 = `p-4` 上下（32px）+ 各卡片高度之和 + 卡片间 `gap-3`（12px）；
- 保留 `RootWidget* rootWidget` 以便模态组件调用 `open(rootWidget)`。

---

## 36.8 `ewuiKitDemo` 展示应用

`projects/ewuikit/demo/ewuiKitDemo/`（属于独立 EWUI Kit 项目，已在
`projects/Makefile` 注册）包含四个
页面，由 `Sidebar` 切换：

| 页面 | 卡片 |
| --- | --- |
| Basics | Badge/Tag/Kbd、Icon、Alert 变体、Spinner/Skeleton/Shimmer/Empty、Marker/Bubble/Attachment/Clipboard、GroupBox/DescriptionList、DiffView、Rating/Stepper/StatusBar |
| Forms | Textarea/InputGroup、Select/Combobox/DatePicker/TimeField、Calendar、ColorPicker、SpeechButton、Form/FormItem、Settings、Questionnaire |
| Layout | ItemList/VirtualList、Table/DataTable、TreeView、Dock、GridLayout、Carousel、Resizable、Chart/Plot |
| Advanced | Message/MessageScroller、Notification、MenuList/DropdownButton/Popover/HoverCard/Tooltip、CommandPalette/ThemeSwitcher/FocusTrap、Dialog/AlertDialog/Sheet、Editor |

构建与运行：

```sh
make -C projects/ewuikit ARCH=aarch64 HW=virt   # SDK（如尚未构建）
make -C projects/ewuikit ARCH=aarch64 HW=virt            # libewuikit.a + demo
# QEMU 中运行：/apps/ewuiKitDemo/ewuiKitDemo
```

完整逐卡片说明、交互细节与“新增页面”教程见
[`projects/ewuikit/demo/ewuiKitDemo/README.md`](../../projects/ewuikit/demo/ewuiKitDemo/README.md)。

已知简化（对使用者说明）：

- `SpeechButton` 只演示录制状态与计时，不采集音频；
- `Editor` 为只读高亮视图；
- `Chart` / `Plot` 展示静态数据（不支持缩放与交互式数据点）；
- 下拉浮层控制器按控件实例缓存在应用生命周期内（适用于常驻页面）。

---

## 36.9 扩展 EWUI Kit

新增一个 EWUI Kit 组件：

1. 在 `projects/ewuikit/libs/ewuikit/include/ewui/Kit.h` 中声明类（public 区：`styleType()`、构造函数、
   setter/getter、`std::function` 回调；protected：按需的 `onRepaint`、`onMouse`、
   `onIM`、`doTimer`）；
2. 在 `projects/ewuikit/libs/ewuikit/src/KitBasic.cc`（基础显示）、`KitForm.cc`（表单）或
   `KitLayout.cc`（布局/高级）中实现，使用 `KitInternal.h` 的辅助函数（`font()`、`text()`、
   `textW()`、`textIn()`、`fillR()`、`strokeR()`、`mix()`、`styleTextColor()`、
   `chipText()`、`drawSwitchTrack()`）；
3. 遵循绘制约定：

```cpp
void MyWidget::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
    if(hasStyle())
        paintStyle(g, theme, r, false);
    const Style* s = computedStyle();
    if(s == NULL || !s->hasBackground)
        fillR(g, r.x, r.y, r.w, r.h, 10, C_SURFACE);
    if(s == NULL || s->borderWidth <= 0)
        strokeR(g, r.x, r.y, r.w, r.h, 10, 1, C_LINE);
    /* 用 text()、kitDrawIcon() 等绘制内容 */
}
```

4. 使用 `KitInternal.h` 中的 `C_*` 调色板常量，让新组件与 Kit 其他组件保持一致；
5. 下拉类控件可复用 `KitChoice.h` 的 `ChoiceController`；模态控件遵循
   `DialogBox`/`Sheet` 的浮层模式（`open(RootWidget*)` / 析构中 `removeOverlay`）；
6. 重新构建 `libewuikit.a`（`make -C projects/ewuikit ARCH=aarch64 HW=virt`），
   并把组件加入 `projects/ewuikit/demo/ewuiKitDemo`（或在对应页面新增卡片）。

返回 [第 35 章](35-widget-tailwind.zh.md)了解核心 Widget++ 工具包与 EWUI 构建器。
