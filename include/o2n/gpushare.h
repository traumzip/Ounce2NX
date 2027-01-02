/*
 * The game's memory behind the GPU, mapped once (src/runtime/nvn_share.c).
 *
 * The GPU driver takes about 4 GiB of nvmap handles from a process, however
 * often each one is mapped. A pool's blocks overlap (o2n/rangewin.h), and a
 * block of deko3d's makes a handle over all of its memory, so memory under
 * several blocks counted several times: a game reached the limit with little
 * more than half of that in use.
 *
 * Here each byte of a pool's memory has one handle, a piece, and blocks hold
 * the pieces under them:
 *  - a new block takes the pieces there are and gets new ones only for the
 *    gaps between them. The last block that lets go of a piece closes it;
 *  - the blocks of one pool share one GPU address range as large as the
 *    pool: memory at pool offset o lies at the range's start + o for every
 *    block. So a block over memory another one mapped maps nothing, and
 *    overlapping blocks take no addresses of their own;
 *  - images need the memory mapped again with another page kind. Those
 *    mappings have such a range each: one for block-linear images, one for
 *    each depth kind. They hold the same pieces;
 *  - pieces are found by their CPU address, so pools over the same memory
 *    share them too, and so do the pages mapped into virtual pools (their
 *    place is the caller's: o2n_gs_run).
 *
 * A piece is always mapped whole. One of another pool that reaches past the
 * new block (it would keep memory from the game that the block's pool says is
 * free), lies at another place in its 64 KiB pages or differs in how the CPU
 * caches it cannot be shared: the block then is not made here (id 0, *rc 0)
 * and the caller makes one with a handle of its own.
 *
 * One thread. No GPU driver in here (O2nGsOps): tested on the host.
 */
#ifndef O2N_GPUSHARE_H
#define O2N_GPUSHARE_H

#include <stdbool.h>
#include <stdint.h>

#define O2N_GS_PAGE 0x10000ull /* the GPU's big page */

/* The ranges of a pool: its own addresses, block-linear images, and one for
   each of deko3d's six depth kinds. */
enum { O2N_GS_PITCH, O2N_GS_GENERIC, O2N_GS_DEPTH, O2N_GS_RANGES = O2N_GS_DEPTH + 6 };

/* What the GPU driver does. The uint32_t ones return 0 or its error. */
typedef struct {
    void *ctx;
    uint32_t (*make)(void *ctx, uint64_t cpu, uint64_t size, bool cached, uint32_t *handle);
    void (*close)(void *ctx, uint32_t handle, uint64_t cpu, uint64_t size, bool cached);
    /* The whole handle at gpu; image: as block-linear memory. */
    uint32_t (*map)(void *ctx, uint32_t handle, uint64_t gpu, bool image, bool gpu_cached);
    void (*unmap)(void *ctx, uint64_t gpu);
    /* Page kind kind for [off, off + size) of the mapping at gpu. */
    uint32_t (*kind)(void *ctx, uint64_t gpu, uint64_t off, uint64_t size, uint8_t kind);
    /* GPU addresses for range r of a pool (0: none), and back. */
    uint64_t (*reserve)(void *ctx, uint32_t r, uint64_t size);
    void (*release)(void *ctx, uint32_t r, uint64_t gpu, uint64_t size);
} O2nGsOps;

typedef struct {
    uint64_t cpu, size;
    uint32_t handle;
    uint32_t refs; /* places it has in pools */
    bool cached;
} O2nGsPiece;

/* A piece's place in a pool. */
typedef struct {
    uint64_t off, size;
    O2nGsPiece *p;
    uint32_t refs; /* the pool's blocks over it */
    uint32_t in;   /* bit r: mapped in range r */
} O2nGsPlace;

typedef struct {
    uint64_t token; /* the pool's (O2nGsPool) */
    uint64_t cpu, size;
    uint64_t gpu[O2N_GS_RANGES];  /* 0: not reserved yet */
    uint8_t kind[O2N_GS_RANGES];  /* a depth range's page kind */
    bool cached, gpu_cached;
    bool given;   /* the ranges are the caller's (o2n_gs_run) */
    uint32_t blocks;
    uint32_t n, cap;
    O2nGsPlace *e; /* by offset, never overlapping */
} O2nGsGroup;

typedef struct {
    O2nGsGroup *g; /* NULL: free */
    uint64_t lo, hi;
} O2nGsBlock;

typedef struct {
    O2nGsOps ops;
    O2nGsPiece **piece; /* by CPU address, never overlapping */
    uint32_t npiece, piece_cap;
    O2nGsGroup **group; /* NULL: free */
    uint32_t ngroup;
    O2nGsBlock *block;
    uint32_t nblock;
    /* Now: bytes of the pieces, of the blocks (memory under two counts
       twice), and blocks. */
    uint64_t bytes, block_bytes;
    uint32_t blocks;
    /* Since the start: blocks that could not share (above). */
    uint32_t apart;
} O2nGpuShare;

/* The pool a block lies in. token: another value for every pool made. */
typedef struct {
    uint64_t token;
    uint64_t cpu, size;
    bool cached;     /* for the CPU */
    bool gpu_cached; /* for the GPU's L2 */
} O2nGsPool;

/* A block over [lo, hi) of pool p: its id, its pieces held but not mapped
   (o2n_gs_map); lo is a whole 64 KiB page. 0: *rc the driver's error, or 0
   when this block cannot share. *group: the pool's own place to keep where
   its ranges are, 0 before its first block. */
uint32_t o2n_gs_block(O2nGpuShare *s, const O2nGsPool *p, uint32_t *group, uint64_t lo,
                      uint64_t hi, uint32_t *rc);
/* The same over memory whose GPU addresses are the caller's (pages mapped
   into a virtual pool): one block over all of p, in ranges o2n_gs_place
   names. */
uint32_t o2n_gs_run(O2nGpuShare *s, const O2nGsPool *p, uint32_t *rc);
void o2n_gs_place(O2nGpuShare *s, uint32_t id, uint32_t r, uint64_t gpu);
/* Maps what the block holds in range r where it is not yet: 0, *gpu the
   block's address there. An error leaves what was mapped before. */
uint32_t o2n_gs_map(O2nGpuShare *s, uint32_t id, uint32_t r, uint64_t *gpu);
/* The depth range of page kind kind in the block's pool (O2N_GS_RANGES:
   the pool has six others). */
uint32_t o2n_gs_depth(O2nGpuShare *s, uint32_t id, uint8_t kind);
/* Page kind kind for [off, off + size) of the block in range r. */
uint32_t o2n_gs_kind(O2nGpuShare *s, uint32_t id, uint32_t r, uint64_t off, uint64_t size,
                     uint8_t kind);
/* The block goes: pieces no block holds any more are unmapped everywhere
   and closed. */
void o2n_gs_drop(O2nGpuShare *s, uint32_t id);
/* Whether every piece the block holds lies inside it and no other block
   holds it: the block alone decides over exactly its own memory. */
bool o2n_gs_tight(const O2nGpuShare *s, uint32_t id);
/* Frees the lists; the blocks are gone. */
void o2n_gs_free(O2nGpuShare *s);

/* Whether id names a block over size bytes at cpu. */
static inline bool o2n_gs_is(const O2nGpuShare *s, uint32_t id, uint64_t cpu, uint64_t size)
{
    const O2nGsBlock *b = id && id <= s->nblock ? &s->block[id - 1] : 0;
    return b && b->g && b->g->cpu + b->lo == cpu && b->hi - b->lo == size;
}

/* Parts of one large reserved GPU range, first fit from its start, with an
   empty page between two of them: the pools' own addresses lie together (raw
   global memory reaches 8 GiB, nvn_dk.c raw_build). */
typedef struct {
    uint64_t lo, hi;
    bool alone; /* the caller's mark (o2n_gs_part) */
} O2nGsPart;
typedef struct {
    uint64_t base, size; /* size 0: no range */
    uint32_t n, cap;
    O2nGsPart *e;
} O2nGsArena;

void o2n_gs_give(O2nGsArena *a, uint64_t gpu);

/* GPU addresses for storage buffers, in lanes.

   A shader compiled for the Switch 1 adds a storage access's 32-bit offset to
   the buffer's 64-bit start as a number without a sign. An index before the
   buffer, -1 for one, so reads or writes 4 GiB past the place it means: at
   start + 4 GiB - 4. The game's own compiler kept the sign, and the access
   went to the memory just before the buffer.

   A lane is a reserved range in two parts. Its home holds the pools' memory.
   The same memory is mapped once more, each piece O2N_GS_4G further up, which
   is behind the home. So start + 4 GiB - 4 is the buffer's start - 4, for a
   read, a write and an atomic. Where nothing is mapped, a sparse lane reads
   0, drops writes and atomics, and does not fault.

   Whatever 32-bit offset a shader adds to an address in the home, the result
   lies in the lane. What else it can reach:
   - before a pool's start: nothing for O2N_GS_GAP, the empty page between two
     parts of a home. Further back lies the pool before it;
   - before the lane's start: nothing for O2N_GS_BEFORE, by which a home ends
     short of 4 GiB;
   - memory larger than a home gets a lane with a home of its size. 4 GiB up
     from its first part lies that memory itself, so only its last 4 GiB are
     mapped once more. An index before a buffer in the first part reaches the
     memory 4 GiB further up. */
#define O2N_GS_4G (1ull << 32)
#define O2N_GS_BEFORE (64ull << 20)
#define O2N_GS_GAP O2N_GS_PAGE
#define O2N_GS_HOME (O2N_GS_4G - O2N_GS_BEFORE)
#define O2N_GS_LANES 8u
#define O2N_GS_LANE_MOST (16ull << 30) /* the largest home */
/* The runtime maps a pool in windows of this size (o2n/rangewin.h). Parts
   larger than one start at a multiple of it, so a GPU address tells how far
   into its window it lies. */
#define O2N_GS_WINDOW (2ull << 20)
typedef struct {
    O2nGsArena home;
    uint64_t span; /* home.size + 4 GiB; 0: no lane */
    bool sparse;
    uint64_t *twice; /* a bit per page of the home: what is mapped from there
                        on is mapped 4 GiB up as well */
} O2nGsLane;
typedef struct {
    void *ctx;
    /* size bytes of GPU addresses (0: none), sparse; *sparse false: the
       driver gave a plain range, on which the GPU faults where nothing is
       mapped. */
    uint64_t (*reserve)(void *ctx, uint64_t size, bool *sparse);
    /* The whole handle as pitch memory at gpu, and the mapping there gone: 0
       or the driver's error. second: 4 GiB up from where it is. */
    uint32_t (*map)(void *ctx, uint32_t handle, uint64_t gpu, bool gpu_cached, bool second);
    uint32_t (*unmap)(void *ctx, uint64_t gpu, bool second);
    O2nGsLane lane[O2N_GS_LANES];
    uint32_t twice; /* second mappings there are now */
} O2nGsLanes;

/* size bytes in the first lane with room, or in a new one. sparse: only in a
   sparse lane (a virtual pool's pages that are not mapped read 0). 0: none. */
uint64_t o2n_gs_lane_take(O2nGsLanes *l, uint64_t size, bool sparse);
/* The lane with gpu in it; NULL: none. Any thread. */
O2nGsLane *o2n_gs_lane_of(O2nGsLanes *l, uint64_t gpu);
/* The part that starts at gpu; NULL: none. */
O2nGsPart *o2n_gs_part(O2nGsArena *a, uint64_t gpu);
/* Every mapping of pool memory as pitch memory is made and taken away here,
   in a lane or not: in a lane's home with its second one. map returns the
   first one's error, and then nothing is mapped; without the second one (the
   driver refused it, or the home lies there) the place 4 GiB up stays empty.
   unmap takes away both. */
uint32_t o2n_gs_lane_map(O2nGsLanes *l, uint32_t handle, uint64_t gpu, bool gpu_cached);
uint32_t o2n_gs_lane_unmap(O2nGsLanes *l, uint64_t gpu);
/* The lanes went with the GPU address space, and every mapping in them. */
void o2n_gs_lanes_drop(O2nGsLanes *l);

/* Address ranges as raw global memory's table has them. */
typedef struct {
    uint64_t lo, hi, gpu;
    uint32_t win;
} O2nGsRaw;
/* Blocks at one pool's addresses overlap, table entries may not: of the
   entries that name GPU addresses (gpu == lo), sorted by lo, each keeps only
   what lies past the ones before it. Returns how many are left. */
uint32_t o2n_gs_raw_clip(O2nGsRaw *e, uint32_t n);

#endif
