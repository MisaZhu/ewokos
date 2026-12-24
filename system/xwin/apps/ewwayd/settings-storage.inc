static int pref_path(char path[160],const char *leaf,int create) {
    session_info_t user;
    if(!prefs_home(&user)) return 0;
    const char *dirs[]={".config",".config/ewdesktop"};
    for(unsigned i=0;i<2;i++) {
        int n=snprintf(path,160,"%s/%s",user.home,dirs[i]);
        struct stat st;
        if(n<=0 || n>=160 || (create && lstat(path,&st) && mkdir(path,0700)) ||
           lstat(path,&st) || !S_ISDIR(st.st_mode) || st.st_uid!=getuid()) return 0;
    }
    int n=snprintf(path,160,"%s/.config/ewdesktop/%s",user.home,leaf);
    return n>0 && n<160;
}

static int pref_read(const char *path,char *buf,unsigned cap) {
    struct stat st;
    if(lstat(path,&st)) return 0;
    if(!S_ISREG(st.st_mode) || st.st_uid!=getuid() || st.st_size<1 ||
       st.st_size>=cap) return -1;
    int fd=open(path,O_RDONLY|O_NONBLOCK);
    if(fd<0) return -1;
    int n=read(fd,buf,cap);
    close(fd);
    if(n!=(int)st.st_size || memchr(buf,0,n)) return -1;
    buf[n]=0;
    return n;
}

/* EwokOS rename copies the file. Keep the original bytes to roll back
 * failed writes, and only change the live state after exact readback. */
static int pref_write(const char *path,const char *data,int create) {
    struct stat st;
    if(!create && (lstat(path,&st) || !S_ISREG(st.st_mode) || st.st_uid!=getuid())) return 0;
    int fd=open(path,O_WRONLY|O_NONBLOCK|(create ? O_CREAT|O_EXCL:O_TRUNC),0600);
    if(fd<0) return 0;
    int len=strlen(data);
    int n=write(fd,data,len);
    close(fd);
    char verify[2049];
    if(n==len && pref_read(path,verify,sizeof(verify))==len && !memcmp(data,verify,len)) return 1;
    if(create) unlink(path);
    return 0;
}

static int pref_commit(const char *path,const char *data,const char *old) {
    if(pref_write(path,data,!old)) return 1;
    if(old && !pref_write(path,old,0)) services_notify("Settings","Could not restore preferences");
    return 0;
}

static void preferences_init(void) {
    char path[160],data[8];
    if(!pref_path(path,"input-bar-v1",0) || pref_read(path,data,sizeof(data))!=3 ||
       data[2]!='\n' || !strchr("01",data[0]) || !strchr("01",data[1])) return;
    clock_only=data[0]-'0';
    ime=data[1]-'0';
}

static int pref_input(int clock,int pinyin) {
    char path[160],old[8],data[]="00\n";
    if(!pref_path(path,"input-bar-v1",1)) return 0;
    int n=pref_read(path,old,sizeof(old));
    data[0]+=clock;
    data[1]+=pinyin;
    if(n<0 || !pref_commit(path,data,n ? old:NULL)) return 0;
    clock_only=clock;
    if(ime!=pinyin) { shell_text_reset(); ime=pinyin; }
    redraw=1;
    return 1;
}

static int pref_shortcut(unsigned id,const char *text) {
    char path[160],old[2049],data[2049];
    keymap_t draft;
    int first,second;
    if(!pref_path(path,"keyboard.json",1)) return 0;
    int n=pref_read(path,old,sizeof(old));
    shortcut_defaults(&draft);
    if(n<0 || (n && !shortcut_parse(old,&draft,&first,&second))) return 0;
    /* Don't silently replace a map edited outside Settings. Reload first. */
    for(int i=1;i<P17_ACTION_LIMIT;i++)
        if(strcmp(draft.map[i].text,bindings.map[i].text)) return 0;
    if(!pref_rebind(&draft,id,text)) return 0;
    int used=1;
    data[0]='{';
    for(int i=1;i<P17_ACTION_LIMIT;i++) {
        if(!strcmp(draft.map[i].text,shortcuts[i].chord)) continue;
        int added=snprintf(data+used,sizeof(data)-used,"%s\"%s\":\"%s\"",
            used==1 ? "":",",shortcuts[i].name,draft.map[i].text);
        if(added<0 || added>(int)sizeof(data)-used-3) return 0;
        used+=added;
    }
    strcpy(data+used,"}\n");
    if(!pref_commit(path,data,n ? old:NULL)) return 0;
    bindings=draft;
    key_notice[0]=0;
    return 1;
}
