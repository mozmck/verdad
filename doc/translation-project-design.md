# Translation Project Design

**Status, 26 December 2026:** the project database, the approval rules, and the
import and export of records are built and tested (`src/project/`). Nothing in
Verdad's windows uses them yet. The rest is still a proposal.

This covers how Verdad would store a translation project in which AI writes the
drafts and people review, edit and approve every verse. It covers the project
database, the record format, how work is merged between computers, and the window
that produces the drafts. The project's aims, sources and open questions are in
`Guarani_translation_OVERVIEW.md`, outside this repository.

## The main ideas

1. **Work is stored as records that are only ever added.** A draft, an edit, an
   approval and a comment are each one record. Nothing is changed or deleted, so
   the full history is always there.
2. **The state of a verse is worked out from its records.** "Approved" is a
   result, not a box somebody ticks, so every copy that holds the same records
   shows the same state.
3. **Merging means adding the records you don't have.** It makes no difference in
   which order they arrive, or whether some arrive twice.
4. **An approval belongs to exact wording.** If the wording changes, the approval
   no longer counts.
5. **Verdad asks a model for drafts; it doesn't contain one.** The model runs at a
   hosted service such as Gemini, or on another computer. Drafting needs a
   connection to it. Reviewing works offline.
6. **The result has to be free to give away.** The goal is a public domain Bible,
   so each draft records which texts the model was given, and copyrighted texts
   aren't sent unless their owner has agreed.

## Files

| File | Contents | Who changes it |
| --- | --- | --- |
| `tr1894.sqlite3` | Greek text, one row per word ([details](greek-source-text.md)) | Nobody; it is rebuilt from its source |
| `<project>.vtp` | The project database described below (SQLite) | Verdad, or the review server |
| `*.jsonl` | Records to pass to another computer, or drafts made by another program | Written once, then only read |
| `ai-services.conf` | Addresses and keys of the AI services, on this computer only | The person who makes drafts |

The project database belongs in Verdad's user data folder, next to the tags and
study notes. Don't open one copy from several computers through a shared or
synchronized folder: SQLite files can be damaged that way. Copy records instead.

## Records

Every record has the same outer fields:

| Field | Meaning |
| --- | --- |
| `id` | Unique ID (UUID), chosen where the record is made |
| `kind` | What sort of record it is; see below |
| `verse` | `BBCCCVVV`, as in the Greek database (Mark 4:3 is `41004003`), or null if it isn't about one verse |
| `author` | A person, or `run:<id>` for machine output |
| `made_at` | Time in UTC, for display only; no rule depends on clocks |
| `replaces` | IDs of earlier records this one takes the place of |
| `body` | The contents, which depend on the kind |

| Kind | Purpose | Main contents |
| --- | --- | --- |
| `run` | One drafting run | `run` (its name), service, exact `model`, full instructions, settings, every source text sent, glossary and style versions, example verses used, tokens used |
| `draft` | Machine text for one verse | `text`, `run`, `source`, words the model marked as uncertain, `answers` if a rejection asked for it |
| `check` | Result of an automatic check | `about` (the text checked), `check`, `version`, `result` (`pass`, `warn` or `fail`), `important`, `message` |
| `review` | A reviewer's decision | `action`, `about`, `text` if edited, `source`, `reasons`, `comment` |
| `settle` | A final decision on a disagreement | `about` or `text`, `source`, `reason` |
| `comment` | A remark that changes nothing | `about`, `text` |
| `term` | A glossary entry | `strong`, `wording`, `status` (`proposed` or `approved`), `note` |
| `person` | Somebody who works on the text | `person` (as used in `author`), `name`, and `waiver_date`, when they signed the public domain statement |
| `assign` | Who should review what | `verses` (pairs of first and last), `person`, `turn` (1 or 2) |
| `policy` | Project settings | `reviewers`, `reviewers_flagged`, and `style`, the notes given to the model, such as "purer Guaraní" |

`source` is a fingerprint of the Greek verse the text was made from. If the Greek
is corrected later, the verses it affects can be found and checked again. A review
records the Greek its reviewer saw, so accepting the same wording again after a
correction settles the matter.

A draft needs its `run` record, so the origin of every text is known. The IDs of
drafts and runs are calculated from their names. A record may have extra contents
that Verdad doesn't know about, but a new outer field or kind is refused, with a
message that a newer version of Verdad may be needed.

### Examples

A draft:

```json
{"id": "2ced60a2-9d9e-594b-98c4-28baabd04e25", "kind": "draft", "verse": 41004003,
 "author": "run:mk04-gemini-01", "made_at": "2027-01-11T15:02:09Z", "replaces": [],
 "body": {"text": "(draft wording)", "run": "mk04-gemini-01",
          "source": "tr1894:1383f072", "uncertain": []}}
```

A reviewer corrects that draft:

```json
{"id": "0b7e6f0a-3a0c-4a53-8a0e-7f1f6f0d9c21", "kind": "review", "verse": 41004003,
 "author": "reviewer-a", "made_at": "2027-01-12T13:40:51Z", "replaces": [],
 "body": {"action": "edit", "about": "2ced60a2-9d9e-594b-98c4-28baabd04e25",
          "text": "(corrected wording)", "source": "tr1894:1383f072",
          "size": "minor", "reasons": ["grammar"], "comment": ""}}
```

### Changing the style or a term later

The project starts with a purer Guaraní and may adjust it. Because each run records
its style notes and glossary version, Verdad can list the verses made under the old
ones. When an approved term changes, it lists the approved verses whose Greek has
that word. Nothing is reopened automatically: a person flags the verses that need
another look, and the normal rules take over.

Glossary entries, settings and people can be replaced by the project lead, whoever
wrote them. If two copies were changed separately, both entries stay until the lead
chooses. Meanwhile, the stricter number of reviewers applies.

### Review actions

| Action | Meaning |
| --- | --- |
| `accept` | This exact wording is right |
| `edit` | This wording is right once changed as shown; `size` is `minor` or `meaning` |
| `flag` | Something is wrong or uncertain and somebody else should look |
| `reject` | None of the drafts is usable; ask for new ones |

Reasons come from a fixed list: meaning, grammar, term, TR reading, style.

## How the state of a verse is worked out

A record is **live** if no other record replaces it. A reviewer may replace only
their own earlier decisions. Only a `settle` record may replace other people's.
The database enforces this. Who may settle, or change the project's settings, is
checked where the record is made: in Verdad, or by the review server at sign-in.
If the database checked it as well, two copies could disagree about a record.

The first line that applies gives the state:

| State | When |
| --- | --- |
| No draft | There is no draft, and nobody has supplied wording |
| Recheck | The Greek verse has changed since the live wording was made |
| To review | Nobody has reviewed it yet |
| To settle | The live decisions disagree, or a flag is still open after a second person has reviewed it |
| Redraft | A reviewer rejected the drafts, and no newer draft answers that |
| Second review | It has fewer reviewers than it needs |
| Approved | Everyone who reviewed it chose identical wording, and there are enough of them |

- A verse needs **one** reviewer normally. It needs **two** if a person flagged it,
  or if an important automatic check failed on the wording or on anything it was
  edited from. These numbers are project settings.
- One person may work offline on two computers and decide differently on each. That
  counts as a disagreement too, until they review the verse again.
- Once a new draft answers a rejection, the rejection stops counting.
- Two reviewers agree when their final wording is identical, however each got
  there. Text is compared after Unicode normalization (NFC).
- A `settle` record counts as enough reviewers by itself, because it is made after
  seeing the others' decisions.
- A review that arrives late, for example from someone working offline, still
  counts. If it differs from the approved wording, the verse goes back to
  "To settle"; it is never dropped silently.
- A second reviewer isn't shown the first one's decision until they have made
  their own. Otherwise the second review adds little.

Every copy needs the same version of the Greek database, or the "Recheck" state can
differ between them. If a copy has no Greek database, it can't notice a change until
it gets one.

`tests/ProjectDatabaseTests.cpp` covers each state in the table, the refusals listed
later, and 100 random trials. In those, four people work offline on five computers
and sync over a connection that keeps breaking. Every copy has to end with the same
records and the same states.

## Database

```sql
CREATE TABLE project (
    key   TEXT PRIMARY KEY,
    value TEXT NOT NULL                  -- name, language, format version
);

CREATE TABLE records (
    seq     INTEGER PRIMARY KEY AUTOINCREMENT,  -- order of arrival in this copy
    id      TEXT NOT NULL UNIQUE,
    kind    TEXT NOT NULL,
    verse   INTEGER,
    author  TEXT NOT NULL,
    made_at TEXT NOT NULL,
    body    TEXT NOT NULL,               -- JSON
    peer    TEXT NOT NULL DEFAULT ''     -- where it came from; empty if made here
);
CREATE INDEX records_by_verse ON records(verse, kind);
CREATE INDEX records_by_kind ON records(kind) WHERE verse IS NULL;

CREATE TABLE replaced (
    old_record TEXT NOT NULL REFERENCES records(id),
    new_record TEXT NOT NULL REFERENCES records(id),
    PRIMARY KEY (old_record, new_record)
);
CREATE INDEX replaced_by_new ON replaced(new_record);

CREATE TABLE peers (
    name     TEXT PRIMARY KEY,           -- a review server or another copy
    received INTEGER NOT NULL DEFAULT 0, -- last of their records we have
    sent     INTEGER NOT NULL DEFAULT 0  -- last of our records they have
);

CREATE TABLE verse_state (               -- a cache; can be rebuilt at any time
    verse INTEGER PRIMARY KEY,
    state TEXT NOT NULL,
    text  TEXT NOT NULL DEFAULT ''
);

CREATE TRIGGER records_never_change BEFORE UPDATE ON records
BEGIN SELECT RAISE(ABORT, 'records are never changed'); END;

CREATE TRIGGER records_never_go BEFORE DELETE ON records
BEGIN SELECT RAISE(ABORT, 'records are never deleted'); END;
```

## Moving work between computers

The same records travel in either of two ways.

**Through a review server:**

1. Ask for the server's records after `received`, and add any that are new.
2. Send our own records after `sent`.
3. Move the two markers only once the records are safely stored.

If the connection drops, the next sync repeats some records, which does no harm
because each `id` is stored once.

**As a file:** one JSON record per line, imported all together or not at all.
The lines may be in any order. A trial run shows what a file would add before
anything is changed. This suits email or a USB drive.

Rules for both:

- A record with a known `id` but different contents is refused and reported.
- A record that refers to one we don't have is refused with a clear message.
- The server takes `author` from the person's sign-in, not from what was sent. A
  file has no such proof, so Verdad shows whose records it contains and asks
  before importing them.
- Drafts get an `id` calculated from the run and the verse, so importing the same
  draft file twice adds nothing.
- Run names must include a random part. If two computers used the same name for
  different runs, neither copy could accept the other's.

## Making the drafts

Drafting is part of Verdad. **Draft with AI...** in the translation view opens a
separate window, so it can run beside the review screen:

```text
+-- Draft with AI -----------------------------------------------+
| Book [Mark      v]   Chapters [4 ] to [4 ]   41 verses         |
| Verses  (o) only those without a draft   ( ) all               |
|                                                                |
| Model   [Gemini Carbon           v]   [Services...]            |
| Style   purer Guarani, version 1      Glossary  version 12     |
| Send    [x] Greek  [x] KJV  [ ] RVG (no permission recorded)   |
| Examples from approved verses [80]                             |
|                                                                |
| Estimated cost  $1.80        Stop if it passes  [$5.00]        |
|                                                                |
| [Show what will be sent]              [Draft]  [Stop]          |
|----------------------------------------------------------------|
| Mark 4:1-20    20 verses saved, 2 with warnings                |
| Mark 4:21-34   waiting for the answer                          |
+----------------------------------------------------------------+
```

For each passage Verdad:

1. **Collects the source material:** the Greek words with their parsing and
   glosses, the KJV, the glossary terms that occur, and similar verses that have
   already been approved.
2. **Sends the whole passage** for context, and asks for one text per verse.
3. **Checks the answer:** every verse is present, none is added, and the text isn't
   cut off. A bad answer is asked for again once, then reported.
4. **Saves the drafts** and the details of the run as records.
5. **Runs the automatic checks** and saves their results.

Finished passages are saved as they arrive. If the program is closed or the
connection fails, drafting again skips the verses that are done.

### Talking to the services

Gemini, OpenRouter and Ollama (for a model on our own server) all accept the same
kind of request, usually called "OpenAI-compatible chat completions". One piece of
code can therefore serve all three; a service is only a name, an address, a list
of models and a key. Small differences between them still need testing.

- Verdad already uses libcurl for web requests, so this adds no large dependency.
- Requests run in the background, so the rest of Verdad stays usable.
- "Too busy" answers are retried after a growing pause. Refused answers, and ones
  the service stops because they resemble existing text, are shown by verse.
- The spending limit uses the token counts the service reports. It is a safety
  net; a limit set at the service itself is still wise.
- Translation models that don't take this kind of request, such as MADLAD-400,
  can be run by a separate script that writes a `.jsonl` file for Verdad to import.

### Keys

- Only the person making drafts needs a key. Drafts reach the reviewers as records.
- Keys are kept in `ai-services.conf` in the user's own settings folder, readable
  only by that user. They are never written to the project database, exports, logs
  or run records, and the window shows only the last four characters.
- A key can also come from an environment variable, for anyone who prefers not to
  store it.

### Which texts may be sent

Each source text in a project has a setting for whether it may be sent to an AI
service, and a note saying why. The Greek and the KJV are allowed. The RVG is for
reviewers only until its owner gives permission, because a draft made from it
might count as an adaptation of a copyrighted text. The run record lists what was
sent, so the origin of any verse can be shown later.

## Review screen in Verdad

- **Queue:** flagged and disputed verses first, then the rest in Bible order.
- **Source:** Greek words with gloss and parsing, the KJV and the RVG, both read
  from the modules installed on that computer.
- **Drafts:** side by side, with the differences between them highlighted.
- **Checks:** shown as plain messages beside the text they refer to.
- **Drafting:** the **Draft with AI...** button opens the window described above.
- **Decision:** accept, edit, flag or reject from the keyboard, then move to the
  next verse. There is no "accept all".
- **Around it:** the verses before and after, the glossary, and "how was this word
  translated elsewhere?"

Accepting a draft copies nothing by hand, and editing starts from the draft that
is selected.

## Output

USFM for each book, from approved verses only unless a draft copy is asked for,
and a SWORD module made from the same text. Exports are never edited or imported
back. They carry a public domain (CC0) notice.

Before a final export, Verdad lists anyone whose wording is in the text but who has
no signed public domain statement recorded.

## What must stay out of the project database

Copyrighted Bibles, such as the RVG and the modern Guaraní versions. The database is copied
between people, so it may name such a text but not contain it. Verdad can show a
copy the reviewer already has installed.

## Order of work

1. Project database and the rules above, with tests and no interface (done)
2. Drafting code and its window, with one hosted service
3. Review screen, tried on one chapter of Mark
4. Passing records by file, for reviewers who use Verdad on other computers
5. Review server, so that nobody has to pass files
6. Browser page on the same server

Steps 1 to 3 are the least that lets one person draft, review and approve a
chapter. Some reviewers will use Verdad and some a browser, so steps 4 to 6 are all
expected, but the trial chapter should come first.

The drafting code is kept apart from its window. Tests can then run it against
recorded answers, without a connection or any cost.

The project code has a folder of its own, because `src/translation/` holds Verdad's
dictionary and morphology code. It includes a small JSON reader and writer, and its
own Unicode tables. Those give the same result on Linux, Windows and macOS, which
matters because approval depends on comparing exact text.

## Still to decide

- Where the review server runs (step 5)
- Which character writes the Guaraní glottal stop (puso): a straight apostrophe, a
  curly one or U+02BC. The rules compare exact text, so one must be chosen and
  others converted when text is saved.
- Whether an edit that changes the meaning always needs a second reviewer
