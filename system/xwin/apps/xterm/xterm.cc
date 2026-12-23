#ifdef __cplusplus
extern "C" {
#endif

#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/errno.h>
#include <signal.h>
#include <setenv.h>

#ifdef __cplusplus
}
#endif

#include <gterminal/gterminal.h>
#include <tinyjson/tinyjson.h>
#include <clipboard/clipboard.h>
#include <ewoksys/vfs.h>
#include <ewoksys/keydef.h>
#include <ewoksys/ipc.h>
#include <ewoksys/charbuf.h>
#include <ewoksys/proc.h>
#include <ewoksys/syscall.h>
#include <ewoksys/basic_math.h>
#include <ewoksys/kernel_tic.h>
#include <ewoksys/timer.h>
#include <ewoksys/klog.h>
#include <ewoksys/tty.h>

#include <WidgetEx/ConsoleWidget.h>
#include <Widget/WidgetWin.h>
#include <Widget/WidgetX.h>
#include <Widget/Text.h>
#include <Widget/Label.h>
#include <WidgetEx/Menubar.h>
#include <WidgetEx/Menu.h>
#include <Widget/LabelButton.h>
#include <WidgetEx/FontDialog.h>
#include <WidgetEx/ColorDialog.h>

#include <x++/X.h>
#include <pthread.h>
#include <string>

using namespace Ewok;

static charbuf_t *_buffer;
static vdevice_t* _dev = NULL;
static pthread_mutex_t _buffer_lock;
static pthread_mutex_t _output_lock;
static std::string* _output_pending = NULL;
static int _shell_pid = -1;
static tty_state_t _tty;   /* shared terminal line discipline */

static inline void buffer_push_char(char c) {
	pthread_mutex_lock(&_buffer_lock);
	charbuf_push(_buffer, c, false);
	pthread_mutex_unlock(&_buffer_lock);
}

static inline int buffer_pop_char(char* c) {
	int ret;
	pthread_mutex_lock(&_buffer_lock);
	ret = charbuf_pop(_buffer, c);
	pthread_mutex_unlock(&_buffer_lock);
	return ret;
}

static inline bool buffer_is_empty(void) {
	bool empty;
	pthread_mutex_lock(&_buffer_lock);
	empty = charbuf_is_empty(_buffer);
	pthread_mutex_unlock(&_buffer_lock);
	return empty;
}

static inline void output_queue_push(const char* buf, int size) {
	if(buf == NULL || size <= 0)
		return;
	pthread_mutex_lock(&_output_lock);
	if(_output_pending != NULL)
		_output_pending->append(buf, size);
	pthread_mutex_unlock(&_output_lock);
}

static inline std::string output_queue_take(void) {
	std::string out;
	pthread_mutex_lock(&_output_lock);
	if(_output_pending != NULL)
		out.swap(*_output_pending);
	pthread_mutex_unlock(&_output_lock);
	return out;
}

/* Line-discipline emit callbacks: queue bytes for read(), and echo typed bytes
 * back through the normal output path (a separate lock, so no deadlock with the
 * term_lock held by input()). */
static void xterm_emit_read(void* arg, const char* buf, int size) {
	(void)arg;
	for(int i = 0; i < size; i++)
		buffer_push_char(buf[i]);
}

static void xterm_emit_echo(void* arg, const char* buf, int size) {
	(void)arg;
	output_queue_push(buf, size);
}

#define MENU_ITEM_COPY  1
#define MENU_ITEM_PASTE 2

#define LONG_PRESS_MS   500   /* hold time before the copy/paste menu pops */
#define LONG_PRESS_SLOP 10    /* max pixel movement to still count as a hold */

#define DOUBLE_CLICK_MS   350 /* max gap between the two taps of a double-click */
#define DOUBLE_CLICK_SLOP 24  /* max drift between the two tap positions */

#define PINCH_FONT_MIN  X::hidpiSize(6)     /* font size range of the two-finger pinch zoom */
#define PINCH_FONT_MAX  X::hidpiSize(128)
#define PINCH_DIST_MIN  X::hidpiSize(32)    /* shortest finger distance a pinch is measured from */

/* integer square root, for the finger distance of a pinch */
static uint32_t isqrt(uint32_t v) {
	uint32_t r = 0;
	uint32_t bit = 1u << 30;
	while(bit > v)
		bit >>= 2;
	while(bit != 0) {
		if(v >= r + bit) {
			v -= r + bit;
			r = (r >> 1) + bit;
		}
		else {
			r >>= 1;
		}
		bit >>= 2;
	}
	return r;
}

static void termMenuCallback(MenuItem* it, void* p);

class TermWidget : public ConsoleWidget {
	pthread_mutex_t term_lock;
	bool showXIM;
	Menu* ctxMenu;

	/* long-press tracking (touch): pops the copy/paste menu */
	bool longPressPending;
	bool longPressTriggered;
	bool pressInSel;        /* the press landed inside the old selection */
	bool dragSelActive;     /* the drag has replaced the old selection */
	bool selMode;           /* double-click armed: next drag is a selection */
	bool doublePress;       /* this press is the 2nd click: swallow its CLICK */
	uint64_t longPressTime;
	uint64_t lastClickTime;
	int32_t longPressX, longPressY;   /* screen coords of the press */
	int32_t lastClickX, lastClickY;   /* position of the previous tap */
	gpos_t anchorPos;                 /* widget-local coords of the press */
	int32_t dragScrollAccum;          /* unspent drag travel for history scrolling */

	/* two-finger pinch (touch): scales the font */
	bool pinching;
	uint32_t pinchIdA, pinchIdB;      /* the two contacts being measured */
	uint32_t pinchDist;               /* their distance when the pinch began */
	uint32_t pinchFontSize;           /* font size when the pinch began */
public:
	TermWidget() {
		pthread_mutex_init(&term_lock, NULL);
		showXIM = false;
		ctxMenu = NULL;
		longPressPending = false;
		longPressTriggered = false;
		pressInSel = false;
		dragSelActive = false;
		selMode = false;
		doublePress = false;
		lastClickTime = 0;
		lastClickX = 0;
		lastClickY = 0;
		dragScrollAccum = 0;
		pinching = false;
		pinchIdA = 0;
		pinchIdB = 0;
		pinchDist = 0;
		pinchFontSize = 0;
		terminal.output_callback = [](void* p, const char* buf, int size) {
			(void)p;
			for(int i = 0; i < size; i++) {
				buffer_push_char(buf[i]);
			}
			vfs_wakeup(_dev->mnt_info.node, VFS_EVT_RD);
		};
		terminal.output_callback_arg = NULL;
	}

	~TermWidget() {
		if(ctxMenu != NULL)
			delete ctxMenu;
		pthread_mutex_destroy(&term_lock);
	}

	void lock() {
		pthread_mutex_lock(&term_lock);
	}

	void unlock() {
		pthread_mutex_unlock(&term_lock);
	}

	/* Report the current textgrid geometry for TIOCGWINSZ. */
	void queryWinsize(unsigned short* rows, unsigned short* cols) {
		lock();
		*rows = (unsigned short)terminal.rows;
		*cols = (unsigned short)terminal.cols;
		unlock();
	}

	void charSpaceChange(bool incr) {
		lock();
		if(incr) {
			if(terminal.char_space < 8)
				terminal.char_space++;
		}
		else  {
			if(terminal.char_space > -5)
				terminal.char_space--;
		}
		gterminal_resize(&terminal, area.w-scrollW, area.h);
		unlock();
	}

	void textColorChange(uint32_t color) {
		lock();
		terminal.fg_color = color;
		unlock();
		update();
	}

	void bgColorChange(uint32_t color, uint8_t alpha) {
		lock();
		terminal.transparent  = alpha;
		terminal.bg_color = (color & 0x00ffffff) | (terminal.transparent << 24);
		unlock();
		update();
	}

	void setFont(const string& fontName) {
		lock();
		if(terminal.font != NULL)
			font_free(terminal.font);
		terminal.font = font_new(fontName.c_str(), true);
		gterminal_resize(&terminal, area.w-scrollW, area.h);
		unlock();
		update();
	}

	void pushStr(const char* s, uint32_t sz) {
		lock();
		push(s, sz);
		unlock();
		update();
	}

	bool flushOutput(void) {
		std::string out = output_queue_take();
		if(out.empty())
			return false;
		lock();
		push(out.c_str(), out.size());
		unlock();
		return true;
	}

	/* Copy the current selection into the global clipboard. */
	void copySelection() {
		lock();
		char* text = gterminal_select_copy(&terminal);
		unlock();
		if(text != NULL) {
			if(text[0] != 0)
				clipboard_set_text(text);
			free(text);
		}
	}

	/* Feed the clipboard content to the shell through the line discipline. */
	void pasteClipboard() {
		char* text = clipboard_get_text();
		if(text == NULL || text[0] == 0) {
			if(text != NULL)
				free(text);
			return;
		}
		lock();
		for(uint32_t i = 0; text[i] != 0; i++)
			input((int32_t)(unsigned char)text[i]);
		gterminal_scroll(&terminal, 0);
		unlock();
		free(text);
		flushOutput();
		update();
	}

	/* Popup the copy/paste menu at screen coordinates. */
	void showContextMenu(int32_t screenX, int32_t screenY) {
		if(ctxMenu != NULL) {
			delete ctxMenu;
			ctxMenu = NULL;
		}
		ctxMenu = new Menu();
		ctxMenu->setItemSize(X::hidpiSize(24));

		bool hasSel = false;
		lock();
		hasSel = gterminal_has_selection(&terminal);
		unlock();
		bool hasClip = false;
		char* clip = clipboard_get_text();
		if(clip != NULL) {
			hasClip = (clip[0] != 0);
			free(clip);
		}

		if(hasSel)
			ctxMenu->add(MENU_ITEM_COPY, "Copy", NULL, NULL, termMenuCallback, this);
		if(hasClip)
			ctxMenu->add(MENU_ITEM_PASTE, "Paste", NULL, NULL, termMenuCallback, this);

		uint32_t n = ctxMenu->getItemNum();
		if(n == 0) {
			delete ctxMenu;
			ctxMenu = NULL;
			return;
		}
		uint32_t h = n * ctxMenu->getItemSize();
		uint32_t w = X::hidpiSize(120);
		ctxMenu->popup(getWin(), screenX, screenY, w, h, "menu", XWIN_STYLE_NO_TITLE);
		ctxMenu->pop();
	}
protected:
	void input(int32_t c) {
		char ch = (char)c;
		tty_input(&_tty, &ch, 1, xterm_emit_read, NULL, xterm_emit_echo, NULL);
		vfs_wakeup(_dev->mnt_info.node, VFS_EVT_RD);
	}

	bool onMouse(xevent_t* ev) {
		/* right button: context menu, never selection */
		if(ev->value.mouse.button == MOUSE_BUTTON_RIGHT) {
			if(ev->state == MOUSE_STATE_DOWN) {
				longPressPending = false;
				showContextMenu(ev->value.mouse.x, ev->value.mouse.y);
				return true;
			}
			return true; /* swallow UP/CLICK of the right button */
		}

		if(ev->state == MOUSE_STATE_DOWN && ev->value.mouse.button == MOUSE_BUTTON_LEFT) {
			gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
			lock();
			pressInSel = gterminal_cell_selected_at(&terminal, p.x, p.y);
			unlock();
			anchorPos = p;
			dragSelActive = false;
			mouse_last_y = ev->value.mouse.y;
			dragScrollAccum = 0;
			longPressPending = true;
			longPressTriggered = false;
			longPressTime = kernel_tic_ms(0);
			longPressX = ev->value.mouse.x;
			longPressY = ev->value.mouse.y;
			/* second press of a double-click: this drag selects right away,
			 * no third press needed */
			uint64_t now = kernel_tic_ms(0);
			int32_t dcx = ev->value.mouse.x - lastClickX;
			int32_t dcy = ev->value.mouse.y - lastClickY;
			if((now - lastClickTime) <= DOUBLE_CLICK_MS &&
					dcx*dcx + dcy*dcy <= DOUBLE_CLICK_SLOP*DOUBLE_CLICK_SLOP) {
				selMode = true;
				doublePress = true;  /* swallow the release CLICK of this press */
				lastClickTime = 0;
			}
			update();
			return true;
		}

		if(ev->state == MOUSE_STATE_DRAG) {
			if(longPressPending) {
				int32_t dx = ev->value.mouse.x - longPressX;
				int32_t dy = ev->value.mouse.y - longPressY;
				if(dx*dx + dy*dy > LONG_PRESS_SLOP*LONG_PRESS_SLOP)
					longPressPending = false;
			}
			if(selMode) {
				/* double-click armed selection mode: this drag selects */
				lock();
				if(!dragSelActive) {
					/* first real movement: replace the old selection */
					gterminal_select_begin_at(&terminal, anchorPos.x, anchorPos.y);
					dragSelActive = true;
				}
				gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
				/* Dragging past the edges pages through the history while the
				 * selection keeps growing: above the top reveals newer rows,
				 * below the bottom reveals older rows (finger-drag semantics,
				 * same direction as the plain drag-scroll gesture). */
				if(p.y < 0)
					gterminal_scroll(&terminal, 1);
				else if(p.y >= (int32_t)area.h)
					gterminal_scroll(&terminal, -1);
				gterminal_select_extend_at(&terminal, p.x, p.y);
				unlock();
				update();
				return true;
			}
			/* plain drag anywhere: page through the history (finger down
			 * reveals older rows, finger up reveals newer). The travel is
			 * accumulated and only spent in row-height units: the touch
			 * panel reports a few px of reverse roll-off jitter as the
			 * finger lifts, and a per-event sign test turned that into a
			 * whole rows/4 bounce back the other way at the top/bottom
			 * clamp (the gesture direction was clamped invisible there,
			 * so the jitter step was the only visible one). */
			lock();
			bool needUpdate = false;
			dragScrollAccum += ev->value.mouse.y - mouse_last_y;
			mouse_last_y = ev->value.mouse.y;
			int32_t trig = (int32_t)terminal.char_h;
			if(trig < 1)
				trig = 1;
			while(dragScrollAccum >= trig) {
				if(gterminal_scroll(&terminal, -1))
					needUpdate = true;
				dragScrollAccum -= trig;
			}
			while(dragScrollAccum <= -trig) {
				if(gterminal_scroll(&terminal, 1))
					needUpdate = true;
				dragScrollAccum += trig;
			}
			unlock();
			if(needUpdate)
				update();
			return true;
		}

		if(ev->state == MOUSE_STATE_UP) {
			longPressPending = false;
			lock();
			gterminal_select_end(&terminal);
			unlock();
			if(dragSelActive)
				selMode = false;   /* the selection drag consumed the armed mode */
			update();
			return true;
		}

		if(ev->state == MOUSE_STATE_CLICK) {
			if(longPressTriggered) {
				/* release of the long-press finger: keep the selection for
				 * Copy, don't toggle the soft keyboard */
				longPressTriggered = false;
				return true;
			}
			if(doublePress) {
				/* release of the second click of a double-click: selection
				 * mode was already armed at its press, no keyboard toggle */
				doublePress = false;
				return true;
			}
			/* plain tap: clear the selection, toggle the soft keyboard */
			lastClickTime = kernel_tic_ms(0);
			lastClickX = ev->value.mouse.x;
			lastClickY = ev->value.mouse.y;
			selMode = false;
			lock();
			gterminal_select_clear(&terminal);
			unlock();
			update();
			showXIM = !showXIM;
			getWin()->callXIM(showXIM);
			return true;
		}

		if(ev->state == MOUSE_STATE_MOVE) {
			bool handled = false;
			bool needUpdate = false;
			lock();
			if(ev->value.mouse.button == MOUSE_BUTTON_SCROLL_UP) {
				needUpdate = gterminal_scroll(&terminal, 1);
				handled = true;
			}
			else if(ev->value.mouse.button == MOUSE_BUTTON_SCROLL_DOWN) {
				needUpdate = gterminal_scroll(&terminal, -1);
				handled = true;
			}
			unlock();
			if(needUpdate)
				update();
			if(handled)
				return true;
		}
		return false;
	}

	bool onTouch(xevent_t* ev) {
		(void)ev;
		/* the two lowest contacts that are down drive the pinch; a single
		   finger is already served by the mouse events it comes with */
		RootWidget* root = getRoot();
		const touch_evt_t* a = NULL;
		const touch_evt_t* b = NULL;
		for(uint32_t i = 0; i < X_TOUCH_MAX && b == NULL; i++) {
			const touch_evt_t* t = root->getTouch(i);
			if(t == NULL)
				continue;
			if(a == NULL)
				a = t;
			else
				b = t;
		}
		if(b == NULL) {
			pinching = false;
			return true;
		}

		int32_t dx = a->x - b->x;
		int32_t dy = a->y - b->y;
		uint32_t dist = isqrt((uint32_t)(dx*dx + dy*dy));
		if(dist < PINCH_DIST_MIN)
			dist = PINCH_DIST_MIN;

		if(!pinching || a->id != pinchIdA || b->id != pinchIdB) {
			/* a new pair of fingers: the zoom is measured from here */
			pinching = true;
			pinchIdA = a->id;
			pinchIdB = b->id;
			pinchDist = dist;
			lock();
			pinchFontSize = terminal.font_size;
			unlock();
			longPressPending = false;
			return true;
		}

		/* the font follows the finger distance (in 1/16 sizes). A step is only
		   taken once the fingers are 3/4 of the way to it, so a distance that
		   sits on a boundary does not flip the size back and forth. */
		uint32_t target = pinchFontSize * 16 * dist / pinchDist;
		bool changed = false;
		lock();
		uint32_t cur = terminal.font_size * 16;
		uint32_t diff = target > cur ? target - cur : cur - target;
		if(diff >= 12) {
			uint32_t size = (target + 8) / 16;
			if(size < PINCH_FONT_MIN)
				size = PINCH_FONT_MIN;
			else if(size > PINCH_FONT_MAX)
				size = PINCH_FONT_MAX;
			if(size != terminal.font_size) {
				terminal.font_size = size;
				gterminal_resize(&terminal, area.w-scrollW, area.h);
				changed = true;
			}
		}
		unlock();
		if(changed)
			update();
		return true;
	}

	bool onIM(xevent_t* ev) {
		if(ev->state == XIM_STATE_PRESS) {
			int c = ev->value.im.value;
			char han[4];
            if(x_ime_utf8(c,han)) {
                lock();
                tty_input(&_tty,han,3,xterm_emit_read,NULL,xterm_emit_echo,NULL);
                vfs_wakeup(_dev->mnt_info.node,VFS_EVT_RD);
                gterminal_scroll(&terminal,0);
                unlock();
                flushOutput();
                update();
            }
            else if(c > 0 && c < 128) {
				bool needUpdate = true;
				lock();
				/* Arrow keys are not terminal-view shortcuts any more: they are
				 * handed to the shell as-is (up/down recall history, left/right
				 * move the in-line cursor). Scrolling stays on the mouse, font
				 * settings stay on the menubar. */
				if(c != KEY_LSHIFT && c != KEY_RSHIFT && c != KEY_CTRL) {
					input(c);
					gterminal_scroll(&terminal, 0);
				}
				else {
					needUpdate = false;
				}
				unlock();
				if(flushOutput())
					needUpdate = true;
				if(needUpdate)
					update();
			}
			return true;	
		}
		return false;	
	}

	void onResize() {
		lock();
		ConsoleWidget::onResize();
		unlock();
	}

	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
		lock();
		ConsoleWidget::onRepaint(g, theme, r);
		unlock();
	}

	void onTimer(uint32_t timerFPS, uint32_t timerSteps) {
		/* touch long-press: pop the copy/paste menu */
		if(longPressPending && !longPressTriggered &&
				(kernel_tic_ms(0) - longPressTime) >= LONG_PRESS_MS) {
			longPressTriggered = true;
			longPressPending = false;
			selMode = false;     /* long-press gesture disarms selection mode */
			doublePress = false; /* its release CLICK is swallowed here */
			if(!pressInSel) {
				lock();
				gterminal_select_clear(&terminal);
				unlock();
			}
			showContextMenu(longPressX, longPressY);
		}

		bool needUpdate = flushOutput();
		uint32_t period = timerFPS > 1 ? (timerFPS/2) : 1;
		if((timerSteps % period) == 0) {
			lock();
			gterminal_flash(&terminal);
			unlock();
			needUpdate = true;
		}
		if(needUpdate)
			update();
	}
};

static void termMenuCallback(MenuItem* it, void* p) {
	TermWidget* self = (TermWidget*)p;
	switch(it->id) {
	case MENU_ITEM_COPY:
		self->copySelection();
		break;
	case MENU_ITEM_PASTE:
		self->pasteClipboard();
		break;
	}
}


class TermWin: public WidgetWin{
	FontDialog fontDialog;
	ColorDialog colorDialog;
	ColorDialog bgColorDialog;

protected:
	void onDialoged(XWin* from, int res, void* arg) {
		if(res == Dialog::RES_OK) {
			if(from == &fontDialog) {
				string fontName = fontDialog.getResult();
				consoleWidget->setFont(fontName);
			}
			else if(from == &colorDialog) {
				uint32_t color = colorDialog.getColor();
				consoleWidget->textColorChange(color);
			}
			else if(from == &bgColorDialog) {
				uint32_t color = bgColorDialog.getColor();
				uint8_t alpha = bgColorDialog.getTransparent();
				consoleWidget->bgColorChange(color, alpha);
				if(!strcmp(getTheme()->basic.name, "misawm"))
					getRoot()->update();
				if(alpha != 0xFF)
					setAlpha(true);
				else
					setAlpha(false);
			}
		}
	}
public:
	TermWidget* consoleWidget;

	void font() {
		fontDialog.popup(this, 300, 300, "fonts", XWIN_STYLE_NORMAL);
	}

	void color() {
		colorDialog.popup(this, 256, 200, "color", XWIN_STYLE_NO_RESIZE);
		colorDialog.setColor(consoleWidget->getTerminal()->fg_color);
	}

	void bgColor() {
		bgColorDialog.popup(this, 256, 200, "bgColor", XWIN_STYLE_NO_RESIZE);
		bgColorDialog.setColor(consoleWidget->getTerminal()->bg_color);
	}
};

static TermWidget* _consoleWidget = NULL;

static void onFontFunc(MenuItem* it, void* p) {
	TermWin* win = (TermWin*)p;
	win->font();
}

static void onTextColor(MenuItem* it, void* p) {
	TermWin* win = (TermWin*)p;
	win->color();
}

static void onBGColor(MenuItem* it, void* p) {
	TermWin* win = (TermWin*)p;
	win->bgColor();
}

static Menubar* _menubar = NULL;
class TerminalBar : public Menubar {
	void drawBG(graph_t* g, XTheme* theme, const grect_t& r) override {
		graph_set(g, r.x, r.y, r.w, r.h, theme->basic.bgColor);
		graph_set(g, r.x, r.y+r.h-1, r.w, 1, 0xff434853);
	}
};

// Inset the actual console so mouse selection, damage bands and tty size
// use the same geometry as the text grid.
class TerminalRoot : public RootWidget {
	void onResize() override {
		int bar = _menubar->isVisible() ? X::hidpiSize(23) : 0;
		int pad = X::hidpiSize(8);
		if(area.w <= 2*pad || area.h <= bar+2*pad)
			pad = 0;
		_menubar->setArea(0, 0, area.w, bar);
		_consoleWidget->setArea(pad, bar+pad, area.w-2*pad,
				area.h > bar ? area.h-bar-2*pad : 1);
	}

	void onRepaint(graph_t* g, XTheme*, const grect_t& r) override {
		graph_set(g, r.x, r.y, r.w, r.h, _consoleWidget->getTerminal()->bg_color);
	}
};

static void styleMenu(XTheme* theme) {
	theme->setFont("Roboto-Medium", X::hidpiSize(10));
	theme->basic.bgColor = 0xff252936;
	theme->basic.fgColor = 0xffe9ecf5;
	theme->basic.selectBGColor = 0xff414a5d;
}

static bool readConfig(const char* fname, bool desktop) {
	json_var_t *conf_var = json_parse_file(fname);	

	uint32_t font_size = json_get_int_def(conf_var, "font_size", 12);
	int32_t char_space = json_get_int_def(conf_var, "char_space", -1);
	int32_t line_space = json_get_int_def(conf_var, "line_space", 0);

	x_theme_t theme;
	if(x_get_theme(&theme) == 0 && theme.hidpi != 0) {
		font_size = X::hidpiSize(font_size);
		char_space = X::hidpiSize(char_space);
		line_space = X::hidpiSize(line_space);
	}

	uint32_t fg_color = json_get_int_def(conf_var, "fg_color", 0xffdddddd);
	uint32_t bg_color = json_get_int_def(conf_var, "bg_color", 0xff000000);
	uint32_t transparent = json_get_int_def(conf_var, "transparent", 255);
	// Only restyle the stock background pair from res/config.json.
	if(desktop && bg_color == 0xdd000000 && transparent == 188) {
		bg_color = 0xff141822;
		transparent = 226;
		gterminal_set_ansi_fg(4, 0xff77abef);
		gterminal_set_ansi_fg(12, 0xff8fc5ff);
	}
	const char* font_name = json_get_str(conf_var, "font");
    if(desktop && font_name && !strcmp(font_name,"system")) font_name="system-cn";

	_consoleWidget->config(font_name, font_size, char_space, line_space, fg_color, bg_color, transparent);
	bool show_menubar = (bool)json_get_int_def(conf_var, "menubar", 1);
	if(!show_menubar)
		_menubar->hide();

	uint32_t max_rows = json_get_int_def(conf_var, "max_rows", 1024);
	_consoleWidget->setMaxRows(max_rows);
	
	if(conf_var != NULL)
		json_var_unref(conf_var);
	return true;
}

enum { WIN_FAILED = -1, WIN_STARTING, WIN_READY, WIN_CLOSED };
static int _win_state = WIN_STARTING;
static pthread_t _win_thread;
static pthread_mutex_t _widget_lock;

static int window_state() {
	return __atomic_load_n(&_win_state, __ATOMIC_ACQUIRE);
}

static void terminate_shell_session(void) {
	if(_shell_pid <= 0 || getppid() != _shell_pid)
		return;

	uint32_t live_uuid = proc_get_uuid(_shell_pid);
	if(live_uuid == 0)
		return;
	kill(_shell_pid, SIGKILL);
	for(int i = 0; i < 100; i++) {
		if(proc_get_uuid(_shell_pid) == 0)
			break;
		usleep(10000);
	}
}

static void* thread_loop(void* p) {
	X x;
	grect_t desk;
	TermWin win;
	bool desktop = !strcmp(win.getTheme()->basic.name, "misawm");
	RootWidget* root = desktop ? new TerminalRoot() : new RootWidget();
	win.setRoot(root);
	root->setType(desktop ? Container::FIXED : Container::VERTICAL);
	/* damage-rect repaint: idle blinks and typing only redraw the affected
	 * rows, sustained output scrolls the canvas instead of re-rendering
	 * every glyph each frame */
	root->setPartialRepaint(true);

	Menu* menu = new Menu();
	if(desktop) {
		styleMenu(win.getTheme());
		styleMenu(menu->getTheme());
	}
	menu->add(0, desktop ? "Text" : "txtcolor", NULL, NULL, onTextColor, &win);
	menu->add(1, desktop ? "Background" : "bgcolor", NULL, NULL, onBGColor, &win);

	Menubar* menubar = desktop ? new TerminalBar() : new Menubar();
	menubar->setItemSize(X::hidpiSize(desktop ? 50 : 42));
	menubar->add(2, desktop ? "Font" : "font", NULL, NULL, onFontFunc, &win);
	menubar->add(7, desktop ? "Colors" : "color", NULL, menu, NULL, NULL);
	menubar->fix(0, X::hidpiSize(20));
	root->add(menubar);
	_menubar = menubar;

	TermWidget *consoleWidget = new TermWidget();
	root->add(consoleWidget);
	win.consoleWidget = consoleWidget;
	root->focus(consoleWidget);
	_consoleWidget = consoleWidget;
	readConfig(X::getResFullName("config.json").c_str(), desktop);

	int left = -1, top = -1, width = 0, height = 0;
	if(desktop && x.getDesktopSpace(desk, 0) && desk.w > 0 && desk.h > 0) {
		width = desk.w * 9 / 10;
		height = desk.h * 4 / 5;
		if(width > 1152) width = 1152;
		if(height > 740) height = 740;
		left = desk.x + (desk.w-width)/2;
		top = desk.y + (desk.h-height)/2;
	}
	if(!win.open(&x, -1, left, top, width, height, desktop ? "Terminal" : "xconsole", 0)) {
		slog("xterm: window open failed\n");
		__atomic_store_n(&_win_state, WIN_FAILED, __ATOMIC_RELEASE);
		return NULL;
	}
	win.setAlpha(true);
	win.setTimer(30);
	__atomic_store_n(&_win_state, WIN_READY, __ATOMIC_RELEASE);
	widgetXRun(&x, &win);
	pthread_mutex_lock(&_widget_lock);
	__atomic_store_n(&_win_state, WIN_CLOSED, __ATOMIC_RELEASE);
	pthread_mutex_unlock(&_widget_lock);
	vfs_wakeup(_dev->mnt_info.node, VFS_EVT_RD | VFS_EVT_CLOSE);
	terminate_shell_session();
	return NULL;
}

static int console_write(vdevice_t* dev, int fd,
		int from_pid,
		fsinfo_t* info,
		const void* buf,
		int size,
		off_t offset,
		void* p) {
	(void)dev;
	(void)fd;
	(void)from_pid;
	(void)info;
	(void)offset;

	if(size <= 0 || window_state() != WIN_READY)
		return 0;

	if((_tty.tio.c_oflag & OPOST) == 0) {
		output_queue_push((const char*)buf, size);
	}
	else {
		/* OPOST may expand NL->CRLF, so give tty_output room to grow. */
		char* tmp = (char*)malloc((size_t)size * 2);
		if(tmp != NULL) {
			int m = tty_output(&_tty, (const char*)buf, size, tmp, size * 2);
			output_queue_push(tmp, m);
			free(tmp);
		}
		else {
			output_queue_push((const char*)buf, size);
		}
	}
	return size;
}

static int console_read(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
		void* buf, int size, off_t offset, void* p) {
	(void)dev;
	(void)fd;
	(void)offset;
	(void)p;
	(void)size;

	tty_set_foreground(&_tty, from_pid);

	if(window_state() != WIN_READY) {
		return 0; //closed
	}

	if(size <= 0) {
		return VFS_ERR_RETRY;
	}

	int i;
	for(i = 0; i < size; i++) {
		char c;
		int res = buffer_pop_char(&c);
		if(res != 0)
			break;
		((char*)buf)[i] = c;
	}

	return (i == 0) ? VFS_ERR_RETRY : i;
}

static uint32_t console_check_poll_events(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info, void* p) {
	(void)dev;
	(void)fd;
	(void)from_pid;
	(void)info;
	(void)p;

	if(window_state() != WIN_READY) {
		return VFS_EVT_CLOSE;
	}
	if(!buffer_is_empty()) {
		return VFS_EVT_RD;
	}
	return 0;
}

static int console_loop(vdevice_t* dev, void* p) {
	int state = window_state();
	if(state == WIN_FAILED || state == WIN_CLOSED) {
		pthread_join(_win_thread, NULL);
		device_stop(dev);
		return 0;
	}
	usleep(20000);
	return 0;
}

static int console_dcntl(vdevice_t* dev, int from_pid, int cmd, proto_t* in, proto_t* ret, void* p) {
	(void)dev;
	(void)from_pid;
	(void)p;
	/* Report the live textgrid geometry so TIOCGWINSZ answers without a probe. */
	pthread_mutex_lock(&_widget_lock);
	if(window_state() == WIN_READY) {
		unsigned short r = 0, c = 0;
		_consoleWidget->queryWinsize(&r, &c);
		tty_set_winsize(&_tty, r, c);
	}
	pthread_mutex_unlock(&_widget_lock);
	return tty_dev_cntl(&_tty, cmd, in, ret);
}

/* device_run resolves the path again. Never cover a different node. */
static int console_mount(vdevice_t* dev, fsinfo_t* node, void* p) {
	return node->node && dev->mnt_info.node == *(ewokos_addr_t*)p ? 0 : -1;
}

static int console_mounted(vdevice_t* dev, ewokos_addr_t, void*) {
	if(dev->terminated)
		return -1;
	if(pthread_create(&_win_thread, NULL, thread_loop, NULL) != 0) {
		slog("xterm: window thread creation failed\n");
		return -1;
	}
	return 0;
}

/* The mount becomes visible before mounted() starts the window thread.
 * A CHAR open must not succeed until the widget can accept shell I/O. */
static int console_open(vdevice_t* dev, int, int, fsinfo_t*, int, void*) {
	if(!dev->terminated && window_state() == WIN_READY)
		return 0;
	errno = EAGAIN;
	return -1;
}

static int serve_console(vdevice_t* dev, const char* mnt_point) {
	/* Exclusive creation gives us an ID we can roll back on mount failure.
	 * VFS owns the covered placeholder after a successful mount. */
	fsinfo_t placeholder = {};
	if(vfs_create(mnt_point, &placeholder, FS_TYPE_CHAR, 0600, true, false) != 0 ||
			!placeholder.node) {
		slog("xterm: cannot reserve %s\n", mnt_point);
		return -1;
	}
	dev->extra_data = &placeholder.node;
	dev->mount = console_mount;
	if(device_run(dev, mnt_point, FS_TYPE_CHAR, 0600, false) != 0) {
		slog("xterm: cannot mount %s\n", mnt_point);
		fsinfo_t current = {};
		if(vfs_get_by_name(mnt_point, &current) == 0 && current.node == placeholder.node &&
				vfs_del_node(placeholder.node) != 0)
			slog("xterm: cannot release %s\n", mnt_point);
		return -1;
	}
	return 0;
}

/* Before device_run installs its handler, keep STOP from interrupting
 * exclusive creation and stranding the placeholder. */
static void stop_console(int, void* p) {
	device_stop((vdevice_t*)p);
}

static int run(const char* mnt_point) {
	sys_signal_init();
	_buffer = charbuf_new(4096);
	if(!_buffer) {
		slog("xterm: console buffer allocation failed\n");
		return -1;
	}
	pthread_mutex_init(&_buffer_lock, NULL);
	pthread_mutex_init(&_output_lock, NULL);
	pthread_mutex_init(&_widget_lock, NULL);
	_output_pending = new std::string();
	tty_init(&_tty);

	static vdevice_t dev;
	strcpy(dev.desc, "xconsole");
	dev.mounted = console_mounted;
	dev.open = console_open;
	dev.write = console_write;
	dev.read = console_read;
	dev.loop_step = console_loop;
	dev.check_poll_events = console_check_poll_events;
	dev.dev_cntl = console_dcntl;
	_dev = &dev;
	sys_signal(SYS_SIG_STOP, stop_console, &dev);
	if(serve_console(&dev, mnt_point) != 0)
		return -1;
	/* device_run returns zero even when its mounted callback failed. */
	int state = window_state();
	syscall1(SYS_EXIT, (ewokos_addr_t)(state == WIN_STARTING || state == WIN_FAILED));
	__builtin_unreachable();
}

/* Positive means the child is still mounting or opening its window. */
static int set_stdio(const char* dev, int pid, uint32_t uuid) {
	fsinfo_t target = {}, opened = {};
	if(vfs_get_by_name(dev, &target) != 0 || target.mount_pid != pid)
		return 1;
	int fd = open(dev, O_RDWR);
	if(fd < 0)
		return 1;
	if(vfs_get_by_fd(fd, &opened) != 0 || opened.node != target.node ||
			opened.mount_pid != pid || proc_get_uuid(pid) != uuid) {
		close(fd);
		return -1;
	}

	const int fds[] = {0, 1, VFS_BACKUP_FD0, VFS_BACKUP_FD1};
	bool keep = false;
	for(int to : fds) {
		if(fd == to)
			keep = true;
		else if(dup2(fd, to) < 0) {
			close(fd);
			return -1;
		}
	}
	if(!keep)
		close(fd);
	return setenv("CONSOLE_ID", dev, 1) == 0 ? 0 : -1;
}

int main(int argc, char* argv[]) {
	char dev[128];
	snprintf(dev, sizeof(dev), "/dev/xconsole%d-%u", getpid(), proc_get_uuid(getpid()));
	int pid = fork();
	if(pid < 0) {
		slog("xterm: fork failed\n");
		return 1;
	}
	if(pid == 0) {
		_shell_pid = getppid();
		return run(dev) != 0;
	}

	uint32_t uuid = proc_get_uuid(pid);
	uint64_t start = kernel_tic_ms(0);
	while(uuid && proc_get_uuid(pid) == uuid && kernel_tic_ms(0) - start < 10000) {
		int rc = set_stdio(dev, pid, uuid);
		if(rc < 0)
			break;
		if(rc == 0) {
			proc_exec("/bin/shell");
			/* Any return means exec failed. Parent exit sends SYS_SIG_STOP
			 * to its forked child, including a still-starting console. */
			slog("xterm: shell exec failed\n");
			return 1;
		}
		usleep(10000);
	}
	slog("xterm: console startup failed %s\n", dev);
	return 1;
}
