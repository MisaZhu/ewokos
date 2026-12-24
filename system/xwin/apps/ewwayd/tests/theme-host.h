#pragma once
#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <stdlib.h>
#include <assert.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <stdio.h>
static char home[]="/tmp/p16-theme-XXXXXX";
typedef struct {int uid; char home[128];} session_info_t;
static int session_get_by_uid(int uid,session_info_t *user) {
    user->uid=uid;
    strcpy(user->home,home);
    return 0;
}
static int bad,redraw,refresh,dark;
static int info(const char *path,struct stat *st) {
    int rc=lstat(path,st);
    if(!rc) st->st_uid=100+bad;
    return rc;
}
static void panel_theme(int enabled) { dark=enabled; }
static void shell_theme_refresh(void) { refresh++; }
#define EW_PREFS_HOST_TEST
#define lstat(path,st) info(path,st)
#define getuid() 100
#define klog printf
#include "../theme.c"

static void put(const char *text) {
    FILE *f=fopen("theme.json","w");
    assert(f && fputs(text,f)>=0 && !fclose(f));
}
