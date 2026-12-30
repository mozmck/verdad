#ifndef VERDAD_PROJECT_REVIEWER_H
#define VERDAD_PROJECT_REVIEWER_H

#include "app/Translations.h"
#include "project/ProjectRecord.h"
#include "project/VerseState.h"

#include <map>
#include <string>
#include <vector>

namespace verdad {

class GreekSource;
class ProjectDatabase;

/// One wording of a verse: a draft, or what a reviewer or a final decision
/// changed it to.
struct VerseWording {
    std::string id;  // of the record it is in
    std::string text;
    std::string author;  // the person, or the model as draftingModelName() writes it
    std::string madeAt;
    bool isDraft = false;
    int place = 1;  // of the model, if several drafted together
    bool rejected = false;
    std::vector<std::string> acceptedBy;
    struct Problem {
        bool serious = false;
        std::string message;
    };
    std::vector<Problem> problems;  // found by the automatic checks
};

/// Something a person said about a verse.
struct VerseRemark {
    enum class Kind { Flag, Rejection, Comment, FinalDecision, WithDecision };
    Kind kind = Kind::Comment;
    std::string author;
    std::string madeAt;
    std::string text;
    std::vector<std::string> reasons;
};

/// Everything a reviewer needs to know about a verse.
struct VerseReview {
    VerseResult result;
    std::vector<VerseWording> wordings;  // the newest first
    std::vector<VerseRemark> remarks;    // the oldest first
    /// ID of the wording to begin with: this person's choice, or the approved
    /// one, or else the newest draft of the main model. "" if there is none.
    std::string startId;
    bool decided = false;  // this person has done more than reject a draft
    /// Decisions of others that aren't shown, so that a second reviewer
    /// decides without knowing them.
    int hiddenDecisions = 0;
    ApprovalCount approvals;  // while the verse needs another review

    const VerseWording* wording(const std::string& id) const;
};

/// The drafts that one model made for some verses: the newest one of each
/// verse, or the one before that, and so on.
struct DraftColumn {
    std::string model;
    int age = 0;  // 0 for the newest drafts, 1 for the ones before them
    std::map<int, VerseWording> drafts;  // by verse
    /// Worth comparing first: the newest drafts of the models that drafted
    /// together, or of the two that were used last, or else the drafts of the
    /// only model and the ones before them.
    bool usual = false;
};

/// A verse in the list of work.
struct ReviewItem {
    int verse = 0;
    VerseState state = VerseState::NoDraft;
    ApprovalCount approvals;  // while the verse needs another review
    bool waitsForMe = false;
};

/// What a reviewer writes with a decision.
struct ReviewNote {
    std::string text;
    std::vector<std::string> reasons;  // see kReviewReasons
};

struct ReviewReason {
    const char* id;
    const char* label;
};
constexpr ReviewReason kReviewReasons[] = {
    {"meaning", trLater("Meaning")},
    {"grammar", trLater("Grammar")},
    {"term", trLater("Word choice")},
    {"style", trLater("Style")},
    {"tr_reading", trLater("Not as in the Greek")},
};
/// The label of a reason, or the reason itself if it isn't known.
std::string reviewReasonLabel(const std::string& id);

/// Shows verses to one reviewer and records what they decide.
class Reviewer {
public:
    Reviewer(ProjectDatabase& project, const GreekSource& greek, std::string person);

    const std::string& person() const { return person_; }

    /// Every verse from first to last.
    std::vector<ReviewItem> items(int first, int last) const;

    VerseReview look(int verse) const;

    /// The wording that a verse has now, or the one before the decisions of
    /// others if this person shouldn't see those yet.
    std::string wordingNow(int verse) const;

    /// The drafts of the verses from first to last, to compare models. The
    /// main model comes first.
    std::vector<DraftColumn> draftColumns(int first, int last) const;

    /// Approve this wording. If it is the same as the one it is based on,
    /// this accepts that one; otherwise it is an edit. The base may be "".
    bool approve(int verse, const std::string& baseId, const std::string& text,
                 const ReviewNote& note = {});

    /// Ask for somebody else to look at the verse.
    bool flag(int verse, const std::string& baseId, const ReviewNote& note);

    /// Say that no draft is usable, so that a new one is made.
    bool reject(int verse, const std::string& baseId, const ReviewNote& note);

    /// Settle the verse in place of everybody's decisions.
    bool decideFinally(int verse, const std::string& baseId, const std::string& text,
                       const std::string& reason);

    bool comment(int verse, const std::string& baseId, const std::string& text);

    /// Why the last decision wasn't saved, in words for the user.
    const std::string& lastError() const { return error_; }

private:
    std::string modelOf(const ProjectRecord& draft) const;
    bool fail(const std::string& message);
    bool save(const ProjectRecord& record);
    bool review(int verse, const std::string& baseId, Json body, const ReviewNote& note);
    /// Put the wording in the body, by reference if it hasn't been changed.
    bool putWording(int verse, const std::string& baseId, const std::string& text, Json& body);

    ProjectDatabase& project_;
    const GreekSource& greek_;
    std::string person_;
    std::string error_;
    mutable std::map<std::string, std::string> runModels_;  // by name of the run
};

/// Part of a text, and whether it should stand out.
struct TextPart {
    std::string text;
    bool marked = false;
};

/// The words of a text, each with the spaces after it.
std::vector<std::string> wordPieces(const std::string& text);

/// Mark the words of a text that another text doesn't have in the same place.
/// The parts together are the text itself.
std::vector<TextPart> markChanges(const std::string& text, const std::string& other);

/// The same, but without any marks if the texts have less than half of their
/// words in common. Marks would only be in the way then.
std::vector<TextPart> markFewChanges(const std::string& text, const std::string& other);

} // namespace verdad

#endif // VERDAD_PROJECT_REVIEWER_H
