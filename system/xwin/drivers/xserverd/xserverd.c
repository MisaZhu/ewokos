/*xserverd: the X server daemon of EwokOS.

  This file holds the process entry (main), startup/shutdown and the
  configuration loading. The rest of the daemon is split into modules:

  - xserver.h     shared types (x_t, xwin_t, ...) and small helpers
  - xwin.c        window list, focus, client events, the shm update handshake
  - xrender.c     compositing: desktop, window content and frame drawing
  - xrepaint.c    per-display repaint pipeline and dirty rect collection
  - xinput.c      mouse/touch and IME input handling
  - xwin_cmd.c    X protocol command handlers (geometry, themes, ...)
  - xserver_dev.c vdevice callbacks and the main loop step
  - cursor.c      cursor bitmap drawing
  - xevtpool.c    per-client event queues
  - xtheme.c      theme file loading
  - xcmd.c        debug command handler
*/
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <ewoksys/proc.h>
#include <ewoksys/ipc.h>
#include <ewoksys/syscall.h> //IPC_ERROR_RETRY
#include <ewoksys/klog.h>
#include <ewoksys/kernel_tic.h>
#include <tinyjson/tinyjson.h>
#include <graph/graph_png.h>
#include <displayman/displayman.h>
#include "xserver.h"
#include "xtheme.h"

/*from libx: keeps its x_hidpi_size theme cache in sync with the config*/
void x_set_hidpi(bool hidpi, float scale);

bool check_xwm(x_t* x) {
    if(x->xwm_pid < 0) {
        x->xwm_uuid = 0;
        return false;
    }

    if(proc_check_uuid(x->xwm_pid, x->xwm_uuid) == x->xwm_uuid)
        return true;

    x->xwm_pid = -1;
    x->xwm_uuid = 0;
    return false;
}

/*circuit breaker (see X_XWM_FAIL_LIMIT in xserver.h): a live xwm that keeps
  failing its draw budget is wedged, not slow - degrade exactly like a dead
  one instead of deferring every window forever. Any answered call heals it.*/
void xwm_draw_ok(x_t* x) {
    if(x->xwm_down_ms != 0) {
        slog("xserverd: xwm answering again, decorations restored\n");
        /*the degraded steps skipped RELEASE_CANVASES notifications, so xwm
          may still map shm ids that were freed and recycled meanwhile: drop
          its whole mapping cache before the next decoration draw reads it*/
        x_release_canvases(x, 0, NULL, -1);
    }
    x->xwm_fail_streak = 0;
    x->xwm_down_ms = 0;
}

void xwm_draw_failed(x_t* x) {
    if(x->xwm_fail_streak < X_XWM_FAIL_LIMIT)
        x->xwm_fail_streak++;
    if(x->xwm_fail_streak >= X_XWM_FAIL_LIMIT) {
        if(x->xwm_down_ms == 0)
            slog("xserverd: xwm unresponsive (%u consecutive draws), degrading\n",
                    x->xwm_fail_streak);
        uint64_t now = kernel_tic_ms(0);
        x->xwm_down_ms = (now == 0) ? 1 : now;
    }
}

bool xwm_usable(x_t* x) {
    if(!check_xwm(x))
        return false;
    if(x->xwm_down_ms == 0)
        return true;
    /*down: let one bounded attempt through per probe interval - the call
      itself is the probe, its answer (ok or failed) re-arms or heals*/
    return (kernel_tic_ms(0) - x->xwm_down_ms) >= X_XWM_PROBE_MS;
}

void x_release_canvases(x_t* x, ewokos_addr_t win, const int32_t* ids, int count) {
    if(!check_xwm(x))
        return;
    proto_t in;
    PF->init(&in)->add(&in, &win, sizeof(win))->addi(&in, count);
    for(int i = 0; i < count; i++)
        PF->addi(&in, ids[i]);
    /*bounded: a wedged xwm must not park the release path either; the
      notification is cosmetic (xwm drops its cached mappings), losing it
      only costs xwm some stale cache entries until its next theme reload*/
    ipc_call_bounded(x->xwm_pid, XWM_CNTL_RELEASE_CANVASES, &in, NULL,
            X_XWM_CALL_BUDGET_US);
    PF->clear(&in);
}

void x_free_canvas(x_t* x, graph_t* g) {
    if(g == NULL)
        return;
    if(g->shm_id >= 0)
        x_release_canvases(x, 0, &g->shm_id, 1);
    graph_free(g);
}

/*a DRAW_FRAME handed to xwm may still be in flight (its budget expired and
  the reply was not collected). Drain it bounded before the window's canvases
  are freed or rebuilt, so the late draw cannot write into a shm id that gets
  recycled right after. A wedged xwm costs at most the budget, never parks
  the caller.*/
void x_drain_frame_draw(x_t* x, xwin_t* win) {
    if(win->frame_draw_ipc_id < 0)
        return;
    proto_t out;
    PF->init(&out);
    ipc_poll_t poll = {0, 0};
    uint32_t waited = 0;
    while(waited < X_XWM_CALL_BUDGET_US) {
        if(ipc_reply_try(x->xwm_pid, win->frame_draw_ipc_id, &out) != IPC_ERROR_RETRY)
            break;
        waited += ipc_poll_pause(&poll);
    }
    PF->clear(&out);
    win->frame_draw_ipc_id = -1;
}

void x_dirty(x_t* x, int32_t display_index) {
    for(xwin_t* w = x->win_head; w != NULL; w = w->next)
        if(w->xinfo != NULL && (display_index < 0 ||
                w->xinfo->display_index == (uint32_t)display_index))
            w->backdrop_valid = false;
    if(display_index >= 0) {
        x_display_t *display = &x->displays[display_index];
        display->dirty = true;
        display->need_repaint = true;
        return;
    }

    for(uint32_t i=0; i<DISP_MAX; i++) {
        x_display_t *display = &x->displays[i];
        if(!display->active)
            continue;
        display->dirty = true;
        display->need_repaint = true;
    }
}

void x_repaint_req(x_t* x, int32_t display_index) {
    if(display_index >= 0 && display_index < DISP_MAX) {
        x_display_t *display = &x->displays[display_index];
        if(display->active)
            display->need_repaint = true;
        return;
    }

    for(uint32_t i=0; i<DISP_MAX; i++) {
        x_display_t *display = &x->displays[i];
        if(!display->active)
            continue;
        display->need_repaint = true;
    }
}

static int x_init_display(x_t* x) {
    for(uint32_t i=0; i<DISP_MAX; i++) {
        if(!x->displays[i].active)
            continue;
        x_display_t* display = &x->displays[i];

        if(displayman_open(x->display_man, display->display_index, &display->display) != 0)
            continue;
        graph_t *g_display = display_fetch_graph(&display->display);
        if(g_display == NULL)
            continue;
        display->g_display = g_display;
        display->g = g_display;
        /*g_display is the off-screen back buffer returned by display_fetch_graph;
          xwm must draw the desktop/decoration into the SAME canvas the compositor
          reads, so hand xwm the canvas's shm id (tracks the cache, not the fb).*/
        display->g_shm_id = g_display->shm_id;
        display->desktop_rect.x = 0;
        display->desktop_rect.y = 0;
        display->desktop_rect.w = g_display->w;
        display->desktop_rect.h = g_display->h;
    }
    return 0;
}

static uint32_t active_displays(x_t* x, json_var_t* display_arr_var) {
    for(uint32_t i = 0; i < DISP_MAX; i++) {
        x->displays[i].active = false;
    }

    uint32_t num = 0;
    if(display_arr_var != NULL && display_arr_var->json_is_array != 0) {
        uint32_t size = json_var_array_size(display_arr_var);
        for(uint32_t i = 0; i < size && num < DISP_MAX; i++) {
            json_var_t* item = json_var_array_get_var(display_arr_var, i);
            if(item == NULL || item->type != JSON_V_INT)
                continue;

            int32_t index = json_var_get_int(item);
            if(index < 0 || index >= DISP_MAX)
                continue;

            x->displays[num].active = true;
            x->displays[num].display_index = index;
            num++;
        }
    }

    if(num == 0) {
        x->displays[0].active = true;
        x->displays[0].display_index = 0;
        num = 1;
    }

    return num;
}

static int32_t x_get_first_active_display(x_t* x) {
    if(x->displays[0].active && x->displays[0].g != NULL) {
        return 0;
    }
    return -1;
}

static int32_t read_config(x_t* x, const char* fname) {
    json_var_t *conf_var = json_parse_file(fname);	

    json_var_t* display_arr_var = json_get_obj(conf_var, "displays");
    x->display_num = active_displays(x, display_arr_var);

    x->config.fps = json_get_int_def(conf_var, "fps", 30);
    x->config.multi_task = json_get_int_def(conf_var, "multi_task", 0);
    x->config.fps_async = json_get_int_def(conf_var, "fps_async", 0);
    int hidpi_cfg = json_get_int_def(conf_var, "hidpi", 0);
    x->config.hidpi_auto = hidpi_cfg < 0;
    if(!x->config.hidpi_auto) {
        x->config.hidpi = hidpi_cfg != 0;
        x->config.hidpi_scale = json_get_float_def(conf_var, "hidpi_scale", 2.0);
        x->cursor.hidpi = x->config.hidpi;
        x_set_hidpi(x->config.hidpi, x->config.hidpi_scale);
    }
    x->config.bg_proc_priority = json_get_int_def(conf_var, "bg_proc_priority", 2);

    x->show_cursor = true;
    const char* v = json_get_str_def(conf_var, "theme", "default");
    strncpy(x->config.theme_name, v, THEME_NAME_MAX-1);

    /*xwm to spawn once /dev/x is served: a bare name is looked up in
      /sbin/x/xwm, a value with a directory is used as the full path.
      Empty means no window manager (decoration-less desktop).*/
    v = json_get_str_def(conf_var, "xwm", X_DEFAULT_XWM);
    if(v[0] != 0) {
        if(strchr(v, '/') != NULL)
            strncpy(x->config.xwm_fname, v, FS_FULL_NAME_MAX-1);
        else
            snprintf(x->config.xwm_fname, FS_FULL_NAME_MAX-1, "/sbin/x/xwm/%s", v);
    }

    v = json_get_str_def(conf_var, "cursor", "");
    if(strcmp(v, "touch") == 0)
        x->cursor.type = CURSOR_TOUCH;
    else if(strcmp(v, "mouse") == 0)
        x->cursor.type = CURSOR_MOUSE;
    else {
        if(strcmp(v, "none") == 0)
            x->show_cursor = false;
    }

    v = json_get_str_def(conf_var, "logo", "/usr/system/icons/xlogo.png");
    strncpy(x->config.logo_fname, v, FS_FULL_NAME_MAX-1);
    x->config.logo = png_image_new(v);

    if(conf_var != NULL)
        json_var_unref(conf_var);
    return 0;
}

static int x_init(x_t* x, const char* display_man) {
    memset(x, 0, sizeof(x_t));
    x->xwm_pid = -1;
    x->vnc_pid = -1;
    x->vnc_display.fd = -1;
    for(uint32_t i = 0; i < DISP_MAX; i++) {
        x->displays[i].g_shm_id = -1;
    }

    x->display_man = display_man;
    read_config(x, "/etc/x/x.json");

    if(x_init_display(x) != 0)
        return -1;

    int32_t display_index = x_get_first_active_display(x);
    if(display_index == -1)
        return -1;
    x->current_display = display_index;
    x_display_t* display = &x->displays[display_index];
    if(x->config.hidpi_auto && display->g != NULL) {
        uint32_t w = (uint32_t)display->g->w;
        uint32_t h = (uint32_t)display->g->h;
        float scale = 1.0f;
        if(w >= 3840u || h >= 2160u)
            scale = 2.0f;
        else if(w >= 2560u || h >= 1440u)
            scale = 1.5f;
        x->config.hidpi = scale > 1.0f;
        x->config.hidpi_scale = scale;
        x->cursor.hidpi = x->config.hidpi;
        x_set_hidpi(x->config.hidpi, x->config.hidpi_scale);
        slog("xserverd: auto hidpi %ux%u -> enabled=%d scale=%.2f\n",
                (unsigned)w, (unsigned)h, x->config.hidpi ? 1 : 0,
                (double)x->config.hidpi_scale);
    }

    x->cursor.cpos.x = display->g->w/2;
    x->cursor.cpos.y = display->g->h/2;
    x->mouse_state.last_pos.x = x->cursor.cpos.x;
    x->mouse_state.last_pos.y = x->cursor.cpos.y;

    xevent_pool_init();
    return 0;
}	

static void x_close(x_t* x) {
    x_release_canvases(x, 0, NULL, -1);
    if(x->vnc_active)
        display_close(&x->vnc_display);
    for(uint32_t i=0; i<DISP_MAX; i++) {
        x_display_t* display = &x->displays[i];
        if(!display->active)
            continue;
        /* g and g_display both alias the off-screen back buffer here; display_close frees it. */
        display_close(&display->display);
        display->g = NULL;
        display->g_display = NULL;
        display->g_shm_id = -1;
    }
}

char* xserver_dev_cmd(vdevice_t* dev, int from_pid, int argc, char** argv, void* p);

/*spawn the configured xwm ("xwm" in x.json) once /dev/x is mounted and
  served. Runs in the clean main context right after ipc_serv_run, never
  inside a hijacked IPC handler (same rule as sudod's spawn loop).
  Fire-and-forget: the server composites decoration-less until the xwm
  registers itself via X_DCNTL_SET_XWM, so no ready-wait is needed here.*/
static int xserver_mounted(vdevice_t* dev, ewokos_addr_t node, void* p) {
    (void)dev;
    (void)node;
    x_t* x = (x_t*)p;
    if(x->config.xwm_fname[0] == 0)
        return 0;

    int pid = fork();
    if(pid < 0) {
        slog("xserverd: cannot fork xwm %s\n", x->config.xwm_fname);
        return 0;
    }
    if(pid == 0) {
        proc_detach();
        if(proc_exec(x->config.xwm_fname) != 0)
            slog("xserverd: exec %s failed\n", x->config.xwm_fname);
        exit(-1);
    }
    return 0;
}

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    const char* mnt_point = "/dev/x";
    const char* display_man = "/dev/displayman";

    x_t x;
    if(x_init(&x, display_man) != 0) {
        slog("xserverd: cannot initialize displays via %s\n", display_man);
        return -1;
    }

    cursor_init("default", &x.cursor);
    x_load_theme(&x, x.config.theme_name, &x.config.theme);
    /*the WM theme follows the WM's own name (basename of "xwm"), not the x
      "theme" key: load it here so a (re)starting xwm adopts the live state
      with GET_XWM_THEME instead of re-reading theme.json and wiping live
      tweaks (setup's wallpaper pick, sliders).*/
    const char* xwm_base = strrchr(x.config.xwm_fname, '/');
    xserver_load_xwm_theme(&x, xwm_base != NULL ? xwm_base+1 : x.config.xwm_fname);
    x_dirty(&x, -1);

    vdevice_t dev;
    memset(&dev, 0, sizeof(vdevice_t));
    strcpy(dev.desc, "xserver");
    dev.fcntl = xserver_fcntl;
    dev.close = xserver_win_close;
    dev.open = xserver_win_open;
    dev.dev_cntl = xserver_dev_cntl;
    dev.cmd = xserver_dev_cmd;
    dev.loop_step = xserver_step;
    dev.mounted = xserver_mounted;
    dev.extra_data = &x;
    x.dev = &dev;

    /*multi_task serves the IPC requests on kernel worker threads, so the
      handlers and the loop_step run concurrently: the server state lock
      must be ready before the first request lands*/
    pthread_mutex_init(&x_server_lock, NULL);
    int run_ret = device_run(&dev, mnt_point,
            FS_TYPE_CHAR | FS_TYPE_ANNOUNIMOUS, 0666, x.config.multi_task);
    pthread_mutex_destroy(&x_server_lock);
    x_close(&x);
    return run_ret;
}
