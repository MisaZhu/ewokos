#include <quickjs.h>
#include <graph/graph.h>
#include <math.h>

extern graph_t *nsh_shader_target(void);
extern int shade_surface(graph_t *g,const char *source,int *box,float *args);

static JSValue paint(JSContext *c,JSValueConst self,int argc,JSValueConst *argv) {
    (void)self;
    if(argc<9 || argc>1033)return JS_ThrowTypeError(c,"invalid shader arguments");
    int box[6];
    float args[1026]={0};
    for(int i=0;i<6;i++)if(JS_ToInt32(c,&box[i],argv[i+1]))return JS_EXCEPTION;
    for(int i=7;i<argc;i++){
        double v;
        if(JS_ToFloat64(c,&v,argv[i]))return JS_EXCEPTION;
        if(!isfinite(v)||fabs(v)>1e8)return JS_ThrowRangeError(c,"nonfinite shader input");
        args[i-7]=v;
    }
    const char *src=JS_ToCString(c,argv[0]);
    if(!src)return JS_EXCEPTION;
    int ret=shade_surface(nsh_shader_target(),src,box,args);
    JS_FreeCString(c,src);
    if(ret<0)return JS_ThrowInternalError(c,ret==-1?"Invalid or unsupported WGSL source or execution limit reached":"Shader snapshot failed");
    return JS_UNDEFINED;
}
void install_shader(JSContext *c, JSValueConst global){
    JS_SetPropertyStr(c,global,"nativeShader",JS_NewCFunction(c,paint,"nativeShader",9));
}
