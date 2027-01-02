/*
 * Read-ahead for a game's small files (romfs_read_ahead, romfs_io.c). A load
 * reads thousands of files of a few KiB each, and the card takes over a
 * millisecond to get to each one, about as long as it then reads 80 KiB in.
 * In a packed RomFS the files a game reads one after the other often lie near
 * each other. So a small read fetches a window of the pack around its place,
 * and the reads that follow come from memory. A window that was used is
 * followed by one twice as large.
 *
 * This part keeps the table of windows and decides; the caller locks it, does
 * the reads and holds the memory. Portable: tested on the host.
 */
#ifndef O2N_NEARREAD_H
#define O2N_NEARREAD_H

#include <stdbool.h>
#include <stdint.h>

#define O2N_NEAR_WINDOWS 16u
#define O2N_NEAR_SMALL 0x10000u /* a larger read goes to the card itself */
#define O2N_NEAR_MIN 0x10000u   /* a window's bytes */
#define O2N_NEAR_MAX 0x20000u   /* after one that was used */
#define O2N_NEAR_ALIGN 0x4000u  /* where one starts: the blocks the console checks a title in */
#define O2N_NEAR_BYTES (O2N_NEAR_WINDOWS * O2N_NEAR_MAX)

enum { O2N_NEAR_EMPTY, O2N_NEAR_FILLING, O2N_NEAR_READY };

typedef struct {
    uint32_t state;  /* the readers that wait for it wait on this word */
    uint32_t object; /* what it is of: a file or storage object */
    uint64_t lo, hi; /* and which bytes, hi exclusive */
    uint32_t users;  /* the reads that copy from it now */
    uint32_t used;   /* bytes copied from it so far */
    uint64_t last;   /* its last use, by the count of uses */
} O2nNearWindow;

typedef struct {
    O2nNearWindow w[O2N_NEAR_WINDOWS];
    uint64_t uses;
    /* Since the start: windows read, their bytes; reads given from one, and
       those bytes. */
    uint64_t fills, filled, gives, given;
} O2nNear;

/* What a small read of size bytes at `at` of object does; *k: the window. */
typedef enum {
    O2N_NEAR_COPY,   /* *k holds its first bytes: copy, then o2n_near_give */
    O2N_NEAR_WAIT,   /* another read is filling *k: wait and ask again */
    O2N_NEAR_FILL,   /* read [lo, hi) of *k, then o2n_near_filled */
    O2N_NEAR_DIRECT, /* every window is in use: read past them */
} O2nNearWhat;

/* end: where the bytes that may be read ahead end in the object. */
O2nNearWhat o2n_near_find(O2nNear *n, uint32_t object, uint64_t at, uint32_t size, uint64_t end,
                          uint32_t *k);

/* The read of window k is done. ok: it holds its bytes now, and the caller has
   it as after O2N_NEAR_COPY. */
void o2n_near_filled(O2nNear *n, uint32_t k, bool ok);

/* The caller copied size bytes from window k and is done with it. */
void o2n_near_give(O2nNear *n, uint32_t k, uint32_t size);

#endif
