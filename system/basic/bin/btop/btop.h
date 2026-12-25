#pragma once
#include <stdint.h>

/* CPU in tenths of a percent, time in seconds, memory in bytes,
 * disk and network rates in bytes per second. */
typedef struct {
    int pid, ppid, uid, core, threads;
    uint32_t uuid, cpu, age;
    uint64_t mem;
    char name[48], cmd[160], user[24], state[12];
} bt_proc;

typedef struct {
    int cores, count, net_ok, disk_ok;
    uint32_t cpu, core[64], uptime;
    uint64_t total, used, shared, rx, tx, rd, wr;
    bt_proc *procs;
} bt_sample;

enum { BT_CPU=1, BT_MEM=2, BT_NET=4, BT_PROC=8 };
enum { BT_SORT_CPU, BT_SORT_MEM, BT_SORT_PID, BT_SORT_NAME };
enum { BT_NORMAL, BT_FILTER, BT_DETAIL, BT_HELP, BT_MENU, BT_KILL };

typedef struct {
    int rows, cols, ms, boxes, sort, reverse, tree, paused, selected, offset, mode, shown;
    char filter[64], message[96];
    /* selected and offset index the filtered rows, not the raw sample.
     * order[row] indexes procs and depth[row] gives its tree indentation. */
    int *order, *depth;
} bt_view;

/* Collect into a zeroed sample, returning 0 on success. */
int bt_collect(bt_sample *s);
void bt_free(bt_sample *s);
void bt_record(const bt_sample *s);
/* Returns byte count or -1 on failure, updates offset for scrolling. */
int bt_draw(char *buf, int cap, const bt_sample *s, bt_view *v);
