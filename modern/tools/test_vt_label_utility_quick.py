#!/usr/bin/env python3
"""Checks the label utility's Quick Label modes with no window (what ViewTouch's tablets use):
--quick-rolls, --quick-preview and --quick-job, in a throw-away home folder (the shipped templates,
no ViewTouch database, so the printer is PDF Preview and nothing reaches a real printer).

    python3 modern/tools/test_vt_label_utility_quick.py

Needs Pillow and reportlab (as the utility itself); not tkinter.
"""
import json
import os
import subprocess
import sys
import tempfile
import unittest

UTILITY = os.path.join(os.path.dirname(os.path.abspath(__file__)), "vt_label_utility.py")


class QuickLabelHeadless(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.home = self.tmp.name
        self.prefs = os.path.join(self.home, ".local/share/ViewTouch/quick_label.json")

    def tearDown(self):
        self.tmp.cleanup()

    def run_utility(self, *args):
        env = dict(os.environ, HOME=self.home)
        env.pop("DISPLAY", None)   # never a window
        return subprocess.run([sys.executable, UTILITY, *args], env=env, capture_output=True, text=True, timeout=120)

    def job(self, data):
        path = os.path.join(self.home, "job.json")
        with open(path, "w", encoding="utf-8") as f:
            json.dump(data, f)
        return path

    def rolls(self):
        out = os.path.join(self.home, "rolls.json")
        r = self.run_utility("--quick-rolls", "--out", out)
        self.assertEqual(r.returncode, 0, r.stderr)
        with open(out, encoding="utf-8") as f:
            return json.load(f)

    def test_rolls_list_every_label_size_with_its_printer(self):
        got = self.rolls()
        self.assertTrue(got["rolls"])
        for roll in got["rolls"]:
            self.assertEqual(set(roll), {"key", "name", "size", "printer"})
            self.assertTrue(roll["size"].endswith(" in"))
        self.assertIn(got["last"], [r["key"] for r in got["rolls"]])
        # Without --out: the same JSON on standard output.
        r = self.run_utility("--quick-rolls")
        self.assertEqual(json.loads(r.stdout.strip().splitlines()[-1]), got)

    def test_preview_is_the_printed_picture(self):
        roll = self.rolls()["rolls"][0]["key"]
        png = os.path.join(self.home, "label.png")
        r = self.run_utility("--quick-preview", self.job({"lines": ["cosmic", "", ""], "roll": roll}), "--out", png)
        self.assertEqual(r.returncode, 0, r.stderr)
        with open(png, "rb") as f:
            self.assertEqual(f.read(8), b"\x89PNG\r\n\x1a\n")
        # Nothing typed: nothing to draw.
        r = self.run_utility("--quick-preview", self.job({"lines": ["  ", ""], "roll": roll}), "--out", png + "2")
        self.assertEqual(r.returncode, 2)

    def test_print_remembers_the_roll_never_the_text(self):
        got = self.rolls()
        roll = got["rolls"][-1]["key"]
        out = os.path.join(self.home, "result.json")
        r = self.run_utility("--quick-job", self.job({"lines": ["cosmic", "dust", "SECRET-WORD", "a 4th line"],
                                                      "roll": roll, "copies": 2}), "--out", out)
        self.assertEqual(r.returncode, 0, r.stderr)
        with open(out, encoding="utf-8") as f:
            result = json.load(f)
        self.assertTrue(result["ok"])
        self.assertEqual(result["copies"], 2)
        with open(self.prefs, encoding="utf-8") as f:
            prefs = json.load(f)
        self.assertEqual(prefs["roll"], roll)
        self.assertNotIn("SECRET-WORD", json.dumps(prefs))
        self.assertEqual(self.rolls()["last"], roll)          # the tablets and the Pi start on it next time
        try:
            with open("/tmp/vt_label_utility.log", encoding="utf-8", errors="replace") as f:
                self.assertNotIn("SECRET-WORD", f.read())
        except FileNotFoundError:
            pass

    def test_nothing_typed_prints_nothing(self):
        out = os.path.join(self.home, "result.json")
        r = self.run_utility("--quick-job", self.job({"lines": ["", " "], "roll": "", "copies": 1}), "--out", out)
        self.assertEqual(r.returncode, 2)
        with open(out, encoding="utf-8") as f:
            self.assertFalse(json.load(f)["ok"])

    def test_limits(self):
        sys.path.insert(0, os.path.dirname(UTILITY))
        import vt_label_utility as u   # imports without tkinter or a display
        self.assertEqual(u.quick_job_lines(["x" * 60, "a\tb\nc", None, "four"]), ["x" * 40, "abc", ""])
        self.assertEqual(u.quick_job_lines("not a list"), [])


class BoxAndStick(unittest.TestCase):
    """A cigar box's code finds the box, not the single stick linked to it (owner 2026-12-07)."""

    def test_box_code_finds_the_box(self):
        import importlib.util
        spec = importlib.util.spec_from_file_location("vt_label_utility", UTILITY)
        lu = importlib.util.module_from_spec(spec)
        saved = sys.argv
        sys.argv = [UTILITY, "--help-not-a-mode"]
        try:
            spec.loader.exec_module(lu)
        finally:
            sys.argv = saved
        stick = {"id": "acid-kuba-kuba-5x54", "name": "ACID KUBA KUBA 5X54", "family": "PREMIUM CIGARS",
                 "price": 11.25, "barcodes": ["876742001144"],
                 "recipe": [{"ingredientId": "__parent__:876742001342", "quantity": 24}]}
        box = {"id": "acid-kuba-kuba-5x54-bx24", "name": "ACID KUBA KUBA 5X54 BX24", "family": "PREMIUM CIGARS",
               "price": 266.99, "barcodes": ["876742001342"]}
        items, seen = [], set()
        for m in (stick, box):   # the stick first, as the menu lists it
            lu.parse_vt_menu_dict(m, seen, items)
        found, (label, code) = lu.find_item_by_code(items, "876742001342")
        self.assertEqual(found["name"], "ACID KUBA KUBA 5X54 BX24")
        self.assertEqual(label, "Primary UPC")
        stick_item = next(i for i in items if i["name"] == "ACID KUBA KUBA 5X54")
        self.assertIn(("Carton UPC", "876742001342"), stick_item["upc_choices"])
        found, (label, _) = lu.find_item_by_code(items, "876742001144")
        self.assertEqual(found["name"], "ACID KUBA KUBA 5X54")


class LookupLikeThePOS(unittest.TestCase):
    """Quick Search finds like ViewTouch's look-up: every word, any order, best first (owner 2026-12-07)."""

    def test_words_any_order(self):
        import importlib.util
        spec = importlib.util.spec_from_file_location("vt_label_utility", UTILITY)
        lu = importlib.util.module_from_spec(spec)
        saved = sys.argv
        sys.argv = [UTILITY, "--help-not-a-mode"]
        try:
            spec.loader.exec_module(lu)
        finally:
            sys.argv = saved
        box = {"name": "AB CHUNK MAD 4X60 BX20", "upc": "689674157205",
               "upc_choices": [("Primary UPC", "689674157205")], "manufacturer": "ALEC BRADLEY", "category": "CIGARS"}
        self.assertEqual(lu.lookup_rank("chunk mad bx", box), 1)
        self.assertEqual(lu.lookup_rank("ab ch", box), 0)
        self.assertEqual(lu.lookup_rank("157205", box), 0)
        self.assertIsNone(lu.lookup_rank("padron", box))


if __name__ == "__main__":
    unittest.main(verbosity=2)
