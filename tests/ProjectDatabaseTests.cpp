#include "project/Digest.h"
#include "project/GreekSource.h"
#include "project/Json.h"
#include "project/ProjectDatabase.h"
#include "project/ProjectRecord.h"
#include "project/UnicodeText.h"
#include "project/VerseState.h"

#include <sqlite3.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace verdad;
using AddResult = ProjectDatabase::AddResult;

constexpr int kVerse = 41004003;  // Mark 4:3
const std::string kGreek = "tr1894:11111111";

int failures = 0;

void expect(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

// --- JSON, text, and IDs ---------------------------------------------------

std::string reparsed(const std::string& text) {
    Json json;
    std::string error;
    return Json::parse(text, json, error) ? json.dump() : "error";
}

void testJson() {
    expect(reparsed(" {\"b\": [1, 2.5, null], \"a\": true} ") ==
               "{\"a\":true,\"b\":[1,2.5,null]}", "members are sorted");
    expect(reparsed("\"\\u00e9\\ud83d\\ude00\\n\"") == "\"\xC3\xA9\xF0\x9F\x98\x80\\n\"",
           "escapes are decoded");
    expect(reparsed("2.0") == "2.0", "a real number stays one");
    for (const char* bad : {"", "[1,]", "{\"a\":1,\"a\":2}", "01", "1.", "\"\\ud800\"",
                            "\"\t\"", "[1] 2", "1e999", "99999999999999999999", "tru",
                            "\"\xFF\"", "\"\xC0\x80\""}) {
        expect(reparsed(bad) == "error", std::string("not JSON: ") + bad);
    }
    expect(reparsed(std::string(1000, '[') + std::string(1000, ']')) == "error",
           "deep nesting is refused");
}

void testText() {
    expect(normalizeNfc("n\xCC\x83") == "\xC3\xB1", "n + tilde is one character");
    expect(normalizeNfc("g\xCC\x83") == "g\xCC\x83", "g + tilde has no single character");
    expect(normalizeNfc("a\xCC\x81\xCC\xA3") == "\xE1\xBA\xA1\xCC\x81",
           "accents are put in order");
    expect(normalizeNfc("\xE1\xBD\xB1") == "\xCE\xAC", "Greek oxia becomes tonos");
    expect(normalizeNfc("\xE1\x84\x92\xE1\x85\xA1\xE1\x86\xAB") == "\xED\x95\x9C",
           "Korean syllables are joined");
    expect(normalizeNfc("\xFF") == "\xFF", "invalid text is left alone");

    expect(foldLetters("Ñe'ẽ G\xCC\x83 Mbo'ehára") == "ne'e g mbo'ehara",
           "letters without accents: " + foldLetters("Ñe'ẽ G\xCC\x83 Mbo'ehára"));
    expect(foldLetters("Ἀγάπης") == "αγαπησ" && foldLetters("ᾧ") == "ω", "Greek without accents");
    expect(foldLetters("\xFF") == "\xFF", "invalid text isn't changed");
}

void testDigest() {
    expect(sha1Hex("abc") == "a9993e364706816aba3e25717850c26c9cd0d89d", "SHA-1");
    expect(sha1Hex(std::string(119, 'a')) == "ee971065aaa017e0632a8ca6c77bb3bf8b1dfc56",
           "SHA-1 over a block boundary");
    // Existing drafts depend on these never changing.
    expect(runRecordId("mk04-1") == "c5ccc24f-74d7-557e-890a-d7bf1e87058e", "run ID");
    expect(draftRecordId("mk04-1", kVerse) == "5e88ce91-90e1-5cd4-a279-d53a9e94bf10",
           "draft ID");
    expect(isUuid(randomUuid()) && randomUuid() != randomUuid(), "random IDs");
    expect(!isUuid("C5CCC24F-74D7-557E-890A-D7BF1E87058E"), "upper-case IDs are refused");
}

// --- Building records ------------------------------------------------------

Json object(std::vector<std::pair<std::string, Json>> members) {
    Json out = Json::object();
    for (auto& member : members) out.set(member.first, std::move(member.second));
    return out;
}

ProjectRecord run(const std::string& name = "r1") {
    return makeRun(name, "lead", object({{"model", "test-model"}}));
}

ProjectRecord draft(const std::string& text, const std::string& runName = "r1",
                    const std::vector<std::string>& answers = {}, int verse = kVerse) {
    return makeDraft(runName, verse, text, kGreek, answers);
}

ProjectRecord decide(const std::string& who, const std::string& action,
                     const ProjectRecord& about, std::vector<std::string> replaces = {}) {
    return makeRecord(RecordKind::Review, about.verse, who,
                      object({{"action", action}, {"about", about.id}}),
                      std::move(replaces));
}

ProjectRecord edit(const std::string& who, const ProjectRecord& about, const std::string& text,
                   std::vector<std::string> replaces = {}, const std::string& source = kGreek) {
    return makeRecord(RecordKind::Review, about.verse, who,
                      object({{"action", "edit"}, {"about", about.id}, {"text", text},
                              {"source", source}}),
                      std::move(replaces));
}

ProjectRecord settle(const std::string& who, const ProjectRecord& about,
                     std::vector<std::string> replaces) {
    return makeRecord(RecordKind::Settle, about.verse, who,
                      object({{"about", about.id}, {"reason", "clearer"}}),
                      std::move(replaces));
}

ProjectRecord failedCheck(const ProjectRecord& about, std::vector<std::string> replaces = {},
                          const std::string& result = "fail") {
    return makeRecord(RecordKind::Check, about.verse, "run:checks",
                      object({{"about", about.id}, {"check", "tr"}, {"version", "1"},
                              {"result", result}, {"important", true}}),
                      std::move(replaces));
}

ProjectRecord policy(int reviewers, int flagged, std::vector<std::string> replaces = {}) {
    return makeRecord(RecordKind::Policy, 0, "lead",
                      object({{"reviewers", reviewers}, {"reviewers_flagged", flagged}}),
                      std::move(replaces));
}

// --- The state of a verse --------------------------------------------------

void expectState(std::vector<ProjectRecord> records, const std::string& expected,
                 const std::string& message, const std::string& source = kGreek) {
    const VerseResult result = evaluateVerse(records, ReviewPolicy(), source);
    expect(verseStateName(result.state) == expected,
           message + " -> " + verseStateName(result.state) + " (expected " + expected + ")");
    expect((result.state == VerseState::Approved) == !result.text.empty(),
           message + ": only an approved verse has wording");
    std::reverse(records.begin(), records.end());
    expect(evaluateVerse(records, ReviewPolicy(), source) == result,
           message + ": the order of records must not matter");
}

void testStates() {
    const auto d1 = draft("one");
    const auto d2 = draft("two", "r2");
    const auto acceptA = decide("ana", "accept", d1);
    const auto flagA = decide("ana", "flag", d1);
    const auto rejectA = decide("ana", "reject", d1);
    const auto editB = edit("ben", d1, "three");

    expectState({}, "no_draft", "nothing yet");
    expectState({d1, d2}, "to_review", "two drafts");
    expectState({d1, acceptA}, "approved", "one accepts");
    expectState({d1, editB}, "approved", "one edits");
    expect(evaluateVerse({d1, editB}, ReviewPolicy(), kGreek).text == "three",
           "the edited wording is approved");

    // Disagreement.
    expectState({d1, acceptA, editB}, "to_settle", "two different wordings");
    expectState({d1, acceptA, editB, settle("lead", d1, {acceptA.id, editB.id})},
                "approved", "settled");
    expectState({d1, acceptA, editB, settle("lead", d1, {acceptA.id, editB.id}),
                 edit("eva", d1, "late")},
                "to_settle", "a review that arrives after settling");
    expectState({d1, d2, acceptA, edit("ben", d2, "one")}, "approved",
                "the same wording reached in two ways");
    // Records made by other programs may not have normalized text.
    auto unnormalized = edit("ben", d1, "x");
    unnormalized.body.set("text", "n\xCC\x83");
    expectState({d1, edit("ana", d1, "\xC3\xB1"), unnormalized}, "approved",
                "the same wording in two Unicode forms");
    expectState({d1, acceptA, edit("ana", d1, "better", {acceptA.id})}, "approved",
                "a changed mind");
    expectState({d1, acceptA, edit("ana", d1, "better")}, "to_settle",
                "one person, two computers, two wordings");
    expectState({d1, acceptA, rejectA}, "to_settle",
                "one person accepts and rejects on two computers");
    expectState({d1, editB, decide("ana", "accept", editB)}, "approved",
                "accepting another person's edit");

    // Flags and rejections.
    expectState({d1, flagA}, "second_review", "one flag");
    expectState({d1, flagA, decide("ben", "accept", d1)}, "to_settle",
                "a flag and an acceptance");
    expectState({d1, rejectA}, "redraft", "rejected");
    expectState({d1, rejectA, draft("new", "r3", {rejectA.id})}, "to_review",
                "a new draft answers the rejection");
    expectState({d1, rejectA, decide("ben", "accept", d1)}, "to_settle",
                "one rejects and one accepts");
    expectState({d1, rejectA, decide("ben", "reject", d1)}, "redraft", "both reject");

    // One of two drafts is rejected.
    const auto rejectOther = decide("ana", "reject", d2);
    expectState({d1, d2, rejectA}, "to_review", "another draft is left");
    expectState({d1, d2, rejectA, rejectOther}, "redraft", "no draft is left");
    expectState({d1, d2, rejectA, decide("ben", "reject", d2)}, "redraft",
                "two people reject one each");
    expectState({d1, draft("one", "r2"), rejectA}, "redraft", "both drafts say the same");
    expectState({d1, d2, rejectOther, decide("ben", "accept", d1)}, "approved",
                "rejecting one draft and accepting the other go together");
    expectState({d1, d2, rejectOther, decide("ben", "flag", d1)}, "second_review",
                "a question about the draft that is left");
    expectState({d1, d2, rejectA, editB}, "to_settle", "an edit of the rejected draft");
    expectState({d1, d2, rejectA, edit("ben", d2, "one")}, "to_settle",
                "the rejected wording, reached another way");
    const auto d3 = draft("new", "r3", {rejectA.id});
    expectState({d1, rejectA, d3, decide("ana", "reject", d3)}, "redraft",
                "an answered rejection isn't forgotten");
    const auto accepted = decide("ana", "accept", d1, {rejectA.id});
    expectState({d1, d2, rejectA, accepted, decide("ana", "reject", d2, {accepted.id})},
                "to_review", "a rejection that was taken back");
    auto everything = rejectA;
    everything.body = object({{"action", "reject"}});
    expectState({d1, d2, everything}, "redraft", "a rejection of the whole verse");

    // Failed checks.
    const auto check = failedCheck(d1);
    expectState({d1, check, acceptA}, "second_review", "a failed check needs two people");
    expectState({d1, check, acceptA, decide("ben", "accept", d1)}, "approved",
                "a failed check and two people");
    expectState({d1, check, editB}, "second_review", "an edit of a draft that failed");
    expectState({d1, check, editB, edit("ben", editB, "four", {editB.id})}, "second_review",
                "an edit of an edit of a draft that failed");
    expectState({d1, d2, check, edit("ben", d2, "one")}, "second_review",
                "the wording that failed, reached another way");
    expectState({d1, check, acceptA, editB, settle("lead", d1, {acceptA.id, editB.id})},
                "approved", "a final decision is enough after a failed check");
    expectState({d1, check, failedCheck(d1, {check.id}, "pass"), acceptA}, "approved",
                "a check that passes when repeated");

    // Changes to the Greek.
    const std::string corrected = "tr1894:22222222";
    expectState({d1, acceptA}, "recheck", "the Greek changed", corrected);
    expectState({d1, acceptA}, "approved", "the Greek isn't available", "");
    auto confirmed = decide("ana", "accept", d1, {acceptA.id});
    confirmed.body.set("source", corrected);
    expectState({d1, acceptA, confirmed}, "approved",
                "confirmed against the corrected Greek", corrected);

    ReviewPolicy strict;
    strict.reviewers = 2;
    expect(evaluateVerse({d1, acceptA}, strict, kGreek).state == VerseState::SecondReview,
           "a project can ask for two reviewers everywhere");
    auto countOf = [&](const std::vector<ProjectRecord>& records, const ReviewPolicy& wanted) {
        const ApprovalCount count = countApprovals(records, wanted);
        return std::to_string(count.given) + "/" + std::to_string(count.needed);
    };
    expect(countOf({d1, acceptA}, strict) == "1/2" && countOf({d1, acceptA}, {}) == "1/1" &&
               countOf({d1, check, acceptA}, {}) == "1/2",
           "how many approvals there are, and how many are needed");
    expect(countOf({d1, flagA, rejectOther}, strict) == "0/2" &&
               countOf({d1, acceptA, edit("ana", d1, "better", {acceptA.id})}, strict) == "1/2",
           "questions, rejections and replaced decisions don't count");
    const auto first = policy(1, 3);
    const auto second = policy(2, 2);
    for (const auto& both : {std::vector<ProjectRecord>{first, second},
                             std::vector<ProjectRecord>{second, first}}) {
        const ReviewPolicy combined = combinedPolicy(both);
        expect(combined.reviewers == 2 && combined.reviewersFlagged == 3,
               "the stricter of two settings applies");
    }
}

// --- The database ----------------------------------------------------------

std::unique_ptr<ProjectDatabase> newProject() {
    auto project = std::make_unique<ProjectDatabase>();
    expect(project->create(":memory:", "Test", "gn"), "create: " + project->lastError());
    project->setSource("1", [](int) { return kGreek; });
    return project;
}

void expectAdd(ProjectDatabase& project, const ProjectRecord& record, AddResult expected,
               const std::string& message) {
    const AddResult result = project.add(record);
    expect(result == expected,
           message + (result == AddResult::Added ? "" : ": " + project.lastError()));
}

void testAdding() {
    auto project = newProject();
    const auto d1 = draft("one");
    expectAdd(*project, d1, AddResult::MissingReference, "a draft needs its run");
    expectAdd(*project, run(), AddResult::Added, "add a run");
    expectAdd(*project, d1, AddResult::Added, "add a draft");
    expectAdd(*project, d1, AddResult::AlreadyHere, "add a draft again");
    expect(project->verseResult(kVerse).state == VerseState::ToReview, "saved state");

    auto changed = d1;
    changed.body.set("text", "other");
    expectAdd(*project, changed, AddResult::Refused, "the same ID with other contents");

    const auto accepted = decide("ana", "accept", d1);
    expectAdd(*project, accepted, AddResult::Added, "add a review");
    expect(project->verseResult(kVerse) == (VerseResult{VerseState::Approved, "one"}),
           "approved wording is saved");
    ProjectRecord read;
    expect(project->find(accepted.id, read) && read == accepted, "a record reads back the same");

    expectAdd(*project, edit("ben", d1, "x", {accepted.id}), AddResult::Refused,
              "a reviewer can't replace another's review");
    expectAdd(*project, decide("ben", "accept", draft("zzz", "r9")), AddResult::MissingReference,
              "a review of a missing draft");
    const auto flag = decide("ben", "flag", d1);
    expectAdd(*project, flag, AddResult::Added, "add a flag");
    expectAdd(*project, decide("eva", "accept", flag), AddResult::Refused, "a flag has no wording");
    expectAdd(*project, draft("two", "r1", {}, kVerse), AddResult::Refused,
              "one run can't give two drafts of a verse");
    expectAdd(*project, run("r2"), AddResult::Added, "add another run");
    expectAdd(*project, draft("two", "r2", {flag.id}), AddResult::Refused,
              "a flag isn't a rejection");
    expectAdd(*project, settle("lead", d1, {accepted.id, flag.id}), AddResult::Added, "settle");
    expect(project->verseResult(kVerse).state == VerseState::Approved, "settled state");
    expect(project->recordsForVerse(kVerse).size() == 4, "every record is kept");

    const auto otherVerse = draft("one", "r1", {}, kVerse + 1);
    expectAdd(*project, otherVerse, AddResult::Added, "a draft of the next verse");
    auto wrongVerse = decide("ana", "accept", otherVerse);
    wrongVerse.verse = kVerse;
    expectAdd(*project, wrongVerse, AddResult::Refused, "a review of another verse's draft");

    // Settings.
    const auto strict = policy(2, 3);
    expectAdd(*project, strict, AddResult::Added, "add settings");
    expectAdd(*project, decide("ana", "accept", otherVerse), AddResult::Added, "review verse 4");
    expect(project->verseResult(kVerse + 1).state == VerseState::SecondReview,
           "new settings apply");
    expectAdd(*project, policy(1, 2, {strict.id}), AddResult::Added, "replace settings");
    expect(project->verseResult(kVerse + 1).state == VerseState::Approved,
           "changed settings update every verse");
    expect(project->liveRecords(RecordKind::Policy).size() == 1, "one set of settings counts");
    expect(project->verseResults(41000000, 41999999).size() == 2, "results for a book");
}

void testValidation() {
    auto refused = [](ProjectRecord record, const std::string& message) {
        std::string error;
        expect(!validateRecord(record, error) && !error.empty(), message);
    };
    const auto d1 = draft("one");
    std::string error;
    expect(validateRecord(d1, error), "a draft is valid: " + error);

    auto record = d1;
    record.author = "ana";
    refused(record, "a person can't be the author of a draft");
    record = d1;
    record.id = randomUuid();
    refused(record, "a draft's ID comes from its run and verse");
    record = decide("run:r1", "accept", d1);
    refused(record, "a run can't approve anything");
    record = decide("ana", "accept", d1);
    record.verse = 41000003;
    refused(record, "chapter 0 isn't a verse");
    record.verse = 0;
    refused(record, "a review needs a verse");
    refused(decide("ana", "approve", d1), "an unknown action");
    refused(decide(" ", "accept", d1), "a blank author");
    refused(edit("ana", d1, " \n"), "blank wording");
    refused(decide("ana", "edit", d1), "an edit without wording");
    refused(edit("ana", d1, "x", {"not-an-id"}), "a bad ID in replaces");
    refused(policy(0, 2), "no reviewers at all");

    auto term = [](const std::string& strong) {
        return makeRecord(RecordKind::Term, 0, "lead",
                          object({{"strong", strong}, {"wording", "x"},
                                  {"status", "approved"}}));
    };
    expect(validateRecord(term("G2316"), error), "a glossary entry is valid: " + error);
    refused(term("2316"), "a Strong's number needs its letter");
    auto removed = term("G2316");
    removed.body.set("status", "removed");
    expect(validateRecord(removed, error), "a word can be taken out: " + error);
    removed.body.set("status", "forgotten");
    refused(removed, "an unknown status");
    auto person = [](const std::string& date) {
        return makeRecord(RecordKind::Person, 0, "lead",
                          object({{"person", "ana"}, {"name", "Ana"}, {"waiver_date", date}}));
    };
    expect(validateRecord(person("2027-01-31"), error), "a person is valid: " + error);
    refused(person("January"), "a bad date");
    auto assign = [](Json range) {
        return makeRecord(RecordKind::Assign, 0, "lead",
                          object({{"person", "ana"}, {"verses", Json::array({std::move(range)})}}));
    };
    expect(validateRecord(assign(Json::array({kVerse, kVerse + 5})), error),
           "an assignment is valid: " + error);
    refused(assign(Json::array({kVerse + 5, kVerse})), "verses in the wrong order");
}

void testFiles(const std::filesystem::path& directory) {
    const auto path = directory / std::filesystem::u8path("Mois\xC3\xA9s.vtp");
    const auto d1 = draft("g\xCC\x83");
    {
        ProjectDatabase project;
        expect(!project.open(path), "a missing file can't be opened");
        expect(!std::filesystem::exists(path), "opening doesn't create a file");
        expect(project.create(path, "Mark", "gn"), "create: " + project.lastError());
        expectAdd(project, run(), AddResult::Added, "add a run");
        expectAdd(project, d1, AddResult::Added, "add a draft");
        expect(!project.create(path, "Again", "gn"), "an existing file isn't replaced");
    }
    {
        ProjectDatabase project;
        expect(project.open(path), "open: " + project.lastError());
        expect(project.name() == "Mark" && project.language() == "gn", "name and language");
        expect(project.recordsForVerse(kVerse) == std::vector<ProjectRecord>{d1},
               "records are still there");
    }

    sqlite3* db = nullptr;
    auto sql = [&](const char* text) {
        return sqlite3_exec(db, text, nullptr, nullptr, nullptr) == SQLITE_OK;
    };
    sqlite3_open(path.u8string().c_str(), &db);
    expect(!sql("UPDATE records SET author = 'x'"), "records can't be changed");
    expect(!sql("DELETE FROM records"), "records can't be deleted");
    expect(sql("UPDATE verse_state SET state = 'approved'; "
               "UPDATE project SET value = '0' WHERE key = 'rules'"), "simulate older rules");
    sqlite3_close(db);
    {
        ProjectDatabase project;
        expect(project.open(path), "reopen: " + project.lastError());
        expect(project.verseResult(kVerse).state == VerseState::ToReview,
               "states from older rules are worked out again");
    }

    sqlite3_open(path.u8string().c_str(), &db);
    sql("PRAGMA user_version = 99");
    sqlite3_close(db);
    ProjectDatabase project;
    expect(!project.open(path) && project.lastError().find("another version") != std::string::npos,
           "a project of another version isn't opened");

    const auto other = directory / "other.db";
    sqlite3_open(other.u8string().c_str(), &db);
    sql("CREATE TABLE tags(name TEXT)");
    sqlite3_close(db);
    expect(!project.open(other), "another database isn't opened as a project");
    std::ofstream(directory / "text.vtp") << "This is just some text, not a database.";
    expect(!project.open(directory / "text.vtp"), "a text file isn't opened as a project");
}

void testExchange() {
    auto project = newProject();
    const auto r1 = run();
    const auto d1 = draft("one");
    const auto a1 = decide("ana", "accept", d1);
    for (const auto& record : {r1, d1, a1}) project->add(record);
    std::ostringstream exported;
    expect(project->exportRecords(exported), "export: " + project->lastError());
    const std::string text = exported.str();

    auto copy = newProject();
    std::istringstream trial(text);
    auto result = copy->importRecords(trial, "file", true);
    expect(result.ok && result.added == 3 && result.addedByAuthor["ana"] == 1,
           "a trial import counts: " + result.error);
    expect(copy->lastPosition() == 0, "a trial import changes nothing");
    std::istringstream real(text);
    result = copy->importRecords(real, "file", false);
    expect(result.ok && result.added == 3, "import: " + result.error);
    expect(copy->verseResult(kVerse) == project->verseResult(kVerse), "the copy agrees");
    std::istringstream again(text);
    result = copy->importRecords(again, "file", false);
    expect(result.ok && result.added == 0 && result.alreadyHere == 3, "import again");
    std::ostringstream second;
    copy->exportRecords(second);
    expect(second.str() == text, "a copy exports the same file");

    // Lines in the wrong order, Windows line endings, and a byte order mark.
    std::istringstream shuffled("\xEF\xBB\xBF" + recordToJson(a1).dump() + "\r\n\r\n" +
                                recordToJson(d1).dump() + "\r\n" +
                                recordToJson(r1).dump() + "\r\n");
    auto third = newProject();
    result = third->importRecords(shuffled, "file", false);
    expect(result.ok && result.added == 3, "any order works: " + result.error);

    // One bad line means nothing is added.
    auto refuses = [&](const std::string& lines, const std::string& reason) {
        auto empty = newProject();
        std::istringstream in(lines);
        const auto bad = empty->importRecords(in, "file", false);
        expect(!bad.ok && bad.added == 0 && empty->lastPosition() == 0 &&
                   bad.error.find(reason) != std::string::npos,
               "refused because of \"" + reason + "\": " + bad.error);
    };
    const std::string good = recordToJson(r1).dump() + "\n";
    refuses(good + "{not json}\n", "Line 2");
    refuses(good + recordToJson(a1).dump() + "\n", "doesn't have");
    Json future = recordToJson(d1);
    future.set("kind", "video");
    refuses(good + future.dump(), "newer version");
    future = recordToJson(d1);
    future.set("signature", "x");
    refuses(good + future.dump(), "newer version");
    auto conflicting = d1;
    conflicting.body.set("text", "other");
    refuses(good + recordToJson(d1).dump() + "\n" + recordToJson(conflicting).dump(),
            "different record");

    expect(project->setPeerPosition("server", {5, 2}) &&
               project->setPeerPosition("server", {3, 4}),
           "save a position");
    expect(project->peerPosition("server").received == 5 &&
               project->peerPosition("server").sent == 4,
           "positions never move backwards");
}

void testGreek(const std::filesystem::path& directory) {
    const auto path = directory / "greek.sqlite3";
    auto write = [&](const std::string& text, const std::string& version) {
        std::filesystem::remove(path);
        sqlite3* db = nullptr;
        sqlite3_open(path.u8string().c_str(), &db);
        const std::string sql =
            "CREATE TABLE metadata(key TEXT PRIMARY KEY, value TEXT NOT NULL);"
            "INSERT INTO metadata VALUES('text_id', 'TR1894'), ('source_sha256', '" + version +
            "'), ('generator_version', '1');"
            "CREATE TABLE verses(id INTEGER PRIMARY KEY, book INTEGER, chapter INTEGER, "
            "verse INTEGER, text TEXT);"
            "INSERT INTO verses VALUES(41004003, 41, 4, 3, '" + text + "');";
        expect(sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK,
               "write a Greek text");
        sqlite3_close(db);
    };
    std::string error;
    GreekSource greek;
    auto connect = [&](ProjectDatabase& project) {
        return project.setSource(greek.version(),
                                 [&](int verse) { return greek.fingerprint(verse); });
    };

    write("\xE1\xBC\x80\xCE\xBA\xCE\xBF\xCF\x8D\xCE\xB5\xCF\x84\xCE\xB5", "a");
    expect(greek.open(path, error), "open the Greek text: " + error);
    expect(greek.verses(41000000, 41999999) == std::vector<int>{kVerse}, "list verses");
    expect(greek.fingerprint(kVerse).compare(0, 7, "tr1894:") == 0 &&
               greek.fingerprint(kVerse).size() == 15,
           "fingerprint " + greek.fingerprint(kVerse));
    expect(greek.fingerprint(41004004).empty(), "a missing verse has no fingerprint");

    ProjectDatabase project;
    project.create(directory / "greek.vtp", "Test", "gn");
    expect(connect(project), "use the Greek text");
    const auto d1 = makeDraft("r1", kVerse, "one", greek.fingerprint(kVerse));
    project.add(run());
    project.add(d1);
    project.add(decide("ana", "accept", d1));
    expect(project.verseResult(kVerse).state == VerseState::Approved, "approved");

    write("\xE1\xBC\x80\xCE\xBA\xCE\xBF\xCF\x8D\xCE\xB5", "b");
    expect(greek.open(path, error) && connect(project), "use the corrected Greek text");
    expect(project.verseResult(kVerse).state == VerseState::Recheck,
           "an approved verse is checked again when its Greek changes");

    // Work done where the Greek isn't available is compared with it later.
    expect(project.open(directory / "greek.vtp"), "reopen: " + project.lastError());
    const auto mine = project.recordsForVerse(kVerse).back();
    project.add(decide("ana", "accept", d1, {mine.id}));
    expect(project.verseResult(kVerse).state == VerseState::Approved, "without the Greek");
    connect(project);
    expect(project.verseResult(kVerse).state == VerseState::Recheck, "with the Greek again");
}

// --- Random work on several computers --------------------------------------

/// People work offline on their own copies and exchange records with a server
/// over a connection that often breaks. One of them uses two computers. In the
/// end every copy must have the same records and the same states.
class OfflineTrial {
public:
    explicit OfflineTrial(unsigned seed) : random_(seed) {
        server_ = newProject();
        for (const char* name : {"r1", "r2"}) server_->add(run(name));
        for (int verse : kVerses) {
            for (const char* name : {"r1", "r2"}) {
                const auto record = draft(name, name, {}, verse);
                server_->add(record);
                if (chance(0.2)) server_->add(failedCheck(record));
            }
        }
        for (const char* person : {"ana", "ana", "ben", "eva", "lead"}) {
            computers_.push_back({person, newProject()});
        }
    }

    void work(int steps) {
        for (int i = 0; i < steps; ++i) {
            Computer& computer = computers_[pick(computers_.size())];
            if (chance(0.6)) {
                decideSomething(computer);
            } else {
                exchange(computer, 0.15);
            }
        }
        for (int round = 0; round < 2; ++round) {
            for (Computer& computer : computers_) exchange(computer, 0.0);
        }
    }

    void check(std::map<std::string, int>& seen) {
        const auto states = server_->verseResults(kVerses[0], kVerses[2]);
        for (const auto& item : states) ++seen[verseStateName(item.second.state)];
        const auto ids = recordIds(*server_);
        for (Computer& computer : computers_) {
            expect(recordIds(*computer.project) == ids, "every copy has the same records");
            expect(computer.project->verseResults(kVerses[0], kVerses[2]) == states,
                   "every copy has the same states");
            expect(computer.project->rebuildStates() &&
                       computer.project->verseResults(kVerses[0], kVerses[2]) == states,
                   "saved states match the records");
        }

        std::vector<ProjectDatabase::StoredRecord> stored;
        server_->recordsAfter(0, "", stored);
        std::vector<ProjectRecord> records;
        for (auto& item : stored) records.push_back(std::move(item.record));
        std::shuffle(records.begin(), records.end(), random_);
        auto copy = newProject();
        const auto result = copy->addAll(records, "file");
        expect(result.ok, "records in any order can be added: " + result.error);
        expect(copy->verseResults(kVerses[0], kVerses[2]) == states,
               "records in any order give the same states");
    }

private:
    struct Computer {
        std::string person;
        std::unique_ptr<ProjectDatabase> project;
    };

    static constexpr int kVerses[3] = {41004001, 41004002, 41004003};

    std::size_t pick(std::size_t count) { return random_() % count; }
    bool chance(double probability) {
        return static_cast<double>(random_() % 1000) < probability * 1000;
    }

    static std::vector<std::string> recordIds(ProjectDatabase& project) {
        std::vector<ProjectDatabase::StoredRecord> stored;
        project.recordsAfter(0, "", stored);
        std::vector<std::string> out;
        for (const auto& item : stored) out.push_back(item.record.id);
        std::sort(out.begin(), out.end());
        return out;
    }

    void decideSomething(Computer& computer) {
        const auto records = computer.project->recordsForVerse(kVerses[pick(3)]);
        std::vector<ProjectRecord> wordings;
        for (const auto& record : records) {
            const std::string action = record.body.text("action");
            if (record.kind == RecordKind::Draft || action == "edit" || action == "accept") {
                wordings.push_back(record);
            }
        }
        if (wordings.empty()) return;  // nothing received yet
        const ProjectRecord& about = wordings[pick(wordings.size())];
        const auto live = liveDecisions(records);
        std::vector<std::string> all;
        std::vector<std::string> own;
        for (const auto& record : live) {
            all.push_back(record.id);
            if (record.author == computer.person) own.push_back(record.id);
        }

        ProjectRecord made;
        if (computer.person == "lead" && !all.empty() && chance(0.5)) {
            made = settle("lead", about, all);
        } else if (chance(0.5)) {
            made = decide(computer.person, "accept", about, own);
        } else if (chance(0.5)) {
            made = edit(computer.person, about, chance(0.5) ? "r1" : "three", own);
        } else {
            made = decide(computer.person, chance(0.5) ? "flag" : "reject", about, own);
        }
        expectAdd(*computer.project, made, AddResult::Added, "offline work");
    }

    /// Pass records one way, one at a time. False if the connection broke.
    bool pass(ProjectDatabase& from, ProjectDatabase& to, std::int64_t after,
              const std::string& toName, const std::string& fromName, double breaks) {
        std::vector<ProjectDatabase::StoredRecord> records;
        from.recordsAfter(after, toName, records);
        for (const auto& item : records) {
            if (chance(breaks)) return false;
            const auto result = to.addAll({item.record}, fromName);
            expect(result.ok, "exchange: " + result.error);
        }
        return true;
    }

    void exchange(Computer& computer, double breaks) {
        // Read both ends first, so that nothing added meanwhile is skipped.
        auto position = computer.project->peerPosition("server");
        const std::int64_t serverEnd = server_->lastPosition();
        // The server doesn't tell copies apart here, so a copy also gets its
        // own records back, which must do no harm.
        if (!pass(*server_, *computer.project, position.received, "", "server", breaks)) return;
        position.received = serverEnd;
        computer.project->setPeerPosition("server", position);
        const std::int64_t ownEnd = computer.project->lastPosition();
        if (!pass(*computer.project, *server_, position.sent, "server", "copy", breaks)) return;
        position.sent = ownEnd;
        computer.project->setPeerPosition("server", position);
    }

    std::mt19937 random_;
    std::unique_ptr<ProjectDatabase> server_;
    std::vector<Computer> computers_;
};

void testOfflineWork(int trials) {
    std::map<std::string, int> seen;
    for (int seed = 0; seed < trials && failures == 0; ++seed) {
        OfflineTrial trial(static_cast<unsigned>(seed));
        trial.work(50);
        trial.check(seen);
        if (failures) std::cerr << "in offline trial " << seed << '\n';
    }
    for (const char* state : {"to_review", "to_settle", "redraft", "second_review", "approved"}) {
        expect(seen[state] > 0, std::string("the trials should reach ") + state);
    }
}

} // namespace

int main(int argc, char** argv) {
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / ("verdad-project-test-" + randomUuid());
    std::filesystem::create_directories(directory);

    testJson();
    testText();
    testDigest();
    testStates();
    testValidation();
    testAdding();
    testFiles(directory);
    testExchange();
    testGreek(directory);
    testOfflineWork(argc > 1 ? std::stoi(argv[1]) : 100);

    std::filesystem::remove_all(directory);
    if (failures) {
        std::cerr << failures << " project database test(s) failed\n";
        return 1;
    }
    std::cout << "Project database tests passed\n";
    return 0;
}
