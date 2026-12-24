"""Optional phase timing, in microseconds. Keep separate from JS work counters."""


def instrument(source, replace):
    def hook(before, after):
        nonlocal source
        source = replace(source, before, after)

    hook('globalThis.render=(w,h)=>{', 'globalThis.render=(w,h)=>{const tbegin=__logAudit();')
    hook('      flushDerived();', '      flushDerived();globalThis.__times.push(__logAudit()-tbegin);')
    hook('      if(!owner)visit(root,-1,w);', '      const t0=__logAudit();if(!owner)visit(root,-1,w);')
    hook('      finishSelectors();', '      const t1=__logAudit();finishSelectors();')
    hook('      layout(w,h,previous,0);', '      const t2=__logAudit();layout(w,h,previous,0);')
    hook('      if(changed)layout(w,h,previous,1);', '      if(changed)layout(w,h,previous,1);const t3=__logAudit();')
    hook('      if(nodes.items)flushWidgets(w,h,previous);',
         '      const t4=__logAudit();if(nodes.items)flushWidgets(w,h,previous);')
    # Last column (total render duration) appended after flushDerived.
    hook('if(labels){', 'globalThis.__times=[+!!owner,t1-t0,t2-t1,t3-t2,t4-t3,__logAudit()-t4];if(labels){')
    return source


def add_clock(bridge, replace):
    entry = 'int nsh_open(const char *path) {'
    bridge = replace(bridge, entry, '''#include <ewoksys/kernel_tic.h>
static JSValue audit_us(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args) {
    uint64_t ns;
    kernel_tic_nsec(&ns);
    return JS_NewFloat64(ctx, ns/1000);
}
''' + entry)
    register = '    register_widgets(ctx,global);'
    bridge = replace(bridge, register, '''    JS_SetPropertyStr(ctx,global,"__logAudit",JS_NewCFunction(ctx,audit_us,"__logAudit",0));
''' + register)
    # Report when the test checks the mounted state, outside the timed interval.
    read = '    JSValue func=JS_GetPropertyStr(ctx,global,fn);'
    return replace(bridge, read, r'''    if(!strcmp(fn,"benchState")) {
        extern const char *bench_mode;
        static const char report[]="JSON.stringify(globalThis.__times)";
        JSValue log=JS_Eval(ctx,report,sizeof(report)-1,"<audit>",JS_EVAL_TYPE_GLOBAL);
        if(JS_IsException(log)) {
            JS_FreeValue(ctx,global);
            return exception();
        }
        if(JS_IsString(log)) {
            const char *text=JS_ToCString(ctx,log);
            if(text)printf("AUDIT %s %s\n",bench_mode,text);
            JS_FreeCString(ctx,text);
        }
        JS_FreeValue(ctx,log);
    }
''' + read)
