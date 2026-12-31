import importlib.util
import shutil
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "tools" / "build_hebrew_verb_codes.py"
SPEC = importlib.util.spec_from_file_location("hebrew_verb_codes", SCRIPT)
BUILDER = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
sys.modules[SPEC.name] = BUILDER
SPEC.loader.exec_module(BUILDER)


class HebrewVerbCodeTests(unittest.TestCase):
    def setUp(self):
        self.codes = BUILDER.read_codes(BUILDER.CODE_FILE)
        self.entries = BUILDER.make_entries(self.codes)

    def text(self, code):
        return " ".join("".join(ET.fromstring(self.entries[code]).itertext()).split())

    def test_has_every_code_of_the_kjv(self):
        verbs = [f"TH{number}" for number in range(8680, 8810)]
        self.assertEqual([code for code, _, _ in self.codes], verbs)
        self.assertEqual(list(self.entries), sorted([*BUILDER.NOTES, *verbs]))

    def test_stems_and_moods_are_in_order(self):
        # The numbers were given out by stem and then by mood, so a slip breaks the order.
        moods = ["Imperative", "Imperfect", "Infinitive", "Participle", "Active participle",
                 "Passive participle", "Perfect"]
        order = [(stem, moods.index(mood)) for code, stem, mood in self.codes
                 if code != "TH8753"]  # A second passive participle of Peal.
        self.assertEqual(order, sorted(order))
        self.assertEqual(len(set(order)), len(order))

    def test_every_explanation_is_used(self):
        self.assertEqual({stem for _, stem, _ in self.codes}, set(BUILDER.STEMS))
        self.assertEqual({mood for _, _, mood in self.codes}, set(BUILDER.MOODS))

    def test_text_of_entries(self):
        self.assertEqual(self.text("TH8804"),
                         "TH8804 Part of Speech: VerbStem: Qal (simple, active)"
                         "Mood: Perfect (completed action)")
        self.assertIn("Stem: Aphel (Aramaic; causing, active)Mood: Imperfect",
                      self.text("TH8681"))
        self.assertIn("Stem: Polel (like Piel: intensive, active)Mood: Imperative",
                      self.text("TH8786"))
        self.assertTrue(self.text("TH8675").startswith("TH8675 Kethiv: the KJV follows"))

    @unittest.skipUnless(shutil.which("imp2ld") and shutil.which("mod2imp"),
                         "the SWORD utilities are not installed")
    def test_builds_a_module(self):
        with tempfile.TemporaryDirectory() as folder:
            library = Path(folder) / "sword"
            for _ in range(2):  # The second time it replaces the first one.
                BUILDER.build_module(library, self.entries)
            self.assertEqual(BUILDER.read_module(library), self.entries)
            conf = (library / "mods.d" / "strongsmorph.conf").read_text(encoding="utf-8")
            self.assertTrue(conf.startswith("[StrongsMorph]\n"))
            self.assertIn("Feature=HebrewParse\n", conf)
            self.assertIn("DistributionLicense=Public Domain\n", conf)
            self.assertEqual([path.name for path in Path(folder).iterdir()], ["sword"])


if __name__ == "__main__":
    unittest.main()
