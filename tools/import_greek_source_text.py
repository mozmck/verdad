#!/usr/bin/env python3
"""Build Verdad's Greek source text for translation work.

Reads the accented Scrivener 1894 Textus Receptus published by
https://github.com/honza/textus-receptus (data/gnt.flat.json) and writes a
word-level SQLite database, SWORD modules generated from it, and a report
comparing the text with Greek modules that are already installed. The short
glosses come from greek_glosses.tsv beside this file.
"""

from __future__ import annotations

import argparse
import collections
import csv
import datetime as dt
import difflib
import itertools
import json
import os
import re
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import unicodedata
import zipfile
from pathlib import Path
from typing import Dict, Iterable, List, NamedTuple, Optional, Sequence, Tuple

sys.path.insert(0, str(Path(__file__).resolve().parent))

from apertium_morphology import sha256_file  # noqa: E402


GENERATOR = "tools/import_greek_source_text.py"
# Raise this whenever the text, the tags or the glosses change: Verdad compares
# it to tell which of two copies of the database is newer.
GENERATOR_VERSION = "2"
SCHEMA_VERSION = 2
SOURCE_URL = "https://github.com/honza/textus-receptus"
SOURCE_TERMS = "Free of charge without any limitation on use; credit appreciated"
TITLE = "Textus Receptus (Scrivener 1894), accented"
MODULE_NAME = "TR1894"
GLOSS_LANGUAGES = ("en", "es")
STEPBIBLE_URL = "https://STEPBible.github.io/STEPBible-Data"
UBS_URL = "https://github.com/ubsicap/ubs-open-license"
# Shown to people who read in the language, so in that language.
GLOSS_TERMS = {
    "en": f"STEPBible.org / Tyndale House Cambridge ({STEPBIBLE_URL}), CC BY 4.0; "
          "some shortened or corrected for Verdad",
    "es": "elegidos del UBS Dictionary of the Greek New Testament, "
          f"(c) United Bible Societies ({UBS_URL}), o redactados para Verdad; CC BY-SA 4.0",
}
DATABASE_NAME = "tr1894.sqlite3"
PACKAGE_NAME = "tr1894.zip"
DEFAULT_OUTPUT = Path(__file__).resolve().parent / "data" / "greek-tr"
GLOSS_FILE = Path(__file__).resolve().parent / "greek_glosses.tsv"

# Canonical order; numbering follows the 66-book canon so that Hebrew texts
# can use 1-39 later.
BOOKS = (
    "Matt Mark Luke John Acts Rom 1Cor 2Cor Gal Eph Phil Col 1Thess 2Thess "
    "1Tim 2Tim Titus Phlm Heb Jas 1Pet 2Pet 1John 2John 3John Jude Rev"
).split()
FIRST_BOOK_NUMBER = 40

ELISION = "\u1fbd"       # as in δι᾽
NUMERAL_SIGN = "\u00b4"  # as in ιβ´, "twelve"
WORD_PATTERN = re.compile(
    rf"(?P<before>\(?)(?P<word>[^\W\d_]+[{ELISION}{NUMERAL_SIGN}]?)(?P<after>[.,·;)\-]*)"
)
MOVABLE_ENDINGS = re.compile(r"(?<=[ειη])ν$|(?<=^ουτω)σ$")


class Word(NamedTuple):
    before: str
    surface: str
    after: str
    strong: int
    morph: str


class Verse(NamedTuple):
    book: str
    chapter: int
    verse: int
    words: Tuple[Word, ...]

    @property
    def text(self) -> str:
        return " ".join(w.before + w.surface + w.after for w in self.words)


class SourceText(NamedTuple):
    book_names: Dict[str, Tuple[str, str]]
    verses: List[Verse]
    lexemes: Dict[int, Tuple[str, str]]
    morph_descriptions: Dict[str, str]


class ComparedWord(NamedTuple):
    """A word from an installed module, for comparison only."""

    surface: str
    strong: int
    morph: str
    reference: str


class Difference(NamedTuple):
    kind: str
    reference: str
    ours: str
    theirs: str
    module: str


# --- Greek text helpers ---------------------------------------------------


def nfc(text: str) -> str:
    return unicodedata.normalize("NFC", text)


def letters_only(text: str) -> str:
    """Lower-case letters without accents, breathings or punctuation."""
    decomposed = unicodedata.normalize("NFD", text.lower())
    # Ll only: some texts write the elision mark as a modifier letter.
    letters = "".join(c for c in decomposed if unicodedata.category(c) == "Ll")
    # Many texts and keyboards write the numeral stigma as a final sigma.
    return letters.replace("ς", "σ").replace("ϛ", "σ")


def without_movable_ending(letters: str) -> str:
    """Treat λεγουσι/λεγουσιν and ουτω/ουτως as the same word."""
    return MOVABLE_ENDINGS.sub("", letters) if len(letters) > 3 else letters


def accent_form(text: str) -> str:
    """Accented spelling, ignoring case and the acute/grave alternation."""
    decomposed = unicodedata.normalize("NFD", text.lower())
    kept = "".join(c for c in decomposed if unicodedata.category(c) in ("Ll", "Mn"))
    return nfc(kept.replace("\u0300", "\u0301"))


# --- Reading the source ---------------------------------------------------


def read_source(path: Path) -> SourceText:
    with path.open(encoding="utf-8") as source:
        records = json.load(source)

    book_names: Dict[str, Tuple[str, str]] = {}
    verses: List[Verse] = []
    lexemes: Dict[int, Tuple[str, str]] = {}
    morph_descriptions: Dict[str, str] = {}
    seen = set()

    for record in records:
        book = record["book_name_osis"]
        reference = (book, int(record["chapter"]), int(record["verse"]))
        label = "{}.{}.{}".format(*reference)
        if book not in BOOKS:
            raise ValueError(f"Unknown book: {book}")
        if reference in seen:
            raise ValueError(f"Duplicate verse: {label}")
        seen.add(reference)
        if not record["words"]:
            raise ValueError(f"Verse without words: {label}")

        # The source writes κατα with a breathing where the grave belongs.
        greek_name = nfc(record["book_greek"]).replace("Κατἀ", "Κατὰ")
        book_names.setdefault(book, (record["book_name"], greek_name))

        words = []
        for item in record["words"]:
            match = WORD_PATTERN.fullmatch(nfc(item["greek"]))
            if not match:
                raise ValueError(f"Unexpected word in {label}: {item['greek']!r}")
            strong = int(item["strong"])
            if strong <= 0 or not item["grammar"]:
                raise ValueError(f"Untagged word in {label}: {item['greek']!r}")
            words.append(Word(match["before"], match["word"], match["after"],
                              strong, item["grammar"]))

            lexeme = (nfc(item["dictionary_form"]).strip(),
                      " ".join(item["definition"].split()))
            if lexemes.setdefault(strong, lexeme) != lexeme:
                raise ValueError(f"Conflicting dictionary entries for G{strong}")
            if item["grammar_human"]:
                morph_descriptions.setdefault(item["grammar"], item["grammar_human"])

        verse = Verse(*reference, tuple(words))
        if verse.text != nfc(record["greek_text"]):
            raise ValueError(f"Words do not match the verse text: {label}")
        verses.append(verse)

    missing = [book for book in BOOKS if book not in book_names]
    if missing:
        raise ValueError(f"Missing books: {', '.join(missing)}")
    verses.sort(key=lambda v: (BOOKS.index(v.book), v.chapter, v.verse))
    return SourceText(book_names, verses, lexemes, morph_descriptions)


Glosses = Dict[str, Dict[int, str]]


def read_glosses(path: Path, lexemes: Dict[int, Tuple[str, str]]) -> Glosses:
    """The short glosses by language, one for every dictionary word."""
    glosses: Glosses = {language: {} for language in GLOSS_LANGUAGES}
    with path.open(encoding="utf-8") as source:
        for line in source:
            if line.startswith("#"):
                continue
            strong, lemma, english, _, spanish, _ = nfc(line).rstrip("\n").split("\t")
            number = int(strong[1:])
            if number not in lexemes or lexemes[number][0] != lemma:
                raise ValueError(f"Gloss for a word that is not in the text: {strong} {lemma}")
            if number in glosses["en"]:
                raise ValueError(f"Two lines of glosses for {strong}")
            for language, gloss in (("en", english), ("es", spanish)):
                if not gloss or gloss != gloss.strip():
                    raise ValueError(f"Missing or untidy gloss for {strong} ({language})")
                glosses[language][number] = gloss
    missing = sorted(set(lexemes) - set(glosses["en"]))
    if missing:
        raise ValueError(f"No glosses for G{missing[0]} and {len(missing) - 1} other words")
    return glosses


# --- Database -------------------------------------------------------------


def verse_id(verse: Verse) -> int:
    """BBCCCVVV, for example 43003016 for John 3:16."""
    number = FIRST_BOOK_NUMBER + BOOKS.index(verse.book)
    return (number * 1000 + verse.chapter) * 1000 + verse.verse


def create_database(output: Path, text: SourceText, glosses: Glosses,
                    metadata: Dict[str, str]) -> None:
    output.parent.mkdir(parents=True, exist_ok=True)
    temporary = output.with_suffix(output.suffix + ".tmp")
    if temporary.exists():
        temporary.unlink()

    database = sqlite3.connect(temporary)
    try:
        database.executescript(
            f"""
            PRAGMA journal_mode = OFF;
            PRAGMA synchronous = OFF;
            PRAGMA foreign_keys = ON;
            PRAGMA user_version = {SCHEMA_VERSION};
            CREATE TABLE metadata (
                key TEXT PRIMARY KEY,
                value TEXT NOT NULL
            );
            CREATE TABLE books (
                number INTEGER PRIMARY KEY,
                osis TEXT NOT NULL UNIQUE,
                name TEXT NOT NULL,
                source_name TEXT NOT NULL
            );
            CREATE TABLE verses (
                id INTEGER PRIMARY KEY,          -- BBCCCVVV
                book INTEGER NOT NULL REFERENCES books(number),
                chapter INTEGER NOT NULL,
                verse INTEGER NOT NULL,
                text TEXT NOT NULL,
                UNIQUE(book, chapter, verse)
            );
            CREATE TABLE lexemes (
                strong TEXT PRIMARY KEY,
                lemma TEXT NOT NULL,
                gloss TEXT NOT NULL              -- the dictionary's definition
            );
            CREATE TABLE glosses (
                strong TEXT NOT NULL REFERENCES lexemes(strong),
                language TEXT NOT NULL,
                gloss TEXT NOT NULL,             -- short, to show under a word
                PRIMARY KEY(strong, language)
            ) WITHOUT ROWID;
            CREATE TABLE morphology (
                code TEXT PRIMARY KEY,
                description TEXT NOT NULL        -- empty when the source has none
            );
            CREATE TABLE words (
                id INTEGER PRIMARY KEY,          -- BBCCCVVVWWW
                verse_id INTEGER NOT NULL REFERENCES verses(id),
                position INTEGER NOT NULL,       -- from 1
                before TEXT NOT NULL,            -- punctuation around the word
                surface TEXT NOT NULL,
                after TEXT NOT NULL,
                letters TEXT NOT NULL,           -- lower case, no accents
                strong TEXT NOT NULL REFERENCES lexemes(strong),
                morph TEXT NOT NULL REFERENCES morphology(code),
                UNIQUE(verse_id, position)
            );
            """
        )
        database.executemany("INSERT INTO metadata VALUES (?, ?)", sorted(metadata.items()))
        database.executemany(
            "INSERT INTO books VALUES (?, ?, ?, ?)",
            [(FIRST_BOOK_NUMBER + i, book, *text.book_names[book])
             for i, book in enumerate(BOOKS)],
        )
        database.executemany(
            "INSERT INTO lexemes VALUES (?, ?, ?)",
            [(f"G{number}", *entry) for number, entry in sorted(text.lexemes.items())],
        )
        database.executemany(
            "INSERT INTO glosses VALUES (?, ?, ?)",
            [(f"G{number}", language, gloss) for language, entries in glosses.items()
             for number, gloss in entries.items()],
        )
        codes = sorted({word.morph for verse in text.verses for word in verse.words})
        database.executemany(
            "INSERT INTO morphology VALUES (?, ?)",
            [(code, text.morph_descriptions.get(code, "")) for code in codes],
        )
        for verse in text.verses:
            identifier = verse_id(verse)
            database.execute(
                "INSERT INTO verses VALUES (?, ?, ?, ?, ?)",
                (identifier, identifier // 1000000, verse.chapter, verse.verse, verse.text),
            )
            database.executemany(
                "INSERT INTO words VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)",
                [(identifier * 1000 + position, identifier, position, word.before,
                  word.surface, word.after, letters_only(word.surface),
                  f"G{word.strong}", word.morph)
                 for position, word in enumerate(verse.words, 1)],
            )
        database.executescript(
            """
            CREATE INDEX words_strong ON words(strong);
            CREATE INDEX words_letters ON words(letters);
            """
        )
        database.commit()
        if database.execute("PRAGMA foreign_key_check").fetchone():
            raise RuntimeError("The database contains dangling references")
        if database.execute("PRAGMA integrity_check").fetchone()[0] != "ok":
            raise RuntimeError("The database failed its integrity check")
    except BaseException:
        database.close()
        temporary.unlink()
        raise
    database.close()
    os.replace(temporary, output)


# --- SWORD modules --------------------------------------------------------


def module_name(language: str) -> str:
    return MODULE_NAME if language == "en" else f"{MODULE_NAME}_{language}"


def gloss_attribute(gloss: str) -> str:
    # SWORD misreads an "&" inside a tag, so nothing here may need escaping.
    gloss = re.sub(r'"([^"]*)"', "“\\1”", gloss)
    if any(character in gloss for character in '"&<>'):
        raise ValueError(f"Gloss cannot be stored in the module: {gloss!r}")
    # SWORD drops everything up to the first colon, so give it one to drop.
    return f":{gloss}" if ":" in gloss else gloss


def verse_osis(verse: Verse, glosses: Dict[int, str]) -> str:
    return " ".join(
        f'{w.before}<w lemma="strong:G{w.strong}" morph="robinson:{w.morph}" '
        f'gloss="{gloss_attribute(glosses[w.strong])}">{w.surface}</w>{w.after}'
        for w in verse.words
    )


MODULE_DETAILS = {
    "en": {
        "description": f"Description={TITLE}",
        "glosses": "a short English gloss for each word. The glosses are from "
                   "STEPBible.org / Tyndale House Cambridge, CC BY 4.0, some of them shortened "
                   "or corrected",
        "license": "Creative Commons: BY 4.0",
        "source": STEPBIBLE_URL,
        "version": "1.2",
        "history": "History_1.2=Short glosses from STEPBible\nHistory_1.1=Added glosses",
    },
    "es": {
        "description": f"Description={TITLE}, with Spanish glosses\n"
                       "Description_es=Textus Receptus (Scrivener 1894), con acentos y "
                       "glosas en español",
        "glosses": "a short Spanish gloss for each word. The glosses are chosen from the UBS "
                   "Dictionary of the Greek New Testament, © United Bible Societies, or worded "
                   "for Verdad, all under CC BY-SA 4.0",
        "license": "Creative Commons: BY-SA 4.0",
        "source": UBS_URL,
        "version": "1.0",
        "history": "History_1.0=First version",
    },
}


def module_configuration(language: str, install_size: int, source_commit: str,
                         today: str) -> str:
    name = module_name(language)
    details = MODULE_DETAILS[language]
    revision = f" (revision {source_commit[:12]})" if source_commit else ""
    return f"""[{name}]
DataPath=./modules/texts/ztext/{name.lower()}/
ModDrv=zText
SourceType=OSIS
Encoding=UTF-8
CompressType=ZIP
BlockType=BOOK
Versification=KJV
Lang=grc
GlobalOptionFilter=UTF8GreekAccents
GlobalOptionFilter=OSISStrongs
GlobalOptionFilter=OSISMorph
GlobalOptionFilter=OSISGlosses
Feature=StrongsNumbers
Feature=NoParagraphs
Abbreviation={name}
{details["description"]}
About=F. H. A. Scrivener's 1894 edition of the Textus Receptus with accents, \
Strong's numbers, Robinson's parsing codes and {details["glosses"]} ({details["source"]}). \
The text is free to use; it was supplied by the textus-receptus project of Honza \
Pokorny{revision}. Generated by Verdad from its Greek source database; change the database \
and rebuild rather than editing this module.
LCSH=Bible. N.T. Greek.
DistributionLicense={details["license"]}
TextSource={SOURCE_URL}
Version={details["version"]}
{details["history"]}
SwordVersionDate={today}
MinimumVersion=1.5.9
InstallSize={install_size}
"""


def require_program(name: str) -> str:
    program = shutil.which(name)
    if not program:
        raise RuntimeError(f"{name} was not found; install the SWORD utilities")
    return program


def export_module(module: str, sword_path: Optional[Path] = None) -> List[Tuple[str, str]]:
    """Every (reference, markup) entry of an installed module, in order."""
    environment = dict(os.environ)
    if sword_path:
        environment["SWORD_PATH"] = str(sword_path)
        # SWORD also looks in ~/.sword and would prefer a module installed there.
        environment["HOME"] = str(sword_path)
    completed = subprocess.run(
        [require_program("mod2imp"), module], env=environment,
        stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, check=False,
    )
    entries = []
    for block in completed.stdout.decode("utf-8", "replace").split("$$$")[1:]:
        reference, _, markup = block.partition("\n")
        entries.append((reference.strip(), markup.strip()))
    if not entries:
        raise RuntimeError(f"SWORD module {module} could not be read")
    return entries


def build_modules(library: Path, text: SourceText, glosses: Glosses,
                  source_commit: str) -> None:
    """Write a complete SWORD library folder and read it back to verify it."""
    importer = require_program("imp2vs")
    with tempfile.TemporaryDirectory(dir=library.parent) as folder:
        staging = Path(folder) / "sword"
        (staging / "mods.d").mkdir(parents=True)
        for language, entries in glosses.items():
            name = module_name(language)
            data = staging / "modules" / "texts" / "ztext" / name.lower()
            data.mkdir(parents=True)
            verses = [verse_osis(verse, entries) for verse in text.verses]

            source = Path(folder) / f"{name}.imp"
            with source.open("w", encoding="utf-8") as output:
                for verse, markup in zip(text.verses, verses):
                    output.write(f"$$${text.book_names[verse.book][0]} "
                                 f"{verse.chapter}:{verse.verse}\n{markup}\n")
            subprocess.run(
                [importer, str(source), "-z", "z", "-b", "4", "-o", str(data), "-v", "KJV"],
                check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
            )
            size = sum(f.stat().st_size for f in data.iterdir())
            configuration = module_configuration(
                language, size, source_commit, dt.date.today().isoformat())
            (staging / "mods.d" / f"{name.lower()}.conf").write_text(
                configuration, encoding="utf-8")

            if [markup for _, markup in export_module(name, staging) if markup] != verses:
                raise RuntimeError(f"The SWORD module {name} does not match the source text")

        if library.exists():
            shutil.rmtree(library)
        staging.rename(library)


# --- Comparison with installed modules ------------------------------------


Chapters = Dict[Tuple[str, int], List[ComparedWord]]


def source_chapters(text: SourceText) -> Chapters:
    chapters: Chapters = collections.OrderedDict()
    for verse in text.verses:
        chapters.setdefault((verse.book, verse.chapter), []).extend(
            ComparedWord(w.surface, w.strong, w.morph,
                         f"{verse.book} {verse.chapter}:{verse.verse}")
            for w in verse.words
        )
    return chapters


def markup_words(markup: str, reference: str) -> List[ComparedWord]:
    # Where a module prints two editions, x-1 is Stephanus and x-2 Scrivener.
    markup = re.sub(r'<seg\b[^>]*subType="x-1"[^>]*>.*?</seg>', " ", markup, flags=re.S)
    markup = re.sub(r"<(note|title)\b.*?</\1>", " ", markup, flags=re.S)
    markup = re.sub(r"\{[^}]*\}", " ", markup)  # stray parsing codes in CrossWire's TR

    words = []
    # Tagged words first; whatever lies between them is plain text.
    for part in re.split(r"(<w\b[^>]*>.*?</w>)", markup, flags=re.S):
        strong, morph = 0, ""
        if part.startswith("<w"):
            tag = part[:part.index(">")]
            # Numbers above 5624 describe tenses rather than words.
            numbers = [int(n) for n in re.findall(r"strong:G0*(\d+)", tag)]
            strong = next((n for n in numbers if n < 5625), 0)
            code = re.search(r"robinson:([A-Z0-9-]+)", tag)
            morph = code.group(1) if code else ""
        for token in re.split(r"[\s—–-]+", re.sub(r"<[^>]*>", " ", part)):
            if letters_only(token):
                words.append(ComparedWord(token, strong, morph, reference))
    return words


def module_chapters(entries: Iterable[Tuple[str, str]]) -> Chapters:
    chapters: Chapters = collections.OrderedDict()
    names: List[str] = []
    for reference, markup in entries:
        match = re.fullmatch(r"(.+) (\d+):(\d+)", reference)
        if not match or match[2] == "0" or match[3] == "0":
            continue
        if match[1] not in names:
            names.append(match[1])
        # The books from Matthew on follow the usual order.
        if "Matthew" not in names:
            continue
        index = names.index(match[1]) - names.index("Matthew")
        if index >= len(BOOKS):
            continue
        chapter = int(match[2])
        chapters.setdefault((BOOKS[index], chapter), []).extend(
            markup_words(markup, f"{BOOKS[index]} {chapter}:{match[3]}"))
    if not any(chapters.values()):
        raise RuntimeError("A module to compare with has no New Testament text")
    return chapters


def align(ours: Sequence[ComparedWord], theirs: Sequence[ComparedWord]):
    matcher = difflib.SequenceMatcher(
        None,
        [without_movable_ending(letters_only(w.surface)) for w in ours],
        [without_movable_ending(letters_only(w.surface)) for w in theirs],
        autojunk=False,
    )
    return matcher.get_opcodes()


def compare_wording(ours: Chapters, theirs: Chapters, module: str) -> List[Difference]:
    differences = []
    for chapter, words in ours.items():
        others = theirs.get(chapter, [])
        for operation, a1, a2, b1, b2 in align(words, others):
            if operation != "equal":
                left, right = words[a1:a2], others[b1:b2]
                joined = [
                    "".join(letters_only(w.surface) for w in side) for side in (left, right)
                ]
                nearest = (left or words[max(0, a1 - 1):a1] or words[:1])[0]
                differences.append(Difference(
                    "spacing" if joined[0] == joined[1] else "wording",
                    nearest.reference,
                    " ".join(w.surface for w in left),
                    " ".join(w.surface for w in right), module))
                continue
            pairs = list(zip(words[a1:a2], others[b1:b2]))
            for (reference, other), run in itertools.groupby(
                    pairs, key=lambda pair: (pair[0].reference, pair[1].reference)):
                if reference != other:
                    differences.append(Difference(
                        "verse division", reference,
                        " ".join(our.surface for our, _ in run), other, module))
            for our, their in pairs:
                def add(kind: str, left: str, right: str) -> None:
                    differences.append(Difference(kind, our.reference, left, right, module))
                if letters_only(our.surface) != letters_only(their.surface):
                    add("movable ending", our.surface, their.surface)
                if their.strong and our.strong != their.strong:
                    add("strongs", f"{our.surface} G{our.strong}", f"G{their.strong}")
                if their.morph and our.morph != their.morph:
                    add("parsing", f"{our.surface} {our.morph}", their.morph)
    return differences


def compare_accents(ours: Chapters, witnesses: Dict[str, Chapters]):
    """Words accented differently from every witness that has the same word.

    Only words found in at least two witnesses are judged. Returns the number
    judged and the differences.
    """
    judged = 0
    differences = []
    for chapter, words in ours.items():
        forms: List[Dict[str, str]] = [{} for _ in words]
        for module, chapters in witnesses.items():
            others = chapters.get(chapter, [])
            for operation, a1, a2, b1, _ in align(words, others):
                if operation != "equal":
                    continue
                for offset in range(a2 - a1):
                    their = others[b1 + offset].surface
                    if letters_only(their) == letters_only(words[a1 + offset].surface):
                        forms[a1 + offset][module] = accent_form(their)
        for word, found in zip(words, forms):
            if len(found) < 2:
                continue
            judged += 1
            if accent_form(word.surface) not in found.values():
                counts = collections.Counter(found.values())
                differences.append(Difference(
                    "accents", word.reference, word.surface,
                    " / ".join(form for form, _ in counts.most_common()),
                    " ".join(found)))
    return judged, differences


def markdown_table(rows: Iterable[Sequence[str]], headings: Sequence[str]) -> List[str]:
    lines = ["| " + " | ".join(headings) + " |", "|" + " --- |" * len(headings)]
    lines += ["| " + " | ".join(cell or "(none)" for cell in row) + " |" for row in rows]
    return lines


def frequency_table(differences: Sequence[Difference], other: str, limit: int) -> List[str]:
    counts = collections.Counter((d.ours, d.theirs) for d in differences)
    first: Dict[Tuple[str, str], str] = {}
    for d in differences:
        first.setdefault((d.ours, d.theirs), d.reference)
    return markdown_table(
        [(*pair, f"{count:,}", first[pair]) for pair, count in counts.most_common(limit)],
        ("This text", other, "Places", "First at"))


def write_report(
    output_dir: Path, text: SourceText, metadata: Dict[str, str],
    compared: Dict[str, List[Difference]], witnesses: Sequence[str],
    judged: int, accents: List[Difference],
) -> None:
    everything = [d for found in compared.values() for d in found] + accents
    with (output_dir / "differences.csv").open("w", encoding="utf-8-sig", newline="") as out:
        writer = csv.writer(out)
        writer.writerow(["kind", "reference", "this text", "other text", "compared with"])
        writer.writerows(everything)

    words = sum(len(v.words) for v in text.verses)
    lines = [
        f"# {TITLE}", "",
        f"{len(text.verses):,} verses, {words:,} words, {len(text.lexemes):,} "
        "dictionary words.", "",
        f"Source: {metadata['source_url']}, revision "
        f"{metadata.get('source_commit') or 'not recorded'}.", "",
        "Every difference is listed in differences.csv. Accents, capitals and "
        "punctuation are ignored except where stated. A movable ending is an "
        "optional final letter that does not change the meaning, as in "
        "λέγουσι/λέγουσιν.", "",
    ]
    for module, found in compared.items():
        counts = collections.Counter(d.kind for d in found)
        lines += [f"## Compared with {module}", ""]
        lines += markdown_table(
            [(kind, f"{counts[kind]:,}") for kind in
             ("wording", "verse division", "spacing", "movable ending", "strongs", "parsing")],
            ("Kind", "Places"))
        lines.append("")
        moved = [d for d in found if d.kind == "verse division"]
        if moved:
            lines += [f"### Same words in a different verse ({len(moved)})", ""]
            lines += markdown_table([(d.ours, d.reference, d.theirs) for d in moved],
                                    ("Words", "This text", module))
            lines.append("")
        wording = [d for d in found if d.kind == "wording"]
        if wording:
            lines += [f"### Wording ({len(wording)})", ""]
            lines += markdown_table([(d.reference, d.ours, d.theirs) for d in wording],
                                    ("Reference", "This text", module))
            lines.append("")
        for kind, title in (("strongs", "Strong's numbers"), ("parsing", "Parsing")):
            tags = [d._replace(ours=d.ours.split()[-1]) for d in found if d.kind == kind]
            if tags:
                lines += [f"### {title}: most frequent differences", ""]
                lines += frequency_table(tags, module, 25)
                lines.append("")
    if witnesses:
        lines += [
            "## Accents", "",
            f"Checked against {', '.join(witnesses)}. Of {judged:,} words found in at "
            f"least two of them, {len(accents):,} are accented differently from all of "
            "them. These need a person to look at them; some are only editorial habits.", "",
        ]
        lines += frequency_table(accents, "Others", 60)
        lines.append("")
    (output_dir / "report.md").write_text("\n".join(lines), encoding="utf-8")


def write_notice(output_dir: Path, metadata: Dict[str, str]) -> None:
    lines = [f"{TITLE}, prepared for Verdad.", ""]
    lines += [f"{key.replace('_', ' ')}: {value}" for key, value in sorted(metadata.items())]
    lines += ["", "Please credit the textus-receptus project when redistributing.", "",
              "The short glosses have terms of their own, given above as gloss terms. Whoever "
              "passes them on, in the database or in a module, must give those credits.", "",
              "CC BY 4.0: https://creativecommons.org/licenses/by/4.0/",
              "CC BY-SA 4.0: https://creativecommons.org/licenses/by-sa/4.0/", ""]
    (output_dir / "NOTICE").write_text("\n".join(lines), encoding="utf-8")


PACKAGE_README = f"""{TITLE}

There are two Bible modules, the same but for the gloss under each word:
{MODULE_NAME} has English glosses and {module_name("es")} has Spanish ones.

To install them in Verdad:
1. Unzip this file.
2. Open Tools > Module Manager. If Verdad offers to load the standard sources,
   "Use Local Only" is enough for this.
3. Click the sources button near the top left ("All Sources", or "No Sources"
   on a new installation), then Add Local.
4. Choose the "sword" folder that came out of this zip, then Close.
5. Tick {MODULE_NAME}, {module_name("es")} or both in the list, click
   Install/Update, then Continue.
They are then in the Bible list. They have the New Testament only.

{DATABASE_NAME} is the word-by-word database for translation work, with the
glosses in both languages. Choose it in Verdad with Project > Greek Text....
NOTICE says where the text and the glosses come from and on what terms.
"""


def build_package(output_dir: Path) -> Path:
    """One zip holding the modules and database, for use on another computer."""
    files = [output_dir / DATABASE_NAME, output_dir / "NOTICE"]
    files += sorted(f for f in (output_dir / "sword").rglob("*") if f.is_file())
    package = output_dir / PACKAGE_NAME
    temporary = package.with_suffix(".zip.tmp")
    folder = Path(PACKAGE_NAME).stem
    with zipfile.ZipFile(temporary, "w", zipfile.ZIP_DEFLATED) as archive:
        archive.writestr(f"{folder}/README.txt", PACKAGE_README.replace("\n", "\r\n"))
        for file in files:
            archive.write(file, f"{folder}/{file.relative_to(output_dir).as_posix()}")
    os.replace(temporary, package)
    return package


# --- Command line ---------------------------------------------------------


def parse_arguments(arguments: Optional[Sequence[str]] = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("input", type=Path, help="gnt.flat.json from the source project")
    parser.add_argument("--output-dir", type=Path, default=DEFAULT_OUTPUT)
    parser.add_argument("--glosses", type=Path, default=GLOSS_FILE,
                        help="table of short glosses (default: greek_glosses.tsv)")
    parser.add_argument("--source-commit", default="", help="revision the input came from")
    parser.add_argument("--compare", nargs="*", default=[], metavar="MODULE",
                        help="installed SWORD modules to compare the wording with")
    parser.add_argument("--check-accents", nargs="*", default=[], metavar="MODULE",
                        help="two or more accented SWORD modules to check accents with")
    parser.add_argument("--no-module", action="store_true",
                        help="do not build the SWORD modules")
    options = parser.parse_args(arguments)
    if len(options.check_accents) == 1:
        parser.error("--check-accents needs at least two modules")
    return options


def main(arguments: Optional[Sequence[str]] = None) -> int:
    options = parse_arguments(arguments)
    text = read_source(options.input)
    glosses = read_glosses(options.glosses, text.lexemes)
    metadata = {
        "text_id": MODULE_NAME,
        "title": TITLE,
        "language": "grc",
        "versification": "KJV",
        "source_url": SOURCE_URL,
        "source_terms": SOURCE_TERMS,
        "source_commit": options.source_commit,
        "source_sha256": sha256_file(options.input),
        "generator": GENERATOR,
        "generator_version": GENERATOR_VERSION,
        "glosses_sha256": sha256_file(options.glosses),
    }
    metadata.update({f"gloss_terms_{language}": terms
                     for language, terms in GLOSS_TERMS.items()})
    output_dir = options.output_dir.resolve()
    create_database(output_dir / DATABASE_NAME, text, glosses, metadata)
    write_notice(output_dir, metadata)
    words = sum(len(v.words) for v in text.verses)
    print(f"Wrote {len(text.verses):,} verses and {words:,} words to "
          f"{output_dir / DATABASE_NAME}")

    if not options.no_module:
        build_modules(output_dir / "sword", text, glosses, options.source_commit)
        names = " and ".join(module_name(language) for language in glosses)
        print(f"Built and verified the SWORD modules {names} in {output_dir / 'sword'}")
        print(f"Packed everything for other computers in {build_package(output_dir)}")

    if options.compare or options.check_accents:
        ours = source_chapters(text)
        compared = {
            module: compare_wording(ours, module_chapters(export_module(module)), module)
            for module in options.compare
        }
        witnesses = {module: module_chapters(export_module(module))
                     for module in options.check_accents}
        judged, accents = compare_accents(ours, witnesses)
        write_report(output_dir, text, metadata, compared, list(witnesses), judged, accents)
        print(f"Wrote the comparison to {output_dir / 'report.md'}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        print(f"error: {error}", file=sys.stderr)
        raise SystemExit(1)
