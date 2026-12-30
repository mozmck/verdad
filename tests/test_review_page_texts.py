#!/usr/bin/env python3
"""Find texts of the review page that aren't translated, or that aren't used."""

import json
import re
import unittest
from html.parser import HTMLParser
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PAGE = ROOT / "web" / "review"

# Text between single quotes, perhaps in several parts that are joined.
QUOTED = r"'(?:[^'\\\n]|\\.)*'"
# Literals in page.js that look like texts, but aren't shown to anybody.
NOT_SHOWN = {"use strict", "POST", "Content-Type", "Enter"}
# What the server tells only Verdad, not the page.
ONLY_FOR_VERDAD = (
    "The server has no key yet", "The server didn't accept the key",
    "The Greek or Hebrew text", "The chapter can't be read",
)


def unquoted(literal: str) -> str:
    return re.sub(r"\\(.)", r"\1", literal[1:-1])


def joined_literals(code: str, joint: str) -> list:
    parts = rf"{QUOTED}(?:\s*{joint}\s*{QUOTED})*"
    return ["".join(unquoted(one) for one in re.findall(QUOTED, found))
            for found in re.findall(parts, code)]


def without_comments(code: str) -> str:
    return re.sub(r"/\*.*?\*/|(?<=\s)//[^\n]*|^//[^\n]*", "", code, flags=re.S | re.M)


class FixedTexts(HTMLParser):
    """The texts of index.html, and those among them that are marked."""

    def __init__(self) -> None:
        super().__init__()
        self.marked = set()
        self.unmarked = set()
        self.open = []

    def handle_starttag(self, tag, attributes):
        names = dict(attributes)
        if "aria-label" in names:
            self.marked.add(names["aria-label"])
        if tag not in ("meta", "link", "input"):
            self.open.append((tag, "data-text" in names))

    def handle_endtag(self, tag):
        self.open.pop()

    def handle_data(self, data):
        if data.strip():
            (self.marked if self.open[-1][1] else self.unmarked).add(data)


def page_texts() -> set:
    code = without_comments((PAGE / "page.js").read_text(encoding="utf-8"))
    out = set()
    for text in joined_literals(code, r"\+"):
        # A sentence, or one word that begins with a capital letter.
        is_sentence = re.match(r"(\w|\{)[^=#&/]*\s\S", text) and "." != text[0]
        if (is_sentence or re.match(r"[A-Z]", text)) and text not in NOT_SHOWN:
            out.add(text)
    for name in ("STATES", "REASONS", "REMARKS"):
        block = re.search(rf"const {name} = \{{(.*?)\n\}};", code, re.S).group(1)
        out.update(joined_literals(block, r"\+"))
    out.update(text for call in re.findall(rf"\bt\(({QUOTED})", code)
               for text in [unquoted(call)] if not re.search(
                   rf"t\({re.escape(call)}\s*\+", code))
    return out


def server_texts() -> set:
    out = set()
    for name in ("api.php", "rules.php"):
        code = (PAGE / name).read_text(encoding="utf-8")
        code = code.replace("' . LEAST_PASSWORD . '", "8").replace("' . MOST_PASSWORD . '", "72")
        code = re.sub(r'"([^"\n]*)\$name([^"\n]*)"', r"'\1{name}\2'", code)
        for found in re.findall(r"fail\(\d+,(.*?)\);", code, re.S):
            out.update(joined_literals(found, r"\.")[:1])
        if name == "rules.php":
            decisions = code[code.index("function makeDecision"):]
            out.update(text for text in joined_literals(decisions, r"\.")
                       if re.match(r"[A-Z].*\.$", text))
    return {text for text in out if not text.startswith(ONLY_FOR_VERDAD)}


def check_texts() -> set:
    code = (ROOT / "src" / "project" / "DraftText.cpp").read_text(encoding="utf-8")
    found = re.findall(r'out\.push_back\(\{"\w+", \w+, "([^"]+)"( \+ \w+)?', code)
    return {text + ("{}" if more else "") for text, more in found}


def translations(language: str) -> dict:
    code = (PAGE / "texts.js").read_text(encoding="utf-8")
    block = re.search(rf"^  {language}: \{{\n(.*?)^  \}},$", code, re.S | re.M).group(1)
    pairs = json.loads("{" + without_comments(block) + "}", object_pairs_hook=list)
    assert len(pairs) == len(dict(pairs)), "a text is there twice"
    return dict(pairs)


def places(text: str) -> list:
    return sorted(re.findall(r"\{\w*\}", text))


class ReviewPageTexts(unittest.TestCase):
    def setUp(self) -> None:
        code = (PAGE / "texts.js").read_text(encoding="utf-8")
        listed = re.search(r"const LANGUAGES = \{(.*?)\};", code).group(1)
        self.languages = [one for one in re.findall(r"(\w+):", listed) if one != "en"]
        self.code = code
        self.fixed = FixedTexts()
        self.fixed.feed((PAGE / "index.html").read_text(encoding="utf-8"))

    def test_every_text_is_translated(self) -> None:
        shown = page_texts() | self.fixed.marked | server_texts()
        checks = check_texts()
        self.assertGreater(len(shown), 110)
        self.assertEqual(len(checks), 5)
        for language in self.languages:
            texts = translations(language)
            nameless = {re.sub(r"\{\w+\}$", "{}", text) for text in texts}
            self.assertEqual(sorted(shown - set(texts)), [], language)
            self.assertEqual(sorted(checks - nameless), [], language)
            unused = {text for text in texts
                      if text not in shown and re.sub(r"\{\w+\}$", "{}", text) not in checks}
            self.assertEqual(sorted(unused), [], language)

    def test_places_for_names_are_kept(self) -> None:
        for language in self.languages:
            for english, text in translations(language).items():
                self.assertTrue(text.strip(), english)
                self.assertEqual(places(english), places(text), english)

    def test_fixed_texts_are_marked(self) -> None:
        # The name is replaced by the script, and the last one is for no script.
        others = {text for text in self.fixed.unmarked if "JavaScript" not in text}
        self.assertEqual(others, {"Translation Review"})

    def test_every_book_has_a_name(self) -> None:
        books = self.code[self.code.index("const BOOKS"):]
        for language in self.languages:
            names = re.search(rf"^  {language}: \[(.*?)\]", books, re.S | re.M).group(1)
            self.assertEqual(len(set(joined_literals(names, r"\+"))), 66, language)


if __name__ == "__main__":
    unittest.main()
