/* The compositor owns admission, permissions and deduplication. Never
 * accept executable names or shell commands from the JS launcher. */
#include <quickjs.h>
#include <ewwl.h>
#include "../ewwayd/session-query.h"
#include "../ewwayd/native.h"

extern ewwl_t *p11_window(void);
static int values[4]={-1,-1,-1,0};
void p11_desktop_settings(const ewwl_event_t *e) {
    values[0]=e->dark;
    values[1]=e->volume;
    values[2]=e->brightness;
    values[3]=e->brightness_control;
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
    unsigned action;
    if(cmd==4) action=DISPLAY_SLEEP;
    else if(cmd>=101 && cmd<=116) action=(unsigned)cmd-100;
    else return JS_FALSE;
    int accepted=0;
    unsigned reply=0;
    int ok=!session_query(action,&accepted,&reply) && accepted && reply==action;
    klog("P11_PANEL action=%u accepted=%d\n",action,ok);
    return JS_NewBool(ctx,ok);
}

void p11_desktop_install(JSContext *ctx,JSValueConst global,const char *key) {
    if(!key || strcmp(key,"desktop")) return;
    JS_SetPropertyStr(ctx,global,"nativeLauncher",JS_NewCFunction(ctx,panel,"nativeLauncher",0));
}
