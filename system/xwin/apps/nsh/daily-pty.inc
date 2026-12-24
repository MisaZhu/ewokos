/* One private slave device per terminal. The master sends input and drains
 * output via authenticated vdevice commands. Serialize slave callbacks in
 * the driver process so no QuickJS or Wayland state is touched from IPC. */
#include <ewoksys/tty.h>
enum { MASTER_IO=0x505400, MASTER_END };
static int master,driver=-1,slave=-1,child=-1,exited,updated;
static char output[32768];
static int used,escape;
static tty_state_t tty;
static char incoming[4096],outgoing[32768];
static int pending,available,hangup;
static void enqueue(void *arg,const char *buf,int n) {
    int *len=arg;
    int capacity=len==&pending ? sizeof(incoming):sizeof(outgoing);
    if(n<=capacity-*len) {
        memcpy((len==&pending ? incoming:outgoing)+*len,buf,n);
        *len+=n;
    }
}
static int slave_read(vdevice_t *dev,int fd,int pid,fsinfo_t *info,void *buf,int size,off_t off,void *arg) {
    if(hangup) return 0;
    if(!pending || size<=0) return VFS_ERR_RETRY;
    if(size>pending) size=pending;
    memcpy(buf,incoming,size);
    pending-=size;
    memmove(incoming,incoming+size,pending);
    return size;
}
static int slave_write(vdevice_t *dev,int fd,int pid,fsinfo_t *info,const void *buf,int size,off_t off,void *arg) {
    if(hangup || size<=0) return 0;
    int room=(sizeof(outgoing)-available)/2;
    if(room<=0) return VFS_ERR_RETRY;
    if(size>room) size=room;
    available+=tty_output(&tty,buf,size,outgoing+available,sizeof(outgoing)-available);
    return size;
}
static uint32_t slave_poll(vdevice_t *dev,int fd,int pid,fsinfo_t *info,void *arg) {
    return hangup ? VFS_EVT_CLOSE:((pending?VFS_EVT_RD:0) |
        (available+2<=(int)sizeof(outgoing)?VFS_EVT_WR:0));
}
static int slave_cmd(vdevice_t *dev,int pid,int cmd,proto_t *in,proto_t *ret,void *arg) {
    if(cmd!=MASTER_IO && cmd!=MASTER_END)
        return tty_dev_cntl(&tty,cmd,in,ret);
    if(pid!=master) return -1;
    if(cmd==MASTER_END) {
        hangup=1;
        vdevice_wakeup(dev,VFS_EVT_CLOSE|VFS_EVT_RD|VFS_EVT_WR);
        return 0;
    }
    int n=0;
    const char *s=proto_read(in,&n);
    if(n>0) {
        if(!s || n>1024 || pending+n+TTY_LINE_MAX>(int)sizeof(incoming) ||
           available+3*n>(int)sizeof(outgoing)) return -1;
        tty_input(&tty,s,n,enqueue,&pending,enqueue,&available);
        if(pending) vdevice_wakeup(dev,VFS_EVT_RD);
    }
    n=available>8192 ? 8192:available;
    if(n) {
        PF->add(ret,outgoing,n);
        available-=n;
        memmove(outgoing,outgoing+n,available);
        vdevice_wakeup(dev,VFS_EVT_WR);
    }
    return 0;
}
static void terminal_close(void) {
    if(slave>=0) {
        close(slave);
        slave=-1;
    }
    if(driver>0 && waitpid(driver,NULL,WNOHANG)==0) {
        dev_cntl_by_pid(driver,DEV_CMD_UMOUNT,NULL,NULL);
        for(int i=0;i<20 && waitpid(driver,NULL,WNOHANG)==0;i++) usleep(10000);
    }
    driver=-1;
}
static int resize_pty(int rows,int cols) {
    if(slave<0 || rows<1 || cols<1 || rows>4096 || cols>4096) return 0;
    struct winsize ws={.ws_row=rows,.ws_col=cols},actual={0};
    if(ioctl(slave,TIOCSWINSZ,&ws) || ioctl(slave,TIOCGWINSZ,&actual) ||
       actual.ws_row!=rows || actual.ws_col!=cols) return 0;
    klog("P18_PTY rows=%d cols=%d verified=1\n",rows,cols);
    return 1;
}
static void terminal_start(int rows,int cols) {
    char node[64];
    master=getpid();
    snprintf(node,sizeof(node),"/tmp/.wlpty%d",master);
    driver=fork();
    if(!driver) {
        for(int i=3;i<MAX_OPEN_FILE_PER_PROC;i++) close(i);
        tty_init(&tty);
        vdevice_t dev={.read=slave_read,.write=slave_write,.dev_cntl=slave_cmd,
                       .check_poll_events=slave_poll};
        strcpy(dev.desc,"wlpty");
        _exit(device_run(&dev,node,FS_TYPE_CHAR,0600,false));
    }
    if(driver<0) goto fail;
    for(int i=0;i<100;i++) {
        if(waitpid(driver,NULL,WNOHANG)==driver) { driver=-1; break; }
        if(dev_get_pid(node)==driver && (slave=open(node,O_RDWR))>=0) break;
        usleep(10000);
    }
    if(!resize_pty(rows,cols)) goto fail;
    child=fork();
    if(!child) {
        if(dup2(slave,0)<0 || dup2(slave,1)<0 || dup2(slave,2)<0 ||
           dup2(slave,VFS_BACKUP_FD0)<0 || dup2(slave,VFS_BACKUP_FD1)<0) _exit(1);
        for(int i=3;i<MAX_OPEN_FILE_PER_PROC;i++)
            if(i!=VFS_BACKUP_FD0 && i!=VFS_BACKUP_FD1) close(i);
        unsetenv("EW_START_TOKEN");
        unsetenv("EW_APP_ID");
        setenv("HOME",home);
        setenv("CONSOLE_ID",node);
        proc_exec("/bin/shell");
        _exit(1);
    }
    if(child>0) return;
fail:
    terminal_close();
    status("Cannot start /bin/shell");
    klog("P18_PTY failed\n");
}
