# Greek Source Text

Translation work needs a Greek text in which every word can be referred to
individually. `tools/import_greek_source_text.py` builds one from the accented
Scrivener 1894 Textus Receptus published by the
[textus-receptus](https://github.com/honza/textus-receptus) project. Its data
files are free to use without limitation; the project asks for credit.

**Tools > Draft with AI...** uses the database. Choose `tr1894.sqlite3` there once;
Verdad keeps a copy in the `translations` folder of the user data folder.

## Build

Download `data/gnt.flat.json` (about 42 MB) from that project, then run:

```bash
python3 tools/import_greek_source_text.py gnt.flat.json \
  --source-commit REVISION \
  --compare TR \
  --check-accents SBLGNT Tisch TNT
```

Building the SWORD module and comparing texts use `imp2vs` and `mod2imp` from
the SWORD utilities. `--no-module` skips the module. The two comparison options
name SWORD modules that are already installed and can be left out.

The results go to `tools/data/greek-tr/`, which Git ignores:

| File | Contents |
| --- | --- |
| `tr1894.sqlite3` | The master copy, one row per word |
| `sword/` | SWORD module `TR1894`, generated from the same text |
| `tr1894.zip` | Database, module and instructions, for other computers |
| `report.md` | Summary of differences from the installed modules |
| `differences.csv` | Every difference |
| `NOTICE` | Source, revision and terms |

To install the module on any computer, unzip `tr1894.zip` and open `Tools >
Module Manager...`. Click the sources button near the top left (`All Sources`, or
`No Sources` on a new installation), choose `Add Local`, and select the unzipped
`sword` folder. Then tick `TR1894` in the module list and choose
`Install/Update`. Do not edit the module; change the source and build again.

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
- `lexemes`: dictionary form and short gloss for each Strong's number
- `morphology`: descriptions of the parsing codes, where the source has them
- `metadata`: source, revision, checksum and terms

Glosses belong to the dictionary word, not to its use in a particular verse.

The text is stored as published, after Unicode normalization (NFC). The only
correction is to the accent of Κατὰ in the Greek book names.
