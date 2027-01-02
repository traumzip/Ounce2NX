/* Pauses of several game threads at once that always end. See
 * o2n/pauseset.h. */

#include "o2n/pauseset.h"

enum {
    O2N_PAUSESET_IDLE,
    O2N_PAUSESET_ADDING,  /* threads are being paused: the watch may give it up */
    O2N_PAUSESET_HELD,    /* complete: only the owner touches it */
    O2N_PAUSESET_CUTTING, /* the watch lets its threads run */
    O2N_PAUSESET_WAS_CUT,
};

static bool to(O2nPauseSet *s, uint32_t from, uint32_t state)
{
    return __atomic_compare_exchange_n(&s->state, &from, state, false, __ATOMIC_SEQ_CST,
                                       __ATOMIC_SEQ_CST);
}

/* Whoever takes the mark resumes the thread, so it is resumed once. */
static void let_go(O2nPauseSet *s, const O2nPauseOps *ops, uint32_t i)
{
    if (__atomic_exchange_n(&s->held[i], 0, __ATOMIC_SEQ_CST)) {
        ops->resume(s->handle[i]);
    }
}

void o2n_pauseset_begin(O2nPauseSet *s, uint64_t now)
{
    __atomic_store_n(&s->n, 0, __ATOMIC_SEQ_CST);
    __atomic_store_n(&s->waits_for, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&s->since, now, __ATOMIC_SEQ_CST);
    __atomic_store_n(&s->state, O2N_PAUSESET_ADDING, __ATOMIC_SEQ_CST);
}

uint32_t o2n_pauseset_add(O2nPauseSet *s, const O2nPauseOps *ops, uint32_t handle)
{
    const uint32_t i = s->n;
    if (i >= O2N_PAUSESET_MAX ||
        __atomic_load_n(&s->state, __ATOMIC_SEQ_CST) != O2N_PAUSESET_ADDING) {
        return O2N_PAUSESET_CUT;
    }
    __atomic_store_n(&s->waits_for, handle, __ATOMIC_RELAXED);
    const uint32_t rc = ops->pause(handle);
    __atomic_store_n(&s->waits_for, 0, __ATOMIC_RELAXED);
    if (!rc) {
        s->handle[i] = handle;
        __atomic_store_n(&s->held[i], 1, __ATOMIC_SEQ_CST);
        __atomic_store_n(&s->n, i + 1, __ATOMIC_SEQ_CST);
    }
    /* After n: the watch that gave the set up either saw this thread there
       or gave it up before this look. */
    if (__atomic_load_n(&s->state, __ATOMIC_SEQ_CST) != O2N_PAUSESET_ADDING) {
        if (!rc) {
            let_go(s, ops, i);
        }
        return O2N_PAUSESET_CUT;
    }
    return rc;
}

bool o2n_pauseset_hold(O2nPauseSet *s)
{
    return to(s, O2N_PAUSESET_ADDING, O2N_PAUSESET_HELD) ||
           __atomic_load_n(&s->state, __ATOMIC_SEQ_CST) == O2N_PAUSESET_HELD;
}

void o2n_pauseset_end(O2nPauseSet *s, const O2nPauseOps *ops)
{
    o2n_pauseset_hold(s);
    /* The watch still walks the threads: a new set must not begin under it. */
    while (__atomic_load_n(&s->state, __ATOMIC_SEQ_CST) == O2N_PAUSESET_CUTTING) {
        ops->nap();
    }
    for (uint32_t i = 0; i < s->n; i++) {
        let_go(s, ops, i);
    }
    __atomic_store_n(&s->state, O2N_PAUSESET_IDLE, __ATOMIC_SEQ_CST);
}

bool o2n_pauseset_watch(O2nPauseSet *s, const O2nPauseOps *ops, uint64_t now, uint64_t limit,
                        uint32_t *stuck)
{
    if (__atomic_load_n(&s->state, __ATOMIC_SEQ_CST) != O2N_PAUSESET_ADDING) {
        return false;
    }
    const uint64_t since = __atomic_load_n(&s->since, __ATOMIC_SEQ_CST);
    if (now < since || now - since < limit ||
        !to(s, O2N_PAUSESET_ADDING, O2N_PAUSESET_CUTTING)) {
        return false;
    }
    *stuck = __atomic_load_n(&s->waits_for, __ATOMIC_RELAXED);
    __atomic_add_fetch(&s->cuts, 1, __ATOMIC_RELAXED);
    const uint32_t n = __atomic_load_n(&s->n, __ATOMIC_SEQ_CST);
    for (uint32_t i = 0; i < n; i++) {
        let_go(s, ops, i);
    }
    __atomic_store_n(&s->state, O2N_PAUSESET_WAS_CUT, __ATOMIC_SEQ_CST);
    return true;
}
