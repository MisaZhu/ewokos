/* EWUI Kit showcase: every Widget++ "Kit" component (Tailwind CSS styled).
 *
 * The left Sidebar switches between four categories. Each category is a
 * scrollable column of cards built with the EWUI-style Element builders
 * (Widget/Ewui.h); every card shows one or more live Kit widgets from
 * Widget/Kit.h.
 */
#include <Widget/Ewui.h>
#include <Widget/WidgetWin.h>
#include <Widget/WidgetX.h>
#include <Widget/Kit.h>
#include <Widget/ScrollView.h>
#include <x++/X.h>
#include <memory>
#include <stdio.h>
#include <string>
#include <vector>

using namespace Ewok;
using namespace std;

/* ------------------------------------------------------------------ */
/* Layout helpers                                                      */
/* ------------------------------------------------------------------ */
static Element sized(Element child, int w, int h) {
	char cls[64];
	snprintf(cls, sizeof(cls), "w-[%dpx] h-[%dpx]", w, h);
	Element box = div();
	box.raw_class(cls);
	box.child(child);
	return box;
}

static Element cardBox(const string& title, Element body, int bodyH) {
	char hc[40];
	snprintf(hc, sizeof(hc), "h-[%dpx]", bodyH + 60);
	Element titleEl = label(title).h_5().text_left().text_sm().font_semibold().text_color("slate-800");
	Element bodyEl = div().flex().flex_row().items_center().gap_3().flex_1().w_full();
	bodyEl.child(body);
	Element c = div().flex().flex_col().gap_2().p_4().rounded_2xl().bg("white")
		.border().border_color("slate-200").w_full();
	c.raw_class(hc);
	c.children(titleEl, bodyEl);
	return c;
}

struct GalleryPage {
	Element col;
	int height;
	int count;
	GalleryPage(): col(div().flex().flex_col().gap_3().p_4().w_full()), height(16), count(0) {}
	void add(const string& title, Element body, int bodyH) {
		Element c = cardBox(title, body, bodyH);
		col.child(c);
		height += bodyH + 60 + (count > 0 ? 12 : 0);
		count++;
	}
	Element finish() {
		height += 16;
		return col;
	}
};

static Element rowBox() {
	return div().flex().flex_row().items_center().gap_3().w_full().h_full();
}

static Element fillBox(Element child) {
	Element b = div().w_full();
	b.child(child);
	return b;
}

/* ------------------------------------------------------------------ */
/* Page 1: Basic components                                            */
/* ------------------------------------------------------------------ */
static void buildBasics(GalleryPage& pg) {
	/* Badge / Tag / Kbd */
	{
		Element body = rowBox();
		body.raw_class("gap-2");
		body.child(sized(Element(new Badge("New")), 60, 26));
		body.child(sized(Element(new Badge("Active", true)), 86, 26));
		body.child(sized(Element(new Badge("Pro")), 54, 26));
		body.child(sized(Element(new Tag("design")), 70, 28));
		body.child(sized(Element(new Tag("closable", true)), 90, 28));
		body.child(sized(Element(new Kbd("Ctrl")), 46, 26));
		body.child(sized(Element(new Kbd("K")), 28, 26));
		pg.add("Badge · Tag · Kbd", body, 40);
	}
	/* Icon */
	{
		Element body = rowBox();
		body.raw_class("gap-2");
		static const KitIcon icons[] = {
			IconHome, IconUser, IconSettings, IconSearch, IconBell, IconCalendar,
			IconMail, IconLock, IconStar, IconHeart, IconFolder, IconFile,
			IconTrash, IconEdit, IconPlus, IconCheck, IconClose, IconInfo
		};
		for(size_t i = 0; i < sizeof(icons) / sizeof(icons[0]); i++)
			body.child(sized(Element(new Icon(icons[i])), 26, 26));
		pg.add("Icon", body, 32);
	}
	/* Alert variants */
	{
		Element col = div().flex().flex_col().gap_2().w_full().h_full();
		Alert* a1 = new Alert("Heads up", "New version is available.", AlertInfo);
		Alert* a2 = new Alert("Saved", "Your changes were stored.", AlertSuccess);
		Alert* a3 = new Alert("Careful", "This action cannot be undone.", AlertWarning);
		Alert* a4 = new Alert("Failed", "Check the network connection.", AlertError);
		a4->setDismissible(true);
		col.children(fillBox(Element(a1)), fillBox(Element(a2)),
			fillBox(Element(a3)), fillBox(Element(a4)));
		pg.add("Alert", col, 188);
	}
	/* Spinner / Skeleton / Shimmer / Empty */
	{
		Element body = rowBox();
		body.child(sized(Element(new Spinner()), 36, 36));
		body.child(sized(Element(new Skeleton()), 110, 20));
		body.child(sized(Element(new Shimmer()), 140, 24));
		body.child(sized(Element(new Empty("No files", "Upload to get started", IconFolder)), 240, 100));
		pg.add("Spinner · Skeleton · Shimmer · Empty", body, 100);
	}
	/* Marker / Bubble / Attachment / Clipboard */
	{
		Element body = rowBox();
		body.child(sized(Element(new Marker("Chapter 1")), 110, 30));
		body.child(sized(Element(new Bubble("Hello! How are you?", false)), 170, 46));
		body.child(sized(Element(new Bubble("Great, thanks!", true)), 130, 46));
		body.child(sized(Element(new Attachment("report.pdf", "2.4 MB")), 170, 46));
		body.child(sized(Element(new Clipboard("widget++", "Copy")), 140, 36));
		pg.add("Marker · Bubble · Attachment · Clipboard", body, 56);
	}
	/* GroupBox / DescriptionList */
	{
		Element body = rowBox();
		GroupBox* gb = new GroupBox("Account");
		Element gbEl(gb);
		gbEl.child(label("Ewok · Developer").w_full().h_full().text_center().text_sm().text_color("slate-600"));
		body.child(sized(gbEl, 220, 120));
		DescriptionList* dl = new DescriptionList();
		dl->addItem("Name", "EwokOS");
		dl->addItem("Version", "0.2.0");
		dl->addItem("Platform", "AArch64 / QEMU");
		body.child(sized(Element(dl), 360, 120));
		pg.add("GroupBox · DescriptionList", body, 130);
	}
	/* DiffView */
	{
		DiffView* dv = new DiffView();
		dv->addLine(0, "void init() {");
		dv->addLine(2, "    setup_old();");
		dv->addLine(1, "    setup_new();");
		dv->addLine(0, "}");
		pg.add("DiffView", Element(dv), 96);
	}
	/* Rating / Stepper / StatusBar */
	{
		Element body = rowBox();
		body.raw_class("gap-4");
		body.child(sized(Element(new Rating(4, 5)), 150, 32));
		Stepper* st = new Stepper();
		vector<string> steps;
		steps.push_back("Account");
		steps.push_back("Profile");
		steps.push_back("Done");
		st->setSteps(steps);
		st->setActive(1, false);
		body.child(sized(Element(st), 340, 58));
		body.child(sized(Element(new StatusBar("Ready", "line 12", "UTF-8")), 220, 30));
		pg.add("Rating · Stepper · StatusBar", body, 64);
	}
}

/* ------------------------------------------------------------------ */
/* Page 2: Form components                                            */
/* ------------------------------------------------------------------ */
static void buildForms(GalleryPage& pg) {
	/* Textarea / InputGroup */
	{
		Element body = rowBox();
		body.child(sized(Element(new Textarea("Write a message...", "Your message")), 280, 96));
		InputGroup* ig = new InputGroup("Search...");
		ig->setPrefix("$");
		ig->setSuffix(".com");
		body.child(sized(Element(ig), 280, 40));
		pg.add("Textarea · InputGroup", body, 100);
	}
	/* Select / Combobox / DatePicker / TimeField */
	{
		Element body = rowBox();
		body.raw_class("gap-2");
		Select* sel = new Select("Pick a fruit");
		vector<string> opts;
		opts.push_back("Apple");
		opts.push_back("Banana");
		opts.push_back("Cherry");
		sel->setOptions(opts);
		sel->setSelected(0);
		Combobox* cb = new Combobox("Search language");
		vector<string> langs;
		langs.push_back("C++");
		langs.push_back("JavaScript");
		langs.push_back("Python");
		langs.push_back("Rust");
		cb->setOptions(langs);
		cb->setValue("C++");
		DatePicker* dp = new DatePicker(2026, 12, 26);
		TimeField* tf = new TimeField(9, 30, 0);
		body.child(sized(Element(sel), 150, 40));
		body.child(sized(Element(cb), 170, 40));
		body.child(sized(Element(dp), 165, 40));
		body.child(sized(Element(tf), 190, 40));
		pg.add("Select · Combobox · DatePicker · TimeField", body, 44);
	}
	/* Calendar */
	{
		Calendar* cal = new Calendar(2026, 12, 26);
		pg.add("Calendar", sized(Element(cal), 260, 230), 230);
	}
	/* ColorPicker */
	{
		ColorPicker* cp = new ColorPicker();
		pg.add("ColorPicker", sized(Element(cp), 320, 74), 80);
	}
	/* SpeechButton */
	{
		SpeechButton* sb = new SpeechButton("Hold to talk");
		pg.add("SpeechButton", sized(Element(sb), 200, 44), 48);
	}
	/* Form / FormItem */
	{
		Form* form = new Form();
		FormItem* email = new FormItem("Email", "We'll never share your email");
		InputGroup* emailInput = new InputGroup("you@example.com");
		email->setControl(emailInput);
		FormItem* plan = new FormItem("Plan", "Choose a subscription tier");
		Select* planSel = new Select("Choose plan");
		vector<string> plans;
		plans.push_back("Free");
		plans.push_back("Pro");
		plans.push_back("Team");
		planSel->setOptions(plans);
		planSel->setSelected(1);
		plan->setControl(planSel);
		Element formEl(form);
		formEl.child(Element(email));
		formEl.child(Element(plan));
		pg.add("Form · FormItem", sized(formEl, 440, 200), 200);
	}
	/* Settings */
	{
		Settings* st = new Settings();
		st->addRow(SettingsRow("Dark mode", "Use dark colors", 0, true));
		st->addRow(SettingsRow("Language", "Display language", 1, false, "English"));
		st->addRow(SettingsRow("About", "Version 0.2.0", 2));
		pg.add("Settings", sized(Element(st), 460, 168), 168);
	}
	/* Questionnaire */
	{
		Questionnaire* q = new Questionnaire();
		vector<string> opts1;
		opts1.push_back("Search engine");
		opts1.push_back("Friend recommendation");
		opts1.push_back("Social media");
		q->addQuestion("How did you hear about us?", opts1);
		vector<string> opts2;
		opts2.push_back("Definitely");
		opts2.push_back("Maybe");
		opts2.push_back("Not sure");
		q->addQuestion("Would you recommend us?", opts2);
		pg.add("Questionnaire", sized(Element(q), 440, 220), 220);
	}
}

/* ------------------------------------------------------------------ */
/* Page 3: Layout components                                           */
/* ------------------------------------------------------------------ */
static void buildLayout(GalleryPage& pg) {
	/* ItemList / VirtualList */
	{
		ItemList* il = new ItemList();
		const char* names[] = { "Inbox", "Starred", "Sent", "Drafts", "Archive", "Spam", "Trash", "Junk" };
		for(size_t i = 0; i < 8; i++)
			il->addItem(names[i]);
		il->setSelected(2);
		VirtualList* vl = new VirtualList();
		for(int i = 0; i < 60; i++) {
			char buf[32];
			snprintf(buf, sizeof(buf), "Item #%d", i + 1);
			vl->addItem(buf);
		}
		vl->setSelected(3);
		Element body = rowBox();
		body.raw_class("gap-4");
		body.child(sized(Element(il), 260, 170));
		body.child(sized(Element(vl), 260, 170));
		pg.add("ItemList · VirtualList", body, 170);
	}
	/* Table / DataTable */
	{
		DataTable* dt = new DataTable();
		vector<string> cols;
		cols.push_back("Component");
		cols.push_back("Category");
		cols.push_back("Score");
		dt->setColumns(cols);
		const char* data[][3] = {
			{"Alert", "Basic", "98"},
			{"Calendar", "Form", "95"},
			{"Table", "Layout", "92"},
			{"Editor", "Advanced", "97"},
			{"Badge", "Basic", "90"}
		};
		for(size_t i = 0; i < 5; i++) {
			vector<string> r;
			r.push_back(data[i][0]);
			r.push_back(data[i][1]);
			r.push_back(data[i][2]);
			dt->addRow(r);
		}
		dt->setSortable(true);
		pg.add("Table · DataTable", sized(Element(dt), 620, 196), 196);
	}
	/* TreeView */
	{
		TreeView* tv = new TreeView();
		int src = tv->addNode("src");
		int lib = tv->addNode("widget++", src);
		tv->addNode("KitBasic.cc", lib);
		tv->addNode("KitForm.cc", lib);
		tv->addNode("KitLayout.cc", lib);
		int app = tv->addNode("apps", src);
		tv->addNode("ewuiKitDemo.cc", app);
		tv->setSelected(2);
		pg.add("TreeView", sized(Element(tv), 320, 170), 170);
	}
	/* Dock */
	{
		Dock* dock = new Dock();
		Label* p1 = new Label("Overview: 59 EWUI Kit components");
		p1->setClass("w-full h-full text-center text-sm text-slate-600");
		Label* p2 = new Label("Details: every control uses Tailwind CSS");
		p2->setClass("w-full h-full text-center text-sm text-slate-600");
		Label* p3 = new Label("Activity: click the tabs above to switch");
		p3->setClass("w-full h-full text-center text-sm text-slate-600");
		dock->addPage("Overview", p1);
		dock->addPage("Details", p2);
		dock->addPage("Activity", p3);
		pg.add("Dock", Element(dock), 150);
	}
	/* GridLayout */
	{
		GridLayout* grid = new GridLayout(3, 8);
		static const char* tags[6] = { "Indigo", "Sky", "Emerald", "Amber", "Rose", "Violet" };
		static const char* tones[6] = {
			"bg-indigo-100 text-indigo-700", "bg-sky-100 text-sky-700",
			"bg-emerald-100 text-emerald-700", "bg-amber-100 text-amber-700",
			"bg-rose-100 text-rose-700", "bg-violet-100 text-violet-700"
		};
		for(int i = 0; i < 6; i++) {
			string cls = "w-full h-full rounded-lg text-center text-sm font-semibold ";
			cls += tones[i];
			Element cell = label(tags[i]).raw_class(cls.c_str());
			grid->add(cell.release());
		}
		pg.add("GridLayout", sized(Element(grid), 620, 150), 150);
	}
	/* Carousel */
	{
		Carousel* car = new Carousel();
		Label* c1 = new Label("Slide 1 — Widget++");
		c1->setClass("w-full h-full text-center text-base font-semibold text-indigo-700 bg-indigo-50 rounded-xl");
		Label* c2 = new Label("Slide 2 — Tailwind CSS");
		c2->setClass("w-full h-full text-center text-base font-semibold text-sky-700 bg-sky-50 rounded-xl");
		Label* c3 = new Label("Slide 3 — EWUI Kit");
		c3->setClass("w-full h-full text-center text-base font-semibold text-emerald-700 bg-emerald-50 rounded-xl");
		car->addPage(c1);
		car->addPage(c2);
		car->addPage(c3);
		pg.add("Carousel", Element(car), 160);
	}
	/* Resizable */
	{
		Resizable* res = new Resizable(NULL, NULL, true, 40);
		Label* left = new Label("Left pane");
		left->setClass("w-full h-full text-center text-sm text-indigo-700 bg-indigo-50 rounded-xl");
		Label* right = new Label("Right pane");
		right->setClass("w-full h-full text-center text-sm text-sky-700 bg-sky-50 rounded-xl");
		res->setPanels(left, right);
		pg.add("Resizable", Element(res), 130);
	}
	/* Chart / Plot */
	{
		Element body = rowBox();
		body.raw_class("gap-4");
		Chart* chart = new Chart("Weekly downloads", 0);
		vector<float> vals;
		vals.push_back(12); vals.push_back(18); vals.push_back(9); vals.push_back(22);
		vals.push_back(17); vals.push_back(25); vals.push_back(20);
		chart->setValues(vals);
		vector<string> labels;
		labels.push_back("M"); labels.push_back("T"); labels.push_back("W");
		labels.push_back("T"); labels.push_back("F"); labels.push_back("S"); labels.push_back("S");
		chart->setLabels(labels);
		Plot* plot = new Plot("Temperature");
		vector<float> xs, ys;
		for(int i = 0; i < 7; i++) {
			xs.push_back((float)i);
			ys.push_back(14.0f + (float)((i * 37) % 11));
		}
		plot->setPoints(xs, ys);
		body.child(sized(Element(chart), 310, 170));
		body.child(sized(Element(plot), 310, 170));
		pg.add("Chart · Plot", body, 176);
	}
}

/* ------------------------------------------------------------------ */
/* Page 4: Advanced components                                         */
/* ------------------------------------------------------------------ */
static void buildAdvanced(GalleryPage& pg, RootWidget* root) {
	/* Message / MessageScroller */
	{
		Message* msg = new Message("Alice", "10:24", "Hey! Ready for the design review?", false);
		MessageScroller* ms = new MessageScroller();
		ms->addMessage(MessageData("Alice", "10:24", "Hey! Ready for the review?", false));
		ms->addMessage(MessageData("You", "10:25", "Sure, give me 5 minutes.", true));
		ms->addMessage(MessageData("Alice", "10:26", "Great, I'll share the link.", false));
		ms->addMessage(MessageData("You", "10:27", "Perfect, thanks!", true));
		Element body = rowBox();
		body.raw_class("gap-4");
		body.child(sized(Element(msg), 270, 96));
		body.child(sized(Element(ms), 320, 190));
		pg.add("Message · MessageScroller", body, 196);
	}
	/* Notification */
	{
		Element col = div().flex().flex_col().gap_2().w_full().h_full();
		Notification* n1 = new Notification("Build succeeded", "All targets compiled with zero warnings.", AlertSuccess);
		Notification* n2 = new Notification("Test failed", "3 assertions failed in kit.spec.ts.", AlertError);
		col.children(fillBox(Element(n1)), fillBox(Element(n2)));
		pg.add("Notification", col, 136);
	}
	/* MenuList / DropdownButton / Popover / HoverCard / Tooltip */
	{
		Element body = rowBox();
		body.raw_class("gap-2");
		MenuList* menu = new MenuList();
		menu->addItem("New file");
		menu->addItem("Open...");
		menu->addItem("Save");
		menu->addItem("Export");
		DropdownButton* dd = new DropdownButton("Actions");
		dd->addItem("Rename");
		dd->addItem("Duplicate");
		dd->addItem("Delete");
		Popover* pop = new Popover("Popover", "Contextual information shown in a floating card.");
		HoverCard* hc = new HoverCard("Hover Card", "Rich preview with title and description.");
		Tooltip* tip = new Tooltip("Tooltip");
		body.child(sized(Element(menu), 140, 136));
		body.child(sized(Element(dd), 130, 38));
		body.child(sized(Element(pop), 165, 110));
		body.child(sized(Element(hc), 165, 110));
		body.child(sized(Element(tip), 100, 28));
		pg.add("MenuList · DropdownButton · Popover · HoverCard · Tooltip", body, 140);
	}
	/* CommandPalette / ThemeSwitcher / FocusTrap */
	{
		CommandPalette* cp = new CommandPalette();
		cp->addCommand("Open settings");
		cp->addCommand("Toggle dark mode");
		cp->addCommand("Reload window");
		cp->addCommand("Show notifications");
		ThemeSwitcher* ts = new ThemeSwitcher("Dark mode");
		FocusTrap* trap = new FocusTrap();
		trap->setClass("w-full h-[72px] flex flex-row gap-2 items-center");
		{
			Element b1 = button("Button A").raw_class("w-[112px] h-9").rounded_lg().bg("indigo-500")
				.text_color("white").text_sm().font_semibold();
			Element b2 = button("Button B").raw_class("w-[112px] h-9").rounded_lg().bg("sky-500")
				.text_color("white").text_sm().font_semibold();
			trap->add(b1.release());
			trap->add(b2.release());
		}
		Element col = div().flex().flex_col().gap_3().flex_1().h_full();
		char swCls[32];
		(void)swCls;
		Element swEl = Element(ts);
		swEl.raw_class("w-full h-[44px]");
		col.child(swEl);
		col.child(Element(trap));
		Element body = rowBox();
		body.raw_class("gap-4");
		body.child(sized(Element(cp), 340, 190));
		Element colWrap = div().flex().flex_row().items_center().gap_4().flex_1().h_full();
		colWrap.child(col);
		body.child(colWrap);
		pg.add("CommandPalette · ThemeSwitcher · FocusTrap", body, 196);
	}
	/* DialogBox / AlertDialogBox / Sheet */
	{
		Element body = rowBox();
		shared_ptr<DialogBox> dlg = std::make_shared<DialogBox>("Delete project?",
			"This will permanently remove the project and all of its files. This action cannot be undone.");
		dlg->setButtons("Delete", "Cancel");
		shared_ptr<AlertDialogBox> adlg = std::make_shared<AlertDialogBox>("Unsaved changes",
			"You have unsaved changes. Discard them?", AlertWarning);
		adlg->setButtons("Discard", "Keep editing");
		shared_ptr<Sheet> sheet = std::make_shared<Sheet>("Notifications",
			"You're all caught up. New alerts will appear here as they arrive.");
		Element b1 = button("Dialog").h_9().px_4().rounded_lg().bg("indigo-500")
			.text_color("white").text_sm().font_semibold();
		Element b2 = button("Alert Dialog").h_9().px_4().rounded_lg().bg("amber-500")
			.text_color("white").text_sm().font_semibold();
		Element b3 = button("Sheet").h_9().px_4().rounded_lg().bg("slate-700")
			.text_color("white").text_sm().font_semibold();
		b1.on_click([dlg, root]() { dlg->open(root); });
		b2.on_click([adlg, root]() { adlg->open(root); });
		b3.on_click([sheet, root]() { sheet->open(root); });
		body.children(b1, b2, b3);
		pg.add("Dialog · AlertDialog · Sheet", body, 44);
	}
	/* Editor */
	{
		Editor* ed = new Editor("cpp");
		ed->setText(
			"// EWUI Kit Editor\n"
			"int main() {\n"
			"    Widget* w = new Editor(\"cpp\");\n"
			"    w->setClass(\"w-full h-full rounded-xl\");\n"
			"    return 0; // done\n"
			"}\n");
		pg.add("Editor", Element(ed), 180);
	}
}

/* ------------------------------------------------------------------ */
/* Page switching                                                      */
/* ------------------------------------------------------------------ */
static void showPage(ScrollView* scroll, RootWidget* root, int idx) {
	scroll->clearContent();
	GalleryPage pg;
	switch(idx) {
	case 1: buildForms(pg); break;
	case 2: buildLayout(pg); break;
	case 3: buildAdvanced(pg, root); break;
	default: buildBasics(pg); break;
	}
	Element content = pg.finish();
	scroll->setContent(content.release());
	scroll->setContentHeight(pg.height);
	scroll->layout();
	scroll->update();
	if(RootWidget* r = scroll->getRoot())
		r->markFull();
}

int main(int argc, char** argv) {
	(void)argc;
	(void)argv;
	X x;
	WidgetWin win;

	Element view = root().flex().flex_row().p_4().gap_4().size_full().bg("slate-100");
	RootWidget* rootWidget = static_cast<RootWidget*>(view.widget());

	Sidebar* nav = new Sidebar();
	nav->addItem("Basics", IconStar);
	nav->addItem("Forms", IconEdit);
	nav->addItem("Layout", IconFolder);
	nav->addItem("Advanced", IconSettings);
	nav->setSelected(0);
	nav->setClass("flex-1 w-full");
	Element navEl(nav);

	Element brandIcon = div().w_8().h_8().rounded_xl().bg_gradient_to_br()
		.from("indigo-500").to("violet-500").flex().items_center().justify_center();
	brandIcon.child(label("K").w_full().h_full().text_center().text_base().font_bold().text_color("white"));
	Element brandText = div().flex().flex_col().gap_0().flex_1().h_10();
	brandText.children(
		label("EWUI Kit").h_5().text_left().text_sm().font_bold().text_color("slate-800"),
		label("Widget++ + Tailwind").h_5().text_left().raw_class("text-[10px]").text_color("slate-400"));
	Element brand = div().flex().flex_row().items_center().gap_2().h_10().w_full();
	brand.children(brandIcon, brandText);

	Element sidebarList = div().flex().flex_col().flex_1().w_full();
	sidebarList.child(navEl);
	Element sidebarFoot = label("59 components · Tailwind CSS").h_6().w_full().px_1()
		.text_left().raw_class("text-[10px]").text_color("slate-400");

	Element sidebar = div().flex().flex_col().gap_2().w_48().h_full().p_2().rounded_2xl().bg("white")
		.border().border_color("slate-200").shadow_sm();
	sidebar.children(brand, sidebarList, sidebarFoot);

	ScrollView* scroll = new ScrollView();
	Element detailEl(scroll);
	detailEl.flex_1().h_full();
	view.children(sidebar, detailEl);

	nav->setOnChange([scroll, rootWidget](int index) {
		showPage(scroll, rootWidget, index);
	});

	win.setRoot(static_cast<RootWidget*>(view.release()));
	showPage(scroll, rootWidget, 0);
	win.open(&x, -1, -1, -1, X::hidpiSize(620), X::hidpiSize(440),
			"EWUI Kit", XWIN_STYLE_NORMAL | XWIN_STYLE_NO_BG_EFFECT);
	win.setTimer(16);
	widgetXRun(&x, &win);
	return 0;
}
