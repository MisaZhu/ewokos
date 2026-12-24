// Stateless NSH bindings, shared by Wayland and the XWin adapter. No borrowed
// QuickJS string or client framebuffer survives a call.
static JSValue numbers(JSContext *ctx,const int *values,int count) {
    JSValue result=JS_NewArray(ctx);
    if(JS_IsException(result))return result;
    for(int i=0;i<count;i++) {
        if(JS_SetPropertyUint32(ctx,result,i,JS_NewInt32(ctx,values[i]))<0) {
            JS_FreeValue(ctx,result);
            return JS_EXCEPTION;
        }
    }
    return result;
}

static JSValue visibleRows(JSContext *ctx,JSValueConst,int argc,JSValueConst *args) {
    int32_t v[4];
    if(argc!=4)return JS_ThrowTypeError(ctx,"expected viewport");
    for(int i=0;i<4;i++)if(JS_ToInt32(ctx,&v[i],args[i]))return JS_EXCEPTION;
    NativeSurface::Band band=NativeSurface::Band::visible(v[0],v[1],v[2],v[3]);
    const int result[]={band.first,band.end,band.offset};
    return numbers(ctx,result,3);
}

static JSValue coast(JSContext *ctx,JSValueConst,int argc,JSValueConst *args) {
    int32_t v[4];
    if(argc!=4)return JS_ThrowTypeError(ctx,"expected viewport, velocity and time");
    for(int i=0;i<4;i++)if(JS_ToInt32(ctx,&v[i],args[i]))return JS_EXCEPTION;
    if(v[0]<0 || v[0]>v[1])return JS_ThrowRangeError(ctx,"invalid viewport");
    NativeSurface::Viewport view{v[0],v[1]};
    int next=view.coast(v[2],v[3]);
    const int result[]={view.offset,next};
    return numbers(ctx,result,2);
}

static JSValue fitsText(JSContext *ctx,JSValueConst,int argc,JSValueConst *args) {
    if(argc!=1 || !JS_IsString(args[0]))return JS_FALSE;
    size_t bytes;
    const char *s=JS_ToCStringLen(ctx,&bytes,args[0]);
    if(!s)return JS_EXCEPTION;
    JS_FreeCString(ctx,s);
    return JS_NewBool(ctx,bytes<=65535);
}

static JSValue textPlan(JSContext *ctx,JSValueConst,int argc,JSValueConst *args) {
    using NativeSurface::Edit;
    int32_t action,caret,anchor;
    if(argc!=5 || !JS_IsString(args[0]))return JS_ThrowTypeError(ctx,"expected editor state");
    if(JS_ToInt32(ctx,&action,args[1]) || JS_ToInt32(ctx,&caret,args[2]) ||
        JS_ToInt32(ctx,&anchor,args[3]))return JS_EXCEPTION;
    if(action<Edit::Insert || action>Edit::Place)return JS_ThrowRangeError(ctx,"unknown edit action");
    size_t bytes;
    const char *s=JS_ToCStringLen(ctx,&bytes,args[0]);
    if(!s)return JS_EXCEPTION;
    Edit edit=Edit::plan(s,bytes,static_cast<Edit::Action>(action),caret,anchor,JS_ToBool(ctx,args[4]));
    JS_FreeCString(ctx,s);
    const int result[]={edit.begin,edit.end,edit.cursor,edit.anchor};
    return numbers(ctx,result,4);
}

static JSValue textLines(JSContext *ctx,JSValueConst,int argc,JSValueConst *args) {
    int32_t size,width;
    if(argc!=3 || !JS_IsString(args[0]))return JS_ThrowTypeError(ctx,"expected document and geometry");
    if(JS_ToInt32(ctx,&size,args[1]) || JS_ToInt32(ctx,&width,args[2]))return JS_EXCEPTION;
    if(size<1 || size>128 || width<=0)return JS_ThrowRangeError(ctx,"invalid editor geometry");
    size_t bytes;
    const char *s=JS_ToCStringLen(ctx,&bytes,args[0]);
    if(!s)return JS_EXCEPTION;
    // At most one break per byte, plus the final (possibly empty) line.
    int32_t *rows=bytes<=65536 ? new (std::nothrow) int32_t[2*(bytes+1)] : nullptr;
    if(!rows) {
        JS_FreeCString(ctx,s);
        if(bytes>65536)return JS_ThrowRangeError(ctx,"editor limit exceeded");
        return JS_ThrowOutOfMemory(ctx);
    }
    size_t at=0;
    int ascii[128]={};
    NativeSurface::layout(s,bytes,width,[&](const char *p,int n) {
        unsigned lead=(unsigned char)*p;
        if(lead<128 && ascii[lead])return ascii[lead];
        char glyph[12]={};
        if(*p=='\t')memcpy(glyph,"    ",4);
        else if(n==4) {
            // Same supplementary fallback as displayString() in runtime.js.
            unsigned cp=((p[0]&7)<<18)|((p[1]&63)<<12)|((p[2]&63)<<6)|(p[3]&63);
            snprintf(glyph,sizeof glyph,"[U+%X]",cp);
        } else memcpy(glyph,p,n);
        int w=nsh_width(size,glyph);
        if(lead<128)ascii[lead]=w;
        return w;
    },[&](NativeSurface::Line line) {
        rows[at++]=line.begin;
        rows[at++]=line.end;
    });
    JS_FreeCString(ctx,s);
    JSValue result=JS_NewArrayBufferCopy(ctx,reinterpret_cast<uint8_t*>(rows),at*sizeof(*rows));
    delete[] rows;
    return result;
}
