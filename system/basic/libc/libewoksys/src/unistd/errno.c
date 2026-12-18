#include <errno.h>
#include <stdlib.h>
#include <sysinfo.h>
#include <ewoksys/sys.h>
#include <ewoksys/thread.h>

static int errno_fallback = ENONE;
/* Per-tid errno table, sized by the runtime max_task_num. Allocated once by
   __errno_init() from _start while still single-threaded; __errno() itself
   must never malloc: malloc() sets errno on failure, so a lazy allocation
   here would recurse without end on the ENOMEM path. Until the table exists
   (very early startup, or allocation failure) every tid shares the fallback. */
static int* errno_slots = NULL;
static uint32_t errno_cap = 0;

void __errno_init(void) {
    if(errno_slots != NULL)
        return;
    uint32_t n = sys_get_max_task_num();
    int* slots = (int*)calloc(n, sizeof(int));
    if(slots == NULL)
        return;
    errno_cap = n;
    errno_slots = slots;
}

int *__errno(void) {
    int tid = thread_get_id();
    if(errno_slots == NULL || tid < 0 || (uint32_t)tid >= errno_cap)
        return &errno_fallback;
    return &errno_slots[tid];
}
