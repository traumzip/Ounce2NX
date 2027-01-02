#!/usr/bin/env python3
"""The replacement shaders the runtime brings itself, as one small shader pack.

usage: python3 -I tools/shaders/o2n_ownshaders.py --uam <o2n-uam> --out <own.pack> [<shader.glsl> ...]
       python3 -I tools/shaders/o2n_ownshaders.py --stock --out <own.pack>
       python3 -I tools/shaders/o2n_ownshaders.py --expand <in.glsl> <out.glsl>

A shader_swap line's replacement is games/<folder>/custom_shaders/<key>.glsl,
which the game's shader pack build compiles, or
games/<folder>/runtime_shaders/<key>.glsl: that one is compiled with the
runtime and is part of it (app/Makefile), so a title gets it with an update
and its shader pack stays as it is (docs/profile.md, Shader swaps). A
custom_shaders file with an '#ifdef O2N_RUNTIME' part comes in both: the
runtime's has that part, and goes before the pack's.

The pack build knows the replaced shader's bindings; here they come from the
names the source gives its resources, which are the translator's (stage
prefix cp compute, fp pixel, vp vertex):
  uniform _cp_c3          uniform buffer bank 3 (24: push constants)
  sampler2D cp_t_tcb_8    the texture whose handle is word 0x8
  image2D cp_i_tcb_48_*   the image whose handle is word 0x48
A block named _support is the runtime's own (binding 0). Any other resource
stops the build.

A line #include "<file>" stands for that file beside the source or in
src/runtime/shaders. --expand writes one source with its includes, for the
runtime's own passes. --stock: a pack without shaders, for a runtime built
with devkitPro's uam, which has no upscalers either (docs/building.md).
"""
import argparse
import os
import re
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools", "host"))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
import o2n_profile  # noqa: E402
import o2n_shpack as shpack  # noqa: E402

SHARED = os.path.join(ROOT, "src", "runtime", "shaders")
INCLUDE = re.compile(r'^#include "([\w.-]+)"\r?$', re.M)
COMMENT = re.compile(r"//[^\n]*|/\*.*?\*/", re.S)
RESOURCE = re.compile(r"layout\s*\(([^)]*\bbinding\s*=\s*(\d+)[^)]*)\)\s*([^;{]*)")
STAGE = {"vp": ("vs", "vert"), "fp": ("ps", "frag"), "cp": ("cs", "comp")}
KEY = re.compile(r"[0-9a-f]{16}")


def die(msg):
    sys.exit("o2n_ownshaders: " + msg)


def expand(path):
    """The source at path with its includes."""
    def included(m):
        for d in (os.path.dirname(path), SHARED):
            name = os.path.join(d, m.group(1))
            if os.path.isfile(name):
                with open(name, encoding="utf-8") as f:
                    return f.read()
        die('%s: no "%s" beside it or in %s' % (path, m.group(1), SHARED))

    with open(path, encoding="utf-8") as f:
        return INCLUDE.sub(included, o2n_profile.shader_part(f.read(), True))


def bindings(path, text):
    """The source's stage and bindings, in the translator's form."""
    meta = {"stage": None, "cbufs": [], "textures": [], "images": [], "sbufs": []}
    for m in RESOURCE.finditer(COMMENT.sub("", text)):
        binding, what = int(m.group(2)), " ".join(m.group(3).split())
        if what == "uniform _support" and binding == 0:
            continue
        r = (re.fullmatch(r"uniform _(?P<st>[vfc]p)_c(?P<bank>\d+)", what) or
             re.fullmatch(r"uniform [iu]?sampler\w+ (?P<st>[vfc]p)_t_tcb_(?P<tex>[0-9A-F]+)", what) or
             re.fullmatch(r"(?:\w+ )*[iu]?image\w+ (?P<st>[vfc]p)_i_tcb_(?P<img>[0-9A-F]+)(?:_\w+)?",
                          what))
        if not r:
            die("%s: a resource whose game slot its name does not say: %s" % (path, what))
        g = r.groupdict()
        if meta["stage"] not in (None, STAGE[g["st"]][0]):
            die("%s: resources of two stages" % path)
        meta["stage"] = STAGE[g["st"]][0]
        if g.get("bank"):
            meta["cbufs"].append({"binding": binding, "slot": int(g["bank"])})
        elif g.get("tex"):
            meta["textures"].append({"binding": binding, "handle": int(g["tex"], 16)})
        else:
            meta["images"].append({"binding": binding, "handle": int(g["img"], 16)})
    if not meta["stage"]:
        die("%s: no resources" % path)
    return meta


def build(uam, path):
    """The pack entry of the shader at path."""
    text = expand(path)
    meta = bindings(path, text)
    stage = next(u for s, u in STAGE.values() if s == meta["stage"])
    with tempfile.TemporaryDirectory() as tmp:
        src, out = os.path.join(tmp, "s.glsl"), os.path.join(tmp, "s.dksh")
        with open(src, "w", encoding="utf-8") as f:
            f.write(text)
        r = subprocess.run([uam, "-s", stage, "-o", out, src], stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT, text=True, errors="replace")
        if r.returncode or not os.path.isfile(out):
            die("%s does not compile:\n%s" % (path, r.stdout))
        with open(out, "rb") as f:
            dksh = f.read()
    if not shpack.valid_dksh(dksh):
        die("%s: the compiler wrote no module" % path)
    if shpack.scratch_of(dksh) > shpack.SMALL_SCRATCH:
        die("%s needs more scratch memory than every queue has" % path)
    blob, skipped, dropped = shpack.entry(meta, dksh)
    if skipped or dropped or blob[6]:  # blob[6]: a handle that is no texture slot's
        die("%s: a binding the runtime cannot give it" % path)
    return blob


def pack(entries):
    """A shader pack (include/o2n/nvn_pack.h) of {key: entry}, as they are."""
    off = 16 + 16 * len(entries)
    index, data = b"", b""
    for key in sorted(entries):
        b = entries[key]
        index += struct.pack("<QII", key, off + len(data), len(b))
        data += b + b"\0" * (-len(b) % 8)
    return shpack.MAGIC + struct.pack("<II", len(entries), shpack.PACK_SCRATCH_SET) + index + data


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--uam")
    ap.add_argument("--stock", action="store_true")
    ap.add_argument("--expand", action="store_true")
    ap.add_argument("--out")
    ap.add_argument("files", nargs="*")
    a = ap.parse_args()
    if a.expand:
        if len(a.files) != 2:
            ap.error("--expand takes the source and where its full text goes")
        with open(a.files[1], "w", encoding="utf-8") as f:
            f.write(expand(a.files[0]))
        return
    if not a.out or bool(a.uam) == a.stock:
        ap.error("--out and one of --uam and --stock")
    entries = {}
    for path in [] if a.stock else sorted(a.files):
        name = os.path.basename(path)[:-5]
        if not path.endswith(".glsl") or not KEY.fullmatch(name):
            die("%s: the name is the shader's key, 16 hex digits, and .glsl" % path)
        if int(name, 16) in entries:
            die("%s: two games use this key" % name)
        entries[int(name, 16)] = build(a.uam, path)
    with open(a.out, "wb") as f:
        f.write(pack(entries))
    print("own shaders: %d, %d bytes" % (len(entries), os.path.getsize(a.out)))


if __name__ == "__main__":
    main()
