#!/usr/bin/env python3
"""Compare the translated help pages in data, such as help.es.html, with the English ones."""

import re
import unittest
from html.parser import HTMLParser
from pathlib import Path

from test_ui_translations import FILES, ROOT, entries, is_done, pairs

ENGLISH = ("help", "translation-guide")
HEADINGS = ("h1", "h2", "h3")
# These have to come in the same order. Others, such as <b>, move with the words.
BLOCKS = HEADINGS + ("p", "ol", "ul", "li", "table", "tr", "th", "td")


class Page(HTMLParser):
    def __init__(self, path: Path) -> None:
        super().__init__()
        self.blocks = []    # (tag, id)
        self.links = []
        self.names = set()  # of buttons, menus and such, which are in <b> or <code>
        self.name = None
        self.feed(path.read_text(encoding="utf-8"))

    @property
    def ids(self) -> list:
        return [name for tag, name in self.blocks if tag in HEADINGS and name]

    def handle_starttag(self, tag, attributes):
        values = dict(attributes)
        if tag in BLOCKS:
            self.blocks.append((tag, values.get("id")))
        elif tag == "a":
            self.links.append(values["href"])
        elif tag in ("b", "code"):
            self.name = ""

    def handle_data(self, data):
        if self.name is not None:
            self.name += data

    def handle_endtag(self, tag):
        if tag in ("b", "code"):
            self.names.update(plain(part) for part in self.name.split(" > "))
            self.name = None


def plain(label: str) -> str:
    """A label without the mark of its letter in a menu and without a colon."""
    return re.sub(r"&(?!&)", "", label).strip().rstrip(":")


def translations() -> list:
    """(English file, language, its page) for every translated page."""
    out = []
    for name in ENGLISH:
        for path in sorted((ROOT / "data").glob(f"{name}.*.html")):
            out.append((name, path.name.split(".")[1], Page(path)))
    return out


class HelpPageTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.english = {name: Page(ROOT / "data" / f"{name}.html") for name in ENGLISH}
        cls.translated = translations()

    def test_spanish_is_there(self) -> None:
        self.assertLessEqual({(name, "es") for name in ENGLISH},
                             {(name, language) for name, language, _ in self.translated})

    def test_headings_and_links_are_the_same(self) -> None:
        for name, language, page in self.translated:
            with self.subTest(page=f"{name}.{language}.html"):
                self.assertEqual(self.english[name].ids, page.ids)
                self.assertEqual(sorted(self.english[name].links), sorted(page.links))

    def test_nothing_is_left_out(self) -> None:
        for name, language, page in self.translated:
            with self.subTest(page=f"{name}.{language}.html"):
                self.assertEqual(self.english[name].blocks, page.blocks)

    def test_links_lead_somewhere(self) -> None:
        for name, page in self.english.items():
            for link in page.links:
                file, _, topic = link.partition("#")
                target = self.english[file.split(".")[0] or name]
                self.assertTrue(not topic or topic in target.ids, f"{name}.html: {link}")

    def test_names_are_those_of_the_windows(self) -> None:
        labels = {}
        for file in FILES:
            for entry in filter(is_done, entries(file)):
                for text, translation in pairs(entry):
                    key = file.stem, plain(text)
                    labels.setdefault(key, set()).add(plain(translation))
        for name, language, page in self.translated:
            with self.subTest(page=f"{name}.{language}.html"):
                wanted = {label: labels[language, label] for label in self.english[name].names
                          if (language, label) in labels}
                missing = {label: names for label, names in wanted.items()
                           if not names & page.names}
                self.assertEqual({}, missing)


if __name__ == "__main__":
    unittest.main()
