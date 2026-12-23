#ifndef EWWAYD_WIRE_H
#define EWWAYD_WIRE_H

#include <sys/un.h>
#include <sys/mman.h>
#include <stdint.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <ewoksys/klog.h>

typedef uint32_t word;
#ifdef EWWAYD_LEGACY
#include <sys/shm.h>
static const struct sockaddr_un endpoint = {.sun_family=AF_UNIX,.sun_path="/tmp/ewwayd-legacy"};
#else
static const struct sockaddr_un endpoint = {.sun_family=AF_UNIX,.sun_path="/tmp/wayland-0"};
#endif
enum { COMPOSITOR=1, SHM, WM, OUTPUT, SEAT, GLOBALS, EW_TEXT=GLOBALS, DATA_MANAGER, EXTRA_OUTPUT, GLOBAL_LIMIT=EXTRA_OUTPUT+7, EW_WINDOW=GLOBAL_LIMIT, EW_INPUT, GESTURE };
#ifdef EWWAYD_LEGACY
/* This endpoint deliberately advertises neither wl_shm nor wl_seat.
 * Only the bundled client understands the SysV pool and raw key messages. */
static const char *const names[EXTRA_OUTPUT] = {NULL,"wl_compositor","ew_gk_pool_v1","xdg_wm_base","wl_output","ew_gk_seat_v1","ew_text_v1",NULL};
#else
static const char *const names[EXTRA_OUTPUT] = {NULL,"wl_compositor","wl_shm","xdg_wm_base","wl_output","wl_seat","ew_text_v1","wl_data_device_manager"};

typedef union {
    struct cmsghdr align;
    unsigned char bytes[CMSG_SPACE(sizeof(int))];
} control_t;
#endif

/* Native endian, length in bytes including header. Strings include the NUL. */
static inline word header(unsigned opcode, unsigned words) {
    return (words * 4u << 16) | opcode;
}

static inline unsigned padded_words(unsigned bytes) {
    return (bytes+3)/4;
}

/* Both registry.global and registry.bind begin with name, interface, version. */
static inline unsigned describe(word *args, unsigned name) {
    unsigned kind=name>=EXTRA_OUTPUT ? OUTPUT:name;
    const char *iface=name==EW_WINDOW ? "ew_window_v1":name==EW_INPUT ? "ew_input_v1":
                      name==GESTURE ? "ew_gesture_v1":names[kind];
    unsigned len = strlen(iface)+1;
    args[0] = name;
    args[1] = len;
    memcpy(args+2, iface, len);
    args[2+padded_words(len)] = 1;
    return 3+padded_words(len);
}

/* Clients in this tree continue binding v1. The native server can also
 * negotiate later versions with toolkits using the upstream scanner. */
static inline unsigned max_version(unsigned kind) {
    if(kind==COMPOSITOR) return 4;
    if(kind==DATA_MANAGER) return 3;
    if(kind==SEAT) return 4;
    if(kind==OUTPUT || (kind>=EXTRA_OUTPUT && kind<GLOBAL_LIMIT)) return 2;
    return 1;
}

static inline int description_valid(const word *args, unsigned count) {
    if(count < 3 || !args[0] || args[0]>GESTURE) return 0;
    if(args[0]<EXTRA_OUTPUT && !names[args[0]]) return 0;
    word expected[16] = {0};
    return describe(expected,args[0]) == count &&
        args[1] == expected[1] && args[count-1] && args[count-1]<=max_version(args[0]) &&
        !memcmp(args+2,expected+2,args[1]);
}
int negative_client(void);
int demo_client(int argc, char **argv);
#endif
