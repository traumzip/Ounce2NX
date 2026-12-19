/*
 * Host regression tests for src/common/commit.c, in particular the
 * word-at-a-time fast path in o2n_commit_try_range. They cover mapped,
 * unmapped, hole, compressed (zram), filling and failed-map cases across
 * bitmap-word boundaries. Run with `make check-host`.
 */

#include <assert.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "o2n/commit.h"

#define BASE 0x100000000ull
#define SHIFT 12u /* 4 KiB chunks, so word boundaries are easy to reach */
#define CHUNK (1ull << SHIFT)

typedef struct {
    uint64_t calls, bytes;
    uint64_t fail_addr;
    uint32_t fail_rc;
    uint64_t again_addr;
    uint32_t again_left;
    uint64_t last_addr, last_size;
    uint64_t log[512];
    uint32_t nlog;
} MapStub;

typedef struct {
    uint64_t calls;
    uint64_t fail_addr;
    uint32_t fail_rc;
    uint64_t last_addr;
    uint64_t log[512];
    uint32_t nlog;
} ZinStub;

static MapStub g_map;
static ZinStub g_zin;

static void map_reset(void)
{
    memset(&g_map, 0, sizeof(g_map));
}

static void zin_reset(void)
{
    memset(&g_zin, 0, sizeof(g_zin));
}

static uint32_t map_stub(uint64_t addr, uint64_t size)
{
    g_map.calls++;
    if (g_map.nlog < sizeof(g_map.log) / sizeof(g_map.log[0])) {
        g_map.log[g_map.nlog++] = addr;
    }
    g_map.last_addr = addr;
    g_map.last_size = size;
    if (g_map.fail_addr && addr == g_map.fail_addr) {
        return g_map.fail_rc;
    }
    if (g_map.again_addr && addr == g_map.again_addr && g_map.again_left) {
        g_map.again_left--;
        return O2N_COMMIT_RC_AGAIN;
    }
    g_map.bytes += size;
    return 0;
}

static uint32_t zin_stub(uint64_t addr)
{
    g_zin.calls++;
    if (g_zin.nlog < sizeof(g_zin.log) / sizeof(g_zin.log[0])) {
        g_zin.log[g_zin.nlog++] = addr;
    }
    g_zin.last_addr = addr;
    if (g_zin.fail_addr && addr == g_zin.fail_addr) {
        return g_zin.fail_rc;
    }
    return 0;
}

static void init(O2nCommit *c, uint64_t *bitmap, uint64_t *holes, uint64_t chunks, uint64_t limit)
{
    memset(c, 0, sizeof(*c));
    memset(bitmap, 0, o2n_commit_bitmap_words(chunks << SHIFT, SHIFT) * sizeof(*bitmap));
    if (holes) {
        memset(holes, 0, o2n_commit_bitmap_words(chunks << SHIFT, SHIFT) * sizeof(*holes));
    }
    map_reset();
    zin_reset();
    assert(o2n_commit_init(c, BASE, chunks << SHIFT, SHIFT, bitmap, map_stub));
    if (holes) {
        o2n_commit_set_holes(c, holes);
    }
    __atomic_store_n(&c->limit, limit << SHIFT, __ATOMIC_RELEASE);
}

static void test_init_and_empty_range(void)
{
    uint64_t bitmap[4];
    O2nCommit c;

    assert(o2n_commit_bitmap_words(CHUNK * 64, SHIFT) == 1);
    assert(o2n_commit_bitmap_words(CHUNK * 65, SHIFT) == 2);
    assert(!o2n_commit_init(&c, BASE + 1, CHUNK * 4, SHIFT, bitmap, map_stub));
    assert(!o2n_commit_init(&c, BASE, CHUNK * 4, SHIFT, NULL, map_stub));
    assert(!o2n_commit_init(&c, BASE, CHUNK * 4, SHIFT, bitmap, NULL));
    assert(!o2n_commit_init(&c, BASE, CHUNK * 4, SHIFT - 1, bitmap, map_stub));
    assert(!o2n_commit_init(&c, BASE, 0, SHIFT, bitmap, map_stub));

    init(&c, bitmap, NULL, 4, 4);
    uint64_t failed = 0;
    assert(!o2n_commit_inside(&c, BASE - 1));
    assert(o2n_commit_inside(&c, BASE));
    assert(!o2n_commit_mapped(&c, BASE));
    assert(o2n_commit_try_range(&c, BASE, 0, &failed) == 0);
    assert(o2n_commit_try_range(&c, BASE + CHUNK * 4, CHUNK, &failed) == 0);
    assert(o2n_commit_try_range(&c, BASE - CHUNK, CHUNK, &failed) == 0);
    assert(g_map.calls == 0);
    assert(o2n_commit_bytes(&c) == 0);

    __atomic_store_n(&c.limit, 0, __ATOMIC_RELEASE);
    assert(o2n_commit_try_range(&c, BASE, CHUNK * 4, &failed) == 0);
    assert(g_map.calls == 0);
}

static void test_map_and_fast_path(void)
{
    enum { CH = 192 }; /* three whole bitmap words */
    uint64_t bitmap[3];
    uint64_t holes[3];
    O2nCommit c;
    init(&c, bitmap, holes, CH, CH);

    /* Map all but leave the first and last chunk alone. */
    uint64_t first = BASE + CHUNK + 123;
    uint64_t size = 190 * CHUNK - 456;
    assert(o2n_commit_range(&c, first, size) == 0);
    assert(g_map.calls == 190);
    assert(g_map.bytes == 190 * CHUNK);
    assert(g_map.last_size == CHUNK);
    assert(c.chunks == 190);
    assert(c.pre == 190);
    assert(!o2n_commit_mapped(&c, BASE));
    assert(o2n_commit_mapped(&c, BASE + CHUNK));
    assert(o2n_commit_mapped(&c, BASE + 190 * CHUNK));
    assert(!o2n_commit_mapped(&c, BASE + 191 * CHUNK));
    assert(o2n_commit_mapped_bytes(&c, BASE, CH * CHUNK) == 190 * CHUNK);
    assert(o2n_commit_unmapped(&c, BASE, CH * CHUNK) == 2 * CHUNK);
    assert(o2n_commit_bytes(&c) == 190 * CHUNK);

    /* The whole interior covers one full bitmap word (chunks 64..127) that
       the fast path skips, plus partial ends it walks chunk by chunk. No
       chunk may be mapped again. */
    map_reset();
    uint64_t failed = 0;
    assert(o2n_commit_try_range(&c, BASE + 3 * CHUNK, 185 * CHUNK, &failed) == 0);
    assert(g_map.calls == 0);
    assert(c.chunks == 190 && c.pre == 190);

    /* Entirely mapped range: every word is skipped by the fast path. */
    map_reset();
    assert(o2n_commit_try_range(&c, BASE + CHUNK, 190 * CHUNK, &failed) == 0);
    assert(g_map.calls == 0);
    assert(c.chunks == 190);

    /* Map the two missing ends; now the whole range is mapped. */
    map_reset();
    assert(o2n_commit_try_range(&c, BASE, 2 * CHUNK, &failed) == 0);
    assert(o2n_commit_try_range(&c, BASE + 190 * CHUNK, 2 * CHUNK, &failed) == 0);
    assert(g_map.calls == 2);
    assert(c.chunks == CH);
    assert(c.pre == CH);
    map_reset();
    assert(o2n_commit_try_range(&c, BASE, CH * CHUNK, &failed) == 0);
    assert(g_map.calls == 0);
    assert(o2n_commit_mapped_bytes(&c, BASE, CH * CHUNK) == CH * CHUNK);
    assert(o2n_commit_unmapped(&c, BASE, CH * CHUNK) == 0);
}

static void test_outside_limit_and_overflow(void)
{
    uint64_t bitmap[2];
    O2nCommit c;
    init(&c, bitmap, NULL, 8, 4);
    uint64_t failed = 0;

    /* Only chunk 3 is inside [BASE, BASE + 4 chunks). */
    assert(o2n_commit_try_range(&c, BASE + 3 * CHUNK + 100, CHUNK * 3, &failed) == 0);
    assert(g_map.calls == 1);
    assert(g_map.last_addr == BASE + 3 * CHUNK);
    assert(g_map.last_size == CHUNK);
    assert(c.chunks == 1);
    assert(o2n_commit_mapped(&c, BASE + 3 * CHUNK));
    assert(!o2n_commit_inside(&c, BASE + 4 * CHUNK));

    /* A wrapped address + size covers up to the limit, as UINT64_MAX. */
    init(&c, bitmap, NULL, 8, 4);
    assert(o2n_commit_try_range(&c, BASE + 2 * CHUNK, UINT64_MAX, &failed) == 0);
    assert(g_map.calls == 2);
    assert(o2n_commit_mapped(&c, BASE + 2 * CHUNK));
    assert(o2n_commit_mapped(&c, BASE + 3 * CHUNK));
    assert(!o2n_commit_mapped(&c, BASE + CHUNK));
}

static void test_failure_mid_range(void)
{
    enum { CH = 70 };
    uint64_t bitmap[3]; /* the second init below covers 192 chunks */
    O2nCommit c;
    init(&c, bitmap, NULL, CH, CH);
    g_map.fail_addr = BASE + 10 * CHUNK;
    g_map.fail_rc = O2N_COMMIT_RC_NOMEM;
    uint64_t failed = 0;
    assert(o2n_commit_try_range(&c, BASE, CH * CHUNK, &failed) == O2N_COMMIT_RC_NOMEM);
    assert(failed == BASE + 10 * CHUNK);
    assert(g_map.calls == 11); /* chunks 0..10, 10 failed */
    assert(c.chunks == 10 && c.pre == 10);
    assert(o2n_commit_mapped(&c, BASE + 9 * CHUNK));
    assert(!o2n_commit_mapped(&c, BASE + 10 * CHUNK));
    /* try_range does not record the failure; range does. */
    assert(c.fail_count == 0 && c.fail_rc == 0);
    assert(o2n_commit_range(&c, BASE, CH * CHUNK) == O2N_COMMIT_RC_NOMEM);
    assert(c.fail_count == 1 && c.fail_rc == O2N_COMMIT_RC_NOMEM);
    assert(c.fail_addr == BASE + 10 * CHUNK);

    /* Retry without the failure: continues at chunk 10. */
    map_reset();
    assert(o2n_commit_try_range(&c, BASE, CH * CHUNK, &failed) == 0);
    assert(g_map.calls == CH - 10);
    assert(c.chunks == CH && c.pre == CH);

    /* A failure after a mapped full word: chunks 0..63 are skipped in one
       test, chunks 64..99 are walked until chunk 100 fails. */
    init(&c, bitmap, NULL, 192, 192);
    assert(o2n_commit_range(&c, BASE, 64 * CHUNK) == 0);
    map_reset();
    g_map.fail_addr = BASE + 100 * CHUNK;
    g_map.fail_rc = O2N_COMMIT_RC_LIMIT;
    assert(o2n_commit_try_range(&c, BASE, 192 * CHUNK, &failed) == O2N_COMMIT_RC_LIMIT);
    assert(failed == BASE + 100 * CHUNK);
    assert(g_map.calls == 37); /* chunks 64..100; 0..63 skipped */
    assert(c.chunks == 100);
}

static void test_holes_and_filling(void)
{
    enum { CH = 130 };
    uint64_t bitmap[3], holes[3];
    O2nCommit c;
    init(&c, bitmap, holes, CH, CH);
    assert(o2n_commit_range(&c, BASE, CH * CHUNK) == 0);
    uint64_t failed = 0;

    /* Holes in the first and last bitmap words; the middle word has none. */
    holes[0] |= (1ull << 5) | (1ull << 40);
    holes[2] |= 1ull << (128 - 128); /* chunk 128 */
    map_reset();
    assert(o2n_commit_try_range(&c, BASE, CH * CHUNK, &failed) == 0);
    assert(g_map.calls == 3);
    assert(g_map.log[0] == BASE + 5 * CHUNK);
    assert(g_map.log[1] == BASE + 40 * CHUNK);
    assert(g_map.log[2] == BASE + 128 * CHUNK);
    assert(g_map.last_size == CHUNK);
    assert((holes[0] | holes[1] | holes[2]) == 0);
    assert(c.chunks == CH && c.pre == CH); /* holes were already mapped */
    assert(c.filling == 0);
    map_reset();
    assert(o2n_commit_try_range(&c, BASE, CH * CHUNK, &failed) == 0);
    assert(g_map.calls == 0);

    /* A failed hole map leaves its hole bit and the filling count intact. */
    holes[0] |= 1ull << 7;
    g_map.fail_addr = BASE + 7 * CHUNK;
    g_map.fail_rc = O2N_COMMIT_RC_NOMEM;
    assert(o2n_commit_try_range(&c, BASE, 64 * CHUNK, &failed) == O2N_COMMIT_RC_NOMEM);
    assert(failed == BASE + 7 * CHUNK);
    assert(holes[0] == (1ull << 7));
    assert(c.filling == 0);
    g_map.fail_addr = 0;
    map_reset();
    assert(o2n_commit_try_range(&c, BASE, 64 * CHUNK, &failed) == 0);
    assert(g_map.calls == 1 && holes[0] == 0);

    /* While a hole fill is in progress, even clean mapped chunks are mapped
       again (their pages may be missing). The fast path must not skip. */
    c.filling = 1;
    map_reset();
    assert(o2n_commit_try_range(&c, BASE, 10 * CHUNK, &failed) == 0);
    assert(g_map.calls == 10);
    assert(c.filling == 1);
    c.filling = 0;
    map_reset();
    assert(o2n_commit_try_range(&c, BASE, 10 * CHUNK, &failed) == 0);
    assert(g_map.calls == 0);
}

static void test_zrec(void)
{
    enum { CH = 130 };
    uint64_t bitmap[3];
    uint32_t zrec[CH];
    O2nCommit c;
    memset(zrec, 0, sizeof(zrec));
    init(&c, bitmap, NULL, CH, CH);
    c.zrec = zrec;
    c.zin = zin_stub;
    assert(o2n_commit_range(&c, BASE, CH * CHUNK) == 0);
    zrec[3] = O2N_ZREC_PROBE;
    zrec[70] = 1234;
    zin_reset();
    map_reset();
    uint64_t failed = 0;
    assert(o2n_commit_try_range(&c, BASE, CH * CHUNK, &failed) == 0);
    assert(g_zin.calls == 2);
    assert(g_zin.log[0] == BASE + 3 * CHUNK);
    assert(g_zin.log[1] == BASE + 70 * CHUNK);
    assert(g_map.calls == 0);
    /* zin_stub does not clear zrec; clear it to exercise the all-zero fast
       path with a zrec array present. */
    memset(zrec, 0, sizeof(zrec));
    zin_reset();
    map_reset();
    assert(o2n_commit_try_range(&c, BASE, CH * CHUNK, &failed) == 0);
    assert(g_zin.calls == 0 && g_map.calls == 0);

    /* A failing zin stops the walk at its chunk and reports it. */
    zrec[70] = 99;
    g_zin.fail_addr = BASE + 70 * CHUNK;
    g_zin.fail_rc = O2N_COMMIT_RC_NOMEM;
    assert(o2n_commit_try_range(&c, BASE, CH * CHUNK, &failed) == O2N_COMMIT_RC_NOMEM);
    assert(failed == BASE + 70 * CHUNK);
    assert(g_zin.calls == 1 && g_zin.last_addr == BASE + 70 * CHUNK);
}

static void test_padding_bits(void)
{
    /* 70 chunks: bits 6..63 of word 1 are outside the range and may have
       any value in the allocation; the fast path must mask them out. */
    enum { CH = 70 };
    uint64_t bitmap[2], holes[2];
    O2nCommit c;
    init(&c, bitmap, holes, CH, CH);
    assert(o2n_commit_range(&c, BASE, CH * CHUNK) == 0);
    uint64_t pad = ~((1ull << (70 - 64)) - 1);
    bitmap[1] |= pad;
    holes[1] |= pad;
    map_reset();
    uint64_t failed = 0;
    assert(o2n_commit_try_range(&c, BASE, CH * CHUNK, &failed) == 0);
    assert(g_map.calls == 0);
    /* Only real chunks count as mapped bytes. */
    assert(o2n_commit_mapped_bytes(&c, BASE, CH * CHUNK) == CH * CHUNK);
}

static bool ops_plain(uint64_t addr, uint64_t size)
{
    (void)addr;
    (void)size;
    return true;
}

static uint32_t ops_protect(uint64_t addr, uint64_t size, bool writable)
{
    (void)addr;
    (void)size;
    (void)writable;
    return 0;
}

static uint32_t ops_unmap(uint64_t addr, uint64_t size)
{
    (void)addr;
    (void)size;
    return 0;
}

static int ops_all_zero(const void *p, size_t n)
{
    (void)p;
    (void)n;
    return 1;
}

static void test_reclaim_then_try_range(void)
{
    /* Reclaim can only give back whole kernel pages, so use 64 KiB chunks
       (16 pages) to test a hole inside a chunk as well as a whole chunk. */
    const uint32_t sh = 16;
    const uint64_t ch = 1ull << sh;
    uint64_t bitmap[1], holes[1];
    O2nCommit c;
    memset(&c, 0, sizeof(c));
    memset(bitmap, 0, sizeof(bitmap));
    memset(holes, 0, sizeof(holes));
    map_reset();
    assert(o2n_commit_init(&c, BASE, 8 * ch, sh, bitmap, map_stub));
    o2n_commit_set_holes(&c, holes);
    __atomic_store_n(&c.limit, 8 * ch, __ATOMIC_RELEASE);
    O2nReclaimOps ops = {ops_plain, ops_protect, ops_unmap, ops_all_zero};
    assert(o2n_commit_range(&c, BASE, 2 * ch) == 0);
    uint64_t failed = 0;

    /* Reclaim part of a chunk: it gets a hole, stays marked mapped. */
    assert(o2n_commit_reclaim(&c, BASE, O2N_COMMIT_PAGE, &ops) == O2N_RECLAIM_DONE);
    assert(o2n_commit_has_holes(&c, BASE));
    map_reset();
    assert(o2n_commit_try_range(&c, BASE, ch, &failed) == 0);
    assert(!o2n_commit_has_holes(&c, BASE));
    assert(g_map.calls == 1);
    assert(g_map.last_addr == BASE && g_map.last_size == ch);

    /* Reclaim a whole chunk: it loses its mapped bit; try_range maps and
       marks it again. */
    assert(o2n_commit_reclaim(&c, BASE + ch, ch, &ops) == O2N_RECLAIM_DONE);
    assert(!o2n_commit_mapped(&c, BASE + ch));
    map_reset();
    assert(o2n_commit_try_range(&c, BASE, 2 * ch, &failed) == 0);
    assert(g_map.calls == 1);
    assert(g_map.last_addr == BASE + ch);
    assert(o2n_commit_mapped(&c, BASE + ch));
}

/* RAM compression can take a chunk between the map decision and the map
   (O2N_COMMIT_RC_AGAIN); try_range retries it through zin. The fast path
   must keep that retry path for fallback chunks. */
static void test_again_retry(void)
{
    enum { CH = 130 };
    uint64_t bitmap[3];
    O2nCommit c;
    init(&c, bitmap, NULL, CH, CH);
    c.zin = zin_stub;
    assert(o2n_commit_range(&c, BASE, 64 * CHUNK) == 0); /* first word mapped */
    map_reset();
    zin_reset();
    g_map.again_addr = BASE + 70 * CHUNK;
    g_map.again_left = 2;
    uint64_t failed = 0;
    assert(o2n_commit_try_range(&c, BASE, CH * CHUNK, &failed) == 0);
    assert(c.chunks == CH);
    assert(g_zin.calls == 2 && g_zin.last_addr == BASE + 70 * CHUNK);
    /* 66 chunks of word 1/2 plus two AGAIN retries of chunk 70. */
    assert(g_map.calls == (CH - 64) + 2);

    /* Exhausting RANGE_AGAIN_MAX tries reports the last result and chunk. */
    init(&c, bitmap, NULL, 1, 1);
    c.zin = zin_stub;
    zin_reset();
    g_map.again_addr = BASE;
    g_map.again_left = 100;
    assert(o2n_commit_try_range(&c, BASE, CHUNK, &failed) == O2N_COMMIT_RC_AGAIN);
    assert(failed == BASE);
    assert(c.chunks == 0);
    assert(g_zin.calls == 8);
    assert(g_map.calls == 9);
}

/* Every possible sub-range across bitmap-word boundaries, with a mix of
   mapped, unmapped and hole chunks, must map exactly the chunks that need
   it and no others. */
static void test_range_sweep(void)
{
    enum { CH = 130 };
    uint64_t bitmap[3], holes[3];
    O2nCommit c;
    init(&c, bitmap, holes, CH, CH);
    assert(o2n_commit_range(&c, BASE, CH * CHUNK) == 0);
    uint64_t failed = 0;

    for (int i = 0; i < CH; i++) {
        if (i % 7 == 1) {
            assert(o2n_commit_drop(&c, BASE + (uint64_t)i * CHUNK, ops_unmap) == 0);
        } else if (i % 11 == 2) {
            __atomic_fetch_or(&holes[i / 64], 1ull << (i % 64), __ATOMIC_ACQ_REL);
        }
    }
    for (int first = 0; first < CH; first++) {
        for (int last = first; last < CH; last++) {
            uint64_t bm[3], hl[3];
            memcpy(bm, bitmap, sizeof(bm));
            memcpy(hl, holes, sizeof(hl));
            O2nCommit t;
            memset(&t, 0, sizeof(t));
            map_reset();
            assert(o2n_commit_init(&t, BASE, CH * CHUNK, SHIFT, bm, map_stub));
            o2n_commit_set_holes(&t, hl);
            __atomic_store_n(&t.limit, CH * CHUNK, __ATOMIC_RELEASE);
            uint32_t expect = 0;
            for (int i = first; i <= last; i++) {
                bool mapped = (bm[i / 64] >> (i % 64)) & 1;
                bool hole = (hl[i / 64] >> (i % 64)) & 1;
                expect += !mapped || hole;
            }
            assert(o2n_commit_try_range(&t, BASE + (uint64_t)first * CHUNK,
                                        (uint64_t)(last - first + 1) * CHUNK,
                                        &failed) == 0);
            assert(g_map.calls == expect);
            for (int i = first; i <= last; i++) {
                assert(o2n_commit_mapped(&t, BASE + (uint64_t)i * CHUNK));
                assert(!o2n_commit_has_holes(&t, BASE + (uint64_t)i * CHUNK));
            }
        }
    }
}

int main(void)
{
    test_init_and_empty_range();
    test_map_and_fast_path();
    test_outside_limit_and_overflow();
    test_failure_mid_range();
    test_holes_and_filling();
    test_zrec();
    test_padding_bits();
    test_reclaim_then_try_range();
    test_range_sweep();
    test_again_retry();
    printf("commit try_range regression tests ok\n");
    return 0;
}
