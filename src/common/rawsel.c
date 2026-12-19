/* Raw global memory's pool table: which rows it gets (o2n/rawsel.h). */

#include "o2n/rawsel.h"

#include <stdlib.h>

uint32_t o2n_raw_pick(O2nRawRow *e, uint32_t n, uint32_t cap, uint32_t *cpu_out,
                      uint32_t *tail_out)
{
    *cpu_out = *tail_out = 0;
    if (n <= cap) {
        return n;
    }
    /* The last CPU rows, as many as there are rows too many (or all): those
       from index `from` on. */
    uint32_t over = n - cap, drop = 0, from = n;
    while (from > 0 && drop < over) {
        drop += e[--from].cpu;
    }
    uint32_t m = 0;
    for (uint32_t k = 0; k < n; k++) {
        if (k < from || !e[k].cpu) {
            e[m++] = e[k];
        }
    }
    *cpu_out = drop;
    if (m > cap) {
        *tail_out = m - cap;
        m = cap;
    }
    return m;
}

static int span_cmp(const void *a, const void *b)
{
    uint64_t x = ((const O2nRawSpan *)a)->lo, y = ((const O2nRawSpan *)b)->lo;
    return x < y ? -1 : x > y;
}

uint32_t o2n_raw_merge(O2nRawSpan *s, uint32_t n)
{
    uint32_t m = 0;
    for (uint32_t k = 0; k < n; k++) {
        if (s[k].lo < s[k].hi) {
            s[m++] = s[k];
        }
    }
    if (m < 2) {
        return m;
    }
    qsort(s, m, sizeof(*s), span_cmp);
    uint32_t j = 0;
    for (uint32_t k = 1; k < m; k++) {
        if (s[k].lo <= s[j].hi) {
            s[j].hi = s[k].hi > s[j].hi ? s[k].hi : s[j].hi;
        } else {
            s[++j] = s[k];
        }
    }
    return j + 1;
}
