#include "online.h"
#include "network.inc"

static void start(const char *unused) { refresh(); if(available) scan(); }
static void scroll(int by) {
    int max=count-(height-258)/44;
    top+=by;
    if(top>max) top=max;
    if(top<0) top=0;
}
static void tap(int x,int y) {
    if(y<60 && x>=width-126) { scan(); return; }
    if(y>=149 && y<191 && *chosen.ssid) {
        if(x>=width-132) submit(); else edit(1);
        return;
    }
    if(y>=204 && y<height-42) {
        int i=top+(y-204)/44;
        if(i<count) {
            chosen=list[i];
            wipe(field,sizeof(field));
            snprintf(status,sizeof(status),"Selected: %s",chosen.ssid);
            edit(1);
        }
    }
}
static void paint(void) {
    button(width-126,9,106,"Rescan",BLUE);
    label(22,76,state,17,INK);
    label(22,109,address,15,MUTED);
    entry(20,149,width-164,*chosen.ssid ? "Passphrase":"Select a network",1);
    button(width-132,149,112,"Connect",*chosen.ssid && available ? TEAL:PLATE);
    if(!count) {
        graph_fill_round(canvas,20,214,width-40,122,14,WHITE);
        label(40,239,available ? "No networks found":"Wi-Fi adapter unavailable",18,INK);
        label(40,280,"Use Rescan to check again.",15,MUTED);
    }
    for(int i=top;i<count;i++) {
        int y=204+(i-top)*44;
        if(y+40>height-38) break;
        graph_fill_round(canvas,20,y,width-40,40,10,!strcmp(chosen.ssid,list[i].ssid) ? PLATE:WHITE);
        label(32,y+10,list[i].ssid,15,INK);
        char details[48];
        snprintf(details,sizeof(details),"%.12s  %d dBm",list[i].auth,list[i].rssi);
        if(width>=600) label(width-256,y+10,details,14,MUTED);
    }
}
static int tick(uint64_t now) { if(now>=due) refresh(); return 250; }
static void finish(void) { wipe(field,sizeof(field)); }
const page_t network={"network","Network",start,paint,tap,submit,scroll,tick,finish};
