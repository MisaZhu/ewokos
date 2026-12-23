#include "p11_service.h"
#include "../online/media.inc"

/* MP4 uses NSH Video. PCM WAV and the built-in test tone use the same
 * bounded reader and /dev/sound0 period pump as the standalone player. */
JSValue p11_pcm(JSContext *ctx,JSValueConst self,int argc,JSValueConst *argv) {
    (void)self;
    int action=0;
    if(argc<1 || JS_ToInt32(ctx,&action,argv[0])) return JS_EXCEPTION;
    if(action==1) {
        if(argc<2 || arg(ctx,argv[1],field,sizeof(field)))
            return JS_ThrowRangeError(ctx,"Invalid path");
        load();
    } else if(action==2) submit();
    else if(action==3) scroll(-5);
    else if(action==4) scroll(5);
    else if(action==5) {
        release();
        frames=0;
        played=0;
    } else if(action==6) played=0;
    else if(!action) {
        dirty=0;
        tick(kernel_tic_ms(0));
        if(!dirty) return JS_NULL;
    }
    JSValue out=JS_NewObject(ctx);
    NUM(out,"playing",fd>=0);
    NUM(out,"position",played/48000);
    NUM(out,"length",rate ? frames/rate:0);
    NUM(out,"ready",frames!=0);
    STR(out,"message",status);
    return out;
}
