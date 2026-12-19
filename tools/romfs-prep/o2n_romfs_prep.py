#!/usr/bin/env python3
"""o2n_romfs_prep.py: a dump's RomFS made ready for the Switch 1, from the dump alone.

Steps (docs/romfs-prep.md). Each writes only into <work>; the dump is never changed, and nothing
here holds or downloads game data: every output is made from your own dump, on your PC.
  textures <romfs> <work> [rules] [-j N]
                                      the texture diet (diet_build.py): smaller copies of the
                                      BNTX files under <work>/changed, list in <work>/textures.tsv;
                                      rules: --mip-max N --flat-max N --min-side N
                                      --folder NAME=SIDE --keep REGEX (diet_build.py)
  models <romfs> <work> [-k K] [-j N] the most detailed levels of each model's shapes dropped
                                      (fres_droplod.py; K levels, else one), list in models.tsv
  heap <romfs> <work> NAME=KIB ...    heap sizes of System/HeapSize/*.HeapDef.byml.zs set
  rstb <romfs> <work>                 the resource size table lowered by what the textures and
                                      models above lost (the game sizes its buffers from it)
  tree <romfs> <work>                 <work>/romfs: the RomFS with <work>/changed over the dump's
                                      files, as a folder of links (nothing copied)
  pack <romfs> <work> <out>           that tree packed for the card (romfs.o2n-pack:
                                      tools/host/o2n_romfs_pack.py)
  check <out> <romfs> <work> [--full] a pack (or a RomFS image) read back: every file's size, and
                                      its first and last 64 KiB (--full: all of it), against the
                                      file it came from
  all --profile games/<folder> <romfs> <work> <out> [-j N]
                                      the steps the profile's romfs.ini turns on, in order

<romfs> is the dump's romfs folder (<dump>/updates/<version>/romfs). The zstd dictionaries come
from its Pack/ZsDic.pack.zs. Needs numpy and the system libzstd; the texture diet also needs Mesa's
EGL (BC6H/BC7 decoding, gldec.py) and astcenc on PATH (ASTC)."""
import collections
import configparser
import glob
import multiprocessing
import os
import shutil
import struct
import sys
import traceback
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bntx_list as bl  # noqa: E402
import fres_droplod as fl  # noqa: E402

zr = bl.zr  # the same zsread module (and dictionaries) diet_build uses


def _db():
    """diet_build, which needs numpy, for the steps that write files; tree, pack and check run on
    a plain Python."""
    import diet_build
    return diet_build
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "tools", "host"))
import o2n_romfs_pack as pk  # noqa: E402

PART = 0xFFFF0000  # the parts of a pack or an image (o2n/romfs.h)
M = 1048576


def changed_dir(work):
    return os.path.join(work, "changed")


def load_dicts(romfs):
    if not zr.DICTS:
        zr.load_dicts(_db().zsdic_of(romfs))


def write_file(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path + ".part", "wb") as f:
        f.write(data)
    os.replace(path + ".part", path)


def source(romfs, work, rel):
    """The file the image takes for rel: the changed copy if there is one, else the dump's."""
    c = os.path.join(changed_dir(work), rel)
    return c if os.path.isfile(c) else os.path.join(romfs, rel)


# --- textures -------------------------------------------------------------------------------

def cmd_textures(romfs, work, jobs, rules=()):
    """rules: diet_build.py's rule options (--mip-max 1024 ...), as a list of arguments."""
    out = changed_dir(work)
    os.makedirs(out, exist_ok=True)
    rc = _db().main([romfs, out, "-j", str(jobs), "--zsdic", _db().zsdic_of(romfs)] + list(rules))
    os.replace(os.path.join(out, "manifest.tsv"), os.path.join(work, "textures.tsv"))
    return rc


# --- models ---------------------------------------------------------------------------------

_M = {}


def _model_init(romfs, out, levels):
    _M.update(romfs=romfs, out=out, levels=levels)
    load_dicts(romfs)


def _model_one(rel):
    try:
        raw = open(os.path.join(_M["romfs"], rel), "rb").read()
        plain = zr.unzs(raw)
        new, st = fl.drop_safe(plain, _M["levels"])
        if new is None and _M["levels"] > 1:
            # a model the deeper cut leaves alone may still take a one-level cut
            new, st = fl.drop_safe(plain, 1)
        if new is None:
            return rel, len(raw), len(raw), len(plain), len(plain), st.get("dropped", 0), st.get("why", ""), None
        comp, _f, _g = _db().zs_like(raw, new, _db().LEVEL)
        write_file(os.path.join(_M["out"], rel), comp)
        sk = ",".join("%s:%d" % kv for kv in st["skipped"].items())
        return rel, len(raw), len(comp), len(plain), len(new), st["dropped"], sk, None
    except Exception:  # noqa: BLE001
        return rel, 0, 0, 0, 0, 0, "", traceback.format_exc()


def cmd_models(romfs, work, levels, jobs):
    out = changed_dir(work)
    os.makedirs(out, exist_ok=True)
    files = sorted(os.path.relpath(os.path.join(dp, f), romfs)
                   for dp, _, fs in os.walk(romfs, followlinks=True) for f in fs if f.endswith(".bfres.zs"))
    tot = collections.Counter()
    errs = []
    with open(os.path.join(work, "models.tsv"), "w") as man, \
            multiprocessing.Pool(jobs, _model_init, (romfs, out, levels)) as pool:
        for n, r in enumerate(pool.imap_unordered(_model_one, files, chunksize=4), 1):
            rel, s0, s1, p0, p1, dropped, _why, err = r
            if err:
                errs.append((rel, err))
                print("ERROR %s\n%s" % (rel, err), flush=True)
                continue
            man.write("\t".join(map(str, r[:7])) + "\n")
            tot["s0"] += s0
            tot["s1"] += s1
            tot["p0"] += p0
            tot["p1"] += p1
            tot["changed"] += p1 != p0
            tot["shapes"] += dropped
            if n % 1000 == 0 or n == len(files):
                print("models %5d/%d: plain %.0f -> %.0f MiB, stored %.0f -> %.0f MiB, %d changed, %d errors" % (
                    n, len(files), tot["p0"] / M, tot["p1"] / M, tot["s0"] / M, tot["s1"] / M, tot["changed"],
                    len(errs)), flush=True)
    print("models: %d of %d files changed (%d shapes); %d errors" % (tot["changed"], len(files), tot["shapes"],
                                                                     len(errs)))
    return 1 if errs else 0


# --- heap sizes -----------------------------------------------------------------------------

def byml_int_at(b, path):
    """Offset of the inline value of the integer at path (dictionary keys) in a BYML document."""
    assert b[:2] == b"YB", "not a little-endian BYML document"
    _ver, kt, _st, root = struct.unpack_from("<HIII", b, 2)
    n = struct.unpack_from("<I", b, kt)[0] >> 8
    offs = struct.unpack_from("<%dI" % (n + 1), b, kt + 4)
    keys = {b[kt + offs[i]:b.index(b"\0", kt + offs[i])].decode(): i for i in range(n)}
    node = root
    for depth, name in enumerate(path):
        if b[node] != 0xC1:
            raise KeyError("%s: not a dictionary" % "/".join(path[:depth]))
        if name not in keys:
            raise KeyError("no key %s" % name)
        k = keys[name]
        count = struct.unpack_from("<I", b, node)[0] >> 8
        for i in range(count):
            e = node + 4 + 8 * i
            if struct.unpack_from("<I", b, e)[0] & 0xFFFFFF == k:
                break
        else:
            raise KeyError("no %s" % "/".join(path[:depth + 1]))
        t, v = b[e + 3], struct.unpack_from("<I", b, e + 4)[0]
        if depth == len(path) - 1:
            if t not in (0xD1, 0xD3):
                raise KeyError("%s: not a 32-bit integer (type 0x%x)" % ("/".join(path), t))
            return e + 4
        node = v
    raise KeyError("empty path")


def cmd_heap(romfs, work, sets):
    load_dicts(romfs)
    files = sorted(glob.glob(os.path.join(romfs, "System", "HeapSize", "*.HeapDef.byml.zs")))
    if not files:
        raise SystemExit("heap: no System/HeapSize/*.HeapDef.byml.zs in %s" % romfs)
    for path in files:
        rel = os.path.relpath(path, romfs)
        raw = open(path, "rb").read()
        b = bytearray(zr.unzs(raw))
        for name, kib in sets:
            at = byml_int_at(b, ["Heaps", name, "Size"])
            was = struct.unpack_from("<I", b, at)[0]
            struct.pack_into("<I", b, at, kib)
            print("heap: %s: %s %d -> %d KiB" % (rel, name, was, kib))
        comp, _f, _g = _db().zs_like(raw, bytes(b), _db().LEVEL)
        write_file(os.path.join(changed_dir(work), rel), comp)
    return 0


# --- resource size table --------------------------------------------------------------------

def cmd_rstb(romfs, work):
    load_dicts(romfs)
    files = glob.glob(os.path.join(romfs, "System", "Resource", "ResourceSizeTable.*.rsizetable.zs"))
    if len(files) != 1:
        raise SystemExit("rstb: want one System/Resource/ResourceSizeTable.*.rsizetable.zs, found %d" % len(files))
    rel = os.path.relpath(files[0], romfs)
    old = open(files[0], "rb").read()
    t = bytearray(zr.unzs(old))
    assert t[:6] == b"RESTBL", t[:6]
    _ver, strsz, ncrc, nname = struct.unpack_from("<IIII", t, 6)
    at = {struct.unpack_from("<I", t, 22 + 8 * i)[0]: 22 + 8 * i + 4 for i in range(ncrc)}
    names = {}
    o = 22 + 8 * ncrc
    for _ in range(nname):
        names[t[o:o + strsz].split(b"\0")[0].decode()] = o + strsz
        o += strsz + 4
    for m in ("textures.tsv", "models.tsv"):
        mp = os.path.join(work, m)
        if not os.path.isfile(mp):
            continue
        n = was = now = left = missing = 0
        seen = set()
        for line in open(mp):
            f = line.rstrip("\n").split("\t")
            r, p0, p1 = f[0], int(f[3]), int(f[4])
            if p0 == p1 or r in seen:
                continue
            seen.add(r)
            key = r[:-3] if r.endswith(".zs") else r
            a = names.get(key)
            if a is None:
                a = at.get(zlib.crc32(key.encode()))
            if a is None:
                missing += 1
                continue
            s = struct.unpack_from("<I", t, a)[0]
            assert p1 < p0, (key, p0, p1)
            # Textures: the file's size plus a small margin. Models: plus their runtime objects (up
            # to about half the file for small ones), which a level cut leaves as they were.
            limit = p0 if key.endswith(".bfres") else 0x4000
            if not 0 <= s - p0 <= limit:
                left += 1
                continue
            struct.pack_into("<I", t, a, s - (p0 - p1))
            was += s
            now += s - (p0 - p1)
            n += 1
        print("rstb: %s: %d entries lowered (%.0f -> %.0f MiB); %d left as they are; %d not in the table" % (
            m, n, was / M, now / M, left, missing))
    comp, _f, _g = _db().zs_like(old, bytes(t), _db().LEVEL)
    write_file(os.path.join(changed_dir(work), rel), comp)
    return 0


# --- tree and pack -------------------------------------------------------------------------

def tree_dir(work):
    return os.path.join(work, "romfs")


def remove_tree(t):
    """Removes a tree this step made: folders and links only. Anything else in it (a real file:
    the folder is not one this tool made, perhaps the dump itself) stops the step."""
    for dp, _dirs, fs in os.walk(t):
        for f in fs:
            if not os.path.islink(os.path.join(dp, f)):
                raise SystemExit("tree: %s holds files that are not links (%s); not removed" % (
                    t, os.path.join(dp, f)))
    shutil.rmtree(t)


def cmd_tree(romfs, work):
    t = tree_dir(work)
    src = os.path.realpath(romfs)
    rt = os.path.realpath(t)
    if rt == src or src.startswith(rt + os.sep) or rt.startswith(src + os.sep):
        raise SystemExit("tree: %s is the dump's romfs folder, holds it or lies in it; pick another "
                         "<work>" % t)
    if os.path.lexists(t):
        remove_tree(t)
    nfiles = nchanged = 0
    for dp, dirs, fs in os.walk(romfs, followlinks=True):
        dirs.sort()
        rd = os.path.relpath(dp, romfs)
        os.makedirs(os.path.join(t, rd), exist_ok=True)
        if not dirs and not fs:
            # An empty folder is in the pack's record with its date: the dump's, so a pack made
            # again from an unchanged dump is seen as up to date.
            st = os.stat(dp)
            os.utime(os.path.join(t, rd), ns=(st.st_atime_ns, st.st_mtime_ns))
        for f in sorted(fs):
            rel = os.path.normpath(os.path.join(rd, f))
            c = os.path.join(changed_dir(work), rel)
            changed = os.path.isfile(c)
            os.symlink(os.path.abspath(c if changed else os.path.join(dp, f)), os.path.join(t, rel))
            nfiles += 1
            nchanged += changed
    print("tree: %s: %d files (%d of them changed), links only" % (t, nfiles, nchanged), flush=True)
    return 0


def cmd_pack(romfs, work, out):
    rc = cmd_tree(romfs, work)
    if rc:
        return rc
    try:
        sizes, written = pk.build(tree_dir(work), out, log=lambda m: print(m, flush=True))
    except pk.Error as e:
        raise SystemExit("pack: %s" % e)
    if not written:
        print("pack: %s is up to date (%d parts)" % (out, len(sizes)))
    return 0


# --- check ----------------------------------------------------------------------------------

class Parts:
    """The parts 0, 1, ... of a pack's data or of a RomFS image, read as one run of bytes."""

    def __init__(self, d):
        self.files = []
        i = 0
        while os.path.isfile(os.path.join(d, str(i))):
            self.files.append(open(os.path.join(d, str(i)), "rb"))
            i += 1
        if not self.files:
            raise SystemExit("check: no parts 0, 1, ... in %s" % d)
        self.size = sum(os.fstat(f.fileno()).st_size for f in self.files)

    def __enter__(self):
        return self

    def __exit__(self, *_exc):
        for f in self.files:
            f.close()

    def read(self, off, n):
        out = bytearray()
        while n:
            k, w = divmod(off, PART)
            f = self.files[k]
            f.seek(w)
            b = f.read(min(n, PART - w))
            if not b:
                raise EOFError(off)
            out += b
            off += len(b)
            n -= len(b)
        return bytes(out)


def pack_files(d):
    """{path: (offset in the data, size)} from a pack's index."""
    _sizes, items = pk.read_index(os.path.join(d, pk.INDEX))
    return {rel: (off, size) for rel, off, size, is_dir in items if not is_dir}


def image_files(img):
    """{path: (offset in the image, size)} from a RomFS image's directory and file tables."""
    h = struct.unpack_from("<10Q", img.read(0, 0x50))
    assert h[0] == 0x50, h
    dmeta = img.read(h[3], h[4])
    fmeta = img.read(h[7], h[8])
    data = h[9]
    out = {}

    def name(tab, e, at):
        n = struct.unpack_from("<I", tab, e + at)[0]
        return tab[e + at + 4:e + at + 4 + n].decode()

    stack = [(0, "")]
    while stack:
        d, path = stack.pop()
        _p, _s, child, fil = struct.unpack_from("<IIII", dmeta, d)
        f = fil
        while f != 0xFFFFFFFF:
            _fp, sib, off, size = struct.unpack_from("<IIQQ", fmeta, f)
            out[path + name(fmeta, f, 0x1C)] = (data + off, size)
            f = sib
        c = child
        while c != 0xFFFFFFFF:
            stack.append((c, path + name(dmeta, c, 0x14) + "/"))
            c = struct.unpack_from("<I", dmeta, c + 4)[0]
    return out


def source_files(romfs, work):
    """[(rel, size)] of every file of the RomFS, the changed copies' sizes where there are some."""
    out = []
    for dp, dirs, fs in os.walk(romfs, followlinks=True):
        dirs.sort()
        for f in sorted(fs):
            rel = os.path.relpath(os.path.join(dp, f), romfs).replace(os.sep, "/")
            out.append((rel, os.path.getsize(source(romfs, work, rel))))
    return out


def cmd_check(out, romfs, work, full):
    with Parts(out) as img:
        return check_parts(img, out, romfs, work, full)


def check_parts(img, out, romfs, work, full):
    packed = os.path.isfile(os.path.join(out, pk.INDEX))
    have = pack_files(out) if packed else image_files(img)
    want = source_files(romfs, work)
    bad = 0
    nbytes = 0
    edge = 1 << 16
    for i, (rel, size) in enumerate(want, 1):
        if rel not in have:
            print("check: missing %s" % rel)
            bad += 1
            continue
        off, isz = have.pop(rel)
        if isz != size:
            print("check: %s: size %d, want %d" % (rel, isz, size))
            bad += 1
            continue
        with open(source(romfs, work, rel), "rb") as f:
            if full or size <= 2 * edge:
                pieces = [(0, size)]
            else:
                pieces = [(0, edge), (size - edge, edge)]
            for a, n in pieces:
                for b in range(a, a + n, 1 << 22):
                    k = min(1 << 22, a + n - b)
                    f.seek(b)
                    if f.read(k) != img.read(off + b, k):
                        print("check: %s differs at 0x%x" % (rel, b))
                        bad += 1
                        break
                    nbytes += k
        if i % 20000 == 0:
            print("check: %d/%d files" % (i, len(want)), flush=True)
    for rel in sorted(have)[:20]:
        print("check: in the %s only: %s" % ("pack" if packed else "image", rel))
    bad += len(have)
    print("check: %d files, %.0f MiB compared, %s %.2f GiB in %d parts: %s" % (
        len(want), nbytes / M, "pack" if packed else "image", img.size / 2**30, len(img.files),
        "all equal" if not bad else "%d problems" % bad))
    return 1 if bad else 0


# --- all ------------------------------------------------------------------------------------

def yes(v):
    return str(v).strip().lower() in ("1", "yes", "on", "true")


def texture_rules(cfg):
    """diet_build.py's rule options from romfs.ini [textures]."""
    args = []
    for key, name in (("mip_max", "--mip-max"), ("flat_max", "--flat-max"), ("min_side", "--min-side"),
                      ("keep", "--keep")):
        v = cfg.get("textures", key, fallback="").strip()
        if v:
            args += [name, v]
    for item in cfg.get("textures", "folders", fallback="").split():
        args += ["--folder", item]
    return args


def cmd_all(profile, romfs, work, out, jobs):
    ini = os.path.join(profile, "romfs.ini")
    cfg = configparser.ConfigParser(inline_comment_prefixes=(";", "#"), interpolation=None)
    cfg.optionxform = str
    if not cfg.read(ini):
        raise SystemExit("all: no %s" % ini)
    os.makedirs(work, exist_ok=True)
    steps = []
    if yes(cfg.get("textures", "enabled", fallback="no")):
        rules = texture_rules(cfg)
        steps.append(("textures", lambda: cmd_textures(romfs, work, jobs, rules)))
    levels = cfg.getint("models", "levels", fallback=0)
    if levels:
        steps.append(("models", lambda: cmd_models(romfs, work, levels, jobs)))
    if cfg.has_section("heap") and cfg.items("heap"):
        sets = [(k, int(v, 0)) for k, v in cfg.items("heap")]
        steps.append(("heap", lambda: cmd_heap(romfs, work, sets)))
    if yes(cfg.get("rstb", "enabled", fallback="no")):
        steps.append(("rstb", lambda: cmd_rstb(romfs, work)))
    if yes(cfg.get("pack", "enabled", fallback="no")):
        steps.append(("pack", lambda: cmd_pack(romfs, work, out)))
        steps.append(("check", lambda: cmd_check(out, romfs, work, False)))
    for name, run in steps:
        print("== %s" % name, flush=True)
        rc = run()
        if rc:
            print("all: %s failed" % name)
            return rc
    return 0


def main(argv):
    args = list(argv)

    def opt(name, default=None, flag=False):
        if name in args:
            i = args.index(name)
            if flag:
                del args[i]
                return True
            v = args[i + 1]
            del args[i:i + 2]
            return v
        return default

    if not args or args[0] in ("-h", "--help"):
        print(__doc__)
        return 0 if args else 2
    cmd = args.pop(0)
    jobs = int(opt("-j", str(max(1, (os.cpu_count() or 2) - 1))))
    levels = int(opt("-k", "3"))
    full = opt("--full", flag=True)
    profile = opt("--profile")
    rules = []
    for name in ("--mip-max", "--flat-max", "--min-side", "--keep"):
        v = opt(name)
        if v is not None:
            rules += [name, v]
    while "--folder" in args:
        rules += ["--folder", opt("--folder")]
    try:
        if cmd == "textures" and len(args) == 2:
            return cmd_textures(*args, jobs, rules)
        if cmd == "models" and len(args) == 2:
            return cmd_models(*args, levels, jobs)
        if cmd == "heap" and len(args) >= 3:
            sets = [(a.split("=", 1)[0], int(a.split("=", 1)[1], 0)) for a in args[2:]]
            return cmd_heap(args[0], args[1], sets)
        if cmd == "rstb" and len(args) == 2:
            return cmd_rstb(*args)
        if cmd == "tree" and len(args) == 2:
            return cmd_tree(*args)
        if cmd == "pack" and len(args) == 3:
            return cmd_pack(*args)
        if cmd == "check" and len(args) == 3:
            return cmd_check(*args, full)
        if cmd == "all" and len(args) == 3 and profile:
            return cmd_all(profile, *args, jobs)
    except (KeyError, OSError, ValueError) as e:
        print("o2n_romfs_prep: %s: %s" % (cmd, e))
        return 1
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
