#include <stdio.h>
#include <string.h>
#include <ewoksys/ipc_router.h>
#include <ewoksys/thread.h>
#include <ewoksys/vfs.h>
#include <font/font.h>
#include <graph/graph_ex.h>
#include <x/x.h>
#include <x/xwin.h>
#include "nsh.h"

/* Single window, single event thread. libx owns the workspace mapping,
 * which can be replaced on every resize. Borrow it only during repaint. */
static graph_t *canvas;
static font_t *font;
static bool smoke;
static bool passed;
static uint32_t frame_hash;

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
    if (canvas && text && size > 0)
        graph_draw_text_font_align(canvas, x, y, 0, size, text, font, size,
                argb, FONT_ALIGN_H_CENTER | FONT_ALIGN_TOP);
}

int nsh_width(int size, const char *text) {
    uint32_t w = 0, h = 0;
    if (font && size > 0 && size <= 128)
        font_text_size(text,font,size,&w,&h);
    return w;
}

static void repaint(xwin_t *win, graph_t *g) {
    canvas = g;
    nsh_render(g->w, g->h);
    canvas = NULL;
    if (nsh_failed()) x_terminate(win->x);

    if (smoke) {
        frame_hash = 2166136261u;
        for (size_t i = 0; i < (size_t)g->w * g->h; ++i)
            frame_hash = (frame_hash ^ g->buffer[i]) * 16777619u;
    }
}

static void input(xwin_t *win, xevent_t *ev) {
    int changed = 0;
    /* xserverd synthesizes CLICK after UP and filters drags and canceled
     * touches. Handling UP too would activate every button twice. */
    if (ev->type == XEVT_MOUSE && ev->state == MOUSE_STATE_CLICK &&
            ev->value.mouse.button == MOUSE_BUTTON_LEFT) {
        gpos_t p = xwin_get_inside_pos(win, ev->value.mouse.x, ev->value.mouse.y);
        changed = nsh_press(p.x, p.y);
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
    else if (changed)
        xwin_repaint(win);
}

/* Run the original TSX test through the mounted window. */
static void smoke_loop(void *data) {
    xwin_t *win = data;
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
        printf("NSH TSX press %d pixels=%x\n", i+1,frame_hash);
        if (before == frame_hash) break;
    }
    xwin_close(win);
}

int main(int argc, char **argv) {
    smoke = argc == 2 && strcmp(argv[1], "--smoke") == 0;
    int status = 1;
    x_t x;
    x_theme_t theme;
    x_init(&x, NULL);
    font = font_new(x_get_theme(&theme) == 0 ? theme.fontName : DEFAULT_SYSTEM_FONT, true);
    if (!font) {
        fprintf(stderr, "nsh: cannot load system font\n");
        goto done;
    }
    if (nsh_open(argc > 1 && !smoke ? argv[1] : "/apps/nsh/res/App.tsx"))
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
    if (w > 480)
        w = 480;
    if (h > 640)
        h = 640;
    int left = desk.x + (desk.w - w) / 2;
    int y = desk.y + top + (desk.h - top - h) / 2;
    xwin_t *win = xwin_open(&x, -1, left, y, w, h, "Native Shell", XWIN_STYLE_NORMAL);
    if (!win) {
        fprintf(stderr, "nsh: cannot open xserverd window\n");
        goto done;
    }
    win->on_event = input;
    win->on_repaint = repaint;
    if (smoke)
        x.on_loop = smoke_loop;
    if (xwin_set_visible(win, true) < 0 || x_run(&x, win) < 0)
        fprintf(stderr, "nsh: xserverd unavailable\n");
    else if (!nsh_failed() && (!smoke || passed))
        status = 0;
    if (win->xinfo)
        xwin_close(win);
    xwin_destroy(win);
done:
    nsh_close();
    if (font)
        font_free(font);
    if (smoke)
        puts(status == 0 ? "NSH_SMOKE_OK" : "NSH_SMOKE_FAIL");
    return status;
}
