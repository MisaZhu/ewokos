"""Host regression for the production bridge with a read-and-clear dirty latch."""
from pathlib import Path
import subprocess
import tempfile

source = (Path(__file__).resolve().parents[1] / 'bridge.c').read_text()
callbacks = source[source.index('void nsh_desktop_event('):source.index('int nsh_test_step(')]
stubs = """
#include <assert.h>
#include <stdbool.h>
#include <string.h>
typedef int JSValue;
static int ctx, layout_surface, failed, budget, passes, pending;
static int dirty, result, writes, request, classified, mask;
static int signal_dirty(void){int d=dirty;dirty=0;return d;}
static int JS_NewInt32(int c,int n){return n;}
static void desktop_dispatch_begin(void){classified=0;}
static void desktop_dispatch_end(int id,bool changed){
    if(changed && !classified)mask|=1<<id;
}
static int call(const char *name,int argc,int *args,int *out){
    if(out)*out=result;
    dirty|=writes;
    if(request){mask|=request;classified=1;}
    return 0;
}
static void layout_legacy_clear(void){}
static void layout_release(int id){}
static void widgets_window(int id,int e){}
static void layout_reset(void){}
static void nsh_sound_pump(void){}
"""
checks = """
int main(void){
    for(int handled=0;handled<=1;handled++)
        for(int touch=0;touch<=1;touch++){
            result=handled;writes=touch;
            assert(nsh_scroll(1,2,3)==(handled||touch));
            writes=0;
            assert(!nsh_tick());
        }
    for(int event=1;event<=4;event++){
        writes=1;request=4;mask=0;
        nsh_desktop_event(1,event);
        assert(mask==4);
        writes=request=0;
        assert(!nsh_tick());
        writes=1;mask=0;
        nsh_desktop_event(1,event);
        assert(mask==(event==1?1:2));
        assert(!dirty);
    }
    dirty=1;writes=0;
    nsh_desktop_event(0,0);
    assert(dirty);
    nsh_render(10,10);
    assert(pending && !dirty);
    writes=1;result=1;mask=0;request=4;
    assert(nsh_key(1,1,0,0)==-1);
    assert(mask==4 && !dirty);
}
"""
with tempfile.TemporaryDirectory() as tmp:
    test = Path(tmp) / 'dispatch'
    subprocess.run(['cc', '-std=c99', '-x', 'c', '-', '-o', str(test)],
                   input=stubs + callbacks + checks, text=True, check=True)
    subprocess.run([str(test)], check=True)
