#include "project/ProjectRecord.h"

#include "app/Translations.h"
#include "project/Digest.h"
#include "project/UnicodeText.h"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <initializer_list>

namespace verdad {
namespace {

struct KindName {
    RecordKind kind;
    const char* name;
};

constexpr KindName kKindNames[] = {
    {RecordKind::Run, "run"},
    {RecordKind::Draft, "draft"},
    {RecordKind::Check, "check"},
    {RecordKind::Review, "review"},
    {RecordKind::Settle, "settle"},
    {RecordKind::Comment, "comment"},
    {RecordKind::Term, "term"},
    {RecordKind::Person, "person"},
    {RecordKind::Assign, "assign"},
    {RecordKind::Policy, "policy"},
};

bool isBlank(const std::string& text) {
    return std::all_of(text.begin(), text.end(), [](unsigned char c) {
        return c == ' ' || c == '\t' || c == '\n' || c == '\r';
    });
}

bool isRunAuthor(const std::string& author) {
    return author.compare(0, 4, kRunAuthorPrefix) == 0;
}

bool isOneOf(const std::string& value, std::initializer_list<const char*> choices) {
    return std::any_of(choices.begin(), choices.end(),
                       [&](const char* choice) { return value == choice; });
}

/// Match digits against a pattern in which 0 stands for any digit.
bool matchesPattern(const std::string& text, const std::string& pattern) {
    if (text.size() != pattern.size()) return false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const bool digit = text[i] >= '0' && text[i] <= '9';
        if (pattern[i] == '0' ? !digit : text[i] != pattern[i]) return false;
    }
    return true;
}

bool isVerseId(std::int64_t verse) {
    const std::int64_t book = verse / 1000000;
    const std::int64_t chapter = verse / 1000 % 1000;
    return book >= 1 && book <= 66 && chapter >= 1 && verse % 1000 >= 1;
}

bool isStrongNumber(const std::string& text) {
    if (text.size() < 2 || (text[0] != 'G' && text[0] != 'H')) return false;
    std::size_t i = 1;
    while (i < text.size() && text[i] >= '0' && text[i] <= '9') ++i;
    const std::size_t digits = i - 1;
    if (digits < 1 || digits > 5) return false;
    // Some lexicons split a number into G1234a, G1234b, and so on.
    return i == text.size() ||
           (i + 1 == text.size() && std::isalpha(static_cast<unsigned char>(text[i])));
}

class BodyCheck {
public:
    BodyCheck(const Json& body, std::string& error) : body_(body), error_(error) {}

    bool fail(const std::string& message) {
        error_ = message;
        return false;
    }

    bool optionalText(const char* name) {
        const Json* value = body_.find(name);
        return !value || value->isString() ||
               fail(tr("\"{name}\" must be text", {{"name", name}}));
    }

    bool requiredText(const char* name) {
        if (!optionalText(name)) return false;
        return !isBlank(body_.text(name)) ||
               fail(tr("\"{name}\" is missing", {{"name", name}}));
    }

    bool choice(const char* name, std::initializer_list<const char*> choices) {
        if (!requiredText(name)) return false;
        return isOneOf(body_.text(name), choices) ||
               fail(tr("\"{name}\" has an unknown value: {value}",
                       {{"name", name}, {"value", body_.text(name)}}));
    }

    bool optionalId(const char* name) {
        if (!body_.has(name)) return true;
        return (optionalText(name) && isUuid(body_.text(name))) ||
               fail(tr("\"{name}\" isn't a record ID", {{"name", name}}));
    }

    bool requiredId(const char* name) {
        return requiredText(name) && optionalId(name);
    }

    bool optionalIds(const char* name) {
        const Json* value = body_.find(name);
        if (!value) return true;
        const bool good = value->isArray() &&
            std::all_of(value->items().begin(), value->items().end(),
                        [](const Json& item) { return isUuid(item.string()); });
        return good || fail(tr("\"{name}\" must list record IDs", {{"name", name}}));
    }

    bool optionalBool(const char* name) {
        const Json* value = body_.find(name);
        return !value || value->isBool() ||
               fail(tr("\"{name}\" must be true or false", {{"name", name}}));
    }

    bool optionalCount(const char* name) {
        const Json* value = body_.find(name);
        return !value ||
               (value->isInteger() && value->integer() >= 1 && value->integer() <= 9) ||
               fail(tr("\"{name}\" must be a number from 1 to 9", {{"name", name}}));
    }

private:
    const Json& body_;
    std::string& error_;
};

bool validateReview(const Json& body, BodyCheck& check) {
    if (!check.choice("action", {"accept", "edit", "flag", "reject"}) ||
        !check.optionalText("comment") || !check.optionalText("source")) {
        return false;
    }
    const std::string action = body.text("action");
    if (action == "accept" ? !check.requiredId("about") : !check.optionalId("about")) {
        return false;
    }
    if (action == "edit") {
        if (!check.requiredText("text") || !check.requiredText("source")) return false;
        if (body.has("size") && !check.choice("size", {"minor", "meaning"})) return false;
    } else if (body.has("text")) {
        return check.fail(tr("only an edit can have its own wording"));
    }
    if (const Json* reasons = body.find("reasons")) {
        const bool good = reasons->isArray() &&
            std::all_of(reasons->items().begin(), reasons->items().end(),
                        [](const Json& reason) {
                            return isOneOf(reason.string(),
                                           {"meaning", "grammar", "term", "tr_reading",
                                            "style"});
                        });
        if (!good) return check.fail(tr("\"reasons\" has an unknown value"));
    }
    return true;
}

bool validateAssign(const Json& body, BodyCheck& check) {
    if (!check.requiredText("person") || !check.optionalCount("turn")) return false;
    const Json* ranges = body.find("verses");
    const bool good = ranges && ranges->isArray() && ranges->size() > 0 &&
        std::all_of(ranges->items().begin(), ranges->items().end(),
                    [](const Json& range) {
                        return range.isArray() && range.size() == 2 &&
                               isVerseId(range.items()[0].integer()) &&
                               isVerseId(range.items()[1].integer()) &&
                               range.items()[0].integer() <= range.items()[1].integer();
                    });
    return good || check.fail(tr("\"verses\" must list first and last verses"));
}

bool validateBody(const ProjectRecord& record, std::string& error) {
    const Json& body = record.body;
    BodyCheck check(body, error);
    switch (record.kind) {
    case RecordKind::Run:
        return check.requiredText("run") && check.requiredText("model");
    case RecordKind::Draft:
        return check.requiredText("text") && check.requiredText("run") &&
               check.requiredText("source") && check.optionalIds("answers") &&
               check.optionalCount("place");
    case RecordKind::Check:
        return check.requiredId("about") && check.requiredText("check") &&
               check.requiredText("version") &&
               check.choice("result", {"pass", "warn", "fail"}) &&
               check.optionalBool("important") && check.optionalText("message");
    case RecordKind::Review:
        return validateReview(body, check);
    case RecordKind::Settle:
        if (body.has("about") == body.has("text")) {
            return check.fail(tr("a final decision needs either \"about\" or \"text\""));
        }
        if (body.has("text") ? !(check.requiredText("text") && check.requiredText("source"))
                             : !(check.requiredId("about") && check.optionalText("source"))) {
            return false;
        }
        return check.requiredText("reason");
    case RecordKind::Comment:
        return check.requiredText("text") && check.optionalId("about");
    case RecordKind::Term:
        if (!check.requiredText("strong") || !check.requiredText("wording") ||
            !check.choice("status", {"proposed", "approved", "removed"}) ||
            !check.optionalText("note")) {
            return false;
        }
        return isStrongNumber(body.text("strong")) ||
               check.fail(tr("\"strong\" isn't a Strong's number"));
    case RecordKind::Person:
        if (!check.requiredText("person") || !check.requiredText("name") ||
            !check.optionalText("waiver_date")) {
            return false;
        }
        return !body.has("waiver_date") ||
               matchesPattern(body.text("waiver_date"), "0000-00-00") ||
               check.fail(tr("\"waiver_date\" must look like 2027-01-31"));
    case RecordKind::Assign:
        return validateAssign(body, check);
    case RecordKind::Policy:
        return check.optionalCount("reviewers") &&
               check.optionalCount("reviewers_flagged") && check.optionalText("style") &&
               check.optionalText("language_name") && check.optionalText("bible_name");
    }
    return check.fail(tr("unknown kind of record"));
}

/// Normalize every text value inside a JSON value.
Json normalizedJson(const Json& value) {
    if (value.isString()) return Json(normalizeNfc(value.string()));
    if (value.isArray()) {
        Json out = Json::array();
        for (const Json& item : value.items()) out.push(normalizedJson(item));
        return out;
    }
    if (value.isObject()) {
        Json out = Json::object();
        for (std::size_t i = 0; i < value.size(); ++i) {
            out.set(value.keys()[i], normalizedJson(value.items()[i]));
        }
        return out;
    }
    return value;
}

} // namespace

std::string utcNow() {
    const std::time_t now = std::time(nullptr);
    std::tm parts{};
#ifdef _WIN32
    gmtime_s(&parts, &now);
#else
    gmtime_r(&now, &parts);
#endif
    char text[32];
    std::strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%SZ", &parts);
    return text;
}

bool ProjectRecord::operator==(const ProjectRecord& other) const {
    return id == other.id && kind == other.kind && verse == other.verse &&
           author == other.author && madeAt == other.madeAt &&
           replaces == other.replaces && body == other.body;
}

std::string recordKindName(RecordKind kind) {
    for (const auto& item : kKindNames) {
        if (item.kind == kind) return item.name;
    }
    return "";
}

bool recordKindFromName(const std::string& name, RecordKind& out) {
    for (const auto& item : kKindNames) {
        if (name == item.name) {
            out = item.kind;
            return true;
        }
    }
    return false;
}

bool validateRecord(const ProjectRecord& record, std::string& error) {
    auto fail = [&](const std::string& message) {
        error = message;
        return false;
    };
    if (!isUuid(record.id)) return fail(tr("the record's ID isn't valid"));
    if (isBlank(record.author)) return fail(tr("the record has no author"));
    if (!matchesPattern(record.madeAt, "0000-00-00T00:00:00Z")) {
        return fail(tr("the record's time isn't valid"));
    }
    if (!record.body.isObject()) return fail(tr("the record has no contents"));

    for (std::size_t i = 0; i < record.replaces.size(); ++i) {
        const std::string& old = record.replaces[i];
        if (!isUuid(old) || old == record.id) return fail(tr("\"replaces\" isn't valid"));
        if (i > 0 && record.replaces[i - 1] >= old) {
            return fail(tr("\"replaces\" must be sorted without repeats"));
        }
    }

    const bool needsVerse =
        record.kind == RecordKind::Draft || record.kind == RecordKind::Check ||
        record.kind == RecordKind::Review || record.kind == RecordKind::Settle;
    if (needsVerse && record.verse == 0) return fail(tr("the record has no verse"));
    if (record.verse != 0) {
        if (!needsVerse && record.kind != RecordKind::Comment) {
            return fail(tr("this kind of record can't belong to one verse"));
        }
        if (!isVerseId(record.verse)) return fail(tr("the record's verse isn't valid"));
    }

    if (!validateBody(record, error)) return false;

    const bool byMachine =
        record.kind == RecordKind::Draft || record.kind == RecordKind::Check;
    if (byMachine != isRunAuthor(record.author)) {
        return fail(byMachine ? tr("the author must be a run")
                              : tr("the author must be a person"));
    }
    const std::string run = record.body.text("run");
    if (record.kind == RecordKind::Draft) {
        if (record.author != kRunAuthorPrefix + run) {
            return fail(tr("the draft's author doesn't match its run"));
        }
        if (record.id != draftRecordId(run, record.verse)) {
            return fail(tr("the draft's ID doesn't match its run and verse"));
        }
        if (!record.replaces.empty()) return fail(tr("a draft can't replace anything"));
    }
    if (record.kind == RecordKind::Run && record.replaces.empty() &&
        record.id != runRecordId(run)) {
        return fail(tr("the run's ID doesn't match its name"));
    }
    return true;
}

Json recordToJson(const ProjectRecord& record) {
    Json out = Json::object();
    out.set("id", record.id);
    out.set("kind", recordKindName(record.kind));
    out.set("verse", record.verse ? Json(record.verse) : Json());
    out.set("author", record.author);
    out.set("made_at", record.madeAt);
    Json replaces = Json::array();
    for (const auto& old : record.replaces) replaces.push(old);
    out.set("replaces", std::move(replaces));
    out.set("body", record.body);
    return out;
}

bool recordFromJson(const Json& json, ProjectRecord& out, std::string& error) {
    auto fail = [&](const std::string& message) {
        error = message;
        return false;
    };
    if (!json.isObject()) return fail(tr("this isn't a record"));

    // A field we don't know would be lost, so don't accept it silently.
    for (const auto& key : json.keys()) {
        if (!isOneOf(key, {"id", "kind", "verse", "author", "made_at", "replaces", "body"})) {
            return fail(tr("unknown field \"{name}\"; it may come from a newer version of Verdad",
                           {{"name", key}}));
        }
    }

    ProjectRecord record;
    record.id = json.text("id");
    if (!recordKindFromName(json.text("kind"), record.kind)) {
        return fail(tr("unknown kind of record \"{name}\"; it may come from a newer version of "
                       "Verdad",
                       {{"name", json.text("kind")}}));
    }
    const Json* verse = json.find("verse");
    if (verse && !verse->isNull()) {
        if (!isVerseId(verse->integer())) return fail(tr("the record's verse isn't valid"));
        record.verse = static_cast<int>(verse->integer());
    }
    record.author = json.text("author");
    record.madeAt = json.text("made_at");
    if (const Json* replaces = json.find("replaces")) {
        if (!replaces->isArray()) return fail(tr("\"replaces\" isn't valid"));
        for (const Json& old : replaces->items()) record.replaces.push_back(old.string());
        std::sort(record.replaces.begin(), record.replaces.end());
    }
    if (const Json* body = json.find("body")) record.body = *body;
    if (!validateRecord(record, error)) return false;
    out = std::move(record);
    return true;
}

ProjectRecord makeRecord(RecordKind kind,
                         int verse,
                         const std::string& author,
                         Json body,
                         std::vector<std::string> replaces) {
    ProjectRecord record;
    record.id = randomUuid();
    record.kind = kind;
    record.verse = verse;
    record.author = normalizeNfc(author);
    record.madeAt = utcNow();
    record.replaces = std::move(replaces);
    std::sort(record.replaces.begin(), record.replaces.end());
    record.replaces.erase(std::unique(record.replaces.begin(), record.replaces.end()),
                          record.replaces.end());
    record.body = normalizedJson(body);
    return record;
}

ProjectRecord makeRun(const std::string& run, const std::string& author, Json body) {
    body.set("run", run);
    ProjectRecord record = makeRecord(RecordKind::Run, 0, author, std::move(body));
    record.id = runRecordId(record.body.text("run"));
    return record;
}

ProjectRecord makeDraft(const std::string& run,
                        int verse,
                        const std::string& text,
                        const std::string& source,
                        const std::vector<std::string>& answers,
                        int place) {
    Json body = Json::object();
    body.set("run", run);
    body.set("text", text);
    body.set("source", source);
    if (!answers.empty()) {
        Json list = Json::array();
        for (const auto& answer : answers) list.push(answer);
        body.set("answers", std::move(list));
    }
    if (place > 1) body.set("place", place);
    ProjectRecord record =
        makeRecord(RecordKind::Draft, verse, kRunAuthorPrefix + run, std::move(body));
    record.id = draftRecordId(record.body.text("run"), verse);
    return record;
}

int draftPlace(const ProjectRecord& draft) {
    const Json* place = draft.body.find("place");
    return place && place->isInteger() ? static_cast<int>(place->integer()) : 1;
}

std::string draftingModelName(const std::string& model, const std::string& effort) {
    return effort.empty() ? model : model + ", " + effort + " thinking";
}

std::string draftingModelName(const ProjectRecord& run) {
    return draftingModelName(run.body.text("model"), run.body.text("effort"));
}

std::string runRecordId(const std::string& run) {
    return nameUuid("run:" + run);
}

std::string draftRecordId(const std::string& run, int verse) {
    return nameUuid("draft:" + std::to_string(verse) + ":" + run);
}

} // namespace verdad
