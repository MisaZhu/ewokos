/* A long press keeps the hit target, never whichever application happens
 * to have focus at release. A disappearing target invalidates the menu. */
static struct {
    peer_t *window;
    int app,pin,x,y,w,selected,count,space,zh;
} context;
static int capture;

void p17_context_dismiss(void) {
    if(context.count) redraw=1;
    memset(&context,0,sizeof(context));
}

int p17_context_open(void) {
    if(!context.count) return 0;
    peer_t *p=context.window;
    if(lock_active() || native_sleeping() || wm_overview || context.space!=wm_space ||
       (p && (!scene_visible(p) || wm_modal(p)!=p || p!=focus)))
        p17_context_dismiss();
    return context.count!=0;
}

static int open_menu(peer_t *p,int app,point_t pt) {
    if(!p && !app) return 0;
    if(p) {
        if(p!=p17_hit_title(pt.x,pt.y)) return 0;
        set_focus(p);
        if(p!=focus) return 0;
    } else if(app!=p17_dock_at(pt.x,pt.y) || app>EW_APP_COUNT) return 0;
    desktop_state_t state;
    shell_snapshot(&state);
    const char *lang=getenv("NSH_LANG");
    context.zh=lang && !strncmp(lang,"zh",2);
    context.space=wm_space;
    context.app=app;
    context.window=p;
    context.count=p ? 5:app==EW_APP_terminal ? 4:3;
    context.pin=app && (state.pinned&(1u<<(app-1)));
    context.w=ui_width()<256 ? ui_width()-16:240;
    context.selected=0;
    context.x=ui_logical(pt.x)-context.w/2;
    if(context.x+context.w>ui_width()-8) context.x=ui_width()-8-context.w;
    if(context.x<8) context.x=8;
    context.y=ui_logical(pt.y)+8;
    int bottom=ui_height()-context.count*48-24;
    if(context.y>bottom) context.y=bottom;
    if(context.y<8) context.y=8;
    redraw=1;
    klog("P17_MENU window=%d app=%d x=%d y=%d\n",!!p,app,context.x,context.y);
    return 1;
}

int p17_context_paint(graph_t *g) {
    if(!p17_context_open()) return 0;
    const ew_theme_t *t=theme_current();
    int x=context.x,y=context.y,w=context.w;
    const char *window[]={"Minimize",context.window && context.window->conn->mode==WM_MAX ?
                         "Restore":"Maximize","Float / tile","Close window","Cancel"};
    const char *application[]={"Open / focus",context.pin ? "Unpin":"Pin",
                              context.count==4 ? "New window":"Cancel","Cancel"};
    const char *window_zh[]={"最小化",context.window && context.window->conn->mode==WM_MAX ?
                          "恢复":"最大化","浮动 / 平铺","关闭窗口","取消"};
    const char *application_zh[]={"打开 / 切换",context.pin ? "取消固定":"固定",
                                  context.count==4 ? "新建窗口":"取消","取消"};
    const char **items=context.window ? (context.zh ? window_zh:window):
                                        (context.zh ? application_zh:application);
    ui_round(g,x,y,w,context.count*48+16,t->radius,t->bg);
    for(int i=0;i<context.count;i++) {
        int sy=y+8+i*48,selected=context.selected==i;
        ui_round(g,x+8,sy,w-16,44,t->radius,selected ? t->accent:t->surface);
        shell_button(g,x+10,sy+11,w-20,items[i],
                     16,selected ? t->on_accent:t->ink);
    }
    return 1;
}

static void choose(int row) {
    peer_t *p=context.window;
    int app=context.app,pin=context.pin,count=context.count;
    p17_context_dismiss();
    if(row<0 || row>=count-1) return;
    if(p) {
        if(row==0) scene_state(p,13);
        if(row==1) scene_state(p,p->conn->mode==WM_MAX ? 10:9);
        if(row==2) p17_action(P17_FLOAT);
        if(row==3) p17_action(P17_CLOSE);
    } else {
        unsigned op=row==0 ? DESK_LAUNCH:row==2 ? DESK_NEW_WINDOW:pin ? DESK_UNPIN:DESK_PIN;
        shell_action(op,app);
    }
    klog("P17_MENU_PICK app=%d row=%d\n",app,row);
}

int p17_context_mouse(int x,int y,int down) {
    if(capture && down<=0) {
        if(down<0) capture=0;
        return 1;
    }
    capture=0;
    if(!p17_context_open()) return 0;
    if(down>0) {
        capture=1;
        int u=ui_logical(x)-context.x-8,v=ui_logical(y)-context.y-8;
        choose(u>=0 && u<context.w-16 && v>=0 && v%48<44 ? v/48:-1);
    }
    return 1;
}

int p17_context_key(unsigned code,int down,unsigned mods) {
    (void)mods;
    if(!down || !p17_context_open()) return 0;
    if(code==1) p17_context_dismiss();
    else if(code==28 || code==57) choose(context.selected);
    else if(code==103 || code==108 || code==15) {
        int count=context.count;
        context.selected=(context.selected+(code==103 ? -1:1)+count)%count;
        redraw=1;
    }
    return 1;
}
