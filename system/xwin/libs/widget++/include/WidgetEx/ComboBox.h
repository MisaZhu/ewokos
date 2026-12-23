#ifndef WIDGETEX_COMBOBOX_HH
#define WIDGETEX_COMBOBOX_HH

#include <Widget/Widget.h>
#include <string>
#include <vector>

namespace Ewok {

class ComboBox;
class ComboPopup;
class ComboCatcher;

/* selection committed: index is the picked item, arg the setSelectFunc arg */
typedef void (*ComboSelectFuncT)(ComboBox* box, int32_t index, void* arg);

/* Drop-down selector: a closed button-style control (label + caret) that
   opens a scrolling list floating above the whole window. The list is an
   overlay on the root container, so it paints over every sibling and takes
   events first, without disturbing the container layout.

   Sizing: the control itself is sized like any widget (fix()/setArea());
   setItemHeight() sets the row height, setPopupWidth() the list width
   (0 = follow the control), setMaxPopupHeight() caps the list height.
   By default the list opens below the control and its bottom edge never
   passes the window workspace: it shrinks to the room below, or flips
   above the control when there is more room there. Long lists scroll
   (wheel, drag, scrollbar, arrow keys).

   Default option: setDefault() pre-selects an item (marked with a check
   in the list); until then the placeholder text is shown. */
class ComboBox: public Widget {
protected:
	std::vector<std::string> items;
	int32_t selected;        /* current value, -1 = nothing picked yet */
	int32_t defaultIndex;    /* pre-selected option, -1 = none */
	std::string placeholder;
	uint32_t itemHeight;     /* popup row height, 0 = theme default */
	uint32_t popupWidth;     /* 0 = follow the control width */
	uint32_t maxPopupHeight; /* 0 = default cap */
	bool opened;
	bool pressed;
	ComboPopup* popup;       /* overlay list, owned by this box */
	ComboCatcher* catcher;   /* overlay outside-click catcher, owned */
	ComboSelectFuncT selectFunc;
	void* selectFuncArg;

	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
	bool onMouse(xevent_t* ev);
	bool onIM(xevent_t* ev);
	void onUnfocus();
	void onMove();
	void onResize();

	void ensureOverlay();
	void commit(int32_t index);
public:
	friend ComboPopup;
	friend ComboCatcher;

	ComboBox(const std::string& placeholder = "");
	~ComboBox();

	void addItem(const std::string& item);
	void setItems(const std::vector<std::string>& its);
	void clearItems();
	uint32_t getItemCount() { return items.size(); }
	const std::string& getItem(int32_t index);
	int32_t findItem(const std::string& value);

	/* pick a value without opening the list; notify fires setSelectFunc */
	void setSelected(int32_t index, bool notify = false);
	void setSelected(const std::string& value, bool notify = false);
	int32_t getSelected() { return selected; }
	std::string getSelectedText();

	/* default option: pre-selected while nothing else was picked */
	void setDefault(int32_t index);
	void setDefault(const std::string& value);
	int32_t getDefault() { return defaultIndex; }

	void setPlaceholder(const std::string& text);
	void setItemHeight(uint32_t h);
	void setPopupWidth(uint32_t w);
	void setMaxPopupHeight(uint32_t h);
	void setSelectFunc(ComboSelectFuncT func, void* arg = NULL);

	void open();
	void close();
	bool isOpened() { return opened; }
};

}

#endif