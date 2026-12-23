#ifndef NSH_WAYLAND_H
#define NSH_WAYLAND_H
#include <graph/graph.h>
int nsh_wl_run(const char *title,int width,int height);
int nsh_wl_workspace(void);
void nsh_wl_render(graph_t *g);
const char *nsh_focused_edit(void);
#endif
