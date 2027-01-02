#pragma once

/*
 * The read trace: every read of the base game's files, with when it began
 * and how long it took, in logs/romfs-reads.bin while Diagnostics are on.
 * It shows what a loading screen waits for:
 * how much of it a read was in flight, what a read costs alone and beside
 * others, and which files are read again and again.
 *
 * The game's threads leave their records in a ring (romfs_io.c); the
 * launcher's thread appends them to the file with each status line
 * (romfs_trace.c).
 */

#include <stdint.h>

#define O2N_READTRACE_NAME "romfs-reads.bin"
#define O2N_READTRACE_MAGIC "O2NREAD1"

/* A record. In the file, one with took 0 names a file instead, before the
   first read of it: file, size and off (the file's place in the image, in 16
   bytes) are its, thread is the length of its path, and the path follows,
   filled up with zeros to a multiple of 4. */
typedef struct {
    uint32_t at;     /* us since the trace began */
    uint32_t took;   /* us, at least 1 */
    uint32_t file;   /* the file's index in the image, by offset */
    uint32_t off;    /* where in the file the read began */
    uint32_t size;   /* bytes */
    uint16_t thread; /* tells the game's threads apart */
    uint8_t with;    /* the game's reads in flight as it began, itself too */
    uint8_t other;   /* 1: more than one file, or the header and tables */
} O2nReadRec;
_Static_assert(sizeof(O2nReadRec) == 24, "the file's records");

/* romfs_io.c: records go to ring (n of them, a power of two, all zero) from
   now on. The reader takes a record once its took is not 0, and zeroes it. */
void o2n_romfs_io_trace(O2nReadRec *ring, uint32_t n);
uint32_t o2n_romfs_io_traced(void); /* records so far */

/* romfs_trace.c, launcher's thread: starts the trace; appends what came. */
void o2n_romfs_trace_start(void);
void o2n_romfs_trace_pump(void);
