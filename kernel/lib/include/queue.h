#ifndef QUEUE_H
#define QUEUE_H

#include <stdbool.h>
#include <stdint.h>

typedef struct queue_item_st {
	void* data;
	struct queue_item_st* prev;
	struct queue_item_st* next;
	void* host;	/* embedded item: the queue it is linked on, NULL otherwise */
} queue_item_t;

typedef void (*free_func_t)(void* p);

typedef struct {
	queue_item_t* head;	
	queue_item_t* tail;	
	uint32_t num;
}	queue_t;

void  queue_init(queue_t* q);
/* allocating push: 0 on success, -1 when the kernel heap is exhausted */
int32_t queue_push(queue_t* q, void* data);
int32_t queue_push_head(queue_t* q, void* data);
void* queue_pop(queue_t* q);
void  queue_clear(queue_t* q, free_func_t fr);
queue_item_t* queue_in(queue_t* q, void* data);
void  queue_remove(queue_t* q, queue_item_t* it);
uint32_t queue_num(queue_t* q);
bool  queue_is_empty(queue_t* q);

/*
 * Caller-owned (embedded) items: linking allocates nothing, so it cannot
 * fail, and an item is on at most one queue - linking it again moves it.
 * The item must be zeroed before its first use and unlinked before the
 * memory it lives in is released. queue_pop()/queue_remove()/queue_clear()
 * accept such items and unlink instead of freeing them.
 */
void  queue_link(queue_t* q, queue_item_t* it, void* data);
void  queue_link_head(queue_t* q, queue_item_t* it, void* data);
void  queue_unlink(queue_item_t* it);

static inline bool queue_linked_on(const queue_item_t* it, const queue_t* q) {
	return it->host == (const void*)q;
}

static inline bool queue_linked(const queue_item_t* it) {
	return it->host != 0;
}

#endif
