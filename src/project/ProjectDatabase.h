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
#include <utility>
#include <vector>

struct sqlite3;

namespace verdad {

/// An SQLite file holding every record of a translation project. Records are
/// only ever added, so two copies are merged by giving each one the records it
/// lacks. In Verdad this is one computer's own index of a ProjectFolder. Use an
/// object from one thread at a time.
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

    /// What became of records that were added as far as possible.
    struct PartialResult {
        bool ok = false;
        std::vector<AddResult> results;  // one for each record given
        std::map<std::string, int> addedByAuthor;
        int added = 0;
        std::vector<std::string> problems;  // why records were refused
        std::string error;
    };

    /// Called with new records just before they are saved. If it returns
    /// false, they aren't saved.
    using Journal =
        std::function<bool(const std::vector<ProjectRecord>& records, std::string& error)>;

    /// How far a file of records has been read.
    struct FilePosition {
        std::int64_t position = 0;
        std::string mark;  // identifies what comes before the position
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

    std::string name() const { return setting("name"); }
    std::string language() const { return setting("language"); }

    /// Facts about this copy, such as the project's name.
    std::string setting(const std::string& key) const;
    bool setSetting(const std::string& key, const std::string& value);

    void setJournal(Journal journal) { journal_ = std::move(journal); }

    /// Tell the project how to get the fingerprint of a Greek verse. The
    /// version identifies the text; states are worked out again when it
    /// differs from the last one used. Without this, changes to the Greek
    /// aren't noticed.
    bool setSource(const std::string& version, std::function<std::string(int)> fingerprint);

    AddResult add(const ProjectRecord& record);

    /// Change some of the project's settings (a policy record). If two copies
    /// changed them separately, this makes them one again.
    bool changePolicy(const std::string& author, const Json& changes);

    /// Every setting in the policy records that still count.
    Json policy() const;

    bool find(const std::string& id, ProjectRecord& out) const;

    /// Every record of a verse, in order of arrival.
    std::vector<ProjectRecord> recordsForVerse(int verse) const;

    /// The names of the runs that drafted each verse from first to last.
    std::map<int, std::set<std::string>> draftRuns(int first, int last) const;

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
    /// Records that came from exceptPeer are left out. With a limit, there may
    /// be more of them than are given.
    bool recordsAfter(std::int64_t position,
                      const std::string& exceptPeer,
                      std::vector<StoredRecord>& out,
                      std::int64_t limit = -1);
    std::int64_t lastPosition() const;

    /// Add records received from another copy: all of them or none. They may
    /// be in any order.
    ImportResult addAll(const std::vector<ProjectRecord>& records, const std::string& peer);

    /// Add records received from another copy, leaving out any that are
    /// refused or refer to something that isn't here. A trial run changes
    /// nothing but gives the same result.
    PartialResult addPossible(const std::vector<ProjectRecord>& records,
                              const std::string& peer,
                              bool trialRun = false);

    /// The same for records that are in the project's files already, so they
    /// don't go to the journal. There is a peer for each record.
    PartialResult addFromFiles(const std::vector<ProjectRecord>& records,
                               const std::vector<std::string>& peers);

    /// Do something while nobody else, on another connection or in another
    /// program, can add records. The work itself must not add any either.
    bool whileLocked(const std::function<bool()>& work);

    std::map<std::string, FilePosition> filePositions() const;
    bool setFilePosition(const std::string& file, const FilePosition& position);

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
    /// Check a record against the ones it refers to.
    AddResult checkReferences(const ProjectRecord& record);
    /// Add without a transaction of its own and without updating states.
    AddResult insert(const ProjectRecord& record, const std::string& peer);
    /// Note which states a new record can change.
    void noteChange(const ProjectRecord& record);
    bool updateChangedStates();
    bool updateState(int verse, const ReviewPolicy& policy);
    bool writeJournal(const std::vector<ProjectRecord>& records);
    ImportResult addAll(const std::vector<ProjectRecord>& records,
                        const std::string& peer,
                        bool trialRun);
    PartialResult addPossible(const std::vector<ProjectRecord>& records,
                              const std::function<std::string(std::size_t)>& peer,
                              bool trialRun,
                              bool toJournal);

    sqlite3* db_ = nullptr;
    std::string error_;
    std::function<std::string(int)> fingerprint_;
    Journal journal_;
    std::set<int> changedVerses_;
    bool policyChanged_ = false;
    bool insertFailed_ = false;  // the file couldn't be written
};

} // namespace verdad

#endif // VERDAD_PROJECT_DATABASE_H
