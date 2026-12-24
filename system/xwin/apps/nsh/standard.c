// QuickJS Standard APIs for the guest. No host shares. File access is
// restricted to the Gallery's own volatile directory on EwokOS ramfs.
#include <quickjs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <signal.h>
#include <sys/wait.h>
#include <ewoksys/proc.h>
#include <ewoksys/session.h>
#include <fcntl.h>
#include <zlib.h>
#include <wolfssl/wolfcrypt/hash.h>
#include <wolfssl/wolfcrypt/hmac.h>

#define ROOT "/tmp/nsh"
#define LIMIT (1024*1024)

static JSValue digest(JSContext *ctx,const char *name,JSValueConst input,JSValueConst key) {
    size_t len;
    byte *bytes=JS_GetArrayBuffer(ctx,&len,input);
    if(!bytes && JS_HasException(ctx))return JS_EXCEPTION;
    if(len>LIMIT)return JS_ThrowRangeError(ctx,"Input too large");
    byte output[64];
    int size,type,status;
    if(!strcmp(name,"sha256")) {size=32;type=WC_HASH_TYPE_SHA256;}
    else if(!strcmp(name,"sha384")) {size=48;type=WC_HASH_TYPE_SHA384;}
    else if(!strcmp(name,"sha512")) {size=64;type=WC_HASH_TYPE_SHA512;}
    else if(!strcmp(name,"sha1")) {size=20;type=WC_HASH_TYPE_SHA;}
    else if(!strcmp(name,"md5")) {size=16;type=WC_HASH_TYPE_MD5;}
    else return JS_ThrowTypeError(ctx,"Unsupported digest");
    if(!bytes)bytes=(byte*)"";
    if(!JS_IsUndefined(key)){
        size_t n;
        byte *k=JS_GetArrayBuffer(ctx,&n,key);
        if(!k && JS_HasException(ctx))return JS_EXCEPTION;
        if(n>LIMIT)return JS_ThrowRangeError(ctx,"Key too large");
        Hmac mac;
        status=wc_HmacInit(&mac,NULL,INVALID_DEVID);
        if(!status){
            status=wc_HmacSetKey(&mac,type,k?k:(byte*)"",n);
            if(!status)status=wc_HmacUpdate(&mac,bytes,len);
            if(!status)status=wc_HmacFinal(&mac,output);
            wc_HmacFree(&mac);
        }
    }else switch(type){
        case WC_HASH_TYPE_SHA256: status=wc_Sha256Hash(bytes,len,output);break;
        case WC_HASH_TYPE_SHA384: status=wc_Sha384Hash(bytes,len,output);break;
        case WC_HASH_TYPE_SHA512: status=wc_Sha512Hash(bytes,len,output);break;
        case WC_HASH_TYPE_SHA: status=wc_ShaHash(bytes,len,output);break;
        case WC_HASH_TYPE_MD5: status=wc_Md5Hash(bytes,len,output);break;
        default:return JS_ThrowTypeError(ctx,"Unsupported digest");
    }
    if(status)return JS_ThrowInternalError(ctx,"wolfSSL digest failed (%d)",status);
    return JS_NewArrayBufferCopy(ctx,output,size);
}

static JSValue transform(JSContext *ctx,const char *op,JSValueConst arg,int level) {
    size_t len;
    unsigned char *bytes=JS_GetArrayBuffer(ctx,&len,arg);
    if(!bytes && JS_HasException(ctx))return JS_EXCEPTION;
    if(len>LIMIT)return JS_ThrowRangeError(ctx,"Input too large");
    int pack=!strcmp(op,"gzip")||!strncmp(op,"deflate",7);
    int window=strstr(op,"gzip")||!strcmp(op,"gunzip")?31:strstr(op,"Raw")?-15:15;
    z_stream s={0};
    int status=pack?deflateInit2(&s,level,Z_DEFLATED,window,8,Z_DEFAULT_STRATEGY)
                   :inflateInit2(&s,window);
    if(status!=Z_OK)return JS_ThrowInternalError(ctx,"Cannot start compressed stream");
    size_t cap=pack?deflateBound(&s,len):LIMIT;
    unsigned char *buf=js_malloc(ctx,cap);
    JSValue result=JS_EXCEPTION;
    if(buf){
        s.next_in=bytes;s.avail_in=len;
        s.next_out=buf;s.avail_out=cap;
        status=pack?deflate(&s,Z_FINISH):inflate(&s,Z_FINISH);
        result=status==Z_STREAM_END && !s.avail_in?JS_NewArrayBufferCopy(ctx,buf,s.total_out)
                :JS_ThrowInternalError(ctx,"Invalid or oversized compressed stream");
        js_free(ctx,buf);
    }
    if(pack)deflateEnd(&s);else inflateEnd(&s);
    return result;
}

static int safe_path(const char *p,size_t len){
    if(!p || len!=strlen(p) || len>=FS_FULL_NAME_MAX || strncmp(p,ROOT "/",sizeof(ROOT)))return 0;
    const char *name=p+sizeof(ROOT);
    while(*name){
        const char *slash=strchr(name,'/');
        size_t n=slash?(size_t)(slash-name):strlen(name);
        if(!n || n>=FS_NODE_NAME_MAX || *name=='.' || memchr(name,'\\',n))return 0;
        if(!slash)break;
        char prefix[FS_FULL_NAME_MAX];
        memcpy(prefix,p,slash-p);
        prefix[slash-p]=0;
        struct stat st;
        if(lstat(prefix,&st) || !S_ISDIR(st.st_mode))return 0;
        name=slash+1;
    }
    return *name!=0;
}

static JSValue file_op(JSContext *ctx,const char *op,const char *p,JSValueConst arg){
    struct stat st={0};
    if(lstat(ROOT,&st) && mkdir(ROOT,0700))goto fail;
    if(lstat(ROOT,&st) || !S_ISDIR(st.st_mode))goto fail;
    if(!strcmp(op,"mkdir")){
        if(mkdir(p,0700) && (lstat(p,&st) || !S_ISDIR(st.st_mode)))goto fail;
        return JS_UNDEFINED;
    }
    int exists=!lstat(p,&st);
    if(!strcmp(op,"exists"))return JS_NewBool(ctx,exists);
    if(exists && !(S_ISDIR(st.st_mode)||S_ISREG(st.st_mode)))goto fail;
    if(!strcmp(op,"writeFile")){
        size_t n;
        uint8_t *data=JS_GetArrayBuffer(ctx,&n,arg);
        if(!data)return JS_EXCEPTION;
        if(n>LIMIT)goto fail;
        int fd=open(p,O_CREAT|O_WRONLY|O_TRUNC|O_NOFOLLOW,0600);
        if(fd<0)goto fail;
        size_t offset=0;
        while(offset<n){
            int count=write(fd,data+offset,n-offset);
            if(count<=0)break;
            offset+=count;
        }
        close(fd);
        if(offset!=n)goto fail;
        return JS_UNDEFINED;
    }
    if(!exists)goto fail;
    if(!strcmp(op,"stat") || !strcmp(op,"lstat")){
        JSValue obj=JS_NewObject(ctx);
        JS_SetPropertyStr(ctx,obj,"size",JS_NewInt64(ctx,st.st_size));
        JS_SetPropertyStr(ctx,obj,"mode",JS_NewInt32(ctx,st.st_mode));
        JS_SetPropertyStr(ctx,obj,"mtimeMs",JS_NewInt64(ctx,(int64_t)st.st_mtime*1000));
        JS_SetPropertyStr(ctx,obj,"atimeMs",JS_NewInt64(ctx,(int64_t)st.st_atime*1000));
        return obj;
    }
    if(!strcmp(op,"readFile") && S_ISREG(st.st_mode)){
        if(st.st_size<0 || st.st_size>LIMIT)goto fail;
        int fd=open(p,O_RDONLY|O_NOFOLLOW);
        if(fd<0)goto fail;
        uint8_t *buf=js_malloc(ctx,st.st_size+1);
        if(!buf){close(fd);return JS_EXCEPTION;}
        int offset=0;
        while(offset<st.st_size){
            int count=read(fd,buf+offset,st.st_size-offset);
            if(count<=0)break;
            offset+=count;
        }
        close(fd);
        JSValue result=offset==st.st_size?JS_NewArrayBufferCopy(ctx,buf,offset)
                    :JS_ThrowInternalError(ctx,"Short read");
        js_free(ctx,buf);
        return result;
    }
    if(!strcmp(op,"readdir") && S_ISDIR(st.st_mode)){
        DIR *dir=opendir(p);
        if(!dir)goto fail;
        JSValue array=JS_NewArray(ctx);
        struct dirent *e;
        int i=0;
        while((e=readdir(dir))!=NULL){
            if(strcmp(e->d_name,".") && strcmp(e->d_name,".."))
                JS_SetPropertyUint32(ctx,array,i++,JS_NewString(ctx,e->d_name));
        }
        closedir(dir);
        return array;
    }
    if(!strcmp(op,"rename")){
        size_t len=0;
        const char *to=JS_ToCStringLen(ctx,&len,arg);
        if(!to)return JS_EXCEPTION;
        int ok=safe_path(to,len) && lstat(to,&st) && !rename(p,to);
        JS_FreeCString(ctx,to);
        if(!ok)goto fail;
        return JS_UNDEFINED;
    }
    if(!strcmp(op,"unlink") && S_ISREG(st.st_mode) && !unlink(p))return JS_UNDEFINED;
    if(!strcmp(op,"rmdir") && S_ISDIR(st.st_mode) && !rmdir(p))return JS_UNDEFINED;
fail:
    return JS_ThrowInternalError(ctx,"%s failed: %s",op,p);
}

// Limit subprocesses to the two stream utilities needed by the profile.
// A bounded input keeps both sides below the pipe capacity during a call.
static int child_pid=-1, child_in=-1, child_out=-1, child_err=-1;
static void release_child(void){
    if(child_in>=0)close(child_in);
    if(child_out>=0)close(child_out);
    if(child_err>=0)close(child_err);
    child_pid=child_in=child_out=child_err=-1;
}

static JSValue launch(JSContext *ctx,const char *cmd,size_t length){
    if(child_pid>0)return JS_ThrowInternalError(ctx,"A process is already running");
    if(length!=strlen(cmd) || length>200 ||
       (strcmp(cmd,"/bin/cat") && strncmp(cmd,"/bin/echo ",10)))
        return JS_ThrowTypeError(ctx,"Only echo and cat are enabled");
    int pair[3][2];
    for(int i=0;i<3;i++){
        if(pipe(pair[i])){
            for(int j=0;j<i;j++){close(pair[j][0]);close(pair[j][1]);}
            return JS_ThrowInternalError(ctx,"pipe failed");
        }
    }
    child_pid=fork();
    if(!child_pid){
        for(int i=0;i<3;i++){
            dup2(pair[i][i!=0],i);
            close(pair[i][0]);
            close(pair[i][1]);
        }
        proc_exec(cmd);
        _exit(127);
    }
    close(pair[0][0]);close(pair[1][1]);close(pair[2][1]);
    child_in=pair[0][1];child_out=pair[1][0];child_err=pair[2][0];
    if(child_pid<0){release_child();return JS_ThrowInternalError(ctx,"fork failed");}
    return JS_NewInt32(ctx,child_pid);
}
static JSValue finish_child(JSContext *ctx,int pid,const char *data,size_t n,int stop){
    if(pid<=0 || pid!=child_pid)return JS_ThrowTypeError(ctx,"No such child");
    int sent=0,status=0;
    if(stop || n>256)kill(pid,SIGKILL);
    else if(n)sent=write(child_in,data,n);
    close(child_in);child_in=-1;
    int waited=waitpid(pid,&status,0);
    JSValue result=JS_NewObject(ctx);
    JS_SetPropertyStr(ctx,result,"code",JS_NewInt32(ctx,WEXITSTATUS(status)));
    for(int i=0;i<2;i++){
        char buf[512];
        int nread=read(i?child_err:child_out,buf,sizeof(buf));
        JS_SetPropertyStr(ctx,result,i?"stderr":"stdout",JS_NewStringLen(ctx,buf,nread>0?nread:0));
    }
    release_child();
    if(waited<0 || (!stop && sent!=(int)n)){
        JS_FreeValue(ctx,result);
        return JS_ThrowInternalError(ctx,"Child I/O failed");
    }
    return result;
}

// One descriptor per active unprivileged loopback port.
static struct { int port, fd; } sockets[8];
static JSValue local_socket(JSContext *ctx,const char *op,int argc,JSValueConst *args){
    int32_t port;
    if(JS_ToInt32(ctx,&port,args[1]) || port<1024 || port>65535)
        return JS_ThrowTypeError(ctx,"Unsupported gallery endpoint");
    int i,unused=-1;
    for(i=0;i<8;i++){
        if(sockets[i].port==port)break;
        if(!sockets[i].port)unused=i;
    }
    int *slot=i<8?&sockets[i].fd:NULL;
    if(!strcmp(op,"tcp.connect")){
        if(slot || unused<0)return JS_ThrowInternalError(ctx,"Connection busy");
        struct sockaddr_in addr={0};
        addr.sin_family=AF_INET;
        addr.sin_port=htons(port);
        addr.sin_addr.s_un.s_addr=htonl(INADDR_LOOPBACK);
        struct timeval limit={2,0};
        int fd=socket(AF_INET,SOCK_STREAM,0);
        if(fd<0)return JS_ThrowInternalError(ctx,"Network service unavailable");
        if(setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&limit,sizeof(limit)) ||
           setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&limit,sizeof(limit)) ||
           connect(fd,(struct sockaddr *)&addr,sizeof(addr))){
            close(fd);
            return JS_ThrowInternalError(ctx,"Cannot connect to 127.0.0.1:%d",port);
        }
        sockets[unused].port=port;
        sockets[unused].fd=fd;
        return JS_UNDEFINED;
    }
    if(!slot)return JS_ThrowInternalError(ctx,"Socket closed");
    if(!strcmp(op,"tcp.close")){
        close(*slot);sockets[i].port=0;
        return JS_UNDEFINED;
    }
    if(argc>=3 && !strcmp(op,"tcp.write")){
        size_t n;
        uint8_t *data=JS_GetArrayBuffer(ctx,&n,args[2]);
        if(!data)return JS_EXCEPTION;
        if(n>LIMIT)return JS_ThrowRangeError(ctx,"Message too long");
        while(n){
            int w=send(*slot,data,n>4096?4096:n,0);
            if(w<=0)return JS_ThrowInternalError(ctx,"TCP write failed");
            data+=w;n-=w;
        }
        return JS_UNDEFINED;
    }
    if(argc>=3 && !strcmp(op,"tcp.read")){
        uint8_t data[8192];
        int32_t n;
        if(JS_ToInt32(ctx,&n,args[2]) || n<=0 || n>8192)
            return JS_ThrowRangeError(ctx,"Bad TCP read size");
        int got=recv(*slot,data,n,0);
        if(got<0)return JS_ThrowInternalError(ctx,"TCP read failed");
        return got?JS_NewArrayBufferCopy(ctx,data,got):JS_NULL;
    }
    return JS_ThrowTypeError(ctx,"Unsupported socket operation");
}

// Storage is independent of the fs API's volatile /tmp directory. Only
// the native launcher chooses an entry point, never a JavaScript argument.
static uint64_t app_id;
static JSValue storage(JSContext *ctx,int argc,JSValueConst *args){
    int32_t slot;
    if(JS_ToInt32(ctx,&slot,args[1]))return JS_EXCEPTION;
    if(slot!=0 && slot!=1)return JS_ThrowRangeError(ctx,"Invalid storage slot");
    struct stat st;
    char root[SESSION_HOME_MAX+32];
    session_info_t user;
    if(session_get_by_uid(getuid(),&user)!=0)goto fail;
    const char *home=user.home;

    if(!home || strncmp(home,"/home/",6) || !home[6] || home[6]=='.' ||
       strchr(home+6,'/') || strlen(home)+32>=sizeof(root))goto fail;
    if(lstat(home,&st)&&mkdir(home,0700))goto fail;
    if(lstat(home,&st) || !S_ISDIR(st.st_mode))goto fail;
    snprintf(root,sizeof(root),"%s/.nsh",home);
    if(lstat(root,&st) && mkdir(root,0700))goto fail;
    if(lstat(root,&st) || !S_ISDIR(st.st_mode))goto fail;
    char path[FS_FULL_NAME_MAX];
    snprintf(path,sizeof(path),"%s/%08x%08x-%d",root,(uint32_t)(app_id>>32),(uint32_t)app_id,slot);
    int exists=!lstat(path,&st);
    if(exists && !S_ISREG(st.st_mode))goto fail;
    if(argc==2){
        if(!exists)return JS_NULL;
        if(st.st_size<0 || st.st_size>LIMIT)goto fail;
        int fd=open(path,O_RDONLY|O_NOFOLLOW);
        if(fd<0)goto fail;
        size_t n=st.st_size,off=0;
        char *buf=js_malloc(ctx,n+1);
        if(!buf){close(fd);return JS_EXCEPTION;}
        while(off<n){
            int got=read(fd,buf+off,n-off);
            if(got<=0)break;
            off+=got;
        }
        close(fd);
        JSValue result=off==n?JS_NewStringLen(ctx,buf,n):JS_NULL;
        js_free(ctx,buf);
        return result;
    }
    size_t n,off=0;
    const char *data=JS_ToCStringLen(ctx,&n,args[2]);
    if(!data)return JS_EXCEPTION;
    int fd=n<=LIMIT?open(path,O_CREAT|O_WRONLY|O_TRUNC|O_NOFOLLOW,0600):-1;
    if(fd>=0){
        while(off<n){
            int count=write(fd,data+off,n-off);
            if(count<=0)break;
            off+=count;
        }
        close(fd);
    }
    JS_FreeCString(ctx,data);
    if(fd>=0 && off==n)return JS_UNDEFINED;
fail:
    if(argc==2){
        printf("NSH_STORAGE volatile: private home unavailable, using process memory\n");
        return JS_FALSE;
    }
    return JS_ThrowInternalError(ctx,"Storage I/O failed or quota exceeded");
}

static JSValue standard(JSContext *ctx,JSValueConst self,int argc,JSValueConst *args){
    if(argc<1)return JS_ThrowTypeError(ctx,"Missing operation");
    const char *op=JS_ToCString(ctx,args[0]);
    if(!op)return JS_EXCEPTION;
    JSValue result;
    if(!strcmp(op,"home")){
        const char *home=getenv("HOME");
        result=JS_NewString(ctx,home?home:"");
    }else if(!strcmp(op,"uuid")){
        // EwokOS getentropy provides session identifiers, not secret keys.
        unsigned char bytes[16];
        if(getentropy(bytes,sizeof(bytes)))result=JS_ThrowInternalError(ctx,"No entropy");
        else{
            bytes[6]=(bytes[6]&15)|64;
            bytes[8]=(bytes[8]&63)|128;
            char out[37],*dst=out;
            for(int i=0;i<16;i++){
                if(i==4||i==6||i==8||i==10)*dst++='-';
                *dst++="0123456789abcdef"[bytes[i]>>4];
                *dst++="0123456789abcdef"[bytes[i]&15];
            }
            result=JS_NewStringLen(ctx,out,36);
        }
    }else if(!strcmp(op,"nonce")){
        uint8_t bytes[16];
        result=getentropy(bytes,sizeof(bytes))?JS_ThrowInternalError(ctx,"No entropy")
                    :JS_NewArrayBufferCopy(ctx,bytes,sizeof(bytes));
    }else if(argc<2)result=JS_ThrowTypeError(ctx,"Missing argument");
    else if(!strcmp(op,"storage"))result=storage(ctx,argc,args);
    else if(!strncmp(op,"tcp.",4))result=local_socket(ctx,op,argc,args);
    else if(!strcmp(op,"ws.accept")){
        size_t n;
        uint8_t hash[20],*bytes=JS_GetArrayBuffer(ctx,&n,args[1]);
        result=bytes && n==60 && !wc_ShaHash(bytes,n,hash)?JS_NewArrayBufferCopy(ctx,hash,20)
            :JS_ThrowTypeError(ctx,"Invalid challenge");
    }else if(!strcmp(op,"spawn")){
        size_t n;
        const char *cmd=JS_ToCStringLen(ctx,&n,args[1]);
        result=cmd?launch(ctx,cmd,n):JS_EXCEPTION;
        if(cmd)JS_FreeCString(ctx,cmd);
    }else if(!strcmp(op,"finish") && argc>=4){
        int32_t pid;
        size_t n;
        const char *data=JS_ToCStringLen(ctx,&n,args[2]);
        result=data && !JS_ToInt32(ctx,&pid,args[1])?finish_child(ctx,pid,data,n,JS_ToBool(ctx,args[3])):JS_EXCEPTION;
        if(data)JS_FreeCString(ctx,data);
    }else if(!strncmp(op,"digest.",7))
        result=digest(ctx,op+7,args[1],argc>=3?args[2]:JS_UNDEFINED);
    else if(!strcmp(op,"gzip")||!strcmp(op,"gunzip")||
            !strcmp(op,"deflate")||!strcmp(op,"inflate")||
            !strcmp(op,"deflateRaw")||!strcmp(op,"inflateRaw")){
        int32_t level=Z_DEFAULT_COMPRESSION;
        result=argc>=3 && JS_ToInt32(ctx,&level,args[2])?JS_EXCEPTION:transform(ctx,op,args[1],level);
    }
    else{
        size_t n=0;
        const char *name=JS_ToCStringLen(ctx,&n,args[1]);
        if(!name)result=JS_EXCEPTION;
        else{
            result=safe_path(name,n)?file_op(ctx,op,name,argc>2?args[2]:JS_UNDEFINED)
                  :JS_ThrowTypeError(ctx,"Invalid %s target",op);
            JS_FreeCString(ctx,name);
        }
    }
    JS_FreeCString(ctx,op);
    return result;
}

void register_standard(JSContext *ctx,JSValueConst global,const char *entry){
    app_id=14695981039346656037ULL;
    for(const unsigned char *p=(const unsigned char*)entry;*p;p++)
        app_id=(app_id^*p)*1099511628211ULL;
    JS_SetPropertyStr(ctx,global,"nativeStandard",JS_NewCFunction(ctx,standard,"nativeStandard",1));
}
