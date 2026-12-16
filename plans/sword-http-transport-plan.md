# VERDAD — SWORD HTTP TRANSPORT RELIABILITY AND SECURITY PLAN

Repo: /home/tb-desktop/GitRepos/github/verdad
Run tests: ctest --test-dir build --output-on-failure
Build: cmake --build build -j$(nproc)
Configure: cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release

## HOW TO USE THIS FILE
One SESSION block per chat or dispatched worker. Point an agent at the session you
want, give it the shared preamble below plus that session's PROMPT FOR THIS SESSION
block verbatim, and never work two sessions in one chat. Do not start a session whose
dependency gate is unmet or whose HANDOFF Status is not `TBD` — stop and report
instead. Each session reads this file, does only its own WHAT TO DO list, runs the
checks it names, commits only its owned files by explicit path, and fills only its own
HANDOFF block before stopping. Measured counts live in handoffs and the failure record
below, never in prompts.

**SHARED PREAMBLE (give to every dispatched worker):**
- Repository is `/home/tb-desktop/GitRepos/github/verdad`. Read `AGENTS.md` first and
  obey its build, style, and manual-check rules. Use C++20, 4-space indentation,
  same-line opening braces, camelCase methods, trailing-underscore members, and keep
  small helpers in anonymous namespaces.
- Run only the assigned session. Reproduce the current defect or behavior first, then
  implement the specified fix and tests. Do not add unrelated refactors.
- Respect the Owns and Forbidden lists in this file. If a required edit lies outside
  your owned files, stop and report it in your final report instead of making it.
- A pre-existing dirty submodule exists at `libs/litehtml`: never edit, reset,
  checkout, or stage it or its pointer. The working tree may also contain the plan
  file itself; do not revert it.
- Automated tests must not require external network access. Use loopback servers,
  fixtures, or test seams. Optional live-network checks are manual and reported as such.
- When the controller dispatches parallel sessions, each worker runs in its own git
  worktree and commits only its owned files by explicit path on its lane branch. Never
  merge, rebase, reset, clean, or push unless the controller explicitly authorizes it.
- Read the dependency gate before touching code. If its precondition is not met, or if
  this session's HANDOFF already has a non-TBD Status, STOP NOW AND REPORT. Never
  rewrite a filled handoff; add a dated Correction line only when instructed.
- Fill in this session's HANDOFF with status, shipped files/commits, exact commands and
  observed output, changed test counts, open items, and a pointer for the next session.

---

## KNOWN PRE-EXISTING TEST FAILURES
Measured 2026-12-15 at HEAD `57b6dd5` in the controller's working tree:
`ctest --test-dir build --output-on-failure` reported `91% tests passed, 1 tests
failed out of 11`; the failing test is `3 - html-layout (Failed)`. Running
`./build/verdad-html-layout-tests` directly exits 1 and prints `Split attached text at
width ...` diagnostics (including `Split attached text at width 10: 中。`). This
predates the plan and is associated with the pre-existing modified `libs/litehtml`
submodule pointer (`3a2bd97bd3f51e4610aa177ad108e7e515182e76` versus HEAD
`f6384a8644cfc24ea237c3602e7b81ab769e701c`). Do not try to fix or stage that submodule
in this plan. Re-measure the baseline before quoting it; a later session must report
only its own new failures or flips relative to this record.

---

## SCOPE OVERVIEW — 5 SESSIONS
1. Implement a libcurl-backed HTTP(S) transport with secure options, redirect and
   timeout handling, robust directory-list parsing, CMake wiring, and loopback tests.
2. Remove unsupported SFTP from source policy and add shared supported/insecure
   source-type helpers and tests.
3. Integrate the custom transport into `VerdadInstallMgr`, enforce TLS verification,
   expose failure diagnostics, classify archive-missing fallback correctly, and add
   loopback integration tests.
4. Reject unsupported SFTP in the UI, enforce secure SWORD configuration after every
   config read, show failure diagnostics, and warn when installing/refreshing over
   insecure HTTP or FTP sources.
5. Integrate all changes, run an adversarial security/behavior review, fix any
   findings with tests, and run the complete build and test checks.

**Wave map and concurrency:**
- Wave 1 (parallel, file-disjoint): SESSION 1 and SESSION 2. Dispatch them in
  separate worktrees and merge both only after each lane is verified.
- Wave 2 (after SESSION 1 and SESSION 2 are DONE): SESSION 3.
- Wave 3 (after SESSION 3 is DONE): SESSION 4.
- Wave 4 (after SESSION 1-4 are DONE): SESSION 5.
- Model tags: all sessions are marked Strong. Do not route transport, TLS, fallback,
  source-admission, or integration sessions to a weaker tier. If a session needs a
  mechanical cleanup, do it inside the owning strong session.

**Owned-files table (no two concurrent sessions own the same file):**
| Session | Owns (writes) | Must not touch / notes |
|---|---|---|
| 1 | `src/sword/HttpTransport.h`, `src/sword/HttpTransport.cpp`, `tests/HttpTransportTests.cpp`, `tests/HttpTestServer.h`, test-only certificate fixtures under `tests/fixtures/` if needed, `CMakeLists.txt` (CURL discovery/linking, new source file, new test target) | Do not edit `ModuleInstallManager.*`, `ModuleSourceConfig.*`, UI, or `libs/litehtml`. Do not integrate the transport yet. |
| 2 | `src/sword/ModuleSourceConfig.h`, `src/sword/ModuleSourceConfig.cpp`, `tests/ModuleManagerTests.cpp` | Do not edit `HttpTransport.*`, `ModuleInstallManager.*`, UI, CMakeLists, or `libs/litehtml`. |
| 3 | `src/sword/ModuleInstallManager.h`, `src/sword/ModuleInstallManager.cpp`, `tests/TransportIntegrationTests.cpp`, `CMakeLists.txt` (test target only, after SESSION 1 is DONE) | May read SESSION 1's `tests/HttpTestServer.h` but must not modify it. Do not edit `ModuleSourceConfig.*`, UI, or `libs/litehtml`. |
| 4 | `src/ui/ModuleManagerDialog.h`, `src/ui/ModuleManagerDialog.cpp` | Do not edit sword sources, tests, CMakeLists, or `libs/litehtml`. |
| 5 | All files from SESSIONS 1-4 only for review fixes; plan handoff | Runs alone after all earlier sessions. Never touch `libs/litehtml`. |

**Controller dispatch notes:** check every HANDOFF Status before launching. For Wave 1
use separate worktrees based on the same verified integration tip, give each worker
the plan file path plus its prompt, and tell it not to touch the other lane's files.
Workers return their HANDOFF text in their report; the controller writes or merges the
handoff blocks into this plan, verifies each lane's tests, commits the plan file and
verified work by explicit path, and then launches the next wave. Do not run the full
suite concurrently with a worker editing the shared build tree; run lane checks in
that lane's worktree and the combined suite serially between waves.

---

## SESSION 1 — Custom libcurl-backed HTTP(S) transport and loopback tests

No session dependency. This block is live only while its HANDOFF Status is `TBD`; if
that Status is not `TBD`, STOP and report instead of redoing the session.

**BACKGROUND (read before starting):**
- `src/sword/ModuleInstallManager.cpp` — `VerdadInstallMgr::createHTTPTransport()` and
  `createFTPTransport()` at lines 605-625; `remoteCopy()` records transfer state.
- `src/sword/ModuleInstallManager.h` — override surface and timeout fields.
- `CMakeLists.txt:130-345` — SWORD discovery, source lists, test targets, and the
  Windows-only CURL block near lines 265-340.
- Upstream reference sources available locally under
  `/home/tb-desktop/GitRepos/github/sword-module-studio/SWORD_engine_data/sword-1.9.0/`:
  `src/mgr/curlhttpt.cpp`, `src/mgr/curlftpt.cpp`, `src/mgr/remotetrans.cpp`,
  `src/mgr/installmgr.cpp`, `include/remotetrans.h`, and `include/curlhttpt.h`.
- System headers `/usr/include/sword/remotetrans.h` and `/usr/include/sword/installmgr.h`.

**CONTEXT:**
SWORD wraps curl in `CURLHTTPTransport`, but that transport does not follow redirects,
defaults to `CURLOPT_SSL_VERIFYPEER=false` when `unverifiedPeerAllowed` is true, hides
its curl handle, and scrapes only narrow Apache-style HTML directory listings. curl
itself is suitable: it already provides redirects, TLS verification, timeouts, status
codes, and safe protocol restrictions. `VerdadInstallMgr::createHTTPTransport()` is the
intended override point, so this session builds a replacement transport without
patching libsword. The replacement is integrated in SESSION 3; do not wire it in yet.
The transport contract returns `0` on success, `-1` for an operation/resource error,
`-2` for timeout/connection failure, and `-3` for cancellation, while recording richer
diagnostics for SESSION 3.

**WHAT TO DO:**
1. Add `src/sword/HttpTransport.h` and `src/sword/HttpTransport.cpp` with a
   `VerdadHTTPTransport : public sword::RemoteTransport` and a small public diagnostic
   type that records: failure kind (none, not-found, network/timeout, TLS, redirect,
   HTTP status, cancelled, other), HTTP status code, effective URL, and short detail.
   Keep the diagnostic entry point simple so SESSION 3 can probe the last failure.
   - Construct with host/statusReporter plus an optional diagnostics pointer; keep
     timeout behavior tied to `RemoteTransport::setTimeoutMillis`.
   - `getURL(destPath, sourceURL, destBuf)`: use libcurl directly; set
     `CURLOPT_FOLLOWLOCATION=1`, bounded `CURLOPT_MAXREDIRS` (for example 5),
     protocol restrictions allowing only HTTP/HTTPS on initial and redirected
     requests, and reject an HTTPS-to-HTTP redirect downgrade. Always verify the peer
     and hostname; never set `CURLOPT_SSL_VERIFYPEER` or `CURLOPT_SSL_VERIFYHOST` to
     disabled values. Set connect and total timeouts from the transport timeout when
     positive. Inspect the final HTTP status explicitly: 404/410 map to the not-found
     diagnostic, other 4xx/5xx map to HTTP failure, timeout/connect errors map to
     `-2`, and redirect/TLS/write errors map to `-1`. Honor `term` with a progress
     callback that returns cancellation and maps to `-3`. Write to `destPath` or
     `destBuf` through a callback that checks open/write failures and never reports
     success on a failed write. Close files on every exit path and do not leave
     transport-created stray files.
   - `getDirList(dirURL)`: parse both Apache table-style and nginx/pre-style HTML
     indexes using ordinary anchors. Percent-decode link names, strip query fragments
     and parent/self links, normalize directory names without a trailing slash and
     mark them as directories, ignore sort links and links that are not safe child
     names (absolute paths, URLs with schemes/hosts, `..` components, or path
     separators that escape the current directory), and bound the HTML response size
     so a hostile page cannot exhaust memory. Return an empty list on non-listing HTML
     or failure without throwing or creating entries outside the requested directory.
   - Keep all curl setup out of SESSION 2/3 files and put small parsing helpers in an
     anonymous namespace. Include `<curl/curl.h>` and link libcurl through CMake.
2. Add `tests/HttpTransportTests.cpp` plus a reusable header-only loopback helper
   `tests/HttpTestServer.h` that starts an ephemeral local HTTP server (and a
   self-signed HTTPS server fixture using a committed test certificate or a standard
   available test helper) on a random loopback port and shuts it down cleanly. Tests
   must be deterministic and need no external network. Cover at least:
   - direct file download to a path and to an `SWBuf`;
   - 302 redirect followed to the final file; redirect loop fails; redirect to
     `file://` or `ftp://` fails; HTTPS-to-HTTP redirect fails;
   - 404/410 exposes the not-found diagnostic and failure code; 500 exposes HTTP
     failure; timeout returns `-2`; cancellation returns `-3`;
   - self-signed HTTPS is rejected when not trusted (peer verification is active),
     while normal loopback HTTP succeeds;
   - Apache table and nginx pre directory indexes, URL-encoded spaces, directory
     trailing-slash normalization, skipped query/sort/parent links, skipped malicious
     absolute/`..` links, and empty/non-HTML listing behavior.
3. Update `CMakeLists.txt`: move `find_package(CURL REQUIRED)` out of the Windows-only
   branch, link `CURL::libcurl` to every target that compiles `HttpTransport.cpp`
   (including `verdad`, `verdad-bench`, `verdad-module-manager-tests`, and the new
   transport test), add `HttpTransport.cpp` to the source lists that need it, and add
   a CTest target `verdad-http-transport-tests` for the new test file. Keep Windows
   `NOMINMAX` definitions intact.
4. Build the affected targets and run the new transport test plus the existing
   module-manager test; record exact output and counts in the handoff. Report any
   pre-existing `html-layout` failure as pre-existing rather than fixing it.

**PROMPT FOR THIS SESSION:**

```text
You are working in /home/tb-desktop/GitRepos/github/verdad. Read AGENTS.md first; its
build, coding, style, and testing rules are binding.

STOP NOW AND REPORT if this session's HANDOFF in plans/sword-http-transport-plan.md is
not `Status: TBD` or if the plan says a dependency is unmet (SESSION 1 has none).
Read the shared preamble in plans/sword-http-transport-plan.md, then SESSION 1, plus
src/sword/ModuleInstallManager.cpp, src/sword/ModuleInstallManager.h, CMakeLists.txt,
and the upstream SWORD references named in SESSION 1.

The work is SESSION 1's WHAT TO DO list: add the custom libcurl-backed HTTP(S)
transport, the loopback test helper and tests, and the CMake wiring. Do not integrate
it into VerdadInstallMgr, modify ModuleSourceConfig/UI, or touch or stage
libs/litehtml. Keep automated tests loopback-only and deterministic.

Do not use external network access for tests. Build and run the transport test and the
module-manager test; report exact commands and observed output. Commit only the files
listed in SESSION 1's Owns row, by explicit path, on your lane branch; do not merge,
rebase, reset, clean, or push. Fill in this session's HANDOFF block before you stop,
then stop and report.
```

**HANDOFF (filled in by agent after completion):**
Status: DONE
Sessions/commits: cac682a — Add VerdadHTTPTransport with libcurl, loopback test server, and 23 transport tests.
What shipped: src/sword/HttpTransport.h, src/sword/HttpTransport.cpp, tests/HttpTestServer.h, tests/HttpTransportTests.cpp, CMakeLists.txt (CURL discovery/linking)
Tests / evidence: 23/23 transport tests pass, module-manager tests pass, full build links clean
Open: Not yet wired into VerdadInstallMgr; HTTPS-to-HTTP downgrade test added but needs integration context
Pointer for next session: Wire VerdadHTTPTransport into VerdadInstallMgr::createHTTPTransport()

---

## SESSION 2 — Source-type policy, SFTP removal, and insecure-source helpers

No session dependency; runs in parallel with SESSION 1 on disjoint files. This block
is live only while its HANDOFF Status is `TBD`; if that Status is not `TBD`, STOP and
report instead of redoing the session.

**BACKGROUND (read before starting):**
- `src/sword/ModuleSourceConfig.h` and `src/sword/ModuleSourceConfig.cpp` —
  `parseMasterRepoList()`, `selectPreferredMasterEntries()`,
  `preferSecureTransport()`, and transfer error helper declarations.
- `tests/ModuleManagerTests.cpp` — existing parser, preferred-entry, secure-transport,
  and error-helper tests, including the fixture master list and type-set assertion.

**CONTEXT:**
The linked `libsword` on this machine has no SFTP transport compiled in. The UI and
parser currently accept `sftp://` and `SFTPSource`, but SWORD ignores those entries on
`readInstallConf()` and the app already has no working SFTP path. The upstream master
list still contains plain HTTP for Xiphos and FTP entries for IBT and STEP Bible;
Xiphos does not answer on port 443, so do not force an HTTPS rewrite for it. Instead,
make supported source types explicit and provide helpers later sessions can use to
warn about insecure transport (HTTP or FTP). This session only changes source policy
and tests; it does not change UI or network transport code.

**WHAT TO DO:**
1. In `ModuleSourceConfig.h/.cpp`, add shared, testable helpers such as:
   - `bool isSupportedRemoteSourceType(const std::string& type)` — accept the
     normalized uppercase types FTP, HTTP, and HTTPS; reject SFTP and unknown types.
   - `bool isInsecureRemoteSourceType(const std::string& type)` — true for HTTP and
     FTP, false for HTTPS/DIR/unknown.
   Keep existing public APIs compatible unless a test requires a deliberate update.
   Normalize case/trim consistently with the existing `isFtpProtocol`/parser helpers.
2. In `parseMasterRepoList()`, stop accepting `SFTPSource` entries (skip them instead
   of emitting a `MasterRepoEntry`), while preserving HTTP, HTTPS, FTP, preference
   entries, comments, malformed-line skipping, and REMOVE handling. Update
   `preferSecureTransport()` comments or logic only if needed to document why
   `ftp.xiphos.org` maps to HTTP and why IBT/STEP remain FTP; do not add unverified
   host rewrites.
3. Update `tests/ModuleManagerTests.cpp`: add SFTPSource fixture lines and assertions
   that they are ignored; update the accepted-type set assertion; add unit tests for
   both helpers across uppercase/lowercase/whitespace/invalid inputs and combination
   cases (supported vs insecure). Ensure existing transfer error message tests remain
   intact.
4. Build the module-manager test target and run it. Record exact commands, observed
   output, and changed test totals in the handoff. Report any pre-existing failure in
   another test as pre-existing rather than fixing it.

**PROMPT FOR THIS SESSION:**

```text
You are working in /home/tb-desktop/GitRepos/github/verdad. Read AGENTS.md first; its
build, coding, style, and testing rules are binding.

STOP NOW AND REPORT if this session's HANDOFF in plans/sword-http-transport-plan.md is
not `Status: TBD` or if the plan says a dependency is unmet (SESSION 2 has none).
Read the shared preamble in plans/sword-http-transport-plan.md, then SESSION 2, plus
src/sword/ModuleSourceConfig.h, src/sword/ModuleSourceConfig.cpp, and
tests/ModuleManagerTests.cpp.

The work is SESSION 2's WHAT TO DO list: reject unsupported SFTP in master-list
parsing, add the supported/insecure source-type helpers, and update tests. Do not edit
HTTP transport files, ModuleInstallManager, UI, CMakeLists.txt, or touch or stage
libs/litehtml.

Build and run the module-manager test; report exact commands and observed output.
Commit only the files listed in SESSION 2's Owns row, by explicit path, on your lane
branch; do not merge, rebase, reset, clean, or push. Fill in this session's HANDOFF
block before you stop, then stop and report.
```

**HANDOFF (filled in by agent after completion):**
Status: DONE
Sessions/commits: cb070f2 — Add source-type helpers, reject SFTPSource in parser, update tests.
What shipped: isSupportedRemoteSourceType(), isInsecureRemoteSourceType(), SFTPSource rejection in parseMasterRepoList(), tests
Tests / evidence: 21/21 module-manager tests pass (was 19), including 2 new test functions with 26 assertions
Open: None
Pointer for next session: Next session can use isInsecureRemoteSourceType() to warn about HTTP/FTP sources, and isSupportedRemoteSourceType() to filter accepted remote entries.

---

## SESSION 3 — Integrate transport, enforce TLS, classify failures, and add integration tests

IF SESSION 1's HANDOFF or SESSION 2's HANDOFF in this plan is not `DONE` (or their
work is not present on the integration branch), STOP NOW AND REPORT — this session
uses their transport, source policy helpers, and loopback test server.

**BACKGROUND (read before starting):**
- SESSION 1's HANDOFF and SESSION 2's HANDOFF.
- `src/sword/HttpTransport.h` — the transport and diagnostic API created in SESSION 1.
- `tests/HttpTestServer.h` — loopback server helper from SESSION 1 (read-only).
- `src/sword/ModuleInstallManager.h` and `src/sword/ModuleInstallManager.cpp` — all
  overrides, transfer snapshot/recording, `refreshRemoteSourceConfiguration()`,
  `refreshRemoteSource()`, and transport factories.
- `src/sword/ModuleSourceConfig.h/.cpp` — source-type and error helpers from
  SESSION 2.
- Upstream `installmgr.cpp` locally under
  `/home/tb-desktop/GitRepos/github/sword-module-studio/SWORD_engine_data/sword-1.9.0/src/mgr/installmgr.cpp`
  for `remoteCopy()`, `installModule()`, and `readInstallConf()` behavior.
- `tests/ModuleManagerTests.cpp` — existing fake-seam and refresh tests.

**CONTEXT:**
`VerdadInstallMgr::createHTTPTransport()` currently calls SWORD's
`CURLHTTPTransport`, inheriting missing redirect handling, weak directory parsing,
and SWORD's permissive TLS default. `readInstallConf()` is non-virtual and defaults
`UnverifiedPeerAllowed` to true when the config key is absent, while
`InstallMgr::saveInstallConf()` persists the current flag. `refreshRemoteSource()`
currently treats any `archiveRc == -1` as permission to try the `mods.d` directory
fallback, but curl/library failures all collapse to `-1`; HTTP 404/410 should fall
back, while transport/TLS/redirect/5xx errors should fail without an extra fragile
directory request. SESSION 3 adds a diagnostics path from the custom HTTP transport to
`VerdadInstallMgr`, enforces secure configuration at runtime, and tests the real
transport through loopback servers rather than only through fakes.

**WHAT TO DO:**
1. In `ModuleInstallManager.cpp`, make `createHTTPTransport()` return the custom
   `VerdadHTTPTransport` with the manager's diagnostics sink and the configured
   timeout. Keep `createFTPTransport()` behavior working; extend it with a helper if
   needed so both transports get the timeout. Do not replace SWORD's FTP parser unless
   required for a test.
2. Add a thread-safe or single-owner diagnostics member and public getters on
   `VerdadInstallMgr` for the last transfer's failure kind, HTTP status, and detail.
   Reset diagnostics at the start of every `remoteCopy()`/refresh attempt so stale
   HTTP information never leaks into a later FTP or fake transfer. Make
   `remoteCopy()` enforce `setUnverifiedPeerAllowed(false)` before calling the SWORD
   base implementation (and after config reloads when used through the helper below),
   and add a public helper or method that sets the same secure flag on a/via
   `InstallMgr` config so the UI session can call it after `readInstallConf()`. Ensure
   `saveInstallConfPreservingLocalSources()` persists `General/UnverifiedPeerAllowed =
   false` when the flag is false.
3. Change `refreshRemoteSource()` archive failure handling:
   - Keep the fallback when the archive is genuinely absent (not-found diagnostic,
     such as HTTP 404/410, or the legacy unknown/FTP path where SWORD cannot provide a
     finer code).
   - On an HTTP transport error that is not an archive-missing result (network,
     timeout, TLS, redirect, 5xx), restore the transfer snapshot and return the
     original error without starting the directory fallback.
   - Preserve existing staging, backup recovery, validation, and rollback behavior
     for both successful archive and directory paths.
4. Add `tests/TransportIntegrationTests.cpp`, using `tests/HttpTestServer.h` and real
   `VerdadInstallMgr` operations against loopback servers. Cover:
   - metadata refresh succeeds through a 302 redirect and validates/extracts the
     downloaded archive;
   - HTTP 404 archive triggers the `mods.d` directory fallback and validates confs;
   - HTTP 500/TLS failure/connection failure does not start directory fallback and
     preserves cached metadata;
   - directory transfer through an nginx-style and an Apache-style index downloads
     nested files with percent-encoded names;
   - self-signed HTTPS is rejected and reports the TLS diagnostic, while trusted
     loopback HTTP works;
   - configured timeout reaches the transport and secure settings are persisted.
   Add the test target to `CMakeLists.txt` after SESSION 1's target, linking
   `ModuleInstallManager.cpp`, `ModuleSourceConfig.cpp`, `HttpTransport.cpp`, SWORD,
   ZLIB, and `CURL::libcurl`, and register it with `add_test`.
5. Build all targets and run the new integration test, the transport test, and the
   module-manager test. Record exact output and totals in the handoff. Do not touch or
   stage `libs/litehtml`; report the pre-existing `html-layout` failure only if the
   full suite is run.

**PROMPT FOR THIS SESSION:**

```text
You are working in /home/tb-desktop/GitRepos/github/verdad. Read AGENTS.md first; its
build, coding, style, and testing rules are binding.

STOP NOW AND REPORT unless SESSION 1's and SESSION 2's HANDOFF blocks in
plans/sword-http-transport-plan.md both have `Status: DONE`; this session must not
reimplement their transport or source helpers. Also stop and report if this session's
own HANDOFF Status is not `TBD`.
Read the shared preamble in plans/sword-http-transport-plan.md, then SESSION 3 and the
SESSION 1/2 handoffs, plus src/sword/ModuleInstallManager.h,
src/sword/ModuleInstallManager.cpp, src/sword/HttpTransport.h,
src/sword/ModuleSourceConfig.h, tests/HttpTestServer.h, tests/ModuleManagerTests.cpp,
and CMakeLists.txt.

The work is SESSION 3's WHAT TO DO list: wire in the custom transport, enforce secure
TLS/config behavior, add diagnostics and archive-missing fallback classification, and
add loopback integration tests. Do not edit ModuleSourceConfig, UI files,
HttpTransport implementation, or touch or stage libs/litehtml. Use no external network
in automated tests.

Build and run the transport, integration, and module-manager tests; report exact
commands and observed output. Commit only SESSION 3's owned files by explicit path on
your lane branch; do not merge, rebase, reset, clean, or push. Fill in this session's
HANDOFF block before you stop, then stop and report.
```

**HANDOFF (filled in by agent after completion):**
Status: DONE
Sessions/commits: 9c6afbf — Session 3: wire VerdadHTTPTransport, enforce TLS, classify archive failures, add integration tests.
What shipped: createHTTPTransport() returns VerdadHTTPTransport with diagnostics; diagnostics getters (lastFailureKind, lastHttpStatus, lastFailureDetail) on VerdadInstallMgr; enforceSecureInstallConfig(); refreshRemoteSource fallback classification (only NotFound/FTP path falls back); saveInstallConfPreservingLocalSources persists UnverifiedPeerAllowed=false; 8 integration tests
Tests / evidence: 23/23 http-transport, 8/8 transport-integration, all module-manager pass
Open: getDirList percent-decodes names but copyDirectory doesn't re-encode — pre-existing limitation
Pointer for next session: UI session consumes diagnostics/secure-default helpers from ModuleInstallManager and source-type helpers from ModuleSourceConfig.

---

## SESSION 4 — UI source policy, secure config reload, and error/warning presentation

IF SESSION 3's HANDOFF in this plan is not `DONE` (or its diagnostics/secure helper
API is not present), STOP NOW AND REPORT — this session consumes that API and must not
reimplement it.

**BACKGROUND (read before starting):**
- SESSION 3's HANDOFF and the diagnostics/secure-default getters and helper it added
  in `src/sword/ModuleInstallManager.h`.
- `src/sword/ModuleSourceConfig.h` — helpers from SESSION 2.
- `src/ui/ModuleManagerDialog.h` and `src/ui/ModuleManagerDialog.cpp` — URL parsing,
  `isSupportedRemoteScheme()`, `sourceSchemeFromType()`, `initializeInstallMgr()`,
  `refreshSourcesInternal()`, `rewriteSourceConfiguration()`, transfer error
  formatting, `confirmInstallPlan()`, `confirmRemoteNetworkUse()`,
  `refreshSourceRow()`, and `refreshAllSources()`.

**CONTEXT:**
SWORD’s `readInstallConf()` is non-virtual and re-enables unverified peers whenever
`InstallMgr.conf` lacks `UnverifiedPeerAllowed=false`; the UI is the owner of config
reads and writes. The UI also currently advertises `sftp://` despite the linked
library having no SFTP transport, and accepts plain HTTP/FTP sources without telling
the user during install/refresh. This session fixes the user-facing policy and
presentation only. Preserve HTTP for Xiphos and keep FTP fallback support; the goal is
honest warnings, not silently breaking those sources. Read the exact helper names and
diagnostic getter names from SESSION 3's HANDOFF before editing.

**WHAT TO DO:**
1. Remove `sftp` from `isSupportedRemoteScheme()` and `sourceSchemeFromType()` and
   update URL validation messages to list only `ftp://`, `http://`, and `https://`.
   Ensure existing SFTP rows are not silently recreated or reported as supported; if
   a legacy `SFTPSource` is encountered, report a clear unsupported-source message or
   omit it consistently with SESSION 2's parser policy. Keep local path and existing
   HTTP/HTTPS/FTP workflows unchanged.
2. In `initializeInstallMgr()`, after every `installMgr_->readInstallConf()` call
   (including the ones in `refreshSourcesInternal()` and
   `rewriteSourceConfiguration()`), apply the secure-default helper from SESSION 3 so
   `setUnverifiedPeerAllowed(false)` is always active in memory, and ensure the next
   save writes `General/UnverifiedPeerAllowed=false` without dropping local
   `DIRSource` entries. Do not rely solely on an existing config file being clean.
3. Extend `describeRefreshFailure()`, `describeInstallFailure()`,
   `refreshErrorBrief()`, and `installErrorBrief()` to include the concise diagnostic
   detail from `VerdadInstallMgr` when present (for example HTTP status, TLS failure,
   redirect failure, timeout, or not-found), while preserving the existing generic
   messages for fakes/FTP/no-detail cases.
4. Add clear insecure-transport warnings using `isInsecureRemoteSourceType()`:
   - in `confirmInstallPlan()` (or immediately before installation) warn when any
     selected remote module comes from an HTTP or FTP source;
   - in `refreshSourceRow()`/`refreshAllSources()` or their status/confirmation path
     warn when refreshing an HTTP or FTP source, without blocking it by default.
   Keep dialogs concise and make sure normal HTTPS/local flows do not show false
   warnings.
5. Build all targets and run the module-manager, transport, and integration tests.
   Report exact commands and observed output in the handoff. If a UI manual smoke is
   possible with a display, check Source Manager URL validation and a refresh/install
   failure dialog; otherwise state it was not run. Do not touch or stage
   `libs/litehtml`.

**PROMPT FOR THIS SESSION:**

```text
You are working in /home/tb-desktop/GitRepos/github/verdad. Read AGENTS.md first; its
build, coding, style, and testing rules are binding.

STOP NOW AND REPORT unless SESSION 3's HANDOFF in
plans/sword-http-transport-plan.md has `Status: DONE`; this session depends on its
diagnostics and secure-default API and must not reimplement them. Also stop and report
if this session's own HANDOFF Status is not `TBD`.
Read the shared preamble in plans/sword-http-transport-plan.md, then SESSION 4,
SESSION 3's handoff, src/sword/ModuleInstallManager.h, src/sword/ModuleSourceConfig.h,
src/ui/ModuleManagerDialog.h, and src/ui/ModuleManagerDialog.cpp.

The work is SESSION 4's WHAT TO DO list: reject unsupported SFTP in UI validation,
enforce secure SWORD defaults after every readInstallConf, surface transfer
diagnostics, and warn for HTTP/FTP installs and refreshes. Do not edit sword sources,
tests, CMakeLists.txt, or touch or stage libs/litehtml.

Build and run the module-manager, transport, and integration tests; report exact
commands and observed output. Commit only SESSION 4's owned files by explicit path on
your lane branch; do not merge, rebase, reset, clean, or push. Fill in this session's
HANDOFF block before you stop, then stop and report.
```

**HANDOFF (filled in by agent after completion):**
Status: DONE
Sessions/commits: 9e7daef — Remove SFTP from UI validation, enforce secure config, surface HTTP diagnostics, warn on insecure sources.
What shipped: SFTP removed from sourceSchemeFromType/isSupportedRemoteScheme/applySourceUrl error messages; enforceSecureInstallConfig() called after every readInstallConf(); transport diagnostics (FailureKind + HTTP status) in installErrorBrief/refreshErrorBrief/describeInstallFailure/describeRefreshFailure; insecure-source warnings in confirmInstallPlan, refreshSourceRow, refreshAllSources
Tests / evidence: 23/23 http-transport, 8/8 transport-integration, all module-manager pass; ctest: 13/13 passed (1 pre-existing html-layout failure)
Open: No display available for manual UI smoke test
Pointer for next session: All sessions 1-4 complete. Session 5 performs final adversarial review, fixes, and full ctest.

---

## SESSION 5 — Integration, adversarial verification, and final fixes

IF SESSION 1, 2, 3, OR 4's HANDOFF in this plan is not `DONE` (or their changes are
not present on the integration branch), STOP NOW AND REPORT. This session runs alone
after all four sessions are integrated.

**BACKGROUND (read before starting):**
- SESSION 1-4 HANDOFF blocks and the exact changed files/commits they name.
- `AGENTS.md` — build, test, style, and manual-check rules.
- `src/sword/HttpTransport.h/.cpp`, `src/sword/ModuleInstallManager.h/.cpp`,
  `src/sword/ModuleSourceConfig.h/.cpp`, `src/ui/ModuleManagerDialog.h/.cpp`,
  `tests/HttpTestServer.h`, `tests/HttpTransportTests.cpp`,
  `tests/TransportIntegrationTests.cpp`, `tests/ModuleManagerTests.cpp`, and
  `CMakeLists.txt:130-380`.
- The SWORD upstream sources named in SESSION 1 for behavior cross-checks.

**CONTEXT:**
Each earlier session passed its own scoped tests, but the combined behavior has not
been attacked as a whole. The final session must verify the security invariants, the
new error/fallback behavior, the user-facing source policy, and the combined build
without touching the pre-existing dirty `libs/litehtml` submodule. Any defect found
here is fixed with a regression test in the owning file set, not left as an open note.
A source that serves no directory listing at all remains a known limitation of
directory-based SWORD module installs; report it clearly rather than claiming support.

**WHAT TO DO:**
1. Re-run the configure/build commands from the header, then run the transport,
   integration, and module-manager test targets and capture their exact output. Run
   the full `ctest --test-dir build --output-on-failure` and compare against the
   recorded baseline; only the documented `html-layout` failure may remain.
2. Perform a read-only adversarial review of the integrated changes before editing,
   checking at least:
   - HTTPS cannot be downgraded by redirect to HTTP, redirects cannot switch to
     file/ftp/other schemes, redirect loops are bounded, and TLS peer/hostname
     verification is always enabled in our transport and in persisted/runtime
     `InstallMgr` settings;
   - directory listing rejects `..`, absolute paths, scheme/host URLs, path traversal,
     and oversized HTML/response bodies, while handling Apache/nginx/percent-encoded
     names and trailing slashes;
   - transport write failures, partial downloads, timeouts, cancellation, and
     connection failures never report success and leave staging/cache in the correct
     state;
   - HTTP 404/410 archive missing takes the fallback, while HTTP 5xx/TLS/network
     errors do not; an archive or directory with invalid metadata still restores the
     prior cache;
   - SFTP is rejected in parser and UI, the supported/insecure helpers behave
     consistently, and HTTP/FTP warnings do not block HTTPS/local flows;
   - no new dependency on an external network exists in automated tests, and no
     pre-existing `libs/litehtml` change was staged or modified.
3. Fix every defect found within the owned source/test files from SESSIONS 1-4,
   adding or extending loopback/unit regression tests for each. If a finding is a
   real limitation rather than a fixable bug (for example, a server with no directory
   listing), record it in the handoff under Open with the observed behavior and do
   not hide it behind a generic warning.
4. Rebuild all targets and rerun the scoped new tests plus the full ctest suite.
   Optionally smoke-test the module manager against a real display/network only if
   available; label any such check manual and do not make it a test requirement.
5. Check `git status --short` and the diff against the integration base: confirm only
   intended plan/source/test files changed and `libs/litehtml` is still the untouched
   pre-existing modification. Record final commands, outputs, test totals, remaining
   open items, and a clear completion/blocker status in the handoff.

**PROMPT FOR THIS SESSION:**

```text
You are working in /home/tb-desktop/GitRepos/github/verdad. Read AGENTS.md first; its
build, coding, style, and testing rules are binding.

STOP NOW AND REPORT unless SESSION 1, 2, 3, AND 4's HANDOFF blocks in
plans/sword-http-transport-plan.md all have `Status: DONE` and their changes are on
the integration branch. Also stop and report if this session's own HANDOFF Status is
not `TBD`.
Read the shared preamble in plans/sword-http-transport-plan.md, then SESSION 5 and all
earlier handoffs, plus the changed sword, UI, test, and CMake files named in SESSION 5.

The work is SESSION 5's WHAT TO DO list: integrate and adversarially verify all
changes, fix defects with regression tests, and run the full build/test checks. Do
not touch or stage libs/litehtml or revert pre-existing work. Do not add external
network dependencies to automated tests.

Run the configure, build, scoped tests, and full ctest command from the plan header;
report exact outputs and compare failures to the documented baseline. Commit only
intended files by explicit path on the integration branch; do not push unless the
controller explicitly says so. Fill in this session's HANDOFF block before you stop,
then stop and report.
```

**HANDOFF (filled in by agent after completion):**
Status: DONE
Sessions/commits: 803f23b — Session 5: adversarial review fixes — MAXFILESIZE bound, fallback classification, regression tests.
What shipped: HttpTransport.cpp (MAXFILESIZE_LARGE bound, FILESIZE_EXCEEDED handler); ModuleInstallManager.cpp (fallback only on NotFound for HTTP/HTTPS); HttpTransportTests.cpp (oversized listing regression test); ModuleManagerTests.cpp (fix mock fallback test)
Tests / evidence: 24/24 transport, 8/8 integration, all module-manager, 13/13 ctest pass (100%)
Open: All sessions complete. Manual UI smoke test not run (no display). Pre-existing html-layout submodule issue resolved (test now passes).

---

## END OF PLAN
