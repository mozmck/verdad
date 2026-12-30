# Translation Project Design

**Status, 28 December 2026:** the project folder, the approval rules, passing work by
syncing, as a zip file or through a web server, the drafting window, the Review tab, the
review page for browsers and the Bible module are built. Files for printing are still a
proposal.

This covers how Verdad stores a translation project in which AI writes the
drafts and people review, edit and approve every verse. It covers the project
folder, the record format, how work is merged between computers, the window that
produces the drafts, and the Review tab. The project's aims, sources and open questions are in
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

A project is a folder. By default it is in `translations` in Verdad's user data
folder, so it is synced if that folder is.

| File | Contents | Who changes it |
| --- | --- | --- |
| `project.json` | The project's ID, name and language | Nobody, once it is made |
| `records/*.jsonl` | The work, one record on each line | Each computer adds only to its own file |
| `tr1894.sqlite3` | Greek text, one row per word ([details](greek-source-text.md)) | Nobody; it is rebuilt from its source |

Three more files stay on each computer, in the settings folder:

| File | Contents |
| --- | --- |
| `translation-index/*.sqlite3` | An index of the records, so that verses are found quickly. It also holds wording a reviewer hasn't finished |
| `ai-services.conf` | Addresses and keys of the AI services, and the four models |
| `review-server.conf` | Address of the review page, and its key or who is signed in |

**Export Settings** leaves out the projects, the index and the keys.

### Why it can be synced

- A sync program has trouble when one file is changed on two computers. Here that
  doesn't happen: each computer picks a random name for its own file of records and
  only adds to that one. Every computer reads all of them.
- The index is a database, which must not be synced, so it isn't in the folder. If it
  is missing or belongs to another folder, it is made again from the records.
- Verdad looks for new records every three seconds, so work from another computer
  appears while the project is open.
- A file that has only half arrived does no harm. A line without an end is left for
  the next time, and a record that refers to one that isn't here yet waits for it.
- If the sync program makes a "conflict" copy of a file, it is read as well.
- If a record this computer has already read disappears from the files, for example
  because an old copy was put back, Verdad writes it to this computer's file again.

`tests/ProjectFolderTests.cpp` tries all of this, with random trials of several
computers whose files arrive late, in pieces and in any order.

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
| `run` | One drafting run | `run` (its name), service, exact `model`, full instructions, settings, every source text sent, the style notes, `agreed_words` (the lines of the list that were sent), example verses used, tokens used (`thinking_tokens` among them), `requests`, and `effort_lowered_to` if the model had to think less on the way |
| `draft` | Machine text for one verse | `text`, `run`, `source`, `answers` if a rejection asked for it, and `place` (2 to 4) if it is by another than the main model of several |
| `check` | Result of an automatic check | `about` (the text checked), `check`, `version`, `result` (`pass`, `warn` or `fail`), `important`, `message` |
| `review` | A reviewer's decision | `action`, `about`, `text` if edited, `source`, `reasons`, `comment` |
| `settle` | A final decision on a disagreement | `about` or `text`, `source`, `reason` |
| `comment` | A remark that changes nothing | `about`, `text` |
| `term` | A glossary entry | `strong`, `wording`, `status` (`proposed`, `approved`, or `removed` to take it out of the list), `note` |
| `person` | Somebody who works on the text | `person` (as used in `author`), `name`, and `waiver_date`, when they signed the public domain statement |
| `assign` | Who should review what | `verses` (pairs of first and last), `person`, `turn` (1 or 2) |
| `policy` | Project settings | `reviewers`, `reviewers_flagged`, `language_name` as described to the model, `style`, the notes given to the model, such as "purer Guaraní", and `bible_name`, the short name of the [Bible module](#bible-module-done) |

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
its style notes and the agreed words it was given, the verses made under the old ones
can be found. When a term changes, **Show Verses** in the list of agreed words shows
every translated verse whose Greek has that word. Nothing is reopened automatically: a
person flags or corrects the verses that need another look, and the normal rules take
over.

Glossary entries, settings and people can be replaced by the project lead, whoever
wrote them. If two copies were changed separately, both entries stay until the lead
chooses. Meanwhile, the stricter number of reviewers applies.

### Review actions

| Action | Meaning |
| --- | --- |
| `accept` | This exact wording is right |
| `edit` | This wording is right once changed as shown; `size` is `minor` or `meaning` |
| `flag` | Something is wrong or uncertain and somebody else should look |
| `reject` | This draft isn't usable. Without `about`, none of them is |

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
| To review | Nobody has reviewed it yet, or some drafts were rejected and others are left |
| To settle | The live decisions disagree, or a flag is still open after a second person has reviewed it |
| Redraft | Every draft was rejected, and no newer draft answers that |
| Second review | It has fewer reviewers than it needs |
| Approved | Everyone who reviewed it chose identical wording, and there are enough of them |

- A verse needs **one** reviewer normally. It needs **two** if a person flagged it,
  or if an important automatic check failed on the wording or on anything it was
  edited from. These numbers are project settings.
- One person may work offline on two computers and decide differently on each. That
  counts as a disagreement too, until they review the verse again.
- A rejection is about one wording. It disagrees with a decision for that wording, or
  for one that was made from it, but not with a decision for another draft. Whoever
  only rejected drafts doesn't count as a reviewer of the wording that is chosen.
- Once a new draft answers a rejection, the rejection stops counting. The wording is
  still remembered as rejected, so that it isn't offered as the draft that is left.
- Two reviewers agree when their final wording is identical, however each got
  there. Text is compared after Unicode normalization (NFC).
- A `settle` record counts as enough reviewers by itself, because it is made after
  seeing the others' decisions.
- A review that arrives late, for example from someone working offline, still
  counts. If it differs from the approved wording, the verse goes back to
  "To settle"; it is never dropped silently.
- A second reviewer isn't shown the first one's decision until they have made
  their own. Otherwise the second review adds little. Lists show them the wording
  from before that decision. How many approvals there are, such as "1 of 2
  approvals", is shown to everybody.

Every copy needs the same version of the Greek database, or the "Recheck" state can
differ between them. The project folder contains it for that reason.

`tests/ProjectDatabaseTests.cpp` covers each state in the table, the refusals listed
later, and 100 random trials. In those, four people work offline on five computers
and sync over a connection that keeps breaking. Every copy has to end with the same
records and the same states.

## The index

This is the database each computer makes from the records:

```sql
CREATE TABLE project (
    key   TEXT PRIMARY KEY,
    value TEXT NOT NULL                  -- name, language, format version, and
                                         -- settings of this computer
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

The same records can travel in three ways, also at the same time.

**In a synced folder**, as described above. This suits one person with several
computers, or a few people who share a folder.

**As a zip file:** **Save a Copy to Send** in the Project menu puts the whole project
in one zip file. The Greek text can be left out for somebody who has the project
already. **Open a Copy or Another Folder** opens it on the other computer. If the
project is there already, the work is added to it, after a message that says how much
is new and whose it is. The same works in the other direction, and it does no harm to
open a copy twice.

**Through the server of the review page** (**Sync** in the Review tab):

1. Ask for the server's records after `received`, and add any that are new.
2. Send our own records after `sent`.
3. Move the two markers only once the records are safely stored.

If the connection drops, the next sync repeats some records, which does no harm
because each `id` is stored once.

There are two ways to sign in, both under **Review Page** in the Project menu:

| | With a name and a password | With the key of the server |
| --- | --- | --- |
| For | Everybody who is a user of the page | Whoever runs the server |
| Gets | Everything | Everything |
| Sends | Their own records, and drafts of runs they started | Everything, whoever made it |
| Final decisions, settings of the project, Bibles on the page | Only administrators | Yes |
| Can put a new project there | No | Yes |
| Can make an administrator | On the page, if they are one | Yes |

The server checks all of this. What it doesn't take from a user is left out and counted,
and the sync goes on. Verdad doesn't offer such actions to them in the first place: it
remembers from the last sync whether the user is an administrator. `sent` is kept for each
user and role, so what was left out is sent once somebody may send it.

**Get a Project** makes the project on a computer that doesn't have it. For this the server
also keeps the source text (`tr1894.sqlite3`, about 6 MB packed). Verdad sends it
when somebody with the key or an administrator syncs, and again only if it has changed.
It travels in pieces of 200 KB, both ways, and a piece that is lost is sent again. What the
server has so far is kept as `<project id>.<digest>.part`, so an upload that stops goes on
with the next sync. It comes last, so it never holds up the work itself. The page doesn't
need this file: it has the Greek words of the chapters in which there is work.

**A newer source text** reaches everybody. Its `generator_version` is a number that goes up,
and the server keeps it with the file. Somebody who syncs with an older one gets the newer
one, and Verdad puts it in place of the project's own. The same happens when somebody opens
a copy of the project that has a newer one. An older one never replaces a newer,
nor does another file with the same number, or two administrators would go on replacing each
other's. The server itself refuses an older one, also from a version of Verdad that doesn't
know about this. The approvals stay as they are unless the text of the verse has changed.

Rules for all of them:

- A record with a known `id` but different contents is refused and reported.
- A record that refers to one we don't have isn't used until that one arrives.
- On the page, the server takes `author` from the person's sign-in. From Verdad it takes
  only records whose `author` is the person who is signed in, unless the key is used. A
  file has no such proof, so Verdad shows whose records it contains and asks
  before importing them.
- Drafts get an `id` calculated from the run and the verse, so importing the same
  draft file twice adds nothing.
- Run names must include a random part. If two computers used the same name for
  different runs, neither copy could accept the other's.

## The review page

Reviewers can also work in a browser, on a computer or a phone. The page is
in `web/review`: plain PHP, HTML, CSS and JavaScript without any libraries, so it runs on
an ordinary shared web host and nothing has to be built.

| File | Contents |
| --- | --- |
| `index.html`, `page.css`, `page.js` | The page |
| `texts.js` | The page in other languages, and the names of the books |
| `api.php` | Answers the page and Verdad |
| `rules.php` | How the state of a verse is worked out, and which record a decision makes |

**What it does:** it shows a chapter with the state of every verse. A verse opens in place,
with the Greek and its glosses, the agreed words, the Bibles that were chosen, all wordings
with their checks, and the notes. People approve, ask somebody, reject a draft or add a
note, as in the Review tab. **Next for me** goes to the next verse that waits for them.
Wording that isn't sent yet is kept in the browser. Drafting and the agreed words stay in
Verdad.

**Languages.** The page is in English and Spanish. It starts in the language of the browser,
and a choice at the top is kept on the device. The glosses under the Greek change with it:
the server has them in every language that the source text has, so an older source text
gives English ones only. Everything else in `api.php`, `rules.php` and the records
stays in English, and the page and Verdad translate the messages that they show. Verdad's
own windows are in English and Spanish too (see [translating-verdad.md](translating-verdad.md)). To add a language, add
it in `texts.js`. `tests/test_review_page_texts.py` finds every text that has no translation,
and translations that aren't used any more.

**What the server keeps**, in a folder that the web server doesn't show
(`verdad-review` beside the folder of the website, or `VERDAD_REVIEW_DATA`):

- `<project id>.sqlite3` for each project: the records, the state of each verse, and for
  every chapter with work the Greek words and the verses of the Bibles.
- `users.sqlite3`: the people who can sign in. They can see all projects on the server.
- `<project id>.source.gz`: the source text, for computers that get the project.
- `key`: what Verdad signs in with for whoever runs the server.

The server isn't the master copy. If a project's file is lost, the next sync puts
everything there again from any computer that has the project.

**The rules exist twice**, in C++ and in PHP, because the page has to show the new state at
once. `tests/ReviewServerTests.cpp` starts the real server with PHP, makes random decisions
on both sides, and compares every state and every record. Change them together. The test is
left out if PHP 8.1 or newer isn't installed.

**A whole Bible** is about 31,000 verses. Tried with a pretend project of that size and
139,000 records (99 MB): the page starts in 22 ms, a chapter takes 4 ms and a decision
2 ms on the server. Nothing in the page or the sync expects Greek or the New Testament
only, and verses of books 1 to 39 are shown as Hebrew, from right to left. Verdad itself
has only the Greek source text so far.

### Users

- People sign in with a name and a password. The name is the `author` of what they decide,
  so somebody who also uses Verdad needs the same name in both.
- An **administrator** adds them on the page, which makes a link for each one. The link
  opens the page where they choose their password. It works once and ends after 30 days.
  A new link replaces a forgotten password, so the server never sends email.
- Administrators can also make other people administrators, remove people, and make final
  decisions. What a removed person decided stays in the project.
- **Administrator Login** in Verdad's window makes the first administrator. The key of the
  server is enough for it, so nobody can lock themselves out for good.
- Verdad gets a session for the name and password, as a browser does, and keeps only that.
  It ends 180 days after the last sync, with a new password, and when the person is removed.
- Passwords are stored as hashes, and links and sessions as digests. After 20 wrong
  passwords from one address, or 50 for one name, signing in stops for 15 minutes.

### Installing it

The host needs PHP 8.1 or newer with SQLite and `intl`, and a secure address (HTTPS).

1. Copy the files of `web/review`, also `.htaccess`, to a folder of the website, such as
   `review`.
2. Run `php api.php` in that folder, over SSH. It makes the private folder and the key, and
   shows the key. Run it again to see the key later.
3. In Verdad, choose **Review Page** in the Project menu, enter the address and the key, and
   click **Put the Project There**.
4. Click **Administrator Login**, choose a password in the browser, and add the others
   there.

Many web hosts have a firewall (ModSecurity) that looks for attacks in what is sent. It
takes ordinary notes for one unless they are marked as JSON, and binary data unless it is
sent like a file from a form, so the page and Verdad do that. Error 418 or 403 without a
message from the page comes from such a firewall, and the error log of the site says why.

To update the page, copy the files again. Older and newer versions of Verdad and the page
work together with the key. Signing in from Verdad needs the newer version of both.

`.htaccess` sends everybody to the secure address, so that no password travels openly. It
is for Apache. Another web server needs the same rule in its own settings.

## Making the drafts

Drafting is part of Verdad. **Tools > Draft with AI...** opens a separate window,
so it can run beside other work:

```text
+-- Draft with AI -----------------------------------------------+
| Project      [Guarani New Testament v]      [Review Drafts]    |
| AI model     3 models at the same time      [AI Settings...]   |
|                                                                |
| Book [Mark v]  Chapters [4] to [4]  [Verses the model ...   v] |
| Style notes  [Use a fairly pure Guarani. Prefer a native...  ] |
| Estimate     12 requests, roughly $0.81     Stop at $ [5.00]   |
|                                                                |
| [Show What Will Be Sent...] [Show Log...]  [Start...] [Stop]   |
| gemini-4-carbon        [#####  ] $0.03  Mark 4:13-24: waiting  |
| writer-x, low thinking [###    ] $0.02  Mark 4:1-12: saved     |
| writer-y               [       ] Skipped: no price yet         |
|----------------------------------------------------------------|
| Mark 4     Compare the drafts of the 2 models                  |
| 1 (wording) to review                                          |
| 2 (wording) to review                                          |
|     The model is unsure of: (word)                             |
+----------------------------------------------------------------+
```

Verdad divides the chosen chapters into passages of up to 12 verses that end with a
sentence where possible. For each passage it:

1. **Collects the source material:** the Greek words with their parsing and
   glosses, the KJV if it is installed, the agreed terms that occur, up to 80
   approved verses that share uncommon words with the passage, three verses on
   each side, and the reasons for any earlier rejection.
2. **Sends the whole passage** for context, and asks for one text per verse and for
   the words the model isn't sure of.
3. **Checks the answer:** every verse is present, none is added, and the text isn't
   cut off. A muddled answer is asked for again once. After that, or when the
   service refuses, the passage is halved until only the difficult verse is left,
   and that verse is reported. An answer that was used up by thinking is different:
   a model thinks about as long for one verse as for twelve, so halving only
   multiplies the cost. The passage is tried once more with the next lower level of
   thinking, which then stays for the rest of the run. If that doesn't help either,
   the run stops. The same goes for an answer that doesn't come within 15 minutes.
4. **Runs the automatic checks.**
5. **Saves the drafts**, the results of the checks and the details of the run as
   records.

Finished passages are saved as they arrive. If the program is closed or the
connection fails, drafting again skips the verses that are done.

### Several models at the same time

The AI settings have room for four models. Every one that is on and complete drafts
the chosen verses, all at the same time:

- **Each works for itself**, in its own thread, with its own connection to the project
  and its own run. If one fails, the others go on.
- **A model is known by its name and its level of thinking.** The same model with low
  and with high thinking counts as two, and their drafts can be compared.
- **What is left to do is worked out for each model.** Normally it drafts the verses
  that it hasn't drafted, as long as nobody has decided about them. So a model can be
  added later, or go on after it had to stop.
- **A model sees its own drafts** of the verses around a passage, unless they are
  approved. Otherwise the models would copy from each other, and a comparison would
  say little.
- **There is one spending limit.** Money is set aside for a request before it is sent,
  and what wasn't needed goes back afterwards. If too little is left while others are
  still waiting for answers, a model waits to see what they really cost.
- **The first model is the main one.** Its draft is where a review begins, and what the
  lists show. Then come the others in their order. The `place` of a draft keeps this,
  so it is the same for every reviewer.

Every request is written to a log on that computer (`drafting-log.jsonl` in the
settings folder) with its passage, model, level of thinking, time, tokens, cost and
result, and the start of an answer that couldn't be used. **Show Log...** shows it. The
estimate uses it too: how long a model thinks can't be known beforehand, but the last
requests with the same model and level show it. The spending limit goes by what the
requests of all models have really cost so far.

Changing the style notes adds a `policy` record, so the history shows which notes
applied when. The notes are also in the record of every run.

### Automatic checks

| Check | Reports | Weight |
| --- | --- | --- |
| `characters` | Characters that the language doesn't use, such as Greek letters or digits | Warning |
| `english` | Five or more English words in a row taken over from the KJV | Important |
| `length` | A draft much shorter or longer than its Greek | Warning |
| `unsure` | Words the model marked as uncertain | Warning |

An important problem means that a second reviewer has to agree. Checks for readings
where the Textus Receptus differs from modern editions, for wording copied from
published Bibles, for the glossary and for spelling are still to be written.

### Talking to the services

Gemini, OpenRouter and Ollama (for a model on our own server) all accept the same
kind of request, usually called "OpenAI-compatible chat completions". One piece of
code therefore serves all three; a service is only a name, an address, a list
of models and a key. It is tested against answers as the services document them,
but not yet with a real key.

- Verdad already uses libcurl for web requests, so this adds no large dependency.
- Requests run in the background, so the rest of Verdad stays usable.
- "Too busy" answers are retried after a growing pause. Refused answers, and ones
  the service stops because they resemble existing text, are shown by verse.
- The spending limit uses the cost or token counts the service reports. Before each
  request Verdad adds an estimate of what it will cost. This is a safety net; a
  limit set at the service itself is still wise.
- OpenRouter lists its prices. Gemini doesn't, so Verdad has a short price list of
  its own (`kListedPrices` in `src/project/AiServices.cpp`), which will go out of
  date. The prices can be changed in the AI settings.
- Translation models that don't take this kind of request, such as MADLAD-400,
  can be run by a separate script that writes a `.jsonl` file for Verdad to import.

### Keys

- Only the person making drafts needs a key. Drafts reach the reviewers as records.
- Keys are kept in `ai-services.conf` in the user's own settings folder, readable
  only by that user. They are never written to the project, exports, logs
  or run records, and the window shows only the last four characters.
- A key can also come from an environment variable (`GEMINI_API_KEY` or
  `OPENROUTER_API_KEY`), for anyone who prefers not to store it.
- A key is only sent over a secure connection or to the same computer, and never to
  another address the service refers to.

### Which texts may be sent

Verdad sends the Greek, the KJV, and the project's own wording, and nothing else.
**Show What Will Be Sent** shows every request in full. The RVG is for reviewers
only until its owner gives permission, because a draft made from it
might count as an adaptation of a copyrighted text. The run record lists what was
sent, so the origin of any verse can be shown later.

## The Review tab

Reviewing is a tab on the right side of the main window, beside Commentary, General
Books, Daily and Studypad. **Tools > Show Translation Tools** shows or hides it,
together with the menu item for the drafting window. Until somebody chooses, the tools
are shown if there is a project. While they are hidden, the project is closed.

```text
+--------------------------------------------------------+
| [Guarani New Testament v]          [Waiting for me   v] |
| [Mark        v] [4 v] [3 v]  [<] [>]  [List] [Compare] |
|--------------------------------------------------------|
| Mark 4:3 to review                                     |
| (Greek word)  (Greek word)  (Greek word)               |
| gloss +       gloss         gloss +                    |
|               agreed word                              |
| KJV      Hearken; Behold, there went out a sower...    |
| SpaRVG   (the reviewer's own module)                   |
| Wordings                                               |
| (wording) by Ana, 2026-12-27 Use                       |
| (wording) draft by gemini-4-carbon, 2026-12-27 Use     |
| Notes                                                  |
| Beto asks for another look: ...                        |
| Before and after                                       |
|--------------------------------------------------------|
| [a~] [e~] [i~] [o~] [u~] [y~] [g~] [n~]                |
| [ the wording, ready to edit                         ] |
| Changed from the wording you started with              |
| [ note                                    ] [Reason v] |
| [ Approve ]          [ Ask Somebody ]         [More v] |
+--------------------------------------------------------+
```

- **Place:** the tab and the Bible pane follow each other. **List** shows a chapter
  at a glance, and the choice at the top right limits the list and the arrows to
  verses that wait for this person, need a second look, and so on.
- **Source:** the Greek words with glosses in the language of Verdad's windows. Hovering shows the form and the dictionary
  entry, and a click opens the entry. The Bibles to compare are read from the modules
  installed on that computer, normally the KJV and the RVG, and never leave it.
- **Agreed words:** under each Greek word is the wording from the list, with a question
  mark if it is only proposed, or a **+** to add one.
- **Wordings:** every draft and every reviewer's wording, newest first, with the words
  that differ marked. **Use** puts one in the editor.
- **Checks:** shown under the text they refer to. Those that need only the text are
  repeated while somebody types.
- **Decision:** **Approve** (or Ctrl+Enter) approves the wording in the editor and
  moves on to the next verse in the list. Verdad records `accept` if it is
  unchanged and `edit` if it isn't. **Ask Somebody** records a `flag`, and **More**
  has a rejection, a comment, and the final decision. There is no "approve all".
- **Second opinions:** a second reviewer sees that somebody has decided, but not
  what, until they have decided too.
- **Unfinished work:** wording that isn't approved yet is kept on that computer, also
  when Verdad is closed.

**Compare** shows a chapter with one column for each model that drafted it. It begins
with the models that drafted together last, or else with the two that were used last. The
words that differ from the first column are marked if at least half of them are the same; otherwise marks would
only be in the way. Earlier drafts, the approved wording and the Bibles to compare can
be added as columns, and the choice is kept on that computer. A click on a wording opens
its verse with that wording in the editor.

**Agreed Words** is a window of its own, with the list, a search through all words of
the Greek text, and a form for one entry. An entry belongs to a Strong's number. Only
approved entries are sent to the model, and only those whose word is in the passage.
Entries that were changed separately on two computers are both shown until somebody
saves one of them. **Show Verses** answers "how was this word translated elsewhere?"
The rules are in `src/project/AgreedWords.cpp`, the window in
`src/ui/AgreedWordsWindow.cpp`.

The rules behind the tab are in `src/project/Reviewer.cpp`, apart from the interface
(`src/ui/ReviewPanel.cpp`). The tab and the drafting window share one open project
(`src/ui/TranslationWorkspace.cpp`).

Still missing: assigning verses to people.

## Output

### Bible module (done)

The approved verses are always in an ordinary SWORD module, so that they can be read,
searched and compared like any other Bible (`src/sword/ApprovedBible.cpp`).

- **Contents:** exactly the verses that are approved now. A verse that needs another
  look is taken out until it is approved again.
- **Place:** the user's SWORD folder. Each computer makes the module from the project,
  so it isn't synced and can always be made again.
- **When:** shortly after any new work, from this computer or another one. Only the
  verses that changed are written, and the Bible panes that show them are refreshed.
  The update waits while a menu or a dialog is open. The search index follows at most
  every 30 seconds.
- **Name:** from the name of the project, or `bible_name` in the project's policy,
  which is the same for everybody. Whether the module is made at all is a setting of
  each computer.
- **Ownership:** `VerdadProject` in the module's `.conf` file has the project's ID.
  Verdad only changes or removes a module that has the ID of the open project. All
  books of the New Testament can be opened in such a module, also those that have no
  verse yet.

### Files for printing (not started)

USFM for each book, from approved verses only unless a draft copy is asked for.
Exports are never edited or imported back. They carry a public domain (CC0) notice.

Before a final export, Verdad lists anyone whose wording is in the text but who has
no signed public domain statement recorded.

## What must stay out of the project

Copyrighted Bibles, such as the RVG and the modern Guaraní versions. The project is
copied between people, so it may name such a text but not contain it. Verdad can show
a copy the reviewer already has installed.

The review page shows only the Bibles that are chosen for it. They aren't part of the
project, but the server has the verses of every chapter with work. Verdad shows the
license of a Bible and asks before one is added. The KJV and the RVG are the usual choice:
the RVG may be passed on unchanged, and the page shows its copyright notice.

## Order of work

1. Records and the rules above, with tests and no interface (done)
2. Drafting code and its window (done, but not yet tried with a real service)
3. Review tab (done), to be tried on one chapter of Mark
4. Passing work in a synced folder or a zip file (done)
5. Review server, so that nobody has to pass files (done)
6. Browser page on the same server (done)

With steps 1 to 4, a few people who all use Verdad can draft, review and approve a
chapter. Steps 5 and 6 are for reviewers who use a browser.

The drafting code is kept apart from its window. Its tests
(`tests/DraftingTests.cpp`) use a pretend service, without a connection or any cost.

The project code has a folder of its own, because `src/translation/` holds Verdad's
dictionary and morphology code. It includes a small JSON reader and writer, and its
own Unicode tables. Those give the same result on Linux, Windows and macOS, which
matters because approval depends on comparing exact text.

## Still to decide

- Which character writes the Guaraní glottal stop (puso): a straight apostrophe, a
  curly one or U+02BC. The rules compare exact text, so one must be chosen and
  others converted when text is saved.
- Whether an edit that changes the meaning always needs a second reviewer
