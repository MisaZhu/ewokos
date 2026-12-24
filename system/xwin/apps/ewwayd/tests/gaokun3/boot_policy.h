/* Compiled into the pinned BSP guard. A missing selector requests one boot.
 * An invalid selector returns to init's normal Misa profile before drivers. */
#define LAUNCHER "/bin/wl_session10"
#define KEEP "/etc/wl_keep"
#define CHOICE "wayland-p10\n"
static int select_wayland(void) {
    struct stat st;
    if(stat(LAUNCHER,&st) || !trusted(&st) || !(st.st_mode & 0100)) return 0;
    if(absent(KEEP)) return consume();
    int fd=open(KEEP,O_RDONLY);
    if(fd<0) return 0;
    int ok=checked(fd,CHOICE);
    if(close(fd) || !ok) return 0;
    fd=open(ENTRY,O_RDONLY);
    if(fd<0) return 0;
    ok=checked(fd,ARMED);
    if(close(fd) || !ok) return 0;
    fd=open(PROFILE,O_RDONLY);
    if(fd<0) return 0;
    ok=checked(fd,profile);
    return !close(fd) && ok;
}
