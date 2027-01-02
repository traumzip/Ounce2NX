/* A table of slots that grows by blocks (o2n/slottab.h). */

#include "o2n/slottab.h"

#define WORDS (O2N_SLOTTAB_BLOCK / 64u)
#define USED O2N_SLOTTAB_USED

static O2nSlotBlock *block_at(const O2nSlotTab *t, uint32_t b)
{
    return __atomic_load_n(&t->block[b], __ATOMIC_ACQUIRE);
}

uint32_t o2n_slottab_take(O2nSlotTab *t)
{
    for (; t->from < t->blocks; t->from++) {
        O2nSlotBlock *b = t->block[t->from];
        for (uint32_t w = 0; b->n < O2N_SLOTTAB_BLOCK && w < WORDS; w++) {
            const uint64_t v = __atomic_load_n(&b->map[USED][w], __ATOMIC_RELAXED);
            if (!~v) {
                continue;
            }
            const uint64_t bit = ~v & (v + 1u);
            for (uint32_t m = 0; m < O2N_SLOTTAB_MARKS; m++) {
                __atomic_fetch_and(&b->map[m][w], ~bit, __ATOMIC_RELAXED);
            }
            __atomic_fetch_or(&b->map[USED][w], bit, __ATOMIC_RELEASE);
            b->n++;
            __atomic_store_n(&t->n, t->n + 1u, __ATOMIC_RELAXED);
            if (t->n > t->most) {
                __atomic_store_n(&t->most, t->n, __ATOMIC_RELAXED);
            }
            const uint32_t slot =
                t->from * O2N_SLOTTAB_BLOCK + w * 64u + (uint32_t)__builtin_ctzll(bit) + 1u;
            if (slot > t->top) {
                __atomic_store_n(&t->top, slot, __ATOMIC_RELEASE);
            }
            return slot;
        }
    }
    return 0;
}

bool o2n_slottab_add(O2nSlotTab *t, O2nSlotBlock *b)
{
    if (t->blocks == O2N_SLOTTAB_BLOCKS) {
        return false;
    }
    __atomic_store_n(&t->block[t->blocks], b, __ATOMIC_RELEASE);
    __atomic_store_n(&t->blocks, t->blocks + 1u, __ATOMIC_RELEASE);
    return true;
}

void o2n_slottab_give(O2nSlotTab *t, uint32_t slot)
{
    const uint32_t i = slot - 1u, bi = i / O2N_SLOTTAB_BLOCK;
    if (i >= O2N_SLOTTAB_MAX || bi >= t->blocks) {
        return;
    }
    O2nSlotBlock *b = t->block[bi];
    const uint32_t w = i % O2N_SLOTTAB_BLOCK / 64u;
    const uint64_t bit = 1ull << (i % 64u);
    if (!(__atomic_load_n(&b->map[USED][w], __ATOMIC_RELAXED) & bit)) {
        return;
    }
    for (uint32_t m = 0; m <= USED; m++) {
        __atomic_fetch_and(&b->map[m][w], ~bit, __ATOMIC_RELEASE);
    }
    b->n--;
    __atomic_store_n(&t->n, t->n - 1u, __ATOMIC_RELAXED);
    if (bi < t->from) {
        t->from = bi;
    }
    if (slot != t->top) {
        return;
    }
    /* The next lower taken slot. */
    uint32_t top = 0;
    for (uint32_t k = bi + 1u; k > 0 && !top; k--) {
        const O2nSlotBlock *c = t->block[k - 1u];
        for (uint32_t v = WORDS; c->n && v > 0 && !top; v--) {
            const uint64_t x = __atomic_load_n(&c->map[USED][v - 1u], __ATOMIC_RELAXED);
            if (x) {
                top = (k - 1u) * O2N_SLOTTAB_BLOCK + v * 64u - (uint32_t)__builtin_clzll(x);
            }
        }
    }
    __atomic_store_n(&t->top, top, __ATOMIC_RELEASE);
}

void o2n_slottab_mark(O2nSlotTab *t, uint32_t slot, uint32_t m)
{
    const uint32_t i = slot - 1u;
    O2nSlotBlock *b = i < O2N_SLOTTAB_MAX ? block_at(t, i / O2N_SLOTTAB_BLOCK) : NULL;
    if (b && m < O2N_SLOTTAB_MARKS) {
        __atomic_fetch_or(&b->map[m][i % O2N_SLOTTAB_BLOCK / 64u], 1ull << (i % 64u),
                          __ATOMIC_RELEASE);
    }
}

uint32_t o2n_slottab_next(const O2nSlotTab *t, uint32_t after, uint32_t m)
{
    const uint32_t top = o2n_slottab_top(t);
    for (uint32_t i = after; i < top;) { /* slot i + 1 */
        const O2nSlotBlock *b = block_at(t, i / O2N_SLOTTAB_BLOCK);
        if (!b) {
            return 0;
        }
        const uint64_t x =
            __atomic_load_n(&b->map[m][i % O2N_SLOTTAB_BLOCK / 64u], __ATOMIC_ACQUIRE) >> (i % 64u);
        if (x) {
            return i + (uint32_t)__builtin_ctzll(x) + 1u;
        }
        i += 64u - i % 64u;
    }
    return 0;
}
