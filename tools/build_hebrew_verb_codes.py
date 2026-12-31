#!/usr/bin/env python3
"""Build StrongsMorph, a SWORD module that explains the Hebrew verb codes of the KJV.

    tools/build_hebrew_verb_codes.py

The King James Version from CrossWire marks the verbs of the Old Testament with numbers above
those of Strong's dictionary, such as TH8799. The Bible Foundation made them, and no English
module explains them. The stem and mood of each code are in hebrew_verb_codes.tsv; what they
mean is said here. The result is a SWORD folder that publish_modules.py can publish.
"""

import argparse
import csv
import datetime as dt
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Dict, List, Optional, Sequence, Tuple
from xml.sax.saxutils import escape

ROOT = Path(__file__).resolve().parent.parent
CODE_FILE = ROOT / "tools" / "hebrew_verb_codes.tsv"
DEFAULT_OUTPUT = ROOT / "tools" / "data" / "hebrew-verb-codes" / "sword"
MODULE = "StrongsMorph"
VERSION = "1.0"
HISTORY = f"History_1.0=({dt.date(2026, 12, 31).isoformat()}) First version"

ARAMAIC_PASSIVE = "Aramaic; passive or reflexive"
STEMS = {
    "Qal": "simple, active",
    "Niphal": "simple, passive or reflexive",
    "Piel": "intensive, active",
    "Pual": "intensive, passive",
    "Hiphil": "causing, active",
    "Hophal": "causing, passive",
    "Hithpael": "intensive, reflexive",
    # Rare forms, for roots with a weak or a doubled letter.
    "Hithpalel": "like Hithpael: intensive, reflexive",
    "Hithpalpel": "like Hithpael: intensive, reflexive",
    "Hithpoel": "like Hithpael: intensive, reflexive",
    "Hithpolel": "like Hithpael: intensive, reflexive",
    "Hothpael": "like Hithpael, but passive",
    "Nithpael": "like Hithpael: reflexive or passive",
    "Pilel": "like Piel: intensive, active",
    "Pilpel": "like Piel: intensive, active",
    "Poel": "like Piel: intensive, active",
    "Polel": "like Piel: intensive, active",
    "Poal": "like Pual: intensive, passive",
    "Poalal": "like Pual: intensive, passive",
    "Polal": "like Pual: intensive, passive",
    "Polpal": "like Pual: intensive, passive",
    "Pulal": "like Pual: intensive, passive",
    "Palpal": "a rare form",
    "Tiphel": "like Hiphil: causing, active",
    # Used only in the Aramaic parts, nearly all of them in Daniel and Ezra.
    "Peal": "Aramaic; simple, active",
    "Peil": "Aramaic; simple, passive",
    "Peel or Peil": "Aramaic; passive",
    "Pael": "Aramaic; intensive, active",
    "Aphel": "Aramaic; causing, active",
    "Shaphel": "Aramaic; causing, active",
    "Hithpeil": ARAMAIC_PASSIVE,
    "Ishtaphel": ARAMAIC_PASSIVE,
    "Ithpael": ARAMAIC_PASSIVE,
    "Ithpeal": ARAMAIC_PASSIVE,
    "Ithpeel": ARAMAIC_PASSIVE,
    "Ithpeil": ARAMAIC_PASSIVE,
    "Ithpolel": ARAMAIC_PASSIVE,
}
MOODS = {
    "Imperative": "a command",
    "Imperfect": "unfinished or future action; in a story, also what happened next",
    "Infinitive": "the action itself, as in “to go”",
    "Participle": "ongoing action, or the one who does it",
    "Active participle": "ongoing action, or the one who does it",
    "Passive participle": "the state after an action, or the one it was done to",
    "Perfect": "completed action",
}
# The numbers before the verb codes tell which reading of the Hebrew text is meant.
NOTES = {
    "TH8675": ("Kethiv", "the KJV follows the Qere, the reading in the margin of the Hebrew "
                         "text; the text itself has another word, the Kethiv"),
    "TH8676": ("Qere", "the KJV follows the Kethiv, the reading in the Hebrew text itself; "
                       "the margin has another word, the Qere"),
    "TH8677": ("Synonym", "the phrase has a Strong's number of its own besides those of "
                          "its words"),
    "TH8678": ("Several Qere", "the margin of the Hebrew text has more than one other reading"),
}

Entries = Dict[str, str]


def read_codes(path: Path) -> List[Tuple[str, str, str]]:
    with path.open(encoding="utf-8", newline="") as source:
        rows = [(row["code"], row["stem"], row["mood"])
                for row in csv.DictReader(source, delimiter="\t")]
    codes = [code for code, _, _ in rows]
    if len(set(codes)) != len(codes):
        raise ValueError(f"{path.name} has a code twice")
    return rows


def entry(code: str, fields: Sequence[Tuple[str, str]]) -> str:
    """An entry with the same markup as Robinson's codes for Greek."""
    lines = "<lb/>".join(f'<hi rend="italic">{escape(name)}</hi>: {escape(value)}'
                         for name, value in fields)
    return (f'<entryFree sortKey="{code}"> <title><hi rend="bold">{code}</hi></title> '
            f"<def> {lines} </def> </entryFree>")


def make_entries(codes: Sequence[Tuple[str, str, str]]) -> Entries:
    entries = {code: entry(code, [note]) for code, note in NOTES.items()}
    for code, stem, mood in codes:
        entries[code] = entry(code, [
            ("Part of Speech", "Verb"),
            ("Stem", f"{stem} ({STEMS[stem]})"),
            ("Mood", f"{mood} ({MOODS[mood]})"),
        ])
    return dict(sorted(entries.items()))


def configuration(install_size: int) -> str:
    return f"""[{MODULE}]
DataPath=./modules/lexdict/zld/{MODULE.lower()}/{MODULE.lower()}
ModDrv=zLD
SourceType=TEI
Encoding=UTF-8
CompressType=ZIP
BlockCount=30
Lang=en
Feature=HebrewParse
Abbreviation={MODULE}
Description=Hebrew and Aramaic Verb Codes of the King James Version
About=Explains the codes for the verbs in the Old Testament of the King James Version from \
CrossWire, such as TH8799: the stem and the mood of the verb. The codes were made by the \
Bible Foundation, with numbers above those of Strong's dictionary. The explanations were \
written for Verdad and are in the public domain.
LCSH=Hebrew language--Verb.
DistributionLicense=Public Domain
Version={VERSION}
{HISTORY}
SwordVersionDate={dt.date.today().isoformat()}
MinimumVersion=1.5.9
InstallSize={install_size}
"""


def require_program(name: str) -> str:
    program = shutil.which(name)
    if not program:
        raise RuntimeError(f"{name} was not found; install the SWORD utilities")
    return program


def read_module(library: Path) -> Entries:
    """The entries of the finished module, as SWORD reads them."""
    # SWORD also looks in ~/.sword and would prefer a module installed there.
    environment = dict(os.environ, SWORD_PATH=str(library), HOME=str(library))
    completed = subprocess.run([require_program("mod2imp"), MODULE], env=environment,
                               stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, check=False)
    entries = {}
    for block in completed.stdout.decode("utf-8", "replace").split("$$$")[1:]:
        key, _, markup = block.partition("\n")
        entries[key.strip()] = markup.strip()
    return entries


def build_module(library: Path, entries: Entries) -> None:
    """Write a complete SWORD folder and read it back to verify it."""
    importer = require_program("imp2ld")
    library.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=library.parent) as folder:
        staging = Path(folder) / "sword"
        data = staging / "modules" / "lexdict" / "zld" / MODULE.lower()
        data.mkdir(parents=True)
        (staging / "mods.d").mkdir()
        source = Path(folder) / f"{MODULE}.imp"
        source.write_text("".join(f"$$${code}\n{markup}\n" for code, markup in entries.items()),
                          encoding="utf-8")
        subprocess.run([importer, str(source), "-z", "z", "-o", str(data / MODULE.lower())],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        size = sum(f.stat().st_size for f in data.iterdir())
        (staging / "mods.d" / f"{MODULE.lower()}.conf").write_text(
            configuration(size), encoding="utf-8")
        if read_module(staging) != entries:
            raise RuntimeError(f"The SWORD module {MODULE} does not match the codes")
        if library.exists():
            shutil.rmtree(library)
        staging.rename(library)


def main(arguments: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--output", type=Path, default=DEFAULT_OUTPUT,
                        help="SWORD folder to write (default: %(default)s)")
    options = parser.parse_args(arguments)
    entries = make_entries(read_codes(CODE_FILE))
    build_module(options.output.resolve(), entries)
    print(f"Built and verified {MODULE} with {len(entries)} codes in {options.output}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError, ValueError, KeyError, subprocess.CalledProcessError) as error:
        print(f"error: {error}", file=sys.stderr)
        raise SystemExit(1)
