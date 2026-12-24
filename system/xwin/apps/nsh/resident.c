/* Restricted NSH target. Only the immutable JSX tree and a validated,
 * bounded frame sink are installed in this QuickJS context. */
#include <quickjs.h>
#include "../ewwayd/resident-client.h"
#include "resident.inc"

extern JSValue nsh_runtime_core(JSContext *);
static JSContext *ctx;
static JSValue render;
static resident_frame_t *sink;
static int budget;

static int interrupted(JSRuntime *rt,void *data) {
    return --budget<0;
}

static JSValue emit(JSContext *c,JSValueConst self,int argc,JSValueConst *argv) {
    if(!sink || sink->count>=RS_COMMANDS || argc!=11)
        return JS_ThrowRangeError(c,"Invalid panel frame");
    int v[10];
    for(int i=0;i<10;i++) if(JS_ToInt32(c,&v[i],argv[i])) return JS_EXCEPTION;
    resident_draw_t *d=&sink->items[sink->count++];
    *d=(resident_draw_t){.module=v[0],.kind=v[1],.x=v[2],.y=v[3],.w=v[4],.h=v[5],
                         .color=(unsigned)v[6],.size=v[7],.op=v[8],.arg=v[9]};
    if(d->kind==RD_TEXT) {
        size_t n;
        const char *text=JS_ToCStringLen(c,&n,argv[10]);
        if(!text) return JS_EXCEPTION;
        if(n>=sizeof(d->text)) {
            n=sizeof(d->text)-1;
            while(n && (text[n]&0xc0)==0x80) n--;
        }
        memcpy(d->text,text,n);
        JS_FreeCString(c,text);
    }
    return JS_UNDEFINED;
}

#define PUT(o,key,v) JS_SetPropertyStr(ctx,o,#key,(v))
#define NUM(o,s,k) PUT(o,k,JS_NewInt32(ctx,(s)->k))
#define COLOR(o,s,k) PUT(o,k,JS_NewUint32(ctx,(s)->k))
#define STR(o,s,k) PUT(o,k,JS_NewStringLen(ctx,(s)->k,strnlen((s)->k,sizeof((s)->k))))
static JSValue catalog(void) {
    JSValue apps=JS_NewArray(ctx);
#define ADD(key,title,en,zh,badge,color,icon,cmd,resource,slot,multi,...) do { \
    JSValue a=JS_NewObject(ctx); \
    PUT(a,id,JS_NewInt32(ctx,EW_APP_##key)); \
    PUT(a,name,JS_NewString(ctx,#key)); \
    PUT(a,english,JS_NewString(ctx,en)); \
    PUT(a,chinese,JS_NewString(ctx,zh)); \
    PUT(a,multiple,JS_NewBool(ctx,multi)); \
    JS_SetPropertyUint32(ctx,apps,EW_APP_##key-1,a); \
} while(0);
    EW_APPS(ADD)
#undef ADD
    return apps;
}
static JSValue numbers(const unsigned *values,unsigned count) {
    JSValue a=JS_NewArray(ctx);
    for(unsigned i=0;i<count;i++)
        JS_SetPropertyUint32(ctx,a,i,JS_NewUint32(ctx,values[i]));
    return a;
}
static JSValue snapshot(const resident_state_t *s) {
    JSValue o=JS_NewObject(ctx);
    NUM(o,s,width); NUM(o,s,height); NUM(o,s,bar); NUM(o,s,dock); NUM(o,s,modules);
    NUM(o,s,overlay); NUM(o,s,page); NUM(o,s,selected); NUM(o,s,keyboard);
    NUM(o,s,ime); NUM(o,s,language); NUM(o,s,lock_available); NUM(o,s,dock_page);
    NUM(o,s,osd_app); NUM(o,s,osd_cancel); NUM(o,s,search_keys);
    STR(o,s,osd); STR(o,s,query); NUM(o,s,profile); STR(o,s,answer);
    JSValue files=JS_NewArray(ctx);
    for(int i=0;i<s->documents;i++) {
        JSValue f=JS_NewObject(ctx);
        STR(f,&s->files[i],name); NUM(f,&s->files[i],id); NUM(f,&s->files[i],recent);
        JS_SetPropertyUint32(ctx,files,i,f);
    }
    PUT(o,files,files);
    PUT(o,recent,numbers(s->desktop.recent,DESK_RECENTS));
    STR(o,s,plugin_label); STR(o,s,plugin_alias);
    NUM(o,s,plugin_clock); NUM(o,s,plugin_battery); NUM(o,s,plugin_app);
    const ew_theme_t *t=&s->theme;
    JSValue theme=JS_NewObject(ctx);
    NUM(theme,t,id); COLOR(theme,t,bg); COLOR(theme,t,surface); COLOR(theme,t,ink);
    COLOR(theme,t,muted); COLOR(theme,t,accent); COLOR(theme,t,on_accent);
    COLOR(theme,t,focus); COLOR(theme,t,border); NUM(theme,t,gap); NUM(theme,t,radius);
    PUT(o,theme,theme);
    const desktop_state_t *d=&s->desktop;
    NUM(o,d,available); NUM(o,d,pinned); NUM(o,d,running); NUM(o,d,starting);
    NUM(o,d,focused); NUM(o,d,dark); NUM(o,d,workspace);
    PUT(o,icons,numbers(d->dock,DESK_APPS));
    PUT(o,instances,numbers(d->windows,DESK_APPS));
    PUT(o,modes,numbers(s->spaces.mode,s->spaces.count));
    JSValue spaces=JS_NewArray(ctx);
    for(unsigned i=0;i<s->spaces.count;i++)
        JS_SetPropertyUint32(ctx,spaces,i,JS_NewStringLen(ctx,s->spaces.names[i],
                              strnlen(s->spaces.names[i],SPACE_NAME)));
    PUT(o,spaces,spaces);
    const service_state_t *p=&s->services;
    STR(o,p,clock); STR(o,p,date); STR(o,p,network);
    NUM(o,p,battery); NUM(o,p,charging); NUM(o,p,volume); NUM(o,p,brightness);
    NUM(o,p,brightness_control); NUM(o,p,unread);
    JSValue notices=JS_NewArray(ctx);
    for(unsigned i=0;i<p->count;i++) {
        const service_notice_t *n=&p->notices[i];
        JSValue row=JS_NewObject(ctx);
        STR(row,n,time); STR(row,n,title); STR(row,n,body);
        JS_SetPropertyUint32(ctx,notices,i,row);
    }
    PUT(o,notices,notices);
    JSValue windows=JS_NewArray(ctx);
    for(int i=0;i<s->count;i++) {
        const resident_window_t *w=&s->windows[i];
        JSValue row=JS_NewObject(ctx);
        NUM(row,w,id); NUM(row,w,app); NUM(row,w,space); NUM(row,w,minimized);
        NUM(row,w,focused); STR(row,w,title);
        JS_SetPropertyUint32(ctx,windows,i,row);
    }
    PUT(o,windows,windows);
    return o;
}

static int failed(JSValue result) {
    if(!JS_IsException(result)) { JS_FreeValue(ctx,result); return 0; }
    JSValue error=JS_GetException(ctx);
    const char *message=JS_ToCString(ctx,error);
    klog("P15_JS_ERROR %s\n",message ? message:"unavailable");
    JS_FreeCString(ctx,message);
    JS_FreeValue(ctx,error);
    return 1;
}
static int draw(const resident_state_t *s,resident_frame_t *frame) {
    if(s->documents<0 || s->documents>RS_FILES || s->count<0 || s->count>RS_WINDOWS || s->spaces.count>SPACE_COUNT ||
       s->services.count>SERVICE_NOTICES) return 1;
    budget=100;
    JSValue state=snapshot(s);
    sink=frame;
    JSValue result=JS_Call(ctx,render,JS_UNDEFINED,1,&state);
    sink=NULL;
    JS_FreeValue(ctx,state);
    return failed(result);
}

int nsh_resident(int argc,char **argv) {
    if(argc!=5) return 2;
    JSRuntime *rt=JS_NewRuntime();
    if(!rt) return 1;
    JS_SetMemoryLimit(rt,8*1024*1024);
    JS_SetMaxStackSize(rt,512*1024);
    budget=1000;
    JS_SetInterruptHandler(rt,interrupted,NULL);
    ctx=JS_NewContext(rt);
    if(!ctx) { JS_FreeRuntime(rt); return 1; }
    JSValue global=JS_GetGlobalObject(ctx);
    PUT(global,nativeResident,JS_TRUE);
    PUT(global,emit,JS_NewCFunction(ctx,emit,"emit",11));
    PUT(global,apps,catalog());
    for(unsigned i=0;i<sizeof(symbols)/sizeof(*symbols);i++)
        JS_SetPropertyStr(ctx,global,symbols[i].name,JS_NewInt32(ctx,symbols[i].value));
    int status=1;
    if(!failed(nsh_runtime_core(ctx)) &&
       !failed(JS_Eval(ctx,(const char*)panel_js,sizeof(panel_js)-1,
                       "resident.tsx",JS_EVAL_TYPE_GLOBAL))) {
        render=JS_GetPropertyStr(ctx,global,"paint");
        if(JS_IsFunction(ctx,render)) status=resident_client(argc,argv,draw);
        JS_FreeValue(ctx,render);
    }
    JS_FreeValue(ctx,global);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return status;
}
