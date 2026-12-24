#include "p11_service.h"
#include "nsh.h"
#include "../online/media.inc"

/* MP4 uses NSH Video. Use only explicit local files for PCM playback. */
JSValue p11_pcm(JSContext *ctx,JSValueConst self,int argc,JSValueConst *argv) {
    (void)self;
    int action=0;
    if(argc<1 || JS_ToInt32(ctx,&action,argv[0])) return JS_EXCEPTION;
    if(action==1) {
        if(argc<2 || arg(ctx,argv[1],field,sizeof(field)) || field[0]!='/')
            return JS_ThrowRangeError(ctx,"Invalid path");
        load();
    } else if(action==2) submit();
    else if(action==3) scroll(-5);
    else if(action==4) scroll(5);
    else if(action==5) {
        release();
        nsh_video_close();
        frames=0;
        played=0;
    } else if(action==6) played=0;
    else if(action==7) {
        int ms=0;
        if(argc<2 || JS_ToInt32(ctx,&ms,argv[1]))return JS_EXCEPTION;
        uint64_t end=rate ? (uint64_t)frames*48000/rate:0;
        uint64_t next=ms<=0 ? 0:(uint64_t)ms*48;
        played=next>end ? end:next;
    } else if(action==8) {
        /* Check a local MP4 container before handing its name to Video. */
        char path[256],header[12];
        struct stat st;
        if(argc<2 || arg(ctx,argv[1],path,sizeof(path)) || path[0]!='/' ||
           lstat(path,&st) || !S_ISREG(st.st_mode) || st.st_size<12)return JS_FALSE;
        FILE *f=fopen(path,"rb");
        if(!f)return JS_FALSE;
        int ok=fread(header,1,sizeof(header),f)==sizeof(header) && !memcmp(header+4,"ftyp",4);
        fclose(f);
        return JS_NewBool(ctx,ok);
    } else if(!action) {
        dirty=0;
        tick(kernel_tic_ms(0));
        if(!dirty) return JS_NULL;
    }
    JSValue out=JS_NewObject(ctx);
    NUM(out,"playing",fd>=0);
    JS_SetPropertyStr(ctx,out,"position",JS_NewFloat64(ctx,played/48000.0));
    JS_SetPropertyStr(ctx,out,"length",JS_NewFloat64(ctx,rate ? (double)frames/rate:0));
    NUM(out,"ready",frames!=0);
    STR(out,"message",status);
    return out;
}
