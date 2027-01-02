/* Address spans for lookups from any thread, one writer (o2n/spanset.h). */

#include "o2n/spanset.h"

#include <stdlib.h>

#define LD(p) __atomic_load_n((p), __ATOMIC_RELAXED)
#define ST(p, v) __atomic_store_n((p), (v), __ATOMIC_RELAXED)
#define CHUNK O2N_SPANSET_CHUNK

static void w_begin(O2nSpanSet *s)
{
    if (!s->deep++) {
        ST(&s->seq, LD(&s->seq) + 1);
        __atomic_thread_fence(__ATOMIC_RELEASE);
    }
}

static void w_end(O2nSpanSet *s)
{
    if (!--s->deep) {
        __atomic_store_n(&s->seq, LD(&s->seq) + 1, __ATOMIC_RELEASE);
    }
}

static void put(O2nSpan *d, const O2nSpan *v)
{
    ST(&d->lo, v->lo);
    ST(&d->hi, v->hi);
    ST(&d->tag, v->tag);
    ST(&d->aux, v->aux);
}

static void put_ref(O2nSpanRef *d, uint64_t lo, O2nSpanChunk *c)
{
    ST(&d->lo, lo);
    ST(&d->c, c);
}

static void *more(O2nSpanSet *s, size_t size)
{
    return s->alloc ? s->alloc(size) : malloc(size);
}

uint32_t o2n_spanset_cap(const O2nSpanSet *s)
{
    return (s->chunks ? s->chunks : O2N_SPANSET_CHUNKS) * CHUNK;
}

/* The first place of the list whose lo is above a, from 0 to n. */
static uint32_t upper_ref(const O2nSpanRef *r, uint32_t n, uint64_t a)
{
    uint32_t lo = 0, hi = n;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        if (LD(&r[mid].lo) <= a) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

/* The same for the spans of a chunk. */
static uint32_t upper(const O2nSpan *e, uint32_t n, uint64_t a)
{
    uint32_t lo = 0, hi = n;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        if (LD(&e[mid].lo) <= a) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

static void spare_add(O2nSpanSet *s, O2nSpanChunk *c, uint32_t n)
{
    for (uint32_t i = n; i > 0; i--) {
        c[i - 1].n = 0;
        c[i - 1].next = s->spare;
        s->spare = &c[i - 1];
    }
    s->chunks += n;
}

/* The set's own chunks and list. */
static void start(O2nSpanSet *s)
{
    O2nSpanList *own = (O2nSpanList *)&s->list0; /* read and written as one only */
    own->cap = O2N_SPANSET_LIST;
    spare_add(s, s->c0, O2N_SPANSET_CHUNKS);
    __atomic_store_n(&s->list, own, __ATOMIC_RELEASE);
}

/* A free chunk and a place in the list for it; false when there is no memory.
   Before the change that needs them (w_begin). */
static bool room(O2nSpanSet *s)
{
    if (!s->spare) {
        O2nSpanChunk *c = more(s, O2N_SPANSET_CHUNKS * sizeof(*c));
        if (!c) {
            return false;
        }
        spare_add(s, c, O2N_SPANSET_CHUNKS);
    }
    if (s->nc < s->list->cap) {
        return true;
    }
    const uint64_t cap = s->list->cap * 2u;
    O2nSpanList *l = more(s, sizeof(*l) + (size_t)cap * sizeof(l->r[0]));
    if (!l) {
        return false;
    }
    l->cap = cap;
    for (uint32_t i = 0; i < s->nc; i++) {
        l->r[i] = s->list->r[i];
    }
    w_begin(s);
    __atomic_store_n(&s->list, l, __ATOMIC_RELEASE);
    w_end(s);
    return true;
}

/* A free chunk at place at of the list (inside a change). */
static O2nSpanChunk *chunk_in(O2nSpanSet *s, uint32_t at, uint64_t lo)
{
    O2nSpanChunk *c = s->spare;
    O2nSpanRef *r = s->list->r;
    s->spare = c->next;
    for (uint32_t i = s->nc; i > at; i--) {
        put_ref(&r[i], r[i - 1].lo, r[i - 1].c);
    }
    put_ref(&r[at], lo, c);
    ST(&s->nc, s->nc + 1);
    return c;
}

/* The chunk at place at, empty, leaves the list (inside a change). */
static void chunk_out(O2nSpanSet *s, uint32_t at)
{
    O2nSpanRef *r = s->list->r;
    O2nSpanChunk *c = r[at].c;
    for (uint32_t i = at + 1; i < s->nc; i++) {
        put_ref(&r[i - 1], r[i].lo, r[i].c);
    }
    ST(&s->nc, s->nc - 1);
    c->next = s->spare;
    s->spare = c;
}

static bool refuse(O2nSpanSet *s)
{
    __atomic_store_n(&s->lost, 1, __ATOMIC_RELEASE);
    return false;
}

bool o2n_spanset_add(O2nSpanSet *s, uint64_t lo, uint64_t hi, uint32_t tag, uint32_t aux)
{
    if (hi <= lo) {
        return true;
    }
    if (!s->list) {
        start(s);
    }
    const O2nSpanRef *r = s->list->r;
    uint32_t k = upper_ref(r, s->nc, lo); /* the chunk before it takes the span */
    k -= k != 0;
    O2nSpanChunk *c = s->nc ? r[k].c : NULL;
    uint32_t at = c ? upper(c->e, c->n, lo) : 0;
    const O2nSpan *after = c && at < c->n ? &c->e[at] : k + 1 < s->nc ? &r[k + 1].c->e[0] : NULL;
    if ((c && at > 0 && c->e[at - 1].hi > lo) || (after && after->lo < hi)) {
        return refuse(s);
    }
    if ((!c || c->n == CHUNK) && !room(s)) { /* may move the list */
        return refuse(s);
    }
    const O2nSpan v = {lo, hi, tag, aux};
    w_begin(s);
    if (!c) {
        c = chunk_in(s, 0, lo);
    } else if (c->n == CHUNK) {
        /* Full: the upper half goes to a chunk of its own; behind the last
           span of all, the new one does. */
        const uint32_t from = at == CHUNK && k + 1 == s->nc ? CHUNK : CHUNK / 2;
        O2nSpanChunk *d = chunk_in(s, k + 1, from == CHUNK ? lo : c->e[from].lo);
        for (uint32_t i = from; i < CHUNK; i++) {
            put(&d->e[i - from], &c->e[i]);
        }
        ST(&d->n, CHUNK - from);
        ST(&c->n, from);
        if (at > from || from == CHUNK) {
            c = d;
            k++;
            at -= from;
        }
    }
    for (uint32_t i = c->n; i > at; i--) {
        put(&c->e[i], &c->e[i - 1]);
    }
    put(&c->e[at], &v);
    ST(&c->n, c->n + 1);
    if (!at) {
        ST(&s->list->r[k].lo, lo);
    }
    s->n++;
    w_end(s);
    return true;
}

bool o2n_spanset_drop_at(O2nSpanSet *s, uint64_t lo, uint32_t tag)
{
    if (!s->nc) {
        return false;
    }
    O2nSpanRef *r = s->list->r;
    uint32_t k = upper_ref(r, s->nc, lo);
    if (!k) {
        return false;
    }
    O2nSpanChunk *c = r[--k].c;
    uint32_t at = upper(c->e, c->n, lo);
    if (!at || c->e[at - 1].lo != lo || c->e[at - 1].tag != tag) {
        return false;
    }
    w_begin(s);
    for (uint32_t i = at; i < c->n; i++) {
        put(&c->e[i - 1], &c->e[i]);
    }
    ST(&c->n, c->n - 1);
    if (!c->n) {
        chunk_out(s, k);
    } else if (at == 1) {
        ST(&r[k].lo, c->e[0].lo);
    }
    s->n--;
    w_end(s);
    return true;
}

/* Whether span e continues tag's memory as a span at lo with aux does. */
static bool same_run(const O2nSpan *e, uint64_t lo, uint32_t tag, uint32_t aux)
{
    return e->tag == tag && !((e->lo - lo) & 0xFFF) &&
           (uint32_t)(e->lo >> 12) - e->aux == (uint32_t)(lo >> 12) - aux;
}

/* The last span that begins at or below a (the writer), or NULL. */
static const O2nSpan *last_from(const O2nSpanSet *s, uint64_t a)
{
    const uint32_t k = s->nc ? upper_ref(s->list->r, s->nc, a) : 0;
    const O2nSpanChunk *c = k ? s->list->r[k - 1].c : NULL;
    return c ? &c->e[upper(c->e, c->n, a) - 1] : NULL;
}

bool o2n_spanset_join(O2nSpanSet *s, uint64_t lo, uint64_t hi, uint32_t tag, uint32_t aux)
{
    if (hi <= lo) {
        return true;
    }
    O2nSpan v = {lo, hi, tag, aux};
    const O2nSpan *e = last_from(s, hi);
    if (e && e->lo == hi && !same_run(e, lo, tag, aux)) {
        e = last_from(s, hi - 1); /* only beside it */
    }
    /* One change for the finds: they never see the memory in no span. */
    w_begin(s);
    while (e && e->hi >= v.lo && (e->hi > v.lo || same_run(e, lo, tag, aux))) {
        if (!same_run(e, lo, tag, aux)) {
            w_end(s);
            return refuse(s);
        }
        const O2nSpan o = *e;
        (void)o2n_spanset_drop_at(s, o.lo, tag);
        if (o.lo < v.lo) {
            v.lo = o.lo;
            v.aux = o.aux;
        }
        v.hi = o.hi > v.hi ? o.hi : v.hi;
        e = last_from(s, v.hi);
        if (e && e->lo == v.hi && !same_run(e, lo, tag, aux)) {
            e = last_from(s, v.hi - 1);
        }
    }
    const bool ok = o2n_spanset_add(s, v.lo, v.hi, tag, v.aux);
    w_end(s);
    return ok;
}

uint32_t o2n_spanset_drop(O2nSpanSet *s, uint32_t tag)
{
    uint32_t got = 0;
    for (uint32_t k = s->nc; k > 0; k--) {
        for (uint32_t i = s->list->r[k - 1].c->n; i > 0; i--) {
            const O2nSpan *e = &s->list->r[k - 1].c->e[i - 1];
            if (e->tag == tag) {
                got += o2n_spanset_drop_at(s, e->lo, tag);
            }
        }
    }
    return got;
}

int o2n_spanset_find_span(const O2nSpanSet *s, uint64_t a, O2nSpan *out)
{
    for (int t = 0; t < 8; t++) {
        const uint32_t q = __atomic_load_n(&s->seq, __ATOMIC_ACQUIRE);
        if (q & 1) {
            continue;
        }
        if (LD(&s->lost)) {
            return -1;
        }
        const O2nSpanList *l = __atomic_load_n(&s->list, __ATOMIC_ACQUIRE);
        if (!l) {
            return 0;
        }
        uint32_t nc = LD(&s->nc);
        nc = nc > l->cap ? (uint32_t)l->cap : nc;
        const uint32_t k = upper_ref(l->r, nc, a);
        bool in = false;
        O2nSpan v = {0, 0, 0, 0};
        /* Every chunk a place ever named stays a chunk: a change under this
           read makes the answer wrong, not the addresses. */
        const O2nSpanChunk *c = k ? LD(&l->r[k - 1].c) : NULL;
        if (c) {
            uint32_t n = LD(&c->n);
            n = n > CHUNK ? CHUNK : n;
            const uint32_t i = upper(c->e, n, a);
            in = i > 0 && a < LD(&c->e[i - 1].hi);
            if (in) {
                v.lo = LD(&c->e[i - 1].lo);
                v.hi = LD(&c->e[i - 1].hi);
                v.tag = LD(&c->e[i - 1].tag);
                v.aux = LD(&c->e[i - 1].aux);
            }
        }
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (LD(&s->seq) == q) {
            *out = v;
            return in ? 1 : 0;
        }
    }
    return -1;
}

int o2n_spanset_find(const O2nSpanSet *s, uint64_t a, uint32_t *tag)
{
    O2nSpan v;
    const int r = o2n_spanset_find_span(s, a, &v);
    if (r >= 0) {
        *tag = v.tag;
    }
    return r;
}
