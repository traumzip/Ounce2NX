/*
 * Address spans that do not overlap, sorted, for "which span holds this
 * address" from any thread while one writer thread changes them (a sequence
 * count: a reader that sees the writer at work, or the count change under
 * it, tries again and after a few tries gives up). nvn.c keeps the GPU
 * memory blocks the runtime gave the game in one, so a buffer address the
 * game gives is found with a binary search instead of a walk over every pool
 * (nvn.c, game_buf_addr), and the replay finds the CPU address of GPU
 * memory the same way (each span keeps its block's pool offset in aux).
 *
 * The spans lie in chunks of O2N_SPANSET_CHUNK, and a list of the chunks by
 * their first address leads to each: an add or a drop moves the spans of one
 * chunk, however many spans there are. The set grows with them, limited only
 * by memory.
 * Portable: tested on the host.
 */
#ifndef O2N_SPANSET_H
#define O2N_SPANSET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define O2N_SPANSET_CHUNK 128u /* spans in a chunk */
/* Chunks and places in the list of chunks the set holds itself; past them the
   writer gets memory (alloc): chunks O2N_SPANSET_CHUNKS at a time, the list
   twice as long each time. */
#define O2N_SPANSET_CHUNKS 32u
#define O2N_SPANSET_LIST 64u

typedef struct {
    uint64_t lo, hi; /* [lo, hi) */
    uint32_t tag, aux; /* aux: the writer's own value for the span */
} O2nSpan;

typedef struct O2nSpanChunk {
    uint32_t n;
    struct O2nSpanChunk *next; /* of the free ones (the writer) */
    O2nSpan e[O2N_SPANSET_CHUNK];
} O2nSpanChunk;

typedef struct {
    uint64_t lo; /* of the chunk's first span */
    O2nSpanChunk *c;
} O2nSpanRef;

/* The list of chunks: its room, then the places. Written whole before the set
   points at it: a reader gets both from one pointer. */
typedef struct O2nSpanList {
    uint64_t cap;
    O2nSpanRef r[];
} O2nSpanList;

typedef struct {
    uint32_t seq;    /* odd while the writer changes the spans */
    uint32_t nc;     /* chunks in the list */
    uint32_t lost;   /* an add found no memory or overlapped a span: finds give up */
    uint32_t n;      /* spans (the writer) */
    uint32_t chunks; /* chunks the set has in all (the writer) */
    uint32_t deep;   /* changes under way, one inside another (the writer) */
    O2nSpanList *list;   /* NULL before the first add */
    O2nSpanChunk *spare; /* free chunks (the writer) */
    /* Where more chunks and lists come from (NULL: malloc). Never given back:
       a reader may still be in them. */
    void *(*alloc)(size_t size);
    struct {
        uint64_t cap;
        O2nSpanRef r[O2N_SPANSET_LIST];
    } list0;
    O2nSpanChunk c0[O2N_SPANSET_CHUNKS];
} O2nSpanSet;

/* The writer (one thread). Adds [lo, hi) with tag and aux; an empty span is
   left out. False when there was no memory for it or it overlaps a span:
   then lost is set and every later find gives up (the caller falls back to
   its own search). */
bool o2n_spanset_add(O2nSpanSet *s, uint64_t lo, uint64_t hi, uint32_t tag, uint32_t aux);
/* The writer. As o2n_spanset_add, but [lo, hi) may overlap or touch spans of
   its own tag whose aux counts on from the same place (aux: 4 KiB pages from
   the tag's start, so both name the same memory where they meet): they
   become one span. Overlapping any other span is refused as an add is. */
bool o2n_spanset_join(O2nSpanSet *s, uint64_t lo, uint64_t hi, uint32_t tag, uint32_t aux);
/* Spans the set has room for now. */
uint32_t o2n_spanset_cap(const O2nSpanSet *s);
/* The writer. Takes out the span that begins at lo, if its tag is tag;
   whether there was one. */
bool o2n_spanset_drop_at(O2nSpanSet *s, uint64_t lo, uint32_t tag);
/* The writer. Takes out every span with tag, by a walk over all of them;
   returns how many. */
uint32_t o2n_spanset_drop(O2nSpanSet *s, uint32_t tag);
/* Any thread. 1: a span holds a (*tag its tag), 0: none does, -1: no answer
   (the writer was at work for every try, or lost is set). */
int o2n_spanset_find(const O2nSpanSet *s, uint64_t a, uint32_t *tag);
/* Any thread. As o2n_spanset_find, with the whole span (lo, hi, tag, aux)
   in *out when one holds a. */
int o2n_spanset_find_span(const O2nSpanSet *s, uint64_t a, O2nSpan *out);

#endif
