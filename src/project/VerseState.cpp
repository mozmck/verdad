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

std::vector<ProjectRecord> liveDecisions(const std::vector<ProjectRecord>& records) {
    const std::set<std::string> replaced = replacedIds(records);
    std::vector<ProjectRecord> out;
    std::copy_if(records.begin(), records.end(), std::back_inserter(out),
                 [&](const ProjectRecord& record) {
                     return isDecision(record) && !replaced.count(record.id);
                 });
    return out;
}

VerseResult evaluateVerse(const std::vector<ProjectRecord>& records,
                          const ReviewPolicy& policy,
                          const std::string& currentSource) {
    RecordsById byId;
    for (const auto& record : records) byId[record.id] = &record;
    const std::set<std::string> replaced = replacedIds(records);

    std::set<std::string> texts;
    std::set<std::string> people;
    bool hasDraft = false;
    bool reviewed = false;
    bool flagged = false;
    bool rejected = false;
    bool settled = false;
    bool sourceChanged = false;
    std::vector<std::pair<const ProjectRecord*, std::optional<Wording>>> decisions;
    for (const auto& record : records) {
        if (record.kind == RecordKind::Draft) hasDraft = true;
        if (!isDecision(record) || replaced.count(record.id)) continue;
        auto wording = chosenWording(record, byId);
        reviewed = true;
        people.insert(record.author);
        flagged = flagged || hasAction(record, "flag");
        rejected = rejected || hasAction(record, "reject");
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
    if (!reviewed) return {VerseState::ToReview, ""};
    if (texts.size() > 1 || (rejected && !texts.empty()) ||
        (flagged && people.size() > 1)) {
        return {VerseState::ToSettle, ""};
    }
    if (rejected && !flagged) return {VerseState::Redraft, ""};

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
    const bool needsMore = std::any_of(
        decisions.begin(), decisions.end(), [&](const auto& item) {
            return failedCheck(*item.first, item.second, byId, failedIds, failedTexts);
        });
    const int needed = needsMore ? std::max(policy.reviewers, policy.reviewersFlagged)
                                 : policy.reviewers;
    if (flagged || texts.empty() ||
        (!settled && static_cast<int>(people.size()) < needed)) {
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

std::string currentWording(const VerseResult& result,
                           const std::vector<ProjectRecord>& records) {
    if (!result.text.empty()) return result.text;
    for (auto record = records.rbegin(); record != records.rend(); ++record) {
        if (record->kind == RecordKind::Draft || record->kind == RecordKind::Review ||
            record->kind == RecordKind::Settle) {
            const std::string text = record->body.text("text");
            if (!text.empty()) return text;
        }
    }
    return "";
}

} // namespace verdad
