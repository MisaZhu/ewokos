"""Instrument a disposable xserverd source tree (P6 or P7), never production.

P7_DRAW ws_shm width height opaque_rects opaque_pixels compose_device
        compose_cpu compose_failed mismatched_visible_rects touched_bounds_pixels
Device indicates route, not a guarantee of hardware execution.
"""
from pathlib import Path
import sys

root = Path(sys.argv[1]) if len(sys.argv)>1 else Path.cwd()

def apply(name, edits):
    path = root/name
    source = path.read_text()
    if 'p7_' in source:
        raise ValueError(f"{name} already instrumented")
    for marker, replacement in edits:
        if source.count(marker) != 1:
            raise ValueError(marker)
        source = source.replace(marker, replacement)
    path.write_text(source)


apply("xgpu.c", [
    ("static unsigned opaque_hits;", """unsigned p7_device,p7_cpu,p7_fail,p7_hits,p7_pixels,p7_bad;
static unsigned opaque_hits;"""),
    ("++opaque_hits;", "++p7_hits; p7_pixels+=w*h; ++opaque_hits;"),
    ("record(path,graph_blt_routed(src,sx,sy,sw,sh,dst,dx,dy,dw,dh));", """
    int result=graph_blt_routed(src,sx,sy,sw,sh,dst,dx,dy,dw,dh);
    if(path==X_COMPOSE) {
        if(result>0)p7_device++;
        else if(result==0)p7_cpu++;
        else p7_fail++;
    }
    record(path,result);""")])
apply("xrender.c", [
    ("x_gpu_opaque_hit(part.w, part.h);","""x_gpu_opaque_hit(part.w, part.h);
            extern unsigned p7_bad;
            grect_t clipped=part;
            if(rect_clip_to_graph(disp_g,&clipped)){
                for(int line=clipped.y;line<clipped.y+clipped.h;line++){
                    if(memcmp(disp_g->buffer+line*disp_g->w+clipped.x,
                        ws->buffer+(line-win->xinfo->wsr.y)*ws->w+clipped.x-win->xinfo->wsr.x,
                        clipped.w*sizeof(uint32_t))){
                        p7_bad++;
                        break;
                    }
                }
            }""")])
marker = "if(draw_win(display->g, x, win, &win_dirty) == 0) {"
apply("xrepaint.c", [
    ('#include "xrepaint.h"', '#include "xrepaint.h"\n#include <ewoksys/klog.h>'),
    (marker, """extern unsigned p7_device,p7_cpu,p7_fail,p7_hits,p7_pixels,p7_bad;
                    p7_device=p7_cpu=p7_fail=p7_hits=p7_pixels=p7_bad=0;
                    """+marker+r"""
                        static int p7_tty=-1;
                        if(win->accept_ms && p7_tty<0)p7_tty=open("/dev/tty0",O_WRONLY);
                        if(win->accept_ms && p7_tty>=0)
                            flog(p7_tty,"P7_DRAW %d %d %d %u %u %u %u %u %u %u\n",
                                win->xinfo->ws_g_shm_id,win->xinfo->wsr.w,win->xinfo->wsr.h,
                                p7_hits,p7_pixels,p7_device,p7_cpu,p7_fail,p7_bad,
                                (unsigned)win_dirty.w*win_dirty.h);""")])
