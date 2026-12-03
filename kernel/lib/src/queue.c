#include <queue.h>
#include <mm/kmalloc.h>
#include <kstring.h>
#include <stddef.h>

void queue_init(queue_t* q) {
    q->head = q->tail = NULL;
    q->num = 0;
}

static inline void queue_attach_tail(queue_t* q, queue_item_t* it) {
    it->next = NULL;
    it->prev = q->tail;
    if(q->tail == NULL)
        q->head = it;
    else
        q->tail->next = it;
    q->tail = it;
    q->num++;
}

static inline void queue_attach_head(queue_t* q, queue_item_t* it) {
    it->prev = NULL;
    it->next = q->head;
    if(q->head == NULL)
        q->tail = it;
    else
        q->head->prev = it;
    q->head = it;
    q->num++;
}

static inline void queue_detach(queue_t* q, queue_item_t* it) {
    if(it->next != NULL)
        it->next->prev = it->prev;
    if(it->prev != NULL)
        it->prev->next = it->next;

    if(it == q->head)
        q->head = it->next;
    if(it == q->tail)
        q->tail = it->prev;
    it->prev = it->next = NULL;
    if(q->num > 0)
        q->num--;
}

/* an embedded item belongs to its owner and is only marked idle */
static inline void queue_item_drop(queue_item_t* it) {
    if(it->host != NULL)
        it->host = NULL;
    else
        kfree(it);
}

int32_t queue_push(queue_t* q, void* data) {
    queue_item_t* it = (queue_item_t*)kmalloc(sizeof(queue_item_t));
    if(it == NULL)
        return -1;
    memset(it, 0, sizeof(queue_item_t));
    it->data = data;
    queue_attach_tail(q, it);
    return 0;
}

int32_t queue_push_head(queue_t* q, void* data) {
    queue_item_t* it = (queue_item_t*)kmalloc(sizeof(queue_item_t));
    if(it == NULL)
        return -1;
    memset(it, 0, sizeof(queue_item_t));
    it->data = data;
    queue_attach_head(q, it);
    return 0;
}

void queue_link(queue_t* q, queue_item_t* it, void* data) {
    if(it->host != NULL)
        queue_detach((queue_t*)it->host, it);
    it->data = data;
    it->host = q;
    queue_attach_tail(q, it);
}

void queue_link_head(queue_t* q, queue_item_t* it, void* data) {
    if(it->host != NULL)
        queue_detach((queue_t*)it->host, it);
    it->data = data;
    it->host = q;
    queue_attach_head(q, it);
}

void queue_unlink(queue_item_t* it) {
    if(it == NULL || it->host == NULL)
        return;
    queue_detach((queue_t*)it->host, it);
    it->host = NULL;
}

void* queue_pop(queue_t* q) {
    if(q->head == NULL)
        return NULL;

    queue_item_t* it = q->head;
    void* ret = it->data;
    queue_detach(q, it);
    queue_item_drop(it);
    return ret;
}

queue_item_t* queue_in(queue_t* q, void* data) {
    queue_item_t* it = q->head;
    while(it != NULL) {
        if(it->data == data)
            return it;
        it = it->next;
    }
    return NULL;
}

void queue_remove(queue_t* q, queue_item_t* it) {
    if(it == NULL)
        return;
    /* an embedded item knows which queue it is really on */
    if(it->host != NULL)
        q = (queue_t*)it->host;
    queue_detach(q, it);
    queue_item_drop(it);
}

void queue_clear(queue_t* q, free_func_t fr) {
    queue_item_t* it = q->head;
    while(it != NULL) {
        queue_item_t* next = it->next;
        if(fr != NULL && it->data != NULL)
            fr(it->data);
        it->prev = it->next = NULL;
        queue_item_drop(it);
        it = next;
    }
    q->head = q->tail = NULL;
    q->num = 0;
}

uint32_t queue_num(queue_t* q) {
    if(q->head == NULL)
        return 0;
    return  q->num;
}

bool queue_is_empty(queue_t* q) {
    return (q->head == NULL || q->num == 0);
}
