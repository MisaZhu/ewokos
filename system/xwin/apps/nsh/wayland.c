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
#include "frame_clock.h"
#include "frame_scheduler.h"

typedef struct {
    ewwl_t *window;
    graph_t *image;
    nsh_frame_t frame;
    int x,y,start_x,start_y;
    int id,workspace;
    bool focus,down,drag,close,shown,pasting;
} surface_t;
static surface_t surfaces[NSH_MAX_WINDOWS];
static bool classified;
static int workspace,serial;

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

static bool create(int id,const char *title,int w,int h) {
    surface_t *s=&surfaces[id];
    if(s->window || w<=0 || h<=0) return false;
    s->window=ewwl_open(title,w,h);
    s->id=id;
    nsh_invalidate(&s->frame,FRAME_LAYOUT);
    return s->window!=NULL;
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
    if(!strcmp(op,"open") && argc==8 && id>0) {
        int w,h;
        const char *title=JS_ToCString(c,a[2]);
        if(!title || JS_ToInt32(c,&w,a[5]) || JS_ToInt32(c,&h,a[6]))
            result=JS_EXCEPTION;
        else result=JS_NewBool(c,create(id,title,w,h));
        if(title) JS_FreeCString(c,title);
    } else if(!strcmp(op,"display") || (!strcmp(op,"state") && s->window)) {
        /* Wayland doesn't expose global toplevel positions. Report the
         * application viewport in local coordinates. */
        int w=s->window ? ewwl_width(s->window):0;
        int h=s->window ? ewwl_height(s->window):0;
        int values[]={0,0,w,h,s->focus,1,0};
        result=JS_NewArray(c);
        int n=!strcmp(op,"display") ? 4:7;
        for(int i=0;i<n;i++)
            JS_SetPropertyUint32(c,result,i,JS_NewInt32(c,values[i]));
    } else if(!strcmp(op,"close") && s->window) s->close=true;
    else if(!strcmp(op,"shortcut")) result=JS_FALSE;
    JS_FreeCString(c,op);
    return result;
}

void register_desktop(JSContext *c,JSValueConst global) {
    JS_SetPropertyStr(c,global,"nativeDesktop",JS_NewCFunction(c,desktop,"nativeDesktop",2));
    JS_SetPropertyStr(c,global,"nativeFrame",JS_NewCFunction(c,frame,"nativeFrame",2));
}

static int key(surface_t *s,int value,int down,int mods) {
    int result=nsh_key(value,down,!!(mods&EWWL_SHIFT),!!(mods&EWWL_CTRL));
    if(result<0) s->close=true;
    return result>0;
}

static int keyboard(surface_t *s,const ewwl_event_t *e) {
    static const unsigned char special[128]={
        [1]=27,[14]=8,[15]=9,[28]=13,[29]=17,[42]=162,[54]=163,
        [96]=13,[97]=17,[103]=5,[105]=19,[106]=4,[108]=24,[111]=127
    };
    if(e->code<0 || e->code>=128) return 0;
    if(special[e->code]) return key(s,special[e->code],e->down,e->mods);
    if(e->mods&EWWL_CTRL) {
        if(e->code==47 && e->down && !s->pasting && nsh_focused_edit())
            s->pasting=ewwl_paste(s->window)==0;
        if(e->code==46 && e->down) {
            const char *text=nsh_focused_edit();
            if(text && strlen(text)<sizeof(e->text)) ewwl_copy(s->window,text);
        }
        if(e->code==37 || e->code==48)
            return key(s,e->code==37 ? 'k':'b',e->down,e->mods);
    }
    return 0;
}

/* The existing TSX keyEvent bridge accepts ASCII and CJK scalar values.
 * Do not translate clipboard control bytes into shortcuts or submissions. */
static int insert(surface_t *s,const ewwl_event_t *e) {
    const unsigned char *p=(const unsigned char *)e->text;
    int changed=0;
    if(e->type==EWWL_PASTE) {
        if(!s->pasting) return 0;
        s->pasting=false;
        if(!s->focus || !nsh_focused_edit()) return 0;
        /* keyEvent keeps its own held Ctrl latch. Drop it briefly while
         * the compositor delivers plain text for a Ctrl+V request. */
        changed|=key(s,17,0,0);
    }
    while(*p) {
        unsigned ch=*p++;
        if(ch>=0xe4 && ch<=0xe9 && (p[0]&192)==128 && (p[1]&192)==128) {
            ch=((ch&15)<<12)|((p[0]&63)<<6)|(p[1]&63);
            p+=2;
        }
        if((ch>=32 && ch<127) || (ch>=0x4e00 && ch<=0x9fff)) {
            int mods=e->type==EWWL_PASTE ? 0:e->mods;
            changed|=key(s,ch,1,mods);
            changed|=key(s,ch,0,mods);
        }
    }
    if(e->type==EWWL_PASTE && (e->mods&EWWL_CTRL))
        changed|=key(s,17,1,EWWL_CTRL);
    return changed;
}

static void dispatch(surface_t *s,const ewwl_event_t *e) {
    if(e->type==EWWL_CLOSE) { s->close=true; return; }
    if(e->type==EWWL_FRAME) {
        if(!s->shown) klog("NSH_WL_READY %d %dx%d\n",s->id,e->w,e->h);
        s->shown=true;
        return;
    }
    if(e->type==EWWL_RESIZE || e->type==EWWL_FOCUS) {
        if(!e->focus && s->focus) {
            s->pasting=false;
            nsh_desktop_event(s->id,0);
            if(s->down) nsh_drag(-1,-1,2);
            s->down=false;
            key(s,17,0,0);
            key(s,162,0,0);
            key(s,163,0,0);
            if(s->id) nsh_desktop_event(s->id,2);
        }
        s->focus=e->focus;
        nsh_desktop_event(s->id,4);
        nsh_invalidate(&s->frame,FRAME_LAYOUT);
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
        if(e->y) changed=nsh_scroll(s->x,s->y,e->y<0 ? -72:72);
        break;
    case EWWL_BUTTON:
        s->pasting=false;
        if(e->code==273 && !e->down) nsh_desktop_event(s->id,3);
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
    case EWWL_TEXT:
    case EWWL_PASTE: changed=insert(s,e); break;
    }
    desktop_dispatch_end(s->id,changed);
}

static int draw(surface_t *s) {
    int w=ewwl_width(s->window),h=ewwl_height(s->window);
    if(w<=0 || h<=0 || w>4096 || h>4096) return -1;
    if(!s->image || s->image->w!=w || s->image->h!=h) {
        if(s->image) graph_free(s->image);
        s->image=graph_new(NULL,w,h);
        if(!s->image || !s->image->buffer) return -1;
        s->workspace=++serial;
    }
    nsh_begin_paint(&s->frame);
    desktop_dispatch_begin();
    nsh_desktop_event(s->id,0);
    workspace=s->workspace;
    nsh_wl_render(s->image);
    nsh_continue_paint(&s->frame,nsh_needs_render() && !classified);
    if(nsh_failed()) return -1;
    int rc=ewwl_present(s->window,s->image->buffer);
    if(rc>0) nsh_invalidate(&s->frame,FRAME_PAINT);
    return rc;
}

int nsh_wl_run(const char *title,int width,int height) {
    uint64_t deadline=0,now=0;
    if(!create(0,title,width,height)) return 1;
    int status=1;
    while(!nsh_failed()) {
        for(int i=0;i<NSH_MAX_WINDOWS;i++) {
            surface_t *s=&surfaces[i];
            if(!s->window) continue;
            for(int n=0;n<16 && !s->close;n++) {
                ewwl_event_t e;
                int rc=ewwl_poll(s->window,&e);
                if(rc<0) goto done;
                if(!rc) break;
                dispatch(s,&e);
                if(nsh_failed()) goto done;
            }
            if(s->close) {
                if(!i) { status=0; goto done; }
                destroy(s);
                nsh_desktop_event(i,1);
            }
        }
        kernel_tic_nsec(&now);
        if(nsh_frame_due(&deadline,now)) {
            desktop_dispatch_begin();
            nsh_desktop_event(0,0);
            desktop_dispatch_end(0,nsh_tick()!=0);
        }
        for(int i=0;i<NSH_MAX_WINDOWS;i++) {
            surface_t *s=&surfaces[i];
            if(s->window && !s->close && s->frame.flags && ewwl_ready(s->window)
               && draw(s)<0) goto done;
        }
        kernel_tic_nsec(&now);
        uint32_t wait=nsh_frame_wait(deadline,now);
        if(wait) usleep(wait>4000 ? 4000:wait);
    }
done:
    for(int i=0;i<NSH_MAX_WINDOWS;i++) destroy(&surfaces[i]);
    klog("NSH_WL_CLOSE status=%d\n",status);
    return status;
}
