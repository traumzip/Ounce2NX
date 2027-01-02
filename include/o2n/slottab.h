/*
 * A table of numbered slots that grows by blocks: which slots are taken, the
 * lowest free one, and the taken ones in order, without reading the entries.
 *
 * nvn.c keeps the game's memory pools in one. The game decides how many it
 * holds at once, so the table grows with them: the caller makes another block
 * (o2n_slottab_add) when every slot is taken, and only a block that cannot be
 * made refuses the game a pool. The entries lie behind each block's header
 * (o2n_slottab_entry), never move and are never freed, so a pointer to one
 * and a walk over the table stay valid on threads that hold no lock.
 *
 * Each slot has O2N_SLOTTAB_MARKS marks of the caller's: a walk over the
 * marked slots alone (o2n_slottab_next) reads one word for every 64 slots.
 *
 * o2n_slottab_take, _add and _give: one lock of the caller's around them. The
 * rest: any thread, no lock. Portable: tested on the host.
 */
#ifndef O2N_SLOTTAB_H
#define O2N_SLOTTAB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define O2N_SLOTTAB_BLOCK 1024u /* slots in a block, a multiple of 64 */
/* Blocks at most: 2,097,152 slots. A memory pool needs 4 KiB of the game's
   memory at least, so that many would need 8 GiB for the pools alone, all the
   memory the largest Switch 1 has: memory runs out first. */
#define O2N_SLOTTAB_BLOCKS 2048u
#define O2N_SLOTTAB_MAX (O2N_SLOTTAB_BLOCKS * O2N_SLOTTAB_BLOCK)
#define O2N_SLOTTAB_MARKS 3u
#define O2N_SLOTTAB_USED O2N_SLOTTAB_MARKS /* o2n_slottab_next: every taken slot */

typedef struct {
    _Alignas(64) uint64_t map[O2N_SLOTTAB_MARKS + 1u][O2N_SLOTTAB_BLOCK / 64u]; /* marks, taken */
    uint32_t n; /* taken slots */
} O2nSlotBlock;

typedef struct {
    O2nSlotBlock *block[O2N_SLOTTAB_BLOCKS]; /* the first `blocks` of them are there */
    uint32_t blocks;
    uint32_t from; /* every block below this one is full */
    uint32_t top;  /* the highest taken slot, 0: none */
    uint32_t n;    /* taken slots */
    uint32_t most; /* the most taken at once */
} O2nSlotTab;

/* The bytes of a block whose entries take size bytes each. */
static inline size_t o2n_slottab_bytes(size_t size)
{
    return sizeof(O2nSlotBlock) + O2N_SLOTTAB_BLOCK * size;
}

/* The entry (size bytes) of a slot, from 1; NULL for 0 and past the blocks. */
static inline void *o2n_slottab_entry(const O2nSlotTab *t, uint32_t slot, size_t size)
{
    const uint32_t i = slot - 1u;
    if (i >= O2N_SLOTTAB_MAX) {
        return NULL;
    }
    /* No acquire: every read through b depends on its address, and the block
       was zeroed before it was published. */
    O2nSlotBlock *b = __atomic_load_n(&t->block[i / O2N_SLOTTAB_BLOCK], __ATOMIC_RELAXED);
    return b ? (uint8_t *)(b + 1) + (size_t)(i % O2N_SLOTTAB_BLOCK) * size : NULL;
}

/* Any thread may read blocks, n and most as they are (atomic loads). */

/* The highest taken slot: no taken slot lies above it. */
static inline uint32_t o2n_slottab_top(const O2nSlotTab *t)
{
    return __atomic_load_n(&t->top, __ATOMIC_ACQUIRE);
}

/* Takes the lowest free slot, its marks cleared; 0 when every block is full:
   the caller adds one and asks again. */
uint32_t o2n_slottab_take(O2nSlotTab *t);
/* A new block, zeroed, o2n_slottab_bytes long and 64-byte aligned. False when
   the table has O2N_SLOTTAB_BLOCKS already: the block stays the caller's. */
bool o2n_slottab_add(O2nSlotTab *t, O2nSlotBlock *b);
/* A taken slot is free again. */
void o2n_slottab_give(O2nSlotTab *t, uint32_t slot);
/* Mark m (below O2N_SLOTTAB_MARKS) of a taken slot. */
void o2n_slottab_mark(O2nSlotTab *t, uint32_t slot, uint32_t m);
/* The next slot after `after` (0: the first) with mark m, or taken at all
   (O2N_SLOTTAB_USED); 0 when there is none. A slot taken or given meanwhile
   may be seen or not; every other one is seen once, in order. */
uint32_t o2n_slottab_next(const O2nSlotTab *t, uint32_t after, uint32_t m);

#endif
