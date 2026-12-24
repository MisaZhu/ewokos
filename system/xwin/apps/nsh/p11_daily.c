/* Privileged operations stay with the native user process. No eval, script
 * paths or open handles cross the bridge. Only expose the active app's API. */
#include <quickjs.h>
#include "dpi.h"
#include <ewwl.h>
#include <ewoksys/klog.h>
#include <ewoksys/fsinfo.h>
#include <graph/graph_image.h>
#include <sys/stat.h>
#include <dirent.h>
#include <strings.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <ewoksys/proc.h>
#include <ewoksys/proto.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/vfs.h>
#include <sys/wait.h>
#include <time.h>
extern ewwl_t *p11_window(void);
extern int p11_toolbar_paste(void);
#define MAXPATH FS_FULL_NAME_MAX
#define MAXTEXT 65535
static char home[MAXPATH],message[160];
/* Independent optimistic-concurrency baselines for each open tab. */
enum { TAB_LIMIT=6 };
static struct { char path[MAXPATH]; char *original; } tabs[TAB_LIMIT];
static unsigned active;
static char *document;
static int changed,closing,waiting,visible,zoom;
static graph_t *image;
static int preview_dirty;
extern void p12_preview_closed(void);
static char paste[2048],requested_path[MAXPATH];
void p11_daily_document(const char *path) {
    memset(requested_path,0,sizeof(requested_path));
    if(strlen(path)<MAXPATH) strcpy(requested_path,path);
}
static int fonts_requested;
static int current[4]={-1,-1,-1,0};
static void status(const char *s) { snprintf(message,sizeof(message),"%s",s); }
static int previous_char(const char *s,int i) {
    if(i>0) --i;
    while(i>0 && (s[i]&192)==128) --i;
    return i;
}

#include "daily-pty.inc"

static void append(unsigned char ch) {
    if(ch==27) { escape=1; return; }
    if(escape) {
        if(escape==1 && ch=='[') escape=2;
        else if(escape==1 || ch>=64) escape=0;
        return;
    }
    if(ch==8) { used=previous_char(output,used); output[used]=0; return; }
    if(ch=='\t') ch=' ';
    if(ch<' ' && ch!='\n') return;
    if(used+1>=(int)sizeof(output)) {
        int cut=8192;
        while(cut<used && (output[cut]&0xc0)==0x80) cut++;
        memmove(output,output+cut,used-cut);
        used-=cut;
    }
    output[used++]=ch;
    output[used]=0;
}
static int private_input;
static int terminal_tick(const char *line) {
    if(slave<0) return 0;
    proto_t in,out;
    PF->init(&in);
    PF->init(&out);
    if(line) PF->add(&in,line,strlen(line));
    int ok=!dev_cntl_by_pid(driver,MASTER_IO,&in,&out);
    int n=0;
    const char *buf=proto_read(&out,&n);
    if(ok && buf && n>0) {
        if(!private_input) {
            for(int j=0;j<n;j++) append(buf[j]);
            updated=1;
        }
    } else if(child>0 && waitpid(child,NULL,WNOHANG)==child) {
        child=-1;
        klog("DAILY_SHELL_REAPED\n");
        terminal_close();
        exited=1;
    }
    PF->clear(&in);
    PF->clear(&out);
    return ok;
}
void p11_daily_finish(void) {
    for(int i=0;i<TAB_LIMIT;i++) {
        free(tabs[i].original);
        tabs[i].original=NULL;
    }
    free(document);
    document=NULL;
    if(image) graph_free(image);
    image=NULL;
    if(slave>=0) dev_cntl_by_pid(driver,MASTER_END,NULL,NULL);
    /* EOF lets an idle shell exit normally. Bound teardown for a long
     * foreground command. The kernel stops attached descendants when
     * the parent exits, without risking signalling an already reused pid. */
    for(int i=0;child>0 && i<50;i++) {
        int pid=waitpid(child,NULL,WNOHANG);
        if(pid==child) {
            child=-1;
            klog("DAILY_SHELL_REAPED\n");
            break;
        }
        if(pid<0 && errno!=EINTR) break;
        usleep(10000);
    }
    terminal_close();
}
int p11_daily_close(void) {
    if(changed) closing=1;
    return !changed;
}
int p11_daily_paste(const char *text) {
    if(!text) {
        waiting=0;
        paste[0]=0;
        return 0;
    }
    if(!waiting) return 0;
    waiting=0;
    snprintf(paste,sizeof(paste),"%s",text);
    return 1;
}
void p11_daily_settings(const ewwl_event_t *e) {
    current[0]=e->dark;
    current[1]=e->volume;
    current[2]=e->brightness;
    current[3]=e->brightness_control&1;
    if(e->brightness_control&2) fonts_requested=1;
}
int p11_daily_blit(graph_t *canvas,const ewwl_rect_t *damage,unsigned count,
                   int force,grect_t *area) {
    if(!image || !visible || !canvas) return 0;
    /* Match Page's compact breakpoint. No title above the 44 dp
     * toolbar on short tiles, so give the space back to the preview. */
    int top=canvas->h<dp(320) ? dp(64):dp(140),side=dp(12);
    int w=canvas->w,width=w-side*2,height=canvas->h-top-dp(16);
    if(height<1 || width<1) return 0;
    *area=(grect_t){side,top,width,height};
    if(dpi_active() && !force && !preview_dirty) {
        unsigned i=0;
        for(;i<count;i++) {
            const ewwl_rect_t *r=damage+i;
            if(r->x<side+width && r->x+r->w>side &&
               r->y<top+height && r->y+r->h>top) break;
        }
        if(i==count) return -1;
    }
    preview_dirty=0;
    /* NSH preserves undamaged pixels. Erase the previous native preview
     * before drawing a smaller one, matching the page background. */
    graph_fill_rect(canvas,side,top,width,height,canvas->buffer[0]);
    int sw=image->w,sh=image->h;
    int dw=width,dh=(int)((int64_t)width*sh/sw);
    if(dh>height) { dw=(int)((int64_t)height*sw/sh); dh=height; }
    dw=dw*zoom/100; dh=dh*zoom/100;
    int sx=0,sy=0;
    if(dw>width) { int crop=(int)((int64_t)sw*width/dw); sx=(sw-crop)/2; sw=crop; dw=width; }
    if(dh>height) { int crop=(int)((int64_t)sh*height/dh); sy=(sh-crop)/2; sh=crop; dh=height; }
    if(dw && dh && sw && sh)
        graph_blt_fit_cpu(image,sx,sy,sw,sh,canvas,(w-dw)/2,top+(height-dh)/2,dw,dh);
    return 1;
}

/* Preserve the native editor's readback, conflict and rollback checks. */
static int utf8(const unsigned char *s) {
    while(*s) {
        unsigned c=*s++;
        if(c<128) continue;
        if(c<0xc2 || c>0xf4 || (c==0xe0 && *s<0xa0) || (c==0xed && *s>=0xa0) ||
           (c==0xf0 && *s<0x90) || (c==0xf4 && *s>=0x90)) return 0;
        for(int n=c<224 ? 1:c<240 ? 2:3;n;n--) if((*s++&0xc0)!=0x80) return 0;
    }
    return 1;
}
static int load_text(const char *name,char *dest) {
    struct stat st;
    if(lstat(name,&st) || !S_ISREG(st.st_mode) || st.st_size<0 || st.st_size>MAXTEXT) return 0;
    int fd=open(name,O_RDONLY);
    if(fd<0) return 0;
    int n=0;
    while(n<st.st_size) {
        int got=read(fd,dest+n,st.st_size-n);
        if(got<=0) break;
        n+=got;
    }
    char extra;
    int ok=n==st.st_size && !read(fd,&extra,1);
    close(fd);
    dest[n]=0;
    return ok && !memchr(dest,0,n) && utf8((const unsigned char *)dest);
}
static int picture(const char *name) {
    const char *ext=strrchr(name,'.');
    return ext && (!strcasecmp(ext,".png") || !strcasecmp(ext,".jpg") || !strcasecmp(ext,".jpeg") ||
                   !strcasecmp(ext,".gif") || !strcasecmp(ext,".tga"));
}
static int write_all(int fd,const char *s) {
    int left=strlen(s);
    while(left) {
        int n=write(fd,s,left);
        if(n<=0) return 0;
        s+=n; left-=n;
    }
    return 1;
}
static int save(const char *name) {
    if(!*name || name[0]!='/') { status("Enter an absolute path"); return 0; }
    char *path=tabs[active].path,*original=tabs[active].original;
    int old=!strcmp(name,path);
    static char check[MAXTEXT+1];
    if(old && (!load_text(name,check) || strcmp(check,original))) {
        status("File changed on disk. Use Save as."); return 0;
    }
    int fd=open(name,O_WRONLY|(old ? O_TRUNC:O_CREAT|O_EXCL),0644);
    if(fd<0) { status("Cannot write or file already exists"); return 0; }
    int ok=write_all(fd,document);
    if(close(fd) || !ok || !load_text(name,check) || strcmp(check,document)) {
        if(old) {
            fd=open(name,O_WRONLY|O_TRUNC);
            if(fd>=0) { write_all(fd,original); close(fd); }
        }
        status("Save failed. Use Save as to keep your changes.");
        return 0;
    }
    strcpy(original,document);
    if(name!=path) strcpy(path,name);

    status("Saved and verified");
    klog("DAILY_SAVED verified=1\n");
    return 1;
}
/* Only record paths after a successful open/save. These are untrusted
 * suggestions, never commands or files to reopen automatically. */
static JSValue recent(JSContext *ctx,const char *add) {
    char file[MAXPATH];
    static char buf[MAXPATH*16+1];
    struct stat st;
    int len=snprintf(file,sizeof(file),"%s/.wlnsh-recent",home);
    if(len<1 || len>=MAXPATH) return JS_NULL;
    int create=lstat(file,&st)!=0;
    if(!create && (!S_ISREG(st.st_mode) || st.st_uid!=getuid() ||
                   (st.st_mode&077) || st.st_size<0 || st.st_size>=(int)sizeof(buf))) return JS_NULL;
    int n=0;
    if(!create) {
        int fd=open(file,O_RDONLY|O_NONBLOCK);
        if(fd<0) return JS_NULL;
        while(n<st.st_size) {
            int got=read(fd,buf+n,st.st_size-n);
            if(got<=0) break;
            n+=got;
        }
        close(fd);
        if(n!=st.st_size) return JS_NULL;
    }
    buf[n]=0;
    if(add && *add && (*add!='/' || strlen(add)>=MAXPATH || strpbrk(add,"\r\n"))) return JS_NULL;
    char *entries[16];
    int total=0;
    if(add && *add) entries[total++]=(char *)add;
    for(char *p=buf;total<16 && (!add || *add);) {
        char *end=strchr(p,'\n');
        if(!end) break;
        *end=0;
        if(*p=='/' && end-p<MAXPATH && (!add || strcmp(add,p)) &&
           utf8((unsigned char *)p)) entries[total++]=p;
        p=end+1;
    }
    if(!add) {
        JSValue a=JS_NewArray(ctx);
        for(int i=0;i<total;i++) JS_SetPropertyUint32(ctx,a,i,JS_NewString(ctx,entries[i]));
        return a;
    }
    int fd=open(file,O_WRONLY|O_NONBLOCK|(create?O_CREAT|O_EXCL:O_TRUNC),0600);
    if(fd<0) return JS_FALSE;
    int ok=1;
    for(int i=0;ok && i<total;i++) ok=write_all(fd,entries[i]) && write_all(fd,"\n");
    return JS_NewBool(ctx,!close(fd) && ok);
}
static JSValue files(JSContext *ctx,const char *op,const char *name,const char *value) {
    if(!strcmp(op,"tab")) {
        if(strlen(name)!=1 || *name<'0' || *name>='0'+TAB_LIMIT) return JS_FALSE;
        p11_daily_paste(NULL);
        active=*name-'0';
        klog("P18_TAB active=%d\n",active);
        return JS_TRUE;
    }
    if(!strcmp(op,"requested")) {
        if(!*requested_path)return JS_NULL;
        JSValue name=JS_NewString(ctx,requested_path);
        memset(requested_path,0,sizeof(requested_path));
        return name;
    }
    if(!strcmp(op,"recent")) return recent(ctx,NULL);
    if(!strcmp(op,"forget")) return recent(ctx,"");
    if(!strcmp(op,"home")) return JS_NewString(ctx,home);
    if(!strcmp(op,"zoom")) {
        int n=atoi(name);
        if(n>=25 && n<=400) {
            if(n!=zoom) preview_dirty=1;
            zoom=n;
        }
        if(dpi_active() && visible && n<=0 && image) {
            graph_free(image);
            image=NULL;
            p12_preview_closed();
        }
        visible=n>0;
        return JS_TRUE;
    }
    if(!strcmp(op,"blank")) {
        tabs[active].path[0]=0;
        return JS_TRUE;
    }
    if(*name!='/' || strlen(name)>=MAXPATH) return JS_NULL;
    if(!strcmp(op,"list")) {
        DIR *d=opendir(name);
        if(!d) return JS_NULL;
        JSValue a=JS_NewArray(ctx);
        struct dirent *e;
        unsigned i=0;
        while((e=readdir(d)) && i<4096) {
            if(*e->d_name=='.') continue;
            JSValue row=JS_NewObject(ctx);
            JS_SetPropertyStr(ctx,row,"name",JS_NewString(ctx,e->d_name));
            JS_SetPropertyStr(ctx,row,"dir",JS_NewBool(ctx,e->d_type==DT_DIR));
            JS_SetPropertyUint32(ctx,a,i++,row);
        }
        closedir(d);
        return a;
    }
    if(!strcmp(op,"mkdir")) return JS_NewBool(ctx,!mkdir(name,0750));
    if(!strcmp(op,"image")) {
        struct stat st;
        if(!picture(name) || lstat(name,&st) || !S_ISREG(st.st_mode) ||
           st.st_size<=0 || st.st_size>16*1024*1024) return JS_NULL;
        graph_t *next=graph_image_new(name);
        if(!next || next->w<=0 || next->h<=0) {
            if(next) graph_free(next);
            return JS_NULL;
        }
        if(image) graph_free(image);
        image=next;
        zoom=100; visible=1; preview_dirty=1;
        char dims[48];
        snprintf(dims,sizeof(dims),"%d x %d",image->w,image->h);
        recent(ctx,name);
        return JS_NewString(ctx,dims);
    }
    if(!tabs[active].original) tabs[active].original=malloc(MAXTEXT+1);
    char *original=tabs[active].original;
    if(!document) document=malloc(MAXTEXT+1);
    if(!original || !document) return JS_ThrowOutOfMemory(ctx);
    if(!strcmp(op,"read") && load_text(name,document)) {
        strcpy(original,document);
        strcpy(tabs[active].path,name);
        recent(ctx,name);
        return JS_NewString(ctx,document);
    }
    if(!strcmp(op,"save")) {
        if(strlen(value)>MAXTEXT || !utf8((const unsigned char*)value))
            return JS_NewString(ctx,"Maximum UTF-8 size is 65535 bytes");
        strcpy(document,value);
        if(!save(name)) return JS_NewString(ctx,message);
        recent(ctx,name);
        return JS_TRUE;
    }
    return JS_NULL;
}
#include "../ewwayd/dpi-prefs.h"
#include "../ewwayd/desktop-client.h"
#include "p25-settings.inc"
enum { DOCUMENTS,TERMINAL,SETTINGS,CALENDAR,NOTES };
static JSValue request(JSContext *ctx,int mode,const char *op,const char *arg,const char *value) {
    if(mode==SETTINGS) {
        if(!strcmp(op,"prefs")) return pref_query(ctx);
        if(!strcmp(op,"pref") || !strcmp(op,"shortcut") || !strcmp(op,"customize"))
            return pref_change(ctx,op,arg,value);
        if(!strcmp(op,"theme")) {
            unsigned action=!strcmp(arg,"preview") ? DESK_THEME_PREVIEW:
                !strcmp(arg,"apply") ? DESK_THEME_APPLY:
                !strcmp(arg,"cancel") ? DESK_THEME_CANCEL:
                !strcmp(arg,"reload") ? DESK_THEME_RELOAD:0;
            if(!action || strlen(value)!=1 || *value<'0' || *value>='0'+EW_THEME_COUNT) return JS_FALSE;
            int ok=desktop_action(action,*value-'0')==1;
            klog("P16_SETTINGS %s id=%s ok=%d\n",arg,value,ok);
            return JS_NewBool(ctx,ok);
        }
        if(dpi_active() && !strcmp(op,"dpi")) return JS_NewInt32(ctx,dpi_load());
        if(dpi_active() && !strcmp(op,"dpi-save")) {
            if(strlen(arg)!=4 || strspn(arg,"0123456789")!=4) return JS_FALSE;
            int code=atoi(arg),ok=dpi_save(code);
            klog("WL_DPI_SAVE requested=%d active=%d verified=%d\n",code,EW_DPI_STATE,ok);
            return JS_NewBool(ctx,ok);
        }
        if(!strcmp(op,"set")) {
            int k=atoi(arg),v=atoi(value);
            if(k<0 || k>2 || current[k]<0 || (k==2 && !current[3])) return JS_FALSE;
            return JS_NewBool(ctx,!ewwl_settings(p11_window(),k,v));
        }
        if(!strcmp(op,"query")) ewwl_settings(p11_window(),-1,0);
        JSValue a=JS_NewArray(ctx);
        for(int i=0;i<4;i++) JS_SetPropertyUint32(ctx,a,i,JS_NewInt32(ctx,current[i]));
        if(fonts_requested && !strcmp(op,"query")) {
            fonts_requested=0;
            JS_SetPropertyUint32(ctx,a,4,JS_TRUE);
        }
        return a;
    }
    if(mode==CALENDAR) {
        proto_t out;
        PF->init(&out);
        time_t stamp=0;
        if(!dev_cntl("/dev/time",0,NULL,&out) && !proto_read_int(&out))
            stamp=proto_read_int(&out);
        PF->clear(&out);
        struct tm now;
        if(stamp<=0 || !localtime_r(&stamp,&now)) return JS_NULL;
        return JS_NewInt32(ctx,(1900+now.tm_year)*10000+100*(1+now.tm_mon)+now.tm_mday);
    }
    if(!strcmp(op,"copy")) return JS_NewBool(ctx,strlen(arg)<=2047 && !ewwl_copy(p11_window(),arg));
    if(!strcmp(op,"paste")) {
        waiting=!p11_toolbar_paste();
        return JS_NewBool(ctx,waiting);
    }
    if(!strcmp(op,"take")) {
        if(!*paste) return JS_NULL;
        JSValue s=JS_NewString(ctx,paste);
        *paste=0;
        return s;
    }
    if(mode==TERMINAL) {
        if(!strcmp(op,"start") && child<0 && !exited) {
            terminal_start(atoi(arg),atoi(value));
            return JS_NewBool(ctx,child>0);
        }
        if(!strcmp(op,"resize")) return JS_NewBool(ctx,resize_pty(atoi(arg),atoi(value)));
        if(!strcmp(op,"run")) {
            if(strlen(arg)>1023 || strpbrk(arg,"\r\n")) return JS_FALSE;
            char line[1025];
            snprintf(line,sizeof(line),"%s\n",arg);
            return JS_NewBool(ctx,terminal_tick(line));
        }
        if(!strcmp(op,"send") && strlen(arg)<=1024) return JS_NewBool(ctx,terminal_tick(arg));
        if(!strcmp(op,"private")) {
            /* A raw shell can echo even when ECHO is disabled. Discard
             * output, including queued echo, while the user opts out. */
            if(private_input) for(int i=0;i<4;i++) terminal_tick(NULL);
            private_input=*arg=='1';
            used=escape=0;
            memset(output,0,sizeof(output));
            return JS_TRUE;
        }
        if(!strcmp(op,"clear")) { used=0; *output=0; updated=1; }
        terminal_tick(NULL);
        if(exited || *message) return JS_FALSE;
        if(!updated) return JS_NULL;
        updated=0;
        return JS_NewString(ctx,output);
    }
    if(mode==DOCUMENTS) {
        if(!strcmp(op,"dirty")) {
            changed=*arg=='1';
            ewwl_confirm_close(p11_window(),changed);
            return JS_TRUE;
        }
        if(!strcmp(op,"close")) {
            int n=closing; closing=0;
            return JS_NewBool(ctx,n);
        }
        return files(ctx,op,arg,value);
    }
    return JS_NULL;
}
static JSValue daily(JSContext *ctx,JSValueConst self,int argc,JSValueConst *argv,int mode) {
    (void)self;
    const char *args[3]={"","",""};
    int n=0;
    JSValue result=JS_EXCEPTION;
    for(;n<argc && n<3;n++) {
        size_t len;
        const char *s=JS_ToCStringLen(ctx,&len,argv[n]);
        if(!s) goto done;
        if(len!=strlen(s)) {
            JS_FreeCString(ctx,s);
            result=JS_ThrowTypeError(ctx,"Unexpected NUL");
            goto done;
        }
        args[n]=s;
    }
    result=request(ctx,mode,args[0],args[1],args[2]);
done:
    while(n) JS_FreeCString(ctx,args[--n]);
    return result;
}
void p11_daily_install(JSContext *ctx,JSValueConst global,const char *key) {
    if(!key) return;
    int mode;
    if(!strcmp(key,"files") || !strcmp(key,"editor") || !strcmp(key,"images")) mode=DOCUMENTS;
    else if(!strcmp(key,"terminal")) mode=TERMINAL;
    else if(!strcmp(key,"settings")) mode=SETTINGS;
    else if(!strcmp(key,"calendar")) mode=CALENDAR;
    else if(!strcmp(key,"notes")) mode=NOTES;
    else return;
    const char *h=getenv("HOME");
    snprintf(home,sizeof(home),"%s",h && *h=='/' ? h:"/home/misa");
    JS_SetPropertyStr(ctx,global,"nativeDaily",JS_NewCFunctionMagic(ctx,daily,"nativeDaily",0,JS_CFUNC_generic_magic,mode));
}
