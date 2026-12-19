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

## Mesh shaders

```
shader_mesh = on
```

builds the game's NVN2 task and mesh shaders (`tools/shaders/o2n_mesh.py`)
into its shader pack. The Switch 1 GPU has no mesh stage: the runtime runs
them as compute shaders and draws what they write. Without it (`off`, the
default) the pack has none of them, and the game's mesh draws do nothing.
Use it for a game whose extraction's `summary.txt` counts programs with a
mesh shader. Like `shader_host` and `shader_image`, the line is read only
by the shader pack build (`o2n_shbuild.py --profile`, and so the desktop
app's Shader pack step), never written to `game.ini`; another value stops
the build with the file and line.

`shader_mesh = indexed-vs` builds them too, and also, for each mesh shader
of triangles, an indexed pass-through vertex shader, which the runtime
draws with when `game.ini` has `gpu_mesh_indexed = on` (see below).

```
shader_mesh_direct = on
```

builds the mesh shaders so that they store their vertices and indices
straight into the buffers the runtime draws from, instead of into shared
memory first and copying them out at the end. The buffers hold the same
words, so the runtime and the vertex shaders do not change; a mesh shader
whose stores do not have the usual form keeps the copy. Use it for a game
whose mesh shaders cost much GPU time: in the fork, Ocarina of Time's
heaviest mesh shader went from 8.4 to 2.9 ms in a loading frame. Without
the line (`off`) the pack is as before; it does nothing without
`shader_mesh`.

## Mesh draws

A game whose pack has task and mesh shaders (`shader_mesh`, above) has its
mesh draws run by the runtime as compute work and a draw. These `game.ini`
lines change how; each is off by default, and a game draws right without
them.

```
gpu_mesh_indexed = on
```

Mesh draws of triangles are drawn indexed, through the indexed vertex
shader that `shader_mesh = indexed-vs` adds to the pack. The GPU then runs that
shader about once a vertex, not three times a triangle, which pays off in
a game that draws much of its scenery with mesh shaders. A mesh shader the
pack has no indexed vertex shader for (a pack built without
`indexed-vs`, or a shader with outputs of its own for each primitive) stays
unindexed.

```
gpu_mesh_task_args = on
```

In a mesh draw with a task shader, the task shader writes the mesh step's
dispatch and draw arguments itself, so the runtime's small fix-up shader
and one wait for the GPU between the two steps go away. The gain is small
(a dispatch and a wait a draw). The pack must have been built with tools
that have it (a pack built before draws nothing in those draws with this
on).

```
gpu_mesh_cull = on
```

If thin streaks or triangles fan out from the centre of the screen in a
game that draws with mesh shaders (often bright ones, smeared further by
the game's bloom), some mesh shader leaves vertices unwritten. The Switch 1
puts such a vertex (an all-zero or not finite position) at the screen's
centre. This line drops every primitive with such a vertex before it is
drawn; the frame pacing lines count the drops for each mesh shader. Each
mesh draw it checks costs a small dispatch and a wait, and shaders that
drop nothing for a while are checked less often.

```
gpu_mesh_cond = on
```

A game can draw under a condition (occlusion counters it wrote earlier).
Only the final draw of a mesh draw follows it: its task and mesh shaders
run whatever the condition says. With this line and `gpu_mesh_task_args =
on`, a task-fed mesh draw the condition rejects launches no mesh
workgroups. That pays off in a game whose mesh draws are mostly under
conditions. Without `gpu_mesh_task_args` it does nothing (the boot log
says so).

```
gpu_mesh_batch = on
gpu_mesh_batch_tasks = 0123456789abcdef fedcba9876543210
```

Alone, each mesh draw's compute steps run one after the other, with the
GPU idle between them. With `gpu_mesh_batch = on`, the steps of the mesh
draws of a stretch of a pass run together, ahead of that stretch's draws,
so a pass with many small mesh draws keeps the GPU busy. A batch ends at
anything that may change what its compute work reads (a barrier, a copy, a
dispatch, new render targets, a draw whose shaders write memory). Task-fed
mesh draws go in batches only with `gpu_mesh_task_args = on`; indirect mesh
draws always run alone. The frame pacing lines count the batches and what
ended them.

`gpu_mesh_batch_tasks` lists task shaders (16-digit keys, up to 32, over as
many lines as needed) that launch at most one mesh workgroup for each of
their threads. A batch keeps room for that many mesh workgroups of theirs;
another task shader's draw takes half the mesh output ring, so a batch
holds two at most. List only shaders you know to keep to that: what a
listed one launches past the room is left out. The keys above are
placeholders.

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
