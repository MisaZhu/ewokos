#pragma once
#include <graph/graph.h>

typedef enum {
    X_COMPOSE, X_ALPHA, X_BACKDROP, X_GLASS, X_GLASS_BLUR, X_OVERVIEW_BLUR,
    X_ZOOM, X_MINIMIZE, X_SAVE, X_SLIDE, X_OVERVIEW, X_PREVIEW, X_PATHS
} x_path_t;

graph_t* x_scratch(int w, int h);
graph_t* x_snapshot(x_path_t path, graph_t* g);
void x_blit(x_path_t path, graph_t* src, int sx, int sy, int sw, int sh,
        graph_t* dst, int dx, int dy, int dw, int dh);
void x_alpha(x_path_t path, graph_t* src, int sx, int sy, int sw, int sh,
        graph_t* dst, int dx, int dy, int dw, int dh, uint8_t alpha);
void x_stretch(x_path_t path, graph_t* src, graph_t* dst, grect_t r);
bool x_frost(x_path_t path, graph_t* src, graph_t* dst, int w, int h, int radius);
void x_gpu_init(void);
void x_gpu_small(bool enabled);
void x_gpu_opaque_hit(int w, int h);
char* x_route_stats(void);
