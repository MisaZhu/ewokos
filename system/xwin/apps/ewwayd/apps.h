#pragma once
#include <graph/graph.h>
#include "theme.h"
void app_theme(const ew_theme_t *value);
enum { APP_IDLE, APP_DIRTY, APP_COPY, APP_PASTE };
const char *app_init(const char *name, unsigned *width, unsigned *height);
int app_key(unsigned key,unsigned mods,int text_input);
int app_click(int x,int y);
void app_draw(graph_t *g);
const char *app_copy(void);
void app_paste(const char *s);
