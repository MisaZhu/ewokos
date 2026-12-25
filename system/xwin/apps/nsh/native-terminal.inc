#include "../../libs/widget++/include/Widget/TerminalGrid.h"

#ifdef EW_FOOT
#include "../foot/FootGrid.h"
#include "../foot/foot_config.h"
#endif

namespace {
#ifdef EW_FOOT
using TerminalGrid=Ewok::FootGrid;
#else
using Ewok::TerminalGrid;
#endif
TerminalGrid *terminalSlots[4]{};

void closeTerminals() {
    for(auto &slot:terminalSlots) { delete slot; slot=nullptr; }
}

JSValue termColor(JSContext *ctx,uint32_t v) {
    if(!v)return JS_NewString(ctx,"");
    char color[8];
    snprintf(color,sizeof(color),"#%06x",unsigned(v&0xffffff));
    return JS_NewString(ctx,color);
}

JSValue termView(JSContext *ctx,const TerminalGrid &t) {
    JSValue runs=JS_NewArray(ctx);
    if(JS_IsException(runs))return runs;
    unsigned next=0;
    bool ok=t.paint([&](int y,int x,int cells,const char *text,TerminalGrid::Ink ink){
        JSValue row=JS_NewArray(ctx);
        if(JS_IsException(row))return false;
        auto add=[&](int index,JSValue value) {
            return !JS_IsException(value) && JS_DefinePropertyValueUint32(ctx,row,index,value,JS_PROP_C_W_E)>=0;
        };
        if(!add(0,JS_NewInt32(ctx,y)) || !add(1,JS_NewInt32(ctx,x)) ||
           !add(2,JS_NewInt32(ctx,cells)) || !add(3,JS_NewString(ctx,text)) ||
           !add(4,termColor(ctx,ink.fg)) || !add(5,termColor(ctx,ink.bg)) ||
           !add(6,JS_NewUint32(ctx,ink.flags))) {
            JS_FreeValue(ctx,row);
            return false;
        }
        return JS_DefinePropertyValueUint32(ctx,runs,next++,row,JS_PROP_C_W_E)>=0;
    });
    if(!ok) { JS_FreeValue(ctx,runs); return JS_EXCEPTION; }
    JSValue view=JS_NewObjectProto(ctx,JS_NULL);
    if(JS_IsException(view)) { JS_FreeValue(ctx,runs); return view; }
    auto put=[&](const char *key,JSValue value) { return JS_SetPropertyStr(ctx,view,key,value)>=0; };
#ifdef EW_FOOT
    if(!put("foot",JS_TRUE) || !put("keypad",JS_NewBool(ctx,t.keypad()))) {
        JS_FreeValue(ctx,runs);
        JS_FreeValue(ctx,view);
        return JS_EXCEPTION;
    }
#endif
    if(!put("runs",runs) || !put("cols",JS_NewInt32(ctx,t.cols())) ||
       !put("rows",JS_NewInt32(ctx,t.rows())) || !put("x",JS_NewInt32(ctx,t.x())) ||
       !put("y",JS_NewInt32(ctx,t.y())) || !put("offset",JS_NewInt32(ctx,t.offset())) ||
       !put("history",JS_NewInt32(ctx,t.history())) || !put("cursor",JS_NewBool(ctx,t.cursor())) ||
       !put("application",JS_NewBool(ctx,t.application())) || !put("bracketed",JS_NewBool(ctx,t.bracketed())) ||
       !put("selected",JS_NewBool(ctx,t.selected()))) {
        JS_FreeValue(ctx,view);
        return JS_EXCEPTION;
    }
    return view;
}

JSValue nativeTerm(JSContext *ctx,JSValueConst,int argc,JSValueConst *args) {
    // Reject coercible objects here: no user callback while a slot or
    // ArrayBuffer is borrowed. Only primitive integers cross this boundary.
    if(argc<2 || argc>6 || !JS_IsString(args[0]))return JS_FALSE;
    int32_t v[5]{};
    for(int i=1;i<argc;i++) {
        if(i==2 && argc==3 && !JS_IsNumber(args[i]))continue;
        if(!JS_IsNumber(args[i]))return JS_FALSE;
        if(JS_ToInt32(ctx,v+i-1,args[i]))return JS_EXCEPTION;
    }
    if(v[0]<0 || v[0]>=4)return JS_FALSE;
    size_t len;
    const char *name=JS_ToCStringLen(ctx,&len,args[0]);
    if(!name)return JS_EXCEPTION;
    char op[16]={};
    if(len<sizeof(op) && !memchr(name,0,len))memcpy(op,name,len);
    JS_FreeCString(ctx,name);
#ifdef EW_FOOT
    if(!strcmp(op,"config") && argc==2)return foot_config(ctx);
#endif
    TerminalGrid *&slot=terminalSlots[v[0]];
    if(!strcmp(op,"close") && argc==2) {
        delete slot; slot=nullptr;
        return JS_TRUE;
    }
    if(!strcmp(op,"resize") && argc==4) {
        if(!slot)slot=new (std::nothrow) TerminalGrid();
        return JS_NewBool(ctx,slot && slot->resize(v[1],v[2]));
    }
    if(!slot || !slot->rows())return JS_FALSE;
    if(!strcmp(op,"feed") && argc==3) {
        if(JS_IsString(args[2])) {
            const char *text=JS_ToCStringLen(ctx,&len,args[2]);
            if(!text)return JS_EXCEPTION;
            slot->feed(text,len);
            JS_FreeCString(ctx,text);
        } else {
            const uint8_t *bytes=JS_GetArrayBuffer(ctx,&len,args[2]);
            if(!bytes)return JS_EXCEPTION;
            slot->feed(bytes,len);
        }
    } else if(!strcmp(op,"scroll") && argc==3 && JS_IsNumber(args[2]))slot->scroll(v[1]);
    else if(!strcmp(op,"select") && argc==6)slot->select(v[1],v[2],v[3],v[4]);
    else if(!strcmp(op,"deselect") && argc==2)slot->deselect();
    else if(!strcmp(op,"clear") && argc==2)slot->clear();
    else if(!strcmp(op,"view") && argc==2)return termView(ctx,*slot);
    else if(!strcmp(op,"copy") && argc==2) {
        char *out=(char*)malloc(slot->rows()*(8*slot->cols()+1)+1);
        if(!out)return JS_ThrowOutOfMemory(ctx);
        int used=slot->copy(out);
        JSValue text=JS_NewStringLen(ctx,out,used);
        free(out);
        return text;
    } else return JS_FALSE;
    return JS_TRUE;
}
}
