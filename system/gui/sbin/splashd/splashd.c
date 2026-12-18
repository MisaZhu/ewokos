#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <fcntl.h>
#include <string.h>
#include <ewoksys/md5.h>
#include <ewoksys/mstr.h>
#include <ewoksys/ipc.h>
#include <ewoksys/ipc_serv.h>
#include <ewoksys/proc.h>
#include <ewoksys/keydef.h>
#include <ewoksys/session.h>
#include <ewoksys/klog.h>
#include <graph/graph.h>
#include <graph/graph_ex.h>
#include <graph/graph_image.h>
#include <displayman/displayman.h>
#include <display/display.h>
#include <font/font.h>

typedef struct {
    display_t* display;
    graph_t* scr_g;
    font_t* font;
    graph_t* img;
    uint32_t persantage;

    uint32_t w;
    uint32_t h;
    uint32_t item_h;
    uint32_t font_size;

    uint8_t bg_drawn;
    grect_t prev_prog;
    uint8_t has_prog;
    grect_t prev_msg;
    uint8_t has_msg;
} splashd_info_t;

static splashd_info_t _splash_info;

static uint32_t  _font_size = DEFAULT_SYSTEM_FONT_SIZE;
static uint32_t  _w = 240;
static uint32_t  _h = 240;
static bool      _dark_mode = false;

static void paint_bg(void) {
    graph_t* g = _splash_info.scr_g;
    if(_dark_mode) {
        //graph_clear(g, 0xFF000000);
        graph_gradation(g, 0, 0, g->w, g->h, 0xff444488, 0xff000000, true);
    }
    else {
        graph_gradation(g, 0, 0, g->w, g->h, 0xffffffff, 0xffaaaaff , true);
    }

    /*
    int32_t off_x = (g->w- _w)/2;
    int32_t off_y = (g->h- _h)/2;
    graph_box_3d(g, off_x, off_y, _w, _h, 0xFFaaaaaa, 0xFF444444);
    */
}

static uint32_t splash_grad_color(uint32_t c1, uint32_t c2,
        int32_t i, int32_t total) {
    int32_t a1 = (c1 >> 24) & 0xff, a2 = (c2 >> 24) & 0xff;
    int32_t r1 = (c1 >> 16) & 0xff, r2 = (c2 >> 16) & 0xff;
    int32_t g1 = (c1 >> 8) & 0xff, g2 = (c2 >> 8) & 0xff;
    int32_t b1 = c1 & 0xff, b2 = c2 & 0xff;
    int32_t a = a1 + (((a2 - a1) * i) / total);
    int32_t r = r1 + (((r2 - r1) * i) / total);
    int32_t g = g1 + (((g2 - g1) * i) / total);
    int32_t b = b1 + (((b2 - b1) * i) / total);
    return (uint32_t)((a << 24) | (r << 16) | (g << 8) | b);
}

/* restore the static vertical background gradient inside one small rect:
 * splash updates overwrite only the progress bar and message line instead
 * of repainting the whole 4K background every call. */
static void paint_bg_rect(graph_t* g, grect_t r) {
    if(g == NULL || g->buffer == NULL || r.w <= 0 || r.h <= 0)
        return;
    grect_t ir = r;
    if(!graph_insect(g, &ir))
        return;
    uint32_t c1 = _dark_mode ? 0xff444488 : 0xffffffff;
    uint32_t c2 = _dark_mode ? 0xff000000 : 0xffaaaaff;
    for(int32_t yy = ir.y; yy < ir.y + ir.h; yy++) {
        uint32_t c = splash_grad_color(c1, c2, yy + 1, g->h);
        uint32_t* row = g->buffer + (int64_t)yy * g->w + ir.x;
        for(int32_t xx = 0; xx < ir.w; xx++)
            row[xx] = c;
    }
}

static void paint_img(const char* img_fname) {
    graph_t* g = _splash_info.scr_g;
    graph_t* img = NULL;
    if(img_fname != NULL && img_fname[0] != 0)
        img = graph_image_new(img_fname);

    if(img != NULL) {
        if(_splash_info.img != NULL)
            graph_free(_splash_info.img);
        _splash_info.img = img;
    }

    img = _splash_info.img;
    if(img != NULL) {
        graph_blt_alpha(img, 0, 0, img->w, img->h,
                g, (g->w-img->w)/2, (g->h-img->h)/2, img->w, img->h, 0xff);
    }
}

static void paint_progress(uint32_t persantage, int32_t off_y) {
    graph_t* g = _splash_info.scr_g;
    uint32_t color = 0xFFAAAAFF;
    int32_t off_x = (g->w-_splash_info.w)/2;

    uint32_t persantage_w = _splash_info.w * persantage / 100;

    graph_fill_round_3d(g, off_x-2, off_y, _splash_info.w+4, _splash_info.item_h, 
        10, 1, graph_get_dark_color(color), true);
    graph_fill_round_3d(g, off_x, off_y+2, persantage_w, _splash_info.item_h-4, 
        10, 1, color, false);
}

static void paint_msg(const char* msg, int32_t off_y) {
    graph_t* g = _splash_info.scr_g;
    uint32_t color = 0xFF000000;
    if(_dark_mode)
        color = 0xFFFFFFFF;
    
    if(msg != NULL && msg[0] != 0) {
        int32_t off_x = (g->w-_splash_info.w)/2;
        graph_draw_text_font(g, off_x, off_y,
                msg, _splash_info.font, _splash_info.font_size, color);
    }
}

static int paint(uint32_t persantage, const char* msg, const char* img_fname) {
    graph_t* g = _splash_info.scr_g;
    if(g == NULL)
        return -1;
    if(!_splash_info.bg_drawn) {
        paint_bg();
        _splash_info.bg_drawn = 1;
    }
    else {
        if(_splash_info.has_prog)
            paint_bg_rect(g, _splash_info.prev_prog);
        if(_splash_info.has_msg)
            paint_bg_rect(g, _splash_info.prev_msg);
    }
    paint_img(img_fname);
    int32_t off_y = (g->h-_splash_info.h)/2 + 
        _splash_info.h - (_splash_info.item_h*2);
    int32_t off_x = (g->w-_splash_info.w)/2;

    paint_progress(persantage, off_y);
    _splash_info.prev_prog.x = off_x - 2;
    _splash_info.prev_prog.y = off_y;
    _splash_info.prev_prog.w = (int32_t)_splash_info.w + 4;
    _splash_info.prev_prog.h = (int32_t)_splash_info.item_h;
    _splash_info.has_prog = 1;
    off_y += _splash_info.item_h;
    paint_msg(msg, off_y);
    _splash_info.prev_msg.x = off_x;
    _splash_info.prev_msg.y = off_y;
    _splash_info.prev_msg.w = (int32_t)_splash_info.w;
    _splash_info.prev_msg.h = (int32_t)_splash_info.font_size + 4;
    _splash_info.has_msg = 1;

    return display_flush(_splash_info.display, true);
}

static void handle_ipc(int pid, int cmd, proto_t* in, proto_t* out, void* p) {
    (void)p;
    pid = proc_getpid(pid);

    switch(cmd) {
    case 0: 
        {
            uint32_t persantage = proto_read_int(in);
            if(persantage == 0)
                persantage = _splash_info.persantage + 1;
            if(persantage > 100)
                persantage = 100;
            _splash_info.persantage = persantage;

            const char* msg = proto_read_str(in);
            const char* img_fname = proto_read_str(in);
            PF->addi(out, paint(persantage, msg, img_fname));
        }
        return;
    }
}

static int32_t _disp_index = 0;
static int doargs(int argc, char* argv[]) {
    int c = 0;
    while (c != -1) {
        c = getopt (argc, argv, "w:h:f:i:d");
        if(c == -1)
            break;

        switch (c) {
        case 'f':
            _font_size = atoi(optarg);
            break;
        case 'w':
            _w = atoi(optarg);
            break;
        case 'h':
            _h = atoi(optarg);
            break;
        case 'd':
            _dark_mode = true;
            break;
        case 'i':
            _disp_index = atoi(optarg);
            break;
        default:
            c = -1;
            break;
        }
    }
    return optind;
}

int main(int argc, char** argv) {
    _font_size = DEFAULT_SYSTEM_FONT_SIZE;
    _w = 240;
    _h = 240;
    _dark_mode = false;

    doargs(argc, argv);

    display_t display;

    if(displayman_open("/dev/displayman", _disp_index, &display) != 0)
        return -1;

    _splash_info.persantage = 0;
    _splash_info.w = _w - 8;
    _splash_info.h = _h - 8;
    _splash_info.font_size = _font_size;
    _splash_info.item_h = _splash_info.font_size+4;
    _splash_info.scr_g = display_fetch_graph(&display);
    if(_splash_info.scr_g == NULL)
        return -1;
    _splash_info.img = NULL;
    _splash_info.bg_drawn = 0;
    _splash_info.has_prog = 0;
    _splash_info.has_msg = 0;
    _splash_info.font = font_new(DEFAULT_SYSTEM_FONT, true);
    if(_splash_info.font == NULL)
        return -1;
    _splash_info.display = &display;

    if(ipc_serv_reg("sys.splashd") != 0) {
        slog("reg sys.splashd ipc_serv error!\n");
        return -1;
    }

    if(ipc_serv_run(handle_ipc, NULL, NULL, IPC_NON_BLOCK) != 0)
        return -1;
    while(_splash_info.persantage < 100) {
        usleep(300000);
    }
    return 0;
}
