#include "o2n/sesspool.h"

#include "o2n/spin.h"
#include "o2n/util.h"

typedef struct {
    uint32_t handle; /* the game's, also real[0] while it is open; 0: free entry */
    uint32_t held;   /* the session and the clones the game holds */
    bool closed;     /* no longer the game's: the entry ends with its last request */
    bool growing;    /* a thread is making a real clone */
    bool refused;    /* the last one could not be made */
    uint32_t waiting;
    uint32_t word; /* changes when a session may have become free */
    /* Bits of real[]: sessions there are, those with a request, and those of
       them whose request is asynchronous (its event is in event[]). */
    uint64_t have, busy, async;
    uint32_t real[O2N_SESS_REAL];
    uint32_t event[O2N_SESS_REAL];
    uint32_t most_held, most_real, most_in_use;
    uint64_t sent, waited;
} Group;

static O2nSpin g_lock = O2N_SPIN_INIT;
static Group g_groups[O2N_SESS_GROUPS];
static uint32_t g_used; /* entries that may be in use: the first g_used */
static uint32_t g_async; /* asynchronous requests in all groups */
static const O2nSessOps *g_ops;

#define BIT(k) (1ull << (k))

static uint32_t bits(uint64_t m)
{
    uint32_t n = 0;
    for (; m; m &= m - 1) {
        n++;
    }
    return n;
}

static uint32_t low(uint64_t m)
{
    return (uint32_t)__builtin_ctzll(m);
}

static uint32_t high(uint64_t m)
{
    return 63u - (uint32_t)__builtin_clzll(m);
}

void o2n_sesspool_set_ops(const O2nSessOps *ops)
{
    __atomic_store_n(&g_ops, ops, __ATOMIC_RELEASE);
}

static const O2nSessOps *ops_now(void)
{
    return __atomic_load_n(&g_ops, __ATOMIC_ACQUIRE);
}

/* No group yet, so no request has to look for one. */
static bool none(void)
{
    return !ops_now() || !__atomic_load_n(&g_used, __ATOMIC_ACQUIRE);
}

static Group *find_locked(uint32_t handle)
{
    for (uint32_t k = 0; handle && k < g_used; k++) {
        if (g_groups[k].handle == handle && !g_groups[k].closed) {
            return &g_groups[k];
        }
    }
    return NULL;
}

/* A session may have become free: for the threads in wait(), which read the
   word without the lock. */
static void changed(Group *g)
{
    __atomic_add_fetch(&g->word, 1, __ATOMIC_RELEASE);
}

/* Slots a new real session can go to. Never 0: only the game closes what is
   there. */
static uint64_t slots_free(const Group *g)
{
    return ~(g->have | g->busy | 1);
}

static bool may_grow(const Group *g)
{
    return !g->growing && !g->refused && bits(g->have) < g->held && slots_free(g);
}

/* The entry of a closed group is free once nobody uses it. */
static void end_locked(Group *g)
{
    if (g->closed && !g->busy && !g->waiting) {
        o2n_memset(g, 0, sizeof(*g));
    }
}

/* Takes session k, one without a request and not the game's own, out of the
   group; the caller closes what this returns once the lock is free. */
static uint32_t drop_locked(Group *g, uint32_t k)
{
    g->have &= ~BIT(k);
    return g->real[k];
}

/* The idle sessions the group no longer needs go to out: all of a closed
   one's, else as many as the game holds fewer. */
static uint32_t spare_locked(Group *g, uint32_t *out)
{
    uint32_t n = 0;
    for (;;) {
        uint64_t idle = g->have & ~g->busy & ~1ull;
        if (!idle || (!g->closed && bits(g->have) <= g->held)) {
            return n;
        }
        out[n++] = drop_locked(g, high(idle));
    }
}

/* After the lock: wakes the threads that wait on word, closes the n in drop. */
static void finish(uint32_t *word, const uint32_t *drop, uint32_t n)
{
    if (word) {
        ops_now()->wake(word);
    }
    for (uint32_t k = 0; k < n; k++) {
        ops_now()->close(drop[k]);
    }
}

uint32_t o2n_sesspool_share(uint32_t handle)
{
    if (!handle || !ops_now()) {
        return 0;
    }
    o2n_spin_lock(&g_lock);
    Group *g = find_locked(handle);
    for (uint32_t k = 0; !g && k < O2N_SESS_GROUPS; k++) {
        if (!g_groups[k].handle) {
            g = &g_groups[k];
            g->handle = g->real[0] = handle;
            g->have = 1;
            g->held = g->most_real = 1;
            if (k >= g_used) {
                __atomic_store_n(&g_used, k + 1, __ATOMIC_RELEASE);
            }
        }
    }
    uint32_t held = 0;
    if (g && g->held < UINT32_MAX) {
        held = ++g->held;
        g->most_held = held > g->most_held ? held : g->most_held;
    }
    o2n_spin_unlock(&g_lock);
    return held;
}

bool o2n_sesspool_shared(uint32_t handle)
{
    if (none()) {
        return false;
    }
    o2n_spin_lock(&g_lock);
    const Group *g = find_locked(handle);
    bool shared = g && g->held > 1;
    o2n_spin_unlock(&g_lock);
    return shared;
}

bool o2n_sesspool_release(uint32_t handle)
{
    if (none()) {
        return false;
    }
    uint32_t drop[O2N_SESS_REAL], n = 0;
    o2n_spin_lock(&g_lock);
    Group *g = find_locked(handle);
    bool shared = g && g->held > 1;
    if (shared) {
        g->held--;
        n = spare_locked(g, drop); /* one with a request goes as that ends */
    }
    o2n_spin_unlock(&g_lock);
    finish(NULL, drop, n);
    return shared;
}

void o2n_sesspool_forget(uint32_t handle)
{
    if (none()) {
        return;
    }
    uint32_t drop[O2N_SESS_REAL], n = 0;
    uint32_t *word = NULL;
    o2n_spin_lock(&g_lock);
    Group *g = find_locked(handle);
    if (g) {
        g->closed = true;
        g->have &= ~1ull; /* the caller closes the game's own */
        n = spare_locked(g, drop);
        changed(g);
        word = g->waiting ? &g->word : NULL;
        end_locked(g);
    }
    o2n_spin_unlock(&g_lock);
    finish(word, drop, n);
}

uint32_t o2n_sesspool_take_all(uint32_t *out, uint32_t max)
{
    uint32_t n = 0;
    o2n_spin_lock(&g_lock);
    for (uint32_t k = 0; k < g_used; k++) {
        Group *g = &g_groups[k];
        if (!g->handle) {
            continue;
        }
        g->closed = true;
        g->have &= ~1ull;
        for (; g->have && n < max; n++) {
            out[n] = drop_locked(g, low(g->have));
        }
        end_locked(g); /* one with a request: its end still finds the entry */
    }
    o2n_spin_unlock(&g_lock);
    return n;
}

/* A free session for one request: locked on entry and return. Returns the
   slot, or -1 when the request goes out on *handle as it is. */
static int take_locked(Group *g, O2nSessUse *u, uint32_t *handle)
{
    bool waited = false;
    for (;;) {
        if (g->closed) {
            break; /* the kernel answers for a handle the game closed */
        }
        uint64_t idle = g->have & ~g->busy;
        if (idle && (bits(idle) > 1 || !may_grow(g))) {
            /* The game's own session last: the runtime sends on it directly
               (o2n_ipc_find_object), and clones are asked for on it. */
            uint32_t k = high(idle);
            g->busy |= BIT(k);
            *handle = g->real[k];
            g->waited += waited;
            return (int)k;
        }
        if (idle) {
            uint32_t k = low(idle), real = bits(g->have), made = 0;
            O2nSessGrow grow = {g->handle, g->real[k], real, g->held, bits(g->busy)};
            g->busy |= BIT(k);
            g->growing = true;
            o2n_spin_unlock(&g_lock);
            uint32_t rc = ops_now()->clone(&grow, &made);
            o2n_spin_lock(&g_lock);
            g->growing = false;
            if (rc == 0 && made) {
                uint32_t n = low(slots_free(g));
                g->have |= BIT(n);
                g->real[n] = made;
                g->busy = (g->busy | BIT(n)) & ~BIT(k);
                real = bits(g->have);
                g->most_real = real > g->most_real ? real : g->most_real;
                k = n;
            } else {
                /* Not asked again before a request finds no session free. */
                g->refused = true;
                u->refused = rc ? rc : UINT32_MAX;
            }
            changed(g);
            *handle = g->real[k];
            g->waited += waited;
            return (int)k;
        }
        if (!g->growing && (g->async & g->have)) {
            /* An asynchronous request may be over long before the game closes
               its event: this one goes into that session's queue. */
            *handle = g->real[low(g->async & g->have)];
            break;
        }
        if (!g->busy) {
            break; /* every session is closed: the kernel says so */
        }
        /* Every session has a request, and the game holds no more (its SDK
           then waits itself), or no other could be made: wait for one. */
        if (!g->growing) {
            g->refused = false;
            waited = true; /* else only for the clone on its way */
        }
        g->waiting++;
        uint32_t seen = g->word;
        o2n_spin_unlock(&g_lock);
        ops_now()->wait(&g->word, seen);
        o2n_spin_lock(&g_lock);
        g->waiting--;
    }
    g->waited += waited;
    return -1;
}

uint32_t o2n_sesspool_take(uint32_t handle, O2nSessUse *u)
{
    u->group = u->slot = -1;
    u->refused = 0;
    if (none()) {
        return handle;
    }
    uint32_t *word = NULL;
    o2n_spin_lock(&g_lock);
    Group *g = find_locked(handle);
    if (g) {
        const uint32_t before = g->word;
        int k = take_locked(g, u, &handle);
        g->sent++;
        if (k >= 0) {
            uint32_t n = bits(g->busy);
            g->most_in_use = n > g->most_in_use ? n : g->most_in_use;
            u->group = (int16_t)(g - g_groups);
            u->slot = (int16_t)k;
        }
        /* Threads that waited while a real clone was made. */
        word = g->waiting && g->word != before ? &g->word : NULL;
        end_locked(g);
    }
    o2n_spin_unlock(&g_lock);
    finish(word, NULL, 0);
    return handle;
}

/* The request on session k of the group ended: locked on entry, not on
   return. */
static void put_unlock(Group *g, uint32_t k, bool alive)
{
    uint32_t drop[O2N_SESS_REAL + 1], n = 0;
    if (g->async & BIT(k)) {
        g->async &= ~BIT(k);
        __atomic_sub_fetch(&g_async, 1, __ATOMIC_RELAXED);
    }
    g->busy &= ~BIT(k);
    if (!alive && (g->have & BIT(k))) {
        /* The game's own handle stays open until the game closes it. */
        uint32_t h = drop_locked(g, k);
        if (k) {
            drop[n++] = h;
        }
    }
    n += spare_locked(g, drop + n);
    changed(g);
    uint32_t *word = g->waiting ? &g->word : NULL;
    end_locked(g);
    o2n_spin_unlock(&g_lock);
    finish(word, drop, n);
}

void o2n_sesspool_put(const O2nSessUse *u, bool alive)
{
    if (u->group < 0 || u->slot < 0) {
        return;
    }
    o2n_spin_lock(&g_lock);
    put_unlock(&g_groups[u->group], (uint32_t)u->slot, alive);
}

void o2n_sesspool_put_at_event(const O2nSessUse *u, uint32_t event)
{
    if (u->group < 0 || u->slot < 0) {
        return;
    }
    o2n_spin_lock(&g_lock);
    Group *g = &g_groups[u->group];
    g->async |= BIT((uint32_t)u->slot);
    g->event[u->slot] = event;
    __atomic_add_fetch(&g_async, 1, __ATOMIC_RELAXED);
    /* The game may hold no other session: a thread that waits goes on. */
    changed(g);
    uint32_t *word = g->waiting ? &g->word : NULL;
    o2n_spin_unlock(&g_lock);
    finish(word, NULL, 0);
}

void o2n_sesspool_event_closed(uint32_t event)
{
    if (!__atomic_load_n(&g_async, __ATOMIC_RELAXED)) {
        return;
    }
    o2n_spin_lock(&g_lock);
    for (uint32_t i = 0; i < g_used; i++) {
        Group *g = &g_groups[i];
        for (uint64_t m = g->async; m; m &= m - 1) {
            if (g->event[low(m)] == event) {
                put_unlock(g, low(m), true);
                return;
            }
        }
    }
    o2n_spin_unlock(&g_lock);
}

bool o2n_sesspool_stats(uint32_t k, O2nSessStats *out)
{
    bool found = false;
    o2n_spin_lock(&g_lock);
    for (uint32_t i = 0; i < g_used && !found; i++) {
        const Group *g = &g_groups[i];
        if (!g->handle || g->closed || k--) {
            continue;
        }
        *out = (O2nSessStats){g->handle, g->held, g->most_held, bits(g->have), g->most_real,
                              g->most_in_use, g->sent, g->waited};
        found = true;
    }
    o2n_spin_unlock(&g_lock);
    return found;
}
