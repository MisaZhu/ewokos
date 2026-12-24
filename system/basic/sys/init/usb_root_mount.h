#ifndef INIT_USB_ROOT_MOUNT_H
#define INIT_USB_ROOT_MOUNT_H

/* USB root I/O continues through the original IPC endpoint even when the
 * namespace has lost its device node. Never start a second xHCI driver. */
#define USB_ROOT_NODE "/dev/usb0"

typedef struct {
    int pid;
    uint32_t uuid;
} usb_root_owner_t;

static usb_root_owner_t usb_root_owner(void) {
    fsinfo_t info;
    if(vfs_get_by_name(USB_ROOT_NODE, &info) != 0)
        return (usb_root_owner_t){-1, 0}; /* no path */
    if(!FS_IS_TYPE(info.type, FS_TYPE_CHAR) || info.mount_pid <= 0)
        return (usb_root_owner_t){0, 0}; /* occupied, unusable */
    return (usb_root_owner_t){info.mount_pid, proc_get_uuid(info.mount_pid)};
}

static int usb_root_verify(usb_root_owner_t original) {
    if(original.pid <= 0 || !original.uuid ||
            !proc_check_uuid(original.pid, original.uuid))
        return -1;

    fsinfo_t info;
    if(vfs_get_by_name(USB_ROOT_NODE, &info) != 0) {
        /* switchroot can finish without this mount (e.g. it failed to read
         * a mount table slot). Retry once, only against the known owner. */
        if(!proc_check_uuid(original.pid, original.uuid))
            return -1;
        proto_t in, out;
        PF->init(&in)->adds(&in, USB_ROOT_NODE);
        PF->init(&out);
        int rc = dev_cntl_by_pid(original.pid, DEV_CMD_REMOUNT, &in, &out);
        PF->clear(&in);
        PF->clear(&out);
        if(rc != 0 || vfs_get_by_name(USB_ROOT_NODE, &info) != 0)
            return -1;
    }
    if(!FS_IS_TYPE(info.type, FS_TYPE_CHAR) || info.mount_pid != original.pid ||
            !proc_check_uuid(original.pid, original.uuid))
        return -1;
    return 0;
}
#endif
