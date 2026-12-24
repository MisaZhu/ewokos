#!/bin/sh
# Model sticky VFS readiness with an event arriving during on_loop or timeout.
set -eu
cd "$(dirname "$0")"/..
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
{
cat <<'C'
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stddef.h>
#define VFS_EVT_RD 1
typedef struct { uint32_t evt_node; void *event_head; int terminated; } x_t;
static int ready, lost, cleared, timed_out, late, waits;
static int vfs_block_by_node_timeout(uint32_t node, int mask, uint32_t us) {
    assert(node==99 && mask==VFS_EVT_RD && us==16000);
    waits++;
    if(ready) return 0;
    timed_out++;
    if(late) ready=1;
    return -1;
}
static int vfs_block(uint32_t node, int mask) {
    assert(node==99 && mask==VFS_EVT_RD);
    waits++;
    if(!ready) lost++;
    return 0;
}
static void vfs_clear_poll_events(uint32_t node, int mask) {
    assert(node==99 && mask==VFS_EVT_RD && ready);
    cleared++;
    ready=0;
}
#define X_DCNTL_GET_EVT_NODE 1
typedef int proto_t;
typedef struct {void (*init)(proto_t*);void (*clear)(proto_t*);} proto_ops;
static proto_ops *PF;
#define dev_cntl_by_pid(a,b,c,d) (-1)
#define proto_read_int(p) 0
#define usleep(n) assert(0)
static int x_xserv_pid(void) {return 1;}
C
sed -n '/^static void x_wait_ready(/,/^}/p; /^void x_wait_event_timeout(/,/^}/p' src/x.c
cat <<'C'
int main(void) {
    x_t x={.evt_node=99};
    ready=1;
    x_wait_event_timeout(&x,16000);
    assert(!timed_out && !ready && cleared==1);
    late=1;
    x_wait_event_timeout(&x,16000);
    assert(timed_out==1 && ready && cleared==1);
    x_wait_ready(x.evt_node,0);
    assert(!lost && !ready && cleared==2);
    x.event_head=&x;
    x_wait_event_timeout(&x,16000);
    x.event_head=NULL;
    x.terminated=1;
    x_wait_event_timeout(&x,16000);
    assert(waits==3);
    puts("EVENT_WAKE_OK");
}
C
} >"$tmp/test.c"
cc -std=c11 -Wall -Wextra -Werror "$tmp/test.c" -o "$tmp/test"
"$tmp/test"
