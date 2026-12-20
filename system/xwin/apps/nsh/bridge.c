#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ewoksys/fsinfo.h>
#include <quickjs.h>
#include "nsh.h"
#include "rust/layout.h"

static JSRuntime *rt;
static JSContext *ctx;
static int failed;
static int budget;
static int testing;

/* QuickJS polls the callback every few thousand instructions. Bound
 * user scripts and promise chains independently of the guest clock. */
static int interrupt(JSRuntime *runtime, void *opaque) {
    return --budget <= 0;
}


static JSValue native_call(JSContext *c, JSValueConst self, int argc, JSValueConst *argv, int op) {
    static const int arity[] = {14,2,1,6,5,2,0,1};
    if (argc != arity[op]) return JS_ThrowTypeError(c,"wrong native argument count");
    int v[14] = {0};
    int count = argc;
    if (op == 4 || op == 5) --count;
    for (int i = 0; i < count; ++i)
        if (JS_ToInt32(c, &v[i], argv[i])) return JS_EXCEPTION;
    if (op == 3 || op == 4) {
        int fields = op == 3 ? 5 : 3;
        for (int i = 0; i < fields; ++i)
            if (v[i] < -32768 || v[i] > 32767)
                return JS_ThrowRangeError(c,"drawing coordinate out of range");
    }
    if ((op == 4 && (v[2] < 1 || v[2] > 128)) ||
        (op == 5 && (v[0] < 1 || v[0] > 128)))
        return JS_ThrowRangeError(c,"invalid font size");
    switch (op) {
    case 0: {
        layout_style_t style = {v[1],v[2],v[3],v[4],v[5],v[6],v[7],v[8],v[9],
                                v[10],v[11],v[12],v[13]};
        int id = layout_add(v[0], &style);
        if (id >= 0) return JS_NewInt32(c,id);
        break;
    }
    case 1:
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
    case 5: {
        size_t len;
        const char *s = JS_ToCStringLen(c,&len,argv[count]);
        if (!s) return JS_EXCEPTION;
        if (len > 4096) {
            JS_FreeCString(c,s);
            return JS_ThrowRangeError(c,"text run too long");
        }
        int width = 0;
        if (op == 4) nsh_text(v[0],v[1],v[2],v[3],s);
        else width = nsh_width(v[0],s);
        JS_FreeCString(c,s);
        return JS_NewInt32(c,width);
    }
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
             && source_type(name) && !strchr(name,'\\');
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
                                  "nativeText","nativeMeasure","nativeSignal","nativeTouch"};
    if (strlen(path) >= sizeof(directory) || !source_type(path)) {
        printf("nsh: expected a .ts or .tsx entry\n");
        return -1;
    }
    const char *slash = strrchr(path,'/');
    if (slash) memcpy(directory,path,slash + 1 - path);
    rt = JS_NewRuntime();
    if (!rt) return -1;
    JS_SetMemoryLimit(rt,16*1024*1024);
    JS_SetMaxStackSize(rt,256*1024);
    budget = 10000;
    JS_SetInterruptHandler(rt,interrupt,NULL);
    ctx = JS_NewContext(rt);
    if (!ctx) return -1;
    JSValue global = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx,global,"nativeModule",JS_NewCFunction(ctx,read_module,"nativeModule",1));
    for (int i = 0; i < 8; ++i)
        JS_SetPropertyStr(ctx,global,names[i],JS_NewCFunctionMagic(ctx,native_call,names[i],0,JS_CFUNC_generic_magic,i));
    JS_FreeValue(ctx,global);
    return load("/apps/nsh/res/compiler.js",NULL) || load("/apps/nsh/res/runtime.js",NULL)
        || load(path,"loadApp");
}

int nsh_failed(void) { return failed; }

void nsh_close(void) {
    if (ctx) JS_FreeContext(ctx);
    if (rt) JS_FreeRuntime(rt);
    layout_reset();
    signal_reset();
}

void nsh_render(int w,int h) {
    budget = 2000;
    if (failed) return;
    JSValue args[] = {JS_NewInt32(ctx,w),JS_NewInt32(ctx,h)};
    layout_reset();
    call("render",2,args,NULL);
    signal_dirty();
}

int nsh_press(int x,int y) {
    JSValue args[] = {JS_NewInt32(ctx,x),JS_NewInt32(ctx,y)};
    budget = 2000;
    if (failed || call("press",2,args,NULL)) return 0;
    return signal_dirty();
}

int nsh_key(int key,int down,int shift,int ctrl) {
    JSValue args[] = {JS_NewInt32(ctx,key),JS_NewInt32(ctx,down),
                      JS_NewInt32(ctx,shift),JS_NewInt32(ctx,ctrl)};
    budget = 2000;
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
