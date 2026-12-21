#include "xgpu.h"
#include "xserver.h"
#include "xevtpool.h"
#include "xinput.h"
#include <graph/graph_g2d.h>
#include <ewoksys/mstr.h>
#include <ewoksys/kernel_tic.h>

/*describe one compositor canvas: the flags decide whether its blits ride
  /dev/g2d or run a cpu pixel pass inside this process*/
static void add_g(str_t* str, const char* tag, const graph_t* g) {
    char item[96];
    if(g == NULL)
        snprintf(item, sizeof(item), "%s=- ", tag);
    else if(g->shm_id <= 0)
        snprintf(item, sizeof(item), "%s=%dx%d/heap ", tag, g->w, g->h);
    else
        snprintf(item, sizeof(item), "%s=%dx%d/shm ", tag, g->w, g->h);
    str_add(str, item);
}

char* xserver_dev_cmd(vdevice_t* dev, int from_pid, int argc, char** argv, void* p) {
    x_t* x = (x_t*)p;

    if(strcmp(argv[0], "help") == 0) {
        return str_detach(str_new(
            "commands:\n"
            "  stat    show server statistics (uptime, windows, event pools)\n"
            "  list    list all windows\n"
            "  fps [kind|phases]  successful content submits and timing by animation\n"
            "  gpu [small|normal]  show routing or set 690 SHM blit threshold\n"
            "  bufs    show every compositor canvas, whether it rides /dev/g2d,\n"
            "          and the per-window publish/paint handshake state\n"
            "  sleep   blank the panel and pause compositing/input (power key)\n"
            "  wake    restore the display from sleep\n"
            "  help    show this help\n"));
    }

    if(strcmp(argv[0], "fps")==0 && argc==2 && !strcmp(argv[1],"phases")) {
        x_server_lock_enter();
        char* report=x_phase_report();
        x_server_lock_leave();
        return report;
    }
    if(strcmp(argv[0], "fps") == 0)
        return x_fps_report(argc>1 ? argv[1] : NULL);

    if(strcmp(argv[0], "gpu") == 0) {
        if(argc > 2 || (argc == 2 && strcmp(argv[1], "small") && strcmp(argv[1], "normal")))
            return str_detach(str_new("usage: gpu [small|normal]\n"));
        x_server_lock_enter();
        if(argc == 2) x_gpu_small(strcmp(argv[1], "small") == 0);
        char* stats = x_route_stats();
        x_server_lock_leave();
        return stats;
    }

    /*Display sleep, driven by powerd's power-key short press. The blank
      itself is deferred to xserver_step (sleep_blank): the fb flush is a
      blocking outbound IPC and deliberately runs outside the server lock,
      exactly like the normal frame flush. Both commands are idempotent.*/
    if(strcmp(argv[0], "sleep") == 0) {
        x_server_lock_enter();
        if(!x->sleeping) {
            x->sleeping = true;
            x->sleep_blank = true;
        }
        x_server_lock_leave();
        return str_detach(str_new("sleeping\n"));
    }

    if(strcmp(argv[0], "wake") == 0) {
        x_server_lock_enter();
        if(x->sleeping) {
            x->sleeping = false;
            x->sleep_blank = false;
            /*the scan-out holds the black sleep frame: everything must be
              composited again, and windows that changed while asleep have
              no valid backdrop/shadow state either*/
            x_dirty(x, -1);
        }
        x_server_lock_leave();
        return str_detach(str_new("awake\n"));
    }

    /*graph_blt falls back to a full cpu pass in THIS process whenever a
      canvas cannot ride the engine, with no error and no log anywhere -
      one ineligible segment quietly turns the compositor into a software
      blitter. This makes that visible: the per-canvas flags say which
      segments are shm-backed, and the reject counters say how many pixels
      the cpu had to move because of it.*/
    if(strcmp(argv[0], "bufs") == 0) {
        uint32_t rj_num = 0, rj_small = 0;
        uint64_t rj_px = 0;
        graph_g2d_reject_stats(&rj_num, &rj_small, &rj_px);

        str_t* str = str_new("");
        char item[160];
        snprintf(item, sizeof(item),
                "g2d rejects: %u (small %u), cpu-moved: %uK px\n",
                rj_num, rj_small, (uint32_t)(rj_px / 1024));
        str_add(str, item);
        {
            uint32_t b_gpu = 0, b_notsup = 0, b_canvas = 0, b_rect = 0;
            uint32_t b_tmp = 0, b_drv = 0;
            graph_g2d_blur_stats(&b_gpu, &b_notsup, &b_canvas, &b_rect,
                    &b_tmp, &b_drv);
            snprintf(item, sizeof(item),
                    "g2d blur: gpu %u, cpu fallback: notsup %u canvas %u "
                    "rect %u tmp %u drv %u\n",
                    b_gpu, b_notsup, b_canvas, b_rect, b_tmp, b_drv);
            str_add(str, item);
        }

        x_server_lock_enter();
        for(uint32_t i = 0; i < DISP_MAX; i++) {
            x_display_t* display = &x->displays[i];
            if(!display->active)
                continue;
            snprintf(item, sizeof(item), "disp%u ", i);
            str_add(str, item);
            add_g(str, "scanout", display->g);
            str_add(str, "\n");
        }

        xwin_t* win = x->win_head;
        while(win != NULL) {
            if(win->xinfo != NULL) {
                snprintf(item, sizeof(item), "win %s[%dx%d] ",
                        win->xinfo->name,
                        win->xinfo->winr.w, win->xinfo->winr.h);
            }
            else {
                snprintf(item, sizeof(item), "win <pending> ");
            }
            str_add(str, item);
            add_g(str, "ws", win->ws_g);
            add_g(str, "ws2", win->ws_g2);
            add_g(str, "frame", win->frame_g);
            /*there is no snapshot canvas any more: src names the buffer the
              compositor actually reads, and pub/paint are the two handshake
              bits win_src_stable() decides on (pub=1 the server owns it, so it
              is readable; paint=1 with pub=0 the client may be mid-frame, so an
              incremental repaint skips the window and a rebuild waits)*/
            if(win->xinfo != NULL) {
                snprintf(item, sizeof(item), "src=%s pub=%u paint=%u ",
                        win_comp_src(win) == win->ws_g2 ? "ws2" : "ws",
                        (unsigned)win->xinfo->update_requested,
                        (unsigned)win->xinfo->painting);
                str_add(str, item);
            }
            str_add(str, "\n");
            win = win->next;
        }
        x_server_lock_leave();
        return str_detach(str);
    }

    if(strcmp(argv[0], "stat") == 0) {
        x_server_lock_enter();
        uint32_t win_num = 0;
        xwin_t* win = x->win_head;
        while(win != NULL) {
            win_num++;
            win = win->next;
        }
        uint32_t pool_num = 0;
        uint32_t evt_num = 0;
        xevent_pool_stats(&pool_num, &evt_num);

        /*MT gesture state + pipeline counters: after a lift that failed to
          erase its circle, mask!=0 means the RELEASE never arrived here,
          dropped>0 means it arrived but found no owner, delivered with
          mask==0 means the client got it and must clear its own state.*/
        uint32_t mt_mask = x->current.mt_active_mask;
        int mt_session = x->current.mt_session ? 1 : 0;
        int mt_synth = x->current.mt_synth_down ? 1 : 0;
        char mt_grab_name[48], mouse_grab_name[48];
        snprintf(mt_grab_name, sizeof(mt_grab_name), "%s",
                (x->current.mt_grab != NULL && x->current.mt_grab->xinfo != NULL) ?
                x->current.mt_grab->xinfo->name : "-");
        snprintf(mouse_grab_name, sizeof(mouse_grab_name), "%s",
                (x->current.mouse_grab != NULL && x->current.mouse_grab->xinfo != NULL) ?
                x->current.mouse_grab->xinfo->name : "-");
        x_server_lock_leave();

        uint32_t mt_frames = 0, mt_rel = 0, mt_deliv = 0, mt_drop = 0;
        int mt_last_n = 0;
        char mt_edges[64];
        x_mt_diag_stats(&mt_frames, &mt_rel, &mt_deliv, &mt_drop,
                &mt_last_n, mt_edges, sizeof(mt_edges));

        str_t* str = str_new("");
        char item[192];
        snprintf(item, sizeof(item), "uptime: %d sec\n", (int)(kernel_tic_ms(0)/1000));
        str_add(str, item);
        snprintf(item, sizeof(item), "wins: %d\n", win_num);
        str_add(str, item);
        snprintf(item, sizeof(item), "evt pools: %d, queued events: %d, move-evicted: %u\n",
                pool_num, evt_num, xevent_pool_evicted());
        str_add(str, item);
        snprintf(item, sizeof(item),
                "mt: mask=%x session=%d synth=%d mt_grab=%s mouse_grab=%s\n",
                mt_mask, mt_session, mt_synth, mt_grab_name, mouse_grab_name);
        str_add(str, item);
        snprintf(item, sizeof(item),
                "mt frames: %u (rel-only %u), delivered %u, dropped %u\n",
                mt_frames, mt_rel, mt_deliv, mt_drop);
        str_add(str, item);
        snprintf(item, sizeof(item), "mt last: n=%d [%s]\n", mt_last_n, mt_edges);
        str_add(str, item);
        return str_detach(str);
    }

    if(strcmp(argv[0], "list") == 0) {
        str_t* str = str_new("index  pid  name  title\n");
        x_server_lock_enter();
        xwin_t *win = x->win_head;
        uint32_t i = 0;
        while (win != NULL) {
            char item[128];
            if(win->xinfo != NULL) {
                snprintf(item, 128, "%4d  %4d  %s %s (x:%d, y:%d, w:%d, h:%d) vis:%d rdy:%d\n", i, win->from_pid,
                   win->xinfo->name,
                   win->xinfo->title,
                   win->xinfo->wsr.x, win->xinfo->wsr.y,
                   win->xinfo->wsr.w, win->xinfo->wsr.h,
                   win->xinfo->visible ? 1 : 0, win->ready ? 1 : 0);
            }
            else {
                snprintf(item, 128, "%4d  %4d  <pending> <pending> (x:%d, y:%d, w:%d, h:%d)\n",
                        i, win->from_pid, 0, 0, 0, 0);
            }
            str_add(str, item);
            win = win->next;
            i++;
        }
        x_server_lock_leave();
        char* ret = str_detach(str);
        return ret;
    }
    return NULL;
}
