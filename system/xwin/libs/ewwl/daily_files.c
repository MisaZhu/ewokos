/* Files opens a document in the same window. Back retains the directory
 * and never silently discards a dirty document. */
#include "daily.h"
#include "../../apps/ewwayd/theme-ink.h"
#include <graph/graph_image.h>
#include <dirent.h>
#include <strings.h>

static char directory[MAXPATH],path[MAXPATH],entry[MAXPATH];
static char document[MAXTEXT+1],original[MAXTEXT+1];
static int cursor,changed,select_all,exists,modal,back,zoom=100;
static graph_t *image;
static struct record { char name[FS_NODE_NAME_MAX]; int folder; } *list;
static int count,offset,limit,position;
static int starts[MAXTEXT+2],lines;

static int compare(const void *x,const void *y) {
    const struct record *a=x,*b=y;
    if(a->folder!=b->folder) return b->folder-a->folder;
    return strcmp(a->name,b->name);
}
static int join(char *out,const char *dir,const char *name) {
    int n=snprintf(out,MAXPATH,"%s%s%s",dir,!strcmp(dir,"/") ? "":"/",name);
    if(n<0 || n>=MAXPATH) { status("Path too long"); return 0; }
    return 1;
}
static void scan(const char *dir) {
    if(!dir || strlen(dir)>=MAXPATH) { status("Path too long"); return; }
    DIR *d=opendir(dir);
    if(!d) { status("Cannot read this folder"); return; }
    struct record *fresh=calloc(d->num+1,sizeof(*fresh));
    if(!fresh) { closedir(d); status("Not enough memory"); return; }
    struct dirent *e;
    count=offset=0;
    while((e=readdir(d)) && count<(int)d->num) {
        if(e->d_name[0]=='.') continue;
        snprintf(fresh[count].name,sizeof(fresh[count].name),"%s",e->d_name);
        fresh[count++].folder=e->d_type==DT_DIR;
    }
    closedir(d);
    qsort(fresh,count,sizeof(*fresh),compare);
    free(list);
    list=fresh;
    if(dir!=directory) strcpy(directory,dir);
    ui.view=FILES;
    field(NONE);
    status("");
    klog("DAILY_FILES count=%d\n",count);
}
static void parent(char *dir) {
    char *p=strrchr(dir,'/');
    if(p) p[p==dir]=0;
}

/* Only edit complete regular UTF-8 files. A short read or a stale snapshot
 * must never result in writing a partial file back over a newer version. */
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
static void load(const char *name,int create) {
    if(!name || name[0]!='/' || strlen(name)>=MAXPATH) { status("Enter an absolute path"); return; }
    struct stat st;
    int missing=lstat(name,&st)!=0;
    if(!missing && S_ISDIR(st.st_mode)) { scan(name); return; }
    if(!missing && !S_ISREG(st.st_mode)) { status("Not a regular file"); return; }
    if(picture(name) || ui.app==IMAGES) {
        if(missing || st.st_size>16*1024*1024 || !picture(name)) {
            status("Select a supported PNG, JPEG, GIF or TGA image"); return;
        }
        graph_t *next=graph_image_new(name);
        if(!next || next->w<=0 || next->h<=0) {
            if(next) graph_free(next);
            status("Cannot decode image"); return;
        }
        if(image) graph_free(image);
        image=next;
        zoom=100;
        ui.view=IMAGES;
        field(NONE);
        klog("DAILY_IMAGE %dx%d\n",image->w,image->h);
    } else {
        if(missing && !create) { status("File not found"); return; }
        if(!missing && !load_text(name,original)) {
            status("Expected a readable UTF-8 file up to 65,535 bytes"); return;
        }
        if(missing) *original=0;
        strcpy(document,original);
        cursor=strlen(document);
        changed=select_all=0;
        exists=!missing;
        ui.view=EDITOR;
        field(BODY);
        klog("DAILY_EDITOR loaded=%d\n",exists);
    }
    strcpy(path,name);
    ui.scroll=0;
    status("");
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
    int old=exists && !strcmp(name,path);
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
    exists=1; changed=0;
    status("Saved and verified");
    klog("DAILY_SAVED verified=1\n");
    return 1;
}
static void edit(const char *s) {
    if(!utf8((const unsigned char*)s)) { status("Invalid UTF-8"); return; }
    int n=strlen(s),size=select_all ? 0:strlen(document);
    if(size+n>MAXTEXT) { status("Document is full"); return; }
    if(select_all) { cursor=select_all=0; document[0]=0; }
    memmove(document+cursor+n,document+cursor,size-cursor+1);
    memcpy(document+cursor,s,n);
    cursor+=n;
    changed=strcmp(document,original)!=0;
    ui.scroll=-1;
    status("");
}
static int rows(void) { return (ui.g->h-146)/24; }
static int span(int i) { return advance(document+i); }
static void wrap(void) {
    int col=0;
    lines=1; position=0;
    for(int i=0;document[i];i=next_char(document,i)) {
        if(document[i]=='\n') { starts[lines++]=i+1; col=0; }
        else {
            int width=span(i);
            if(col+width>ui.g->w-54) { starts[lines++]=i; col=0; }
            col+=width;
        }
    }
    starts[lines]=strlen(document);
    while(position+1<lines && starts[position+1]<=cursor) position++;
    if(ui.scroll<0) ui.scroll=position-rows()+1;
    if(ui.scroll>lines-rows()) ui.scroll=lines-rows();
    if(ui.scroll<0) ui.scroll=0;
}
static void editor(int w,int h) {
    button(SAVE,12,10,72,"Save",GREEN);
    button(SAVE_AS,90,10,86,"Save as",BLUE);
    button(ALL,182,10,66,"All",SHADE);
    button(COPY,254,10,68,"Copy",SHADE);
    button(PASTE,328,10,72,"Paste",SHADE);
    if(w>=554) {
        button(PAGE_UP,w-140,10,60,"Up",SHADE);
        button(PAGE_DOWN,w-74,10,60,"Down",SHADE);
    }
    box(12,100,w-24,h-138,select_all ? daily_theme.selection:daily_theme.editor_bg);
    hit(EDIT,12,100,w-24,h-138);
    wrap();
    for(int l=ui.scroll;l<lines && l<ui.scroll+rows();l++) {
        int x=24,y=106+(l-ui.scroll)*24,end=starts[l+1];
        if(end>starts[l] && document[end-1]=='\n') end--;
        for(int i=starts[l];i<end;) {
            if(i==cursor && !select_all) graph_fill_rect(ui.g,x-1,y,2,22,daily_theme.focus);
            int next=next_char(document,i);
            int width=span(i);
            if(document[i]!='\r' && document[i]!='\t') {
                char old=document[next];
                document[next]=0;
                label(x,y,width+3,16,select_all ? ew_selection_ink(&daily_theme):daily_theme.editor_fg,document+i);
                document[next]=old;
            }
            x+=width;
            i=next;
        }
        if(cursor==end && !select_all && (l==position)) graph_fill_rect(ui.g,x-1,y,2,22,daily_theme.focus);
    }
    char text[88];
    snprintf(text,sizeof(text),"%s    /    Line %d of %d    /    %u bytes",changed ? "Unsaved":
             exists ? "UTF-8":"New document",position+1,lines,(unsigned)strlen(document));
    footer(text);
}
void files_click(int x,int y) {
    if(modal || ui.view!=EDITOR || !ui.g) return;
    /* A burst of edits may precede this click within a single frame. */
    wrap();
    int l=ui.scroll+(y-106)/24;
    if(l>=lines) l=lines-1;
    if(l<0) l=0;
    cursor=starts[l];
    int left=24;
    while(cursor<starts[l+1] && document[cursor]!='\n' && left+span(cursor)/2<x) {
        left+=span(cursor);
        cursor=next_char(document,cursor);
    }
    select_all=0;
    field(BODY);
}
static void browser(int w,int h) {
    button(UP,12,10,58,"Up",BLUE);
    button(HOME,76,10,72,"Home",SHADE);
    button(ROOT,154,10,52,"/",SHADE);
    button(NEW,212,10,76,"New",GREEN);
    button(FOLDER,294,10,84,"Folder",SHADE);
    if(w>=636) {
        button(DESKTOP,384,10,122,"Wallpapers",SHADE);
        button(REFRESH,w-122,10,108,"Refresh",SHADE);
    }
    limit=(h-143)/48;
    if(limit<1) limit=1;
    if(offset>count-limit) offset=count-limit;
    if(offset<0) offset=0;
    for(int i=offset;i<count && i<offset+limit;i++) {
        int y=102+48*(i-offset);
        box(12,y,w-24,44,WHITE);
        hit(ROW+i,12,y,w-24,44);
        label(24,y+11,76,14,list[i].folder ? daily_theme.focus:INK,
              list[i].folder ? "Folder":picture(list[i].name) ? "Image":"File");
        label(104,y+10,w-148,17,INK,list[i].name);
        label(w-40,y+10,16,17,MUTED,">");
    }
    if(!count) label(24,123,w-50,17,MUTED,"Empty folder. Create a file or browse Home.");
    char summary[96];
    snprintf(summary,sizeof(summary),"%d visible items    /    %d to %d",count,
             count ? offset+1:0,offset+limit<count ? offset+limit:count);
    label(16,h-29,w-210,14,MUTED,*ui.message ? ui.message:summary);
    button(PAGE_UP,w-184,h-43,82,"Prev",SHADE);
    button(PAGE_DOWN,w-96,h-43,82,"Next",SHADE);
}
static void viewer(int w,int h) {
    button(SMALLER,12,10,60,"-",SHADE);
    button(FIT,78,10,80,"Fit",BLUE);
    button(LARGER,164,10,60,"+",SHADE);
    button(OPEN,230,10,90,"Browse",SHADE);
    int width=w-24,height=h-140;
    box(12,100,width,height,NAVY);
    if(!image) { footer("Browse to open an image"); return; }
    int sw=image->w,sh=image->h;
    int dw=width,dh=(int)((int64_t)width*sh/sw);
    if(dh>height) { dw=(int)((int64_t)height*sw/sh); dh=height; }
    dw=dw*zoom/100; dh=dh*zoom/100;
    int sx=0,sy=0;
    if(dw>width) { int crop=(int)((int64_t)sw*width/dw); sx=(sw-crop)/2; sw=crop; dw=width; }
    if(dh>height) { int crop=(int)((int64_t)sh*height/dh); sy=(sh-crop)/2; sh=crop; dh=height; }
    if(dw && dh && sw && sh)
        graph_blt_fit_cpu(image,sx,sy,sw,sh,ui.g,(w-dw)/2,100+(height-dh)/2,dw,dh);
    char text[80];
    snprintf(text,sizeof(text),"%d x %d    /    %d%% of fit",image->w,image->h,zoom);
    footer(text);
}
void files_paint(void) {
    int w=ui.g->w,h=ui.g->h;
    if(ui.view==FILES) browser(w,h);
    else if(ui.view==IMAGES) viewer(w,h);
    else editor(w,h);
    button(BACK,12,55,76,ui.view==FILES ? "Close":"Back",SHADE);
    box(94,55,w-106,38,WHITE);
    hit(ADDRESS,94,55,w-106,38);
    label(106,63,w-135,16,INK,ui.view==FILES ? directory:path);
    if(!modal) return;
    box(8,46,w-16,170,NAVY);
    if(modal==DISCARD) {
        label(24,70,w-50,17,daily_theme.terminal_fg,"Discard unsaved changes?");
        button(DISCARD,20,130,114,"Discard",RED);
        button(CANCEL,142,130,116,"Cancel",BLUE);
    } else {
        label(24,60,w-50,16,daily_theme.terminal_fg,modal==SAVE_AS ? "Save as (new path)":modal==FOLDER ?
              "New folder name":modal==NEW ? "New file name":"Open absolute path");
        box(20,92,w-40,42,WHITE);
        label(30,102,w-62,17,INK,*entry ? tail_text(entry,w-62):"Type here");
        button(ACCEPT,20,148,100,"OK",GREEN);
        button(CANCEL,126,148,100,"Cancel",SHADE);
        button(SLASH,232,148,54,"/",SHADE);
        button(CLEAR,292,148,80,"Clear",SHADE);
    }
    if(*ui.message) label(20,190,w-50,14,daily_theme.terminal_fg,ui.message);
}
void files_scroll(int n) {
    if(modal) return;
    if(ui.view==FILES) offset+=n;
    else if(ui.view==EDITOR) { ui.scroll+=n; if(ui.scroll<0) ui.scroll=0; }
    else files_action(n>0 ? SMALLER:LARGER);
}
static void dismiss(void) {
    modal=0;
    field(ui.view==EDITOR ? BODY:NONE);
}
static void leave(int go_back) {
    if(ui.view==EDITOR && changed) {
        modal=DISCARD; back=go_back; field(NONE); return;
    }
    if(go_back && ui.view!=FILES) {
        if(image) { graph_free(image); image=NULL; }
        scan(directory);
    } else ui.quitting=1;
}
static void accept(void) {
    if(!*entry) return;
    if(modal==ADDRESS) {
        int before=ui.view;
        status("");
        load(entry,0);
        if(!*ui.message || ui.view!=before) dismiss();
    } else if(modal==SAVE_AS) {
        if(save(entry)) dismiss();
    } else {
        char name[MAXPATH];
        if(strchr(entry,'/') || *entry=='.') { status("Choose a visible name without /"); return; }
        if(!join(name,directory,entry)) return;
        if(modal==FOLDER) {
            if(mkdir(name,0750)) { status("Cannot create folder"); return; }
        } else {
            int fd=open(name,O_CREAT|O_EXCL|O_WRONLY,0644);
            if(fd<0) { status("Cannot create file"); return; }
            close(fd);
        }
        int open_file=modal==NEW;
        dismiss();
        scan(directory);
        if(open_file) load(name,0);
    }
}
void files_action(int id) {
    ui.dirty=1;
    if(id==0) { leave(0); return; }
    if(modal) {
        if(id==CANCEL) { status(""); dismiss(); }
        else if(modal==DISCARD) {
            if(id==DISCARD) { changed=0; dismiss(); leave(back); }
        } else if(id==ACCEPT) accept();
        else if(id==CLEAR) *entry=0;
        else if(id==SLASH) files_text("/");
        return;
    }
    if(id==BACK) leave(1);
    if(id==UP) { char p[MAXPATH]; strcpy(p,directory); parent(p); scan(p); }
    if(id==ROOT) scan("/");
    if(id==HOME) scan(ui.home);
    if(id==DESKTOP || id==OPEN) scan("/usr/system/images/wallpapers");
    if(id==REFRESH) scan(directory);
    if(id==NEW || id==FOLDER || id==ADDRESS || id==SAVE_AS) {
        if(changed && id==ADDRESS) { status("Save your changes before opening another file"); return; }
        modal=id;
        *entry=0;
        if(id==SAVE_AS || id==ADDRESS) join(entry,directory,"");
        status("");
        field(id==ADDRESS || id==SAVE_AS ? PATH_ENTRY:NAME);
    }
    if(id>=ROW && id-ROW<count) {
        char file[MAXPATH];
        if(join(file,directory,list[id-ROW].name)) load(file,0);
    }
    if(id==SAVE) save(path);
    if(id==COPY) status(strlen(document)>2047 ? "Clipboard limit is 2047 bytes":
                        ewwl_copy(ui.window,document) ? "Cannot copy":"Document copied");
    if(id==PASTE) ewwl_paste(ui.window);
    if(id==ALL) select_all=1;
    if(id==PAGE_UP || id==PAGE_DOWN)
        files_scroll((id==PAGE_UP ? -1:1)*(ui.view==FILES ? limit:rows()));
    if(id==FIT || id==LARGER || id==SMALLER) {
        if(id==FIT) zoom=100;
        if(id==LARGER && zoom<400) zoom+=25;
        if(id==SMALLER && zoom>25) zoom-=25;
        klog("DAILY_ZOOM %d\n",zoom);
    }
}
void files_text(const char *s) {
    if(ui.field==BODY) edit(s);
    else if(ui.field!=NONE && strlen(entry)+strlen(s)<sizeof(entry) && !strpbrk(s,"\r\n")) {
        strcat(entry,s); ui.dirty=1;
    }
}
void files_key(int code,int mods) {
    ui.dirty=1;
    if(code==1) {
        if(modal) files_action(CANCEL); else leave(0);
        return;
    }
    if(modal) {
        if(code==14) entry[previous_char(entry,strlen(entry))]=0;
        if(code==28 && modal!=DISCARD) files_action(ACCEPT);
        return;
    }
    if(ui.view!=EDITOR) {
        if(code==14) files_action(ui.view==FILES ? UP:BACK);
        if(code==103 || code==108) files_scroll(code==103 ? -1:1);
        return;
    }
    if(mods&EWWL_CTRL) {
        if(code==31) files_action(SAVE);
        if(code==30) files_action(ALL);
        if(code==46) files_action(COPY);
        if(code==47) files_action(PASTE);
        return;
    }
    if(code==28 || code==96) edit("\n");
    if(code==14 || code==111) {
        if(select_all) { edit(""); return; }
        int start=code==14 ? previous_char(document,cursor):cursor;
        int end=code==14 ? cursor:next_char(document,cursor);
        memmove(document+start,document+end,strlen(document+end)+1);
        cursor=start; edit("");
    }
    if(code==105 || code==106 || code==102 || code==107) {
        cursor=code==105 ? previous_char(document,cursor):code==106 ?
            next_char(document,cursor):code==102 ? 0:(int)strlen(document);
        select_all=0; ui.scroll=-1;
    }
    if(code==103 || code==108) files_scroll(code==103 ? -1:1);
}
void files_init(const char *name) {
    strcpy(directory,ui.home);
    if(ui.app==FILES) scan(name ? name:directory);
    else if(ui.app==EDITOR) {
        char file[MAXPATH];
        if(!name && join(file,ui.home,"Notes.txt")) name=file;
        load(name,1);
        if(!*path) scan(ui.home);
    } else {
        load(name ? name:"/usr/system/images/wallpapers/ewok-endor.png",0);
        if(!image) load("/usr/x/themes/misawm/xwm/dawn.png",0);
        if(!image) scan("/usr/system/images/wallpapers");
    }
}
void files_finish(void) {
    free(list);
    if(image) graph_free(image);
}
