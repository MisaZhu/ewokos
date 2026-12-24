/* Host test: compile with cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined */
#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../settings-api.h"

typedef struct { const char *home; } session_info_t;
static char home[]="/tmp/ew-p25-XXXXXX",key_notice[96];
static int clock_only,ime,redraw,resets;
static keymap_t bindings;
static int prefs_home(session_info_t *s) { s->home=home; return 1; }
static void shell_text_reset(void) { resets++; }
static void services_notify(const char *title,const char *message) {
    fprintf(stderr,"%s %s\n",title,message);
    abort();
}
#include "../settings-storage.inc"

int main(void) {
    char path[160],buf[2049];
    assert(mkdtemp(home));
    preferences_init();
    assert(!clock_only && !ime && pref_input(1,1) && redraw && resets==1);
    clock_only=ime=0;
    preferences_init();
    assert(clock_only && ime && pref_input(0,0));
    assert(pref_path(path,"input-bar-v1",0) && !unlink(path));

    shortcut_defaults(&bindings);
    assert(!pref_shortcut(P17_TERMINAL,"Alt+E")); /* editor */
    assert(!pref_shortcut(P17_TERMINAL,"Super+L")); /* lock */
    assert(!pref_shortcut(P17_TERMINAL,"Alt+U\""));
    assert(!pref_shortcut(P17_TERMINAL,"Ctrl+Ctrl+Alt+U"));
    assert(!pref_shortcut(P17_ACTION_LIMIT,"Alt+U"));
    assert(!pref_shortcut(0,"Alt+U"));
    assert(pref_path(path,"keyboard.json",0) && access(path,F_OK));
    assert(pref_shortcut(P17_TERMINAL,"None"));
    assert(!bindings.map[P17_TERMINAL].key);
    assert(pref_shortcut(P17_TERMINAL,"Alt+U"));
    int first,second;
    keymap_t replay;
    shortcut_defaults(&replay);
    assert(pref_read(path,buf,sizeof(buf))>0 && shortcut_parse(buf,&replay,&first,&second));
    assert(replay.map[P17_TERMINAL].key==chord("Alt+U"));
    assert(pref_shortcut(P17_TERMINAL,shortcuts[P17_TERMINAL].chord));
    assert(pref_read(path,buf,sizeof(buf))==3 && !strcmp(buf,"{}\n"));
    assert(pref_write(path,"{\"terminal\":\"Alt+U\"}",0));
    assert(!pref_shortcut(P17_EDITOR,"Alt+W")); /* concurrent edit */
    assert(pref_write(path,"broken",0));
    assert(!pref_shortcut(P17_TERMINAL,"Alt+U"));
    assert(pref_read(path,buf,sizeof(buf))==6 && !strcmp(buf,"broken"));
    assert(!unlink(path) && !symlink("input-bar-v1",path));
    assert(!pref_shortcut(P17_TERMINAL,"Alt+U") && !unlink(path));
    *strrchr(path,'/')=0;
    assert(!rmdir(path));
    *strrchr(path,'/')=0;
    assert(!rmdir(path) && !rmdir(home));
    puts("PASS P25 input, clock, shortcut validation, replay, reset and stale edits");
    return 0;
}
