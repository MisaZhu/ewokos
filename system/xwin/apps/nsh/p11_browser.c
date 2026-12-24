#include "p11_service.h"
#define P11_READER
#include "../online/browser.inc"

/* Hand only display text and stable row numbers to TSX. Links are always
 * resolved by the reader, including its remote-to-local file boundary. */
JSValue p11_reader(JSContext *ctx,JSValueConst self,int argc,JSValueConst *argv) {
    (void)self;
    int action=0,index=0;
    if(argc<1 || JS_ToInt32(ctx,&action,argv[0])) return JS_EXCEPTION;
    if(loading) tick(kernel_tic_ms(0));
    if(!loading) {
        if(action==1) {
            if(argc<2 || arg(ctx,argv[1],field,sizeof(field)))
                return JS_ThrowRangeError(ctx,"Invalid URL");
            navigate(field,1);
        } else if(action==2 && depth) navigate(back[--depth],0);
        else if(action==3 && argc>1 && !JS_ToInt32(ctx,&index,argv[1]) &&
                index>=0 && index<total && *lines[index].href) navigate(lines[index].href,1);
        else if(action==4) first=first>=8 ? first-8:0;
        else if(action==5 && first+8<total) first+=8;
    }
    JSValue out=JS_NewObject(ctx),rows=JS_NewArray(ctx);
    NUM(out,"loading",loading);
    NUM(out,"back",depth);
    NUM(out,"total",total);
    NUM(out,"prev",first);
    NUM(out,"next",first+8<total);
    STR(out,"url",url);
    STR(out,"message",status);
    for(int i=first;i<first+8 && i<total;i++) {
        JSValue row=JS_NewObject(ctx);
        STR(row,"text",lines[i].text);
        NUM(row,"heading",lines[i].heading);
        NUM(row,"link",*lines[i].href ? i:-1);
        JS_SetPropertyUint32(ctx,rows,i-first,row);
    }
    JS_SetPropertyStr(ctx,out,"rows",rows);
    return out;
}
