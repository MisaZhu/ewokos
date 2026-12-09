#ifndef SYS_SIGNAL_H
#define SYS_SIGNAL_H

#include <signals.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void(*signal_handler_t)(int signo, void* p);

void             sys_sig_default(int sig_no, void* p);
void             sys_sig_ignore(int sig_no, void* p);
void             sys_signal_init(void);
signal_handler_t sys_signal(int sig_no, signal_handler_t handler, void* p);

#define SIG_IGN sys_sig_ignore
#define SIG_DFL sys_sig_default

#ifdef __cplusplus
}
#endif

#endif
