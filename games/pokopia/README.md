# Pokopia

The Switch 2 game, update 2.0.1a (655360) or 3.0.0 (720896), on a
Switch 1. Work in progress.

The engine reserves five arenas of 7.8 GiB in all. The game gets a 9.5 GiB
heap that is mapped only where it is touched. RAM compression starts off:
the game has enough memory without it. The save starts at 198 MiB and
grows as the game fills it, up to 2640 MiB.

## Settings

Change them in the **Ounce2NX** app in the homebrew menu. The defaults
below hold until you pick your own.

Graphics:

| Setting | Choices | Default |
|---|---|---|
| Render resolution | see the settings app | 960x540 |
| Upscaling | None, FSR 1, Bilinear, Bilinear + sharpening | Bilinear + sharpening |
| FPS limit | see the settings app | 30 fps |
| Dynamic resolution | On, Off | On |
| Lowest resolution | see the settings app | 704x396 |
| Texture size | Full, 2048, 1024, 512, 256, 128 | 512 |
| RAM compression | On, Off | Off |
| 4th CPU core | Off, Runtime, Runtime + game | Runtime |
| Ambient occlusion | Game's choice, Off | Off |

Game options:

| Setting | Choices | Default |
|---|---|---|
| Texture detail | Full, 512, 512 colour, 256, 256 colour, 128 | 128 |
| Shadow map | 2048 (the game's), 1024, 512, Off | Off |
| Shadow distance | Game's choice, 3/4, 1/2 | 1/2 |
| Smoother saving | On, Off | On |
| Audio filters | Game's code, Faster | Faster |

Console:

| Setting | Choices | Default |
|---|---|---|
| Console mode | Auto, Handheld, Docked | Handheld |
| Performance profile | Cpu1020MhzGpu460MhzEmc1600Mhz (0x92220007), Cpu1020MhzGpu460MhzEmc1331Mhz (0x92220008), Cpu1020MhzGpu384MhzEmc1331Mhz (0x00020004), Cpu1020MhzGpu384Mhz (0x00010000) | Cpu1020MhzGpu460MhzEmc1600Mhz (0x92220007) |

Console mode is the mode the game is told; Performance profile sets the
clocks in handheld mode.

**Version and DLC** shows when the SD card holds both updates or a DLC:
**Game version** picks the update that starts, and each DLC row turns that
DLC on or off.

## Files

- [profile.ini](profile.ini): title, save sizes and settings defaults
- `patches/`: patches both updates share (the Upscaling and Ambient
  occlusion rows), each with a comment
- `versions/655360/`, `versions/720896/`: each update's `version.ini` (its
  module ID and name), its `patches/` (the other rows) and `asm/` (the
  source of longer patches)
- `custom_shaders/`: replacement shaders

How to set a game up is in the
[README](../../README.md#getting-started-on-linux), and what each file may
hold in [docs/profile.md](../../docs/profile.md).
