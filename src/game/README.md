# Game title

`main.c` is the main of every game's installed title (the ExeFS `main`, built as
`build/o2n-game.nso`). It finds its game files and boots the game directly, as
the game's own title would.

- The title's program ID comes from `svcGetInfo(ProgramId)`. The folder under
  `sdmc:/switch/ounce2nx/games/` whose `game.ini` names that ID is the game.
  An NSP can carry that folder in its own RomFS instead, as
  `romfs:/ounce2nx/games/<folder>/` (game.ini, the dump's ExeFS, the shader
  pack and its tables): it is looked for there first.
  Its `game.ini` is then copied to the SD folder of that name when missing or
  different, for the settings app, which reads the card.
- Settings come from `settings.ini` in the folder of that name on the SD card
  (`include/o2n/config.h`), where logs and other written files go too.
- The boot is `o2n_boot` in `src/runtime/boot.c`. The screen is used only when
  the game cannot start: the reason and the log path, then a normal exit.
- No title IDs or game-specific values here. They come from the private game
  profile through `scripts/pack-game.py` and `scripts/sdftp.py push-game`.
