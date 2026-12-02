#ifndef KEVENT_QUEUE_H
#define KEVENT_QUEUE_H

#include <kevent.h>
#include <queue.h>
#include <stdbool.h>

struct st_proc;

/*
 * A task's own lifecycle events (KEV_PROC_CREATED for a forked child,
 * KEV_PROC_EXIT for any task) live inside its proc_t: publishing them
 * allocates nothing and cannot fail, and no other task can crowd them out
 * of the queue. A lost CREATED would leave the fork pair parked for good, a
 * lost EXIT would leave the task's fd table behind in vfsd.
 */
typedef struct {
	queue_item_t    item;
	struct st_proc* owner;
	uint32_t        type;
	uint32_t        data[3];
} kev_slot_t;

typedef struct {
	kev_slot_t created;
	kev_slot_t exit;
	/* the task is buried, its proc_t only lives on to carry these events */
	bool       orphan;
} kev_proc_t;

int32_t    kev_init(void);
void       kev_proc_created(struct st_proc* child, int32_t father_pid);
void       kev_proc_exit(struct st_proc* proc);
/* burying a task: true when the proc_t now belongs to the event queue */
bool       kev_proc_keep(struct st_proc* proc);
/* a buried task's events are still queued: its pid is not to be reused yet */
bool       kev_pid_reserved(int32_t pid);
void       kev_push_core_dump(const kev_core_dump_t* dump);
int32_t    kev_pop(kevent_t* kev);

#endif
