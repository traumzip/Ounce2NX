/* The file sessions as lanes (o2n/fslanes.h). o2n_fs_lane_take and _give run
   on game threads (GAME_THREAD_OBJS: no libnx or libc state); the wrapped
   calls of libnx's session manager only on the runtime's own. */

#include <switch/kernel/condvar.h>
#include <switch/kernel/mutex.h>
#include <switch/services/fs.h>
#include <switch/sf/sessionmgr.h>
#include <switch/types.h>

#include "o2n/fslanes.h"

/* libnx's manager of its fsp-srv sessions, once it is made. */
static SessionMgr *g_mgr;
static bool g_on;
/* Requests on each session now, a byte each: the game's reads and the calls
   libnx has a session for. */
static uint32_t g_busy;
static uint64_t g_all, g_waited, g_moved;

Result __real_sessionmgrCreate(SessionMgr *mgr, Handle root, u32 sessions);
Result __wrap_sessionmgrCreate(SessionMgr *mgr, Handle root, u32 sessions);
int __real_sessionmgrAttachClient(SessionMgr *mgr);
int __wrap_sessionmgrAttachClient(SessionMgr *mgr);
void __real_sessionmgrDetachClient(SessionMgr *mgr, int slot);
void __wrap_sessionmgrDetachClient(SessionMgr *mgr, int slot);

static void busy_add(uint32_t lane, bool back)
{
    if (lane < O2N_FS_LANES) {
        const uint32_t one = 1u << (8u * lane);
        __atomic_fetch_add(&g_busy, back ? 0u - one : one, __ATOMIC_RELAXED);
    }
}

Result __wrap_sessionmgrCreate(SessionMgr *mgr, Handle root, u32 sessions)
{
    Result rc = __real_sessionmgrCreate(mgr, root, sessions);
    if (R_SUCCEEDED(rc) && root == fsGetServiceSession()->session) {
        __atomic_store_n(&g_mgr, mgr, __ATOMIC_RELEASE);
    }
    return rc;
}

/* As libnx's, but the free session with the fewest requests on it, not the
   first. */
int __wrap_sessionmgrAttachClient(SessionMgr *mgr)
{
    if (mgr != __atomic_load_n(&g_mgr, __ATOMIC_ACQUIRE)) {
        return __real_sessionmgrAttachClient(mgr);
    }
    int slot;
    if (!g_on) {
        slot = __real_sessionmgrAttachClient(mgr);
    } else {
        mutexLock(&mgr->mutex);
        while (!mgr->free_mask) {
            mgr->num_waiters++;
            condvarWait(&mgr->condvar, &mgr->mutex);
            mgr->num_waiters--;
        }
        slot = (int)o2n_fs_lane_pick(__atomic_load_n(&g_busy, __ATOMIC_RELAXED),
                                     mgr->num_sessions, mgr->free_mask, false);
        if (slot >= (int)O2N_FS_LANES) {
            slot = __builtin_ctz(mgr->free_mask);
        }
        mgr->free_mask &= ~(1u << slot);
        mutexUnlock(&mgr->mutex);
    }
    busy_add((uint32_t)slot, false);
    return slot;
}

void __wrap_sessionmgrDetachClient(SessionMgr *mgr, int slot)
{
    if (mgr == __atomic_load_n(&g_mgr, __ATOMIC_ACQUIRE)) {
        busy_add((uint32_t)slot, true);
    }
    __real_sessionmgrDetachClient(mgr, slot);
}

void o2n_fs_lanes_set(bool on)
{
    g_on = on && o2n_fs_lane_count() > 1;
}

uint32_t o2n_fs_lane_count(void)
{
    const SessionMgr *m = __atomic_load_n(&g_mgr, __ATOMIC_ACQUIRE);
    return !m ? 0 : m->num_sessions < O2N_FS_LANES ? m->num_sessions : O2N_FS_LANES;
}

uint32_t o2n_fs_lane_take(uint32_t session, uint32_t *lane)
{
    const SessionMgr *m = __atomic_load_n(&g_mgr, __ATOMIC_ACQUIRE);
    if (!m || session != m->sessions[0]) {
        *lane = O2N_FS_LANES;
        return session;
    }
    const uint32_t lanes = g_on ? o2n_fs_lane_count() : 1u;
    uint32_t busy = __atomic_load_n(&g_busy, __ATOMIC_RELAXED), k;
    do {
        k = o2n_fs_lane_pick(busy, lanes, ~0u, true);
    } while (!__atomic_compare_exchange_n(&g_busy, &busy, busy + (1u << (8u * k)), true,
                                          __ATOMIC_RELAXED, __ATOMIC_RELAXED));
    __atomic_add_fetch(&g_all, 1, __ATOMIC_RELAXED);
    if ((busy >> (8u * k)) & 0xFFu) {
        __atomic_add_fetch(&g_waited, 1, __ATOMIC_RELAXED);
    }
    if (k) {
        __atomic_add_fetch(&g_moved, 1, __ATOMIC_RELAXED);
    }
    *lane = k;
    return m->sessions[k];
}

void o2n_fs_lane_give(uint32_t lane)
{
    busy_add(lane, true);
}

void o2n_fs_lane_stats(uint64_t *all, uint64_t *waited, uint64_t *moved)
{
    *all = __atomic_load_n(&g_all, __ATOMIC_RELAXED);
    *waited = __atomic_load_n(&g_waited, __ATOMIC_RELAXED);
    *moved = __atomic_load_n(&g_moved, __ATOMIC_RELAXED);
}
