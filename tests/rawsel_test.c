/* Host test of raw global memory's row selection (o2n/rawsel.h).
   cc -std=c11 -Wall -Wextra -Iinclude tests/rawsel_test.c src/common/rawsel.c -o /tmp/rawsel_test
   && /tmp/rawsel_test */

#include "o2n/rawsel.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail;

#define CHECK(c)                                                                                   \
    do {                                                                                           \
        if (!(c)) {                                                                                \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                    \
            g_fail++;                                                                              \
        }                                                                                          \
    } while (0)

/* Row k: lo = k << 20 (its identity), cpu as given. */
static void fill(O2nRawRow *e, uint32_t n, const bool *cpu)
{
    for (uint32_t k = 0; k < n; k++) {
        e[k] = (O2nRawRow){(uint64_t)k << 20, ((uint64_t)k << 20) + 0x1000, 0x100000000ull + k, 0,
                           cpu[k]};
    }
}

/* The rows kept are the originals in order, every non-CPU row kept unless
   CPU rows ran out, and the CPU rows left out are the last ones. */
static void check_pick(const bool *cpu, uint32_t n, uint32_t cap)
{
    O2nRawRow *e = malloc(sizeof(*e) * (n ? n : 1));
    fill(e, n, cpu);
    uint32_t c_out = 99, t_out = 99;
    uint32_t m = o2n_raw_pick(e, n, cap, &c_out, &t_out);
    uint32_t ncpu = 0;
    for (uint32_t k = 0; k < n; k++) {
        ncpu += cpu[k];
    }
    CHECK(m == (n < cap ? n : cap));
    CHECK(m + c_out + t_out == n);
    if (n <= cap) {
        CHECK(c_out == 0 && t_out == 0);
    } else {
        CHECK(c_out == (n - cap < ncpu ? n - cap : ncpu));
    }
    CHECK(t_out == 0 || c_out == ncpu);
    /* A subsequence of the originals, in order. */
    uint32_t prev = 0;
    for (uint32_t k = 0; k < m; k++) {
        uint32_t id = (uint32_t)(e[k].lo >> 20);
        CHECK(k == 0 || id > prev);
        CHECK(id < n && e[k].cpu == cpu[id] && e[k].gpu == 0x100000000ull + id);
        prev = id;
    }
    /* Without a tail cut: every non-CPU row is there, and every CPU row
       left out comes after every CPU row kept. */
    if (!t_out) {
        uint32_t gpu_kept = 0, last_cpu_kept = 0;
        bool any_cpu = false;
        for (uint32_t k = 0; k < m; k++) {
            gpu_kept += !e[k].cpu;
            if (e[k].cpu) {
                last_cpu_kept = (uint32_t)(e[k].lo >> 20);
                any_cpu = true;
            }
        }
        CHECK(gpu_kept == n - ncpu);
        uint32_t cpu_left = 0;
        for (uint32_t id = 0; id < n; id++) {
            if (cpu[id] && (!any_cpu || id > last_cpu_kept)) {
                cpu_left++;
            }
        }
        CHECK(cpu_left == c_out);
    }
    free(e);
}

static void test_pick_fixed(void)
{
    bool cpu[16];
    /* Fits: nothing changes. */
    memset(cpu, 1, sizeof(cpu));
    check_pick(cpu, 16, 16);
    check_pick(cpu, 0, 16);
    /* Two too many, CPU rows at 1, 5, 9, 13: 9 and 13 go. */
    memset(cpu, 0, sizeof(cpu));
    cpu[1] = cpu[5] = cpu[9] = cpu[13] = true;
    O2nRawRow e[16];
    fill(e, 16, cpu);
    uint32_t c, t, m = o2n_raw_pick(e, 16, 14, &c, &t);
    CHECK(m == 14 && c == 2 && t == 0);
    for (uint32_t k = 0; k < m; k++) {
        uint32_t id = (uint32_t)(e[k].lo >> 20);
        CHECK(id != 9 && id != 13);
    }
    check_pick(cpu, 16, 14);
    /* Six too many, four CPU rows: all four go, then the last two rows. */
    fill(e, 16, cpu);
    m = o2n_raw_pick(e, 16, 10, &c, &t);
    CHECK(m == 10 && c == 4 && t == 2);
    CHECK((e[9].lo >> 20) == 12); /* 0 2 3 4 6 7 8 10 11 12; 14, 15 cut */
    check_pick(cpu, 16, 10);
    /* No CPU rows: the tail goes, as before. */
    memset(cpu, 0, sizeof(cpu));
    fill(e, 16, cpu);
    m = o2n_raw_pick(e, 16, 12, &c, &t);
    CHECK(m == 12 && c == 0 && t == 4 && (e[11].lo >> 20) == 11);
}

/* One pool walk's worth: a GPU row per block, then CPU rows per run of
   windows, past the table's 8191 rows. */
static void test_pick_big(void)
{
    enum { N = 8484 };
    static bool cpu[N];
    for (uint32_t k = 0; k < N; k++) {
        cpu[k] = (k % 3) == 2;
    }
    check_pick(cpu, N, 8191);
    O2nRawRow *e = malloc(sizeof(*e) * N);
    fill(e, N, cpu);
    uint32_t c, t, m = o2n_raw_pick(e, N, 8191, &c, &t);
    CHECK(m == 8191 && c == N - 8191 && t == 0);
    free(e);
}

static void test_pick_random(void)
{
    srand(12345);
    for (int round = 0; round < 2000; round++) {
        uint32_t n = (uint32_t)(rand() % 300);
        uint32_t cap = (uint32_t)(rand() % 300) + 1;
        int share = rand() % 4; /* none, few, half, all CPU */
        bool cpu[300];
        for (uint32_t k = 0; k < n; k++) {
            cpu[k] = share == 3 ? true : share == 0 ? false : (rand() % (share == 1 ? 8 : 2)) == 0;
        }
        check_pick(cpu, n, cap);
    }
}

static void test_merge(void)
{
    /* Unsorted, touching, overlapping, inside another, empty, apart. */
    O2nRawSpan s[] = {
        {0x40000, 0x50000}, {0x00000, 0x10000}, {0x10000, 0x20000}, {0x90000, 0x90000},
        {0x48000, 0x60000}, {0x42000, 0x44000}, {0x80000, 0x88000}, {0x20000, 0x30000},
    };
    uint32_t n = o2n_raw_merge(s, sizeof(s) / sizeof(s[0]));
    CHECK(n == 3);
    CHECK(s[0].lo == 0x00000 && s[0].hi == 0x30000);
    CHECK(s[1].lo == 0x40000 && s[1].hi == 0x60000);
    CHECK(s[2].lo == 0x80000 && s[2].hi == 0x88000);
    /* A pool mapped whole, a run at a time in reverse: one span. */
    O2nRawSpan w[64];
    for (uint32_t k = 0; k < 64; k++) {
        w[k] = (O2nRawSpan){(63 - k) * 0x10000ull, (64 - k) * 0x10000ull};
    }
    n = o2n_raw_merge(w, 64);
    CHECK(n == 1 && w[0].lo == 0 && w[0].hi == 0x400000);
    /* Holes stay holes. */
    for (uint32_t k = 0; k < 64; k++) {
        w[k] = (O2nRawSpan){k * 0x20000ull, k * 0x20000ull + 0x10000};
    }
    n = o2n_raw_merge(w, 64);
    CHECK(n == 64 && w[63].lo == 63 * 0x20000ull);
    CHECK(o2n_raw_merge(w, 0) == 0);
    O2nRawSpan one = {5, 5};
    CHECK(o2n_raw_merge(&one, 1) == 0);
}

int main(void)
{
    test_pick_fixed();
    test_pick_big();
    test_pick_random();
    test_merge();
    if (g_fail) {
        printf("rawsel: %d failure(s)\n", g_fail);
        return 1;
    }
    printf("rawsel: all passed\n");
    return 0;
}
