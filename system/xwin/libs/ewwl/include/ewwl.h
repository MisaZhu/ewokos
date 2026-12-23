#ifndef EWOKOS_EWWL_H
#define EWOKOS_EWWL_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct ewwl ewwl_t;
enum {
    EWWL_RESIZE=1, EWWL_FOCUS, EWWL_CLOSE, EWWL_FRAME,
    EWWL_KEY, EWWL_MOTION, EWWL_BUTTON, EWWL_AXIS,
    EWWL_TEXT, EWWL_PASTE, EWWL_PREEDIT, EWWL_LEAVE, EWWL_STATE
};
enum { EWWL_SHIFT=1, EWWL_CTRL=2, EWWL_ALT=4, EWWL_CAPS=8, EWWL_SUPER=16 };
typedef struct {
    int type,x,y,w,h,code,down,mods,focus;
    char text[2048];
} ewwl_event_t;

/* After connect, pump until the first RESIZE.
 * Events use surface pixels, evdev key/button codes and signed scroll units.
 * Use KEY for shortcuts, TEXT for insertion, PREEDIT for IME feedback. */
ewwl_t *ewwl_open(const char *title,int w,int h);
ewwl_t *ewwl_open_app(const char *title,int w,int h,const char *app_id,const char *token);
/* Create a toplevel on an existing, configured connection. The parent and
 * child have independent handles. Pump and close every returned handle. */
ewwl_t *ewwl_open_child(ewwl_t *parent,const char *title,int w,int h,int modal);
enum { EWWL_NORMAL, EWWL_MAXIMIZED, EWWL_FULLSCREEN, EWWL_MINIMIZED };
int ewwl_mode(const ewwl_t *window);
int ewwl_set_mode(ewwl_t *window,int mode);
int ewwl_activate(ewwl_t *window);
int ewwl_title(ewwl_t *window,const char *title);
/* Wait until any connection needs pumping. Time is in milliseconds. */
int ewwl_wait(ewwl_t *const *windows,unsigned count,int timeout);
int ewwl_printable(int evdev,int mods);
void ewwl_close(ewwl_t *window);
int ewwl_width(const ewwl_t *window);
int ewwl_height(const ewwl_t *window);
int ewwl_ready(const ewwl_t *window);
/* Nonblocking, including partial messages. 1 event, 0 idle, -1 fatal. */
int ewwl_poll(ewwl_t *window,ewwl_event_t *event);
/* Copy width*height tightly packed XRGB8888 pixels. 0 queued, 1 busy, -1 error.
 * Keep polling until FRAME before submitting another frame. */
int ewwl_present(ewwl_t *window,const uint32_t *pixels);
typedef struct { int x,y,w,h; } ewwl_rect_t;
enum { EWWL_MAX_DAMAGE=16 };
/* Damage is in surface pixels. A null list or zero count requests a full
 * copy. Rectangles outside the image are clipped or discarded. */
int ewwl_present_damage(ewwl_t *c,const uint32_t *pixels,const ewwl_rect_t *rects,unsigned count);
/* Focused clients only, up to 2047 UTF-8 bytes. Paste arrives as EWWL_PASTE.
 * 0 queued, -1 rejected. */
int ewwl_copy(ewwl_t *window,const char *text);
int ewwl_paste(ewwl_t *window);
#ifdef __cplusplus
}
#endif
#endif
