/*
 * sigsetjmp/siglongjmp -- POSIX signal-mask-aware non-local jumps.
 *
 * Built on the arch setjmp/longjmp (ewoksys/src/setjmp_$(ARCH).S) plus
 * sigprocmask().  With savemask == 0 this is exactly setjmp/longjmp;
 * otherwise the caller's signal mask is saved at sigsetjmp time and
 * restored by siglongjmp before the jump.
 */
#include <setjmp.h>
#include <signal.h>
#include <stddef.h>

int sigsetjmp(sigjmp_buf env, int savemask) {
    env->__savemask = savemask;
    if (savemask)
        sigprocmask(SIG_BLOCK, NULL, &env->__mask);
    return setjmp(env->__jb);
}

void siglongjmp(sigjmp_buf env, int val) {
    if (env->__savemask)
        sigprocmask(SIG_SETMASK, &env->__mask, NULL);
    longjmp(env->__jb, val);
}