# Game profiles

A game profile holds everything specific to one game: its name, title ID,
the update it is made for, and its patches and settings rows. Each is a
folder in `games/`:

```
games/<folder>/
├─ profile.ini        name, title ID, version, memory, settings defaults
├─ patches/*.ini      patches and option sets, read in name order
├─ asm/*.s            cave code, turned into patches/*.ini (optional)
├─ custom_shaders/    replacement shaders (optional)
├─ local.ini          your paths (git-ignored)
└─ copied.json        what the desktop app copied (git-ignored)
```

The files read as one: `profile.ini`, then `patches/*.ini` in name order,
then `local.ini`. A key in the wrong file stops the tools with the file and
line.

## A new profile

The desktop app makes no profiles: a game needs patches made for it. By
hand:

```bash
python3 -I scripts/pack-game.py new <dump>/updates/<version>/exefs "<Name>" <folder>
```

This writes `profile.ini` with a new title ID and `local.ini` with the dump
path. A new profile has no patches: whether the game runs is up to the
runtime.

## local.ini

Your own paths, never committed. Copy `games/local.ini.template` to
`games/<folder>/local.ini` and fill in what you need:

| Key | Meaning |
|---|---|
| `exefs` | the dump's `exefs` folder; the `romfs` folder beside it is used too |
| `icon` | the home-screen icon: a 256x256 baseline JPEG, at most 128 KiB |
| `shader_pack` | the game's shader pack |
| `movie_pack` | the game's movie pack |
| `dlc` | a folder with the game's DLC, when they are not in `dlc/` of the dump folder |
| `dlc_off` | the IDs of the DLC not to copy, separated by spaces |
| `handheld_clocks`, `movie_size`, `movie_fps` | from older desktop apps, no longer read |

The dump must be the update the profile is made for. Its modules are
compared with the profile's `module_id` lines, and another update is
refused.

## Title keys

These go into the title (NSP). After a change, build and install it again.

| Key | Meaning |
|---|---|
| `name` | the home-screen name |
| `folder` | the game's folder on the SD card (letters, digits, `._-`) |
| `title_id` | the title's ID, `0100xxxxxxxxx000`. Keep it: save data follows it |
| `version` | the update the patches are made for (`0` for the base game) |
| `module_id` | `<module> <build ID>`: the code the patches are made for |
| `author`, `display_version` | shown in the title's details |
| `game_version` | the game's own name of that update (`1.1.1`), shown in the desktop app |
| `experimental = 1` | a profile still being made: the desktop app lists it only when asked |
| `overclocking = required` | the game needs the console overclocked to play well; the desktop app lists it apart (default `not_required`) |
| `save_size`, `save_journal_size` | save data sizes in bytes |

## Game keys

Everything else goes to the console in `game.ini` (`sdftp.py push-ini`, no
new title needed). A key `sdftp.py` does not know stops the write, so none
is left out:

- memory: `memory = lazy | real`, `lazy_heap_mib`, `lazy_chunk_kib`;
- settings defaults: `render`, `dynamic_floor`, `texture_size`,
  `performance_profile` and the like, as in `config/settings.ini.example`;
- patches, options, scene sizes, shader swaps and GPU switches.

The profiles in `games/` show them in use, each with a comment. Some of
the GPU and timing keys:

| Key | What it does |
|---|---|
| `gpu_render_condition = on \| off` | the game's occlusion tests reach the GPU, so hidden objects are not drawn (default `on`) |
| `gpu_gs_fold = on \| off` | geometry shaders that only copy a triangle into several layers, such as a shadow map's, run as plain draws, which is much faster (default `on`). It uses the list `shaders.gsfold` the shader build writes next to the pack |
| `present_pacing = on \| off` | the game starts its next frame later when it would only wait for the screen, so input shows up sooner (default `off`) |
| `gpu_swapchain_images = game \| 2 \| 3 \| 4` | how many screen images the game gets (default `game`, its own count). Fewer means less input lag, and a late frame shows the last picture once more |
| `nvn_command_min = 512 \| 1024 \| 2048 \| 4096 \| 8192` | the smallest piece of command memory the game asks for at a time (default `512`) |
| `frame_steps = <module>+0x<offset> 0x<word> x<n> [max<k>]` | at a frame limit below the game's own rate, the game runs several steps of play in each frame instead of drawing frames nobody sees. It needs a hook in the game's code and changes the order of the game's logic, so it can stop a game mode; no profile uses it now (Mario Tennis Fever's frames not shown run the game's logic only instead) |

## Patches

A patch replaces one 32-bit word in the game's code or read-only data. The
old word is checked first; a mismatch stops the boot with the reason.

```
patch = <module>+0x<offset> 0x<old word> 0x<new word> [note]
```

`<module>` is `main`, `rtld`, `sdk`, `subsdk0` to `subsdk9`, or `nro<n>` for
a module the game loads later. Code that does not fit in place goes into the
code cave, module `cave`:

```
patch = main+0x<offset> 0x<old word> b:cave+0x<offset> [note]
patch = cave+0x<offset> 0x0 0x<new word> [note]
```

Longer cave code is written as `asm/<name>.s` and turned into
`patches/<name>.ini` with `scripts/o2n_cave.py`. `make check-cave` checks
that the two match.

```bash
python3 -I scripts/o2n_cave.py games/<folder>/asm/<name>.s
```

## Options

An option is a row in the settings app that turns patches on or off:

```
option = <name> <on|off> <Label>
patch = @<name> main+0x<offset> 0x<old word> 0x<new word> [note]
```

A name `<group>:<value>` makes the option one choice of a row, and a label
`<Row>: <Choice>` names both. At most one choice of a group is on:

```
option = shadow:full off Shadow map: 2048 (the game's)
option = shadow:half off Shadow map: 1024
option = shadow:off on Shadow map: Off
```

A choice can also turn on the runtime's FXAA. A game that anti-aliases
with DLSS gets none on the Switch 1, because the runtime's DLSS stand-in
reads no motion vectors. With this line the stand-in runs FXAA on the scene
before it upscales it, while that choice is on:

```
option = aa:fxaa on Anti-aliasing: Forced FXAA
option = aa:off off Anti-aliasing: Off
scene_fxaa = @aa:fxaa on
```

If the game also has an anti-aliasing pass of its own, patch it off in the
same choice, so the two don't both run.

## Thread priorities after a graphics wait

Over a long session, a game's background threads could end up with a higher
priority than the game gave them, as high as the threads that draw each
frame. They then took CPU time from that work, and frames got slower. So
after a thread waits for the runtime's graphics helper, the runtime now
gives it back the priority the game gave it. While a background thread uses
the helper, it runs just above the game's main thread, so the main thread
never waits behind it.

If a game runs worse with this, this line in its profile brings back the
old behaviour:

```
caller_priority = current
```

## Where a frame's GPU time goes

These diagnostic lines tell which pass a slow frame's GPU time goes to.
They are off by default, cost next to nothing while off, and only write to
the log; leave them out of a profile that is not being studied.

### Draw by draw

```
gpu_draw_timing = on
```

This is the settings app's "Per-draw GPU timing", from the profile; either
one turns it on. One frame in 150 gets a GPU timestamp before every draw on
the queue that presents, so those frames run slower. Each frame pacing
summary (every 600 frames) then lists the shader pairs and the passes that
took the most GPU time in those frames:

```
frame pacing: GPU time by draw (draw_timing): 4 frames timed draw by draw, GPU busy 41.20 ms a frame in them (their 2210 marks a frame slow them); 0 draws not timed, 0 sampled frames dropped so far; most first:
frame pacing:   1920x1080 1 colour (0x25) + depth #1: vs 8c1e0b7a44f2d913 ps 51f0c2d6e8a93b07: 6.10 ms a frame (14%), 212.0 draws (3.0 behind a wait: 0.42 ms), vertex 310k, pixel 1820k invocations a frame
...
frame pacing: GPU time by pass in those frames (each pass's draws, whatever their shaders; a compute shader's dispatches count as draws), most first; work outside them (clears, copies) 2.31 ms a frame:
frame pacing:   1920x1080 1 colour (0x25) + depth #1: 12.04 ms a frame (29%), 640.0 draws with 48 shader pairs, vertex 900k, pixel 4100k invocations a frame
frame pacing:     of them 3.0 draws behind a wait: 0.42 ms
```

(The numbers are made up; the shape of the lines is the runtime's.)

- The times are per frame, averaged over the timed frames, and the
  percentage is of the GPU's busy time in them. The timed frames are slower
  than the others, so compare the lines with each other, not with the
  frame time.
- A pass is named by its targets: size, colour targets and format (or
  `depth only`); `#n` tells apart the sets of the same shape in a frame
  (the first, the second, ...).
  A compute shader's dispatches count as draws of a pass of their own.
- Each draw's time is what it adds after the draws before it, as its
  timestamp is written once the work before it is done.
- `behind a wait`: draws that came right after a barrier that waits for the
  GPU (the game's, or one the runtime adds). Such a draw starts on an empty
  pipe, and its time holds the pipe filling again. Many waits in a pass
  that does little work point at the barriers, not at the shaders.
- `vertex` and `pixel` are the shaders' invocations: a pass with many pixel
  invocations for its size draws over the same pixels many times.

## Several updates

A profile can cover more than one update of a game. Each update gets a
folder `versions/<version>/` with its own `version.ini` (its `module_id`
lines) and `patches/`; `profile.ini` then has no `version` and no
`module_id`. The update in use is the one of the chosen dump.

## What a profile may hold

Names, title IDs, offsets, patch words, shader keys, option labels and short
comments. Never the game's code or data, its icon or other art, or logs.
`make check-public` refuses images under `games/`, a committed `local.ini`
and local paths.
