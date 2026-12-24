/* Host test for the actual PTY driver callbacks. The simulated line
 * discipline passes through raw bytes and provides worst-case erase echo.
 * QEMU exercises the real line discipline, slave fd and shell instead.
 * cc -std=c11 -Wall -Wextra -Werror -Wno-unused-parameter -fsanitize=address,undefined */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include "../../../../basic/libc/libewoksys/ewoksys/include/ewoksys/terminal_cells.h"

enum { TTY_LINE_MAX=1024, VFS_ERR_RETRY=-2, VFS_EVT_CLOSE=1, VFS_EVT_RD=2, VFS_EVT_WR=4 };
typedef struct { int line_len; } tty_state_t;
typedef int vdevice_t;
typedef int fsinfo_t;
typedef struct { char data[8192]; int size; } proto_t;
static void add(proto_t *r,const void *p,int n) {
    assert(n>0 && n<=(int)sizeof(r->data));
    memcpy(r->data,p,n);
    r->size=n;
}
static const struct { void (*add)(proto_t *,const void *,int); } factor={add}, *PF=&factor;
static void *proto_read(proto_t *p,int *n) { *n=p->size; return p->data; }
static int proc_check_uuid(int pid,unsigned uid) { return pid==123 && uid==456; }
static void vdevice_wakeup(vdevice_t *d,int mask) { *d|=mask; }
static int tty_dev_cntl(tty_state_t *t,int cmd,proto_t *in,proto_t *out) { return 99; }
static int tty_output(tty_state_t *t,const char *in,int n,char *out,int size) {
    assert(n<=size);
    memcpy(out,in,n);
    return n;
}
typedef void (*emit)(void *,const char *,int);
static void tty_input(tty_state_t *t,const char *in,int n,emit read,void *r,emit echo,void *e) {
    read(r,in,n);
    if(echo) for(int i=0;i<n;i++) echo(e,"\b \b",3);
}
#include "../daily-pty-slave.inc"

int main(void) {
    assert(terminal_cell_width('x')==1 && terminal_cell_width(0xe9)==1);
    assert(terminal_cell_width(0x4e2d)==2 && terminal_cell_width(0x1f642)==2);
    assert(terminal_cell_width(0xfe00)==0 && terminal_cell_width(0x301)==0);
    proto_t in={.data="a\x1b[31m中\0x",.size=11},out={0};
    vdevice_t wake=0;
#define call(who,cmd) slave_cmd(&wake,who,cmd,&in,&out,NULL)
#define read_slave(data,n) slave_read(&wake,0,0,NULL,data,n,0,NULL)
#define write_slave(data,n) slave_write(&wake,0,0,NULL,data,n,0,NULL)
    master=123;
    assert(call(master,MASTER_WRITE)<0);
    master_uuid=456;
    assert(call(120,MASTER_WRITE)<0 && call(120,MASTER_END)<0 && !hangup && !pending);
    assert(call(master,1234)==99);
    assert(!call(master,MASTER_WRITE) && !out.size && pending==11 && available==33);
    char raw[8192];
    assert(read_slave(raw,2)==2 && read_slave(raw+2,16)==9 && !memcmp(raw,in.data,11));
    assert(read_slave(raw,16)==VFS_ERR_RETRY);
    assert(!call(master,MASTER_IO) && out.size==33);
    assert(write_slave(in.data,11)==11 && !call(master,MASTER_IO));
    assert(out.size==11 && !memcmp(out.data,in.data,11));
    assert(!call(master,MASTER_MASK));
    assert(!call(master,MASTER_WRITE) && !available && call(master,MASTER_SHOW)<0);
    assert(read_slave(raw,16)==11 && write_slave(raw,11)==11 && !available);
    assert(!call(master,MASTER_SHOW));
    in.size=PTY_INPUT+1;
    assert(call(master,MASTER_WRITE)<0 && !pending);
    in.size=PTY_INPUT;
    assert(!call(master,MASTER_WRITE) && call(master,MASTER_WRITE)<0 && pending==PTY_INPUT);
    assert(read_slave(raw,sizeof(raw))==PTY_INPUT);
    memset(raw,'Q',sizeof(raw));
    while(write_slave(raw,sizeof(raw))>0) {}
    int full=available;
    assert(full>30000 && call(master,MASTER_WRITE)<0 && !pending && available==full);
    assert(!(slave_poll(&wake,0,0,NULL,NULL)&VFS_EVT_WR));
    while(available) {
        int old=available;
        assert(!call(master,MASTER_IO));
        assert(out.size<=PTY_OUTPUT && out.size==old-available);
    }
    assert(!call(master,MASTER_END) && call(master,MASTER_WRITE)<0);
    assert(!read_slave(raw,16) && !write_slave(raw,16));
    assert(slave_poll(&wake,0,0,NULL,NULL)==VFS_EVT_CLOSE);
    puts("PASS P26 cell width, owner, byte stream, mask, queue backpressure and hangup");
}
