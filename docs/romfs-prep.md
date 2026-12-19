# Preparing a large game's RomFS

A Switch 2 game sizes its textures, models and heaps for 12 GiB; a Switch 1
process has about 3.2 GiB. For some games smaller copies of the largest
files, and a resource size table that matches them, are what let them fit.
`tools/romfs-prep/o2n_romfs_prep.py` makes them on your PC, from your own
dump alone: it reads the dump, writes every changed file to a work folder,
never writes to the dump, and holds and downloads no game data. A profile
that uses it has a `romfs.ini` saying which steps to run and with what rules.

## What it needs

- Python 3 with numpy, and the system's libzstd (`libzstd.so.1`).
- For the texture diet: Mesa's EGL (`libEGL.so.1`, BC6H and BC7 decoding;
  a software renderer is enough) and `astcenc` on `PATH` (ASTC).
- Disk: the changed files (a few GiB), and the pack, as large as the RomFS
  after the steps.

The `tree`, `pack` and `check` steps need only Python 3.

## Running it

```bash
python3 -I tools/romfs-prep/o2n_romfs_prep.py all --profile games/<folder> \
    <dump>/updates/<version>/romfs <work> <work>/romfs.o2n-pack [-j <jobs>]
```

`all` runs, in order, the steps `romfs.ini` turns on. Each step can also be
run alone with the same `<romfs>` and `<work>`:

| Step | What it does |
|---|---|
| `textures <romfs> <work> [rules]` | The texture diet (`diet_build.py`). A texture with mip levels loses its largest levels: one when its longer side is `min_side` or more, more until the side is at most `mip_max`; the levels it keeps are the game's own bytes. A texture without mip levels is decoded, averaged 2x2 and encoded again until its side is at most `flat_max` (at least once from `min_side`, or from a folder's own side in `folders`). Names that match `keep`, float and integer formats and cube maps are left alone. Writes `<work>/changed/**.bntx.zs` and `<work>/textures.tsv`. |
| `models <romfs> <work> [-k K]` | Each shape of each model (`*.bfres.zs`) loses its K most detailed levels (`fres_droplod.py`; `levels`), or one where K do not fit; its other levels and its runtime objects stay as they were, and every kept mesh is checked byte for byte. Writes `<work>/models.tsv`. |
| `heap <romfs> <work> NAME=KIB ...` | Sets heap sizes in `System/HeapSize/*.HeapDef.byml.zs` (`[heap]`). |
| `rstb <romfs> <work>` | Lowers each changed file's entry in `System/Resource/ResourceSizeTable.*.rsizetable.zs` by what the file lost, keeping the game's margin, so the game asks for less memory when it loads it. Run it after `textures` and `models`. |
| `tree <romfs> <work>` | `<work>/romfs`: the RomFS with the changed files over the dump's, as a folder of links. Nothing is copied. |
| `pack <romfs> <work> <out>` | The tree, packed as `romfs.o2n-pack` (index and parts) by `tools/host/o2n_romfs_pack.py`, the same pack `sdftp.py push-romfs` makes. A run over an unchanged tree writes nothing. |
| `check <out> <romfs> <work> [--full]` | Reads the pack back: every file's size and its first and last 64 KiB (with `--full`, all of it) against the file it came from. |

A changed file is compressed the way the game's own file was: its zstd
dictionary (from `Pack/ZsDic.pack.zs`), its window, a content size and no
checksum. The same dump and the same libzstd give the same bytes.

### romfs.ini

```ini
[textures]
enabled = yes
mip_max = 1024        ; defaults: 1024, 2048, 512
flat_max = 2048
min_side = 512
folders = UI=256      ; top folders with their own min_side, space-separated
keep = _V[a-z]{2}$    ; texture names never changed (a regular expression)

[models]
levels = 3            ; 0 or missing: the step is off

[heap]
Program = 262144      ; NAME = KiB, as HeapDef stores them

[rstb]
enabled = yes

[pack]
enabled = yes         ; tree, pack and check
```

## Copying it to the console

Copy the pack to the update's folder on the card, in place of the `romfs`
folder (the runtime serves a pack when its index is there):

| On the PC | On the SD card |
|---|---|
| `<work>/romfs.o2n-pack/index`, `0`, `1`, ... | `/switch/ounce2nx/games/<folder>/updates/<version>/romfs.o2n-pack/` |

With the card in a card reader this takes minutes; over FTP, hours. Leave
out `.o2n-pack.json`, the PC's record of what the pack was made from. The
runtime serves the pack in place of a `romfs` folder of the same version,
which can then be deleted.
`<work>/romfs`, the tree of links, can also be given to any other tool that
takes a romfs folder.

The changed files and the pack hold data from your dump. Do not share them.
