#pragma once

/*
 * How finely the scene is shaded, from frame to frame (nvn_dk.c half_set):
 * whole (a pixel shader run for each pixel), half (one for two pixels) or a
 * quarter (one for four). Edges and depth are of the whole size at each.
 *
 * A frame fits its budget when its GPU time and the part of a frame the GPU
 * does nothing for it (the generated picture, the way from one frame to the
 * next) fit in it together. A few frames over the budget: one level coarser
 * at once. Finer only after a longer run of frames that would fit at the
 * finer level too, by what the change between the two last cost; and later
 * and later when that turns out wrong, so the picture does not go back and
 * forth.
 *
 * Pure and host-tested; the service thread calls it at each present.
 */

#include <stdbool.h>
#include <stdint.h>

#define O2N_DETAIL_LEVELS 3u /* 0 whole, 1 half, 2 a quarter */

typedef struct {
    uint32_t level;        /* now */
    uint32_t best, worst;  /* the levels it may choose */
    uint32_t budget_us;
    uint32_t rest_us;      /* a frame's part besides its GPU time */
    /* GPU time at level i against that at i + 1, in 1/256. */
    uint32_t ratio[O2N_DETAIL_LEVELS - 1];
    uint32_t avg_us;       /* the GPU time lately, at this level */
    uint32_t seen;         /* frames of this level timed since the change */
    uint32_t under;        /* of those, how many in a row would fit one level finer */
    uint32_t need[O2N_DETAIL_LEVELS - 1]; /* how many it takes to go to level i */
    uint32_t was_us;       /* the GPU time before the last change */
    bool finer;            /* the last change was to a finer level */
    uint32_t changes[2];   /* to a coarser, to a finer level */
} O2nDetail;

void o2n_detail_init(O2nDetail *d, uint32_t best, uint32_t worst, uint32_t budget_us,
                     uint32_t rest_us);

/* A frame timed: the level it was drawn at, its GPU time, and its time from
   present to present less what waited for nothing of the frame's (0: not
   known). Frames in order; those of an older level only teach the rest.
   Returns the level for the frames from now on. */
uint32_t o2n_detail_note(O2nDetail *d, uint32_t level, uint32_t gpu_us, uint32_t took_us);
