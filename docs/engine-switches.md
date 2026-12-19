# Engine switches

Keys that change how the runtime drives the GPU and the memory, for one
game. They go into the game's profile ([profile.md](profile.md)), and from
there to `game.ini` on the console. A value the runtime does not know stops
the boot with the line's number. `memory`, `lazy_heap_mib`, `lazy_chunk_kib`,
`gpu_map_headroom_mib` and `gpu_map_first` are the exception: the runtime
logs the line and keeps its default.

The first value in each list is the default. A game that needs none of these
has none in its profile. `alternate` switches with every frame pacing
summary in the log (600 frames), to measure both ways in one run.

This page is not a full list. More GPU and timing keys are in
[profile.md](profile.md#game-keys), and the code's own notes on every key
are in `include/o2n/config.h`.

## Memory

| Key | Values | What it does |
|---|---|---|
| `memory` | `lazy`, `real` | `lazy`: the game sees a large heap, mapped in chunks as it touches them. `lazy_heap_mib` sets its size (an even number from 512 to 30720, 9728 by default) and `lazy_chunk_kib` the chunk (4 to 2048, a power of two, 64 by default). `real`: it gets as much memory as is free. |
| `gpu_map_headroom_mib` | `128`, 0 to 1024 | The memory left free for the game's heap when lazy memory is mapped for the GPU. A map that would cut into it is refused, and what uses it reads a stand-in block. |
| `gpu_cached_pools` | `uncached`, `cached` | How the CPU sees the GPU blocks over the game's CPU-cached pools. The Switch 2's games write such pools without flushing them, and the Switch 1's GPU does not see the CPU's caches, so `uncached` maps them uncached for the CPU. `cached` keeps the CPU's caches: the game's writes reach the GPU only when they leave the cache. |
| `gpu_uncached_pools` | `uncached`, `cached` | How the GPU maps the game's GPU-uncached pools: past its L2 cache, as asked, or through it, as the other pools are. |
| `gpu_map_first` | `off`, `on` | A GPU map that must wait for memory holds the game's own maps of lazy memory back until it is made, so what the reclaim passes give back goes to it first instead of to the game's loading threads. Over time the game is held at most half the time. |
| `gpu_block_reuse` | `off`, `on` | The GPU memory blocks of a pool the game finalizes are kept, and a pool made again over the same memory gets them back instead of new ones, which take the GPU driver time to make. Kept blocks go when memory runs short, and after 300 presents without a reuse. |
| `heap_free` | none, `off`, `<module>+0x<offset> 0x<first word> [note]` | What the game's own heaps free is given back to the system. Without the line the runtime looks for the function of the game's heap library that puts a block on a heap's list of free blocks; `off` turns that off, and a location names that function where the game has a build of it the runtime does not know (one line, in a module the game starts with). |

## Order of the GPU's work

Each of these adds waits or flushes, and each costs time.

| Key | Values | What it does |
|---|---|---|
| `gpu_barrier_l2` | `off`, `on`, `alternate` | Whether a game barrier that invalidates texture or shader caches also flushes the GPU's L2 cache. `off` is what the Switch 1's driver does: only barriers that ask for it flush the L2. |
| `gpu_async_submit` | `on`, `off` | Whether the game's submits, queue fences, queue waits and presents return once queued, the graphics thread running them in order, or each waits until the graphics thread has run it. |
| `gpu_frame_wait` | `off`, `count`, `on` | Whether a present returns to the game only once the GPU has finished the work before the game's previous present, for a game that writes its buffers again a frame or two later without waiting. `count` only counts the presents that would wait. |

## Draws, clears and caches

| Key | Values | What it does |
|---|---|---|
| `gpu_clear_skip` | `on`, `off`, `alternate` | Leaves out a clear that repeats the last one exactly. |
| `gpu_bind_cache` | `off`, `on`, `alternate` | A draw sends only the bindings that changed. |
| `gpu_tiled_cache` | `off`, `on`, `alternate` | Whether the game's tiled cache calls reach the GPU. `off` drops them, as deko3d never turns the tiled cache on. |
| `gpu_max_anisotropy` | none, `1`, `2`, `4`, `8`, `16` | The most anisotropic filtering a sampler gets; without it, what the game asks for. It can follow an option: `@<option> 4`. The lowest of the lines that hold wins. |
| `gpu_ordered_dither` | `keep`, `flat` | Whether dither tables in the shaders stay, or fades switch at half opacity. |

## What the game is told

| Key | Values | What it does |
|---|---|---|
| `gpu_timestamps` | `ns`, `raw` | The unit of the timestamps in the game's GPU reports: nanoseconds, or the Switch 1's own 614.4 ticks a microsecond. |

## Diagnostics

| Key | Values | What it does |
|---|---|---|
| `gpu_skip` | shader keys, 16 hex digits, up to 64 over several lines | Leaves out every draw and dispatch whose shaders include one of these. The log says when the first draw and the first dispatch are left out. |
| `gpu_bisect`, `gpu_bisect_ms` | shader keys (up to 256 over several lines); a phase's length, `2000`, 100 to 60000 ms | Leaves out the draws and dispatches of the listed shaders in phases, to find which one draws something wrong. Phase 0 leaves nothing out; the phases a glitch is gone in spell the shader's place in the list. The log names each phase. |
| `gpu_copy_check` | `off`, `on` | Checks the source of each buffer-to-texture copy: hashed when the game records the copy, again when it is replayed, and once more as the GPU read it. The log names copies whose bytes changed on the way. |
| `gpu_zcull` | `all`, `main`, `off` | Which of the game's queues get the GPU's coarse depth culling by screen tile: all of them, as deko3d makes them, only the first, or none. It only skips work a depth test would drop. |
