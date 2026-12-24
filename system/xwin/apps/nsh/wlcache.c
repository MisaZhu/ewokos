/* Immutable cache in the application image. No user-writable JS
 * is shared between processes. A miss returns undefined and the same runtime
 * compiles the original source exactly once, before evaluating any exports. */
#include <quickjs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include <wolfssl/wolfcrypt/hash.h>
#include <ewoksys/klog.h>
#include <ewoksys/kernel_tic.h>
#include "wayland.h"
#include "p11.h"

typedef struct {
    const char *name;
    unsigned char source[32],code[32];
    unsigned offset,packed,size;
} module_t;
#include "wlcache.inc"

static const char *base;
static int enabled;
static unsigned hits,misses;
static uint64_t cache_start;
static int valid(const void *bytes,size_t len,const unsigned char *expected) {
    unsigned char actual[32];
    return !wc_Sha256Hash(bytes,len,actual) && !memcmp(actual,expected,32);
}

static int compiler_matches(void) {
    const char *mode=getenv("NSH_SOURCE_ONLY");
    if(!modules[0].name || (mode && !strcmp(mode,"1"))) return 0;
    FILE *fp=fopen("/apps/nsh/res/compiler.js","rb");
    if(!fp) return 0;
    fseek(fp,0,SEEK_END);
    long size=ftell(fp);
    rewind(fp);
    /* Stream the compiler fingerprint instead of retaining a second
     * compiler-sized buffer on every launch. Never trust a partial read. */
    unsigned char data[16384],digest[32];
    wc_Sha256 sha;
    int ok=0;
    if(size>0 && size<=2097152 && !wc_InitSha256(&sha)) {
        while(size>0) {
            unsigned n=size>(long)sizeof(data) ? sizeof(data):(unsigned)size;
            if(fread(data,1,n,fp)!=n || wc_Sha256Update(&sha,data,n)) break;
            size-=n;
        }
        ok=!size && !wc_Sha256Final(&sha,digest) && !memcmp(digest,compiler_sha,32);
        wc_Sha256Free(&sha);
    }
    fclose(fp);
    return ok;
}

static JSValue cached(JSContext *ctx,JSValueConst self,int argc,JSValueConst *a) {
    JSValue result=JS_UNDEFINED;
    if(enabled && argc==2) {
        size_t len,n;
        const char *name=JS_ToCStringLen(ctx,&n,a[0]);
        if(!name) return JS_EXCEPTION;
        const char *source=JS_ToCStringLen(ctx,&len,a[1]);
        if(!source) { JS_FreeCString(ctx,name); return JS_EXCEPTION; }
        size_t prefix=strlen(base);
        for(const module_t *m=modules;m->name;m++) {
            if(strlen(m->name)!=prefix+n || memcmp(m->name,base,prefix) ||
               memcmp(m->name+prefix,name,n)) continue;
            if(!valid(source,len,m->source) || m->offset>=sizeof(packed_js) ||
               m->packed>sizeof(packed_js)-m->offset || m->size>4194304) break;
            uLongf size=m->size;
            unsigned char *js=malloc(size+1);
            if(js && uncompress(js,&size,packed_js+m->offset,m->packed)==Z_OK &&
               size==m->size && valid(js,size,m->code))
                result=JS_NewStringLen(ctx,(char*)js,size);
            free(js);
            break;
        }
        JS_FreeCString(ctx,source);
        JS_FreeCString(ctx,name);
    }
    if(JS_IsUndefined(result)) misses++;
    else hits++;
    return result;
}

#ifdef EW_P5_TRACE
/* Charge each interval exactly once. Nested require() calls switch between
 * read, transform and execution instead of accumulating inclusive timers. */
static uint64_t phase_time[4],last;
static int phase,finished;
int nsh_phase(int next) {
    int previous=phase;
    if(finished) return previous;
    uint64_t now=0;
    kernel_tic_nsec(&now);
    if(phase) phase_time[phase]+=now-last;
    phase=next;
    last=now;
    return previous;
}
static JSValue mark(JSContext *ctx,JSValueConst self,int argc,JSValueConst *argv) {
    int n;
    if(argc!=1 || JS_ToInt32(ctx,&n,argv[0]) || n<2 || n>3)
        return JS_ThrowTypeError(ctx,"Expected a module phase");
    nsh_phase(n);
    return JS_UNDEFINED;
}
#endif

void nsh_cache_init(JSContext *ctx,JSValueConst global,const char *dir) {
#ifdef EW_P5_TRACE
    JS_SetPropertyStr(ctx,global,"nativePhase",JS_NewCFunction(ctx,mark,"nativePhase",1));
#endif
    if(p11) cache_start=kernel_tic_ms(NULL);
    base=(!strcmp(dir,P11_TRIAL) || !strcmp(dir,P12_TRIAL) || !strcmp(dir,P13_TRIAL)) ? P11_RES:dir;
    enabled=compiler_matches();
    JS_SetPropertyStr(ctx,global,"nativeTSX",JS_NewCFunction(ctx,cached,"nativeTSX",2));
}

JSValue nsh_runtime_core(JSContext *ctx) {
    return JS_Eval(ctx,(const char*)runtime_js,sizeof(runtime_js)-1,
                   "/apps/nsh/res/runtime.js",JS_EVAL_TYPE_GLOBAL);
}
JSValue nsh_runtime(JSContext *ctx) {
    JSValue result=nsh_runtime_core(ctx);
    if(JS_IsException(result)) return result;
    JS_FreeValue(ctx,result);
    return JS_Eval(ctx,(const char*)desktop_js,sizeof(desktop_js)-1,
                   "/apps/nsh/res/desktop.js",JS_EVAL_TYPE_GLOBAL);
}

void nsh_cache_report(int status) {
    if(p11) klog("P11_CACHE key=%s hits=%u misses=%u load_ms=%u failed=%d\n",
        p11->key,hits,misses,(unsigned)(kernel_tic_ms(NULL)-cache_start),!!status);
#ifdef EW_P5_TRACE
    finished=1;
    const char *id=getenv("EW_START_ID");
    klog("P5_CACHE id=%u enabled=%d hits=%u misses=%u failed=%d read_us=%u transform_us=%u exec_us=%u\n",
        id ? (unsigned)strtoul(id,NULL,10):0,enabled,hits,misses,!!status,
        (unsigned)(phase_time[1]/1000),(unsigned)(phase_time[2]/1000),(unsigned)(phase_time[3]/1000));
#endif
}
