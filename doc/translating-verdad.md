# Verdad in other languages

Verdad's own texts are in English and Spanish. This is how to correct a translation
or add a language. The review page on the web has its own texts, in
`web/review/texts.js`.

## Which language is used

Verdad starts in the language of the system if it has it, or else in English.
**Tools > Settings > Appearance > Language** chooses another one, for the next start.
It is saved as `language=` in `preferences.conf`; empty means the language of the
system.

The glosses under the Greek in the Review tab, the meanings in the Agreed Words
window, and the names of the grammar in the tooltips follow this language. A gloss
that doesn't exist in it is shown in English.

## The files

There is one file for each language in `data/lang`, such as `es.po`. It has every
English text with its translation:

```
#: src/ui/TagPanel.cpp
msgid "Delete {name}?"
msgstr "¿Borrar {name}?"
```

These are ordinary gettext files. Edit them with a text editor or with a program such
as Poedit. Verdad reads them itself when it starts, so nothing has to be compiled:
build Verdad (which copies them to `build/data/lang`) and start it.

A text without a translation, or one marked `fuzzy`, is shown in English. So a file
that is only partly done is already useful.

## Correct a translation

Change the `msgstr` in `data/lang/es.po`, and run `ctest --test-dir build -R translations`.

## Add a language

1. Run `tools/update_translations.sh fr`, with the code of the language. It needs GNU
   gettext. It makes `data/lang/fr.po`.
2. Translate the texts, and with them the names of the books, as told below.
3. Build Verdad. The language is in the settings now. The name shown there is in
   `src/sword/LanguageNames.cpp`; add the name if only the code is shown.
4. When everything is translated, add the code to `COMPLETE` in
   `tests/test_ui_translations.py`. From then on the test fails if a new text has no
   translation.
5. Translate the help pages, as told below. Until then they are shown in English.

## The books of the Bible

The names of the books are in the `.po` file too. Verdad shows them everywhere, and
people can type them: in Spanish, *Mateo 5:3*, *mateo 5:3*, and *Mt 5:3* all open
Matthew 5:3. Each book has two entries:

```
msgctxt "a book"
msgid "Romans"
msgstr "Romanos"

msgctxt "short names of a book"
msgid "Rom"
msgstr "Ro, Rm"
```

- **The name** is the one that Bibles in that language have. If the review page on the web
  has the language, use the names of `BOOKS` in `web/review/texts.js`; a test compares
  them.
- **The short names** are a list with commas. Verdad shows the first one where there is
  little room, such as in the tabs. The others are only understood when they are typed, so
  add those that people are used to. Give the full name if there is no short one.
- Don't give two books the same name or short name. If a short name in the new language is
  the English one of another book, the new language decides.
- Leave out what is understood anyway: a name without its accents, and the beginning of a
  name if it fits only one book (*apoc 1*). Capitals don't matter in Latin and Greek
  letters. In others, such as Cyrillic, a name has to be typed with its capitals.
- The English names are always understood too. A book without a translation is shown in
  English.
- The books after Revelation in the file, such as *Tobit*, are only in some Bibles.

What is saved keeps the English names: tags, reading plans, the history, the search index,
and translation projects. So the language can be changed at any time, and people with
different languages can work on one project.

`ctest --test-dir build -R book-names` turns every book of every language into its own name
and back.

## The help pages

**Help > Help Topics** shows `data/help.html`, and **Help > Translation Guide** shows
`data/translation-guide.html`. The version for another language has the code of the
language before `.html`, such as `help.es.html`. Verdad opens the one in the language of
its windows, or the English one if there is none. So one page can be translated before
the other.

1. Copy the English page, for example `data/help.html` to `data/help.fr.html`, and
   translate the text. In the translation guide, change `lang="en"` at the top too.
2. Leave every `id="..."` and `href="..."` as it is. A link to the other page keeps its
   English name, such as `translation-guide.html#drafts`: Verdad opens the right language.
3. Use the names of menus, buttons, and tabs exactly as they are in the `.po` file. Those
   of the review page on the web are in `web/review/texts.js`.
4. Choose examples for the search that are right for a Bible in that language. In a regex,
   a letter with an accent counts as two characters or more, so it can't stand in
   `[...]`, and `\b` isn't reliable beside it.
5. Build Verdad. New pages are found and copied by themselves.
6. Run `ctest --test-dir build -R help-pages`. It compares the page with the English one:
   the ids and links, the order of headings, paragraphs, lists, and tables, and whether
   the names of buttons are those of the `.po` file.

After changing an English page, change the translations too. The test notices a paragraph,
row, or list entry that is only in one of them, but not a sentence that has changed.

## What to keep in a translation

- **Names in braces**, such as `{name}`. Verdad puts the values there. They can stand in
  any order. The test finds missing and misspelled ones.
- **`&` in menus.** It is before the letter that opens the entry with the keyboard. Use
  a different letter for each entry of a menu. `/` separates a menu from its entries.
- **`\n`**, which begins a new line.
- **The length, if it is a label or a button.** Buttons get wider for a longer text,
  but the labels beside the fields have a fixed room. A short word is better there.

To find texts that don't fit, start Verdad with `VERDAD_CHECK_LABELS=1` and open the
windows. It prints each one:

```bash
VERDAD_CHECK_LABELS=1 ./build/verdad
```

Texts with a number have two forms, for one and for more than one. That is enough for
English, Spanish, Portuguese, German, and Guaraní. A language with more forms, such as
Russian, needs a change in `trn()` first.

## Spanish words

The Spanish uses *usted* and words that are understood everywhere in Latin America.

| English | Spanish |
|---|---|
| studypad | cuaderno |
| tag | etiqueta |
| module source | fuente |
| font | letra, tipo de letra |
| Refresh / Update | Recargar / Actualizar |
| Settings | Configuración |
| Draft with AI | Borradores con IA |
| wording | redacción |
| Agreed Words | Palabras acordadas |
| Review / Review Page | Revisión / Página de revisión |
| final decision | decisión final |

## Texts in the source

`src/app/Translations.h` has the functions. The English text stays in the source:

```cpp
button->label(tr("Close"));
status = tr("Delete {name}?", {{"name", tag}});
status = trn("{n} verse", "{n} verses", count);
label = trc("color", "None");                    // the same word means different things
constexpr const char* kText = trLater("Style");  // a constant; shown with tr(kText)
constexpr const char* kBook = trcLater("a book", "Job");  // shown with trc("a book", kBook)
```

- Put a whole sentence in one text. Pieces that are put together can't be translated.
- **Don't translate** what is stored, compared, or sent: settings, project records, SQL,
  requests to an AI model or a server, the names of SWORD options, and logs. Translate it
  only where it is shown.
- **References** have the English names of SWORD everywhere in the program, such as
  `I John 2:3`. Use `src/app/BookNames.h` where one is shown or typed, and never change the
  locale of SWORD:

  ```cpp
  label = referenceText(reference);               // "1 Juan 2:3"
  tab = shortReferenceText(reference);            // "1 Jn 2:3"
  reference = englishReference(input->value());   // English again, before it is parsed
  ```
- `fl_alert()` and its kind take a format: `fl_alert("%s", tr("..."))`.
- Give a button the width that its text needs, with `fitButtons()` after a dialog is laid
  out, or with `fittingWidth()` in a layout (`src/ui/LabelFit.h`).
- Run `tools/update_translations.sh` after adding or changing texts, and translate the new
  ones in the languages that are complete.

## Still in English

- the longer definitions of the Greek words
- what modules, web servers, and AI services answer themselves
