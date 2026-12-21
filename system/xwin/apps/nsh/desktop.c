/* All surfaces share the x event thread. Defer libx operations that may
 * synchronously call on_repaint until QuickJS has left the current frame. */
#include <stdio.h>
#include <string.h>
#include <quickjs.h>
#include <ewoksys/vfs.h>
#include <x/xwin.h>
#include "nsh.h"

#define MAX_WINDOWS NSH_MAX_WINDOWS
typedef struct {
    xwin_t *win;
    int show,focus,close,maximize,resize,move;
    int x,y,w,h;
    bool focused;
} surface_t;
static surface_t surfaces[MAX_WINDOWS];
static int refresh;

int desktop_id(xwin_t *win){
    for(int i=0;i<MAX_WINDOWS;i++)if(surfaces[i].win==win)return i;
    return -1;
}
void desktop_start(xwin_t *main){
    surfaces[0].win=main;
}
static int number(JSContext *c,JSValueConst arg){
    int32_t n=0;
    JS_ToInt32(c,&n,arg);
    return n;
}
static JSValue desktop(JSContext *c, JSValueConst self,int argc, JSValueConst *a){
    if(argc<2)return JS_ThrowTypeError(c,"Expected desktop operation and window");
    const char *op=JS_ToCString(c,a[0]);
    if(!op)return JS_EXCEPTION;
    JSValue ret=JS_UNDEFINED;
    int id=number(c,a[1]);
    if(id<0 || id>=MAX_WINDOWS)goto done;
    surface_t *s=surfaces+id;
    xwin_t *win=s->win;
    if(!strcmp(op,"open") && argc==8 && id>0 && !win && surfaces[0].win){
        const char *title=JS_ToCString(c,a[2]);
        if(!title){ret=JS_EXCEPTION;goto done;}
        int style=number(c,a[7]) & (XWIN_STYLE_SPRITE|XWIN_STYLE_SYSTOP|XWIN_STYLE_NO_FOCUS);
        win=xwin_open(surfaces[0].win->x,-1,number(c,a[3]),number(c,a[4]),number(c,a[5]),number(c,a[6]),title,style);
        JS_FreeCString(c,title);
        ret=JS_NewBool(c,win!=NULL);
        if(win){
            win->on_event=surfaces[0].win->on_event;
            win->on_repaint=surfaces[0].win->on_repaint;
            s->win=win;s->show=1;refresh=1;
        }
    }else if(!strcmp(op,"display")){
        grect_t d;
        if(!x_get_desktop_space(-1,&d)){
            ret=JS_NewArray(c);
            int values[]={d.x,d.y,d.w,d.h};
            for(int j=0;j<4;j++)JS_SetPropertyUint32(c,ret,j,JS_NewInt32(c,values[j]));
        }
    }else if(win && win->xinfo){
        xinfo_t *info=win->xinfo;
        if(!strcmp(op,"state")){
            ret=JS_NewArray(c);
            grect_t d=info->wsr;
            int values[]={d.x,d.y,d.w,d.h,info->focused,info->visible,info->state==XWIN_STATE_MAX};
            for(int j=0;j<7;j++)JS_SetPropertyUint32(c,ret,j,JS_NewInt32(c,values[j]));
        }else if(!strcmp(op,"shortcut") && argc==3){
            proto_t in;
            PF->init(&in)->addi(&in,number(c,a[2]));
            int rc=vfs_fcntl_wait(win->fd,XWIN_CNTL_SHORTCUT,&in);
            PF->clear(&in);
            ret=JS_NewBool(c,rc==0);
        }else if(!strcmp(op,"close"))s->close=1;
        else if(!strcmp(op,"focus"))s->focus=s->show=1;
        else if(!strcmp(op,"hide"))s->show=-1;
        else if(!strcmp(op,"max") && argc==3)s->maximize=number(c,a[2])?1:-1;
        else if(!strcmp(op,"title") && argc==3){
            const char *title=JS_ToCString(c,a[2]);
            if(title){
                snprintf(info->title,sizeof(info->title),"%s",title);
                JS_FreeCString(c,title);
            }
        }else if(!strcmp(op,"bounds") && argc==6){
            s->x=number(c,a[2]);s->y=number(c,a[3]);
            s->w=number(c,a[4]);s->h=number(c,a[5]);
            s->move=s->x!=info->wsr.x||s->y!=info->wsr.y;
            s->resize=s->w>0&&s->h>0&&(s->w!=info->wsr.w||s->h!=info->wsr.h);
        }
    }
done:
    JS_FreeCString(c,op);
    return ret;
}
void register_desktop(JSContext *c,JSValueConst global){
    JS_SetPropertyStr(c,global,"nativeDesktop",JS_NewCFunction(c,desktop,"nativeDesktop",2));
}
void desktop_refresh(void){refresh=1;}
void desktop_refresh_others(xwin_t *source){
    // Input already presented this window synchronously. A shared reactive
    // tree still requires a refresh when another surface is visible.
    for(int i=0;i<MAX_WINDOWS;i++){
        xwin_t *win=surfaces[i].win;
        if(win && win!=source && win->xinfo && win->xinfo->visible){
            desktop_refresh();
            break;
        }
    }
}
void desktop_pump(bool shutdown){
    int dirty=refresh;
    refresh=0;
    for(int i=0;i<MAX_WINDOWS;i++){
        surface_t *s=surfaces+i;
        xwin_t *w=s->win;
        if(!w || (shutdown && !i))continue;
        if(s->close || shutdown || !w->xinfo){
            if(w->xinfo)xwin_close(w);
            if(i){
                xwin_destroy(w);
                memset(s,0,sizeof(*s));
                if(!shutdown)nsh_desktop_event(i,1);
                dirty=1;
            }
            continue;
        }
        if(s->show){
            int visible=s->show>0;s->show=0;
            xwin_set_visible(w,visible);
            if(nsh_gallery_test())printf("NSH_SURFACE %d %d %d %d %d %d\n",i,visible,
                w->xinfo->wsr.x,w->xinfo->wsr.y,w->xinfo->wsr.w,w->xinfo->wsr.h);
            dirty=1;
        }
        if(s->focus){s->focus=0;xwin_top(w);}
        if(s->maximize){
            int maximize=s->maximize>0;s->maximize=0;
            if((w->xinfo->state==XWIN_STATE_MAX)!=maximize)xwin_max(w);
            dirty=1;
        }
        if(s->resize){s->resize=0;xwin_resize_to(w,s->w,s->h);dirty=1;}
        if(s->move){s->move=0;xwin_move_to(w,s->x,s->y);dirty=1;}
        if(s->focused!=w->xinfo->focused){
            s->focused=w->xinfo->focused;
            if(!s->focused && i)nsh_desktop_event(i,2);
            dirty=1;
        }
    }
    if(dirty && !shutdown)for(int i=0;i<MAX_WINDOWS;i++){
        xwin_t *win=surfaces[i].win;
        if(win && win->xinfo && win->xinfo->visible)xwin_repaint(win);
    }
}
