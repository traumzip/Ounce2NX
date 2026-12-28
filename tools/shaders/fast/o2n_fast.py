#!/usr/bin/env python3
"""Makes a game's fast shader pack, shaders.fast.pack (include/o2n/nvn_pack.h
O2N_PACK_FAST_NAME), from the work folder of its shader build: the shaders
again with faster code, and other versions of them for the options fast_*.
o2n_shbuild.py runs it when the profile has a list, games/<folder>/fast_shaders.tsv.

usage: o2n_fast.py --list <fast_shaders.tsv> --uam <o2n-uam> [-j N]
                   <work dir> <pack>

The list says how each shader is built, a line for each GLSL text:

  <key> <GLSL's SHA-1, first 8> <version>[=<text>.<uam>] ... [-<rule>,<rule>]

  text  g as translated, l lighter (versions.py lean), v without the outputs
        a pass without colours reads (lean_vs_text), s the surface rewriter
        (surface.py, without the rules of the last word), r the same for the
        plants' own half build (matte), f the plain fade (solid), p the same with
        a run a sample, t the turned samples (turn), x a text of ours (<key>_<version>.glsl beside the
        list's custom_shaders)
  uam   o its passes for O2N_UAM_FAST, f with small branches made straight
        code, <n> with its first scheduler aiming at n registers, a none
  A version without = has no build of its own: the one for whole pixels does.

A shader whose GLSL is not the listed one is left out, and is drawn from the
game's own pack: every line was compared with the game's shader for that text.
Results are kept in <work dir>/fast and made again only where something
changed. The pack holds code made from a dump of the game: do not share it."""
import collections
import concurrent.futures as cf
import gzip
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.join(HERE, "..", "..", "host")]
import o2n_shpack  # noqa: E402
import surface  # noqa: E402
import versions as V  # noqa: E402

VER_KEY, MASK = 0x5A17000000000001, (1 << 64) - 1
STAGE = {"vs": "vert", "hs": "tesc", "ds": "tese", "gs": "geom", "ps": "frag", "cs": "comp"}
WHOLE, HALF, HALF_OWN = (0, 1, 2), (3, 4), (5, 6)


def flags(name):
    """uam's environment for the list's second letter(s)."""
    if name == "a":
        return {"UAM_ORDER": "0"}
    m = re.fullmatch(r"(f?)(?:o|(\d+))?", name)
    env = {"UAM_FLAT": "1"} if m[1] else {}
    if m[2]:
        env.update(UAM_NOPRE="1", UAM_PRE="1", UAM_PRE_LIMIT=m[2])
    return env


def read_list(path):
    """[(key, hash, {version: (text, uam) or None}, dropped rules)]"""
    out = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            if line[0] in "#\n":
                continue
            key, sha, *words = line.split()
            drop, vers = (), {}
            for w in words:
                if w[0] == "-":
                    drop = tuple(w[1:].split(","))
                    continue
                v, _, how = w.partition("=")
                vers[int(v)] = tuple(how.split(".")) if how else None
            out.append((key, sha, vers, drop))
    return out


def glsl(work, key):
    p = os.path.join(work, "glsl", key + ".glsl")
    try:
        with gzip.open(p + ".gz", "rb") as f:
            return f.read()
    except FileNotFoundError:
        with open(p, "rb") as f:
            return f.read()


def rebias(t, to=")"):
    """Without the finer texture levels of a half build, or with these."""
    return re.sub(r", -0\.(?:5|75)\)(?=[.;)])", to, t)


class Texts:
    """The texts of one shader, each made once."""

    def __init__(self, src, vertex, drop, custom):
        self.src, self.vertex, self.drop, self.custom = src, vertex, drop, custom
        self.done = {}

    def base(self, kind, half):
        """The text for whole pixels, or what the half build starts from."""
        if kind in "sr":
            if kind not in self.done:
                rules = tuple(r for r in surface.ORDER if r not in self.drop)
                src = V.matte(self.src) if kind == "r" else self.src
                self.done[kind] = surface.opt(src, rules=rules, both=True)[:2]
            return self.done[kind][1 if half else 0]
        if kind == "l":
            if "l" not in self.done:
                self.done["l"] = V.lean(self.src, 2)[0]
            return self.done["l"]
        if kind in "fp":
            return V.solid(self.src)
        if kind == "v":
            return V.lean_vs_text(self.src)
        return self.src

    def text(self, v, kind):
        """(GLSL, what is done to the module) of version v."""
        if kind == "x":
            return self.custom(v), None
        half = v in HALF or v in HALF_OWN
        t = self.base(kind, half)
        if v in (1, 3, 5):
            t = V.inst(t, self.vertex)
        if not half:
            return t, None
        if kind == "t":
            return V.turn(V.half(t, False, True))[0], None
        if kind in "fp":
            sample = kind == "p" or v in HALF and "texture(" in t
        else:
            # Cut-out shapes too thin for half the pixels: a run a sample.
            sample = (kind == "g" and "discard;" in self.src and len(self.src) < 6000 and
                      "sampler2DArrayShadow" not in self.src)
        t = V.half(t, sample)
        if kind == "p":
            t = rebias(t, ", -0.5)")
        if kind == "r":
            return rebias(t), "centroid"
        return t, "persample" if sample else "centroid" if v in HALF_OWN and kind != "f" else None


def build(job):
    """(key, {version: entry}, what went wrong) of one line of the list."""
    (key, sha, vers, drop), work, uam, own, custom, trim, prefix = job
    sys.setrecursionlimit(30000)
    try:
        src = glsl(work, key)
        with open(os.path.join(work, "glsl", key + ".json"), encoding="utf-8") as f:
            meta = json.load(f)
    except (OSError, ValueError):
        return key, None, "not in this build"
    if hashlib.sha1(src).hexdigest()[:8] != sha:
        return key, None, "another text"
    memo = os.path.join(work, "fast", key + ".bin")
    head = o2n_shpack.entry(meta, b"")[0]
    want = hashlib.sha256(repr((own, sha, sorted(vers.items()), drop, trim,
                                head.hex())).encode()).digest()
    try:
        with open(memo, "rb") as f:
            got = f.read()
        if got[:32] == want and got[-32:] == hashlib.sha256(got[32:-32]).digest():
            return key, unpack(got[32:-32]), ""
    except OSError:
        pass
    out, bad = {}, ""
    stage = STAGE[meta["stage"]]

    def ours(v):
        with open(os.path.join(custom, "%s_%d.glsl" % (key, v)), encoding="utf-8") as f:
            return f.read()

    texts = Texts(src.decode(), stage == "vert", drop, ours)
    tmp = os.path.join(work, "fast", "%s.%d" % (key, os.getpid()))
    try:
        for v, how in sorted(vers.items()):
            if how is None:
                out[v] = head[:1] + b"\0" * 7
                continue
            t, patch = texts.text(v, how[0])
            if v == 0 and trim is not None:
                t = trim_text(t.encode(), trim).decode()
            with open(tmp, "w", encoding="utf-8", newline="\n") as f:
                f.write(t)
            env = dict(os.environ, O2N_UAM_FAST="1", UAM_RA_RETRIES="16", **flags(how[1]))
            r = subprocess.run(prefix + [uam, "-s", stage, "-o", tmp + ".o", tmp],
                               capture_output=True, env=env, timeout=900)
            if r.returncode:
                bad = "uam: " + r.stderr.decode(errors="replace").strip()[-160:]
                break
            with open(tmp + ".o", "rb") as f:
                m = f.read()
            m = V.PATCH[patch](m)
            out[v] = head + m + b"\0" * (-len(m) % 8)
    except (AssertionError, KeyError, ValueError, IndexError, TypeError, AttributeError,
            RecursionError, OSError, subprocess.SubprocessError) as e:
        bad = "%s: %s" % (type(e).__name__, str(e)[:120])
    finally:
        for p in (tmp, tmp + ".o"):
            if os.path.exists(p):
                os.unlink(p)
    if bad:  # all of a shader's versions or none
        return key, None, bad
    body = pack(out)
    with open(memo + ".tmp%d" % os.getpid(), "wb") as f:
        f.write(want + body + hashlib.sha256(body).digest())
    os.replace(memo + ".tmp%d" % os.getpid(), memo)
    return key, out, ""


def trim_text(src, reads):
    sys.path.insert(0, os.path.join(HERE, ".."))
    import o2n_shbuild
    return o2n_shbuild.trim_outputs(src, reads)[0]


def pack(out):
    return struct.pack("<I", len(out)) + b"".join(
        struct.pack("<II", v, len(e)) for v, e in sorted(out.items())) + b"".join(
            e for _v, e in sorted(out.items()))


def unpack(b):
    n, out = struct.unpack_from("<I", b)[0], {}
    at = 4 + 8 * n
    for i in range(n):
        v, size = struct.unpack_from("<II", b, 4 + 8 * i)
        out[v] = b[at:at + size]
        at += size
    return out


def write_pack(path, shaders, scratch):
    """shaders: {key: {version: entry}}. A shader's versions lie one after the
    other, as a load reads them (nvn_dk.c vers_run)."""
    order, sizes = [], {}
    for key in sorted(shaders):
        e = shaders[key]
        k = int(key, 16)
        own = [5 if len(e.get(5, b"")) > 8 else 3, 6 if len(e.get(6, b"")) > 8 else 4]
        for v in dict.fromkeys([0, 1, 2] + own + [3, 4, 5, 6]):
            if v in e:
                x = k ^ (VER_KEY * v & MASK)
                order.append((x, key, v))
                sizes[x] = len(e[v])
    at, place = 16 + 16 * len(order), {}
    for x, _key, _v in order:
        place[x] = at
        at += sizes[x]
    if at >= 1 << 32:
        raise SystemExit("o2n_fast: the pack is too large (%d bytes)" % at)
    with open(path + ".tmp", "wb") as f:
        f.write(struct.pack("<8sII", o2n_shpack.MAGIC, len(order),
                            o2n_shpack.PACK_SCRATCH_SET | scratch))
        for x in sorted(place):
            f.write(struct.pack("<QII", x, place[x], sizes[x]))
        for _x, key, v in order:
            f.write(shaders[key][v])
    os.replace(path + ".tmp", path)
    return len(order), at


def own_hash(uam):
    """What the results depend on besides the shader: uam and these files."""
    h = hashlib.sha256()
    for p in [uam] + [os.path.join(HERE, n) for n in ("o2n_fast.py", "versions.py", "surface.py",
                                                      "tree.py")]:
        with open(p, "rb") as f:
            h.update(f.read())
    return h.hexdigest()


def make(listing, uam, work, dest, jobs, trims=None, log=print):
    """Writes the pack; how many shaders are in it, and how many were left out."""
    rows = read_list(listing)
    os.makedirs(os.path.join(work, "fast"), exist_ok=True)
    prefix = ["setarch", "-R"] if shutil.which("setarch") else []
    own = own_hash(uam)
    custom = os.path.join(os.path.dirname(os.path.abspath(listing)), "custom_shaders")
    todo = [(r, work, uam, own, custom, (trims or {}).get(r[0]), prefix) for r in rows]
    shaders, bad = {}, collections.Counter()
    first, shown = {}, time.monotonic()
    log("o2n_shbuild: faster versions: compiled 0 of %d" % len(rows))
    with cf.ProcessPoolExecutor(min(jobs, 60)) as ex:  # 61 is the most Windows takes
        for i, (key, out, why) in enumerate(ex.map(build, todo, chunksize=8), 1):
            if out is None:
                bad[why.split(":")[0]] += 1
                first.setdefault(why.split(":")[0], "%s %s" % (key, why))
            else:
                shaders[key] = out
            if i == len(rows) or time.monotonic() - shown >= 2:
                shown = time.monotonic()
                log("o2n_shbuild: faster versions: compiled %d of %d" % (i, len(rows)))
    for why, n in bad.most_common():
        log("o2n_fast: %d shader(s) stay as they are, first: %s" % (n, first[why]))
    if not shaders:
        # Another version of the game, say: it runs on its own pack.
        if os.path.exists(dest):
            os.unlink(dest)
        return 0, sum(bad.values())
    # As o2n_shpack.gfx_scratch: the most any graphics module needs.
    scratch = max(o2n_shpack.scratch_of(e[o2n_shpack.module_at(e):])
                  for s in shaders.values() for e in s.values() if len(e) > 8 and e[0] != 5)
    n, size = write_pack(dest, shaders, scratch)
    log("o2n_fast: %s: %d shaders, %d modules, %.1f MiB" % (dest, len(shaders), n, size / 2**20))
    return len(shaders), sum(bad.values())


def main(argv):
    opt, pos = {"-j": str(max(1, (os.cpu_count() or 2) - 2))}, []
    it = iter(argv)
    for a in it:
        if a in ("--list", "--uam", "-j", "--trims"):
            opt[a] = next(it, None)
        else:
            pos.append(a)
    if len(pos) != 2 or not opt.get("--list") or not opt.get("--uam"):
        raise SystemExit(__doc__)
    trims = None
    if opt.get("--trims"):
        with open(opt["--trims"], encoding="utf-8") as f:
            trims = {k: v for k, v in json.load(f).items()}
    make(opt["--list"], opt["--uam"], pos[0], pos[1], int(opt["-j"]), trims,
         log=lambda m: print(m, flush=True))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
