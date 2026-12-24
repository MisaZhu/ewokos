/* An explicit, reusable launch set. Never save a command line, window title,
 * filename, clipboard or application payload. The registry is append-only.
 * One instance of each allowlisted app can be launched by this policy. */
enum { RESUME_LIMIT=6 };
typedef struct {
    char magic[4];
    unsigned char space,count;
    struct { unsigned char id,space; } item[RESUME_LIMIT];
} resume_set_t;
static const char *resume_file=".ewwayd-resume-v1",*safe_file=".ewwayd-safe-once";
static resume_set_t resume;
static int restoring,restore_index;
static uint64_t restore_deadline;
int shell_safe;

static int recovery_path(const char *name,char path[128]) {
    session_info_t user;
    if(!prefs_home(&user)) return 0;
    int n=snprintf(path,128,"%s/%s",user.home,name);
    return n>0 && n<128;
}

static int recovery_read(const char *name,void *data,int size) {
    char path[128];
    struct stat st;
    if(!recovery_path(name,path) || lstat(path,&st) || st.st_uid!=getuid() ||
       !S_ISREG(st.st_mode) || (st.st_mode&022) || st.st_size!=size) return 0;
    int fd=open(path,O_RDONLY|O_NONBLOCK);
    if(fd<0) return 0;
    int n=read(fd,data,size);
    close(fd);
    return n==size;
}

static int recovery_write(const char *name,const void *data,int size) {
    char path[128],check[sizeof(resume_set_t)];
    struct stat st;
    if(size>(int)sizeof(check) || !recovery_path(name,path)) return 0;
    int create=lstat(path,&st)!=0;
    if(!create && (!S_ISREG(st.st_mode) || st.st_uid!=getuid() || (st.st_mode&022))) return 0;
    if(!data) return create || !unlink(path);
    int fd=open(path,O_WRONLY|O_NONBLOCK|(create ? O_CREAT|O_EXCL:O_TRUNC),0600);
    if(fd<0) return 0;
    int n=write(fd,data,size);
    return !close(fd) && n==size && recovery_read(name,check,size) && !memcmp(data,check,size);
}

static int recovery_safe(void) {
    char flag[2];
    if(!recovery_read(safe_file,flag,2) || memcmp(flag,"1\n",2)) return 0;
    int consumed=recovery_write(safe_file,NULL,0);
    klog("P20_SAFE consumed=%d\n",consumed);
    return 1;
}

/* Leave the old file intact. If the new file is damaged or cannot be
 * verified, use EW1 in memory without overwriting unknown newer data. */
static int migrate_preferences(void) {
    char v1[96],v2[96];
    struct stat st;
    if(prefs_path(v2,2)) return -1;
    int existing=!lstat(v2,&st);
    if(existing && S_ISREG(st.st_mode) && st.st_uid==getuid() && !(st.st_mode&022)) {
        int value=prefs_read(v2,2);
        if(value>=0) return value;
    }
    if(prefs_path(v1,1) || lstat(v1,&st) || !S_ISREG(st.st_mode) ||
       st.st_uid!=getuid() || (st.st_mode&022)) return -1;
    int value=prefs_read(v1,1);
    if(value<0) return -1;
    int upgraded=!existing && !prefs_save(value);
    klog("P20_MIGRATE EW1 upgraded=%d fallback=%d\n",upgraded,!upgraded);
    return value;
}

static int resumable(unsigned id) {
    return id==EW_APP_notes || id==EW_APP_calc || id==EW_APP_counter ||
           id==EW_APP_terminal || id==EW_APP_editor || id==EW_APP_calendar ||
           id==EW_APP_files || id==EW_APP_palette;
}

static int resume_save(void) {
    resume_set_t s={.magic="ERS1",.space=wm_space};
    unsigned mask=0;
    for(int i=wm_count-1;i>=0 && s.count<RESUME_LIMIT;i--) {
        connection_t *c=wm_stack[i]->conn;
        unsigned id=c->app;
        if(!c->pixels || c->parent || !resumable(id) || (mask&(1u<<id))) continue;
        mask|=1u<<id;
        s.item[s.count].id=id;
        s.item[s.count++].space=c->workspace;
    }
    if(!recovery_write(resume_file,&s,sizeof(s))) return 0;
    klog("P20_SAVE apps=%d space=%d\n",s.count,s.space+1);
    return 1;
}

static int resume_load(void) {
    resume_set_t s;
    if(!recovery_read(resume_file,&s,sizeof(s)) || memcmp(s.magic,"ERS1",4) ||
       s.space>=wm_spaces || s.count>RESUME_LIMIT) return 0;
    unsigned mask=0;
    for(int i=0;i<s.count;i++) {
        int id=s.item[i].id;
        if(!resumable(id) || s.item[i].space>=wm_spaces || (mask&(1u<<id))) return 0;
        mask|=1u<<id;
    }
    resume=s;
    restoring=1;
    restore_index=s.count;
    restore_deadline=0;
    klog("P20_RESTORE apps=%d space=%d\n",s.count,s.space+1);
    return 1;
}

static void resume_tick(uint64_t now) {
    if(!restoring || shell_blocked()) return;
    if(restore_deadline && pending[resume.item[restore_index].id-1].pid) {
        if(now>=restore_deadline) {
            restoring=0;
            klog("P20_RESTORE timeout\n");
        }
        return;
    }
    if(!restore_index) {
        restoring=0;
        wm_switch(resume.space,0);
        klog("P20_RESTORED space=%d\n",wm_space+1);
        return;
    }
    int id=resume.item[--restore_index].id;
    restore_deadline=now+8000;
    if(!shell_request(id)) klog("P20_RESTORE skipped=%d\n",id);
}
