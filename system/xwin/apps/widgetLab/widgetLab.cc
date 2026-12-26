/* Widget Lab: complete interactive Widget++ reference and composite demo.
 *
 * The sidebar lists every demoed control in alphabetical order. Selecting one
 * rebuilds the detail column with a live preview, a C++ code sample plus the
 * supported properties, styles, events and composition notes. The final entry
 * is a multi-widget workspace combining the controls.
 */
#include <Widget/Ewui.h>
#include <Widget/WidgetWin.h>
#include <Widget/WidgetX.h>
#include <Widget/ControlUtil.h>
#include <Widget/Text.h>
#include <Widget/List.h>
#include <Widget/SwitchButton.h>
#include <Widget/Slider.h>
#include <Widget/Accordion.h>
#include <Widget/Avatar.h>
#include <Widget/Checkbox.h>
#include <Widget/Collapsible.h>
#include <Widget/Link.h>
#include <Widget/Markdown.h>
#include <Widget/ScrollView.h>
#include <Widget/NumberInput.h>
#include <Widget/OtpInput.h>
#include <Widget/Pagination.h>
#include <Widget/Progress.h>
#include <Widget/Radio.h>
#include <Widget/Tabs.h>
#include <Widget/TitleBar.h>
#include <Widget/Toast.h>
#include <Widget/Toggle.h>
#include <Widget/Toolbar.h>
#include <Widget/Canvas.h>
#include <x++/X.h>
#include <algorithm>
#include <functional>
#include <string>
#include <vector>
#include <stdio.h>
#include <string.h>
using namespace Ewok;

/* ------------------------------------------------------------------ */
/* Style-aware multiline text used for source snippets and tutorials. */
/* ------------------------------------------------------------------ */
class RichText: public Text {
	font_t* textFont;
public:
	RichText(const string& text = "", const char* fontName = NULL) : textFont(NULL) {
		if(fontName != NULL && *fontName != 0)
			textFont = font_new(fontName, true);
		setText(text);
	}
	~RichText() {
		if(textFont != NULL)
			font_free(textFont);
	}

	void setText(const string& text) {
		setContent(text.c_str(), (uint32_t)text.size());
	}
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override {
		if(hasStyle())
			paintStyle(g, theme, r, false);
		else if(theme != NULL)
			graph_fill_rect(g, r.x, r.y, r.w, r.h, theme->basic.docBGColor);
		font_t* ft = textFont != NULL ? textFont : (theme != NULL ? theme->getFont() : NULL);
		if(ft == NULL)
			return;
		const Style* s = computedStyle();
		int size = s != NULL && s->fontSize > 0 ? s->fontSize : (int)theme->basic.fontSize;
		if(size < 8)
			size = 8;
		int padL = ControlUtil::insetLeft(s);
		int padR = ControlUtil::insetRight(s);
		int padT = ControlUtil::insetTop(s);
		int padB = ControlUtil::insetBottom(s);
		int availW = r.w - padL - padR;
		int availH = r.h - padT - padB;
		if(availW <= 0 || availH <= 0)
			return;
		uint32_t color = (s != NULL && s->hasColor) ? s->color : theme->basic.docFGColor;
		int opacity = (s != NULL && s->opacity >= 0) ? s->opacity : 100;
		color = ControlUtil::withOpacity(color, opacity);
		int x = 0, y = 0;
		int lineH = (s != NULL && s->lineHeight > 0) ? s->lineHeight : size + 3;
		int bold = (s != NULL && s->bold > 0) ? 1 : 0;
		int shown = 0;
		for(int i = offset; i < contentSize; i++) {
			uint16_t c = content[i];
			if(c == '\r')
				continue;
			if(c == '\n') {
				x = 0;
				y += lineH;
				continue;
			}
			uint32_t w = 0, h = 0;
			font_char_size(c, ft, size, &w, NULL);
			h = size;
			if(x + (int)w > availW) {
				x = 0;
				y += lineH;
			}
			if(y + lineH > availH)
				break;
			for(int dx = 0; dx <= bold; dx++)
				graph_draw_unicode_font(g, r.x + padL + x + dx, r.y + padT + y, c, ft, size, color, &w, &h);
			x += (int)w;
			shown++;
		}
		pageSize = shown;
		updateScroller();
	}
};

/* ------------------------------------------------------------------ */
/* Sidebar list widget: a thin custom List subclass.                   */
/* ------------------------------------------------------------------ */
class NavList: public List {
	vector<string> names;
	std::function<void(int)> onPick;
protected:
	void drawBG(graph_t* g, XTheme* theme, const grect_t& r) override {
		if(hasStyle())
			paintStyle(g, theme, r, false);
		else if(theme != NULL)
			graph_fill_rect(g, r.x, r.y, r.w, r.h, theme->basic.bgColor);
	}
	void drawItem(graph_t* g, XTheme* theme, int32_t index, const grect_t& r) override {
		if(index < 0 || index >= (int)names.size())
			return;
		bool sel = index == itemSelected;
		if(sel)
			graph_fill_round(g, r.x + 4, r.y + 2, r.w - 8, r.h - 4, 9, 0xff6366f1);
		uint32_t fg = sel ? 0xffffffff : 0xff475569;
		font_t* ft = theme != NULL ? theme->getFont() : NULL;
		if(ft == NULL)
			return;
		int size = theme != NULL ? (int)theme->basic.fontSize : 18;
		if(size > 15) size = 15;
		graph_draw_text_font(g, r.x + 12, r.y + (r.h - size) / 2, names[index].c_str(), ft, size, fg);
	}
	void onSelect(int sel) override {
		if(onPick)
			onPick(sel);
	}
public:
	NavList() { setItemSize(30); }
	void setNames(const vector<string>& list) {
		names = list;
		setItemNum((uint32_t)names.size());
	}
	void setOnPick(const std::function<void(int)>& fn) { onPick = fn; }
};

/* ------------------------------------------------------------------ */
/* Vertical scrolling viewport with a draggable scrollbar.             */
/* The content widget is laid out at its natural height and shifted   */
/* by -scrollY inside this clipped viewport.                           */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* Helpers                                                             */
/* ------------------------------------------------------------------ */
static void addTo(Container* parent, Element child) {
	if(parent == NULL || child.widget() == NULL)
		return;
	parent->add(child.release());
}

static void styleNumberInput(NumberInput* ni) {
	if(ni == NULL)
		return;
	ni->getMinusButton()->setClass("w-10 h-full rounded-l-lg bg-slate-200 text-slate-700");
	ni->getEdit()->setClass("flex-1 h-full bg-white text-slate-800 text-sm px-2 border border-slate-300");
	ni->getPlusButton()->setClass("w-10 h-full rounded-r-lg bg-slate-200 text-slate-700");
}

static void pushToast(ToastStack* stack, const string& message, const char* tone) {
	if(stack == NULL)
		return;
	Toast* toast = stack->push(message, 3500);
	string cls = "h-6 rounded-lg px-3 text-sm text-white ";
	cls += tone;
	toast->setClass(cls.c_str());
	stack->layout();
	stack->update();
}

/* ------------------------------------------------------------------ */
/* Live previews for the individual controls                           */
/* ------------------------------------------------------------------ */
static Element previewLabel() {
	return label("Tailwind styled Label · text_lg · font_semibold")
		.w_full().h_10().text_center().text_lg().font_semibold().text_color("slate-700");
}

static Element previewButton() {
	Element row = div().flex().flex_row().gap_3().items_center().justify_center().w_full().h_10();
	Element primary = button("Primary").flex_1().h_full().rounded_lg().bg("indigo-500")
		.text_color("white").font_semibold().text_sm()
		.hover([](Tw& s) { s.bg("indigo-400"); })
		.active([](Tw& s) { s.bg("indigo-600"); });
	Element disabled = button("Disabled").flex_1().h_full().rounded_lg().bg("slate-200")
		.text_color("slate-400").font_semibold().text_sm().disable();
	Element selected = button("Selected").flex_1().h_full().rounded_lg().bg("white")
		.text_color("indigo-600").font_semibold().text_sm().border().border_color("indigo-500")
		.selected([](Tw& s) { s.bg("indigo-50"); });
	selected.widgetAs<Button>()->setSelected(true);
	row.children(primary, selected, disabled);
	return row;
}

static Element previewEditLine() {
	Element e = input().raw_class("w-80").h_10().rounded_lg().bg("white").border().border_color("slate-300")
		.px_3().text_sm().text_color("slate-800");
	EditLine* edit = e.widgetAs<EditLine>();
	edit->setPlaceholder("Type a note and press Enter...");
	edit->setMaxLength(48);
	return e;
}

static Element previewCheckbox() {
	Element c = checkbox("Enable notifications").w_64().h_10().text_sm().text_color("slate-700");
	c.widgetAs<Checkbox>()->setChecked(true);
	return c;
}

static Element previewRadio() {
	Element group = radioGroup().flex().flex_row().gap_4().raw_class("w-80").h_10();
	Element a = radio("Alpha").flex_1().h_full().text_sm().text_color("slate-700");
	Element b = radio("Beta").flex_1().h_full().text_sm().text_color("slate-700");
	Element c = radio("Gamma").flex_1().h_full().text_sm().text_color("slate-700");
	group.children(a, b, c);
	group.widgetAs<RadioGroup>()->setSelected(1);
	return group;
}

static Element previewToggle() {
	Element group = toggleGroup().flex().flex_row().gap_2().raw_class("w-80").h_10();
	Element a = toggle("Bold").flex_1().h_full().rounded_lg().text_sm().font_semibold()
		.bg("slate-100").text_color("slate-700")
		.pressed([](Tw& s) { s.bg("indigo-500").text_color("white"); });
	Element b = toggle("Italic").flex_1().h_full().rounded_lg().text_sm().font_semibold()
		.bg("slate-100").text_color("slate-700")
		.pressed([](Tw& s) { s.bg("indigo-500").text_color("white"); });
	Element c = toggle("Underline").flex_1().h_full().rounded_lg().text_sm().font_semibold()
		.bg("slate-100").text_color("slate-700")
		.pressed([](Tw& s) { s.bg("indigo-500").text_color("white"); });
	a.widgetAs<Toggle>()->setPressed(true);
	group.children(a, b, c);
	return group;
}

static Element previewSwitch() {
	SwitchButton* sw = new SwitchButton();
	sw->setClass("w-16 h-8 rounded-full bg-slate-300 checked:bg-indigo-500");
	sw->setOn(true);
	return Element(sw);
}

static Element previewSlider() {
	Slider* s = new Slider(true);
	s->fix(260, 28);
	s->setClass("h-7");
	s->setRange(100);
	s->setValue(38);
	return Element(s);
}

static Element previewProgress() {
	Element p = Ewok::progress(62).w_full().h_4().rounded_full().bg("slate-200");
	p.widgetAs<Progress>()->setIndicatorClass("bg-indigo-500 rounded-full");
	return p;
}

static Element previewTabs() {
	Element t = Ewok::tabs().flex().flex_row().gap_2().w_full().h_10();
	Element a = tab("Overview").flex_1().h_full().rounded_lg().text_sm().font_semibold()
		.bg("slate-100").text_color("slate-600")
		.selected([](Tw& s) { s.bg("indigo-500").text_color("white"); });
	Element b = tab("Activity").flex_1().h_full().rounded_lg().text_sm().font_semibold()
		.bg("slate-100").text_color("slate-600")
		.selected([](Tw& s) { s.bg("indigo-500").text_color("white"); });
	Element c = tab("Settings").flex_1().h_full().rounded_lg().text_sm().font_semibold()
		.bg("slate-100").text_color("slate-600")
		.selected([](Tw& s) { s.bg("indigo-500").text_color("white"); });
	t.children(a, b, c);
	t.widgetAs<Tabs>()->setSelected(0);
	return t;
}

static Element previewCollapsible() {
	Element col = collapsible().w_full().gap_2();
	Collapsible* c = col.widgetAs<Collapsible>();
	Element trigger = button("Show storage details").w_full().h_10().rounded_lg()
		.bg("slate-200").text_color("slate-700").font_semibold().text_sm()
		.hover([](Tw& s) { s.bg("slate-300"); });
	trigger.on_click([c]() { c->toggle(); });
	col.child(trigger);
	c->getHeader()->setClass("h-10");
	c->getContent()->setClass("h-12");
	Element content = label("Photos 120 GB · Apps 54 GB · System 38 GB")
		.w_full().h_full().rounded_lg().bg("indigo-50").text_color("indigo-700").text_sm();
	c->setContent(content.release());
	return col;
}

static Element previewAccordion() {
	Element acc = accordion().w_full().gap_2();
	Accordion* a = acc.widgetAs<Accordion>();
	Element i1 = accordionItem("general", "General settings");
	Element i2 = accordionItem("advanced", "Advanced options");
	AccordionItem* item1 = i1.widgetAs<AccordionItem>();
	AccordionItem* item2 = i2.widgetAs<AccordionItem>();
	item1->setHeaderHeight(30);
	item1->setContentHeight(40);
	item2->setHeaderHeight(30);
	item2->setContentHeight(40);
	Label* body1 = new Label("Theme, language and notification preferences.");
	body1->setClass("w-full h-full rounded-lg bg-slate-50 text-slate-600 text-xs px-2");
	item1->setContent(body1);
	Label* body2 = new Label("Developer tools, shortcuts and diagnostics.");
	body2->setClass("w-full h-full rounded-lg bg-slate-50 text-slate-600 text-xs px-2");
	item2->setContent(body2);
	acc.children(i1, i2);
	item1->setExpanded(true);
	a->layout();
	return acc;
}

static Element previewAvatar() {
	Element group = avatarGroup().flex().flex_row().gap_2().items_center().raw_class("w-80").h_10();
	Element a = avatar("Misa Chen", "").w_10().h_10().rounded_full().bg("indigo-500").text_color("white").text_sm();
	Element b = avatar("Ewok OS", "").w_10().h_10().rounded_full().bg("emerald-500").text_color("white").text_sm();
	Element c = avatar("Ada", "").w_10().h_10().rounded_full().bg("amber-500").text_color("white").text_sm();
	group.children(a, b, c);
	return group;
}

static Element previewLink() {
	return Ewok::link("Open the NSH element reference", "https://nsh.dev/zh-CN/elements/")
		.w_full().h_10().text_lg().text_color("indigo-600");
}

static Element previewMarkdown() {
	Element el = markdown(
R"MKD(## Markdown Widget

**Bold**, *italic*, `code` and $E = mc^2$

- Lists, tables & quotes
- [x] SVG + display math

$$
\frac{a}{b} + \sqrt{x}
$$
)MKD");
	Markdown* md = el.widgetAs<Markdown>();
	md->setFontSize(13);
	el.w_full().h_full().bg("white").rounded_xl();
	return el;
}

static Element previewNumberInput() {
	Element n = numberInput(6, 0, 10, 1).w_64().h_10();
	styleNumberInput(n.widgetAs<NumberInput>());
	return n;
}

static Element previewOtpInput() {
	return otpInput(6).w_full().h_12().text_color("slate-800");
}

static Element previewPagination() {
	return pagination(10, 3).w_full().h_10();
}

static Element previewToolbar() {
	Element tb = toolbar().flex().flex_row().items_center().gap_2().w_full().h_10().p_2()
		.rounded_xl().bg("white").border().border_color("slate-200");
	Element newBtn = button("New").w_24().h_full().rounded_lg().bg("indigo-500").text_color("white").text_sm();
	Element saveBtn = button("Save").w_24().h_full().rounded_lg().bg("slate-100").text_color("slate-700").text_sm();
	Element tog = toggle("Bold").w_24().h_full().rounded_lg().bg("slate-100").text_color("slate-700").text_sm()
		.pressed([](Tw& s) { s.bg("indigo-500").text_color("white"); });
	Element sep = Element(new ToolbarSeparator(false));
	sep.raw_class("w-1 h-full bg-slate-300");
	tb.children(newBtn, saveBtn, sep, tog);
	return tb;
}

static Element previewTitleBar() {
	return titleBar("Project Aurora", "Updated just now")
		.w_full().h_12().px_4().rounded_xl().bg("slate-800").text_color("white");
}

static Element previewToast() {
	return toast("Saved successfully", 0).w_full().h_10().px_4().rounded_xl()
		.bg("emerald-500").text_color("white").text_sm();
}

static Element previewCanvas() {
	Element c = canvas().w_24().h_16().rounded_2xl().bg("slate-900");
	static_cast<Canvas*>(c.widget())->setPainter([](graph_t* g, XTheme*, const grect_t& r) {
		int cx = r.x + r.w / 2, cy = r.y + r.h / 2;
		graph_fill_circle(g, cx, cy, 34, 0xff6366f1);
		graph_fill_circle(g, cx + 10, cy - 10, 12, 0xff22d3ee);
		graph_fill_round(g, r.x + 18, r.y + r.h - 34, r.w - 36, 12, 6, 0xff818cf8);
	});
	return c;
}

/* ------------------------------------------------------------------ */
/* Documentation pages                                                 */
/* ------------------------------------------------------------------ */
struct DocPage {
	const char* name;
	const char* summary;
	const char* code;
	const char* props;
	const char* styles;
	const char* events;
	const char* compose;
	Element (*preview)();
	int previewH;   /* optional preview card height (0 = default 160) */
};

static const DocPage pages[] = {
	{"Accordion", "Single or multiple open sections",
R"CPP(Element acc = accordion().w_full().gap_2();
acc.widgetAs<Accordion>()->setMultiple(false);
Element item = accordionItem("general", "General");
auto* it = item.widgetAs<AccordionItem>();
it->setHeaderHeight(30);
it->setContentHeight(40);
it->setContent(label("Content").release());
acc.child(item);)CPP",
"- Accordion::setMultiple(bool)：允许多项同时展开\n"
"- Accordion::setOnChange(fn)：展开值列表回调\n"
"- Accordion::getItem(i) / size()\n"
"- AccordionItem::setTitle / setValue / setExpanded\n"
"- AccordionItem::setContent(widget) 设置内容\n"
"- setHeaderHeight / setContentHeight 控制高度",
"- 容器：bg / rounded_* / border / shadow_* / p_* / gap_*\n"
"- aria-expanded:（expanded:）定义展开态样式\n"
"- 标题按钮支持 hover: / active: / focus: 变体\n"
"- text_sm / font_semibold / text_color 调整标题\n"
"- 内容区可复用任意卡片与表单样式",
"- Accordion::setOnChange(values)：展开项变化\n"
"- 点击 LabelButton 标题展开或收起对应项\n"
"- 内容区内控件保留各自事件与回调\n"
"- setMultiple(false) 时展开新项自动收起旧项",
"- 每项内容可放 Label、Checkbox、Button 等控件\n"
"- 适合设置分组、FAQ 与折叠配置面板\n"
"- 与 Tabs 组合：Tabs 切页，Accordion 折叠子项\n"
"- 与 Collapsible 区别：一项只含一个可折叠区",
	previewAccordion},

	{"Avatar", "Image or initials avatar row",
R"CPP(Element group = avatarGroup()
    .flex().flex_row().gap_2().raw_class("w-80").h_10();
Element a = avatar("Misa Chen", "")
    .w_10().h_10().rounded_full()
    .bg("indigo-500").text_color("white");
a.widgetAs<Avatar>()->setSrc("/usr/share/...png");
group.child(a);
group.widgetAs<AvatarGroup>()->setLimit(3);)CPP",
"- Avatar(name, src)：名字与图片路径\n"
"- setSrc(path) / setImage(path) / setName(text)\n"
"- setFallbackText(text)：无图时的替代文字\n"
"- hasImage()：图片是否加载成功\n"
"- AvatarGroup::setLimit(n) / setTotal(n)\n"
"- setOverflowText(text) / getOverflowCount()",
"- w_* / h_* 决定尺寸，rounded_full 变圆形\n"
"- bg / text_color 控制首字母头像底色与文字\n"
"- border / border_color / shadow_* 描边与投影\n"
"- text_sm … text_2xl 调整首字母字号\n"
"- 图片按区域缩放填充，无图时回退文字",
"- setOnStatusChange(fn)：0 无图 / 2 成功 / 3 失败\n"
"- 头像本身不处理点击，可包在 Button 中\n"
"- AvatarGroup 自动隐藏超出 limit 的头像\n"
"- 设置 total 后显示“+N”溢出标记",
"- AvatarGroup 横向排列多个头像\n"
"- 与 Label 放在 flex_row 组成个人资料行\n"
"- 常用于任务负责人、列表项、TitleBar 右侧\n"
"- 与 Toast 组合反馈头像上传结果",
	previewAvatar},

	{"Button", "Pressable buttons with states",
R"CPP(Element ok = button("Save")
    .px_4().py_2().rounded_lg()
    .bg("indigo-500").text_color("white")
    .hover([](Tw& s) { s.bg("indigo-400"); })
    .active([](Tw& s) { s.bg("indigo-600"); })
    .on_click([&] { save(); }));)CPP",
"- Button / LabelButton(text)：按钮标题\n"
"- setLabel(text) / getLabel()\n"
"- setSelected / setBusy / setExpanded / setHasPopup\n"
"- isSelected() / isBusy() / isExpanded()\n"
"- disable() / enable()：禁用状态\n"
"- setOnClick(fn) 或构建器 .on_click(fn)",
"- bg / text_color / border / border_color / rounded_*\n"
"- px_* / py_* / h_* / w_* 控制尺寸与内边距\n"
"- hover: / active: / focus: / disabled: 状态变体\n"
"- selected: / aria-expanded: / pressed: 变体\n"
"- shadow_* / font_semibold / text_sm 视觉增强",
"- on_click：鼠标点击（MOUSE_STATE_CLICK）时触发\n"
"- 悬停与按下自动切换 hover: / active: 样式\n"
"- disable() 后阻止点击并启用 disabled: 样式\n"
"- setSelected / setExpanded 切换对应状态样式",
"- 作为表单提交、页面动作与 Toolbar 按钮\n"
"- 放在 buttonsRow 或工具栏中并排排列\n"
"- 与 EditLine 组合：点击前读取 getContent() 校验\n"
"- 与 ToastStack 组合反馈操作结果",
	previewButton},

	{"Canvas", "Custom immediate-mode painting",
R"CPP(Element c = canvas()
    .w_24().h_16().rounded_2xl().bg("slate-900");
c.widgetAs<Canvas>()->setPainter(
    [](graph_t* g, XTheme*, const grect_t& r) {
        graph_fill_circle(g, r.x + r.w/2,
            r.y + r.h/2, 34, 0xff6366f1);
    });)CPP",
"- canvas() 构建器 / new Canvas()\n"
"- setPainter(fn)：绘制回调（graph_t*, XTheme*, grect_t&）\n"
"- hasPainter()：是否已设置绘制函数\n"
"- 宽高由 w_* / h_* 或 fix(w, h) 决定",
"- 背景、圆角、边框、阴影由常规 Tailwind 类绘制\n"
"- 先 paintStyle() 绘制背景，再调用 painter\n"
"- 颜色使用 0xAARRGGBB 形式\n"
"- 画布自身不做裁剪，注意不要超出 r 区域",
"- 无内置输入事件；需要交互请继承 Canvas\n"
"- update() 触发重绘；可用窗口定时器做动画\n"
"- painter 内可调用 graph_fill_* / graph_draw_*",
"- 用作图表、仪表盘、图标或自定义动画底图\n"
"- 与 Label / Progress 组合展示实时数据\n"
"- Shader / WebView / Video 尚未原生实现，\n"
"  Canvas 可作为自定义绘制的基础",
	previewCanvas},

	{"Checkbox", "Checked / unchecked / indeterminate",
R"CPP(Element c = checkbox("Accept terms")
    .w_64().h_10().text_sm();
auto* cb = c.widgetAs<Checkbox>();
cb->setChecked(true);
cb->setIndeterminate(false);
cb->setOnChange([](bool next) { ... });)CPP",
"- Checkbox(text)：右侧标签文字\n"
"- setLabel(text) / getLabel()\n"
"- setChecked(bool) / isChecked()\n"
"- setIndeterminate(bool) / isIndeterminate()\n"
"- setInvalid(bool) / isInvalid()：错误态\n"
"- setOnChange(fn)：报告请求的下一个值",
"- checked: / indeterminate: 状态变体\n"
"- bg / border_color / text_color 控制配色\n"
"- disabled: / hover: / focus: 变体\n"
"- w_* / h_* / text_sm 控制尺寸与字号\n"
"- 半选优先于选中，均可用变体样式描述",
"- setOnChange(bool)：点击后报告下一状态\n"
"- 鼠标点击切换；键盘 Space / Enter 激活\n"
"- 未设置 onChange 时控件自行切换状态\n"
"- 半选状态在点击后会被明确值替换",
"- 适合任务列表、表单选项，每项一行\n"
"- 与 RadioGroup 区别：Checkbox 可多选\n"
"- 与 EditLine、Button 组合成表单卡片\n"
"- 任务列表可配合 Progress 与 Toast 展示进度",
	previewCheckbox},

	{"Collapsible", "Expandable detail region",
R"CPP(Element col = collapsible().w_full().gap_2();
auto* c = col.widgetAs<Collapsible>();
Element trigger = button("Details")
    .w_full().h_10().on_click([c] { c->toggle(); });
col.child(trigger);
c->getHeader()->setClass("h-10");
c->getContent()->setClass("h-12");
c->setContent(label("Secret details").release());)CPP",
"- Collapsible()：内容区默认收起\n"
"- add / child 添加的控件进入 header\n"
"- setContent(widget)：设置可折叠内容\n"
"- setOpen(bool) / isOpen() / toggle()\n"
"- getHeader() / getContent()：访问子容器\n"
"- setOnChange(fn)：展开状态回调",
"- 容器用 gap_* / w_full 排布 header 与 content\n"
"- header 按钮用 bg / hover: / active: / rounded_lg\n"
"- 内容可用 bg / border / rounded_* / p_* 修饰\n"
"- 高度通过 setClass(\"h-...\") 显式指定",
"- header 内按钮点击调用 toggle() 展开或收起\n"
"- setOnChange(bool) 接收当前展开状态\n"
"- 内容区控件保持各自的事件与样式\n"
"- 内容隐藏时通过布局自动收起高度",
"- 结构：header Button + 自定义 content 控件\n"
"- 与 Label、EditLine 组合做折叠表单或高级选项\n"
"- 放在设置卡片中收起次要说明\n"
"- 与 Accordion 区别：只有单个折叠区段",
	previewCollapsible},

	{"EditLine", "Single-line text input",
R"CPP(Element e = input().raw_class("w-80").h_10()
    .rounded_lg().bg("white")
    .border().border_color("slate-300")
    .px_3().text_sm();
auto* edit = e.widgetAs<EditLine>();
edit->setPlaceholder("Type a note...");
edit->setMaxLength(48);
edit->setOnSubmit([](const string& text) { ... });)CPP",
"- input() / new EditLine()：单行输入框\n"
"- setContent / getContent：读写文本\n"
"- setPlaceholder(text) / getPlaceholder()\n"
"- setReadonly(bool) / setMasked(bool)\n"
"- setMaxLength(n) / getMaxLength()\n"
"- setOnChange(fn) / setOnSubmit(fn)",
"- class 控制背景、边框、圆角、内边距与文字\n"
"- text_sm / text_color / h_10 / px_3 常用组合\n"
"- bg-slate-50 / border-slate-300 常见输入框配色\n"
"- focus: 变体可定义焦点边框\n"
"- masked 时显示 *，readonly 只读",
"- setOnChange(text)：内容变化时回调\n"
"- setOnSubmit(text)：按 Enter 时触发\n"
"- 点击获取焦点并打开输入法（XIM）\n"
"- 支持屏幕虚拟键盘输入",
"- 对应参考中的 Input 控件\n"
"- 与 Button 组合：提交前读取 getContent() 校验\n"
"- 与 Label 组合：上方标题、下方输入框\n"
"- 位于 NumberInput 内部作为数字输入，\n"
"  与 ToastStack 组合提示校验失败",
	previewEditLine},

	{"Label", "Tailwind-styled text label",
R"CPP(Element title = label("Hello Widget++")
    .text_2xl().font_bold()
    .text_color("slate-800")
    .h_10().text_left());)CPP",
"- Label(text) / label(text) 构建器\n"
"- setLabel(text) / getLabel()\n"
"- 宽高由 w_* / h_* 或 fix(w, h) 控制\n"
"- 文本对齐由 text_left/center/right 决定\n"
"- 可设置 alpha 与 disabled 状态",
"- text_xs … text_6xl 字号；font_* 粗细\n"
"- text_color / bg / opacity_* 颜色与透明度\n"
"- h_* / w_* / p_* / rounded_* / border\n"
"- text_left / text_center / text_right 对齐\n"
"- dark: / disabled: 等状态变体可用",
"- Label 不处理点击事件\n"
"- setLabel(text) 更新文字并自动重绘\n"
"- 需要点击请改用 Button / Link，\n"
"  或把它包进带 on_click 的容器",
"- 最简单的文本控件，适合标题与说明\n"
"- 与 Container 组合：标题、说明、状态文本\n"
"- 与 Avatar 并排组成个人资料行\n"
"- 动态状态文本由回调更新（见 Composite Demo）",
	previewLabel},

	{"Link", "Pressable text link",
R"CPP(Element l = Ewok::link(
        "NSH reference",
        "https://nsh.dev/zh-CN/elements/")
    .w_full().h_10().text_lg()
    .text_color("indigo-600");
auto* link = l.widgetAs<Link>();
link->setUnderline(true);
link->setOnOpen([](const string& href) { ... });)CPP",
"- link(text, href) / new Link(text, href)\n"
"- setText / getText；setHref / getHref\n"
"- setTitle(text)：悬停提示\n"
"- setUnderline(bool) / setCurrent(bool)\n"
"- isCurrent()：是否为当前页面链接\n"
"- setOnOpen(fn) / setOnPress(fn)",
"- text_color(\"indigo-600\") / text_lg 控制文字\n"
"- 默认绘制下划线，可 setUnderline(false) 关闭\n"
"- current 状态用于当前页面链接样式\n"
"- w_* / h_* / px_* 控制可点击区域\n"
"- hover: / focus: 变体可用于高亮",
"- 点击时依次触发 onOpen(href) 与 onPress()\n"
"- 键盘 Space / Enter 同样触发\n"
"- 点击时自动获取焦点\n"
"- onOpen 可执行任意动作，不限于打开网址",
"- 放在表单页脚、说明文字与帮助链接中\n"
"- 与 Label 并排形成“文字 + 链接”行\n"
"- 与 Toolbar 组合放置操作入口\n"
"- 在文档或设置页中跳转相关内容",
	previewLink},

	{"Markdown", "CommonMark, GFM, TeX math, SVG",
R"CPP(Element mdEl = markdown(doc)
    .flex_1().w_full()
    .bg("white").rounded_2xl().p_6();
auto* md = mdEl.widgetAs<Markdown>();
md->setBasePath(resDir);
md->setFontSize(15);
md->setMarkdown(newDoc);)CPP",
"- markdown(doc) / new Markdown(doc)\n"
"- setMarkdown(text)：重新解析并回到顶部\n"
"- getMarkdown()：当前源文档\n"
"- setBasePath(dir)：图片 / SVG 相对路径基准\n"
"- setFontSize(px) / setTextColor(argb)\n"
"- render()：强制重新布局与重绘",
"- class 控制背景、圆角、内边距与文字颜色\n"
"- p_6 / bg-white / rounded-2xl / text-slate-800\n"
"- 正文默认 slate-800，标题 slate-900\n"
"- 代码 slate-900 底 + slate-100 字\n"
"- 链接蓝色，行内代码粉色 + slate-100 底",
"- 滚轮 / 拖拽 / 滚动条 / ↑↓ / Space / Home / End\n"
"- 聚焦需先点击控件\n"
"- 无点击回调；图片加载失败显示占位框 + alt\n"
"- 输入法事件仅处理滚动按键",
"- 放入任意卡片或 flex-1 容器占据剩余空间\n"
"- 配合 TitleBar / Container 做文档查看器\n"
"- 支持图片、SVG 流程图、行内/块级 TeX 公式\n"
"- 完整示例见 markdownDemo 应用与 README",
	previewMarkdown, 320},

	{"NumberInput", "Stepper and text entry",
R"CPP(Element n = numberInput(6, 0, 10, 1)
    .w_64().h_10();
auto* ni = n.widgetAs<NumberInput>();
styleNumberInput(ni);
ni->setRange(0, 100, 2);
ni->setOnChange([](int value) { ... });)CPP",
"- numberInput(value, min, max, step)\n"
"- setValue(v) / getValue()\n"
"- setRange(min, max, step)\n"
"- setOnChange(fn)：值变化回调\n"
"- getMinusButton() / getEdit() / getPlusButton()\n"
"- 值超出范围时自动钳制",
"- 内部三个控件可分别 setClass 设置样式\n"
"- 容器自身用 w_* / h_* / flex 排列\n"
"- 按钮 rounded_lg / bg / text_color\n"
"- 输入框 flex-1 / border / px_2\n"
"- 也可用 EWUI 构建器一次组合",
"- setOnChange(int)：加减或回车后回调\n"
"- 点击 - / + 按钮按 step 增减\n"
"- EditLine 按 Enter 触发钳制与回调\n"
"- 输入非法数字时忽略",
"- 内部组合 LabelButton + EditLine + LabelButton\n"
"- 与 Label 组合形成带标题的数字设置项\n"
"- 放在表单卡片中与 Checkbox / Radio 并列\n"
"- 通过 getXxxButton()/getEdit() 精细调整样式",
	previewNumberInput},

	{"OtpInput", "Fixed-length one-time code",
R"CPP(Element otp = otpInput(6)
    .w_full().h_12().text_color("slate-800");
auto* o = otp.widgetAs<OtpInput>();
o->setCount(6);
o->setOnChange([](const string& code) {
    verify(code);
});)CPP",
"- otpInput(count) / new OtpInput(count, value)\n"
"- setCount(n) / getCount()\n"
"- setValue(code) / getValue()\n"
"- 仅接受数字字符，超出位数截断\n"
"- setOnChange(fn)：验证码变化回调",
"- text_color / text_sm … text_xl 控制数字\n"
"- w_full / h_12 控制整体区域\n"
"- 单格绘制圆角方框，焦点格使用主题 accent\n"
"- 背景与边框可用 bg / border_color 调整\n"
"- gap-N 可调整验证码格间距",
"- setOnChange(code)：每次输入或删除后回调\n"
"- 点击聚焦，键盘数字输入、Backspace 删除\n"
"- 当前输入格边框按 accent 高亮\n"
"- 支持屏幕虚拟键盘输入",
"- 与 Button 组合做验证提交按钮\n"
"- 与 Label 组合显示验证提示\n"
"- 放在登录或安全验证卡片中\n"
"- 配合 ToastStack 提示验证成功或失败",
	previewOtpInput},

	{"Pagination", "Previous / pages / next",
R"CPP(Element p = pagination(10, 3)
    .w_full().h_10();
auto* pg = p.widgetAs<Pagination>();
pg->setPages(10);
pg->setPage(3);
pg->setOnChange([](int page) { ... });)CPP",
"- pagination(pages, page) / Pagination(pages, page)\n"
"- setPages(n) / getPages()\n"
"- setPage(page, notify) / getPage()\n"
"- setSiblings(n)：省略号两侧页码数\n"
"- setOnChange(fn)：页码切换回调\n"
"- 页码与省略号自动生成",
"- 页码按钮、当前页高亮与省略号均为 Tailwind 绘制\n"
"- 默认 slate 配色，适配浅色卡片\n"
"- w_full / h_10 控制整体尺寸\n"
"- 可通过 setClass 调整整体字号与间距",
"- setOnChange(page)：切换页码时回调\n"
"- 点击页码、上一页或下一页\n"
"- 方向键 / Home / End 键盘导航\n"
"- 重复点击当前页不触发变更",
"- 放在列表或表格底部，与任务列表配合\n"
"- 与 Label 组合展示“第 N 页 / 共 M 页”\n"
"- 放在行动区右侧与 Button 并用\n"
"- 与 Tabs 搭配形成分页内容视图",
	previewPagination},

	{"Progress", "Linear progress 0..100",
R"CPP(Element p = progress(62)
    .w_full().h_4().rounded_full().bg("slate-200");
p.widgetAs<Progress>()->setIndicatorClass(
    "bg-indigo-500 rounded-full");
p.widgetAs<Progress>()->setValue(80);)CPP",
"- progress(value) / new Progress(value)\n"
"- setValue(v) / getValue()：0–100，自动钳制\n"
"- setIndeterminate(bool) / isIndeterminate()\n"
"- setIndicatorClass(classes)：指示条样式\n"
"- getIndicatorClass()：读取指示条样式\n"
"- 控件自身 class 绘制轨道",
"- 轨道：bg / rounded_full / h_* / w_full\n"
"- 指示条：setIndicatorClass(\"bg-indigo-500 rounded-full\")\n"
"- indeterminate 时使用动效条占位\n"
"- opacity / border 等通用类可用\n"
"- 百分比数值直接决定指示条宽度",
"- 无点击事件，由 setValue() 驱动更新\n"
"- setValue() 自动 update() 重绘\n"
"- indeterminate 动画由窗口定时器驱动",
"- 放在卡片中，上方配 Label 显示百分比\n"
"- 与 Checkbox 任务列表组合表示完成度\n"
"- 与 Toast 组合反馈任务添加结果\n"
"- 与 Avatar / Label 组合成进度摘要行",
	previewProgress},

	{"RadioGroup", "Single selection and keyboard navigation",
R"CPP(Element group = radioGroup()
    .flex().flex_row().gap_4()
    .raw_class("w-80").h_10();
Element a = radio("Alpha").flex_1().h_full();
Element b = radio("Beta").flex_1().h_full();
group.children(a, b);
group.widgetAs<RadioGroup>()->setSelected(1);
group.widgetAs<RadioGroup>()->setOnChange(
    [](int index) { ... });)CPP",
"- radio(text) / radioGroup() 构建器\n"
"- Radio::setChecked(bool) / isChecked()\n"
"- Radio::setLabel / getLabel\n"
"- RadioGroup::setSelected(i) / getSelected()\n"
"- setAxis(horizontal) 设置排列方向\n"
"- setOnChange(fn) 接收被选中的索引",
"- Radio 的 checked: 状态控制圆圈选中\n"
"- 圆圈与文字颜色受 text_color / border_color 影响\n"
"- 容器 flex_row / flex_col / gap_* 控制布局\n"
"- flex_1 均分宽度；text_sm / text_xs 字号\n"
"- disabled: / focus: 变体可用",
"- RadioGroup::setOnChange(index)：选中变化\n"
"- 点击 Radio 切换；Space / Enter 激活\n"
"- 方向键在同组 Radio 间循环移动\n"
"- 未设置 onChange 时自动切换选中项",
"- 互斥选择：RadioGroup 管理，Radio 为单选项\n"
"- 与 Label 组成表单分组，如优先级选择\n"
"- 放在 Checkbox 与 Button 之间构成完整表单\n"
"- 与 ToggleGroup 区别：Radio 始终单选且不可取消",
	previewRadio},

	{"Slider", "Drag to choose a value",
R"CPP(Slider* s = new Slider(true);
s->fix(260, 28);
s->setRange(100);
s->setValue(38);
s->setScrollable(container);)CPP",
"- Slider(bool horizontal)：水平/垂直滑块\n"
"- fix(w, h) 固定尺寸\n"
"- setRange(n)：最大值（从 0 开始）\n"
"- setValue(v) / getValue()\n"
"- setPos(p) / getPos()：像素位置\n"
"- setScrollable(widget)：拖动时联动滚动",
"- 轨道与滑块由 Slider 自身绘制\n"
"- 可重写 drawBG() / drawPos() 自定义外观\n"
"- 宽高由 fix() 或容器布局确定\n"
"- 拖动时按像素位置与数值相互换算",
"- 鼠标按住拖动滑块实时改变位置\n"
"- 重写 onPosChange() 响应位置变化\n"
"- getValue() 读取当前数值\n"
"- setScrollable() 将拖动同步到滚动控件",
"- 与 Label 组合显示当前数值\n"
"- 放在设置卡片中调节音量、亮度等连续值\n"
"- 与 SwitchButton、Checkbox 并列做开关设置\n"
"- 参考中的双滑块、step 与键盘控制可后续扩展",
	previewSlider},

	{"SwitchButton", "Track and thumb switch",
R"CPP(SwitchButton* sw = new SwitchButton();
sw->setClass("w-16 h-8 rounded-full "
    "bg-slate-300 checked:bg-indigo-500");
sw->setOn(true);
sw->setSwitchFunc([](SwitchButton* wd, bool on, void*) {
    // react to switch
}, NULL);)CPP",
"- SwitchButton()：开关控件\n"
"- setOn(bool) / isOn()\n"
"- setOnColor(color)：开启轨道颜色\n"
"- setSwitchFunc(fn, arg)：切换回调\n"
"- 继承 Button：setSelected / setExpanded 等可用\n"
"- 对应参考中的 Switch 元素",
"- class 绘制轨道：rounded_full / bg-slate-300\n"
"- checked:bg-indigo-500：开启时切换轨道颜色\n"
"- w_16 / h_8 是常见开关尺寸\n"
"- 也可用 Toggle 实现纯 Tailwind 开关\n"
"- disabled: 等状态变体可用",
"- setSwitchFunc(wd, on, arg)：点击切换后回调\n"
"- 点击开关在 on / off 之间切换\n"
"- 继承 Button 的按压状态与 hover / active 样式",
"- 与 Label 组合成一行设置项（左文字右开关）\n"
"- 放在设置页面或控制面板中\n"
"- 与 Toast 组合反馈开关变更\n"
"- 与 Toggle 区别：SwitchButton 有轨道滑块外观",
	previewSwitch},

	{"Tabs", "Tab list with selected state",
R"CPP(Element tabs = Ewok::tabs()
    .flex().flex_row().gap_2().w_full().h_10();
Element a = tab("Overview")
    .flex_1().h_full().rounded_lg()
    .selected([](Tw& s) { s.bg("indigo-500"); });
tabs.child(a);
tabs.widgetAs<Tabs>()->setSelected(0);
tabs.widgetAs<Tabs>()->setOnChange([](int i) { ... });)CPP",
"- tabs() / tab(text) 构建器\n"
"- Tabs::setSelected(i) / getSelected()\n"
"- Tabs::setOnChange(fn) 接收选中索引\n"
"- Tabs::size() / getTab(i)\n"
"- Tab::setSelected(bool) / setLabel(text)\n"
"- Tab::setOnPress(fn)：单个标签点击回调",
"- Tab 的 selected: 变体设置选中样式\n"
"- bg / text_color / rounded_lg / flex_1\n"
"- 容器 flex_row / gap_2 / h_10\n"
"- hover: / focus: 变体可用\n"
"- text_sm / font_semibold 排版标签",
"- Tabs::setOnChange(index)：选中变化\n"
"- 点击标签、Space / Enter 激活\n"
"- 方向键 / Home / End 在标签间移动\n"
"- 未设置 onChange 时自动切换选中项",
"- 与页面内容区组合：Tabs 切换主内容\n"
"- 放在 TitleBar 下方作为主导航\n"
"- 与 Accordion / Toolbar 组合分区配置\n"
"- 与 Pagination 组合形成筛选+分页视图",
	previewTabs},

	{"TitleBar", "Custom title bar surface",
R"CPP(Element bar = titleBar(
        "Project Aurora",
        "Updated just now")
    .w_full().h_12().px_4()
    .rounded_xl().bg("slate-800")
    .text_color("white");)CPP",
"- titleBar(title, subtitle)\n"
"- setTitle(text) / getTitle()\n"
"- setSubtitle(text) / getSubtitle()\n"
"- 继承 Container，可追加子控件\n"
"- setTitle / setSubtitle 更新自动重绘\n"
"- 配置按钮可加入右侧操作区",
"- h_12 / px_4 控制高度与内边距\n"
"- bg / text_color / rounded_xl 控制外观\n"
"- 主标题与副标题字号自动区分\n"
"- 可加 shadow_* / border 增强层次\n"
"- 适合深色标题栏 bg-slate-800 text-white",
"- 无内置事件，子控件保留各自事件\n"
"- setTitle / setSubtitle 改变时立即更新\n"
"- 可通过 add()/child() 添加操作按钮",
"- 放在页面顶部充当窗口或页面标题栏\n"
"- 右侧可加 Button（最小化、设置等）\n"
"- 与 Tabs 组合成工作区头部\n"
"- 与 Avatar 组合展示当前用户",
	previewTitleBar},

	{"Toast", "Transient notification",
R"CPP(Element t = toast("Saved successfully", 3500)
    .w_full().h_10().px_4()
    .rounded_xl()
    .bg("emerald-500").text_color("white");
t.widgetAs<Toast>()->setOnDismiss([](Toast*) { ... });)CPP",
"- Toast(message, lifeMs) / toast() 构建器\n"
"- setMessage(text) / getMessage()\n"
"- setLifetime(ms) / getLifetime()\n"
"- dismiss()：立即关闭\n"
"- setOnDismiss(fn)：关闭回调\n"
"- ToastStack(limit) / push(message, lifeMs)",
"- 单项：bg / text_color / rounded_xl / h_* / px_*\n"
"- 语义色：emerald 成功、amber 警告、slate 普通\n"
"- text_sm / text_color(\"white\") 文字样式\n"
"- ToastStack 用 flex_col / gap_1 排布\n"
"- lifeMs 为 0 时不会自动消失",
"- 点击 Toast 立即 dismiss()\n"
"- lifeMs > 0 时由窗口定时器自动消失\n"
"- setOnDismiss(toast) 在关闭时回调\n"
"- ToastStack::push 返回新建的 Toast",
"- 与表单卡片组合：校验失败/成功即时反馈\n"
"- ToastStack 超过 limit 时关闭最旧一条\n"
"- 放在卡片底部或窗口角落\n"
"- 配合 Button 操作与 Progress 更新展示状态",
	previewToast},

	{"ToggleGroup", "Pressable on/off buttons",
R"CPP(Element group = toggleGroup()
    .flex().flex_row().gap_2().raw_class("w-80").h_10();
Element bold = toggle("Bold")
    .flex_1().h_full().rounded_lg()
    .bg("slate-100")
    .pressed([](Tw& s) {
        s.bg("indigo-500").text_color("white");
    });
bold.widgetAs<Toggle>()->setPressed(true);
group.child(bold);)CPP",
"- toggle(text) / toggleGroup() 构建器\n"
"- Toggle::setPressed(bool) / isPressed()\n"
"- Toggle::setLabel(text) / getLabel()\n"
"- Toggle::setOnChange(fn)\n"
"- ToggleGroup::setExclusive(bool) 互斥\n"
"- ToggleGroup::setOnChange(fn) / getItem(i)",
"- pressed: 变体设置按下态样式\n"
"- bg / text_color / rounded_lg / flex_1\n"
"- 容器 flex_row / gap_2 排布\n"
"- hover: / focus: / disabled: 可用\n"
"- aria-pressed: 与 pressed: 同义",
"- ToggleGroup::setOnChange(toggle, bool)\n"
"- Toggle::setOnChange(bool) 单项回调\n"
"- 点击或 Space / Enter 切换按下状态\n"
"- 与 Button 区别：Toggle 保持开关状态",
"- 互斥组可模拟 Radio；非互斥组做多选标记\n"
"- 与 Toolbar 组合形成格式工具栏（Bold/Italic）\n"
"- 与 Label 组合显示当前激活的过滤条件\n"
"- 在设置中以按钮形式展示开关选项",
	previewToggle},

	{"Toolbar", "Grouped actions and separators",
R"CPP(Element tb = toolbar()
    .flex().flex_row().gap_2()
    .w_full().h_10().p_2()
    .rounded_xl().bg("white");
Element sep = Element(new ToolbarSeparator());
sep.raw_class("w-1 h-full bg-slate-300");
tb.child(button("New").w_24().h_full());
tb.child(sep);
tb.child(toggle("Bold").w_24().h_full());)CPP",
"- toolbar() / toolbarGroup() 构建器\n"
"- ToolbarSeparator(bool horizontal) 分隔线\n"
"- 继承 Container，可添加 Button / Toggle / Link\n"
"- 容器本身无额外属性\n"
"- ToolbarGroup 对相关操作分组\n"
"- 分隔线默认竖向，可切换横向",
"- 容器：flex_row / items_center / gap_2\n"
"- p_2 / h_10 / bg / rounded_xl / border\n"
"- 竖向分隔线：w-1 h-full bg-slate-300\n"
"- 横向分隔线：h-1 w-full bg-slate-200\n"
"- 按钮统一 rounded_lg / text_sm",
"- 子控件的点击事件正常触发\n"
"- 键盘焦点分别落在每个子按钮上\n"
"- 容器自身无事件回调\n"
"- 通过 Toggle 的 pressed 保持激活状态",
"- 放在编辑区上方作为格式/操作工具栏\n"
"- 与 Tabs 组合：上方标签页，下方工具栏\n"
"- 与 Button、Toggle、Link 自由组合\n"
"- ToolbarSeparator 区分不同操作组",
	previewToolbar},
};

/* ------------------------------------------------------------------ */
/* Detail pages                                                        */
/* ------------------------------------------------------------------ */
static int32_t wrappedLines(const char* text, int32_t maxW, int32_t fontSize) {
	int32_t lines = 1;
	int32_t w = 0;
	const unsigned char* p = (const unsigned char*)text;
	while(*p != 0) {
		if(*p == '\n') {
			lines++;
			w = 0;
			p++;
			continue;
		}
		int32_t cw = fontSize / 2;
		if(*p >= 0x80) {
			int n = 1;
			if((*p & 0xe0) == 0xc0) n = 2;
			else if((*p & 0xf0) == 0xe0) n = 3;
			else if((*p & 0xf8) == 0xf0) n = 4;
			int j = 1;
			while(j < n && p[j] != 0)
				j++;
			cw = fontSize;
			p += j;
		}
		else {
			p++;
		}
		if(w + cw > maxW) {
			lines++;
			w = 0;
		}
		w += cw;
	}
	return lines;
}

static int32_t sectionBodyHeight(const char* text) {
	/* text-sm (14px) lines are 17px tall; 28 covers padding, border and
	   the 4px gap between the header and the body card */
	return wrappedLines(text, 820, 14) * 17 + 28;
}

static const int32_t SECTION_HEADER_H = 32;

/* Accordion section whose header label is rendered with the CJK font. */
class SectionItem: public AccordionItem {
	int32_t bodyHeight;
	void ensureHeaderTheme(XTheme* theme) {
		if(theme == NULL)
			return;
		Widget* hb = getHeaderButton();
		if(hb == NULL || hb->getTheme() != NULL)
			return;
		XTheme* copy = XTheme::dup(theme);
		if(copy == NULL)
			return;
		copy->setFont("system-cn", copy->basic.fontSize);
		hb->dupTheme(copy);
		delete copy;
	}
public:
	SectionItem(const string& value, const string& title, const char* headerClass, const char* bodyText)
			: AccordionItem(value, title) {
		bodyHeight = sectionBodyHeight(bodyText);
		setHeaderHeight(SECTION_HEADER_H);
		setContentHeight(bodyHeight);
		getHeaderButton()->setClass(headerClass);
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
		ensureHeaderTheme(theme);
	}
};

static const char* SECTION_HEADER_CLASS =
	"h-8 px-4 rounded-xl bg-white border border-slate-200 text-sm font-semibold text-left "
	"hover:bg-slate-50 aria-expanded:bg-slate-50";

static void showDocPage(ScrollView* scroll, const DocPage& page, int index, int total) {
	(void)total;
	scroll->clearContent();

	char idx[16];
	snprintf(idx, sizeof(idx), "%02d", index + 1);

	Element contentEl = div().flex().flex_col().gap_2().w_full();

	/* Header card: index chip + name/summary + tag. */
	Element chip = div().w_10().h_10().rounded_xl().bg("indigo-50")
		.flex().items_center().justify_center();
	chip.child(label(idx).w_full().h_full().text_center().text_base().font_bold().text_color("indigo-600"));
	Element titleCol = div().flex().flex_col().gap_0().flex_1().h_12();
	titleCol.children(
		label(page.name).h_8().text_left().text_2xl().font_bold().text_color("slate-800"),
		label(page.summary).h_4().text_left().text_xs().text_color("slate-500"));
	Element tag = label("Tailwind CSS").w_32().h_8().rounded_full().bg("indigo-50")
		.text_color("indigo-600").text_xs().font_semibold();
	Element header = div().flex().flex_row().items_center().gap_3().px_4().h_16().rounded_2xl()
		.bg("white").border().border_color("slate-200").shadow_sm().w_full();
	header.children(chip, titleCol, tag);

	/* Live preview card. */
	Element previewHead = div().flex().flex_row().items_center().h_5().w_full();
	previewHead.children(
		label("LIVE PREVIEW").h_5().text_left().text_xs().font_semibold().text_color("slate-400"),
		label(page.name).h_5().text_right().text_xs().text_color("slate-300"));
	Element previewBody = div().flex().flex_row().items_center().justify_center().flex_1().w_full();
	if(page.preview != nullptr)
		previewBody.child(page.preview());
	Element previewCard = div().flex().flex_col().gap_1().p_3().rounded_2xl().w_full()
		.bg("white").border().border_color("slate-200").shadow_sm();
	if(page.previewH > 0) {
		char hbuf[32];
		snprintf(hbuf, sizeof(hbuf), "h-[%dpx]", page.previewH);
		previewCard.raw_class(hbuf);
	}
	else {
		previewCard.h_40();
	}
	previewCard.children(previewHead, previewBody);

	/* Code card. */
	Element codeCard = div().flex().flex_col().gap_1().h_48().p_3().w_full()
		.rounded_2xl().bg("slate-900");
	RichText* codeTitle = new RichText("代码示例", "system-cn");
	codeTitle->setClass("w-full h-6 text-xs font-semibold text-slate-400");
	RichText* code = new RichText(page.code);
	code->setClass("w-full flex-1 text-sm text-slate-100");
	codeCard.children(Element(codeTitle), Element(code));

	/* Stacked accordion sections: properties / styles / events / compose. */
	Element accordionEl = Ewok::accordion().flex().flex_col().gap_2().w_full();
	Accordion* accordion = accordionEl.widgetAs<Accordion>();
	accordion->setMultiple(true);

	static const char* accents[4] = {
		"text-indigo-500", "text-sky-600", "text-emerald-600", "text-amber-600"
	};
	static const char* titles[4] = {
		"支持的属性", "支持的样式", "支持的事件", "组合使用说明"
	};
	static const char* values[4] = {"props", "styles", "events", "compose"};
	const char* bodies[4] = {page.props, page.styles, page.events, page.compose};

	SectionItem* sections[4];
	int32_t accordionH = 0;
	for(int i = 0; i < 4; i++) {
		string cls = SECTION_HEADER_CLASS;
		cls += " ";
		cls += accents[i];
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
		scroll->setContentHeight(fixedH + h);
	});

	contentEl.children(header, previewCard, codeCard, accordionEl);
	scroll->setContent(contentEl.release());
	scroll->setContentHeight(fixedH + accordionH);
	scroll->layout();
	scroll->update();
	if(RootWidget* root = scroll->getRoot())
		root->markFull();
}

/* ------------------------------------------------------------------ */
/* Composite workspace case                                            */
/* ------------------------------------------------------------------ */
static void showComposite(ScrollView* scroll) {
	scroll->clearContent();

	Element contentEl = div().flex().flex_col().gap_2().w_full();
	Container* detail = contentEl.widgetAs<Container>();

	Element bar = titleBar("Widget Lab Workspace", "Composite workspace demo")
		.h_12().px_4().rounded_xl().bg("slate-800").text_color("white");

	Element tabList = Ewok::tabs().flex().flex_row().gap_2().h_10().w_full();
	Element tab1 = tab("Workspace").flex_1().h_full().rounded_lg().text_sm().font_semibold()
		.bg("white").text_color("slate-600").selected([](Tw& s) { s.bg("indigo-500").text_color("white"); });
	Element tab2 = tab("Tasks").flex_1().h_full().rounded_lg().text_sm().font_semibold()
		.bg("white").text_color("slate-600").selected([](Tw& s) { s.bg("indigo-500").text_color("white"); });
	Element tab3 = tab("Settings").flex_1().h_full().rounded_lg().text_sm().font_semibold()
		.bg("white").text_color("slate-600").selected([](Tw& s) { s.bg("indigo-500").text_color("white"); });
	tabList.children(tab1, tab2, tab3);
	Tabs* tabsW = tabList.widgetAs<Tabs>();

	Element statusEl = label("Viewing: Workspace · ready")
		.h_6().text_left().text_sm().text_color("slate-500");
	Label* statusLabel = statusEl.widgetAs<Label>();

	/* Left column: task form and sprint progress. */
	Element formCard = div().flex().flex_col().gap_2().p_4().rounded_2xl().bg("white")
		.border().border_color("slate-200").shadow_lg().flex_1();

	Element formTitle = label("New task")
		.h_8().text_left().text_lg().font_bold().text_color("slate-800");
	Element titleEl = input().w_full().h_10().rounded_lg().bg("slate-50")
		.border().border_color("slate-300").px_3().text_sm().text_color("slate-800");
	EditLine* titleEdit = titleEl.widgetAs<EditLine>();
	titleEdit->setPlaceholder("Task title...");

	Element rowA = div().flex().flex_row().gap_2().h_10().w_full();
	Element numEl = numberInput(3, 0, 8, 1).flex_1().h_full();
	styleNumberInput(numEl.widgetAs<NumberInput>());
	Element otpEl = otpInput(4).flex_1().h_full().text_color("slate-700");
	rowA.children(numEl, otpEl);

	Element notify = checkbox("Notify team").w_full().h_8().text_sm().text_color("slate-700");
	notify.widgetAs<Checkbox>()->setChecked(true);
	Element priority = radioGroup().flex().flex_row().gap_2().h_8().w_full();
	Element pLow = radio("Low").flex_1().h_full().text_xs().text_color("slate-700");
	Element pMed = radio("Med").flex_1().h_full().text_xs().text_color("slate-700");
	Element pHigh = radio("High").flex_1().h_full().text_xs().text_color("slate-700");
	priority.children(pLow, pMed, pHigh);
	priority.widgetAs<RadioGroup>()->setSelected(1);

	Element formHint = label("Enter a title and press Add task.")
		.h_6().text_left().text_xs().text_color("slate-400");

	Element toastStackEl = toastStack(3).flex().flex_col().gap_1().h_16().w_full();
	ToastStack* toastStack = toastStackEl.widgetAs<ToastStack>();

	Element buttonsRow = div().flex().flex_row().gap_2().h_10().w_full();
	Element addBtn = button("Add task").flex_1().h_full().rounded_lg().bg("indigo-500")
		.text_color("white").font_semibold().text_sm()
		.hover([](Tw& s) { s.bg("indigo-400"); })
		.active([](Tw& s) { s.bg("indigo-600"); });
	Element clearBtn = button("Clear").w_24().h_full().rounded_lg().bg("slate-200")
		.text_color("slate-700").text_sm();
	buttonsRow.children(addBtn, clearBtn);

	formCard.children(formTitle, titleEl, rowA, notify, priority, formHint, buttonsRow, toastStackEl);

	Element progressCard = div().flex().flex_col().gap_2().p_4().rounded_2xl().bg("white")
		.border().border_color("slate-200").shadow_lg().h_24();
	Element progressTitle = label("Sprint progress")
		.h_6().text_left().text_sm().font_semibold().text_color("slate-600");
	Element progressEl = Ewok::progress(35).h_4().w_full().rounded_full().bg("slate-200");
	Progress* progress = progressEl.widgetAs<Progress>();
	progress->setIndicatorClass("bg-indigo-500 rounded-full");
	progressCard.children(progressTitle, progressEl);

	Element leftCol = div().flex().flex_col().gap_6().flex_1().h_full();
	leftCol.children(formCard, progressCard);

	/* Right column: profile, status, task checklist, pagination. */
	Element tasksCard = div().flex().flex_col().gap_3().p_4().rounded_2xl().bg("white")
		.border().border_color("slate-200").shadow_lg().flex_1().h_full();

	Element profileRow = div().flex().flex_row().items_center().gap_3().h_10().w_full();
	Element avatarEl = avatar("Misa Chen", "").w_10().h_10().rounded_full().bg("indigo-500").text_color("white").text_sm();
	Element profileName = label("Misa Chen · Sprint board")
		.flex_1().h_full().text_left().text_base().font_semibold().text_color("slate-800");
	profileRow.children(avatarEl, profileName);

	Element taskListEl = div().flex().flex_col().gap_2().flex_1().w_full();
	Container* taskList = taskListEl.widgetAs<Container>();
	Element t1 = checkbox("Design review").w_full().h_8().text_sm().text_color("slate-700");
	t1.widgetAs<Checkbox>()->setChecked(true);
	Element t2 = checkbox("Implement widgets").w_full().h_8().text_sm().text_color("slate-700");
	Element t3 = checkbox("Write tutorial").w_full().h_8().text_sm().text_color("slate-700");
	taskListEl.children(t1, t2, t3);

	Element pagEl = pagination(5, 2).w_full().h_10();
	Pagination* paginationW = pagEl.widgetAs<Pagination>();

	tasksCard.children(profileRow, statusEl, taskListEl, pagEl);

	Element rightCol = div().flex().flex_col().flex_1().h_full();
	rightCol.child(tasksCard);

	Element mainRow = div().flex().flex_row().gap_3().flex_1().w_full();
	mainRow.children(leftCol, rightCol);

	/* Wire interactive callbacks. */
	tabsW->setOnChange([tabsW, statusLabel](int index) {
		tabsW->setSelected(index);
		const char* names[] = {"Workspace", "Tasks", "Settings"};
		string text = "Viewing: ";
		text += names[index];
		statusLabel->setLabel(text);
	});
	tabsW->setSelected(0);

	paginationW->setOnChange([statusLabel](int page) {
		char buf[64];
		snprintf(buf, sizeof(buf), "Last action: switched to page %d", page);
		statusLabel->setLabel(buf);
	});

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
		string message = "Task added: ";
		message += title;
		pushToast(toastStack, message, "bg-emerald-500");
		statusLabel->setLabel("Last action: task added");
		titleEdit->setContent("");
		titleEdit->update();
	});

	clearBtn.on_click([titleEdit, statusLabel, toastStack]() {
		titleEdit->setContent("");
		titleEdit->update();
		statusLabel->setLabel("Last action: form cleared");
		pushToast(toastStack, "Form cleared.", "bg-slate-600");
	});

	addTo(detail, bar);
	addTo(detail, tabList);
	addTo(detail, mainRow);
	scroll->setContent(contentEl.release());
	scroll->setContentHeight(808);
	scroll->layout();
	scroll->update();
	if(RootWidget* root = scroll->getRoot())
		root->markFull();
}

static bool lessAlpha(const DocPage* a, const DocPage* b) {
	const unsigned char* x = (const unsigned char*)a->name;
	const unsigned char* y = (const unsigned char*)b->name;
	while(*x != 0 && *y != 0) {
		int cx = *x;
		int cy = *y;
		if(cx >= 'A' && cx <= 'Z') cx = cx - 'A' + 'a';
		if(cy >= 'A' && cy <= 'Z') cy = cy - 'A' + 'a';
		if(cx != cy)
			return cx < cy;
		x++;
		y++;
	}
	return *x == 0 && *y != 0;
}

int main(int argc, char** argv) {
	(void)argc;
	(void)argv;
	X x;
	WidgetWin win;

	const size_t pageCount = sizeof(pages) / sizeof(pages[0]);
	vector<const DocPage*> order;
	for(size_t i = 0; i < pageCount; i++)
		order.push_back(&pages[i]);
	std::sort(order.begin(), order.end(), lessAlpha);

	vector<string> names;
	for(size_t i = 0; i < order.size(); i++)
		names.push_back(order[i]->name);
	names.push_back("Composite Demo");

	Element view = root().flex().flex_row().p_4().gap_3().size_full().bg("slate-100");
	RootWidget* rootWidget = static_cast<RootWidget*>(view.widget());

	NavList* nav = new NavList();
	nav->setNames(names);
	nav->setClass("w-full h-full rounded-xl bg-white");

	Element brandIcon = div().w_8().h_8().rounded_xl().bg_gradient_to_br()
		.from("indigo-500").to("violet-500").flex().items_center().justify_center();
	brandIcon.child(label("W").w_full().h_full().text_center().text_base().font_bold().text_color("white"));
	Element brandText = div().flex().flex_col().gap_0().flex_1().h_10();
	brandText.children(
		label("Widget Lab").h_5().text_left().text_sm().font_bold().text_color("slate-800"),
		label("Widget++ + Tailwind").h_5().text_left().raw_class("text-[10px]").text_color("slate-400"));
	Element brand = div().flex().flex_row().items_center().gap_2().h_10().w_full();
	brand.children(brandIcon, brandText);

	Element sidebarList = div().flex().flex_col().flex_1().w_full();
	sidebarList.child(Element(nav));
	Element sidebarFoot = div().flex().flex_row().items_center().h_6().px_1().w_full();
	sidebarFoot.children(
		label("22 widgets · A-Z").h_6().text_left().raw_class("text-[10px]").text_color("slate-400"),
		label("click to inspect").h_6().text_right().raw_class("text-[10px]").text_color("slate-300"));

	Element sidebar = div().flex().flex_col().gap_2().w_56().h_full().p_2().rounded_2xl().bg("white")
		.border().border_color("slate-200").shadow_sm();
	sidebar.children(brand, sidebarList, sidebarFoot);

	ScrollView* scroll = new ScrollView();
	Element detailEl(scroll);
	detailEl.flex_1().h_full();
	view.children(sidebar, detailEl);

	nav->setOnPick([scroll, order, pageCount](int index) {
		if(index >= 0 && (size_t)index < pageCount)
			showDocPage(scroll, *order[(size_t)index], index, (int)pageCount);
		else if((size_t)index == pageCount)
			showComposite(scroll);
	});
	(void)rootWidget;

	win.setRoot(static_cast<RootWidget*>(view.release()));
	nav->select(0);
	showDocPage(scroll, *order[0], 0, (int)pageCount);
	win.open(&x, -1, -1, -1, X::hidpiSize(600), X::hidpiSize(420),
			"Widget Lab", XWIN_STYLE_NORMAL | XWIN_STYLE_NO_BG_EFFECT);
	win.setTimer(16);
	widgetXRun(&x, &win);
	return 0;
}
