import importlib.util
import json
import os
import shutil
import sqlite3
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock


ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "tools" / "import_greek_source_text.py"
SPEC = importlib.util.spec_from_file_location("greek_importer", SCRIPT)
IMPORTER = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
sys.modules[SPEC.name] = IMPORTER
SPEC.loader.exec_module(IMPORTER)

NAMES = (
    "Matthew,Mark,Luke,John,Acts,Romans,1 Corinthians,2 Corinthians,Galatians,"
    "Ephesians,Philippians,Colossians,1 Thessalonians,2 Thessalonians,1 Timothy,"
    "2 Timothy,Titus,Philemon,Hebrews,James,1 Peter,2 Peter,1 John,2 John,3 John,"
    "Jude,Revelation"
).split(",")


def item(greek, strong=3588, grammar="T-NSM", lemma="ὁ", gloss="the"):
    return {"greek": greek, "strong": strong, "grammar": grammar,
            "grammar_human": "", "dictionary_form": lemma, "definition": gloss}


def records():
    """One verse in each book; Matthew has the interesting one."""
    words = [
        item("(ὁ"),
        # The source uses the older code point for an acute accent.
        item("λ\u1f79γος,", 3056, "N-NSM", "λόγος", "a word,\n     speech"),
        item("δι\u1fbd", 1223, "PREP", "διά", "through"),
        item("εἶπε)·", 2036, "V-2AAI-3S", "εἶπον", "said"),
    ]
    result = []
    for index, (osis, name) in enumerate(zip(IMPORTER.BOOKS, NAMES)):
        verse_words = words if index == 0 else [item("ὁ")]
        result.append({
            "book_greek": "Κατἀ Ματθαίον" if index == 0 else name,
            "book_name": name, "book_name_osis": osis, "chapter": 1, "verse": 1,
            "greek_text": " ".join(w["greek"] for w in verse_words),
            "words": verse_words,
        })
    return result


class GreekImporterTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)

    def read(self, data):
        path = self.folder / "source.json"
        path.write_text(json.dumps(data), encoding="utf-8")
        return IMPORTER.read_source(path)

    def test_database_has_stable_word_ids_and_separate_punctuation(self):
        path = self.folder / "text.sqlite3"
        IMPORTER.create_database(path, self.read(records()), {"text_id": "TEST"})
        database = sqlite3.connect(path)
        self.addCleanup(database.close)
        rows = database.execute(
            "SELECT id, before, surface, after, letters, strong FROM words "
            "WHERE verse_id = 40001001 ORDER BY id").fetchall()
        self.assertEqual(rows, [
            (40001001001, "(", "ὁ", "", "ο", "G3588"),
            (40001001002, "", "λ\u03ccγος", ",", "λογοσ", "G3056"),
            (40001001003, "", "δι\u1fbd", "", "δι", "G1223"),
            (40001001004, "", "εἶπε", ")·", "ειπε", "G2036"),
        ])
        self.assertEqual(
            database.execute("SELECT gloss FROM lexemes WHERE strong = 'G3056'").fetchone(),
            ("a word, speech",))
        self.assertEqual(
            database.execute("SELECT source_name FROM books WHERE number = 40").fetchone(),
            ("Κατὰ Ματθαίον",))
        self.assertEqual(
            database.execute("SELECT max(book), count(*) FROM verses").fetchone(), (66, 27))

    def test_glosses_are_safe_to_put_in_the_module(self):
        cases = {"the": "the", 'a "bath," a measure': "a “bath,” a measure",
                 "a word: ho!": ":a word: ho!"}
        for gloss, expected in cases.items():
            self.assertEqual(IMPORTER.gloss_attribute(gloss), expected)
        for gloss in ("this & that", "<more>", 'one " quote'):
            with self.subTest(gloss), self.assertRaisesRegex(ValueError, "cannot be stored"):
                IMPORTER.gloss_attribute(gloss)

    def test_package_has_everything_another_computer_needs(self):
        expected = ["NOTICE", "sword/mods.d/tr1894.conf", "sword/modules/x/nt.bzz",
                    IMPORTER.DATABASE_NAME]
        for name in expected:
            (self.folder / name).parent.mkdir(parents=True, exist_ok=True)
            (self.folder / name).write_text(name, encoding="utf-8")
        (self.folder / "differences.csv").write_text("not included", encoding="utf-8")
        with zipfile.ZipFile(IMPORTER.build_package(self.folder)) as archive:
            self.assertEqual(sorted(archive.namelist()),
                             sorted(f"tr1894/{name}" for name in expected + ["README.txt"]))

    def test_rejects_damaged_sources(self):
        def damaged(change):
            data = records()
            change(data)
            return data
        cases = {
            "do not match": lambda d: d[0].update(greek_text="ὁ"),
            "Duplicate verse": lambda d: d.append(d[0]),
            "Missing books": lambda d: d.pop(),
            "Unexpected word": lambda d: d[1]["words"][0].update(greek="logos1"),
            "Untagged word": lambda d: d[1]["words"][0].update(strong=0),
            "Conflicting": lambda d: d[1]["words"][0].update(definition="a"),
        }
        for message, change in cases.items():
            with self.subTest(message), self.assertRaisesRegex(ValueError, message):
                self.read(damaged(change))

    def test_reports_real_differences_only_as_wording(self):
        ours = IMPORTER.source_chapters(self.read(records()))
        theirs = IMPORTER.module_chapters([
            ("Genesis 1:1", ""), ("Matthew 1:0", "heading"),
            ("Matthew 1:1",
             '<w lemma="strong:G3588" morph="robinson:T-NSM">ο</w> '
             '<seg subType="x-1" type="x-variant"><w>ρημα</w></seg>'
             '<seg type="x-variant" subType="x-2"><w lemma="strong:G3056" '
             'morph="robinson:N-ASM">λογος</w></seg> '
             '<w lemma="strong:G1223">διʼ</w> <note>και</note> '
             '<w lemma="strong:G3004 strong:G5627">ειπεν</w>'),
            ("Mark 1:1", "αυτος"),
        ])
        found = {(d.kind, d.reference, d.ours, d.theirs)
                 for d in IMPORTER.compare_wording(
                     {k: v for k, v in ours.items() if k[0] in ("Matt", "Mark")},
                     theirs, "X")}
        self.assertEqual(found, {
            ("parsing", "Matt 1:1", "λόγος N-NSM", "N-ASM"),
            ("movable ending", "Matt 1:1", "εἶπε", "ειπεν"),
            ("strongs", "Matt 1:1", "εἶπε G2036", "G3004"),
            ("wording", "Mark 1:1", "ὁ", "αυτος"),
        })

    def test_reports_words_placed_in_another_verse(self):
        ours = {("Mark", 1): [IMPORTER.ComparedWord(w, 0, "", f"Mark 1:{v}")
                              for w, v in (("α", 1), ("β", 1), ("γ", 2))]}
        theirs = {("Mark", 1): [IMPORTER.ComparedWord(w, 0, "", f"Mark 1:{v}")
                                for w, v in (("α", 1), ("β", 2), ("γ", 2))]}
        self.assertEqual(
            IMPORTER.compare_wording(ours, theirs, "X"),
            [IMPORTER.Difference("verse division", "Mark 1:1", "β", "Mark 1:2", "X")])

    def test_flags_accents_no_witness_supports(self):
        ours = IMPORTER.source_chapters(self.read(records()))
        def witness(text):
            return IMPORTER.module_chapters([("Matthew 1:1", text)])
        judged, found = IMPORTER.compare_accents(ours, {
            # A grave accent and capitals are not differences.
            "A": witness("Ὁ λογός δι’ εἶπε"), "B": witness("ὁ λογὸς δι’ εἴπε")})
        self.assertEqual(judged, 4)
        self.assertEqual([(d.ours, d.theirs) for d in found], [("λόγος", "λογός")])

    @unittest.skipUnless(shutil.which("imp2vs") and shutil.which("mod2imp"),
                         "SWORD utilities are not installed")
    def test_builds_a_module_that_reads_back_unchanged(self):
        library = self.folder / "sword"
        IMPORTER.build_module(library, self.read(records()), "abc")
        entries = dict(IMPORTER.export_module(IMPORTER.MODULE_NAME, library))
        self.assertEqual(
            entries["Matthew 1:1"].split("</w>")[0],
            '(<w lemma="strong:G3588" morph="robinson:T-NSM" gloss="the">ὁ')
        self.assertIn('gloss="a word, speech">λ\u03ccγος</w>,', entries["Matthew 1:1"])

        # A copy installed for the user must not be read instead.
        changed = records()
        changed[0]["words"][0]["greek"] = "(ἡ"
        changed[0]["greek_text"] = changed[0]["greek_text"].replace("(ὁ", "(ἡ")
        with mock.patch.dict(os.environ, {"HOME": str(self.folder)}):
            library.rename(self.folder / ".sword")
            IMPORTER.build_module(library, self.read(changed), "abc")
            entries = dict(IMPORTER.export_module(IMPORTER.MODULE_NAME, library))
        self.assertIn(">ἡ", entries["Matthew 1:1"].split("</w>")[0])


if __name__ == "__main__":
    unittest.main()
