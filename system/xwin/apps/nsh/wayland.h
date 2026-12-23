#ifndef NSH_WAYLAND_H
#define NSH_WAYLAND_H
#include <graph/graph.h>
void nsh_wl_start(const char *source);
void nsh_wl_blur(void);
void nsh_stage(const char *stage);
void nsh_wl_damage(const grect_t *area);
int nsh_wl_run(const char *title,int width,int height);
int nsh_wl_workspace(void);
void nsh_wl_render(graph_t *g);
const char *nsh_focused_edit(void);
#endif
