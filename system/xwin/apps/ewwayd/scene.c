#include "state.h"
#include "shell.h"
#include <font/font.h>
#include <stdlib.h>

int desktop_w=640, desktop_h=440, redraw;
peer_t *focus;
static peer_t *stack[CLIENTS], *grab;
static int count, resizing, origin_x, origin_y, base_x, base_y;
static int mouse_x, mouse_y, desired_w, desired_h, decoration;
static font_t *font;

void scene_init(void) {
    x_theme_t theme={0};
    if(!shell_enabled()) x_get_theme(&theme);
    font=font_new(shell_enabled() ? "system":theme.fontName,true);
}
void scene_finish(void) {
    if(shell_enabled()) shell_finish();
    if(font) font_free(font);
}

void set_focus(peer_t *p) {
    if(focus==p) return;
    peer_t *old=focus;
    focus=p;
    if(old && old->conn->pixels) configure(old,0,0,0);
    if(p) {
        for(int i=0;i<count;i++) if(stack[i]==p) {
            memmove(stack+i,stack+i+1,(count-i-1)*sizeof(*stack));
            stack[count-1]=p;
            break;
        }
        configure(p,0,0,0);
    }
    selection_focus(old,p);
    input_focus(old,p);
    redraw=1;
}

static int clamp(int value,int lo,int hi) {
    return value<lo ? lo:value>hi ? hi:value;
}

/* Keep fitting windows entirely reachable. Oversized clients retain their
 * buffer geometry; decorations and hit testing use its visible intersection. */
void scene_constrain(peer_t *p) {
    int right=desktop_w-(int)p->w;
    int bottom=desktop_h-(int)p->h;
    p->x=clamp(p->x,0,right>0 ? right:0);
    int top=shell_enabled() ? TITLE+44:TITLE;
    if(shell_enabled() && bottom-96>=top) bottom-=96;
    p->y=clamp(p->y,top,bottom>top ? bottom:top);
}

static int visible_width(peer_t *p) {
    return clamp(desktop_w-p->x,0,p->w);
}

static int visible_height(peer_t *p) {
    return clamp(desktop_h-p->y,0,p->h);
}

void scene_map(peer_t *p) {
    if(shell_enabled()) {
        p->x=(desktop_w-(int)p->w)/2+(count ? 118:-118);
        p->y=(desktop_h-(int)p->h)/2+count*32-12;
    } else if(!count) { p->x=40; p->y=56; }
    else if(count==1) { p->x=240; p->y=160; }
    else { p->x=20+24*count; p->y=40+24*count; }
    scene_constrain(p);
    stack[count++]=p;
    if(shell_enabled()) shell_window(p,1);
    set_focus(p);
}

void desktop_cancel(void) {
    if(grab && resizing && grab->conn->pixels)
        configure(grab,desired_w,desired_h,0);
    grab=NULL;
    decoration=resizing=0;
}

void scene_unmap(peer_t *p) {
    connection_t *c=p->conn;
    if(!c->pixels) return;
    if(shell_enabled()) shell_window(p,0);
    free(c->pixels);
    c->pixels=NULL;
    if(grab==p) desktop_cancel();
    for(int i=0;i<count;i++) if(stack[i]==p) {
        memmove(stack+i,stack+i+1,(count-i-1)*sizeof(*stack));
        count--;
        break;
    }
    if(focus==p) set_focus(count ? stack[count-1]:NULL);
    input_leave(p);
    p->w=p->h=p->press_serial=0;
    redraw=1;
}

/* Reverse region operation order resolves overlapping add/subtract without
 * exploding the number of rectangles. NULL input region means infinite. */
static int contains(const region_t *r,int x,int y) {
    if(!r->id) return 1;
    for(int i=(int)r->count-1;i>=0;i--) {
        int64_t dx=(int64_t)x-r->ops[i].x, dy=(int64_t)y-r->ops[i].y;
        if(dx>=0 && dx<r->ops[i].w && dy>=0 && dy<r->ops[i].h)
            return r->ops[i].add;
    }
    return 0;
}

enum { CONTENT, BAR, CLOSE, GRIP };
static peer_t *locate(int x,int y,int *part) {
    *part=CONTENT;
    for(int i=count-1;i>=0;i--) {
        peer_t *p=stack[i];
        if(popup_hit(p,x,y)) return p;
        int u=x-p->x,v=y-p->y;
        int width=visible_width(p),height=visible_height(p);
        if(u<0 || u>=width || v < -TITLE || v>=height) continue;
        if(v<0) *part=u>=width-TITLE ? CLOSE:BAR;
        else if(u>=width-16 && v>=height-16 && width>=32 && height>=32)
            *part=GRIP;
        else if(!contains(&p->conn->input_region,u,v)) continue;
        return p;
    }
    return NULL;
}
peer_t *hit_test(int x,int y) {
    int part;
    peer_t *p=locate(x,y,&part);
    return part==CONTENT ? p:NULL;
}

void scene_interactive(peer_t *p,int resize) {
    grab=p;
    resizing=resize;
    origin_x=mouse_x; origin_y=mouse_y;
    base_x=resize ? visible_width(p):p->x;
    base_y=resize ? visible_height(p):p->y;
    desired_w=p->w; desired_h=p->h;
    decoration=1;
}

int desktop_mouse(int x,int y,int down) {
    mouse_x=x; mouse_y=y;
    if(down>0) popup_click(x,y);
    if(shell_enabled() && !decoration && shell_mouse(x,y,down)) return 1;
    if(down>0 && !decoration) {
        int part;
        peer_t *p=locate(x,y,&part);
        set_focus(p);
        if(!p || part==CONTENT) return 0;
        decoration=1;
        if(part==CLOSE) queue(p,p->id[TOP],1,NULL,0);
        else scene_interactive(p,part==GRIP);
    }
    if(!decoration) return 0;
    if(grab) {
        int a=base_x+x-origin_x,b=base_y+y-origin_y;
        if(resizing) {
            connection_t *c=grab->conn;
            a=clamp(a,c->min_w ? c->min_w:1,c->max_w ? c->max_w:MAX_SIDE);
            b=clamp(b,c->min_h ? c->min_h:1,c->max_h ? c->max_h:MAX_SIDE);
            if(a!=desired_w || b!=desired_h) {
                desired_w=a; desired_h=b;
                configure(grab,a,b,1);
            }
        } else {
            grab->x=a; grab->y=b;
            scene_constrain(grab);
            redraw=1;
        }
    }
    if(down<0) desktop_cancel();
    return 1;
}

static word over(word src,word dst) {
    unsigned inv=255-(src>>24);
    if(!inv) return src;
    word out=0xff000000;
    for(int shift=0;shift<24;shift+=8) {
        unsigned value=((src>>shift)&255)+(((dst>>shift)&255)*inv+127)/255;
        out|=(value>255 ? 255:value)<<shift;
    }
    return out;
}

void scene_paint(xwin_t *w,graph_t *g) {
    if(shell_enabled()) shell_background(g);
    else graph_clear(g,0xff162435);
    for(int i=0;i<count;i++) {
        peer_t *p=stack[i];
        int width=visible_width(p),height=visible_height(p);
        int x=p->x,y=p->y,right=x+width,bottom=y+height;
        if(x>=g->w || y-TITLE>=g->h) continue;
        if(shell_enabled()) {
            for(int j=12;j>0;j-=3)
                graph_fill_round(g,x-j,y-TITLE-j+4,width+j*2,height+TITLE+j*2,10,0x1608101f);
            graph_fill_rect(g,x,y-TITLE,width,TITLE,p==focus ? 0xff243552:0xff48556b);
            if(width>=TITLE) graph_fill_circle(g,right-12,y-12,8,0xffd45757);
        } else graph_fill_rect(g,x,y-TITLE,width,TITLE,p==focus ? 0xff186a94:0xff364c61);
        if(font && width>=80) {
            char text[64];
            unsigned n=(width-36)/14;
            if(n>=sizeof(text)) n=sizeof(text)-1;
            strncpy(text,p->conn->title[0] ? p->conn->title:"Wayland",n);
            text[n]=0;
            graph_draw_text_font(g,x+8,y-20,text,font,14,0xfff5f9ff);
        }
        if(width>=TITLE) {
            graph_line(g,right-16,y-16,right-8,y-8,0xffffffff);
            graph_line(g,right-16,y-8,right-8,y-16,0xffffffff);
        }
        for(int row=y;row<bottom && row<g->h;row++) {
            word *dst=g->buffer+row*g->w;
            word *src=p->conn->pixels+(row-y)*p->w;
            for(int col=x;col<right && col<g->w;col++)
                dst[col]=over(src[col-x],dst[col]);
        }
        if(width>=32 && height>=32)
            for(int j=4;j<14;j+=4)
                graph_line(g,right-j,bottom-2,right-2,bottom-j,0xffffffff);
        popup_paint(p,g);
    }
    if(shell_enabled()) shell_paint(g);
}

void shell_cycle(void) {
    if(!count) return;
    set_focus(stack[0]);
    klog("SHELL_SWITCH\n");
}
