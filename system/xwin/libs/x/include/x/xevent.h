#ifndef XEVENT_H
#define XEVENT_H

#include <ewoksys/ewokdef.h>
#include <mouse/mouse.h>

#ifdef __cplusplus
extern "C" {
#endif

/* XIM commits a BMP Han scalar in value with key_code zero. Encode it
 * for clients whose editing buffers use UTF-8. */
static inline int x_ime_utf8(int32_t v, char out[4]) {
    if(v < 0x4e00 || v > 0x9fff) return 0;
    out[0] = (char)(0xe0 | (v >> 12));
    out[1] = (char)(0x80 | ((v >> 6) & 63));
    out[2] = (char)(0x80 | (v & 63));
    out[3] = 0;
    return 3;
}

#define X_EVT_BLOCK_EVT			128

enum {
	XEVT_NONE = 0,
	XEVT_MOUSE,
	XEVT_IM, //input method
	XEVT_WIN,
	XEVT_TOUCH, //touch
	XEVT_MOUSE_TPAD, //touchpad mouse
	XEVT_IM_VKEYB, //vkeyb
	XEVT_TOUCH_MT //multi-touch contact frame (value.touch)
};

enum {
	XEVT_WIN_NONE = 0,
	XEVT_WIN_CLOSE,
	XEVT_WIN_MOVE,
	XEVT_WIN_MOVE_TO,
	XEVT_WIN_MAX,
	XEVT_WIN_RESIZE,
	XEVT_WIN_FOCUS,
	XEVT_WIN_UNFOCUS,
	XEVT_WIN_VISIBLE,
	XEVT_WIN_REPAINT,
	XEVT_WIN_REORG,
	/*bottom-left corner resize: v0 = left-edge travel (positive moves it
	  right, shrinking the width; the right edge stays anchored), v1 =
	  bottom-edge travel. Appended last so existing event numbers stay put.*/
	XEVT_WIN_RESIZE_LEFT,
};

enum {
	XIM_STATE_PRESS = 0,
	XIM_STATE_RELEASE
};

enum {
	TOUCH_STATE_PRESS = 0,
	TOUCH_STATE_RELEASE,
	TOUCH_STATE_MOVE,
	TOUCH_STATE_CANCEL /*grip-filter cull of an already-delivered contact:
	                     lifts it like RELEASE but the synthetic mouse UP
	                     must never promote to CLICK; the server rewrites
	                     it to RELEASE before delivering to clients*/
};

/*max contacts carried by one XEVT_TOUCH_MT frame (Goodix Berlin panels
  report up to 10); ev->state holds the valid entry count*/
#define X_TOUCH_MAX 10

typedef struct {
	uint32_t id; //contact id, stable across press/move/release
	int32_t x, y; //screen coordinates
	int32_t state; //TOUCH_STATE_*
} touch_evt_t;

typedef struct {
	uint8_t type;
	int32_t state;
	ewokos_addr_t win;
	union {
		struct {
			int32_t relative;
			int32_t x, y;
			int32_t rx, ry;
			int32_t from_x, from_y; //drag from(first press down position)
			int32_t button;
		} mouse;

		struct {
			int32_t value;
			int32_t key_code;
			uint32_t shift;
			uint32_t ctrl;
			/* Fits in the union. Zero on IM commits and repeats. */
			uint32_t evdev;
		} im;

		struct {
			int32_t event;
			int32_t v0;
			int32_t v1;
		} window;

		struct {
			touch_evt_t touchs[X_TOUCH_MAX];
		} touch;
	} value;
} xevent_t;

#ifdef __cplusplus
}
#endif

#endif
