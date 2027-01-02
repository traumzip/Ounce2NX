/*
 * What the shader prefetch keeps (src/common/readahead.c): the pack entries of
 * shaders the game has registered, read ahead of their first draw. Portable:
 * tested on the host. The caller locks it and does the reads.
 *
 * Games register most shaders long before they draw with them, and a shader
 * takes about three times the room unpacked. So an entry is kept as it is
 * stored in the pack. Games also draw with their shaders for the first time
 * nearly in the order they registered them. So when one is taken, the next
 * O2N_READAHEAD_NEXT are unpacked by the reader while the draws go on, as
 * far as there is room. One the draws have passed by goes back to its stored
 * form when its room is needed. When the stored ones alone do not fit, the
 * oldest go altogether.
 */
#ifndef O2N_READAHEAD_H
#define O2N_READAHEAD_H

#include <stdbool.h>
#include <stdint.h>

#include "o2n/nvn_pack.h"

#define O2N_READAHEAD_ENTS 3500u
#define O2N_READAHEAD_HASH 1024u
#define O2N_READAHEAD_NEXT 16u

/* Where an entry is; the first ones are the lists it can be on. */
enum {
    O2N_RA_FREE,
    O2N_RA_QUEUED, /* asked for, not read yet */
    O2N_RA_SHUT,   /* read, as stored */
    O2N_RA_WANTED, /* the same, to be unpacked next */
    O2N_RA_OPEN,   /* unpacked (and as stored, unless the pack is not compressed) */
    O2N_RA_LISTS,
    O2N_RA_BUSY = O2N_RA_LISTS, /* the reader has it: read or unpacked right now */
};

/* The lists hold index + 1, 0 is none. */
typedef struct {
    uint64_t key;
    uint8_t *raw;      /* as stored (malloc) */
    uint8_t *buf;      /* unpacked (malloc) */
    uint32_t raw_size;
    uint32_t size;     /* unpacked, known from the read on */
    uint32_t asked;    /* the caller's time of the request */
    uint32_t near;     /* the count of takes when one shortly before it was taken */
    uint16_t prev, next;    /* on its state's list */
    uint16_t before, after; /* in the order of the requests */
    uint16_t chain;         /* same hash */
    uint8_t state;
} O2nReadAheadEnt;

typedef struct {
    O2nReadAheadEnt e[O2N_READAHEAD_ENTS];
    uint16_t head[O2N_READAHEAD_HASH];
    uint16_t first[O2N_RA_LISTS], last[O2N_RA_LISTS];
    uint16_t newest; /* request */
    bool ready;
    uint32_t bytes, limit; /* kept, the most to keep */
    uint32_t takes;
    uint64_t evicted;      /* thrown out unused */
} O2nReadAhead;

/* Keeps at most limit bytes from now on. The first call makes it ready. */
void o2n_ra_init(O2nReadAhead *a, uint32_t limit);

/* The entry of key, NULL when there is none. */
O2nReadAheadEnt *o2n_ra_find(O2nReadAhead *a, uint64_t key);

/* Queues a read of key. False when it is there already or nothing can go for
   it (*dropped: every entry waits for its read). */
bool o2n_ra_ask(O2nReadAhead *a, uint64_t key, uint32_t now, bool *dropped);

/* The reader's next work, NULL when there is none: an entry to unpack (it has
   raw), else one to read. It stays the reader's (O2N_RA_BUSY) until
   o2n_ra_done. */
O2nReadAheadEnt *o2n_ra_next(O2nReadAhead *a);

/* The reader is done with e, which now holds raw as stored (NULL when the
   pack stores it unpacked) and buf unpacked (NULL when it is not); size is
   its unpacked size either way. Others make room for it. With neither, e is
   gone. */
void o2n_ra_done(O2nReadAhead *a, O2nReadAheadEnt *e, uint8_t *raw, uint32_t raw_size,
                 uint8_t *buf, uint32_t size);

/* Takes e, which the reader does not have, out for good; raw and buf are the
   caller's to free. True when the reader has more to do: the entries after
   it are to be unpacked. */
bool o2n_ra_take(O2nReadAhead *a, O2nReadAheadEnt *e, uint8_t **raw, uint8_t **buf);

/* What one read brings. The card takes over a millisecond to get to a place,
   about as long as it reads 80 KiB in, and a stored shader has a few KiB. So
   the wanted entries near one in the pack are read with it: those of the same
   O2N_READAHEAD_RUN bytes of the file, as far as there is one at least every
   O2N_READAHEAD_GAP. O2N_READAHEAD_ONE where no other request waits: a draw
   may wait for this one. */
#define O2N_READAHEAD_RUN (512u << 10)
#define O2N_READAHEAD_ONE (128u << 10)
#define O2N_READAHEAD_GAP (64u << 10)

/* Where entry i of a pack's index ends in the file; z: the pack is compressed
   (its index has count + 1 rows). */
static inline uint32_t o2n_ra_end(const O2nPackIndex *ix, uint32_t i, bool z)
{
    return z ? ix[i + 1].off : ix[i].off + ix[i].size;
}

/* The entries *first to *last of an index of count entries are to be read in
   one go for entry `at`: the first and the last of them are wanted, or `at`.
   All start in the same `len` bytes of the file. */
void o2n_ra_run(const O2nPackIndex *ix, uint32_t count, bool z, uint32_t at, uint32_t len,
                bool (*want)(const void *ctx, uint64_t key), const void *ctx, uint32_t *first,
                uint32_t *last);

#endif
