/* Run from ewwayd: cc -std=c11 -Wall -Wextra -Werror tests/p13-prefs.c -o /tmp/p13-prefs && /tmp/p13-prefs
 * Only the session service and file ownership are synthetic. Use actual
 * temporary files so corrupt lengths, overwrites and v1 migration are tested. */
#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE
#include <assert.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int wrong_owner, bad_session;
static char home[]="/tmp/ew-prefs-XXXXXX";
typedef struct { int32_t uid; char home[64]; } session_info_t;

static int session_get_by_uid(int uid,session_info_t *user) {
    user->uid=uid+bad_session;
    strcpy(user->home,home);
    return 0;
}

static int file_info(const char *path,struct stat *st) {
    if(stat(path,st)) return -1;
    st->st_uid=wrong_owner ? 101:100;
    return 0;
}

#define EW_PREFS_HOST_TEST
#define getuid() 100
#define stat(path,st) file_info(path,st)
#include "../prefs.h"
#undef stat
#undef getuid

static void put(const char *file,const char *text) {
    FILE *f=fopen(file,"w");
    assert(f && fputs(text,f)>=0 && !fclose(f));
}

int main(void) {
    const char *native=".ewwayd-native-shell",*v1=".ewwayd-shell-v1",*v2=".ewwayd-shell-v2";
    assert(mkdtemp(home) && !chdir(home));
    assert(!prefs_native_shell() && prefs_load()==-1);
    put(v1,"EW1:11110001\n");
    assert(prefs_load()==0x1000f);
    assert(!prefs_save(0x1800f) && prefs_load()==0x1800f);
    assert(prefs_read(v1,1)==0x1000f);
    assert(prefs_save(PREF_MASK+1)==-1 && prefs_load()==0x1800f);

    const char *invalid[]={"","1","1\r\n","0\n","1\n1"," 1\n"};
    for(unsigned i=0;i<sizeof(invalid)/sizeof(*invalid);i++) {
        put(native,invalid[i]);
        assert(!prefs_native_shell() && prefs_load()==0x1800f);
    }
    put(native,"1\n");
    assert(prefs_native_shell() && !prefs_save(1) && prefs_load()==1);
    wrong_owner=1;
    assert(!prefs_native_shell() && prefs_load()==-1 && prefs_save(3)==-1);
    wrong_owner=0;
    bad_session=1;
    assert(!prefs_native_shell() && prefs_load()==-1 && prefs_save(3)==-1);
    bad_session=0;
    assert(prefs_native_shell() && prefs_load()==1);
    put(v2,"EW2:0000000000000000x\n");
    assert(prefs_native_shell() && prefs_load()==-1 && prefs_save(1)==-1);
    assert(!unlink(native) && !prefs_native_shell());
    assert(!unlink(v2) && prefs_load()==0x1000f && !unlink(v1));
    assert(!chdir("/") && !rmdir(home));
    puts("PASS native-only selection, EW1 import, EW2 round-trip and fail-closed validation");
    return 0;
}
