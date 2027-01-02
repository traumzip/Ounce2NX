/* What the shader prefetch keeps. See o2n/readahead.h. */

#include "o2n/readahead.h"

#include <stdlib.h>

static uint16_t id(const O2nReadAhead *a, const O2nReadAheadEnt *e)
{
    return (uint16_t)(e - a->e + 1);
}

static O2nReadAheadEnt *at(O2nReadAhead *a, uint16_t i)
{
    return i ? &a->e[i - 1] : NULL;
}

static uint32_t slot(uint64_t key)
{
    return (uint32_t)(key ^ key >> 29) & (O2N_READAHEAD_HASH - 1);
}

static uint32_t held(const O2nReadAheadEnt *e)
{
    return (e->raw ? e->raw_size : 0) + (e->buf ? e->size : 0);
}

/* Moves e to the end of state's list. */
static void put(O2nReadAhead *a, O2nReadAheadEnt *e, uint8_t state)
{
    if (e->state < O2N_RA_LISTS) {
        *(e->prev ? &at(a, e->prev)->next : &a->first[e->state]) = e->next;
        *(e->next ? &at(a, e->next)->prev : &a->last[e->state]) = e->prev;
    }
    e->state = state;
    e->prev = e->next = 0;
    if (state < O2N_RA_LISTS) {
        e->prev = a->last[state];
        *(e->prev ? &at(a, e->prev)->next : &a->first[state]) = id(a, e);
        a->last[state] = id(a, e);
    }
}

static O2nReadAheadEnt *oldest(O2nReadAhead *a, uint8_t state)
{
    return at(a, a->first[state]);
}

void o2n_ra_init(O2nReadAhead *a, uint32_t limit)
{
    a->limit = limit;
    if (a->ready) {
        return;
    }
    a->ready = true;
    for (uint32_t i = 0; i < O2N_READAHEAD_ENTS; i++) {
        a->e[i].state = O2N_RA_BUSY; /* on no list yet */
        put(a, &a->e[i], O2N_RA_FREE);
    }
}

O2nReadAheadEnt *o2n_ra_find(O2nReadAhead *a, uint64_t key)
{
    O2nReadAheadEnt *e = at(a, a->head[slot(key)]);
    while (e && e->key != key) {
        e = at(a, e->chain);
    }
    return e;
}

/* e is free from now on; what it held is the caller's. */
static void drop(O2nReadAhead *a, O2nReadAheadEnt *e, uint8_t **raw, uint8_t **buf)
{
    a->bytes -= held(e);
    *raw = e->raw;
    *buf = e->buf;
    e->raw = e->buf = NULL;
    uint16_t *link = &a->head[slot(e->key)];
    while (*link != id(a, e)) {
        link = &at(a, *link)->chain;
    }
    *link = e->chain;
    if (e->before) {
        at(a, e->before)->after = e->after;
    }
    if (e->after) {
        at(a, e->after)->before = e->before;
    } else {
        a->newest = e->before;
    }
    e->chain = e->before = e->after = 0;
    put(a, e, O2N_RA_FREE);
}

/* Throws out the entry whose loss costs least; false when none can go. */
static bool evict(O2nReadAhead *a)
{
    O2nReadAheadEnt *e = oldest(a, O2N_RA_SHUT);
    e = e ? e : oldest(a, O2N_RA_WANTED);
    e = e ? e : oldest(a, O2N_RA_OPEN);
    if (!e) {
        return false;
    }
    uint8_t *raw, *buf;
    drop(a, e, &raw, &buf);
    free(raw);
    free(buf);
    a->evicted++;
    return true;
}

/* Puts the entry unpacked first back to its stored form; with passed, only
   when the draws are past it. */
static bool shut(O2nReadAhead *a, bool passed)
{
    O2nReadAheadEnt *e = oldest(a, O2N_RA_OPEN);
    if (!e || !e->raw || (passed && a->takes - e->near < 2 * O2N_READAHEAD_NEXT)) {
        return false;
    }
    a->bytes -= e->size;
    free(e->buf);
    e->buf = NULL;
    put(a, e, O2N_RA_SHUT);
    return true;
}

static void make_room(O2nReadAhead *a)
{
    while (a->bytes > a->limit && (shut(a, false) || evict(a))) {
    }
}

bool o2n_ra_ask(O2nReadAhead *a, uint64_t key, uint32_t now, bool *dropped)
{
    *dropped = false;
    if (o2n_ra_find(a, key)) {
        return false;
    }
    if (!oldest(a, O2N_RA_FREE) && !evict(a)) {
        *dropped = true;
        return false;
    }
    O2nReadAheadEnt *e = oldest(a, O2N_RA_FREE);
    e->key = key;
    e->asked = now;
    e->chain = a->head[slot(key)];
    a->head[slot(key)] = id(a, e);
    e->before = a->newest;
    if (e->before) {
        at(a, e->before)->after = id(a, e);
    }
    a->newest = id(a, e);
    put(a, e, O2N_RA_QUEUED);
    return true;
}

O2nReadAheadEnt *o2n_ra_next(O2nReadAhead *a)
{
    O2nReadAheadEnt *e;
    while ((e = oldest(a, O2N_RA_WANTED))) {
        while (a->bytes + e->size > a->limit && shut(a, true)) {
        }
        if (a->bytes + e->size <= a->limit) {
            break;
        }
        put(a, e, O2N_RA_SHUT);
    }
    e = e ? e : oldest(a, O2N_RA_QUEUED);
    if (e) {
        put(a, e, O2N_RA_BUSY);
    }
    return e;
}

void o2n_ra_done(O2nReadAhead *a, O2nReadAheadEnt *e, uint8_t *raw, uint32_t raw_size,
                 uint8_t *buf, uint32_t size)
{
    a->bytes -= held(e);
    e->raw = raw;
    e->raw_size = raw_size;
    e->buf = buf;
    e->size = size;
    a->bytes += held(e);
    if (!raw && !buf) {
        uint8_t *none;
        drop(a, e, &none, &none);
        return;
    }
    put(a, e, buf ? O2N_RA_OPEN : O2N_RA_SHUT);
    make_room(a);
}

bool o2n_ra_take(O2nReadAhead *a, O2nReadAheadEnt *e, uint8_t **raw, uint8_t **buf)
{
    O2nReadAheadEnt *n = at(a, e->after);
    a->takes++;
    for (uint32_t i = 0; n && i < O2N_READAHEAD_NEXT; i++, n = at(a, n->after)) {
        n->near = a->takes;
        if (n->state == O2N_RA_SHUT) {
            put(a, n, O2N_RA_WANTED);
        }
    }
    drop(a, e, raw, buf);
    return oldest(a, O2N_RA_WANTED) != NULL;
}

void o2n_ra_run(const O2nPackIndex *ix, uint32_t count, bool z, uint32_t at, uint32_t len,
                bool (*want)(const void *ctx, uint64_t key), const void *ctx, uint32_t *first,
                uint32_t *last)
{
    const uint32_t run = ix[at].off / len;
    *first = *last = at;
    for (uint32_t i = at + 1; i < count && ix[i].off / len == run; i++) {
        const uint32_t end = o2n_ra_end(ix, *last, z);
        if (ix[i].off < end || ix[i].off - end > O2N_READAHEAD_GAP) {
            break; /* the first only in a pack whose entries lie in another order */
        }
        if (want(ctx, ix[i].key)) {
            *last = i;
        }
    }
    for (uint32_t i = at; i-- > 0 && ix[i].off / len == run;) {
        const uint32_t end = o2n_ra_end(ix, i, z);
        if (ix[*first].off < end || ix[*first].off - end > O2N_READAHEAD_GAP) {
            break;
        }
        if (want(ctx, ix[i].key)) {
            *first = i;
        }
    }
}
