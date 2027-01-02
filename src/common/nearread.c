/* Read-ahead for small files, see o2n/nearread.h. */

#include "o2n/nearread.h"

/* Does a read at `at` go on where window w ended, or in it, and was enough of
   w used? */
static bool follows(const O2nNearWindow *w, uint32_t object, uint64_t at)
{
    return w->object == object && w->hi && at >= w->lo && at < w->hi + O2N_NEAR_MIN &&
           (uint64_t)w->used * 4u >= w->hi - w->lo;
}

O2nNearWhat o2n_near_find(O2nNear *n, uint32_t object, uint64_t at, uint32_t size, uint64_t end,
                          uint32_t *k)
{
    uint32_t len = O2N_NEAR_MIN, old = O2N_NEAR_WINDOWS;
    for (uint32_t i = 0; i < O2N_NEAR_WINDOWS; i++) {
        O2nNearWindow *w = &n->w[i];
        if (w->state != O2N_NEAR_EMPTY && w->object == object && at >= w->lo && at < w->hi) {
            *k = i;
            if (w->state == O2N_NEAR_FILLING) {
                return O2N_NEAR_WAIT;
            }
            w->users++;
            return O2N_NEAR_COPY;
        }
        if (follows(w, object, at)) {
            len = O2N_NEAR_MAX;
        }
        if (w->state != O2N_NEAR_FILLING && !w->users &&
            (old == O2N_NEAR_WINDOWS || w->last < n->w[old].last)) {
            old = i;
        }
    }
    if (old == O2N_NEAR_WINDOWS || at >= end || size > O2N_NEAR_SMALL) {
        return O2N_NEAR_DIRECT;
    }
    const uint64_t lo = at & ~(uint64_t)(O2N_NEAR_ALIGN - 1);
    /* All of this read, at least. */
    if (at + size - lo > len) {
        len = (uint32_t)((at + size - lo + O2N_NEAR_ALIGN - 1) & ~(uint64_t)(O2N_NEAR_ALIGN - 1));
    }
    O2nNearWindow *w = &n->w[old];
    w->object = object;
    w->lo = lo;
    w->hi = end - lo < len ? end : lo + len;
    w->used = 0;
    w->last = ++n->uses;
    __atomic_store_n(&w->state, O2N_NEAR_FILLING, __ATOMIC_RELAXED); /* a waiting read looks */
    *k = old;
    return O2N_NEAR_FILL;
}

void o2n_near_filled(O2nNear *n, uint32_t k, bool ok)
{
    O2nNearWindow *w = &n->w[k];
    if (ok) {
        w->users = 1;
        n->fills++;
        n->filled += w->hi - w->lo;
    } else {
        w->hi = 0;
    }
    __atomic_store_n(&w->state, ok ? O2N_NEAR_READY : O2N_NEAR_EMPTY, __ATOMIC_RELEASE);
}

void o2n_near_give(O2nNear *n, uint32_t k, uint32_t size)
{
    O2nNearWindow *w = &n->w[k];
    w->users--;
    w->used += size;
    w->last = ++n->uses;
    n->gives++;
    n->given += size;
}
