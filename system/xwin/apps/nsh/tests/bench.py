"""Generate test-only compilation units. Never overwrite deployed NSH resources."""
import json
from pathlib import Path
import sys


def replace(source, old, new):
    if source.count(old) != 1:
        raise ValueError("Unexpected NSH source around " + old)
    return source.replace(old, new)


out = Path(sys.argv[1])
if out.resolve() == Path.cwd():
    raise ValueError("Choose a private build directory")
main = replace(Path("main.c").read_text(), "int main(int argc,", "static int app_main(int argc,")
main = replace(main, "    nsh_render(g->w, g->h);", """    extern unsigned bench_frames;
    ++bench_frames;
    uint64_t render_start=bench_time();
    nsh_render(g->w, g->h);
    bench_stage(0,render_start);""")
main = replace(main, "static void app_loop(void *data) {", """static void app_loop(void *data) {
    extern int bench_probe(xwin_t *, int);
    if (bench_probe(data,1)) return;
    uint64_t loop_start=bench_time();""")
tick = "int changed = nsh_tick();"
indent = main[:main.index(tick)].rsplit("\n", 1)[-1]
main = replace(main, tick, ("\n" + indent).join((
    "uint64_t tick_start=bench_time();", tick, "bench_stage(3,tick_start);"
)))
main = "#include <stdint.h>\nstatic uint64_t bench_time(void);\nstatic void bench_stage(int,uint64_t);\n"+main
main = replace(main, "    desktop_pump(false);", """    desktop_pump(false);
    bench_stage(1,loop_start);
    if (bench_probe(win,0)) return;""")
(out / "main.c").write_text(main + '\n#include "tests/bench.c"\n')

bridge = Path("bridge.c").read_text()
# native_layout itself invokes native_call in C. Count only calls from JS.
bridge = replace(bridge, "int nsh_open(const char *path) {", """
extern unsigned bench_calls[4];
static JSValue counted_call(JSContext *c,JSValueConst self,int argc,JSValueConst *argv,int op) {
    ++bench_calls[op<=2 || op==5 ? 0 : op==6 || op==7 ? 2 : 1];
    return native_call(c,self,argc,argv,op);
}
int nsh_open(const char *path) {""")
bridge = replace(bridge, "JS_NewCFunctionMagic(ctx,native_call,", "JS_NewCFunctionMagic(ctx,counted_call,")
layout = "static JSValue native_layout(JSContext *c, JSValueConst self, int argc, JSValueConst *args) {"
bridge = replace(bridge, layout, layout+"\n    extern unsigned bench_calls[4]; ++bench_calls[0];")
if 'native_layout_patch(' in bridge:
    patch = layout.replace("native_layout(", "native_layout_patch(")
    bridge = replace(bridge, patch, patch+"\n    extern unsigned bench_calls[4]; ++bench_calls[0];")
if 'native_layout_dense(' in bridge:
    dense = layout.replace("native_layout(", "native_layout_dense(")
    bridge = replace(bridge, dense, dense+"\n    extern unsigned bench_calls[4]; ++bench_calls[0];")
widgets = Path("widgets.cpp").read_text()
register = 'extern "C" void register_widgets(JSContext *c,JSValueConst global) {'
widgets = replace(widgets, register, """
extern "C" unsigned bench_calls[4];
template<JSCFunction *F>
static JSValue counted_widget(JSContext *c,JSValueConst self,int argc,JSValueConst *args) {
    ++bench_calls[3];
    return F(c,self,argc,args);
}
""" + register)
import re
widgets = re.sub(r'(\{"nativeXwin(?!Stats)\w+",)(\w+),', r'\1counted_widget<\2>,', widgets)
if 'counted_widget<batch>' not in widgets:
    raise ValueError("Missing nativeXwinBatch")
(out / "widgets.cpp").write_text(widgets)
bridge = replace(bridge, "    register_widgets(ctx,global);", """    extern const char *bench_mode;
    JS_SetPropertyStr(ctx,global,"__nshTestRenderer",JS_NewString(ctx,bench_mode));
    register_widgets(ctx,global);""")
bridge = replace(bridge, '|| load(path,"loadApp");', '|| load("@bench",NULL) || load(path,"loadApp");')
trace = "--trace" in sys.argv[2:]
stages = "--stages" in sys.argv[2:]
if trace and stages:
    raise ValueError("Use separate builds for --trace and --stages")
if trace:
    from bench_trace import instrument
elif stages:
    from bench_stages import add_clock, instrument
embedded = []
for name in ("api", "base", "runtime", "desktop", "bench"):
    source = Path(("tests/" if name == "bench" else "res/") + name + ".js").read_text()
    if name == "runtime":
        if trace or stages:
            source = instrument(source, replace)
        source = replace(source, "if(labels){", "globalThis.__benchNodes=nodes;\n      if(labels){")
    path = "@bench" if name == "bench" else f"/apps/nsh/res/{name}.js"
    data = json.dumps(source, ensure_ascii=False).replace("?", r"\?")
    embedded.append(f'''    if (evaluate && !strcmp(path,"{path}")) {{
        static const char data[]={data};
        return JS_Eval(ctx,data,sizeof(data)-1,path,JS_EVAL_TYPE_GLOBAL);
    }}''')
bridge = replace(bridge, '    FILE *f = fopen(path,"rb");', "\n".join(embedded) + '\n    FILE *f = fopen(path,"rb");')
bridge += """
int bench_read(const char *fn, int *values, int count) {
    budget=100000;
    JSValue global=JS_GetGlobalObject(ctx);
    JSValue func=JS_GetPropertyStr(ctx,global,fn);
    JSValue ret=JS_Call(ctx,func,global,0,NULL);
    JS_FreeValue(ctx,func);
    JS_FreeValue(ctx,global);
    if(JS_IsException(ret)) return exception();
    int valid=JS_IsArray(ret);
    for(int i=0;valid && i<count;i++){
        JSValue item=JS_GetPropertyUint32(ctx,ret,i);
        valid=JS_IsNumber(item) && JS_ToInt32(ctx,&values[i],item)==0;
        JS_FreeValue(ctx,item);
    }
    JS_FreeValue(ctx,ret);
    return valid;
}
"""
if trace:
    bridge = replace(bridge, "    JSValue func=JS_GetPropertyStr(ctx,global,fn);", """
    if(!strcmp(fn,"benchState")) {
        extern const char *bench_mode;
        static const char report[]="JSON.stringify(globalThis.__work)";
        JSValue log=JS_Eval(ctx,report,sizeof(report)-1,"<bench>",JS_EVAL_TYPE_GLOBAL);
        const char *text=JS_ToCString(ctx,log);
        if(text)printf("NSH_WORK %s %s\\n",bench_mode,text);
        JS_FreeCString(ctx,text);
        JS_FreeValue(ctx,log);
    }
    JSValue func=JS_GetPropertyStr(ctx,global,fn);""")
elif stages:
    bridge = add_clock(bridge, replace)
(out / "bridge.c").write_text(bridge)
