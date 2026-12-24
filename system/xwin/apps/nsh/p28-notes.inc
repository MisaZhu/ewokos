/* Notes can only address numbered records below the session owner's
 * private directory. Two alternating copies protect the previous version
 * during a short write. VFS rename is a copy, not an atomic replacement. */
enum { NOTE_LIMIT=64, NOTE_HEADER=24 };
typedef struct { uint32_t generation, fingerprint; int state; } note_version;
typedef struct {
    note_version versions[2];
    int live;
} note_entry;
static note_entry notes[NOTE_LIMIT];
static uint32_t note_revision;
static char note_root[MAXPATH];
static int note_ready;
static uint32_t note_hash(const char *text) {
    uint32_t hash=2166136261u;
    while(*text)hash=(hash^(unsigned char)*text++)*16777619u;
    return hash;
}
static int note_dir(int create) {
    session_info_t user;
    uid_t uid=getuid();
    if(uid<=1 || session_get_by_uid(uid,&user) || user.uid!=uid ||
       !memchr(user.home,0,sizeof(user.home)) || user.home[0]!='/')return 0;
    struct stat st;
    int n=snprintf(note_root,sizeof(note_root),"%s/.ewnotes",user.home);
    if(n<=0 || n+10>=MAXPATH || lstat(user.home,&st) || !S_ISDIR(st.st_mode) ||
       st.st_uid!=uid)return 0;
    if(lstat(note_root,&st)) {
        if(errno!=ENOENT || !create || mkdir(note_root,0700) || lstat(note_root,&st))return 0;
    }
    return S_ISDIR(st.st_mode) && st.st_uid==uid && !(st.st_mode&077);
}
static void note_path(char *path,int slot,int side) {
    strcpy(path,note_root);
    size_t n=strlen(path);
    snprintf(path+n,MAXPATH-n,"/%02d.%c",slot,'a'+side);
}
static int note_hex(const char *p,uint32_t *out) {
    uint32_t v=0;
    for(int i=0;i<8;i++) {
        unsigned c=(unsigned char)p[i];
        if(c>='0' && c<='9')v=v*16+c-'0';
        else if(c>='a' && c<='f')v=v*16+10+c-'a';
        else return 0;
    }
    *out=v;
    return 1;
}
static void note_header(char *buf,uint32_t revision,uint32_t hash) {
    snprintf(buf,NOTE_HEADER+1,"EWNT1 %08x %08x\n",revision,hash);
}
/* State 0 missing, 1 verified, 2 damaged, -1 inaccessible or unsafe.
 * Include the actual bytes of damaged records in conflict detection. */
static note_version note_read(int slot,int side,char *buf) {
    char path[MAXPATH];
    note_path(path,slot,side);
    note_version v={.state=-1};
    struct stat st;
    if(lstat(path,&st)) {
        if(errno==ENOENT)v.state=0;
        return v;
    }
    if(!S_ISREG(st.st_mode) || st.st_uid!=getuid() || (st.st_mode&077) ||
       st.st_size<0 || st.st_size>MAXTEXT+NOTE_HEADER)return v;
    int fd=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);
    if(fd<0)return v;
    int offset=0;
    while(offset<st.st_size) {
        int n=read(fd,buf+offset,st.st_size-offset);
        if(n<=0)break;
        offset+=n;
    }
    char extra;
    int ok=offset==st.st_size && !read(fd,&extra,1);
    if(close(fd) || !ok || memchr(buf,0,offset))return v;
    buf[offset]=0;
    v.fingerprint=note_hash(buf);
    v.state=2;
    uint32_t rev,hash;
    if(offset>=NOTE_HEADER && !memcmp(buf,"EWNT1 ",6) && buf[14]==' ' &&
       buf[23]=='\n' && note_hex(buf+6,&rev) && rev && note_hex(buf+15,&hash) &&
       note_hash(buf+NOTE_HEADER)==hash && utf8((unsigned char*)buf+NOTE_HEADER)) {
        v.state=1;
        v.generation=rev;
    }
    return v;
}
static int note_current(note_entry *item) {
    return item->versions[1].generation>item->versions[0].generation;
}
#ifndef P28_STORAGE_TEST
static JSValue notes_load(JSContext *ctx) {
    if(!note_dir(1))return JS_NULL;
    char *buf=malloc(MAXTEXT+NOTE_HEADER+1);
    if(!buf)return JS_ThrowOutOfMemory(ctx);
    JSValue list=JS_NewArray(ctx);
    if(JS_IsException(list)) { free(buf);return list; }
    int count=0,damaged=0;
    note_revision=0;
    for(int i=0;i<NOTE_LIMIT;i++) {
        note_entry *item=notes+i;
        for(int s=0;s<2;s++) {
            item->versions[s]=note_read(i,s,buf);
            int state=item->versions[s].state;
            if(state!=0 && state!=1)damaged++;
        }
        item->live=note_current(item);
        note_version *v=item->versions+item->live;
        if(v->state!=1)continue;
        if(v->generation>note_revision)note_revision=v->generation;
        if(!item->live) {
            note_version check=note_read(i,0,buf);
            if(check.state!=1 || check.fingerprint!=v->fingerprint) { damaged++;continue; }
        }
        JSValue row=JS_NewObject(ctx);
        JS_SetPropertyStr(ctx,row,"id",JS_NewInt32(ctx,i));
        JS_SetPropertyStr(ctx,row,"rev",JS_NewUint32(ctx,v->generation));
        JS_SetPropertyStr(ctx,row,"text",JS_NewString(ctx,buf+NOTE_HEADER));
        JS_SetPropertyUint32(ctx,list,count++,row);
    }
    free(buf);
    note_ready=1;
    JS_SetPropertyStr(ctx,list,"damaged",JS_NewInt32(ctx,damaged));
    klog("P28_NOTES loaded=%d damaged=%d\n",count,damaged);
    return list;
}
#endif
static int note_matches(int slot,int side,char *buf) {
    note_version old=notes[slot].versions[side],now=note_read(slot,side,buf);
    return now.state>=0 && now.state==old.state && now.fingerprint==old.fingerprint &&
           now.generation==old.generation;
}
static int note_erase(int slot) {
    if(!note_ready || slot<0 || slot>=NOTE_LIMIT || !note_dir(0))return -1;
    note_entry *item=notes+slot;
    if(item->versions[item->live].state!=1)return -1;
    char *buf=malloc(MAXTEXT+NOTE_HEADER+1);
    if(!buf)return -1;
    int result=-2;
    if(!note_matches(slot,0,buf) || !note_matches(slot,1,buf))goto done;
    /* Remove the fallback first. A failed erase must leave the live
     * generation readable. Repeat the check just before each unlink. */
    for(int i=0;i<2;i++) {
        int side=i?item->live:1-item->live;
        if(!item->versions[side].state)continue;
        if(!note_matches(slot,side,buf))goto done;
        char path[MAXPATH];
        note_path(path,slot,side);
        if(unlink(path)) { result=-1;goto done; }
        item->versions[side]=(note_version){0};
    }
    result=slot;
    klog("P28_NOTE removed=%d\n",slot);
done:
    free(buf);
    return result;
}
static int note_write(int slot,const char *text) {
    if(!note_ready || !note_dir(0) || note_revision==UINT32_MAX)return -1;
    if(strlen(text)>MAXTEXT || !utf8((const unsigned char *)text))return -4;
    if(slot>=NOTE_LIMIT)return -1;
    char *buf=malloc(MAXTEXT+NOTE_HEADER+1);
    if(!buf)return -1;
    if(slot<0) {
        /* Another Notes process can have claimed a blank slot since
         * startup. Do not let that block Save copy on every retry. */
        for(slot=0;slot<NOTE_LIMIT;slot++)
            if(!notes[slot].versions[0].state && !notes[slot].versions[1].state &&
               note_matches(slot,0,buf) && note_matches(slot,1,buf))break;
        if(slot==NOTE_LIMIT) { free(buf);return -3; }
    }
    note_entry *item=notes+slot;
    int result=-1;
    for(int s=0;s<2;s++) {
        if(!note_matches(slot,s,buf)) {result=-2;goto done;}
    }
    int side=item->versions[item->live].state==1 ? 1-item->live:0;
    char path[MAXPATH],header[NOTE_HEADER+1];
    note_path(path,slot,side);
    note_header(header,note_revision+1,note_hash(text));
    int fd=open(path,O_WRONLY|O_NOFOLLOW|O_NONBLOCK|
                (item->versions[side].state ? O_TRUNC:O_CREAT|O_EXCL),0600);
    if(fd<0)goto done;
    int ok=write_all(fd,header) && write_all(fd,text);
    if(close(fd) || !ok)goto done;
    note_version check=note_read(slot,side,buf);
    if(check.state!=1 || memcmp(buf,header,NOTE_HEADER) || strcmp(buf+NOTE_HEADER,text))goto done;
    item->versions[side]=check;
    item->live=side;
    note_revision++;
    result=slot;
    klog("P28_NOTE saved=%d revision=%u verified=1\n",slot,note_revision);
done:
    free(buf);
    return result;
}
#ifndef P28_STORAGE_TEST
static JSValue note_request(JSContext *ctx,const char *op,const char *arg,const char *value) {
    if(!strcmp(op,"library"))return notes_load(ctx);
    if(!strcmp(op,"store") || !strcmp(op,"erase")) {
        int slot=-1;
        if(strcmp(arg,"new")) {
            if(!*arg || strlen(arg)>2 || strspn(arg,"0123456789")!=strlen(arg))return JS_FALSE;
            slot=atoi(arg);
            if(slot>=NOTE_LIMIT || notes[slot].versions[notes[slot].live].state!=1)return JS_FALSE;
        }
        return JS_NewInt32(ctx,!strcmp(op,"erase")?note_erase(slot):note_write(slot,value));
    }
    return JS_NULL;
}
#endif
