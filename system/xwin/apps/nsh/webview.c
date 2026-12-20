/* EWebView calls its listener from tick() on the UI thread. No QuickJS
 * handles or borrowed window buffers cross into browser worker threads. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <quickjs.h>
#include <ewebview.h>
#include "nsh.h"
extern graph_t *nsh_shader_target(void);
typedef struct {
    ewebview_t *view;
    eweb_surface_t *surface;
    char *html;
    char title[256], url[1024], message[4096];
    int width,height,scroll,max,dirty,nav;
    eweb_net_api_t net;
} page_t;
static page_t pages[4];

static void drop(page_t *p) {
    if(p->surface)ewebview_release_frame(p->view,p->surface);
    if(p->view)ewebview_destroy(p->view);
    free(p->html);
    memset(p,0,sizeof(*p));
}
void close_web(void){for(int i=0;i<4;i++)drop(&pages[i]);}
static void frame(void *data,eweb_surface_t *surface,int x,int y,int w,int h){
    page_t *p=data;
    if(p->surface)ewebview_release_frame(p->view,p->surface);
    p->surface=surface;p->dirty=1;p->scroll=y;p->max=h-p->height;
    if(nsh_gallery_test())printf("NSH_WEB_FRAME %d %d\n",w,h);
}
static void title(void *data,const char *v){
    page_t *p=data;snprintf(p->title,sizeof(p->title),"%s",v?v:"");p->nav=1;
}
static void url(void *data,const char *v){
    page_t *p=data;snprintf(p->url,sizeof(p->url),"%s",v?v:"");p->nav=1;
}
static void dialog(void *data,const char *v){
    page_t *p=data;
    if(p->html && v && !strncmp(v,"nsh:",4))snprintf(p->message,sizeof(p->message),"%s",v+4);
}
// Only the in-memory document can be read by file://. No arbitrary guest
// paths or cross-origin requests are exposed to a scripted page.
static uint8_t *local(void *data,const char *path,int *size){
    page_t *p=data;
    while(*path=='/')path++;
    if(!strcmp(path,"nsh-default.css"))return p->net.read_file(p->net.ud,"/apps/nsh/res/web.css",size);
    if(!p->html || strcmp(path,"nsh-inline.html"))return NULL;
    *size=strlen(p->html);return (uint8_t*)strdup(p->html);
}
static bool offline(void *data,const char *uri,const char *method,const char *body,int len,
    const eweb_http_header_t *headers,int n,eweb_http_response_t *resp){
    page_t *p=data;
    const char *file=NULL;
    if(!strcmp(uri,"https://nsh.dev")||!strcmp(uri,"https://nsh.dev/"))file="/apps/nsh/res/nsh-home.html";
    if(!strcmp(uri,"https://nsh.dev/gallery")||!strcmp(uri,"https://nsh.dev/gallery/"))file="/apps/nsh/res/nsh-gallery.html";
    memset(resp,0,sizeof(*resp));
    if(!file)return false;
    resp->body=p->net.read_file(p->net.ud,file,&resp->body_size);
    resp->status=resp->body?200:404;
    return resp->body!=NULL;
}
static void dispose(void *data,eweb_http_response_t *r){free(r->body);}
static int val(JSContext *c,JSValueConst arg){int32_t v=0;JS_ToInt32(c,&v,arg);return v;}
static JSValue web(JSContext *c,JSValueConst self,int argc,JSValueConst *a){
    if(argc<2)return JS_ThrowTypeError(c,"missing browser handle");
    int id=val(c,a[1]);
    const char *op=JS_ToCString(c,a[0]);
    if(!op)return JS_EXCEPTION;
    JSValue result=JS_UNDEFINED;
    if(!strcmp(op,"open") && argc==4){
        for(id=0;id<4&&pages[id].view;id++);
        if(id==4){result=JS_ThrowRangeError(c,"WebView limit");goto done;}
        page_t *p=&pages[id];
        const char *source=JS_ToCString(c,a[2]);
        if(!source){result=JS_EXCEPTION;goto done;}
        int mode=val(c,a[3]); // 0 cached URL, 1 inline, 2 network
        eweb_port_t port;
        eweb_port_ewokos(&port,NULL);
        p->net=port.net;
        port.net.resolve_resource=NULL;
        port.net.read_file=local;
        port.net.ud=p;
        if(mode!=2){
            port.net.ud=p;
            port.net.request=offline;port.net.free_response=dispose;
            if(mode==1){
                p->html=strdup(source);
                port.net.read_file=local;
                port.net.request=NULL;
            }
        }
        p->view=ewebview_create(&port);
        if(!p->view){drop(p);result=JS_ThrowInternalError(c,"WebView initialization failed");}
        else {
            eweb_listener_t l;
            eweb_listener_init(&l);
            l.ud=p;l.on_frame=frame;l.on_url=url;l.on_title=title;l.on_dialog=dialog;
            ewebview_set_listener(p->view,&l);
            ewebview_set_default_css(p->view,"file:///nsh-default.css");
            ewebview_set_js_enabled(p->view,mode==1);
            ewebview_load(p->view,mode==1?"file:///nsh-inline.html":source);
            result=JS_NewInt32(c,id+1);
        }
        JS_FreeCString(c,source);
        goto done;
    }
    if(id<1||id>4||!pages[id-1].view)goto done;
    page_t *p=&pages[id-1];
    if(!strcmp(op,"close"))drop(p);
    else if(!strcmp(op,"tick")){
        ewebview_tick(p->view);
        if(p->dirty||p->nav||*p->message){
            result=JS_NewObject(c);
            if(p->nav){
                JS_SetPropertyStr(c,result,"url",JS_NewString(c,p->url));
                JS_SetPropertyStr(c,result,"title",JS_NewString(c,p->title));
            }
            if(*p->message)JS_SetPropertyStr(c,result,"message",JS_NewString(c,p->message));
            JS_SetPropertyStr(c,result,"paint",JS_NewBool(c,p->dirty));
            p->message[0]=p->nav=p->dirty=0;
        }
    } else if(!strcmp(op,"paint")&&argc==6){
        int x=val(c,a[2]),y=val(c,a[3]),w=val(c,a[4]),h=val(c,a[5]);
        if(w<1||h<1||w>4096||h>4096)goto done;
        if(w!=p->width||h!=p->height)ewebview_set_viewport(p->view,p->width=w,p->height=h);
        graph_t *dst=nsh_shader_target();
        if(p->surface&&dst){
            graph_t *src=eweb_port_ewokos_surface_native(p->surface);
            if(src)graph_blt(src,0,EWEB_FRAME_OVERSCAN,w,h,dst,x,y,w,h);
        }
    } else if(!strcmp(op,"click")&&argc==4){
        eweb_event_t e={EWEB_MOUSE_DOWN,EWEB_BUTTON_LEFT,val(c,a[2]),val(c,a[3]),0};
        ewebview_post_event(p->view,&e);e.mouse_state=EWEB_MOUSE_UP;
        ewebview_post_event(p->view,&e);e.mouse_state=EWEB_MOUSE_CLICK;ewebview_post_event(p->view,&e);
    } else if(!strcmp(op,"wheel")&&argc==3){
        int next=p->scroll+val(c,a[2]);
        if(next>p->max)next=p->max;
        if(next<0)next=0;
        result=JS_NewBool(c,next!=p->scroll);
        if(next!=p->scroll)ewebview_scroll(p->view,0,p->scroll=next);
    } else if(!strcmp(op,"eval")&&p->html&&argc==3){
        const char *code=JS_ToCString(c,a[2]);
        if(code){ewebview_eval_js(p->view,code);JS_FreeCString(c,code);}
    }
done:
    JS_FreeCString(c,op);
    return result;
}
void register_web(JSContext *c,JSValueConst global){
    JS_SetPropertyStr(c,global,"nativeWeb",JS_NewCFunction(c,web,"nativeWeb",2));
}

// The EwokOS libc exports strtol (64-bit long on AArch64), but Mario's
// microtask budget parser also imports the decimal convenience wrapper.
__attribute__((weak)) long long atoll(const char *s){return strtol(s,NULL,10);}
