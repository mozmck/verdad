#include "sword/LanguageNames.h"
#include "sword/ModuleCatalog.h"
#include "sword/ModuleInstallManager.h"
#include "sword/ModuleInstaller.h"
#include "sword/ModuleListing.h"
#include "sword/ModuleSourceList.h"
#include "sword/SwordManager.h"
#include "ui/ItemList.h"

#include <installmgr.h>
#include <swmgr.h>
#include <zlib.h>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace verdad;

int failures = 0;

void require(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

void writeFile(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

std::string readFile(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

/// A folder for one test. The home folder is changed to it, as SWORD looks
/// for modules there.
struct TestFolder {
    explicit TestFolder(const std::string& name)
        : path(fs::temp_directory_path() / ("verdad-module-list-" + name)) {
        fs::remove_all(path);
        fs::create_directories(library() / "mods.d");
        fs::create_directories(library() / "modules");
#ifdef _WIN32
        _putenv_s("HOME", path.string().c_str());
#else
        setenv("HOME", path.string().c_str(), 1);
#endif
    }
    ~TestFolder() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
    fs::path library() const { return path / ".sword"; }
    fs::path work() const { return path / ".sword" / "InstallMgr" / "work"; }
    fs::path path;
};

std::string conf(const std::string& name, const std::string& data, const std::string& version,
                 const std::string& more = "") {
    return "[" + name + "]\nDescription=" + name + " text\nDataPath=./" + data +
           "\nModDrv=RawText\nEncoding=UTF-8\nLang=en\nVersion=" + version + "\n" + more;
}

/// Puts a module with one file into a SWORD folder.
void addModule(const fs::path& root, const std::string& file, const std::string& name,
               const std::string& data, const std::string& version, const std::string& text,
               const std::string& more = "") {
    writeFile(root / "mods.d" / file, conf(name, data, version, more));
    writeFile(root / data / "nt", text);
}

/// A zip archive that stores its files as they are.
std::string makeZip(const std::vector<std::pair<std::string, std::string>>& files) {
    const auto number = [](size_t value, int size) {
        std::string bytes;
        for (int i = 0; i < size; ++i) bytes.push_back(static_cast<char>(value >> (8 * i) & 0xff));
        return bytes;
    };
    std::string archive;
    std::string directory;
    for (const auto& [name, text] : files) {
        const uLong sum = crc32(0, reinterpret_cast<const Bytef*>(text.data()),
                                static_cast<uInt>(text.size()));
        const std::string common = number(10, 2) + number(0, 2) + number(0, 2) + number(0, 4) +
                                   number(sum, 4) + number(text.size(), 4) +
                                   number(text.size(), 4) + number(name.size(), 2) + number(0, 2);
        directory += "PK\x01\x02" + number(10, 2) + common + number(0, 2) + number(0, 2) +
                     number(0, 2) + number(0, 4) + number(archive.size(), 4) + name;
        archive += "PK\x03\x04" + common + name + text;
    }
    const size_t start = archive.size();
    return archive + directory + "PK\x05\x06" + number(0, 4) + number(files.size(), 2) +
           number(files.size(), 2) + number(directory.size(), 4) + number(start, 4) + number(0, 2);
}

/// Gives files from memory in place of a server.
class FakeInstallMgr : public VerdadInstallMgr {
public:
    using VerdadInstallMgr::VerdadInstallMgr;

    std::map<std::string, std::string> files;  ///< By path on the server.
    int answer = 0;                            ///< When it is not 0, for everything.
    std::vector<std::string> asked;

    int remoteCopy(sword::InstallSource*, const char* source, const char* destination,
                   bool folder, const char*) override {
        asked.push_back(source);
        if (answer != 0) {
            // What came before the connection broke stays on the disk.
            writeFile(folder ? fs::path(destination) / "nt" : fs::path(destination), "part");
            return answer;
        }
        if (!folder) {
            // The same as for a transfer that was stopped.
            if (!files.count(source)) return -1;
            writeFile(destination, files[source]);
            return 0;
        }
        bool found = false;
        for (const auto& [path, text] : files) {
            if (path.rfind(std::string(source) + "/", 0) != 0) continue;
            writeFile(fs::path(destination) / path.substr(std::string(source).size() + 1), text);
            found = true;
        }
        return found ? 0 : -4;
    }
};

/// All files of a library but SWORD's cache, which it makes when it likes.
std::map<std::string, std::string> contents(const fs::path& library) {
    std::map<std::string, std::string> files;
    for (const auto& file : fs::recursive_directory_iterator(library)) {
        if (file.is_regular_file() && file.path().filename() != "modules-conf.cache") {
            files[fs::relative(file.path(), library).generic_string()] = readFile(file.path());
        }
    }
    return files;
}

void testInstallAgainFromFolder() {
    // SWORD's own installModule() leaves empty files here.
    TestFolder test("again");
    const fs::path source = test.path / "source";
    addModule(test.library(), "tr1894.conf", "TR1894", "modules/texts/rawtext/tr1894", "1.0",
              "old text");
    addModule(source, "tr1894.conf", "TR1894", "modules/texts/rawtext/tr1894", "1.0", "new text");

    sword::SWMgr library(test.library().string().c_str(), true, nullptr, false, false);
    FakeInstallMgr manager((test.library() / "InstallMgr").string().c_str());
    ModuleInstaller installer(manager, library, test.work());
    require(installer.installFromFolder(source, "TR1894") == 0, "a module installs again");
    require(readFile(test.library() / "modules/texts/rawtext/tr1894/nt") == "new text",
            "a module that is installed again has the new files");
    require(readFile(source / "modules/texts/rawtext/tr1894/nt") == "new text",
            "the source keeps its files");
    require(!fs::exists(test.work()), "the work folder is deleted");

    // The library itself may be a source as well.
    sword::SWMgr again(test.library().string().c_str(), true, nullptr, false, false);
    ModuleInstaller itself(manager, again, test.work());
    require(itself.installFromFolder(test.library(), "TR1894") == 0, "a module installs onto itself");
    require(readFile(test.library() / "modules/texts/rawtext/tr1894/nt") == "new text",
            "a module that is installed onto itself keeps its files");
}

void testUpdateReplacesOldFiles() {
    TestFolder test("update");
    const fs::path source = test.path / "source";
    addModule(test.library(), "old-name.conf", "Daily", "modules/lexdict/old/daily", "1.0", "old",
              "CipherKey=secret\n");
    addModule(test.library(), "other.conf", "Other", "modules/lexdict/old/other", "1.0", "other");
    addModule(source, "daily.conf", "Daily", "modules/lexdict/new/daily", "2.0", "new",
              "CipherKey=\n");

    sword::SWMgr library(test.library().string().c_str(), true, nullptr, false, false);
    FakeInstallMgr manager((test.library() / "InstallMgr").string().c_str());
    ModuleInstaller installer(manager, library, test.work());
    require(installer.installFromFolder(source, "Daily") == 0, "a module with a new folder installs");
    require(readFile(test.library() / "modules/lexdict/new/daily/nt") == "new", "new files are there");
    require(!fs::exists(test.library() / "modules/lexdict/old/daily"), "old files are deleted");
    require(!fs::exists(test.library() / "mods.d/old-name.conf"), "the old .conf file is deleted");
    require(readFile(test.library() / "modules/lexdict/old/other/nt") == "other",
            "other modules keep their files");
    const std::string entries = readFile(test.library() / "mods.d/daily.conf");
    require(entries.find("CipherKey=secret") != std::string::npos,
            "the key that the user typed is kept");
    require(entries.find("Version=2.0") != std::string::npos, "the new .conf file is there");
}

void testSharedFolder() {
    TestFolder test("shared");
    const fs::path source = test.path / "source";
    addModule(test.library(), "one.conf", "One", "modules/texts/both", "1.0", "one");
    addModule(test.library(), "two.conf", "Two", "modules/texts/both", "1.0", "one");
    writeFile(test.library() / "modules/texts/both/two", "two");
    addModule(source, "one.conf", "One", "modules/texts/both", "2.0", "new");
    sword::SWMgr library(test.library().string().c_str(), true, nullptr, false, false);
    FakeInstallMgr manager((test.library() / "InstallMgr").string().c_str());
    ModuleInstaller installer(manager, library, test.work());
    require(installer.installFromFolder(source, "One") == 0, "a module in a shared folder installs");
    require(readFile(test.library() / "modules/texts/both/two") == "two",
            "the other module in the folder keeps its files");
    require(readFile(test.library() / "modules/texts/both/nt") == "new", "its own files are new");
}

void testInstallFromServer() {
    TestFolder test("server");
    const std::string data = "modules/texts/rawtext/tr";
    addModule(test.library(), "tr.conf", "TR", data, "1.0", "old");
    const fs::path lists = test.library() / "InstallMgr" / "20200101000000";
    writeFile(lists / "mods.d/tr.conf", conf("TR", data, "2.0"));
    const auto before = contents(test.library());

    sword::InstallSource source("HTTPS");
    source.caption = "Server";
    source.uid = "20200101000000";
    bool stop = false;
    const auto install = [&](FakeInstallMgr& manager) {
        sword::SWMgr library(test.library().string().c_str(), true, nullptr, false, false);
        ModuleInstaller installer(manager, library, test.work());
        installer.stopped = [&] { return stop; };
        return installer.installFromSource(source, lists, "TR");
    };
    const std::string privatePath = (test.library() / "InstallMgr").string();

    FakeInstallMgr broken(privatePath.c_str());
    broken.answer = -3;
    require(install(broken) == sword::InstallMgr::REMOTE_ERROR_BASE - 3,
            "a broken connection is reported");
    require(contents(test.library()) == before, "a broken connection changes nothing");

    FakeInstallMgr stopped(privatePath.c_str());
    stopped.answer = -1;
    stop = true;
    require(install(stopped) == -1, "stopping is reported");
    require(stopped.asked.size() == 1, "nothing else is fetched after stopping");
    require(contents(test.library()) == before, "stopping changes nothing");
    stop = false;

    FakeInstallMgr hostile(privatePath.c_str());
    hostile.files["packages/TR.zip"] =
        makeZip({{"mods.d/tr.conf", conf("TR", data, "2.0")},
                 {data + "/nt", "bad"},
                 {"../../../../escaped", "bad"}});
    require(install(hostile) != 0, "an archive that leads out of its folder is refused");
    require(!fs::exists(test.library() / "escaped") && !fs::exists(test.path / "escaped"),
            "nothing is written outside of the folder");
    require(contents(test.library()) == before, "a refused archive changes nothing");

    FakeInstallMgr empty(privatePath.c_str());
    empty.files["packages/TR.zip"] =
        makeZip({{"mods.d/tr.conf", conf("TR", data, "2.0")}, {data + "/nt", ""}});
    require(install(empty) != 0, "a module without text is refused");
    require(contents(test.library()) == before, "a module without text changes nothing");

    FakeInstallMgr files(privatePath.c_str());
    files.files[data + "/nt"] = "from files";
    require(install(files) == 0, "a module installs file by file");
    require(readFile(test.library() / data / "nt") == "from files", "the files were fetched");

    FakeInstallMgr packages(privatePath.c_str());
    // The archive may be newer than the list.
    packages.files["packages/TR.zip"] =
        makeZip({{"mods.d/tr.conf", conf("TR", "modules/texts/moved/tr", "2.1")},
                 {"modules/texts/moved/tr/nt", "from archive"}});
    require(install(packages) == 0, "a module installs from an archive");
    require(readFile(test.library() / "modules/texts/moved/tr/nt") == "from archive",
            "the files of the archive are there");
    require(!fs::exists(test.library() / data), "the files of the version before are gone");
    const std::string entries = readFile(test.library() / "mods.d/tr.conf");
    require(entries.find("Version=2.1") != std::string::npos, "the .conf file of the archive is used");
    require(entries.find("InstallSourceID=20200101000000") != std::string::npos &&
                entries.find("InstallSourceCaption=Server") != std::string::npos,
            "the source is remembered");

    source.packagePreference = true;
    FakeInstallMgr nothing(privatePath.c_str());
    require(install(nothing) != 0, "a missing module is reported");
    require(nothing.asked.size() == 1, "a source of archives isn't asked for a folder");
}

void testModuleFiles() {
    TestFolder test("files");
    writeFile(test.path / "modules/full/dict.idx", "x");
    writeFile(test.path / "modules/empty/dict.idx", "");
    const auto path = [&](const char* name) { return (test.path / "modules" / name).string(); };
    require(moduleHasFiles(path("full"), "zLD"), "a folder with files");
    require(moduleHasFiles(path("full/"), "zText"), "a folder with a slash");
    require(moduleHasFiles(path("full/dict"), "zLD"), "the start of file names");
    require(!moduleHasFiles(path("full/other"), "zLD"), "no file with that name");
    require(!moduleHasFiles(path("empty"), "zLD"), "empty files");
    require(!moduleHasFiles(path("missing/dict"), "zLD"), "a missing folder");
    require(moduleHasFiles(path("missing"), "RawFiles"), "a personal commentary may be empty");

    require(moduleHasOwnFolder(path("full"), test.path), "a folder of its own");
    require(!moduleHasOwnFolder(path(""), test.path), "the folder of all modules");
    require(!moduleHasOwnFolder(test.path.string(), test.path), "the library");
    require(!moduleHasOwnFolder("", test.path), "no folder");
    require(!moduleHasOwnFolder(path("../elsewhere"), test.path), "a folder outside");
}

void testCatalog() {
    TestFolder test("catalog");
    const fs::path root = test.path / "source";
    writeFile(root / "mods.d/tdavid.conf",
              "[TDavid]\nDataPath=./modules/x/\nModDrv=RawCom\nLang=en\nVersion=2.1\n"
              "Description=Treasury of David\n"
              "About=By Spurgeon.\\par\\par Second \\\nline.\nInstallSize=1000\n");
    writeFile(root / "mods.d/latin.conf",
              "[Latin]\nDataPath=./modules/y/\nModDrv=RawText\nLang=es\n"
              "Description=Versi\xf3n Reina\nCipherKey=\n");
    writeFile(root / "mods.d/packed.conf",
              "[Packed]\nDataPath=./modules/z/\nModDrv=zText\nCompressType=XZ\nLang=en\n");
    const auto find = [](const ModuleList& list, const std::string& name) {
        for (const CatalogModule& module : list) {
            if (module.name == name) return module;
        }
        return CatalogModule{};
    };

    const ModuleList modules = readModuleFolder(root);
    require(modules.size() == 2, "modules that can't be opened are left out");
    const CatalogModule david = find(modules, "TDavid");
    require(david.type == "Commentaries", "type: " + david.type);
    require(david.version == "2.1" && david.installSize == 1000, "version and size");
    require(david.about.find("Second") != std::string::npos &&
                david.about.find("\\par") == std::string::npos &&
                david.about.find("line.") != std::string::npos,
            "About without its markup: " + david.about);
    require(find(modules, "Latin").description == "Versi\xc3\xb3n Reina", "text becomes UTF-8");
    require(find(modules, "Latin").locked, "an empty key means locked");
    require(foldForSearch("Versi\xc3\xb3n REINA") == "version reina", "folding");

    const fs::path cache = test.path / "cache";
    for (const bool replacedWhole : {true, false}) {
        ModuleCatalog first(cache);
        require(first.load(root, replacedWhole)->size() == 2, "a list is read");
        ModuleCatalog second(cache);
        const auto saved = second.load(root, replacedWhole);
        require(find(*saved, "TDavid").about == david.about &&
                    find(*saved, "TDavid").foldedAbout == david.foldedAbout,
                "the saved list is the same");
        require(second.loaded(root, replacedWhole) == saved, "the list is kept in memory");
    }
    ModuleCatalog catalog(cache);
    catalog.load(root, false);
    writeFile(root / "mods.d/new.conf", conf("New", "modules/n/", "1.0"));
    require(catalog.load(root, false)->size() == 3, "a changed folder is read again");
    require(ModuleCatalog(cache).load(test.path / "missing", true)->empty(), "a missing folder");
}

void testItemList() {
    const auto module = [](const std::string& name, const std::string& description,
                          const std::string& language) {
        ModuleInfo info;
        info.name = name;
        info.description = description;
        info.language = language;
        return info;
    };
    ItemList bibles;
    bibles.addModules({
        module("KJV", "King James Version (1769)", "en"),
        module("SpaRV", "La Santa Biblia Reina-Valera (1909)", "es"),
        module("SpaRVG", "Reina Valera G\xc3\xb3mez", "es"),
        module("TR", "Textus Receptus (1550/1894)", "grc"),
        module("TR1894", "Textus Receptus | Scrivener", "grc"),
        module("YLT", "Young's Literal Translation", "en"),
        module("engkjvcpb", "KJV Cambridge Paragraph Bible", "en"),
        module("f35", "", "grc"),
    });
    const auto names = [&](const std::string& typed) {
        std::string found;
        for (const std::size_t row : bibles.find(typed)) {
            found += (found.empty() ? "" : " ") + bibles.id(row);
        }
        return found;
    };
    const auto expect = [&](const std::string& typed, const std::string& wanted) {
        const std::string found = names(typed);
        require(found == wanted, "Bibles for \"" + typed + "\": " + found);
    };

    expect("", "engkjvcpb f35 KJV SpaRV SpaRVG TR TR1894 YLT");
    expect(" ( ", "engkjvcpb f35 KJV SpaRV SpaRVG TR TR1894 YLT");
    expect("tr", "TR TR1894 YLT");        // the name, its beginning, then a word
    expect("kjv", "KJV engkjvcpb");
    expect("king", "KJV");
    expect("gomez", "SpaRVG");            // without the accent
    expect("valera reina", "SpaRV SpaRVG");
    expect("reina-valera", "SpaRV SpaRVG");
    expect("spanish 1909", "SpaRV");      // the language and the description
    expect("SPANISH", "SpaRV SpaRVG");
    expect("reina greek", "");

    require(bibles.labels()[1] == "f35" &&
                bibles.labels()[6] == "TR1894: Textus Receptus | Scrivener",
            "labels of Bibles");
    require(bibles.rowOf("KJV") == 2 && !bibles.has("kjv") && bibles.firstId() == "engkjvcpb" &&
                bibles.labelOf("KJV") == "KJV: King James Version (1769)" &&
                bibles.labelOf("gone") == "gone",
            "rows of Bibles");
    const ItemList others = bibles.without({"KJV", "TR", "missing"});
    require(others.size() == 6 && !others.has("KJV") &&
                others.find("receptus") == std::vector<std::size_t>{4},
            "a list without some Bibles");
    require(ItemList().empty() && ItemList().firstId().empty() && ItemList().find("kjv").empty(),
            "an empty list");

    // Other items keep their order, and can have the same label.
    ItemList plans;
    plans.add("7", "Whole Bible (3/365)");
    plans.add("2", "New Testament");
    plans.add("9", "Whole Bible (3/365)");
    plans.addModules({module("abc", "", "en"), module("Abbott", "", "en")});
    require(plans.find("bible") == std::vector<std::size_t>{0, 2} && plans.id(2) == "9" &&
                plans.find("new testament") == std::vector<std::size_t>{1} &&
                plans.id(3) == "Abbott" && plans.size() == 5 &&
                plans.generalItems() == 3 && plans.without({"2"}).generalItems() == 2 &&
                bibles.generalItems() == 0,
            "a list of other items");
}

CatalogModule entry(const std::string& name, const std::string& description,
                    const std::string& version, const std::string& language = "en",
                    const std::string& about = "", const std::string& type = "Biblical Texts") {
    CatalogModule module;
    module.name = name;
    module.description = description;
    module.version = version;
    module.language = language;
    module.about = about;
    module.type = type;
    module.foldedName = foldForSearch(name);
    module.foldedDescription = foldForSearch(description);
    module.foldedAbout = foldForSearch(about);
    return module;
}

void testListing() {
    const auto list = [](ModuleList modules) {
        return std::make_shared<const ModuleList>(std::move(modules));
    };
    const std::vector<SourceModules> sources = {
        {"First", false,
         list({entry("KJV", "King James Version", "2.0"), entry("Old", "Old one", "1.0"),
               entry("SME", "Morning and Evening", "1.0", "en", "By Spurgeon"),
               entry("SpurgeonSermons", "Sermons", "1.0", "en", "", "Generic Books")})},
        {"Second", false, list({entry("KJV", "King James Version", "2.10")})},
        {"Folder", true,
         list({entry("Old", "Old one", "1.0"), entry("RV", "Reina-Valera", "1.0", "es")})}};
    InstalledModules installed;
    installed.modules = list({entry("KJV", "King James Version", "2.9"), entry("Old", "Old one", "1.0"),
                              entry("Mine", "Only here", ""), entry("RV", "Reina-Valera", "1.0", "es")});
    installed.removable = {"KJV", "Mine", "SME"};
    installed.damaged = {"RV"};
    const ModuleListing listing = listModules(sources, installed);
    const auto row = [&](const std::string& name) {
        for (const ListedModule& module : listing.modules) {
            if (module.name == name) return module;
        }
        return ListedModule{};
    };
    require(listing.modules.size() == 6, "every module has one row");
    require(row("KJV").offers.size() == 2 && row("KJV").offers[0].source == "Second",
            "version 2.10 is newer than 2.9");
    require(row("KJV").status() == ModuleStatus::Update, "an update");
    require(row("Old").offers[0].source == "Folder", "a folder comes first for the same version");
    require(row("Old").status() == ModuleStatus::Installed, "installed");
    require(row("Mine").offers.empty() && row("Mine").status() == ModuleStatus::Installed,
            "a module that no source has");
    require(row("SME").status() == ModuleStatus::NotInstalled && !row("SME").removable,
            "a module that isn't installed can't be removed");
    require(row("KJV").removable && !row("Old").removable, "what can be removed");
    require(row("RV").status() == ModuleStatus::Damaged, "a damaged module");

    const auto names = [&](const ModuleFilter& filter, ModuleSort sort = ModuleSort::Best,
                           bool descending = false) {
        std::string text;
        for (const size_t at : filterModules(listing, filter, sort, descending).rows) {
            text += (text.empty() ? "" : " ") + listing.modules[at].name;
        }
        return text;
    };
    ModuleFilter filter;
    require(names(filter) == "KJV Mine Old RV SME SpurgeonSermons", "by name: " + names(filter));
    require(names(filter, ModuleSort::Name, true) == "SpurgeonSermons SME RV Old Mine KJV",
            "by name, the other way");
    filter.words = "spurgeon";
    require(names(filter) == "SpurgeonSermons SME", "the name counts more than About");
    const FilteredModules found = filterModules(listing, filter, ModuleSort::Best, false);
    require(found.counts[static_cast<size_t>(ModuleKind::All)] == 2 &&
                found.counts[static_cast<size_t>(ModuleKind::Book)] == 1,
            "counts of each kind");
    filter.kind = ModuleKind::Bible;
    require(names(filter) == "SME", "one kind");
    require(filterModules(listing, filter, ModuleSort::Best, false)
                    .counts[static_cast<size_t>(ModuleKind::Book)] == 1,
            "the kind doesn't change the counts");
    filter = {};
    filter.words = "  JAMES king ";
    require(names(filter) == "KJV", "words in any order");
    filter = {};
    filter.language = "es";
    require(names(filter) == "RV", "one language");
    filter = {};
    filter.show = ModuleShow::Updates;
    require(names(filter, ModuleSort::Status) == "RV KJV", "updates and repairs");
    filter.show = ModuleShow::NotInstalled;
    require(names(filter) == "SME SpurgeonSermons", "new modules");

    // Mine and RV don't tell their size.
    ModuleListing sized = listing;
    const std::map<std::string, long long> sizes = {
        {"KJV", 5000}, {"Old", 200}, {"SME", 90000}, {"SpurgeonSermons", 200}};
    std::map<std::string, CatalogModule> withSize;
    for (ListedModule& module : sized.modules) {
        CatalogModule& same = withSize[module.name];
        same = module.shown();
        const auto size = sizes.find(module.name);
        same.installSize = size == sizes.end() ? 0 : size->second;
        module.offers.clear();
        module.installed = &same;
    }
    const auto bySize = [&](bool descending) {
        std::string text;
        for (const size_t at : filterModules(sized, {}, ModuleSort::Size, descending).rows) {
            text += (text.empty() ? "" : " ") + sized.modules[at].name;
        }
        return text;
    };
    require(bySize(false) == "Old SpurgeonSermons KJV SME Mine RV",
            "smallest first, unknown sizes last: " + bySize(false));
    require(bySize(true) == "SME KJV Old SpurgeonSermons Mine RV",
            "largest first, unknown sizes last: " + bySize(true));
    require(languageName("es") == "Spanish" && baseLanguageCode("pt-BR") == "pt", "languages");
}

void testSources() {
    ModuleSource source;
    require(parseSourceAddress("https://example.org/pub/sword", source).empty() &&
                source.type == "HTTPS" && source.host == "example.org" &&
                source.path == "/pub/sword",
            "an address");
    require(source.address() == "https://example.org/pub/sword" && !source.insecure(), "and back");
    require(!parseSourceAddress("gopher://example.org/x", source).empty(), "an unknown protocol");
    require(!parseSourceAddress("", source).empty(), "no address");

    TestFolder test("sources");
    const std::string folder = (test.library() / "InstallMgr").string();
    const fs::path modules = test.path / "My modules";
    addModule(modules, "x.conf", "X", "modules/x", "1.0", "x");
    std::string added;
    {
        ModuleSourceList list(folder, "");
        require(list.addRemote("Example", "http://example.org/sword").empty(), "a server is added");
        require(!list.addRemote("example", "http://example.com/sword").empty(),
                "a name can't be used twice");
        require(list.addLocal(modules.string(), added).empty() && !added.empty(),
                "a folder is added");
        require(list.sources().size() == 2, "both are listed");
        require(list.change("Example", "Better", "https://example.org/sword").empty(), "a change");
    }
    ModuleSourceList list(folder, "");
    require(list.find("Example") == nullptr && list.find("Better") != nullptr &&
                list.find("Better")->type == "HTTPS",
            "a change is stored");
    const ModuleSource* local = list.find(added);
    require(local && local->local && readModuleFolder(local->folder).size() == 1,
            "the folder is stored");
    require(list.remote("Better") != nullptr, "the server can be used");
    list.remove("Better");
    require(ModuleSourceList(folder, "").sources().size() == 1, "a source is removed");

    require(findModuleFolder(modules) == modules, "the folder itself");
    require(findModuleFolder(modules / "mods.d") == modules, "the folder above mods.d");
    require(findModuleFolder(test.path / "nothing").empty(), "no modules");
}

} // namespace

int main() {
    testInstallAgainFromFolder();
    testUpdateReplacesOldFiles();
    testSharedFolder();
    testInstallFromServer();
    testModuleFiles();
    testCatalog();
    testListing();
    testItemList();
    testSources();
    if (failures != 0) {
        std::cerr << failures << " module list test(s) failed.\n";
        return 1;
    }
    std::cout << "All module list tests passed.\n";
    return 0;
}
