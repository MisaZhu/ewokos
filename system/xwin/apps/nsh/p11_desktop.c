/* The compositor owns admission, permissions and deduplication. Never
 * accept executable names or shell commands from the JS launcher. */
#include <quickjs.h>
#include <ewwl.h>
#include "../ewwayd/session-query.h"
#include "../ewwayd/native.h"
#include "../ewwayd/app-registry.h"
#include "../ewwayd/desktop-client.h"

extern ewwl_t *p11_window(void);
static int values[4]={-1,-1,-1,0};
static desktop_client_t subscription;
void p11_desktop_settings(const ewwl_event_t *e) {
    values[0]=e->dark;
    values[1]=e->volume;
    values[2]=e->brightness;
    values[3]=e->brightness_control;
}

void p11_desktop_finish(void) {
    desktop_close(&subscription);
}

/* Export only presentation data. The registry indexes match the one-based
 * IDs on the wire. Desktop is the host, never its own launch target. */
static JSValue catalog(JSContext *ctx) {
    JSValue result=JS_NewArray(ctx);
    unsigned index=0;
    static const struct {
        const char *key,*en,*zh,*badge,*color;
        int multi;
    } items[EW_APP_COUNT+1]={
#define ITEM(key,title,en,zh,badge,color,icon,cmd,resource,slot,multi,...) \
        [EW_APP_##key]={#key,en,zh,badge,color,multi},
        EW_APPS(ITEM)
#undef ITEM
    };
    for(unsigned id=1;id<=EW_APP_COUNT;id++) {
        if(id==EW_APP_desktop) continue;
        JSValue item=JS_NewObject(ctx);
        JS_SetPropertyStr(ctx,item,"id",JS_NewUint32(ctx,id));
        JS_SetPropertyStr(ctx,item,"key",JS_NewString(ctx,items[id].key));
        JS_SetPropertyStr(ctx,item,"en",JS_NewString(ctx,items[id].en));
        JS_SetPropertyStr(ctx,item,"zh",JS_NewString(ctx,items[id].zh));
        JS_SetPropertyStr(ctx,item,"badge",JS_NewString(ctx,items[id].badge));
        JS_SetPropertyStr(ctx,item,"color",JS_NewString(ctx,items[id].color));
        JS_SetPropertyStr(ctx,item,"multi",JS_NewBool(ctx,items[id].multi));
        JS_SetPropertyUint32(ctx,result,index++,item);
    }
    return result;
}

static JSValue numbers(JSContext *ctx,const unsigned *items,unsigned n) {
    JSValue list=JS_NewArray(ctx);
    for(unsigned i=0;i<n;i++)
        JS_SetPropertyUint32(ctx,list,i,JS_NewUint32(ctx,items[i]));
    return list;
}

/* Poll an existing subscription without blocking rendering. Do not allocate
 * a new JS snapshot or schedule a repaint until the server publishes one. */
static JSValue snapshot(JSContext *ctx) {
    static uint64_t retry_at;
    static unsigned delay=500;
    if(retry_at && kernel_tic_ms(NULL)<retry_at) return JS_UNDEFINED;
    retry_at=0;
    desktop_state_t s;
    int rc=desktop_poll(&subscription,&s);
    if(rc<0) {
        retry_at=kernel_tic_ms(NULL)+delay;
        if(delay<8000) delay*=2;
        return JS_FALSE;
    }
    if(!rc) return JS_UNDEFINED;
    delay=500;
    JSValue result=JS_NewObject(ctx);
    JS_SetPropertyStr(ctx,result,"available",JS_NewUint32(ctx,s.available));
    JS_SetPropertyStr(ctx,result,"pinned",JS_NewUint32(ctx,s.pinned));
    JS_SetPropertyStr(ctx,result,"starting",JS_NewUint32(ctx,s.starting));
    JS_SetPropertyStr(ctx,result,"running",JS_NewUint32(ctx,s.running));
    JS_SetPropertyStr(ctx,result,"windows",numbers(ctx,s.windows,DESK_APPS));
    JS_SetPropertyStr(ctx,result,"dock",numbers(ctx,s.dock,DESK_APPS));
    JS_SetPropertyStr(ctx,result,"recent",numbers(ctx,s.recent,DESK_RECENTS));
    return result;
}

static JSValue panel(JSContext *ctx,JSValueConst self,int argc,JSValueConst *args) {
    (void)self;
    int32_t cmd=-1;
    if(argc && JS_ToInt32(ctx,&cmd,args[0])) return JS_EXCEPTION;
    if(cmd==-1 || cmd==0) {
        if(cmd==-1) ewwl_settings(p11_window(),-1,0);
        JSValue result=JS_NewArray(ctx);
        for(unsigned i=0;i<4;i++) JS_SetPropertyUint32(ctx,result,i,JS_NewInt32(ctx,values[i]));
        return result;
    }
    if(cmd>=1 && cmd<=3 && argc==2) {
        int32_t level;
        int kind=cmd-1;
        if(JS_ToInt32(ctx,&level,args[1])) return JS_EXCEPTION;
        if(values[kind]<0 || (kind==2 && !values[3])) return JS_FALSE;
        return JS_NewBool(ctx,!ewwl_settings(p11_window(),kind,level));
    }
    if(cmd==4) {
        int accepted=0;
        unsigned reply=0;
        return JS_NewBool(ctx,!session_query(DISPLAY_SLEEP,&accepted,&reply) &&
                          accepted && reply==DISPLAY_SLEEP);
    }
    if(cmd==5) return snapshot(ctx);
    return JS_FALSE;
}

static JSValue dispatch(JSContext *ctx,JSValueConst self,int argc,JSValueConst *args) {
    (void)self;
    if(argc!=2 || !JS_IsString(args[0])) return JS_FALSE;
    int32_t id;
    if(JS_ToInt32(ctx,&id,args[1])) return JS_EXCEPTION;
    if(id<1 || id>EW_APP_COUNT || id==EW_APP_desktop) return JS_FALSE;
    const char *verb=JS_ToCString(ctx,args[0]);
    if(!verb) return JS_EXCEPTION;
    unsigned op=0;
#define MATCH(name,code,label) if(!strcmp(verb,label)) op=DESK_##name;
    DESK_ACTIONS(MATCH)
#undef MATCH
    JS_FreeCString(ctx,verb);
    if(!op) return JS_FALSE;
    int ok=desktop_action(op,id)==1;
    if(op==DESK_LAUNCH) klog("P11_PANEL action=%d accepted=%d\n",id,ok);
    else klog("P13_PANEL op=%u app=%d accepted=%d\n",op,id,ok);
    return JS_NewBool(ctx,ok);
}

void p11_desktop_install(JSContext *ctx,JSValueConst global,const char *key) {
    if(!key || strcmp(key,"desktop")) return;
    JS_SetPropertyStr(ctx,global,"desktopApps",catalog(ctx));
    JS_SetPropertyStr(ctx,global,"desktopAction",JS_NewCFunction(ctx,dispatch,"desktopAction",2));
    JS_SetPropertyStr(ctx,global,"nativeLauncher",JS_NewCFunction(ctx,panel,"nativeLauncher",0));
}
