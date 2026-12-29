#include "project/VerseState.h"

#include "project/UnicodeText.h"

#include <algorithm>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <utility>

namespace verdad {
namespace {

using RecordsById = std::map<std::string, const ProjectRecord*>;

struct StateName {
    VerseState state;
    const char* name;
};

constexpr StateName kStateNames[] = {
    {VerseState::NoDraft, "no_draft"},
    {VerseState::Recheck, "recheck"},
    {VerseState::ToReview, "to_review"},
    {VerseState::ToSettle, "to_settle"},
    {VerseState::Redraft, "redraft"},
    {VerseState::SecondReview, "second_review"},
    {VerseState::Approved, "approved"},
};

bool isDecision(const ProjectRecord& record) {
    return record.kind == RecordKind::Review || record.kind == RecordKind::Settle;
}

bool hasAction(const ProjectRecord& record, const char* action) {
    return record.kind == RecordKind::Review && record.body.text("action") == action;
}

struct Wording {
    std::string text;
    std::string source;
};

/// The wording a decision chose, or nothing for a flag or rejection. Accepting
/// a record means accepting its wording, which may itself be another choice.
std::optional<Wording> chosenWording(const ProjectRecord& decision, const RecordsById& byId) {
    if (hasAction(decision, "flag") || hasAction(decision, "reject")) return std::nullopt;
    // The Greek that the person deciding had in front of them comes first.
    std::string source = decision.body.text("source");
    const ProjectRecord* record = &decision;
    // Records only refer to earlier ones, so this always ends; the limit is
    // for damaged data.
    for (std::size_t steps = 0; steps <= byId.size(); ++steps) {
        if (source.empty()) source = record->body.text("source");
        if (record->body.has("text")) {
            return Wording{normalizeNfc(record->body.text("text")), source};
        }
        const auto next = byId.find(record->about());
        if (next == byId.end()) break;
        record = next->second;
    }
    return std::nullopt;
}

/// The wording that a flag or a rejection is about, or that another decision
/// chose. Nothing if a flag or rejection names no wording.
std::optional<Wording> discussedWording(const ProjectRecord& decision, const RecordsById& byId) {
    if (!hasAction(decision, "flag") && !hasAction(decision, "reject")) {
        return chosenWording(decision, byId);
    }
    const auto about = byId.find(decision.about());
    return about == byId.end() ? std::nullopt : chosenWording(*about->second, byId);
}

/// Whether a decision is for a wording that was rejected, or for one that was
/// made from it.
bool isOpposed(const ProjectRecord& decision,
               const std::set<std::string>& rejected,
               const RecordsById& byId) {
    const ProjectRecord* record = &decision;
    for (std::size_t steps = 0; steps <= byId.size(); ++steps) {
        const auto wording = discussedWording(*record, byId);
        if (wording && rejected.count(wording->text)) return true;
        const auto next = byId.find(record->about());
        if (next == byId.end()) return false;
        record = next->second;
    }
    return false;
}

/// Whether an important check failed on the chosen wording, or on anything it
/// was made from.
bool failedCheck(const ProjectRecord& decision,
                 const std::optional<Wording>& wording,
                 const RecordsById& byId,
                 const std::set<std::string>& failedIds,
                 const std::set<std::string>& failedTexts) {
    if (failedIds.empty()) return false;
    if (wording && failedTexts.count(wording->text)) return true;
    const ProjectRecord* record = &decision;
    for (std::size_t steps = 0; steps <= byId.size(); ++steps) {
        if (failedIds.count(record->id)) return true;
        const auto next = byId.find(record->about());
        if (next == byId.end()) return false;
        record = next->second;
    }
    return false;
}

std::set<std::string> replacedIds(const std::vector<ProjectRecord>& records) {
    std::set<std::string> out;
    for (const auto& record : records) {
        out.insert(record.replaces.begin(), record.replaces.end());
        // A new draft that answers a rejection ends it.
        if (record.kind != RecordKind::Draft) continue;
        if (const Json* answers = record.body.find("answers")) {
            for (const Json& answer : answers->items()) out.insert(answer.string());
        }
    }
    return out;
}

} // namespace

std::string verseStateName(VerseState state) {
    for (const auto& item : kStateNames) {
        if (item.state == state) return item.name;
    }
    return "";
}

bool verseStateFromName(const std::string& name, VerseState& out) {
    for (const auto& item : kStateNames) {
        if (name == item.name) {
            out = item.state;
            return true;
        }
    }
    return false;
}

std::set<std::string> rejectedTexts(const std::vector<ProjectRecord>& records) {
    RecordsById byId;
    for (const auto& record : records) byId[record.id] = &record;
    // A later decision about the same wording takes the place of a rejection.
    std::set<std::string> takenBack;
    for (const auto& record : records) {
        if (!isDecision(record) || record.replaces.empty()) continue;
        const auto wording = discussedWording(record, byId);
        for (const auto& id : record.replaces) {
            const auto earlier = byId.find(id);
            if (!wording || earlier == byId.end()) continue;
            const auto before = discussedWording(*earlier->second, byId);
            if (before && before->text == wording->text) takenBack.insert(id);
        }
    }
    std::set<std::string> out;
    for (const auto& record : records) {
        if (!hasAction(record, "reject") || takenBack.count(record.id)) continue;
        if (const auto wording = discussedWording(record, byId)) out.insert(wording->text);
    }
    return out;
}

std::vector<ProjectRecord> liveDecisions(const std::vector<ProjectRecord>& records) {
    const std::set<std::string> replaced = replacedIds(records);
    std::vector<ProjectRecord> out;
    std::copy_if(records.begin(), records.end(), std::back_inserter(out),
                 [&](const ProjectRecord& record) {
                     return isDecision(record) && !replaced.count(record.id);
                 });
    return out;
}

ApprovalCount countApprovals(const std::vector<ProjectRecord>& records,
                             const ReviewPolicy& policy) {
    RecordsById byId;
    for (const auto& record : records) byId[record.id] = &record;
    const std::set<std::string> replaced = replacedIds(records);

    std::set<std::string> failedIds;
    std::set<std::string> failedTexts;
    for (const auto& record : records) {
        if (record.kind != RecordKind::Check || replaced.count(record.id) ||
            record.body.text("result") != "fail") {
            continue;
        }
        const Json* important = record.body.find("important");
        if (!important || !important->boolean()) continue;
        failedIds.insert(record.about());
        const auto checked = byId.find(record.about());
        if (checked != byId.end()) {
            if (const auto wording = chosenWording(*checked->second, byId)) {
                failedTexts.insert(wording->text);
            }
        }
    }

    ApprovalCount out;
    out.needed = policy.reviewers;
    std::set<std::string> people;
    for (const auto& record : records) {
        if (!isDecision(record) || replaced.count(record.id) || hasAction(record, "flag") ||
            hasAction(record, "reject")) {
            continue;
        }
        people.insert(record.author);
        if (failedCheck(record, chosenWording(record, byId), byId, failedIds, failedTexts)) {
            out.needed = std::max(policy.reviewers, policy.reviewersFlagged);
        }
    }
    out.given = static_cast<int>(people.size());
    return out;
}

VerseResult evaluateVerse(const std::vector<ProjectRecord>& records,
                          const ReviewPolicy& policy,
                          const std::string& currentSource) {
    RecordsById byId;
    for (const auto& record : records) byId[record.id] = &record;
    const std::set<std::string> replaced = replacedIds(records);

    std::set<std::string> texts;
    std::set<std::string> people;    // who chose a wording or asked something
    std::set<std::string> rejected;  // wordings, by the decisions that count
    bool allRejected = false;        // somebody rejected the verse as a whole
    bool hasDraft = false;
    bool flagged = false;
    bool settled = false;
    bool sourceChanged = false;
    std::vector<std::pair<const ProjectRecord*, std::optional<Wording>>> decisions;
    for (const auto& record : records) {
        if (record.kind == RecordKind::Draft) hasDraft = true;
        if (!isDecision(record) || replaced.count(record.id)) continue;
        if (hasAction(record, "reject")) {
            const auto about = discussedWording(record, byId);
            if (about) rejected.insert(about->text);
            else allRejected = true;
            continue;
        }
        auto wording = chosenWording(record, byId);
        people.insert(record.author);
        flagged = flagged || hasAction(record, "flag");
        settled = settled || record.kind == RecordKind::Settle;
        if (wording) {
            texts.insert(wording->text);
            if (!currentSource.empty() && wording->source != currentSource) {
                sourceChanged = true;
            }
        }
        decisions.emplace_back(&record, std::move(wording));
    }

    // The first rule that applies gives the state.
    if (!hasDraft && texts.empty()) return {VerseState::NoDraft, ""};
    if (sourceChanged) return {VerseState::Recheck, ""};
    if (decisions.empty()) {
        if (rejected.empty() && !allRejected) return {VerseState::ToReview, ""};
        // Another model's draft may still be good.
        const auto everRejected = rejectedTexts(records);
        const bool draftLeft =
            !allRejected &&
            std::any_of(records.begin(), records.end(), [&](const ProjectRecord& record) {
                return record.kind == RecordKind::Draft &&
                       !everRejected.count(normalizeNfc(record.body.text("text")));
            });
        return {draftLeft ? VerseState::ToReview : VerseState::Redraft, ""};
    }
    // A rejected wording only matters to those who want it, or a part of it.
    const bool opposed =
        allRejected || std::any_of(decisions.begin(), decisions.end(), [&](const auto& item) {
            return isOpposed(*item.first, rejected, byId);
        });
    if (texts.size() > 1 || opposed || (flagged && people.size() > 1)) {
        return {VerseState::ToSettle, ""};
    }

    const ApprovalCount approvals = countApprovals(records, policy);
    if (flagged || texts.empty() ||
        (!settled && approvals.given < approvals.needed)) {
        return {VerseState::SecondReview, ""};
    }
    return {VerseState::Approved, *texts.begin()};
}

ReviewPolicy combinedPolicy(const std::vector<ProjectRecord>& livePolicies) {
    ReviewPolicy out;
    bool first = true;
    for (const auto& record : livePolicies) {
        ReviewPolicy policy;
        if (const Json* count = record.body.find("reviewers")) {
            policy.reviewers = static_cast<int>(count->integer());
        }
        if (const Json* count = record.body.find("reviewers_flagged")) {
            policy.reviewersFlagged = static_cast<int>(count->integer());
        }
        out.reviewers = first ? policy.reviewers : std::max(out.reviewers, policy.reviewers);
        out.reviewersFlagged = first ? policy.reviewersFlagged
                                     : std::max(out.reviewersFlagged, policy.reviewersFlagged);
        first = false;
    }
    return out;
}

namespace {

/// The newest wording that isn't rejected, those of people and the main model
/// first. Records that somebody shouldn't see yet are passed over.
std::string bestWording(const std::vector<ProjectRecord>& records,
                        const std::function<bool(const ProjectRecord&)>& isMain,
                        const std::function<bool(const ProjectRecord&)>& isHidden) {
    constexpr int kRejectedPlace = 1000;  // after all others
    const auto rejected = rejectedTexts(records);
    std::string best;
    int bestPlace = 0;
    for (auto record = records.rbegin(); record != records.rend(); ++record) {
        const bool draft = record->kind == RecordKind::Draft;
        if (!draft && !isDecision(*record)) continue;
        if (isHidden && isHidden(*record)) continue;
        const std::string text = record->body.text("text");
        if (text.empty()) continue;
        int place = 1;
        if (draft && !isMain) place = draftPlace(*record);
        if (draft && isMain && !isMain(*record)) place = draftPlace(*record) + 1;
        if (rejected.count(normalizeNfc(text))) place += kRejectedPlace;
        if (best.empty() || place < bestPlace) {
            best = text;
            bestPlace = place;
        }
    }
    return best;
}

} // namespace

std::string currentWording(const VerseResult& result,
                           const std::vector<ProjectRecord>& records,
                           const std::function<bool(const ProjectRecord&)>& isMain) {
    return !result.text.empty() ? result.text : bestWording(records, isMain, nullptr);
}

bool needsOwnOpinion(VerseState state,
                     const std::vector<ProjectRecord>& records,
                     const std::string& person) {
    if (state != VerseState::SecondReview) return false;
    // Whoever only rejected a draft can still decide about the others.
    const auto decisions = liveDecisions(records);
    return std::none_of(decisions.begin(), decisions.end(), [&](const ProjectRecord& record) {
        return record.author == person && !hasAction(record, "reject");
    });
}

std::string wordingSeenBy(const std::string& person,
                          const VerseResult& result,
                          const std::vector<ProjectRecord>& records) {
    if (!needsOwnOpinion(result.state, records, person)) return currentWording(result, records);
    return bestWording(records, nullptr, [&](const ProjectRecord& record) {
        return isDecision(record) && record.author != person;
    });
}

} // namespace verdad
