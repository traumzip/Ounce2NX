/*
 * Host microbenchmarks for portable runtime hot paths:
 *   commit try_range, NVN command recording/walking, the IPC request path
 *   without the real kernel send, and giveback bitmap scans.
 *
 * These numbers run on the PC, so they are for relative before/after
 * comparisons, not for predicting Switch frame times. Run with
 * `make bench-host` (see docs/benchmarking.md).
 */
#define _POSIX_C_SOURCE 200809L

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "o2n/commit.h"
#include "o2n/config.h"
#include "o2n/giveback.h"
#include "o2n/ipc.h"
#include "o2n/log.h"
#include "o2n/nvn_cmd.h"

static volatile uint64_t g_sink;

static double now_sec(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void line(const char *name, double sec, uint64_t n, const char *unit)
{
    if (sec <= 0) {
        sec = 1e-9;
    }
    printf("%-38s %12.2f ns/%-7s %10.2f M%s/s\n", name, sec * 1e9 / (double)n, unit,
           (double)n / sec / 1e6, unit);
}

static uint32_t bench_map(uint64_t addr, uint64_t size)
{
    (void)addr;
    (void)size;
    return 0;
}

static void bench_commit(void)
{
    enum { CHUNKS = 8192, ITERS = 20000, SMALL_ITERS = 2000000 };
    const uint32_t shift = 16;
    const uint64_t base = 0x100000000ull;
    uint64_t cap = (uint64_t)CHUNKS << shift;
    size_t words = o2n_commit_bitmap_words(cap, shift);
    uint64_t *bitmap = calloc(words, sizeof(*bitmap));
    if (!bitmap) {
        return;
    }
    O2nCommit c;
    if (!o2n_commit_init(&c, base, cap, shift, bitmap, bench_map)) {
        free(bitmap);
        return;
    }
    __atomic_store_n(&c.limit, cap, __ATOMIC_RELEASE);
    (void)o2n_commit_range(&c, base, cap); /* map all once */

    uint64_t failed = 0;
    double t0 = now_sec();
    for (int i = 0; i < ITERS; i++) {
        g_sink += o2n_commit_try_range(&c, base, cap, &failed);
    }
    double dt = now_sec() - t0;
    line("commit try_range 512MiB mapped", dt, (uint64_t)ITERS, "call");

    /* One-chunk range: checks the fast path's setup does not slow down the
       small ranges most IPCs and SVCs use. */
    t0 = now_sec();
    for (int i = 0; i < SMALL_ITERS; i++) {
        g_sink += o2n_commit_try_range(&c, base, 1ull << shift, &failed);
    }
    dt = now_sec() - t0;
    line("commit try_range 64KiB mapped", dt, SMALL_ITERS, "call");
    free(bitmap);
}

static void nvn_rec_cb(void *ctx, uint32_t op, const void *payload, uint32_t size)
{
    (void)op;
    (void)payload;
    (void)size;
    (*(uint64_t *)ctx)++;
}

static void bench_nvn_cmd(void)
{
    enum { RECORDS = 100000, ROUNDS = 5, WALKS = 20 };
    const size_t cmd_size = 4u << 20;
    const size_t ctl_size = 1u << 20;
    uint8_t *cmd = malloc(cmd_size);
    uint8_t *ctl = malloc(ctl_size);
    if (!cmd || !ctl) {
        free(cmd);
        free(ctl);
        return;
    }

    double t0 = now_sec();
    uint64_t made = 0;
    for (int r = 0; r < ROUNDS; r++) {
        O2nNvnCmd c;
        memset(&c, 0, sizeof(c));
        o2n_nvn_cmd_init(&c, NULL);
        o2n_nvn_cmd_add_command(&c, cmd, cmd_size);
        o2n_nvn_cmd_add_control(&c, ctl, ctl_size);
        o2n_nvn_cmd_begin(&c);
        for (int i = 0; i < RECORDS; i++) {
            void *p = o2n_nvn_cmd_put(&c, 0x101, 16);
            if (!p) {
                break;
            }
            memset(p, (int)(i & 0xFF), 16);
            made++;
        }
        uint64_t h = o2n_nvn_cmd_end(&c);
        if (!h) {
            break;
        }
        o2n_nvn_cmd_fini(&c);
    }
    double dt = now_sec() - t0;
    line("nvn_cmd put 24-byte record", dt, made, "rec");

    /* Build one recording to walk repeatedly. */
    memset(cmd, 0, cmd_size);
    memset(ctl, 0, ctl_size);
    O2nNvnCmd c;
    memset(&c, 0, sizeof(c));
    o2n_nvn_cmd_init(&c, NULL);
    o2n_nvn_cmd_add_command(&c, cmd, cmd_size);
    o2n_nvn_cmd_add_control(&c, ctl, ctl_size);
    o2n_nvn_cmd_begin(&c);
    uint64_t nrec = 0;
    for (int i = 0; i < RECORDS; i++) {
        void *p = o2n_nvn_cmd_put(&c, 0x101, 16);
        if (!p) {
            break;
        }
        memset(p, (int)(i & 0xFF), 16);
        nrec++;
    }
    uint64_t handle = o2n_nvn_cmd_end(&c);
    t0 = now_sec();
    uint64_t walked = 0;
    for (int w = 0; w < WALKS && handle; w++) {
        O2nNvnWalk out;
        uint64_t count = 0;
        o2n_nvn_cmd_walk(handle, nvn_rec_cb, &count, &out);
        if (out.bad) {
            break;
        }
        walked += count;
    }
    dt = now_sec() - t0;
    line("nvn_cmd walk record", dt, walked, "rec");
    o2n_nvn_cmd_fini(&c);
    free(cmd);
    free(ctl);
}

static void bench_ipc(void)
{
    o2n_log_set_level(O2N_LOG_OFF);
    o2n_ipc_reset();
    o2n_ipc_name_handle(7, "fsp-srv");

    /* Valid TIPC request with 16 bytes of payload (the first word is 0, so
       the same buffer also parses as a successful TIPC response). */
    uint8_t msg[32];
    memset(msg, 0, sizeof(msg));
    uint32_t h0 = 16u + 1u; /* TIPC request 1 */
    uint32_t h1 = 4u;       /* 16 bytes of data */
    memcpy(msg, &h0, 4);
    memcpy(msg + 4, &h1, 4);

    enum { PARSES = 1000000, CALLS = 200000 };
    O2nIpcMsg parsed;
    double t0 = now_sec();
    for (int i = 0; i < PARSES; i++) {
        if (o2n_ipc_parse(msg, sizeof(msg), O2N_IPC_REQUEST, &parsed) == 0) {
            g_sink += parsed.cmd + parsed.payload_size;
        }
    }
    double dt = now_sec() - t0;
    line("ipc_parse TIPC", dt, PARSES, "parse");

    t0 = now_sec();
    for (int i = 0; i < CALLS; i++) {
        uint8_t copy[32];
        memcpy(copy, msg, sizeof(copy));
        O2nIpcCall c;
        o2n_ipc_begin(&c, 7, copy, sizeof(copy));
        o2n_ipc_translate(&c, copy, sizeof(copy));
        uint32_t closes[O2N_IPC_MAX_HANDLES];
        uint32_t n_close = 0;
        if (!o2n_ipc_local(&c, copy, sizeof(copy), closes, &n_close)) {
            o2n_ipc_end(&c, 0, copy, sizeof(copy), O2N_TRACE_OFF);
        }
        g_sink += n_close + c.result;
    }
    dt = now_sec() - t0;
    line("ipc begin+translate+local+end", dt, CALLS, "call");
}

static uint32_t bench_gb_unmap(uint64_t addr, uint64_t size)
{
    (void)addr;
    (void)size;
    return 0;
}

static int bench_gb_zero(const void *p, size_t n)
{
    (void)p;
    (void)n;
    return 1;
}

static void bench_giveback(void)
{
    const uint64_t base = 0x200000000ull;
    const uint64_t size = 512ull << 20; /* 8192 * 64 KiB */
    size_t words = o2n_gb_words(size);
    uint64_t *bits = calloc(words, sizeof(*bits));
    uint64_t *dropped = calloc(words, sizeof(*dropped));
    if (!bits || !dropped) {
        free(bits);
        free(dropped);
        return;
    }
    O2nGiveback g;
    if (!o2n_gb_init(&g, base, size, bits)) {
        free(bits);
        free(dropped);
        return;
    }
    g.dropped = dropped;
    const O2nGbOps ops = {bench_gb_unmap, bench_gb_unmap, bench_gb_zero};
    if (o2n_gb_drop(&g, base, size, &ops) != size) {
        free(bits);
        free(dropped);
        return;
    }

    enum { OUTS = 2000, CHECKS = 2000 };
    double t0 = now_sec();
    for (int i = 0; i < OUTS; i++) {
        g_sink += o2n_gb_out(&g, base, size);
    }
    double dt = now_sec() - t0;
    line("giveback out 512MiB", dt, OUTS, "call");

    t0 = now_sec();
    for (int i = 0; i < CHECKS; i++) {
        g_sink += o2n_gb_drop_check(&g, base, size);
    }
    dt = now_sec() - t0;
    line("giveback drop_check 512MiB", dt, CHECKS, "call");
    free(bits);
    free(dropped);
}

int main(void)
{
    printf("o2n_bench: host microbenchmarks (relative comparisons only)\n");
    bench_commit();
    bench_nvn_cmd();
    bench_ipc();
    bench_giveback();
    return 0;
}
