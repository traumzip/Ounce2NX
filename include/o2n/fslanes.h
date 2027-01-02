#pragma once

/*
 * The runtime's sessions to the file service (fsp-srv) as lanes for reads.
 *
 * libnx holds __nx_fs_num_sessions sessions to one domain (loader.c), so an
 * object opened on one can be read through each. A session takes one request
 * at a time: the reads of a game's loader threads wait for each other in the
 * kernel when they all go through the first. With romfs_sessions = 2 a read
 * takes the session with the fewest requests on it, and so do libnx's own
 * calls (shader pack reads, log writes).
 */
#include <stdbool.h>
#include <stdint.h>

#define O2N_FS_LANES 4u /* most sessions counted; one byte each in `busy` */

/* The lane with the fewest requests of those in mask, of `lanes`. Among
   equals: the last one for the game's reads, the first for libnx's calls, so
   that the two stay apart while there is room. */
static inline uint32_t o2n_fs_lane_pick(uint32_t busy, uint32_t lanes, uint32_t mask, bool last)
{
    uint32_t best = O2N_FS_LANES, least = 0x100;
    for (uint32_t k = 0; k < lanes && k < O2N_FS_LANES; k++) {
        const uint32_t n = (busy >> (8u * k)) & 0xFFu;
        if (((mask >> k) & 1u) && (n < least || (last && n == least))) {
            best = k;
            least = n;
        }
    }
    return best;
}

/* Whether reads and libnx's calls choose among the sessions (romfs_sessions
   = 2). Off: all as libnx does it, but still counted. Before the game's
   entry. */
void o2n_fs_lanes_set(bool on);
/* The session a request for an object of session goes to: session itself, or
   another of libnx's to the same domain. Then o2n_fs_lane_give with *lane.
   Any thread, the game's too. */
uint32_t o2n_fs_lane_take(uint32_t session, uint32_t *lane);
void o2n_fs_lane_give(uint32_t lane);
/* Since the start: the requests of o2n_fs_lane_take, those that found
   another on their session, and those that went to another session than the
   object's. */
void o2n_fs_lane_stats(uint64_t *all, uint64_t *waited, uint64_t *moved);
/* libnx's sessions to fsp-srv: how many. */
uint32_t o2n_fs_lane_count(void);
