/* Host safety checks for the same storage functions used by the client.
 * Create an isolated account directory; never use the process HOME. */
#define _DARWIN_C_SOURCE 1
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#define P28_STORAGE_TEST 1
#define MAXTEXT 65535
#define MAXPATH 512
#define klog(...) ((void)0)
static char temp[]="p28-test-XXXXXX";
typedef struct {uid_t uid;char home[MAXPATH];} session_info_t;
static int session_get_by_uid(uid_t uid,session_info_t *s) {
    s->uid=uid;
    return realpath(temp,s->home)?0:-1;
}
static int write_all(int fd,const char *s) {
    return write(fd,s,strlen(s))==(ssize_t)strlen(s);
}
static int utf8(const unsigned char *s) { return !!s; }
static int reject_delete;
static int erase_file(const char *name) {
    return reject_delete && name[strlen(name)-1]=='b' ? -1:unlink(name);
}
#define unlink erase_file
#include "../p28-notes.inc"
#undef unlink
static char bytes[MAXTEXT+NOTE_HEADER+1];
static void load(void) {
    note_revision=0;
    for(int side=0;side<2;side++)
        notes[0].versions[side]=note_read(0,side,bytes);
    notes[0].live=note_current(notes);
    note_revision=notes[0].versions[notes[0].live].generation;
    note_ready=1;
}
static void replace(const char *file,const char *s) {
    int fd=open(file,O_WRONLY|O_TRUNC|O_NOFOLLOW);
    assert(fd>=0 && write_all(fd,s) && !close(fd));
}
int main(void) {
    assert(mkdtemp(temp));
    assert(note_dir(1));
    load();
    assert(note_write(-1,"old")==0);
    assert(note_write(0,"中文")==0);
    char older[MAXPATH],newer[MAXPATH];
    note_path(older,0,0);
    note_path(newer,0,1);
    load();
    assert(notes[0].live==1 && !strcmp(bytes+NOTE_HEADER,"中文"));
    replace(newer,"incomplete");
    assert(note_write(0,"draft")==-2 && note_erase(0)==-2);
    load();
    assert(notes[0].live==0 && notes[0].versions[1].state==2);
    assert(note_read(0,0,bytes).state==1 && !strcmp(bytes+NOTE_HEADER,"old"));
    assert(note_write(0,"restored")==0);
    /* A conflict in the fallback copy must block rotation and deletion. */
    replace(older,"external");
    assert(note_write(0,"other")==-2 && note_erase(0)==-2);
    load();
    assert(notes[0].live==1);
    reject_delete=1;
    assert(note_erase(0)==-1);
    assert(note_read(0,1,bytes).state==1 && !strcmp(bytes+NOTE_HEADER,"restored"));
    reject_delete=0;
    assert(note_erase(0)==0);
    assert(!access(note_root,F_OK) && access(older,F_OK) && access(newer,F_OK));
    assert(note_write(-1,"slot reused")==0);
    assert(note_erase(0)==0);
    assert(!symlink("invalid",older));
    assert(note_write(-1,"copy to free slot")==1);
    assert(note_erase(1)==1);
    assert(!unlink(older));
    assert(!rmdir(note_root) && !rmdir(temp));
    puts("PASS Notes current and fallback conflicts, damaged recovery, failed deletion, slot reuse and symlink rejection");
}
