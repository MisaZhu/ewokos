#ifndef NSH_EWOKOS_H
#define NSH_EWOKOS_H
#define NSH_MAX_WINDOWS 12
#define NSH_SETTINGS_ENTRY "/apps/settings/res/App.tsx"
#define NSH_ACTIVITY_ENTRY "/apps/activity/res/App.tsx"
#define NSH_XPROCS_ENTRY "/apps/xprocs/res/App.tsx"
#include <graph/graph.h>

/* Reserve half of the aligned stack for native callbacks and libraries. */
#define NSH_GALLERY_STACK (4u * 1024 * 1024)
#define NSH_APP_STACK (1024u * 1024)
int nsh_pcm_send(const uint8_t *, int);
void nsh_sound_pump(void);
void nsh_sound_close(void);
void nsh_video_close(void);
void nsh_video_blit(graph_t *,int,int,int,int);
int nsh_video_info(const char *,int *);
int nsh_video_frame(int,int,int,int,int,int);

/* Called synchronously by QuickJS during nsh_render. Coordinates are workspace
 * pixels. Text is NUL-terminated UTF-8, anchored at its top center. */
void nsh_rect(int x, int y, int w, int h, int radius, unsigned argb);
void nsh_text(int x, int y, int size, unsigned argb, const char *text);

int nsh_width(int size, const char *text);
int nsh_workspace_id(void);
void nsh_damage(const grect_t *area);
void nsh_clip(int x, int y, int w, int h);
void nsh_icon(int x,int y,int w,int h,unsigned argb,const char *source);
int nsh_scroll(int x,int y,int delta);
int nsh_gallery_test(void);
int nsh_tick(void);
int nsh_needs_render(void);
void nsh_set_demo(const char *name);
int nsh_open(const char *path);
void nsh_close(void);
int nsh_failed(void);
int nsh_test_step(int start);

/* QuickJS entry points. Input returns nonzero when another frame is needed. */
void nsh_desktop_event(int id,int event);
void nsh_render(int w, int h);
int nsh_drag(int x, int y, int phase);
int nsh_hover(int x, int y);
int nsh_press(int x, int y);
int nsh_key(int key, int down, int shift, int ctrl);

#endif
