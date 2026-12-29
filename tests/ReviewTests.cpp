#include "GreekTestText.h"

#include "project/AgreedWords.h"
#include "project/Digest.h"
#include "project/GreekSource.h"
#include "project/ProjectDatabase.h"
#include "project/Reviewer.h"

#include <algorithm>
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
                      const std::vector<std::string>& answers = {},
                      const std::string& model = "careful-writer", int place = 1,
                      const std::string& effort = "") {
        const std::string run = "r" + std::to_string(++runs);
        Json body = Json::object();
        body.set("model", model);
        body.set("effort", effort);
        auto record = makeDraft(run, verse, text, greek.fingerprint(verse), answers, place);
        // One a day, so that it is clear which one is the newest.
        record.madeAt = "2027-01-" + std::to_string(10 + runs) + "T12:00:00Z";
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

/// The count of approvals as a person sees it: "1/3".
std::string approvals(const Reviewer& reviewer, int verse = kVerse) {
    const ApprovalCount count = reviewer.look(verse).approvals;
    const ApprovalCount inList = reviewer.items(verse, verse).at(0).approvals;
    expect(count.given == inList.given && count.needed == inList.needed,
           "the list and the verse have the same count");
    return count.isPartial() ? std::to_string(count.given) + "/" + std::to_string(count.needed)
                             : "";
}

void testThreeReviewers(const std::filesystem::path& greek) {
    Bench bench(greek);
    Reviewer& ana = *bench.ana;
    Reviewer& ben = *bench.ben;
    Reviewer cid(bench.project, bench.greek, "Cid");
    Json three = Json::object();
    three.set("reviewers", 3);
    three.set("reviewers_flagged", 3);
    expect(bench.project.changePolicy("Ana", three), "ask for three reviewers");

    const auto d1 = bench.draft("one", kVerse, {}, "alpha", 1);
    bench.draft("two", kVerse, {}, "beta", 2);
    expect(approvals(ana).empty(), "nobody has approved it");
    expect(ana.flag(kVerse, d1, {"Is it right?", {}}) && approvals(ben).empty() &&
               bench.state() == VerseState::SecondReview,
           "a question isn't an approval");
    expect(ana.approve(kVerse, d1, "one better") && bench.state() == VerseState::SecondReview,
           ana.lastError());
    const auto edit = bench.last().id;
    expect(approvals(ana) == "1/3" && approvals(ben) == "1/3", "everybody sees the count");
    expect(ana.wordingNow(kVerse) == "one better" && ben.wordingNow(kVerse) == "one" &&
               ben.look(kVerse).wording(ben.look(kVerse).startId)->text == "one",
           "but not the correction, which the others don't know about yet");

    // Ben has the same idea.
    expect(ben.approve(kVerse, d1, "one better") && bench.state() == VerseState::SecondReview,
           ben.lastError());
    expect(approvals(ben) == "2/3" && ben.wordingNow(kVerse) == "one better" && !waits(ben) &&
               ben.look(kVerse).wording(edit),
           "after deciding, it is shown");
    expect(approvals(cid) == "2/3" && cid.wordingNow(kVerse) == "one" && waits(cid) &&
               cid.look(kVerse).hiddenDecisions == 2,
           "the third one still has to form an opinion");

    // Rejecting another draft isn't an opinion about this one.
    const auto drafts = cid.look(kVerse).wordings;
    expect(cid.reject(kVerse, drafts.front().id, {"No", {}}) && drafts.front().text == "two" &&
               approvals(cid) == "2/3" && cid.wordingNow(kVerse) == "one",
           "a rejection doesn't show it either");
    expect(cid.approve(kVerse, d1, "one better") && bench.state() == VerseState::Approved &&
               approvals(cid).empty() && cid.wordingNow(kVerse) == "one better",
           "three approvals are enough");

    // Somebody who wrote the verse without a draft.
    const int other = kVerse + 1;
    expect(ana.approve(other, "", "new") && approvals(ben, other) == "1/3" &&
               ben.wordingNow(other).empty() && ana.wordingNow(other) == "new",
           "there is nothing to show yet");

    expect(ben.approve(other, "", "newer") &&
               bench.state(other) == VerseState::ToSettle && approvals(ben, other).empty() &&
               ben.wordingNow(other) == "newer" && cid.wordingNow(other) == "newer",
           "everybody sees what has to be settled");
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

void testSeveralModels(const std::filesystem::path& greek) {
    Bench bench(greek);
    Reviewer& ana = *bench.ana;
    Reviewer& ben = *bench.ben;
    const auto d1 = bench.draft("one", kVerse, {}, "alpha", 1);
    const auto d2 = bench.draft("two", kVerse, {}, "beta", 2, "low");
    const auto d3 = bench.draft("three", kVerse, {}, "gamma", 3);
    auto look = ana.look(kVerse);
    expect(look.startId == d1 && look.wordings.size() == 3 &&
               look.wording(d2)->author == "beta, low thinking",
           "begin with the main model");

    expect(ana.reject(kVerse, d1, {"No", {}}), ana.lastError());
    look = ana.look(kVerse);
    expect(bench.state() == VerseState::ToReview && waits(ana) && !look.decided &&
               look.startId == d2 && look.wording(d1)->rejected && !look.wording(d2)->rejected,
           "then the next one");
    expect(ana.reject(kVerse, d2, {"No", {}}) && bench.last().replaces.empty() &&
               ana.look(kVerse).startId == d3 && bench.state() == VerseState::ToReview,
           "and the one after it");
    expect(ana.reject(kVerse, d2, {"Really not", {}}) && bench.last().replaces.size() == 1,
           "the same draft again");

    // Two people are needed, and rejecting other drafts isn't an opinion about this one.
    bench.check(d3, "fail", true, "Problem");
    expect(ben.approve(kVerse, d3, "three") && bench.state() == VerseState::SecondReview &&
               waits(ana) && !waits(ben),
           "it waits for the one who rejected the others");
    look = ana.look(kVerse);
    expect(look.hiddenDecisions == 1 && !look.decided && look.startId == d3,
           "who isn't told about the first decision");
    expect(ana.approve(kVerse, d3, "three") && bench.last().replaces.size() == 2 &&
               bench.state() == VerseState::Approved,
           "accepting one ends the rejections of the others");

    const int other = kVerse + 1;
    const auto e1 = bench.draft("one", other, {}, "alpha", 1);
    const auto e2 = bench.draft("two", other, {}, "beta", 2);
    expect(ana.reject(other, e1, {"No", {}}) && ana.reject(other, e2, {"No", {}}) &&
               bench.state(other) == VerseState::Redraft && !waits(ana, other),
           "a new draft is only needed when all are rejected");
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
        out += part.marked ? "[" + part.text + "]" : part.text;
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

std::string shown(const std::vector<TextPart>& parts) {
    std::string out;
    for (const auto& part : parts) out += part.marked ? "[" + part.text + "]" : part.text;
    return out;
}

/// The columns as "model age: drafts", with a star for the usual ones.
std::string columnText(const Bench& bench) {
    std::string out;
    for (const auto& column : bench.ana->draftColumns(kVerse, kVerse + 1)) {
        out += column.model + " " + std::to_string(column.age) + (column.usual ? "*" : "") + ":";
        for (const auto& [verse, wording] : column.drafts) {
            out += " " + std::to_string(verse % 1000) + "=" + wording.text;
        }
        out += "; ";
    }
    return out;
}

void testComparing(const std::filesystem::path& greek) {
    Bench bench(greek);
    expect(columnText(bench).empty(), "nothing to compare");
    bench.draft("a3", kVerse, {}, "alpha");
    bench.draft("a4", kVerse + 1, {}, "alpha");
    expect(columnText(bench) == "alpha 0*: 3=a3 4=a4; ", columnText(bench));
    const auto newer = bench.draft("a3b", kVerse, {}, "alpha");
    expect(columnText(bench) == "alpha 0*: 3=a3b 4=a4; alpha 1*: 3=a3; ",
           "two drafts of one model: " + columnText(bench));
    bench.draft("g3", kVerse, {}, "gamma");
    expect(columnText(bench) == "alpha 0*: 3=a3b 4=a4; alpha 1: 3=a3; gamma 0*: 3=g3; ",
           "two models: " + columnText(bench));
    bench.draft("b4", kVerse + 1, {}, "beta");
    expect(columnText(bench) ==
               "alpha 0: 3=a3b 4=a4; alpha 1: 3=a3; beta 0*: 4=b4; gamma 0*: 3=g3; ",
           "the last two of three models: " + columnText(bench));

    // Models that draft together are shown together, the main one first.
    {
        Bench several(greek);
        several.draft("a", kVerse, {}, "alpha");
        several.draft("z", kVerse, {}, "zeta", 1);
        several.draft("b", kVerse, {}, "beta", 2, "low");
        several.draft("c", kVerse, {}, "beta", 3, "high");
        expect(columnText(several) == "alpha 0: 3=a; zeta 0*: 3=z; beta, low thinking 0*: 3=b; "
                                      "beta, high thinking 0*: 3=c; ",
               "models that drafted together: " + columnText(several));
    }

    // What people decide isn't a draft, but it shows with the one they chose.
    expect(bench.ana->approve(kVerse, newer, "a3b") && bench.ben->approve(kVerse, newer, "own"),
           "decisions");
    const auto columns = bench.ana->draftColumns(kVerse, kVerse);
    expect(columns.size() == 3 && columns[0].drafts.at(kVerse).acceptedBy ==
                                      std::vector<std::string>{"Ana"},
           "who chose a draft");

    expect(shown(markFewChanges("one two three", "one two four")) == "one two [three]",
           "a few words differ");
    expect(shown(markFewChanges("one two three", "four five three")) == "one two three",
           "marks that would be everywhere");
    expect(shown(markFewChanges("one", "one two three four")) == "one", "much shorter");
}

std::string wordText(const std::vector<AgreedWord>& words) {
    std::string out;
    for (const auto& item : words) {
        out += item.word.lemma + "/" + std::to_string(item.word.verses);
        for (const auto& entry : item.entries) {
            out += "=" + entry.wording + (entry.agreed ? "" : "?");
        }
        out += " ";
    }
    return out;
}

void testAgreedWords(const std::filesystem::path& directory) {
    const auto file = directory / "words.sqlite3";
    // Hear is in one verse, and the others are in both.
    const std::string error = writeSmallGreek(
        file, {kVerse, kVerse + 1}, "a",
        "INSERT INTO lexemes VALUES('G191','ἀκούω','I hear, listen'),('G2962','κύριος','lord, Lord'),"
        "('G3588','ὁ','the'),('G264','ἁμαρτάνω','I sin'),('G4771','σύ','you, singular');"
        "INSERT INTO morphology VALUES('T-NSM','x'),('N-NSM','x'),('V-PAM-2P','x');"
        "INSERT INTO words VALUES(1,41004003,1,'Ἀκούετε','G191','V-PAM-2P'),"
        "(2,41004003,2,'κύριος','G2962','N-NSM'),(3,41004003,3,'ὁ','G3588','T-NSM'),"
        "(4,41004003,4,'κύριος','G2962','N-NSM'),(5,41004004,1,'κύριος','G2962','N-NSM'),"
        "(6,41004004,2,'ὁ','G3588','T-NSM'),(7,41004004,3,'ἁμαρτάνει','G264','V-PAM-2P'),"
        "(8,41004003,5,'σὺ','G4771','T-NSM'),(9,41004004,4,'σὺ','G4771','T-NSM');");
    expect(error.empty(), "write the Greek text: " + error);
    Bench bench(file);
    const auto greekWords = bench.greek.words(kVerse);
    expect(greekWords.size() == 5 && greekWords[0].hasContent && greekWords[1].hasContent &&
               !greekWords[2].hasContent,
           "nouns and verbs have a meaning of their own");
    expect(bench.greek.versesWith("G2962") == std::vector<int>({kVerse, kVerse + 1}),
           "a verse is listed once");

    AgreedWords words(bench.project, bench.greek);
    expect(words.list().empty() && words.find(" ").empty(), "an empty list");
    expect(wordText(words.find("hear")) == "ἀκούω/1 ", "by meaning");
    expect(wordText(words.find("ακου")) == "ἀκούω/1 ", "by Greek without accents");
    expect(wordText(words.find("ἈΚΟΎΩ")) == "ἀκούω/1 ", "by Greek capitals");
    expect(wordText(words.find("G2962")) == "κύριος/2 " && wordText(words.find("2962")) == "κύριος/2 " &&
               words.find("G29").empty(),
           "by number");
    expect(wordText(words.find("sin")) == "ἁμαρτάνω/1 σύ/2 ", "whole words come first");
    expect(words.find("ear").empty(), "not in the middle of a word");

    expect(!words.save("", "G191", "hendu", "", true) && !words.save("Ana", "G191", " ", "", true),
           "a name and a wording are needed");
    expect(words.save("Ana", "G191", " hendu ", "", false), words.lastError());
    expect(words.save("Ana", "G2962", "Ñandejára", "Of a master: jára", true), words.lastError());
    expect(wordText(words.list()) == "κύριος/2=Ñandejára ἀκούω/1=hendu? ", wordText(words.list()));
    expect(wordText(words.find("nandejara")) == "κύριος/2=Ñandejára " &&
               wordText(words.find("master")) == "κύριος/2=Ñandejára ",
           "by wording and note");
    const auto position = bench.project.lastPosition();
    expect(words.save("Ben", "G191", "hendu", "", false) &&
               bench.project.lastPosition() == position,
           "nothing is saved if nothing changes");
    expect(words.save("Ben", "G191", "hendu", "", true) && words.word("G191").entries.size() == 1 &&
               words.word("G191").entries[0].agreed && words.word("G191").entries[0].author == "Ben",
           "anybody can change it");

    // The same word, changed on two computers.
    for (const char* wording : {"hendu", "japysaka"}) {
        Json body = Json::object();
        body.set("strong", "G191");
        body.set("wording", wording);
        body.set("status", "approved");
        expect(bench.project.add(makeRecord(RecordKind::Term, 0, "Lead", body)) == AddResult::Added,
               "from another computer");
    }
    expect(wordText({words.word("G191")}) == "ἀκούω/1=hendu=japysaka ",
           "both wordings, but the same one only once");
    expect(words.save("Ana", "G191", "japysaka", "", true) &&
               wordText({words.word("G191")}) == "ἀκούω/1=japysaka ",
           "somebody chooses");

    expect(words.remove("Ana", "G191") && words.remove("Ana", "G191") &&
               wordText(words.list()) == "κύριος/2=Ñandejára ",
           "taken out");
    expect(words.save("Ana", "G191", "hendu", "", true) &&
               bench.project.liveRecords(RecordKind::Term).size() == 2,
           "and put back");

    expect(words.uses("G2962", "Ana").empty(), "nothing is translated");
    const auto d1 = bench.draft("Pehendu, che Jára.");
    bench.draft("Ñandejára ohendu.", kVerse + 1);
    bench.ana->approve(kVerse, d1, "Pehendu, Ñandejára.");
    const auto uses = words.uses("G2962", "Ana");
    expect(uses.size() == 2 && uses[0].state == VerseState::Approved &&
               uses[0].text == "Pehendu, Ñandejára." && uses[1].state == VerseState::ToReview,
           "where the word is translated");
    expect(shown(markWording(uses[0].text, words.word("G2962").entries)) == "Pehendu, [Ñandejára.]",
           "the wording in a verse");
    expect(shown(markWording("Ohendu ha pehendúta", words.word("G191").entries)) ==
               "[Ohendu ]ha [pehendúta]",
           "whatever is before or after it");

    Json both = Json::object();
    both.set("reviewers", 2);
    bench.project.changePolicy("Ana", both);
    expect(words.uses("G2962", "Ana")[0].text == "Pehendu, Ñandejára." &&
               words.uses("G2962", "Ben")[0].text == "Pehendu, che Jára.",
           "the wording of the first reviewer isn't shown to the second one yet");

    WordingEntry two;
    two.wording = "Espíritu Santo";
    expect(shown(markWording("Pe Espíritu Santo ha espíritu", {two})) == "Pe [Espíritu Santo ]ha espíritu",
           "a wording of two words");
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
    testThreeReviewers(greek);
    testFlagsAndRejections(greek);
    testSeveralModels(greek);
    testFinalDecision(greek);
    testGreekCorrection(directory);
    testPolicy(greek);
    testChanges();
    testComparing(greek);
    testAgreedWords(directory);

    std::filesystem::remove_all(directory);
    if (failures) {
        std::cerr << failures << " review test(s) failed\n";
        return 1;
    }
    std::cout << "Review tests passed\n";
    return 0;
}
