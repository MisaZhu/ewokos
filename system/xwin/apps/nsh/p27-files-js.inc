#include <ewoksys/session.h>
static JSValue file_call(JSContext *ctx,JSValueConst self,int argc,JSValueConst *argv) {
    (void)self;
    const char *args[3]={"","",""},*err=NULL;
    struct stat st={0};
    int done=1,progress=100,bytes=0,total=0,n=0;
    while(n<argc && n<3) {
        size_t len;
        if(!JS_IsString(argv[n])) { err="Expected a path"; break; }
        const char *s=JS_ToCStringLen(ctx,&len,argv[n]);
        if(!s) {
            while(n)JS_FreeCString(ctx,args[--n]);
            return JS_EXCEPTION;
        }
        args[n++]=s;
        if(len>=MAXPATH || len!=strlen(s)) { err="Invalid path or name too long"; break; }
    }
    const char *op=args[0];
    if(!err && !strcmp(op,"stat")) {
        if(!file_path(args[1],0,0,&st))err="Cannot read properties";
    } else if(!err) {
        if(job) {
            if(!strcmp(op,"cancel"))err="Cancelled";
            else if(!strcmp(op,"step") || !strcmp(op,"tick"))err=file_step();
            else { err="File operation in progress"; goto reply; }
        } else err=file_start(op,args[1],args[2]);
        if(job) {
            bytes=job->bytes;
            total=job->total;
            progress=file_progress();
            done=!!err || job->phase==F_IDLE;
            if(done) {
                if(err && job->removed)err=job->move ?
                    "Move incomplete. Verified copy kept":"Removal stopped. Some items already deleted";
                file_stop(!!err);
            }
        }
    }
reply:
    while(n)JS_FreeCString(ctx,args[--n]);
    JSValue out=JS_NewObject(ctx);
    if(JS_IsException(out))return out;
    JS_SetPropertyStr(ctx,out,"ok",JS_NewBool(ctx,!err));
    JS_SetPropertyStr(ctx,out,"error",JS_NewString(ctx,err ? err:""));
    JS_SetPropertyStr(ctx,out,"done",JS_NewBool(ctx,done));
    JS_SetPropertyStr(ctx,out,"progress",JS_NewInt32(ctx,progress));
    JS_SetPropertyStr(ctx,out,"bytes",JS_NewInt32(ctx,bytes));
    JS_SetPropertyStr(ctx,out,"total",JS_NewInt32(ctx,total));
    JS_SetPropertyStr(ctx,out,"dir",JS_NewBool(ctx,S_ISDIR(st.st_mode)));
    JS_SetPropertyStr(ctx,out,"size",JS_NewFloat64(ctx,st.st_size));
    JS_SetPropertyStr(ctx,out,"mode",JS_NewUint32(ctx,st.st_mode&0777));
    JS_SetPropertyStr(ctx,out,"mtime",JS_NewFloat64(ctx,st.st_mtime));
    JS_SetPropertyStr(ctx,out,"uid",JS_NewUint32(ctx,st.st_uid));
    return out;
}
static void file_install(JSContext *ctx,JSValueConst global) {
    session_info_t user;
    int uid=getuid();
    file_manager=1;
    files_home_ok=uid>1 && !session_get_by_uid(uid,&user) && user.uid==uid &&
        user.home[0]=='/' && memchr(user.home,0,sizeof(user.home)) && strlen(user.home)<sizeof(home);
    if(files_home_ok)strcpy(home,user.home);
    JS_SetPropertyStr(ctx,global,"nativeFiles",JS_NewCFunction(ctx,file_call,"nativeFiles",3));
}
