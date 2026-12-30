#include "project/ProjectDatabase.h"

#include "app/Translations.h"
#include "project/SqliteStatement.h"
#include "project/UnicodeText.h"

#include <algorithm>
#include <istream>
#include <numeric>
#include <ostream>
#include <utility>

namespace verdad {
namespace {

// Marks the file as a Verdad translation project ("VrdP").
constexpr int kApplicationId = 0x56726450;
constexpr int kFormatVersion = 2;
constexpr int kBusyMilliseconds = 5000;

// Raise this when the rules in VerseState.cpp change, so that saved states
// are worked out again.
constexpr const char* kRulesVersion = "2";

constexpr const char* kSchema = R"SQL(
CREATE TABLE project (
    key   TEXT PRIMARY KEY,
    value TEXT NOT NULL
);

CREATE TABLE records (
    seq     INTEGER PRIMARY KEY AUTOINCREMENT,
    id      TEXT NOT NULL UNIQUE,
    kind    TEXT NOT NULL,
    verse   INTEGER,
    author  TEXT NOT NULL,
    made_at TEXT NOT NULL,
    body    TEXT NOT NULL,
    peer    TEXT NOT NULL DEFAULT ''
);
CREATE INDEX records_by_verse ON records(verse, kind);
CREATE INDEX records_by_kind ON records(kind) WHERE verse IS NULL;

CREATE TABLE replaced (
    old_record TEXT NOT NULL REFERENCES records(id),
    new_record TEXT NOT NULL REFERENCES records(id),
    PRIMARY KEY (old_record, new_record)
);
CREATE INDEX replaced_by_new ON replaced(new_record);

CREATE TABLE peers (
    name     TEXT PRIMARY KEY,
    received INTEGER NOT NULL DEFAULT 0,
    sent     INTEGER NOT NULL DEFAULT 0
);

CREATE TABLE files (
    name     TEXT PRIMARY KEY,
    position INTEGER NOT NULL,
    mark     TEXT NOT NULL
);

CREATE TABLE verse_state (
    verse INTEGER PRIMARY KEY,
    state TEXT NOT NULL,
    text  TEXT NOT NULL DEFAULT ''
);

CREATE TRIGGER records_never_change BEFORE UPDATE ON records
BEGIN SELECT RAISE(ABORT, 'records are never changed'); END;

CREATE TRIGGER records_never_go BEFORE DELETE ON records
BEGIN SELECT RAISE(ABORT, 'records are never deleted'); END;
)SQL";

constexpr const char* kSelectRecord =
    "SELECT r.seq, r.id, r.kind, r.verse, r.author, r.made_at, r.body, "
    "(SELECT group_concat(old_record, ' ') FROM replaced WHERE new_record = r.id) "
    "FROM records r ";

std::string selectRecords(const char* rest) {
    return std::string(kSelectRecord) + rest;
}

bool readRecord(const SqliteStatement& row, ProjectDatabase::StoredRecord& out) {
    out.position = row.integer(0);
    ProjectRecord& record = out.record;
    record.id = row.text(1);
    record.verse = static_cast<int>(row.integer(3));
    record.author = row.text(4);
    record.madeAt = row.text(5);
    const std::string replaces = row.text(7);
    record.replaces.clear();
    for (std::size_t start = 0; start < replaces.size();) {
        const std::size_t end = std::min(replaces.find(' ', start), replaces.size());
        record.replaces.push_back(replaces.substr(start, end - start));
        start = end + 1;
    }
    std::sort(record.replaces.begin(), record.replaces.end());
    std::string error;
    return recordKindFromName(row.text(2), record.kind) &&
           Json::parse(row.text(6), record.body, error);
}

std::vector<ProjectRecord> readRecords(SqliteStatement& query) {
    std::vector<ProjectRecord> out;
    while (query.row()) {
        ProjectDatabase::StoredRecord stored;
        if (readRecord(query, stored)) out.push_back(std::move(stored.record));
    }
    return out;
}

bool isDecision(RecordKind kind) {
    return kind == RecordKind::Review || kind == RecordKind::Settle;
}

bool hasWording(const ProjectRecord& record) {
    if (record.kind != RecordKind::Review) {
        return record.kind == RecordKind::Draft || record.kind == RecordKind::Settle;
    }
    const std::string action = record.body.text("action");
    return action == "accept" || action == "edit";
}

/// Whether one record may take the place of another. This looks only at the
/// two records, so that every copy of a project gives the same answer.
bool mayReplace(const ProjectRecord& record, const ProjectRecord& old, std::string& error) {
    const bool sameKind = record.kind == old.kind ||
                          (isDecision(record.kind) && isDecision(old.kind));
    if (!sameKind || record.verse != old.verse) {
        error = tr("a record can only replace one of the same kind and verse");
        return false;
    }
    switch (record.kind) {
    case RecordKind::Run:
        if (record.body.text("run") != old.body.text("run")) {
            error = tr("a run can only be replaced under the same name");
            return false;
        }
        [[fallthrough]];
    case RecordKind::Review:
    case RecordKind::Comment:
        if (record.author != old.author) {
            error = tr("only a final decision can replace another person's work");
            return false;
        }
        return true;
    default:
        // Final decisions, checks, and project settings. Who is allowed to
        // make them is checked where they are made.
        return true;
    }
}

std::string shortMessage(const ProjectRecord& record, const std::string& message) {
    const TextValues values{{"kind", recordKindName(record.kind)},
                            {"verse", std::to_string(record.verse)},
                            {"author", record.author},
                            {"problem", message}};
    return record.verse ? tr("{kind} for verse {verse} by {author}: {problem}", values)
                        : tr("{kind} by {author}: {problem}", values);
}

} // namespace

/// Undoes everything since it was made unless commit() succeeds.
class ProjectDatabase::Transaction {
public:
    explicit Transaction(ProjectDatabase& project) : project_(project) {
        project_.changedVerses_.clear();
        project_.policyChanged_ = false;
        project_.insertFailed_ = false;
        active_ = project_.execute("BEGIN IMMEDIATE");
    }
    ~Transaction() {
        if (!active_) return;
        sqlite3_exec(project_.db_, "ROLLBACK", nullptr, nullptr, nullptr);
    }
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;

    bool started() const { return active_; }

    bool commit() {
        if (!active_ || !project_.execute("COMMIT")) return false;
        active_ = false;
        return true;
    }

private:
    ProjectDatabase& project_;
    bool active_ = false;
};

ProjectDatabase::~ProjectDatabase() {
    close();
}

void ProjectDatabase::close() {
    if (db_) sqlite3_close(db_);
    db_ = nullptr;
    fingerprint_ = nullptr;
    journal_ = nullptr;
}

bool ProjectDatabase::fail(const std::string& message) {
    error_ = message;
    return false;
}

bool ProjectDatabase::failFromDatabase(const std::string& what) {
    return fail(what + ": " + (db_ ? sqlite3_errmsg(db_) : tr("no project is open")));
}

bool ProjectDatabase::execute(const char* sql) {
    if (db_ && sqlite3_exec(db_, sql, nullptr, nullptr, nullptr) == SQLITE_OK) return true;
    return failFromDatabase(tr("The project could not be changed"));
}

bool ProjectDatabase::create(const std::filesystem::path& path,
                             const std::string& name,
                             const std::string& language) {
    close();
    std::error_code ignored;
    if (std::filesystem::exists(path, ignored)) {
        return fail(tr("A file with this name already exists."));
    }
    if (sqlite3_open_v2(path.u8string().c_str(), &db_,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr) != SQLITE_OK) {
        failFromDatabase(tr("The project could not be created"));
        close();
        return false;
    }
    sqlite3_busy_timeout(db_, kBusyMilliseconds);

    const std::string marks =
        "PRAGMA application_id = " + std::to_string(kApplicationId) + ";"
        "PRAGMA user_version = " + std::to_string(kFormatVersion) + ";";
    bool ok = execute("PRAGMA foreign_keys = ON");
    if (ok) {
        Transaction transaction(*this);
        ok = transaction.started() && execute(kSchema) && execute(marks.c_str()) &&
             setSetting("name", normalizeNfc(name)) && setSetting("language", language) &&
             setSetting("rules", kRulesVersion) && transaction.commit();
    }
    if (!ok) {
        const std::string reason = error_;
        close();
        std::filesystem::remove(path, ignored);  // we made it just now
        return fail(reason);
    }
    return true;
}

bool ProjectDatabase::open(const std::filesystem::path& path) {
    close();
    if (sqlite3_open_v2(path.u8string().c_str(), &db_, SQLITE_OPEN_READWRITE, nullptr) !=
        SQLITE_OK) {
        failFromDatabase(tr("The project could not be opened"));
        close();
        return false;
    }
    sqlite3_busy_timeout(db_, kBusyMilliseconds);
    if (!readFormat() || !execute("PRAGMA foreign_keys = ON") ||
        (setting("rules") != kRulesVersion && !rebuildStates())) {
        const std::string reason = error_;
        close();
        return fail(reason);
    }
    return true;
}

bool ProjectDatabase::readFormat() {
    SqliteStatement id(db_, "PRAGMA application_id");
    if (!id.row() || id.integer(0) != kApplicationId) {
        return fail(tr("This file isn't a Verdad translation project."));
    }
    SqliteStatement version(db_, "PRAGMA user_version");
    if (!version.row() || version.integer(0) < 1) {
        return fail(tr("This translation project is damaged."));
    }
    if (version.integer(0) != kFormatVersion) {
        return fail(tr("This project was made by another version of Verdad."));
    }
    return true;
}

bool ProjectDatabase::whileLocked(const std::function<bool()>& work) {
    Transaction transaction(*this);
    return transaction.started() && work() && transaction.commit();
}

std::string ProjectDatabase::setting(const std::string& key) const {
    SqliteStatement query(db_, "SELECT value FROM project WHERE key = ?");
    query.bind(key);
    return query.row() ? query.text(0) : std::string();
}

bool ProjectDatabase::setSetting(const std::string& key, const std::string& value) {
    SqliteStatement update(db_, "INSERT OR REPLACE INTO project(key, value) VALUES(?, ?)");
    return update.bind(key).bind(value).run() ||
           failFromDatabase(tr("The project could not be changed"));
}

bool ProjectDatabase::setSource(const std::string& version,
                                std::function<std::string(int)> fingerprint) {
    if (!db_) return fail(tr("No project is open."));
    fingerprint_ = std::move(fingerprint);
    return setting("source") == version || (rebuildStates() && setSetting("source", version));
}

bool ProjectDatabase::find(const std::string& id, ProjectRecord& out) const {
    SqliteStatement query(db_, selectRecords("WHERE r.id = ?").c_str());
    query.bind(id);
    StoredRecord stored;
    if (!query.row() || !readRecord(query, stored)) return false;
    out = std::move(stored.record);
    return true;
}

std::vector<ProjectRecord> ProjectDatabase::recordsForVerse(int verse) const {
    SqliteStatement query(db_, selectRecords("WHERE r.verse = ? ORDER BY r.seq").c_str());
    query.bind(std::int64_t{verse});
    return readRecords(query);
}

std::map<int, std::set<std::string>> ProjectDatabase::draftRuns(int first, int last) const {
    std::map<int, std::set<std::string>> out;
    SqliteStatement query(
        db_, "SELECT verse, author FROM records WHERE verse BETWEEN ? AND ? AND kind = ?");
    query.bind(std::int64_t{first}).bind(std::int64_t{last});
    query.bind(recordKindName(RecordKind::Draft));
    const std::string prefix = kRunAuthorPrefix;
    while (query.row()) {
        const std::string author = query.text(1);
        if (author.compare(0, prefix.size(), prefix) != 0) continue;
        out[static_cast<int>(query.integer(0))].insert(author.substr(prefix.size()));
    }
    return out;
}

std::vector<ProjectRecord> ProjectDatabase::liveRecords(RecordKind kind) const {
    // Saying that there is no verse lets SQLite use the index for the few
    // records that belong to the whole project.
    const bool ofProject = kind == RecordKind::Run || kind == RecordKind::Term ||
                           kind == RecordKind::Person || kind == RecordKind::Assign ||
                           kind == RecordKind::Policy;
    const std::string where = std::string("WHERE r.kind = ? ") +
                              (ofProject ? "AND r.verse IS NULL " : "") +
                              "AND NOT EXISTS (SELECT 1 FROM replaced WHERE old_record = r.id) "
                              "ORDER BY r.seq";
    SqliteStatement query(db_, selectRecords(where.c_str()).c_str());
    query.bind(recordKindName(kind));
    return readRecords(query);
}

ReviewPolicy ProjectDatabase::reviewPolicy() const {
    return combinedPolicy(liveRecords(RecordKind::Policy));
}

ProjectDatabase::AddResult ProjectDatabase::checkReferences(const ProjectRecord& record) {
    std::string message;
    auto refuse = [&](const std::string& reason) {
        fail(shortMessage(record, reason));
        return AddResult::Refused;
    };
    auto missing = [&] {
        fail(shortMessage(record, tr("it refers to a record that this project doesn't have")));
        return AddResult::MissingReference;
    };

    for (const auto& id : record.replaces) {
        ProjectRecord old;
        if (!find(id, old)) return missing();
        if (!mayReplace(record, old, message)) return refuse(message);
    }
    if (!record.about().empty()) {
        ProjectRecord subject;
        if (!find(record.about(), subject)) return missing();
        if (subject.verse != record.verse) {
            return refuse(tr("it is about a record of another verse"));
        }
        if ((hasWording(record) || record.kind == RecordKind::Check) && !hasWording(subject)) {
            return refuse(tr("it is about a record that has no wording"));
        }
    }
    if (record.kind == RecordKind::Draft) {
        ProjectRecord run;
        if (!find(runRecordId(record.body.text("run")), run)) return missing();
        if (const Json* answers = record.body.find("answers")) {
            for (const Json& answer : answers->items()) {
                ProjectRecord rejection;
                if (!find(answer.string(), rejection)) return missing();
                if (rejection.verse != record.verse ||
                    rejection.kind != RecordKind::Review ||
                    rejection.body.text("action") != "reject") {
                    return refuse(tr("it answers something that isn't a rejection of this verse"));
                }
            }
        }
    }
    return AddResult::Added;
}

ProjectDatabase::AddResult ProjectDatabase::insert(const ProjectRecord& record,
                                                   const std::string& peer) {
    std::string message;
    if (!validateRecord(record, message)) {
        fail(shortMessage(record, message));
        return AddResult::Refused;
    }
    ProjectRecord existing;
    if (find(record.id, existing)) {
        if (existing == record) return AddResult::AlreadyHere;
        fail(shortMessage(record, tr("this project has a different record with the same ID")));
        return AddResult::Refused;
    }
    const AddResult references = checkReferences(record);
    if (references != AddResult::Added) return references;

    SqliteStatement insertRecord(
        db_, "INSERT INTO records(id, kind, verse, author, made_at, body, peer) "
             "VALUES(?, ?, ?, ?, ?, ?, ?)");
    insertRecord.bind(record.id).bind(recordKindName(record.kind));
    if (record.verse) {
        insertRecord.bind(std::int64_t{record.verse});
    } else {
        insertRecord.bindNull();
    }
    insertRecord.bind(record.author).bind(record.madeAt).bind(record.body.dump()).bind(peer);
    bool ok = insertRecord.run();
    for (const auto& old : record.replaces) {
        SqliteStatement insertReplaced(
            db_, "INSERT INTO replaced(old_record, new_record) VALUES(?, ?)");
        ok = ok && insertReplaced.bind(old).bind(record.id).run();
    }
    if (!ok) {
        insertFailed_ = true;
        failFromDatabase(tr("The project could not be changed"));
        return AddResult::Refused;
    }
    noteChange(record);
    return AddResult::Added;
}

void ProjectDatabase::noteChange(const ProjectRecord& record) {
    if (record.kind == RecordKind::Policy) policyChanged_ = true;
    if (record.verse && record.kind != RecordKind::Comment) changedVerses_.insert(record.verse);
}

bool ProjectDatabase::updateChangedStates() {
    if (policyChanged_) {
        SqliteStatement query(
            db_, "SELECT DISTINCT verse FROM records "
                 "WHERE verse IS NOT NULL AND kind <> 'comment'");
        while (query.row()) changedVerses_.insert(static_cast<int>(query.integer(0)));
        if (!query.finished()) return failFromDatabase(tr("The project could not be read"));
    }
    // States worked out without the Greek text have to be checked again once
    // it is available.
    if (!fingerprint_ && !setting("source").empty() && !setSetting("source", "")) return false;
    const ReviewPolicy policy = reviewPolicy();
    const bool ok = std::all_of(changedVerses_.begin(), changedVerses_.end(),
                                [&](int verse) { return updateState(verse, policy); });
    changedVerses_.clear();
    policyChanged_ = false;
    return ok;
}

bool ProjectDatabase::updateState(int verse, const ReviewPolicy& policy) {
    const VerseResult result = evaluateVerse(recordsForVerse(verse), policy,
                                             fingerprint_ ? fingerprint_(verse) : "");
    SqliteStatement update(
        db_, "INSERT OR REPLACE INTO verse_state(verse, state, text) VALUES(?, ?, ?)");
    update.bind(std::int64_t{verse}).bind(verseStateName(result.state)).bind(result.text);
    return update.run() || failFromDatabase(tr("The project could not be changed"));
}

bool ProjectDatabase::rebuildStates() {
    if (!db_) return fail(tr("No project is open."));
    Transaction transaction(*this);
    if (!transaction.started() || !execute("DELETE FROM verse_state")) return false;
    policyChanged_ = true;  // look at every verse
    return updateChangedStates() && setSetting("rules", kRulesVersion) && transaction.commit();
}

VerseResult ProjectDatabase::verseResult(int verse) const {
    const auto results = verseResults(verse, verse);
    return results.empty() ? VerseResult() : results.begin()->second;
}

std::map<int, VerseResult> ProjectDatabase::verseResults(int first, int last) const {
    std::map<int, VerseResult> out;
    SqliteStatement query(
        db_, "SELECT verse, state, text FROM verse_state WHERE verse BETWEEN ? AND ?");
    query.bind(std::int64_t{first}).bind(std::int64_t{last});
    while (query.row()) {
        VerseResult result;
        if (!verseStateFromName(query.text(1), result.state)) continue;
        result.text = query.text(2);
        out.emplace(static_cast<int>(query.integer(0)), std::move(result));
    }
    return out;
}

ProjectDatabase::AddResult ProjectDatabase::add(const ProjectRecord& record) {
    if (!db_) {
        fail(tr("No project is open."));
        return AddResult::Refused;
    }
    Transaction transaction(*this);
    if (!transaction.started()) return AddResult::Refused;
    const AddResult result = insert(record, "");
    if (result != AddResult::Added) return result;
    return updateChangedStates() && writeJournal({record}) && transaction.commit()
               ? AddResult::Added
               : AddResult::Refused;
}

bool ProjectDatabase::writeJournal(const std::vector<ProjectRecord>& records) {
    std::string message;
    return !journal_ || records.empty() || journal_(records, message) || fail(message);
}

Json ProjectDatabase::policy() const {
    Json out = Json::object();
    for (const auto& record : liveRecords(RecordKind::Policy)) {
        for (std::size_t i = 0; i < record.body.size(); ++i) {
            out.set(record.body.keys()[i], record.body.items()[i]);
        }
    }
    const ReviewPolicy strictest = reviewPolicy();
    out.set("reviewers", strictest.reviewers);
    out.set("reviewers_flagged", strictest.reviewersFlagged);
    return out;
}

bool ProjectDatabase::changePolicy(const std::string& author, const Json& changes) {
    const auto before = liveRecords(RecordKind::Policy);
    Json body = policy();
    for (std::size_t i = 0; i < changes.size(); ++i) {
        body.set(changes.keys()[i], changes.items()[i]);
    }
    std::vector<std::string> replaces;
    for (const auto& record : before) replaces.push_back(record.id);
    const ProjectRecord record =
        makeRecord(RecordKind::Policy, 0, author, std::move(body), std::move(replaces));
    if (before.size() == 1 && before.front().body == record.body) return true;
    return add(record) == AddResult::Added;
}

ProjectDatabase::ImportResult ProjectDatabase::addAll(
    const std::vector<ProjectRecord>& records, const std::string& peer) {
    return addAll(records, peer, false);
}

ProjectDatabase::ImportResult ProjectDatabase::addAll(
    const std::vector<ProjectRecord>& records, const std::string& peer, bool trialRun) {
    ImportResult result;
    auto failed = [&](const std::string& message) {
        ImportResult out;
        out.error = message;
        fail(message);
        return out;
    };
    if (!db_) return failed(tr("No project is open."));
    Transaction transaction(*this);
    if (!transaction.started()) return failed(error_);

    std::vector<ProjectRecord> added;
    std::vector<const ProjectRecord*> waiting;
    for (const auto& record : records) waiting.push_back(&record);
    // A record can come before one it refers to, so keep going over those
    // that had to wait for as long as that helps.
    while (!waiting.empty()) {
        std::vector<const ProjectRecord*> later;
        for (const ProjectRecord* record : waiting) {
            switch (insert(*record, peer)) {
            case AddResult::Added:
                ++result.added;
                ++result.addedByAuthor[record->author];
                added.push_back(*record);
                break;
            case AddResult::AlreadyHere: ++result.alreadyHere; break;
            case AddResult::MissingReference: later.push_back(record); break;
            case AddResult::Refused: return failed(error_);
            }
        }
        if (later.size() == waiting.size()) return failed(error_);
        waiting = std::move(later);
    }
    if (!trialRun &&
        (!updateChangedStates() || !writeJournal(added) || !transaction.commit())) {
        return failed(error_);
    }
    result.ok = true;
    return result;
}

ProjectDatabase::PartialResult ProjectDatabase::addPossible(
    const std::vector<ProjectRecord>& records, const std::string& peer, bool trialRun) {
    return addPossible(records, [&](std::size_t) { return peer; }, trialRun, true);
}

ProjectDatabase::PartialResult ProjectDatabase::addFromFiles(
    const std::vector<ProjectRecord>& records, const std::vector<std::string>& peers) {
    return addPossible(records, [&](std::size_t i) { return peers[i]; }, false, false);
}

ProjectDatabase::PartialResult ProjectDatabase::addPossible(
    const std::vector<ProjectRecord>& records,
    const std::function<std::string(std::size_t)>& peer,
    bool trialRun,
    bool toJournal) {
    PartialResult result;
    result.results.assign(records.size(), AddResult::MissingReference);
    auto failed = [&](const std::string& message) {
        PartialResult out;
        out.error = message;
        fail(message);
        return out;
    };
    if (!db_) return failed(tr("No project is open."));
    Transaction transaction(*this);
    if (!transaction.started()) return failed(error_);

    std::vector<ProjectRecord> added;
    std::vector<std::size_t> waiting(records.size());
    std::iota(waiting.begin(), waiting.end(), std::size_t{0});
    while (!waiting.empty()) {
        std::vector<std::size_t> later;
        for (const std::size_t i : waiting) {
            const AddResult one = insert(records[i], peer(i));
            result.results[i] = one;
            if (one == AddResult::Added) {
                ++result.added;
                ++result.addedByAuthor[records[i].author];
                if (toJournal) added.push_back(records[i]);
            } else if (one == AddResult::MissingReference) {
                later.push_back(i);
            } else if (one == AddResult::Refused) {
                if (insertFailed_) return failed(error_);
                result.problems.push_back(error_);
            }
        }
        if (later.size() == waiting.size()) break;
        waiting = std::move(later);
    }
    if (!trialRun &&
        (!updateChangedStates() || !writeJournal(added) || !transaction.commit())) {
        return failed(error_);
    }
    result.ok = true;
    return result;
}

std::map<std::string, ProjectDatabase::FilePosition> ProjectDatabase::filePositions() const {
    std::map<std::string, FilePosition> out;
    SqliteStatement query(db_, "SELECT name, position, mark FROM files");
    while (query.row()) out[query.text(0)] = {query.integer(1), query.text(2)};
    return out;
}

bool ProjectDatabase::setFilePosition(const std::string& file, const FilePosition& position) {
    SqliteStatement update(
        db_, "INSERT OR REPLACE INTO files(name, position, mark) VALUES(?, ?, ?)");
    return update.bind(file).bind(position.position).bind(position.mark).run() ||
           failFromDatabase(tr("The project could not be changed"));
}

ProjectDatabase::ImportResult ProjectDatabase::importRecords(std::istream& in,
                                                             const std::string& peer,
                                                             bool trialRun) {
    std::vector<ProjectRecord> records;
    std::string line;
    int number = 0;
    while (std::getline(in, line)) {
        ++number;
        if (number == 1 && line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3);
        if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
        Json json;
        ProjectRecord record;
        std::string message;
        if (!Json::parse(line, json, message) || !recordFromJson(json, record, message)) {
            ImportResult result;
            result.error = tr("Line {n}: {problem}",
                              {{"n", std::to_string(number)}, {"problem", message}});
            fail(result.error);
            return result;
        }
        records.push_back(std::move(record));
    }
    if (in.bad()) {
        ImportResult result;
        result.error = tr("The file could not be read.");
        fail(result.error);
        return result;
    }
    return addAll(records, peer, trialRun);
}

bool ProjectDatabase::recordsAfter(std::int64_t position,
                                   const std::string& exceptPeer,
                                   std::vector<StoredRecord>& out,
                                   std::int64_t limit) {
    out.clear();
    if (!db_) return fail(tr("No project is open."));
    SqliteStatement query(
        db_, selectRecords("WHERE r.seq > ?1 AND (?2 = '' OR r.peer <> ?2) "
                           "ORDER BY r.seq LIMIT ?3").c_str());
    query.bind(position).bind(exceptPeer).bind(limit);
    while (query.row()) {
        StoredRecord stored;
        if (!readRecord(query, stored)) {
            return fail(tr("The project has a damaged record: {id}", {{"id", query.text(1)}}));
        }
        out.push_back(std::move(stored));
    }
    return query.finished() || failFromDatabase(tr("The project could not be read"));
}

std::int64_t ProjectDatabase::lastPosition() const {
    SqliteStatement query(db_, "SELECT max(seq) FROM records");
    return query.row() ? query.integer(0) : 0;
}

bool ProjectDatabase::exportRecords(std::ostream& out, std::int64_t afterPosition) {
    std::vector<StoredRecord> records;
    if (!recordsAfter(afterPosition, "", records)) return false;
    for (const auto& stored : records) {
        out << recordToJson(stored.record).dump() << '\n';
    }
    out.flush();
    return out.good() || fail(tr("The file could not be written."));
}

ProjectDatabase::PeerPosition ProjectDatabase::peerPosition(const std::string& peer) const {
    SqliteStatement query(db_, "SELECT received, sent FROM peers WHERE name = ?");
    query.bind(peer);
    PeerPosition out;
    if (query.row()) {
        out.received = query.integer(0);
        out.sent = query.integer(1);
    }
    return out;
}

bool ProjectDatabase::setPeerPosition(const std::string& peer, const PeerPosition& position) {
    if (!db_) return fail(tr("No project is open."));
    const PeerPosition old = peerPosition(peer);
    SqliteStatement update(
        db_, "INSERT OR REPLACE INTO peers(name, received, sent) VALUES(?, ?, ?)");
    update.bind(peer)
        .bind(std::max(old.received, position.received))
        .bind(std::max(old.sent, position.sent));
    return update.run() || failFromDatabase(tr("The project could not be changed"));
}

} // namespace verdad
