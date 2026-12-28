#include "sword/ModuleCatalog.h"

#include "search/SmartSearch.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <string_view>
#include <system_error>
#include <unordered_map>

namespace verdad {
namespace {

namespace fs = std::filesystem;

/// Change this whenever what is saved, or how it is made, changes.
constexpr char kCacheFormat[] = "verdad modules 1\n";

bool isBlank(char c) {
    return c == ' ' || c == '\t' || c == '\r';
}

std::string_view stripped(std::string_view text) {
    while (!text.empty() && (isBlank(text.front()) || text.front() == '\n')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (isBlank(text.back()) || text.back() == '\n')) {
        text.remove_suffix(1);
    }
    return text;
}

bool equalsNoCase(std::string_view a, std::string_view b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) {
               return std::tolower(x) == std::tolower(y);
           });
}

bool isUtf8(const std::string& text) {
    for (size_t i = 0; i < text.size();) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        const size_t length = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2
                            : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
        if (length == 0 || i + length > text.size()) return false;
        for (size_t k = 1; k < length; ++k) {
            if ((static_cast<unsigned char>(text[i + k]) & 0xC0) != 0x80) return false;
        }
        i += length;
    }
    return true;
}

void appendUtf8(std::string& out, unsigned long code) {
    if (code < 0x80) {
        out.push_back(static_cast<char>(code));
    } else if (code < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (code >> 6)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else if (code < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (code >> 12)));
        out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else if (code < 0x110000) {
        out.push_back(static_cast<char>(0xF0 | (code >> 18)));
        out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    }
}

/// Old modules have .conf files in Windows-1252.
std::string toUtf8(std::string text) {
    if (isUtf8(text)) return text;
    static constexpr unsigned short kHigh[32] = {
        0x20AC, 0x81,   0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
        0x2039, 0x0152, 0x8D,   0x017D, 0x8F,   0x90,   0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
        0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x9D,   0x017E, 0x0178};
    std::string out;
    out.reserve(text.size() + text.size() / 8);
    for (const char raw : text) {
        const unsigned char c = static_cast<unsigned char>(raw);
        appendUtf8(out, c >= 0x80 && c < 0xA0 ? kHigh[c - 0x80] : c);
    }
    return out;
}

std::string collapsed(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        if (isBlank(c) || c == '\n') {
            if (!out.empty() && out.back() != ' ') out.push_back(' ');
        } else {
            out.push_back(c);
        }
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

/// The About text is a small part of RTF, sometimes with HTML in it.
std::string plainAbout(const std::string& about) {
    std::string out;
    out.reserve(about.size());
    for (size_t i = 0; i < about.size(); ++i) {
        const char c = about[i];
        if (c == '\\' && i + 1 < about.size()) {
            const char next = about[i + 1];
            const bool number = i + 2 < about.size() &&
                (std::isdigit(static_cast<unsigned char>(about[i + 2])) || about[i + 2] == '-');
            if (next == 'u' && number) {
                char* end = nullptr;
                long code = std::strtol(about.c_str() + i + 2, &end, 10);
                if (code < 0) code += 65536;
                appendUtf8(out, static_cast<unsigned long>(code));
                i = static_cast<size_t>(end - about.c_str()) - 1;
                // One character follows for programs that can't show the code.
                if (i + 1 < about.size() && about[i + 1] == '?') ++i;
                continue;
            }
            if (std::isalpha(static_cast<unsigned char>(next))) {
                size_t end = i + 1;
                while (end < about.size() &&
                       std::isalpha(static_cast<unsigned char>(about[end]))) {
                    ++end;
                }
                const std::string_view word(about.data() + i + 1, end - i - 1);
                if (word.compare(0, 4, "pard") == 0) {
                    i += 4;
                    continue;
                }
                if (word.compare(0, 3, "par") == 0) {
                    out.push_back('\n');
                    i += 3;
                    continue;
                }
                if (word.compare(0, 2, "qc") == 0) {
                    i += 2;
                    continue;
                }
            } else if (next == ' ' || next == '\n') {
                ++i;
                continue;
            }
        }
        if (c == '<') {
            const size_t close = about.find('>', i);
            if (close != std::string::npos) {
                const std::string_view tag(about.data() + i, close - i);
                if (tag.compare(0, 2, "<p") == 0 || tag.compare(0, 3, "<br") == 0) {
                    out.push_back('\n');
                }
                i = close;
                continue;
            }
        }
        if (c == '&') {
            static constexpr struct {
                const char* name;
                const char* text;
            } kEntities[] = {{"&lt;", "<"},    {"&gt;", ">"},  {"&quot;", "\""},
                             {"&#39;", "'"},   {"&apos;", "'"}, {"&nbsp;", " "},
                             {"&amp;", "&"},   {"&copy;", "©"}};
            bool replaced = false;
            for (const auto& entity : kEntities) {
                const size_t length = std::strlen(entity.name);
                if (about.compare(i, length, entity.name) == 0) {
                    out += entity.text;
                    i += length - 1;
                    replaced = true;
                    break;
                }
            }
            if (replaced) continue;
        }
        out.push_back(c);
    }

    // Tidy the lines: no blanks at their ends, and at most one empty line.
    std::string tidy;
    tidy.reserve(out.size());
    size_t start = 0;
    int empty = 0;
    while (start <= out.size()) {
        const size_t end = std::min(out.find('\n', start), out.size());
        const std::string_view line = stripped(std::string_view(out).substr(start, end - start));
        start = end + 1;
        if (line.empty()) {
            ++empty;
            continue;
        }
        if (!tidy.empty()) tidy += empty > 0 ? "\n\n" : "\n";
        tidy.append(line);
        empty = 0;
    }
    return tidy;
}

/// The type that SWORD gives a module of this driver.
const char* typeForDriver(std::string_view driver, bool verseKeyed) {
    for (const char* name : {"zText", "zText4", "RawText", "RawText4", "RawGBF"}) {
        if (equalsNoCase(driver, name)) return "Biblical Texts";
    }
    for (const char* name : {"zCom", "zCom4", "RawCom", "RawCom4", "RawFiles", "HREFCom"}) {
        if (equalsNoCase(driver, name)) return "Commentaries";
    }
    for (const char* name : {"zLD", "RawLD", "RawLD4"}) {
        if (equalsNoCase(driver, name)) return "Lexicons / Dictionaries";
    }
    if (equalsNoCase(driver, "RawGenBook")) return verseKeyed ? "Biblical Texts" : "Generic Books";
    return nullptr;
}

bool readWholeFile(const fs::path& path, std::string& data) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const std::streamoff size = in.tellg();
    if (size < 0) return false;
    data.resize(static_cast<size_t>(size));
    in.seekg(0);
    in.read(data.data(), size);
    return static_cast<std::streamoff>(in.gcount()) == size;
}

/// One section of a .conf file. As in SWORD, the first of several entries
/// with the same key counts.
struct ConfSection {
    std::string name;
    std::unordered_map<std::string, std::string> entries;
};

/// Reads a .conf file by the rules of sword::SWConfig.
std::vector<ConfSection> parseConf(std::string_view data) {
    std::vector<ConfSection> sections;
    if (data.compare(0, 3, "\xEF\xBB\xBF") == 0) data.remove_prefix(3);

    std::string line;
    size_t at = 0;
    while (at < data.size()) {
        line.clear();
        bool more = true;
        while (more && at < data.size()) {
            const size_t end = std::min(data.find('\n', at), data.size());
            std::string_view part = data.substr(at, end - at);
            at = end + 1;
            while (!part.empty() && isBlank(part.back())) part.remove_suffix(1);
            if (line.empty()) {
                while (!part.empty() && isBlank(part.front())) part.remove_prefix(1);
            }
            // A line that ends in a backslash goes on in the next one.
            more = !part.empty() && part.back() == '\\';
            if (more) part.remove_suffix(1);
            line.append(part);
        }
        if (line.empty() || line[0] == '#') continue;
        if (line[0] == '[') {
            sections.push_back({line.substr(1, line.find(']') - 1), {}});
            continue;
        }
        if (sections.empty()) continue;
        const size_t equals = line.find('=');
        if (equals == 0) continue;
        std::string key(stripped(std::string_view(line).substr(0, equals)));
        std::string value;
        if (equals != std::string::npos) {
            value = std::string(stripped(std::string_view(line).substr(equals + 1)));
        }
        sections.back().entries.emplace(std::move(key), std::move(value));
    }
    return sections;
}

void addModulesOf(const fs::path& confFile, std::map<std::string, CatalogModule>& modules) {
    std::string data;
    if (!readWholeFile(confFile, data)) return;
    for (const ConfSection& section : parseConf(data)) {
        CatalogModule module;
        const auto value = [&](const char* key) -> const char* {
            const auto found = section.entries.find(key);
            return found == section.entries.end() ? nullptr : found->second.c_str();
        };
        if (makeCatalogModule(section.name, value, module)) {
            modules.emplace(module.name, std::move(module));
        }
    }
}

std::vector<fs::path> confFilesIn(const fs::path& root) {
    std::vector<fs::path> files;
    std::error_code problem;
    for (fs::directory_iterator it(root / "mods.d", problem), end; !problem && it != end;
         it.increment(problem)) {
        if (it->path().extension() == ".conf") files.push_back(it->path());
    }
    if (files.empty() && fs::is_regular_file(root / "mods.conf", problem)) {
        files.push_back(root / "mods.conf");
    }
    std::sort(files.begin(), files.end());
    return files;
}

std::string fileStamp(const fs::path& path, bool withSize) {
    std::error_code problem;
    const auto time = fs::last_write_time(path, problem);
    if (problem) return "-";
    // On macOS the count is a type of 128 bits, which std::to_string() doesn't take.
    std::string stamp =
        std::to_string(static_cast<long long>(time.time_since_epoch().count()));
    if (withSize) {
        const auto size = fs::file_size(path, problem);
        stamp += ' ' + std::to_string(problem ? 0 : size);
    }
    return stamp;
}

std::uint64_t hashOf(std::string_view text, std::uint64_t hash = 1469598103934665603ULL) {
    for (const char c : text) {
        hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ULL;
    }
    return hash;
}

/// Changes when the .conf files of the folder do. Empty if it has none.
std::string folderStamp(const fs::path& root, bool replacedWhole) {
    std::error_code problem;
    const bool hasFolder = fs::is_directory(root / "mods.d", problem);
    if (hasFolder && replacedWhole) return "folder " + fileStamp(root / "mods.d", false);

    std::uint64_t hash = hashOf("");
    size_t count = 0;
    for (const fs::path& file : confFilesIn(root)) {
        hash = hashOf(file.filename().u8string(), hash);
        hash = hashOf(fileStamp(file, true), hash);
        ++count;
    }
    if (count == 0) return hasFolder ? "none" : "";
    return "files " + std::to_string(count) + ' ' + std::to_string(hash);
}

// The saved list: the format line, then all texts, each after its length.

void putText(std::string& out, const std::string& text) {
    std::uint32_t size = static_cast<std::uint32_t>(text.size());
    for (int i = 0; i < 4; ++i) {
        out.push_back(static_cast<char>(size & 0xFF));
        size >>= 8;
    }
    out += text;
}

bool takeText(std::string_view& data, std::string& text) {
    if (data.size() < 4) return false;
    std::uint32_t size = 0;
    for (int i = 3; i >= 0; --i) size = (size << 8) | static_cast<unsigned char>(data[i]);
    data.remove_prefix(4);
    if (data.size() < size) return false;
    text.assign(data.data(), size);
    data.remove_prefix(size);
    return true;
}

template <typename Module, typename Visit>
void eachText(Module& module, Visit visit) {
    visit(module.name);
    visit(module.description);
    visit(module.about);
    visit(module.type);
    visit(module.category);
    visit(module.language);
    visit(module.version);
    visit(module.date);
    visit(module.license);
    visit(module.foldedName);
    visit(module.foldedDescription);
    visit(module.foldedAbout);
}

bool readSaved(const fs::path& file, const std::string& root, const std::string& stamp,
               ModuleList& modules) {
    std::string data;
    if (!readWholeFile(file, data)) return false;
    std::string_view rest(data);
    const std::string_view format(kCacheFormat);
    if (rest.compare(0, format.size(), format) != 0) return false;
    rest.remove_prefix(format.size());

    std::string text;
    if (!takeText(rest, text) || text != root) return false;
    if (!takeText(rest, text) || text != stamp) return false;
    if (!takeText(rest, text)) return false;
    const size_t count = std::strtoull(text.c_str(), nullptr, 10);
    if (count > data.size()) return false;
    modules.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        CatalogModule module;
        bool good = true;
        eachText(module, [&](std::string& field) { good = good && takeText(rest, field); });
        std::string size, locked;
        if (!good || !takeText(rest, size) || !takeText(rest, locked)) return false;
        module.installSize = std::strtoll(size.c_str(), nullptr, 10);
        module.locked = locked == "1";
        modules.push_back(std::move(module));
    }
    return rest.empty();
}

void save(const fs::path& file, const std::string& root, const std::string& stamp,
          const ModuleList& modules) {
    std::string data(kCacheFormat);
    putText(data, root);
    putText(data, stamp);
    putText(data, std::to_string(modules.size()));
    for (const CatalogModule& module : modules) {
        eachText(module, [&](const std::string& field) { putText(data, field); });
        putText(data, std::to_string(module.installSize));
        putText(data, module.locked ? "1" : "0");
    }

    // The saved list only saves time, so problems with it are no problem.
    std::error_code ignored;
    fs::create_directories(file.parent_path(), ignored);
    fs::path part = file;
    part += ".part";
    {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        if (!out) {
            out.close();
            fs::remove(part, ignored);
            return;
        }
    }
    fs::rename(part, file, ignored);
    if (ignored) fs::remove(part, ignored);
}

} // namespace

std::string foldForSearch(const std::string& text) {
    std::string folded = smart_search::foldSearchText(smart_search::stripDiacritics(text));
    for (size_t i = 0; i < folded.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(folded[i]);
        if (c < 0x80) {
            folded[i] = static_cast<char>(std::tolower(c));
        } else if (c == 0xD0 && i + 1 < folded.size()) {
            // Cyrillic capitals.
            const unsigned char next = static_cast<unsigned char>(folded[i + 1]);
            if (next >= 0x90 && next < 0xA0) {
                folded[i + 1] = static_cast<char>(next + 0x20);
            } else if (next >= 0xA0 && next < 0xB0) {
                folded[i] = static_cast<char>(0xD1);
                folded[i + 1] = static_cast<char>(next - 0x20);
            } else if (next >= 0x80 && next < 0x90) {
                folded[i] = static_cast<char>(0xD1);
                folded[i + 1] = static_cast<char>(next + 0x10);
            }
            ++i;
        }
    }
    return folded;
}

bool makeCatalogModule(const std::string& name,
                       const std::function<const char*(const char* key)>& value,
                       CatalogModule& module) {
    const auto text = [&](const char* key) -> std::string {
        const char* found = value(key);
        return found ? found : "";
    };
    // The same names and folders that sword::SWMgr refuses.
    if (name.empty() || name.find("..") != std::string::npos ||
        name.find_first_of("/\\") != std::string::npos ||
        text("DataPath").find("..") != std::string::npos) {
        return false;
    }
    const char* driverType =
        typeForDriver(text("ModDrv"), equalsNoCase(text("KeyType"), "VerseKey"));
    if (!driverType) return false;
    // Verdad builds SWORD without XZ (SWORD_NO_XZ), so it can't open these.
    if (equalsNoCase(text("CompressType"), "XZ")) return false;

    module.name = name;
    const char* type = value("Type");
    module.type = type ? type : driverType;
    module.category = text("Category");
    if (module.type == "Utility" || module.category == "Utility") return false;
    if (module.category.empty() && text("Feature") == "DailyDevotion") {
        module.category = "Daily Devotional";
    }
    module.description = collapsed(toUtf8(text("Description")));
    if (module.description.empty()) module.description = collapsed(toUtf8(text("ShortPromo")));
    module.about = plainAbout(toUtf8(text("About")));
    module.language = text("Lang");
    if (module.language.empty()) module.language = "en";
    module.version = text("Version");
    module.date = text("SwordVersionDate");
    module.license = collapsed(toUtf8(text("DistributionLicense")));
    module.installSize = std::max(0LL, std::strtoll(text("InstallSize").c_str(), nullptr, 10));
    const char* key = value("CipherKey");
    module.locked = key && !*key;

    module.foldedName = foldForSearch(module.name);
    module.foldedDescription = foldForSearch(module.description);
    module.foldedAbout = foldForSearch(module.about);
    return true;
}

ModuleList readModuleFolder(const fs::path& root) {
    std::map<std::string, CatalogModule> byName;
    for (const fs::path& file : confFilesIn(root)) addModulesOf(file, byName);

    ModuleList modules;
    modules.reserve(byName.size());
    for (auto& entry : byName) modules.push_back(std::move(entry.second));
    return modules;
}

ModuleCatalog::ModuleCatalog(fs::path cacheFolder)
    : cacheFolder_(std::move(cacheFolder)) {}

fs::path ModuleCatalog::cacheFile(const std::string& key) const {
    char name[40];
    std::snprintf(name, sizeof(name), "%016llx.modules",
                  static_cast<unsigned long long>(hashOf(key)));
    return cacheFolder_ / name;
}

std::shared_ptr<const ModuleList> ModuleCatalog::loaded(const fs::path& root,
                                                        bool replacedWhole) {
    const std::string key = root.lexically_normal().u8string();
    const std::string stamp = folderStamp(root, replacedWhole);
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = entries_.find(key);
    return found != entries_.end() && found->second.stamp == stamp ? found->second.modules
                                                                   : nullptr;
}

std::shared_ptr<const ModuleList> ModuleCatalog::load(const fs::path& root,
                                                      bool replacedWhole) {
    const std::string key = root.lexically_normal().u8string();
    const std::string stamp = folderStamp(root, replacedWhole);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = entries_.find(key);
        if (found != entries_.end() && found->second.stamp == stamp) {
            return found->second.modules;
        }
    }

    auto modules = std::make_shared<ModuleList>();
    if (!stamp.empty()) {
        const bool onDisk = !cacheFolder_.empty();
        if (!onDisk || !readSaved(cacheFile(key), key, stamp, *modules)) {
            *modules = readModuleFolder(root);
            if (onDisk) save(cacheFile(key), key, stamp, *modules);
        }
    }

    std::lock_guard<std::mutex> lock(mutex_);
    entries_[key] = {stamp, modules};
    return modules;
}

} // namespace verdad
