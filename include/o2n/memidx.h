#pragma once

/*
 * Which of many memory ranges hold an address, for ranges that come and go on
 * any thread and may lie over each other (nvn.c cpu_pool: the game's memory
 * pools by their CPU memory). Chains of the ranges that begin in the same
 * 64 KiB (ranges up to 64 KiB) or the same 2 MiB (up to 2 MiB), and one of the
 * larger ones, of which memory has room for few: a lookup reads the few
 * ranges near its address, however many there are. The links are ids (from 1)
 * and lie with the caller's entries. One spin lock inside, held for one
 * change or lookup. Portable: tested on the host.
 */

#include "o2n/spin.h"

#include <stdbool.h>
#include <stdint.h>

#define O2N_MEMIDX_HEADS 4096u
#define O2N_MEMIDX_SMALL 16u /* 64 KiB */
#define O2N_MEMIDX_MIDDLE 21u /* 2 MiB */

typedef struct {
    uint64_t lo, hi;     /* [lo, hi); lo == hi: in no chain */
    uint32_t next, prev; /* ids; prev 0: the chain's first */
} O2nMemNode;

typedef struct {
    O2nSpin lock;
    uint32_t head[2][O2N_MEMIDX_HEADS]; /* small, middle */
    uint32_t large;
} O2nMemIdx;

/* The node of an id in a chain. */
typedef O2nMemNode *(*O2nMemNodeAt)(uint32_t id);

static inline uint32_t o2n_memidx_key(uint64_t a, uint32_t shift)
{
    const uint64_t g = a >> shift;
    return (uint32_t)((g ^ g >> 12 ^ g >> 24) % O2N_MEMIDX_HEADS);
}

static inline uint32_t *o2n_memidx_chain(O2nMemIdx *x, uint64_t lo, uint64_t hi)
{
    const uint64_t n = hi - lo;
    return n <= 1ull << O2N_MEMIDX_SMALL    ? &x->head[0][o2n_memidx_key(lo, O2N_MEMIDX_SMALL)]
           : n <= 1ull << O2N_MEMIDX_MIDDLE ? &x->head[1][o2n_memidx_key(lo, O2N_MEMIDX_MIDDLE)]
                                            : &x->large;
}

/* Range [lo, hi) of id, in no chain now. An empty one stays in none. */
static inline void o2n_memidx_put(O2nMemIdx *x, O2nMemNodeAt at, uint32_t id, uint64_t lo,
                                  uint64_t hi)
{
    O2nMemNode *e = at(id);
    o2n_spin_lock(&x->lock);
    e->lo = lo;
    e->hi = hi > lo ? hi : lo;
    if (hi > lo) {
        uint32_t *h = o2n_memidx_chain(x, lo, hi);
        e->prev = 0;
        e->next = *h;
        if (*h) {
            at(*h)->prev = id;
        }
        *h = id;
    }
    o2n_spin_unlock(&x->lock);
}

static inline void o2n_memidx_del(O2nMemIdx *x, O2nMemNodeAt at, uint32_t id)
{
    O2nMemNode *e = at(id);
    o2n_spin_lock(&x->lock);
    if (e->hi > e->lo) {
        if (e->prev) {
            at(e->prev)->next = e->next;
        } else {
            *o2n_memidx_chain(x, e->lo, e->hi) = e->next;
        }
        if (e->next) {
            at(e->next)->prev = e->prev;
        }
        e->lo = e->hi = 0;
    }
    o2n_spin_unlock(&x->lock);
}

/* Calls fn for the ranges that overlap [lo, hi), in no order (one may come
   twice), until it returns true. 1: it did, 0: it did not, -1: the lock was held for the whole
   of a few tries, by a thread that may be paused, and the caller has to
   search another way. fn runs under the lock. */
static inline int o2n_memidx_overlaps(O2nMemIdx *x, O2nMemNodeAt at, uint64_t lo, uint64_t hi,
                                      bool (*fn)(void *ctx, uint32_t id), void *ctx)
{
    uint32_t tries = 0;
    while (!o2n_spin_trylock(&x->lock)) {
        if (++tries == 1000u) {
            return -1;
        }
    }
    bool hit = false;
    for (uint32_t k = 0; k < 3 && !hit; k++) { /* small, middle, large */
        const uint32_t sh = k ? O2N_MEMIDX_MIDDLE : O2N_MEMIDX_SMALL;
        uint64_t g = lo >> sh, last = hi > lo ? (hi - 1u) >> sh : g;
        g -= g != 0; /* a range is no longer than its step */
        if (k == 2) {
            last = g; /* one chain */
        } else if (last - g >= O2N_MEMIDX_HEADS) {
            g = 0; /* every chain once */
            last = O2N_MEMIDX_HEADS - 1u;
        }
        for (; g <= last && !hit; g++) {
            for (uint32_t id = k == 2 ? x->large : x->head[k][o2n_memidx_key(g << sh, sh)];
                 id && !hit;) {
                const O2nMemNode *e = at(id);
                hit = e->lo < hi && e->hi > lo && fn(ctx, id);
                id = e->next;
            }
        }
    }
    o2n_spin_unlock(&x->lock);
    return hit;
}

/* The lowest id whose range holds the bytes [a, a + n), 0 if none does; *lo
   its start. *cross: one holds the first byte but not all of them. */
static inline uint32_t o2n_memidx_find(O2nMemIdx *x, O2nMemNodeAt at, uint64_t a, uint64_t n,
                                       uint64_t *lo, bool *cross)
{
    static const uint32_t shift[2] = {O2N_MEMIDX_SMALL, O2N_MEMIDX_MIDDLE};
    uint32_t chain[5], nc = 0, best = 0;
    *cross = false;
    o2n_spin_lock(&x->lock);
    for (uint32_t k = 0; k < 2; k++) {
        /* A range is no longer than its step: it begins in a's or in the one before. */
        const uint32_t h = o2n_memidx_key(a, shift[k]);
        const uint32_t g = a >> shift[k] ? o2n_memidx_key(a - (1ull << shift[k]), shift[k]) : h;
        chain[nc++] = x->head[k][h];
        if (g != h) {
            chain[nc++] = x->head[k][g];
        }
    }
    chain[nc++] = x->large;
    for (uint32_t i = 0; i < nc; i++) {
        for (uint32_t id = chain[i]; id;) {
            const O2nMemNode *e = at(id);
            if (a >= e->lo && a < e->hi) {
                if (n > e->hi - a) {
                    *cross = true;
                } else if (!best || id < best) {
                    best = id;
                    *lo = e->lo;
                }
            }
            id = e->next;
        }
    }
    o2n_spin_unlock(&x->lock);
    return best;
}
