/* Which objects the last finished depth buffer hides (gpu_occlusion).

   The depth buffer of a frame already drawn, reduced to the farthest depth
   of each 8x8 tile, and the matrices it was drawn with. An object's box is
   put where that frame would have drawn it: it is hidden when even its
   nearest corner is farther than every tile it covers, the tiles around
   them included. A second question asks the same with a margin in pixels
   instead of whole tiles: as far as the nearest thing around the object can
   have moved in the picture since (o2n_oc_behind_px). Either answer will do.
   Whatever cannot be told (a box across the near plane or over the picture's
   edge) counts as seen.

   Plain C without the console's headers. */
#pragma once

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#ifdef __aarch64__
#include <arm_neon.h>
#endif

#define O2N_OC_TILE 8u
#define O2N_OC_W 240u /* tiles: up to 1920x1088 */
#define O2N_OC_H 136u
#define O2N_OC_LEVELS 4u
#define O2N_OC_CELL 8u /* tiles across a cell of near */
#define O2N_OC_NW (O2N_OC_W / O2N_OC_CELL)
#define O2N_OC_NH (O2N_OC_H / O2N_OC_CELL)
#define O2N_OC_PX 1.5f /* pixels: the second question's margin for what stands still */

typedef struct O2nOcclMap {
    uint32_t w, h, tw, th; /* picture, tiles */
    float m[4][4];         /* world to clip, rows, of that frame */
    bool minus_w;          /* clip z from -w to w, not 0 to w */
    bool top_down;         /* the first row is the picture's top (clip y = w) */
    float far[O2N_OC_LEVELS][O2N_OC_W * O2N_OC_H]; /* each level half the last */
    /* The nearest depth of each cell, and what makes a margin of it
       (o2n_oc_scale): 1 / w is (depth - za) * zi, a unit at w = 1 is fpx
       pixels. zi 0: not known, the second question is not asked. */
    uint32_t nw, nh;
    float za, zi, fpx;
    float near[O2N_OC_NW * O2N_OC_NH + 3u]; /* four are read at once (o2n_oc_nearest4) */
} O2nOcclMap;

typedef struct O2nOcclBox {
    float lo[3], hi[3];
} O2nOcclBox;

/* rows p[4][4] x v[3][4] (v's fourth row is 0 0 0 1) */
static inline void o2n_oc_mul(float o[4][4], const float *p, const float *v)
{
    for (uint32_t r = 0; r < 4; r++) {
        for (uint32_t c = 0; c < 4; c++) {
            o[r][c] = p[4 * r] * v[c] + p[4 * r + 1] * v[4 + c] + p[4 * r + 2] * v[8 + c] +
                      (c == 3 ? p[4 * r + 3] : 0.0f);
        }
    }
}

/* The first level and the cells from the depth buffer d (rows of w floats). */
static inline void o2n_oc_tiles(O2nOcclMap *o, const float *d, uint32_t w, uint32_t h)
{
    o->w = w;
    o->h = h;
    o->tw = (w + O2N_OC_TILE - 1) / O2N_OC_TILE;
    o->th = (h + O2N_OC_TILE - 1) / O2N_OC_TILE;
    o->nw = (o->tw + O2N_OC_CELL - 1) / O2N_OC_CELL;
    o->nh = (o->th + O2N_OC_CELL - 1) / O2N_OC_CELL;
    o->zi = 0.0f;
    const uint32_t whole = w / O2N_OC_TILE;
    for (uint32_t i = 0; i < o->nw * o->nh; i++) {
        o->near[i] = 1.0f;
    }
    for (uint32_t ty = 0; ty < o->th; ty++) {
        float *out = o->far[0] + ty * o->tw, *cell = o->near + ty / O2N_OC_CELL * o->nw;
        const uint32_t y1 = (ty + 1) * O2N_OC_TILE < h ? (ty + 1) * O2N_OC_TILE : h;
        for (uint32_t x = 0; x < o->tw; x++) {
            out[x] = 0.0f;
        }
        for (uint32_t y = ty * O2N_OC_TILE; y < y1; y++) {
            const float *r = d + (size_t)y * w;
#ifdef __aarch64__
            for (uint32_t x = 0; x < whole;) {
                float32x4_t least = vdupq_n_f32(1.0f);
                const uint32_t c = x / O2N_OC_CELL;
                const uint32_t x1 = x + O2N_OC_CELL < whole ? x + O2N_OC_CELL : whole;
                for (; x < x1; x++, r += O2N_OC_TILE) {
                    const float32x4_t p = vld1q_f32(r), q = vld1q_f32(r + 4);
                    const float m = vmaxvq_f32(vmaxq_f32(p, q));
                    least = vminq_f32(least, vminq_f32(p, q));
                    out[x] = m > out[x] ? m : out[x];
                }
                const float n = vminvq_f32(least);
                cell[c] = n < cell[c] ? n : cell[c];
            }
#else
            for (uint32_t x = 0; x < whole; x++, r += O2N_OC_TILE) {
                float *n = cell + x / O2N_OC_CELL;
                for (uint32_t i = 0; i < O2N_OC_TILE; i++) {
                    out[x] = r[i] > out[x] ? r[i] : out[x];
                    *n = r[i] < *n ? r[i] : *n;
                }
            }
#endif
            for (uint32_t x = whole * O2N_OC_TILE; x < w; x++, r++) {
                float *n = cell + whole / O2N_OC_CELL;
                out[whole] = *r > out[whole] ? *r : out[whole];
                *n = *r < *n ? *r : *n;
            }
        }
    }
}

/* The levels above the first from it. */
static inline void o2n_oc_levels(O2nOcclMap *o)
{
    for (uint32_t l = 1, w = o->tw, h = o->th; l < O2N_OC_LEVELS; l++) {
        const float *s = o->far[l - 1];
        float *d = o->far[l];
        const uint32_t nw = (w + 1) / 2, nh = (h + 1) / 2;
        for (uint32_t y = 0; y < nh; y++) {
            for (uint32_t x = 0; x < nw; x++) {
                const uint32_t x1 = 2 * x + 1 < w ? 2 * x + 1 : 2 * x;
                const uint32_t y1 = 2 * y + 1 < h ? 2 * y + 1 : 2 * y;
                const float a = fmaxf(s[2 * y * w + 2 * x], s[2 * y * w + x1]);
                const float b = fmaxf(s[y1 * w + 2 * x], s[y1 * w + x1]);
                d[y * nw + x] = fmaxf(a, b);
            }
        }
        w = nw;
        h = nh;
    }
}

/* What the second question needs of m and minus_w (both set before): depth
   and distance. z is za * w + b along the view's axis. */
static inline void o2n_oc_scale(O2nOcclMap *o)
{
    const float *z = o->m[2], *w = o->m[3], *y = o->m[1];
    const float ww = w[0] * w[0] + w[1] * w[1] + w[2] * w[2];
    const float zz = z[0] * z[0] + z[1] * z[1] + z[2] * z[2];
    const float zw = z[0] * w[0] + z[1] * w[1] + z[2] * w[2];
    o->zi = 0.0f;
    if (!(ww > 1e-12f) || !(zw * zw > 0.999f * zz * ww)) {
        return; /* no camera of the usual kind */
    }
    float a = zw / ww, b = z[3] - a * w[3];
    if (o->minus_w) {
        a = 0.5f * a + 0.5f;
        b *= 0.5f;
    }
    if (b < -1e-6f) { /* farther is more */
        o->za = a;
        o->zi = 1.0f / b;
        o->fpx = 0.5f * (float)o->h * sqrtf(y[0] * y[0] + y[1] * y[1] + y[2] * y[2]);
    }
}

/* The box of n points of three floats, stride bytes apart. */
static inline bool o2n_oc_box(O2nOcclBox *b, const uint8_t *p, uint32_t stride, uint32_t n)
{
    if (!n) {
        return false;
    }
    float v[3];
    memcpy(v, p, 12);
    memcpy(b->lo, v, 12);
    memcpy(b->hi, v, 12);
    for (uint32_t i = 1; i < n; i++) {
        memcpy(v, p + (size_t)i * stride, 12);
        for (uint32_t k = 0; k < 3; k++) {
            b->lo[k] = v[k] < b->lo[k] ? v[k] : b->lo[k];
            b->hi[k] = v[k] > b->hi[k] ? v[k] : b->hi[k];
        }
    }
    for (uint32_t k = 0; k < 3; k++) {
        if (!(b->hi[k] - b->lo[k] < 1e6f)) {
            return false; /* not positions, or not a number */
        }
    }
    return true;
}

/* Is the box, placed by t and grown as in o2n_oc_hidden, outside the picture
   that m (world to clip) makes: all of it past one side or behind? */
static inline bool o2n_oc_outside(const float m[4][4], const O2nOcclBox *b, const float *t,
                                  float grow, float pad)
{
    float wc[3], e[3];
    for (uint32_t k = 0; k < 3; k++) {
        e[k] = 0.5f * (b->hi[k] - b->lo[k]) * (1.0f + grow);
    }
    for (uint32_t r = 0; r < 3; r++) {
        wc[r] = 0.5f * (t[4 * r] * (b->lo[0] + b->hi[0]) + t[4 * r + 1] * (b->lo[1] + b->hi[1]) +
                        t[4 * r + 2] * (b->lo[2] + b->hi[2])) + t[4 * r + 3];
    }
    for (uint32_t s = 0; s < 5; s++) {
        /* w + x, w - x, w + y, w - y, w: below 0 everywhere is outside. */
        const float *a = m[s < 2 ? 0 : 1], g = s == 4 ? 0.0f : s & 1 ? -1.0f : 1.0f;
        float p[4], far;
        for (uint32_t k = 0; k < 4; k++) {
            p[k] = m[3][k] + g * a[k];
        }
        far = p[0] * wc[0] + p[1] * wc[1] + p[2] * wc[2] + p[3];
        for (uint32_t k = 0; k < 3; k++) {
            far += e[k] * fabsf(p[0] * t[k] + p[1] * t[4 + k] + p[2] * t[8 + k]);
        }
        far += pad * (fabsf(p[0]) + fabsf(p[1]) + fabsf(p[2]));
        if (far < 0.0f) {
            return true;
        }
    }
    return false;
}

/* Is everything in the tiles tx0..tx1, ty0..ty1 nearer than z0? */
static inline bool o2n_oc_nearer(const O2nOcclMap *o, int32_t tx0, int32_t ty0, int32_t tx1,
                                 int32_t ty1, float z0)
{
    uint32_t l = 0, w = o->tw;
    while (l + 1 < O2N_OC_LEVELS && (tx1 - tx0 > 5 || ty1 - ty0 > 5)) {
        tx0 >>= 1;
        tx1 >>= 1;
        ty0 >>= 1;
        ty1 >>= 1;
        w = (w + 1) / 2;
        l++;
    }
    for (int32_t y = ty0; y <= ty1; y++) {
        const float *f = o->far[l] + (uint32_t)y * w;
        for (int32_t x = tx0; x <= tx1; x++) {
            if (!(z0 > f[x])) {
                return false;
            }
        }
    }
    return true;
}

/* Is everything in the picture's part x0..x1, y0..y1 (-1 to 1, y down the
   rows) and ring tiles around it nearer than z0? */
static inline bool o2n_oc_behind(const O2nOcclMap *o, float x0, float y0, float x1, float y1,
                                 float z0, uint32_t ring)
{
    const float sx = 0.5f * (float)o->w / (float)O2N_OC_TILE;
    const float sy = 0.5f * (float)o->h / (float)O2N_OC_TILE;
    int32_t tx0 = (int32_t)((x0 + 1.0f) * sx) - (int32_t)ring;
    int32_t tx1 = (int32_t)((x1 + 1.0f) * sx) + (int32_t)ring;
    int32_t ty0 = (int32_t)((y0 + 1.0f) * sy) - (int32_t)ring;
    int32_t ty1 = (int32_t)((y1 + 1.0f) * sy) + (int32_t)ring;
    if (tx0 < 0 || ty0 < 0 || tx1 >= (int32_t)o->tw || ty1 >= (int32_t)o->th) {
        return false;
    }
    return o2n_oc_nearer(o, tx0, ty0, tx1, ty1, z0);
}

/* The same with a margin in pixels: O2N_OC_PX, and as far as the nearest
   thing within a cell of the object goes in the picture when it moves by
   move world units. More than a cell cannot be told. */
static inline bool o2n_oc_behind_px(const O2nOcclMap *o, float x0, float y0, float x1, float y1,
                                    float z0, float move)
{
    const float cell = (float)(O2N_OC_TILE * O2N_OC_CELL);
    const float w = (float)o->w, h = (float)o->h;
    x0 = (x0 + 1.0f) * 0.5f * w;
    x1 = (x1 + 1.0f) * 0.5f * w;
    y0 = (y0 + 1.0f) * 0.5f * h;
    y1 = (y1 + 1.0f) * 0.5f * h;
    if (!(o->zi < 0.0f) || !(x0 > O2N_OC_PX && y0 > O2N_OC_PX && x1 < w && y1 < h)) {
        return false;
    }
    const uint32_t cx0 = x0 > cell ? (uint32_t)((x0 - cell) / cell) : 0;
    const uint32_t cy0 = y0 > cell ? (uint32_t)((y0 - cell) / cell) : 0;
    uint32_t cx1 = (uint32_t)((x1 + cell) / cell), cy1 = (uint32_t)((y1 + cell) / cell);
    cx1 = cx1 < o->nw ? cx1 : o->nw - 1u;
    cy1 = cy1 < o->nh ? cy1 : o->nh - 1u;
    float n = 1.0f;
    for (uint32_t y = cy0; y <= cy1; y++) {
        const float *c = o->near + y * o->nw;
        for (uint32_t x = cx0; x <= cx1; x++) {
            n = c[x] < n ? c[x] : n;
        }
    }
    const float m = O2N_OC_PX + move * o->fpx * (n - o->za) * o->zi;
    if (!(m >= O2N_OC_PX && m <= cell) || !(x0 >= m && y0 >= m && x1 + m < w && y1 + m < h)) {
        return false;
    }
    const float t = 1.0f / (float)O2N_OC_TILE;
    return o2n_oc_nearer(o, (int32_t)((x0 - m) * t), (int32_t)((y0 - m) * t),
                         (int32_t)((x1 + m) * t), (int32_t)((y1 + m) * t), z0);
}

/* Is the box, placed by the 3x4 matrix t (rows) and grown by grow of its
   half size and pad world units, hidden? Tiles around it: ring. */
static inline bool o2n_oc_hidden(const O2nOcclMap *o, const O2nOcclBox *b, const float *t,
                                 float grow, float pad, uint32_t ring)
{
    float c[3], e[3], q[4], ax[3][4];
    for (uint32_t k = 0; k < 3; k++) {
        c[k] = 0.5f * (b->lo[k] + b->hi[k]);
        e[k] = 0.5f * (b->hi[k] - b->lo[k]) * (1.0f + grow);
    }
    float wc[3], wa[3][3];
    for (uint32_t r = 0; r < 3; r++) {
        wc[r] = t[4 * r] * c[0] + t[4 * r + 1] * c[1] + t[4 * r + 2] * c[2] + t[4 * r + 3];
        for (uint32_t k = 0; k < 3; k++) {
            wa[k][r] = t[4 * r + k] * e[k];
        }
    }
    for (uint32_t k = 0; k < 3 && pad > 0.0f; k++) {
        const float l = sqrtf(wa[k][0] * wa[k][0] + wa[k][1] * wa[k][1] + wa[k][2] * wa[k][2]);
        if (l > 1e-6f) {
            const float s = (l + pad) / l;
            wa[k][0] *= s;
            wa[k][1] *= s;
            wa[k][2] *= s;
        }
    }
    for (uint32_t r = 0; r < 4; r++) {
        const float *m = o->m[r];
        q[r] = m[0] * wc[0] + m[1] * wc[1] + m[2] * wc[2] + m[3];
        for (uint32_t k = 0; k < 3; k++) {
            ax[k][r] = m[0] * wa[k][0] + m[1] * wa[k][1] + m[2] * wa[k][2];
        }
    }
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, z0 = 1e9f;
    for (uint32_t i = 0; i < 8; i++) {
        const float a = i & 1 ? 1.0f : -1.0f, d = i & 2 ? 1.0f : -1.0f, f = i & 4 ? 1.0f : -1.0f;
        const float x = q[0] + a * ax[0][0] + d * ax[1][0] + f * ax[2][0];
        const float y = q[1] + a * ax[0][1] + d * ax[1][1] + f * ax[2][1];
        const float z = q[2] + a * ax[0][2] + d * ax[1][2] + f * ax[2][2];
        const float w = q[3] + a * ax[0][3] + d * ax[1][3] + f * ax[2][3];
        if (!(w > 0.05f)) {
            return false;
        }
        const float iw = 1.0f / w;
        x0 = fminf(x0, x * iw);
        x1 = fmaxf(x1, x * iw);
        y0 = fminf(y0, y * iw);
        y1 = fmaxf(y1, y * iw);
        z0 = fminf(z0, z * iw);
    }
    if (!(x0 >= -1.0f && x1 <= 1.0f && y0 >= -1.0f && y1 <= 1.0f)) {
        return false;
    }
    if (o->top_down) {
        const float t0 = -y1;
        y1 = -y0;
        y0 = t0;
    }
    if (o->minus_w) {
        z0 = 0.5f * z0 + 0.5f;
    }
    return o2n_oc_behind(o, x0, y0, x1, y1, z0, ring);
}

/* --- the same two questions, four numbers at a time ----------------------- */

typedef float O2nOcV __attribute__((vector_size(16)));
typedef int32_t O2nOcI __attribute__((vector_size(16)));

/* A world-to-clip matrix by columns, with pad's share of the four side
   planes (w + x, w - x, w + y, w - y) and of w, for one world unit. */
typedef struct O2nOcclCam {
    O2nOcV c[4], pad;
    float pad_w;
} O2nOcclCam;

static inline O2nOcV o2n_oc_all(float f)
{
    return (O2nOcV){f, f, f, f};
}
static inline O2nOcV o2n_oc_abs(O2nOcV v)
{
    return (O2nOcV)((O2nOcI)v & 0x7fffffff);
}
#ifdef __aarch64__
/* The same in one instruction each; what is not a number stays one. */
static inline O2nOcV o2n_oc_min(O2nOcV a, O2nOcV b)
{
    return (O2nOcV)vminq_f32((float32x4_t)a, (float32x4_t)b);
}
static inline O2nOcV o2n_oc_max(O2nOcV a, O2nOcV b)
{
    return (O2nOcV)vmaxq_f32((float32x4_t)a, (float32x4_t)b);
}
static inline float o2n_oc_least(O2nOcV v)
{
    return vminvq_f32((float32x4_t)v);
}
static inline float o2n_oc_most(O2nOcV v)
{
    return vmaxvq_f32((float32x4_t)v);
}
static inline bool o2n_oc_any(O2nOcI v)
{
    return vmaxvq_u32((uint32x4_t)v) != 0;
}
/* 1 / sqrt(v), to some 5 digits */
static inline O2nOcV o2n_oc_rsqrt(O2nOcV v)
{
    const float32x4_t a = (float32x4_t)v, e = vrsqrteq_f32(a);
    return (O2nOcV)vmulq_f32(e, vrsqrtsq_f32(vmulq_f32(a, e), e));
}
#else
static inline bool o2n_oc_any(O2nOcI v)
{
    return (v[0] | v[1] | v[2] | v[3]) != 0;
}
static inline O2nOcV o2n_oc_rsqrt(O2nOcV v)
{
    return (O2nOcV){1.0f / sqrtf(v[0]), 1.0f / sqrtf(v[1]), 1.0f / sqrtf(v[2]),
                    1.0f / sqrtf(v[3])};
}
static inline O2nOcV o2n_oc_min(O2nOcV a, O2nOcV b)
{
    const O2nOcI m = a < b;
    return (O2nOcV)(((O2nOcI)a & m) | ((O2nOcI)b & ~m));
}
static inline O2nOcV o2n_oc_max(O2nOcV a, O2nOcV b)
{
    const O2nOcI m = a > b;
    return (O2nOcV)(((O2nOcI)a & m) | ((O2nOcI)b & ~m));
}
static inline float o2n_oc_least(O2nOcV v)
{
    const float a = v[0] < v[1] ? v[0] : v[1], b = v[2] < v[3] ? v[2] : v[3];
    return a < b ? a : b;
}
static inline float o2n_oc_most(O2nOcV v)
{
    const float a = v[0] > v[1] ? v[0] : v[1], b = v[2] > v[3] ? v[2] : v[3];
    return a > b ? a : b;
}
#endif
/* w + x, w - x, w + y, w - y of a clip vector */
static inline O2nOcV o2n_oc_sides(O2nOcV c)
{
    return (O2nOcV){c[3], c[3], c[3], c[3]} + (O2nOcV){c[0], -c[0], c[1], -c[1]};
}

static inline void o2n_oc_cam(O2nOcclCam *o, const float m[4][4])
{
    o->pad = o2n_oc_all(0.0f);
    o->pad_w = 0.0f;
    for (uint32_t k = 0; k < 4; k++) {
        o->c[k] = (O2nOcV){m[0][k], m[1][k], m[2][k], m[3][k]};
        if (k < 3) {
            o->pad += o2n_oc_abs(o2n_oc_sides(o->c[k]));
            o->pad_w += fabsf(m[3][k]);
        }
    }
}

/* The box placed by t: its centre and its three half axes in the world. */
typedef struct O2nOcclAt {
    float c[3], a[3][3];
} O2nOcclAt;

static inline void o2n_oc_place(O2nOcclAt *w, const O2nOcclBox *b, const float *t, float grow)
{
    float c[3], e[3];
    for (uint32_t k = 0; k < 3; k++) {
        c[k] = 0.5f * (b->lo[k] + b->hi[k]);
        e[k] = 0.5f * (b->hi[k] - b->lo[k]) * (1.0f + grow);
    }
    for (uint32_t r = 0; r < 3; r++) {
        w->c[r] = t[4 * r] * c[0] + t[4 * r + 1] * c[1] + t[4 * r + 2] * c[2] + t[4 * r + 3];
        for (uint32_t k = 0; k < 3; k++) {
            w->a[k][r] = t[4 * r + k] * e[k];
        }
    }
}

/* o2n_oc_outside for a placed box. */
static inline bool o2n_oc_outside4(const O2nOcclCam *m, const O2nOcclAt *w, float pad)
{
    const O2nOcV q = m->c[0] * w->c[0] + m->c[1] * w->c[1] + m->c[2] * w->c[2] + m->c[3];
    O2nOcV far = o2n_oc_sides(q) + m->pad * pad;
    float far_w = q[3] + m->pad_w * pad;
    for (uint32_t k = 0; k < 3; k++) {
        const O2nOcV x = m->c[0] * w->a[k][0] + m->c[1] * w->a[k][1] + m->c[2] * w->a[k][2];
        far += o2n_oc_abs(o2n_oc_sides(x));
        far_w += fabsf(x[3]);
    }
    return o2n_oc_least(far) < 0.0f || far_w < 0.0f;
}

/* Where a placed box is in the picture of m: r its least and most x and y
   (-1 to 1 is the picture), of the part of it before the camera. False
   outside the picture. */
static inline bool o2n_oc_rect(const O2nOcclCam *m, const O2nOcclAt *w, float pad, float r[4])
{
    const float near = 0.05f;
    if (o2n_oc_outside4(m, w, pad)) {
        return false;
    }
    O2nOcV q[8];
    for (uint32_t i = 0; i < 8; i++) {
        float p[3] = {w->c[0], w->c[1], w->c[2]};
        for (uint32_t k = 0; k < 3; k++) {
            const float *a = w->a[k];
            const float l = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
            const float s = (l > 1e-6f ? (l + pad) / l : 1.0f) * (i >> k & 1u ? 1.0f : -1.0f);
            for (uint32_t c = 0; c < 3; c++) {
                p[c] += a[c] * s;
            }
        }
        q[i] = m->c[0] * p[0] + m->c[1] * p[1] + m->c[2] * p[2] + m->c[3];
    }
    r[0] = r[2] = 1e9f;
    r[1] = r[3] = -1e9f;
    /* Its corners, and where its edges come from behind the camera. */
    for (uint32_t i = 0; i < 8; i++) {
        for (uint32_t k = 0; k < 4; k++) {
            O2nOcV p = q[i];
            if (k < 3) {
                const O2nOcV e = q[i | 1u << k];
                if (i >> k & 1u || (p[3] > near) == (e[3] > near)) {
                    continue;
                }
                p += (e - p) * ((near - p[3]) / (e[3] - p[3]));
                p[3] = near;
            } else if (!(p[3] > near)) {
                continue;
            }
            const float x = p[0] / p[3], y = p[1] / p[3];
            r[0] = x < r[0] ? x : r[0];
            r[1] = x > r[1] ? x : r[1];
            r[2] = y < r[2] ? y : r[2];
            r[3] = y > r[3] ? y : r[3];
        }
    }
    return r[0] <= 1.0f && r[1] >= -1.0f && r[2] <= 1.0f && r[3] >= -1.0f;
}

/* o2n_oc_hidden for a placed box; m is the camera of o. move: how far things
   may have moved since, for the second question (below 0: it is not asked).
   0: seen, 1 or 2: hidden, by which question. */
static inline uint32_t o2n_oc_hidden4(const O2nOcclMap *o, const O2nOcclCam *m,
                                      const O2nOcclAt *w, float pad, uint32_t ring,
                                      float move, bool top_down)
{
    const O2nOcV q = m->c[0] * w->c[0] + m->c[1] * w->c[1] + m->c[2] * w->c[2] + m->c[3];
    O2nOcV x[3];
    for (uint32_t k = 0; k < 3; k++) {
        const float *a = w->a[k];
        const float l = sqrtf(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
        const float s = l > 1e-6f ? (l + pad) / l : 1.0f;
        x[k] = m->c[0] * (a[0] * s) + m->c[1] * (a[1] * s) + m->c[2] * (a[2] * s);
    }
    const O2nOcV sa = {-1.0f, 1.0f, -1.0f, 1.0f}, sd = {-1.0f, -1.0f, 1.0f, 1.0f};
    O2nOcV p[4], f[4];
    for (uint32_t r = 0; r < 4; r++) {
        p[r] = q[r] + sa * x[0][r] + sd * x[1][r];
        f[r] = o2n_oc_all(x[2][r]);
    }
    const O2nOcV wn = p[3] - f[3], wp = p[3] + f[3];
    if (!(o2n_oc_least(o2n_oc_min(wn, wp)) > 0.05f)) {
        return 0;
    }
    const O2nOcV in = 1.0f / wn, ip = 1.0f / wp;
    const O2nOcV xn = (p[0] - f[0]) * in, xp = (p[0] + f[0]) * ip;
    const O2nOcV yn = (p[1] - f[1]) * in, yp = (p[1] + f[1]) * ip;
    const O2nOcV zn = (p[2] - f[2]) * in, zp = (p[2] + f[2]) * ip;
    const float x0 = o2n_oc_least(o2n_oc_min(xn, xp)), x1 = o2n_oc_most(o2n_oc_max(xn, xp));
    float y0 = o2n_oc_least(o2n_oc_min(yn, yp)), y1 = o2n_oc_most(o2n_oc_max(yn, yp));
    float z0 = o2n_oc_least(o2n_oc_min(zn, zp));
    if (!(x0 >= -1.0f && x1 <= 1.0f && y0 >= -1.0f && y1 <= 1.0f)) {
        return 0;
    }
    if (top_down) {
        const float t0 = -y1;
        y1 = -y0;
        y0 = t0;
    }
    if (o->minus_w) {
        z0 = 0.5f * z0 + 0.5f;
    }
    if (o2n_oc_behind(o, x0, y0, x1, y1, z0, ring)) {
        return 1;
    }
    return move >= 0.0f && o2n_oc_behind_px(o, x0, y0, x1, y1, z0, move) ? 2 : 0;
}

/* --- both questions in one go --------------------------------------------- */

/* What they need of the two cameras and of the time between them. */
typedef struct O2nOcclAsk {
    O2nOcV s[4], pad, w; /* this frame's, by columns: the four side planes; w's row */
    O2nOcV c[4];         /* the depth picture's, by columns */
    float pad_w;
    float move;    /* how far things may have moved since */
    uint32_t ring; /* tiles around an object that must hide it too */
} O2nOcclAsk;

static inline void o2n_oc_asks(O2nOcclAsk *a, const O2nOcclCam *now, const O2nOcclCam *then,
                               uint32_t ring, float move)
{
    for (uint32_t k = 0; k < 4; k++) {
        a->s[k] = o2n_oc_sides(now->c[k]);
        a->c[k] = then->c[k];
        a->w[k] = now->c[k][3];
    }
    a->pad = now->pad;
    a->pad_w = now->pad_w;
    a->ring = ring;
    a->move = move;
}

static inline O2nOcV o2n_oc_load(const float *p)
{
    O2nOcV v;
    memcpy(&v, p, sizeof(v));
    return v;
}
/* All bits in the first n + 1 lanes (n up to 3; more is 3). */
static inline O2nOcI o2n_oc_lanes(int32_t n)
{
    return (O2nOcI){-1, n > 0 ? -1 : 0, n > 1 ? -1 : 0, n > 2 ? -1 : 0};
}

/* o2n_oc_nearer, four tiles at a time. What it reads past a row's end is the
   map's own and does not count. */
static inline bool o2n_oc_nearer4(const O2nOcclMap *o, int32_t tx0, int32_t ty0, int32_t tx1,
                                  int32_t ty1, float z0)
{
    uint32_t l = 0, w = o->tw;
    while (l + 1 < O2N_OC_LEVELS && (tx1 - tx0 > 5 || ty1 - ty0 > 5)) {
        tx0 >>= 1;
        tx1 >>= 1;
        ty0 >>= 1;
        ty1 >>= 1;
        w = (w + 1) / 2;
        l++;
    }
    const float *f = o->far[l] + (uint32_t)ty0 * w + (uint32_t)tx0;
    const O2nOcV z = o2n_oc_all(z0);
    const int32_t n = tx1 - tx0;
    O2nOcI seen = {0, 0, 0, 0};
    const O2nOcI last = o2n_oc_lanes(n & 3);
    for (int32_t y = ty0; y <= ty1; y++, f += w) {
        int32_t x = 0;
        for (; x + 3 < n; x += 4) {
            seen |= ~(O2nOcI)(z > o2n_oc_load(f + x));
        }
        seen |= ~(O2nOcI)(z > o2n_oc_load(f + x)) & last;
    }
    return !o2n_oc_any(seen);
}

/* The nearest depth of the cells cx0..cx1, cy0..cy1. */
static inline float o2n_oc_nearest4(const O2nOcclMap *o, uint32_t cx0, uint32_t cy0, uint32_t cx1,
                                    uint32_t cy1)
{
    const float *c = o->near + cy0 * o->nw + cx0;
    const int32_t n = (int32_t)(cx1 - cx0);
    const O2nOcI last = o2n_oc_lanes(n & 3);
    const O2nOcV one = o2n_oc_all(1.0f);
    O2nOcV least = one;
    for (uint32_t y = cy0; y <= cy1; y++, c += o->nw) {
        int32_t x = 0;
        for (; x + 3 < n; x += 4) {
            least = o2n_oc_min(least, o2n_oc_load(c + x));
        }
        const O2nOcI v = (O2nOcI)o2n_oc_load(c + x);
        least = o2n_oc_min(least, (O2nOcV)((v & last) | ((O2nOcI)one & ~last)));
    }
    return o2n_oc_least(least);
}

/* The box b placed by the 3x4 matrix t (rows), grown by grow of its half size
   and pad world units: 8 outside this frame's picture (o2n_oc_outside4); else
   0 seen, 1 or 2 hidden (o2n_oc_hidden4). Without a map (NULL) it is only
   outside or not. */
static inline uint32_t o2n_oc_ask(const O2nOcclAsk *a, const O2nOcclMap *o, const O2nOcclBox *b,
                                  const float *t, float grow, float pad)
{
    const O2nOcV r0 = o2n_oc_load(t), r1 = o2n_oc_load(t + 4), r2 = o2n_oc_load(t + 8);
    const O2nOcV lo = {b->lo[0], b->lo[1], b->lo[2], 1.0f}, hi = {b->hi[0], b->hi[1], b->hi[2], 1.0f};
    const O2nOcV c = (lo + hi) * 0.5f, e = (hi - lo) * (0.5f * (1.0f + grow));
    O2nOcV p[4];
    /* The sides: the matrix put before the planes, then the box's middle and
       how far it reaches towards each of them. */
#pragma GCC unroll 4
    for (uint32_t k = 0; k < 4; k++) {
        p[k] = a->s[0] * r0[k] + a->s[1] * r1[k] + a->s[2] * r2[k];
    }
    const O2nOcV mid = (p[3] + a->s[3]) + p[0] * c[0] + p[1] * c[1] + p[2] * c[2];
    const O2nOcV out = a->pad * pad + o2n_oc_abs(p[0]) * e[0] + o2n_oc_abs(p[1]) * e[1] +
                       o2n_oc_abs(p[2]) * e[2];
    const O2nOcV wt = r0 * a->w[0] + r1 * a->w[1] + r2 * a->w[2];
    const O2nOcV ww = wt * c + o2n_oc_abs(wt) * e; /* c[3] is 1, e[3] is 0 */
    const float far_w = (ww[0] + ww[1]) + (ww[2] + ww[3]) + (a->w[3] + a->pad_w * pad);
    if (o2n_oc_least(mid + out) < 0.0f || far_w < 0.0f) {
        return 8;
    }
    if (!o) {
        return 0;
    }
    /* Its eight corners in the depth picture. pad is in world units, the
       matrix's columns say how long a unit of the box is there. */
    const O2nOcV g = e + o2n_oc_rsqrt(r0 * r0 + r1 * r1 + r2 * r2) * (pad * 1.0001f);
#pragma GCC unroll 4
    for (uint32_t k = 0; k < 4; k++) {
        p[k] = a->c[0] * r0[k] + a->c[1] * r1[k] + a->c[2] * r2[k];
    }
    const O2nOcV q = (p[3] + a->c[3]) + p[0] * c[0] + p[1] * c[1] + p[2] * c[2];
    const O2nOcV x0 = p[0] * g[0], x1 = p[1] * g[1], x2 = p[2] * g[2];
    const O2nOcV sa = {-1.0f, 1.0f, -1.0f, 1.0f}, sd = {-1.0f, -1.0f, 1.0f, 1.0f};
    O2nOcV n[4], f[4];
#pragma GCC unroll 4
    for (uint32_t r = 0; r < 4; r++) {
        const O2nOcV m = o2n_oc_all(q[r]) + sa * x0[r] + sd * x1[r];
        n[r] = m - x2[r];
        f[r] = m + x2[r];
    }
    if (!(o2n_oc_least(o2n_oc_min(n[3], f[3])) > 0.05f)) {
        return 0;
    }
    const O2nOcV in = 1.0f / n[3], ip = 1.0f / f[3];
    n[0] *= in;
    n[1] *= in;
    n[2] *= in;
    f[0] *= ip;
    f[1] *= ip;
    f[2] *= ip;
    const float px0 = o2n_oc_least(o2n_oc_min(n[0], f[0])), px1 = o2n_oc_most(o2n_oc_max(n[0], f[0]));
    float py0 = o2n_oc_least(o2n_oc_min(n[1], f[1])), py1 = o2n_oc_most(o2n_oc_max(n[1], f[1]));
    float z = o2n_oc_least(o2n_oc_min(n[2], f[2]));
    if (!(px0 >= -1.0f && px1 <= 1.0f && py0 >= -1.0f && py1 <= 1.0f)) {
        return 0;
    }
    if (o->top_down) {
        const float t0 = -py1;
        py1 = -py0;
        py0 = t0;
    }
    z = o->minus_w ? 0.5f * z + 0.5f : z;
    /* In pixels. */
    const float w = (float)o->w, h = (float)o->h, tile = 1.0f / (float)O2N_OC_TILE;
    const O2nOcV size = {w, h, w, h};
    const O2nOcV at = ((O2nOcV){px0, py0, px1, py1} + 1.0f) * 0.5f * size;
    const int32_t ring = (int32_t)a->ring;
    const int32_t tx0 = (int32_t)(at[0] * tile) - ring, ty0 = (int32_t)(at[1] * tile) - ring;
    const int32_t tx1 = (int32_t)(at[2] * tile) + ring, ty1 = (int32_t)(at[3] * tile) + ring;
    if (tx0 >= 0 && ty0 >= 0 && tx1 < (int32_t)o->tw && ty1 < (int32_t)o->th &&
        o2n_oc_nearer4(o, tx0, ty0, tx1, ty1, z)) {
        return 1;
    }
    /* The second question (o2n_oc_behind_px). */
    if (!(o->zi < 0.0f) || !(at[0] > O2N_OC_PX && at[1] > O2N_OC_PX && at[2] < w && at[3] < h)) {
        return 0;
    }
    const float cell = (float)(O2N_OC_TILE * O2N_OC_CELL), per = 1.0f / cell;
    const uint32_t cx0 = at[0] > cell ? (uint32_t)((at[0] - cell) * per) : 0;
    const uint32_t cy0 = at[1] > cell ? (uint32_t)((at[1] - cell) * per) : 0;
    uint32_t cx1 = (uint32_t)((at[2] + cell) * per), cy1 = (uint32_t)((at[3] + cell) * per);
    cx1 = cx1 < o->nw ? cx1 : o->nw - 1u;
    cy1 = cy1 < o->nh ? cy1 : o->nh - 1u;
    const float least = o2n_oc_nearest4(o, cx0, cy0, cx1, cy1);
    const float m = O2N_OC_PX + a->move * o->fpx * (least - o->za) * o->zi;
    if (!(m >= O2N_OC_PX && m <= cell) ||
        !(at[0] >= m && at[1] >= m && at[2] + m < w && at[3] + m < h)) {
        return 0;
    }
    return o2n_oc_nearer4(o, (int32_t)((at[0] - m) * tile), (int32_t)((at[1] - m) * tile),
                          (int32_t)((at[2] + m) * tile), (int32_t)((at[3] + m) * tile), z)
               ? 2
               : 0;
}

/* --- a closer look at terrain ---------------------------------------------

   A piece of terrain is a bent sheet of some 60 triangles. Most of its box is
   air, and all the triangles of one behind a ridge may be turned away, which
   no depth picture tells. So what its box leaves in sight is asked again, in
   up to four parts, each with its own box and a cone around the directions of
   its triangles. */
#define O2N_OC_PARTS 4u
#define O2N_OC_PART_IDX 6144u /* indices of a piece at most: the longest seen has 2,634 */

typedef struct O2nOcclPart {
    uint8_t lo[3], hi[3]; /* its box, in 255ths of the piece's */
    int8_t ax[3];         /* the middle of its triangles' directions */
    uint8_t cs; /* the cosine of the farthest one's angle to it, in 255ths; 0: no cone */
} O2nOcclPart;

typedef struct O2nOcclParts {
    uint64_t id;  /* whose they are; 0: nobody's */
    uint32_t sum; /* of the points they were made from */
    uint32_t n;   /* 0: the piece has none */
    O2nOcclPart p[O2N_OC_PARTS];
    uint32_t pad[2];
} O2nOcclParts;

/* A triangle's direction, as long as twice its area. */
static inline void o2n_oc_normal(float n[3], const float p[3][3])
{
    float u[3], v[3];
    for (uint32_t k = 0; k < 3; k++) {
        u[k] = p[1][k] - p[0][k];
        v[k] = p[2][k] - p[0][k];
    }
    n[0] = u[1] * v[2] - u[2] * v[1];
    n[1] = u[2] * v[0] - u[0] * v[2];
    n[2] = u[0] * v[1] - u[1] * v[0];
}

static inline void o2n_oc_corners(float p[3][3], const uint8_t *v, uint32_t stride,
                                  const uint16_t *ix)
{
    for (uint32_t j = 0; j < 3; j++) {
        memcpy(p[j], v + (size_t)ix[j] * stride, 12);
    }
}

/* The parts of the piece with the box b, nv points of stride bytes at v and
   ni indices at ix. faces: its back sides are not drawn. of and mid: room for
   a number and a point for each triangle. False: it has none. */
static inline bool o2n_oc_parts(O2nOcclParts *o, const O2nOcclBox *b, const uint8_t *v,
                                uint32_t stride, uint32_t nv, const uint16_t *ix, uint32_t ni,
                                bool faces, uint8_t *of, float (*mid)[3])
{
    const uint32_t nt = ni / 3u;
    float p[3][3];
    o->n = 0;
    if (!nt || ni > O2N_OC_PART_IDX) {
        return false;
    }
    for (uint32_t i = 0; i < nt; i++) {
        if (ix[3 * i] >= nv || ix[3 * i + 1] >= nv || ix[3 * i + 2] >= nv) {
            return false;
        }
        o2n_oc_corners(p, v, stride, ix + 3 * i);
        for (uint32_t k = 0; k < 3; k++) {
            mid[i][k] = p[0][k] + p[1][k] + p[2][k];
        }
        of[i] = 0;
    }
    /* Halved twice across where their middles are farthest apart. */
    uint32_t n = 1;
    for (uint32_t round = 0; round < 2; round++) {
        for (uint32_t c = 0, m = n; c < m; c++) {
            float lo[3] = {INFINITY, INFINITY, INFINITY};
            float hi[3] = {-INFINITY, -INFINITY, -INFINITY};
            for (uint32_t i = 0; i < nt; i++) {
                for (uint32_t k = 0; k < 3 && of[i] == c; k++) {
                    lo[k] = mid[i][k] < lo[k] ? mid[i][k] : lo[k];
                    hi[k] = mid[i][k] > hi[k] ? mid[i][k] : hi[k];
                }
            }
            uint32_t x = 0;
            x = hi[1] - lo[1] > hi[x] - lo[x] ? 1u : x;
            x = hi[2] - lo[2] > hi[x] - lo[x] ? 2u : x;
            const float at = 0.5f * (lo[x] + hi[x]);
            if (!(at < hi[x]) || !(at >= lo[x])) {
                continue; /* one triangle, or all in one place */
            }
            for (uint32_t i = 0; i < nt; i++) {
                of[i] = of[i] == c && mid[i][x] > at ? (uint8_t)n : of[i];
            }
            n++;
        }
    }
    float lo[O2N_OC_PARTS][3], hi[O2N_OC_PARTS][3], dir[O2N_OC_PARTS][3], cs[O2N_OC_PARTS];
    for (uint32_t c = 0; c < n; c++) {
        for (uint32_t k = 0; k < 3; k++) {
            lo[c][k] = INFINITY;
            hi[c][k] = -INFINITY;
            dir[c][k] = 0.0f;
        }
        cs[c] = 1.0f;
    }
    for (uint32_t i = 0; i < nt; i++) {
        const uint32_t c = of[i];
        float d[3];
        o2n_oc_corners(p, v, stride, ix + 3 * i);
        o2n_oc_normal(d, p);
        for (uint32_t k = 0; k < 3; k++) {
            for (uint32_t j = 0; j < 3; j++) {
                lo[c][k] = p[j][k] < lo[c][k] ? p[j][k] : lo[c][k];
                hi[c][k] = p[j][k] > hi[c][k] ? p[j][k] : hi[c][k];
            }
            dir[c][k] += d[k];
        }
    }
    for (uint32_t c = 0; c < n; c++) {
        O2nOcclPart *q = &o->p[c];
        const float l = sqrtf(dir[c][0] * dir[c][0] + dir[c][1] * dir[c][1] +
                              dir[c][2] * dir[c][2]);
        for (uint32_t k = 0; k < 3; k++) {
            const float e = b->hi[k] - b->lo[k], f = e > 0.0f ? 255.0f / e : 0.0f;
            const float a = floorf((lo[c][k] - b->lo[k]) * f - 0.01f);
            const float z = ceilf((hi[c][k] - b->lo[k]) * f + 0.01f);
            q->lo[k] = a > 0.0f ? (uint8_t)(a < 255.0f ? a : 255.0f) : 0;
            q->hi[k] = z > 0.0f ? (uint8_t)(z < 255.0f ? z : 255.0f) : 0;
            q->ax[k] = l > 0.0f ? (int8_t)lrintf(dir[c][k] / l * 127.0f) : 0;
        }
        cs[c] = faces && l > 0.0f ? 1.0f : -1.0f;
        const float m = sqrtf((float)(q->ax[0] * q->ax[0] + q->ax[1] * q->ax[1] +
                                      q->ax[2] * q->ax[2]));
        for (uint32_t k = 0; k < 3; k++) {
            dir[c][k] = m > 0.0f ? (float)q->ax[k] / m : 0.0f; /* as the test will have it */
        }
    }
    for (uint32_t i = 0; i < nt; i++) {
        const uint32_t c = of[i];
        float d[3];
        o2n_oc_corners(p, v, stride, ix + 3 * i);
        o2n_oc_normal(d, p);
        const float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (l > 0.0f) { /* else it has no pixel */
            const float a = (d[0] * dir[c][0] + d[1] * dir[c][1] + d[2] * dir[c][2]) / l;
            cs[c] = a < cs[c] ? a : cs[c];
        }
    }
    for (uint32_t c = 0; c < n; c++) {
        const float a = floorf(cs[c] * 255.0f - 0.05f);
        o->p[c].cs = a > 5.0f ? (uint8_t)a : 0; /* 5: all but a half circle, never away */
    }
    o->n = n;
    return true;
}

/* Where the camera m is, in the world: the point with x, y and w 0. */
static inline bool o2n_oc_eye(const O2nOcclCam *m, float e[3])
{
    static const uint32_t row[3] = {0, 1, 3};
    double a[3][3], d[3], c[3][3];
    for (uint32_t i = 0; i < 3; i++) {
        for (uint32_t k = 0; k < 3; k++) {
            a[i][k] = (double)m->c[k][row[i]];
        }
        d[i] = -(double)m->c[3][row[i]];
    }
    for (uint32_t i = 0; i < 3; i++) {
        const double *u = a[(i + 1) % 3], *v = a[(i + 2) % 3];
        c[i][0] = u[1] * v[2] - u[2] * v[1];
        c[i][1] = u[2] * v[0] - u[0] * v[2];
        c[i][2] = u[0] * v[1] - u[1] * v[0];
    }
    const double det = a[0][0] * c[0][0] + a[0][1] * c[0][1] + a[0][2] * c[0][2];
    if (!(det > 1e-12 || det < -1e-12)) {
        return false;
    }
    for (uint32_t k = 0; k < 3; k++) {
        e[k] = (float)((c[0][k] * d[0] + c[1][k] * d[1] + c[2][k] * d[2]) / det);
    }
    return true;
}

/* The world's point e in the space of what the 3x4 matrix t (rows) places.
   False when t turns front sides into back sides, or places nothing. */
static inline bool o2n_oc_into(const float *t, const float e[3], float o[3])
{
    const float d[3] = {e[0] - t[3], e[1] - t[7], e[2] - t[11]};
    const float *a = t, *b = t + 4, *c = t + 8;
    const float bc[3] = {b[1] * c[2] - b[2] * c[1], b[2] * c[0] - b[0] * c[2],
                         b[0] * c[1] - b[1] * c[0]};
    const float ca[3] = {c[1] * a[2] - c[2] * a[1], c[2] * a[0] - c[0] * a[2],
                         c[0] * a[1] - c[1] * a[0]};
    const float ab[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
                         a[0] * b[1] - a[1] * b[0]};
    const float det = a[0] * bc[0] + a[1] * bc[1] + a[2] * bc[2];
    if (!(det > 1e-9f)) {
        return false;
    }
    for (uint32_t k = 0; k < 3; k++) {
        o[k] = (bc[k] * d[0] + ca[k] * d[1] + ab[k] * d[2]) / det;
    }
    return true;
}

/* Are all triangles in the box, whose directions lie within the cone of q,
   turned away from the eye? All directions from the eye to the box lie in a
   cone too: the two must be less than a right angle apart. */
static inline bool o2n_oc_away(const O2nOcclBox *b, const O2nOcclPart *q, const float eye[3])
{
    float c[3], r2 = 0.0f, d2 = 0.0f, l2 = 0.0f, dot = 0.0f;
    for (uint32_t k = 0; k < 3; k++) {
        const float h = 0.5f * (b->hi[k] - b->lo[k]);
        c[k] = 0.5f * (b->lo[k] + b->hi[k]) - eye[k];
        r2 += h * h;
        d2 += c[k] * c[k];
        l2 += (float)(q->ax[k] * q->ax[k]);
        dot += c[k] * (float)q->ax[k];
    }
    if (!q->cs || !(d2 > r2 * 1.05f) || !(dot > 0.0f)) {
        return false;
    }
    const float cs = (float)q->cs * (1.0f / 255.0f), sn = sqrtf(1.0f - cs * cs);
    const float sr2 = r2 / d2, sr = sqrtf(sr2), cr = sqrtf(1.0f - sr2);
    if (!(cs * cr - sn * sr > 0.0f)) {
        return false; /* the two cones are more than a right angle together */
    }
    return dot > (sn * cr + cs * sr + 0.01f) * sqrtf(d2 * l2);
}

/* Is the piece out of sight, every part of it hidden, outside the picture or
   (eye: the camera in the piece's own space; NULL: not asked) turned away? */
static inline bool o2n_oc_ask_parts(const O2nOcclAsk *a, const O2nOcclMap *o, const O2nOcclBox *b,
                                    const O2nOcclParts *c, const float *t, float grow, float pad,
                                    const float *eye)
{
    const uint32_t n = c->n <= O2N_OC_PARTS ? c->n : 0;
    for (uint32_t i = 0; i < n; i++) {
        const O2nOcclPart *q = &c->p[i];
        O2nOcclBox s;
        for (uint32_t k = 0; k < 3; k++) {
            const float e = (b->hi[k] - b->lo[k]) * (1.0f / 255.0f);
            s.lo[k] = b->lo[k] + e * (float)q->lo[k];
            s.hi[k] = b->lo[k] + e * (float)q->hi[k];
        }
        if (!(eye && o2n_oc_away(&s, q, eye)) && !o2n_oc_ask(a, o, &s, t, grow, pad)) {
            return false;
        }
    }
    return n != 0;
}
