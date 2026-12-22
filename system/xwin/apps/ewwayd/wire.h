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
static const struct sockaddr_un endpoint = {.sun_family=AF_UNIX,.sun_path="/tmp/wayland-0"};
enum { COMPOSITOR=1, SHM, WM, OUTPUT, SEAT, GLOBALS };
static const char *const names[GLOBALS] = {NULL,"wl_compositor","wl_shm","xdg_wm_base","wl_output","wl_seat"};

typedef union {
    struct cmsghdr align;
    unsigned char bytes[CMSG_SPACE(sizeof(int))];
} control_t;

/* Native endian, length in bytes including header. Strings include the NUL. */
static inline word header(unsigned opcode, unsigned words) {
    return (words * 4u << 16) | opcode;
}

static inline unsigned padded_words(unsigned bytes) {
    return (bytes+3)/4;
}

/* Both registry.global and registry.bind begin with name, interface, version. */
static inline unsigned describe(word *args, unsigned name) {
    unsigned len = strlen(names[name])+1;
    args[0] = name;
    args[1] = len;
    memcpy(args+2, names[name], len);
    args[2+padded_words(len)] = 1;
    return 3+padded_words(len);
}

static inline int description_valid(const word *args, unsigned count) {
    if(count < 3 || !args[0] || args[0]>=GLOBALS) return 0;
    word expected[16] = {0};
    return describe(expected,args[0]) == count &&
        args[1] == expected[1] && args[count-1] == 1 &&
        !memcmp(args+2,expected+2,args[1]);
}
int negative_client(void);
int demo_client(int argc, char **argv);
#endif
