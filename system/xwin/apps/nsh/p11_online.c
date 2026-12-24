#include "p11_service.h"
#include "../online/network.inc"

extern int p11_copy(const char *text);
extern JSValue p11_reader(JSContext *,JSValueConst,int,JSValueConst *);
extern JSValue p11_pcm(JSContext *,JSValueConst,int,JSValueConst *);

static JSValue wifi(JSContext *ctx,JSValueConst self,int argc,JSValueConst *argv) {
    (void)self;
    int action=0;
    if(argc<1 || JS_ToInt32(ctx,&action,argv[0])) return JS_EXCEPTION;
    if(action==1) scan();
    else if(action==2) {
        char ssid[33];
        if(argc!=3 || arg(ctx,argv[1],ssid,sizeof(ssid)) ||
           arg(ctx,argv[2],field,64)) {
            wipe(field,sizeof(field));
            return JS_ThrowRangeError(ctx,"Invalid credentials");
        }
        int i=0;
        while(i<count && strcmp(ssid,list[i].ssid)) i++;
        if(i==count || !available) strcpy(status,"Network no longer available");
        else {
            chosen=list[i];
            submit();
        }
        wipe(field,sizeof(field));
    } else refresh();
    JSValue out=JS_NewObject(ctx),rows=JS_NewArray(ctx);
    STR(out,"message",status);
    STR(out,"state",state);
    STR(out,"address",address);
    NUM(out,"available",available);
    NUM(out,"pending",*pending!=0);
    for(int i=0;i<count;i++) {
        JSValue row=JS_NewObject(ctx);
        STR(row,"ssid",list[i].ssid);
        STR(row,"auth",list[i].auth);
        NUM(row,"rssi",list[i].rssi);
        JS_SetPropertyUint32(ctx,rows,i,row);
    }
    JS_SetPropertyStr(ctx,out,"rows",rows);
    return out;
}

static JSValue swatch(JSContext *ctx,JSValueConst self,int argc,JSValueConst *argv) {
    (void)self;
    char value[8];
    if(argc!=1 || arg(ctx,argv[0],value,sizeof(value)) || value[0]!='#' ||
       strspn(value+1,"0123456789ABCDEF")!=6) return JS_FALSE;
    return JS_NewBool(ctx,p11_copy(value)==0);
}

void p11_online_install(JSContext *ctx,JSValueConst global,const char *key) {
    if(!key) return;
    JSCFunction *fn=!strcmp(key,"network") ? wifi:
        !strcmp(key,"browser") ? p11_reader:
        !strcmp(key,"media") ? p11_pcm:
        !strcmp(key,"palette") ? swatch:NULL;
    if(fn) JS_SetPropertyStr(ctx,global,"p11Service",JS_NewCFunction(ctx,fn,"p11Service",1));
}
