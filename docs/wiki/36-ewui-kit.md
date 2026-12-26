# 36. EWUI Kit Component Reference and Development Tutorial

> Language: **English** | [中文](36-ewui-kit.zh.md)

**EWUI Kit** is the Tailwind-styled component set built on Widget++ and the
EWUI builder. It adds 59 classes covering every component category of the
EWUI design catalog that the pre-existing Widget++ controls did not provide:
display widgets, form widgets, layout containers, overlays and advanced
controls.

- Public header: [`projects/ewuikit/libs/ewuikit/include/ewui/Kit.h`](../../projects/ewuikit/libs/ewuikit/include/ewui/Kit.h)
- Shared helpers: [`src/ewui/KitInternal.h`](../../projects/ewuikit/libs/ewuikit/src/KitInternal.h)
- Dropdown overlay infrastructure: [`src/ewui/KitChoice.h`](../../projects/ewuikit/libs/ewuikit/src/KitChoice.h)
- Implementations: `projects/ewuikit/libs/ewuikit/src/KitBasic.cc`, `KitForm.cc`, `KitLayout.cc`
- Showcase application: [`projects/ewuikit/demo/ewuiKitDemo`](../../projects/ewuikit/demo/ewuiKitDemo/README.md)
- Core Widget++ controls not repeated here: [Chapter 35](35-widget-tailwind.md)

Every chapter-35 concept (EWUI `Element` builder, Tailwind classes, event
routing, `update()`, `focus()`, overlays) applies unchanged to EWUI Kit
widgets.

---

## 36.1 Conventions shared by all EWUI Kit components

### Files and compilation

The Kit classes are compiled into the standalone `libewuikit.a`
(`projects/ewuikit`, library `libs/ewuikit`). Applications link `libewuikit.a` (not system `libwidget++`; see
`demo/demo.mk`) and include:

```cpp
#include <ewui/Ewui.h>     // Element builders, Label, Button, ...
#include <ewui/Kit.h>      // all EWUI Kit components
#include <ewui/ScrollView.h>
using namespace Ewok;
```

`Kit.h` includes `<ewui/Widget.h>`, `<ewui/Container.h>`, `<ewui/LabelButton.h>`,
`<ewui/EditLine.h>`, `<ewui/Button.h>`, and `<ewui/Label.h>`.

### Visual conventions

- Default colours follow the Tailwind slate / indigo palette, with semantic
  accents (sky, emerald, amber, rose, violet) used for status variants. Defaults
  match `KitInternal.h`:

  | Role | Colour |
  | --- | --- |
  | Text | `slate-900 0xff0f172a`, body `slate-800 0xff1e293b`, muted `slate-500 0xff64748b`, faint `slate-400 0xff94a3b8` |
  | Surface | white `0xffffffff`, soft `slate-100 0xfff1f5f9`, soft2 `slate-50 0xfff8fafc` |
  | Lines | `slate-200 0xffe2e8f0` |
  | Primary | `indigo-500 0xff6366f1`, dark `indigo-700 0xff4338ca`, light `indigo-50 0xffeef2ff` |
  | Status | Sky, Emerald, Amber, Rose (+ dark/light pairs), Violet |

- Text is drawn with the `system-cn` font (Noto Sans SC),
  which includes Latin, CJK and common symbols. Code-like content (`Editor`)
  uses the same drawing cache with monospace-style spacing.
- Every component calls `paintStyle(g, theme, r, false)` first when
  `hasStyle()` is true, then only draws its default background when the style
  has no `background`. Thus `setClass("bg-white rounded-xl border border-slate-200")`
  or any Tailwind utility overrides the built-in look.
- Most leaf widgets set `alpha = true` in their constructor so their parent
  repaints behind rounded corners and text-only areas.
- State changes call `update()`, marking the widget dirty; structural changes in
  containers also call `layout()`.

### Interaction conventions

| Event pattern | Where handled |
| --- | --- |
| Click | `onMouse()` for `MOUSE_STATE_CLICK`; coordinates from `getInsidePos()` |
| Hover | `MOUSE_STATE_MOVE` (used by `MenuList`, `ChoicePopup`) |
| Wheel | `MOUSE_STATE_MOVE` + `MOUSE_BUTTON_SCROLL_UP/DOWN` (lists, editor, message scroller) |
| Drag | `MOUSE_STATE_DOWN` → `MOUSE_STATE_DRAG` → `MOUSE_STATE_UP` (scrollbars, `Resizable`) |
| Typing | `RootWidget::focus(this)` on click + `onIM()` (Textarea, CommandPalette) |
| Callbacks | `std::function` setters: `setOnChange`, `setOnSelect`, `setOnPick`, `setOnRowClick`, `setOnRun`, `setOnDismiss`, ... |

### Overlay pattern (`Select`, `Combobox`, `DropdownButton`, `DatePicker`)

Dropdowns and date pickers open a floating widget over the **RootWidget**:

1. `ChoiceController::open(items, selected, searchable, onPick, onClose)`
   (defined in `KitChoice.h`) lazily creates:
   - a full-window invisible `ChoiceCatcher` (dismisses on mouse down), and
   - a `ChoicePopup` card (search header when `searchable`, filtered list,
     hover/selected highlight, check icon, wheel scrolling, keyboard up/down/enter);
2. both are added with `Container::addOverlay()` to the root container and
   positioned below (or above, if there is not enough room) the owner widget;
3. clicking an item calls `onPick(index)` then hides both overlays; clicking
   anywhere else hits the catcher and closes;
4. `DatePicker` uses a dedicated `DateCatcher` and a `Calendar` overlay.

---

## 36.2 Icons

Header: `Kit.h`.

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

`kitDrawIcon` draws vector strokes in a 24×24 grid scaled to `size` pixels;
`Icon` is a widget wrapper that takes its colour from the Tailwind text colour
(`styleTextColor(s, C_BODY)`).

```cpp
Icon* ic = new Icon(IconFolder);
ic->setClass("w-6 h-6 text-indigo-500");

// or inside a Canvas painter:
kitDrawIcon(g, IconCheck, r.x, r.y, 16, 0xff10b981);
```

---

## 36.3 Basic components

### Badge

Status pill with optional leading dot.

```cpp
Badge* b = new Badge("New");
b->setDot(true);                    // adds a small dot before the text
b->setText("Active");
b->setClass("w-20 h-6 rounded-full bg-indigo-500 text-white");
```

API: `Badge(text = "", withDot = false)`, `setText`, `setDot`, `getText`.
Defaults: indigo background, white 11 px bold text.

### Tag

Removable label chip. The close “×” hit area is the rightmost 22 px.

```cpp
Tag* t = new Tag("design", true);
t->setOnClose([]() { /* remove tag */ });
t->setClass("w-24 h-7 rounded-md bg-slate-100 text-slate-700");
```

API: `Tag(text = "", closeable = false)`, `setText`, `setClosable`, `setOnClose`.

### Kbd

Keyboard keycap.

```cpp
Kbd* k = new Kbd("Ctrl");
k->setClass("w-12 h-6 rounded bg-slate-100 text-slate-700");
```

API: `Kbd(text = "")`, `setText`. Default: soft background, 1-px `slate-300`
border, 11 px bold centred text.

### Alert

Inline alert banner with four semantic variants.

```cpp
Alert* a = new Alert("Saved", "Your changes were stored.", AlertSuccess);
a->setVariant(AlertWarning);
a->setDismissible(true);
a->setOnDismiss([]() { /* hide / remove */ });
a->setClass("w-full h-10");
```

API: `Alert(title = "", message = "", variant = AlertInfo)`, `setTitle`,
`setMessage`, `setVariant`, `setDismissible`, `setOnDismiss`.
`KitAlertVariant`: `AlertInfo`, `AlertSuccess`, `AlertWarning`, `AlertError`.

### Spinner

Rotating arc animation driven by `doTimer()`.

```cpp
Spinner* sp = new Spinner();
sp->setClass("w-8 h-8");
```

### Skeleton

Static rounded placeholder block.

```cpp
Skeleton* sk = new Skeleton();
sk->setClass("w-32 h-5 rounded-md bg-slate-200");
```

### Shimmer

Sweeping highlight placeholder; band position advances in `doTimer()`.

```cpp
Shimmer* sh = new Shimmer();
sh->setClass("w-40 h-6 rounded-md bg-slate-200");
```

### Empty

Empty-state placeholder: icon in a soft circle + title + description.

```cpp
Empty* e = new Empty("No files", "Upload to get started", IconFolder);
e->setIcon(IconMail);
e->setClass("w-64 h-28");
```

API: `Empty(title = "", description = "", icon = IconFolder)`, `setTitle`,
`setDescription`, `setIcon`.

### Marker

Small highlighted section marker / chip.

```cpp
Marker* m = new Marker("Chapter 1");
m->setClass("w-28 h-8");
```

API: `Marker(text = "")`, `setText`.

### Bubble

Chat bubble aligned left (incoming) or right (outgoing, indigo).

```cpp
Bubble* b = new Bubble("Hello! How are you?", false);
b->setRightAligned(true);
b->setText("Great, thanks!");
b->setClass("w-44 h-11");
```

API: `Bubble(text = "", rightSide = false)`, `setText`, `setRightAligned`.

### Attachment

File attachment card: file icon, name, size text and optional remove “×”.

```cpp
Attachment* a = new Attachment("report.pdf", "2.4 MB");
a->setRemovable(true);
a->setOnRemove([]() { /* remove */ });
a->setClass("w-44 h-11");
```

API: `Attachment(name = "", sizeText = "")`, `setName`, `setSizeText`,
`setRemovable`, `setOnRemove`.

### Clipboard

Copy button that shows a copied state for a short timer.

```cpp
Clipboard* c = new Clipboard("npm i widget++", "Copy");
c->setOnCopied([](const std::string& v) { /* put on clipboard */ });
c->setClass("w-36 h-9 rounded-lg bg-indigo-500 text-white");
```

API: `Clipboard(value = "", caption = "Copy")`, `setText`, `setLabel`,
`setOnCopied`. Clicking invokes `onCopied(text)` and displays “Copied” briefly
(internal timer).

### GroupBox

Titled container frame; children are laid out inside the frame.

```cpp
GroupBox* gb = new GroupBox("Account");
Element gbEl(gb);
gbEl.child(label("Ewok · Developer").w_full().h_full().text_center()
    .text_sm().text_color("slate-600"));
gbEl.setClass("w-56 h-28");
```

API: `GroupBox(title = "")`, `setTitle`; inherits `Container` (vertical by
default, `pt-3` style). The default frame is a rounded border with the title
breaking the top edge.

### DescriptionList

Two-column key/value table with 30-px rows and dividers.

```cpp
DescriptionList* dl = new DescriptionList();
dl->addItem("Name", "EwokOS");
dl->addItem("Version", "0.2.0");
dl->addItem("Platform", "AArch64 / QEMU");
dl->setClass("w-72 h-24");
```

API: `addItem(key, value)`, `clear()`. Keys are muted left-aligned; values are
bold right-aligned.

### DiffView

Line-based diff display.

```cpp
DiffView* dv = new DiffView();
dv->addLine(0, "void init() {");   // 0 context, 1 added, 2 deleted
dv->addLine(2, "    setup_old();");
dv->addLine(1, "    setup_new();");
dv->addLine(0, "}");
dv->setShowNumbers(true);
dv->setClass("w-full h-24");
```

API: `addLine(kind, text)`, `clear()`, `setShowNumbers(bool)`. Added lines use
emerald background, deleted lines rose, context lines white; 20-px rows.

### Rating

Star rating with click-to-set.

```cpp
Rating* r = new Rating(4, 5);
r->setOnChange([](int v) { /* 1..5 */ });
r->setClass("w-32 h-8");
```

API: `Rating(value = 0, maxValue = 5)`, `setValue(v, notify = false)`,
`getValue`, `setOnChange`.

### Stepper

Numbered step indicator with active highlighting.

```cpp
Stepper* st = new Stepper();
std::vector<std::string> steps;
steps.push_back("Account");
steps.push_back("Profile");
steps.push_back("Done");
st->setSteps(steps);
st->setActive(1);
st->setOnChange([](int i) { /* step clicked */ });
st->setClass("w-80 h-14");
```

API: `setSteps(vector<string>)`, `setActive(i, notify = false)`, `getActive`,
`setOnChange`. Clicking a step selects it.

### StatusBar

Three-segment status bar (left / centre / right).

```cpp
StatusBar* sb = new StatusBar("Ready", "line 12", "UTF-8");
sb->setLeft("Saving...");
sb->setClass("w-56 h-7");
```

API: `StatusBar(left = "", center = "", right = "")`, `setLeft`, `setCenter`,
`setRight`.

### Sidebar

Vertical navigation list with icons and an indigo selected pill.

```cpp
Sidebar* nav = new Sidebar();
nav->addItem("Basics", IconStar);
nav->addItem("Forms", IconEdit);
nav->addItem("Layout", IconFolder);
nav->addItem("Advanced", IconSettings);
nav->setSelected(0);
nav->setItemHeight(32);
nav->setOnChange([](int index) { /* switch page */ });
nav->setClass("w-full flex-1");
```

API: `addItem(label, icon = IconNone)`, `setSelected(i, notify = false)`,
`getSelected`, `setItemHeight(h)`, `setOnChange`.

---

## 36.4 Form components

### Textarea

Multi-line editable text box; supports focus, cursor, typing and Enter.

```cpp
Textarea* ta = new Textarea("Write a message...", "Your message");
ta->setClass("w-72 h-24");
ta->setOnChange([](const std::string& value) { /* ... */ });
```

API: `Textarea(initial = "", placeholder = "")`, `setContent`, `getContent`,
`setPlaceholder`, `setOnChange`. Click to focus; text keys, Backspace and Enter
arrive via `onIM()`.

### InputGroup

Container combining a prefix label, an `EditLine` and a suffix label.

```cpp
InputGroup* ig = new InputGroup("Search...");
ig->setPrefix("$");
ig->setSuffix(".com");
ig->setClass("w-72 h-10");
EditLine* edit = ig->getEdit();   // customize or read the inner EditLine
```

API: `InputGroup(placeholder = "")`, `setPrefix`, `setSuffix`, `getEdit`.
Default layout is `flex flex-row w-full h-10 rounded-lg border overflow-hidden`
with `EditLine` set to `flex-1`.

### Select

Single-choice dropdown with overlay list.

```cpp
Select* sel = new Select("Pick a fruit");
std::vector<std::string> opts;
opts.push_back("Apple");
opts.push_back("Banana");
opts.push_back("Cherry");
sel->setOptions(opts);
sel->setSelected(0);
sel->setOnChange([](int index) { /* picked */ });
sel->setClass("w-40 h-10");
```

API: `Select(placeholder = "Select...")`, `setOptions`, `setSelected(index, notify = false)`,
`getSelected`, `getSelectedText`, `setOnChange`. Click opens the
`ChoiceController` overlay below the widget.

### Combobox

Searchable dropdown: the popup has a search header and filters as you type.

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

API: `Combobox(placeholder = "Search...")`, `setOptions`, `setValue(v, notify = false)`,
`getValue`, `setOnChange`.

### Calendar

Month grid with previous/next arrows and day selection.

```cpp
Calendar* cal = new Calendar(2026, 12, 26);
cal->setOnSelect([](int year, int month, int day) { /* ... */ });
cal->setDate(2026, 12, 26);
cal->setClass("w-64 h-[220px]");
```

API: `Calendar(y = 2026, m = 12, d = 0)` (`day == 0` means none selected),
`setDate(y, m, d)`, `getDate(y, m, d)`, `setOnSelect(y, m, d)`,
static `daysInMonth(y, m)` and `weekdayOf(y, m, d)` (0 = Sunday).

### DatePicker

Date display field that opens a `Calendar` overlay on click.

```cpp
DatePicker* dp = new DatePicker(2026, 12, 26);
dp->setOnChange([](int y, int m, int d) { /* ... */ });
dp->setClass("w-40 h-10");
```

API: `DatePicker(y = 2026, m = 12, d = 26)`, `setDate`, `getDate`,
`setOnChange`. The calendar overlay is positioned below (or above) the field
and dismisses when clicking elsewhere.

### TimeField

Hour / minute / second three-box time editor; clicking the upper half of a box
increments it, the lower half decrements it.

```cpp
TimeField* tf = new TimeField(9, 30, 0);
tf->setOnChange([](int h, int m, int s) { /* ... */ });
tf->setTime(9, 30, 0);
tf->setClass("w-48 h-10");
```

API: `TimeField(h = 0, m = 0, s = 0)`, `setTime`, `setOnChange`.

### ColorPicker

Swatch grid; default palette has 12 colours.

```cpp
ColorPicker* cp = new ColorPicker();
cp->setSelected(0);
cp->setOnChange([](uint32_t argb) { /* 0xAARRGGBB */ });
cp->setClass("w-80 h-20");
```

API: `ColorPicker()`, `setColors(vector<uint32_t>)`, `setSelected(index, notify = false)`,
`getSelected`, `getColor`, `setOnChange`.

### Form and FormItem

Form container + labelled field wrapper (label, control host, hint).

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

API: `Form()` (vertical container, class `flex flex-col gap-4 w-full`),
`FormItem(label = "", description = "")`, `setLabel`, `setDescription`,
`setControl(Widget*)`, `getControlHost()`.

### SpeechButton

Voice-input style button: toggles recording state and increments a seconds
counter on timer ticks (UI demonstration; no audio capture).

```cpp
SpeechButton* sb = new SpeechButton("Hold to talk");
sb->setOnStateChange([](bool recording) { /* ... */ });
sb->setClass("w-52 h-10");
```

API: `SpeechButton(text = "Hold to talk")`, `isRecording()`,
`setOnStateChange(bool)`. Click toggles; while recording it shows “Recording Ns”.

### Settings

Settings list with three row kinds: toggle, value, navigation chevron.

```cpp
Settings* st = new Settings();
st->addRow(SettingsRow("Dark mode", "Use dark colors", 0, true));
st->addRow(SettingsRow("Language", "Display language", 1, false, "English"));
st->addRow(SettingsRow("About", "Version 0.2.0", 2));
st->setOnToggle([](int row, bool on) { /* ... */ });
st->setOnActivate([](int row) { /* ... */ });
st->setClass("w-96 h-44");
```

API: `addRow(const SettingsRow&)`, `clear()`, `setOnToggle(row, on)`,
`setOnActivate(row)`. `SettingsRow(title, description, kind, on, value)` with
`kind`: `0` toggle, `1` value + chevron, `2` chevron. Row height is 56 px.

### Questionnaire

Multi-question survey card: progress bar, question title, option rows; choosing
an option advances to the next question and fires `onComplete` on the last.

```cpp
Questionnaire* q = new Questionnaire();
std::vector<std::string> opts;
opts.push_back("Search engine");
opts.push_back("Friend recommendation");
q->addQuestion("How did you hear about us?", opts);
q->setOnComplete([](const std::vector<int>& answers) { /* ... */ });
q->setClass("w-[440px] h-[220px]");
```

API: `addQuestion(title, options)`, `setOnComplete`.

---

## 36.5 Layout components

### ItemList

Scrollable single-column list with selection highlight and wheel scrolling.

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

API: `addItem`, `clear`, `setSelected(i, notify = false)`, `getSelected`,
`setItemHeight(h)`, `setOnSelect`. Scrollbar appears only when content exceeds
the area.

### VirtualList

Scaled list that draws only visible rows (recommended for large data sets).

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

API: `setItems`, `addItem`, `count()`, `setItemHeight(h)`,
`setSelected(i, notify = false)`, `getSelected`, `setOnSelect`.

### Table and DataTable

Column table with header, resizable-proportional column widths, zebra rows,
selected row highlight, optional sorting.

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

API: `setColumns`, `addRow`, `clear`, `setSelectedRow(r, notify = false)`,
`getSelectedRow`, `setSortable`, `setOnRowClick`, `setOnSort`. Column widths are
proportional to natural text widths and fill the widget width. Sorting compares
numbers numerically and text lexically; `Table` toggles ascending/descending when
clicking the same header again, while `DataTable` always restarts ascending.

### TreeView

Expandable tree with indentation, chevrons, file icons and selection.

```cpp
TreeView* tv = new TreeView();
int src = tv->addNode("src");
int lib = tv->addNode("widget++", src);
tv->addNode("KitBasic.cc", lib);
tv->addNode("KitForm.cc", lib);
tv->addNode("KitLayout.cc", lib);
tv->setSelected(2);
tv->setOnSelect([](int index) { /* node index */ });
tv->setClass("w-72 h-44");
```

API: `addNode(label, parent = -1)` returns the new node index; `clear`,
`setSelected(i, notify = false)`, `getSelected`, `setOnSelect`. Clicking the
chevron toggles expansion; clicking the row selects it.

### Dock

Tabbed page container: a tab bar at the top and one visible page below.

```cpp
Dock* dock = new Dock();
Label* p1 = new Label("Overview");
p1->setClass("w-full h-full text-center text-sm text-slate-600");
Label* p2 = new Label("Details");
p2->setClass("w-full h-full text-center text-sm text-slate-600");
dock->addPage("Overview", p1);
dock->addPage("Details", p2);
dock->setOnChange([](int index) { /* tab switched */ });
dock->setClass("w-full h-36");
```

API: `addPage(title, Widget* page)` (adopts the page), `setActive(index, notify = false)`,
`getActive`, `setOnChange`. Header height is 36 px.

### GridLayout

Fixed-column grid container; visible children are distributed in row-major order.

```cpp
GridLayout* grid = new GridLayout(3, 8);   // 3 columns, 8 px gap
for(int i = 0; i < 6; i++) {
    char buf[16];
    snprintf(buf, sizeof(buf), "Cell %d", i + 1);
    grid->add(label(buf).w_full().h_full().rounded_lg().bg("indigo-50")
        .text_center().text_sm().text_color("indigo-700").release());
}
grid->setClass("w-full h-36");
```

API: `GridLayout(columns = 3, gap = 8)`, `setColumns(n)`, `setGap(px)`.
Only visible children participate.

### Carousel

Paged container with prev/next chevrons, dots, and `onChange`.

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

API: `addPage(Widget*)`, `setCurrent(index, notify = false)`, `getCurrent`,
`pageCount`, `setOnChange`. Footer height is 34 px.

### Resizable

Two-panel container with a draggable 6-px divider.

```cpp
Resizable* res = new Resizable(NULL, NULL, true, 40);  // horizontal, 40%
Label* left = new Label("Left pane");
left->setClass("w-full h-full text-center bg-indigo-50 text-indigo-700 rounded-xl");
Label* right = new Label("Right pane");
right->setClass("w-full h-full text-center bg-sky-50 text-sky-700 rounded-xl");
res->setPanels(left, right);
res->setClass("w-full h-32");
```

API: `Resizable(first = NULL, second = NULL, horizontalSplit = true, percent = 50)`,
`setPanels(a, b)`, `setRatio(percent)`, `getRatio`. Dragging updates the ratio in
the range 10%–90%.

### Chart

Bar or line chart with gridlines and axis labels.

```cpp
Chart* chart = new Chart("Weekly downloads", 0);  // 0 bars, 1 line
std::vector<float> vals;
vals.push_back(12); vals.push_back(18); vals.push_back(9); vals.push_back(22);
chart->setValues(vals);
std::vector<std::string> labels;
labels.push_back("A"); labels.push_back("B"); labels.push_back("C"); labels.push_back("D");
chart->setLabels(labels);
chart->setMode(1);                 // switch to line mode
chart->setClass("w-80 h-44");
```

API: `Chart(title = "", mode = 0)`, `setValues`, `setLabels`, `setMode`.

### Plot

Auto-scaled XY line plot with gridlines and axis range labels.

```cpp
Plot* plot = new Plot("Temperature");
std::vector<float> xs, ys;
for(int i = 0; i < 7; i++) { xs.push_back((float)i); ys.push_back(14.0f + (i * 3) % 11); }
plot->setPoints(xs, ys);
plot->setClass("w-80 h-44");
```

API: `Plot(title = "")`, `setPoints(xs, ys)`.

---

## 36.6 Advanced components

### Message and MessageScroller

Chat message widgets; `MessageScroller` lays out a scrollable conversation.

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

API: `Message(name = "", time = "", body = "", own = false)`, `setData`;
`MessageScroller::addMessage`, `setMessages`, `scrollToEnd()`, `clear()`. Own
messages are right-aligned indigo bubbles; incoming messages are left-aligned
soft bubbles. Text wraps to 3/4 of the widget width and the scroller supports
wheel scrolling with a scrollbar.

### Notification

Notification card with variant icon, accent bar, title, body and a close “×”.

```cpp
Notification* n = new Notification("Build succeeded", "All targets compiled.",
    AlertSuccess);
n->setOnDismiss([]() { /* remove from parent */ });
n->setClass("w-full h-16");
```

API: `Notification(title = "", body = "", variant = AlertInfo)`, `setTitle`,
`setBody`, `setVariant`, `setOnDismiss`. Clicking the top-right close icon
calls `onDismiss`.

### DialogBox and AlertDialogBox

Modal dialogs drawn as a full-window overlay: dim backdrop, centred card, title,
wrapped message, confirm and optional cancel buttons. Click outside the card,
click Cancel, or press Esc to cancel.

```cpp
std::shared_ptr<DialogBox> dlg = std::make_shared<DialogBox>(
    "Delete project?",
    "This will permanently remove the project and all of its files.");
dlg->setButtons("Delete", "Cancel");
dlg->setOnConfirm([]() { /* delete */ });
dlg->setOnCancel([]() { /* cancelled */ });

button("Dialog").on_click([dlg, root]() { dlg->open(root); });

std::shared_ptr<AlertDialogBox> adlg = std::make_shared<AlertDialogBox>(
    "Unsaved changes", "You have unsaved changes. Discard them?", AlertWarning);
adlg->setButtons("Discard", "Keep editing");
```

API: `DialogBox(title = "", message = "")`, `setButtons(confirm, cancel = "")`
(empty cancel hides it), `setOnConfirm`, `setOnCancel`, `open(RootWidget*)`,
`close()`, `isOpen()`. `AlertDialogBox(title, message, variant = AlertWarning)`
adds a variant-coloured icon circle (info/success/warning/error). Both add
themselves to the root overlay list in `open()` and remove themselves in
`close()` / destructor; they handle Esc via `onIM`.

### Sheet

Right-side sliding panel over a dim backdrop.

```cpp
Sheet* sheet = new Sheet("Notifications",
    "You're all caught up. New alerts will appear here as they arrive.");
sheet->setOnClose([]() { /* ... */ });
sheet->open(root);                     // close via backdrop click, X icon or Esc
```

API: `Sheet(title = "", message = "")`, `setOnClose`, `open(RootWidget*)`,
`close()`. Panel width is 42% of the window capped to 380 px (minimum 220 px).

### MenuList

Inline vertical menu with hover highlight.

```cpp
MenuList* menu = new MenuList();
menu->addItem("New file");
menu->addItem("Open...");
menu->addItem("Save");
menu->setOnPick([](int index) { /* ... */ });
menu->setClass("w-36 h-36");
```

API: `addItem`, `setItems`, `setOnPick`.

### DropdownButton

Button with a chevron that opens a `ChoiceController` item list below it.

```cpp
DropdownButton* dd = new DropdownButton("Actions");
dd->addItem("Rename");
dd->addItem("Duplicate");
dd->addItem("Delete");
dd->setOnPick([](int index) { /* ... */ });
dd->setClass("w-32 h-10");
```

API: `DropdownButton(label = "Actions")`, `addItem`, `setItems`, `setOnPick`.

### CommandPalette

Searchable command list: search field, filtered results, highlighted row.

```cpp
CommandPalette* cp = new CommandPalette();
cp->addCommand("Open settings");
cp->addCommand("Toggle dark mode");
cp->addCommand("Reload window");
cp->setOnRun([](int index) { /* run command */ });
cp->setClass("w-80 h-48");
```

API: `addCommand`, `setCommands`, `setOnRun`. Click the search row to focus;
then type to filter, use Up/Down to move the highlight, Enter calls `onRun`.
Backspace erases; clicking a row runs it immediately.

### Popover and HoverCard

Floating card look for contextual information.

```cpp
Popover* pop = new Popover("Popover", "Contextual information shown in a floating card.");
pop->setTitle("Title");
pop->setText("Body text");
pop->setClass("w-44 h-28");

HoverCard* hc = new HoverCard("Hover Card", "Rich preview with title and description.");
```

API: `Popover(title = "", text = "")`, `setTitle`, `setText`; `HoverCard` adds a
tinted border. Both draw a drop shadow, rounded white card, bold title (13 px)
and wrapped muted body (12 px).

### Tooltip

Dark rounded bubble with centred light text.

```cpp
Tooltip* tip = new Tooltip("Tooltip");
tip->setText("Copy to clipboard");
tip->setClass("w-28 h-7");
```

API: `Tooltip(text = "")`, `setText`.

### FocusTrap

Container that keeps keyboard focus inside its subtree: pressing Tab cycles
the focus through direct visible children.

```cpp
FocusTrap* trap = new FocusTrap();
trap->setClass("w-full h-[72px] flex flex-row gap-2 items-center");
trap->add(button("Button A").raw_class("w-[112px] h-9").rounded_lg()
    .bg("indigo-500").text_color("white").text_sm().font_semibold().release());
trap->add(button("Button B").raw_class("w-[112px] h-9").rounded_lg()
    .bg("sky-500").text_color("white").text_sm().font_semibold().release());
```

API: `FocusTrap()` (inherits `Container`). Tab handling only applies when the
focus is inside this subtree or unset; otherwise events pass through to
`Container::onEvent()`.

### ThemeSwitcher

Label + switch row that toggles `RootWidget::setStyleTheme()` (dark / light).

```cpp
ThemeSwitcher* ts = new ThemeSwitcher("Dark mode");
ts->setOnChange([](bool dark) { /* ... */ });
ts->setClass("w-full h-11");
```

API: `ThemeSwitcher(label = "Dark mode")`, `setOnChange(bool)`. Pair it with
`dark:` variants on your layout classes for a visible theme change.

### Editor

Read-only dark code editor with line numbers, lightweight syntax colouring,
language label and wheel scrolling.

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

API: `Editor(lang = "cpp")`, `setText(code)` (splits into lines, resets scroll),
`setLanguage(lang)`. Highlighting rules: comments (`//`, `#`) slate, strings
emerald, numbers amber, keywords violet, other code slate-200, punctuation
slate-400. The header shows three dots and the language label.

---

## 36.7 Composite example: building a page with EWUI Kit

This is the core pattern used by `ewuiKitDemo` (simplified):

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

    /* left navigation */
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

    /* scrollable right pane */
    ScrollView* scroll = new ScrollView();
    Element scrollEl(scroll);
    scrollEl.flex_1().h_full();
    view.children(sidebar, scrollEl);

    /* one card */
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
    scroll->setContentHeight(16 + 16 + 120);   // p-4 top/bottom + card height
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

Key points:

- the `Sidebar` is switched via `setOnChange`; on each switch call
  `scroll->clearContent()` first, then rebuild content;
- the scroll content height must equal `p-4` top/bottom (32 px) plus the sum of
  card heights plus `gap-3` (12 px) between them;
- keep `RootWidget* rootWidget` around for modals (`DialogBox::open(rootWidget)`).

---

## 36.8 The `ewuiKitDemo` showcase

`projects/ewuikit/demo/ewuiKitDemo/` (part of the standalone EWUI Kit
project, registered in `projects/Makefile`) has
four pages switched from a `Sidebar`:

| Page | Cards |
| --- | --- |
| Basics | Badge/Tag/Kbd, Icon, Alert variants, Spinner/Skeleton/Shimmer/Empty, Marker/Bubble/Attachment/Clipboard, GroupBox/DescriptionList, DiffView, Rating/Stepper/StatusBar |
| Forms | Textarea/InputGroup, Select/Combobox/DatePicker/TimeField, Calendar, ColorPicker, SpeechButton, Form/FormItem, Settings, Questionnaire |
| Layout | ItemList/VirtualList, Table/DataTable, TreeView, Dock, GridLayout, Carousel, Resizable, Chart/Plot |
| Advanced | Message/MessageScroller, Notification, MenuList/DropdownButton/Popover/HoverCard/Tooltip, CommandPalette/ThemeSwitcher/FocusTrap, Dialog/AlertDialog/Sheet, Editor |

Build and run:

```sh
make -C projects/ewuikit ARCH=aarch64 HW=virt   # SDK (if not built yet)
make -C projects/ewuikit ARCH=aarch64 HW=virt            # libewuikit.a + demo
# in QEMU: /apps/ewuiKitDemo/ewuiKitDemo
```

See [`projects/ewuikit/demo/ewuiKitDemo/README.md`](../../projects/ewuikit/demo/ewuiKitDemo/README.md)
for the full per-card breakdown, interaction details, and the "add a page"
tutorial.

Known simplifications (documented for users):

- `SpeechButton` shows recording state and a timer only; it does not capture
  audio;
- `Editor` is a read-only highlighted view;
- `Chart` / `Plot` display static data (no zoom or interactive points);
- dropdown overlay controllers are cached per widget instance for the lifetime
  of the application (fine for long-lived pages).

---

## 36.9 Extending the Kit

To add a new EWUI Kit component:

1. Declare the class in `projects/ewuikit/libs/ewuikit/include/ewui/Kit.h` (public section `styleType()`,
   constructor, setters/getters, `std::function` callbacks; protected
   `onRepaint`, `onMouse`, `onIM`, `doTimer` as needed);
2. Implement it in `projects/ewuikit/libs/ewuikit/src/KitBasic.cc` (visual/display),
   `KitForm.cc` (forms) or `KitLayout.cc` (layout/advanced), using the helpers in `KitInternal.h`
   (`font()`, `text()`, `textW()`, `textIn()`, `fillR()`, `strokeR()`, `mix()`,
   `styleTextColor()`, `chipText()`, `drawSwitchTrack()`);
3. follow the painting convention:

```cpp
void MyWidget::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
    if(hasStyle())
        paintStyle(g, theme, r, false);
    const Style* s = computedStyle();
    if(s == NULL || !s->hasBackground)
        fillR(g, r.x, r.y, r.w, r.h, 10, C_SURFACE);
    if(s == NULL || s->borderWidth <= 0)
        strokeR(g, r.x, r.y, r.w, r.h, 10, 1, C_LINE);
    /* draw content with text(), kitDrawIcon(), ... */
}
```

4. use `C_*` palette constants from `KitInternal.h` so the new component matches
   the rest of the Kit;
5. for dropdown-style widgets, reuse `ChoiceController` from `KitChoice.h`;
   for modals, follow the `DialogBox`/`Sheet` overlay pattern
   (`open(RootWidget*)` / destructor `removeOverlay`);
6. rebuild `libewuikit.a` (`make -C projects/ewuikit ARCH=aarch64 HW=virt`) and
   add the component to `projects/ewuikit/demo/ewuiKitDemo` (or a new card in the
   corresponding page).

Continue to [Chapter 35](35-widget-tailwind.md) for the core Widget++ toolkit
and the EWUI builder.
