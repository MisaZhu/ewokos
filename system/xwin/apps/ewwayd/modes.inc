/* The profile is local to this user's desktop. Tiled title visibility is
 * remembered independently so tablet mode always has its touch targets. */
static int interactions,profile,hide_titles;
static uint64_t dock_until;

int p17_enabled(void) { return interactions; }
int p17_mode_current(void) { return profile; }
int p17_titles_hidden(void) { return profile==1 && hide_titles; }
int p17_dock_visible(void) { return profile!=1 || dock_until!=0; }

static int profile_path(char path[128]) {
    session_info_t user;
    if(!prefs_home(&user)) return 0;
    int n=snprintf(path,128,"%s/.ewwayd-mode-v1",user.home);
    return n>0 && n<128;
}

static int profile_read(const char *path,char data[8]) {
    struct stat st;
    if(stat(path,&st) || !S_ISREG(st.st_mode) || st.st_uid!=getuid() || st.st_size!=7) return 0;
    int fd=open(path,O_RDONLY|O_NONBLOCK);
    if(fd<0) return 0;
    int n=read(fd,data,8);
    close(fd);
    return n==7 && !memcmp(data,"EM1:",4) && data[4]>='0' && data[4]<='2' &&
           (data[5]=='0' || data[5]=='1') && data[6]=='\n';
}

static int profile_write(int mode,int hidden) {
    char path[128],data[]="EM1:00\n",check[8];
    if(!profile_path(path)) return 0;
    struct stat st;
    int create=stat(path,&st)!=0;
    if(!create && (!S_ISREG(st.st_mode) || st.st_uid!=getuid())) return 0;
    int fd=open(path,O_WRONLY|O_NONBLOCK|(create ? O_CREAT|O_EXCL:O_TRUNC),0600);
    if(fd<0) return 0;
    data[4]+=mode;
    data[5]+=hidden;
    int n=write(fd,data,7);
    close(fd);
    return n==7 && profile_read(path,check) && !memcmp(data,check,7);
}

static void profile_init(void) {
    if(!native_mode || !dpi_active()) return;
    int fd=open("/etc/wayland-p17",O_RDONLY|O_NONBLOCK);
    if(fd<0) return;
    char path[128],data[8];
    interactions=read(fd,data,sizeof(data))==2 && !memcmp(data,"1\n",2);
    close(fd);
    if(!interactions) return;
    if(profile_path(path) && profile_read(path,data)) {
        profile=data[4]-'0';
        hide_titles=data[5]-'0';
    }
    klog("P17_INIT mode=%d hidden=%d\n",profile,p17_titles_hidden());
}

void p17_dock_show(void) {
    if(profile!=1 || shell_blocked()) return;
    if(!dock_until) {
        klog("P17_DOCK show\n");
        redraw=1;
    }
    dock_until=kernel_tic_ms(0)+2800;
}

static void profile_tick(uint64_t now) {
    if(!dock_until || (now<dock_until && !shell_blocked())) return;
    dock_until=0;
    redraw=1;
    klog("P17_DOCK hide\n");
}

int p17_mode(int mode) {
    if(!interactions || shell_blocked() || mode<0 || mode>2) return 0;
    if(!profile_write(mode,hide_titles)) {
        services_notify("Desktop","Mode could not be saved");
        return 0;
    }
    profile=mode;
    dock_until=0;
    desktop_cancel();
    for(int i=0;i<wm_count;i++) {
        peer_t *p=wm_stack[i];
        connection_t *c=p->conn;
        if(c->parent) continue;
        c->tile_choice=0;
        if(c->mode==WM_LEFT || c->mode==WM_RIGHT) wm_layout(p,WM_NORMAL,-1);
        else if(c->mode==WM_MAX) wm_layout(p,WM_MAX,-1);
        else if(!c->mode) scene_constrain(p);
    }
    for(int i=0;i<wm_spaces;i++) wm_modes[i]=mode==1 ? WM_TILE:WM_SMART;
    wm_reflow(focus);
    for(int i=0;i<wm_count;i++) wm_fit_float(wm_stack[i]);
    shell_save_layout();
    klog("P17_MODE mode=%d bar=%d title=%d dock=%d\n",
         profile,bar_height(),tile_title_height(),p17_dock_visible());
    return 1;
}

void p17_titles_toggle(void) {
    if(profile!=1 || shell_blocked()) return;
    if(!profile_write(profile,!hide_titles)) {
        services_notify("Desktop","Title preference not saved");
        return;
    }
    hide_titles=!hide_titles;
    desktop_cancel();
    wm_reflow(focus);
    klog("P17_TITLES hidden=%d\n",hide_titles);
}
