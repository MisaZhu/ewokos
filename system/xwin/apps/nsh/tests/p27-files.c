/* cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined tests/p27-files.c -o /tmp/p27files */
#define _DARWIN_C_SOURCE 1
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#define MAXPATH 512
#define FS_NODE_NAME_MAX 64
static char home[MAXPATH];
static int utf8(const unsigned char *s) { return !!s; }
#include "../p27-files.inc"

static void begin(const char *op,const char *a,const char *b) {
    const char *err=file_start(op,a,b);
    if(err)fprintf(stderr,"%s: %s\n",op,err);
    assert(!err);
}
static void run(const char *op,const char *a,const char *b) {
    begin(op,a,b);
    int last=0,n=0;
    while(job && job->phase!=F_IDLE) {
        assert(!file_step() && ++n<1000);
        int p=file_progress();
        assert(p>=last && p<=100);
        last=p;
    }
    file_stop(0);
}
static void reject(const char *op,const char *a,const char *b) {
    assert(file_start(op,a,b));
    file_stop(1);
}
static void fill(const char *path,int c,int count) {
    FILE *f=fopen(path,"wb");
    assert(f);
    while(count--)assert(fputc(c,f)==c);
    assert(!fclose(f));
}
static void verify(const char *path,int c,int count) {
    FILE *f=fopen(path,"rb");
    assert(f);
    while(count--)assert(fgetc(f)==c);
    assert(fgetc(f)==EOF && !fclose(f));
}
int main(void) {
    #ifdef __APPLE__
    strcpy(home,"/private/tmp/ew-v2-p27-XXXXXX");
    #else
    strcpy(home,"/tmp/ew-v2-p27-XXXXXX");
    #endif
    assert(mkdtemp(home));
    char a[128],b[128],c[128],d[128],e[128],f[128],g[128];
    snprintf(a,sizeof(a),"%s/a",home);
    snprintf(b,sizeof(b),"%s/b",home);
    snprintf(c,sizeof(c),"%s/c",home);
    snprintf(d,sizeof(d),"%s/a/dir",home);
    snprintf(e,sizeof(e),"%s/a/file",home);
    snprintf(f,sizeof(f),"%s/b/file",home);
    snprintf(g,sizeof(g),"%s/../escape",home);
    file_manager=1;
    reject("mkdir",a,"");
    files_home_ok=1;
    reject("delete",home,"");
    reject("create",g,"");
    reject("mkdir","/tmp/p27-denied","");
    run("mkdir",a,"");
    run("mkdir",d,"");
    run("create",e,"");
    reject("create",e,"");
    reject("copy",a,d);
    reject("rename",a,e);
    assert(!symlink(a,b));
    reject("delete",b,"");
    reject("copy",e,f);
    assert(!unlink(b));
    fill(e,65,F_CHUNK+7);
    begin("copy",e,b);
    assert(!file_step() && !file_step() && job->bytes==F_CHUNK);
    file_stop(1);
    assert(access(b,F_OK));
    begin("move",e,b);
    while(job->phase!=F_REMOVE)assert(!file_step());
    fill(b,66,F_CHUNK+7); /* same length and inode, changed after whole-tree verify */
    assert(file_step());
    file_stop(1);
    verify(e,65,F_CHUNK+7);
    verify(b,66,F_CHUNK+7);
    assert(!unlink(b));
    run("copy",a,b);
    verify(f,65,F_CHUNK+7);
    run("delete",b,"");
    assert(access(b,F_OK));
    run("rename",a,c);
    assert(access(a,F_OK));
    run("move",c,b);
    verify(f,65,F_CHUNK+7);
    assert(access(c,F_OK));
    run("delete",b,"");
    assert(!rmdir(home));
    puts("PASS P27 paths, links, collisions, cancellation, changed destination and recursive operations");
}
