#pragma once

/*
 * A small lock for any thread, including game threads that have no libnx
 * thread state (libnx Mutex reads the owner handle from libnx's TLS block, so
 * it cannot be used there). It is held for a few instructions only, so a
 * thread that finds it taken tries again for about a microsecond. Then it
 * sleeps, and the thread that frees the lock wakes it.
 *
 * It must not wait with a yield. svcSleepThread(-2) takes the thread off its
 * core, and the kernel gives it one again only when a core of its mask has no
 * thread left to run. On a core that always has one, it waits without end,
 * whatever its priority, also after the lock is free. svcSleepThread(0) and
 * (-1) let no thread of a lower priority run, and the holder may be one.
 */

#include <stdatomic.h>
#include <stdbool.h>

typedef struct {
    atomic_int v; /* 0 free, 1 taken, 2 taken and a thread may sleep for it */
} O2nSpin;

#define O2N_SPIN_INIT {0}
#define O2N_SPIN_LOCK_TRIES 64

/* Sleeps while l->v is 2, until o2n_spin_lock_wake or for a millisecond. May
   return early, and does so at once in one of the SDK's critical sections,
   where a thread may not call the kernel. */
void o2n_spin_lock_wait(O2nSpin *l);
/* Wakes one thread that sleeps for the lock, whose memory may be gone by
   then. A thread in such a section wakes none: the sleep ends by itself. */
void o2n_spin_lock_wake(O2nSpin *l);

/* Takes the lock only if it is free; whether it did. */
static inline bool o2n_spin_trylock(O2nSpin *l)
{
    int seen = 0;
    return atomic_compare_exchange_strong_explicit(&l->v, &seen, 1, memory_order_acquire,
                                                   memory_order_relaxed);
}

static inline void o2n_spin_lock(O2nSpin *l)
{
    for (int n = 0; n < O2N_SPIN_LOCK_TRIES; n++) {
        if (o2n_spin_trylock(l)) {
            return;
        }
    }
    /* From here on it is taken as 2: others may sleep for it too. */
    while (atomic_exchange_explicit(&l->v, 2, memory_order_acquire) != 0) {
        o2n_spin_lock_wait(l);
    }
}

static inline void o2n_spin_unlock(O2nSpin *l)
{
    if (atomic_exchange_explicit(&l->v, 0, memory_order_release) == 2) {
        o2n_spin_lock_wake(l);
    }
}
