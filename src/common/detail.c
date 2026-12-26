/* How finely the scene is shaded (o2n/detail.h). */

#include "o2n/detail.h"

#include <string.h>

/* In percent of the budget: over it is over; to go finer a frame has to stay
   under this at the finer level. */
#define FINER_AT 92u
#define FINER_AT_WHOLE 86u /* to the whole detail: it is a bonus, not worth a late frame */
#define NEED_MIN 45u       /* frames in a row for a finer level: 1.5 s at 30 fps */
#define NEED_MAX 720u
#define STAYED 240u        /* a finer level kept this long was right */
#define LEARN_AT 6u        /* frames after a change that say what it cost */
#define REST_MIN 2500u
#define REST_MAX 8000u
#define RATIO_MIN 264u     /* 1.03 */
#define RATIO_MAX 448u     /* 1.75 */

static uint32_t clamp(uint32_t v, uint32_t lo, uint32_t hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

void o2n_detail_init(O2nDetail *d, uint32_t best, uint32_t worst, uint32_t budget_us,
                     uint32_t rest_us)
{
    memset(d, 0, sizeof(*d));
    d->best = best;
    d->worst = worst < best ? best : worst;
    d->level = best > 1 ? best : worst < 1 ? worst : 1;
    d->budget_us = budget_us;
    d->rest_us = clamp(rest_us, REST_MIN, REST_MAX);
    d->ratio[0] = 358; /* 1.4: the whole scene against half of it */
    d->ratio[1] = 320; /* 1.25 */
    d->need[0] = 2 * NEED_MIN;
    d->need[1] = NEED_MIN;
}

static void change(O2nDetail *d, uint32_t to)
{
    d->finer = to < d->level;
    d->changes[d->finer]++;
    d->was_us = d->avg_us;
    d->level = to;
    d->seen = d->under = 0;
}

uint32_t o2n_detail_note(O2nDetail *d, uint32_t level, uint32_t gpu_us, uint32_t took_us)
{
    if (!gpu_us || !d->budget_us || gpu_us > 3 * d->budget_us || took_us > 3 * d->budget_us) {
        return d->level; /* nothing timed, or a load */
    }
    /* What a late frame took besides its GPU time. A frame on time waited
       for the display: nothing to learn. A frame the CPU held up looks the
       same as a long rest: at most REST_MAX is believed. */
    if (took_us > d->budget_us + d->budget_us / 40 && took_us > gpu_us) {
        const uint32_t rest = clamp(took_us - gpu_us, REST_MIN, REST_MAX);
        d->rest_us = (15 * d->rest_us + rest + 8) / 16;
    }
    if (level != d->level) {
        return d->level; /* drawn before the last change */
    }
    d->seen++;
    d->avg_us = d->seen == 1 ? gpu_us : (2 * d->avg_us + gpu_us + 1) / 3;
    if (d->seen == LEARN_AT && d->was_us) {
        /* What the change made of the GPU time; the scene goes on meanwhile,
           so it counts for a third. */
        const uint32_t at = d->finer ? level : level - 1;
        const uint32_t fine = d->finer ? d->avg_us : d->was_us;
        const uint32_t coarse = d->finer ? d->was_us : d->avg_us;
        const uint32_t r = clamp((uint32_t)((uint64_t)fine * 256u / coarse), RATIO_MIN, RATIO_MAX);
        d->ratio[at] = (2 * d->ratio[at] + r + 1) / 3;
    }
    if (d->finer && d->seen == STAYED) {
        d->need[level] = level ? NEED_MIN : 2 * NEED_MIN;
    }
    if (level < d->worst && d->seen >= 3 && d->avg_us + d->rest_us > d->budget_us) {
        if (d->finer && d->seen < STAYED) {
            /* It was finer for a short time only: wait longer before the next try. */
            d->need[level] = clamp(2 * d->need[level], NEED_MIN, NEED_MAX);
        }
        change(d, level + 1);
        return d->level;
    }
    if (level > d->best) {
        const uint32_t to = level - 1;
        const uint32_t fine = (uint32_t)((uint64_t)d->avg_us * d->ratio[to] / 256u);
        const uint32_t max = (uint32_t)((uint64_t)d->budget_us * (to ? FINER_AT : FINER_AT_WHOLE) / 100u);
        d->under = fine + d->rest_us < max ? d->under + 1 : 0;
        if (d->under >= d->need[to]) {
            change(d, to);
        }
    }
    return d->level;
}
