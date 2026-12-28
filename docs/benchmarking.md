# Tests and performance

## Host regression tests

These run on the PC, without devkitPro, a console or game files.

```bash
make check-host
```

It builds and runs `tools/host/o2n_commit_test.c`: regression tests for
`o2n_commit_try_range` (`src/common/commit.c`), including the word-at-a-time
bitmap fast path: mapped and unmapped ranges, bitmap-word boundaries,
padding bits, holes, compressed chunks (`zrec`), a hole fill in progress,
failed maps, `O2N_COMMIT_RC_AGAIN` retries, reclaim interactions and a sweep
over every sub-range of a mixed 130-chunk heap.

Run `make check-host` before sending changes to code shared by the runtime
and host tools.

## Host microbenchmarks

```bash
make bench-host
```

This builds `build/o2n_bench` and prints one row per measured path:

- `commit try_range 512MiB mapped` and `64KiB mapped`: the common already
  mapped case for a large range and for one chunk. The large range exercises
  the word-at-a-time fast path (one bitmap test per 64 chunks); the small
  one guards the cost of the fast-path setup on the tiny ranges SVCs and
  IPCs use.
- `nvn_cmd put 24-byte record` and `walk record`: recording and walking NVN
  command-buffer records (`src/common/nvn_cmd.c`).
- `ipc_parse TIPC` and `ipc begin+translate+local+end`: the runtime-side IPC
  request path (`src/runtime/ipc.c`) without the real kernel send, so
  changes to session lookup, translation or counters show up here.
- `giveback out 512MiB` and `giveback drop_check 512MiB`: give-back bitmap
  scans (`src/common/giveback.c`).

The benchmark runs on the host CPU, so use it to compare before and after a
change on the same machine. It is not a prediction of console frame times or
GPU costs. To try different compiler flags, pass `HOST_CFLAGS`, for example:

```bash
HOST_CFLAGS="-std=c11 -O3 -Wall -Wextra -Werror" make bench-host
```

## Profiling on the console

1. In the game's `settings.ini`, set `log_level = info` (or `debug` for more
   detail; `trace` produces large logs). Leave `diagnostics = off` for normal
   play; `diagnostics = on` stops the game on fixed frames and is only for a
   short capture.
2. Run the game, reproduce the scene, close it, and fetch the logs:

   ```bash
   source scripts/env.sh
   python3 -I scripts/sdftp.py pull-logs --game games/<folder>
   ```

3. Turn the frame pacing summaries into a table:

   ```bash
   python3 -I scripts/pacing.py private/logs/<time>/<log> [...]
   ```

   The table shows present interval, slow-frame counts, GPU busy time, the
   gap between frames, window-texture and fence waits, the CPU-side path,
   and (when present in the log) lock spin and compressed-chunk restore
   times. Run it on two logs to compare the same scene before and after a
   change.

4. Log lines worth checking for the portable hot paths:

   - `frame pacing:` summaries and `path` / `fence` / `GPU` columns: where a
     frame's time goes.
   - `NVN: replay reads, trial ...`: the adaptive copied-first/in-place
     command-buffer walk.
   - `status: ... svc calls, ... ipc calls ...` and the shutdown
     `svc counts:` / `ipc: ... calls` lines: how often the gate and IPC path
     run.
   - `ipc: ... busiest: ...`: which session/command makes the most requests.
   - `lazy memory:`, `memory reclaim` and `RAM compression` summaries: how
     often lazy memory and compression paths run and what they cost.

When sharing logs or benchmark output publicly, remove local paths and any
other personal or game data.
