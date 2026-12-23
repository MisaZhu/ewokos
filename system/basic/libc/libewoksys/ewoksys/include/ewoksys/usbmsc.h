#ifndef EWOKSYS_USBMSC_H
#define EWOKSYS_USBMSC_H
#include <stdint.h>

/*
 * Shared protocol between the USB host driver (block transport over
 * FS_CMD_DEV_CNTL/fcntl on its device node) and the filesystem daemon
 * that consumes the USB mass-storage block device.
 */

/* fcntl commands served by usbhostd on its device node (e.g. /dev/usb0) */
#define USBMSC_CMD_INFO   10 /* out: present, sector_count, sector_size, max_read_sectors?, max_write_sectors? */
#define USBMSC_CMD_READ   11 /* in: sector, count; out: count*sector_size data */
#define USBMSC_CMD_WRITE  12 /* in: sector, count, data; out: none (status only) */
#define USBMSC_CMD_FLUSH  13 /* in: none; out: none (USB backend flush) */
#define USBMSC_CMD_AUTOMOUNT 14 /* in: 0/1; toggle automatic /mnt/udisk0 mount */

#define USBMSC_CMD_STATS 15 /* optional out: usbmsc_stats_t, cumulative */
#define USBFS_CMD_STATS 22 /* optional sdfsd out: usbfs_stats_t, cumulative */

/* Counters wrap modulo 2^32; take unsigned snapshot differences. Timing is
 * wall time in microseconds, including preemption. No reset races with
 * concurrent workers and no per-transfer UART logging. */
typedef struct {
    uint32_t commands, bytes, service_us, errors, max_depth;
    uint32_t waits, wait_us, pauses;
} usbmsc_stats_t;
typedef struct {
    uint32_t readers, writers, read_wait_us, write_wait_us;
    uint32_t read_wait_max_us, write_wait_max_us;
    uint32_t io_calls, io_bytes, io_us;
} usbfs_stats_t;

/* FS_CMD_DEV_CNTL command served by the filesystem daemon (fat32fsd) on USB
 * unplug. The generic umount command is DEV_CMD_UMOUNT in ewoksys/vdevice.h. */
#define USBFS_CMD_QUIT    21 /* device gone: best-effort flush and stop */

/* Raw block access served by sdfsd on its rootfs node in NVMe ("-n") mode.
 * The rootfs daemon is the only controller owner, so tools that must reach
 * the other partitions of the boot disk (espwrite updating the FAT32 ESP)
 * go through it instead of bringing up a second NVMe driver.  Units are the
 * disk's own LBAs; WRITE is root-only and refuses any range that overlaps
 * the mounted rootfs partition. */
#define SDFSD_CMD_BLK_INFO  23 /* out: lba_size, lba_count(int64), part_start(int64), part_end(int64) */
#define SDFSD_CMD_BLK_READ  24 /* in: lba(int64), count; out: count*lba_size data */
#define SDFSD_CMD_BLK_WRITE 25 /* in: lba(int64), count, data; out: none (status only) */
#define SDFSD_BLK_MAX_LBAS  8u

/* Legacy baseline max sectors per USBMSC_CMD_READ/WRITE request; backends
 * may advertise a larger per-request limit as the optional fourth
 * USBMSC_CMD_INFO field. */
#define USBMSC_MAX_SECTORS 8u

#endif
