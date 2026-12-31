# Verdad Bible Study

Verdad is a desktop Bible study application built around CrossWire SWORD
modules. It combines Bible reading, parallel and interlinear texts, search,
commentary, dictionaries, daily readings, reading plans, imported documents,
tags, and study notes in one workspace. It also has tools for translating the New
Testament from Greek with AI drafts and human review.

Verdad is in active development. The project has been developed with extensive
AI assistance.

## Current features

### Study workspace

- Multiple study tabs with independent Bible module, reference, paragraph,
  parallel, or interlinear mode, parallel companions, commentary and dictionary
  selections, per-tab navigation history, scroll positions, and splitter
  widths. The Studypad is shared across study tabs.
- A three-pane layout: the left pane has the always-visible search box,
  Modules/Search/Tags tabs, and a shared preview pane; the center has the study
  tabs, Bible text, and the daily reading-plan bar; the right pane has
  Commentary, General Books, Daily, and Studypad tabs above a persistent
  dictionary pane, and a Review tab when the translation tools are shown.
- Chapter, book, and typed reference navigation, per-tab back/forward history,
  paragraph mode, words of Jesus in red, up to seven parallel Bible columns,
  and verse-aligned interlinear display of the main Bible plus up to three
  companion Bibles, with clickable module names for swapping lines.
- Persistent, ordered default companion modules shared by parallel and
  interlinear views.
- Display controls for Strong's markers, morphology markers, footnotes, cross
  references, and highlighting tagged verses with their tag colors. Hiding
  markers does not disable hover lookups or context actions.
- Glosses, the short meanings some Bible modules give for each word, shown in
  small type below the words with the Gloss button.
- Transliterations, which some Bible modules have for Hebrew or Greek words,
  shown below the words with the Translit button.
- A daily reading-plan bar under the Bible text showing the selected day's
  readings, with clickable readings, a Completed checkbox, and a button to open
  the Daily workspace.
- Word-hover previews (Strong's and morphology definitions, dictionary entries,
  and optional offline English glosses) and context actions for search, Strong's
  lookup, dictionary lookup, copying verses or selections, and tagging.
  Selected text offers copy actions with the reference first or last.
- Light and dark themes, configurable application and text fonts, text size,
  pane and Studypad line heights, browser line spacing, hover delay, and editor
  tab width. Non-Latin scripts render in UI widgets such as the Module Manager
  through Pango font fallback on Linux and the native Core Text (macOS) and GDI
  font-linking/fallback (Windows) backends.
- Hebrew and other right-to-left modules shown in reading order, with selection,
  highlighting, and word lookup that follow it.
- Keyboard navigation in the Bible pane: Up/Down move by verse, Left/Right by
  chapter, and Page Up/Page Down by book. Shortcuts include `Ctrl+T` (duplicate
  study tab), `Ctrl+P` (toggle parallel view), `Ctrl+N`/`Ctrl+S` (new/save
  Studypad), `Ctrl+Q` (quit), and `F1` (Help Topics). On macOS, use `Cmd`
  instead of `Ctrl`.
- Restored window geometry, study tabs, pane state, active Studypad, and scroll
  positions between sessions.

### Search and navigation

- Background SQLite FTS5 indexing of Bibles, commentaries, general books, and
  imported documents, plus a dictionary key index for the dictionary pane,
  with Bible-only, library-only, or combined search scopes, Bible scope (All,
  Old Testament, New Testament, Current Book), resource-type filters, and
  Relevance, Canonical, or By module result ordering. A direct scan is used as
  a fallback while a single module's index is still being built (and for
  Bible-only searches before the index is ready).
- Multi-word search (with optional trailing `*` prefixes), exact phrase search,
  ECMAScript regex search, and Strong's/lemma matching.
- Greek and Hebrew can be typed without accents, breathings, vowel points, or
  cantillation marks, and still find the text that has them.
- Exact, spelling-assisted, synonym-assisted, and Smart search levels, with
  language-aware synonym expansion for English, Spanish, Portuguese, German,
  and French.
- Smart search combines ranked lexical retrieval with Nave topic ranking and
  expansion and TSK corroboration when those modules are installed.
- Optional local semantic retrieval for Smart search. A verified model pack is
  installed from Settings > Search, and per-language reference Bible indexes are
  built in the background with checkpoint/resume and cancel support. Without a
  pack or index, Smart search continues with lexical and topical retrieval. See
  [`doc/semantic-search-pack.md`](doc/semantic-search-pack.md).
- Single-click result previews, double-click navigation in the current tab, and
  middle-click navigation in a new tab.
- Scripture links from commentary, general books, Studypad, Daily content, and
  imported files can open previews or populate the Search tab with linked
  verses.

### Study resources and personal data

- Commentary follows the current verse, including navigation from commentary
  verse numbers, and supports editing writable commentary modules.
- A persistent dictionary pane for Strong's lexicons and language-specific word
  dictionaries, with previous/next navigation and a filterable key chooser.
- Paged general-book navigation with previous/next buttons and a
  table-of-contents browser, including imported documents.
- A Daily workspace for SWORD devotionals and SWORD reading-plan modules, plus
  editable reading plans. Editable plans can be generated for the whole Bible,
  Old Testament, New Testament, or custom books (with repeat counts), over
  days, weeks, months, one year, or two years, split by chapter or verse. Daily
  views support calendar navigation, marking the selected day or all days
  through the current day complete, editing, rescheduling, and deletion.
- Hierarchical tags for verses, verse ranges, commentary entries, and general
  books, with per-tag marker/highlight colors, filtering by text/reference and
  resource type, an Include subtags option, rename/move/delete/remove actions,
  and previews. Tagged verses show one marker in the Bible pane; highlighting
  tagged verses with their tag colors is optional.
- Studypad HTML notes with bold, italic, centering, bulleted and numbered
  lists, text sizing, undo/redo, and horizontal rules; detected scripture
  links, insertion of linked verse text, Ctrl+click reference lookup, and
  optional ODT export through LibreOffice. Letters with combining accents and
  right-to-left text can be edited as well. Studypads are stored as `.studypad`
  files and restored between sessions.
- PDF, plain-text, and Markdown (`.txt`, `.md`, `.markdown`) import. Individual
  files or whole folders can be added to the library, optionally copied into
  Verdad's storage, given tags and notes, indexed for search, and browsed like
  general-book modules. Imported files can be removed from the import dialog.
  PDF import requires `pdftotext`.
- Settings export and import for preferences, tags, reading plans, and
  Studypads through `verdad_settings.zip`. Dictionaries, imported documents,
  search indexes, semantic packs, translation projects, and API keys are not
  included.
- A configurable user-data directory suitable for Syncthing or another file
  synchronization tool. Verdad monitors it and reloads tags, reading plans, and
  clean Studypad files after external changes settle; unsaved studypad edits are
  preserved in a local conflict copy.

### Bible translation

Tools for a team that translates the New Testament from the Greek Textus
Receptus. An AI model writes first drafts, and people who know the language
correct and approve every verse. **Tools > Show Translation Tools** shows or hides
them, and **Help > Translation Guide** goes through the whole work step by step.

- Drafts from an AI model at Gemini, OpenRouter, or another OpenAI-compatible
  service, or from Ollama on your own computer. Every request can be read before
  it is sent. The King James Version goes with the Greek; other Bibles that you
  compare with are never sent.
- Up to four models at the same time, each with its own progress and cost, and
  one spending limit for all of them.
- An estimate of the cost before drafting, a spending limit, and a log of every
  request with its time, tokens, cost, and result. If a model uses up its answers
  on thinking, Verdad tries once more with less thinking, and stops if that
  doesn't help.
- A Review tab for correcting and approving the drafts beside the Greek and your
  Bibles, with automatic checks, notes, second opinions, and a full history.
- Drafts of different models side by side, with the words that differ marked.
- A list of agreed words, which keeps the translation of important Greek words
  consistent. It is given to the AI and shown to the reviewers.
- Approved verses go into a Bible module, which can be read and searched like any
  other.
- A project is a folder that can be synced between computers, used on several at
  the same time, or sent as a zip file.
- A small review page for your own web server (`web/review`, PHP without any
  libraries), where people review in a browser with a name and a password. With
  the same name and password they can get the project in Verdad and exchange new
  work with one click. The page is in English and Spanish.

A project needs the Greek text as a file, `tr1894.sqlite3`, which isn't included.
[`doc/greek-source-text.md`](doc/greek-source-text.md) tells how to make it, and
[`doc/translation-project-design.md`](doc/translation-project-design.md) has the
technical design, and tells how to install the review page.

### Modules and offline language lookup

- The Modules tab groups resources into Biblical Texts, Commentaries, Daily
  Devotionals, Reading Plans, Dictionaries, and General Books, and previews
  module metadata before activation. A filter box finds modules by name or
  language.
- A built-in SWORD module manager for local and remote sources: search all
  sources at once by name, title, author, or subject; narrow by language, type,
  or status; sort by size; read about a module before installing it; and
  install, update, repair, or uninstall several at a time. Each module is listed once, with the
  newest version. Source lists are read and refreshed in the background, and
  sources can be added, edited, removed, and given a transfer timeout. Remote
  sources use HTTPS, HTTP, or FTP (HTTPS is preferred, and unencrypted HTTP/FTP
  sources show a warning); local sources work offline. Verdad ships its own master source list with
  HTTPS-first repositories and FTP fallbacks; CrossWire, Xiphos, and Verdad's own
  repository are enabled by default, and the others can be enabled in Sources.
  [doc/module-repository.md](doc/module-repository.md) tells how modules are published.
- Verdad's own windows in English or Spanish, in the language of the system or the
  one chosen in Settings. [doc/translating-verdad.md](doc/translating-verdad.md)
  tells how to add a language.
- Configurable Greek and Hebrew Strong's dictionaries and language-specific word
  dictionaries.
- Optional local-only English hover glosses from user-supplied WikDict SQLite
  databases. This is word lookup, not sentence translation.
- Optional Apertium-derived Spanish and German morphology resolves inflected
  forms to WikDict lemmas. Apertium is needed only to generate morphology
  databases, not while Verdad is running.

## SWORD modules

Verdad can start without SWORD modules, but Bible, commentary, dictionary,
general-book, devotional, and SWORD reading-plan content requires installed
modules. Use `Tools > Module Manager...` or normal SWORD tools to install them.
Remote module sources use the network; local sources remain available for
offline installations. Remote sources can reveal network activity, so use local
sources when that matters.

## Offline dictionaries and morphology

By default, Verdad scans a `dictionaries` directory inside its platform config
directory. The recommended layout is:

```text
dictionaries/
  wikdict/
    es-en.sqlite3
    de-en.sqlite3
  morphology/
    es-morph-apertium.sqlite3
    es-morph-apertium.NOTICE
    de-morph-apertium.sqlite3
    de-morph-apertium.NOTICE
```

You can change the dictionary folder, toggle offline English hover lookups, and
rescan from `Tools > Settings... > Dictionaries`.

Flat WikDict files directly under `dictionaries/` are also supported. Dictionary
and morphology packs are user-managed data. They are not included in the
repository, packaged Verdad releases, or settings exports. Direct WikDict
lookups take precedence; morphology is used only when the surface form has no
direct gloss, and a derived lemma is shown only when the matching `*-en.sqlite3`
database supplies an English gloss.

To generate the complete Spanish morphology database without maintaining a
wordlist, install your distribution's `apertium-spa` package and run:

```bash
python3 tools/import_apertium_spanish_morphology.py
```

The importer locates `apertium-spa.spa.dix`, expands all finite single-token
paradigms, and writes the SQLite database and license notice to Verdad's default
morphology directory. The current full source produces about 1.8 million
analyses in a database of roughly 55 MB. See
[`doc/offline-spanish-morphology.md`](doc/offline-spanish-morphology.md) for
custom source paths, output locations, metadata, and alternate import modes.

To generate German morphology from the ignored local source checkout:

```bash
git clone --depth 1 \
  https://github.com/apertium/apertium-deu.git \
  tools/data/apertium-deu
python3 tools/import_apertium_german_morphology.py \
  --dictionary tools/data/apertium-deu/apertium-deu.deu.dix
```

The inspected German source produces about 338,000 normalized forms in a 15 MB
database. The generator records the upstream commit, source URL, dictionary
SHA-256, GPL-3.0 license, generator version, and generation time, and writes an
adjacent notice. See
[`doc/offline-german-morphology.md`](doc/offline-german-morphology.md).

## Local data

The default config directory is:

- Linux: `~/.config/verdad/`
- macOS: `~/Library/Application Support/Verdad/`
- Windows: `%APPDATA%\Verdad\`

Important files and directories include:

- `preferences.conf`: preferences, window layout, and restored session state
- `module_index.db`: generated FTS5 search index and dictionary key index
- `topic_index.db`: generated Nave topic index
- `semantic_search/`: installed semantic model pack and generated semantic indexes
- `imports.db` and `imports/`: imported-document catalog and copied source files
- `dictionaries/`: user-managed WikDict and morphology databases
- `ai-services.conf`: AI services, models, and API keys. Keep this file private
- `review-server.conf`: address of the review page, and its key or who is signed
  in. Keep this file private
- `drafting-log.jsonl`: every request that was made to an AI model for drafting
- `translation-index/`: generated index of the translation projects
- `tags.db`: tags for verses and resource entries, stored in the selected
  user-data directory
- `reading_plans.db`: editable plans, completion state, and SWORD reading-plan
  progress, stored in the selected user-data directory
- `studypad/`: `.studypad` HTML notes, stored in the selected user-data directory
- `translations/`: translation projects, one folder for each, stored in the
  selected user-data directory

By default the selected user-data directory is the config directory. It can be
changed in `Tools > Settings... > Data`; `tags.db`, `reading_plans.db`,
`studypad/`, and the open translation project are monitored for external sync
changes.

SQLite databases can also create temporary `-wal`, `-shm`, or `-journal`
sidecar files while the application is running.

## Build, test, and run

Verdad is a C++17 CMake project. FLTK, litehtml, and SWORD are included as
submodules (`libs/fltk`, `libs/litehtml`, and `libs/sword`).

```bash
git submodule update --init --recursive
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release -j$(nproc)
ctest --test-dir build -C Release --output-on-failure
./build/verdad
```

When `BUILD_TESTING` is enabled (the default), `ctest` runs the C++ test
executables and, when Python3 is found, the Python test scripts. The C++ tests
cover SWORD text compatibility (`sword-text-compatibility`), glosses and
transliterations (`bible-glosses`), commentary and dictionary markup
(`entry-markup`), module source parsing and install-manager behavior
(`module-manager`), module lists, searching, and installing (`module-list`),
HTTP/HTTPS transport and transport integration (`http-transport`,
`transport-integration`, built on non-Windows when OpenSSL is found), litehtml
layout (`html-layout`),
search, Smart search, semantic search, and topic regressions
(`search-regressions`), scripture reference parsing (`scripture-references`),
morphology and WikDict fallback (`morphology-provider`), accents and
right-to-left text in the editor (`text-boundary`), tags (`tag-manager`), and
translation projects (`project-database`, `project-folder`,
`translation-review`, `approved-bible`, `ai-drafting`). The drafting tests use a
pretend service, so they need no key and cost nothing. The test of the review page
(`review-server`) is built when PHP 8.1 or newer is found. The Python tests cover
the Spanish and German Apertium morphology importers
(`spanish-morphology-importer`, `german-morphology-importer`), the Greek source
text importer (`greek-source-importer`), the Hebrew verb code module
(`hebrew-verb-codes`), the translations of the review page
(`review-page-texts`), of Verdad's own windows (`ui-translations`, with the C++
test `translations`), and of the help pages (`help-pages`), the semantic pack
builder (`semantic-pack-builder`), publishing modules (`publish-modules`), and the
semantic worker protocol
(`semantic-worker-protocol`). UI and SWORD integration changes still require a
manual application smoke test.

For a debug build:

```bash
cmake -S . -B build-debug -DCMAKE_BUILD_TYPE=Debug
cmake --build build-debug --config Debug -j$(nproc)
```

To build against a local SWORD checkout instead of the submodule, pass
`-DVERDAD_SWORD_SOURCE_DIR=/path/to/sword` when configuring.

### Debian and Ubuntu build dependencies

```bash
sudo apt install build-essential cmake pkg-config git python3 \
    libsqlite3-dev libicu-dev libcurl4-openssl-dev libssl-dev libbz2-dev zlib1g-dev \
    libpango1.0-dev \
    libx11-dev libxinerama-dev libxfixes-dev \
    libxcursor-dev libxrender-dev libxft-dev \
    libfontconfig-dev libfreetype-dev
```

`libpango1.0-dev` enables FLTK's Pango text backend on Linux, which provides font
fallback across scripts so non-Latin module names, languages, and descriptions
render in the Module Manager and other FLTK widgets. macOS uses FLTK's native
Core Text backend, and Windows uses its native GDI font-linking/fallback
support, so neither requires Pango packages.

`libssl-dev` is needed for the HTTPS test server; without it, the top-level
`find_package(OpenSSL)` reports `Could NOT find OpenSSL` and the HTTP transport
tests are skipped. With `-DBUILD_TESTING=OFF` it is not required.
`libcurl4-openssl-dev` matches the Linux CI build. `ccache` is optional and is
used automatically when installed.

FLTK 1.4.4 is built statically from `libs/fltk` with its bundled PNG, JPEG, and
zlib support, litehtml is built from `libs/litehtml`, and SWORD is built
statically from `libs/sword`. `data/master.css`, the help pages (`data/help.html`,
`data/translation-guide.html`, and their translations), `data/masterRepoList.conf`,
and the icon files are copied into the build tree automatically.

Optional runtime tools:

- `pdftotext` (the `poppler-utils` package, or `poppler` in Homebrew) for PDF import
- `libreoffice` or `soffice` for Studypad ODT export
- `zip` and `unzip` for settings export/import and semantic-pack installation
  on Linux and macOS (Windows uses PowerShell)

Linux packages and prebuilt bundles include the ICU runtime in a private
`lib/verdad` directory and the SWORD common runtime data. They still use the
host system for Verdad's other runtime libraries. On Ubuntu 24.04 and Linux Mint
22, a typical runtime set is:

```bash
sudo apt install libsqlite3-0 libcurl4t64 libbz2-1.0 zlib1g \
    libpango-1.0-0 libpangocairo-1.0-0 libpangoxft-1.0-0 libcairo2 \
    libx11-6 libxext6 libxinerama1 libxfixes3 \
    libxcursor1 libxrender1 libxft2 libfontconfig1
```

On Ubuntu 22.04 and other releases predating the time_t transition, the curl
runtime package is named `libcurl4` instead of `libcurl4t64`. The generated
Debian package declares the exact additional dependencies needed by the build
host, except for ICU, which is bundled because distros ship mutually
incompatible ICU major versions.

## Packaging

Available CMake packaging targets depend on the host platform:

- Linux: `bundle`, `deb`, and `appimage`
- macOS: `app` and `dmg`
- Windows: `winzip` and `msi`

For example:

```bash
cmake --build build --config Release --target appimage
cmake --build build --config Release --target bundle
cmake --build build --config Release --target deb
```

The `deb` target requires `dpkg`, `dpkg-deb`, and `dpkg-shlibdeps`. The
`appimage` target uses the `tools/appimage-tools` downloads if they are not
already present.

The Linux AppImage, archive, and Debian package bundle the ICU runtime and
SWORD common data but not Bible or other SWORD modules. SWORD itself is linked
statically. Verdad still discovers modules in the standard system and user
SWORD locations. The private ICU libraries are installed under `lib/verdad`;
Debian SWORD data is kept under `share/verdad/sword` to avoid colliding with
`libsword-common`. Offline dictionaries and semantic model packs are not
bundled. GitHub Actions builds and packages Linux, macOS, and Windows artifacts.

## Install on Linux

To install directly from a source build:

```bash
cmake --install build --config Release --prefix "$HOME/.local"
```

Or use the repository installer after building:

```bash
./install.sh --user
```

To use the standalone installer, build and unpack the prebuilt bundle, then run
`install.sh` from inside the unpacked directory:

```bash
cmake --build build --config Release --target bundle
tar -xzf build/verdad-*.tar.gz -C /tmp
/tmp/verdad-*/install.sh
```

The standalone installer uses `~/.local` by default. Run it with `sudo` for a
system-wide installation under `/usr/local`. It skips bundled SWORD common data
when an existing SWORD data directory is found in `SWORD_PATH`, `~/.sword`,
`~/sword`, `/usr/local/share/sword`, `/usr/share/sword`, or
`/opt/homebrew/share/sword`. Useful options:

- `./install.sh --user`
- `./install.sh --system`
- `./install.sh --prefix /some/prefix`
- `./install.sh --yes`

## Technical overview

- UI: FLTK (vendored in `libs/fltk`)
- HTML rendering: litehtml (vendored in `libs/litehtml`)
- Module access and XHTML generation: CrossWire SWORD (vendored in
  `libs/sword`, linked statically)
- Search: SQLite FTS5, with optional local semantic retrieval through an ONNX
  Runtime worker
- Tags, reading plans, imports, morphology, and dictionaries: separate SQLite
  databases
- Translation projects: append-only JSON Lines records, one file per computer,
  with a generated SQLite index
- Runtime styling and help: [`data/master.css`](data/master.css),
  [`data/help.html`](data/help.html), and
  [`data/translation-guide.html`](data/translation-guide.html)
- Shipped SWORD module source list: [`data/masterRepoList.conf`](data/masterRepoList.conf)

Project layout:

- `src/app/`: startup, platform paths, preferences, and session restore
- `src/ui/`: FLTK panes, widgets, dialogs, editors, and daily workspace
- `src/sword/`: SWORD integration, markup normalization, HTTP transport, and
  HTML generation
- `src/search/`: indexing, snippets, lexical/smart/topic/semantic search
- `src/tags/`: tagging and persistence
- `src/reading/`: reading-plan generation, editing, and completion state
- `src/import/`: PDF, text, and Markdown library import
- `src/translation/`: WikDict lookup and optional morphology providers
- `src/project/`: translation projects: records, review rules, agreed words, AI
  drafting, and syncing with the review page
- `web/review/`: the review page for browsers, and its server
- `src/semantic_worker/`: Python semantic-search worker packaged into the model
  pack
- `tools/`: development, morphology and Greek text import, and semantic pack build
  utilities
- `tests/`: C++ and Python automated tests
- `doc/`: documentation on offline dictionaries and morphology, semantic search
  packs, the Greek source text, and the design of translation projects
- `cmake/`: build helpers, SWORD build wrapper, and packaging scripts
- `libs/fltk/`, `libs/litehtml/`, and `libs/sword/`: vendored dependencies

## License

Except where a file or directory says otherwise, Verdad-authored code in this
repository is dual-licensed under `GPL-2.0-only OR Unlicense`. See
[LICENSE](LICENSE), [LICENSES/GPL-2.0-only.txt](LICENSES/GPL-2.0-only.txt), and
[LICENSES/Unlicense.txt](LICENSES/Unlicense.txt).

Third-party license texts and notices are listed in
[LICENSES/README.md](LICENSES/README.md). Distributed builds linking CrossWire
SWORD must comply with its GPL-2.0 terms. WikDict and generated Apertium data
retain their own source licenses and notices.
