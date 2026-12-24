/* Only the trusted shell resolves a result id. The resident receives short
 * display paths, never commands, document contents or arbitrary open access.
 * Take one bounded index per search session, and no directory I/O on opening
 * an empty launcher. Subdirectories are scanned one level deep. */
#include <dirent.h>
#include <strings.h>
#include "productivity.h"
enum { SEARCH_ROWS=512, SEARCH_DIRS=8, SEARCH_PATH=192 };
static struct {
    char home[128], rows[SEARCH_ROWS][SEARCH_PATH];
    int count, recents, loaded;
} catalog;
static struct { unsigned start; int pending; char path[SEARCH_PATH]; } opening;

static int public_path(const char *relative) {
    if(!*relative || *relative=='/' || *relative=='.') return 0;
    for(const unsigned char *p=(const unsigned char *)relative;*p;p++) {
        if(*p<32 || *p==127 || (*p=='/' && (!p[1] || p[1]=='/' || p[1]=='.'))) return 0;
    }
    return 1;
}

static int home_document(const char *path,const char *home) {
    size_t base=strlen(home);
    if(!base || strncmp(path,home,base) || path[base]!='/' ||
       !public_path(path+base+1) || strlen(path)>=SEARCH_PATH) return 0;
    char copy[SEARCH_PATH];
    strcpy(copy,path);
    struct stat st;
    for(char *p=copy+base;*p;p++) if(*p=='/') {
        *p=0;
        if(lstat(copy,&st) || !S_ISDIR(st.st_mode)) return 0;
        *p='/';
    }
    return !lstat(copy,&st) && S_ISREG(st.st_mode);
}

static int safe_document(const char *path) {
    session_info_t user;
    return prefs_home(&user) && home_document(path,user.home);
}

static void add_document(const char *name) {
    if(catalog.count>=SEARCH_ROWS || strlen(name)>=sizeof(((resident_state_t*)0)->files[0].name)) return;
    for(int i=0;i<catalog.recents;i++) if(!strcmp(catalog.rows[i],name)) return;
    strcpy(catalog.rows[catalog.count++],name);
}

static void index_search(void) {
    if(catalog.loaded) return;
    uint64_t start=kernel_tic_ms(0);
    catalog.loaded=1;
    session_info_t user;
    if(!prefs_home(&user) || strlen(user.home)>=sizeof(catalog.home)) return;
    strcpy(catalog.home,user.home);
    size_t base=strlen(catalog.home);
    char path[SEARCH_PATH];
    snprintf(path,sizeof(path),"%s/.wlnsh-recent",catalog.home);
    struct stat st;
    if(!lstat(path,&st) && S_ISREG(st.st_mode) && st.st_uid==getuid() && !(st.st_mode&077) &&
       st.st_size>0 && st.st_size<=8192) {
        static char buf[8193];
        int fd=open(path,O_RDONLY|O_NONBLOCK);
        if(fd>=0) {
            int n=read(fd,buf,st.st_size);
            close(fd);
            if(n==st.st_size && !memchr(buf,0,n)) {
                buf[n]=0;
                char *next;
                for(char *p=buf;catalog.count<16 && (next=strchr(p,'\n'));p=next+1) {
                    *next=0;
                    if(home_document(p,catalog.home)) add_document(p+base+1);
                    catalog.recents=catalog.count;
                }
            }
        }
        memset(buf,0,sizeof(buf));
    }
    char dirs[SEARCH_DIRS+1][SEARCH_PATH]={{0}};
    int count=1,budget=640;
    for(int d=0;d<count && budget>0 && catalog.count<SEARCH_ROWS;d++) {
        if(snprintf(path,sizeof(path),"%s%s%s",catalog.home,d?"/":"",dirs[d])>=(int)sizeof(path))continue;
        if(lstat(path,&st) || !S_ISDIR(st.st_mode)) continue;
        DIR *dir=opendir(path);
        if(!dir)continue;
        struct dirent *entry;
        while(budget-->0 && catalog.count<SEARCH_ROWS && (entry=readdir(dir))) {
            const char *name=entry->d_name;
            if(!public_path(name) || strchr(name,'/'))continue;
            if(entry->d_type==DT_DIR && !d && count<=SEARCH_DIRS && strlen(name)<SEARCH_PATH)
                strcpy(dirs[count++],name);
            if(entry->d_type==DT_REG) {
                int n=snprintf(path,sizeof(path),"%s%s%s",dirs[d],d?"/":"",name);
                if(n>0 && n<(int)(SEARCH_PATH-base-1)) add_document(path);
            }
        }
        closedir(dir);
    }
    klog("P24_INDEX rows=%d ms=%u\n",catalog.count,(unsigned)(kernel_tic_ms(0)-start));
}

static int query_contains(const char *text,const char *q) {
    size_t n=strlen(q);
    for(;*text;text++) if(!strncasecmp(text,q,n))return 1;
    return 0;
}

static int search_answer(const char *q,char out[32]) {
    char expression[96];
    int i=0,op=0;
    if(*q=='=') { op=1; q++; }
    for(;*q;q++) if(*q!=' ') {
        if(i && strchr("+-*/",*q)) op=1;
        if(i>=95) return 0;
        expression[i++]=*q;
    }
    expression[i]=0;
    return op && quick_solve(expression,out);
}

static int match_document(int i,const char *q) {
    return query_contains(catalog.rows[i],q) || !strcmp(q,"文件") || !strcmp(q,"files") ||
        (i<catalog.recents && (!strcasecmp(q,"recent") || !strcmp(q,"最近") || !strcmp(q,"zuijin")));
}

static void search_state(resident_state_t *s) {
    if(!*s->query || s->overlay!=RS_LAUNCHER || !p17_enabled()) return;
    if(search_answer(s->query,s->answer))return;
    if(apps[EW_APP_files-1].command!=p11_cmd[EW_APP_files-1]) return;
    index_search();
    for(int i=0;i<catalog.count && s->documents<RS_FILES;i++) if(match_document(i,s->query)) {
        int n=s->documents++;
        s->files[n].id=i+1;
        s->files[n].recent=i<catalog.recents;
        strcpy(s->files[n].name,catalog.rows[i]);
    }
}

/* One-shot event addressed to a registered Files root. No title, argv,
 * clipboard or environment variable is used to transfer the file name. */
static void deliver_document(peer_t *p) {
    if(!opening.pending || p->conn->app!=EW_APP_files || p->conn->start_id!=opening.start)return;
    opening.pending=0;
    if(!shell_blocked() && p->id[EW_TEXT] && safe_document(opening.path)) {
        word args[1+SEARCH_PATH/4]={0};
        args[0]=strlen(opening.path)+1;
        memcpy(args+1,opening.path,args[0]);
        if(!queue(p,p->id[EW_TEXT],DESK_DOCUMENT,args,1+padded_words(args[0]))) {
            memset(&opening,0,sizeof(opening));
            klog("P24_DOCUMENT delivered\n");
            return;
        }
    }
    memset(&opening,0,sizeof(opening));
    services_notify("Files","Cannot open document");
}
