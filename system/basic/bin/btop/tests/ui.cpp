// Replay real frames through FootGrid from system/basic/bin/btop:
// cc -c ui.c -o /tmp/btop-ui.o
// c++ -std=c++17 tests/ui.cpp /tmp/btop-ui.o -o /tmp/btop-ui && /tmp/btop-ui
extern "C" {
#include "../btop.h"
}
#include "../../../../xwin/apps/foot/FootGrid.h"
#include <assert.h>
#include <initializer_list>
#include <stdio.h>
#include <string.h>

static char frame[256*1024+1];
static bt_proc processes[192];
static bt_sample s{};
static bt_view v{};
static int order[192], depth[192];

static void render() {
    int n=bt_draw(frame,sizeof(frame)-1,&s,&v);
    assert(n>0 && n<(int)sizeof(frame));
    frame[n]=0;
    assert(n==(int)strlen(frame));
    assert(!strstr(frame,"\033]"));
}

int main() {
    s.procs=processes;
    s.cores=4;
    s.disk_ok=s.net_ok=1;
    s.count=192;
    s.total=1024*1024*128;
    s.used=s.total/2;
    for (int i=0;i<s.count;i++) {
        bt_proc &p=processes[i];
        p.pid=order[i]=i;
        depth[i]=i/2;
        snprintf(p.name,sizeof(p.name),"proc%d",i);
        strcpy(p.user,"alice");
        strcpy(p.cmd,"malicious\033]52;c;test\007");
        strcpy(p.state,"ready");
        p.mem=65536;
        p.cpu=i*5;
        p.threads=4;
    }
    v.ms=1000;
    v.order=order;
    v.depth=depth;
    v.shown=s.count;
    for (int i=0;i<400;i++) {
        s.cpu=(i*67)%1001;
        s.rx=s.wr=i%3?0:UINT64_MAX;
        s.rd=s.tx=i%2?1000:5000;
        bt_record(&s);
    }
    v.boxes=15;
    v.rows=21;
    v.cols=126;
    assert(bt_draw(frame,10,&s,&v)<0);
    render();
    printf("126x21 frame %zu bytes\n",strlen(frame));
    Ewok::FootGrid grid;
    assert(grid.resize(v.rows,v.cols));
    grid.feed(frame,strlen(frame));
    assert(grid.visible(0)[1].code==0x250c);
    assert((grid.visible(0)[1].ink.fg&0xffffff)==0x58d6cb);
    assert(grid.visible(20)[1].code=='b');
    assert(strstr(frame,"proc0") && strstr(frame,"alice"));
    assert(strstr(frame,"50.0%") && strstr(frame,"1000ms"));
    v.selected=191;
    render();
    assert(v.offset>0 && strstr(frame,"proc191"));
    v.mode=BT_DETAIL;
    render();
    assert(strstr(frame,"Process details") && strstr(frame,"malicious?]"));
    v.mode=BT_KILL;
    render();
    assert(strstr(frame,"SIGKILL"));
    v.mode=BT_MENU;
    render();
    assert(strstr(frame,"btop menu"));
    v.mode=BT_HELP;
    render();
    assert(strstr(frame,"Key bindings"));
    v.mode=BT_NORMAL;
    v.rows=20; v.cols=62;
    s.net_ok=s.disk_ok=0;
    render();
    assert(strstr(frame,"n/a") && strstr(frame,"proc191"));
    v.shown=0; v.selected=0;
    render();
    assert(strstr(frame,"No matching"));
    v.shown=s.count; v.tree=1;
    s.net_ok=s.disk_ok=1;
    for (int w: {1,53,54,62,80,126,320})
        for (int h: {1,9,10,13,21,160})
            for (int mask=1;mask<16;mask++) {
                v.cols=w; v.rows=h; v.boxes=mask;
                v.selected=166;
                v.mode=mask%6;
                render();
            }
    puts("PASS btop UI layout, rates, cell colors, scroll, injection, modes and viewports");
}
