/* The resident draws commands, not windows. The compositor alone owns
 * focus, window ids, seat state, hit testing and the fixed work area. */
static struct {
    int overlay,page,selected,dock_page,keys,changed,enter;
    char query[96];
} palette;

#include "launcher-files.inc"
static int tools_open_panel(int page);

static int overlay_module(void) {
    return wm_overview ? RS_OVERVIEW:palette.overlay;
}

static void palette_clear(void) {
    if(catalog.loaded) memset(&catalog,0,sizeof(catalog));
    palette.overlay=palette.page=palette.selected=palette.keys=palette.enter=0;
    memset(palette.query,0,sizeof(palette.query));
    palette.changed=redraw=1;
}

void shell_resident_reset(void) {
    palette_clear();
    memset(&opening,0,sizeof(opening));
    palette.dock_page=menu=space_menu=0;
    panel_close();
    /* A native overview can inherit the existing cards without a focus
     * round-trip. Never restore an editor while the seat is locked. */
    pressed=0;
}

void shell_resident_state(resident_state_t *s) {
    if(shell_blocked()) return;
    s->theme=*theme_current();
    s->width=ui_width();
    s->height=ui_height();
    s->bar=bar_height();
    s->dock=profile==2 ? 100:dpi_active() ? 88:96;
    s->overlay=overlay_module();
    s->page=palette.page;
    s->selected=palette.selected;
    s->dock_page=palette.dock_page;
    s->search_keys=palette.keys;
    s->keyboard=text_enabled(focus) && focus->id[EW_INPUT] ? soft:-1;
    s->ime=ime;
    s->language=resident_chinese;
    s->lock_available=lock_available();
    memcpy(s->query,palette.query,sizeof(s->query));
    s->profile=p17_enabled()?profile:-1;
    search_state(s);
    if(message) {
        snprintf(s->osd,sizeof(s->osd),"%s%s%s",notice<0 ? "":apps[notice].title,
                 notice<0 ? "":"  ",message);
        s->osd_app=notice+1;
        s->osd_cancel=notice>=0 && pending[notice].pid && !pending[notice].cancel;
    }
    shell_snapshot(&s->desktop);
    shell_space_info(&s->spaces);
    s->services=*services_get();
    if(clock_only) s->services.date[0]=0;
    const plugin_t *p=plugins_get();
    if(p && p17_enabled()) {
        s->plugin_clock=plugins_allowed(PL_CLOCK);
        s->plugin_battery=plugins_allowed(PL_BATTERY);
        if(s->plugin_clock || s->plugin_battery)
            snprintf(s->plugin_label,sizeof(s->plugin_label),"%s",p->label);
        if(plugins_allowed(PL_APP) && (s->plugin_app=plugin_alias_target())>0)
            snprintf(s->plugin_alias,sizeof(s->plugin_alias),"%s",plugin_alias_name());
    }
    for(int i=0;i<wm_count && s->count<RS_WINDOWS;i++) {
        peer_t *p=wm_stack[i];
        connection_t *c=p->conn;
        if(!c->pixels) continue;
        resident_window_t *w=&s->windows[s->count++];
        w->id=c->resident_id;
        w->app=window_app(c);
        w->space=c->workspace+1;
        w->minimized=c->minimized;
        w->focused=p==focus;
        snprintf(w->title,sizeof(w->title),"%s",*c->title ? c->title:"Wayland");
    }
}

static peer_t *window_by_id(int id) {
    if(id>0) for(int i=0;i<wm_count;i++) {
        peer_t *p=wm_stack[i];
        if(p->conn->pixels && p->conn->resident_id==id) return p;
    }
    return NULL;
}

#include "shell-icons.h"
void shell_resident_draw(graph_t *g,const resident_draw_t *d) {
    if(shell_blocked()) return;
    grect_t r=ui_bounds(d->x,d->y,d->w,d->h);
    if(d->kind==RD_ICON && d->arg>=0 && d->arg<=APP_COUNT) {
        shell_glyph(g,r,d->arg);
    } else if(d->kind==RD_PREVIEW && d->module==RS_OVERVIEW && wm_overview) {
        if(d->arg<0 && d->arg>=-wm_spaces) {
            peer_t *layers[CLIENTS];
            wm_layers(layers);
            space_contents(g,layers,-d->arg-1,d->x,d->y,d->w,d->h);
            return;
        }
        peer_t *p=window_by_id(d->arg);
        if(!p || !p->w || !p->h) return;
        graph_t src={.buffer=p->conn->pixels,.w=p->w,.h=p->h,.clip={0,0,p->w,p->h}};
        int w=r.w,h=r.h;
        if(w*(int)p->h>h*(int)p->w) w=h*p->w/p->h;
        else h=w*p->h/p->w;
        if(w && h) graph_blt_fit_cpu(&src,0,0,p->w,p->h,g,r.x+(r.w-w)/2,r.y+(r.h-h)/2,w,h);
    }
}

static void palette_open(int module) {
    menu=space_menu=soft=0;
    panel_close();
    if(*composition && text_enabled(focus)) text_preedit(focus,"");
    shell_text_reset();
    palette_clear();
    if(wm_overview) wm_toggle();
    if(module==RS_OVERVIEW) wm_toggle();
    else if(module==RS_SPACES) space_menu=1;
    else if(module==RS_LAUNCHER || module==RS_CONTROL || module==RS_NOTICES) {
        if(resident_active() & module) {
            palette.overlay=module;
            if(module==RS_NOTICES) services_read();
        } else if(module==RS_LAUNCHER) {
            menu_page=0;
            menu=1;
            klog("SHELL_MENU 1\n");
        }
        else panel_show(module==RS_NOTICES);
    }
    klog("P15_OVERLAY module=%d\n",module);
}

/* Launcher composition is separate from the active client's text token.
 * Prefer complete desktop terms, then the first P7 syllable candidate. */
static int palette_pinyin(void) {
    static const struct { const char *key,*value; } terms[]={
        {"bianjian","便笺"},{"jishiqi","计数器"},{"jisuanqi","计算器"},
        {"wenjian","文件"},{"zhongduan","终端"},{"shezhi","设置"},
        {"ziti","字体"},{"wangluo","网络"},{"bianji","编辑"},
        {"tupian","图片"},{"tongzhi","通知"},
        {"kongzhi","控制"},{"zhuti","主题"},{"gongzuoqu","工作区"},
        {"zuo","左"},{"you","右"},{"guanbi","关闭"},{"suo","锁"}
    };
    char *key=palette.query+strlen(palette.query);
    while(key>palette.query && key[-1]>='a' && key[-1]<='z') key--;
    if(!*key) return 0;
    const char *value=NULL;
    for(unsigned i=0;i<sizeof(terms)/sizeof(*terms);i++)
        if(!strcmp(key,terms[i].key)) { value=terms[i].value; break; }
    if(!value) for(unsigned i=0;i<sizeof(phrases)/sizeof(*phrases);i++)
        if(!strcmp(key,phrases[i].key)) { value=phrases[i].value; break; }
    char han[4]={0};
    if(!value) for(unsigned i=0;i<sizeof(table)/sizeof(*table);i++)
        if(!strcmp(key,table[i].key) && strlen(table[i].value)>=3) {
            memcpy(han,table[i].value,3);
            value=han;
            break;
        }
    if(!value || key-palette.query+strlen(value)>=sizeof(palette.query)) return 0;
    strcpy(key,value);
    klog("P15_PINYIN commit\n");
    return 1;
}

static void palette_text(int ch) {
    size_t n=strlen(palette.query);
    palette.enter=0;
    if(ch==' ' && ime && palette_pinyin()) ch=-1;
    if(ch==9) palette.keys=!palette.keys;
    else if(ch==10) palette.keys=palette.keys==2?1:2;
    else if(ch==11) ime=!ime;
    else if(!ch) memset(palette.query,0,sizeof(palette.query));
    else if(ch==8 && n) {
        do n--; while(n && (palette.query[n]&0xc0)==0x80);
        palette.query[n]=0;
    } else if(ch>=32 && ch<127 && n+1<sizeof(palette.query)) {
        palette.query[n]=ch;
        palette.query[n+1]=0;
    }
    palette.selected=palette.page=0;
    palette.changed=redraw=1;
}

/* Treat even a resident response as data. Every action follows the same
 * application admission, workspace bounds and service checks as native UI. */
static void palette_action(int op,int arg) {
    if(shell_blocked()) return;
    int source=overlay_module();
    if(op==RA_PLUGIN) {
        /* Reject an old frame if registration changed between paint and tap. */
        if(source!=RS_LAUNCHER || !plugins_allowed(PL_APP) ||
           arg<=0 || arg!=plugin_alias_target()) return;
        op=RA_LAUNCH;
    }
    klog("P15_ACTION source=%d op=%d arg=%d\n",source,op,op==RA_SEARCH ? 0:arg);
    switch(op) {
    case RA_NONE: return;
    case RA_PROFILE:
        if(p17_enabled() && (source==RS_CONTROL || source==RS_LAUNCHER) && arg>=0 && arg<=2) {
            palette_open(0);
            p17_mode(arg);
        }
        return;
    case RA_TOOL:
        if(p17_enabled() && (source==RS_CONTROL || source==RS_LAUNCHER) && arg>=1 && arg<=5)
            tools_open_panel(arg);
        return;
    case RA_PRESET:
        if(source==RS_LAUNCHER && arg>=0 && arg<EW_CUSTOM) {
            palette_open(0);
            if(!theme_action(DESK_THEME_APPLY,arg)) services_notify("Theme","Could not apply theme");
        }
        return;
    case RA_ANSWER: {
        char result[32];
        if(source==RS_LAUNCHER && p17_enabled() && search_answer(palette.query,result)) {
            clip_put(&text_store,result,EW_APP_calc);
            palette_open(0);
            show(-1,resident_chinese ? "已复制计算结果":"Result copied",1300);
            klog("P24_ANSWER copied\n");
        }
        return;
    }
    case RA_FILE: {
        int i=EW_APP_files-1;
        if(source!=RS_LAUNCHER || !p17_enabled() || arg<1 || arg>catalog.count ||
           !*palette.query || !match_document(arg-1,palette.query))return;
        int n=snprintf(opening.path,sizeof(opening.path),"%s/%s",catalog.home,catalog.rows[arg-1]);
        opening.pending=0;
        if(n<=0 || n>=SEARCH_PATH || !safe_document(opening.path) ||
           apps[i].command!=p11_cmd[i] || !shell_request(EW_APP_files) || apps[i].command!=p11_cmd[i]) {
            memset(&opening,0,sizeof(opening));
            services_notify("Files","Cannot open document");
            return;
        }
        peer_t *p=find_app(i);
        opening.pending=1;
        opening.start=p?p->conn->start_id:pending[i].id;
        if(p)deliver_document(p);
        palette_open(0);
        return;
    }
    case RA_OPEN: palette_open(arg); return;
    case RA_PAGE:
        if(arg==1 || arg==-1) {
            if(source) { palette.page+=arg; palette.selected=0; }
            else palette.dock_page+=arg;
            palette.changed=redraw=1;
        }
        return;
    case RA_SEARCH: if(source==RS_LAUNCHER) palette_text(arg); return;
    case RA_PIN: case RA_UNPIN:
        shell_action(op==RA_PIN ? DESK_PIN:DESK_UNPIN,arg);
        return;
    case RA_THEME: if(arg==0 || arg==1) shell_set_dark(arg); return;
    case RA_VOLUME: case RA_BRIGHTNESS: {
        const service_state_t *s=services_get();
        if(arg<0 || arg>100) return;
        if(op==RA_VOLUME && s->volume>=0) services_set_volume(arg);
        if(op==RA_BRIGHTNESS && s->brightness_control) services_set_brightness(arg<3 ? 3:arg);
        return;
    }
    case RA_CLEAR:
        if(source==RS_NOTICES) { services_clear(); palette.page=0; }
        return;
    case RA_PICK: {
        peer_t *p=window_by_id(arg);
        if(p && (source==RS_OVERVIEW || source==RS_LAUNCHER)) {
            palette_clear();
            set_focus(p);
        }
        return;
    }
    default: break;
    }
    palette_clear();
    if(wm_overview) wm_toggle();
    switch(op) {
    case RA_LAUNCH: case RA_NEW:
        shell_action(op==RA_NEW ? DESK_NEW_WINDOW:DESK_LAUNCH,arg);
        break;
    case RA_FONT:
        open_fonts=1;
        shell_action(DESK_LAUNCH,EW_APP_settings);
        open_fonts=0;
        if(focus && focus->conn->app==EW_APP_settings && focus->id[EW_TEXT] &&
           apps[SETTINGS_APP].command==p11_cmd[SETTINGS_APP]) {
            const service_state_t *v=services_get();
            /* Bit 1 is a one-shot display-settings navigation request.
             * Keep bit 0 as the actual brightness adjustment capability. */
            queue(focus,focus->id[EW_TEXT],5,
                  (word[]){panel_dark(),v->volume,v->brightness,2|v->brightness_control},4);
            klog("P15_FONTS active\n");
        }
        break;
    case RA_SPACE: case RA_MOVE:
        shell_space_action(op==RA_SPACE ? DESK_SWITCH:DESK_MOVE,arg,NULL);
        break;
    case RA_LAYOUT: shell_space_action(DESK_LAYOUT,arg,NULL); break;
    case RA_STEP: shell_space_action(DESK_STEP,arg,NULL); break;
    case RA_COUNT: shell_space_action(DESK_SPACES,arg,NULL); break;
    case RA_DIRECTION: case RA_SWAP:
        shell_space_action(op==RA_DIRECTION ? DESK_DIRECTION:DESK_SWAP,arg,NULL);
        break;
    case RA_FLOAT: shell_space_action(DESK_FLOAT,0,NULL); break;
    case RA_MIN: case RA_MAX:
        if(focus) scene_state(focus,op==RA_MIN ? 13:focus->conn->mode==WM_MAX ? 10:9);
        break;
    case RA_CLOSE:
        if(focus && !queue(focus,focus->id[TOP],1,NULL,0)) shell_closing(focus);
        break;
    case RA_LEFT: case RA_RIGHT:
        if(focus && !focus->conn->parent && focus->conn->mode!=WM_FULL) {
            if(wm_modes[wm_space]) wm_detach(focus);
            wm_layout(focus,op==RA_LEFT ? WM_LEFT:WM_RIGHT,wm_output_at(focus->x+focus->w/2));
            /* An acknowledged layout change is transient feedback, not a
             * notification. Never displace an in-flight launch's Cancel. */
            if(notice<0) {
                message=op==RA_LEFT ? (resident_chinese ? "已贴靠左侧":"Tiled left"):
                                     (resident_chinese ? "已贴靠右侧":"Tiled right");
                clear_at=kernel_tic_ms(0)+1700;
                redraw=1;
            }
        }
        break;
    case RA_CYCLE: shell_cycle(); break;
    case RA_CANCEL: cancel_start(); break;
    case RA_RETRY: if(notice>=0) launch(notice); break;
    case RA_SLEEP:
#ifndef EWWAYD_LEGACY
        if(native_mode) native_standby(1);
#endif
        break;
    case RA_LOCK: if(!lock_available() || lock_start()) services_notify("Lock screen","Unable to lock"); break;
    case RA_KEYBOARD: toggle_keys(); break;
    case RA_IME: shell_key(57,1,4); break;
    default: break;
    }
}

/* A key burst can include Enter before the shell has rendered the
 * new query. Never execute the old highlighted action in that interval. */
static void palette_enter(void) {
    int module=overlay_module(),op,arg;
    if(!palette.enter || !(resident_active() & module) || shell_blocked()) return;
    int selected=resident_selected(module,&op,&arg);
    if(selected<0) return;
    int pin=palette.enter==2;
    palette.enter=0;
    if(pin) {
        if(selected && op==RA_LAUNCH && arg>=1 && arg<=DESKTOP_APP)
            palette_action(pinned[arg-1]?RA_UNPIN:RA_PIN,arg);
        return;
    }
    if(selected) palette_action(op,arg);
}

static int palette_key(unsigned code,unsigned mods) {
    unsigned active=resident_active();
    if(!active || shell_blocked()) return 0;
    /* The seat maintains modifier state across the launcher key grab. */
    if(code==29 || code==97 || code==42 || code==54 || code==56 || code==100 ||
       code==125 || code==126) return 0;
    if((mods&12)==8) {
        int target=code==57 || code==25 ? RS_LAUNCHER:code==24 ? RS_OVERVIEW:
                   code==46 ? RS_CONTROL:code==49 ? RS_NOTICES:0;
        if(target) { palette_open(overlay_module()==target ? 0:target); return 1; }
        if(code==62) { palette_action(RA_CLOSE,0); return 1; }
        if((code>=2 && code<=11) || code==15) {
            palette_open(0);
            return 0;
        }
    }
    int module=overlay_module();
    if(!(active & module)) return 0;
    palette.enter=0;
    if(code==1) palette_open(0);
    else if(module==RS_LAUNCHER && code==57 && (mods&4)) {
        ime=!ime;
        palette.changed=redraw=1;
    }
    else if(code==28 || code==96 || (module==RS_LAUNCHER && code==25 && (mods&12)==4)) {
        palette.enter=code==25 ? 2:1;
        if(!palette.changed) palette_enter();
    } else if(code==103 || code==108 || code==15) {
        palette.selected+=(code==103 || (code==15 && (mods&1))) ? -1:1;
        palette.changed=redraw=1;
    } else if(code==104 || code==109) palette_action(RA_PAGE,code==104 ? -1:1);
    else if(module==RS_LAUNCHER && !(mods&12)) {
        int ch=code<128 ? letters[code]:0;
        if(code>=2 && code<=11) ch="1234567890"[code-2];
        if(code==14) ch=8;
        if(code==57) ch=' ';
        if(code==12) ch=(mods&1)?'_':'-';
        if(code==13) ch=(mods&1)?'+':'=';
        if(code==9 && (mods&1)) ch='*';
        if(code==52)ch='.';
        if(code==53)ch='/';
        if(code==55)ch='*';
        if(code==78)ch='+';
        if(code==74)ch='-';
        if(code==98)ch='/';
        if(ch) palette_text(ch);
    }
    return 1;
}

static int palette_click(int module,int x,int y) {
    if(!module) return 0;
    int op,arg;
    int hit=palette.changed ? -1:resident_hit(module,x,y,&op,&arg);
    if(hit<0) return 1;
    if(hit) {
        palette_action(op,arg);
        return 1;
    }
    if(module==overlay_module()) {
        if(!palette.changed) palette_open(0);
        return 1;
    }
    return 0;
}
