/*
 * Which compute dispatches of a slowly changing effect are left out
 * (nvn_dk.c, gpu_flow_half).
 *
 * Some games make a map every frame in two parts: a few dispatches that make
 * something never seen itself and that changes slowly (Zelda: Ocarina of
 * Time's low mist: the velocity the mist moves with, in five passes), then
 * the dispatches that make what draws read from it (the mist itself, moved
 * along that velocity with this frame's camera). The first part can be made
 * in every other frame, or in one of four, and the rest still in every one.
 *
 * The profile lists the first part's compute shaders, in the order the game
 * dispatches them (gpu_flow_half_shaders). The choice is made at the first of
 * them and holds for the ones after it, which must come in their order on the
 * same queue; anything else runs as the game recorded it. A round is left out
 * only in the frames right after one that ran, so a map that has just been
 * made never starts without one. Portable: tested on the host
 * (tests/flow_half.c).
 */
#ifndef O2N_FLOWHALF_H
#define O2N_FLOWHALF_H

#include <stdbool.h>
#include <stdint.h>

#define O2N_FLOW_HALF_MAX 8u

typedef struct {
    uint64_t keys[O2N_FLOW_HALF_MAX]; /* the round's shaders, in order */
    uint32_t n;
    uint32_t every; /* one round of this many runs; 0 and 1 count as 2 */
    bool ran;       /* a round ran, the last at present `at` */
    uint32_t since; /* rounds left out since it */
    bool skip;      /* this round is left out */
    uint32_t next;  /* the step of this round that comes next, 0: none is open */
    uint32_t queue;
    uint64_t at;
    uint64_t rounds, left; /* since the last summary */
} O2nFlowHalf;

/* The dispatch's place in a round, 1 to n; 0: another shader. */
static inline uint32_t o2n_flow_step(const O2nFlowHalf *f, uint64_t key)
{
    for (uint32_t i = 0; i < f->n; i++) {
        if (f->keys[i] == key) {
            return i + 1;
        }
    }
    return 0;
}

/* Whether the dispatch of shader key on that queue is left out. */
static inline bool o2n_flow_skip(O2nFlowHalf *f, uint64_t key, uint32_t queue, uint64_t present)
{
    const uint32_t step = o2n_flow_step(f, key);
    if (!step) {
        return false;
    }
    if (step == 1) {
        /* What a round made more than `every` presents ago is not used
           again: after a pause (a scene's load) the next round runs. */
        const uint32_t every = f->every > 2u ? f->every : 2u;
        f->skip = f->ran && f->since + 1u < every && present >= f->at && present - f->at <= every;
        f->since = f->skip ? f->since + 1u : 0;
        if (!f->skip) {
            f->ran = true;
            f->at = present;
        }
        f->queue = queue;
        f->next = f->n > 1 ? 2 : 0;
        f->rounds++;
        f->left += f->skip;
        return f->skip;
    }
    if (step != f->next || queue != f->queue) {
        f->next = 0; /* not the round this knows: it runs */
        return false;
    }
    f->next = step < f->n ? step + 1 : 0;
    return f->skip;
}

#endif
