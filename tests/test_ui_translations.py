#!/usr/bin/env python3
"""Check the translations of Verdad's own texts in data/lang."""

import ast
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FILES = sorted((ROOT / "data" / "lang").glob("*.po"))
# Languages that have every text. A new one may start with a part of them.
COMPLETE = {"es"}
UPDATE = "run tools/update_translations.sh and translate what is new"


def entries(path: Path) -> list:
    """The entries of a .po file as dictionaries, without the header."""
    out = []
    for block in re.split(r"\n\s*\n", path.read_text(encoding="utf-8")):
        entry = {"unsure": bool(re.search(r"^#,.*fuzzy", block, re.M))}
        part = None
        for line in block.splitlines():
            if line.startswith("#"):
                continue
            if not line.startswith('"'):
                part, line = line.split(" ", 1)
            entry[part] = entry.get(part, "") + ast.literal_eval(line)
        if entry.get("msgid"):
            out.append(entry)
    return out


def key(entry: dict) -> tuple:
    return entry.get("msgctxt", ""), entry["msgid"], entry.get("msgid_plural", "")


def pairs(entry: dict):
    """Every English form of an entry with its translation."""
    if "msgid_plural" not in entry:
        yield entry["msgid"], entry["msgstr"]
        return
    yield entry["msgid"], entry["msgstr[0]"]
    yield entry["msgid_plural"], entry["msgstr[1]"]


def is_done(entry: dict) -> bool:
    return not entry["unsure"] and all(text for _, text in pairs(entry))


class TranslationTests(unittest.TestCase):
    def check_pairs(self, problem) -> None:
        for file in FILES:
            wrong = [f"{file.name}: {english!r} -> {text!r}"
                     for entry in entries(file) if is_done(entry)
                     for english, text in pairs(entry) if problem(english, text)]
            self.assertEqual([], wrong)

    def test_values_are_the_same(self) -> None:
        def problem(english: str, text: str) -> bool:
            wanted, given = (set(re.findall(r"\{\w+\}", one)) for one in (english, text))
            # The form for one thing may say "another person" and leave out the number.
            return not (given <= wanted and wanted - given <= {"{n}"})
        self.check_pairs(problem)

    def test_directives_are_the_same(self) -> None:
        def directives(text: str) -> list:
            return re.findall(r"%[a-z]+", text.replace("%%", ""))
        self.check_pairs(lambda english, text: directives(english) != directives(text))

    def test_marks_are_kept(self) -> None:
        # A letter of a menu, the patterns of a file dialog, and what begins or
        # ends with a space or a line break.
        def problem(english: str, text: str) -> bool:
            ends = [(one[:1].isspace(), one[-1:].isspace()) for one in (english, text)]
            return (english.count("&") != text.count("&") or
                    re.findall(r"\t.*", english) != re.findall(r"\t.*", text) or
                    ends[0] != ends[1])
        self.check_pairs(problem)

    def test_files_are_valid(self) -> None:
        self.assertTrue(FILES)
        for file in FILES:
            self.assertIn(f'"Language: {file.stem}\\n"', file.read_text(encoding="utf-8"))
            # Translations.cpp knows only one form for one, and one for the rest.
            self.assertIn("nplurals=2; plural=(n != 1)", file.read_text(encoding="utf-8"))
            if shutil.which("msgfmt"):
                subprocess.run(["msgfmt", "--check", "--output-file=/dev/null", str(file)],
                               check=True)


    def test_books_have_the_names_of_the_review_page(self) -> None:
        source = (ROOT / "src" / "app" / "BookNames.cpp").read_text(encoding="utf-8")
        books = re.findall(r'trcLater\("a book", "([^"]+)"\)', source)[:66]
        page = (ROOT / "web" / "review" / "texts.js").read_text(encoding="utf-8")
        page = page[page.index("const BOOKS"):]
        for file in FILES:
            names = re.search(rf"\b{file.stem}: \[(.*?)\]", page, re.S)
            if not names:
                continue  # the page isn't translated to every language
            known = {entry["msgid"]: entry["msgstr"] for entry in entries(file)
                     if entry.get("msgctxt") == "a book"}
            self.assertEqual(re.findall(r"'([^']+)'", names[1]),
                             [known.get(book) for book in books], file.name)


@unittest.skipUnless(shutil.which("xgettext"), "GNU gettext isn't installed")
class SourceTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        script = (ROOT / "tools" / "update_translations.sh").read_text(encoding="utf-8")
        keywords = re.findall(r"--keyword(?:=\S+)?", script)
        sources = [str(path.relative_to(ROOT)) for path in sorted((ROOT / "src").rglob("*"))
                   if path.suffix in (".cpp", ".h")]
        with tempfile.TemporaryDirectory() as folder:
            texts = Path(folder) / "texts.pot"
            subprocess.run(["xgettext", f"--output={texts}", "--c++", "--from-code=UTF-8",
                            *keywords, *sources], cwd=ROOT, check=True)
            cls.source = entries(texts)

    def test_every_text_is_translated(self) -> None:
        used = {key(entry) for entry in self.source}
        for file in FILES:
            known = {key(entry) for entry in entries(file)}
            self.assertEqual(set(), known - used, f"{file.name} has old texts: {UPDATE}")
            if file.stem in COMPLETE:
                done = {key(entry) for entry in entries(file) if is_done(entry)}
                self.assertEqual(set(), used - done, f"{file.name} isn't complete: {UPDATE}")

    def test_only_texts_are_marked(self) -> None:
        # Pieces of HTML and SQL, names of values, and formats without words.
        code = re.compile(r"</?\w+[ />]|\b(SELECT|INSERT|UPDATE) |^[a-z]+_\w+$|^[^a-zA-Z]*$|^%s$")
        found = [entry["msgid"] for entry in self.source if code.search(entry["msgid"])]
        self.assertEqual([], found)


if __name__ == "__main__":
    unittest.main()
