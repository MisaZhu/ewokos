/* cc -std=c11 -Wall -Wextra -Werror tests/p16-theme.c -o /tmp/p16-theme */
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

int main(void) {
    assert(mkdtemp(home));
    theme_init(0);
    assert(theme_current()->id==EW_DEFAULT);
    assert(!theme_action(DESK_THEME_RELOAD,0));
    assert(!theme_action(DESK_THEME_CANCEL,1));
    assert(!theme_action(DESK_THEME_PREVIEW,4));
    assert(!theme_action(DESK_THEME_APPLY,123));
    for(unsigned i=0;i<EW_THEME_COUNT;i++) {
        assert(theme_action(DESK_THEME_PREVIEW,i));
        assert(theme_current()->id==i && theme_current()->preview);
        assert(theme_saved_dark()==0);
    }
    assert(dark && redraw && refresh==4);
    assert(theme_action(DESK_THEME_CANCEL,0));
    assert(!dark && !theme_current()->preview && !folder(0));
    assert(theme_action(DESK_THEME_APPLY,EW_ENDOR));
    assert(!chdir(dir));
    theme_init(0);
    assert(theme_current()->id==EW_ENDOR);
    put("{ \"theme\":\"endor\", \"accent\":\"#226644\", \"gap\":9 }");
    assert(theme_action(DESK_THEME_RELOAD,0));
    assert(active.accent==0xff226644 && active.gap==9);
    defaults.mask=1u<<15; /* system radius is inherited, never frozen into user JSON */
    defaults.value[15]=16;
    ew_theme_t inherited;
    assert(resolve(&saved,&inherited) && inherited.radius==16);
    assert(format(&saved) && !strstr(data,"radius"));
    defaults.mask=0;
    unsigned rev=theme_revision();
    const char *invalid[]={"","{","[]","{}x","{\"gap\":08}","{\"gap\":-4}","{\"gap\":17}","{\"gap\":99999999}",
        "{\"gap\":9,}","{\"theme\":\"light\"}","{\"bg\":\"#ffffff\",\"ink\":\"#eeeeee\"}",
        "{\"icons\":2}","{\"font\":\"/tmp/font\"}","{\"gap\":6,\"gap\":7}","{\"bad\":1}",
        "{\"accent\":\"#ABZCBA\"}","{\"accent\":\"#AA\"}","{\"wallpaper\":3}","{\"editor_bg\":\"#1b3429\"}"};
    for(unsigned i=0;i<sizeof(invalid)/sizeof(*invalid);i++) {
        put(invalid[i]);
        assert(!theme_action(DESK_THEME_RELOAD,0) && theme_revision()==rev);
    }
    theme_init(0);
    assert(active.id==EW_ENDOR && active.gap==9 && active.accent==0xff226644);
    assert(theme_action(DESK_THEME_APPLY,EW_DEFAULT));
    assert(theme_action(DESK_THEME_PREVIEW,EW_ENDOR));
    theme_init(1);
    assert(active.id==EW_DEFAULT && active.accent==0xff226644 && !active.preview);
    bad=1;
    assert(!theme_action(DESK_THEME_APPLY,EW_ENDOR));
    theme_init(1);
    assert(active.id==EW_DARK);
    assert(!unlink(file) && !unlink(backup) && access("theme.next.json",F_OK));
    assert(!chdir("..") && !rmdir("ewdesktop") && !chdir("..") && !rmdir(".config") && !chdir("/") && !rmdir(home));
    puts("PASS P16 presets, contrast, preview, cancellation, commit, reload, ownership and corruption fallback");
}
