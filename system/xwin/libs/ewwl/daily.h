#pragma once
#include <ewwl.h>
#include "../../apps/ewwayd/theme.h"
#include <ewoksys/klog.h>
#include <ewoksys/kernel_tic.h>
#include <ewoksys/fsinfo.h>
#include <font/font.h>
#include <graph/graph.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/stat.h>

enum { FILES,TERMINAL,SETTINGS,IMAGES,EDITOR,CALENDAR,APPS };
enum { NONE,PATH_ENTRY,BODY,COMMAND,NAME };
enum { BACK=1,UP,HOME,REFRESH,NEW,FOLDER,OPEN,ADDRESS,SLASH,EDIT,SAVE,SAVE_AS,
       COPY,PASTE,ALL,SMALLER,LARGER,FIT,PREV,NEXT,TODAY,CLEAR,RUN,HISTORY,
       LIGHT,DARK,VOL_DOWN,VOL_UP,BR_DOWN,BR_UP,RESTORE,CANCEL,DISCARD,ACCEPT,
       PAGE_UP,PAGE_DOWN,ROOT,DESKTOP,BLANK,ROW=100 };
extern ew_theme_t daily_theme;
#define PAPER daily_theme.bg
#define WHITE daily_theme.surface
#define INK daily_theme.ink
#define MUTED daily_theme.muted
#define BLUE daily_theme.accent
#define SHADE daily_theme.surface
#define GREEN 0xff157762
#define RED 0xffb03746
#define NAVY daily_theme.terminal_bg
#define MAXPATH FS_FULL_NAME_MAX
#define MAXTEXT 65535

typedef struct {
    int app,view,field,dirty,quitting,focused,scroll;
    unsigned token;
    char home[MAXPATH],message[160];
    graph_t *g;
    ewwl_t *window;
} desktop_t;
extern desktop_t ui;
extern const char *const titles[APPS];
void field(int mode);
void status(const char *text);
void box(int x,int y,int w,int h,uint32_t color);
int advance(const char *s);
const char *tail_text(const char *s,int width);
void label(int x,int y,int w,int size,uint32_t color,const char *text);
void hit(int action,int x,int y,int w,int h);
void button(int action,int x,int y,int w,const char *title,uint32_t color);
void footer(const char *fallback);
int previous_char(const char *s,int n);
int next_char(const char *s,int n);
void files_init(const char *path);
void files_paint(void);
void files_action(int id);
void files_key(int code,int mods);
void files_text(const char *text);
void files_scroll(int n);
void files_finish(void);
void files_click(int x,int y);
void tools_init(void);
void tools_paint(void);
void tools_action(int id);
void tools_key(int code,int mods);
void tools_text(const char *text);
void tools_settings(const ewwl_event_t *e);
void tools_tick(void);
void tools_finish(void);
