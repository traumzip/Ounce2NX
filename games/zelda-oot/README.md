# Zelda: Ocarina of Time (experimental)

The Switch 2 game, update 131072, on a Switch 1. Experimental: the desktop
app lists it only when asked.

This profile comes from the fork
[arthur-moebios/Ounce2NX](https://github.com/arthur-moebios/Ounce2NX), where
the game boots, plays and saves. Most of its keys come from pull requests
that are still open (listed below): until they are merged, `sdftp.py` and
the runtime refuse those lines. This exact profile has not run on a console
with upstream Ounce2NX yet.

## What it needs

Pull requests whose keys `profile.ini` sets (a key the runtime does not know
stops the write; `caller_priority` is in v0.1.6 already):

| PR | Keys |
|---|---|
| #81 | `tex_bind_convert` |
| #82 | `gpu_compute_wait` |
| #86 | `gpu_copy_barrier`, `gpu_copy_sync` |
| #88 | `gpu_channel_entries`, `gpu_queue_memory` |
| #89 | `gpu_ring_spill` |
| #92 | `gpu_render_condition = draws`, `gpu_cond_wait` |
| #96, #97 | `cube_faces` (patches/70-environment-map.ini), `gpu_probe_every` |
| #98 | `temporary_storage_size` |
| #99 | `memory_game_budget_mib` |
| #101 | `memory_hide_runtime` |
| #102 | `gpu_pool_parts` |
| #103 | `gpu_map_buffer_headroom_mib` |
| #104 | `gpu_data_invalidate` |
| #105 | `gpu_readback_cached` |
| #106 | `gpu_clear_known` |
| #107 | `gpu_flow_half`, `gpu_flow_half_shaders` |
| #108 | `gpu_light_cap`, `gpu_light_cap_offset` |
| #109 | `gpu_fog_grid` and its `gpu_fog_grid_*` lines |
| #110 to #114 | mesh and task shaders (no key; the game draws most of its scenes with them) |
| #145 to #149 | `gpu_mesh_indexed`, `gpu_mesh_task_args`, `gpu_mesh_cull`, `gpu_mesh_cond`, `gpu_mesh_batch` (+ `_tasks`) |
| #150 | `gpu_skip` for mesh draws |
| #151 | `gpu_skip_shadow` |
| #124 | `gpu_event_equal_wait` |
| #134 | `gpu_event_wake` |
| #135 | `reclaim_section_wait` |
| #137 | `gpu_vpool_zero_drop` |
| #138 | `texture_own_blocks` |
| #139 | `gpu_map_vpool_headroom_mib` |
| #140 | `cpu_boost_mode` |
| #160 | `gpu_upscale_standin` (+ `_shaders`) |
| #183 | `runtime_threads = lean` |

For the movies: #54 (P4rfa1t; no key). The game uses the later SDK's
`nn::codec` forms, and without #54 the runtime installs no decoder hooks.
Its decoder worker also starts at first use, and libvpx gets fewer threads
when the game has used most of its 96. The game's movies are AV1, so they
also need the movie pack (`tools/host/o2n_movies.py` re-encodes them to VP9).

For the RomFS: #161 (`tools/romfs-prep`, reads `romfs.ini`) and, optionally, #162 (RomFS image).

To build the shader pack:

- #152 and #153: `profile.ini`'s `shader_gfx_scratch_max` and
  `shader_maxregs` lines; #111 and #145: its `shader_mesh = indexed-vs`;
  #184: `shader_mesh_direct = on`.
  Like v0.1.6's `shader_host`, only the pack build reads them.
- #154: the zstd dictionaries of the game's RomFS shader archives.
- #155: the game's main is ZBIC-compressed (NSO flags 0xff).
- #156 and #157: the translator builds the game's upscaler networks.
- #158: the anti-aliasing (SMAA) compute shaders.
- #141 (`shader_dumps`): the console writes the shaders the pack lacks, for
  the fix pack below.

Runtime fixes, with no key, that the fork's runs depended on: #87, #90,
#115 to #121, #125 to #131 and #181 (PACGA and the in-flight IPC buffers are
in v0.1.6 itself). #122 and #123 make crash reports
readable.

## Settings

Change them in the **Ounce2NX** app in the homebrew menu. The defaults
below hold until you pick your own; the others are the settings app's.

Graphics:

| Setting | Choices | Default |
|---|---|---|
| Render resolution | see the settings app | 960x540 |
| Lowest resolution | see the settings app | 768x432 |
| Texture size | Full, 2048, 1024, 512, 256, 128 | 256 |

Game options:

| Setting | Choices | Default |
|---|---|---|
| Object detail | Game's choice, Lower, Lowest | Lower |
| Foliage distance | Game's choice, Half, Quarter | Game's choice |
| Frame rate | Game's choice, Adaptive 20/30/60 | Adaptive 20/30/60 |

- FPS limit 60 plays best with Adaptive 20/30/60: with 30, the runtime can
  sleep in light places and miss 30 fps near the limit.
- For a steady 20 fps (gonplop's finding): FPS limit 30, render 480x270,
  dynamic resolution on, lowest 426x240. Softer, with GPU time left for what
  the profile leaves out.
- Keep diagnostics off: with it on, the game stopped at boot.
- Keep Console mode on Handheld (the default since v0.1.6), also docked:
  the game's docked settings (fog volumes five times larger) are too heavy
  for the Switch 1.

## Left out for speed

The `gpu_skip` lines in `profile.ini` leave out grass and bushes, plants and
ivy, rain drops and some shadows; `gpu_skip_shadow = 1000` leaves out the
1000x1000 shadow maps. Without the ivy, the Sacred Forest Meadow's walls show
the sky through as dotted lines. The trees' leaves stay. Take a line out to
have its draws back. The environment map draws a face every 12 frames, the
fog fills a quarter of its cells and lights stop at four a pixel (the comments
in `profile.ini` say what each costs).

## Known issues

These come from the fork's runs, and from what the fork has that upstream
does not:

- Memory. The fork's RomFS steps cut the game's largest textures (2710 to
  603 MiB of texture files): they are proposed in #161, and without them the
  game runs out of memory. The fork also packs cold memory with LZ4; that is
  not proposed (the warp through the ocarina was fixed by the memory budget,
  #99). Upstream's RAM compression has not been tried with this game.
- Raw GPU addresses. The fork translates shaders that read memory by GPU
  address (the game's GPU culling, among others) to its own table of the
  game's pools; here they use upstream's raw window, with #102, #138 and #181
  so that it covers this profile's pools. Untested with this game.
- Speed: the GPU is the limit. In the fork, handheld with the console
  overclocked (CPU 1785 MHz, GPU 614 MHz, memory 1600 MHz), most of the play
  took 35 to 43 ms a frame on battery. On the charger (GPU 922 MHz), with the
  lines above, most places took 27 to 37 ms, the Kakariko graveyard 55 to 61
  and Lake Hylia 66 to 69.
- A texture flickers now and then.
- The game builds some shaders at run time: they need the fix pack made from
  the console's dumps (`shaders.fix.pack`).

## Setting it up

1. The title, from `profile.ini` and your `local.ini`
   ([docs/profile.md](../../docs/profile.md)).
2. The RomFS (186,583 files), made smaller from your dump with #161:
   `python3 -I tools/romfs-prep/o2n_romfs_prep.py all --profile games/zelda-oot
   <dump>/updates/<version>/romfs <work> <work>/romfs.o2n-pack`, then copy
   `romfs.o2n-pack` to `updates/<version>/` on the card
   ([docs/romfs-prep.md](../../docs/romfs-prep.md)). With #162, a RomFS image
   (`build/host/o2n_romfs_image <work>/romfs <work>/romfs.o2n-image`) saves
   about 30 MiB more, as the fork runs it.
   `sdftp.py push-romfs` alone packs the unchanged files: the game runs out of
   memory sooner.
3. The shader pack: the full extraction and build with
   `o2n_shbuild.py --profile games/zelda-oot` (or the desktop app's Shader
   pack step), which reads `profile.ini`'s `shader_*` lines.
4. The movie pack: `tools/host/o2n_movies.py` (the game's movies are AV1).
5. The fix pack, from the shaders the console dumps while the game runs. A
   dump of the game alone cannot make it.

Dump, icon and pack paths belong in the ignored `local.ini`. Don't share the
packs you build: they hold game data.

## Files

- [profile.ini](profile.ini): title, update and settings defaults, each key
  with its reason and the pull request that adds it
- `patches/`: patches for this update only, and the settings' rows, each with
  a comment
- `asm/`: the source of patches/80-object-detail.ini (`scripts/o2n_cave.py`)
- `ps-maxregs.txt`: register caps for the shader pack build
  (`profile.ini`'s `shader_maxregs`)
- [romfs.ini](romfs.ini): the RomFS steps and texture rules (`tools/romfs-prep`, #161)

## Credits

Ported from arthur-moebios/Ounce2NX. The Object detail sites, the output size
and the foliage distances follow Hookshot's notes and hotoni's Graphics-Menu;
WhiteCoreWebUI found the textures the game writes after their init and wrote
the runtime's own-use measure; gonplop found the steady 20 fps settings.
