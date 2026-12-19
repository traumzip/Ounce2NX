#!/usr/bin/env python3
"""tools/host/o2n_romfs_image.c on a small made-up RomFS: the image is read
back the way the game's RomFS reader and the runtime's image_find (a path
through the hash tables, src/runtime/romfs_boot.c) read it, and every file
must come out as it went in. The card's side (dump.c, remove.c) must find
and remove the image with no romfs folder beside it. Needs only python3 and
a C compiler (cc, or $CC); no game data. The tool is built with 4 KiB parts
so the image crosses parts.

  python3 -m unittest discover -s tests -p 'test_romfs_image.py'
"""
import os
import shutil
import struct
import subprocess
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PART = 4096
EMPTY = 0xFFFFFFFF


def romfs_hash(parent, name):
    """o2n_romfs_hash (src/common/romfs.c)."""
    h = parent ^ 123456789
    for c in name:
        h = ((h >> 5) | (h << 27)) & 0xFFFFFFFF
        h ^= c
    return h


class Image:
    def __init__(self, folder):
        names = sorted(os.listdir(folder), key=int)
        assert names == [str(k) for k in range(len(names))], names
        self.data = b"".join(open(os.path.join(folder, n), "rb").read() for n in names)
        self.sizes = [os.path.getsize(os.path.join(folder, n)) for n in names]
        h = struct.unpack_from("<10Q", self.data, 0)
        assert h[0] == 0x50, h
        self.dhash = self.data[h[1]:h[1] + h[2]]
        self.dtab = self.data[h[3]:h[3] + h[4]]
        self.fhash = self.data[h[5]:h[5] + h[6]]
        self.ftab = self.data[h[7]:h[7] + h[8]]
        self.base = h[9]

    def walk(self):
        """{path: bytes} and the empty folders, through the child and sibling links."""
        files, empty = {}, []
        stack = [(0, "")]
        while stack:
            d, path = stack.pop()
            _p, _s, child, fil, _n, _l = struct.unpack_from("<6I", self.dtab, d)
            if child == EMPTY and fil == EMPTY and path:
                empty.append(path[:-1])
            f = fil
            while f != EMPTY:
                _fp, sib, off, size, _nx, n = struct.unpack_from("<IIQQII", self.ftab, f)
                name = self.ftab[f + 0x20:f + 0x20 + n].decode()
                files[path + name] = self.data[self.base + off:self.base + off + size]
                f = sib
            c = child
            while c != EMPTY:
                n = struct.unpack_from("<I", self.dtab, c + 0x14)[0]
                stack.append((c, path + self.dtab[c + 0x18:c + 0x18 + n].decode() + "/"))
                c = struct.unpack_from("<I", self.dtab, c + 4)[0]
        return files, sorted(empty)

    def find(self, path):
        """A file's bytes by its path through the hash tables, as image_find does."""
        parent = 0
        parts = path.encode().split(b"/")
        for i, name in enumerate(parts):
            last = i == len(parts) - 1
            tab, hashes = (self.ftab, self.fhash) if last else (self.dtab, self.dhash)
            head, nxt = (0x20, 24) if last else (0x18, 16)
            b = romfs_hash(parent, name) % (len(hashes) // 4)
            e = struct.unpack_from("<I", hashes, 4 * b)[0]
            while e != EMPTY:
                n = struct.unpack_from("<I", tab, e + head - 4)[0]
                if struct.unpack_from("<I", tab, e)[0] == parent and tab[e + head:e + head + n] == name:
                    break
                e = struct.unpack_from("<I", tab, e + nxt)[0]
            else:
                return None
            if last:
                off, size = struct.unpack_from("<QQ", tab, e + 8)
                return self.data[self.base + off:self.base + off + size]
            parent = e
        return None


class RomfsImageTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.mkdtemp(prefix="o2n-romfs-image-")
        cls.tool = os.path.join(cls.tmp, "o2n_romfs_image")
        cc = os.environ.get("CC", "cc")
        subprocess.run([cc, "-O2", "-Wall", "-Wextra", "-Werror", "-DO2N_IMAGE_PART=%d" % PART,
                        "-I", os.path.join(REPO, "include"), "-o", cls.tool,
                        os.path.join(REPO, "tools/host/o2n_romfs_image.c"),
                        os.path.join(REPO, "src/common/romfs.c"),
                        os.path.join(REPO, "src/common/util.c")], check=True)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp)

    def make_tree(self, root):
        want = {}

        def put(rel, data):
            p = os.path.join(root, rel)
            os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, "wb") as f:
                f.write(data)
            want[rel] = data

        put("top.bin", bytes(range(256)) * 9)
        put("empty-file", b"")
        put("System/Resource/table.bin", b"T" * 4097)  # crosses a part
        for i in range(300):  # one folder of many names: long hash chains
            put("Model/m%03d.bfres.zs" % i, (b"%d" % i) * (i % 17 + 1))
        put("UI/Layout/deep/er/still/file.txt", "ünïcode".encode() * 3)
        put("Model/nested/a", b"a")
        os.makedirs(os.path.join(root, "Empty/Inside"))
        # a file kept elsewhere, reached through a link (as in a tree of links)
        outside = os.path.join(self.tmp, "outside.bin")
        with open(outside, "wb") as f:
            f.write(b"L" * 5000)
        os.symlink(outside, os.path.join(root, "linked.bin"))
        want["linked.bin"] = b"L" * 5000
        return want

    def test_round_trip(self):
        root = os.path.join(self.tmp, "romfs")
        out = os.path.join(self.tmp, "romfs.o2n-image")
        want = self.make_tree(root)
        os.makedirs(out)
        for k in range(200, 203):  # stale parts of a larger image
            open(os.path.join(out, str(k)), "wb").close()
        r = subprocess.run([self.tool, root, out], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        img = Image(out)
        self.assertGreater(len(img.sizes), 2)
        self.assertTrue(all(s == PART for s in img.sizes[:-1]), img.sizes)
        files, empty = img.walk()
        self.assertEqual(sorted(files), sorted(want))
        for rel, data in want.items():
            self.assertEqual(files[rel], data, rel)
            self.assertEqual(img.find(rel), data, rel)
        self.assertEqual(empty, ["Empty/Inside"])
        self.assertIsNone(img.find("Model/m300.bfres.zs"))
        self.assertIsNone(img.find("Nope/top.bin"))

    def test_usage_and_missing_folder(self):
        self.assertEqual(subprocess.run([self.tool], capture_output=True).returncode, 2)
        r = subprocess.run([self.tool, os.path.join(self.tmp, "none"), os.path.join(self.tmp, "o")],
                           capture_output=True)
        self.assertEqual(r.returncode, 1)


CARD_C = r"""
#include <stdio.h>
#include <string.h>
#include "o2n/dump.h"
#include "o2n/remove.h"
int main(int argc, char **argv)
{
    char err[256] = "";
    if (argc == 3 && strcmp(argv[1], "dump") == 0) {
        O2nDump d;
        if (o2n_dump_discover(argv[2], &d, err, sizeof(err)) != 0) {
            fprintf(stderr, "%s\n", err);
            return 1;
        }
        printf("%s\n", d.romfs);
        return 0;
    }
    if (argc == 4 && strcmp(argv[1], "rm") == 0) {
        static O2nRemovePlan plan;
        if (o2n_remove_plan(argv[2], argv[3], NULL, O2N_RM_BIT(O2N_RM_ROMFS), &plan, err,
                            sizeof(err)) != 0) {
            fprintf(stderr, "%s\n", err);
            return 1;
        }
        for (unsigned k = 0; k < plan.count; k++) {
            printf("%s\n", plan.t[k].path);
        }
        return 0;
    }
    return 2;
}
"""


class CardImageTest(unittest.TestCase):
    """The image on the card with no romfs folder beside it: the dump's
    RomFS is found (src/common/dump.c) and Game data removes the image
    (src/common/remove.c)."""

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.mkdtemp(prefix="o2n-romfs-card-")
        src = os.path.join(cls.tmp, "card.c")
        with open(src, "w") as f:
            f.write(CARD_C)
        cls.tool = os.path.join(cls.tmp, "card")
        cc = os.environ.get("CC", "cc")
        subprocess.run([cc, "-O2", "-Wall", "-Wextra", "-Werror", "-I", os.path.join(REPO, "include"),
                        "-o", cls.tool, src] +
                       [os.path.join(REPO, "src/common", n) for n in
                        ("dump.c", "remove.c", "dlc.c", "util.c")], check=True)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp)

    def run_tool(self, *args):
        r = subprocess.run([self.tool] + list(args), capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        return r.stdout.splitlines()

    def test_image_only(self):
        root = os.path.join(self.tmp, "sd")
        game = os.path.join(root, "games", "zelda")
        for v in ("base", "updates/65536"):
            os.makedirs(os.path.join(game, v, "exefs"))
            for n in ("main", "main.npdm", "rtld"):
                open(os.path.join(game, v, "exefs", n), "wb").close()
        self.assertEqual(self.run_tool("dump", game), [""])
        image = os.path.join(game, "updates", "65536", "romfs.o2n-image")
        os.makedirs(image)
        open(os.path.join(image, "0"), "wb").close()
        self.assertEqual(self.run_tool("dump", game),
                         [os.path.join(game, "updates", "65536", "romfs")])
        self.assertEqual(self.run_tool("rm", root, "zelda"), [image])



if __name__ == "__main__":
    unittest.main()
