enum { MASTER_IO=0x505400, MASTER_END, MASTER_WRITE, MASTER_MASK, MASTER_SHOW };
enum { PTY_LIMIT=4, PTY_INPUT=2047, PTY_OUTPUT=8192 };
/* Below, each driver has its own private copy after fork. */
static int master,masked;
static unsigned master_uuid;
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
    if(masked) return size;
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
    if(cmd<MASTER_IO || cmd>MASTER_SHOW)
        return tty_dev_cntl(&tty,cmd,in,ret);
    if(pid!=master || !proc_check_uuid(master,master_uuid) || hangup) return -1;
    if(cmd==MASTER_END) {
        hangup=1;
        vdevice_wakeup(dev,VFS_EVT_CLOSE|VFS_EVT_RD|VFS_EVT_WR);
        return 0;
    }
    if(cmd==MASTER_MASK || cmd==MASTER_SHOW) {
        if(cmd==MASTER_SHOW && (pending || tty.line_len)) return -1;
        masked=cmd==MASTER_MASK;
        available=0;
        memset(outgoing,0,sizeof(outgoing));
        vdevice_wakeup(dev,VFS_EVT_WR);
        return 0;
    }
    if(cmd==MASTER_WRITE) {
        int n=0;
        const char *s=proto_read(in,&n);
        /* Admit all of this key/paste or none, including worst-case
         * canonical flush and erase echo. Never drain output on send. */
        if(!s || n<1 || n>PTY_INPUT || pending+n+TTY_LINE_MAX>(int)sizeof(incoming) ||
           available+3*n>(int)sizeof(outgoing)) return -1;
        tty_input(&tty,s,n,enqueue,&pending,masked ? NULL:enqueue,&available);
        if(pending) vdevice_wakeup(dev,VFS_EVT_RD);
        return 0;
    }
    int n=available>PTY_OUTPUT ? PTY_OUTPUT:available;
    if(n) {
        PF->add(ret,outgoing,n);
        if(!ret->size) return -1;
        available-=n;
        memmove(outgoing,outgoing+n,available);
        vdevice_wakeup(dev,VFS_EVT_WR);
    }
    return 0;
}
