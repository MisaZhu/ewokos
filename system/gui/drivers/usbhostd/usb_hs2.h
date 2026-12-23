#ifndef USBHOSTD_HS2_H
#define USBHOSTD_HS2_H

/* Only explicit commands may touch the PHY. Called under usb_lock, separate
 * from the unprivileged ports snapshot. Negative pids mean self to proc_getpid. */
static char* usb_hs2_command(int from_pid, int argc, const char* name,
        int (*hook)(char*, int, int)) {
    enum { PROBE = 0, RECOVER = 1, INIT_PHY = 2 };
    int mode;
    if (!strcmp(name, "hs2"))
        mode = PROBE;
    else if (!strcmp(name, "hs2-recover"))
        mode = RECOVER;
    else if (!strcmp(name, "hs2-init"))
        mode = INIT_PHY;
    else
        return NULL;

    enum { CAPACITY = 1024 };
    char* out = calloc(CAPACITY + 1, 1);
    if (!out)
        return NULL;

    int owner = from_pid < 0 ? -1 : proc_getpid(from_pid);
    procinfo_t caller;
    if (owner < 0 || proc_info(owner, &caller) != 0 || caller.state == ZOMBIE ||
            (caller.uid != 0 && (mode == INIT_PHY || caller.uid != 1))) {
        strcpy(out, mode == INIT_PHY ? "hs2: permission denied (root required)\n" :
                    "hs2: permission denied (root or sys required)\n");
    } else if (argc != 1) {
        strcpy(out, "hs2: unexpected arguments\n");
    } else if (!hook) {
        strcpy(out, "hs2: unsupported on this platform\n");
    } else {
        int n = hook(out, CAPACITY, mode);
        if (n <= 0 || n > CAPACITY)
            strcpy(out, "hs2: BSP request failed\n");
        else
            out[n] = '\0';
    }
    return out;
}
#endif
