#pragma once
/*
 * memory_game_budget_mib (game.ini): how much free memory the game is told
 * of, once it maps memory itself.
 *
 * Games may keep resources they no longer use until little memory is free.
 * Zelda: Ocarina of Time's resource system drops them while its virtual
 * address memory has less than 128 MiB left, which is the process's total
 * less its used memory, asked each time. With lazy memory the totals are
 * those of a Switch 2, and what the runtime compresses or gives back counts
 * as free there, so that never came: the game kept old scenes until the real
 * memory was gone. With a budget, the free memory told is at most what the
 * budget leaves over what the game maps itself (MapPhysicalMemory, gate.h
 * O2nGatePhys). Nothing is refused: above the budget the answer is 0 free,
 * and maps go on as before.
 */
#include <stdint.h>

/* Below this much mapped by the game itself the answers stay as they are: it
   sizes its heaps from them first. */
#define O2N_BUDGET_FROM (256ull << 20)

/* The used memory to answer, for a total and the used memory without a budget,
   with own bytes mapped by the game itself. budget 0: no budget. */
static inline uint64_t o2n_budget_used(uint64_t total, uint64_t used, uint64_t own,
                                       uint64_t budget)
{
    if (!budget || own < O2N_BUDGET_FROM || used >= total) {
        return used;
    }
    const uint64_t left = budget > own ? budget - own : 0;
    return total - used > left ? total - left : used;
}
