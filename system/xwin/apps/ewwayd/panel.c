#include "state.h"
#include "native.h"
#include "services.h"
#include "lock.h"
#include "panel.h"
#include "shell.h"
#include "chrome.h"
#include <stdio.h>
#include <ewoksys/kernel_tic.h>

static int opened,dark,history,page;
enum { WIDTH=368, MARGIN=12, PANEL_TOP=48, ROW=62 };
static int left(void) { return ui_width()-WIDTH-MARGIN; }
static int rows(void) {
    int n=(ui_height()-178)/ROW;
    return n<1 ? 1:n>5 ? 5:n;
}
static int height(void) { return history ? 118+rows()*ROW:368; }

/* Animate only the accent rule. Two cheap presents permit at most six
 * extra small damage updates. Back pressure finishes the rule at once. */
static int spare,progress=96;
static uint64_t since;
void panel_budget(unsigned elapsed) {
    if(elapsed>=10) spare=0;
    else if(spare<2) spare++;
}

void panel_tick(uint64_t now) {
    if(!opened || progress==96) return;
    if(spare<2 || now-since>=96) progress=96;
    else if(now-since>=(unsigned)(progress+16)) progress+=16;
    else return;
    scene_damage(ui_bounds(left()+16,PANEL_TOP+44,96,3));
}

void panel_theme(int enabled) { dark=!!enabled; }
int panel_dark(void) { return dark; }
int panel_open(void) { return opened; }
int panel_history(void) { return opened && history; }
void panel_show(int notices) {
    since=kernel_tic_ms(0);
    progress=spare>=2 ? 0:96;
    opened=redraw=1;
    history=!!notices;
    page=0;
    if(history) services_read();
    klog("SHELL_PANEL 1\n");
}
void panel_close(void) {
    if(!opened) return;
    opened=history=page=0;
    redraw=1;
    klog("SHELL_PANEL 0\n");
}

/* Reserve the P7 input controls at the far right. On compact desktops only
 * show the clock and unread marker here. The panel always has all values. */
static int bar_width(void) {
    int available=ui_width()-248-(ui_width()>=976 ? 674:ui_width()>=752 ? 474:ui_width()>=620 ? 268:124);
    return available>556 ? 556:available<32 ? 32:available;
}
void panel_bar(graph_t *g) {
    int w=bar_width(),x=ui_width()-248-w;
    const service_state_t *s=services_get();
    ui_round(g,x,4,w,dpi_active() ? 36:32,10,opened ? chrome_accent():bar_card());
    char text[64],power[24]="Bat --";
    if(s->battery>=0) snprintf(power,sizeof(power),"%s%d%%",s->charging>0 ? "+":"Bat ",s->battery);
    const char *clock=*s->clock ? s->clock:"--:--";
    if(w>=540) {
        char vol[12]="--",light[12]="--";
        if(s->volume>=0) snprintf(vol,sizeof(vol),"%d%%",s->volume);
        if(s->brightness>=0) snprintf(light,sizeof(light),"%d%%",s->brightness);
        snprintf(text,sizeof(text),"%.15s  %s  Vol %s  Light %s  %s",*s->network ? s->network:"Network --",power,vol,light,clock);
    } else if(w>=350) snprintf(text,sizeof(text),"%.15s  %s  %s",*s->network ? s->network:"Network --",power,clock);
    else if(w>=190) snprintf(text,sizeof(text),"%s  %s",power,clock);
    else snprintf(text,sizeof(text),"%s",clock);
    if(w>=76) shell_body(g,x+10,11,w-34,text,dpi_active() ? 16:14,opened ? theme_current()->on_accent:bar_ink());
    if(w>84 || w<76) {
        int r=x+w-22;
        for(int i=0;i<2;i++) {
            ui_rect(g,r-6,15+i*9,15,2,opened ? theme_current()->on_accent:bar_ink());
            ui_rect(g,r-4+i*7,13+i*9,4,6,opened ? theme_current()->on_accent:bar_ink());
        }
    }
    if(s->unread) ui_round(g,x+w-10,4,9,9,4,0xffffac57);
}

static word ink(void) { return theme_current()->ink; }
static word muted(void) { return theme_current()->muted; }
static word card(void) { return classic_bar() && theme_current()->surface==0xffe4ebf5 ? 0xffe5edf7:theme_current()->surface; }
static void button(graph_t *g,int x,int y,int w,const char *name,int enabled) {
    ui_round(g,x,y,w,46,theme_current()->radius,enabled ? chrome_accent():card());
    shell_button(g,x+3,y+13,w-6,name,15,enabled ? theme_current()->on_accent:muted());
}

static void level(graph_t *g,int x,int y,const char *name,int value,int enabled) {
    char text[48];
    if(value>=0) snprintf(text,sizeof(text),"%s  %d%%",name,value);
    else snprintf(text,sizeof(text),"%s %s",name,enabled ? "Unset":"Unavailable");
    shell_label(g,x,y,text,enabled ? 15:13,enabled ? ink():muted());
    ui_round(g,x,y+26,193,6,3,card());
    if(value>0) ui_round(g,x,y+26,193*value/100,6,3,classic_bar() ? 0xff218d8e:theme_current()->focus);
    button(g,x+210,y-7,58,value<0 && enabled ? "25%":" -",enabled);
    button(g,x+278,y-7,58,value<0 && enabled ? "75%":" +",enabled);
}

static void notices(graph_t *g,const service_state_t *s,int x) {
    int n=rows(),y=PANEL_TOP+60;
    if(page && page*n>=(int)s->count) page=0;
    if(!s->count) shell_label(g,x,y+10,"No notifications",16,muted());
    for(int i=0;i<n && i+page*n<(int)s->count;i++) {
        const service_notice_t *m=&s->notices[i+page*n];
        ui_round(g,x,y+i*ROW,336,ROW-5,10,card());
        shell_heading(g,x+12,y+6+i*ROW,248,m->title,15,ink());
        shell_label(g,x+267,y+6+i*ROW,m->time,14,muted());
        shell_body(g,x+12,y+30+i*ROW,312,m->body,14,muted());
    }
    y+=n*ROW;
    button(g,x,y,95,"Back",1);
    button(g,x+106,y,118,"Next page",(int)s->count>n);
    button(g,x+235,y,101,"Clear",s->count>0);
}

void panel_paint(graph_t *g) {
    if(!opened) return;
    const service_state_t *s=services_get();
    int x=left()+16;
    ui_round(g,left(),PANEL_TOP+5,WIDTH,height(),theme_current()->radius*2,chrome_shadow());
    ui_round(g,left(),PANEL_TOP,WIDTH,height(),theme_current()->radius*2,chrome_paper());
    shell_heading(g,x,PANEL_TOP+16,300,history ? "Notifications":"Control center",19,ink());
    if(progress) ui_rect(g,x,PANEL_TOP+44,progress,3,classic_bar() ? 0xff218d8e:theme_current()->focus);
    shell_label(g,x+310,PANEL_TOP+16,"x",18,muted());
    if(history) { notices(g,s,x); return; }
    char text[80];
    snprintf(text,sizeof(text),"%s   %s",*s->date ? s->date:"Date --",*s->clock ? s->clock:"Time unavailable");
    shell_label(g,x,PANEL_TOP+54,text,15,muted());
    snprintf(text,sizeof(text),"Network    %.21s",*s->network ? s->network:"Unavailable");
    shell_label(g,x,PANEL_TOP+82,text,15,ink());
    if(s->battery<0) snprintf(text,sizeof(text),"Battery    Unavailable");
    else snprintf(text,sizeof(text),"Battery    %d%%  %s",s->battery,s->charging>0 ? "Charging":"");
    shell_label(g,x,PANEL_TOP+109,text,15,ink());
    button(g,x,195,162,dark ? "Light theme":"Dark theme",1);
    int can_lock=lock_available();
    button(g,x+174,195,162,can_lock ? "Lock screen":"Lock disabled",can_lock);
    snprintf(text,sizeof(text),"Notifications    %u unread",s->unread);
#ifndef EWWAYD_LEGACY
    if(native_mode) {
        snprintf(text,sizeof(text),"Notifications (%u)",s->unread);
        button(g,x,251,221,text,1);
        button(g,x+230,251,106,"Sleep",1);
    } else
#endif
        button(g,x,251,336,text,1);
    level(g,x,315,"Volume",s->volume,s->volume>=0);
    level(g,x,368,"Brightness",s->brightness,s->brightness_control);
}

int panel_mouse(int x,int y) {
    const service_state_t *s=services_get();
    if(y>=0 && y<bar_height() && x>=ui_width()-248-bar_width() && x<ui_width()-248) {
        if(opened) panel_close();
        else panel_show(0);
        return 1;
    }
    if(!opened) return 0;
    redraw=1;
    int u=x-left()-16;
    if(u< -16 || u>=WIDTH-16 || y<PANEL_TOP || y>=PANEL_TOP+height() || (u>=287 && y<PANEL_TOP+52))
        panel_close();
    else if(history) {
        int n=rows(),v=y-PANEL_TOP-60-n*ROW;
        if(v>=0 && v<46) {
            if(u>=0 && u<95) history=page=0;
            if(u>=106 && u<224) page=(page+1)*n<(int)s->count ? page+1:0;
            if(u>=235 && u<336) { services_clear(); page=0; }
        }
    } else if(y>=195 && y<241) {
        if(u>=0 && u<162) shell_set_dark(!dark);
        if(u>=174 && u<336 && lock_available()) {
            panel_close();
            if(lock_start()) services_notify("Lock screen","Unable to lock");
        }
    } else if(y>=251 && y<297 && u>=0 && u<336) {
#ifndef EWWAYD_LEGACY
        if(native_mode && u>=221) {
            if(u>=230) { panel_close(); native_standby(1); }
            return 1;
        }
#endif
        history=1;
        services_read();
        klog("SHELL_HISTORY %u\n",s->count);
    } else if((u>=210 && u<268) || (u>=278 && u<336)) {
        int light=y>=361 && y<407,volume=y>=308 && y<354;
        if((light && s->brightness_control) || (volume && s->volume>=0)) {
            int v=light ? s->brightness:s->volume,plus=u>=278;
            int target=v<0 ? (plus ? 75:25):v+(plus ? 10:-10);
            int min=light ? 3:0;
            target=target<min ? min:target>100 ? 100:target;
            if(light ? services_set_brightness(target):services_set_volume(target))
                services_notify("Controls","Adjustment unavailable");
        }
    }
    return 1;
}
