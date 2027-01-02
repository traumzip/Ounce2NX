/*
 * The game's memory mapped for the GPU once (o2n/gpushare.h; gpu_map_once).
 *
 * deko3d makes an nvmap handle over the whole memory of each of its blocks
 * and maps it at an address of its own. The GPU driver takes about 4 GiB of
 * handles from a process and refuses the next one (error 0x3000f). It counts
 * a handle once, whole, however often and in how many places it is mapped.
 *
 * So a block over a game's pool gets handles shared with the pool's other
 * blocks. deko3d still makes the block, and everything that uses one stays
 * as it is: only the four libnx calls deko3d makes one with are wrapped
 * (app/Makefile). Just before, the runtime says which pool memory the block
 * is for (o2n_nvn_share_ask); nvMapCreate then answers with a made-up handle
 * that names the shared block, which nvAddressSpaceMap maps in the pool's own
 * GPU address range and nvMapClose lets go of. Any other handle goes to the
 * driver as before, and so does a block that cannot share, but for its
 * address.
 *
 * The addresses come from lanes (o2n/gpushare.h), where the pools' memory is
 * mapped once more 4 GiB further up, for shaders that index a storage buffer
 * before its start. Virtual pools take theirs there too (nvn_vpool.c).
 *
 * The boot self-test decides whether games' blocks are made this way
 * (nvn_selftest.c share_test, g_nvn_share_test). The wraps also count every
 * nvmap handle of the process, for the memory status. Service thread, but
 * for that count.
 */

#include <switch.h>

#include <string.h>

#include "nvn_priv.h"
#include "o2n/gfx.h"
#include "o2n/log.h"
#include "o2n/nvn_vmap.h"

_Static_assert(O2N_GS_PAGE == O2N_VMAP_PAGE, "deko3d's page size");
_Static_assert(O2N_GS_WINDOW == 1ull << NVN_RANGE_SHIFT, "o2n/rangewin.h");

Result __real_nvMapCreate(NvMap *m, void *cpu, u32 size, u32 align, NvKind kind, bool cached);
void __real_nvMapClose(NvMap *m);
Result __real_nvAddressSpaceMap(NvAddressSpace *as, u32 handle, bool gpu_cached, NvKind kind,
                                iova_t *iova);
Result __real_nvAddressSpaceUnmap(NvAddressSpace *as, iova_t iova);

uint8_t g_nvn_share_test;
static bool g_on = true; /* gpu_map_once */

/* --- every handle of the process -------------------------------------------- */

static uint64_t g_bytes, g_peak, g_refused_at;
static uint32_t g_handles;

static Result handle_make(NvMap *m, void *cpu, u32 size, u32 align, NvKind kind, bool cached)
{
    Result rc = __real_nvMapCreate(m, cpu, size, align, kind, cached);
    if (R_SUCCEEDED(rc)) {
        uint64_t now = __atomic_add_fetch(&g_bytes, size, __ATOMIC_RELAXED);
        uint64_t top = __atomic_load_n(&g_peak, __ATOMIC_RELAXED);
        while (now > top && !__atomic_compare_exchange_n(&g_peak, &top, now, true,
                                                         __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
        }
        __atomic_fetch_add(&g_handles, 1, __ATOMIC_RELAXED);
    }
    return rc;
}

static void handle_close(NvMap *m)
{
    /* One of another process (no CPU address) was not counted. */
    if (m->has_init && m->cpu_addr && m->handle != UINT32_MAX) {
        __atomic_fetch_sub(&g_bytes, m->size, __ATOMIC_RELAXED);
        __atomic_fetch_sub(&g_handles, 1, __ATOMIC_RELAXED);
    }
    __real_nvMapClose(m);
}

/* --- the GPU driver for o2n/gpushare.h ----------------------------------------- */

static NvAddressSpace *g_as; /* deko3d's; NULL before the first pool */

static uint64_t range_reserve(uint64_t size)
{
    iova_t at = 0;
    return R_SUCCEEDED(nvAddressSpaceAlloc(g_as, false, size, &at)) ? at : 0;
}

/* A sparse range takes page tables from the GPU driver's memory: 276 KiB for
   1 GiB, 1104 KiB for 4 GiB and 3520 KiB for 16 GiB, measured; a plain one
   nothing. The driver stops the whole system when that memory is used up. So
   a lane that would leave the game less than LANE_LEAVES of it is made plain,
   and no second mapping is made once there is less. */
#define LANE_TABLES(size) (((size) >> 30) * (276u << 10) + (276u << 10))
#define LANE_LEAVES (4u << 20)

static uint64_t lane_reserve(void *ctx, uint64_t size, bool *sparse)
{
    (void)ctx;
    static bool told;
    char before[96], after[96];
    uint32_t sz[4], err;
    o2n_nv_status_text(before, sizeof(before));
    /* The first size counts down from the whole as blocks are made. */
    const bool tight = o2n_nv_status(sz, &err) == 0 && sz[0] < LANE_TABLES(size) + LANE_LEAVES;
    iova_t at = 0;
    const u64 t0 = armGetSystemTick();
    Result rc = tight ? 0 : nvAddressSpaceAlloc(g_as, true, size, &at);
    *sparse = !tight && R_SUCCEEDED(rc);
    if (*sparse) {
        o2n_nv_status_text(after, sizeof(after));
        O2N_INFO_LONG("NVN: GPU addresses 0x%lx..0x%lx for memory pools, each mapped once more "
                      "4 GiB further up: a shader's index before a storage buffer's start finds "
                      "the memory there (sparse, %lu us; GPU driver memory %s before, %s after)",
                      (unsigned long)at, (unsigned long)(at + size),
                      (unsigned long)(armTicksToNs(armGetSystemTick() - t0) / 1000), before, after);
        return at;
    }
    at = range_reserve(size);
    if (!told) {
        told = true;
        o2n_log_long(O2N_LOG_ERROR,
                     "NVN: no sparse GPU addresses of 0x%lx bytes for memory pools (%s, 0x%x; GPU "
                     "driver memory %s); %s",
                     (unsigned long)size, tight ? "they would leave too little" : "refused", rc,
                     before,
                     at ? "plain ones are used: a shader's index before a memory pool's start "
                          "stops the GPU"
                        : "nor plain ones, the driver picks each block's: a shader's index before "
                          "a storage buffer's start stops the GPU");
    }
    return at;
}

/* The second mappings 4 GiB up: made since the start, refused or left out, and
   the time the driver took to make them and to take them away. Service
   thread; the memory status reads them. */
static uint32_t g_twice_made, g_twice_not;
static uint64_t g_twice_ticks;
static O2nGsLanes g_lanes;

/* Whether the driver has the memory for one more. A mapping in a sparse lane
   takes next to none (the page tables are there), one in a plain lane its page
   tables: asked each time there and after a no, else at every 64th. */
static bool twice_fits(uint64_t gpu)
{
    static bool low;
    const O2nGsLane *e = o2n_gs_lane_of(&g_lanes, gpu);
    uint32_t sz[4], err;
    if (low || !(e && e->sparse) || !(g_twice_made & 63)) {
        low = o2n_nv_status(sz, &err) == 0 && sz[0] < LANE_LEAVES;
    }
    return !low;
}

static uint32_t lane_map(void *ctx, uint32_t handle, uint64_t gpu, bool gpu_cached, bool second)
{
    (void)ctx;
    if (!second) {
        return nvAddressSpaceMapFixed(g_as, handle, gpu_cached, NvKind_Pitch, gpu);
    }
    const u64 t0 = armGetSystemTick();
    const bool fits = twice_fits(gpu);
    Result rc = fits ? nvAddressSpaceMapFixed(g_as, handle, gpu_cached, NvKind_Pitch, gpu)
                     : MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    __atomic_add_fetch(&g_twice_ticks, armGetSystemTick() - t0, __ATOMIC_RELAXED);
    if (R_SUCCEEDED(rc)) {
        __atomic_add_fetch(&g_twice_made, 1, __ATOMIC_RELAXED);
    } else if (__atomic_add_fetch(&g_twice_not, 1, __ATOMIC_RELAXED) == 1) {
        O2N_ERR("NVN: memory at GPU 0x%lx could not be mapped once more 4 GiB further up (%s, "
                "0x%x): a shader's index before a storage buffer there does not find it (the "
                "memory status counts these)",
                (unsigned long)(gpu - O2N_GS_4G),
                fits ? "refused" : "the GPU driver has too little memory left", rc);
    }
    return rc;
}

static uint32_t lane_unmap(void *ctx, uint64_t gpu, bool second)
{
    (void)ctx;
    const u64 t0 = armGetSystemTick();
    Result rc = __real_nvAddressSpaceUnmap(g_as, gpu);
    if (second) {
        __atomic_add_fetch(&g_twice_ticks, armGetSystemTick() - t0, __ATOMIC_RELAXED);
        if (R_FAILED(rc)) {
            O2N_ERR("NVN: unmapping GPU pages at 0x%lx, mapped once more there, failed: 0x%x",
                    (unsigned long)gpu, rc);
        }
    }
    return rc;
}

static O2nGsLanes g_lanes = {.reserve = lane_reserve, .map = lane_map, .unmap = lane_unmap};
static bool g_lanes_on;

void o2n_nvn_lanes_on(bool on)
{
    g_lanes_on = on;
}

static bool ready(void)
{
    if (!g_as) {
        g_as = o2n_nvn_dev_as();
    }
    return g_as != NULL;
}

uint64_t o2n_nvn_lane_take(uint64_t size)
{
    return g_lanes_on && ready() ? o2n_gs_lane_take(&g_lanes, size, true) : 0;
}

uint32_t o2n_nvn_gpu_map(uint32_t handle, uint64_t gpu, bool gpu_cached)
{
    return ready() ? o2n_gs_lane_map(&g_lanes, handle, gpu, gpu_cached)
                   : MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
}

uint32_t o2n_nvn_gpu_unmap(uint64_t gpu)
{
    return ready() ? o2n_gs_lane_unmap(&g_lanes, gpu)
                   : MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
}

bool o2n_nvn_lane_give(uint64_t gpu)
{
    O2nGsLane *l = o2n_gs_lane_of(&g_lanes, gpu);
    if (l) {
        o2n_gs_give(&l->home, gpu);
    }
    return l != NULL;
}

static uint64_t op_reserve(void *ctx, uint32_t r, uint64_t size)
{
    (void)ctx;
    return !ready()           ? 0
           : r == O2N_GS_PITCH ? o2n_gs_lane_take(&g_lanes, size, false)
                               : range_reserve(size);
}

static void op_release(void *ctx, uint32_t r, uint64_t gpu, uint64_t size)
{
    (void)ctx;
    if (r == O2N_GS_PITCH) {
        o2n_nvn_lane_give(gpu);
        return;
    }
    Result rc = nvAddressSpaceFree(g_as, gpu, size);
    if (R_FAILED(rc)) {
        O2N_ERR("NVN: freeing a memory pool's GPU range at 0x%lx failed: 0x%x", (unsigned long)gpu,
                rc);
    }
}

static uint32_t op_make(void *ctx, uint64_t cpu, uint64_t size, bool cached, uint32_t *handle)
{
    (void)ctx;
    NvMap m;
    memset(&m, 0, sizeof(m));
    Result rc = handle_make(&m, (void *)(uintptr_t)cpu, (u32)size, (u32)O2N_GS_PAGE, NvKind_Pitch,
                            cached);
    *handle = m.handle;
    return rc;
}

static void op_close(void *ctx, uint32_t handle, uint64_t cpu, uint64_t size, bool cached)
{
    (void)ctx;
    NvMap m;
    memset(&m, 0, sizeof(m));
    m.handle = handle;
    m.size = (u32)size;
    m.cpu_addr = (void *)(uintptr_t)cpu;
    m.kind = NvKind_Pitch;
    m.has_init = true;
    m.is_cpu_cacheable = cached;
    handle_close(&m);
}

static uint32_t op_map(void *ctx, uint32_t handle, uint64_t gpu, bool image, bool gpu_cached)
{
    (void)ctx;
    if (!image || !ready()) {
        return o2n_nvn_gpu_map(handle, gpu, gpu_cached);
    }
    return nvAddressSpaceMapFixed(g_as, handle, gpu_cached, NvKind_Generic_16BX2, gpu);
}

static void op_unmap(void *ctx, uint64_t gpu)
{
    (void)ctx;
    Result rc = o2n_nvn_gpu_unmap(gpu);
    if (R_FAILED(rc)) {
        O2N_ERR("NVN: unmapping GPU pages at 0x%lx failed: 0x%x", (unsigned long)gpu, rc);
    }
}

static uint32_t op_kind(void *ctx, uint64_t gpu, uint64_t off, uint64_t size, uint8_t kind)
{
    (void)ctx;
    return nvAddressSpaceModify(g_as, gpu, off, size, (NvKind)kind);
}

static O2nGpuShare g_share = {
    .ops = {NULL, op_make, op_close, op_map, op_unmap, op_kind, op_reserve, op_release}};

/* --- shared blocks in deko3d's hands ------------------------------------------- */

bool o2n_nvn_lane_sparse(uint64_t gpu, uint64_t *at)
{
    const O2nGsLane *l = o2n_gs_lane_of(&g_lanes, gpu);
    *at = l ? gpu - l->home.base : 0;
    return l && l->sparse;
}

/* A made-up handle: the shared block's id. The driver's own count up from
   small numbers. */
#define MADE_UP 0xE0000000u
#define MADE_UP_ID 0x0FFFFFFFu

bool o2n_nvn_shared(uint32_t handle)
{
    return (handle & ~MADE_UP_ID) == MADE_UP;
}

bool o2n_nvn_share_on(void)
{
    uint8_t t = __atomic_load_n(&g_nvn_share_test, __ATOMIC_ACQUIRE);
    return g_on && (t == 1 || t == 3) && o2n_nvn_own_images();
}

void o2n_nvn_set_map_once(bool on)
{
    g_on = on;
}

/* The block being asked for: by this thread, over this memory. */
static struct {
    void *tls; /* NULL: none */
    bool any;  /* over deko3d's own memory (o2n_nvn_lane_ask): pool and the rest not set */
    bool share;
    O2nGsPool pool;
    uint32_t *group;
    uint64_t lo, hi;
} g_ask;

/* The handle just made for such a block that does not share: it is mapped
   next, and gets its address from a lane as well. 0: none. */
static uint32_t g_alone, g_alone_size;

static O2nGsPool pool_of(uint32_t slot, uint64_t off, uint64_t size)
{
    const NvnPoolHost *h = nvn_pool(slot);
    return (O2nGsPool){.token = (uint64_t)h->serial << 32 | slot,
                       .cpu = (uint64_t)(uintptr_t)h->cpu + off,
                       .size = size,
                       .cached = o2n_nvn_pool_cpu_cached(h->flags),
                       .gpu_cached = !o2n_nvn_pool_gpu_uncached(h->flags)};
}

void o2n_nvn_share_ask(uint32_t slot, uint64_t lo, uint64_t hi)
{
    __atomic_store_n(&g_ask.tls, NULL, __ATOMIC_RELAXED);
    __atomic_store_n(&g_alone, 0, __ATOMIC_RELAXED);
    const bool share = o2n_nvn_share_on();
    if (slot && (share || g_lanes_on)) {
        g_ask.any = false;
        g_ask.share = share;
        g_ask.pool = pool_of(slot, 0, nvn_pool(slot)->size);
        g_ask.group = &nvn_pool(slot)->share;
        g_ask.lo = lo;
        g_ask.hi = hi;
        __atomic_store_n(&g_ask.tls, armGetTls(), __ATOMIC_RELEASE);
    }
}

void o2n_nvn_lane_ask(void)
{
    o2n_nvn_share_ask(0, 0, 0);
    if (g_lanes_on) {
        g_ask.any = true;
        g_ask.share = false;
        __atomic_store_n(&g_ask.tls, armGetTls(), __ATOMIC_RELEASE);
    }
}

Result __wrap_nvMapCreate(NvMap *m, void *cpu, u32 size, u32 align, NvKind kind, bool cached);
Result __wrap_nvMapCreate(NvMap *m, void *cpu, u32 size, u32 align, NvKind kind, bool cached)
{
    void *asks = __atomic_load_n(&g_ask.tls, __ATOMIC_ACQUIRE);
    if (asks && asks == armGetTls() && kind == NvKind_Pitch && align == O2N_GS_PAGE &&
        (g_ask.any || ((uint64_t)(uintptr_t)cpu == g_ask.pool.cpu + g_ask.lo &&
                       size == g_ask.hi - g_ask.lo && cached == g_ask.pool.cached))) {
        __atomic_store_n(&g_ask.tls, NULL, __ATOMIC_RELAXED);
        uint32_t rc = 0, id = !g_ask.share ? 0
                                           : o2n_gs_block(&g_share, &g_ask.pool, g_ask.group,
                                                          g_ask.lo, g_ask.hi, &rc);
        if (rc) {
            return rc;
        }
        if (id) {
            memset(m, 0, sizeof(*m));
            m->handle = m->id = MADE_UP | id;
            m->size = size;
            m->cpu_addr = cpu;
            m->kind = kind;
            m->has_init = true;
            m->is_cpu_cacheable = cached;
            return 0;
        }
        rc = handle_make(m, cpu, size, align, kind, cached);
        if (R_SUCCEEDED(rc) && g_lanes_on) {
            g_alone_size = size;
            __atomic_store_n(&g_alone, m->handle, __ATOMIC_RELAXED);
        }
        return rc;
    }
    return handle_make(m, cpu, size, align, kind, cached);
}

void __wrap_nvMapClose(NvMap *m);
void __wrap_nvMapClose(NvMap *m)
{
    if (!m->has_init || !o2n_nvn_shared(m->handle)) {
        handle_close(m);
        return;
    }
    uint32_t id = m->handle & MADE_UP_ID;
    if (o2n_gs_is(&g_share, id, (uint64_t)(uintptr_t)m->cpu_addr, m->size)) {
        o2n_gs_drop(&g_share, id);
    }
    m->handle = UINT32_MAX;
    m->cpu_addr = NULL;
    m->has_init = false;
}

/* Maps the block that does not share in a lane. false: it is not, the driver
   picks its address. */
static bool alone_map(uint32_t handle, bool gpu_cached, uint64_t *gpu)
{
    __atomic_store_n(&g_alone, 0, __ATOMIC_RELAXED);
    const uint64_t size = ((uint64_t)g_alone_size + O2N_GS_PAGE - 1) & ~(O2N_GS_PAGE - 1);
    uint64_t at = ready() ? o2n_gs_lane_take(&g_lanes, size, false) : 0;
    if (!at) {
        return false;
    }
    if (o2n_nvn_gpu_map(handle, at, gpu_cached)) {
        o2n_nvn_lane_give(at);
        return false;
    }
    o2n_gs_part(&o2n_gs_lane_of(&g_lanes, at)->home, at)->alone = true;
    *gpu = at;
    return true;
}

Result __wrap_nvAddressSpaceMap(NvAddressSpace *as, u32 handle, bool gpu_cached, NvKind kind,
                                iova_t *iova);
Result __wrap_nvAddressSpaceMap(NvAddressSpace *as, u32 handle, bool gpu_cached, NvKind kind,
                                iova_t *iova)
{
    uint64_t gpu = 0;
    if (!o2n_nvn_shared(handle)) {
        if (handle && handle == __atomic_load_n(&g_alone, __ATOMIC_RELAXED) &&
            kind == NvKind_Pitch && alone_map(handle, gpu_cached, &gpu)) {
            *iova = gpu;
            return 0;
        }
        return __real_nvAddressSpaceMap(as, handle, gpu_cached, kind, iova);
    }
    Result rc = kind != NvKind_Pitch
                    ? MAKERESULT(Module_Libnx, LibnxError_BadInput)
                    : o2n_gs_map(&g_share, handle & MADE_UP_ID, O2N_GS_PITCH, &gpu);
    if (R_SUCCEEDED(rc)) { /* as libnx: deko3d unmaps the address it has, if any */
        *iova = gpu;
    }
    return rc;
}

/* A shared block's own address: its memory is unmapped once no block holds
   it any more (nvMapClose, right after). One that does not share gives its
   part of the lane back. */
Result __wrap_nvAddressSpaceUnmap(NvAddressSpace *as, iova_t iova);
Result __wrap_nvAddressSpaceUnmap(NvAddressSpace *as, iova_t iova)
{
    O2nGsLane *l = o2n_gs_lane_of(&g_lanes, iova);
    const O2nGsPart *p = l ? o2n_gs_part(&l->home, iova) : NULL;
    if (l && !(p && p->alone)) {
        return 0;
    }
    if (!l) {
        return __real_nvAddressSpaceUnmap(as, iova);
    }
    Result rc = o2n_nvn_gpu_unmap(iova);
    if (R_SUCCEEDED(rc)) {
        o2n_gs_give(&l->home, iova);
    }
    return rc;
}

/* --- images, depth kinds, virtual pools (nvn_vpool.c) ---------------------------- */

uint32_t o2n_nvn_share_image(uint32_t handle, uint8_t kind, uint64_t *gpu)
{
    uint32_t id = handle & MADE_UP_ID;
    uint32_t r = kind == NvKind_Generic_16BX2 ? (uint32_t)O2N_GS_GENERIC
                                              : o2n_gs_depth(&g_share, id, kind);
    return o2n_gs_map(&g_share, id, r, gpu);
}

uint32_t o2n_nvn_share_kind(uint32_t handle, uint8_t kind, uint64_t off, uint64_t size)
{
    uint32_t id = handle & MADE_UP_ID;
    return o2n_gs_kind(&g_share, id, o2n_gs_depth(&g_share, id, kind), off, size, kind);
}

uint32_t o2n_nvn_share_run(uint32_t pslot, uint64_t off, uint64_t size, bool gpu_cached,
                           uint32_t *handle)
{
    uint32_t rc = 0, id = 0;
    if (o2n_nvn_share_on()) {
        O2nGsPool p = pool_of(pslot, off, size);
        p.gpu_cached = gpu_cached;
        id = o2n_gs_run(&g_share, &p, &rc);
    }
    *handle = id ? MADE_UP | id : 0;
    return rc;
}

uint32_t o2n_nvn_share_run_map(uint32_t handle, uint32_t r, uint64_t gpu)
{
    uint64_t at = 0;
    o2n_gs_place(&g_share, handle & MADE_UP_ID, r, gpu);
    return o2n_gs_map(&g_share, handle & MADE_UP_ID, r, &at);
}

uint32_t o2n_nvn_share_run_kind(uint32_t handle, uint32_t r, uint64_t off, uint64_t size,
                                uint8_t kind)
{
    return o2n_gs_kind(&g_share, handle & MADE_UP_ID, r, off, size, kind);
}

void o2n_nvn_share_run_drop(uint32_t handle)
{
    o2n_gs_drop(&g_share, handle & MADE_UP_ID);
}

bool o2n_nvn_share_tight(uint32_t handle)
{
    return !o2n_nvn_shared(handle) || o2n_gs_tight(&g_share, handle & MADE_UP_ID);
}

void o2n_nvn_share_reset(void)
{
    if (g_share.blocks) {
        O2N_ERR("NVN: %u shared GPU blocks are left as the deko3d device closes", g_share.blocks);
    }
    if (g_lanes.twice) {
        O2N_ERR("NVN: %u mappings 4 GiB above memory pools are left as the deko3d device closes",
                g_lanes.twice);
    }
    o2n_gs_free(&g_share);
    o2n_gs_lanes_drop(&g_lanes);
    g_as = NULL;
}

/* --- the log -------------------------------------------------------------------- */

void o2n_nvn_handles(NvnHandles *o)
{
    o->on = o2n_nvn_share_on();
    o->off = !g_on;
    o->bytes = __atomic_load_n(&g_bytes, __ATOMIC_RELAXED);
    o->peak = __atomic_load_n(&g_peak, __ATOMIC_RELAXED);
    o->refused_at = __atomic_load_n(&g_refused_at, __ATOMIC_RELAXED);
    o->n = __atomic_load_n(&g_handles, __ATOMIC_RELAXED);
    o->shared = __atomic_load_n(&g_share.bytes, __ATOMIC_RELAXED);
    o->blocks = __atomic_load_n(&g_share.block_bytes, __ATOMIC_RELAXED);
    o->nblocks = __atomic_load_n(&g_share.blocks, __ATOMIC_RELAXED);
    o->apart = __atomic_load_n(&g_share.apart, __ATOMIC_RELAXED);
    o->twice = __atomic_load_n(&g_lanes.twice, __ATOMIC_RELAXED);
    o->twice_made = __atomic_load_n(&g_twice_made, __ATOMIC_RELAXED);
    o->twice_not = __atomic_load_n(&g_twice_not, __ATOMIC_RELAXED);
    o->twice_us = armTicksToNs(__atomic_load_n(&g_twice_ticks, __ATOMIC_RELAXED)) / 1000;
}

void o2n_nvn_handles_refused(void)
{
    uint64_t none = 0;
    __atomic_compare_exchange_n(&g_refused_at, &none, __atomic_load_n(&g_bytes, __ATOMIC_RELAXED),
                                false, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
}
