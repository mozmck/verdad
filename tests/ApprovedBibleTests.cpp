#include "project/FileUtils.h"
#include "sword/ApprovedBible.h"

#include <markupfiltmgr.h>
#include <swmgr.h>
#include <swmodule.h>
#include <versekey.h>

#include <chrono>
#include <filesystem>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using verdad::ApprovedBible;

int failures = 0;

void expect(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

/// A SWORD folder, and a program that has its modules open.
struct Bench {
    fs::path folder;
    std::unique_ptr<sword::SWMgr> manager;
    int reloads = 0;
    ApprovedBible bible;
    ApprovedBible::Changes changes;
    ApprovedBible::Project project{"id-1", "Guaraní New Testament", "gn", "GuaraniNT"};

    explicit Bench(const fs::path& path)
        : folder(path)
        , bible(path, [this] { load(); }) {
        fs::create_directories(folder / "mods.d");
        load();
        reloads = 0;
    }

    void load() {
        ++reloads;
        manager = std::make_unique<sword::SWMgr>(folder.string().c_str(), true,
                                                 new sword::MarkupFilterMgr(sword::FMT_PLAIN), false,
                                                 false);
    }

    bool update(const std::map<int, std::string>& verses) {
        reloads = 0;
        return bible.update(project, verses, changes);
    }

    sword::SWModule* module(const std::string& name = "GuaraniNT") {
        return manager->getModule(name.c_str());
    }

    /// The text as the program that has been running all the time shows it.
    std::string shown(const std::string& reference, const std::string& name = "GuaraniNT") {
        auto* found = module(name);
        if (!found) return "(no module)";
        found->setKey(reference.c_str());
        return found->renderText().c_str();
    }
};

std::string config(sword::SWModule* module, const char* key) {
    const char* value = module ? module->getConfigEntry(key) : nullptr;
    return value ? value : "";
}

void testNames() {
    const std::pair<const char*, const char*> names[] = {
        {"Guaraní New Testament", "GuaraniNT"},
        {"  Ñandejára  Ñe'ẽ ", "NandejaraN"},
        {"Mbya", "Mbya"},
        {"2 Peter", "Translation2P"},
        {"新约", "Translation"},
        {"", "Translation"},
    };
    for (const auto& [title, name] : names) {
        const std::string got = ApprovedBible::nameFor(title);
        expect(got == name, std::string("short name for \"") + title + "\": " + got);
        expect(ApprovedBible::isUsableName(got), "usable: " + got);
    }
    for (const char* bad : {"", "a b", "../x", "Guaraní", "1John", "abcdefghijklmnopqrstuvwxyz"}) {
        expect(!ApprovedBible::isUsableName(bad), std::string("refused as a name: ") + bad);
    }
}

void testGrowing(const fs::path& folder) {
    Bench bench(folder);
    expect(bench.update({}) && !bench.changes.modules && bench.reloads == 0 && !bench.module(),
           "no module without verses");
    expect(!fs::exists(folder / "modules"), "no files without verses");

    expect(bench.update({{41004003, "Pehendu: <\"Ñe'ẽ\"> & hína.\n  Ỹvy  g̃uarã "}}),
           "first verse: " + bench.bible.lastError());
    expect(bench.changes.modules && bench.reloads == 1, "the module is added once");
    expect(bench.changes.verses == std::set<int>{41004003}, "the verse is reported");
    expect(bench.shown("Mark 4:3") == "Pehendu: <\"Ñe'ẽ\"> & hína. Ỹvy g̃uarã",
           "special characters: " + bench.shown("Mark 4:3"));
    expect(config(bench.module(), "Lang") == "gn", "the language");
    expect(config(bench.module(), "Description") == "Guaraní New Testament (approved verses)",
           "the description: " + config(bench.module(), "Description"));
    expect(bench.module() && std::string(bench.module()->getType()) == "Biblical Texts",
           "it is a Bible");

    // The program sees the next ones without loading its modules again.
    std::map<int, std::string> verses{{40001001, "First"}, {41004003, "Changed"}, {41004004, "New"},
                                      {66022021, "Last"}};
    expect(bench.update(verses) && !bench.changes.modules && bench.reloads == 0,
           "more verses need no reload");
    expect(bench.changes.verses == std::set<int>{40001001, 41004003, 41004004, 66022021},
           "changed verses are reported");
    expect(bench.shown("Matthew 1:1") == "First" && bench.shown("Mark 4:3") == "Changed" &&
               bench.shown("Mark 4:4") == "New" && bench.shown("Revelation 22:21") == "Last",
           "the verses are in their places");
    expect(bench.shown("Mark 4:5").empty() && bench.shown("Genesis 1:1").empty(),
           "the other verses are empty");

    expect(bench.update(verses) && bench.changes.verses.empty(), "nothing to do");
    verses.erase(41004003);
    expect(bench.update(verses) && bench.changes.verses == std::set<int>{41004003} &&
               bench.shown("Mark 4:3").empty() && bench.shown("Mark 4:4") == "New",
           "a verse that isn't approved any more is taken out");

    // Another start of the program finds out what is there.
    ApprovedBible later(folder, nullptr);
    ApprovedBible::Changes changes;
    expect(later.update(bench.project, verses, changes) && !changes.modules &&
               changes.verses.empty(),
           "nothing changes after a restart");
    verses[41004005] = "Later";
    verses.erase(66022021);
    expect(later.update(bench.project, verses, changes) &&
               changes.verses == std::set<int>{41004005, 66022021},
           "only the differences are written after a restart");
    expect(bench.shown("Mark 4:5") == "Later" && bench.shown("Revelation 22:21").empty(),
           "and the running program sees them");
    expect(ApprovedBible::changedAt(folder, "GuaraniNT") > 0, "the time of the change");

    // A verse that the numbering doesn't have must not end up somewhere else.
    verses[41004099] = "Nowhere";
    expect(later.update(bench.project, verses, changes) && changes.verses.empty() &&
               bench.shown("Mark 5:1").empty(),
           "a verse that doesn't exist");

    expect(later.update(bench.project, {}, changes) && bench.module() &&
               bench.shown("Mark 4:4").empty(),
           "the module stays when it is empty");
}

void testRenaming(const fs::path& folder) {
    Bench bench(folder);
    std::string error;
    verdad::writeWholeFile(folder / "mods.d" / "kjv.conf",
                           "[KJV]\nDataPath=./modules/texts/rawtext/kjv/\nModDrv=RawText\n", error);
    const std::map<int, std::string> verses{{41004003, "Text"}};
    expect(bench.update(verses), "make the module");

    bench.project.name = "kjv";
    expect(!bench.update(verses) && !bench.bible.lastError().empty(), "never take over a module");
    expect(bench.shown("Mark 4:3") == "Text", "the old one is still there");

    bench.project.name = "GnTR";
    expect(bench.update(verses) && bench.changes.modules && bench.reloads == 1,
           "rename: " + bench.bible.lastError());
    expect(bench.changes.removed == std::vector<std::string>{"GuaraniNT"}, "tell the old name");
    expect(!bench.module() && bench.shown("Mark 4:3", "GnTR") == "Text", "it has the new name");
    expect(!fs::exists(folder / "modules/texts/rawtext/guaranint") &&
               !fs::exists(folder / "mods.d/guaranint.conf"),
           "the old files are gone");
    bench.project.name = "GNTR";
    expect(bench.update(verses) && bench.shown("Mark 4:3", "GNTR") == "Text" &&
               !bench.module("GnTR") &&
               bench.changes.removed == std::vector<std::string>{"GnTR"},
           "change only the capitals");
    expect(bench.bible.belongsTo("GNTR", "id-1") && !bench.bible.belongsTo("GNTR", "id-2") &&
               !bench.bible.belongsTo("KJV", "id-1"),
           "know which one is ours");

    // Two projects must not write in one module.
    ApprovedBible::Project other = bench.project;
    other.id = "id-2";
    ApprovedBible second(folder, nullptr);
    ApprovedBible::Changes changes;
    expect(!second.update(other, {{41004003, "Other"}}, changes) &&
               bench.shown("Mark 4:3", "GNTR") == "Text",
           "another project with the same short name");

    // Somebody uninstalled it, or its text was lost.
    fs::remove(folder / "mods.d/gntr.conf");
    expect(bench.update(verses) && bench.changes.modules &&
               bench.shown("Mark 4:3", "GNTR") == "Text",
           "make it again");
    fs::remove_all(folder / "modules/texts/rawtext/gntr");
    bench.load();
    expect(bench.update(verses), "make the text again: " + bench.bible.lastError());
    bench.load();
    expect(bench.shown("Mark 4:3", "GNTR") == "Text", "the text is back");

    expect(bench.bible.remove("id-1", changes) && changes.modules && !bench.module("GNTR") &&
               !fs::exists(folder / "modules/texts/rawtext/gntr") &&
               fs::exists(folder / "mods.d/kjv.conf"),
           "remove it, and nothing else");
    expect(bench.bible.remove("id-1", changes) && !changes.modules, "nothing left to remove");
}

/// A whole New Testament must not keep the user waiting.
void testSize(const fs::path& folder) {
    Bench bench(folder);
    std::map<int, std::string> verses;
    sword::VerseKey key("Matthew 1:1");
    for (; !key.popError(); key.increment(1)) {
        const int id = (key.getBook() + 39) * 1000000 + key.getChapter() * 1000 + key.getVerse();
        verses[id] = "Verse " + std::to_string(id) + std::string(120, 'x');
    }
    expect(verses.size() == 7957, "verses: " + std::to_string(verses.size()));
    auto timed = [](const char* what, const std::function<bool()>& work) {
        const auto start = std::chrono::steady_clock::now();
        const bool ok = work();
        std::cout << what << ": "
                  << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                               start).count()
                  << " ms\n";
        return ok;
    };
    expect(timed("write all", [&] { return bench.update(verses); }), "write all of it");
    ApprovedBible later(folder, nullptr);
    ApprovedBible::Changes changes;
    expect(timed("read all", [&] { return later.update(bench.project, verses, changes); }) &&
               changes.verses.empty(),
           "every verse is as it was written");
    verses[43003016] = "One";
    expect(timed("write one", [&] { return later.update(bench.project, verses, changes); }) &&
               changes.verses.size() == 1 && bench.shown("John 3:16") == "One",
           "one of many");
}

} // namespace

int main() {
    const fs::path folder =
        fs::temp_directory_path() / ("verdad-approved-bible-" + verdad::computerName() + "-" +
                                     std::to_string(std::chrono::steady_clock::now()
                                                        .time_since_epoch().count()));
    testNames();
    testGrowing(folder / "growing");
    testRenaming(folder / "renaming");
    testSize(folder / "size");
    std::error_code ignored;
    fs::remove_all(folder, ignored);
    if (failures == 0) std::cout << "All tests passed\n";
    return failures == 0 ? 0 : 1;
}
