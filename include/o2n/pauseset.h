/*
 * Pauses of several game threads at once that always end (src/common/
 * pauseset.c). Portable: tested on the host.
 *
 * The kernel pauses a thread it has pinned (one inside an SDK critical
 * section) only when that thread leaves the section, however long it takes.
 * A thread in such a section can wait for one that is paused already, for
 * example for the process's one user exception, which a thread paused in the
 * exception entry keeps. Then neither goes on, and the pause never ends.
 *
 * So the pauses of a set go through here, and a thread of a higher priority
 * calls o2n_pauseset_watch often. When a set is not complete after a while,
 * it lets the threads paused so far run again. The pinned one gets on and is
 * paused, and the caller gives this set up (o2n_pauseset_hold returns false).
 *
 * One set is in use at a time (the runtime's pause lock).
 */
#ifndef O2N_PAUSESET_H
#define O2N_PAUSESET_H

#include <stdbool.h>
#include <stdint.h>

#define O2N_PAUSESET_MAX 128
/* o2n_pauseset_add's answer in a set that was given up. */
#define O2N_PAUSESET_CUT 0xFFFFFFFEu

typedef struct {
    uint32_t (*pause)(uint32_t handle); /* 0: paused now; may block */
    void (*resume)(uint32_t handle);
    void (*nap)(void); /* a moment's sleep */
} O2nPauseOps;

typedef struct {
    uint32_t state; /* O2N_PAUSESET_* (pauseset.c) */
    uint32_t n;
    uint32_t handle[O2N_PAUSESET_MAX];
    uint8_t held[O2N_PAUSESET_MAX];
    uint32_t waits_for; /* the thread being paused now; 0: none */
    uint64_t since;     /* the set's start */
    uint64_t cuts;      /* sets given up so far */
} O2nPauseSet;

/* A new set, at time now. */
void o2n_pauseset_begin(O2nPauseSet *s, uint64_t now);
/* Pauses one more thread. 0: paused; O2N_PAUSESET_CUT: the set was given up,
   and this thread runs; else the pause's own error. */
uint32_t o2n_pauseset_add(O2nPauseSet *s, const O2nPauseOps *ops, uint32_t handle);
/* All of them are in: the set stays until o2n_pauseset_end. False: it was
   given up, its threads run. */
bool o2n_pauseset_hold(O2nPauseSet *s);
/* Every thread of the set runs again. */
void o2n_pauseset_end(O2nPauseSet *s, const O2nPauseOps *ops);
/* Another thread's look: gives a set up that is not complete limit after its
   start. True: it did now, and *stuck is the thread the set waited for. */
bool o2n_pauseset_watch(O2nPauseSet *s, const O2nPauseOps *ops, uint64_t now, uint64_t limit,
                        uint32_t *stuck);

#endif
