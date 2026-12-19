#!/usr/bin/env python3
"""tools/romfs-prep on a small made-up RomFS, no game data: the tree of links
(changed files over the dump's), the pack it makes for v0.1.5's packed RomFS
(tools/host/o2n_romfs_pack.py), the read-back check, the guards that keep the
dump safe, and the texture rules a profile's romfs.ini gives. The texture
rules' decisions are checked only where numpy is installed; the rest needs a
plain python3.

  python3 -m unittest discover -s tests -p 'test_romfs_prep.py'
"""
import configparser
import contextlib
import importlib.util
import io
import os
import shutil
import sys
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(REPO, "tools", "romfs-prep"))
import o2n_romfs_prep as prep  # noqa: E402

HAVE_NUMPY = importlib.util.find_spec("numpy") is not None


def quiet(fn, *args):
    with contextlib.redirect_stdout(io.StringIO()) as out:
        rc = fn(*args)
    return rc, out.getvalue()


class RomfsPrepTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="o2n-romfs-prep-")
        self.romfs = os.path.join(self.tmp, "dump", "romfs")
        self.work = os.path.join(self.tmp, "work")
        self.want = {}
        for rel, data in (("System/Resource/table.bin", b"R" * 100),
                          ("Model/a.bfres.zs", bytes(range(256)) * 600),  # over 2 x 64 KiB
                          ("Model/b.bfres.zs", b"b" * 10),
                          ("UI/menu.bntx.zs", b"u" * 3000),
                          ("top.bin", b"")):
            self.put(self.romfs, rel, data)
            self.want[rel] = data
        os.makedirs(os.path.join(self.romfs, "Empty"))
        # what the textures, models, heap and rstb steps leave: smaller copies under changed/
        for rel, data in (("UI/menu.bntx.zs", b"m" * 700), ("Model/a.bfres.zs", b"A" * 1000)):
            self.put(os.path.join(self.work, "changed"), rel, data)
            self.want[rel] = data

    def tearDown(self):
        shutil.rmtree(self.tmp)

    @staticmethod
    def put(root, rel, data):
        p = os.path.join(root, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(data)

    def test_tree_pack_check(self):
        out = os.path.join(self.work, "romfs.o2n-pack")
        rc, log = quiet(prep.cmd_pack, self.romfs, self.work, out)
        self.assertEqual(rc, 0, log)
        tree = prep.tree_dir(self.work)
        for rel, data in self.want.items():
            p = os.path.join(tree, rel)
            self.assertTrue(os.path.islink(p), rel)
            with open(p, "rb") as f:
                self.assertEqual(f.read(), data, rel)
        self.assertTrue(os.path.isdir(os.path.join(tree, "Empty")))
        # the pack as the runtime reads it: its index and data parts
        files = prep.pack_files(out)
        self.assertEqual(sorted(files), sorted(self.want))
        with prep.Parts(out) as data:
            for rel, (off, size) in files.items():
                self.assertEqual(data.read(off, size), self.want[rel], rel)
        rc, log = quiet(prep.cmd_check, out, self.romfs, self.work, True)
        self.assertEqual(rc, 0, log)
        self.assertIn("all equal", log)
        # a pack made again from an unchanged tree is left as it is
        rc, log = quiet(prep.cmd_pack, self.romfs, self.work, out)
        self.assertEqual(rc, 0)
        self.assertIn("up to date", log)
        # one byte changed in the data: the check finds it
        off, _size = files["Model/b.bfres.zs"]
        with open(os.path.join(out, "0"), "r+b") as f:
            f.seek(off)
            f.write(b"X")
        rc, log = quiet(prep.cmd_check, out, self.romfs, self.work, False)
        self.assertEqual(rc, 1)
        self.assertIn("Model/b.bfres.zs differs", log)

    def test_all_with_a_profile(self):
        prof = os.path.join(self.tmp, "profile")
        os.makedirs(prof)
        with open(os.path.join(prof, "romfs.ini"), "w") as f:
            f.write("[pack]\nenabled = yes\n")
        out = os.path.join(self.tmp, "out.o2n-pack")
        rc, log = quiet(prep.cmd_all, prof, self.romfs, self.work, out, 1)
        self.assertEqual(rc, 0, log)
        self.assertIn("== pack", log)
        self.assertIn("all equal", log)

    def test_the_dump_is_never_removed(self):
        # <work> chosen so that <work>/romfs is the dump's romfs folder
        with self.assertRaises(SystemExit):
            quiet(prep.cmd_tree, self.romfs, os.path.dirname(self.romfs))
        self.assertTrue(os.path.isfile(os.path.join(self.romfs, "top.bin")))
        # a <work>/romfs that holds real files is not a tree this tool made
        other = os.path.join(self.tmp, "other")
        self.put(os.path.join(other, "romfs"), "mine.txt", b"keep me")
        with self.assertRaises(SystemExit):
            quiet(prep.cmd_tree, self.romfs, other)
        self.assertTrue(os.path.isfile(os.path.join(other, "romfs", "mine.txt")))

    def test_rules_from_romfs_ini(self):
        def ini(text):
            cfg = configparser.ConfigParser(inline_comment_prefixes=(";", "#"), interpolation=None)
            cfg.optionxform = str
            cfg.read_string(text)
            return cfg

        cfg = ini("[textures]\nenabled = yes\nmip_max = 512 ; a comment\n"
                        "keep = _V[a-z]{2}$\nfolders = UI=256 Font=128\n")
        self.assertEqual(prep.texture_rules(cfg),
                         ["--mip-max", "512", "--keep", "_V[a-z]{2}$",
                          "--folder", "UI=256", "--folder", "Font=128"])
        self.assertEqual(prep.texture_rules(ini("[textures]\nenabled = yes\n")), [])

    @unittest.skipUnless(HAVE_NUMPY, "numpy is not installed")
    def test_texture_decisions(self):
        import diet_build as db
        bc7 = 0x20 << 8 | 1

        def tex(w, h, mips, name="t"):
            return dict(fmt=bc7, w=w, h=h, mips=mips, depth=1, tdim=1, name=name)

        db.set_rules({"mip_max": 1024, "flat_max": 2048, "min_side": 512, "folders": {"UI": 256},
                      "keep": "_V[a-z]{2}$"})
        self.assertEqual(db.decide(tex(4096, 4096, 13), "Model")[:2], (2, "mip"))
        self.assertEqual(db.decide(tex(512, 256, 10), "Model")[:2], (1, "mip"))
        self.assertEqual(db.decide(tex(256, 256, 9), "Model")[:2], (0, "keep"))
        self.assertEqual(db.decide(tex(300, 300, 1), "UI")[:2], (1, "resample"))
        self.assertEqual(db.decide(tex(300, 300, 1), "Model")[:2], (0, "keep"))
        self.assertEqual(db.decide(tex(8192, 1024, 1), "Model")[:2], (2, "resample"))
        self.assertEqual(db.decide(tex(4096, 4096, 13, "wave_Vpo"), "Model")[:2], (0, "keep"))
        db.set_rules({"keep": None, "folders": {}})
        self.assertEqual(db.decide(tex(4096, 4096, 13, "wave_Vpo"), "Model")[:2], (2, "mip"))
        self.assertEqual(db.decide(tex(300, 300, 1), "UI")[:2], (0, "keep"))


if __name__ == "__main__":
    unittest.main()
