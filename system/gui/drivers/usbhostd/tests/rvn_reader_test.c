/* Reuse the MI_02 fixture, including the mock subscriber's last snapshot. */
#include "fixture.h"
#include <sys/types.h>
#include <errno.h>
#include <stdlib.h>
#include <ewoksys/keydef.h>

typedef struct { int node; } fsinfo_t;
typedef struct { fsinfo_t mnt_info; } vdevice_t;
enum { VFS_ERR_RETRY = -2, VFS_EVT_RD = 1 };
static uint8_t queue[32];
static int queued, wakes;
static int read(int fd, void *out, size_t size) {
    (void)fd;
    assert(queued && (size_t)queued <= size);
    memcpy(out, queue, queued);
    int n = queued;
    queued = 0;
    return n;
}
static void vfs_wakeup(int node, int events) {
    assert(node == 42 && events == VFS_EVT_RD);
    wakes++;
}
#define hid_connect() true
#define hid_wait_report() ((void)0)
#define ipc_disable() ((void)0)
#define ipc_enable() ((void)0)
#define usleep(n) ((void)(n))
#define close(fd) ((void)(fd))
#define dev_cmd(path,cmd) ((void)(path), (char *)NULL)
#define bt_try_attach_hid() ((void)0)
#include "reader.h"

static void push(void) {
    assert(queued + sizeof last <= sizeof queue);
    memcpy(queue + queued, last, sizeof last);
    queued += sizeof last;
}

static void drain(void) {
    vdevice_t dev = {.mnt_info.node = 42};
    wakes = 0;
    assert(loop(&dev, NULL) == 0 && wakes && !queued);
}

static void expect(int length, int ch) {
    char out[8];
    assert(!!keyb_check_poll_events(NULL,0,0,NULL,NULL) == (length >= 0));
    assert(keyb_read(NULL,0,0,NULL,out,sizeof out,0,NULL) == length);
    if (length == 1) assert(out[0] == ch);
}

int main(void) {
    const uint8_t desc[] = {KEYS, MEDIA, MOUSE, PAD};
    const hid_candidate_t c = {.iface_num=2,.ep_addr=0x81,.max_packet=64,
                               .report_desc_len=sizeof desc};
    _devs[0] = (usb_dev_t){.vid=0x12d1,.pid=0x10b8,.hdev=8};
    const uint8_t shifted[] = {2,0,4,0,0,0,0,0};
    const uint8_t pad[] = {3,0,1,2,3,4,5,6,7,8};
    const uint8_t off[8] = {0};
    for (int cycle = 0; cycle < 2; cycle++) {
        bool edge = false;
        assert(!rvn_register(0,&c,desc));
        assert(keyboard_input(_inputs,shifted,sizeof shifted,&edge) == 1 && edge);
        push();
        drain();
        expect(1,'A');
        edge = false;
        assert(!keyboard_input(_inputs,pad,sizeof pad,&edge) && !edge);
        assert(!keyboard_dispatch(1,off));
        expect(1,'A');
        int before = events;
        keyboard_detach(0);
        assert(events == before + 1);
        push();
        drain();
        expect(0,0);
        expect(VFS_ERR_RETRY,0);
    }
    /* Press and release already queued together before the reader runs. */
    assert(!rvn_register(0,&c,desc));
    const uint8_t left[] = {0,0,0x50,0,0,0,0,0};
    bool edge = false;
    assert(keyboard_input(_inputs,left,8,&edge) == 1);
    push();
    assert(keyboard_input(_inputs,off,8,&edge) == 1);
    push();
    drain();
    expect(1,KEY_LEFT);
    expect(0,0);
    expect(VFS_ERR_RETRY,0);
    puts("RVN-KB12 to hid_keybd: Shift, shared pad, detach, reattach and batched tap passed");
}
