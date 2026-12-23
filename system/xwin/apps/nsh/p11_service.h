#pragma once
#include <quickjs.h>
#include <ewoksys/klog.h>
#include <ewoksys/kernel_tic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Each native engine has private edit state. It never shares addresses
 * with the JS view, and is only exposed to its matching entry point. */
enum { LIMIT=512 };
static int dirty,editing;
static char field[LIMIT],status[112];
static void edit(int enabled) { editing=enabled; }
static inline int arg(JSContext *ctx,JSValueConst value,char *dest,size_t cap) {
    if(!JS_IsString(value)) return -1;
    size_t len;
    const char *s=JS_ToCStringLen(ctx,&len,value);
    if(!s) return -1;
    int ok=len<cap && strlen(s)==len;
    if(ok) memcpy(dest,s,len+1);
    JS_FreeCString(ctx,s);
    return ok ? 0:-1;
}
#define STR(obj,key,val) JS_SetPropertyStr(ctx,obj,key,JS_NewString(ctx,val))
#define NUM(obj,key,val) JS_SetPropertyStr(ctx,obj,key,JS_NewInt32(ctx,val))
