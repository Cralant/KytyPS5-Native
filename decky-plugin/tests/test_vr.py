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
    NAMES = ("_ids", "CONFIG_DIR", "VR_DIR", "SETTINGS", "_emulator", "_games", "_executable_pieces")

    def setUp(self):
        self.dir = tempfile.mkdtemp(dir=TMP)
        self.saved = {n: getattr(main, n) for n in self.NAMES}
        main._ids = lambda: (os.getuid(), os.getgid())
        main.CONFIG_DIR = os.path.join(self.dir, "config")
        main.VR_DIR = os.path.join(main.CONFIG_DIR, "vr")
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
        self.assertEqual(self.call(self.plugin.set_vr(TID, "on")), {"ok": True})
        with open(path) as f:
            self.assertEqual(f.read(), "on\n")
        self.assertEqual(self.call(self.plugin.set_vr(TID, "off")), {"ok": True})
        with open(path) as f:
            self.assertEqual(f.read(), "off\n")

    def test_refused(self):
        for title, mode in ((TID, "yes"), (TID, ""), (TID, None), ("", "on"), ("../x", "on"), ("..", "on"), ("a/b", "on")):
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
        for word, row in (("on", True), ("off", True), ("maybe", None)):
            os.makedirs(main.VR_DIR, exist_ok=True)
            with open(os.path.join(main.VR_DIR, TID), "w") as f:
                f.write(word + "\n")
            self.assertIs(main._vr_title({}, TID, self.game), row, word)

    def test_get_game(self):
        self.eboot(b"--" + main.HEADSET_LIBRARY)
        g = self.call(self.plugin.get_game(TID))
        self.assertEqual((g["vr"], g["vr_title"]), ("off", None))
        self.call(self.plugin.find_headset(TID))
        self.call(self.plugin.set_vr(TID, "on"))
        g = self.call(self.plugin.get_game(TID))
        self.assertEqual((g["vr"], g["vr_title"]), ("on", True))

    def test_the_wrapper_reads_the_file(self):
        """vr_supported looks for the wrapper's own words."""
        with open(os.path.join(HERE, "..", "main.py"), encoding="utf-8") as f:
            marker = re.search(r'"vr_supported": _wrapper_has\(\'([^\']+)\'\)', f.read()).group(1)
        with open(os.path.join(HERE, "..", "..", "tools", "kytyps5-native", "kytyps5-run.sh"), encoding="utf-8") as f:
            self.assertIn(marker, f.read())


if __name__ == "__main__":
    unittest.main()
