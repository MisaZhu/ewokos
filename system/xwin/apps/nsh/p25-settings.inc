/* No generic command text or client-specified paths enter the compositor. */
#include "../ewwayd/settings-api.h"
#include <ewoksys/sys.h>
#include <ewoksys/syscall.h>

static JSValue pref_query(JSContext *ctx) {
    pref_state_t s;
    if(!ewwl_preferences(p11_window(),PREF_GET,0,NULL,&s,sizeof(s))) return JS_NULL;
    const char *lang=getenv("NSH_LANG");
    if(!lang) lang=getenv("LANG");
    int zh=lang && !strncmp(lang,"zh",2);
    JSValue o=JS_NewObject(ctx);
    if(JS_IsException(o)) return o;
#define NUMBER(name) JS_SetPropertyStr(ctx,o,#name,JS_NewInt32(ctx,s.name))
    NUMBER(width); NUMBER(height); NUMBER(profile); NUMBER(clock); NUMBER(ime);
    NUMBER(keyboard); NUMBER(wallpaper); NUMBER(icons); NUMBER(font);
    NUMBER(workspace); NUMBER(spaces); NUMBER(layout);
    NUMBER(battery); NUMBER(charging); NUMBER(volume);
    NUMBER(brightness); NUMBER(brightnessControl);
#undef NUMBER
    s.network[sizeof(s.network)-1]=0;
    JS_SetPropertyStr(ctx,o,"network",JS_NewString(ctx,s.network));
    sys_info_t sys={0};
    if(!sys_get_sys_info(&sys)) {
        JS_SetPropertyStr(ctx,o,"machine",JS_NewString(ctx,sys.machine));
        JS_SetPropertyStr(ctx,o,"arch",JS_NewString(ctx,sys.arch));
        JS_SetPropertyStr(ctx,o,"cores",JS_NewUint32(ctx,sys.cores));
        JS_SetPropertyStr(ctx,o,"memory",JS_NewFloat64(ctx,
            sys.total_usable_mem_size ? sys.total_usable_mem_size:sys.total_phy_mem_size));
    }
    sys_state_t state={0};
    if((int)syscall1(SYS_GET_SYS_STATE,(ewokos_addr_t)&state)>=0)
        JS_SetPropertyStr(ctx,o,"uptime",JS_NewFloat64(ctx,state.kernel_usec/1000000.0));

#define PREF_ROW(key,title,compact,cn,...) {#key,compact,cn},
    static const struct {const char *key,*en,*cn;} labels[]={EW_APPS(PREF_ROW)};
#undef PREF_ROW
    JSValue list=JS_NewArray(ctx);
    for(unsigned i=0;i<EW_APP_desktop-1;i++) {
        JSValue app=JS_NewObject(ctx);
        JS_SetPropertyStr(ctx,app,"id",JS_NewUint32(ctx,i+1));
        JS_SetPropertyStr(ctx,app,"key",JS_NewString(ctx,labels[i].key));
        JS_SetPropertyStr(ctx,app,"label",JS_NewString(ctx,zh ? labels[i].cn:labels[i].en));
        JS_SetPropertyStr(ctx,app,"available",JS_NewBool(ctx,!!(s.available&(1u<<i))));
        JS_SetPropertyStr(ctx,app,"pinned",JS_NewBool(ctx,!!(s.pinned&(1u<<i))));
        JS_SetPropertyStr(ctx,app,"running",JS_NewBool(ctx,!!(s.running&(1u<<i))));
        JS_SetPropertyUint32(ctx,list,i,app);
    }
    JS_SetPropertyStr(ctx,o,"apps",list);
    list=JS_NewArray(ctx);
    for(unsigned i=1;i<P17_ACTION_LIMIT;i++) {
        JSValue key=JS_NewObject(ctx);
        s.keys[i][CHORD_MAX-1]=0;
        JS_SetPropertyStr(ctx,key,"id",JS_NewUint32(ctx,i));
        JS_SetPropertyStr(ctx,key,"key",JS_NewString(ctx,shortcuts[i].name));
        JS_SetPropertyStr(ctx,key,"label",JS_NewString(ctx,zh ? shortcuts[i].zh:shortcuts[i].en));
        JS_SetPropertyStr(ctx,key,"binding",JS_NewString(ctx,s.keys[i]));
        JS_SetPropertyStr(ctx,key,"defaultBinding",JS_NewString(ctx,shortcuts[i].chord));
        JS_SetPropertyUint32(ctx,list,i-1,key);
    }
    JS_SetPropertyStr(ctx,o,"keys",list);
    return o;
}

static int pref_uint(const char *s) {
    if(!*s || strlen(s)>3 || strspn(s,"0123456789")!=strlen(s)) return -1;
    return atoi(s);
}

static JSValue pref_change(JSContext *ctx,const char *op,const char *arg,const char *value) {
    static const char *const names[]={
        [PREF_PROFILE]="profile",[PREF_CLOCK]="clock",[PREF_IME]="ime",
        [PREF_KEYBOARD]="keyboard",[PREF_WALLPAPER]="wallpaper",
        [PREF_ICONS]="icons",[PREF_FONT]="font",[PREF_LAYOUT]="layout",
        [PREF_SPACES]="spaces",[PREF_WORKSPACE]="workspace",[PREF_PIN]="pin",
        [PREF_UNPIN]="unpin",[PREF_LAUNCH]="launch",[PREF_PLUGINS]="plugins",
        [PREF_SESSION]="session",[PREF_HELP]="help",[PREF_SLEEP]="sleep",
        [PREF_LOCK]="lock",[PREF_RELOAD]="reload",[PREF_REDUCED]="reduced"
    };
    if(!strcmp(op,"shortcut")) {
        int id=pref_uint(arg);
        return JS_NewBool(ctx,id>0 && id<P17_ACTION_LIMIT &&
            ewwl_preferences(p11_window(),PREF_SHORTCUT,id,value,NULL,0));
    }
    int v=pref_uint(value);
    if(v<0) return JS_FALSE;
    unsigned action=0;
    if(!strcmp(op,"customize")) {
        int field=pref_uint(arg);
        if(field<1 || field>4) return JS_FALSE;
        action=PREF_WALLPAPER+field-1;
    } else {
        for(unsigned i=1;i<sizeof(names)/sizeof(names[0]);i++)
            if(names[i] && !strcmp(arg,names[i])) { action=i; break; }
    }
    return JS_NewBool(ctx,action && ewwl_preferences(p11_window(),action,v,NULL,NULL,0));
}
