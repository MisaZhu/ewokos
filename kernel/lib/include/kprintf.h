#ifndef PRINTK_H
#define PRINTK_H

#include <stdint.h>

#define KOUT_LOG_CAPACITY (64u*1024u)

void kout(const char* s, uint32_t len);
/* The caller must prepare writable destination pages before taking the output lock. */
uint32_t kout_log_read(char *data, uint32_t capacity);
void kout_str(const char* s);
void kout_abort_release(void);
void printf(const char *format, ...);

#endif
