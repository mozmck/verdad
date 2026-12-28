#ifndef VERDAD_PROJECT_VERSE_STATE_H
#define VERDAD_PROJECT_VERSE_STATE_H

#include "project/ProjectRecord.h"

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

std::string verseStateName(VerseState state);
bool verseStateFromName(const std::string& name, VerseState& out);

/// Work out the state of a verse from all of its records. The order of the
/// records makes no difference. An empty currentSource means the Greek text
/// isn't available, so changes to it can't be noticed.
VerseResult evaluateVerse(const std::vector<ProjectRecord>& records,
                          const ReviewPolicy& policy,
                          const std::string& currentSource);

/// The decisions (reviews and final decisions) that still count.
std::vector<ProjectRecord> liveDecisions(const std::vector<ProjectRecord>& records);

/// The wording a verse has now: the approved one, or else the newest.
std::string currentWording(const VerseResult& result,
                           const std::vector<ProjectRecord>& records);

/// Settings from every policy record that still counts. If two disagree, the
/// stricter one applies until somebody replaces both.
ReviewPolicy combinedPolicy(const std::vector<ProjectRecord>& livePolicies);

} // namespace verdad

#endif // VERDAD_PROJECT_VERSE_STATE_H
