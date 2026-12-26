#ifndef EWOKOS_PTHREAD_MUTEX_COMMON_H
#define EWOKOS_PTHREAD_MUTEX_COMMON_H

#include <pthread.h>
#include <ewoksys/semaphore.h>
#include <ewoksys/thread.h>
#include <ewoksys/proc.h>
#include <stdint.h>
#include <sys/time.h>
#include <errno.h>

/*
 * Futex-style mutex, packed into the single int32_t that pthread_mutex_t has
 * always been.
 *
 * The old implementation made a mutex BE a kernel semaphore: every lock was a
 * SYS_SEMAPHORE_ENTER and every unlock a SYS_SEMAPHORE_QUIT, even with zero
 * contention, and each of those syscalls also takes the kernel's global proc
 * lock. svcinfo showed semaphore_enter/semaphore_quit dominating the syscall
 * mix purely because mutexes are everywhere (netd's per-packet stack lock,
 * vfsd's async worker, g2dd, every pthread app).
 *
 * The word carries three things:
 *   bits [0:1]   state   0 = FREE, 1 = HELD (no waiters), 2 = HELD (waiters)
 *   bits [2:12]  sem id  kernel park channel, 0 until first contention
 *   bits [13:30] owner   kernel task id (pid) of the holder, 0 when FREE
 *
 * SEMAPHORE_MAX is 1024 (ids 1..1024, 11 bits), so state + sem id stop at bit
 * 12 and the holder's task id (parcelled by the kernel's max_task_num ceiling
 * of 4096) fits in the upper 18 bits. Bit 31 stays clear, so the whole word is
 * never negative - which is why pthread_mutex_t can keep its exact size and
 * its "0 == valid, unlocked" property. Nothing outside this file changes:
 * PTHREAD_MUTEX_INITIALIZER (0), the `= 0` static initializers, netd's
 * uint32_t mutex_t punned through (void*), and pthread_rwlock's
 * `if(lock != 0)` destroy guard all stay correct.
 *
 * The owner field makes orphan recovery possible: a thread killed while
 * holding a mutex would otherwise leave state HELD forever and park every
 * other thread of the process for good. A waiter that has been parked for a
 * full slice re-checks the recorded holder with proc_info(); if that task is
 * gone it steals the lock (see mtx_try_steal).
 *
 * Uncontended lock/unlock is now a single CAS on the word with NO syscall. The
 * kernel semaphore is allocated lazily on the first contention and used only as
 * a park/wake channel (a counting semaphore that starts empty), so blocking
 * stays FIFO and precise per mutex - no shared-bucket spurious/lost wakes.
 *
 * Ownership lives entirely in the state bits; a permit from the semaphore is
 * only a "someone unlocked, re-check the word" hint. That is what makes a wake
 * that races an acquire harmless: the woken task loops and CASes the word
 * again. Every transition is a whole-word CAS, so a thread that reads
 * state == 2 always reads the sem id that was published before it (a waiter
 * runs mtx_ensure_sem() before it announces itself), and an unlock that races a
 * new waiter's publish fails its CAS and retries against the fresh word.
 */

#define MTX_STATE_MASK  0x3
#define MTX_FREE        0x0
#define MTX_HELD        0x1
#define MTX_WAIT        0x2   /* held, with at least one waiter registered */
#define MTX_SEM_SHIFT   2
#define MTX_SEM_BITS    11    /* SEMAPHORE_MAX is 1024: ids 1..1024 */
#define MTX_SEM_MASK    (((1u << MTX_SEM_BITS) - 1u) << MTX_SEM_SHIFT)
#define MTX_OWNER_SHIFT 13
#define MTX_OWNER_BITS  18    /* kernel max_task_num ceiling is 4096 */
#define MTX_OWNER_MAX   ((1u << MTX_OWNER_BITS) - 1u)
#define MTX_OWNER_MASK  (MTX_OWNER_MAX << MTX_OWNER_SHIFT)

/* Non-timed waiters park in slices of this length so an orphaned lock can be
 * noticed within a second instead of parking forever. */
#define MTX_ORPHAN_POLL_USEC 1000000U

static inline int32_t mtx_load(int32_t* w) {
    return *(volatile int32_t*)w;
}

static inline int mtx_state(int32_t w) {
    return (int)((uint32_t)w & MTX_STATE_MASK);
}

static inline int mtx_sem(int32_t w) {
    return (int)(((uint32_t)w & MTX_SEM_MASK) >> MTX_SEM_SHIFT);
}

static inline int32_t mtx_owner(int32_t w) {
    return (int32_t)(((uint32_t)w & MTX_OWNER_MASK) >> MTX_OWNER_SHIFT);
}

static inline int32_t mtx_owner_bits(int32_t tid) {
    return (int32_t)(((uint32_t)tid & MTX_OWNER_MAX) << MTX_OWNER_SHIFT);
}

/* CAS the state bits to @st, preserving owner and sem id; whole-word compare. */
static inline int mtx_cas_state(int32_t* w, int32_t expect, int st) {
    int32_t nw = (expect & ~MTX_STATE_MASK) | (int32_t)st;
    return __sync_bool_compare_and_swap(w, expect, nw);
}

/*
 * True while the task recorded as holder may still run. ZOMBIE is dead: it
 * has finished its SYS_EXIT and can never unlock anything again. Unknown ids
 * (0 or negative, i.e. never recorded) answer alive so we fail safe and never
 * steal from a holder we cannot query.
 */
static inline int mtx_owner_alive(int32_t tid) {
    if(tid <= 0)
        return 1;
    procinfo_t info;
    if(proc_info(tid, &info) != 0)
        return 0;
    return info.state != UNUSED && info.state != ZOMBIE;
}

/*
 * Take an orphaned lock over from @dead_owner (already found gone). The CAS
 * pins both the owner field and a non-FREE state, so a lock that changed
 * hands (or was destroyed) meanwhile is never stolen from a live holder. State
 * goes to WAIT so our own unlock posts the wake other waiters may be parked
 * on (a lone waiter's unlock then posts one harmless stray permit, exactly as
 * the contended acquire path already does).
 */
static inline int mtx_try_steal(int32_t* w, int32_t dead_owner, int32_t self_owner) {
    while(1) {
        int32_t cur = mtx_load(w);
        if(mtx_state(cur) == MTX_FREE || mtx_owner(cur) != dead_owner)
            return 0;
        int32_t nw = (cur & (int32_t)MTX_SEM_MASK) | MTX_WAIT | self_owner;
        if(__sync_bool_compare_and_swap(w, cur, nw))
            return 1;
    }
}

/* Monotonic-enough wall clock for the timed path (same source it always used). */
static inline uint64_t mtx_now_usec(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint64_t)tv.tv_sec * 1000000ULL + (uint64_t)tv.tv_usec;
}

/*
 * Allocate the park channel on first contention and publish it into the word,
 * preserving whatever state bits are live. Exactly one racer wins the publish;
 * the loser frees the id it allocated (same proc, so the free always lands).
 * Returns the sem id (> 0), or 0 if the kernel is out of semaphores.
 */
static inline int mtx_ensure_sem(int32_t* w) {
    int32_t cur = mtx_load(w);
    int id = mtx_sem(cur);
    if(id != 0)
        return id;

    id = semaphore_alloc_count(0);   /* empty counting sem: park until posted */
    if(id == 0)
        return 0;

    while(1) {
        cur = mtx_load(w);
        if(mtx_sem(cur) != 0) {      /* someone published first */
            semaphore_free(id);
            return mtx_sem(cur);
        }
        int32_t nw = (cur & ~(int32_t)MTX_SEM_MASK) |
                     (int32_t)((uint32_t)id << MTX_SEM_SHIFT);
        if(__sync_bool_compare_and_swap(w, cur, nw))
            return id;
        /* state changed under us; re-read and retry the publish */
    }
}

/* Fast path: take the lock only if it is completely free. No syscall. */
static inline int mtx_try_acquire(int32_t* w) {
    int32_t cur = mtx_load(w);
    if(mtx_state(cur) != MTX_FREE)
        return 0;
    int32_t nw = (cur & (int32_t)MTX_SEM_MASK) | MTX_HELD |
                 mtx_owner_bits(thread_get_id());
    return __sync_bool_compare_and_swap(w, cur, nw);
}

/*
 * Contended acquisition. Loops: grab the word if it goes free, otherwise
 * register as a waiter and park on the channel until an unlock posts a hint.
 *
 * A task that acquires through here marks the word WAIT (not HELD): it arrived
 * via contention, so there may be fellow waiters its own unlock must wake. If
 * it turns out to be alone, that unlock posts one stray permit, which the next
 * park consumes - harmless and self-balancing.
 *
 * @timed selects the deadline path; @abstime is a wall-clock instant as for
 * pthread_cond_timedwait. On give-up it posts one wake so a permit that was
 * handed to it (kernel grants to the oldest waiter) is not lost with it, which
 * would otherwise strand the next waiter behind a free lock.
 */
static inline int mtx_lock_contended(int32_t* w, const struct timespec* abstime, int timed) {
    uint64_t deadline = 0;
    if(timed)
        deadline = (uint64_t)abstime->tv_sec * 1000000ULL +
                   (uint64_t)(abstime->tv_nsec / 1000);

    int32_t self_id = thread_get_id();
    int32_t self_owner = mtx_owner_bits(self_id);

    while(1) {
        int32_t cur = mtx_load(w);
        if(mtx_state(cur) == MTX_FREE) {
            int32_t nw = (cur & (int32_t)MTX_SEM_MASK) |
                         MTX_WAIT | self_owner;
            if(__sync_bool_compare_and_swap(w, cur, nw))
                return 0;
            continue;
        }

        uint64_t rem = 0;
        if(timed) {
            uint64_t now = mtx_now_usec();
            if(now >= deadline) {
                int sem = mtx_sem(cur);
                if(sem != 0)
                    semaphore_quit(sem);   /* don't strand a fellow waiter */
                return ETIMEDOUT;
            }
            rem = deadline - now;
            if(rem > 0xffffffffULL)
                rem = 0xffffffffULL;
        }

        /* Publish the channel BEFORE announcing ourselves, so any unlock that
         * observes WAIT also observes a valid sem id to post to. */
        int sem = mtx_ensure_sem(w);
        if(sem == 0)
            return ENOMEM;

        /*
         * Park ONLY once the word truly reads WAIT.
         *
         * The holder can release in the window while we allocated the channel,
         * and a free lock's unlock takes the HELD branch and posts NOTHING - so
         * parking on a FREE word sleeps forever on a lock nobody holds. That
         * lost wakeup stranded vfsd's async worker and hung the whole system.
         * Announce HELD->WAIT ourselves, or observe a WAIT a fellow waiter set;
         * if the word reads FREE, loop back and take it instead of parking.
         * WAIT always implies a live holder (the only WAIT->FREE transition is
         * that holder's unlock, which posts in the same step), so an announced
         * park always has a wake coming - possibly via a chain of handoffs.
         */
        int announced = 0;
        while(1) {
            cur = mtx_load(w);
            int st = mtx_state(cur);
            if(st == MTX_FREE)
                break;                              /* re-contend for ownership */
            if(st == MTX_WAIT) {
                announced = 1;                      /* a fellow waiter flagged it */
                break;
            }
            if(mtx_cas_state(w, cur, MTX_WAIT)) {   /* HELD -> WAIT */
                announced = 1;
                break;
            }
            /* CAS lost: the word changed under us; re-read and decide again */
        }
        if(!announced)
            continue;

        if(timed) {
            int r = semaphore_enter_timeout(sem, (uint32_t)rem);
            if(r == SEM_RES_ERROR)
                return EINVAL;   /* destroyed under us */
        } else {
            int r = semaphore_enter_timeout(sem, MTX_ORPHAN_POLL_USEC);
            if(r == SEM_RES_ERROR)
                return EINVAL;   /* destroyed under us */
            if(r == SEM_RES_TIMEOUT) {
                /* Slice elapsed: is the recorded holder still around? */
                cur = mtx_load(w);
                int32_t owner = mtx_owner(cur);
                if(mtx_state(cur) != MTX_FREE && owner != 0 &&
                        owner != self_id && !mtx_owner_alive(owner) &&
                        mtx_try_steal(w, owner, self_owner))
                    return 0;
            }
        }
        /* ACQUIRED (a wake hint) or a TIMEOUT slice: loop and re-contend. The
         * deadline check at the top is what finally settles a timed give-up. */
    }
}

#endif
