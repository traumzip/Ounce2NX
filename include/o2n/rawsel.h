/*
 * Raw global memory's pool table (src/runtime/nvn_dk.c raw_build): which
 * rows it gets. A row sends the addresses [lo, hi) a shader loaded from
 * memory to the GPU address gpu (where lo lands). The table has a fixed
 * number of rows; these pick the rows to keep when there are more pieces
 * than that, and merge the mapped runs of a virtual pool into as few rows
 * as they allow. Portable: tested on the host (tests/rawsel_test.c).
 */
#ifndef O2N_RAWSEL_H
#define O2N_RAWSEL_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint64_t lo, hi, gpu;
    uint32_t win; /* the window it is read through (raw_build) */
    bool cpu;     /* by a pool's CPU address, not by an address the runtime handed out */
} O2nRawRow;

/* Keeps at most cap of the n rows e[], in their order: when there are more,
   rows by CPU address go first, the last ones first, then rows from the end.
   A shader finds an address handed out by the runtime (a buffer's, a
   pool's) in the rows left, and one no row holds is only left alone by the
   shader (a load reads 0), never sent elsewhere. Returns how many are kept;
   *cpu_out: CPU rows left out, *tail_out: other rows left out. n <= cap
   changes nothing. */
uint32_t o2n_raw_pick(O2nRawRow *e, uint32_t n, uint32_t cap, uint32_t *cpu_out,
                      uint32_t *tail_out);

typedef struct {
    uint64_t lo, hi;
} O2nRawSpan;

/* Sorts the n spans s[] by start and merges those that overlap or touch;
   returns how many are left (in s[0..]). Empty spans go. */
uint32_t o2n_raw_merge(O2nRawSpan *s, uint32_t n);

#endif
