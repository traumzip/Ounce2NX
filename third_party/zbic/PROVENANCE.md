# ZBIC host decoder

`zstd.c`, `zstd.h` and `zstd_errors.h` are Atmosphere-NX's single-file zstd
with `ZSTD_ZBIC_SUPPORT` (the compression that newer NSO files use for their
segments), as mirrored in https://github.com/kinnay/zbic, `src/`, at commit
11b08f2712264bbed731545085cbd9702096ceb7. They and `LICENSE` are that
repository's files, byte for byte, without modifications.

kinnay/zbic is GPL-2.0; the included LICENSE is its text. The zstd portions
keep their upstream copyright and licence notices (BSD or GPL-2.0, at the
user's choice).

Ounce2NX loads this decoder only in its host tools (the shader extractor and
`scripts/sdftp.py`). The Switch runtime does not link it, and no prebuilt
binary of it is shipped: `tools/host/o2n_zbic.py` builds it from these files
with the host's `cc` on first use, into `external/zbic/`.
