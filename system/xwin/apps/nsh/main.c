#include <stdlib.h>
#include <unistd.h>
#include <stdio.h>
#include <graph/graph_svg.h>
#include <graph/graph_image.h>
#include <string.h>
#include <ewoksys/ipc_router.h>
#include <ewoksys/kernel_tic.h>
#include <ewoksys/thread.h>
#include <ewoksys/vfs.h>
#include <font/font.h>
#include <graph/graph_ex.h>
#include "nsh.h"

static graph_t *canvas;
static bool gallery, gallery_test, system_font;

#ifndef NSH_WAYLAND
#include <x/x.h>
#include <x/xwin.h>
#include "frame_clock.h"

int desktop_id(xwin_t *);
void desktop_start(xwin_t *);
void desktop_pump(bool);
void desktop_dispatch_begin(void);
void desktop_dispatch_end(int,bool);
void desktop_paint_begin(int);
bool desktop_paint_end(int,bool);
void desktop_begin_frame(void);
void desktop_submit(void);

/* Multiple windows, single event thread. libx owns the workspace mapping,
 * which can be replaced on every resize. Borrow it only during repaint. */
static xwin_t *painting_window;
static bool damage_staged;

int nsh_workspace_id(void) {
    return painting_window && painting_window->xinfo ? painting_window->xinfo->ws_g_shm_id : -1;
}

void nsh_damage(const grect_t *area) {
    if (!painting_window) return;
    xwin_set_damage(painting_window,area);
    damage_staged=true;
}

#else
#include "wayland.h"
#include <ewoksys/klog.h>
#ifdef EW_FOOT
int ew_foot_active=1;
#else
int ew_foot_active=0;
#endif
int nsh_workspace_id(void) { return nsh_wl_workspace(); }
void nsh_damage(const grect_t *area) { nsh_wl_damage(area); }
void nsh_wl_render(graph_t *g) {
    canvas=g;
    nsh_render(g->w,g->h);
    graph_unset_clip(g);
    canvas=NULL;
}
#endif

graph_t *nsh_shader_target(void) { return canvas; }
#ifdef NSH_WAYLAND
#include "../../libs/ewwl/app_text.h"
#include "p11.h"
#define EW_DPI_IMPL
#include "dpi.h"
const p11_app_t *p11;
#include "../ewwayd/app-registry.h"
#include "p27-thumbnail.inc"
#define ENTRY(key,title,en,zh,badge,color,icon,cmd,resource,slot,multi,w,h) \
    {#key,title,EW_APP_ID(key),w,h},
static const p11_app_t apps[]={ EW_APPS(ENTRY) };
#undef ENTRY
/* Keep measurement and painting on the same face. NSH provides a size,
 * not a separate weight, for each text primitive. */
static font_t *text_face(const char *s,int size) {
    enum text_role role=size>=sp(18) ? TITLE_TEXT:BODY_TEXT;
    if(mono_face) role=TERM_TEXT;
    font_t *result=app_face(role,0);
    while(s && *s) {
        uint32_t cp=app_next(&s);
        if(cp<0x2e80) continue;
        result=app_face(role,cp);
        if(result==cn_title) break;
    }
    return result;
}
#else
static font_t *font, *han_font;
static font_t* text_face(const char* text,int size) {
    (void)size;
    for(const unsigned char* p=(const unsigned char*)text; p && *p; ++p) {
        if(*p < 0xe4 || *p > 0xe9) continue;
        if(!han_font) han_font=font_new("system-cn",true);
        if(han_font) return han_font;
        break;
    }
    return font;
}
#endif
static const char gallery_entry[] = "/apps/nsh/res/gallery/App.tsx";

int nsh_gallery_test(void) {
    return gallery_test;
}

void nsh_clip(int x, int y, int w, int h) {
    if (canvas) graph_set_clip(canvas,x,y,w,h);
}

/* Only accept the small generated path format, not arbitrary file URLs. */
void nsh_icon(int x,int y,int w,int h,unsigned argb,const char *source) {
    if (!canvas || w <= 0 || h <= 0 || w > 512 || h > 512) return;
#ifdef NSH_WAYLAND
    if(p11 && (!strcmp(p11->key,"files") || !strcmp(p11->key,"images")) &&
       !strncmp(source,"nsh-thumbnail:",14)) {
        draw_thumbnail(canvas,x,y,w,h,source+14,argb);
        return;
    }
#endif
    graph_t *g = NULL;
    if (!strcmp(source, "/apps/nsh/res/gallery/star.svg") ||
        !strcmp(source, "/apps/nsh/res/gallery/logo-light.svg") ||
        !strcmp(source, "/apps/nsh/res/gallery/logo-dark.svg"))
        g = svg_image_new(source);
    else if (!strncmp(source,"<svg width=\"32\" height=\"32\" ",28))
        g = svg_image_new_from_data((const uint8_t *)source, strlen(source));
    if (g) {
        graph_blt_fit_alpha(g,0,0,g->w,g->h,canvas,x,y,w,h,255);
        graph_free(g);
    }
}

void nsh_video_blit(graph_t *image, int x, int y, int w, int h) {
    if (canvas && w > 0 && h > 0)
        graph_blt_fit(image,0,0,image->w,image->h,canvas,x,y,w,h);
}

void nsh_rect(int x, int y, int w, int h, int radius, unsigned argb) {
    if (!canvas || w <= 0 || h <= 0)
        return;
    int limit = (w < h ? w : h) / 2;
    if (radius > limit)
        radius = limit;
    if (radius > 0)
        graph_fill_round(canvas, x, y, w, h, radius, argb);
    else
        graph_fill_rect(canvas, x, y, w, h, argb);
}

void nsh_text(int x, int y, int size, unsigned argb, const char *text) {
#ifdef NSH_WAYLAND
    /* Terminal records contain one scalar at a cell centre. Align the
     * baseline across the whole row instead of aligning each ink box. */
    if(mono_face && canvas && text && *text && size>0 && size<=128) {
        const char *next=text;
        uint32_t cp=app_next(&next);
        if(!*next) {
            font_t *face=app_face(TERM_TEXT,cp);
            static struct metrics { font_t *font; int ascender; } cache[2][129];
            struct metrics *m=&cache[face!=mono_face][size];
            if(m->font!=face) {
                face_info_t info;
                m->font=face;
                m->ascender=font_get_face(face,size,&info)==0 ? info.ascender/64:size;
            }
            int baseline=y+(size*4+2)/5;
            graph_draw_char_font_fixed(canvas,x-size/2,baseline-m->ascender,cp,
                    face,size,argb,size,size);
            return;
        }
    }
#endif
    if (canvas && text && size > 0)
        graph_draw_text_font_align(canvas, x, y, 0, size, text, text_face(text,size), size,
                argb, system_font ? FONT_ALIGN_CENTER : (FONT_ALIGN_H_CENTER | FONT_ALIGN_TOP));
}

int nsh_width(int size, const char *text) {
    uint32_t w = 0, h = 0;
#ifdef NSH_WAYLAND
    if (body_face && size > 0 && size <= 128)
#else
    if (font && size > 0 && size <= 128)
#endif
        font_text_size(text,text_face(text,size),size,&w,&h);
    return w;
}

#ifndef NSH_WAYLAND
static bool smoke, ready, passed;
static uint32_t frame_hash;
static uint64_t deadline;
static void repaint(xwin_t *win, graph_t *g) {
    int id=desktop_id(win);
    desktop_paint_begin(id);
    nsh_desktop_event(id,0);
    canvas = g;
    painting_window = win;
    damage_staged = false;
    nsh_render(g->w, g->h);
    /* A full legacy frame may supersede a still-pending partial handoff. */
    if(!damage_staged || nsh_failed()) xwin_set_damage(win,NULL);
    painting_window = NULL;
    graph_unset_clip(canvas);
    canvas = NULL;
    bool more=desktop_paint_end(id,nsh_needs_render());
    if (!more && !id && gallery && !ready && !nsh_failed()) {
        ready = true;
        printf("NSH_GALLERY_READY %dx%d\n",g->w,g->h);
    }
    if (nsh_failed()) x_terminate(win->x);

    if (smoke) {
        frame_hash = 2166136261u;
        for (size_t i = 0; i < (size_t)g->w * g->h; ++i)
            frame_hash = (frame_hash ^ g->buffer[i]) * 16777619u;
    }
}

static void run_tick(xwin_t *,uint64_t);
static void input(xwin_t *win, xevent_t *ev) {
    int id=desktop_id(win);
    desktop_dispatch_begin();
    nsh_desktop_event(id,0);
    if(ev->type==XEVT_IM && ev->value.im.value>=X_SHORTCUT_BASE){
        if(nsh_gallery_test())printf("NSH_SHORTCUT %d focused=%d\n",ev->value.im.key_code,win->xinfo->focused);
        nsh_desktop_event(0,ev->value.im.value-X_SHORTCUT_BASE);
        return;
    }
    if(ev->type==XEVT_MOUSE && ev->state==MOUSE_STATE_CLICK && ev->value.mouse.button==MOUSE_BUTTON_RIGHT){
        nsh_desktop_event(desktop_id(win),3);
        return;
    }
    int changed = 0;
    /* xserverd synthesizes CLICK after UP and filters drags and canceled
     * touches. Handling UP too would activate every button twice. */
    if (ev->type == XEVT_MOUSE && ev->state == MOUSE_STATE_CLICK &&
            ev->value.mouse.button == MOUSE_BUTTON_LEFT) {
        gpos_t p = xwin_get_inside_pos(win, ev->value.mouse.x, ev->value.mouse.y);
        changed = nsh_press(p.x, p.y);
    } else if (ev->type == XEVT_MOUSE && ev->state == MOUSE_STATE_MOVE &&
               (ev->value.mouse.button == MOUSE_BUTTON_SCROLL_UP ||
                ev->value.mouse.button == MOUSE_BUTTON_SCROLL_DOWN)) {
        gpos_t p = xwin_get_inside_pos(win, ev->value.mouse.x, ev->value.mouse.y);
        changed = nsh_scroll(p.x,p.y,ev->value.mouse.button == MOUSE_BUTTON_SCROLL_UP ? -72 : 72);
    } else if (ev->type == XEVT_MOUSE && ev->state == MOUSE_STATE_MOVE) {
        gpos_t p = xwin_get_inside_pos(win, ev->value.mouse.x, ev->value.mouse.y);
        changed = nsh_hover(p.x,p.y);
    } else if (ev->type == XEVT_MOUSE &&
               (ev->state == MOUSE_STATE_DRAG ||
                ((ev->state == MOUSE_STATE_DOWN || ev->state == MOUSE_STATE_UP) &&
                 ev->value.mouse.button == MOUSE_BUTTON_LEFT))) {
        gpos_t p = xwin_get_inside_pos(win, ev->value.mouse.x, ev->value.mouse.y);
        changed = nsh_drag(p.x,p.y,ev->state == MOUSE_STATE_DOWN ? 0 :
                                    ev->state == MOUSE_STATE_DRAG ? 1 : 2);
    } else if (ev->type == XEVT_IM) {
        int key = ev->value.im.value;
        changed = nsh_key(key == '\n' ? '\r' : key, ev->state == XIM_STATE_PRESS,
                          ev->value.im.shift, ev->value.im.ctrl);
        if (changed < 0) {
            xwin_close(win);
            return;
        }

    }
    if (nsh_failed()) x_terminate(win->x);
    else {
        desktop_dispatch_end(id,changed!=0);
        /* x_run invokes on_loop only when the event queue drains. Bound
         * latency under continuous input, without closing event targets
         * from inside their own dispatch callback. */
        uint64_t now=0;
        kernel_tic_nsec(&now);
        if(deadline && now>=deadline){
            run_tick(win,now);
            desktop_submit();
        }
    }
}

static void run_tick(xwin_t *win,uint64_t now) {
    if (nsh_frame_due(&deadline,now)) {
        desktop_begin_frame();
        desktop_dispatch_begin();
        nsh_desktop_event(0,0);
        int changed = nsh_tick();
        if (nsh_failed()) x_terminate(win->x);
        else desktop_dispatch_end(0,changed!=0);
    }
}
static void app_loop(void *data) {
    xwin_t *win = data;
    uint64_t now=0;
    kernel_tic_nsec(&now);
    run_tick(win,now);
    // Deliver pending surface actions even if input woke us before the tick.
    desktop_pump(false);
    kernel_tic_nsec(&now);
    uint32_t wait=nsh_frame_wait(deadline,now);
    if(wait>1000 && xwin_present_pending())wait=1000;
    if(wait) x_wait_event_timeout(win->x,wait);
}

/* The test runs several clicks in one x_run callback. Give libx the
 * retries it would normally get between events, or desktop_submit can
 * skip the next paint while the previous frame is waiting for xserverd.
 * origin-kernel keeps the shared-memory legacy presentation path, so the
 * retry hook is still required here. */
static bool smoke_present(xwin_t *win) {
    for (int retry = 0; win->present_pending && retry < 1000; ++retry) {
        xwin_retry_pending_presents();
        if (win->present_pending) usleep(1000);
    }
    if (win->present_pending) puts("NSH smoke: timed out presenting frame");
    return !win->present_pending;
}

/* Run the original TSX test through the mounted window. */
static void smoke_loop(void *data) {
    xwin_t *win = data;
    if (!smoke_present(win)) {
        xwin_close(win);
        return;
    }
    desktop_begin_frame();
    desktop_submit();
    fsinfo_t info;
    ipc_service_t service;
    int mode = ipc_router_get_mode();
    bool frame = vfs_get_by_fd(win->fd, &info) == 0 &&
        ipc_router_service(info.mount_pid, win->fd, &service) == 0 &&
        (service.features & IPC_IO_FRAME);
    bool routed = frame && mode != IPC_MODE_LEGACY && thread_get_id() >= 0;
    printf("NSH /dev/x mode=%d IPC_IO_FRAME=%d present=%s\n", mode, frame,
            win->xinfo->fps_async ? "async" : (routed ? "keyed" : "legacy"));

    grect_t r = win->xinfo->wsr;
    for (int i = 0; i < 64; ++i) {
        if (!smoke_present(win)) break;
        int target = nsh_test_step(i == 0);
        if (target < 0) {
            passed = target == -1 && i > 0;
            break;
        }
        uint32_t before = frame_hash;
        xevent_t click = { .type = XEVT_MOUSE, .state = MOUSE_STATE_CLICK,
            .win = win->xinfo_shm_id };
        click.value.mouse.button = MOUSE_BUTTON_LEFT;
        click.value.mouse.x = r.x + (target >> 16);
        click.value.mouse.y = r.y + (target & 65535);
        xwin_dispatch_event(win->x, &click);
        desktop_begin_frame();
        desktop_submit();
        printf("NSH TSX press %d pixels=%x\n", i+1,frame_hash);
        if (before == frame_hash) break;
    }
    xwin_close(win);
}

static int run_window(int argc, char **argv) {
    smoke = argc == 2 && strcmp(argv[1], "--smoke") == 0;
    int status = 1;
    x_t x;
    x_theme_t theme;
    x_init(&x, NULL);
    const char *source = argc > 1 && !smoke ? argv[1] : "/apps/nsh/res/App.tsx";
    bool settings = !strcmp(source, NSH_SETTINGS_ENTRY);
    bool activity = !strcmp(source, NSH_ACTIVITY_ENTRY);
    system_font = settings || activity;
    font = font_new(!system_font && x_get_theme(&theme) == 0 ? theme.fontName : DEFAULT_SYSTEM_FONT, true);
    if (!font) {
        fprintf(stderr, "nsh: cannot load system font\n");
        goto done;
    }
    if (gallery) {
        source = gallery_entry;
        nsh_set_demo(argc > 2 ? argv[2] : NULL);
    }
    if (nsh_open(source))
        goto done;
    grect_t desk;
    if (x_get_desktop_space(-1, &desk) != 0 || desk.w <= 0 || desk.h <= 0) {
        fprintf(stderr, "nsh: cannot query desktop space\n");
        goto done;
    }
    /* xwin_open positions the client area. Some desktops include the menu
     * in the reported space, so leave room for both it and the title bar. */
    int top = x_hidpi_size(32) - desk.y;
    if (top < 0)
        top = 0;
    top += x_hidpi_size(40);
    int margin = x_hidpi_size(8);
    int w = desk.w - 2 * margin;
    int h = desk.h - top - 2 * margin;
    if (w <= 0 || h <= 0) {
        fprintf(stderr, "nsh: desktop too small\n");
        goto done;
    }
    bool monitor = !strcmp(source, NSH_XPROCS_ENTRY);
    const char *title = activity ? "Activity Monitor" : settings ? "System Settings" : monitor ? "xprocs" : gallery ? "Native Shell Gallery" : "Native Shell";
    int maxw = activity ? x_hidpi_size(1000) : settings ? x_hidpi_size(800) : monitor ? x_hidpi_size(920) : gallery ? 1080 : 480;
    int maxh = settings || activity ? x_hidpi_size(650) : monitor ? x_hidpi_size(620) : gallery ? 850 : 640;
    if (w > maxw) w = maxw;
    if (h > maxh) h = maxh;
    int left = desk.x + (desk.w - w) / 2;
    int y = desk.y + top + (desk.h - top - h) / 2;
    xwin_t *win = xwin_open(&x, -1, left, y, w, h, title, XWIN_STYLE_NORMAL);
    if (!win) {
        fprintf(stderr, "nsh: cannot open xserverd window\n");
        goto done;
    }
    desktop_start(win);
    win->on_event = input;
    win->on_repaint = repaint;
    if (smoke)
        x.on_loop = smoke_loop;
    else
        x.on_loop = app_loop;
    if (xwin_set_visible(win, true) < 0 || x_run(&x, win) < 0)
        fprintf(stderr, "nsh: xserverd unavailable\n");
    else if (!nsh_failed() && (!smoke || passed))
        status = 0;
    desktop_pump(true);
    if (win->xinfo)
        xwin_close(win);
    xwin_destroy(win);
done:
    nsh_close();
    if(han_font) font_free(han_font);
    if (font)
        font_free(font);
    if (smoke)
        puts(status == 0 ? "NSH_SMOKE_OK" : "NSH_SMOKE_FAIL");
    return status;
}

#else
static int run_window(int argc,char **argv) {
    const char *source=argc>1 ? argv[1] : "/apps/nsh/res/App.tsx";
    const char *title="NSH";
    int width=480,height=540;
    char entry[96];
    if(!strcmp(source,"--p11")) {
        if(argc!=3) return 1;
        for(unsigned i=0;i<sizeof(apps)/sizeof(*apps);i++)
            if(apps[i].w && !strcmp(argv[2],apps[i].key)) p11=&apps[i];
        if(!p11) return 1;
        const char *base=!strncmp(argv[0],P13_STAGE,sizeof(P13_STAGE)-1) ? P13_TRIAL:
                         !strncmp(argv[0],P12_STAGE,sizeof(P12_STAGE)-1) ? P12_TRIAL:
                         !strncmp(argv[0],P11_STAGE,sizeof(P11_STAGE)-1) ? P11_TRIAL:P11_RES;
        snprintf(entry,sizeof(entry),"%s%s.tsx",base,p11->key);
        source=entry;
        title=ew_foot_active ? "Foot":p11->title;
        width=p11->w;
        height=p11->h;
    } else if(gallery) {
        source=gallery_entry;
        title="NSH Gallery";
        width=960;
        nsh_set_demo(argc>2 ? argv[2] : NULL);
    } else if(!strcmp(source,"--gomoku") || !strcmp(source,"/apps/gomoku/res/App.tsx")) {
        source="/apps/gomoku/res/App.tsx";
        title="Gomoku";
        width=840;
    } else if(!strcmp(source,"--activity") || !strcmp(source,NSH_ACTIVITY_ENTRY)) {
        source=NSH_ACTIVITY_ENTRY;
        title="Activity Monitor";
        width=960;
    }
    if(dpi_active() && p11) {
        // Reserve title, panel and dock on the 720dp reference display.
        if(height>540) height=540;
        if(!strcmp(p11->key,"palette")) height=324;
        if(!strcmp(p11->key,"calc")) width=360;
    }
    nsh_wl_start(source);
    system_font=!strcmp(source,NSH_SETTINGS_ENTRY) || !strcmp(source,NSH_ACTIVITY_ENTRY);
    if(!text_init(p11 && !strcmp(p11->key,"terminal"))) { text_finish(); return 1; }
    int status=1;
    if(!nsh_open(source)) status=nsh_wl_run(title,width,height);
    if(status) nsh_stage("error");
    nsh_close();
    clear_thumbnails();
    text_finish();
    return status;
}
#endif

/* Large TSX modules can exceed EwokOS's default 32-page process stack
 * while Sucrase walks their syntax trees. Keep the VM and all callbacks
 * on one AAPCS64-aligned stack for their entire lifetime. Preserve the
 * caller's SP in a callee-saved register and restore it before freeing. */
extern int nsh_stack_call(int argc, char **argv, void *end,
                              int (*entry)(int, char **));
__asm__(".text\n"
        ".p2align 2\n"
        "nsh_stack_call:\n"
        "stp x19, x30, [sp, #-16]!\n"
        "mov x19, sp\n"
        "mov sp, x2\n"
        "blr x3\n"
        "mov sp, x19\n"
        "ldp x19, x30, [sp], #16\n"
        "ret\n");

int main(int argc, char **argv) {
#ifdef NSH_WAYLAND
#ifdef EW_FOOT
    /* Keep the public executable native and argument-free. Select the
     * terminal UI internally, without exec or accepting arbitrary TSX. */
    if(argc!=1) {
        int help=argc==2 && (!strcmp(argv[1],"--help") || !strcmp(argv[1],"-h"));
        fprintf(help ? stdout:stderr,"Usage: foot\nOpen a Wayland terminal running /bin/shell.\n");
        return help ? 0:1;
    }
    char *terminal_args[]={argv[0],"--p11","terminal",NULL};
    argv=terminal_args;
    argc=3;
    setenv("TERM","xterm-256color");
    setenv("TERM_PROGRAM","foot");
    setenv("COLORTERM","truecolor");
    klog("FOOT_START backend=ewokos\n");
#endif
    extern int nsh_resident(int,char **);
    int resident=argc>1 && !strcmp(argv[1],"--resident");
    if(!resident && dpi_init(argv[0])<0) {
        fprintf(stderr,"NSH: could not read the active Wayland display profile\n");
        return 1;
    }
#endif
    gallery_test = argc > 1 && !strcmp(argv[1], "--gallery-test");
    gallery = gallery_test || (argc > 1 &&
        (!strcmp(argv[1], "--gallery") || !strcmp(argv[1], gallery_entry)));
    const size_t size = gallery ? NSH_GALLERY_STACK : NSH_APP_STACK;
    unsigned char *stack = malloc(size + 15);
    if (!stack) {
        fprintf(stderr, "nsh: cannot allocate application stack\n");
        return 1;
    }
    void *end = (void *)((uintptr_t)(stack + size + 15) & ~(uintptr_t)15);
    int (*entry)(int,char **)=run_window;
#ifdef NSH_WAYLAND
    if(resident) entry=nsh_resident;
#endif
    int status = nsh_stack_call(argc, argv, end, entry);
    free(stack);
    return status;
}
