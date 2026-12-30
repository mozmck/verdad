#include "project/Reviewer.h"

#include "app/Translations.h"

#include "project/DraftText.h"
#include "project/GreekSource.h"
#include "project/ProjectDatabase.h"
#include "project/UnicodeText.h"

#include <algorithm>
#include <map>
#include <set>
#include <tuple>
#include <utility>

namespace verdad {
namespace {

bool isAction(const ProjectRecord& record, const char* action) {
    return record.kind == RecordKind::Review && record.body.text("action") == action;
}

/// The record that has the wording a record chose: itself, or the one it
/// accepted, however many steps away. Null if it chose none.
const ProjectRecord* wordingOf(const ProjectRecord& record,
                               const std::map<std::string, const ProjectRecord*>& byId) {
    if (isAction(record, "flag") || isAction(record, "reject")) return nullptr;
    const ProjectRecord* at = &record;
    for (std::size_t steps = 0; steps <= byId.size(); ++steps) {
        if (at->body.has("text")) return at;
        const auto next = byId.find(at->about());
        if (next == byId.end()) return nullptr;
        at = next->second;
    }
    return nullptr;
}

std::vector<std::string> reasonsOf(const ProjectRecord& record) {
    std::vector<std::string> out;
    if (const Json* reasons = record.body.find("reasons")) {
        for (const Json& reason : reasons->items()) out.push_back(reason.string());
    }
    return out;
}

std::string withoutSpace(std::string word) {
    while (!word.empty() && word.back() == ' ') word.pop_back();
    return word;
}

} // namespace

std::string reviewReasonLabel(const std::string& id) {
    for (const auto& reason : kReviewReasons) {
        if (id == reason.id) return tr(reason.label);
    }
    return id;
}

const VerseWording* VerseReview::wording(const std::string& id) const {
    const auto found = std::find_if(wordings.begin(), wordings.end(),
                                    [&](const VerseWording& item) { return item.id == id; });
    return found == wordings.end() ? nullptr : &*found;
}

Reviewer::Reviewer(ProjectDatabase& project, const GreekSource& greek, std::string person)
    : project_(project)
    , greek_(greek)
    , person_(std::move(person)) {}

std::string Reviewer::modelOf(const ProjectRecord& draft) const {
    const std::string run = draft.body.text("run");
    std::string& model = runModels_[run];
    if (model.empty()) {
        ProjectRecord record;
        model = project_.find(runRecordId(run), record) ? draftingModelName(record) : run;
    }
    return model;
}

bool Reviewer::fail(const std::string& message) {
    error_ = message;
    return false;
}

std::vector<ReviewItem> Reviewer::items(int first, int last) const {
    const auto results = project_.verseResults(first, last);
    const ReviewPolicy policy = project_.reviewPolicy();
    std::vector<ReviewItem> out;
    for (const int verse : greek_.verses(first, last)) {
        ReviewItem item;
        item.verse = verse;
        const auto found = results.find(verse);
        if (found != results.end()) item.state = found->second.state;
        switch (item.state) {
        case VerseState::Recheck:
        case VerseState::ToReview:
        case VerseState::ToSettle:
            item.waitsForMe = true;
            break;
        case VerseState::SecondReview: {
            const auto records = project_.recordsForVerse(verse);
            item.approvals = countApprovals(records, policy);
            item.waitsForMe = needsOwnOpinion(item.state, records, person_);
            break;
        }
        case VerseState::NoDraft:
        case VerseState::Redraft:
        case VerseState::Approved:
            break;
        }
        out.push_back(item);
    }
    return out;
}

VerseReview Reviewer::look(int verse) const {
    VerseReview out;
    out.result = project_.verseResult(verse);
    const auto records = project_.recordsForVerse(verse);
    const auto decisions = liveDecisions(records);
    std::map<std::string, const ProjectRecord*> byId;
    for (const auto& record : records) byId[record.id] = &record;
    std::set<std::string> live;
    for (const auto& decision : decisions) {
        live.insert(decision.id);
        // Whoever only rejected a draft can still decide about the others.
        out.decided = out.decided ||
                      (decision.author == person_ && !isAction(decision, "reject"));
    }
    const bool hideOthers = needsOwnOpinion(out.result.state, records, person_);
    if (out.result.state == VerseState::SecondReview) {
        out.approvals = countApprovals(records, project_.reviewPolicy());
    }

    const auto rejected = rejectedTexts(records);
    auto isRejected = [&](const ProjectRecord& wording) {
        return rejected.count(normalizeNfc(wording.body.text("text"))) > 0;
    };
    std::string mine;
    std::string approved;
    std::string mainDraft;
    int mainPlace = 0;
    std::map<std::string, std::vector<std::string>> acceptedBy;
    for (const auto& record : records) {
        const bool draft = record.kind == RecordKind::Draft;
        const bool counts = draft || live.count(record.id) > 0;
        const bool byPerson = !draft && record.kind != RecordKind::Check;
        const auto* wording = counts ? wordingOf(record, byId) : nullptr;

        // Flags and rejections are questions to the others, so they are shown.
        if (counts && byPerson && wording && hideOthers) {
            ++out.hiddenDecisions;
            continue;
        }
        if (wording) {
            if (record.author == person_) mine = wording->id;
            if (wording->body.text("text") == out.result.text) approved = wording->id;
            if (wording == &record) {
                VerseWording item;
                item.id = record.id;
                item.text = record.body.text("text");
                item.author = draft ? modelOf(record) : record.author;
                item.madeAt = record.madeAt;
                item.isDraft = draft;
                item.place = draft ? draftPlace(record) : 1;
                item.rejected = isRejected(record);
                if (draft && !item.rejected && (mainDraft.empty() || item.place <= mainPlace)) {
                    mainDraft = record.id;
                    mainPlace = item.place;
                }
                out.wordings.push_back(std::move(item));
            } else {
                acceptedBy[wording->id].push_back(record.author);
                // It may be an older edit that only this decision keeps.
                if (!out.wording(wording->id) && wording->kind != RecordKind::Draft) {
                    VerseWording item;
                    item.id = wording->id;
                    item.text = wording->body.text("text");
                    item.author = wording->author;
                    item.madeAt = wording->madeAt;
                    item.rejected = isRejected(*wording);
                    out.wordings.push_back(std::move(item));
                }
            }
        }

        VerseRemark remark;
        remark.author = record.author;
        remark.madeAt = record.madeAt;
        remark.reasons = reasonsOf(record);
        remark.text = record.body.text("comment");
        bool shown = false;
        if (record.kind == RecordKind::Comment) {
            remark.text = record.body.text("text");
            shown = true;
        } else if (counts && record.kind == RecordKind::Settle) {
            remark.kind = VerseRemark::Kind::FinalDecision;
            remark.text = record.body.text("reason");
            shown = true;
        } else if (isAction(record, "flag") && counts) {
            remark.kind = VerseRemark::Kind::Flag;
            shown = true;
        } else if (isAction(record, "reject")) {
            // Also once it is answered: it explains the new draft.
            remark.kind = VerseRemark::Kind::Rejection;
            shown = true;
        } else if (counts && byPerson && (!remark.text.empty() || !remark.reasons.empty())) {
            remark.kind = VerseRemark::Kind::WithDecision;
            shown = true;
        }
        if (shown) out.remarks.push_back(std::move(remark));
    }

    for (auto& item : out.wordings) item.acceptedBy = acceptedBy[item.id];
    for (const auto& record : records) {
        if (record.kind != RecordKind::Check || record.body.text("result") == "pass") continue;
        for (auto& item : out.wordings) {
            if (item.id != record.about()) continue;
            item.problems.push_back(
                {record.body.text("result") == "fail", record.body.text("message")});
        }
    }
    std::reverse(out.wordings.begin(), out.wordings.end());
    out.startId = !mine.empty() ? mine : !approved.empty() ? approved : mainDraft;
    if (out.startId.empty() && !out.wordings.empty()) out.startId = out.wordings.front().id;
    return out;
}

std::string Reviewer::wordingNow(int verse) const {
    return wordingSeenBy(person_, project_.verseResult(verse), project_.recordsForVerse(verse));
}

std::vector<DraftColumn> Reviewer::draftColumns(int first, int last) const {
    struct Use {
        std::string time;  // of the model's last draft
        int place = 1;     // that it had then
    };
    std::map<std::pair<std::string, int>, DraftColumn> columns;
    std::map<std::string, Use> uses;  // by model
    for (const int verse : greek_.verses(first, last)) {
        std::map<std::string, int> ages;
        VerseReview review = look(verse);
        for (auto& wording : review.wordings) {
            if (!wording.isDraft) continue;
            const std::string model = wording.author;
            const int age = ages[model]++;
            Use& use = uses[model];
            if (wording.madeAt >= use.time) use = {wording.madeAt, wording.place};
            auto& column = columns[{model, age}];
            column.model = model;
            column.age = age;
            column.drafts.emplace(verse, std::move(wording));
        }
    }

    // The model that was used last in each place. If they all had the first
    // place, they didn't draft together, and the last two are compared.
    std::vector<std::string> byTime;  // the last one used first
    for (const auto& item : uses) byTime.push_back(item.first);
    std::sort(byTime.begin(), byTime.end(), [&](const std::string& a, const std::string& b) {
        return std::tie(uses[a].time, a) > std::tie(uses[b].time, b);
    });
    std::map<int, std::string> inPlace;
    for (const auto& model : byTime) inPlace.emplace(uses[model].place, model);
    std::set<std::string> usual;
    for (const auto& item : inPlace) usual.insert(item.second);
    if (inPlace.size() == 1) {
        usual.insert(byTime.begin(), byTime.begin() + std::min<std::ptrdiff_t>(
                                                          2, static_cast<std::ptrdiff_t>(
                                                                 byTime.size())));
    }

    std::vector<DraftColumn> out;
    for (auto& item : columns) {
        DraftColumn& column = item.second;
        column.usual = usual.count(column.model) && column.age < (usual.size() == 1 ? 2 : 1);
        out.push_back(std::move(column));
    }
    std::stable_sort(out.begin(), out.end(), [&](const DraftColumn& a, const DraftColumn& b) {
        return uses[a.model].place < uses[b.model].place;
    });
    return out;
}

bool Reviewer::save(const ProjectRecord& record) {
    if (person_.empty()) return fail(tr("Enter your name first."));
    return project_.add(record) == ProjectDatabase::AddResult::Added ||
           fail(project_.lastError());
}

bool Reviewer::putWording(int verse,
                          const std::string& baseId,
                          const std::string& text,
                          Json& body) {
    const std::string clean = cleanDraftText(text, project_.language());
    if (clean.empty()) return fail(tr("There is no wording yet. Write one first."));
    const std::string source = greek_.fingerprint(verse);
    if (source.empty()) return fail(tr("The Greek text doesn't have this verse."));
    body.set("source", source);

    ProjectRecord base;
    const bool hasBase = !baseId.empty() && project_.find(baseId, base);
    if (hasBase) body.set("about", base.id);
    if (!hasBase || base.body.text("text") != clean) body.set("text", clean);
    return true;
}

bool Reviewer::review(int verse, const std::string& baseId, Json body, const ReviewNote& note) {
    if (!baseId.empty()) body.set("about", baseId);
    const std::string comment = cleanDraftText(note.text, "");
    if (!comment.empty()) body.set("comment", comment);
    if (!note.reasons.empty()) {
        Json reasons = Json::array();
        for (const auto& reason : note.reasons) reasons.push(reason);
        body.set("reasons", std::move(reasons));
    }
    // A new decision takes the place of this person's earlier ones. Only when
    // one draft after the other is rejected, all of that counts.
    const bool rejecting = body.text("action") == "reject";
    std::vector<std::string> replaces;
    for (const auto& decision : liveDecisions(project_.recordsForVerse(verse))) {
        if (decision.kind == RecordKind::Review && decision.author == person_ &&
            !(rejecting && isAction(decision, "reject") && decision.about() != baseId)) {
            replaces.push_back(decision.id);
        }
    }
    return save(makeRecord(RecordKind::Review, verse, person_, std::move(body),
                           std::move(replaces)));
}

bool Reviewer::approve(int verse,
                       const std::string& baseId,
                       const std::string& text,
                       const ReviewNote& note) {
    Json body = Json::object();
    if (!putWording(verse, baseId, text, body)) return false;
    body.set("action", body.has("text") ? "edit" : "accept");
    return review(verse, body.text("about"), body, note);
}

bool Reviewer::flag(int verse, const std::string& baseId, const ReviewNote& note) {
    Json body = Json::object();
    body.set("action", "flag");
    return review(verse, baseId, body, note);
}

bool Reviewer::reject(int verse, const std::string& baseId, const ReviewNote& note) {
    Json body = Json::object();
    body.set("action", "reject");
    return review(verse, baseId, body, note);
}

bool Reviewer::decideFinally(int verse,
                             const std::string& baseId,
                             const std::string& text,
                             const std::string& reason) {
    Json body = Json::object();
    if (!putWording(verse, baseId, text, body)) return false;
    // A final decision names either a wording that is there or a new one.
    if (body.has("text")) {
        Json withText = Json::object();
        withText.set("text", body.text("text"));
        withText.set("source", body.text("source"));
        body = withText;
    }
    const std::string why = cleanDraftText(reason, "");
    if (why.empty()) return fail(tr("Give a reason for the final decision."));
    body.set("reason", why);
    std::vector<std::string> replaces;
    for (const auto& decision : liveDecisions(project_.recordsForVerse(verse))) {
        replaces.push_back(decision.id);
    }
    return save(makeRecord(RecordKind::Settle, verse, person_, std::move(body),
                           std::move(replaces)));
}

bool Reviewer::comment(int verse, const std::string& baseId, const std::string& text) {
    Json body = Json::object();
    const std::string clean = cleanDraftText(text, "");
    if (clean.empty()) return fail(tr("Write the comment first."));
    body.set("text", clean);
    if (!baseId.empty()) body.set("about", baseId);
    return save(makeRecord(RecordKind::Comment, verse, person_, std::move(body)));
}

std::vector<std::string> wordPieces(const std::string& text) {
    std::vector<std::string> out;
    for (const char c : text) {
        if (out.empty() || (c != ' ' && !out.back().empty() && out.back().back() == ' ')) {
            out.emplace_back();
        }
        out.back() += c;
    }
    return out;
}

std::vector<TextPart> markChanges(const std::string& text, const std::string& other) {
    const auto a = wordPieces(text);
    const auto b = wordPieces(other);
    // Length of the longest common part of what is left of each.
    std::vector<std::vector<std::size_t>> common(a.size() + 1,
                                                 std::vector<std::size_t>(b.size() + 1));
    auto same = [&](std::size_t i, std::size_t j) {
        return withoutSpace(a[i]) == withoutSpace(b[j]);
    };
    for (std::size_t i = a.size(); i-- > 0;) {
        for (std::size_t j = b.size(); j-- > 0;) {
            common[i][j] = same(i, j) ? common[i + 1][j + 1] + 1
                                      : std::max(common[i + 1][j], common[i][j + 1]);
        }
    }
    std::vector<TextPart> out;
    auto put = [&](const std::string& word, bool marked) {
        if (out.empty() || out.back().marked != marked) out.push_back({"", marked});
        out.back().text += word;
    };
    for (std::size_t i = 0, j = 0; i < a.size();) {
        if (j < b.size() && same(i, j)) {
            put(a[i++], false);
            ++j;
        } else if (j < b.size() && common[i][j + 1] >= common[i + 1][j]) {
            ++j;
        } else {
            put(a[i++], true);
        }
    }
    return out;
}

std::vector<TextPart> markFewChanges(const std::string& text, const std::string& other) {
    const auto out = markChanges(text, other);
    std::size_t same = 0;
    for (const auto& part : out) {
        if (!part.marked) same += wordPieces(part.text).size();
    }
    if (same * 2 < std::max(wordPieces(text).size(), wordPieces(other).size())) {
        return {{text, false}};
    }
    return out;
}

} // namespace verdad
