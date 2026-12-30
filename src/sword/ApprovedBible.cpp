#include "sword/ApprovedBible.h"

#include "app/Translations.h"
#include "project/FileUtils.h"

#include <filemgr.h>
#include <rawtext.h>
#include <versekey.h>

#include <algorithm>
#include <sstream>
#include <utility>

namespace verdad {
namespace {

namespace fs = std::filesystem;

constexpr const char* kVersification = "KJV";  // the verses of the Greek text
constexpr const char* kProjectEntry = "VerdadProject=";
constexpr std::size_t kLongestName = 24;
constexpr int kFirstBook = 40;  // Matthew
constexpr const char* kDataFiles[] = {"ot", "nt", "ot.vss", "nt.vss"};

std::string lowered(const std::string& text) {
    std::string out = text;
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

bool isLetterOrDigit(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

/// The letter without its accent, for the letters of the languages that a
/// short name is likely to be made from, or 0 to leave the character out.
char plainLetter(unsigned int character) {
    if (character == '\'') return 0;
    if (character < 0x80) return static_cast<char>(character);
    static const std::pair<const char32_t*, char> letters[] = {
        {U"áàâäãåā", 'a'}, {U"ÁÀÂÄÃÅĀ", 'A'}, {U"éèêëẽē", 'e'}, {U"ÉÈÊËẼĒ", 'E'},
        {U"íìîïĩī", 'i'},  {U"ÍÌÎÏĨĪ", 'I'},  {U"óòôöõō", 'o'}, {U"ÓÒÔÖÕŌ", 'O'},
        {U"úùûüũū", 'u'},  {U"ÚÙÛÜŨŪ", 'U'},  {U"ýÿỹ", 'y'},    {U"ÝŸỸ", 'Y'},
        {U"ñ", 'n'},       {U"Ñ", 'N'},       {U"ç", 'c'},      {U"Ç", 'C'},
    };
    for (const auto& [accented, plain] : letters) {
        for (const char32_t* c = accented; *c; ++c) {
            if (*c == character) return plain;
        }
    }
    return 0;
}

/// The words of a title in plain letters and digits.
std::vector<std::string> plainWords(const std::string& text) {
    std::vector<std::string> words(1);
    for (std::size_t i = 0; i < text.size();) {
        const auto first = static_cast<unsigned char>(text[i]);
        const std::size_t length = first < 0x80 ? 1 : first < 0xE0 ? 2 : first < 0xF0 ? 3 : 4;
        unsigned int character = length == 1 ? first : first & (0xFFu >> (length + 1));
        for (std::size_t k = 1; k < length && i + k < text.size(); ++k) {
            character = (character << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3Fu);
        }
        i += length;
        const char plain = plainLetter(character);
        if (isLetterOrDigit(plain)) words.back() += plain;
        else if (plain && !words.back().empty()) words.emplace_back();
    }
    if (words.back().empty()) words.pop_back();
    return words;
}

/// One line of a module's configuration.
std::string oneLine(const std::string& text) {
    std::string out;
    for (const char c : text) out += static_cast<unsigned char>(c) < 0x20 ? ' ' : c;
    // A backslash at the end would join the next line to this one.
    while (!out.empty() && (out.back() == '\\' || out.back() == ' ')) out.pop_back();
    return out;
}

/// The text as OSIS markup, with single spaces like SWORD returns it.
std::string markup(const std::string& text) {
    std::string out;
    bool space = false;
    for (const char c : text) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            space = !out.empty();
            continue;
        }
        if (space) out += ' ';
        space = false;
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        default: out += c;
        }
    }
    return out;
}

fs::path dataFolder(const fs::path& swordFolder, const std::string& name) {
    return swordFolder / "modules" / "texts" / "rawtext" / lowered(name);
}

fs::path configurationFile(const fs::path& swordFolder, const std::string& name) {
    return swordFolder / "mods.d" / (lowered(name) + ".conf");
}

sword::VerseKey newKey() {
    sword::VerseKey key;
    key.setVersificationSystem(kVersification);
    key.setAutoNormalize(false);
    return key;
}

/// False if there is no such verse in this numbering.
bool setKey(sword::VerseKey& key, int verse) {
    const int book = verse / 1000000 - kFirstBook + 1;
    const int chapter = verse / 1000 % 1000;
    key.setTestament(2);
    if (book < 1 || book > key.getBookMax()) return false;
    key.setBook(static_cast<char>(book));
    if (chapter < 1 || chapter > key.getChapterMax()) return false;
    key.setChapter(chapter);
    if (verse % 1000 < 1 || verse % 1000 > key.getVerseMax()) return false;
    key.setVerse(verse % 1000);
    return !key.popError();
}

} // namespace

ApprovedBible::ApprovedBible(fs::path swordFolder, std::function<void()> reload)
    : folder_(std::move(swordFolder))
    , reload_(std::move(reload)) {}

bool ApprovedBible::fail(const std::string& message) {
    error_ = message;
    return false;
}

std::string ApprovedBible::nameFor(const std::string& title) {
    std::string out;
    for (const auto& word : plainWords(title)) {
        // "Guaraní New Testament" becomes "GuaraniNT".
        if (out.empty()) out = word;
        else out += word[0] >= 'a' && word[0] <= 'z' ? static_cast<char>(word[0] - 'a' + 'A')
                                                     : word[0];
    }
    out = out.substr(0, kLongestName);
    return isUsableName(out) ? out : "Translation" + out;
}

bool ApprovedBible::isUsableName(const std::string& name) {
    return !name.empty() && name.size() <= kLongestName && !(name[0] >= '0' && name[0] <= '9') &&
           std::all_of(name.begin(), name.end(), isLetterOrDigit);
}

std::vector<ApprovedBible::Module> ApprovedBible::installed() const {
    std::vector<Module> out;
    std::error_code problem;
    for (fs::directory_iterator it(folder_ / "mods.d", problem), end; !problem && it != end;
         it.increment(problem)) {
        std::string text;
        std::string ignored;
        if (it->path().extension() != ".conf" || !readWholeFile(it->path(), text, ignored)) continue;
        std::istringstream lines(text);
        std::string line;
        while (std::getline(lines, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.size() > 2 && line[0] == '[' && line.back() == ']') {
                out.push_back({line.substr(1, line.size() - 2), ""});
            } else if (!out.empty() && line.compare(0, 14, kProjectEntry) == 0) {
                out.back().projectId = line.substr(14);
            }
        }
    }
    return out;
}

bool ApprovedBible::belongsTo(const std::string& name, const std::string& projectId) const {
    const auto modules = installed();
    return std::any_of(modules.begin(), modules.end(), [&](const Module& module) {
        return module.name == name && module.projectId == projectId;
    });
}

long ApprovedBible::changedAt(const fs::path& swordFolder, const std::string& name) {
    const fs::path index = dataFolder(swordFolder, name) / "nt.vss";
    std::error_code problem;
    return fs::exists(index, problem) ? sword::FileMgr::getFileModTime(index.string().c_str()) : 0;
}

bool ApprovedBible::writeConfiguration(const Project& project) {
    const std::string title = oneLine(project.title);
    std::ostringstream text;
    text << "[" << project.name << "]\n"
         << "DataPath=./modules/texts/rawtext/" << lowered(project.name) << "/\n"
         << "ModDrv=RawText\n"
            "SourceType=OSIS\n"
            "Encoding=UTF-8\n"
         << "Versification=" << kVersification << "\n"
         << "Lang=" << oneLine(project.language) << "\n"
         << "Feature=NoParagraphs\n"
         << "Abbreviation=" << project.name << "\n"
         << "Description=" << title << " (approved verses)\n"
         << "About=The approved verses of a translation that is still being made. Verdad adds "
            "verses when they are approved, and takes out those that have to be looked at "
            "again.\n"
         << "LCSH=Bible. N.T.\n"
         << "Version=1.0\n"
         << "MinimumVersion=1.5.9\n"
         << kProjectEntry << project.id << "\n";
    std::error_code problem;
    std::string error;
    fs::create_directories(folder_ / "mods.d", problem);
    return writeWholeFile(configurationFile(folder_, project.name), text.str(), error) ||
           fail(error);
}

bool ApprovedBible::makeFiles(const std::string& name) {
    const fs::path data = dataFolder(folder_, name);
    std::error_code problem;
    fs::create_directories(data, problem);
    if (problem) {
        return fail(tr("The folder {folder} can't be made.", {{"folder", data.u8string()}}));
    }
    sword::RawText::createModule(data.string().c_str(), kVersification);
    if (!fs::file_size(data / "nt.vss", problem) || problem) {
        return fail(tr("Can't write in the folder {folder}.", {{"folder", data.u8string()}}));
    }
    known_ = name;
    contents_.clear();
    return true;
}

void ApprovedBible::reload() {
    // SWORD may not notice that its copy of the configurations is old if
    // everything happens within a second. It makes a new one.
    std::error_code ignored;
    fs::remove(folder_ / "mods.d" / "modules-conf.cache", ignored);
    if (reload_) reload_();
}

/// Remove only the files that were made here.
void ApprovedBible::removeFiles(const std::string& name) {
    const fs::path data = dataFolder(folder_, name);
    std::error_code ignored;
    for (const char* file : kDataFiles) fs::remove(data / file, ignored);
    fs::remove(data, ignored);
}

void ApprovedBible::read(const std::string& name) {
    known_ = name;
    contents_.clear();
    sword::RawText module(dataFolder(folder_, name).string().c_str(), name.c_str(), "", nullptr,
                          sword::ENC_UTF8, sword::DIRECTION_LTR, sword::FMT_OSIS, "",
                          kVersification);
    sword::VerseKey key = newKey();
    setKey(key, kFirstBook * 1000000 + 1001);
    key.setAutoNormalize(true);
    for (; !key.popError(); key.increment(1)) {
        module.setKey(key);
        const std::string text = module.getRawEntry();
        if (text.empty()) continue;
        contents_[(key.getBook() + kFirstBook - 1) * 1000000 + key.getChapter() * 1000 +
                  key.getVerse()] = text;
    }
}

bool ApprovedBible::write(const std::string& name,
                          const std::map<int, std::string>& verses,
                          Changes& changes) {
    std::map<int, std::string> wanted;
    for (const auto& [verse, text] : verses) {
        std::string entry = markup(text);
        if (!entry.empty()) wanted.emplace(verse, std::move(entry));
    }
    std::map<int, std::string> different;
    for (const auto& [verse, text] : wanted) {
        const auto now = contents_.find(verse);
        if (now == contents_.end() || now->second != text) different[verse] = text;
    }
    for (const auto& [verse, text] : contents_) {
        if (!wanted.count(verse)) different[verse] = "";
    }
    if (different.empty()) return true;

    sword::RawText module(dataFolder(folder_, name).string().c_str(), name.c_str(), "", nullptr,
                          sword::ENC_UTF8, sword::DIRECTION_LTR, sword::FMT_OSIS, "",
                          kVersification);
    if (!module.isWritable()) {
        return fail(tr("The Bible module {name} can't be written.", {{"name", name}}));
    }
    sword::VerseKey key = newKey();
    for (const auto& [verse, text] : different) {
        if (!setKey(key, verse)) continue;
        module.setKey(key);
        if (text.empty()) module.deleteEntry();
        else module.setEntry(text.c_str(), static_cast<long>(text.size()));
        // SWORD doesn't say when the disk is full.
        if (text != module.getRawEntry()) {
            return fail(tr("The Bible module {name} can't be written. Is the disk full?",
                           {{"name", name}}));
        }
        if (text.empty()) contents_.erase(verse);
        else contents_[verse] = text;
        changes.verses.insert(verse);
    }
    return true;
}

bool ApprovedBible::update(const Project& project,
                           const std::map<int, std::string>& verses,
                           Changes& changes) {
    changes = {};
    error_.clear();
    if (folder_.empty() || project.id.empty() || !isUsableName(project.name)) {
        return fail(tr("The Bible module needs a short name."));
    }
    const std::string file = lowered(project.name);
    bool here = false;       // its files are here
    bool named = false;      // and it has the right name
    std::vector<std::string> before;  // names it had
    for (const auto& module : installed()) {
        const bool own = module.projectId == project.id;
        if (lowered(module.name) == file) {
            if (!own) {
                return fail(tr("There is another module with the short name {name}. Choose a "
                               "different one with Bible Module in the Project menu.",
                               {{"name", module.name}}));
            }
            here = true;
            named = module.name == project.name;
            if (!named) changes.removed.push_back(module.name);
        } else if (own) {
            before.push_back(module.name);
        }
    }
    if (here ? !changedAt(folder_, project.name) : !verses.empty()) {
        if (!makeFiles(project.name)) return false;
    } else if (here && known_ != project.name) {
        read(project.name);
    }
    if (here || !verses.empty()) {
        if (!write(project.name, verses, changes)) return false;
        // The module isn't listed until its text is there.
        if (!named) {
            if (!writeConfiguration(project)) return false;
            changes.modules = true;
        }
    }
    std::error_code ignored;
    for (const auto& name : before) {
        fs::remove(configurationFile(folder_, name), ignored);
        changes.modules = true;
        changes.removed.push_back(name);
    }
    if (changes.modules) reload();
    // Now nothing has these files open.
    for (const auto& name : before) removeFiles(name);
    return true;
}

bool ApprovedBible::remove(const std::string& projectId, Changes& changes) {
    changes = {};
    error_.clear();
    known_.clear();
    contents_.clear();
    std::vector<std::string> own;
    std::error_code problem;
    for (const auto& module : installed()) {
        if (projectId.empty() || module.projectId != projectId) continue;
        const fs::path file = configurationFile(folder_, module.name);
        if (!fs::remove(file, problem)) {
            return fail(tr("Can't remove the file {file}.", {{"file", file.u8string()}}));
        }
        own.push_back(module.name);
    }
    changes.modules = !own.empty();
    changes.removed = own;
    if (changes.modules) reload();
    for (const auto& name : own) removeFiles(name);
    return true;
}

} // namespace verdad
