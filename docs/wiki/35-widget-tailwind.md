# 35. Widget++, Tailwind CSS and the EWUI Builder: Application and Core Control Development

> Language: **English** | [中文](35-widget-tailwind.zh.md)

This chapter is the developer guide to **Widget++**, EwokOS's native C++ GUI
toolkit, and to the two layers built on top of it:

- the **Tailwind CSS style engine** — `ewui/Style.h`, `ewui/Style.cc`;
- the **EWUI declarative builders** — `ewui/Ewui.h`.

Every control that existed before the EWUI work is covered here, one by one,
with its header, key API and a small usage snippet. The 59 new Tailwind-styled
**EWUI Kit** components are documented separately in
[Chapter 36](36-ewui-kit.md).

Source map:

| Path | What it is |
| --- | --- |
| `projects/ewuikit/libs/ewuikit/include/ewui/` | Public headers (`Widget.h`, `Container.h`, `RootWidget.h`, `Style.h`, `Ewui.h`, `ScrollView.h`, `Markdown.h`, ...) |
| `projects/ewuikit/libs/ewuikit/src/` | Implementations (`Style.cc`, `Markdown.cc`, `MarkdownMath.cc`, core controls, ...) |
| `projects/ewuikit/` | Standalone EWUI project: `libs/ewuikit` (extended toolkit + EWUI Kit → `libewuikit.a`), `docs/`, `demo/` (all five demo apps) |
| `system/xwin/libs/widget++/` | Original upstream Widget++ (identical to master, untouched; not linked by EWUI apps) |
| `system/xwin/libs/widget++/include/WidgetEx/` | Legacy extended widgets (dialogs, popups, menus, file console, JSON layout) |
| `projects/ewuikit/demo/tailwindDemo/` | Minimal Tailwind + EWUI demo |
| `projects/ewuikit/demo/widgetGallery/` | Core control overview |
| `projects/ewuikit/demo/widgetLab/` | Interactive reference for every core control with live preview, code, properties, styles, events and composition notes |
| `projects/ewuikit/demo/markdownDemo/` | Markdown control demo |
| `projects/ewuikit/demo/ewuiKitDemo/` | Showcase for every EWUI Kit component (see Chapter 36) |
| `projects/ewuikit/docs/ewui-core.md` | Quick reference for the style engine, builders and core controls |
| `projects/ewuikit/docs/README.md` | EWUI Kit component reference |

---

## 35.1 Architecture in one picture

```
          ┌──────────────────────────────────────────────┐
 apps     │ widgetLab · ewuiKitDemo · markdownDemo       │
          │ tailwindDemo · widgetGallery · your app      │
          └───────────────────────┬──────────────────────┘
                                  │ EWUI Element builders  (Ewui.h)
                                  │ setClass()/addClass()  (Tailwind)
          ┌───────────────────────▼──────────────────────┐
          │ Widget++ tree                                │
          │   RootWidget ─ Container ─ Widget            │
          │   WidgetWin (XWin window, event loop)        │
          └───────────────────────┬──────────────────────┘
                                  │ paintStyle / layoutStyled
          ┌───────────────────────▼──────────────────────┐
          │ Style engine  Style::resolve()  (Style.cc)   │
          │ Tailwind class string → Style struct         │
          └───────────────────────┬──────────────────────┘
                                  │
          ┌───────────────────────▼──────────────────────┐
          │ libgraph (drawing) · libfont (FreeType text) │
          │ x++/XWin (window protocol)                   │
          └──────────────────────────────────────────────┘
```

Key runtime mechanics:

1. **`Widget`** is the base class. It carries `area`, visibility, enabled state,
   focus/theme pointers, an optional Tailwind `classes` string, the `paintClip`
   rectangle and the `onClickFunc` callback.
2. **`Container`** derives from `Blank` (which derives from `Widget`). It owns a
   child list, an overlay list and a layout type (`FIXED`, `VERTICAL`,
   `HORIZONTAL`, `OVERLAP`). If any widget in the subtree has a Tailwind class,
   containers switch to **style-driven layout** (`layoutStyled()`) that reads
   `flex-row`/`flex-col`, `gap-*`, padding, borders, widths, `flex-1`, alignment
   and justification from `computedStyle()`.
3. **`RootWidget`** is the top-level container. It stores the focused widget,
   the dragged widget, the multi-touch owner and the palette
   (`setStyleTheme(bool, const StyleTheme*)`). On Linux-like event loops it is
   driven by **`WidgetWin`**, which receives `xevent_t` mouse/keyboard/IM events
   from the X server and routes them through `RootWidget::sendEvent()`.
4. **Event routing**: `Container::onEvent()` walks **overlays last-added-first**,
   then **children last-to-first**, calling each child's virtual `onEvent()`.
   Leaf widgets handle a mouse press only when the pointer is inside their
   screen rectangle (`Widget::onEvent`), call `onMouse()`, and the pressed
   widget receives subsequent drag/up events (`RootWidget::getDraged()`).
   Keyboard/IME events (`XEVT_IM`) go only to the focused widget
   (`RootWidget::getFocused()`).
5. **Painting** is immediate-mode in software: `Widget::repaint()` intersects
   the root area with `paintClip` if clipping is active, calls the virtual
   `onRepaint(g, theme, r)`, and `Container::repaint()` recursively paints
   children then overlays. `RootWidget` can run in full or partial/damage-rect
   mode; `update()` marks a widget dirty and schedules a repaint.
6. **Timers**: `WidgetWin::setTimer(fps)` starts the event-loop timer; widgets
   override `onTimer()`/`doTimer()` for animations (`Spinner`, `Shimmer`,
   `Toast`, `SpeechButton`).

---

## 35.2 A minimal EWUI application

Every EWUI application is a normal EwokOS userland program linked against
`libewuikit.a` (the standalone EWUI toolkit) plus the standard SDK libraries
`libx++`, `libx`, `libfont`, `libgraph`, `libewoksys`, `libewokstl`,
`libtinyjson`, `libclipboard` and `libcxx`. It does **not** link the system
`libwidget++`.

### `projects/ewuikit/demo/helloWidget/Makefile`

```make
TASK = helloWidget
include ../demo.mk
```

Put the app directory under `projects/ewuikit/demo/`, add `helloWidget` to
`DIRS` in `projects/ewuikit/demo/Makefile`, and build from the project:

```sh
make -C projects/ewuikit ARCH=aarch64 HW=virt
# in QEMU: /apps/helloWidget/helloWidget
```

`demo/demo.mk` supplies the shared rules: `include make.inc`, compilation with
the SDK `<ewui/...>` headers, linking `libewuikit.a` (with `-lx++ -lx
-ltinyjson -lclipboard -lewokstl` instead of `-lwidget++`), and installation to
`$(SDK_DIR)/rootfs/apps/$(TASK)/$(TASK)` plus `res/` if present.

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

Build and run:

```sh
make -C projects/ewuikit ARCH=aarch64 HW=virt
make -C porting.qemu/system ARCH=aarch64 x -j8
# in QEMU: /apps/helloWidget/helloWidget
```

Note the two ownership rules for `Element`:

- `Element` is a lightweight handle (shared node with an `adopted` flag).
- `parent.child(elem)` / `parent.children(...)` adopts the child into a
  `Container`; `view.release()` marks the root adopted and hands it to
  `WidgetWin::setRoot()`.

---

## 35.3 Styling with Tailwind CSS

### Enabling styles on a widget

```cpp
label->setClass("h-10 px-3 rounded-xl bg-white border border-slate-200 text-sm text-slate-700");
label->addClass("hover:bg-slate-50");   // append a utility
const Style* s = label->computedStyle(); // resolved for current state
bool styled = label->hasStyle();        // classes non-empty?
```

A widget **without** any class keeps its legacy painting (theme colours,
`paintCaption`, ...). A styled widget usually calls `paintStyle(g, theme, r)`
first inside `onRepaint` and then draws its content on top with colours taken
from `computedStyle()` (for example `s->hasBackground ? s->background : ...`).

### Supported utility classes

| Category | Examples |
| --- | --- |
| Size & spacing | `p-4 px-2.5 pt-[7px] m-1 gap-2 w-full h-[31px] min-w-12 max-h-64 size-5 w-[112px]` |
| Flex & grid | `flex flex-row flex-col flex-wrap flex-1 flex-none items-center justify-between gap-3 grid grid-cols-3` |
| Colours | `bg-slate-900 text-white border-slate-700 bg-[#505050ff] bg-black/50` |
| Paint | `rounded-2xl rounded-full border border-2 shadow-lg shadow-black/20 opacity-40` |
| Typography | `text-xs … text-6xl text-left text-center text-right font-normal font-medium font-semibold font-bold leading-6` |
| Gradients & transforms | `bg-gradient-to-r from-indigo-500 via-violet-500 to-sky-500 bg-gradient-to-br rotate-45 scale-110 translate-x-2` |
| States | `hover:bg-blue-600 active:bg-blue-700 focus:border-2 disabled:opacity-40 dark:bg-slate-800` |
| Widget states | `checked:bg-indigo-500 selected:bg-indigo-50 pressed:bg-indigo-500 aria-expanded:bg-slate-50 indeterminate:...` |
| Breakpoints | `sm:flex-row md:grid-cols-2 lg:p-8 xl:text-lg 2xl:text-xl` |

Dark mode: `RootWidget::setStyleTheme(true)` sets the dark flag and the default
dark palette (`StyleTheme::defaults(true)`); semantic colours such as
`bg-surface`, `text-primary`, `border-line` resolve from the active palette.
Pass a custom `StyleTheme` to `setStyleTheme(true, &palette)` to change it.

### Style closures in the builder

```cpp
Element b = button("Save")
    .bg("indigo-500").text_color("white")
    .hover([](Tw& s) { s.bg("indigo-400"); })
    .disabled([](Tw& s) { s.opacity(40); })
    .dark([](Tw& s) { s.bg("indigo-400"); });
```

`Tw` is the style writer; the lambda body appends utilities with the matching
variant prefix. Breakpoint variants exist as `.sm(...)`, `.md(...)`, `.lg(...)`,
`.xl(...)`, `.xxl(...)`.

### Arbitrary values and colours

- `h-[320px]`, `w-[112px]`, `text-[10px]` accept arbitrary pixel values;
- `bg-[#0f172a]`, `bg-[#0f172aff]`, `bg-white/80` accept hex and opacity;
- in code: `rgb(0x6366f1)` (opaque) and `rgba(0x6366f180)` (with alpha) return
  `Color` values accepted by `.bg(...)` and `.text_color(...)`.

### Legacy vs styled layout

Styled containers use `layoutStyled()` as soon as any widget in their subtree
has classes. Rules of thumb:

- the container needs `flex flex-row` or `flex flex-col`, plus optional `gap-*`,
  `p-*`, `items-*`, `justify-*`;
- a child with an explicit `w-[...]`/`h-[...]` (or `h_10`, `w_full`, ...) uses
  that size; `flex-1` means "take the remaining space with weight 1";
- children without any class share the remaining space equally;
- `grid grid-cols-N` lays children into N equal columns;
- legacy containers (no classes anywhere) keep `VERTICAL` / `HORIZONTAL` /
  `OVERLAP` / manual `onLayout()` behaviour.

---

## 35.4 The EWUI declarative builder (`ewui/Ewui.h`)

`ewui/Ewui.h` provides a fluent, chainable API in the style of EWUI-style
declarative UI code:

```cpp
#include <ewui/Ewui.h>
using namespace Ewok;

Element rootEl = root().flex().flex_col().size_full().p_6().gap_4()
    .bg("slate-50").dark([](Tw& s) { s.bg("slate-900"); });
```

### `Element` operations

| Method | Meaning |
| --- | --- |
| `.child(Element)` / `.children(...)` | Add a child to a `Container` (adopts ownership) |
| `.widget()` / `.widgetAs<T>()` | Get the underlying `Widget*` / cast to a concrete type |
| `.raw_class("...")` | Append raw Tailwind classes |
| `.when(cond, fn)` | Conditionally add children/classes |
| `.styled(fn)` | Run a lambda receiving `Element&` |
| `.on_click(fn)` | Install `Widget::setOnClick` (leaf widgets) |
| `.disable()` / `.enable()` | Toggle the widget |
| `.release()` | Transfer ownership to `WidgetWin` / a manual container |

`Element` also supports style helper methods for every utility token:
`.flex()`, `.flex_row()`, `.flex_col()`, `.flex_1()`, `.items_center()`,
`.justify_center()`, `.gap_2()`, `.p_4()`, `.px_3()`, `.w_full()`, `.h_10()`,
`.size_full()`, `.bg("indigo-500")`, `.text_color("white")`, `.text_sm()`,
`.font_bold()`, `.rounded_xl()`, `.border()`, `.border_color("slate-200")`,
`.shadow_sm()`, `.bg_gradient_to_br()`, `.from("indigo-500")`, `.to("violet-500")`,
and every numeric `w_N` / `h_N` / `p_N` / `m_N` / `gap_N` / `text_N` / `rounded_N`.

### EWUI factories

| Factory | Creates |
| --- | --- |
| `div()`, `root()`, `blank()` | `Container`, `RootWidget`, `Blank` |
| `label(text)` | `Label` |
| `button(text)` | `LabelButton` (clickable label button) |
| `input(text)` | `EditLine` |
| `checkbox(text)`, `radio(text)`, `radioGroup()` | `Checkbox`, `Radio`, `RadioGroup` |
| `toggle(text)`, `toggleGroup()` | `Toggle`, `ToggleGroup` |
| `progress(value)` | `Progress` |
| `collapsible()`, `accordion()`, `accordionItem(...)` | `Collapsible`, `Accordion`, `AccordionItem` |
| `tabs()`, `tab(text)` | `Tabs`, `Tab` |
| `avatar(name, ...)`, `avatarGroup()` | `Avatar`, `AvatarGroup` |
| `link(text, ...)` | `Link` |
| `numberInput(value, min, max, step)` | `NumberInput` |
| `otpInput(count, value)` | `OtpInput` |
| `pagination(pages, page)` | `Pagination` |
| `toolbar()`, `toolbarGroup()`, `toolbarSeparator(horizontal)` | `Toolbar*` |
| `titleBar(title, subtitle)` | `TitleBar` |
| `toast(msg, lifeMs)`, `toastStack(limit)` | `Toast`, `ToastStack` |
| `canvas()` | `Canvas` |
| `markdown(text)` | `Markdown` |

Example — a two-column layout with a sidebar and a counter:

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

## 35.5 Layout, clipping and scrolling

### Container layout modes

| Type | Behaviour |
| --- | --- |
| `Container::FIXED` | Calls the subclass `onLayout()`; children are positioned manually |
| `Container::VERTICAL` | Legacy vertical layout (or styled `flex-col` when styled) |
| `Container::HORIZONTAL` | Legacy horizontal layout (or styled `flex-row`) |
| `Container::OVERLAP` | Every child fills the parent rect |

`setType(Container::FIXED)` is how custom containers (`Dock`, `Carousel`,
`Resizable`, `GridLayout`, `ScrollView`) take control of child geometry: they
override `onLayout()` and call `child->setArea(x, y, w, h)`.

### Clipping

`Container::setClipChildren(true)` restricts every descendant's painting to the
container rectangle. `Widget::repaint()` propagates it through
`paintClip`/`hasPaintClip`, and `paintStyle` intersects shadows and gradients
with the clip. Use it for viewports and scroll areas.

### `ScrollView` (`ewui/ScrollView.h`)

`ScrollView` is a `Container` with a clipped viewport, a content widget, a
draggable scrollbar and wheel/drag scrolling.

```cpp
ScrollView* scroll = new ScrollView();
Element scrollEl(scroll);
scrollEl.flex_1().h_full();

Element col = div().flex().flex_col().gap_3().p_4().w_full();
col.child(card1);
col.child(card2);

scroll->clearContent();                 // drop old page before replacing
scroll->setContent(col.release());      // adopts the content widget
scroll->setContentHeight(16 + 16 + h1 + 12 + h2);  // must match p-4 + gap-3
scroll->layout();
scroll->update();
```

Rules:

- The content widget is positioned at `(0, -scrollY)` with width
  `area.w - 14` (scrollbar strip) and height = `contentHeight`.
- Call `setContentHeight()` whenever the content size changes (for example after
  an `Accordion` expands/collapses).
- `scrollTo(y)` clamps to `[0, contentHeight - area.h]`; `scrollBy(dy)` wraps it.
- Interactions: wheel up/down (56 px per notch), click-and-drag on empty
  content space, scrollbar thumb drag or track click.

### Other scrolling and split widgets

| Widget | Header | Role |
| --- | --- | --- |
| `Scrollable` | `ewui/Scrollable.h` | Abstract base with scrollbars; subclasses implement `onScroll()` and `updateScroller()` |
| `Scroller` | `ewui/Scroller.h` | Standalone scrollbar attached via `setScrollerV()/setScrollerH()` |
| `List` / `ListBase` | `ewui/List.h` | Virtualized list of items (`setItemNum`, `drawItem` in subclass, `select(index)`) |
| `Grid` | `ewui/Grid.h` | `Grid` of items (`setItemSize(w, h)`) |
| `Tree` | `ewui/Tree.h` | Tree view base (custom `TreeNode::draw`) |
| `Columns` | `ewui/Columns.h` | Table-like virtualized columns (`add(title, width)`, `drawItem`) |
| `Splitter` / `Split` | `ewui/Splitter.h` | Draggable splitter bar and split pane |
| `Stage` | `ewui/Stage.h` | Container that shows one active child (`active(widget)`) |

---

## 35.6 Core control tutorial (every pre-EWUI-Kit control)

Each section lists the header, `styleType()`, key API and an example.

### Label

Header: `ewui/Label.h` · `styleType() == "Label"`.

```cpp
Label* l = new Label("Status: ready");
l->setClass("h-6 text-left text-sm text-slate-700");
l->setLabel("Status: updated");         // update text
const std::string& text = l->getLabel();
```

Typical classes: `h-*`, `text-left/center/right`, `text-xs…text-6xl`,
`font-semibold/bold`, `text-slate-*`, `p-*`.

> Chinese text in a `Label` uses the label's font from `XTheme`. When you create
> a `Label` inside a Kit/legacy container whose theme lacks CJK glyphs, either
> use a `system-cn` theme (`theme->dup()`), or use a `RichText`/`Markdown`
> widget, or draw text with `Kit::text()`.

### Button, LabelButton, RoundButton, RoundLabelButton

Headers: `ewui/Button.h`, `ewui/LabelButton.h`, `ewui/RoundButton.h`,
`ewui/RoundLabelButton.h`.

`Button` is the base pressable widget; `LabelButton` paints a label on it;
`RoundButton`/`RoundLabelButton` are the circular variants.

| API | Meaning |
| --- | --- |
| `LabelButton(const string& label)` | Button with caption |
| `setLabel(text)` | Change caption |
| `setSelected(bool)`, `setBusy(bool)`, `setExpanded(bool)`, `setHasPopup(bool)` | State flags used by `selected:`/`aria-expanded:` and friends |
| `setOnClick(std::function<void()>)` | Inherited from `Widget`; fires on a click |

```cpp
Button* b = new Button();
b->setClass("w-10 h-10 rounded-full bg-indigo-500");
b->setOnClick([]() { /* action */ });

LabelButton* save = new LabelButton("Save");
save->setClass("h-10 px-4 rounded-lg bg-indigo-500 text-white text-sm font-semibold");
save->setOnClick([]() { /* ... */ });

RoundButton* round = new RoundButton();
round->setRound(22, 2);          // corner radius, outline width
round->setClass("w-11 h-11 bg-indigo-500");
```

### EditLine (Input)

Header: `ewui/EditLine.h` · `styleType() == "Input"`.

```cpp
EditLine* e = new EditLine();
e->setClass("h-10 w-full px-3 rounded-lg bg-white border border-slate-300 text-sm");
e->setPlaceholder("Type a note...");
e->setMaxLength(64);
e->setOnChange([](const std::string& s) { /* live value */ });
e->setOnSubmit([](const std::string& s) { /* Enter pressed */ });
```

Other APIs: `setContent()`, `getContent()`, `setReadonly(true)`,
`setMasked(true)` (password), `submit()`. Click to focus; text keys arrive via
`onIM` and the root's focused-widget routing.

### Checkbox

Header: `ewui/Checkbox.h`.

```cpp
Checkbox* c = new Checkbox();
c->setLabel("Enable notifications");
c->setClass("w-64 h-10 text-sm text-slate-700");
c->setChecked(true);
c->setOnChange([](bool on) { /* ... */ });
```

Supports `setIndeterminate(true)`, `setInvalid(true)`; keyboard activation when
focused; style variants `checked:bg-indigo-500`, `indeterminate:...`.

### Radio and RadioGroup

Header: `ewui/Radio.h`.

```cpp
RadioGroup* g = new RadioGroup();
g->setAxis(true);              // horizontal
Radio* a = new Radio(); a->setLabel("Alpha");
Radio* b = new Radio(); b->setLabel("Beta");
g->add(a); g->add(b);
g->setSelected(0);
g->setOnChange([](int index) { /* ... */ });
```

`RadioGroup::setSelected(index)`, `getSelected()`, arrow keys move the selection
when focused.

### Toggle and ToggleGroup

Header: `ewui/Toggle.h`.

```cpp
ToggleGroup* group = new ToggleGroup();
group->setExclusive(true);
Toggle* bold = new Toggle();
bold->setLabel("Bold");
bold->setClass("h-9 px-3 rounded-lg bg-slate-100 text-slate-700 pressed:bg-indigo-500 pressed:text-white");
group->add(bold);
```

Single `Toggle` exposes `setPressed(bool)`, `isPressed()`, `setOnChange(bool)`.
`ToggleGroup` supports `setExclusive(bool)` and `setOnChange(Toggle*, bool)`.

### SwitchButton

Header: `ewui/SwitchButton.h` · `styleType() == "SwitchButton"`.

```cpp
SwitchButton* sw = new SwitchButton();
sw->setClass("w-16 h-8 rounded-full bg-slate-300 checked:bg-indigo-500");
sw->setOn(true);
sw->setOnSwitch([](bool on) { /* ... */ });  // subclass or setSwitchFunc()
```

`checked:` variant maps to the switch state via `styleChecked()`.

### Slider

Header: `ewui/Slider.h`.

```cpp
Slider* s = new Slider(true);      // true = horizontal
s->setRange(100);
s->setValue(38);
s->setClass("h-7");
```

Subclass hooks: `drawBG()`, `drawPos()`, `onPosChange()`.

### Progress

Header: `ewui/Progress.h`.

```cpp
Progress* p = new Progress(0.62f);  // 0..1
p->setClass("w-full h-4 rounded-full bg-slate-200");
p->setIndicatorClass("bg-indigo-500 rounded-full");
p->setIndeterminate(true);          // animated unknown state
```

### NumberInput

Header: `ewui/NumberInput.h` (Container with minus button, EditLine and plus
button).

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

Header: `ewui/OtpInput.h`.

```cpp
OtpInput* o = new OtpInput();
o->setCount(6);
o->setValue("123456");
o->setOnChange([](const std::string& v) { /* ... */ });
```

Click to focus, type digits; `setCount` controls the number of boxes.

### Pagination

Header: `ewui/Pagination.h`.

```cpp
Pagination* pg = new Pagination();
pg->setPages(12);
pg->setPage(3);
pg->setSiblings(1);
pg->setOnChange([](int page) { /* ... */ });
```

### Tabs and Tab

Header: `ewui/Tabs.h`.

```cpp
Tabs* tabs = new Tabs();
Tab* t1 = new Tab(); t1->setLabel("Overview");
t1->setClass("flex-1 h-10 rounded-lg text-sm font-semibold bg-slate-100 text-slate-600 selected:bg-indigo-500 selected:text-white");
tabs->add(t1);
tabs->setSelected(0);
tabs->setOnChange([](int index) { /* switch page */ });
```

### Accordion and AccordionItem

Header: `ewui/Accordion.h`.

```cpp
Accordion* acc = new Accordion();
acc->setMultiple(true);
AccordionItem* item = new AccordionItem();  // or new SectionItem in widgetLab
item->setValue("props");
item->setTitle("Properties");
item->setContent(myContentWidget);
item->setExpanded(true);
acc->add(item);
acc->setOnChange([](const std::vector<std::string>& open) { /* ... */ });
```

`setHeaderHeight(h)` and `setContentHeight(h)` control the item dimensions;
`getHeaderButton()` gives access to the clickable header widget for styling.
The header is a `LabelButton`; Chinese titles need a `system-cn` theme.

### Collapsible

Header: `ewui/Collapsible.h`.

```cpp
Collapsible* col = new Collapsible();
col->setContent(panelWidget);
col->setOpen(true);
col->setOnChange([](bool open) { /* ... */ });
```

### Avatar and AvatarGroup

Header: `ewui/Avatar.h`.

```cpp
Avatar* av = new Avatar();
av->setName("Ewok");
av->setSrc("/usr/system/icons/ewok.png"); // falls back to initials if missing
av->setFallbackText("EW");
av->setClass("w-8 h-8 rounded-full");

AvatarGroup* group = new AvatarGroup();
group->setLimit(3);
group->setOverflowText("+2");
group->add(av);
```

### Link

Header: `ewui/Link.h`.

```cpp
Link* l = new Link();
l->setText("Documentation");
l->setHref("/docs");
l->setClass("h-6 text-left text-sm text-indigo-600");
l->setOnOpen([](const std::string& href) { /* open */ });
l->setOnPress([]() { /* clicked */ });
```

### Canvas

Header: `ewui/Canvas.h` — custom drawing callback.

```cpp
Element cv = canvas().w_full().h_32();
cv.widgetAs<Canvas>()->setPainter([](graph_t* g, XTheme* theme, const grect_t& r) {
    graph_fill_round(g, r.x, r.y, r.w, r.h, 8, 0xffeef2ff);
    // draw anything with libgraph
});
```

### Toolbar, ToolbarGroup, ToolbarSeparator

Header: `ewui/Toolbar.h`. Containers for toolbars; the separator draws a
1-px divider.

```cpp
Element tb = toolbar().flex().flex_row().items_center().gap_1().h_10().px_2()
    .rounded_lg().bg("white").border().border_color("slate-200");
Element group = toolbarGroup().flex().flex_row().gap_1();
group.children(button("New"), button("Open"));
tb.children(group, toolbarSeparator(), button("Help"));
```

### TitleBar

Header: `ewui/TitleBar.h`.

```cpp
TitleBar* tb = new TitleBar();
tb->setTitle("Widget Lab");
tb->setSubtitle("22 widgets · A-Z");
tb->setClass("w-full h-12");
```

### Toast and ToastStack

Header: `ewui/Toast.h`.

```cpp
ToastStack* stack = new ToastStack(3);
stack->setOnDismiss([](Toast* t) { /* cleanup */ });
Toast* t = stack->push("Saved", 3000);   // message, lifetime in ms
t->setClass("h-8 px-3 rounded-lg bg-emerald-500 text-white text-sm");
```

### List, ListBase, Grid, Tree, Columns

These are the legacy virtualized lists:

- **`List`**: subclass and override `drawItem(g, theme, index, r)`; call
  `setItemNum(n)`, `setItemSize(h)`, `select(i)`; base handles scrolling and
  mouse/keyboard selection.
- **`Grid`**: same as `List` for a grid; `setItemSize(w, h)`.
- **`ListBase`**: common scroll/selection behaviour (`onSelect`, `onEnter`).
- **`Tree`**: `TreeNode` subclasses implement `draw()`; the tree handles
  expand/collapse, scroll and selection.
- **`Columns`**: table-like widget; `add(title, width)` and override
  `drawItem(g, theme, row, col, r)`.

```cpp
class MyList : public List {
protected:
    void drawItem(graph_t* g, XTheme* theme, int32_t i, const grect_t& r) override {
        // draw row i inside r
    }
public:
    MyList() { setItemNum(20); setItemSize(28); }
};
```

### Image

Header: `ewui/Image.h`.

```cpp
Image* img = new Image();
img->loadImage("/usr/system/icons/ewok.png");
img->setClass("w-24 h-24 rounded-xl bg-slate-100");
```

### Text and RichText

- `ewui/Text.h` — scrolling multi-line text (`setContent`, `setFont`,
  `setFontSize`, `setClass`).
- `Text.h` also provides `RichText` (used by widgetLab for rich inline/bold
  runs and code cards).

### Markdown

Header: `ewui/Markdown.h`, implementation `Markdown.cc` + `MarkdownMath.cc`.
Full CommonMark/GFM-subset renderer with math and SVG. See the widget++
README and `projects/ewuikit/demo/markdownDemo/README.md` for the complete syntax
and API reference:

```cpp
Element mdEl = markdown(doc).flex_1().w_full().rounded_2xl().bg("white").p_6();
Markdown* md = mdEl.widgetAs<Markdown>();
md->setBasePath(resDir);   // base directory for relative images/SVG
md->setFontSize(15);
md->setMarkdown(newDoc);
```

### Splitter, Split, Stage, SpriteAnim, SpriteWin

| Widget | Header | Summary |
| --- | --- | --- |
| `Splitter` | `ewui/Splitter.h` | Draggable divider: `attach(widget, after)`, `setWidth()`, `setBarSize()`, `setStep()` |
| `Split` | `ewui/Split.h` | Simple split pane with settable width |
| `Stage` | `ewui/Stage.h` | Shows one active child: `active(widget)` |
| `SpriteAnim` | `ewui/SpriteAnim.h` | Animated sprite widget (`setSprite(file, steps, zoom, fps)`, `setSpriteByScript(file)`) |
| `SpriteWin` | `ewui/SpriteWin.h` | Window base for sprite-based apps |

### WidgetEx legacy extended widgets

| Class | Header | Purpose / key API |
| --- | --- | --- |
| `Dialog`, `Popup` | `WidgetEx/Dialog.h`, `Popup.h` | Base popup windows (`popup(owner, x, y, w, h, title, style)`, `submit(res)`) |
| `ConfirmDialog` | `WidgetEx/ConfirmDialog.h` | Message + OK/Cancel (`setMessage()`) |
| `FileDialog` | `WidgetEx/FileDialog.h` | File picker (`setInitPath()`, `getResult()`) |
| `ColorDialog` | `WidgetEx/ColorDialog.h` | Colour picker (`setColor()`) |
| `FontDialog` | `WidgetEx/FontDialog.h` | Font picker (`getResult()`) |
| `FileWidget` | `WidgetEx/FileWidget.h` | File browser container (`loadDir()`, `onFile/onSelect` hooks) |
| `ConsoleWidget` | `WidgetEx/ConsoleWidget.h` | Terminal-like text console (`push(buf, len)`, `flash()`, `setMaxRows()`) |
| `Menu`, `Menubar` | `WidgetEx/Menu.h`, `Menubar.h` | Popup menus and menu bar (`add(id, title, icon, submenu, func, arg)`) |
| `ComboBox` | `WidgetEx/ComboBox.h` | Legacy dropdown (`addItem`, `setItems`, overlay popup) |
| `LayoutWidget`, `LayoutWin` | `WidgetEx/LayoutWidget.h`, `LayoutWin.h` | JSON-driven UI layouts (`loadConfig(file)`, `createByType()`) |

New applications should prefer the EWUI `Select` / `Combobox` / `DialogBox` /
`Sheet` / `MenuList` components (Chapter 36); the WidgetEx classes remain for
existing apps and JSON layouts.

---

## 35.7 Events, focus, keyboard, overlays and timers

### Mouse events

```cpp
bool MyWidget::onMouse(xevent_t* ev) {
    if(ev->state == MOUSE_STATE_CLICK) {
        gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
        if(p.x >= 0 && p.x < area.w && p.y >= 0 && p.y < area.h) { /* clicked */ }
        return true;
    }
    if(ev->state == MOUSE_STATE_MOVE &&
            ev->value.mouse.button == MOUSE_BUTTON_SCROLL_DOWN) { /* wheel */ }
    return Widget::onMouse(ev);
}
```

- `ev->value.mouse.x/y` are **screen coordinates**; `getInsidePos()` converts
  them to widget-local coordinates (protected `area` uses local coordinates).
- `MOUSE_STATE_DOWN/UP/DRAG/CLICK/MOVE` exist. `MOUSE_STATE_MOVE` carries wheel
  buttons.
- A leaf widget that returns `true` consumes the event; containers stop
  dispatching to later children.
- Clicking a widget focuses it only if it calls `getRoot()->focus(this)`.

### Keyboard / IM events

```cpp
bool MyInput::onIM(xevent_t* ev) {
    if(ev->state != XIM_STATE_PRESS)
        return false;
    uint32_t k = ev->value.im.value;   // ASCII, KEY_UP/DOWN/LEFT/RIGHT, ...
    ...
    return true;
}
```

`XEVT_IM` reaches **only the focused widget** (`RootWidget::getFocused()`).
Call `root->focus(this)` on click to become focusable. Key constants come from
`<ewoksys/keydef.h>` (`KEY_UP`, `KEY_DOWN`, `KEY_ENTER`, `KEY_TAB`, `KEY_ESC`,
`KEY_BACKSPACE`, `KEY_HOME`, `KEY_END`, ...).

### Overlays (in-window popups, modals)

```cpp
Container* root = getRootContainer();     // RootWidget is a Container
root->addOverlay(popupWidget);            // floats above all children
popupWidget->setArea(0, 0, root->getRootArea(false).w, root->getRootArea(false).h);
...
root->removeOverlay(popupWidget);         // unlink without deleting
```

- Overlays receive mouse events **before** normal children (last added first).
- Use an invisible full-window `ChoiceCatcher`-style widget first to dismiss on
  outside clicks (see `projects/ewuikit/libs/ewuikit/src/KitChoice.h` in Chapter 36).
- `Container::clear()` deletes normal children **and** overlays; remove overlays
  yourself first if they are owned elsewhere.

### Timers and animation

```cpp
win.setTimer(16);                  // ~60 fps tick delivered to widgets
void MyWidget::doTimer(uint32_t fps, uint32_t timerSteps) {
    phase++;                       // advance state
    update();                      // schedule repaint
    Widget::doTimer(fps, timerSteps);
}
```

### Forcing a full repaint

`update()` marks the widget dirty. For structural changes (switching pages,
closing overlays, theme changes) call `root->markFull()` after rebuilding;
`RootWidget::setStyleTheme()` already calls it.

---

## 35.8 Writing your own widget

A new widget has two choices: subclass `Widget` (leaf) or `Container` (holds
children). Follow the conventions of the EWUI Kit components:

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
        // draw text / close glyph with libfont or Kit::text()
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

Checklist:

1. `styleType()` returns a unique name (used by diagnostics and state helpers).
2. Constructor sets `alpha = true` when your painting does not cover the whole
   rectangle (rounded corners, text-only widgets), so the parent repaints behind
   you.
3. `onRepaint` calls `if(hasStyle()) paintStyle(g, theme, r, false);` first, and
   only draws a default background when `s == NULL || !s->hasBackground`.
4. Honour style insets via `ControlUtil::insetLeft/insetTop/...` if you want
   Tailwind padding to work.
5. In `Container` subclasses override `onLayout()` (with
   `setType(Container::FIXED)`) for custom child placement, and `onRepaint()`
   to paint the frame; remember to call `Container::onEvent(ev)` for children.
6. Keyboard widgets call `getRoot()->focus(this)` in `onMouse` and implement
   `onIM`.
7. Put the `.cc` under `projects/ewuikit/libs/ewuikit/src/` and the header under
   `projects/ewuikit/libs/ewuikit/include/ewui/`; the Makefile compiles
   `src/*.cc` and stages `include/ewui/*.h` automatically.
8. Register an EWUI factory in `include/ewui/Ewui.h` if desired:

```cpp
inline Element chip(const std::string& text = std::string()) { return Element(new Chip(text)); }
```

Custom container example — a vertical stack with a fixed header:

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

## 35.9 Complete sample applications

| App | Path | Shows |
| --- | --- | --- |
| `tailwindDemo` | `projects/ewuikit/demo/tailwindDemo` | Counters, palette, gradients, shadows, hover/active/disabled states, light/dark theme |
| `widgetGallery` | `projects/ewuikit/demo/widgetGallery` | Core Widget++ controls overview |
| `widgetLab` | `projects/ewuikit/demo/widgetLab` | All 22 core controls: alphabetical sidebar, live preview, code sample, properties / styles / events / composition accordions, scrollable detail page, composite workspace |
| `markdownDemo` | `projects/ewuikit/demo/markdownDemo` | Full Markdown rendering: headings, lists, tables, code, images, SVG flowcharts, math |
| `ewuiKitDemo` | `projects/ewuikit/demo/ewuiKitDemo` | All 59 EWUI Kit components in four categories (Chapter 36) |

Build and verify:

```sh
make -C projects/ewuikit/libs/ewuikit ARCH=aarch64 HW=virt test-style
make -C porting.qemu/system ARCH=aarch64 x -j8
make -C projects/ewuikit ARCH=aarch64 HW=virt     # EWUI toolkit + all five demos
# then boot QEMU and open the app from xapps, or run in xterm:
#   /apps/widgetLab/widgetLab
#   /apps/widgetGallery/widgetGallery
#   /apps/ewuiKitDemo/ewuiKitDemo
#   /apps/markdownDemo/markdownDemo
#   /apps/tailwindDemo/tailwindDemo
```

The widgetLab detail page is a good live reference while developing: select a
control on the left, read the **code**, **properties**, **styles**, **events**
and **composition** accordions on the right.

---

## 35.10 Testing and troubleshooting

- **Host-side style test**:
  `make -C projects/ewuikit/libs/ewuikit ARCH=aarch64 HW=virt test-style` prints
  `WIDGET_STYLE_OK`.
- **Cross build**: `make -C porting.qemu/system ARCH=aarch64 x -j8` builds the
  system SDK (including original widget++); `make -C projects/ewuikit
  ARCH=aarch64 HW=virt` builds `libewuikit.a` and all five demos. System
  `system/xwin/libs/widget++` stays identical to master (`git diff master --
  system/xwin/libs/widget++` is empty).
- **QEMU**: run the standard desktop image (`porting.qemu/system/root.img`) and
  start apps from `xapps` / `xterm`; `/apps/<task>/<task>`.
- **Ghost pixels after switching pages**: call `scroll->clearContent()` before
  replacing content; end with `root->markFull()` when layout changed
  structurally.
- **Controls inside a flex row share the remaining width**: give every child an
  explicit `w-[...]`, `flex-1` or a wrapper box; don't rely on intrinsic width.
- **`layoutStyled` only runs when a class exists in the subtree**: set the
  container's classes (`flex flex-col gap-3 p-4 w-full`) explicitly.
- **Empty area of a scrolled page does not repaint**: the content column itself
  is transparent; `ScrollView` clips children and the page background comes
  from the root. Call `markFull()` after replacing pages.
- **Chinese text disappears in a styled `LabelButton`**: its theme font may not
  contain CJK glyphs; use `XTheme::dup()` with `system-cn` or draw via
  `Kit::text()`/`RichText`.
- **Overlay widget destroyed while open**: its destructor should call
  `host->removeOverlay(this)` (see `DialogBox`/`Sheet`).
- **`Container::clear()` deletes children**: never keep raw pointers to cleared
  children; rebuild from scratch.
- **Coordinate spaces**: `ev->value.mouse.x/y` are screen coordinates; use
  `getInsidePos()` for widget-local coordinates and `area` (protected) in local
  space; `getRootArea(false)` for root coordinates.

Continue to [Chapter 36](36-ewui-kit.md) for the EWUI Kit components.
