/* Simpler shapes for small plants.

   A plant is a bunch of cards, pieces of a few triangles that share no
   vertex. The cards are put in the order in which they add most to its
   outline, seen from eight sides, for the vertices they take: the first few
   make a plant a dozen pixels wide look as all of them do. The simpler
   shapes are the start of one list, on the game's own vertices.

   Plain C without the console's headers. */
#pragma once

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define O2N_LEAF_IDX 1536u /* indices */
#define O2N_LEAF_VTX 1024u
#define O2N_LEAF_CARDS 128u
#define O2N_LEAF_N 24u /* the pictures it is seen in: N x N, WORDS words */
#define O2N_LEAF_WORDS 9u
#define O2N_LEAF_DIRS 8u
#define O2N_LEAF_MARKS 3u
/* Shares of the outline, in percent, at which the simpler shapes end. */
static const uint8_t k_o2n_leaf_share[O2N_LEAF_MARKS] = {90, 80, 65};

typedef struct O2nLeaf {
    float p[O2N_LEAF_VTX][3];
    uint16_t card[O2N_LEAF_VTX]; /* a vertex's card, by way of others */
    uint16_t of[O2N_LEAF_IDX / 3]; /* a triangle's card */
    uint16_t root[O2N_LEAF_CARDS], verts[O2N_LEAF_CARDS];
    uint64_t m[O2N_LEAF_CARDS][O2N_LEAF_DIRS][O2N_LEAF_WORDS];
    uint64_t cur[O2N_LEAF_DIRS][O2N_LEAF_WORDS];
    bool done[O2N_LEAF_CARDS], seen[O2N_LEAF_VTX];
} O2nLeaf;

static inline uint16_t o2n_leaf_root(O2nLeaf *l, uint16_t v)
{
    while (l->card[v] != v) {
        l->card[v] = l->card[l->card[v]];
        v = l->card[v];
    }
    return v;
}

static inline void o2n_leaf_draw(uint64_t *m, const float s[3][2])
{
    const float a = (s[1][0] - s[0][0]) * (s[2][1] - s[0][1]) -
                    (s[2][0] - s[0][0]) * (s[1][1] - s[0][1]);
    if (!(fabsf(a) > 1e-9f)) {
        return;
    }
    const float n = (float)(O2N_LEAF_N - 1), ia = 1.0f / a;
    const uint32_t x0 = (uint32_t)fmaxf(0.0f, fminf(s[0][0], fminf(s[1][0], s[2][0])));
    const uint32_t y0 = (uint32_t)fmaxf(0.0f, fminf(s[0][1], fminf(s[1][1], s[2][1])));
    const uint32_t x1 = (uint32_t)fmaxf(0.0f, fminf(n, fmaxf(s[0][0], fmaxf(s[1][0], s[2][0]))));
    const uint32_t y1 = (uint32_t)fmaxf(0.0f, fminf(n, fmaxf(s[0][1], fmaxf(s[1][1], s[2][1]))));
    for (uint32_t y = y0; y <= y1; y++) {
        for (uint32_t x = x0; x <= x1; x++) {
            const float px = (float)x + 0.5f, py = (float)y + 0.5f;
            const float u = ((s[1][0] - px) * (s[2][1] - py) - (s[2][0] - px) * (s[1][1] - py)) * ia;
            const float v = ((s[2][0] - px) * (s[0][1] - py) - (s[0][0] - px) * (s[2][1] - py)) * ia;
            if (u >= 0.0f && v >= 0.0f && u + v <= 1.0f) {
                const uint32_t b = y * O2N_LEAF_N + x;
                m[b >> 6] |= 1ull << (b & 63u);
            }
        }
    }
}

/* Orders the n indices ix of a triangle list over the nv points l->p: out
   gets all of them, card by card, end[] where each simpler shape stops.
   False when it is not a bunch of cards or none is simpler. */
static inline bool o2n_leaf_cut(O2nLeaf *l, const uint16_t *ix, uint32_t n, uint32_t nv,
                                uint16_t *out, uint16_t end[O2N_LEAF_MARKS])
{
    if (n < 12 || n % 3 || n > O2N_LEAF_IDX || nv > O2N_LEAF_VTX) {
        return false;
    }
    float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
    for (uint32_t i = 0; i < nv; i++) {
        l->card[i] = (uint16_t)i;
        l->seen[i] = false;
    }
    for (uint32_t i = 0; i < n; i++) {
        if (ix[i] >= nv) {
            return false;
        }
        const float *p = l->p[ix[i]];
        for (uint32_t k = 0; k < 3; k++) {
            if (!(fabsf(p[k]) < 1e5f)) {
                return false;
            }
            lo[k] = p[k] < lo[k] ? p[k] : lo[k];
            hi[k] = p[k] > hi[k] ? p[k] : hi[k];
        }
    }
    for (uint32_t i = 0; i < n; i += 3) {
        const uint16_t r = o2n_leaf_root(l, ix[i]);
        l->card[o2n_leaf_root(l, ix[i + 1])] = r;
        l->card[o2n_leaf_root(l, ix[i + 2])] = r;
    }
    uint32_t cards = 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint16_t r = o2n_leaf_root(l, ix[i]);
        uint32_t c = 0;
        while (c < cards && l->root[c] != r) {
            c++;
        }
        if (c == cards) {
            if (cards == O2N_LEAF_CARDS) {
                return false;
            }
            l->root[cards] = r;
            l->verts[cards] = 0;
            l->done[cards++] = false;
        }
        if (!l->seen[ix[i]]) {
            l->seen[ix[i]] = true;
            l->verts[c]++;
        }
        l->of[i / 3] = (uint16_t)c;
    }
    if (cards < 4) {
        return false;
    }
    float c0[3], r2 = 0.0f;
    for (uint32_t k = 0; k < 3; k++) {
        c0[k] = 0.5f * (lo[k] + hi[k]);
        r2 += 0.25f * (hi[k] - lo[k]) * (hi[k] - lo[k]);
    }
    if (!(r2 > 1e-8f)) {
        return false;
    }
    const float half = 0.5f * (float)O2N_LEAF_N, sc = half / sqrtf(r2);
    memset(l->m, 0, sizeof(l->m[0]) * cards);
    memset(l->cur, 0, sizeof(l->cur));
    for (uint32_t d = 0; d < O2N_LEAF_DIRS; d++) {
        /* Six from a little above, two from high up. */
        const float az = d < 6 ? (float)d * 1.0471976f : 0.5f + (float)(d - 6) * 1.5707963f;
        const float el = d < 6 ? 0.3f : 0.9f;
        const float ca = cosf(az), sa = sinf(az), ce = cosf(el), se = sinf(el);
        for (uint32_t i = 0; i < n; i += 3) {
            float s[3][2];
            for (uint32_t k = 0; k < 3; k++) {
                const float *p = l->p[ix[i + k]];
                const float x = p[0] - c0[0], y = p[1] - c0[1], z = p[2] - c0[2];
                s[k][0] = (ca * x + sa * z) * sc + half;
                s[k][1] = (ce * y + se * (ca * z - sa * x)) * sc + half;
            }
            o2n_leaf_draw(l->m[l->of[i / 3]][d], s);
        }
    }
    uint32_t all = 0, have = 0, at = 0, mark = 0;
    for (uint32_t d = 0; d < O2N_LEAF_DIRS; d++) {
        for (uint32_t w = 0; w < O2N_LEAF_WORDS; w++) {
            uint64_t v = 0;
            for (uint32_t c = 0; c < cards; c++) {
                v |= l->m[c][d][w];
            }
            all += (uint32_t)__builtin_popcountll(v);
        }
    }
    uint16_t ends[O2N_LEAF_MARKS] = {0}; /* the least share first */
    for (uint32_t t = 0; t < cards; t++) {
        uint32_t best = cards, add = 0;
        for (uint32_t c = 0; c < cards; c++) {
            if (l->done[c]) {
                continue;
            }
            uint32_t g = 0;
            for (uint32_t d = 0; d < O2N_LEAF_DIRS; d++) {
                for (uint32_t w = 0; w < O2N_LEAF_WORDS; w++) {
                    g += (uint32_t)__builtin_popcountll(l->m[c][d][w] & ~l->cur[d][w]);
                }
            }
            if (best == cards || g * l->verts[best] > add * l->verts[c]) {
                best = c;
                add = g;
            }
        }
        l->done[best] = true;
        have += add;
        for (uint32_t d = 0; d < O2N_LEAF_DIRS; d++) {
            for (uint32_t w = 0; w < O2N_LEAF_WORDS; w++) {
                l->cur[d][w] |= l->m[best][d][w];
            }
        }
        for (uint32_t i = 0; i < n; i += 3) {
            if (l->of[i / 3] == best) {
                memcpy(out + at, ix + i, 6);
                at += 3;
            }
        }
        while (mark < O2N_LEAF_MARKS &&
               have * 100u >= all * k_o2n_leaf_share[O2N_LEAF_MARKS - 1u - mark]) {
            ends[mark++] = (uint16_t)at;
        }
    }
    for (uint32_t i = 0; i < O2N_LEAF_MARKS; i++) {
        end[i] = ends[O2N_LEAF_MARKS - 1u - i];
    }
    return all && at == n && end[1] < n;
}
