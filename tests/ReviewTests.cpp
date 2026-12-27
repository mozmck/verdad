#include "GreekTestText.h"

#include "project/Digest.h"
#include "project/GreekSource.h"
#include "project/ProjectDatabase.h"
#include "project/Reviewer.h"

#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace verdad;
using AddResult = ProjectDatabase::AddResult;

constexpr int kVerse = 41004003;  // Mark 4:3

int failures = 0;

void expect(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

/// A project with Greek text, drafts, and three people who review.
struct Bench {
    GreekSource greek;
    ProjectDatabase project;
    std::unique_ptr<Reviewer> ana;
    std::unique_ptr<Reviewer> ben;
    int runs = 0;

    explicit Bench(const std::filesystem::path& greekFile) {
        std::string error;
        expect(greek.open(greekFile, error), "open the Greek text: " + error);
        expect(project.create(":memory:", "Test", "gn"), "make a project");
        connect();
        ana = std::make_unique<Reviewer>(project, greek, "Ana");
        ben = std::make_unique<Reviewer>(project, greek, "Ben");
    }

    void connect() {
        expect(project.setSource(greek.version(),
                                 [this](int verse) { return greek.fingerprint(verse); }),
               "use the Greek text");
    }

    std::string draft(const std::string& text, int verse = kVerse,
                      const std::vector<std::string>& answers = {}) {
        const std::string run = "r" + std::to_string(++runs);
        Json body = Json::object();
        body.set("model", "careful-writer");
        const auto record = makeDraft(run, verse, text, greek.fingerprint(verse), answers);
        expect(project.addAll({makeRun(run, "Ana", body), record}, "").ok,
               "add a draft: " + project.lastError());
        return record.id;
    }

    void check(const std::string& about, const std::string& result, bool important,
               const std::string& message) {
        ProjectRecord draft;
        project.find(about, draft);
        Json body = Json::object();
        body.set("about", about);
        body.set("check", "test");
        body.set("version", "1");
        body.set("result", result);
        body.set("important", important);
        body.set("message", message);
        expect(project.add(makeRecord(RecordKind::Check, draft.verse, draft.author, body)) ==
                   AddResult::Added, "add a check");
    }

    VerseState state(int verse = kVerse) const { return project.verseResult(verse).state; }
    ProjectRecord last(int verse = kVerse) const {
        return project.recordsForVerse(verse).back();
    }
};

bool waits(const Reviewer& reviewer, int verse = kVerse) {
    return reviewer.items(verse, verse).at(0).waitsForMe;
}

void testApproving(const std::filesystem::path& greek) {
    Bench bench(greek);
    Reviewer& ana = *bench.ana;
    auto look = ana.look(kVerse);
    expect(look.wordings.empty() && look.startId.empty() && !waits(ana), "nothing to review");
    expect(!ana.approve(kVerse, "", "  "), "an empty wording can't be approved");

    const auto d1 = bench.draft("Pehendu, og\xCC\x83" "e ha'e.");
    look = ana.look(kVerse);
    expect(look.startId == d1 && look.wordings.size() == 1 && look.wordings[0].isDraft &&
               look.wordings[0].author == "careful-writer" && !look.decided && waits(ana),
           "a draft to review");

    // The same text, however it is typed, accepts the draft.
    expect(ana.approve(kVerse, d1, "  Pehendu,  og\xCC\x83" "e ha\xE2\x80\x99" "e.\n"),
           ana.lastError());
    expect(bench.last().body.text("action") == "accept" && !bench.last().body.has("text") &&
               bench.state() == VerseState::Approved,
           "unchanged wording is accepted");
    look = ana.look(kVerse);
    expect(look.decided && look.wordings[0].acceptedBy == std::vector<std::string>{"Ana"} &&
               !waits(ana),
           "who accepted it is shown");

    // A second thought replaces the first.
    expect(ana.approve(kVerse, d1, "Pehendumi.", {"Shorter ", {"style"}}), ana.lastError());
    const auto edit = bench.last();
    expect(edit.body.text("action") == "edit" && edit.body.text("text") == "Pehendumi." &&
               edit.about() == d1 && edit.replaces.size() == 1 &&
               edit.body.text("comment") == "Shorter",
           "changed wording is an edit");
    expect(bench.project.verseResult(kVerse).text == "Pehendumi.", "the edit counts");
    look = ana.look(kVerse);
    expect(look.startId == edit.id && look.wordings.size() == 2 &&
               look.wordings[0].id == edit.id && look.wordings[1].acceptedBy.empty(),
           "the newest wording comes first");
    expect(look.remarks.size() == 1 && look.remarks[0].kind == VerseRemark::Kind::WithDecision &&
               look.remarks[0].reasons == std::vector<std::string>{"style"},
           "the note is shown");

    // Without any draft, a person can write the verse.
    expect(ana.approve(kVerse + 1, "", "Ha oiko."), ana.lastError());
    expect(bench.state(kVerse + 1) == VerseState::Approved, "wording without a draft");
    expect(!ana.approve(41009001, "", "Ha oiko."), "a verse that the Greek doesn't have");
    expect(!Reviewer(bench.project, bench.greek, "").approve(kVerse, d1, "x"),
           "a decision needs a name");
}

void testSecondReviewer(const std::filesystem::path& greek) {
    Bench bench(greek);
    Reviewer& ana = *bench.ana;
    Reviewer& ben = *bench.ben;
    const auto d1 = bench.draft("one two three");
    bench.check(d1, "warn", false, "Very short");
    bench.check(d1, "fail", true, "Part of the text is still in English");
    bench.check(d1, "pass", false, "Fine");
    auto look = ana.look(kVerse);
    expect(look.wordings[0].problems.size() == 2 && look.wordings[0].problems[1].serious,
           "problems are shown, but not what is fine");

    expect(ana.approve(kVerse, d1, "one two four", {"Better", {}}), ana.lastError());
    expect(bench.state() == VerseState::SecondReview, "a serious problem needs two people");
    expect(!waits(ana) && waits(ben), "it waits for the other person");
    look = ben.look(kVerse);
    expect(look.hiddenDecisions == 1 && look.wordings.size() == 1 && look.remarks.empty() &&
               look.startId == d1,
           "the second reviewer isn't shown the first decision");
    expect(ana.look(kVerse).hiddenDecisions == 0, "the first reviewer sees it");

    expect(ben.approve(kVerse, d1, "one two five"), ben.lastError());
    expect(bench.state() == VerseState::ToSettle, "they disagree");
    look = ben.look(kVerse);
    expect(look.hiddenDecisions == 0 && look.wordings.size() == 3 && waits(ana) && waits(ben),
           "now both see everything");

    // Ben changes over to Ana's wording.
    const std::string hers = look.wordings[1].id;
    expect(look.wordings[1].text == "one two four" &&
               ben.approve(kVerse, hers, "one two four"),
           ben.lastError());
    expect(bench.state() == VerseState::Approved &&
               ben.look(kVerse).wording(hers)->acceptedBy == std::vector<std::string>{"Ben"},
           "agreement");

    // Ana's edit is replaced, but Ben's decision still needs its wording.
    expect(ana.approve(kVerse, d1, "one two three"), ana.lastError());
    look = ben.look(kVerse);
    expect(bench.state() == VerseState::ToSettle && look.wording(hers) && look.startId == hers,
           "wording that somebody else accepted stays");
}

void testFlagsAndRejections(const std::filesystem::path& greek) {
    Bench bench(greek);
    Reviewer& ana = *bench.ana;
    Reviewer& ben = *bench.ben;
    const auto d1 = bench.draft("one");
    expect(ana.flag(kVerse, d1, {"Is this word in use?", {"term"}}), ana.lastError());
    expect(bench.state() == VerseState::SecondReview && !waits(ana) && waits(ben), "flagged");
    auto look = ben.look(kVerse);
    expect(look.hiddenDecisions == 0 && look.remarks.size() == 1 &&
               look.remarks[0].kind == VerseRemark::Kind::Flag &&
               look.remarks[0].text == "Is this word in use?",
           "the question is shown to the second person");
    expect(ben.approve(kVerse, d1, "one"), ben.lastError());
    expect(bench.state() == VerseState::ToSettle, "the flag is still open");
    expect(ana.approve(kVerse, d1, "one"), ana.lastError());
    expect(bench.state() == VerseState::Approved, "the flag is taken back");

    const int other = kVerse + 1;
    const auto d2 = bench.draft("bad", other);
    expect(ana.reject(other, d2, {"Not what it says", {"meaning"}}), ana.lastError());
    expect(bench.state(other) == VerseState::Redraft && !waits(ana, other),
           "a rejected verse waits for a new draft");
    look = ana.look(other);
    expect(look.wordings[0].rejected && look.startId == d2, "the draft is marked");
    const auto d3 = bench.draft("good", other, {bench.last(other).id});
    look = ana.look(other);
    expect(bench.state(other) == VerseState::ToReview && look.startId == d3 &&
               look.wordings.size() == 2 && look.remarks.size() == 1 && !look.decided,
           "the new draft is offered, with the reason for it");

    expect(!ana.comment(other, "", " "), "an empty comment");
    expect(ana.comment(other, d3, "Compare 13:4"), ana.lastError());
    expect(bench.state(other) == VerseState::ToReview && ana.look(other).wordings.size() == 2 &&
               ana.look(other).remarks.back().text == "Compare 13:4",
           "a comment changes nothing");
}

void testFinalDecision(const std::filesystem::path& greek) {
    Bench bench(greek);
    Reviewer& ana = *bench.ana;
    Reviewer& ben = *bench.ben;
    Reviewer lead(bench.project, bench.greek, "Lead");
    const auto d1 = bench.draft("one");
    ana.approve(kVerse, d1, "two");
    ben.approve(kVerse, d1, "three");
    expect(!lead.decideFinally(kVerse, d1, "one", " "), "a final decision needs a reason");
    expect(lead.decideFinally(kVerse, d1, "one", "Closest to the Greek"), lead.lastError());
    expect(bench.state() == VerseState::Approved &&
               bench.project.verseResult(kVerse).text == "one" &&
               bench.last().replaces.size() == 2 && bench.last().about() == d1,
           "a draft can be chosen");
    auto look = ana.look(kVerse);
    expect(look.startId == d1 && look.wordings.size() == 1 && !look.decided &&
               look.remarks.back().kind == VerseRemark::Kind::FinalDecision,
           "the decision is shown");
    expect(lead.decideFinally(kVerse, d1, "four", "Better still"), lead.lastError());
    expect(bench.project.verseResult(kVerse).text == "four" && !bench.last().body.has("about"),
           "or new wording");

    // One person can finish a verse that would need two.
    const int other = kVerse + 1;
    const auto d2 = bench.draft("five", other);
    bench.check(d2, "fail", true, "Problem");
    ana.approve(other, d2, "five");
    expect(bench.state(other) == VerseState::SecondReview &&
               ana.decideFinally(other, d2, "five", "It is a name") &&
               bench.state(other) == VerseState::Approved,
           "a final decision is enough by itself");
}

void testGreekCorrection(const std::filesystem::path& directory) {
    Bench bench(directory / "greek.sqlite3");
    const auto d1 = bench.draft("one");
    bench.ana->approve(kVerse, d1, "one");
    std::string error;
    expect(writeSmallGreek(directory / "newer.sqlite3", {kVerse, kVerse + 1}, "b").empty() &&
               bench.greek.open(directory / "newer.sqlite3", error),
           "corrected Greek: " + error);
    bench.connect();
    expect(bench.state() == VerseState::Recheck && waits(*bench.ana), "look at it again");
    expect(bench.ana->look(kVerse).startId == d1 && bench.ana->approve(kVerse, d1, "one") &&
               bench.state() == VerseState::Approved,
           "approving it again settles that");
}

void testPolicy(const std::filesystem::path& greek) {
    Bench bench(greek);
    const auto d1 = bench.draft("one");
    bench.ana->approve(kVerse, d1, "one");
    Json two = Json::object();
    two.set("reviewers", 2);
    two.set("reviewers_flagged", 2);
    Json style = Json::object();
    style.set("style", "Short.");
    expect(bench.project.changePolicy("Ana", two) && bench.state() == VerseState::SecondReview,
           "two reviewers for every verse");
    expect(bench.project.changePolicy("Ana", style) &&
               bench.project.policy().text("style") == "Short." &&
               bench.project.reviewPolicy().reviewers == 2,
           "other settings stay");
    const auto position = bench.project.lastPosition();
    expect(bench.project.changePolicy("Ana", style) && bench.project.lastPosition() == position,
           "nothing is saved if nothing changes");

    // Settings that were changed on two computers become one again.
    expect(bench.project.add(makeRecord(RecordKind::Policy, 0, "Ben", two)) == AddResult::Added &&
               bench.project.liveRecords(RecordKind::Policy).size() == 2 &&
               bench.project.changePolicy("Ana", style) &&
               bench.project.liveRecords(RecordKind::Policy).size() == 1,
           "one set of settings is left");
}

std::string marked(const std::string& text, const std::string& other) {
    std::string out;
    std::string whole;
    for (const auto& part : markChanges(text, other)) {
        out += part.changed ? "[" + part.text + "]" : part.text;
        whole += part.text;
    }
    expect(whole == text, "no text is lost");
    return out;
}

void testChanges() {
    expect(marked("one two three", "one two three") == "one two three", "no change");
    expect(marked("one two three", "one three") == "one [two ]three", "a word more");
    expect(marked("one three", "one two three") == "one three", "a word less");
    expect(marked("one five three", "one two three") == "one [five ]three", "another word");
    expect(marked("a b c d", "b c x d") == "[a ]b c d", "a word before");
    expect(marked("", "one").empty() && marked("one", "") == "[one]", "empty text");
    expect(marked("one two", "one") == "one [two]", "the space makes no difference");
}

} // namespace

int main() {
    const auto directory =
        std::filesystem::temp_directory_path() / ("verdad-review-test-" + randomUuid());
    std::filesystem::create_directories(directory);
    const auto greek = directory / "greek.sqlite3";
    const std::string error = writeSmallGreek(greek, {kVerse, kVerse + 1});
    expect(error.empty(), "write the Greek text: " + error);

    testApproving(greek);
    testSecondReviewer(greek);
    testFlagsAndRejections(greek);
    testFinalDecision(greek);
    testGreekCorrection(directory);
    testPolicy(greek);
    testChanges();

    std::filesystem::remove_all(directory);
    if (failures) {
        std::cerr << failures << " review test(s) failed\n";
        return 1;
    }
    std::cout << "Review tests passed\n";
    return 0;
}
