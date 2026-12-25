// Host test: from system/basic/bin/tmux run
// c++ -std=c++17 -I. mux.cpp tests/mux_test.cpp -o /tmp/mux-test && /tmp/mux-test
#include "../mux.h"
#include "pane_pty.h"
#include "../../../../xwin/apps/foot/FootGrid.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static struct Pane {
    int rows, cols;
    bool eof;
    char output[PANE_READ_SIZE], input[PANE_READ_SIZE];
} p[PANE_SLOTS];
static bool fail;
static int opened;
int pane_open(int i, int rows, int cols) {
    assert(i>=0 && i<PANE_SLOTS && !p[i].rows);
    if (fail) return -1;
    ++opened;
    p[i].rows=rows;
    p[i].cols=cols;
    return 0;
}
int pane_resize(int i, int rows, int cols) {
    assert(p[i].rows && rows>0 && cols>0);
    p[i].rows=rows;
    p[i].cols=cols;
    return 0;
}
int pane_read(int i, char *buf, int cap) {
    assert(p[i].rows && cap>=PANE_READ_SIZE);
    if (p[i].eof) return -1;
    int len=strlen(p[i].output);
    memcpy(buf,p[i].output,len);
    p[i].output[0]=0;
    return len;
}
int pane_write(int i, const char *bytes, int len) {
    assert(p[i].rows && len<=PANE_WRITE_MAX);
    int offset=strlen(p[i].input);
    assert(offset+len<PANE_READ_SIZE);
    memcpy(p[i].input+offset,bytes,len);
    return 0;
}
void pane_close(int i) {
    assert(p[i].rows);
    --opened;
    p[i]={};
}
static const char *frame() {
    static char buf[256*1024+1];
    int n=mx_render(buf,sizeof(buf)-1);
    assert(n>0);
    buf[n]=0;
    return buf;
}
static void keys(const char *str) {
    assert(mx_input(str,strlen(str))==0);
}
int main() {
    assert(mx_init("test",25,81)==0 && opened==1);
    assert(mx_tick()==1 && mx_tick()==0);
    assert(mx_render(p[0].input,2)==-1);
    p[0].input[0]=0;
    strcpy(p[0].output,"\033[1;38;2;42;98;171m中文\033[m hi");
    assert(mx_tick()==1);
    keys("\002%");
    assert(p[0].cols==40 && p[1].cols==40);
    strcpy(p[1].output,"right");
    assert(mx_tick()==1);
    Ewok::FootGrid outer;
    assert(outer.resize(25,81));
    const char *screen=frame();
    outer.feed(screen,strlen(screen));
    assert(outer.visible(0)[0].code==0x4e2d);
    assert((outer.visible(0)[0].ink.fg&0xffffff)==0x2a62ab);
    assert(outer.visible(0)[40].code==0x2502);
    assert(outer.visible(0)[41].code=='r');
    assert(outer.x()==46 && outer.y()==0);
    assert((outer.visible(24)[80].ink.bg&0xffffff)==0xcd00);
    keys("x\002\033[");
    keys("Dleft\002o\002\"down");
    assert(!strcmp(p[1].input,"x") && !strcmp(p[0].input,"left"));
    assert(p[2].rows==11 && !strcmp(p[2].input,"down"));
    keys("\002\033[1;5A");
    assert(p[2].rows==12);
    keys("\002z");
    assert(p[2].rows==24 && p[2].cols==81);
    keys("\002z\002,build\r\002c");
    assert(strstr(frame(),"0:build-") && strstr(frame(),"1:sh*"));
    keys("\002w\033[A\r");
    assert(strstr(frame(),"0:build*"));
    keys("\002n\002&n");
    assert(opened==4);
    keys("\002&y");
    assert(opened==3);
    keys("\002?");
    assert(strstr(frame(),"Ctrl+b"));
    keys("q\002xY");
    assert(opened==2 && p[1].rows==24);
    assert(mx_resize(2,1)==0 && opened==2);
    assert(mx_resize(24,100)==0 && p[1].rows==23);
    fail=true;
    keys("\002%");
    assert(opened==2 && strstr(frame(),"Cannot open pane"));
    fail=false;
    keys("\002:split-window -v\r");
    assert(opened==3);
    strcpy(p[2].output,"copy this");
    assert(mx_tick()==1);
    keys("\002[0 $\r\002]");
    assert(!strcmp(p[2].input,"copy this"));
    for (int i=0;i<50;++i) strcat(p[2].output,"\r\nscroll");
    assert(mx_tick()==1);
    keys("\002[\033[5~");
    assert(strstr(frame(),"Copy [") && !strstr(frame(),"Copy [0/"));
    keys("q\002 \002 \002 ");
    assert(mx_input("\002d",2)==1 && opened==3);
    p[1].eof=p[0].eof=true;
    assert(mx_tick()==1 && opened==1);
    p[2].eof=true;
    assert(mx_tick()==-1 && opened==0);
    mx_destroy();

    assert(mx_init("many",24,80)==0);
    for (int i=0;i<20;i++) keys("\002c");
    assert(opened==PANE_SLOTS);
    keys("\002:select-window -t 12\r");
    assert(strstr(frame(),"12:sh*"));
    mx_destroy();
    assert(!opened);
    puts("tmux panes: OK");
}
