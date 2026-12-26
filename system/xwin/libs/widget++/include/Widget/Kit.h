#ifndef WIDGET_KIT_HH
#define WIDGET_KIT_HH

/* EWUI Kit style component set for Widget++.
 *
 * Each control follows the Widget++ Tailwind conventions: setClass()/EWUI
 * classes style the surface, colors default to a slate/indigo palette, and
 * interactive controls report changes through std::function callbacks.
 * Components whose names would collide with legacy Widget/WidgetEx classes
 * use a distinct name (DiffView, ItemList, TreeView, ScrollView, MenuList,
 * DialogBox, Editor, ThemeSwitcher...).
 */

#include <Widget/Widget.h>
#include <Widget/Container.h>
#include <Widget/LabelButton.h>
#include <Widget/EditLine.h>
#include <Widget/Button.h>
#include <Widget/Label.h>
#include <functional>
#include <string>
#include <vector>

namespace Ewok {

/* ------------------------------------------------------------------ */
/* Icons                                                               */
/* ------------------------------------------------------------------ */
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
	KitIcon icon;
public:
	const char* styleType() const override { return "Icon"; }
	Icon(KitIcon ic = IconNone);
	void setIcon(KitIcon ic);
	KitIcon getIcon() const { return icon; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
};

/* ------------------------------------------------------------------ */
/* Basic display components                                            */
/* ------------------------------------------------------------------ */
class Badge: public Widget {
	std::string text;
	bool dot;
public:
	const char* styleType() const override { return "Badge"; }
	Badge(const std::string& t = "", bool withDot = false);
	void setText(const std::string& t);
	void setDot(bool v) { dot = v; update(); }
	const std::string& getText() const { return text; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
};

class Tag: public Widget {
	std::string text;
	bool closable;
	std::function<void()> onClose;
public:
	const char* styleType() const override { return "Tag"; }
	Tag(const std::string& t = "", bool closeable = false);
	void setText(const std::string& t) { text = t; update(); }
	void setClosable(bool v) { closable = v; update(); }
	void setOnClose(const std::function<void()>& fn) { onClose = fn; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
};

class Kbd: public Widget {
	std::string text;
public:
	const char* styleType() const override { return "Kbd"; }
	Kbd(const std::string& t = "");
	void setText(const std::string& t) { text = t; update(); }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
};

enum KitAlertVariant { AlertInfo = 0, AlertSuccess, AlertWarning, AlertError };

class Alert: public Widget {
	std::string title;
	std::string message;
	KitAlertVariant variant;
	bool dismissible;
	std::function<void()> onDismiss;
public:
	const char* styleType() const override { return "Alert"; }
	Alert(const std::string& t = "", const std::string& m = "", KitAlertVariant v = AlertInfo);
	void setTitle(const std::string& t) { title = t; update(); }
	void setMessage(const std::string& m) { message = m; update(); }
	void setVariant(KitAlertVariant v) { variant = v; update(); }
	void setDismissible(bool v) { dismissible = v; update(); }
	void setOnDismiss(const std::function<void()>& fn) { onDismiss = fn; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
};

class Spinner: public Widget {
	int phase;
public:
	const char* styleType() const override { return "Spinner"; }
	Spinner();
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	void doTimer(uint32_t fps, uint32_t timerSteps) override;
};

class Skeleton: public Widget {
public:
	const char* styleType() const override { return "Skeleton"; }
	Skeleton();
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
};

class Shimmer: public Widget {
	int phase;
public:
	const char* styleType() const override { return "Shimmer"; }
	Shimmer();
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	void doTimer(uint32_t fps, uint32_t timerSteps) override;
};

class Empty: public Widget {
	std::string title;
	std::string description;
	KitIcon icon;
public:
	const char* styleType() const override { return "Empty"; }
	Empty(const std::string& t = "", const std::string& d = "", KitIcon ic = IconFolder);
	void setTitle(const std::string& t) { title = t; update(); }
	void setDescription(const std::string& d) { description = d; update(); }
	void setIcon(KitIcon ic) { icon = ic; update(); }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
};

class Marker: public Widget {
	std::string text;
public:
	const char* styleType() const override { return "Marker"; }
	Marker(const std::string& t = "");
	void setText(const std::string& t) { text = t; update(); }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
};

class Bubble: public Widget {
	std::string text;
	bool rightAligned;
public:
	const char* styleType() const override { return "Bubble"; }
	Bubble(const std::string& t = "", bool rightSide = false);
	void setText(const std::string& t) { text = t; update(); }
	void setRightAligned(bool v) { rightAligned = v; update(); }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
};

class Attachment: public Widget {
	std::string name;
	std::string sizeText;
	bool removable;
	std::function<void()> onRemove;
public:
	const char* styleType() const override { return "Attachment"; }
	Attachment(const std::string& n = "", const std::string& sz = "");
	void setName(const std::string& n) { name = n; update(); }
	void setSizeText(const std::string& sz) { sizeText = sz; update(); }
	void setRemovable(bool v) { removable = v; update(); }
	void setOnRemove(const std::function<void()>& fn) { onRemove = fn; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
};

class Clipboard: public Widget {
	std::string text;
	std::string label;
	bool copied;
	int timerMs;
	std::function<void(const std::string&)> onCopied;
public:
	const char* styleType() const override { return "Clipboard"; }
	Clipboard(const std::string& value = "", const std::string& caption = "Copy");
	void setText(const std::string& v) { text = v; update(); }
	void setLabel(const std::string& l) { label = l; update(); }
	void setOnCopied(const std::function<void(const std::string&)>& fn) { onCopied = fn; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
	void doTimer(uint32_t fps, uint32_t timerSteps) override;
};

class GroupBox: public Container {
	std::string title;
public:
	const char* styleType() const override { return "GroupBox"; }
	GroupBox(const std::string& t = "");
	void setTitle(const std::string& t) { title = t; update(); }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
};

class DescriptionList: public Widget {
	std::vector<std::string> keys;
	std::vector<std::string> values;
public:
	const char* styleType() const override { return "DescriptionList"; }
	DescriptionList();
	void addItem(const std::string& key, const std::string& value);
	void clear();
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
};

struct DiffLine {
	int kind; /* 0 context, 1 add, 2 del */
	std::string text;
	DiffLine(int k = 0, const std::string& t = ""): kind(k), text(t) {}
};

class DiffView: public Widget {
	std::vector<DiffLine> lines;
	bool showNumbers;
public:
	const char* styleType() const override { return "DiffView"; }
	DiffView();
	void addLine(int kind, const std::string& text) { lines.push_back(DiffLine(kind, text)); update(); }
	void clear() { lines.clear(); update(); }
	void setShowNumbers(bool v) { showNumbers = v; update(); }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
};

class Rating: public Widget {
	int value;
	int maxValue;
	std::function<void(int)> onChange;
public:
	const char* styleType() const override { return "Rating"; }
	Rating(int v = 0, int maxV = 5);
	void setValue(int v, bool notify = false);
	int getValue() const { return value; }
	void setOnChange(const std::function<void(int)>& fn) { onChange = fn; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
};

class Stepper: public Widget {
	std::vector<std::string> steps;
	int active;
	std::function<void(int)> onChange;
public:
	const char* styleType() const override { return "Stepper"; }
	Stepper();
	void setSteps(const std::vector<std::string>& s) { steps = s; update(); }
	void setActive(int i, bool notify = false);
	int getActive() const { return active; }
	void setOnChange(const std::function<void(int)>& fn) { onChange = fn; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
};

class StatusBar: public Widget {
	std::string leftText, centerText, rightText;
public:
	const char* styleType() const override { return "StatusBar"; }
	StatusBar(const std::string& l = "", const std::string& c = "", const std::string& r = "");
	void setLeft(const std::string& t) { leftText = t; update(); }
	void setCenter(const std::string& t) { centerText = t; update(); }
	void setRight(const std::string& t) { rightText = t; update(); }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
};

class Sidebar: public Widget {
	std::vector<std::string> items;
	std::vector<KitIcon> icons;
	int selected;
	std::function<void(int)> onChange;
	int itemHeight;
public:
	const char* styleType() const override { return "Sidebar"; }
	Sidebar();
	void addItem(const std::string& label, KitIcon icon = IconNone);
	void setSelected(int i, bool notify = false);
	int getSelected() const { return selected; }
	void setItemHeight(int h) { itemHeight = h; update(); }
	void setOnChange(const std::function<void(int)>& fn) { onChange = fn; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
};

/* ------------------------------------------------------------------ */
/* Form components                                                     */
/* ------------------------------------------------------------------ */
class Textarea: public Widget {
	std::string content;
	std::string placeholder;
	bool focusedFlag;
	std::function<void(const std::string&)> onChange;
public:
	const char* styleType() const override { return "Textarea"; }
	Textarea(const std::string& initial = "", const std::string& ph = "");
	void setContent(const std::string& c) { content = c; update(); }
	const std::string& getContent() const { return content; }
	void setPlaceholder(const std::string& p) { placeholder = p; update(); }
	void setOnChange(const std::function<void(const std::string&)>& fn) { onChange = fn; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
	bool onIM(xevent_t* ev) override;
};

class InputGroup: public Container {
	Label* prefixLabel;
	Label* suffixLabel;
	EditLine* edit;
public:
	const char* styleType() const override { return "InputGroup"; }
	InputGroup(const std::string& placeholder = "");
	void setPrefix(const std::string& text);
	void setSuffix(const std::string& text);
	EditLine* getEdit() const { return edit; }
};

class Select: public Widget {
	std::vector<std::string> options;
	int selected;
	std::string placeholder;
	std::function<void(int)> onChange;
public:
	const char* styleType() const override { return "Select"; }
	Select(const std::string& ph = "Select...");
	void setOptions(const std::vector<std::string>& opts);
	void setSelected(int index, bool notify = false);
	int getSelected() const { return selected; }
	const std::string& getSelectedText() const;
	void setOnChange(const std::function<void(int)>& fn) { onChange = fn; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
};

class Combobox: public Widget {
	std::vector<std::string> options;
	std::string value;
	std::string placeholder;
	std::function<void(const std::string&)> onChange;
public:
	const char* styleType() const override { return "Combobox"; }
	Combobox(const std::string& ph = "Search...");
	void setOptions(const std::vector<std::string>& opts);
	void setValue(const std::string& v, bool notify = false);
	const std::string& getValue() const { return value; }
	void setOnChange(const std::function<void(const std::string&)>& fn) { onChange = fn; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
};

class Calendar: public Widget {
	int year, month, day; /* month 1..12, day 1..31, 0 = none */
	std::function<void(int, int, int)> onSelect;
public:
	const char* styleType() const override { return "Calendar"; }
	Calendar(int y = 2026, int m = 12, int d = 0);
	void setDate(int y, int m, int d) { year = y; month = m; day = d; update(); }
	void getDate(int& y, int& m, int& d) const { y = year; m = month; d = day; }
	void setOnSelect(const std::function<void(int, int, int)>& fn) { onSelect = fn; }
	static int daysInMonth(int y, int m);
	static int weekdayOf(int y, int m, int d);
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
};

class DatePicker: public Widget {
	int year, month, day;
	std::function<void(int, int, int)> onChange;
public:
	const char* styleType() const override { return "DatePicker"; }
	DatePicker(int y = 2026, int m = 12, int d = 26);
	void setDate(int y, int m, int d) { year = y; month = m; day = d; update(); }
	void getDate(int& y, int& m, int& d) const { y = year; m = month; d = day; }
	void setOnChange(const std::function<void(int, int, int)>& fn) { onChange = fn; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
};

class TimeField: public Widget {
	int hour, minute, second;
	std::function<void(int, int, int)> onChange;
	void changed();
public:
	const char* styleType() const override { return "TimeField"; }
	TimeField(int h = 0, int m = 0, int s = 0);
	void setTime(int h, int m, int s) { hour = h; minute = m; second = s; update(); }
	void setOnChange(const std::function<void(int, int, int)>& fn) { onChange = fn; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
};

class ColorPicker: public Widget {
	std::vector<uint32_t> colors;
	int selected;
	std::function<void(uint32_t)> onChange;
public:
	const char* styleType() const override { return "ColorPicker"; }
	ColorPicker();
	void setColors(const std::vector<uint32_t>& cs);
	void setSelected(int index, bool notify = false);
	int getSelected() const { return selected; }
	uint32_t getColor() const;
	void setOnChange(const std::function<void(uint32_t)>& fn) { onChange = fn; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
};

class Form: public Container {
public:
	const char* styleType() const override { return "Form"; }
	Form();
};

class FormItem: public Container {
	Label* caption;
	Label* hint;
	Container* controlHost;
public:
	const char* styleType() const override { return "FormItem"; }
	FormItem(const std::string& label = "", const std::string& description = "");
	void setLabel(const std::string& t);
	void setDescription(const std::string& t);
	void setControl(Widget* control);
	Container* getControlHost() const { return controlHost; }
};

class SpeechButton: public Widget {
	bool recording;
	int seconds;
	std::string label;
	std::function<void(bool)> onStateChange;
public:
	const char* styleType() const override { return "SpeechButton"; }
	SpeechButton(const std::string& text = "Hold to talk");
	bool isRecording() const { return recording; }
	void setOnStateChange(const std::function<void(bool)>& fn) { onStateChange = fn; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
	void doTimer(uint32_t fps, uint32_t timerSteps) override;
};

struct SettingsRow {
	std::string title;
	std::string description;
	int kind; /* 0 toggle, 1 value, 2 chevron */
	bool on;
	std::string value;
	SettingsRow(const std::string& t = "", const std::string& d = "", int k = 0, bool toggled = false, const std::string& v = "")
		: title(t), description(d), kind(k), on(toggled), value(v) {}
};

class Settings: public Widget {
	std::vector<SettingsRow> rows;
	std::function<void(int, bool)> onToggle;
	std::function<void(int)> onActivate;
public:
	const char* styleType() const override { return "Settings"; }
	Settings();
	void addRow(const SettingsRow& row) { rows.push_back(row); update(); }
	void clear() { rows.clear(); update(); }
	void setOnToggle(const std::function<void(int, bool)>& fn) { onToggle = fn; }
	void setOnActivate(const std::function<void(int)>& fn) { onActivate = fn; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
};

struct Question {
	std::string title;
	std::vector<std::string> options;
	Question(const std::string& t = "", const std::vector<std::string>& o = std::vector<std::string>()): title(t), options(o) {}
};

class Questionnaire: public Widget {
	std::vector<Question> questions;
	std::vector<int> answers;
	int current;
	std::function<void(const std::vector<int>&)> onComplete;
public:
	const char* styleType() const override { return "Questionnaire"; }
	Questionnaire();
	void addQuestion(const std::string& title, const std::vector<std::string>& options);
	void setOnComplete(const std::function<void(const std::vector<int>&)>& fn) { onComplete = fn; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
};

/* ------------------------------------------------------------------ */
/* Layout & advanced components                                        */
/* ------------------------------------------------------------------ */
class ItemList: public Widget {
	std::vector<std::string> items;
	int selected;
	int scrollY;
	int itemHeight;
	std::function<void(int)> onSelect;
public:
	const char* styleType() const override { return "ItemList"; }
	ItemList();
	void addItem(const std::string& t) { items.push_back(t); update(); }
	void clear() { items.clear(); selected = -1; scrollY = 0; update(); }
	void setSelected(int i, bool notify = false);
	int getSelected() const { return selected; }
	void setItemHeight(int h) { itemHeight = h; update(); }
	void setOnSelect(const std::function<void(int)>& fn) { onSelect = fn; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
};

class Table: public Widget {
protected:
	std::vector<std::string> columns;
	std::vector<std::vector<std::string> > rows;
	int selectedRow;
	std::vector<int> colWidths;
	bool sortable;
	int sortColumn;
	bool sortAsc;
	void computeColumns(int width);
	void sortRows();
	std::function<void(int)> onRowClick;
	std::function<void(int, bool)> onSort;
	virtual void onHeaderClick(int col);
public:
	const char* styleType() const override { return "Table"; }
	Table();
	void setColumns(const std::vector<std::string>& cols);
	void addRow(const std::vector<std::string>& cells);
	void clear() { rows.clear(); selectedRow = -1; update(); }
	void setSelectedRow(int r, bool notify = false);
	int getSelectedRow() const { return selectedRow; }
	void setSortable(bool v) { sortable = v; update(); }
	void setOnRowClick(const std::function<void(int)>& fn) { onRowClick = fn; }
	void setOnSort(const std::function<void(int, bool)>& fn) { onSort = fn; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
};

class DataTable: public Table {
public:
	const char* styleType() const override { return "DataTable"; }
	DataTable();
protected:
	void onHeaderClick(int col) override;
};

struct TreeNode {
	std::string label;
	int parent;
	bool expanded;
	int depth;
	TreeNode(const std::string& l = "", int p = -1, bool e = false, int d = 0): label(l), parent(p), expanded(e), depth(d) {}
};

class TreeView: public Widget {
	std::vector<TreeNode> nodes;
	int selected;
	int rowHeight;
	std::function<void(int)> onSelect;
public:
	const char* styleType() const override { return "TreeView"; }
	TreeView();
	int addNode(const std::string& label, int parent = -1);
	void clear() { nodes.clear(); selected = -1; update(); }
	void setSelected(int i, bool notify = false);
	int getSelected() const { return selected; }
	void setOnSelect(const std::function<void(int)>& fn) { onSelect = fn; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
};

class VirtualList: public Widget {
	std::vector<std::string> items;
	int itemHeight;
	int scrollY;
	int selected;
	std::function<void(int)> onSelect;
public:
	const char* styleType() const override { return "VirtualList"; }
	VirtualList();
	void setItems(const std::vector<std::string>& its) { items = its; scrollY = 0; selected = -1; update(); }
	void addItem(const std::string& t) { items.push_back(t); update(); }
	int count() const { return (int)items.size(); }
	void setItemHeight(int h) { itemHeight = h; update(); }
	void setSelected(int i, bool notify = false);
	int getSelected() const { return selected; }
	void setOnSelect(const std::function<void(int)>& fn) { onSelect = fn; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
};

class Dock: public Container {
	std::vector<std::string> tabs;
	std::vector<Widget*> pages;
	int active;
	int headerH;
	std::function<void(int)> onChange;
public:
	const char* styleType() const override { return "Dock"; }
	Dock();
	void addPage(const std::string& title, Widget* page);
	void setActive(int index, bool notify = false);
	int getActive() const { return active; }
	void setOnChange(const std::function<void(int)>& fn) { onChange = fn; }
protected:
	void onLayout() override;
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onEvent(xevent_t* ev) override;
};

class GridLayout: public Container {
	int cols;
	int gapPx;
public:
	const char* styleType() const override { return "GridLayout"; }
	GridLayout(int columns = 3, int gap = 8);
	void setColumns(int c) { cols = c > 0 ? c : 1; layout(); update(); }
	void setGap(int g) { gapPx = g; layout(); update(); }
protected:
	void onLayout() override;
};

class Carousel: public Container {
	std::vector<Widget*> pages;
	int current;
	int footerH;
	std::function<void(int)> onChange;
public:
	const char* styleType() const override { return "Carousel"; }
	Carousel();
	void addPage(Widget* page);
	void setCurrent(int index, bool notify = false);
	int getCurrent() const { return current; }
	int pageCount() const { return (int)pages.size(); }
	void setOnChange(const std::function<void(int)>& fn) { onChange = fn; }
protected:
	void onLayout() override;
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onEvent(xevent_t* ev) override;
};

class Chart: public Widget {
	std::vector<float> values;
	std::vector<std::string> labels;
	std::string title;
	int mode; /* 0 bar, 1 line */
public:
	const char* styleType() const override { return "Chart"; }
	Chart(const std::string& t = "", int m = 0);
	void setValues(const std::vector<float>& v) { values = v; update(); }
	void setLabels(const std::vector<std::string>& l) { labels = l; update(); }
	void setMode(int m) { mode = m; update(); }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
};

class Plot: public Widget {
	std::vector<float> xs, ys;
	std::string title;
public:
	const char* styleType() const override { return "Plot"; }
	Plot(const std::string& t = "");
	void setPoints(const std::vector<float>& x, const std::vector<float>& y) { xs = x; ys = y; update(); }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
};

class Resizable: public Container {
	Widget* first;
	Widget* second;
	int ratio; /* percent for first pane */
	bool horizontal; /* split left/right */
	bool dragging;
public:
	const char* styleType() const override { return "Resizable"; }
	Resizable(Widget* a = NULL, Widget* b = NULL, bool horizontalSplit = true, int percent = 50);
	void setPanels(Widget* a, Widget* b);
	void setRatio(int percent) { ratio = percent; layout(); update(); }
	int getRatio() const { return ratio; }
protected:
	void onLayout() override;
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onEvent(xevent_t* ev) override;
};

struct MessageData {
	std::string name;
	std::string time;
	std::string text;
	bool own;
	MessageData(const std::string& n = "", const std::string& t = "", const std::string& body = "", bool o = false)
		: name(n), time(t), text(body), own(o) {}
};

class Message: public Widget {
	std::string name, timeText, text;
	bool own;
public:
	const char* styleType() const override { return "Message"; }
	Message(const std::string& n = "", const std::string& t = "", const std::string& body = "", bool o = false);
	void setData(const MessageData& d);
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
};

class MessageScroller: public Widget {
	std::vector<MessageData> messages;
	int scrollY;
	int contentH;
public:
	const char* styleType() const override { return "MessageScroller"; }
	MessageScroller();
	void addMessage(const MessageData& m) { messages.push_back(m); update(); }
	void setMessages(const std::vector<MessageData>& m) { messages = m; scrollY = 0; update(); }
	void scrollToEnd();
	void clear() { messages.clear(); scrollY = 0; update(); }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
};

class Notification: public Widget {
	std::string title;
	std::string body;
	KitAlertVariant variant;
	std::function<void()> onDismiss;
public:
	const char* styleType() const override { return "Notification"; }
	Notification(const std::string& t = "", const std::string& b = "", KitAlertVariant v = AlertInfo);
	void setTitle(const std::string& t) { title = t; update(); }
	void setBody(const std::string& b) { body = b; update(); }
	void setVariant(KitAlertVariant v) { variant = v; update(); }
	void setOnDismiss(const std::function<void()>& fn) { onDismiss = fn; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
};

/* Modal overlays: call open(root) to show over the whole window; the
 * overlay removes itself on close and invokes the callbacks. */
class DialogBox: public Widget {
protected:
	std::string title;
	std::string message;
	std::string confirmText;
	std::string cancelText;
	bool showCancel;
	RootWidget* host;
	std::function<void()> onConfirm;
	std::function<void()> onCancel;
	void closeDialog();
	virtual KitIcon icon() const { return IconNone; }
public:
	const char* styleType() const override { return "DialogBox"; }
	DialogBox(const std::string& t = "", const std::string& m = "");
	~DialogBox() override;
	void setButtons(const std::string& confirm, const std::string& cancel = "");
	void setOnConfirm(const std::function<void()>& fn) { onConfirm = fn; }
	void setOnCancel(const std::function<void()>& fn) { onCancel = fn; }
	void open(RootWidget* root);
	void close();
	bool isOpen() const { return host != NULL; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
	bool onIM(xevent_t* ev) override;
};

class AlertDialogBox: public DialogBox {
	KitAlertVariant variant;
public:
	const char* styleType() const override { return "AlertDialogBox"; }
	AlertDialogBox(const std::string& t = "", const std::string& m = "", KitAlertVariant v = AlertWarning);
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
};

class Sheet: public Widget {
	std::string title;
	std::string message;
	bool openFlag;
	RootWidget* host;
	std::function<void()> onClose;
	void closeSheet();
public:
	const char* styleType() const override { return "Sheet"; }
	Sheet(const std::string& t = "", const std::string& m = "");
	~Sheet() override;
	void setOnClose(const std::function<void()>& fn) { onClose = fn; }
	void open(RootWidget* root);
	void close();
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
	bool onIM(xevent_t* ev) override;
};

class MenuList: public Widget {
	std::vector<std::string> items;
	int hover;
	std::function<void(int)> onPick;
public:
	const char* styleType() const override { return "MenuList"; }
	MenuList();
	void addItem(const std::string& t) { items.push_back(t); update(); }
	void setItems(const std::vector<std::string>& its) { items = its; hover = -1; update(); }
	void setOnPick(const std::function<void(int)>& fn) { onPick = fn; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
};

class DropdownButton: public Widget {
	std::string label;
	std::vector<std::string> items;
	std::function<void(int)> onPick;
public:
	const char* styleType() const override { return "DropdownButton"; }
	DropdownButton(const std::string& text = "Actions");
	void addItem(const std::string& t) { items.push_back(t); }
	void setItems(const std::vector<std::string>& its) { items = its; }
	void setOnPick(const std::function<void(int)>& fn) { onPick = fn; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
};

class CommandPalette: public Widget {
	std::vector<std::string> commands;
	std::string query;
	int highlight;
	bool focusedFlag;
	std::function<void(int)> onRun;
public:
	const char* styleType() const override { return "CommandPalette"; }
	CommandPalette();
	void addCommand(const std::string& cmd) { commands.push_back(cmd); update(); }
	void setCommands(const std::vector<std::string>& cmds) { commands = cmds; query.clear(); highlight = 0; update(); }
	void setOnRun(const std::function<void(int)>& fn) { onRun = fn; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
	bool onIM(xevent_t* ev) override;
};

class Popover: public Widget {
protected:
	std::string title;
	std::string text;
public:
	const char* styleType() const override { return "Popover"; }
	Popover(const std::string& t = "", const std::string& b = "");
	void setTitle(const std::string& t) { title = t; update(); }
	void setText(const std::string& t) { text = t; update(); }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
};

class HoverCard: public Popover {
public:
	const char* styleType() const override { return "HoverCard"; }
	HoverCard(const std::string& t = "", const std::string& b = ""): Popover(t, b) {}
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
};

class Tooltip: public Widget {
	std::string text;
public:
	const char* styleType() const override { return "Tooltip"; }
	Tooltip(const std::string& t = "");
	void setText(const std::string& t) { text = t; update(); }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
};

class FocusTrap: public Container {
	int focusedIndex;
public:
	const char* styleType() const override { return "FocusTrap"; }
	FocusTrap();
protected:
	bool onEvent(xevent_t* ev) override;
};

class ThemeSwitcher: public Widget {
	std::string label;
	std::function<void(bool)> onChange;
public:
	const char* styleType() const override { return "ThemeSwitcher"; }
	ThemeSwitcher(const std::string& text = "Dark mode");
	void setOnChange(const std::function<void(bool)>& fn) { onChange = fn; }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
};

class Editor: public Widget {
	std::vector<std::string> lines;
	std::string language;
	int scrollY;
	std::vector<uint32_t> colors; /* cached per line first-token color */
public:
	const char* styleType() const override { return "Editor"; }
	Editor(const std::string& lang = "cpp");
	void setText(const std::string& code);
	void setLanguage(const std::string& lang) { language = lang; update(); }
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override;
	bool onMouse(xevent_t* ev) override;
};

}

#endif
