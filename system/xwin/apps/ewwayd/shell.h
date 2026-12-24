#pragma once
#include "server.h"
#include "desktop-api.h"
extern int native_mode, shell_safe;
extern int gk_mode;
static inline int shell_enabled(void) { return native_mode || gk_mode; }
void input_child_close(void);
#if defined(EWWAYD_GK_NATIVE) && !defined(EWWAYD_GK_SYSTEM)
enum { GK_FONT_TRIAL=11, GK_NSH_TRIAL=12, GK_DPI_TRIAL=13, GK_P13_TRIAL=14 };
#define GK_NSH_DIR "/home/misa/wlp11/"
#define GK_DPI_DIR "/home/misa/wlp12/"
#define GK_P13_DIR "/home/misa/wlp13/"
#define GK_FONT_DIR "/home/misa/wlf/"
extern int shell_p4_path;
#endif
void shell_restore(graph_t *g,grect_t r);
void shell_tick(uint64_t now);
void shell_limit(void);
int shell_identify(peer_t *p,const char *id);
void shell_window(peer_t *p,int mapped);
const char *shell_window_title(const struct connection *c);
void shell_init(void);
void shell_finish(void);
void shell_theme_refresh(void);
void shell_background(graph_t *g);
void shell_paint(graph_t *g);
int shell_mouse(int x,int y,int down);
int shell_key(unsigned code,int down,unsigned mods);
void shell_focus(peer_t *p);
void shell_cycle(void);
int shell_app(const char *name);
int shell_cli(const char *name);
int shell_request(unsigned action);
void shell_overlay_paint(graph_t *g);
int shell_input_height(peer_t *p,grect_t tile,int minimum);
int shell_overlay_hit(int x,int y);
void shell_text_reset(void);
int shell_pick_space(int x,int y);
void shell_overview(graph_t *g);
void shell_set_dark(int enabled);
int shell_preferences(peer_t *p,const word *a,unsigned n);
int shell_settings(peer_t *p,unsigned op,const word *args,unsigned n);
void shell_snapshot(desktop_state_t *out);
int shell_action(unsigned op,unsigned app);
int shell_panel_authorized(peer_t *p);
void shell_closing(peer_t *p);
void shell_save_layout(void);
int shell_default_space(unsigned app);
int shell_space_action(unsigned op,unsigned arg,const char *name);
void shell_space_info(space_prefs_t *prefs);
