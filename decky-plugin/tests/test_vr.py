"""The VR headset row of the Decky plugin's backend (main.py): the file the launch wrapper reads, and which games have it.

    python3 -m unittest discover -s decky-plugin/tests"""
import asyncio
import json
import os
import re
import tempfile
import unittest

from test_trophies import TMP, main

HERE = os.path.dirname(os.path.abspath(__file__))
TID = "PPSA00001"


class Vr(unittest.TestCase):
    NAMES = ("_ids", "CONFIG_DIR", "VR_DIR", "KYTYLINK", "PAD_DIR", "ENV_DIR", "ENV_DEFAULT", "SETTINGS", "_emulator", "_games", "_executable_pieces", "_kyty")

    def setUp(self):
        self.dir = tempfile.mkdtemp(dir=TMP)
        self.saved = {n: getattr(main, n) for n in self.NAMES}
        main._ids = lambda: (os.getuid(), os.getgid())
        main.CONFIG_DIR = os.path.join(self.dir, "config")
        main.VR_DIR = os.path.join(main.CONFIG_DIR, "vr")
        main.KYTYLINK = os.path.join(main.CONFIG_DIR, "kytylink")
        main.PAD_DIR = os.path.join(main.CONFIG_DIR, "controllers")
        main.ENV_DIR = os.path.join(main.CONFIG_DIR, "env")
        main.ENV_DEFAULT = os.path.join(main.CONFIG_DIR, "env-default")
        main.SETTINGS = os.path.join(self.dir, "settings.json")
        main.Plugin._addons_lock = None  # (a lock belongs to the event loop of one call here)
        self.game = os.path.join(self.dir, "game")
        os.makedirs(os.path.join(self.game, "sce_sys"))
        main._games = lambda s=None: [{"title_id": TID, "name": "G", "path": self.game, "size": 1}]
        self.plugin = main.Plugin()

    def tearDown(self):
        for n, v in self.saved.items():
            setattr(main, n, v)
        main.Plugin._addons_lock = None

    def call(self, coro):
        main.Plugin._addons_lock = None
        return asyncio.run(coro)

    def eboot(self, data):
        with open(os.path.join(self.game, "eboot.bin"), "wb") as f:
            f.write(data)

    def test_set(self):
        path = os.path.join(main.VR_DIR, TID)
        self.assertEqual(self.call(self.plugin.set_vr(TID, "automatic")), {"ok": True})
        with open(path) as f:
            self.assertEqual(f.read(), "automatic\n")
        self.assertEqual(self.call(self.plugin.set_vr(TID, "off")), {"ok": True})
        with open(path) as f:
            self.assertEqual(f.read(), "off\n")

    def test_refused(self):
        for title, mode in ((TID, "yes"), (TID, "on"), (TID, ""), (TID, None), ("", "off"), ("../x", "off"), ("..", "off"), ("a/b", "off")):
            self.assertFalse(self.call(self.plugin.set_vr(title, mode))["ok"], (title, mode))
        self.assertFalse(os.path.exists(main.VR_DIR))

    def test_the_library_is_found_in_the_executable(self):
        name = main.HEADSET_LIBRARY
        for data, uses in ((b"x" * 100 + name + b"y", True), (b"x" * 100, False), (b"libSceHmd2_stub_weak\0", False), (b"", False),
                           (b"x" * ((8 << 20) - 5) + name, True),  # (cut by the end of a piece)
                           (b"x" * ((8 << 20) - 5) + name[:-1] + b"y", False)):
            self.eboot(data)
            self.assertIs(main._needs_headset_library(self.game), uses, (len(data), data[-20:]))
        os.remove(os.path.join(self.game, "eboot.bin"))
        self.assertIsNone(main._needs_headset_library(self.game))

    def test_an_archive(self):
        emu = os.path.join(self.dir, "emu")
        main._emulator = lambda: emu
        zar = os.path.join(self.dir, "g.zar")
        open(zar, "w").close()

        def script(text):
            with open(emu, "w") as f:
                f.write("#!/bin/sh\n" + text)
            os.chmod(emu, 0o755)
        script("[ \"$1 $3\" = '--zar-cat eboot.bin' ] && printf 'xxlibSceHmd2.prx\\0yy'\n")
        self.assertIs(main._needs_headset_library(zar), True)
        # Found early: the rest is not waited for.
        script("printf 'libSceHmd2.prx\\0'; head -c 9000000 /dev/zero; exec sleep 30\n")
        before = os.times().elapsed
        self.assertIs(main._needs_headset_library(zar), True)
        self.assertLess(os.times().elapsed - before, 10)
        script("printf 'nothing'\n")
        self.assertIs(main._needs_headset_library(zar), False)
        self.assertEqual(main._executable_labels(zar), set())
        script("printf 'half'; exit 1\n")
        self.assertIsNone(main._needs_headset_library(zar))
        self.assertIsNone(main._executable_labels(zar))

    def test_looked_at_once_per_executable(self):
        self.eboot(b"--" + main.HEADSET_LIBRARY)
        self.assertIsNone(main._vr_title(main._load(), TID, self.game))
        self.assertEqual(self.call(self.plugin.find_headset(TID)), {"ok": True, "uses": True})
        self.assertIs(main._vr_title(main._load(), TID, self.game), True)
        pieces, reads = main._executable_pieces, []
        main._executable_pieces = lambda path: reads.append(path) or pieces(path)
        self.assertEqual(self.call(self.plugin.find_headset(TID)), {"ok": True, "uses": True})
        self.assertEqual(reads, [])
        self.eboot(b"an update without it")
        self.assertIsNone(main._vr_title(main._load(), TID, self.game))
        self.assertEqual(self.call(self.plugin.find_headset(TID)), {"ok": True, "uses": False})
        self.assertEqual(len(reads), 1)
        self.assertIs(main._vr_title(main._load(), TID, self.game), False)
        self.assertFalse(self.call(self.plugin.find_headset("PPSA00002"))["ok"])

    def test_an_executable_laid_over_the_game_is_looked_at(self):
        """<title id>.overlay/eboot.bin is what the game gets; the game's own file stays as it was."""
        with open(os.path.join(self.game, "sce_sys", "param.json"), "w") as f:
            json.dump({"titleId": TID}, f)
        self.eboot(b"the game's own")
        self.assertEqual(self.call(self.plugin.find_headset(TID)), {"ok": True, "uses": False})
        over = os.path.join(self.dir, TID + ".overlay")
        os.makedirs(over)
        with open(os.path.join(over, "eboot.bin"), "wb") as f:
            f.write(b"--" + main.HEADSET_LIBRARY)
        self.assertIsNone(main._vr_title(main._load(), TID, self.game))
        self.assertEqual(self.call(self.plugin.find_headset(TID)), {"ok": True, "uses": True})
        os.remove(os.path.join(over, "eboot.bin"))
        self.assertIsNone(main._vr_title(main._load(), TID, self.game))

    def test_the_key_of_an_executable(self):
        """The add-on search keeps its results by it as well: without an overlay it stays what it was."""
        with open(os.path.join(self.game, "sce_sys", "param.json"), "w") as f:
            json.dump({"titleId": TID}, f)
        self.eboot(b"1234")
        os.utime(os.path.join(self.game, "eboot.bin"), (5, 5))
        self.assertEqual(main._addon_key(self.game, TID), self.game + "|4|5")
        zar = os.path.join(self.dir, "g.zar")
        with open(zar, "wb") as f:
            f.write(b"123")
        os.utime(zar, (7, 7))
        self.assertEqual(main._addon_key(zar, TID), zar + "|3|7")
        over = os.path.join(self.dir, TID + ".overlay", "eboot.bin")
        os.makedirs(os.path.dirname(over))
        with open(over, "wb") as f:
            f.write(b"1234")
        os.utime(over, (5, 5))
        for path in (self.game, zar):  # (Kyty's --zar-cat takes it for an archive too)
            self.assertEqual(main._addon_key(path, TID), over + "|4|5")
        self.assertEqual(main._addon_key(os.path.join(self.dir, "none"), "PPSA00002"), "")

    def test_a_damaged_entry_counts_as_none(self):
        self.eboot(b"--" + main.HEADSET_LIBRARY)
        for headset in (None, "x", [], 1, {TID: None}, {TID: "x"}, {TID: [1]}, {TID: {"key": None}}, {TID: {}}):
            with open(main.SETTINGS, "w") as f:
                json.dump({"headset": headset, "games_dir": "/kept"}, f)
            self.assertIsNone(self.call(self.plugin.get_game(TID))["vr_title"], headset)
            self.assertEqual(self.call(self.plugin.find_headset(TID)), {"ok": True, "uses": True}, headset)
            self.assertIs(self.call(self.plugin.get_game(TID))["vr_title"], True, headset)
            self.assertEqual(main._load()["games_dir"], "/kept")

    def test_an_unreadable_executable_is_looked_at_again(self):
        self.assertEqual(self.call(self.plugin.find_headset(TID)), {"ok": False, "uses": False})
        self.assertNotIn("headset", main._load())

    def test_what_is_remembered_is_bounded(self):
        with open(main.SETTINGS, "w") as f:
            json.dump({"headset": {"T%d" % i: {"key": "k", "uses": True} for i in range(main.SHORTCUT_GAMES_MAX)}}, f)
        self.eboot(b"")
        self.call(self.plugin.find_headset(TID))
        seen = main._load()["headset"]
        self.assertEqual(len(seen), main.SHORTCUT_GAMES_MAX)
        self.assertNotIn("T0", seen)
        self.assertIn(TID, seen)

    def test_a_game_with_the_setting_keeps_its_row(self):
        """Set in the Home menu, which also knows what the game's other modules need."""
        self.eboot(b"")
        for word, row in (("automatic", True), ("on", True), ("off", True), ("maybe", None)):
            os.makedirs(main.VR_DIR, exist_ok=True)
            with open(os.path.join(main.VR_DIR, TID), "w") as f:
                f.write(word + "\n")
            self.assertIs(main._vr_title({}, TID, self.game), row, word)

    def test_get_game(self):
        self.eboot(b"--" + main.HEADSET_LIBRARY)
        g = self.call(self.plugin.get_game(TID))
        self.assertEqual((g["vr"], g["vr_title"]), ("off", None))
        self.call(self.plugin.find_headset(TID))
        self.call(self.plugin.set_vr(TID, "automatic"))
        g = self.call(self.plugin.get_game(TID))
        self.assertEqual((g["vr"], g["vr_title"], g["vr_link"]), ("automatic", True, False))
        with open(os.path.join(main.VR_DIR, TID), "w") as f:
            f.write("on\n")  # what it was called before
        self.call(self.plugin.set_kytylink(True))
        g = self.call(self.plugin.get_game(TID))
        self.assertEqual((g["vr"], g["vr_title"], g["vr_link"]), ("automatic", True, True))

    def test_the_codec_is_looked_for_where_kyty_looks(self):
        program, copy, system = (os.path.join(self.dir, d) for d in ("program", "copy", "system"))
        for d in (program, copy, system):
            os.makedirs(d)
        main._kyty = lambda: {"emulator": os.path.join(program, "kyty_emulator"), "dir": copy}
        saved = main.shutil.which
        ldconfig = os.path.join(system, "ldconfig")
        try:
            main.shutil.which = lambda *a, **k: None
            self.assertIs(main._kytylink_library(), False)
            for d in (program, copy):
                path = os.path.join(d, main.KYTYLINK_LIBRARY)
                with open(path, "w"):
                    self.assertIs(main._kytylink_library(), True, d)
                os.remove(path)
            os.symlink("nowhere", os.path.join(program, main.KYTYLINK_LIBRARY))
            self.assertIs(main._kytylink_library(), False)
            main.shutil.which = lambda *a, **k: ldconfig
            for name, there in ((main.KYTYLINK_LIBRARY, True), (main.KYTYLINK_LIBRARY + "0", False), ("libpyrowave-shared.so", False)):
                with open(ldconfig, "w") as f:
                    f.write("#!/bin/sh\necho '1 libs found in cache'\necho '\t%s (libc6,x86-64) => /usr/lib/%s'\n" % (name, name))
                os.chmod(ldconfig, 0o755)
                self.assertIs(main._kytylink_library(), there, name)
        finally:
            main.shutil.which = saved

    def test_the_codec_has_the_emulators_name(self):
        with open(os.path.join(HERE, "..", "..", "src", "graphics", "presentation", "headsetLinkHost.cpp"), encoding="utf-8") as f:
            self.assertIn('LIBRARY = "%s"' % main.KYTYLINK_LIBRARY, f.read())

    def test_a_link_of_the_env_file_counts_without_kytylink(self):
        os.makedirs(main.ENV_DIR)
        link = lambda: main._vr_link(TID)
        for path in (os.path.join(main.ENV_DIR, TID), main.ENV_DEFAULT):
            for text, there in (("KYTY_VR_LINK=41234\n", True), ("KYTY_VR_LINK=0\n", True), ("KYTY_VR_LINK=\n", False), ("# KYTY_VR_LINK=1\n", False)):
                with open(path, "w") as f:
                    f.write(text)
                self.assertIs(link(), there, (path, text))
            os.remove(path)
        with open(os.path.join(main.ENV_DIR, "PPSA00002"), "w") as f:
            f.write("KYTY_VR_LINK=1\n")  # another game's
        self.assertIs(link(), False)

    def test_kytylink(self):
        self.assertFalse(main._kytylink_on())
        self.assertEqual(self.call(self.plugin.set_kytylink(True)), {"ok": True})
        with open(main.KYTYLINK) as f:
            self.assertEqual(f.read(), "on\n")
        self.assertTrue(main._kytylink_on())
        self.assertEqual(self.call(self.plugin.set_kytylink(False)), {"ok": True})
        self.assertFalse(os.path.exists(main.KYTYLINK))
        self.assertEqual(self.call(self.plugin.set_kytylink(False)), {"ok": True})
        for word in ("off", "On", "", "yes"):
            with open(main.KYTYLINK, "w") as f:
                f.write(word + "\n")
            self.assertFalse(main._kytylink_on(), word)

    def test_the_headsets_controllers_are_listed_with_kytylink(self):
        kinds = main._pad_kinds
        self.assertNotIn("headset", kinds())
        self.call(self.plugin.set_kytylink(True))
        self.assertEqual(kinds(), [*main.PAD_KINDS, "headset"])
        os.makedirs(main.PAD_DIR)
        for name in ("headset", "usb-054c-09cc"):
            with open(os.path.join(main.PAD_DIR, name), "w") as f:
                f.write("stick_dead_zone=10\n")
        self.assertEqual(kinds(), [*main.PAD_KINDS, "headset", "usb-054c-09cc"])
        self.call(self.plugin.set_kytylink(False))
        self.assertIn("headset", kinds())  # what was set stays in sight

    def test_the_wrapper_reads_the_file(self):
        """vr_supported and kytylink_supported look for the wrapper's own words."""
        with open(os.path.join(HERE, "..", "main.py"), encoding="utf-8") as f:
            text = f.read()
        with open(os.path.join(HERE, "..", "..", "tools", "kytyps5-native", "kytyps5-run.sh"), encoding="utf-8") as f:
            wrapper = f.read()
        for name in ("vr_supported", "kytylink_supported"):
            marker = re.search('"' + name + r'": _wrapper_has\(\'([^\']+)\'\)', text).group(1)
            self.assertIn(marker, wrapper, name)


if __name__ == "__main__":
    unittest.main()
