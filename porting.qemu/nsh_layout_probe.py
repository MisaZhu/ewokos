"""Instrument a disposable source copy before rebuilding nsh for QEMU.
Run from the root of the isolated checkout. Copy res/runtime.js and the
rebuilt binary to the guest. The output emitted after layout contains
input sequence, elapsed ns, calls, input rows, returned boxes, input ns,
compute ns, output ns, created, removed, moved, updated, rebuilds, measures,
failures. Sequence zero is before the first input. Use NSH_HIT and NSH_RESULT
markers in Gallery for the actual interaction window. Timer-only frames which
bypass layout do not emit a sample. NSH_LAYOUT precedes inspectGalleryFrame.
The corresponding NSH_RENDER follows flushDerived, possibly after NSH_RESULT:
seq, frame id, visit, selectors, layout, paint, submit, total (ns). The last
field includes setup and teardown but excludes logging and frame inspection. P3 has no detailed mutation counters.
"""
from pathlib import Path

PROBE = r"""
#include <ewoksys/kernel_tic.h>
static uint64_t phase_ns[3], ticks[9];
static uint32_t frame_id;
static uint32_t seq, counts[10];
static uint64_t stamp(void) {
    uint64_t now = 0;
    kernel_tic_nsec(&now);
    return now;
}
void nsh_layout_boundary(int begin) {
    static uint64_t before;
    uint64_t t = stamp();
    if (begin) before = t;
    else phase_ns[1] += t - before;
}
static JSValue audit(JSContext *ctx, JSValueConst self, int argc, JSValueConst *argv) {
    int phase = argc ? JS_VALUE_GET_INT(argv[0]) : 0;
    if ((unsigned)phase >= 9) return JS_UNDEFINED;
    ticks[phase] = stamp();
    if (!phase) {
        frame_id++;
        memset(phase_ns,0,sizeof phase_ns);
        memset(counts,0,sizeof counts);
    } else if (phase == 6) {
        printf("NSH_LAYOUT %u %llu %u %u %u %llu %llu %llu %u %u %u %u %u %u %u\n",
            seq,(unsigned long long)(ticks[4]-ticks[3]),counts[0],counts[1],counts[2],
            (unsigned long long)phase_ns[0],(unsigned long long)phase_ns[1],
            (unsigned long long)phase_ns[2],counts[3],counts[4],counts[5],
            counts[6],counts[7],counts[8],counts[9]);
    } else if (phase == 8) {
        printf("NSH_RENDER %u %u %llu %llu %llu %llu %llu %llu\n",
            seq,frame_id,(unsigned long long)(ticks[2]-ticks[1]),
            (unsigned long long)(ticks[3]-ticks[2]),(unsigned long long)(ticks[4]-ticks[3]),
            (unsigned long long)(ticks[5]-ticks[4]),(unsigned long long)(ticks[6]-ticks[5]),
            (unsigned long long)(ticks[6]-ticks[0]+ticks[8]-ticks[7]));
    }
    return JS_UNDEFINED;
}
"""


def sub(source, anchor, replacement):
    if source.count(anchor) != 1:
        raise ValueError(f"Unexpected source around {anchor}")
    return source.replace(anchor, replacement)


def instrument(root):
    c = root / "bridge.c"
    js = root / "res/runtime.js"
    rust = root / "rust/ffi.rs"
    src = c.read_text()
    runtime = js.read_text()
    for phase, anchor in enumerate((
        "    globalThis.render=(w,h)=>{",
        "      if(!owner)visit(root,-1,w);",
        "      finishSelectors();",
        "      layout(w,h,previous,0);",
        "      if(changed)layout(w,h,previous,1);",
        "      if(nodes.items)flushWidgets(w,h,previous);",
        "      if(labels){",
        "    };\n  }\n  function targets(kind,x,y,value) {",
        "      flushDerived();",
    )):
        hook = f"      __layoutAudit({phase});"
        runtime = sub(runtime, anchor, anchor + "\n" + hook if phase in (0, 4, 8)
                      else hook + "\n" + anchor)
    def insert(anchor, pre="", post=""):
        nonlocal src
        src = sub(src, anchor, pre + anchor + post)
    insert("void register_widgets(JSContext *,JSValueConst);", PROBE)
    insert("    register_widgets(ctx,global);", post="""
    JS_SetPropertyStr(ctx,global,"__layoutAudit",JS_NewCFunction(ctx,audit,"__layoutAudit",0));""")
    for kind in ("scroll", "drag", "hover", "press", "key"):
        line = next(s for s in src.splitlines() if s.startswith("int nsh_"+kind+"("))
        insert(line, post="\n    seq++;")
    insert("    int64_t count;\n    if(argc!=3", "    uint64_t ta=stamp();\n")
    insert("    if(JS_IsException(native_call(c,self,2,args,1))) return JS_EXCEPTION;",
           "    uint64_t tb=stamp();\n", "\n    uint64_t tc=stamp();")
    insert("    return boxes;", """    phase_ns[0]+=tb-ta;
    phase_ns[1]+=tc-tb;
    phase_ns[2]+=stamp()-tc;
    counts[0]++; counts[1]+=count; counts[2]+=count;
""")
    if "nativeLayoutPatch" in src:
        rs = rust.read_text()
        for mark, val in (("BEGIN", 1), ("END", 0)):
            anchor = "// P4_COMPUTE_" + mark
            rs = sub(rs, anchor, anchor + '\n{ unsafe extern "C" { fn nsh_layout_boundary(begin:i32); } unsafe { nsh_layout_boundary('+str(val)+'); } }')
        insert("    // P4_INPUT", post="\n    uint64_t ta=stamp(), prev=phase_ns[1];")
        insert("    // P4_OUTPUT", post="""
    uint64_t tc=stamp();
    phase_ns[0]+=tc-ta-(phase_ns[1]-prev);
    counts[0]++; counts[1]+=nrows; counts[2]+=changed<0?0:changed;
    counts[3]+=stats.created; counts[4]+=stats.removed; counts[5]+=stats.moved;
    counts[6]+=stats.updated; counts[7]+=stats.rebuilds; counts[8]+=stats.measures;
    counts[9]+=changed<0;""")
        insert("    // P4_DONE", post="\n    phase_ns[2]+=stamp()-tc;")
        rust.write_text(rs)
    js.write_text(runtime)
    c.write_text(src)


if __name__ == "__main__":
    instrument(Path("system/xwin/apps/nsh"))
