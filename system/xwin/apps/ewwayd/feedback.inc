/* Feedback decorates an accepted resident frame. Neither interpolation nor
 * tooltips create a hit target. Only the changed strokes request repaint. */
static struct {
    int module,op,arg,tip;
    grect_t hit,caption;
    uint64_t since,pressed,next;
} pointer_fx;
static struct {
    grect_t strip;
    int module,ms,workspace,mode,overlay,ready;
    unsigned revision;
    uint64_t start,next;
} reveal;

static void clear_pointer_fx(void) {
    if(pointer_fx.module) {
        scene_damage(pointer_fx.hit);
        if(pointer_fx.tip) scene_damage(pointer_fx.caption);
        memset(&pointer_fx,0,sizeof(pointer_fx));
    }
}

static const char *pointer_label(void) {
    int zh=rs.sent.language;
    if(pointer_fx.op==RA_LAUNCH && pointer_fx.arg>=1 && pointer_fx.arg<=EW_APP_COUNT) {
#define LABEL(k,title,en,cn,...) {en,cn},
        static const char *const names[][2]={EW_APPS(LABEL)};
#undef LABEL
        return names[pointer_fx.arg-1][!!zh];
    }
    if(pointer_fx.op==RA_IME) return zh?"切换输入法":"Input source";
    if(pointer_fx.op==RA_KEYBOARD) return zh?"屏幕键盘":"Keyboard";
    if(pointer_fx.op!=RA_OPEN) return NULL;
    switch(pointer_fx.arg) {
    case RS_LAUNCHER:return zh?"启动器":"Launcher";
    case RS_OVERVIEW:return zh?"窗口总览":"Overview";
    case RS_SPACES:return zh?"工作区布局":"Layout";
    case RS_CONTROL:return zh?"控制中心":"Control Center";
    case RS_NOTICES:return zh?"通知":"Notifications";
    default:return NULL;
    }
}

void resident_pointer(unsigned mask,int x,int y,int down) {
    if(down<0) return;
    if(mask && rs.sent.profile>=0 && rs.frame.epoch==rs.sent.epoch) {
        for(int i=(int)rs.frame.count-1;i>=0;i--) {
            const resident_draw_t *d=&rs.frame.items[i];
            if(!(d->module&mask&rs.active) || d->kind!=RD_HIT || !d->op ||
               x<d->x || y<d->y || x>=d->x+d->w || y>=d->y+d->h) continue;
            grect_t r=ui_bounds(d->x,d->y,d->w,d->h);
            if(!down && d->module==pointer_fx.module && d->op==pointer_fx.op &&
               d->arg==pointer_fx.arg && !memcmp(&r,&pointer_fx.hit,sizeof(r)) && !pointer_fx.pressed) return;
            clear_pointer_fx();
            pointer_fx.module=d->module;
            pointer_fx.op=d->op;
            pointer_fx.arg=d->arg;
            pointer_fx.hit=r;
            pointer_fx.since=kernel_tic_ms(0);
            if(down) pointer_fx.pressed=pointer_fx.since+75;
            if(!down && (d->module&(RS_BAR|RS_DOCK|RS_SPACES)) && !rs.sent.overlay && pointer_label()) {
                int left=d->x+d->w/2-80;
                if(left>ui_width()-164)left=ui_width()-164;
                if(left<4)left=4;
                int top=d->module==RS_DOCK ? d->y-40:d->y+d->h+6;
                pointer_fx.caption=ui_bounds(left,top,160,34);
            }
            scene_damage(r);
            return;
        }
    }
    clear_pointer_fx();
}

void resident_tooltip(graph_t *g) {
    if(!pointer_fx.tip || !(pointer_fx.module&rs.active) || rs.sent.overlay) return;
    grect_t r=pointer_fx.caption;
    int x=ui_logical(r.x),y=ui_logical(r.y);
    const ew_theme_t *t=theme_current();
    ui_round(g,x,y,160,34,t->radius,t->border);
    ui_round(g,x+1,y+1,158,32,t->radius?t->radius-1:0,t->surface);
    shell_button(g,x+3,y+7,154,pointer_label(),14,t->ink);
}

static void feedback_frame(uint64_t now) {
    const resident_state_t *s=&rs.sent;
    int ws=s->desktop.workspace;
    int mode=ws>=0 && ws<SPACE_COUNT ? (int)s->spaces.mode[ws]:-1;
    int layer=0,ms=0;
    if(reveal.ready && s->profile>=0 && !theme_reduced()) {
        if(reveal.revision!=theme_revision()) { layer=RS_BAR; ms=200; }
        else if(s->overlay && reveal.overlay!=s->overlay) {
            layer=s->overlay;
            ms=layer==RS_LAUNCHER ? 140:layer==RS_NOTICES ? 160:120;
        } else if(ws!=reveal.workspace || mode!=reveal.mode) {
            layer=RS_SPACES;
            ms=180;
        }
    }
    if(reveal.overlay!=s->overlay || ws!=reveal.workspace || mode!=reveal.mode ||
       reveal.revision!=theme_revision()) clear_pointer_fx();
    reveal.ready=1;
    reveal.overlay=s->overlay;
    reveal.workspace=ws;
    reveal.mode=mode;
    reveal.revision=theme_revision();
    reveal.module=0;
    for(unsigned i=0;layer && i<rs.frame.count;i++) {
        const resident_draw_t *d=&rs.frame.items[i];
        if(d->module!=layer)continue;
        if(layer==RS_SPACES && !s->overlay) {
            if(d->kind!=RD_HIT || d->op!=RA_SPACE || d->arg!=ws+1)continue;
        } else if(d->kind!=RD_RECT || d->w<32) continue;
        int y=layer==RS_BAR || (layer==RS_SPACES && !s->overlay) ? d->y+d->h-3:d->y+2;
        reveal.strip=ui_bounds(d->x+d->w/8,y,d->w*3/4,2);
        reveal.module=layer;
        reveal.ms=ms;
        reveal.start=now;
        reveal.next=now+16;
        break;
    }
}

static void feedback_tick(uint64_t now) {
    if(reveal.module && now>=reveal.next) {
        scene_damage(reveal.strip);
        if(now>=reveal.start+reveal.ms || theme_reduced()) reveal.module=0;
        reveal.next=now+16;
    }
    if(!pointer_fx.module) return;
    if(pointer_fx.pressed) {
        if(now>=pointer_fx.pressed) clear_pointer_fx();
    } else if(!pointer_fx.tip && pointer_fx.caption.w && now>=pointer_fx.since+500) {
        pointer_fx.tip=1;
        scene_damage(pointer_fx.caption);
    } else if(!theme_reduced() && now>=pointer_fx.next && pointer_fx.next<pointer_fx.since+100) {
        scene_damage(pointer_fx.hit);
        pointer_fx.next=now+16;
    }
}

static void feedback_paint(graph_t *g,unsigned modules) {
    const ew_theme_t *t=theme_current();
    if(reveal.module&modules) {
        grect_t r=reveal.strip;
        int elapsed=(int)(kernel_tic_ms(0)-reveal.start);
        if(elapsed>=0 && elapsed<reveal.ms) {
            int w=r.w*(reveal.ms-elapsed)/reveal.ms;
            if(w>0)graph_fill_rect(g,r.x+(r.w-w)/2,r.y,w,r.h,t->focus);
        }
    }
    if(pointer_fx.module&modules) {
        grect_t r=pointer_fx.hit;
        int width=r.w*3/4;
        if(!theme_reduced() && !pointer_fx.pressed) {
            int elapsed=(int)(kernel_tic_ms(0)-pointer_fx.since);
            if(elapsed>=0 && elapsed<100)width=width*(25+elapsed)/125;
        }
        int h=dp(pointer_fx.pressed?4:2);
        if(width>0 && h<r.h)graph_fill_rect(g,r.x+(r.w-width)/2,r.y+r.h-h,width,h,t->focus);
    }
}
