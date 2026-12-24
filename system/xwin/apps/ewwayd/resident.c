#include "resident.h"
#include "chrome.h"
#include "panel.h"
#include "shell.h"
#include "prefs.h"
#include "native.h"
#include "lock.h"
#include <ewoksys/ipc_msg.h>
#include <ewoksys/proc.h>
#include <ewoksys/sys.h>
#include <ewoksys/kernel_tic.h>
#include <signal.h>
#include <sys/wait.h>

#ifndef EWWAYD_LEGACY
static struct {
    int initialized,enabled,suspended,pid,reaping,failures;
    unsigned requested,active,uuid,sequence;
    uint64_t retry,deadline,pulse,stable;
    ipc_endpoint_t endpoint;
    ipc_reply_t loan;
    resident_page_t *page;
    resident_state_t sent,next;
    resident_frame_t frame;
} rs;

#include "feedback.inc"

/* Only one borrower, and only the directly launched worker. Holding the
 * loan between frames blocks that process without polling or sharing a
 * writable buffer with another client. Copy before returning the loan. */
static void shutdown_worker(void) {
    if(rs.loan) ipc_return_memory(rs.loan,0);
    rs.loan=0;
    rs.page=NULL;
    if(rs.endpoint) ipc_endpoint_close(rs.endpoint);
    rs.endpoint=0;
    if(rs.pid>1) {
        if(!waitpid(rs.pid,NULL,WNOHANG)) {
            /* An unreaped direct child cannot have its PID recycled. */
            kill(rs.pid,SIGKILL);
            rs.reaping=rs.pid;
        }
    }
    clear_pointer_fx();
    memset(&reveal,0,sizeof(reveal));
    rs.pid=0;
    rs.uuid=rs.active=0;
    rs.stable=0;
    memset(&rs.frame,0,sizeof(rs.frame));
    memset(&rs.sent,0,sizeof(rs.sent));
    memset(&rs.next,0,sizeof(rs.next));
    shell_resident_reset();
    redraw=1;
}

static void failure(uint64_t now,const char *reason) {
    shutdown_worker();
    if(++rs.failures>=3) {
        klog("P15_NATIVE reason=%s\n",reason);
    } else {
        rs.retry=now+250*rs.failures;
        klog("P15_RESTART failures=%d reason=%s\n",rs.failures,reason);
    }
}

static int start(uint64_t now) {
    int parent=getpid();
    unsigned uuid=proc_get_uuid(parent);
    char name[IPC_NAME_MAX];
    snprintf(name,sizeof(name),"ews.%d.%u",parent,++rs.sequence);
    if(!uuid || ipc_endpoint_create(4,&rs.endpoint) || ipc_publish(rs.endpoint,name)) return -1;
    int pid=fork();
    if(!pid) {
        char cmd[144];
        snprintf(cmd,sizeof(cmd),"/apps/nsh/wlnsh --resident %s %d %u",name,parent,uuid);
        for(int i=0;i<MAX_OPEN_FILE_PER_PROC;i++) close(i);
        proc_exec_with_cmdline("/apps/nsh/wlnsh",cmd);
        _exit(127);
    }
    if(pid<0) return -1;
    rs.pid=pid;
    rs.deadline=now+10000;
    klog("P15_START attempt=%d\n",rs.failures+1);
    return 0;
}

static int valid(const resident_draw_t *d) {
    const resident_state_t *s=&rs.sent;
    unsigned m=d->module;
    if(!(m&s->modules) || (m&(m-1)) || d->w<1 || d->h<1 ||
       d->x<0 || d->y<0 || d->x>s->width-d->w || d->y>s->height-d->h) return 0;
    if(m==RS_BAR || (m==RS_SPACES && s->overlay!=RS_SPACES)) {
        if(d->y+d->h>s->bar) return 0;
    } else if(m==RS_DOCK) {
        if(d->y<s->height-s->dock) return 0;
    } else if(m==RS_OSD) {
        if(!s->osd[0]) return 0;
    } else if(m!=(unsigned)s->overlay) return 0;
    switch(d->kind) {
    case RD_RECT: return d->size>=0 && d->size<=64;
    case RD_TEXT: return d->size>=8 && d->size<=48 && (d->op==0 || d->op==1) &&
                         memchr(d->text,0,sizeof(d->text));
    case RD_HIT: return d->op>=RA_NONE && d->op<RA_LAST && (d->size==0 || d->size==1);
    case RD_ICON: return d->arg>=0 && d->arg<=DESK_APPS;
    case RD_PREVIEW: return m==RS_OVERVIEW && d->arg && d->arg>=-SPACE_COUNT;
    default: return 0;
    }
}

/* One nonblocking receive per tick. A named endpoint is a rendezvous,
 * never proof of identity. Reject unexpected senders before mapping. */
static int receive_frame(uint64_t now) {
    ipc_envelope_t env;
    int rc=ipc_try_receive(rs.endpoint,&env);
    if(rc==IPC_MSG_AGAIN) return 0;
    if(rc) return -1;
    ipc_borrow_view_t view;
    if(env.sender_pid!=rs.pid || !env.sender_uuid || (rs.uuid && env.sender_uuid!=rs.uuid) ||
       !proc_check_uuid(rs.pid,env.sender_uuid) || env.msg.opcode!=RS_MAGIC ||
       env.msg.type!=IPC_MSG_BORROW_MUT || ipc_borrow_view(&env,&view) ||
       view.size!=sizeof(resident_page_t) || view.rights!=IPC_BUFFER_RW) {
        if(env.msg.type==IPC_MSG_BORROW || env.msg.type==IPC_MSG_BORROW_MUT)
            ipc_return_memory(env.reply,0);
        else if(env.reply) ipc_reply_scalar(env.reply,0);
        klog("P15_REJECT\n");
        return 0;
    }
    rs.uuid=env.sender_uuid;
    rs.loan=env.reply;
    rs.page=view.addr;
    resident_frame_t *f=&rs.page->frame;
    if(f->epoch!=rs.sent.epoch || f->modules!=rs.sent.modules || f->count>RS_COMMANDS) return -1;
    if(!f->epoch || f->epoch==rs.frame.epoch) return 0;
    for(unsigned i=0;i<f->count;i++) {
        const resident_draw_t *d=&f->items[i];
        if(!valid(d)) {
            klog("P15_INVALID i=%u m=%d kind=%d x=%d y=%d w=%d h=%d size=%d op=%d\n",
                 i,d->module,d->kind,d->x,d->y,d->w,d->h,d->size,d->op);
            return -1;
        }
    }
    if(f->modules!=rs.requested) return 0;
    if(!rs.active) klog("P15_READY modules=%u epoch=%u\n",f->modules,f->epoch);
    if(!rs.stable) rs.stable=now;
    memcpy(&rs.frame,f,offsetof(resident_frame_t,items)+f->count*sizeof(f->items[0]));
    rs.active=f->modules;
    feedback_frame(now);
    klog("P15_FRAME epoch=%u overlay=%d count=%u selected=%d\n",
         f->epoch,rs.sent.overlay,f->count,rs.sent.selected);
    redraw=1;
    return 0;
}

static int configured(void) {
    if(!native_mode || shell_safe || !dpi_active()) return 0;
    int fd=open("/etc/wayland-p15",O_RDONLY|O_NONBLOCK);
    if(fd<0) return 0;
    char buf[3];
    int ok=read(fd,buf,sizeof(buf))==2 && !memcmp(buf,"1\n",2);
    close(fd);
    return ok && !prefs_native_shell();
}

void resident_tick(uint64_t now,int blocked) {
    if(!rs.initialized) {
        rs.initialized=1;
        rs.enabled=configured();
        rs.requested=rs.enabled ? RS_ALL:0;
    }
    if(!rs.enabled) return;
    if(rs.reaping && waitpid(rs.reaping,NULL,WNOHANG)!=0) rs.reaping=0;
    if(blocked || !rs.requested) {
        rs.suspended=blocked;
        if(rs.pid) shutdown_worker();
        return;
    }
    rs.suspended=0;
    feedback_tick(now);
    if(rs.failures>=3 || rs.reaping) return;
    if(!rs.pid) {
        if(now>=rs.retry && start(now)) failure(now,"spawn");
        return;
    }
    if(waitpid(rs.pid,NULL,WNOHANG)!=0) {
        rs.pid=0;
        failure(now,"exit");
        return;
    }
    if(!rs.loan && receive_frame(now)) { failure(now,"protocol"); return; }
    if(!rs.loan) {
        if(now>rs.deadline) failure(now,"timeout");
        return;
    }
    if(rs.stable && now-rs.stable>=60000) rs.failures=0;
    memset(&rs.next,0,sizeof(rs.next));
    rs.next.epoch=rs.sent.epoch;
    rs.next.modules=rs.requested;
    shell_resident_state(&rs.next);
    /* A rapid off/on pair can leave the previous snapshot byte-identical
     * while ownership has already reverted to native. Republish then. */
    if(rs.active==rs.requested && !memcmp(&rs.next,&rs.sent,sizeof(rs.sent))) {
        if(now<rs.pulse) return;
    } else {
        rs.next.epoch=++rs.sequence;
        if(!rs.next.epoch) rs.next.epoch=++rs.sequence;
        rs.sent=rs.next;
        rs.page->state=rs.sent;
    }
    rs.deadline=now+4000;
    rs.pulse=now+1500;
    ipc_reply_t reply=rs.loan;
    rs.loan=0;
    rs.page=NULL;
    if(ipc_return_memory(reply,1)) failure(now,"closed");
}

void resident_finish(void) { if(rs.pid) shutdown_worker(); }
void resident_child_close(void) { /* IPC handles do not cross exec. */ }
unsigned resident_active(void) { return rs.active; }
unsigned resident_requested(void) { return rs.requested; }
int resident_control(unsigned module,int enabled) {
    if(!rs.enabled || rs.suspended || !module || module>RS_ALL ||
       (module!=RS_ALL && (module&(module-1)))) return 0;
    if(enabled) rs.requested|=module;
    else rs.requested&=~module;
    if(enabled && rs.failures>=3) { rs.retry=0; rs.failures=0; }
    rs.active&=rs.requested;
    shell_resident_reset();
    redraw=1;
    klog("P15_MODULE requested=%u\n",rs.requested);
    return 1;
}

static int find_hit(unsigned modules,int x,int y,int selected,int *op,int *arg) {
    if(rs.frame.epoch!=rs.sent.epoch) return -1;
    for(int i=(int)rs.frame.count-1;i>=0;i--) {
        const resident_draw_t *d=&rs.frame.items[i];
        if(!(d->module&modules&rs.active) || d->kind!=RD_HIT) continue;
        if(selected ? !d->size:x<d->x || y<d->y || x>=d->x+d->w || y>=d->y+d->h) continue;
        *op=d->op; *arg=d->arg;
        return 1;
    }
    return 0;
}
int resident_hit(unsigned modules,int x,int y,int *op,int *arg) {
    int found=find_hit(modules,x,y,0,op,arg);
    if(found || !(modules&(RS_LAUNCHER|RS_CONTROL|RS_NOTICES))) return found;
    /* The first rectangle bounds a floating panel. Swallow its padding
     * instead of dismissing the panel as if the click were outside. */
    for(unsigned i=0;i<rs.frame.count;i++) {
        const resident_draw_t *d=&rs.frame.items[i];
        if(!(d->module&modules&rs.active) || d->kind!=RD_RECT) continue;
        if(x<d->x || y<d->y || x>=d->x+d->w || y>=d->y+d->h)return 0;
        *op=RA_NONE; *arg=0;
        return 1;
    }
    return 0;
}
int resident_selected(unsigned modules,int *op,int *arg) {
    return find_hit(modules,0,0,1,op,arg);
}
void resident_paint(graph_t *g,unsigned modules) {
    for(unsigned i=0;i<rs.frame.count;i++) {
        const resident_draw_t *d=&rs.frame.items[i];
        if(!(d->module&modules&rs.active) || d->kind==RD_HIT) continue;
        int x=d->x,y=d->y,w=d->w,h=d->h,size=d->size;
        if(d->kind==RD_RECT) {
            if(size>w/2) size=w/2;
            if(size>h/2) size=h/2;
            if(size) ui_round(g,x,y,w,h,size,d->color);
            else ui_rect(g,x,y,w,h,d->color);
        } else if(d->kind==RD_TEXT) {
            if(d->op) shell_button(g,x,y,w,d->text,size,d->color);
            else shell_heading(g,x,y,w,d->text,size,d->color);
        } else shell_resident_draw(g,d);
    }
    feedback_paint(g,modules&rs.active);
}
#else
void resident_pointer(unsigned mask,int x,int y,int down) {}
void resident_tooltip(graph_t *g) {}
void resident_tick(uint64_t now,int blocked) {}
void resident_finish(void) {}
void resident_child_close(void) {}
unsigned resident_active(void) { return 0; }
unsigned resident_requested(void) { return 0; }
int resident_control(unsigned module,int enabled) { return 0; }
int resident_hit(unsigned modules,int x,int y,int *op,int *arg) { return 0; }
int resident_selected(unsigned modules,int *op,int *arg) { return 0; }
void resident_paint(graph_t *g,unsigned modules) {}
#endif
