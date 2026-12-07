#include <stdio.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/errno.h>
#include <limits.h>
#include <ctype.h>
#include <time.h>
#include <sys/time.h>

#include "../platform.h"

#include "util.h"

//int
//lprintf(FILE *fp, int level, const char *file, int line, const char *func, const char *fmt, ...)
//{
//    struct timeval tv;
//    struct tm tm;
//    char timestamp[32];
//    int n = 0;
//    va_list ap;
//
//    //gettimeofday(&tv, NULL);
//    //strftime(timestamp, sizeof(timestamp), "%T", localtime_r(&tv.tv_sec, &tm));
//    //printf("%s.%03d [%c] %s: ", timestamp, (int)(tv.tv_usec / 1000), level, func);
//    infof("[%c] %s: ", level, func);
//    va_start(ap, fmt);
//    vprintf(fmt, ap);
//    va_end(ap);
//    infof(" (%s:%d)\n", file, line);
//    return 0;
//}

void
hexdump(FILE *fp, const void *data, size_t size)
{
    unsigned char *src;
    int offset, index;

    src = (unsigned char *)data;
    infof("+------+-------------------------------------------------+------------------+\n");
    for(offset = 0; offset < (int)size; offset += 16) {
        infof("| %04x | ", offset);
        for(index = 0; index < 16; index++) {
            if(offset + index < (int)size) {
                infof("%02x ", 0xff & src[offset + index]);
            } else {
                infof("   ");
            }
        }
        infof("| ");
        for(index = 0; index < 16; index++) {
            if(offset + index < (int)size) {
                if(isascii(src[offset + index]) && isprint(src[offset + index])) {
                    infof("%c", src[offset + index]);
                } else {
                    infof(".");
                }
            } else {
                infof(" ");
            }
        }
        infof(" |\n");
    }
    infof("+------+-------------------------------------------------+------------------+\n");
    funlockfile(fp);
}

struct queue_entry {
    struct queue_entry *next;
    void *data;
};

void
queue_init(struct queue_head *queue)
{
    queue->head = NULL;
    queue->tail = NULL;
    queue->num = 0;
}

void *
queue_push(struct queue_head *queue, void *data)
{
    struct queue_entry *entry;

    if (!queue) {
        return NULL;
    }
    /* every field is assigned below, so the zeroing calloc does is waste */
    entry = malloc(sizeof(*entry));
    if (!entry) {
        return NULL;
    }
    entry->next = NULL;
    entry->data = data;
    if (queue->tail) {
        queue->tail->next = entry;
    }
    queue->tail = entry;
    if (!queue->head) {
        queue->head = entry;
    }
    queue->num++;
    return data;
}

void *
queue_push_front(struct queue_head *queue, void *data)
{
    struct queue_entry *entry;

    if (!queue) {
        return NULL;
    }
    entry = malloc(sizeof(*entry));
    if (!entry) {
        return NULL;
    }
    entry->data = data;
    entry->next = queue->head;
    queue->head = entry;
    if (!queue->tail) {
        queue->tail = entry;
    }
    queue->num++;
    return data;
}

void *
queue_pop(struct queue_head *queue)
{
    struct queue_entry *entry;
    void *data;

    if (!queue || !queue->head) {
        return NULL;
    }
    entry = queue->head;
    queue->head = entry->next;
    if (!queue->head) {
        queue->tail = NULL;
    }
    queue->num--;
    data = entry->data;
    memory_free(entry);
    return data;
}

void *
queue_peek(struct queue_head *queue)
{
    if (!queue || !queue->head) {
        return NULL;
    }
    return queue->head->data;
}

/*
 * Unlink the entry carrying @data (pointer identity). Returns 1 when found.
 * Needed by tcp_pcb_release(): a released-but-unaccepted child pcb must be
 * unlinked from its parent's backlog or the dangling entry outlives the pcb.
 */
int
queue_remove(struct queue_head *queue, void *data)
{
    struct queue_entry *entry, *prev = NULL;

    if (!queue) {
        return 0;
    }
    for (entry = queue->head; entry; prev = entry, entry = entry->next) {
        if (entry->data != data) {
            continue;
        }
        if (prev) {
            prev->next = entry->next;
        } else {
            queue->head = entry->next;
        }
        if (queue->tail == entry) {
            queue->tail = prev;
        }
        queue->num--;
        memory_free(entry);
        return 1;
    }
    return 0;
}

void
queue_foreach(struct queue_head *queue, void (*func)(void *arg, void *data), void *arg)
{
    struct queue_entry *entry;

    if (!queue || !func) {
        return;
    }
    for (entry = queue->head; entry; entry = entry->next) {
        func(arg, entry->data);
    }
}

#ifndef __BIG_ENDIAN
#define __BIG_ENDIAN 4321
#endif
#ifndef __LITTLE_ENDIAN
#define __LITTLE_ENDIAN 1234
#endif

static int endian;

static int
byteorder(void) {
    uint32_t x = 0x00000001;

    return *(uint8_t *)&x ? __LITTLE_ENDIAN : __BIG_ENDIAN;
}

static uint16_t
byteswap16(uint16_t v)
{
    return (v & 0x00ff) << 8 | (v & 0xff00 ) >> 8;
}

static uint32_t
byteswap32(uint32_t v)
{
    return (v & 0x000000ff) << 24 | (v & 0x0000ff00) << 8 | (v & 0x00ff0000) >> 8 | (v & 0xff000000) >> 24;
}

uint16_t
hton16(uint16_t h)
{
    if (!endian) {
        endian = byteorder();
    }
    return endian == __LITTLE_ENDIAN ? byteswap16(h) : h;
}

uint16_t
ntoh16(uint16_t n)
{
    if (!endian) {
        endian = byteorder();
    }
    return endian == __LITTLE_ENDIAN ? byteswap16(n) : n;
}

uint32_t
hton32(uint32_t h)
{
    if (!endian) {
        endian = byteorder();
    }
    return endian == __LITTLE_ENDIAN ? byteswap32(h) : h;
}

uint32_t
ntoh32(uint32_t n)
{
    if (!endian) {
        endian = byteorder();
    }
    return endian == __LITTLE_ENDIAN ? byteswap32(n) : n;
}

uint16_t
cksum16(uint16_t *addr, uint16_t count, uint32_t init)
{
    uint64_t sum = init;
    uint32_t n = count;

    /* Eight bytes per step: the ones'-complement sum is associative, so this
       is the same result with a quarter of the loads on a full datagram. */
    while (n >= 8) {
        uint64_t v;
        memcpy(&v, addr, sizeof(v));
        sum += (uint64_t)(v & 0xffffffffu);
        sum += (uint64_t)(v >> 32);
        addr += 4;
        n -= 8;
    }
    while (n > 1) {
        sum += *(addr++);
        n -= 2;
    }
    if (n > 0) {
        sum += *(uint8_t *)addr;
    }
    while (sum >> 16) {
        sum = (sum & 0xffff) + (sum >> 16);
    }
    return ~(uint16_t)sum;
}
