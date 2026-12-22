#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <displayd/displayd.h>
#include <graph/graph.h>
#include <graph/graph_png.h>
#include <bsp/bsp_fb.h>
#include <arch/virt/framebuffer.h>

static uint32_t flush(const disp_info_t* fbinfo, const graph_t* g) {
    if((uint32_t)g->w != fbinfo->width || (uint32_t)g->h != fbinfo->height)
        return 0;
    return virt_fb_publish(g->buffer, fbinfo->size);
}

static uint32_t flush_batch(const disp_info_t* info, const graph_t* g,
        const grect_t* rects, uint32_t count) {
    if((uint32_t)g->w != info->width || (uint32_t)g->h != info->height ||
            count > VIRT_FB_DAMAGE_MAX)
        return 0;
    virt_fb_rect_t damage[VIRT_FB_DAMAGE_MAX];
    for(uint32_t i = 0; i < count; i++)
        damage[i] = (virt_fb_rect_t){rects[i].x, rects[i].y, rects[i].w, rects[i].h};
    return virt_fb_publish_damage(g->buffer, info->size, damage, count);
}

static disp_info_t* get_info(void) {
    return bsp_get_fbinfo();
}

static int32_t init(uint32_t w, uint32_t h, uint32_t dep) {
    return bsp_fb_init(w, h, dep);
}

static const char* _conf_file = "";
static int _display_index = 0;
static int doargs(int argc, char* argv[]) {
    int c = 0;

    while(c != -1) {
        c = getopt(argc, argv, "c:i:");
        if(c == -1)
            break;

        switch(c) {
        case 'c':
            _conf_file = optarg;
            break;
        case 'i':
            _display_index = atoi(optarg);
            break;
        default:
            c = -1;
            break;
        }
    }
    return optind;
}

int main(int argc, char** argv) {
    displayd_t fbdisplayd;
    int opti = doargs(argc, argv);
    const char* mnt_point = (opti < argc && opti >= 0) ? argv[opti]: "/dev/disp0";

    memset(&fbdisplayd, 0, sizeof(fbdisplayd));
    fbdisplayd.splash = NULL;
    fbdisplayd.flush = flush;
    fbdisplayd.init = init;
    fbdisplayd.get_info = get_info;
    fbdisplayd_set_flush_batch(flush_batch);

    int res = fbdisplayd_run(&fbdisplayd, mnt_point, 640, 480, _conf_file, _display_index);
    return res;
}
