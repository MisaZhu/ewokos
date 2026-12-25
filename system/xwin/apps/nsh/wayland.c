/* Native Wayland surfaces for NSH. QuickJS owns the logical window ids.
 * Each toplevel keeps a software backing store for widget damage tracking.
 * Never expose a compositor-owned buffer to the TSX painter. */
#include <ewwl.h>
#include <ewoksys/kernel_tic.h>
#include <ewoksys/klog.h>
#include <quickjs.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "nsh.h"
#include "wayland.h"
#include "p11.h"
#include "dpi.h"
extern void p11_daily_settings(const ewwl_event_t*) __attribute__((weak));
extern void p11_desktop_settings(const ewwl_event_t*) __attribute__((weak));
extern void p11_desktop_finish(void) __attribute__((weak));
extern void p11_daily_finish(void) __attribute__((weak));
extern int p11_daily_blit(graph_t*,const ewwl_rect_t*,unsigned,int,grect_t*) __attribute__((weak));
extern void p11_daily_document(const char *) __attribute__((weak));
extern int p11_daily_close(void) __attribute__((weak));
extern int p11_daily_paste(const char*) __attribute__((weak));
#include "frame_clock.h"
#include "frame_scheduler.h"

typedef struct {
    ewwl_t *window;
    graph_t *image;
    nsh_frame_t frame;
    int x,y,start_x,start_y;
    int id,workspace;
    bool focus,down,drag,close,shown,mapped,pasting;
    int keys[128];
    bool configured,pending,modal,tagged,suppress,force_present;
    unsigned editor,contacts;
    int touch_id;
    int parent,w,h;
    char title[64];
} surface_t;
static surface_t surfaces[NSH_MAX_WINDOWS];
ewwl_t *p11_window(void) { return surfaces[0].window; }
int p11_copy(const char *text) { return ewwl_copy(p11_window(),text); }
static unsigned submitted,backpressure,partial;
static uint64_t started;
static bool classified;
static int workspace,serial;
static const char *app_id;
static unsigned start_id;
static ewwl_rect_t damage[EWWL_MAX_DAMAGE];
static unsigned damaged;
static bool full,unchanged;
static unsigned skipped,preview_draws,preview_reused;

// A missing damage callback normally means an immediate painter. Only
// skip a frame when Widget++ explicitly reported zero updated pixels.
int nsh_wl_unchanged(void) {
    if(!dpi_active()) return 0;
    unchanged=true;
    return 1;
}

// The native preview is painted over the widget cache. Force a fresh
// background when closing it so no pixels leak through the next view.
void p12_preview_closed(void) { surfaces[0].workspace=++serial; }

void nsh_stage(const char *stage) {
#ifdef EW_P5_TRACE
    uint64_t now=0;
    kernel_tic_nsec(&now);
    klog("P5_START id=%u app=%s stage=%s t_ms=%u\n",start_id,
         app_id ? app_id:"custom",stage,(unsigned)(now/1000000));
#endif
}

void nsh_wl_start(const char *source) {
    if(!strcmp(source,"/apps/nsh/res/App.tsx")) app_id="org.ewokos.counter";
    else if(!strcmp(source,"/apps/nsh/res/gallery/App.tsx")) app_id="org.ewokos.gallery";
    else if(!strcmp(source,"/apps/gomoku/res/App.tsx")) app_id="org.ewokos.gomoku";
    else if(!strcmp(source,NSH_ACTIVITY_ENTRY)) app_id="org.ewokos.activity";
    if(p11) {
        app_id=p11->id;
        started=kernel_tic_ms(NULL);
        klog("P11_START key=%s\n",p11->key);
    }
    const char *id=getenv("EW_START_ID");
    start_id=id ? strtoul(id,NULL,10):0;
    nsh_stage("main");
}

void nsh_wl_damage(const grect_t *area) {
    if(!area || damaged==EWWL_MAX_DAMAGE) full=true;
    else if(!full) damage[damaged++]=(ewwl_rect_t){area->x,area->y,area->w,area->h};
}

int nsh_wl_workspace(void) { return workspace; }

void desktop_dispatch_begin(void) { classified=false; }
void desktop_dispatch_end(int id,bool changed) {
    if(changed && !classified && id>=0 && id<NSH_MAX_WINDOWS)
        nsh_invalidate(&surfaces[id].frame,FRAME_COMPONENT);
}

static JSValue frame(JSContext *c,JSValueConst self,int argc,JSValueConst *a) {
    int id,flags;
    if(argc!=2 || JS_ToInt32(c,&id,a[0]) || JS_ToInt32(c,&flags,a[1]))
        return JS_ThrowTypeError(c,"Expected surface id and frame flags");
    if(id>=0 && id<NSH_MAX_WINDOWS && surfaces[id].window) {
        classified|=(flags&FRAME_VISUAL)!=0;
        nsh_invalidate(&surfaces[id].frame,flags);
    }
    return JS_UNDEFINED;
}

/* Window.open may run while evaluating the entry module, before the
 * main window has a connection. Order these requests after parent configure. */
static void open_child(surface_t *s) {
    surface_t *parent=&surfaces[s->parent];
    if(!parent->configured && (parent->pending || parent->window)) return;
    s->pending=false;
    if(parent->configured && !parent->close)
        s->window=ewwl_open_child(parent->window,s->title,s->w,s->h,s->modal);
    if(!s->window) s->close=true;
}

static bool create(int id,const char *title,int w,int h,int parent,int modal) {
    surface_t *s=&surfaces[id];
    if(s->window || s->pending || s->close || w<=0 || h<=0 ||
       parent<0 || parent>=NSH_MAX_WINDOWS || (id && parent==id) ||
       strlen(title)>=sizeof(s->title)) return false;
    // The window contract and JS viewport are in dp. All buffers, input
    // events, retained paint records and damage below this boundary use px.
    if(w>4096 || h>4096) return false;
    w=dp(w);
    h=dp(h);
    s->id=id;
    s->w=w;
    s->h=h;
    strcpy(s->title,title);
    nsh_invalidate(&s->frame,FRAME_LAYOUT);
    if(!id) {
        s->window=ewwl_open_app(title,w,h,app_id,getenv("EW_START_TOKEN"));
        if(s->window) ewwl_enable_touch(s->window);
        if(s->window && app_id) ewwl_enable_theme(s->window);
        return s->window!=NULL;
    }
    s->parent=parent;
    s->modal=modal;
    s->pending=true;
    return true;
}

static void destroy(surface_t *s) {
    if(s->window) ewwl_close(s->window);
    if(s->image) graph_free(s->image);
    *s=(surface_t){0};
}

static JSValue desktop(JSContext *c,JSValueConst self,int argc,JSValueConst *a) {
    int id;
    if(argc<2 || JS_ToInt32(c,&id,a[1]) || id<0 || id>=NSH_MAX_WINDOWS)
        return JS_ThrowTypeError(c,"Invalid window id");
    const char *op=JS_ToCString(c,a[0]);
    if(!op) return JS_EXCEPTION;
    JSValue result=JS_UNDEFINED;
    surface_t *s=&surfaces[id];
    if(!strcmp(op,"open") && (argc==8 || argc==10) && id>0) {
        int w,h,parent=0,modal=0;
        const char *title=JS_ToCString(c,a[2]);
        if(!title || JS_ToInt32(c,&w,a[5]) || JS_ToInt32(c,&h,a[6]) ||
           (argc==10 && (JS_ToInt32(c,&parent,a[8]) || JS_ToInt32(c,&modal,a[9]))))
            result=JS_EXCEPTION;
        else result=JS_NewBool(c,create(id,title,w,h,parent,modal));
        if(title) JS_FreeCString(c,title);
    } else if(!strcmp(op,"display") || (!strcmp(op,"state") && s->window)) {
        /* Wayland doesn't expose global toplevel positions. Report the
         * application viewport in local coordinates. */
        int w=s->window ? ewwl_width(s->window):0;
        int h=s->window ? ewwl_height(s->window):0;
        int mode=s->window ? ewwl_mode(s->window):EWWL_NORMAL;
        int values[]={0,0,ui_logical(w),ui_logical(h),s->focus,mode!=EWWL_MINIMIZED,mode};
        result=JS_NewArray(c);
        int n=!strcmp(op,"display") ? 4:7;
        for(int i=0;i<n;i++)
            JS_SetPropertyUint32(c,result,i,JS_NewInt32(c,values[i]));
    } else if(!strcmp(op,"close") && (s->window || s->pending)) s->close=true;
    else if(!strcmp(op,"hide") && s->window) ewwl_set_mode(s->window,EWWL_MINIMIZED);
    else if(!strcmp(op,"focus") && s->window) ewwl_activate(s->window);
    else if(!strcmp(op,"max") && argc==3 && s->window) {
        int mode;
        if(JS_ToInt32(c,&mode,a[2])) result=JS_EXCEPTION;
        else ewwl_set_mode(s->window,mode);
    } else if(!strcmp(op,"title") && argc==3 && s->window) {
        const char *title=JS_ToCString(c,a[2]);
        if(!title) result=JS_EXCEPTION;
        else { ewwl_title(s->window,title); JS_FreeCString(c,title); }
    }
    else if(!strcmp(op,"shortcut")) result=JS_FALSE;
    JS_FreeCString(c,op);
    return result;
}

void register_desktop(JSContext *c,JSValueConst global) {
    JS_SetPropertyStr(c,global,"nativeWayland",JS_TRUE);
    JS_SetPropertyStr(c,global,"nativeDesktop",JS_NewCFunction(c,desktop,"nativeDesktop",2));
    JS_SetPropertyStr(c,global,"nativeFrame",JS_NewCFunction(c,frame,"nativeFrame",2));
}

static int key(surface_t *s,int value,int down,int mods) {
    int result=nsh_key(value,down,!!(mods&EWWL_SHIFT),!!(mods&EWWL_CTRL));
    if(result<0) s->close=true;
    return result>0;
}

/* Called only while this window's JS tree is active. A new generation
 * invalidates pending paste and IME replies, even on the same surface. */
static void bind_editor(surface_t *s) {
    if(!s->focus || !s->configured) return;
    unsigned editor=nsh_wl_editor();
    if(s->editor==editor) return;
    int rc=ewwl_set_input(s->window,editor);
    if(rc<0) return;
    s->pasting=false;
    s->editor=editor;
    s->tagged=rc==1;
}

/* Toolbar Paste belongs to the focused application. Tapping a button
 * blurs the old field; its generation-tagged response would be discarded.
 * Detach only for this request, then bind the current field normally. */
int p11_toolbar_paste(void) {
    surface_t *s=&surfaces[0];
    if(!s->focus || ewwl_set_input(s->window,0)<0) return -1;
    s->editor=0;
    s->pasting=false;
    int rc=ewwl_paste(s->window);
    bind_editor(s);
    return rc;
}

extern int ew_foot_active;

static int keyboard(surface_t *s,const ewwl_event_t *e) {
    static const unsigned char special[128]={
        [1]=27,[14]=8,[15]=9,[28]=13,[29]=17,[42]=162,[54]=163,
        [96]=13,[97]=17,[103]=5,[105]=19,[106]=4,[108]=24,[111]=127
    };
    if(e->code<0 || e->code>=128) return 0;
    int terminal=p11 && !strcmp(p11->key,"terminal");
    if(terminal && ew_foot_active) {
        // terminal.tsx: 512+evdev identifies function / keypad keys, bit
        // 1024 carries Alt. Release the same value even if Alt went up first.
        if(!e->down && s->keys[e->code]) {
            int code=s->keys[e->code];
            s->keys[e->code]=0;
            return key(s,code,0,e->mods);
        }
        if(e->down && !(e->mods&EWWL_SUPER)) {
            int raw=e->code;
            int extra=(raw>=59 && raw<=68) || (raw>=71 && raw<=83) ||
                      raw==55 || raw==87 || raw==88 || raw==96 || raw==98 || raw==110;
            int value=extra ? 512+raw:0;
            if(e->mods&EWWL_ALT) {
                if(!value && raw!=29 && raw!=97 && raw!=42 && raw!=54) {
                    value=raw==102 ? 256:raw==107 ? 257:raw==111 ? 258:
                          raw==104 ? 259:raw==109 ? 260:special[raw];
                    if(!value)value=ewwl_printable(raw,e->mods&~(EWWL_CTRL|EWWL_ALT));
                }
                if(value)value|=1024;
            }
            if(value) {
                s->keys[raw]=value;
                return key(s,value,1,e->mods);
            }
        }
    }
    if(terminal && (e->code==104 || e->code==109))
        return key(s,e->code==104 ? 259:260,e->down,e->mods);
    // Distinguish the physical Delete key from the legacy DEL/Backspace.
    if(s->editor && (e->code==102 || e->code==107 || e->code==111))
        return key(s,e->code==102?256:e->code==107?257:258,e->down,e->mods);
    if(special[e->code]) return key(s,special[e->code],e->down,e->mods);
    if(!e->down) {
        int ch=s->keys[e->code];
        s->keys[e->code]=0;
        return ch ? key(s,ch,0,e->mods):0;
    }
    int ch=ewwl_printable(e->code,e->mods);
    if(terminal && (e->mods&EWWL_CTRL)) {
        // A terminal owns its control characters and Shift+Ctrl clipboard.
        ch=ewwl_printable(e->code,e->mods&~EWWL_CTRL);
    } else if(e->mods&EWWL_CTRL) {
        if(e->code==30 && s->editor) return nsh_wl_edit("",2);
        if(e->code==47 && !s->pasting && s->editor)
            s->pasting=ewwl_paste(s->window)==0;
        if(e->code==46) {
            char text[2048];
            if(s->editor && nsh_wl_copy(text,sizeof(text))) ewwl_copy(s->window,text);
        }
        /* Daily applications receive the key and Ctrl independently. Keep
         * text insertion gated by Ctrl in JS. The editor already handled
         * select-all, copy and paste, so do not dispatch them twice. */
        if(s->editor && (e->code==46 || e->code==47)) return 0;
        if(p11) ch=ewwl_printable(e->code,e->mods&~EWWL_CTRL);
        else if(e->code==37 || e->code==48) ch=e->code==37 ? 'k':'b';
    }
    if(!ch) return 0;
    s->keys[e->code]=ch;
    return key(s,ch,1,e->mods);
}

static int touch(surface_t *s,const ewwl_event_t *e) {
    switch(e->type) {
    case EWWL_TOUCH_DOWN:
        s->pasting=false;
        if(++s->contacts>1) {
            s->suppress=true;
            return nsh_wl_gesture(0,0,0,0,0);
        }
        s->suppress=false;
        s->touch_id=e->touch_id;
        s->start_x=e->x;
        s->start_y=e->y;
        s->drag=false;
        // Touch can scroll a draggable row vertically. A pointer (phase 0)
        // always starts a file drag, even between neighbouring list rows.
        return nsh_drag(e->x,e->y,p11 && !strcmp(p11->key,"files") ? 3:0);
    case EWWL_TOUCH_MOTION:
        if(s->suppress || e->touch_id!=s->touch_id) return 0;
        s->drag|=abs(s->start_x-e->x)>touch_dp(8) || abs(s->start_y-e->y)>touch_dp(8);
        return nsh_drag(e->x,e->y,1);
    case EWWL_TOUCH_UP: {
        if(!s->contacts || --s->contacts || s->suppress || e->touch_id!=s->touch_id) return 0;
        int changed=nsh_drag(e->x,e->y,2);
        if(!s->drag) changed|=nsh_press(e->x,e->y);
        return changed;
    }
    case EWWL_TOUCH_CANCEL:
        s->contacts=0;
        s->suppress=true;
        return nsh_wl_gesture(0,0,0,0,0);
    case EWWL_LONG_PRESS: case EWWL_SCROLL: case EWWL_PINCH:
        s->suppress=true;
        return nsh_wl_gesture(1+e->type-EWWL_LONG_PRESS,e->x,e->y,e->dx_fixed,e->dy_fixed);
    default: return 0;
    }
}

static void dispatch(surface_t *s,const ewwl_event_t *e) {
    if(!s->id && e->type==EWWL_THEME) {
        ew_theme_t theme;
        memcpy(&theme,e->text,sizeof(theme));
        p16_theme(&theme,e->code);
        s->force_present=true;
        nsh_invalidate(&s->frame,FRAME_LAYOUT);
        return;
    }
    if(p11 && !s->id) {
        if(e->type==EWWL_CLOSE && p11_daily_close && !p11_daily_close()) return;
        if(e->type==EWWL_PASTE && !e->token && s->focus && p11_daily_paste && p11_daily_paste(e->text)) return;
        if(e->type==EWWL_DOCUMENT) {
            if(p11_daily_document && !strcmp(p11->key,"files")) p11_daily_document(e->text);
            return;
        }
        if(e->type==EWWL_SETTINGS) {
            if(p11_daily_settings) p11_daily_settings(e);
            if(p11_desktop_settings) p11_desktop_settings(e);
            p11_theme(e->dark);
            nsh_invalidate(&s->frame,FRAME_LAYOUT);
            return;
        }
        if(e->type==EWWL_FOCUS && !e->focus && p11_daily_document) p11_daily_document("");
        if(e->type==EWWL_FOCUS && e->focus && !s->focus && s->mapped) p11_theme(-1);
    }
    if(e->type==EWWL_CLOSE) { s->close=true; return; }
    if(e->type==EWWL_FRAME) {
        if(!s->id && !s->mapped) nsh_stage("frame");
        if(!s->id && !s->mapped && p11) {
            klog("P11_READY key=%s ms=%u canvas=%u\n",p11->key,
                (unsigned)(kernel_tic_ms(NULL)-started),e->w*e->h*4);
            p11_metrics("first");
        }
        if(!s->shown) klog("NSH_WL_READY %d %dx%d\n",s->id,e->w,e->h);
        s->mapped=s->shown=true;
        return;
    }
    if(e->type==EWWL_RESIZE || e->type==EWWL_FOCUS || e->type==EWWL_STATE) {
        /* Desktop state subscribers invalidate their own view in event 4.
         * A focus transfer alone does not change geometry or pixels; avoid
         * rebuilding a retained window on every workspace switch. Keep the
         * conservative redraw for text selections and cancelled gestures. */
        int layout=e->type!=EWWL_FOCUS || !p11 || !dpi_active() ||
                   !s->mapped || s->editor || s->contacts || s->down;
        if(e->type==EWWL_RESIZE) s->configured=true;
        if(!s->id && !s->mapped && e->type==EWWL_RESIZE) nsh_stage("configured");
        if(!e->focus && s->focus) {
            if(!s->id && p11_daily_paste) p11_daily_paste(NULL);
            s->pasting=false;
            nsh_desktop_event(s->id,0);
            s->down=false;
            s->editor=s->contacts=0;
            memset(s->keys,0,sizeof(s->keys));
            nsh_wl_blur();
            if(s->id) nsh_desktop_event(s->id,2);
        }
        s->focus=e->focus;
        nsh_desktop_event(s->id,4);
        nsh_desktop_event(s->id,0);
        bind_editor(s);
        if(layout || s->editor) nsh_invalidate(&s->frame,FRAME_LAYOUT);
        return;
    }
    desktop_dispatch_begin();
    nsh_desktop_event(s->id,0);
    int changed=0;
    switch(e->type) {
    case EWWL_MOTION:
        s->x=e->x; s->y=e->y;
        if(s->down) {
            s->drag|=abs(s->x-s->start_x)>5 || abs(s->y-s->start_y)>5;
            changed=nsh_drag(s->x,s->y,1);
        } else changed=nsh_hover(s->x,s->y);
        break;
    case EWWL_LEAVE:
        changed=nsh_hover(-1,-1);
        break;
    case EWWL_AXIS:
        if(e->y) changed=nsh_scroll(s->x,s->y,e->y<0 ? -dp(72):dp(72));
        break;
    case EWWL_BUTTON:
        s->pasting=false;
        if(e->code==273 && !e->down) {
            if(p11 && !strcmp(p11->key,"terminal"))
                changed=nsh_wl_gesture(1,e->x,e->y,0,0);
            else if(p11 && (!strcmp(p11->key,"files") || !strcmp(p11->key,"notes") || !strcmp(p11->key,"editor")))
                changed=nsh_wl_gesture(4,e->x,e->y,0,0);
            else nsh_desktop_event(s->id,3);
        }
        if(e->code!=272) break;
        if(e->down) {
            s->down=true;
            s->drag=false;
            s->start_x=e->x; s->start_y=e->y;
            changed=nsh_drag(e->x,e->y,0);
        } else if(s->down) {
            s->down=false;
            changed=nsh_drag(e->x,e->y,2);
            if(!s->drag) {
                changed|=nsh_press(e->x,e->y);
                if(changed) klog("NSH_WL_PRESS %d\n",s->id);
            }
        }
        break;
    case EWWL_KEY: changed=keyboard(s,e); break;
    case EWWL_TEXT: case EWWL_PASTE: case EWWL_SOFT_KEY:
        bind_editor(s);
        if(!s->focus || !s->editor || (s->tagged && e->token!=s->editor)) break;
        if(e->type==EWWL_PASTE) {
            if(!s->pasting) break;
            s->pasting=false;
        }
        if(e->type==EWWL_SOFT_KEY) {
            int value=e->code==14 ? 8:13;
            changed=key(s,value,1,0);
            changed|=key(s,value,0,0);
        } else changed=nsh_wl_edit(e->text,0);
        break;
    default:
        if(e->type>=EWWL_TOUCH_DOWN) changed=touch(s,e);
    }
    bind_editor(s);
    desktop_dispatch_end(s->id,changed);
}

static int draw(surface_t *s) {
    int w=ewwl_width(s->window),h=ewwl_height(s->window);
    if(w<=0 || h<=0 || w>4096 || h>4096) return -2;
    int resized=!s->image || s->image->w!=w || s->image->h!=h;
    if(resized) {
        s->force_present=true;
        if(s->image) graph_free(s->image);
        s->image=graph_new(NULL,w,h);
        if(!s->image || !s->image->buffer) return -2;
        s->workspace=++serial;
    }
    nsh_begin_paint(&s->frame);
    desktop_dispatch_begin();
    nsh_desktop_event(s->id,0);
    workspace=s->workspace;
    unchanged=false;
    full=dpi_active() && (!s->mapped || s->force_present);
    damaged=0;
    nsh_wl_render(s->image);
    if(p11 && !s->id && p11_daily_blit) {
        grect_t area;
        int result=p11_daily_blit(s->image,damage,damaged,full || (!damaged && !unchanged),&area);
        if(result>0) {
            if(dpi_active()) {
                preview_draws++;
                nsh_wl_damage(&area);
            } else full=true;
        } else if(result<0) preview_reused++;
    }
    bind_editor(s);
    nsh_continue_paint(&s->frame,nsh_needs_render() && !classified);
    if(nsh_failed()) return -2;
    if(unchanged && !damaged && !full) { skipped++; return 0; }
    int rc=ewwl_present_damage(s->window,s->image->buffer,damage,full ? 0:damaged);
    if(p11) {
        if(!rc) {
            submitted++;
            if(!full && damaged) partial++;
            if(!s->id && resized) klog("P14_RENDER key=%s w=%d h=%d\n",p11->key,w,h);
        }
        else if(rc>0) backpressure++;
    }
    if(!rc && !s->id && !s->mapped) nsh_stage("submit");
    // A declined commit consumed the retained damage list. Retry from
    // the whole backing store even if no widget changes during the retry.
    s->force_present=rc!=0;
    if(rc>0) nsh_invalidate(&s->frame,FRAME_PAINT);
    return rc;
}

/* A secondary connection can fail without invalidating the primary.
 * Re-negotiate the root after compositor loss. Never retry a close event. */
static void lost(surface_t *s) {
    klog("NSH_WL_DISCONNECT %d\n",s->id);
    if(s->id) {
        int id=s->id;
        destroy(s);
        nsh_desktop_event(id,1);
        return;
    }
    nsh_desktop_event(0,0);
    nsh_wl_blur();
    ewwl_close(s->window);
    s->window=NULL;
    /* The compositor issues a single-use token for each Desktop launch.
     * Only the state subscription can reconnect without a new launch. */
    if(dpi_active() || (p11 && !strcmp(p11->key,"desktop"))) s->mapped=false;
    s->editor=s->contacts=0;
    s->configured=s->focus=s->shown=s->down=s->drag=s->pasting=false;
    memset(s->keys,0,sizeof(s->keys));
    nsh_invalidate(&s->frame,FRAME_LAYOUT);
}

int nsh_wl_run(const char *title,int width,int height) {
    uint64_t deadline=0,now=0,retry=0;
    int status=1;
    if(!create(0,title,width,height,0,0)) goto done;
    unsigned attempts=0;
    while(!nsh_failed()) {
        surface_t *root=surfaces;
        if(!root->window && kernel_tic_ms(0)>=retry) {
            if(root->close) { status=0; goto done; }
            if(!root->mapped || attempts>=8) goto done;
            if(root->image) { width=root->image->w; height=root->image->h; }
            root->window=ewwl_open_app(title,width,height,app_id,NULL);
            if(root->window) ewwl_enable_touch(root->window);
            if(root->window && app_id) ewwl_enable_theme(root->window);
            retry=kernel_tic_ms(0)+(100u<<(attempts<4 ? attempts:4));
            attempts++;
        }
        for(int i=0;i<NSH_MAX_WINDOWS;i++) {
            surface_t *s=&surfaces[i];
            if(s->pending && !s->close) open_child(s);
            if(!s->window && !s->close) continue;
            for(int n=0;n<16 && !s->close;n++) {
                ewwl_event_t e;
                int rc=ewwl_poll(s->window,&e);
                if(rc<0) { lost(s); break; }
                if(!rc) break;
                dispatch(s,&e);
                if(!i && s->shown) attempts=0;
                if(nsh_failed()) goto done;
            }
            if(s->close) {
                if(!i) { status=0; goto done; }
                destroy(s);
                klog("NSH_WL_CLOSED %d\n",i);
                nsh_desktop_event(i,1);
            }
        }
        kernel_tic_nsec(&now);
        if(nsh_frame_due(&deadline,now)) {
            desktop_dispatch_begin();
            nsh_desktop_event(0,0);
            desktop_dispatch_end(0,nsh_tick()!=0);
        }
        ewwl_t *windows[NSH_MAX_WINDOWS];
        unsigned count=0;
        for(int i=0;i<NSH_MAX_WINDOWS;i++) {
            surface_t *s=&surfaces[i];
            if(s->window && !s->close && s->frame.flags && ewwl_ready(s->window)) {
                int rc=draw(s);
                if(rc==-2 && !i) goto done;
                if(rc<0) lost(s);
            }
            if(s->window) windows[count++]=s->window;
        }
        kernel_tic_nsec(&now);
        uint32_t wait=nsh_frame_wait(deadline,now);
        if(wait && (!count || ewwl_wait(windows,count,(wait+999)/1000)<0))
            usleep(wait);
    }
done:
    if(p11) {
        if(p11_desktop_finish && !strcmp(p11->key,"desktop")) p11_desktop_finish();
        if(p11_daily_finish) p11_daily_finish();
        klog("P11_RENDER key=%s submitted=%u partial=%u retries=%u\n",
             p11->key,submitted,partial,backpressure);
        if(dpi_active()) klog("P12_PAINT key=%s skipped=%u preview_draws=%u preview_reused=%u\n",
            p11->key,skipped,preview_draws,preview_reused);
        p11_metrics("exit");
    }
    for(int i=0;i<NSH_MAX_WINDOWS;i++) destroy(&surfaces[i]);
    klog("NSH_WL_CLOSE status=%d\n",status);
    return status;
}
