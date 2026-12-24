/* One private slave device per terminal. The master sends input and drains
 * output via authenticated vdevice commands. Serialize slave callbacks in
 * the driver process so no QuickJS or Wayland state is touched from IPC. */
#include <ewoksys/tty.h>
#include <signal.h>
enum { MASTER_IO=0x505400, MASTER_END, MASTER_WRITE, MASTER_MASK, MASTER_SHOW };
enum { PTY_LIMIT=4, PTY_INPUT=2047, PTY_OUTPUT=8192 };
typedef struct {
    int driver,slave,child,masked;
    unsigned uuid;
} pty_t;
static pty_t sessions[PTY_LIMIT];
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
static int driver_live(const pty_t *s) {
    return s->driver>0 && s->uuid && proc_check_uuid(s->driver,s->uuid);
}
static int command(pty_t *s,int cmd,proto_t *in,proto_t *out) {
    if(!driver_live(s)) return 0;
    /* dev_cntl_by_pid with a null reply ignores the driver's status. */
    proto_t reply;
    if(!out) PF->init(&reply);
    int ok=!dev_cntl_by_pid(s->driver,cmd,in,out ? out:&reply);
    if(!out) PF->clear(&reply);
    return ok;
}
static void cancel_paste(int slot) {
    if(paste_slot!=slot) return;
    /* Swallow an outstanding reply, even if this slot is reused. */
    paste_slot=waiting ? -2:-1;
    memset(paste,0,sizeof(paste));
}
static int reap_shell(pty_t *s) {
    if(s->child<=0) return 1;
    int rc=waitpid(s->child,NULL,WNOHANG);
    if(!rc || (rc<0 && errno==EINTR)) return 0;
    if(rc==s->child) klog("DAILY_SHELL_REAPED\n");
    s->child=0;
    return 1;
}
static void terminal_close(pty_t *s) {
    if(s->driver<=0) return;
    cancel_paste(s-sessions);
    if(s->slave>=0) {
        command(s,MASTER_END,NULL,NULL);
        close(s->slave);
        s->slave=-1;
    }
    for(int i=0;i<15 && !reap_shell(s);i++) usleep(10000);
    if(!reap_shell(s)) {
        /* An attached foreground task may keep the shell blocked. Only
         * signal our own live /bin/shell, never a recycled process id. */
        procinfo_t p;
        if(!proc_info(s->child,&p) && p.father_pid==getpid() && p.uid==(int)getuid() &&
           p.uuid && !strcmp(p.cmd,"/bin/shell") && proc_check_uuid(s->child,p.uuid)) {
            kill(s->child,SIGKILL);
            for(int i=0;i<10 && !reap_shell(s);i++) usleep(10000);
        }
    }
    if(waitpid(s->driver,NULL,WNOHANG)==0) {
        command(s,DEV_CMD_UMOUNT,NULL,NULL);
        for(int i=0;i<20 && waitpid(s->driver,NULL,WNOHANG)==0;i++) usleep(10000);
    }
    klog("P26_PTY closed slot=%d\n",(int)(s-sessions));
    *s=(pty_t){0};
}
static int resize_pty(pty_t *s,int rows,int cols) {
    if(!driver_live(s) || s->slave<0 || rows<1 || cols<1 || rows>4096 || cols>4096) return 0;
    struct winsize ws={.ws_row=rows,.ws_col=cols},actual={0};
    if(ioctl(s->slave,TIOCSWINSZ,&ws) || ioctl(s->slave,TIOCGWINSZ,&actual) ||
       actual.ws_row!=rows || actual.ws_col!=cols) return 0;
    klog("P18_PTY rows=%d cols=%d verified=1 slot=%d\n",rows,cols,(int)(s-sessions));
    return 1;
}
static int terminal_start(pty_t *s,int rows,int cols) {
    if(s->driver>0 || rows<1 || cols<1 || rows>4096 || cols>4096) return 0;
    char node[64];
    master=getpid();
    master_uuid=proc_get_uuid(master);
    if(!master_uuid) return 0;
    snprintf(node,sizeof(node),"/tmp/.wlpty%d-%d",master,(int)(s-sessions));
    s->slave=-1;
    s->driver=fork();
    if(!s->driver) {
        for(int i=3;i<MAX_OPEN_FILE_PER_PROC;i++) close(i);
        tty_init(&tty);
        vdevice_t dev={.read=slave_read,.write=slave_write,.dev_cntl=slave_cmd,
                       .check_poll_events=slave_poll};
        strcpy(dev.desc,"wlpty");
        _exit(device_run(&dev,node,FS_TYPE_CHAR,0600,false));
    }
    if(s->driver<0) goto fail;
    s->uuid=proc_get_uuid(s->driver);
    for(int i=0;i<100;i++) {
        if(waitpid(s->driver,NULL,WNOHANG)==s->driver) { s->driver=0; break; }
        if(dev_get_pid(node)==s->driver && (s->slave=open(node,O_RDWR))>=0) break;
        usleep(10000);
    }
    if(!resize_pty(s,rows,cols)) goto fail;
    s->child=fork();
    if(!s->child) {
        int slave=s->slave;
        if(dup2(slave,0)<0 || dup2(slave,1)<0 || dup2(slave,2)<0 ||
           dup2(slave,VFS_BACKUP_FD0)<0 || dup2(slave,VFS_BACKUP_FD1)<0) _exit(1);
        for(int i=3;i<MAX_OPEN_FILE_PER_PROC;i++)
            if(i!=VFS_BACKUP_FD0 && i!=VFS_BACKUP_FD1) close(i);
        unsetenv("EW_START_TOKEN");
        unsetenv("EW_APP_ID");
        setenv("HOME",home);
        setenv("CONSOLE_ID",node);
        setenv("EW_PTY_DISCARD_PARTIAL","1");
        proc_exec("/bin/shell");
        _exit(1);
    }
    if(s->child>0) return 1;
fail:
    terminal_close(s);
    klog("P18_PTY failed\n");
    return 0;
}
static JSValue pty_poll(JSContext *ctx,pty_t *s) {
    proto_t in,out;
    PF->init(&in);
    PF->init(&out);
    int ok=command(s,MASTER_IO,&in,&out);
    int n=0;
    const uint8_t *buf=proto_read(&out,&n);
    JSValue result=JS_NULL;
    if(ok && buf && n>0 && n<=PTY_OUTPUT) {
        if(!s->masked) result=JS_NewArrayBufferCopy(ctx,buf,n);
    } else if(!ok || reap_shell(s)) {
        terminal_close(s);
        result=JS_FALSE;
    }
    PF->clear(&in);
    PF->clear(&out);
    return result;
}
static JSValue pty_request(JSContext *ctx,int slot,const char *op,int argc,JSValueConst *argv) {
    pty_t *s=&sessions[slot];
    if(!strcmp(op,"start") || !strcmp(op,"resize")) {
        int rows,cols;
        if(argc<4) return JS_FALSE;
        if(JS_ToInt32(ctx,&rows,argv[2]) || JS_ToInt32(ctx,&cols,argv[3])) return JS_EXCEPTION;
        return JS_NewBool(ctx,!strcmp(op,"start") ? terminal_start(s,rows,cols):resize_pty(s,rows,cols));
    }
    if(!strcmp(op,"close")) { terminal_close(s); return JS_TRUE; }
    if(!strcmp(op,"cancel")) { cancel_paste(slot); return JS_TRUE; }
    if(!strcmp(op,"take")) {
        if(slot!=paste_slot || !*paste) return JS_NULL;
        JSValue value=JS_NewString(ctx,paste);
        cancel_paste(slot);
        return value;
    }
    if(s->driver<=0) return JS_FALSE;
    if(!strcmp(op,"poll")) return pty_poll(ctx,s);
    if(!strcmp(op,"paste")) {
        if(waiting || *paste || p11_toolbar_paste()) return JS_FALSE;
        waiting=1;
        paste_slot=slot;
        return JS_TRUE;
    }
    if(argc<3) return JS_FALSE;
    if(!strcmp(op,"private")) {
        int enabled=JS_ToBool(ctx,argv[2]);
        if(enabled<0) return JS_EXCEPTION;
        if(!command(s,enabled ? MASTER_MASK:MASTER_SHOW,NULL,NULL)) return JS_FALSE;
        cancel_paste(slot);
        s->masked=enabled;
        return JS_TRUE;
    }
    if(!JS_IsString(argv[2])) return JS_FALSE;
    size_t n;
    const char *text=JS_ToCStringLen(ctx,&n,argv[2]);
    if(!text) return JS_EXCEPTION;
    int ok=0;
    if(n && n<=PTY_INPUT && !strcmp(op,"send")) {
        proto_t in;
        PF->init(&in)->add(&in,text,n);
        ok=in.size && command(s,MASTER_WRITE,&in,NULL);
        PF->clear(&in);
    } else if(!s->masked && n && n<sizeof(paste) && !strcmp(op,"copy") && n==strlen(text))
        ok=!ewwl_copy(p11_window(),text);
    JS_FreeCString(ctx,text);
    return JS_NewBool(ctx,ok);
}
static JSValue pty_call(JSContext *ctx,JSValueConst self,int argc,JSValueConst *argv) {
    (void)self;
    int slot;
    if(argc<2 || !JS_IsNumber(argv[0]) || !JS_IsString(argv[1])) return JS_FALSE;
    if(JS_ToInt32(ctx,&slot,argv[0])) return JS_EXCEPTION;
    if(slot<0 || slot>=PTY_LIMIT) return JS_FALSE;
    const char *op=JS_ToCString(ctx,argv[1]);
    if(!op) return JS_EXCEPTION;
    JSValue result=pty_request(ctx,slot,op,argc,argv);
    JS_FreeCString(ctx,op);
    return result;
}
