#ifndef VERDAD_PROJECT_VERSE_STATE_H
#define VERDAD_PROJECT_VERSE_STATE_H

#include "project/ProjectRecord.h"

#include <functional>
#include <set>
#include <string>
#include <vector>

namespace verdad {

enum class VerseState {
    NoDraft,
    Recheck,
    ToReview,
    ToSettle,
    Redraft,
    SecondReview,
    Approved,
};

struct ReviewPolicy {
    int reviewers = 1;
    int reviewersFlagged = 2;  // for a flagged verse or a failed important check
};

struct VerseResult {
    VerseState state = VerseState::NoDraft;
    std::string text;  // the approved wording; empty in every other state

    bool operator==(const VerseResult& other) const {
        return state == other.state && text == other.text;
    }
};

/// How many people have approved a verse, and how many have to.
struct ApprovalCount {
    int given = 0;
    int needed = 0;

    bool isPartial() const { return given > 0 && given < needed; }
};

std::string verseStateName(VerseState state);
bool verseStateFromName(const std::string& name, VerseState& out);

/// Work out the state of a verse from all of its records. The order of the
/// records makes no difference. An empty currentSource means the Greek text
/// isn't available, so changes to it can't be noticed.
VerseResult evaluateVerse(const std::vector<ProjectRecord>& records,
                          const ReviewPolicy& policy,
                          const std::string& currentSource);

/// Somebody who asked a question or rejected a draft hasn't approved the verse.
ApprovalCount countApprovals(const std::vector<ProjectRecord>& records,
                             const ReviewPolicy& policy);

/// The decisions (reviews and final decisions) that still count.
std::vector<ProjectRecord> liveDecisions(const std::vector<ProjectRecord>& records);

/// The wordings that somebody rejected, also after a new draft came. One that
/// the same decision-maker accepted after all isn't among them.
std::set<std::string> rejectedTexts(const std::vector<ProjectRecord>& records);

/// The wording a verse has now: the approved one, or else the newest one that a
/// person or the main model wrote. The drafts of other models, and wordings
/// that were rejected, only count if there is nothing else. With a function
/// that knows them, some other drafts take the place of the main model's.
std::string currentWording(const VerseResult& result,
                           const std::vector<ProjectRecord>& records,
                           const std::function<bool(const ProjectRecord&)>& isMain = nullptr);

/// Whether somebody still has to form their own opinion of a verse: others have
/// decided about it, it needs another review, and this person hasn't given one.
bool needsOwnOpinion(VerseState state,
                     const std::vector<ProjectRecord>& records,
                     const std::string& person);

/// The current wording as this person may see it. It is the one before the
/// decisions of the others while they still have to form their own opinion.
std::string wordingSeenBy(const std::string& person,
                          const VerseResult& result,
                          const std::vector<ProjectRecord>& records);

/// Settings from every policy record that still counts. If two disagree, the
/// stricter one applies until somebody replaces both.
ReviewPolicy combinedPolicy(const std::vector<ProjectRecord>& livePolicies);

} // namespace verdad

#endif // VERDAD_PROJECT_VERSE_STATE_H
