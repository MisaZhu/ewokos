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
#include <ewoksys/session.h>
#include <ewoksys/keydef.h>
#include <ewoksys/ipc.h>
#include <ewoksys/charbuf.h>
#include <ewoksys/proc.h>
#include <ewoksys/syscall.h>
#include <ewoksys/basic_math.h>
#include <ewoksys/kernel_tic.h>
#include <ewoksys/timer.h>
#include <ewoksys/wait.h>
#include <ewoksys/tty.h>

#include <WidgetEx/ConsoleWidget.h>
#include <Widget/WidgetWin.h>
#include <Widget/WidgetX.h>
#include <Widget/Text.h>
#include <Widget/Label.h>
#include <WidgetEx/Menu.h>
#include <Widget/LabelButton.h>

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
			if(c > 0 && c < 128) {
				bool needUpdate = true;
				lock();
				/* Arrow keys are not terminal-view shortcuts any more: they are
				 * handed to the shell as-is (up/down recall history, left/right
				 * move the in-line cursor). Scrolling stays on the mouse, font
				 * and color settings live in the setup app's Terminal pane. */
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
public:
	TermWidget* consoleWidget;
};

static TermWidget* _consoleWidget = NULL;

/* the session account's home: USER first (/home/$USER, or the account's
   recorded home), then HOME, then root — same resolution as the setup app's
   store, so a root shell's HOME never redirects the user's overlay */
static const char* userHome(void) {
	static char home[FS_FULL_NAME_MAX];
	const char* user = getenv("USER");
	if(user != NULL && user[0] != 0) {
		session_info_t info;
		if(session_get_by_name(user, &info) == 0 && info.home[0] != 0) {
			memset(home, 0, sizeof(home));
			strncpy(home, info.home, FS_FULL_NAME_MAX-1);
		}
		else
			snprintf(home, FS_FULL_NAME_MAX, "/home/%s", user);
		return home;
	}
	const char* h = getenv("HOME");
	if(h != NULL && h[0] != 0) {
		memset(home, 0, sizeof(home));
		strncpy(home, h, FS_FULL_NAME_MAX-1);
	}
	else
		snprintf(home, FS_FULL_NAME_MAX, "/home/root");
	return home;
}

/* the user's .setup overlay wins per key; the app res config fills the rest */
static int confInt(json_var_t* user, json_var_t* res, const char* key, int def) {
	if(user != NULL) {
		json_var_t* v = json_var_find_var(user, key);
		if(v != NULL)
			return json_var_get_int(v);
	}
	return json_get_int_def(res, key, def);
}

static const char* confStr(json_var_t* user, json_var_t* res,
		const char* key, const char* def) {
	if(user != NULL) {
		json_var_t* v = json_var_find_var(user, key);
		if(v != NULL) {
			const char* s = json_var_get_str(v);
			if(s != NULL && s[0] != 0)
				return s;
		}
	}
	return json_get_str_def(res, key, def);
}

static bool readConfig(const char* fname) {
	json_var_t *conf_var = json_parse_file(fname);
	char path[FS_FULL_NAME_MAX];
	snprintf(path, FS_FULL_NAME_MAX, "%s/.setup/xterm/config.json", userHome());
	json_var_t *user_var = json_parse_file(path);

	uint32_t font_size = confInt(user_var, conf_var, "font_size", 12);
	int32_t char_space = confInt(user_var, conf_var, "char_space", -1);
	int32_t line_space = confInt(user_var, conf_var, "line_space", 0);

	x_theme_t theme;
	if(x_get_theme(&theme) == 0 && theme.hidpi != 0) {
		font_size = X::hidpiSize(font_size);
		char_space = X::hidpiSize(char_space);
		line_space = X::hidpiSize(line_space);
	}

	uint32_t fg_color = confInt(user_var, conf_var, "fg_color", 0xffdddddd);
	uint32_t bg_color = confInt(user_var, conf_var, "bg_color", 0xff000000);
	uint32_t transparent = confInt(user_var, conf_var, "transparent", 255);
	const char* font_name = confStr(user_var, conf_var, "font", "system");

	_consoleWidget->config(font_name, font_size, char_space, line_space, fg_color, bg_color, transparent);

	uint32_t max_rows = confInt(user_var, conf_var, "max_rows", 1024);
	_consoleWidget->setMaxRows(max_rows);

	if(user_var != NULL)
		json_var_unref(user_var);
	if(conf_var != NULL)
		json_var_unref(conf_var);
	return true;
}

static bool _win_opened = false;
static bool _win_failed = false;

static void terminate_shell_session(void) {
	if(_shell_pid <= 0)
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
	RootWidget* root = new RootWidget();
	win.setRoot(root);
	root->setType(Container::VERTICAL);
	/* damage-rect repaint: idle blinks and typing only redraw the affected
	 * rows, sustained output scrolls the canvas instead of re-rendering
	 * every glyph each frame */
	root->setPartialRepaint(true);

	TermWidget *consoleWidget = new TermWidget();
	root->add(consoleWidget);
	win.consoleWidget = consoleWidget;
	root->focus(consoleWidget);
	_consoleWidget = consoleWidget;
	readConfig(X::getResFullName("config.json").c_str());

	x.getDesktopSpace(desk, 0);
	if(!win.open(&x, -1, -1, -1, 0, 0, "xconsole", 0)) {
		_win_failed = true;
		_win_opened = true;
		return NULL;
	}
	_win_opened = true;

	win.setAlpha(true);
	win.setTimer(30);

	widgetXRun(&x, &win);
	_consoleWidget = NULL;
	vfs_wakeup(_dev->mnt_info.node, VFS_EVT_RD | VFS_EVT_CLOSE);
	terminate_shell_session();
	device_stop(_dev);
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

	if(size <= 0 || _consoleWidget == NULL)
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

	if(_consoleWidget == NULL) {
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

	if(_consoleWidget == NULL) {
		return VFS_EVT_CLOSE;
	}
	if(!buffer_is_empty()) {
		return VFS_EVT_RD;
	}
	return 0;
}

static int console_loop(vdevice_t* dev, void* p) {
	(void)dev;
	(void)p;
	usleep(20000);
	return 0;
}

static int console_dcntl(vdevice_t* dev, int from_pid, int cmd, proto_t* in, proto_t* ret, void* p) {
	(void)dev;
	(void)from_pid;
	(void)p;
	/* Report the live textgrid geometry so TIOCGWINSZ answers without a probe. */
	if(_consoleWidget != NULL) {
		unsigned short r = 0, c = 0;
		_consoleWidget->queryWinsize(&r, &c);
		tty_set_winsize(&_tty, r, c);
	}
	return tty_dev_cntl(&_tty, cmd, in, ret);
}

static void do_signal(int sig, void* p) {
	_dev->terminated = true;
}

#ifdef __cplusplus
extern "C" { 
	int kill(int, int);
}
#endif

int run(const char* mnt_point) {
	sys_signal_init();
	sys_signal(SYS_SIG_STOP, do_signal, NULL);
	_buffer = charbuf_new(4096);
	pthread_mutex_init(&_buffer_lock, NULL);
	pthread_mutex_init(&_output_lock, NULL);
	_output_pending = new std::string();
	tty_init(&_tty);

	vdevice_t dev;
	memset(&dev, 0, sizeof(vdevice_t));
	strcpy(dev.desc, "xconsole");
	dev.write = console_write;
	dev.read = console_read;
	dev.loop_step = console_loop;
	dev.check_poll_events = console_check_poll_events;
	dev.dev_cntl = console_dcntl;
	_dev = &dev;

	pthread_t tid;
	pthread_create(&tid, NULL, thread_loop, NULL);

	while(!_win_opened)
		usleep(100000);

	/* Without a window there is nothing to attach a shell to; bail out instead
	 * of publishing a console device that can never show anything. */
	if(_win_failed)
		return -1;

	device_run(&dev, mnt_point, FS_TYPE_CHAR, 0600, false);
	syscall1(SYS_EXIT, (ewokos_addr_t)0);
	__builtin_unreachable();
}

static int set_stdio(const char* dev) {
	int fd = open(dev, O_RDWR);
	if(fd > 0) {
		dup2(fd, 0);
		dup2(fd, 1);
		dup2(fd, VFS_BACKUP_FD0);
		dup2(fd, VFS_BACKUP_FD1);
		close(fd);
		setenv("CONSOLE_ID", dev);
		return 0;
	}
	return -1;
}

int main(int argc, char* argv[]) {
	char dev[128];
	snprintf(dev, 127, "/dev/xconsole%d", getpid());

	int pid = fork();
	if(pid == 0) {
		_shell_pid = getppid();
		if(run(dev) != 0) {
			exit(-1);
		}
	}

	/* Wait for the child to publish the console device, but give up as soon as
	 * the child is gone, otherwise a failed window open hangs us forever. */
	uint32_t child_uuid = proc_get_uuid(pid);
	while(set_stdio(dev) != 0) {
		if(child_uuid == 0 || proc_get_uuid(pid) != child_uuid)
			exit(-1);
		usleep(10000);
	}
	/* An optional script path replaces the interactive shell, so a desktop
	 * profile can run a command inside a real xterm window. */
	if(argc > 1 && argv[1][0] != 0) {
		char cmd[FS_FULL_NAME_MAX];
		snprintf(cmd, sizeof(cmd), "/bin/shell %s", argv[1]);
		proc_exec(cmd);
	}
	proc_exec("/bin/shell");
	ewok_waitpid(pid);
	return 0;
}
