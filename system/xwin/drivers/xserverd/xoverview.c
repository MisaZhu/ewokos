#include <string.h>
#include <font/font.h>
#include "xoverview.h"
#include "xmotion.h"
#include "xrender.h"
#include "xwin.h"

/* Presentation and hit testing share one set of rectangles. No pointers to
 * windows or client canvases survive an iteration of the server loop. */
#define PAGE 9
typedef struct {
    int fd;
    uint32_t owner;
    grect_t rect;
} card_t;

static struct {
    bool open, moving, held;
    uint32_t display;
    graph_t* backdrop;
    graph_t* wallpaper;
    card_t cards[PAGE], grab;
    grect_t desks[X_SPACE_COUNT];
    int page, pages, count, down_x, down_y, down_desk;
    grect_t back, next;
} view;

static bool inside(grect_t r, int x, int y) {
    return x >= r.x && y >= r.y && x < r.x+r.w && y < r.y+r.h;
}

bool overview_active(uint32_t display) {
    return view.open && view.display == display;
}

static bool eligible(xwin_t* w) {
    const uint32_t shell = XWIN_STYLE_SYSBOTTOM | XWIN_STYLE_LAUNCHER |
        XWIN_STYLE_NO_FOCUS | XWIN_STYLE_XIM | XWIN_STYLE_PROMPT | XWIN_STYLE_SPACE_POPUP;
    return w->xinfo && w->xinfo->is_main && !(w->xinfo->style & shell) &&
        w->xinfo->display_index == view.display && w->space < X_SPACE_COUNT &&
        w->ready && win_comp_src(w);
}

static xwin_t* resolve(x_t* x, card_t c) {
    for(xwin_t* w=x->win_tail; w; w=w->prev)
        if(c.rect.w && w->fd == c.fd && w->from_main_pid_uuid == c.owner && eligible(w))
            return w;
    return NULL;
}

static void close_view(x_t* x) {
    if(view.backdrop) graph_free(view.backdrop);
    if(view.wallpaper) graph_free(view.wallpaper);
    x_dirty(x, view.display);
    memset(&view, 0, sizeof(view));
}

void overview_toggle(x_t* x) {
    if(view.open) { close_view(x); return; }
    graph_t* g = x_display_graph(x, x->current_display);
    if(!g || g->w < 480 || g->h < 300 || x->current.win_drag || x->current.popup_grab ||
            x->current.mt_grab || strcmp(x->config.theme.name,"misawm")) return;
    x_slide_cancel(x);
    x_motion_cancel(x);
    view.open = true;
    view.display = x->current_display;
    x_dirty(x, view.display);
}

static int desk_at(int px, int py) {
    for(int i=0;i<X_SPACE_COUNT;i++)
        if(inside(view.desks[i],px,py)) return i;
    return -1;
}

int overview_bar_target(x_t* x, grect_t* highlight) {
    if(strcmp(x->config.theme.name,"misawm")) return -1;
    grect_t area = x_work_area(x, x->current_display);
    int cell = area.y/2*7/4;
    int offset = x->cursor.cpos.x - (area.w-cell*X_SPACE_COUNT)/2;
    if(cell < 1 || x->cursor.cpos.y < 2 || x->cursor.cpos.y >= area.y ||
            offset < 0 || offset >= cell*X_SPACE_COUNT || area.w < 44*cell)
        return -1;
    int desk=offset/cell;
    if(desk==x->active_space) return -1;
    if(highlight)
        *highlight=(grect_t){(area.w-cell*X_SPACE_COUNT)/2+desk*cell, 0, cell, area.y};
    return desk;
}

bool overview_key(x_t* x, int key, bool down) {
    if(key=='0' && (x->space_keys & 32)) {
        if(!down) x->space_keys &= ~32;
        return true;
    }
    if(key=='0' && down && x->shortcut_ctrl && !strcmp(x->config.theme.name,"misawm")) {
        x->space_keys |= 32;
        overview_toggle(x);
        return true;
    }
    if(!view.open) return false;
    if(!down) return false; /* let clients release modifiers pressed before entry */
    if(key==27) {
        if(view.held) {
            x->mouse_state.state=MOUSE_STATE_NONE;
            x->cursor.down=false;
        }
        close_view(x);
    }
    else if(key>='1' && key<'1'+X_SPACE_COUNT) {
        close_view(x);
        x_switch_space(x,key-'1',false);
        x_slide_cancel(x);
    }
    return true;
}

bool overview_mouse(x_t* x, const xevent_t* ev) {
    if(!overview_active(x->current_display)) return false;
    int px=x->cursor.cpos.x, py=x->cursor.cpos.y, desk=desk_at(px,py);
    if(ev->state==MOUSE_STATE_DOWN) {
        view.down_x=px; view.down_y=py;
        view.down_desk=desk;
        view.held=true;
        view.grab=(card_t){0};
        for(int i=0;i<view.count;i++)
            if(inside(view.cards[i].rect,px,py)) view.grab=view.cards[i];
    }
    if(view.held && (abs(px-view.down_x)>6 || abs(py-view.down_y)>6))
        view.moving=true;
    if(ev->state==MOUSE_STATE_UP && view.held) {
        view.held=false;
        xwin_t* w=resolve(x,view.grab);
        if(view.moving) {
            if(w && desk>=0) x_place_window(x,w,desk,false);
        } else if(w) {
            close_view(x);
            x_place_window(x,w,w->space,true);
            x_slide_cancel(x);
        } else if(view.pages>1 && inside(view.next,px,py)) {
            view.page=(view.page+1)%view.pages;
        } else if(view.pages>1 && inside(view.back,px,py)) {
            view.page=(view.page+view.pages-1)%view.pages;
        } else {
            int target=view.down_desk;
            close_view(x);
            if(desk>=0 && target==desk) x_switch_space(x,desk,false);
            x_slide_cancel(x);
        }
        view.moving=false;
    }
    x_repaint_req(x,x->current_display);
    return true;
}

static void label(graph_t* g,int cx,int cy,const char* text,int size,uint32_t color) {
    static font_t* face;
    if(!face) face=font_new("Roboto-Medium",false);
    if(!face) return;
    uint32_t width=0,height=0;
    font_text_size(text,face,size,&width,&height);
    graph_draw_text_font(g,cx-(int)width/2,cy-(int)height/2,text,face,size,color);
}

/* Sample only published front buffers. Scale directly into the current
 * overview frame, without making display-sized copies of each application. */
static void preview(graph_t* g,xwin_t* w,grect_t r) {
    graph_t* src=win_comp_src(w);
    if(!src || !src->buffer || src->w<=0 || src->h<=0 || r.w<=0 || r.h<=0 ||
            (!w->xinfo->fps_async && w->xinfo->painting && !w->xinfo->update_requested)) return;
    int width=r.w,height=(int64_t)src->h*width/src->w;
    if(height>r.h) {height=r.h; width=(int64_t)src->w*height/src->h;}
    if(width<=0 || height<=0) return;
    int x0=r.x+(r.w-width)/2, y0=r.y+(r.h-height)/2;
    uint64_t step=((uint64_t)src->w<<16)/width;
    for(int y=0;y<height;y++) {
        if(y+y0<0 || y+y0>=g->h) continue;
        uint32_t* row=src->buffer+((int64_t)y*src->h/height)*src->w;
        uint32_t* out=g->buffer+(y+y0)*g->w;
        for(int i=0;i<width;i++) {
            if(x0+i<0 || x0+i>=g->w) continue;
            uint32_t c=row[(i*step)>>16];
            if(c>>24) out[x0+i]=c|0xff000000;
        }
    }
}

static void backdrop(x_t* x,graph_t* g) {
    if(!view.backdrop) {
        if(draw_desktop(x,view.display)<0) graph_set(g,0,0,g->w,g->h,0xff203258);
        if(view.wallpaper) graph_free(view.wallpaper);
        view.wallpaper=graph_scale_fitf(g,g->w/5,g->h/5);
        graph_t* low=graph_scale_fitf(g,g->w/8,g->h/8);
        if(low && low->buffer) {
            graph_gaussian_blur(low,0,0,low->w,low->h,4);
            graph_scale_fit_tof_cpu(low,g);
        }
        if(low) graph_free(low);
        graph_fill_rect(g,0,0,g->w,g->h,0x92101c38);
        view.backdrop=graph_dup(g);
        if(view.backdrop && !view.backdrop->buffer) {
            graph_free(view.backdrop);
            view.backdrop=NULL;
        }
    } else graph_blt(view.backdrop,0,0,g->w,g->h,g,0,0,g->w,g->h);
}

bool overview_draw(x_t* x, uint32_t display) {
    if(!overview_active(display)) return false;
    graph_t* g=x_display_graph(x,display);
    if(!g || display!=x->current_display ||
            (view.backdrop && (view.backdrop->w!=g->w || view.backdrop->h!=g->h))) {
        close_view(x);
        return false;
    }
    backdrop(x,g);
    int u=g->h/48;
    if(u>g->w/60) u=g->w/60;
    int sw=g->w/5,sh=g->h/5,px=x->cursor.cpos.x,py=x->cursor.cpos.y;
    int left=(g->w-(sw+u)*X_SPACE_COUNT+u)/2;
    int count=0;
    for(int i=0;i<X_SPACE_COUNT;i++) {
        int l=left+i*(sw+u),t=u;
        view.desks[i]=(grect_t){l,t,sw,sh+u*2};
        bool hot=inside(view.desks[i],px,py);
        graph_fill_round(g,l-6,t-6,sw+12,sh+12,8,
            hot?0xff75dbff:i==x->active_space?0xfff0f6ff:0x503b5078);
        if(view.wallpaper && view.wallpaper->buffer)
            graph_blt(view.wallpaper,0,0,sw,sh,g,l,t,sw,sh);
        char title[24];
        snprintf(title,sizeof(title),"Desktop %d",i+1);
        label(g,l+sw/2,t+sh+u,title,u,0xffffffff);
    }
    for(xwin_t* w=x->win_head;w;w=w->next) {
        if(!eligible(w)) continue;
        count++;
        if(!w->xinfo->visible) continue;
        grect_t r=w->xinfo->wsr, d=view.desks[w->space];
        r.x/=5; r.y/=5; r.w/=5; r.h/=5;
        grect_t clip={0,0,sw,sh};
        if(grect_insect(&clip,&r)) {
            r.x+=d.x; r.y+=d.y;
            preview(g,w,r);
        }
    }
    int top=sh+4*u,cols=count<=1?1:count<=4?2:3;
    int rows=count>PAGE?3:(count+cols-1)/cols;
    view.pages=(count+PAGE-1)/PAGE;
    if(view.page>=view.pages) view.page=0;
    view.count=0;
    if(!count) label(g,g->w/2,g->h*3/5,"No open windows",u,0xffdae8ff);
    int cw=(g->w-4*u)/cols,ch=rows?(g->h-top-3*u)/rows:0;
    int skip=view.page*PAGE;
    for(xwin_t* w=x->win_head;w && view.count<PAGE;w=w->next) {
        if(!eligible(w)) continue;
        if(skip>0) {skip--; continue;}
        int n=view.count++, x0=u*2+cw*(n%cols), y=top+ch*(n/cols);
        int width=cw-u;
        if(width>ch*2) width=ch*2;
        int l=x0+(cw-width)/2,h=ch-u;
        grect_t r={l,y,width,h};
        view.cards[n]=(card_t){w->fd,w->from_main_pid_uuid,r};
        bool hot=inside(r,px,py);
        graph_fill_round(g,l-4,y-4,width+8,h+8,u/2,hot?0xff75c7ff:0x55d3e6ff);
        graph_fill_round(g,l,y,width,h,u/2,0xff152038);
        preview(g,w,(grect_t){l+u/3,y+u/3,width-u*2/3,h-2*u});
        char caption[96];
        snprintf(caption,sizeof(caption),"%.24s    /    %d%s",w->xinfo->title,w->space+1,
            w->xinfo->visible?"":"    Minimized");
        label(g,l+width/2,y+h-u*5/6,caption,u*4/5,0xffeff6ff);
    }
    if(view.pages>1) {
        view.back=(grect_t){u,g->h-3*u,7*u,3*u};
        view.next=(grect_t){g->w-8*u,g->h-3*u,7*u,3*u};
        label(g,4*u,g->h-2*u,"< Previous",u*4/5,0xffffffff);
        label(g,g->w-4*u,g->h-2*u,"Next >",u*4/5,0xffffffff);
    }
    label(g,g->w/2,g->h-u*2,"Click to focus     /     Drag to a desktop     /     Esc to close",u*4/5,0xffdce9ff);
    xwin_t* dragged=view.moving?resolve(x,view.grab):NULL;
    if(dragged) {
        graph_fill_round(g,px-5*u,py-3*u,10*u,6*u,u/2,0xff70c6ff);
        preview(g,dragged,(grect_t){px-5*u+4,py-3*u+4,10*u-8,6*u-8});
    }
    for(xwin_t* w=x->win_head;w;w=w->next)
        if(w->xinfo && w->xinfo->display_index==display && w->accept_ms)
            x_update_commit(x,w);
    return true;
}
