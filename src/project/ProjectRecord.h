#ifndef VERDAD_PROJECT_RECORD_H
#define VERDAD_PROJECT_RECORD_H

#include "project/Json.h"

#include <string>
#include <vector>

namespace verdad {

/// See doc/translation-project-design.md for what each kind holds.
enum class RecordKind {
    Run,
    Draft,
    Check,
    Review,
    Settle,
    Comment,
    Term,
    Person,
    Assign,
    Policy,
};

/// One piece of work on a translation. Records are added to a project and
/// never changed; a later record can take the place of an earlier one.
struct ProjectRecord {
    std::string id;
    RecordKind kind = RecordKind::Comment;
    int verse = 0;  // BBCCCVVV, or 0 when the record isn't about one verse
    std::string author;
    std::string madeAt;  // UTC, for display only
    std::vector<std::string> replaces;  // sorted
    Json body = Json::object();

    /// ID of the record this one is about, or "".
    std::string about() const { return body.text("about"); }

    bool operator==(const ProjectRecord& other) const;
    bool operator!=(const ProjectRecord& other) const { return !(*this == other); }
};

std::string recordKindName(RecordKind kind);
bool recordKindFromName(const std::string& name, RecordKind& out);

/// Check a record by itself: its ID, verse, author, and required contents.
bool validateRecord(const ProjectRecord& record, std::string& error);

Json recordToJson(const ProjectRecord& record);

/// Read and check a record.
bool recordFromJson(const Json& json, ProjectRecord& out, std::string& error);

/// The time now, as records keep it: UTC, such as "2027-01-11T15:02:09Z".
std::string utcNow();

/// A new record made now. Text in the body is normalized (NFC).
ProjectRecord makeRecord(RecordKind kind,
                         int verse,
                         const std::string& author,
                         Json body,
                         std::vector<std::string> replaces = {});

/// The author of a draft is its run, written "run:" and the name of the run.
constexpr const char* kRunAuthorPrefix = "run:";

/// The first record of a drafting run. Its ID comes from the run's name, so
/// a name can only be used once. A later record with the same run name can
/// replace it, for example to add the number of tokens used.
ProjectRecord makeRun(const std::string& run, const std::string& author, Json body);

/// A draft of one verse. Its ID comes from the run and the verse, so adding
/// the same draft twice does nothing. The answers are IDs of rejections that
/// this draft responds to.
ProjectRecord makeDraft(const std::string& run,
                        int verse,
                        const std::string& text,
                        const std::string& source,
                        const std::vector<std::string>& answers = {},
                        int place = 1);

/// When several models draft together, the main one has the first place. Its
/// drafts are shown before those of the others.
int draftPlace(const ProjectRecord& draft);

/// A model and how long it may think, such as "gemini-4-carbon, low thinking".
/// This is what tells the drafts of different models apart.
std::string draftingModelName(const std::string& model, const std::string& effort);

/// The same for the model of a drafting run.
std::string draftingModelName(const ProjectRecord& run);

std::string runRecordId(const std::string& run);
std::string draftRecordId(const std::string& run, int verse);

} // namespace verdad

#endif // VERDAD_PROJECT_RECORD_H
