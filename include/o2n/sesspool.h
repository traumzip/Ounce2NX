#pragma once

/*
 * Sessions a game cloned, made for real only when its requests overlap.
 *
 * The SDK keeps a pool of sessions to each service whose requests may run at
 * the same time, and fills it when the game starts: CloneCurrentObject, up to
 * 28 sessions for the sockets. A service module has memory for a fixed number
 * of sessions, for all programs together, and Nintendo's server library
 * aborts the module (hipc OutOfSessionMemory) when a clone finds none left.
 * The console goes down with it.
 *
 * So the clones the game asks for are all answered with the handle it cloned
 * (the group's handle), and each request goes out on a real session that no
 * other request is using. A real clone is made when the last free session is
 * about to be used, up to the number the game holds: the clone request needs
 * a free session itself, so it cannot wait until a blocking call (a receive,
 * a poll) holds the last one. All sessions of a group belong to one domain,
 * so object IDs mean the same on each of them.
 *
 * Safe on game threads: a spinlock held for a few instructions, and a wait in
 * the kernel (O2nSessOps.wait) when no session is free and none can be made.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define O2N_SESS_GROUPS 32 /* sessions with clones at once */
#define O2N_SESS_REAL 64   /* real sessions of one of them at most */

typedef struct {
    uint32_t handle; /* the game's */
    uint32_t from;   /* the free session the clone is asked for on */
    uint32_t real, held, in_use; /* before it is made */
} O2nSessGrow;

typedef struct {
    /* CloneCurrentObject on g->from; *out gets the new session. 0, or the
       kernel's or the service's result. */
    uint32_t (*clone)(const O2nSessGrow *g, uint32_t *out);
    void (*close)(uint32_t handle);
    /* Blocks while *word is seen; may return early. */
    void (*wait)(uint32_t *word, uint32_t seen);
    void (*wake)(uint32_t *word); /* every thread that waits on it */
} O2nSessOps;

/* Before the game runs. NULL, the default: clones are not shared, and every
   other call here does nothing. ops stays. */
void o2n_sesspool_set_ops(const O2nSessOps *ops);

/* The game clones the session: how often it now holds it, and it is to get
   the same handle as its clone. 0 (no ops, no room for another group): the
   clone is sent. */
uint32_t o2n_sesspool_share(uint32_t handle);
/* Whether the game holds the session more than once. */
bool o2n_sesspool_shared(uint32_t handle);
/* CloseHandle of the game: true when it holds the session more than once and
   only that clone is gone; then the handle must not be closed. A real session
   more than the game still holds is closed. */
bool o2n_sesspool_release(uint32_t handle);
/* The session itself is about to be closed: the group ends, and its other
   real sessions are closed, one in use as its request ends. */
void o2n_sesspool_forget(uint32_t handle);
/* Every group ends without a close: up to max handles of their real sessions
   but the game's own go to out. Returns how many. */
uint32_t o2n_sesspool_take_all(uint32_t *out, uint32_t max);

/* One request of the game on handle: sent on the session take returns, then
   put. alive: false when the kernel answered that the session is closed. The
   caller logs refused: a real clone that could not be made, its result. */
typedef struct {
    int16_t group, slot; /* -1: nothing to put */
    uint32_t refused;
} O2nSessUse;
uint32_t o2n_sesspool_take(uint32_t handle, O2nSessUse *u);
void o2n_sesspool_put(const O2nSessUse *u, bool alive);
/* Instead of put, for an asynchronous request that was accepted: the session
   is in use until the game closes the request's event. */
void o2n_sesspool_put_at_event(const O2nSessUse *u, uint32_t event);
/* CloseHandle of the game, of any handle. */
void o2n_sesspool_event_closed(uint32_t event);

typedef struct {
    uint32_t handle;
    uint32_t held, most_held; /* by the game: the session and its clones */
    uint32_t real, most_real;
    uint32_t most_in_use;     /* requests at the same time */
    uint64_t sent;
    uint64_t waited; /* requests that waited for the end of another */
} O2nSessStats;
/* The k-th group's counts, in no order; false when there is none. */
bool o2n_sesspool_stats(uint32_t k, O2nSessStats *out);
