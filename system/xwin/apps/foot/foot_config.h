#pragma once

// Small, read-only foot.ini subset. The renderer uses EwokOS font faces and
// pixel sizes. Never execute commands or follow include directives from INI.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

struct FootPreferences {
    char foreground[8]="#ffffff", background[8]="#242424"; // foot.ini [colors-dark]
    int size=16;
};

static char *foot_trim(char *text) {
    text+=strspn(text," \t");
    size_t len=strlen(text);
    while(len && strchr(" \t\r",text[len-1]))text[--len]=0;
    return text;
}

static void foot_preferences(FootPreferences &prefs,const char *home) {
    char path[512];
    if(!home || *home!='/')return;
    int n=snprintf(path,sizeof(path),"%s/.config/foot/foot.ini",home);
    struct stat st;
    if(n<0 || n>=(int)sizeof(path) || lstat(path,&st) || !S_ISREG(st.st_mode)
       || st.st_size<=0 || st.st_size>16384)return;
    FILE *file=fopen(path,"r");
    if(!file)return;
    char *data=(char*)malloc((size_t)st.st_size+1);
    size_t len=data ? fread(data,1,st.st_size,file):0;
    fclose(file);
    if(!data || len!=(size_t)st.st_size || memchr(data,0,len)){free(data);return;}
    data[len]=0;
    enum { Main, Colors, Other } section=Main;
    for(char *cursor=data;cursor;) {
        char *line=cursor;
        cursor=strchr(line,'\n');
        if(cursor)*cursor++=0;
        line=foot_trim(line);
        if(!*line || *line=='#' || *line==';')continue;
        if(*line=='[') {
            section=!strcmp(line,"[main]") ? Main:
                (!strcmp(line,"[colors]") || !strcmp(line,"[colors-dark]")) ? Colors:Other;
            continue;
        }
        char *value=strchr(line,'=');
        if(!value)continue;
        *value++=0;
        line=foot_trim(line);
        value=foot_trim(value);
        if(section==Colors) {
            if(*value=='#')++value;
            if(strlen(value)!=6 || strspn(value,"0123456789abcdefABCDEF")!=6)continue;
            if(!strcmp(line,"foreground"))memcpy(prefs.foreground+1,value,6);
            if(!strcmp(line,"background"))memcpy(prefs.background+1,value,6);
        } else if(section==Main && !strcmp(line,"font")) {
            const char *size=strstr(value,":size=");
            if(!size)continue;
            size+=6;
            size_t digits=strspn(size,"0123456789");
            if(digits!=2 || (size[digits] && size[digits]!=':'))continue;
            int pixels=atoi(size);
            if(pixels>=12 && pixels<=26)prefs.size=pixels;
        }
    }
    free(data);
}

#ifndef FOOT_CONFIG_TEST
static JSValue foot_config(JSContext *ctx) {
    FootPreferences prefs;
    foot_preferences(prefs,getenv("HOME"));
    JSValue obj=JS_NewObjectProto(ctx,JS_NULL);
    if(JS_IsException(obj))return obj;
    if(JS_SetPropertyStr(ctx,obj,"foreground",JS_NewString(ctx,prefs.foreground))<0 ||
       JS_SetPropertyStr(ctx,obj,"background",JS_NewString(ctx,prefs.background))<0 ||
       JS_SetPropertyStr(ctx,obj,"size",JS_NewInt32(ctx,prefs.size))<0) {
        JS_FreeValue(ctx,obj);
        return JS_EXCEPTION;
    }
    return obj;
}
#endif
