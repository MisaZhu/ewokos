/* cc -std=c99 -Wall -Wextra -Werror tests/gk-input.c -o test-touch */
#include "../gk-input.h"
#include <assert.h>

static gk_touch_t panel={
    .xmax=2560,.ymax=1600,.xoff=-1,.yoff=-1,.xrev=1,.primary=-1
};
static int count,events[10],px[10],py[10];
static void trace(int x,int y,int state) {
    assert(count<10);
    px[count]=x;
    py[count]=y;
    events[count++]=state;
}
static void record(unsigned state,unsigned x,unsigned y) {
    gk_record(&panel,(gk_record_t){state,x,y},2560,1600,trace);
}
static void edge(unsigned state,unsigned x,unsigned y) {
    record(0x8000,1,0);
    record(state,x,y);
}
int main(void) {
    assert(sizeof(gk_record_t)==6);
    edge(0x8103,0,0);
    edge(0x8203,4,2);
    assert(!count);
    edge(0x8303,4,2);
    assert(count==2 && events[0]==GK_DOWN && events[1]==GK_UP);
    assert(px[0]==2559 && py[0]==1599 && px[1]==2555 && py[1]==1597);
    edge(0x8100,2559,1599);
    edge(0x8200,2539,1599);
    edge(0x8300,2539,1599);
    assert(count==5 && events[2]==GK_DOWN && events[3]==GK_DRAG && events[4]==GK_UP);
    assert(px[2]==0 && py[2]==0 && px[3]==20);
    edge(0x8101,1,1);
    edge(0x8401,1,1);
    record(0x8000,2,0);
    record(0x8101,10,10);
    record(0x8102,100,100);
    edge(0x8301,10,10);
    edge(0x8302,100,100);
    assert(count==5 && !panel.down && panel.primary==-1);
    edge(0x8104,10,10);
    edge(0x8204,100,100);
    record(0x8000,2,0);
    record(0x8204,101,101);
    record(0x8204,102,102); /* duplicate slot cancels the drag */
    assert(count==9 && events[8]==GK_UP && !panel.dragging && !panel.down);
    record(0x8000,11,0);
    record(0x8104,102,102);
    edge(0x8304,102,102);
    assert(count==9 && panel.primary==-1);
    return 0;
}
