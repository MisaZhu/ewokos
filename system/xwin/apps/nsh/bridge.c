#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ewoksys/fsinfo.h>
#include <quickjs.h>
#include "nsh.h"
#include "rust/layout.h"

void register_widgets(JSContext *,JSValueConst);
void widgets_window(int id, int event);
void register_desktop(JSContext *,JSValueConst);
void register_process(JSContext *,JSValueConst);
void register_sound(JSContext *,JSValueConst);
void register_web(JSContext *,JSValueConst);
void close_web(void);
void register_standard(JSContext *,JSValueConst,const char *);
static JSRuntime *rt;
static JSContext *ctx;
static JSValue video_info(JSContext *c, JSValueConst self, int argc, JSValueConst *argv) {
    if(argc!=1)return JS_NULL;
    const char *src=JS_ToCString(c,argv[0]);
    if(!src)return JS_EXCEPTION;
    int dimensions[2];
    int ms=nsh_video_info(src,dimensions);
    JS_FreeCString(c,src);
    if(!ms)return JS_NULL;
    JSValue meta=JS_NewObject(c);
    JS_SetPropertyStr(c,meta,"duration",JS_NewFloat64(c,ms/1000.0));
    JS_SetPropertyStr(c,meta,"width",JS_NewInt32(c,dimensions[0]));
    JS_SetPropertyStr(c,meta,"height",JS_NewInt32(c,dimensions[1]));
    return meta;
}

static JSValue draw_video(JSContext *c, JSValueConst self, int argc, JSValueConst *argv) {
    int v[6];
    if (argc != 6) return JS_ThrowTypeError(c,"expected video index and rectangle");
    for (int i=0; i<6; ++i) {
        if (JS_ToInt32(c,&v[i],argv[i])) return JS_EXCEPTION;
        if (i && (v[i] < -32768 || v[i] > 32767)) return JS_FALSE;
    }
    return JS_NewBool(c,nsh_video_frame(v[0],v[1],v[2],v[3],v[4],v[5]));
}

static int failed;
static int budget;
static int testing;
static const char *demo;
static int pending, passes, gallery;
void nsh_set_demo(const char *name) { gallery=1; demo=name ? name : getenv("NSH_GALLERY_DEMO"); if (!demo) demo="Switch"; }
int nsh_needs_render(void) { return pending; }


/* QuickJS polls the callback every few thousand instructions. Bound
 * user scripts and promise chains independently of the guest clock. */
static int interrupt(JSRuntime *runtime, void *opaque) {
    return --budget <= 0;
}


static JSValue native_call(JSContext *c, JSValueConst self, int argc, JSValueConst *argv, int op) {
    static const int arity[] = {29,2,1,6,5,2,0,1,4,6,1};
    if (argc != arity[op]) return JS_ThrowTypeError(c,"wrong native argument count");
    int v[29] = {0};
    int count = argc;
    if (op == 4 || op == 5 || op == 9 || op == 10) --count;
    if (op == 0) count=4;
    for (int i = 0; i < count; ++i)
        if (JS_ToInt32(c, &v[i], argv[i])) return JS_EXCEPTION;
    if (op == 3 || op == 4 || op == 8 || op == 9) {
        int fields = op == 3 ? 5 : op == 4 ? 3 : 4;
        for (int i = 0; i < fields; ++i)
            if (v[i] < -32768 || v[i] > 32767)
                return JS_ThrowRangeError(c,"drawing coordinate out of range");
    }
    if ((op == 4 && (v[2] < 1 || v[2] > 128)) ||
        (op == 5 && (v[0] < 1 || v[0] > 128)))
        return JS_ThrowRangeError(c,"invalid font size");
    switch (op) {
    case 0: {
        float sizes[25];
        for (int i=0; i<25; ++i) {
            double d;
            if (JS_ToFloat64(c,&d,argv[i+4])) return JS_EXCEPTION;
            sizes[i]=(d>=-32768 && d<=32767) ? (float)d : 0;
        }
        layout_style_t style = {v[1],v[2],v[3],
            sizes[0],sizes[1],sizes[2],sizes[3],sizes[4],sizes[5],sizes[6],sizes[7],
            sizes[8],sizes[9],sizes[10],sizes[11],sizes[12],sizes[13],sizes[14],sizes[15],
            sizes[16],sizes[17],sizes[18],sizes[19],sizes[20],sizes[21],sizes[22],sizes[23],sizes[24]};
        int id = layout_add(v[0], &style);
        if (id >= 0) return JS_NewInt32(c,id);
        break;
    }
    case 1:
        if (v[0]==0 && v[1]==0) { layout_reset(); return JS_UNDEFINED; }
        if (layout_compute(v[0],v[1]) == 0) return JS_UNDEFINED;
        break;
    case 2: {
        int b[4];
        if (layout_get(v[0],b,b+1,b+2,b+3)) break;
        JSValue a = JS_NewArray(c);
        for (int i = 0; i < 4; ++i)
            JS_SetPropertyUint32(c,a,i,JS_NewInt32(c,b[i]));
        return a;
    }
    case 3:
        nsh_rect(v[0],v[1],v[2],v[3],v[4],v[5]);
        return JS_UNDEFINED;
    case 4:
    case 9:
    case 10:
    case 5: {
        size_t len;
        const char *s = JS_ToCStringLen(c,&len,argv[count]);
        if (!s) return JS_EXCEPTION;
        if (len > (op == 9 ? 65536 : 4096)) {
            JS_FreeCString(c,s);
            return JS_ThrowRangeError(c,"text run too long");
        }
        int width = 0;
        if (op == 4) nsh_text(v[0],v[1],v[2],v[3],s);
        else if (op == 9) nsh_icon(v[0],v[1],v[2],v[3],v[4],s);
        else if (op == 10) {if (nsh_gallery_test()) printf("nsh: %s\n",s);}
        else width = nsh_width(v[0],s);
        JS_FreeCString(c,s);
        return JS_NewInt32(c,width);
    }
    case 8:
        nsh_clip(v[0],v[1],v[2],v[3]);
        return JS_UNDEFINED;
    case 6: {
        int id = signal_new();
        if (id >= 0) return JS_NewInt32(c,id);
        break;
    }
    case 7:
        if (!signal_touch(v[0])) return JS_UNDEFINED;
        break;
    }
    return JS_ThrowInternalError(c,"layout or signal operation %d failed",op);
}

/* Batch the existing Taffy ABI without creating a second style parser. */
static JSValue native_layout(JSContext *c, JSValueConst self, int argc, JSValueConst *args) {
    int64_t count;
    if(argc!=3 || !JS_IsArray(args[2]) || JS_GetLength(c,args[2],&count)<0 || count>4096)
        return JS_ThrowRangeError(c,"invalid layout batch");
    layout_reset();
    for(int i=0;i<count;i++) {
        JSValue row=JS_GetPropertyUint32(c,args[2],i);
        int64_t n;
        if(JS_IsException(row)) return JS_EXCEPTION;
        if(!JS_IsArray(row) || JS_GetLength(c,row,&n)<0 || n!=29) {
            JS_FreeValue(c,row);
            return JS_ThrowTypeError(c,"invalid layout style");
        }
        JSValue a[29];
        int j=0;
        for(;j<29;j++) {
            a[j]=JS_GetPropertyUint32(c,row,j);
            if(JS_IsException(a[j])) break;
        }
        JS_FreeValue(c,row);
        JSValue id=j==29?native_call(c,self,29,a,0):JS_EXCEPTION;
        while(j>0) JS_FreeValue(c,a[--j]);
        if(JS_IsException(id)) return JS_EXCEPTION;
        JS_FreeValue(c,id);
    }
    if(JS_IsException(native_call(c,self,2,args,1))) return JS_EXCEPTION;
    JSValue boxes=JS_NewArray(c);
    if(JS_IsException(boxes)) return JS_EXCEPTION;
    for(int i=0;i<count;i++) {
        JSValue id=JS_NewInt32(c,i);
        JSValue box=native_call(c,self,1,&id,2);
        if(JS_IsException(box) || JS_SetPropertyUint32(c,boxes,i,box)<0) {
            JS_FreeValue(c,boxes);
            return JS_EXCEPTION;
        }
    }
    return boxes;
}

static int exception(void) {
    JSValue error = JS_GetException(ctx);
    const char *msg = JS_ToCString(ctx,error);
    printf("nsh: %s\n", msg ? msg : "QuickJS exception");
    if (msg) JS_FreeCString(ctx,msg);
    JSValue trace = JS_GetPropertyStr(ctx,error,"stack");
    msg = JS_ToCString(ctx,trace);
    if (msg) { printf("%s\n",msg); JS_FreeCString(ctx,msg); }
    JS_FreeValue(ctx,trace);
    JS_FreeValue(ctx,error);
    failed = 1;
    return -1;
}

static int drain_jobs(void) {
    JSContext *job;
    for (int n = 0; n < 1024; ++n) {
        int status = JS_ExecutePendingJob(rt,&job);
        if (status < 0) return exception();
        if (status == 0) return 0;
    }
    failed = 1;
    printf("nsh: too many pending jobs\n");
    return -1;
}

static int call(const char *name, int n, JSValue *args, int *out) {
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue fn = JS_GetPropertyStr(ctx,global,name);
    JSValue ret = JS_Call(ctx,fn,global,n,args);
    JS_FreeValue(ctx,fn);
    JS_FreeValue(ctx,global);
    if (JS_IsException(ret)) return exception();
    int bad = out && JS_ToInt32(ctx,out,ret);
    JS_FreeValue(ctx,ret);
    if (bad) return exception();
    // A test's pending press resumes only after libx committed the frame.
    return testing ? 0 : drain_jobs();
}

static char directory[FS_FULL_NAME_MAX];

static JSValue read_source(const char *path, int evaluate) {
    FILE *f = fopen(path,"rb");
    if (!f) return evaluate ? JS_ThrowInternalError(ctx,"cannot load %s",path) : JS_UNDEFINED;
    fseek(f,0,SEEK_END);
    long size = ftell(f);
    fseek(f,0,SEEK_SET);
    char *data = size > 0 && size <= 2097152 ? malloc(size + 1) : NULL;
    int ok = data && fread(data,1,size,f) == (size_t)size;
    fclose(f);
    if (!ok) {
        free(data);
        return JS_ThrowInternalError(ctx,"invalid source %s",path);
    }
    data[size] = 0;
    JSValue src = !evaluate ? JS_NewStringLen(ctx,data,size)
                        : JS_Eval(ctx,data,size,path,JS_EVAL_TYPE_GLOBAL);
    free(data);
    return src;
}

static int source_type(const char *name) {
    const char *ext = strrchr(name,'.');
    return ext && (!strcmp(ext,".tsx") || !strcmp(ext,".ts"));
}

/* Validate again here: application code can invoke the binding directly.
 * EwokOS VFS has no symbolic links. Only normalized descendants are allowed. */
static JSValue read_module(JSContext *c, JSValueConst self, int argc, JSValueConst *argv) {
    if (argc != 1) return JS_ThrowTypeError(c,"expected a module path");
    size_t n;
    const char *name = JS_ToCStringLen(c,&n,argv[0]);
    if (!name) return JS_EXCEPTION;
    char path[FS_FULL_NAME_MAX];
    size_t prefix = strlen(directory);
    int valid = n && n < sizeof(path) - prefix && n == strlen(name)
             && (source_type(name) || (n>5 && !strcmp(name+n-5,".json"))) && !strchr(name,'\\');
    for (const char *part = name; valid;) {
        size_t len = strcspn(part,"/");
        if (!len || len >= FS_NODE_NAME_MAX ||
            (len == 1 && *part == '.') || (len == 2 && !memcmp(part,"..",2)))
            valid = 0;
        if (!part[len]) break;
        part += len + 1;
    }
    if (valid) {
        memcpy(path,directory,prefix);
        memcpy(path+prefix,name,n+1);
    }
    JS_FreeCString(c,name);
    if (!valid) return JS_ThrowTypeError(c,"invalid module path");
    JSValue src = read_source(path,0);
    if (!JS_IsUndefined(src) && !JS_IsException(src)) printf("nsh: loaded %s\n",path);
    return src;
}

static int load(const char *path, const char *entry) {
    JSValue src = read_source(path,!entry);
    if (JS_IsUndefined(src) && entry) {
        printf("nsh: cannot open %s\n",path);
        return -1;
    }
    if (JS_IsException(src)) return exception();
    JSValue args[] = {src,JS_NewString(ctx,path + (entry ? strlen(directory) : 0))};
    int status = entry ? call(entry,2,args,NULL) : 0;
    JS_FreeValue(ctx,args[1]);
    JS_FreeValue(ctx,src);
    if (!status) printf("nsh: loaded %s\n",path);
    return status;
}

int nsh_open(const char *path) {
    static const char *names[] = {"nativeAdd","nativeCompute","nativeBox","nativeRect",
                                  "nativeText","nativeMeasure","nativeSignal","nativeTouch","nativeClip","nativeIcon","nativeLog"};
    if (strlen(path) >= sizeof(directory) || !source_type(path)) {
        printf("nsh: expected a .ts or .tsx entry\n");
        return -1;
    }
    const char *slash = strrchr(path,'/');
    if (slash) memcpy(directory,path,slash + 1 - path);
    if (!strcmp(path,"/apps/nsh/res/gallery/App.tsx"))
        strcpy(directory,"/apps/nsh/res/");
    rt = JS_NewRuntime();
    if (!rt) return -1;
    JS_SetMemoryLimit(rt,64*1024*1024);
    JS_SetMaxStackSize(rt,gallery ? NSH_GALLERY_STACK/2 : NSH_APP_STACK/2);
    budget = 150000;
    JS_SetInterruptHandler(rt,interrupt,NULL);
    ctx = JS_NewContext(rt);
    if (!ctx) return -1;
    JSValue global = JS_GetGlobalObject(ctx);
    if (!strcmp(path,NSH_XPROCS_ENTRY)) register_process(ctx,global);
    register_widgets(ctx,global);
    JS_SetPropertyStr(ctx,global,"nativeLayout",JS_NewCFunction(ctx,native_layout,"nativeLayout",3));
    register_desktop(ctx,global);
    register_sound(ctx,global);
    register_web(ctx,global);
    register_standard(ctx,global,path);
    JS_SetPropertyStr(ctx,global,"nativeModule",JS_NewCFunction(ctx,read_module,"nativeModule",1));
    extern void install_shader(JSContext *, JSValueConst);
    install_shader(ctx,global);
    JS_SetPropertyStr(ctx,global,"nativeVideo",JS_NewCFunction(ctx,draw_video,"nativeVideo",6));
    JS_SetPropertyStr(ctx,global,"videoInfo",JS_NewCFunction(ctx,video_info,"videoInfo",1));
    if (demo) JS_SetPropertyStr(ctx,global,"galleryDemo",JS_NewString(ctx,demo));
    const char *section=getenv("NSH_GALLERY_SECTION");
    if (section) JS_SetPropertyStr(ctx,global,"gallerySection",JS_NewString(ctx,section));
    for (int i = 0; i < (nsh_gallery_test()?11:10); ++i)
        JS_SetPropertyStr(ctx,global,names[i],JS_NewCFunctionMagic(ctx,native_call,names[i],0,JS_CFUNC_generic_magic,i));
    JS_FreeValue(ctx,global);
    return load("/apps/nsh/res/compiler.js",NULL) || load("/apps/nsh/res/api.js",NULL)
        || load("/apps/nsh/res/standard-web.js",NULL)
        || load("/apps/nsh/res/standard.js",NULL)
        || load("/apps/nsh/res/terminal.js",NULL)
        || load("/apps/nsh/res/plot.js",NULL) || load("/apps/nsh/res/base.js",NULL) || load("/apps/nsh/res/runtime.js",NULL)
        || load("/apps/nsh/res/shader.js",NULL)
        || load("/apps/nsh/res/media.js",NULL)
        || load("/apps/nsh/res/desktop.js",NULL)
        || load("/apps/nsh/res/webview.js",NULL)
        || load(path,"loadApp");
}

int nsh_failed(void) { return failed; }

void nsh_close(void) {
    widgets_window(-1,1);
    nsh_sound_close();
    close_web();
    nsh_video_close();
    if (ctx) JS_FreeContext(ctx);
    if (rt) JS_FreeRuntime(rt);
    layout_reset();
    signal_reset();
}

void nsh_desktop_event(int id,int event){
    widgets_window(id,event);
    budget=100000;
    JSValue args[]={JS_NewInt32(ctx,id),JS_NewInt32(ctx,event)};
    if(!failed)call("desktopEvent",2,args,NULL);
}
void nsh_render(int w,int h) {
    budget = 100000;
    if (failed) return;
    JSValue args[] = {JS_NewInt32(ctx,w),JS_NewInt32(ctx,h)};
    layout_reset();
    call("render",2,args,NULL);
    pending=signal_dirty() && passes++ < 3;
    if (!pending) passes=0;
}

int nsh_tick(void) {
    nsh_sound_pump();
    budget=100000;
    if (failed || call("runTimers",0,NULL,NULL)) return 0;
    return signal_dirty();
}

int nsh_scroll(int x,int y,int delta) {
    JSValue args[] = {JS_NewInt32(ctx,x),JS_NewInt32(ctx,y),JS_NewInt32(ctx,delta)};
    int changed=0;
    budget=100000;
    return !failed && !call("scrollAt",3,args,&changed) && changed;
}

int nsh_drag(int x,int y,int phase) {
    if (failed) return 0;
    JSValue args[] = {JS_NewInt32(ctx,x),JS_NewInt32(ctx,y),JS_NewInt32(ctx,phase)};
    budget = 100000;
    if (call("dragAt",3,args,NULL)) return 0;
    return signal_dirty();
}

int nsh_hover(int x,int y) {
    if (failed) return 0;
    JSValue args[] = {JS_NewInt32(ctx,x),JS_NewInt32(ctx,y)};
    budget = 100000;
    if (call("hoverAt",2,args,NULL)) return 0;
    return signal_dirty();
}

int nsh_press(int x,int y) {
    JSValue args[] = {JS_NewInt32(ctx,x),JS_NewInt32(ctx,y)};
    budget = 100000;
    if (failed || call("press",2,args,NULL)) return 0;
    return signal_dirty();
}

int nsh_key(int key,int down,int shift,int ctrl) {
    JSValue args[] = {JS_NewInt32(ctx,key),JS_NewInt32(ctx,down),
                      JS_NewInt32(ctx,shift),JS_NewInt32(ctx,ctrl)};
    budget = 100000;
    int close = 0;
    if (failed || call("keyEvent",4,args,&close) || close) return -1;
    return signal_dirty();
}

int nsh_test_step(int start) {
    testing = 1;
    budget = 5000;
    if (failed || (start && load("/apps/nsh/res/App.test.tsx","runTest"))) return -2;
    if (drain_jobs()) return -2;
    int out;
    return call("testStep",0,NULL,&out) ? -2 : out;
}
