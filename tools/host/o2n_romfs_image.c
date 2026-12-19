/* The whole RomFS of a romfs folder as one image, in parts that FAT32 holds: <out>/0, 1, ...
   (0xFFFF0000 bytes each, the last one shorter). Copied to the SD card as romfs.o2n-image next to
   the game's romfs folder, the runtime serves it as it is (src/runtime/romfs_boot.c,
   image_start): it lists no folder, reads no index and builds no tables at boot.

   The image is built by the runtime's own code (src/common/romfs.c) and written span by span with
   o2n_romfs_span, so it holds exactly the bytes the runtime would serve from the loose files.
   Links are followed, so <romfs> may be a tree of links to files kept elsewhere (a dump's files
   with some of them replaced, for example).

   Build: make romfs-tools (build/host/o2n_romfs_image), or
          cc -O2 -Iinclude -o o2n_romfs_image tools/host/o2n_romfs_image.c src/common/romfs.c \
             src/common/util.c
   Use:   o2n_romfs_image <romfs folder> <out folder>
   Files named 0, 1, ... already in <out> are replaced or removed. The image is a copy of the
   game's data: keep it outside the tree and do not share it. Exits 0 when done, 1 on an error,
   2 on wrong usage. */
#include "o2n/romfs.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* The parts' size, as scripts/sdftp.py writes the parts of big files. The test
   (tests/test_romfs_image.py) builds the tool with a small one to cross parts cheaply. */
#ifndef O2N_IMAGE_PART
#define O2N_IMAGE_PART 0xFFFF0000ull
#endif
#define PART ((uint64_t)O2N_IMAGE_PART)

static FILE *g_out;
static unsigned g_part;
static uint64_t g_in_part, g_written;
static const char *g_dir;

static O2nRomfsEntry *g_e;
static size_t g_n, g_cap;

static void die(const char *what)
{
    fprintf(stderr, "o2n_romfs_image: %s: %s\n", what, errno ? strerror(errno) : "failed");
    exit(1);
}

static void add(const char *rel, uint64_t size, bool dir)
{
    if (g_n == g_cap) {
        g_cap = g_cap ? g_cap * 2 : 1 << 16;
        g_e = realloc(g_e, g_cap * sizeof(*g_e));
        if (!g_e) {
            die("memory");
        }
    }
    g_e[g_n].path = strdup(rel);
    if (!g_e[g_n].path) {
        die("memory");
    }
    g_e[g_n].size = size;
    g_e[g_n].dir = dir;
    g_n++;
}

/* The files and empty folders under root/rel (rel "" for root itself), paths relative to root.
   The order does not matter: o2n_romfs_build sorts them. */
static void walk(const char *root, const char *rel)
{
    char path[8192];
    snprintf(path, sizeof(path), "%s%s%s", root, rel[0] ? "/" : "", rel);
    DIR *d = opendir(path);
    if (!d) {
        die(path);
    }
    bool empty = true;
    struct dirent *de;
    while ((errno = 0, de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) {
            continue;
        }
        empty = false;
        char child[O2N_ROMFS_PATH_MAX + 256];
        int cl = snprintf(child, sizeof(child), "%s%s%s", rel, rel[0] ? "/" : "", de->d_name);
        if (cl < 0 || (size_t)cl + 1 > O2N_ROMFS_PATH_MAX) {
            errno = 0;
            fprintf(stderr, "o2n_romfs_image: %s/%s: a RomFS path is shorter than %u bytes\n", rel,
                    de->d_name, O2N_ROMFS_PATH_MAX);
            exit(1);
        }
        char full[8192 + O2N_ROMFS_PATH_MAX];
        snprintf(full, sizeof(full), "%s/%s", root, child);
        struct stat st;
        if (stat(full, &st) != 0) { /* stat, not lstat: links are followed */
            die(full);
        }
        if (S_ISDIR(st.st_mode)) {
            walk(root, child);
        } else if (S_ISREG(st.st_mode)) {
            add(child, (uint64_t)st.st_size, false);
        } else {
            errno = 0;
            fprintf(stderr, "o2n_romfs_image: %s is neither a file nor a folder\n", full);
            exit(1);
        }
    }
    if (errno) {
        die(path);
    }
    closedir(d);
    if (empty && rel[0]) {
        add(rel, 0, true);
    }
}

static void next_part(void)
{
    if (g_out && fclose(g_out) != 0) {
        die("close a part");
    }
    char p[8192];
    snprintf(p, sizeof(p), "%s/%u", g_dir, g_part++);
    g_out = fopen(p, "wb");
    if (!g_out) {
        die(p);
    }
    g_in_part = 0;
}

static void put(const void *b, uint64_t n)
{
    const uint8_t *p = (const uint8_t *)b;
    while (n) {
        if (g_in_part == PART) {
            next_part();
        }
        uint64_t k = PART - g_in_part < n ? PART - g_in_part : n;
        if (fwrite(p, 1, k, g_out) != k) {
            die("write");
        }
        g_in_part += k;
        g_written += k;
        p += k;
        n -= k;
    }
}

/* The parts of an earlier image in the out folder (names of digits only): a stale part after the
   new ones would be read as part of the image. */
static void remove_parts(void)
{
    DIR *d = opendir(g_dir);
    if (!d) {
        die(g_dir);
    }
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        size_t n = strlen(de->d_name);
        if (n == 0 || strspn(de->d_name, "0123456789") != n) {
            continue;
        }
        char p[8192];
        snprintf(p, sizeof(p), "%s/%s", g_dir, de->d_name);
        if (unlink(p) != 0) {
            die(p);
        }
    }
    closedir(d);
    errno = 0;
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: o2n_romfs_image <romfs folder> <out folder>\n");
        return 2;
    }
    const char *root = argv[1];
    g_dir = argv[2];
    walk(root, "");
    O2nRomfsImage img;
    char err[256] = "";
    if (o2n_romfs_build(g_e, (uint32_t)g_n, &img, err, sizeof(err)) != 0) {
        fprintf(stderr, "o2n_romfs_image: %s\n", err);
        return 1;
    }
    uint64_t nparts = (img.size + PART - 1) / PART;
    fprintf(stderr,
            "image: %u files, %u folders, 0x%llx bytes (%.2f GiB, %llu parts), metadata 0x%x at "
            "0x%llx\n",
            img.file_count, img.dir_count, (unsigned long long)img.size, img.size / 1073741824.0,
            (unsigned long long)nparts, img.meta_size, (unsigned long long)img.meta_offset);
    if (nparts > O2N_ROMFS_PART_MAX) {
        errno = 0;
        fprintf(stderr, "o2n_romfs_image: %llu parts, the runtime reads at most %u\n",
                (unsigned long long)nparts, O2N_ROMFS_PART_MAX);
        return 1;
    }
    if (mkdir(g_dir, 0755) != 0 && errno != EEXIST) {
        die(g_dir);
    }
    errno = 0;
    remove_parts();
    next_part();
    static uint8_t zero[1 << 16], buf[1 << 20];
    uint64_t off = 0;
    uint32_t open_file = UINT32_MAX;
    FILE *src = NULL;
    time_t last = time(NULL), t0 = last;
    while (off < img.size) {
        O2nRomfsSpan s;
        if (!o2n_romfs_span(&img, off, img.size - off, &s)) {
            die("span");
        }
        if (s.kind == O2N_ROMFS_SPAN_MEM) {
            put(s.mem, s.len);
        } else if (s.kind == O2N_ROMFS_SPAN_ZERO) {
            for (uint64_t d = 0; d < s.len;) {
                uint64_t k = s.len - d < sizeof(zero) ? s.len - d : sizeof(zero);
                put(zero, k);
                d += k;
            }
        } else {
            const char *rel = g_e[img.files[s.file].entry].path;
            if (open_file != s.file) {
                if (src) {
                    fclose(src);
                }
                char p[8192 + O2N_ROMFS_PATH_MAX];
                snprintf(p, sizeof(p), "%s/%s", root, rel);
                src = fopen(p, "rb");
                if (!src) {
                    die(p);
                }
                open_file = s.file;
            }
            if (fseeko(src, (off_t)s.file_off, SEEK_SET) != 0) {
                die(rel);
            }
            for (uint64_t d = 0; d < s.len;) {
                uint64_t k = s.len - d < sizeof(buf) ? s.len - d : sizeof(buf);
                if (fread(buf, 1, k, src) != k) {
                    errno = 0;
                    fprintf(stderr, "o2n_romfs_image: %s is shorter than when it was listed\n",
                            rel);
                    return 1;
                }
                put(buf, k);
                d += k;
            }
        }
        off += s.len;
        time_t now = time(NULL);
        if (now - last >= 10) {
            last = now;
            double rate = g_written / 1e6 / (double)(now - t0 ? now - t0 : 1);
            fprintf(stderr, "  %.1f%%  %.2f of %.2f GiB  %.0f MB/s  about %.0f min left\n",
                    100.0 * off / img.size, off / 1073741824.0, img.size / 1073741824.0, rate,
                    (img.size - off) / 1e6 / (rate > 0 ? rate : 1) / 60);
        }
    }
    if (src) {
        fclose(src);
    }
    if (fclose(g_out) != 0) {
        die("close the last part");
    }
    fprintf(stderr, "done: %u parts, 0x%llx bytes in %s\n", g_part,
            (unsigned long long)g_written, g_dir);
    return 0;
}
