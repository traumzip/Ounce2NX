/* The game's memory behind the GPU, mapped once (o2n/gpushare.h). */

#include "o2n/gpushare.h"

#include <stdlib.h>
#include <string.h>

/* --- lists ------------------------------------------------------------------- */

/* Room for one more entry of size bytes in *e. */
static bool room(void **e, uint32_t n, uint32_t *cap, size_t size)
{
    if (n < *cap) {
        return true;
    }
    uint32_t c = *cap ? *cap * 2 : 8;
    void *p = realloc(*e, (size_t)c * size);
    if (!p) {
        return false;
    }
    *e = p;
    *cap = c;
    return true;
}

/* The first piece that ends past CPU address a. */
static uint32_t piece_at(const O2nGpuShare *s, uint64_t a)
{
    uint32_t lo = 0, hi = s->npiece;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (s->piece[mid]->cpu + s->piece[mid]->size <= a) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

/* The first place that ends past pool offset off. */
static uint32_t place_at(const O2nGsGroup *g, uint64_t off)
{
    uint32_t lo = 0, hi = g->n;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (g->e[mid].off + g->e[mid].size <= off) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

static uint64_t whole_pages(uint64_t size)
{
    return (size + O2N_GS_PAGE - 1) & ~(O2N_GS_PAGE - 1);
}

/* --- pools ------------------------------------------------------------------- */

/* A group with no block goes. */
static void group_put(O2nGpuShare *s, O2nGsGroup *g)
{
    if (g->blocks) {
        return;
    }
    for (uint32_t r = 0; r < O2N_GS_RANGES && !g->given; r++) {
        if (g->gpu[r]) {
            s->ops.release(s->ops.ctx, r, g->gpu[r], whole_pages(g->size));
        }
    }
    for (uint32_t i = 0; i < s->ngroup; i++) {
        if (s->group[i] == g) {
            s->group[i] = NULL;
        }
    }
    free(g->e);
    free(g);
}

static O2nGsGroup *group_new(O2nGpuShare *s, const O2nGsPool *p, bool given, uint32_t *id)
{
    uint32_t i = 0;
    while (i < s->ngroup && s->group[i]) {
        i++;
    }
    if (i == s->ngroup) {
        uint32_t c = s->ngroup ? s->ngroup * 2 : 32;
        O2nGsGroup **n = realloc(s->group, c * sizeof(*n));
        if (!n) {
            return NULL;
        }
        memset(n + s->ngroup, 0, (c - s->ngroup) * sizeof(*n));
        s->group = n;
        s->ngroup = c;
    }
    O2nGsGroup *g = calloc(1, sizeof(*g));
    if (!g) {
        return NULL;
    }
    g->token = p->token;
    g->cpu = p->cpu;
    g->size = p->size;
    g->cached = p->cached;
    g->gpu_cached = p->gpu_cached;
    g->given = given;
    if (!given) {
        g->gpu[O2N_GS_PITCH] = s->ops.reserve(s->ops.ctx, O2N_GS_PITCH, whole_pages(p->size));
        if (!g->gpu[O2N_GS_PITCH]) {
            free(g);
            return NULL;
        }
    }
    s->group[i] = g;
    *id = i + 1;
    return g;
}

/* --- blocks ------------------------------------------------------------------ */

/* Lets go of the places over [lo, hi): what no block holds is unmapped, and
   closed once no pool has it. */
static void let_go(O2nGpuShare *s, O2nGsGroup *g, uint64_t lo, uint64_t hi)
{
    uint32_t first = place_at(g, lo), i = first, out = first;
    for (; i < g->n && g->e[i].off < hi; i++) {
        O2nGsPlace *e = &g->e[i];
        if (--e->refs) {
            g->e[out++] = *e;
            continue;
        }
        for (uint32_t r = 0; r < O2N_GS_RANGES; r++) {
            if (e->in & (1u << r)) {
                s->ops.unmap(s->ops.ctx, g->gpu[r] + e->off);
            }
        }
        O2nGsPiece *p = e->p;
        if (!--p->refs) {
            s->ops.close(s->ops.ctx, p->handle, p->cpu, p->size, p->cached);
            s->bytes -= p->size;
            uint32_t k = piece_at(s, p->cpu);
            memmove(&s->piece[k], &s->piece[k + 1], (s->npiece - k - 1) * sizeof(s->piece[0]));
            s->npiece--;
            free(p);
        }
    }
    if (out != i) {
        memmove(&g->e[out], &g->e[i], (g->n - i) * sizeof(g->e[0]));
        g->n -= i - out;
    }
}

/* Whether piece p, made for another pool, can have a place in g for a block
   over [lo, hi). */
static bool fits(const O2nGsGroup *g, const O2nGsPiece *p, uint64_t lo, uint64_t hi)
{
    return p->cpu >= g->cpu + lo && p->cpu + p->size <= g->cpu + hi &&
           !((p->cpu - g->cpu) & (O2N_GS_PAGE - 1)) && p->cached == g->cached;
}

/* Holds every piece under [lo, hi) of g, made where there is none. false:
   nothing is held; *rc the driver's error, or 0. */
static bool hold(O2nGpuShare *s, O2nGsGroup *g, uint64_t lo, uint64_t hi, uint32_t *rc)
{
    uint64_t at = lo;
    for (uint32_t i = place_at(g, lo); at < hi; i++) {
        if (i < g->n && g->e[i].off <= at) {
            g->e[i].refs++;
            at = g->e[i].off + g->e[i].size;
            continue;
        }
        /* A gap up to the next place, or to the first piece another pool
           has there. */
        uint64_t end = i < g->n && g->e[i].off < hi ? g->e[i].off : hi;
        uint32_t k = piece_at(s, g->cpu + at);
        O2nGsPiece *p = k < s->npiece && s->piece[k]->cpu < g->cpu + end ? s->piece[k] : NULL;
        if ((p && !fits(g, p, lo, hi)) || !room((void **)&g->e, g->n, &g->cap, sizeof(g->e[0]))) {
            goto undo;
        }
        if (p && p->cpu > g->cpu + at) {
            end = p->cpu - g->cpu;
            p = NULL;
        }
        if (!p) {
            if ((at & (O2N_GS_PAGE - 1)) ||
                !room((void **)&s->piece, s->npiece, &s->piece_cap, sizeof(s->piece[0])) ||
                !(p = calloc(1, sizeof(*p)))) {
                goto undo;
            }
            p->cpu = g->cpu + at;
            p->size = end - at;
            p->cached = g->cached;
            *rc = s->ops.make(s->ops.ctx, p->cpu, p->size, p->cached, &p->handle);
            if (*rc) {
                free(p);
                goto undo;
            }
            memmove(&s->piece[k + 1], &s->piece[k], (s->npiece - k) * sizeof(s->piece[0]));
            s->piece[k] = p;
            s->npiece++;
            s->bytes += p->size;
        }
        memmove(&g->e[i + 1], &g->e[i], (g->n - i) * sizeof(g->e[0]));
        g->e[i] = (O2nGsPlace){.off = p->cpu - g->cpu, .size = p->size, .p = p, .refs = 1};
        g->n++;
        p->refs++;
        at = g->e[i].off + g->e[i].size;
    }
    return true;
undo:
    if (at > lo) {
        let_go(s, g, lo, at);
    }
    return false;
}

static uint32_t block_new(O2nGpuShare *s)
{
    uint32_t i = 0;
    while (i < s->nblock && s->block[i].g) {
        i++;
    }
    if (i == s->nblock) {
        uint32_t c = s->nblock ? s->nblock * 2 : 64;
        O2nGsBlock *n = realloc(s->block, c * sizeof(*n));
        if (!n) {
            return 0;
        }
        memset(n + s->nblock, 0, (c - s->nblock) * sizeof(*n));
        s->block = n;
        s->nblock = c;
    }
    return i + 1;
}

static O2nGsBlock *block_of(const O2nGpuShare *s, uint32_t id)
{
    return id && id <= s->nblock && s->block[id - 1].g ? &s->block[id - 1] : NULL;
}

static uint32_t block_in(O2nGpuShare *s, O2nGsGroup *g, uint64_t lo, uint64_t hi, uint32_t *rc)
{
    uint32_t id = block_new(s);
    if (!id || !hold(s, g, lo, hi, rc)) {
        s->apart += id && !*rc;
        group_put(s, g);
        return 0;
    }
    s->block[id - 1] = (O2nGsBlock){g, lo, hi};
    g->blocks++;
    s->blocks++;
    s->block_bytes += hi - lo;
    return id;
}

uint32_t o2n_gs_block(O2nGpuShare *s, const O2nGsPool *p, uint32_t *group, uint64_t lo,
                      uint64_t hi, uint32_t *rc)
{
    *rc = 0;
    if (lo >= hi || hi > p->size || (lo & (O2N_GS_PAGE - 1))) {
        return 0;
    }
    O2nGsGroup *g = *group && *group <= s->ngroup ? s->group[*group - 1] : NULL;
    if (!g || g->given || g->token != p->token || g->cpu != p->cpu || g->size != p->size ||
        g->cached != p->cached || g->gpu_cached != p->gpu_cached) {
        g = group_new(s, p, false, group);
    }
    if (!g) {
        s->apart++;
        return 0;
    }
    return block_in(s, g, lo, hi, rc);
}

uint32_t o2n_gs_run(O2nGpuShare *s, const O2nGsPool *p, uint32_t *rc)
{
    uint32_t id = 0;
    *rc = 0;
    O2nGsGroup *g = p->size ? group_new(s, p, true, &id) : NULL;
    return g ? block_in(s, g, 0, p->size, rc) : 0;
}

void o2n_gs_place(O2nGpuShare *s, uint32_t id, uint32_t r, uint64_t gpu)
{
    O2nGsBlock *b = block_of(s, id);
    if (b && b->g->given && r < O2N_GS_RANGES && !b->g->gpu[r]) {
        b->g->gpu[r] = gpu;
    }
}

uint32_t o2n_gs_map(O2nGpuShare *s, uint32_t id, uint32_t r, uint64_t *gpu)
{
    O2nGsBlock *b = block_of(s, id);
    if (!b || r >= O2N_GS_RANGES) {
        return UINT32_MAX;
    }
    O2nGsGroup *g = b->g;
    if (!g->gpu[r] &&
        (g->given ||
         !(g->gpu[r] = s->ops.reserve(s->ops.ctx, r, whole_pages(g->size))))) {
        return UINT32_MAX;
    }
    for (uint32_t i = place_at(g, b->lo); i < g->n && g->e[i].off < b->hi; i++) {
        O2nGsPlace *e = &g->e[i];
        if (e->in & (1u << r)) {
            continue;
        }
        uint32_t rc = s->ops.map(s->ops.ctx, e->p->handle, g->gpu[r] + e->off, r != O2N_GS_PITCH,
                                 g->gpu_cached);
        if (rc) {
            return rc;
        }
        e->in |= 1u << r;
    }
    *gpu = g->gpu[r] + b->lo;
    return 0;
}

uint32_t o2n_gs_depth(O2nGpuShare *s, uint32_t id, uint8_t kind)
{
    O2nGsBlock *b = block_of(s, id);
    uint32_t r = b ? O2N_GS_DEPTH : O2N_GS_RANGES;
    while (r < O2N_GS_RANGES && b->g->kind[r] && b->g->kind[r] != kind) {
        r++;
    }
    if (r < O2N_GS_RANGES) {
        b->g->kind[r] = kind;
    }
    return r;
}

uint32_t o2n_gs_kind(O2nGpuShare *s, uint32_t id, uint32_t r, uint64_t off, uint64_t size,
                     uint8_t kind)
{
    O2nGsBlock *b = block_of(s, id);
    if (!b || r >= O2N_GS_RANGES || off > b->hi - b->lo || size > b->hi - b->lo - off) {
        return UINT32_MAX;
    }
    O2nGsGroup *g = b->g;
    uint64_t lo = b->lo + off, hi = lo + size;
    for (uint32_t i = place_at(g, lo); i < g->n && g->e[i].off < hi; i++) {
        const O2nGsPlace *e = &g->e[i];
        uint64_t a = lo > e->off ? lo : e->off;
        uint64_t z = hi < e->off + e->size ? hi : e->off + e->size;
        uint32_t rc = !(e->in & (1u << r))
                          ? UINT32_MAX
                          : s->ops.kind(s->ops.ctx, g->gpu[r] + e->off, a - e->off, z - a, kind);
        if (rc) {
            return rc;
        }
    }
    return 0;
}

void o2n_gs_drop(O2nGpuShare *s, uint32_t id)
{
    O2nGsBlock *b = block_of(s, id);
    if (!b) {
        return;
    }
    O2nGsGroup *g = b->g;
    let_go(s, g, b->lo, b->hi);
    s->block_bytes -= b->hi - b->lo;
    s->blocks--;
    b->g = NULL;
    g->blocks--;
    group_put(s, g);
}

bool o2n_gs_tight(const O2nGpuShare *s, uint32_t id)
{
    const O2nGsBlock *b = block_of(s, id);
    if (!b) {
        return false;
    }
    const O2nGsGroup *g = b->g;
    for (uint32_t i = place_at(g, b->lo); i < g->n && g->e[i].off < b->hi; i++) {
        const O2nGsPlace *e = &g->e[i];
        if (e->off < b->lo || e->off + e->size > b->hi || e->refs != 1 || e->p->refs != 1) {
            return false;
        }
    }
    return true;
}

void o2n_gs_free(O2nGpuShare *s)
{
    free(s->piece);
    free(s->group);
    free(s->block);
    O2nGsOps ops = s->ops;
    memset(s, 0, sizeof(*s));
    s->ops = ops;
}

/* --- GPU addresses ------------------------------------------------------------- */

/* size bytes of [lo, hi) of the range, first fit, with O2N_GS_GAP free bytes
   between two parts. */
static uint64_t take_in(O2nGsArena *a, uint64_t size, uint64_t lo, uint64_t hi)
{
    const uint64_t unit = size > O2N_GS_WINDOW ? O2N_GS_WINDOW : O2N_GS_PAGE;
    uint64_t at = a->base + lo;
    uint32_t i = 0;
    for (;; i++) {
        at = (at + unit - 1) & ~(unit - 1);
        if (i == a->n || a->e[i].lo >= at + size + O2N_GS_GAP) {
            break;
        }
        if (a->e[i].hi + O2N_GS_GAP > at) {
            at = a->e[i].hi + O2N_GS_GAP;
        }
    }
    if (at + size > a->base + hi ||
        !room((void **)&a->e, a->n, &a->cap, sizeof(a->e[0]))) {
        return 0;
    }
    memmove(&a->e[i + 1], &a->e[i], (a->n - i) * sizeof(a->e[0]));
    a->e[i] = (O2nGsPart){.lo = at, .hi = at + size};
    a->n++;
    return at;
}

void o2n_gs_give(O2nGsArena *a, uint64_t gpu)
{
    for (uint32_t i = 0; i < a->n; i++) {
        if (a->e[i].lo == gpu) {
            memmove(&a->e[i], &a->e[i + 1], (a->n - i - 1) * sizeof(a->e[0]));
            a->n--;
            return;
        }
    }
}

O2nGsPart *o2n_gs_part(O2nGsArena *a, uint64_t gpu)
{
    uint32_t lo = 0, hi = a->n;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (a->e[mid].lo < gpu) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo < a->n && a->e[lo].lo == gpu ? &a->e[lo] : NULL;
}

uint64_t o2n_gs_lane_take(O2nGsLanes *l, uint64_t size, bool sparse)
{
    if (!size || size > O2N_GS_LANE_MOST) {
        return 0;
    }
    const bool large = size > O2N_GS_HOME;
    uint32_t i = 0;
    for (; i < O2N_GS_LANES && l->lane[i].span; i++) {
        O2nGsLane *e = &l->lane[i];
        if (sparse && !e->sparse) {
            return 0; /* the driver gives none */
        }
        /* In a larger home the others take the last O2N_GS_HOME, which can be
           mapped twice: 4 GiB up from O2N_GS_BEFORE ahead of it is the home's
           end. */
        const uint64_t all = e->home.size;
        uint64_t at = take_in(&e->home, size, large ? 0 : all - O2N_GS_HOME, all);
        if (at) {
            return at;
        }
    }
    if (i == O2N_GS_LANES) {
        return 0;
    }
    O2nGsLane *e = &l->lane[i];
    const uint64_t home = large ? size : O2N_GS_HOME;
    uint64_t *twice = calloc((home / O2N_GS_PAGE + 63) / 64, sizeof(*twice));
    if (!twice) {
        return 0;
    }
    bool got = true;
    uint64_t base = l->reserve(l->ctx, home + O2N_GS_4G + O2N_GS_WINDOW, &got);
    if (!base) {
        free(twice);
        return 0;
    }
    e->twice = twice;
    e->home.n = 0;
    e->home.size = home;
    e->sparse = got;
    __atomic_store_n(&e->home.base, (base + O2N_GS_WINDOW - 1) & ~(O2N_GS_WINDOW - 1),
                     __ATOMIC_RELAXED);
    __atomic_store_n(&e->span, home + O2N_GS_4G, __ATOMIC_RELEASE);
    return sparse && !got ? 0 : take_in(&e->home, size, 0, home);
}

O2nGsLane *o2n_gs_lane_of(O2nGsLanes *l, uint64_t gpu)
{
    for (uint32_t i = 0; i < O2N_GS_LANES; i++) {
        const uint64_t span = __atomic_load_n(&l->lane[i].span, __ATOMIC_ACQUIRE);
        if (gpu - __atomic_load_n(&l->lane[i].home.base, __ATOMIC_RELAXED) < span) {
            return &l->lane[i];
        }
    }
    return NULL;
}

uint32_t o2n_gs_lane_map(O2nGsLanes *l, uint32_t handle, uint64_t gpu, bool gpu_cached)
{
    const uint32_t rc = l->map(l->ctx, handle, gpu, gpu_cached, false);
    O2nGsLane *e = rc ? NULL : o2n_gs_lane_of(l, gpu);
    const uint64_t at = e ? gpu - e->home.base : 0;
    if (e && at < e->home.size && at + O2N_GS_4G >= e->home.size &&
        !l->map(l->ctx, handle, gpu + O2N_GS_4G, gpu_cached, true)) {
        e->twice[at / O2N_GS_PAGE / 64] |= 1ull << (at / O2N_GS_PAGE % 64);
        l->twice++;
    }
    return rc;
}

uint32_t o2n_gs_lane_unmap(O2nGsLanes *l, uint64_t gpu)
{
    O2nGsLane *e = o2n_gs_lane_of(l, gpu);
    const uint64_t at = e ? gpu - e->home.base : 0;
    if (e && at < e->home.size) {
        uint64_t *w = &e->twice[at / O2N_GS_PAGE / 64], bit = 1ull << (at / O2N_GS_PAGE % 64);
        if (*w & bit) {
            *w &= ~bit;
            l->twice--;
            (void)l->unmap(l->ctx, gpu + O2N_GS_4G, true);
        }
    }
    return l->unmap(l->ctx, gpu, false);
}

void o2n_gs_lanes_drop(O2nGsLanes *l)
{
    for (uint32_t i = 0; i < O2N_GS_LANES; i++) {
        __atomic_store_n(&l->lane[i].span, 0, __ATOMIC_RELEASE);
        l->lane[i].home.n = 0;
        free(l->lane[i].twice);
        l->lane[i].twice = NULL;
    }
    l->twice = 0;
}

uint32_t o2n_gs_raw_clip(O2nGsRaw *e, uint32_t n)
{
    uint32_t out = 0;
    uint64_t past = 0; /* the end of the GPU addresses so far */
    for (uint32_t i = 0; i < n; i++) {
        O2nGsRaw r = e[i];
        if (r.gpu == r.lo) {
            if (r.hi <= past) {
                continue;
            }
            if (r.lo < past) {
                r.lo = r.gpu = past;
            }
            past = r.hi;
        }
        e[out++] = r;
    }
    return out;
}
