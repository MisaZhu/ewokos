"""Run once in a disposable P6/P7 source tree; rebuild libx and apps.
Each P7_FLIP reports workspace ID, version (P6=0), rectangles (0=full),
pixels copied, full pixels and whether the two complete images differ.
Do not use this serial/memcmp build to measure frame rates.
"""
from pathlib import Path

path = Path(__file__).resolve().parents[1] / "src/xwin.c"
source = path.read_text()
begin = "    /* ws_g now contains the frame that was just published"
patch = "        graph_blt(&g, d.x, d.y, d.w, d.h, &front, d.x, d.y, d.w, d.h);"
guard = "static bool xwin_flip_locked(xwin_t* xwin) {"
for target in (begin, patch, guard):
    if source.count(target) != 1 or "P7_FLIP" in source:
        raise ValueError("Unexpected or already instrumented source")
version = ("(xwin->damage_list.version+1u ? xwin->damage_list.version+1u : 1u)"
           if "damage_can_copy(" in source else "0u")
source = source.replace(guard,guard+"\n    unsigned copied=0, regions=0;")
source = source.replace(patch,patch+"\n        copied+=d.w*d.h; regions++;")
source = source.replace(begin,r'''    unsigned total=g.w*g.h;
    int mismatch=g.w!=front.w || g.h!=front.h ||
        memcmp(g.buffer,front.buffer,total*sizeof(uint32_t))!=0;
    printf("P7_FLIP %d %u %u %u %u %d\n",xwin->ws_g_shm_id,
        '''+version+''',regions,regions?copied:total,total,mismatch);
'''+begin)
path.write_text("#include <stdio.h>\n"+source)
