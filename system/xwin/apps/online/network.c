#include "online.h"
#include <ewoksys/vdevice.h>
#include <tinyjson/tinyjson.h>

typedef struct { char ssid[33],auth[16]; int rssi; } ap_t;
static ap_t list[48],chosen;
static int count,top,available;
static char address[64],state[72];
static uint64_t due,deadline;
static char pending[33];

static void wipe(char *p,size_t n) {
    volatile char *s=p;
    while(n--) *s++=0;
}

static json_var_t *query(const char *device,const char *cmd) {
    char *s=dev_cmd(device,cmd);
    if(!s) return NULL;
    json_var_t *result=json_parse_str(s);
    free(s);
    return result;
}

static void refresh(void) {
    json_var_t *obj=query("/dev/wl0","state");
    available=obj!=NULL;
    if(obj) {
        const char *link=json_get_str_def(obj,"state","unknown");
        const char *ssid=json_get_str_def(obj,"ssid","");
        snprintf(state,sizeof(state),"Wi-Fi   %.16s   %.32s",link,ssid);
        if(*pending && !strcmp(link,"connected") && !strcmp(ssid,pending)) {
            strcpy(status,"Wi-Fi connected");
            *pending=0;
        }
        json_var_unref(obj);
    } else strcpy(state,"Wi-Fi unavailable");
    obj=query("/dev/net0","ip");
    strcpy(address,obj ? "IP   Offline":"IP   Network service unavailable");
    if(obj) {
        for(unsigned i=0;i<json_var_array_size(obj);i++) {
            json_var_t *row=json_var_array_get_var(obj,i);
            if(!row) continue;
            const char *ip=json_get_str_def(row,"ip","");
            if(!*ip || !strncmp(ip,"127.",4) || !strcmp(ip,"0.0.0.0")) continue;
            snprintf(address,sizeof(address),"IP   %.45s",ip);
            break;
        }
        json_var_unref(obj);
    }
    count=0;
    obj=available ? query("/dev/wl0","list"):NULL;
    if(obj) {
        for(unsigned i=0;i<json_var_array_size(obj) && count<48;i++) {
            json_var_t *row=json_var_array_get_var(obj,i);
            if(!row) continue;
            const char *ssid=json_get_str_def(row,"ssid","");
            if(!*ssid || strlen(ssid)>32) continue;
            ap_t *ap=&list[count++];
            strcpy(ap->ssid,ssid);
            snprintf(ap->auth,sizeof(ap->auth),"%s",json_get_str_def(row,"auth",""));
            ap->rssi=json_get_int_def(row,"rssi",0);
        }
        json_var_unref(obj);
    }
    if(top>=count) top=0;
    if(*pending && (!available || kernel_tic_ms(0)>=deadline)) {
        strcpy(status,"Connection not confirmed. Check the adapter and passphrase.");
        *pending=0;
    }
    if(!available) {
        *chosen.ssid=0;
        wipe(field,sizeof(field));
        if(editing) edit(0);
    }
    dirty=1;
    due=kernel_tic_ms(0)+2500;
}

static void scan(void) {
    char *s=dev_cmd("/dev/wl0","scan");
    strcpy(status,s ? "Scan requested. Choose a network below.":"No Wi-Fi adapter available");
    klog("ONLINE_SCAN %d\n",s!=NULL);
    free(s);
    refresh();
}
static void start(const char *unused) { refresh(); if(available) scan(); }
static void submit(void) {
    if(!available || !*chosen.ssid) { scan(); return; }
    if(strpbrk(chosen.ssid," \r\n\t") || strpbrk(field," \r\n\t")) {
        strcpy(status,"The Wi-Fi driver cannot accept spaces in network names or keys.");
        return;
    }
    if(strlen(field)<8) { strcpy(status,"Enter an 8 to 63 character passphrase."); return; }
    char cmd[128];
    snprintf(cmd,sizeof(cmd),"connect %s %.63s",chosen.ssid,field);
    char *ret=dev_cmd("/dev/wl0",cmd);
    wipe(cmd,sizeof(cmd));
    wipe(field,sizeof(field));
    edit(0);
    *pending=0;
    if(ret && !strstr(ret,"failed") && !strstr(ret,"error") && !strstr(ret,"invalid")) {
        strcpy(pending,chosen.ssid);
        deadline=kernel_tic_ms(0)+15000;
        strcpy(status,"Connecting...");
    } else strcpy(status,"Connection request failed");
    if(ret) wipe(ret,strlen(ret));
    free(ret);
    refresh();
}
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
