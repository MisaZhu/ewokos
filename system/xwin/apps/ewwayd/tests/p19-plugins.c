/* cc -std=c11 -Wall -Wextra -Werror tests/p19-plugins.c -o /tmp/p19 */
#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <stdlib.h>
#include <assert.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <stdio.h>
#include "../plugins.h"
#include "../services.h"
static char home[]="/tmp/ew19-plugins-XXXXXX";
typedef struct { int uid; char home[128]; } session_info_t;
static int session_get_by_uid(int uid,session_info_t *user) {
    user->uid=uid;
    strcpy(user->home,home);
    return 0;
}
static int wrong_owner,live,samples;
static unsigned long long fixture_time;
static service_state_t sample={.battery=-1,.clock="12:45"};
static int info(const char *path,struct stat *st) {
    int rc=lstat(path,st);
    if(!rc) st->st_uid=100+wrong_owner;
    return rc;
}
int plugins_assets_validate(const plugin_t *p) {
    return !*p->app || !strcmp(p->app,"notes");
}
void plugins_assets_set(const plugin_t *p) { live=p!=NULL; }
const service_state_t *services_get(void) { samples++; return &sample; }
#define kernel_tic_ms(x) fixture_time
#define EW_PREFS_HOST_TEST
#define lstat(path,st) info(path,st)
#define getuid() 100
#define klog printf
#include "../plugins.c"

static void put(const char *name,const char *text) {
    FILE *f=fopen(name,"w");
    assert(f && fputs(text,f)>=0 && !fclose(f));
}

#define BASE "\"api\":1,\"version\":1,\"id\":\"desk.clock\",\"enabled\":1,\"label\":\"Desk\",\"source\":\"clock\","
int main(void) {
    assert(mkdtemp(home) && !chdir(home));
    plugins_init();
    assert(!plugins_get() && !live && !plugins_action(-1));
    assert(plugins_action(PL_INSTALL) && live && plugins_allowed(PL_CLOCK));
    assert(!plugins_allowed(PL_CLOCK|PL_THEME) && !plugins_allowed(PL_BATTERY));
    assert(plugins_action(PL_EXPORT) && plugins_action(PL_UPDATE));
    assert(!plugins_action(PL_IMPORT) && slot.version==2);
    const char *invalid[]={"","null\n","{}","[]","{" BASE "\"permissions\":1}x",
        "{" BASE "\"api\":1,\"permissions\":1}", "{" BASE "\"permissions\":01}",
        "{" BASE "\"permissions\":99999999}", "{" BASE "\"permissions\":17}",
        "{" BASE "\"permissions\":1,\"cmd\":\"sh\"}",
        "{" BASE "\"permissions\":1,\"app\":\"notes\",\"alias\":\"Foo\"}",
        "{" BASE "\"permissions\":5,\"app\":\"bad\",\"alias\":\"Foo\"}",
        "{" BASE "\"permissions\":1,\"accent\":\"#935322\"}",
        "{\"api\":2,\"version\":3,\"id\":\"test\",\"enabled\":1,\"label\":\"Desk\",\"source\":\"clock\",\"permissions\":1}"};
    for(unsigned i=0;i<sizeof(invalid)/sizeof(*invalid);i++) {
        plugin_t p;
        assert(!parse(invalid[i],&p));
        put(exchange,invalid[i]);
        assert(!plugins_action(PL_IMPORT) && live && slot.version==2);
    }
    put(primary,"{");
    plugins_init();
    assert(live && slot.version==2 && plugins_action(PL_RESTORE));
    wrong_owner=1;
    assert(!plugins_action(PL_DISABLE) && live);
    wrong_owner=0;
    assert(plugins_action(PL_REMOVE) && !plugins_get() && !live);
    put(exchange,"{\"api\":1,\"version\":1,\"id\":\"power\",\"enabled\":1,"
        "\"source\":\"battery\",\"label\":\"Bat\",\"permissions\":2}");
    assert(plugins_action(PL_IMPORT) && live && plugins_allowed(PL_BATTERY));
    for(int i=0;i<500;i++) assert(!plugins_tick());
    assert(samples==1);
    fixture_time+=1000;
    assert(!plugins_tick());
    fixture_time+=1000;
    assert(plugins_tick() && !live && slot.fault && !plugins_allowed(PL_BATTERY));
    fixture_time+=1000;
    assert(!plugins_tick() && samples==3);
    assert(plugins_action(PL_DISABLE));
    plugins_init();
    assert(!live && !slot.enabled && !slot.fault && !plugins_tick());
    sample.battery=33;
    assert(plugins_action(PL_ENABLE) && live && !plugins_tick() && samples==4);
    assert(plugins_action(PL_REMOVE) && !live);
    plugin_t none;
    assert(load(primary,&none) && !none.version && load(backup,&none) && !none.version);
    put(primary,"corrupt");
    plugins_init();
    assert(!plugins_get() && !plugins_action(PL_RESTORE) && !plugins_tick() && samples==4);
    assert(!unlink(primary) && !unlink(backup) && !unlink(exchange) && !chdir("/") && !rmdir(home));
    puts("PASS P19 strict manifest, rights, version, recovery, fault and subscription teardown");
}
