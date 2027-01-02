/* The read trace's file, see o2n/readtrace.h. */

#include "o2n/readtrace.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "o2n/boot.h"
#include "o2n/log.h"
#include "o2n/romfs_io.h"

#define RING 16384u               /* records: a load reads some 2,000 files in 10 s */
#define RECORDS_MAX (256u << 10)  /* in the file */

static O2nReadRec *g_ring;
static uint8_t *g_named; /* a bit a file: its name is in the file */
static uint32_t g_done, g_written, g_lost;
static char g_path[96];

void o2n_romfs_trace_start(void)
{
    uint32_t read, files;
    o2n_romfs_io_files(&read, &files);
    snprintf(g_path, sizeof(g_path), "%s/" O2N_READTRACE_NAME, o2n_log_dir());
    remove(g_path); /* a run's file is its own */
    if (!files) {
        return;
    }
    g_ring = calloc(RING, sizeof(*g_ring));
    g_named = calloc((files + 7) / 8, 1);
    FILE *f = g_ring && g_named ? fopen(g_path, "wb") : NULL;
    const bool ok = f && fwrite(O2N_READTRACE_MAGIC, 8, 1, f) == 1;
    if (f && fclose(f) == 0 && ok) {
        o2n_romfs_io_trace(g_ring, RING);
        O2N_INFO("romfs: each read is noted in %s", g_path);
        return;
    }
    O2N_ERR("romfs: no read trace: no memory, or %s cannot be written", g_path);
    free(g_ring);
    free(g_named);
    g_ring = NULL;
}

static void put_name(FILE *f, const O2nRomfsServe *s, uint32_t file)
{
    const O2nRomfsImage *img = s->img;
    if (file >= img->file_count || (g_named[file >> 3] & 1u << (file & 7))) {
        return;
    }
    g_named[file >> 3] |= (uint8_t)(1u << (file & 7));
    const O2nRomfsFile *e = &img->files[file];
    const char *name = s->names && s->names[e->entry] ? s->names[e->entry] : "?";
    const size_t len = strlen(name);
    const O2nReadRec r = {.file = file,
                          .size = e->size > UINT32_MAX ? UINT32_MAX : (uint32_t)e->size,
                          .off = (uint32_t)(e->offset >> 4),
                          .thread = (uint16_t)len};
    static const char zero[4];
    fwrite(&r, sizeof(r), 1, f);
    fwrite(name, 1, len, f);
    fwrite(zero, 1, -len & 3, f);
}

void o2n_romfs_trace_pump(void)
{
    if (!g_ring || g_written >= RECORDS_MAX) {
        return;
    }
    const uint32_t n = o2n_romfs_io_traced();
    if (n == g_done) {
        return;
    }
    if (n - g_done > RING - 256u) {
        /* The game wrote over what was not taken yet. */
        g_lost += n - g_done - RING / 2;
        g_done = n - RING / 2;
        O2N_INFO("romfs: read trace: %u reads are not in it", g_lost);
    }
    FILE *f = fopen(g_path, "ab");
    if (!f) {
        return;
    }
    const O2nRomfsServe *s = o2n_romfs_io_base();
    for (; g_done != n; g_done++) {
        O2nReadRec *r = &g_ring[g_done & (RING - 1)];
        if (!__atomic_load_n(&r->took, __ATOMIC_ACQUIRE)) {
            break; /* claimed, not filled in yet: the next time */
        }
        const O2nReadRec c = *r;
        __atomic_store_n(&r->took, 0, __ATOMIC_RELEASE);
        put_name(f, s, c.file);
        fwrite(&c, sizeof(c), 1, f);
        g_written++;
    }
    fclose(f);
    if (g_written >= RECORDS_MAX) {
        O2N_INFO("romfs: read trace: %u reads are in %s, its last", g_written, g_path);
    }
}
