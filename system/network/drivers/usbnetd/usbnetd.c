/*
 * usbnetd: /dev/eth0 bridge to the CDC-ECM function claimed by usbhostd.
 *
 * Hardware-independent: the board's usbhostd BSP hooks own the controller
 * and serve frames over dev_cntl (USBNET_CMD_*); this driver re-publishes
 * them with the same contract as porting.qemu's virtio net driver, so
 * netd's ether_tap needs no changes:
 *   read()        -> one raw Ethernet frame
 *   write()       -> [u16 len][frame] batch (netd TX coalescing)
 *   dev_cntl(0)   -> 6-byte MAC
 *   dev_cntl(1)   -> pending rx frame count
 *   poll          -> VFS_EVT_RD / VFS_EVT_WR
 *
 * On the raspi machines there is no emulated onboard NIC (the real Pi's
 * Ethernet is the LAN9514, itself a USB device), so under QEMU networking
 * rides the usb-net device on the dwc2 root port.
 */
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <unistd.h>

#include <ewoksys/proto.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/vfs.h>
#include <ewoksys/klog.h>
#include <ewoksys/usbnet.h>

static const char* _hid_dev = "/dev/hid0";
static bool _rx_ready = false;
static bool _wr_ready = true;
static uint32_t _idle_sleep_us = 400;

/* same sub-tick busy cadence as porting.qemu net.c: usleep() rounds up to
   the kernel tick, so anything >= one tick halves the poll rate */
#define USBNETD_BUSY_SLEEP_US 400U
#define USBNETD_IDLE_SLEEP_STEP_US 1000U
#define USBNETD_IDLE_SLEEP_MAX_US 50000U

/* query link state; returns 0 and fills pending/tx_ready when the ECM
   function is claimed, -1 while usbhostd has not probed it (yet) */
static int usbnet_poll(int* pending_rx, int* tx_ready)
{
    proto_t out;
    int ret;

    PF->init(&out);
    ret = dev_cntl(_hid_dev, USBNET_CMD_POLL, NULL, &out);
    if (ret == 0 && out.size >= 8)
    {
        *pending_rx = proto_read_int(&out);
        *tx_ready = proto_read_int(&out);
    }
    else
    {
        ret = -1;
    }
    PF->clear(&out);
    return ret;
}

static int usbnet_read(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
                       void* buf, int size, off_t offset, void* p)
{
    (void)dev;
    (void)fd;
    (void)from_pid;
    (void)info;
    (void)offset;
    (void)p;

    proto_t out;
    int32_t sz = 0;
    void* frame;
    int ret = VFS_ERR_RETRY;

    PF->init(&out);
    if (dev_cntl(_hid_dev, USBNET_CMD_RX, NULL, &out) == 0)
    {
        frame = proto_read(&out, &sz);
        if (frame != NULL && sz > 0)
        {
            if (sz > size)
            {
                sz = size;
            }
            memcpy(buf, frame, sz);
            ret = sz;
        }
    }
    PF->clear(&out);
    return ret;
}

static int usbnet_write(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
                        const void* buf, int size, off_t offset, void* p)
{
    (void)dev;
    (void)fd;
    (void)from_pid;
    (void)info;
    (void)offset;
    (void)p;

    /* netd's ether_tap coalesces TX frames as [u16 len][frame] entries;
       push each one as a USBNET_CMD_TX and return the batch bytes consumed
       (ether_tap retains and retries any remainder) */
    const uint8_t* in = (const uint8_t*)buf;
    int off = 0;
    while (off + 2 <= size)
    {
        int flen = in[off] | (in[off + 1] << 8);
        if (flen == 0 || off + 2 + flen > size)
        {
            break;
        }
        proto_t pin;
        PF->init(&pin);
        PF->add(&pin, in + off + 2, flen);
        int ret = dev_cntl(_hid_dev, USBNET_CMD_TX, &pin, NULL);
        PF->clear(&pin);
        if (ret != 0)
        {
            break;
        }
        off += 2 + flen;
    }
    return (off > 0) ? off : VFS_ERR_RETRY;
}

static int usbnet_dcntl(vdevice_t* dev, int from_pid, int cmd, proto_t* in,
                        proto_t* ret, void* p)
{
    (void)dev;
    (void)from_pid;
    (void)in;
    (void)p;

    switch (cmd)
    {
    case 0: /* get mac */
    {
        proto_t out;
        PF->init(&out);
        if (dev_cntl(_hid_dev, USBNET_CMD_INFO, NULL, &out) == 0 &&
                out.size >= 4 && proto_read_int(&out) != 0)
        {
            uint8_t mac[6];
            if (proto_read_to(&out, mac, sizeof(mac)) == sizeof(mac))
            {
                PF->add(ret, mac, sizeof(mac));
            }
        }
        PF->clear(&out);
        break;
    }
    case 1: /* get pending rx count */
    {
        int pending = 0, tx_ready = 0;
        if (usbnet_poll(&pending, &tx_ready) == 0)
        {
            PF->addi(ret, pending);
        }
        break;
    }
    default:
        /* NETDEV_RX_BATCH_QUERY / NETDEV_LINK_QUERY stay unsupported:
           an empty answer makes netd fall back to single-frame reads */
        break;
    }
    return 0;
}

static uint32_t usbnet_check_poll_events(vdevice_t* dev, int fd, int from_pid,
                                         fsinfo_t* info, void* p)
{
    (void)dev;
    (void)fd;
    (void)from_pid;
    (void)info;
    (void)p;

    uint32_t events = 0;
    int pending = 0, tx_ready = 0;
    if (usbnet_poll(&pending, &tx_ready) == 0)
    {
        if (pending > 0)
        {
            events |= VFS_EVT_RD;
        }
        if (tx_ready > 0)
        {
            events |= VFS_EVT_WR;
        }
    }
    return events;
}

static int usbnet_loop_step(vdevice_t* dev, void* p)
{
    (void)p;
    int pending_rx = 0;
    int can_write = 0;

    (void)usbnet_poll(&pending_rx, &can_write);

    if (pending_rx > 0)
    {
        if (!_rx_ready)
        {
            vfs_wakeup(dev->mnt_info.node, VFS_EVT_RD);
        }
        _rx_ready = true;
    }
    else
    {
        _rx_ready = false;
    }

    if (can_write > 0)
    {
        if (!_wr_ready)
        {
            vfs_wakeup(dev->mnt_info.node, VFS_EVT_WR);
        }
        _wr_ready = true;
    }
    else
    {
        _wr_ready = false;
    }

    if (pending_rx > 0 || !_wr_ready)
    {
        _idle_sleep_us = USBNETD_BUSY_SLEEP_US;
    }
    else if (_idle_sleep_us < USBNETD_IDLE_SLEEP_MAX_US)
    {
        _idle_sleep_us += USBNETD_IDLE_SLEEP_STEP_US;
        if (_idle_sleep_us > USBNETD_IDLE_SLEEP_MAX_US)
        {
            _idle_sleep_us = USBNETD_IDLE_SLEEP_MAX_US;
        }
    }
    usleep(_idle_sleep_us);
    return 0;
}

int main(int argc, char** argv)
{
    const char* mnt_point = argc > 1 ? argv[1] : "/dev/eth0";
    if (argc > 2)
    {
        _hid_dev = argv[2];
    }

    vdevice_t dev;
    memset(&dev, 0, sizeof(vdevice_t));
    strcpy(dev.desc, "usb-net");
    dev.read = usbnet_read;
    dev.write = usbnet_write;
    dev.dev_cntl = usbnet_dcntl;
    dev.check_poll_events = usbnet_check_poll_events;
    dev.loop_step = usbnet_loop_step;

    /* usbhostd may still be enumerating: report no MAC until the ECM
       function is claimed (netd's ether_tap waits up to 30s for one) */
    device_run(&dev, mnt_point, FS_TYPE_CHAR, 0666, false);
    return 0;
}