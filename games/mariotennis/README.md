# Mario Tennis Fever

The Switch 2 game, update 1.1.1 (327680), on a Switch 1. Work in progress.

Textures are drawn at up to 512 pixels: the last trial tower level holds
about 770 MiB of the game's 2048x2048 texture chains, more than fits, and
512 keeps a sixteenth of it. Texture detail cuts them while the game loads
them.

## Settings

Change them in the **Ounce2NX** app in the homebrew menu. The defaults
below hold until you pick your own.

Graphics:

| Setting | Choices | Default |
|---|---|---|
| Render resolution | see the settings app | 960x540 |
| Upscaling | None, FSR 1, Bilinear, Bilinear + sharpening | Bilinear + sharpening |
| FPS limit | see the settings app | 30 fps |
| Dynamic resolution | On, Off | Off |
| Lowest resolution | see the settings app | 704x396 |
| Texture size | Full, 2048, 1024, 512, 256, 128 | 512 |
| RAM compression | On, Off | Off |
| 4th CPU core | Off, Runtime, Runtime + game | Runtime |

Game options:

| Setting | Choices | Default |
|---|---|---|
| Texture detail | Full, 512, 512 colour, 256, 256 colour, 128 | 512 colour |
| Large shadow map | 7168 (the game's), 3584, 1792, 896, 448, Off | 896 |
| Nearby shadow map | 1024 (the game's), 768, 512, Off | Off |
| Anti-aliasing | Game's choice, Forced FXAA, Off | Forced FXAA |

Console:

| Setting | Choices | Default |
|---|---|---|
| Console mode | Auto, Handheld, Docked | Handheld |
| Performance profile | Cpu1020MhzGpu460MhzEmc1600Mhz (0x92220007), Cpu1020MhzGpu460MhzEmc1331Mhz (0x92220008), Cpu1020MhzGpu384MhzEmc1331Mhz (0x00020004), Cpu1020MhzGpu384Mhz (0x00010000) | Cpu1020MhzGpu460MhzEmc1600Mhz (0x92220007) |

Console mode is the mode the game is told; Performance profile sets the
clocks in handheld mode.

## Files

- [profile.ini](profile.ini): title, update and settings defaults
- `patches/`: patches for this update only, and the settings' rows, each with
  a comment
- `asm/`: the source of longer patches

How to set a game up is in the
[README](../../README.md#getting-started-on-linux), and what each file may
hold in [docs/profile.md](../../docs/profile.md).
