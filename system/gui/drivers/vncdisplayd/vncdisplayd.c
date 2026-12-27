/* vncdisplayd — headless display driver for devices without a panel.
 *
 * Owns /dev/disp0 exactly like a real fbdisplayd: it runs on libdisplayd,
 * registers with displayman and honours /etc/display.json (width, height,
 * rotate, zoom, logo). Clients (xserverd, consoled, ...) get the usual
 * pixel shm + ctrl block and the standard flush/fcntl contract.
 *
 * There is no scan-out hardware: the display shm IS the virtual panel,
 * so flush does nothing. vncd adopts this display's geometry for its RFB
 * server, and xserverd mirrors every presented frame into /dev/vnc, which
 * is how the desktop becomes visible remotely.
 */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <displayd/displayd.h>
#include <graph/graph.h>

static disp_info_t _fbinfo;

static int32_t init(uint32_t w, uint32_t h, uint32_t dep) {
    (void)dep;
    /* read_config() zeroes width/height when display.json omits them,
     * so the compiled-in default lives here */
    if(w == 0 || h == 0) {
        w = 1024;
        h = 768;
    }

    memset(&_fbinfo, 0, sizeof(_fbinfo));
    _fbinfo.width = w;
    _fbinfo.height = h;
    _fbinfo.vwidth = w;
    _fbinfo.vheight = h;
    _fbinfo.pitch = w * 4;
    /* the virtual panel is the ARGB32 display shm; a "depth" key in
     * display.json describes a physical panel format that does not exist
     * here, so it is intentionally ignored */
    _fbinfo.depth = 32;
    _fbinfo.size = w * h * 4;
    _fbinfo.size_max = _fbinfo.size;
    /* pointer/phy_base stay 0: no physical scan-out exists. every
     * g2d-to-phy and NC-copy path in libdisplayd gates on these and
     * falls through to the no-op flush below. */
    return 0;
}

static disp_info_t* get_info(void) {
    return &_fbinfo;
}

static uint32_t flush(const disp_info_t* fbinfo, const graph_t* g) {
    (void)fbinfo;
    /* the pixels are already in the display shm - that is the whole
     * virtual panel. nothing to scan out. */
    return (uint32_t)g->w * (uint32_t)g->h * 4;
}

static uint32_t flush_rotate(const disp_info_t* fbinfo, const graph_t* g, int rotate) {
    (void)fbinfo;
    (void)rotate;
    /* no physical panel orientation exists, so the rotate copy is skipped
     * entirely: the shm keeps the client orientation, which is exactly
     * what vncd mirrors (its geometry comes from GET_INFO, also in client
     * orientation). a "rotate" key in display.json still swaps the mode
     * reported to clients, same as on a real panel. */
    return (uint32_t)g->w * (uint32_t)g->h * 4;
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
    displayd_t vncdisplayd;
    int opti = doargs(argc, argv);
    const char* mnt_point = (opti < argc && opti >= 0) ? argv[opti] : "/dev/disp0";

    memset(&vncdisplayd, 0, sizeof(vncdisplayd));
    vncdisplayd.init = init;
    vncdisplayd.get_info = get_info;
    vncdisplayd.flush = flush;
    vncdisplayd.flush_rotate = flush_rotate;
    /* no flush_rect hook: without it (and without a physical fb base for
     * the g2d rect path) libdisplayd takes the full-frame flush for every
     * update, which is already a zero-copy no-op here. */

    return fbdisplayd_run(&vncdisplayd, mnt_point, 1024, 768, _conf_file, _display_index);
}