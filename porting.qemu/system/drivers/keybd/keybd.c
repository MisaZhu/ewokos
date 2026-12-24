#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <ewoksys/vfs.h>
#include <ewoksys/ipc.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/interrupt.h>
#include <ewoksys/klog.h>
#include <ewoksys/mmio.h>
#include <arch/virt/virtio.h>
#include "keymap.h"

#define EV_KEY 0x01 // Key event
#define EV_REL 0x02 // Relative coordinate event, such as mouse movement
#define EV_ABS 0x03 // Absolute coordinate event, such as touchscreen input
#define EV_SYN 0x00 // Synchronization event

#define MAX_KEY (6)

typedef struct
{
    uint8_t key_count;
    uint8_t key_code[6];
} key_data_t;

static key_data_t key_data;

// Preserve each transition, including an empty snapshot after key-up.
// A full FIFO leaves new events in the virtqueue until the reader catches up.
#define SNAPSHOTS 256
static key_data_t pending[SNAPSHOTS];
static unsigned first, count;


void key_press(uint8_t key_code)
{
    for (int i = 0; i < key_data.key_count; i++)
    {
        if (key_data.key_code[i] == key_code)
        {
            return;
        }
    }
    if (key_data.key_count < MAX_KEY)
    {
        key_data.key_code[key_data.key_count++] = key_code;
    }
}

void key_release(uint8_t key_code)
{
    for (int i = 0; i < key_data.key_count; i++)
    {
        if (key_data.key_code[i] == key_code)
        {
            for (int j = i; j < key_data.key_count - 1; j++)
            {
                key_data.key_code[j] = key_data.key_code[j + 1];
            }
            key_data.key_count--;
            return;
        }
    }
}

static int paired_pid = -1, paired_fd = -1;
static int end_pairs(vdevice_t* dev, int fd, int pid, ewokos_addr_t node,
                     fsinfo_t* info, void* data) {
    (void)dev; (void)node; (void)info; (void)data;
    if(paired_fd == fd && paired_pid == pid) paired_pid = paired_fd = -1;
    return 0;
}

static int enable_pairs(vdevice_t* dev, int fd, int pid, fsinfo_t* info, int cmd,
                        proto_t* in, proto_t* out, void* data) {
    (void)dev; (void)info; (void)in; (void)out; (void)data;
    if(cmd != KEYB_FCNTL_EVDEV) return -1;
    if(paired_pid >= 0 && (paired_pid != pid || paired_fd != fd)) return -1;
    paired_pid = pid;
    paired_fd = fd;
    return 0;
}

static int keybd_read(vdevice_t* dev, int fd, int from_pid, fsinfo_t *info,
                      void *buf, int size, off_t offset, void *p)
{
    (void)dev;
    (void)fd;
    (void)from_pid;
    (void)offset;
    (void)p;
    (void)info;

    if (size <= 0)
        return 0;
    if (!count && !key_data.key_count)
        return VFS_ERR_RETRY;
    const key_data_t *state = &key_data;
    if (count) {
        state = &pending[first];
        first = (first + 1) % SNAPSHOTS;
        count--;
    }
    int step = fd == paired_fd && from_pid == paired_pid ? 2 : 1;
    size /= step;
    int n = state->key_count < size ? state->key_count : size;
    for (int i = 0; i < n; i++) {
        uint8_t key = state->key_code[i];
        if(step == 2) ((uint8_t*)buf)[2*i+1] = key;
        ((uint8_t*)buf)[step*i] = key < sizeof(keymap) && keymap[key] ? keymap[key] : key;
    }
    return n*step;
}

static uint32_t keybd_check_poll_events(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info, void* p)
{
    (void)dev;
    (void)fd;
    (void)from_pid;
    (void)info;
    (void)p;

    return count || key_data.key_count ? VFS_EVT_RD : 0;
}

struct virtio_input_event
{
    uint16_t type;
    uint16_t code;
    uint32_t value;
} __attribute__((packed));

static vdevice_t* _dev = NULL;
static volatile uint32_t _keybd_pending_wakeup = 0;
void keybd_interrupt_handle(virtio_dev_t virt_dev, struct virtio_input_event *event)
{
    (void)virt_dev;
    if(_dev == NULL)
        return;

    if (event->type == EV_KEY && event->code && event->code <= UINT8_MAX)
    {
        uint8_t before = key_data.key_count;
        if (event->value)
        {
            key_press(event->code);
        }
        else
        {
            key_release(event->code);
        }
        if (before != key_data.key_count) {
            pending[(first + count) % SNAPSHOTS] = key_data;
            count++;
            _keybd_pending_wakeup = 1;
        }
    }
    else if (event->type == EV_SYN)
    {
        _keybd_pending_wakeup = 1;
    }
}

static int keybd_loop_step(vdevice_t* dev, void* p)
{
    virtio_dev_t vio = (virtio_dev_t)p;
    if (vio != NULL) {
        // The hardware IRQ only acknowledges. Changes are published by
        // drain here, serialized against vdevice read IPC.
        ipc_disable();
        if (SNAPSHOTS - count >= 32)  // full virtio queue (VIRTIO_QUEUE_SIZE)
            virtio_input_drain(vio, SNAPSHOTS - count);
        ipc_enable();
    }
    if (_keybd_pending_wakeup != 0) {
        _keybd_pending_wakeup = 0;
        vfs_wakeup(dev->mnt_info.node, VFS_EVT_RD);
    }
    usleep(1000);
    return 0;
}

int main(int argc, char **argv)
{
    const char *mnt_point = argc > 1 ? argv[1] : "/dev/keyboard0";

    vdevice_t dev;
    _dev = &dev;

    memset(&dev, 0, sizeof(vdevice_t));
    strcpy(dev.desc, "keyboard");
    dev.close = end_pairs;
    dev.fcntl = enable_pairs;
    dev.read = keybd_read;
    dev.check_poll_events = keybd_check_poll_events;
    dev.loop_step = keybd_loop_step;

    /* virtio_input_get() maps the virtio-mmio region itself (narrowed);
       no whole-window mmio_map() needed here */
    virtio_dev_t vio = virtio_input_get("QEMU Virtio Keyboard");
    if (!vio || virtio_init(vio, 0) != 0)
    {
        slog("Virtio-input init failed\n");
        return -1;
    }
    virtio_interrupt_enable(vio, keybd_interrupt_handle);

    dev.extra_data = (void *)vio;
    device_run(&dev, mnt_point, FS_TYPE_CHAR, 0444, false);
    return 0;
}
