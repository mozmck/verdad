#ifndef VERDAD_PROJECT_DATABASE_H
#define VERDAD_PROJECT_DATABASE_H

#include "project/ProjectRecord.h"
#include "project/VerseState.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <iosfwd>
#include <map>
#include <set>
#include <string>
#include <vector>

struct sqlite3;

namespace verdad {

/// A translation project: an SQLite file holding every record of the work.
/// Records are only ever added, so two copies are merged by giving each one
/// the records it lacks. Use an object from one thread at a time.
class ProjectDatabase {
public:
    enum class AddResult {
        Added,
        AlreadyHere,
        MissingReference,  // it refers to a record this copy doesn't have
        Refused,
    };

    struct StoredRecord {
        std::int64_t position = 0;  // order of arrival in this copy
        ProjectRecord record;
    };

    struct ImportResult {
        bool ok = false;
        int added = 0;
        int alreadyHere = 0;
        std::map<std::string, int> addedByAuthor;
        std::string error;
    };

    /// How far another copy and this one have exchanged records.
    struct PeerPosition {
        std::int64_t received = 0;  // last of their records we have
        std::int64_t sent = 0;      // last of our records they have
    };

    ProjectDatabase() = default;
    ~ProjectDatabase();
    ProjectDatabase(const ProjectDatabase&) = delete;
    ProjectDatabase& operator=(const ProjectDatabase&) = delete;

    /// Make a new project. Fails if the file already exists.
    bool create(const std::filesystem::path& path,
                const std::string& name,
                const std::string& language);
    bool open(const std::filesystem::path& path);
    void close();
    bool isOpen() const { return db_ != nullptr; }

    /// Why the last call failed, in words for the user.
    const std::string& lastError() const { return error_; }

    std::string name() const { return value("name"); }
    std::string language() const { return value("language"); }

    /// Tell the project how to get the fingerprint of a Greek verse. The
    /// version identifies the text; states are worked out again when it
    /// differs from the last one used. Without this, changes to the Greek
    /// aren't noticed.
    bool setSource(const std::string& version, std::function<std::string(int)> fingerprint);

    AddResult add(const ProjectRecord& record);

    bool find(const std::string& id, ProjectRecord& out) const;

    /// Every record of a verse, in order of arrival.
    std::vector<ProjectRecord> recordsForVerse(int verse) const;

    /// Records of one kind that nothing has replaced. If two people changed
    /// the same thing separately, both of their records are here.
    std::vector<ProjectRecord> liveRecords(RecordKind kind) const;

    ReviewPolicy reviewPolicy() const;

    VerseResult verseResult(int verse) const;

    /// Results for the verses from first to last that have any work.
    std::map<int, VerseResult> verseResults(int first, int last) const;

    /// Work out the state of every verse again.
    bool rebuildStates();

    /// Records that arrived after a position, for passing to another copy.
    /// Records that came from exceptPeer are left out.
    bool recordsAfter(std::int64_t position,
                      const std::string& exceptPeer,
                      std::vector<StoredRecord>& out);
    std::int64_t lastPosition() const;

    /// Add records received from another copy: all of them or none. They may
    /// be in any order.
    ImportResult addAll(const std::vector<ProjectRecord>& records, const std::string& peer);

    /// Add records from a file with one JSON record on each line. A trial run
    /// changes nothing but gives the same result, to show before importing.
    ImportResult importRecords(std::istream& in, const std::string& peer, bool trialRun);

    /// Write every record after a position, one JSON record on each line.
    bool exportRecords(std::ostream& out, std::int64_t afterPosition = 0);

    PeerPosition peerPosition(const std::string& peer) const;

    /// Remember how far an exchange got. Positions never move backwards.
    bool setPeerPosition(const std::string& peer, const PeerPosition& position);

private:
    class Transaction;

    bool fail(const std::string& message);
    bool failFromDatabase(const std::string& what);
    bool execute(const char* sql);
    bool readFormat();
    std::string value(const std::string& key) const;
    bool setValue(const std::string& key, const std::string& value);

    /// Check a record against the ones it refers to.
    AddResult checkReferences(const ProjectRecord& record);
    /// Add without a transaction of its own and without updating states.
    AddResult insert(const ProjectRecord& record, const std::string& peer);
    /// Note which states a new record can change.
    void noteChange(const ProjectRecord& record);
    bool updateChangedStates();
    bool updateState(int verse, const ReviewPolicy& policy);
    ImportResult addAll(const std::vector<ProjectRecord>& records,
                        const std::string& peer,
                        bool trialRun);

    sqlite3* db_ = nullptr;
    std::string error_;
    std::function<std::string(int)> fingerprint_;
    std::set<int> changedVerses_;
    bool policyChanged_ = false;
};

} // namespace verdad

#endif // VERDAD_PROJECT_DATABASE_H
