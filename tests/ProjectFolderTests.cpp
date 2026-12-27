#include "project/Digest.h"
#include "project/FileUtils.h"
#include "project/ProjectFolder.h"
#include "project/ZipFile.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace verdad;
namespace fs = std::filesystem;
using AddResult = ProjectDatabase::AddResult;

constexpr int kVerse = 41004003;  // Mark 4:3
const std::string kGreek = "tr1894:11111111";

int failures = 0;

void expect(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

// --- Helpers -----------------------------------------------------------------

ProjectRecord makeTestRun(const std::string& name) {
    Json body = Json::object();
    body.set("model", "test");
    return makeRun(name, "lead", body);
}

ProjectRecord review(const std::string& person,
                     const std::string& action,
                     const ProjectRecord& about,
                     const std::string& text = "",
                     std::vector<std::string> replaces = {}) {
    Json body = Json::object();
    body.set("action", action);
    body.set("about", about.id);
    body.set("source", kGreek);
    if (!text.empty()) body.set("text", text);
    return makeRecord(RecordKind::Review, about.verse, person, body, std::move(replaces));
}

std::string contents(const fs::path& path) {
    std::string out;
    std::string error;
    expect(readWholeFile(path, out, error), error);
    return out;
}

void put(const fs::path& path, const std::string& data) {
    std::ofstream(path, std::ios::binary | std::ios::trunc) << data;
}

/// The record files of a project, without any left by a sync program.
std::vector<fs::path> recordFiles(const fs::path& project) {
    std::vector<fs::path> out;
    std::error_code problem;
    for (const auto& item : fs::directory_iterator(project / "records", problem)) {
        out.push_back(item.path());
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::set<std::string> ids(ProjectFolder& project) {
    std::vector<ProjectDatabase::StoredRecord> stored;
    project.database().recordsAfter(0, "", stored);
    std::set<std::string> out;
    for (const auto& item : stored) out.insert(item.record.id);
    return out;
}

/// One computer, with its own copy of the project folder.
struct Computer {
    fs::path home;
    std::unique_ptr<ProjectFolder> project = std::make_unique<ProjectFolder>();

    explicit Computer(fs::path where) : home(std::move(where)) {}
    fs::path folder() const { return home / "synced" / fs::u8path("Guaran\xC3\xAD NT"); }
    fs::path index() const { return home / "settings"; }
    fs::path ownFile() const {
        return folder() / "records" / project->database().setting("own_file");
    }

    ProjectFolder::News start() {
        ProjectFolder::News news;
        project = std::make_unique<ProjectFolder>();
        expect(project->open(folder(), index()), "open: " + project->lastError());
        project->database().setSource("test", [](int) { return kGreek; });
        expect(project->refresh(news), "first refresh: " + project->lastError());
        return news;
    }

    ProjectFolder::News refresh() {
        ProjectFolder::News news;
        expect(project->refresh(news), "refresh: " + project->lastError());
        return news;
    }

    void add(const ProjectRecord& record) {
        const AddResult result = project->database().add(record);
        expect(result == AddResult::Added, "add: " + project->database().lastError());
    }

    VerseState state(int verse = kVerse) const {
        return project->database().verseResult(verse).state;
    }
};

/// What a sync program does with files that change in only one place.
void sync(const Computer& from, const Computer& to) {
    fs::create_directories(to.folder() / "records");
    const fs::path info = to.folder() / ProjectFolder::kInfoFile;
    if (!fs::exists(info)) fs::copy_file(from.folder() / ProjectFolder::kInfoFile, info);
    for (const auto& path : recordFiles(from.folder())) {
        const fs::path copy = to.folder() / "records" / path.filename();
        if (!fs::exists(copy) || fs::file_size(copy) < fs::file_size(path)) {
            put(copy, contents(path));
        }
    }
}

struct Pair {
    Computer a;
    Computer b;
    ProjectRecord run = makeTestRun("r1");
    ProjectRecord draft = makeDraft("r1", kVerse, "one", kGreek);

    explicit Pair(const fs::path& where) : a(where / "a"), b(where / "b") {
        std::string error;
        fs::create_directories(a.folder().parent_path());
        expect(ProjectFolder::create(a.folder(), "Guaran\xC3\xAD NT", "gn", error), error);
        a.start();
        a.add(run);
        a.add(draft);
        sync(a, b);
        b.start();
    }
};

// --- One computer ------------------------------------------------------------

void testOneComputer(const fs::path& directory) {
    Computer pc(directory);
    std::string error;
    fs::create_directories(pc.folder().parent_path());
    expect(ProjectFolder::create(pc.folder(), "Guarani\xCC\x81 NT", "gn", error), error);
    expect(!ProjectFolder::create(pc.folder(), "Again", "gn", error),
           "an existing project isn't replaced");
    const auto found = ProjectFolder::projectsIn(pc.folder().parent_path());
    expect(found.size() == 1 && found.begin()->first == "Guaran\xC3\xAD NT",
           "the project is found by its name");

    pc.start();
    expect(recordFiles(pc.folder()).empty(), "opening a project writes nothing in it");
    const auto run = makeTestRun("r1");
    const auto draft = makeDraft("r1", kVerse, "g\xCC\x83", kGreek);
    expect(pc.project->database().addAll({run, draft}, "").ok, "add drafts");
    expect(pc.project->database().add(draft) == AddResult::AlreadyHere, "add one again");
    pc.add(review("ana", "accept", draft));
    expect(pc.state() == VerseState::Approved, "the verse is approved");
    expect(contents(pc.ownFile()) == recordToJson(run).dump() + "\n" +
                                         recordToJson(draft).dump() + "\n" +
                                         recordToJson(pc.project->database()
                                                          .recordsForVerse(kVerse)
                                                          .back()).dump() + "\n",
           "the file has every record once");
    expect(pc.refresh().added == 0, "our own work isn't news");
    expect(pc.project->database().addPossible({makeTestRun("r2")}, "", true).added == 1 &&
               contents(pc.ownFile()).find("r2") == std::string::npos,
           "a trial run isn't written to the file");

    // Without the index, everything comes back from the files.
    const auto before = ids(*pc.project);
    const fs::path oldFile = pc.ownFile();
    const std::string oldContents = contents(oldFile);
    pc.project->close();
    fs::remove_all(pc.index());
    expect(pc.start().added == 3 && ids(*pc.project) == before &&
               pc.state() == VerseState::Approved,
           "the index can be made again from the files");
    expect(pc.ownFile() != oldFile, "a new index writes to a new file");
    pc.add(review("eva", "accept", draft));
    expect(contents(oldFile) == oldContents, "the old file isn't touched");

    // The same with an index that is damaged or belongs to something else.
    for (const char* bad : {"", "This isn't a database, but it is quite long. Really."}) {
        pc.project->close();
        for (const auto& item : fs::directory_iterator(pc.index())) put(item.path(), bad);
        expect(pc.start().added == 4, "a damaged index is made again");
    }

    pc.project->close();
    const std::string info = contents(pc.folder() / ProjectFolder::kInfoFile);
    std::string newer = info;
    newer.replace(newer.find("\"version\":1"), 11, "\"version\":2");
    put(pc.folder() / ProjectFolder::kInfoFile, newer);
    expect(!pc.project->open(pc.folder(), pc.index()) &&
               pc.project->lastError().find("newer") != std::string::npos,
           "a project from a newer Verdad isn't opened");
    put(pc.folder() / ProjectFolder::kInfoFile, "{}");
    expect(!pc.project->open(pc.folder(), pc.index()), "another file isn't a project");
    expect(!pc.project->open(directory / "nothing", pc.index()), "a missing folder");
}

void testTrouble(const fs::path& directory) {
    Pair pair(directory);
    Computer& pc = pair.a;

    // A crash while writing leaves half a line. It isn't used, and it goes away.
    const std::string good = contents(pc.ownFile());
    put(pc.ownFile(), good + "{\"id\": \"half a li");
    expect(pc.refresh().problems.empty(), "a line that isn't finished is left alone");
    pc.add(review("ana", "accept", pair.draft));
    expect(contents(pc.ownFile()).find("half a li") == std::string::npos &&
               contents(pc.ownFile()).compare(0, good.size(), good) == 0,
           "half a line is removed before writing on");
    expect(pc.start().problems.empty(), "nothing damaged is left");

    // If the file can't be written, the work isn't said to be saved.
    const fs::path own = pc.ownFile();
    const std::string saved = contents(own);
    fs::remove(own);
    fs::create_directory(own);
    const auto lost = review("eva", "accept", pair.draft);
    expect(pc.project->database().add(lost) == AddResult::Refused &&
               !pc.project->database().lastError().empty() && !ids(*pc.project).count(lost.id),
           "work that can't be written is refused");
    fs::remove(own);
    put(own, saved);
    pc.add(lost);

    // A project folder that disappears isn't quietly made again.
    fs::rename(pc.folder(), directory / "away");
    ProjectFolder::News news;
    expect(!pc.project->refresh(news), "a missing folder is noticed");
    expect(pc.project->database().add(review("eva", "flag", pair.draft)) == AddResult::Refused,
           "nothing can be added without the folder");
    expect(!fs::exists(pc.folder()), "the folder isn't made again");
    fs::rename(directory / "away", pc.folder());
    expect(pc.project->refresh(news), "the folder is back");
}

// --- Several computers -------------------------------------------------------

void testTwoComputers(const fs::path& directory) {
    Pair pair(directory);
    Computer& a = pair.a;
    Computer& b = pair.b;
    expect(b.state() == VerseState::ToReview, "the drafts arrived");

    // Both work at the same time.
    a.add(review("ana", "accept", pair.draft));
    b.add(review("ben", "edit", pair.draft, "two"));
    const std::string fileOfA = contents(a.ownFile());
    sync(a, b);
    sync(b, a);
    expect(a.refresh().added == 1 && b.refresh().added == 1, "each gets the other's work");
    expect(a.state() == VerseState::ToSettle && b.state() == VerseState::ToSettle,
           "both see the disagreement");
    expect(contents(a.ownFile()) == fileOfA, "work that arrives isn't written again");
    expect(ids(*a.project) == ids(*b.project), "both have the same records");
    expect(a.refresh().added == 0 && b.refresh().added == 0, "nothing is new after that");

    // A copy that a sync program makes of a conflict is read as well.
    const auto late = review("cal", "accept", pair.draft);
    put(a.folder() / "records" / "x.sync-conflict-20270101-010203-ABCDEFG.jsonl",
        recordToJson(late).dump() + "\n");
    put(a.folder() / "records" / ".hidden.jsonl", "rubbish\n");
    put(a.folder() / "records" / "other.txt", "rubbish\n");
    const auto news = a.refresh();
    expect(news.added == 1 && news.problems.empty(), "a conflict copy is read");
}

void testWaiting(const fs::path& directory) {
    Pair pair(directory);
    Computer& a = pair.a;
    Computer c(directory / "c");

    // The review arrives before the file with the draft it is about.
    pair.b.add(review("ben", "accept", pair.draft));
    pair.b.add(makeTestRun("r9"));
    fs::create_directories(c.folder() / "records");
    fs::copy_file(a.folder() / ProjectFolder::kInfoFile,
                  c.folder() / ProjectFolder::kInfoFile);
    fs::copy_file(pair.b.ownFile(), c.folder() / "records" / pair.b.ownFile().filename());
    auto news = c.start();
    expect(news.added == 1 && news.waiting == 1 && news.problems.empty(),
           "a review waits for its draft, but other work doesn't");
    expect(c.refresh().added == 0, "still waiting");
    news = c.start();
    expect(news.added == 0 && news.waiting == 1, "it still waits after a restart");
    fs::copy_file(a.ownFile(), c.folder() / "records" / a.ownFile().filename());
    news = c.refresh();
    expect(news.added == 3 && news.waiting == 0 && c.state() == VerseState::Approved,
           "the review counts once the draft is here");

    // A damaged line doesn't hold up the others.
    const fs::path file = c.folder() / "records" / "damaged.jsonl";
    Json future = recordToJson(makeTestRun("r5"));
    future.set("kind", "video");
    put(file, "rubbish\n" + future.dump() + "\n" + recordToJson(makeTestRun("r6")).dump() +
                  "\n");
    news = c.refresh();
    expect(news.added == 1 && news.problems.size() == 2, "damaged lines are reported");
    put(file, contents(file) + recordToJson(makeTestRun("r7")).dump() + "\n");
    expect(c.refresh().added == 1, "work after a damaged line is read");
}

void testOldCopies(const fs::path& directory) {
    Pair pair(directory);
    Computer& a = pair.a;
    Computer& b = pair.b;
    const std::string oldFile = contents(a.ownFile());
    const auto mine = review("ana", "accept", pair.draft);
    a.add(mine);
    a.refresh();
    sync(a, b);
    b.refresh();
    b.add(review("ben", "accept", pair.draft));
    const auto everything = ids(*b.project);

    // Somebody unpacks an old zip file over the project.
    put(a.ownFile(), oldFile);
    a.refresh();
    expect(contents(a.ownFile()).find(mine.id) != std::string::npos,
           "our own work is written again after an old copy was put back");
    expect(a.refresh().added == 0 && a.refresh().problems.empty(), "that is all");

    put(b.folder() / "records" / a.ownFile().filename(), oldFile);
    b.refresh();
    expect(contents(b.ownFile()).find(mine.id) != std::string::npos,
           "other people's work that we have isn't lost either");

    fs::remove(b.ownFile());
    b.refresh();
    b.project->close();
    fs::remove_all(b.index());
    b.start();
    expect(ids(*b.project) == everything, "a file that was deleted is written again");
}

/// Computers that work offline, with a sync program that is slow, copies files
/// in any order, and sometimes only part of a file.
void testManyComputers(const fs::path& directory, int trials) {
    std::map<std::string, int> seen;
    for (int trial = 0; trial < trials && !failures; ++trial) {
        std::mt19937 random(static_cast<unsigned>(trial));
        auto chance = [&](int percent) { return static_cast<int>(random() % 100) < percent; };
        const fs::path where = directory / std::to_string(trial);
        std::vector<Computer> all;
        for (int i = 0; i < 4; ++i) all.emplace_back(where / std::to_string(i));
        std::string error;
        fs::create_directories(all[0].folder().parent_path());
        expect(ProjectFolder::create(all[0].folder(), "NT", "gn", error), error);
        for (auto& pc : all) {
            fs::create_directories(pc.folder() / "records");
            const fs::path info = pc.folder() / ProjectFolder::kInfoFile;
            if (!fs::exists(info)) {
                fs::copy_file(all[0].folder() / ProjectFolder::kInfoFile, info);
            }
            pc.start();
        }

        const char* people[] = {"ana", "ben", "ana", "lead"};  // one of them has two
        for (int step = 0; step < 60; ++step) {
            const std::size_t who = random() % all.size();
            Computer& pc = all[who];
            const int verse = kVerse + static_cast<int>(random() % 3);
            if (chance(20)) {
                const std::string run = "t" + std::to_string(step);
                expect(pc.project->database()
                           .addAll({makeTestRun(run), makeDraft(run, verse, run, kGreek)}, "")
                           .ok, "draft offline");
            } else if (chance(50)) {
                std::vector<ProjectRecord> wordings;
                std::vector<std::string> own;
                const auto records = pc.project->database().recordsForVerse(verse);
                for (const auto& record : records) {
                    const std::string action = record.body.text("action");
                    if (record.kind == RecordKind::Draft || action == "accept" ||
                        action == "edit") {
                        wordings.push_back(record);
                    }
                }
                if (wordings.empty()) continue;
                for (const auto& decision : liveDecisions(records)) {
                    if (decision.author == people[who]) own.push_back(decision.id);
                }
                const auto& about = wordings[random() % wordings.size()];
                pc.add(chance(60)   ? review(people[who], "accept", about, "", own)
                       : chance(50) ? review(people[who], "edit", about, "new", own)
                                    : review(people[who], "flag", about, "", own));
            } else if (chance(80)) {
                // One file goes to one other computer, perhaps cut off.
                Computer& other = all[random() % all.size()];
                const auto files = recordFiles(pc.folder());
                if (files.empty() || &other == &pc) continue;
                const fs::path& file = files[random() % files.size()];
                const fs::path copy = other.folder() / "records" / file.filename();
                std::string data = contents(file);
                if (chance(30)) data.resize(random() % (data.size() + 1));
                if (!fs::exists(copy) || fs::file_size(copy) < data.size()) put(copy, data);
                if (chance(70)) other.refresh();
            } else if (chance(30)) {
                pc.project->close();
                if (chance(30)) fs::remove_all(pc.index());
                pc.start();
            } else {
                pc.refresh();
            }
        }

        for (int round = 0; round < 3; ++round) {
            for (auto& from : all) {
                for (auto& to : all) {
                    if (&from != &to) sync(from, to);
                }
            }
            for (auto& pc : all) pc.refresh();
        }
        const auto records = ids(*all[0].project);
        const auto states = all[0].project->database().verseResults(kVerse, kVerse + 2);
        for (const auto& item : states) ++seen[verseStateName(item.second.state)];
        for (auto& pc : all) {
            expect(ids(*pc.project) == records, "every computer has the same records");
            expect(pc.project->database().verseResults(kVerse, kVerse + 2) == states,
                   "every computer has the same states");
            const auto news = pc.refresh();
            expect(news.waiting == 0 && news.problems.empty(), "nothing is left over");
        }
        for (auto& pc : all) pc.project->close();
        fs::remove_all(where);
        if (failures) std::cerr << "in trial " << trial << '\n';
    }
    for (const char* state : {"to_review", "to_settle", "approved"}) {
        expect(trials < 20 || seen[state] > 0, std::string("the trials reach ") + state);
    }
}

/// Two windows, or two Verdads, on the same computer.
void testSameComputer(const fs::path& directory) {
    Pair pair(directory);
    Computer& pc = pair.a;
    constexpr int kEach = 60;
    auto work = [&](const std::string& name) {
        ProjectFolder project;
        ProjectFolder::News news;
        if (!project.open(pc.folder(), pc.index())) return;
        for (int i = 0; i < kEach; ++i) {
            project.database().add(makeTestRun(name + std::to_string(i)));
            if (i % 7 == 0) project.refresh(news);
        }
    };
    std::thread one(work, "x");
    std::thread two(work, "y");
    for (int i = 0; i < 20; ++i) pc.refresh();
    one.join();
    two.join();
    const auto news = pc.refresh();
    expect(news.problems.empty() && news.waiting == 0, "nothing was mixed up");
    expect(ids(*pc.project).size() == 2 + 2 * kEach, "all work is in the index");
    expect(recordFiles(pc.folder()).size() == 1, "both used the same file");
    const auto everything = ids(*pc.project);
    pc.project->close();
    fs::remove_all(pc.index());
    pc.start();
    expect(ids(*pc.project) == everything, "all work is in the file");
}

// --- Passing copies on -------------------------------------------------------

void testCopies(const fs::path& directory) {
    Pair pair(directory);
    Computer& a = pair.a;
    const std::string greek = "pretend database " + std::string(5000, 'x') + '\0' + "end";
    put(a.project->greekPath(), greek);
    const fs::path zip = directory / fs::u8path("para rev\xC3\xAD" "sar.zip");
    expect(a.project->sendCopy(zip, true), "send: " + a.project->lastError());
    expect(fs::file_size(zip) < 3000, "the copy is compressed");

    ProjectCopy copy;
    std::string error;
    expect(ProjectFolder::readCopy(zip, copy, error), "read the copy: " + error);
    expect(copy.info.id == a.project->info().id && copy.records.size() == 2 &&
               copy.greek == greek && copy.problems.empty(),
           "the copy is complete");

    // Somebody else starts with it, and sends their work back.
    Computer c(directory / "c");
    fs::create_directories(c.folder().parent_path());
    expect(ProjectFolder::createFrom(copy, c.folder(), error), error);
    expect(contents(c.folder() / ProjectFolder::kGreekFile) == greek, "with the Greek text");
    c.start();
    c.add(review("ben", "edit", pair.draft, "two"));
    const fs::path back = directory / "back.zip";
    expect(c.project->sendCopy(back, false), "send it back");
    expect(ProjectFolder::readCopy(back, copy, error) && copy.greek.empty(), error);
    auto result = a.project->addCopy(copy, true);
    expect(result.ok && result.added == 1 && result.addedByAuthor["ben"] == 1 &&
               a.state() == VerseState::ToReview,
           "a trial run says what is new and changes nothing");
    result = a.project->addCopy(copy, false);
    expect(result.ok && result.added == 1 && a.state() == VerseState::Approved,
           "the work is added: " + result.error);
    expect(a.project->addCopy(copy, false).added == 0, "adding it again does nothing");
    sync(a, pair.b);
    pair.b.refresh();
    expect(pair.b.state() == VerseState::Approved, "added work reaches our other computer");

    // A folder and a single file of records work too.
    expect(ProjectFolder::readCopy(c.folder(), copy, error) && copy.records.size() == 3,
           "a folder as it is: " + error);
    expect(ProjectFolder::readCopy(c.folder() / ProjectFolder::kInfoFile, copy, error) &&
               copy.records.size() == 3,
           "its project.json: " + error);
    expect(ProjectFolder::readCopy(c.ownFile(), copy, error) && copy.records.size() == 1 &&
               a.project->addCopy(copy, true).ok,
           "a single file: " + error);

    expect(ProjectFolder::create(directory / "other", "Other", "gn", error), error);
    expect(ProjectFolder::readCopy(directory / "other", copy, error), error);
    result = a.project->addCopy(copy, false);
    expect(!result.ok && result.error.find("another project") != std::string::npos,
           "work from another project isn't added");
}

void testZip(const fs::path& directory) {
    const fs::path path = directory / "test.zip";
    std::mt19937 random(1);
    std::string noise(100000, '\0');
    for (char& c : noise) c = static_cast<char>(random());
    const std::vector<ZipEntry> entries = {
        {"a/empty.txt", ""}, {"a/noise", noise}, {"a/text", std::string(100000, 'x')}};
    std::string error;
    std::vector<ZipEntry> read;
    auto all = [](const std::string&) { return true; };
    expect(writeZip(path, entries, error), error);
    expect(readZip(path, all, read, error) && read.size() == 3, error);
    for (std::size_t i = 0; i < read.size(); ++i) {
        expect(read[i].name == entries[i].name && read[i].data == entries[i].data,
               "zip: " + entries[i].name);
    }
    expect(readZip(path, [](const std::string& name) { return name == "a/text"; }, read, error) &&
               read.size() == 1, "only what is wanted");

    // Damage must be noticed and never do harm.
    expect(writeZip(path, {{"p/project.json", "{\"some\": \"text\"}"},
                           {"p/records/x.jsonl", std::string(300, 'y')}}, error), error);
    const std::string good = contents(path);
    const fs::path bad = directory / "bad.zip";
    for (std::size_t size = 0; size < good.size(); ++size) {
        put(bad, good.substr(0, size));
        expect(!readZip(bad, all, read, error) && read.empty(), "a zip file that is cut off");
    }
    int unnoticed = 0;
    for (std::size_t i = 0; i < good.size(); ++i) {
        for (const int bit : {0, 7}) {
            std::string changed = good;
            changed[i] = static_cast<char>(changed[i] ^ (1 << bit));
            put(bad, changed);
            if (!readZip(bad, all, read, error)) continue;
            const bool same = read.size() == 2 && read[0].data == "{\"some\": \"text\"}" &&
                              read[1].data == std::string(300, 'y');
            if (!same) ++unnoticed;
        }
    }
    // Only the number of files can be wrong without a sign of it.
    expect(unnoticed <= 2, "damaged contents are noticed: " + std::to_string(unnoticed));

    // Names never lead to a place outside of the project.
    ProjectCopy copy;
    Json info = Json::object();
    info.set("format", "verdad-translation-project");
    info.set("version", 1);
    info.set("id", randomUuid());
    info.set("name", "../../evil");
    info.set("language", "gn");
    expect(writeZip(path, {{"../../../project.json", info.dump()},
                           {"/etc/x.jsonl", recordToJson(makeTestRun("r1")).dump() + "\n"},
                           {"..\\evil.exe", "x"},
                           {"__MACOSX/p/project.json", "x"}}, error), error);
    expect(ProjectFolder::readCopy(path, copy, error) && copy.records.size() == 1, error);
    expect(ProjectFolder::createFrom(copy, directory / "safe", error), error);
    std::size_t files = 0;
    for (const auto& item : fs::recursive_directory_iterator(directory / "safe")) {
        if (item.is_regular_file()) ++files;
    }
    expect(files == 2 && !fs::exists(directory / "evil"), "only the project's own files");
}

// --- Moving the user data folder -------------------------------------------------

void testCopyAll(const fs::path& directory) {
    const fs::path from = directory / "from";
    const fs::path to = directory / "to";
    std::string error;
    auto start = [&](const fs::path& folder, const char* name) {
        expect(ProjectFolder::create(folder, name, "gn", error), error);
    };
    auto add = [&](const fs::path& folder, const char* index, const char* text) {
        ProjectFolder project;
        ProjectFolder::News news;
        expect(project.open(folder, directory / index) && project.refresh(news),
               project.lastError());
        const auto run = makeTestRun(text);
        const auto draft = makeDraft(text, kVerse, text, kGreek);
        expect(project.database().addAll({run, draft}, "").ok, "add to " + folder.u8string());
    };
    auto drafts = [&](const fs::path& folder) {
        ProjectFolder project;
        ProjectFolder::News news;
        expect(project.open(folder, directory / randomUuid()) && project.refresh(news),
               project.lastError());
        std::set<std::string> out;
        for (const auto& record : project.database().recordsForVerse(kVerse)) {
            if (record.kind == RecordKind::Draft) out.insert(record.body.text("text"));
        }
        return out;
    };
    using Texts = std::set<std::string>;

    expect(ProjectFolder::copyAll(from, to, error), "nothing to copy");
    start(from / "Mark", "Mark");
    add(from / "Mark", "a", "one");
    expect(ProjectFolder::copyAll(from, to, error), error);
    expect(drafts(to / "Mark") == Texts{"one"}, "a project is copied");

    // Both go on in the same file, as when the settings were copied, too.
    add(from / "Mark", "a", "two");
    fs::path file;
    for (const auto& item : fs::directory_iterator(to / "Mark" / "records")) file = item.path();
    const std::string before = contents(file);
    fs::rename(to / "Mark", to / "Renamed");
    file = to / "Renamed" / "records" / file.filename();
    add(to / "Renamed", "b", "three");
    start(to / "Mark", "Mark");
    expect(ProjectFolder::copyAll(from, to, error), error);
    expect(drafts(to / "Renamed") == Texts{"one", "two", "three"},
           "work on both sides is kept, whatever the folder's name");
    expect(contents(file) == before, "files that are there stay as they are");
    expect(drafts(to / "Mark").empty(), "another project of the same name is left alone");

    // Another project of the same name.
    start(directory / "other" / "Mark", "Mark");
    add(directory / "other" / "Mark", "c", "four");
    expect(ProjectFolder::copyAll(directory / "other", to, error), error);
    expect(drafts(to / "Mark (2)") == Texts{"four"} && drafts(to / "Mark").empty(),
           "two projects of the same name");

    const auto count = [&] {
        std::size_t files = 0;
        for (const auto& item : fs::recursive_directory_iterator(to)) files += item.is_regular_file();
        return files;
    };
    const auto files = count();
    expect(ProjectFolder::copyAll(to, to / ".." / "third", error) &&
               ProjectFolder::copyAll(directory / "third", to, error) && count() == files,
           "copying what is there already adds nothing");
}

} // namespace

int main(int argc, char** argv) {
    const fs::path directory =
        fs::temp_directory_path() / ("verdad-folder-test-" + randomUuid());
    fs::create_directories(directory / "zip");

    testOneComputer(directory / "one");
    testTrouble(directory / "trouble");
    testTwoComputers(directory / "two");
    testWaiting(directory / "waiting");
    testOldCopies(directory / "old");
    testSameComputer(directory / "same");
    testCopies(directory / "copies");
    testZip(directory / "zip");
    testCopyAll(directory / "all");
    testManyComputers(directory / "many", argc > 1 ? std::stoi(argv[1]) : 25);

    fs::remove_all(directory);
    if (failures) {
        std::cerr << failures << " project folder test(s) failed\n";
        return 1;
    }
    std::cout << "Project folder tests passed\n";
    return 0;
}
