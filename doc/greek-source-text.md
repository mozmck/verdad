# Greek Source Text

Translation work needs a Greek text in which every word can be referred to
individually. `tools/import_greek_source_text.py` builds one from the accented
Scrivener 1894 Textus Receptus published by the
[textus-receptus](https://github.com/honza/textus-receptus) project. Its data
files are free to use without limitation; the project asks for credit.

A translation project uses the database. Choose `tr1894.sqlite3` once with **Greek
Text...** in the Project menu; Verdad keeps a copy in the project's folder.

## Build

Download `data/gnt.flat.json` (about 42 MB) from that project, then run:

```bash
python3 tools/import_greek_source_text.py gnt.flat.json \
  --source-commit REVISION \
  --compare TR \
  --check-accents SBLGNT Tisch TNT
```

Building the SWORD modules and comparing texts use `imp2vs` and `mod2imp` from
the SWORD utilities. `--no-module` skips the modules. The two comparison options
name SWORD modules that are already installed and can be left out.

The results go to `tools/data/greek-tr/`, which Git ignores:

| File | Contents |
| --- | --- |
| `tr1894.sqlite3` | The master copy, one row per word |
| `sword/` | SWORD modules `TR1894` (English glosses) and `TR1894_es` (Spanish), generated from the same text |
| `tr1894.zip` | Database, modules and instructions, for other computers |
| `report.md` | Summary of differences from the installed modules |
| `differences.csv` | Every difference |
| `NOTICE` | Source, revision and terms |

The modules are also in Verdad's own module source, *Verdad*
([module-repository.md](module-repository.md)).

To install the modules on any computer without it, unzip `tr1894.zip` and open `Tools >
Module Manager...`. Click the sources button near the top left (`All Sources`, or
`No Sources` on a new installation), choose `Add Local`, and select the unzipped
`sword` folder. Then tick `TR1894`, `TR1894_es` or both in the module list and
choose `Install/Update`. Do not edit the modules; change the source and build again.

Raise `GENERATOR_VERSION` in the script whenever the output changes. Verdad compares
it to tell which of two copies of the database is newer: a sync with the review page
replaces an older copy and never puts an older one in place of a newer.

## Glosses

`tools/greek_glosses.tsv` has a short English and a short Spanish gloss for each of
the 5,405 dictionary words, with the source of each. Edit that file to change one.

- English: STEPBible's lexicon TBESG, by STEPBible.org / Tyndale House Cambridge,
  CC BY 4.0 (<https://STEPBible.github.io/STEPBible-Data>). Explanations after a
  colon are left out ("earth: planet"), and mistakes and glosses that fit another
  word are corrected. Those lines are marked `changed`.
- Spanish: chosen word by word from the UBS Dictionary of the Greek New Testament in
  Spanish 1.1, by the United Bible Societies, CC BY-SA 4.0
  (<https://github.com/ubsicap/ubs-open-license>). Where it has none that is short or
  fits, the gloss was worded for Verdad and marked `verdad`. All of the Spanish
  glosses are under CC BY-SA 4.0.

Whoever passes on the database or a module must give these credits; `NOTICE` and the
modules have them. The text itself stays free. AI prompts use only the longer English
definitions that came with the text, never these glosses, so a draft doesn't depend on
the language of the user interface or on the terms of the Spanish glosses.

## Check against byztxt

The text was compared letter by letter with Maurice Robinson's unaccented
Scrivener text (<https://github.com/byztxt/greektext-scrivener>, revision
`6049a43b`), which the source project names as its starting point. The words and
their order are the same in all 260 chapters. The differences are:

- 17 places where a phrase falls on the other side of a verse break
- 67 places where words are joined or divided differently (`Διατί`, `δια τι`)
- about 2,550 optional final letters: byztxt nearly always writes them, while
  this text leaves them off before a consonant (`ἐγέννησε τὸν`)

## Database

Verse ids are `BBCCCVVV` and word ids `BBCCCVVVWWW`, so John 3:16 is
`43003016` and its first word `43003016001`. Books are numbered 40-66, leaving
1-39 for a Hebrew text. Ids stay the same between builds unless the source adds
or removes a word in that verse, so work that refers to words should also store
the verse text it was based on.

- `words`: position, surrounding punctuation, accented form, plain letters for
  searching, Strong's number and parsing code
- `verses`, `books`: full verse text and book names
- `lexemes`: dictionary form and English definition for each Strong's number
- `glosses`: a short gloss for each Strong's number and language (`en`, `es`)
- `morphology`: descriptions of the parsing codes, where the source has them
- `metadata`: source, revision, checksum and terms

Glosses belong to the dictionary word, not to its use in a particular verse.

The text is stored as published, after Unicode normalization (NFC). The only
correction is to the accent of Κατὰ in the Greek book names.
