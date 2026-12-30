#include "project/ProjectFolder.h"

#include "app/Translations.h"
#include "project/Digest.h"
#include "project/FileUtils.h"
#include "project/UnicodeText.h"
#include "project/ZipFile.h"

#include <algorithm>
#include <set>
#include <utility>

namespace verdad {
namespace {

namespace fs = std::filesystem;

constexpr const char* kFormatName = "verdad-translation-project";
constexpr int kFormatVersion = 1;
constexpr const char* kRecordsEnding = ".jsonl";
constexpr const char* kFilePeer = "file:";
constexpr std::int64_t kMarkedBytes = 1024;
constexpr std::size_t kMostProblems = 20;

std::string cannotMake(const fs::path& folder) {
    return tr("The folder {folder} can't be made.", {{"folder", folder.u8string()}});
}

std::string isGone(const fs::path& folder) {
    return tr("The folder of this project isn't there any more: {folder}",
              {{"folder", folder.u8string()}});
}

bool endsWith(const std::string& text, const std::string& ending) {
    return text.size() >= ending.size() &&
           text.compare(text.size() - ending.size(), ending.size(), ending) == 0;
}

std::string lastPart(const std::string& name) {
    const auto slash = name.rfind('/');
    return slash == std::string::npos ? name : name.substr(slash + 1);
}

/// Copies that a sync program makes of a file changed in two places have names
/// like the original's, so they are read too. Hidden files are left alone.
bool isRecordsFile(const std::string& name) {
    return endsWith(name, kRecordsEnding) && name[0] != '.';
}

Json infoToJson(const ProjectInfo& info) {
    Json out = Json::object();
    out.set("format", kFormatName);
    out.set("version", kFormatVersion);
    out.set("id", info.id);
    out.set("name", info.name);
    out.set("language", info.language);
    return out;
}

bool infoFromText(const std::string& text, ProjectInfo& out, std::string& error) {
    Json json;
    std::string detail;
    if (!Json::parse(text, json, detail) || json.text("format") != kFormatName) {
        error = tr("This isn't a Verdad translation project.");
        return false;
    }
    const Json* version = json.find("version");
    if (!version || version->integer() != kFormatVersion) {
        error = tr("This project was made by a newer version of Verdad.");
        return false;
    }
    out.id = json.text("id");
    out.name = json.text("name");
    out.language = json.text("language");
    if (isUuid(out.id) && !out.name.empty()) return true;
    error = tr("The file project.json of this project is damaged.");
    return false;
}

bool readRecordLine(const std::string& line, ProjectRecord& out, std::string& error) {
    Json json;
    return Json::parse(line, json, error) && recordFromJson(json, out, error);
}

bool isBlank(const std::string& line) {
    return line.find_first_not_of(" \t\r") == std::string::npos;
}

void addProblem(std::vector<std::string>& problems, const std::string& problem) {
    if (problems.size() < kMostProblems &&
        std::find(problems.begin(), problems.end(), problem) == problems.end()) {
        problems.push_back(problem);
    }
}

void readLines(const std::string& name, const std::string& data, ProjectCopy& out) {
    std::size_t start = data.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
    for (int number = 1; start < data.size(); ++number) {
        const std::size_t end = std::min(data.find('\n', start), data.size());
        const std::string line = data.substr(start, end - start);
        start = end + 1;
        if (isBlank(line)) continue;
        ProjectRecord record;
        std::string error;
        if (readRecordLine(line, record, error)) {
            out.records.push_back(std::move(record));
        } else {
            addProblem(out.problems, tr("{file}, line {n}: {problem}",
                                        {{"file", name},
                                         {"n", std::to_string(number)},
                                         {"problem", error}}));
        }
    }
}

std::string linesOf(const std::vector<ProjectRecord>& records) {
    std::string out;
    for (const auto& record : records) out += recordToJson(record).dump() + "\n";
    return out;
}

} // namespace

/// What was read from one file.
struct ProjectFolder::FileNews {
    std::string name;
    std::int64_t start = 0;   // where reading began
    bool startedOver = false;  // the file isn't what it was
    std::string before;       // the bytes before the start that identify it
    std::string data;
    struct Line {
        std::int64_t start = 0;
        std::int64_t end = 0;
        ProjectRecord record;
        std::string problem;
    };
    std::vector<Line> lines;
    std::int64_t end = 0;  // after the last complete line
};

bool ProjectFolder::fail(const std::string& message) {
    error_ = message;
    return false;
}

bool ProjectFolder::readInfo(const fs::path& folder, ProjectInfo& out, std::string& error) {
    std::string text;
    std::error_code problem;
    if (!fs::exists(folder / kInfoFile, problem)) {
        error = tr("There is no translation project in this folder.");
        return false;
    }
    return readWholeFile(folder / kInfoFile, text, error) && infoFromText(text, out, error);
}

std::map<std::string, fs::path> ProjectFolder::projectsIn(const fs::path& parent) {
    std::map<std::string, fs::path> out;
    std::error_code problem;
    for (fs::directory_iterator item(parent, problem), end; !problem && item != end;
         item.increment(problem)) {
        ProjectInfo info;
        std::string error;
        const fs::path folder = item->path();
        if (folder.filename().u8string()[0] == '.' || !readInfo(folder, info, error)) continue;
        std::string name = info.name;
        for (int i = 2; out.count(name); ++i) name = info.name + " (" + std::to_string(i) + ")";
        out[name] = folder;
    }
    return out;
}

bool ProjectFolder::create(const fs::path& folder,
                           const std::string& name,
                           const std::string& language,
                           std::string& error) {
    ProjectCopy empty;
    empty.info = {randomUuid(), normalizeNfc(name), language};
    return createFrom(empty, folder, error);
}

bool ProjectFolder::createFrom(const ProjectCopy& copy,
                               const fs::path& folder,
                               std::string& error) {
    std::error_code problem;
    if (fs::exists(folder, problem)) {
        error = tr("There is already a folder with this name.");
        return false;
    }
    // Make it under another name first, so that it is there completely or not
    // at all. The information file makes it a project.
    fs::path part = folder.parent_path();
    part /= "." + randomUuid().substr(0, 8) + ".part";
    fs::create_directories(part / "records", problem);
    bool ok = !problem;
    if (!ok) error = cannotMake(folder);
    if (ok && !copy.records.empty()) {
        const std::string file = randomUuid() + kRecordsEnding;
        ok = writeWholeFile(part / "records" / file, linesOf(copy.records), error);
    }
    if (ok && !copy.greek.empty()) ok = writeWholeFile(part / kGreekFile, copy.greek, error);
    ok = ok && writeWholeFile(part / kInfoFile, infoToJson(copy.info).dump() + "\n", error);
    if (ok) {
        fs::rename(part, folder, problem);
        ok = !problem;
        if (!ok) error = cannotMake(folder);
    }
    if (!ok) fs::remove_all(part, problem);  // we made it just now
    return ok;
}

// --- Copying between folders ---------------------------------------------------

bool ProjectFolder::copyAll(const fs::path& from, const fs::path& to, std::string& error) {
    std::error_code problem;
    auto failed = [&](const fs::path& path) {
        error = tr("{file} can't be copied: {problem}",
                   {{"file", path.u8string()}, {"problem", problem.message()}});
        return false;
    };
    if (!fs::exists(from, problem)) return !problem || failed(from);

    std::map<std::string, fs::path> there;  // projects by their ids
    for (const auto& [name, folder] : projectsIn(to)) {
        ProjectInfo info;
        if (readInfo(folder, info, error)) there.emplace(info.id, folder);
    }
    error.clear();

    fs::create_directories(to, problem);
    if (problem) return failed(to);
    for (fs::directory_iterator item(from, problem), end; item != end; item.increment(problem)) {
        if (problem) return failed(from);
        const fs::path source = item->path();
        fs::path target = to / source.filename();
        ProjectInfo info;
        std::string notAProject;
        if (readInfo(source, info, notAProject)) {
            const auto found = there.find(info.id);
            if (found != there.end()) {
                target = found->second;
            } else {
                // Another project can have the same name.
                for (int i = 2; fs::exists(target, problem); ++i) {
                    target = to / source.filename();
                    target += " (" + std::to_string(i) + ")";
                }
            }
        }
        if (!item->is_directory(problem)) {
            fs::copy_file(source, target, fs::copy_options::skip_existing, problem);
            if (problem) return failed(source);
            continue;
        }

        fs::create_directories(target, problem);
        if (problem) return failed(target);
        for (fs::recursive_directory_iterator file(source, problem), last; file != last;
             file.increment(problem)) {
            if (problem) return failed(source);
            fs::path place = target / file->path().lexically_relative(source);
            if (file->is_directory(problem)) {
                fs::create_directories(place, problem);
                if (problem) return failed(place);
                continue;
            }
            if (fs::exists(place, problem)) {
                if (!isRecordsFile(place.filename().u8string())) continue;
                std::string ours;
                std::string theirs;
                if (!readWholeFile(file->path(), ours, error) ||
                    !readWholeFile(place, theirs, error)) {
                    return false;
                }
                if (theirs.compare(0, ours.size(), ours) == 0) continue;
                // Both have work. Reading a record twice does no harm.
                place = place.parent_path() / (randomUuid() + kRecordsEnding);
            }
            fs::copy_file(file->path(), place, problem);
            if (problem) return failed(file->path());
        }
        if (problem) return failed(source);
    }
    return !problem || failed(from);
}

// --- Opening -----------------------------------------------------------------

void ProjectFolder::close() {
    database_.close();
    seen_.clear();
    ownFile_.clear();
    folder_.clear();
    info_ = {};
}

bool ProjectFolder::openIndex(const fs::path& path) {
    std::error_code problem;
    if (fs::exists(path, problem)) {
        if (database_.open(path) && database_.setting("id") == info_.id) return true;
        // The index has nothing that isn't in the project's files.
        database_.close();
        fs::remove(path, problem);
    }
    // Another Verdad may be doing the same, so put it there when it is ready.
    fs::path fresh = path;
    fresh += "." + randomUuid().substr(0, 8) + ".new";
    if (!database_.create(fresh, info_.name, info_.language) ||
        !database_.setSetting("id", info_.id)) {
        const std::string reason = database_.lastError();
        database_.close();
        fs::remove(fresh, problem);
        return fail(reason);
    }
    database_.close();
    if (!fs::exists(path, problem)) fs::rename(fresh, path, problem);
    fs::remove(fresh, problem);
    return database_.open(path) || fail(database_.lastError());
}

bool ProjectFolder::open(const fs::path& folder, const fs::path& indexFolder) {
    close();
    ProjectInfo info;
    std::string message;
    if (!readInfo(folder, info, message)) return fail(message);

    std::error_code problem;
    fs::create_directories(indexFolder, problem);
    fs::path real = fs::canonical(folder, problem);
    if (problem) real = folder;
    // The computer's name keeps two computers from sharing an index, and with
    // it a file of records, if the settings folder is copied or synced.
    const std::string key =
        sha1Hex(real.generic_u8string() + "\n" + info.id + "\n" + computerName());
    folder_ = folder.has_filename() ? folder : folder.parent_path();
    info_ = std::move(info);
    if (!openIndex(indexFolder / (key.substr(0, 20) + ".sqlite3"))) {
        message = error_;
        close();
        return fail(message);
    }

    ownFile_ = database_.setting("own_file");
    if (ownFile_.empty()) {
        ownFile_ = randomUuid() + kRecordsEnding;
        if (!database_.setSetting("own_file", ownFile_)) {
            message = database_.lastError();
            close();
            return fail(message);
        }
        // If another Verdad did this at the same time, use the name that is kept.
        ownFile_ = database_.setting("own_file");
    }
    database_.setJournal([this](const std::vector<ProjectRecord>& records, std::string& error) {
        return append(records, error);
    });
    return true;
}

bool ProjectFolder::append(const std::vector<ProjectRecord>& records, std::string& error) {
    std::error_code problem;
    if (!fs::exists(folder_ / kInfoFile, problem)) {
        error = isGone(folder_);
        return false;
    }
    fs::create_directories(recordsFolder(), problem);
    return appendLines(recordsFolder() / ownFile_, linesOf(records), error);
}

// --- Reading what is new -----------------------------------------------------

/// Read a file from where we stopped, or from the beginning if what we read
/// before isn't there any more. False if the file is gone.
bool ProjectFolder::readNews(FileNews& file) const {
    const fs::path path = recordsFolder() / fs::u8path(file.name);
    const auto positions = database_.filePositions();
    const auto known = positions.find(file.name);
    std::string message;
    if (known != positions.end() && known->second.position > 0) {
        const std::int64_t position = known->second.position;
        const std::int64_t marked = std::min(position, kMarkedBytes);
        std::string data;
        if (readFileFrom(path, position - marked, data, message) &&
            sha1Hex(data.substr(0, static_cast<std::size_t>(marked))) == known->second.mark) {
            file.start = position;
            file.before = data.substr(0, static_cast<std::size_t>(marked));
            file.data = data.substr(static_cast<std::size_t>(marked));
        } else {
            file.startedOver = true;
        }
    }
    if (file.start == 0 && !readWholeFile(path, file.data, message)) return false;

    std::size_t start = 0;
    for (;;) {
        // A last line without an end is still being written.
        const std::size_t end = file.data.find('\n', start);
        if (end == std::string::npos) break;
        FileNews::Line line;
        line.start = file.start + static_cast<std::int64_t>(start);
        line.end = file.start + static_cast<std::int64_t>(end + 1);
        const std::string text = file.data.substr(start, end - start);
        start = end + 1;
        file.end = line.end;
        if (isBlank(text)) continue;
        readRecordLine(text, line.record, line.problem);
        file.lines.push_back(std::move(line));
    }
    file.end = std::max(file.end, file.start);
    return true;
}

/// Files may lose records that we have, for example when somebody puts back an
/// old copy. Write every record again that isn't in any file.
bool ProjectFolder::restoreLost() {
    std::string reason;
    if (database_.whileLocked([&] { return writeLost(reason); })) return true;
    return fail(reason.empty() ? database_.lastError() : reason);
}

bool ProjectFolder::writeLost(std::string& error) {
    std::set<std::string> there;
    std::error_code problem;
    for (fs::directory_iterator item(recordsFolder(), problem), end; !problem && item != end;
         item.increment(problem)) {
        const std::string name = item->path().filename().u8string();
        ProjectCopy copy;
        std::string data;
        std::string message;
        if (!isRecordsFile(name) || !readWholeFile(item->path(), data, message)) continue;
        readLines(name, data, copy);
        for (const auto& record : copy.records) there.insert(record.id);
    }
    std::vector<ProjectDatabase::StoredRecord> had;
    if (!database_.recordsAfter(0, "", had)) return false;
    std::vector<ProjectRecord> lost;
    for (auto& item : had) {
        if (!there.count(item.record.id)) lost.push_back(std::move(item.record));
    }
    return lost.empty() || append(lost, error);
}

bool ProjectFolder::refresh(News& news) {
    news = {};
    if (!isOpen()) return fail(tr("No project is open."));
    std::error_code problem;
    if (!fs::exists(folder_ / kInfoFile, problem)) {
        return fail(isGone(folder_));
    }

    std::map<std::string, FileState> now;
    bool changed = false;
    for (fs::directory_iterator item(recordsFolder(), problem), end; !problem && item != end;
         item.increment(problem)) {
        const std::string name = item->path().filename().u8string();
        if (!isRecordsFile(name)) continue;
        std::error_code missing;
        FileState state;
        state.size = fs::file_size(item->path(), missing);
        if (!missing) state.time = fs::last_write_time(item->path(), missing);
        if (missing) continue;
        const auto before = seen_.find(name);
        if (before != seen_.end()) state.unfinished = before->second.unfinished;
        changed = changed || before == seen_.end() || before->second.size != state.size ||
                  before->second.time != state.time;
        now[name] = state;
    }
    if (problem && fs::exists(recordsFolder(), problem)) {
        return fail(tr("The folder {folder} can't be read.",
                       {{"folder", recordsFolder().u8string()}}));
    }
    // Our own file has to be there once it has been written.
    const auto positions = database_.filePositions();
    const bool ownLost = !now.count(ownFile_) && positions.count(ownFile_) > 0;
    if (!changed && !ownLost) return true;

    std::vector<FileNews> files;
    std::vector<std::string> gone;
    for (const auto& [name, state] : now) {
        const auto before = seen_.find(name);
        const bool same = before != seen_.end() && before->second.size == state.size &&
                          before->second.time == state.time;
        // What a record was waiting for may be in another file.
        if (same && !state.unfinished) continue;
        FileNews file;
        file.name = name;
        // A file may be taken away or replaced at any moment.
        if (readNews(file)) files.push_back(std::move(file));
        else gone.push_back(name);
    }
    for (const auto& name : gone) now.erase(name);

    std::vector<ProjectRecord> records;
    std::vector<std::string> peers;
    for (const auto& file : files) {
        for (const auto& line : file.lines) {
            if (!line.problem.empty()) continue;
            records.push_back(line.record);
            peers.push_back(kFilePeer + file.name);
        }
    }
    ProjectDatabase::PartialResult result;
    result.ok = true;
    if (!records.empty()) result = database_.addFromFiles(records, peers);
    if (!result.ok) return fail(result.error);
    news.added = result.added;
    for (const auto& text : result.problems) addProblem(news.problems, text);

    std::size_t at = 0;
    for (const auto& file : files) {
        std::int64_t done = file.end;
        bool unfinished = false;
        for (const auto& line : file.lines) {
            bool used = false;
            if (!line.problem.empty()) {
                addProblem(news.problems, line.problem);
            } else {
                const auto one = result.results[at++];
                used = one == ProjectDatabase::AddResult::Added ||
                       one == ProjectDatabase::AddResult::AlreadyHere;
                if (one == ProjectDatabase::AddResult::MissingReference) ++news.waiting;
            }
            // Next time, start with the first line that couldn't be used.
            if (!used && !unfinished) done = line.start;
            unfinished = unfinished || !used;
        }
        now[file.name].unfinished = unfinished;
        ProjectDatabase::FilePosition position;
        position.position = done;
        const std::string upTo =
            file.before + file.data.substr(0, static_cast<std::size_t>(done - file.start));
        const auto marked = static_cast<std::size_t>(std::min(done, kMarkedBytes));
        position.mark = sha1Hex(upTo.substr(upTo.size() - marked));
        if (!database_.setFilePosition(file.name, position)) return fail(database_.lastError());
    }
    seen_ = std::move(now);
    const bool changedBefore = std::any_of(files.begin(), files.end(), [](const FileNews& file) {
        return file.startedOver;
    });
    return !(ownLost || changedBefore) || restoreLost();
}

// --- Passing a project on ----------------------------------------------------

bool ProjectFolder::sendCopy(const fs::path& zip, bool withGreek) {
    std::vector<ProjectDatabase::StoredRecord> stored;
    if (!database_.recordsAfter(0, "", stored)) return fail(database_.lastError());
    std::string lines;
    for (const auto& item : stored) lines += recordToJson(item.record).dump() + "\n";

    // One folder at the top, so that unpacking it by hand gives a project. The
    // name of the file with records is new, so it never replaces another one.
    std::string top = folder_.filename().u8string();
    if (top.empty()) top = "translation";
    std::vector<ZipEntry> entries;
    entries.push_back({top + "/" + kInfoFile, infoToJson(info_).dump() + "\n"});
    entries.push_back({top + "/records/" + randomUuid() + kRecordsEnding, std::move(lines)});
    std::error_code problem;
    std::string message;
    if (withGreek && fs::exists(greekPath(), problem)) {
        ZipEntry greek{top + "/" + kGreekFile, ""};
        if (!readWholeFile(greekPath(), greek.data, message)) return fail(message);
        entries.push_back(std::move(greek));
    }
    return writeZip(zip, entries, message) || fail(message);
}

bool ProjectFolder::readCopy(const fs::path& path, ProjectCopy& out, std::string& error) {
    out = {};
    std::error_code problem;
    std::string data;
    const std::string name = path.filename().u8string();

    if (fs::is_directory(path, problem) || name == kInfoFile) {
        const fs::path folder = name == kInfoFile ? path.parent_path() : path;
        if (!readInfo(folder, out.info, error)) return false;
        for (fs::directory_iterator item(folder / "records", problem), end;
             !problem && item != end; item.increment(problem)) {
            const std::string file = item->path().filename().u8string();
            if (!isRecordsFile(file)) continue;
            if (!readWholeFile(item->path(), data, error)) return false;
            readLines(file, data, out);
        }
        return !fs::exists(folder / kGreekFile, problem) ||
               readWholeFile(folder / kGreekFile, out.greek, error);
    }
    if (isRecordsFile(name)) {
        if (!readWholeFile(path, data, error)) return false;
        readLines(name, data, out);
        return true;
    }

    // Only names that a project has are used, and never as paths.
    std::vector<ZipEntry> entries;
    if (!readZip(path,
                 [](const std::string& entry) {
                     const std::string file = lastPart(entry);
                     return entry.compare(0, 9, "__MACOSX/") != 0 &&
                            (file == kInfoFile || file == kGreekFile || isRecordsFile(file));
                 },
                 entries, error)) {
        return false;
    }
    bool found = false;
    for (auto& entry : entries) {
        const std::string file = lastPart(entry.name);
        if (file == kGreekFile) {
            out.greek = std::move(entry.data);
        } else if (file == kInfoFile) {
            if (found) {
                error = tr("This zip file has more than one project.");
                return false;
            }
            found = true;
            if (!infoFromText(entry.data, out.info, error)) return false;
        } else {
            readLines(file, entry.data, out);
        }
    }
    if (!found) error = tr("There is no translation project in this zip file.");
    return found;
}

ProjectDatabase::PartialResult ProjectFolder::addCopy(const ProjectCopy& copy, bool trialRun) {
    ProjectDatabase::PartialResult failed;
    if (!isOpen()) {
        failed.error = tr("No project is open.");
        return failed;
    }
    // A single file of records doesn't say which project it belongs to.
    if (!copy.info.id.empty() && copy.info.id != info_.id) {
        failed.error =
            tr("This is a copy of another project, \"{name}\".", {{"name", copy.info.name}});
        return failed;
    }
    return database_.addPossible(copy.records, "", trialRun);
}

} // namespace verdad
