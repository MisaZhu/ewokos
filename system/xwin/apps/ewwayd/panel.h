#pragma once
#include "server.h"

/* Shared shell typefaces, including the CJK fallback. */
void shell_label(graph_t *g,int x,int y,const char *s,int size,word color);
void shell_body(graph_t *g,int x,int y,int width,const char *s,int size,word color);
void shell_heading(graph_t *g,int x,int y,int width,const char *s,int size,word color);
void shell_button(graph_t *g,int x,int y,int width,const char *s,int size,word color);
int panel_dark(void);
int panel_open(void);
void panel_close(void);
void panel_show(int notices);
int panel_history(void);
int panel_mouse(int x,int y);
void panel_bar(graph_t *g);
void panel_paint(graph_t *g);
void panel_tick(uint64_t now);
void panel_budget(unsigned elapsed);
void panel_theme(int enabled);
