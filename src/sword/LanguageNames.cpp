#include "sword/LanguageNames.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <string_view>
#include <unordered_map>

namespace verdad {
namespace {

struct Catalog {
    std::unordered_map<std::string, std::string> english;
    std::unordered_map<std::string, std::string> own;
    std::unordered_map<std::string, std::string> shortCodes;
};

std::string trimmed(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) {
        text.remove_prefix(1);
    }
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) {
        text.remove_suffix(1);
    }
    return std::string(text);
}

std::string lowered(std::string text) {
    for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

/// "Greek, Ancient (to 1453)" -> "Greek, Ancient"; "Spanish; Castilian" -> "Spanish".
std::string shortName(std::string name) {
    name = name.substr(0, name.find(';'));
    const size_t open = name.rfind('(');
    if (open != std::string::npos && name.back() == ')' &&
        std::any_of(name.begin() + static_cast<std::ptrdiff_t>(open), name.end(),
                    [](unsigned char c) { return std::isdigit(c) != 0; })) {
        name = trimmed(name.substr(0, open));
        constexpr std::string_view dot = "·";
        if (name.size() > dot.size() &&
            name.compare(name.size() - dot.size(), dot.size(), dot) == 0) {
            name.resize(name.size() - dot.size());
        }
    }
    return trimmed(name);
}

/// The value of `"key": "value"` if the line holds that key.
bool readField(std::string_view line, std::string_view key, std::string& value) {
    if (line.size() < key.size() + 2 || line[0] != '"' ||
        line.compare(1, key.size(), key) != 0 || line[key.size() + 1] != '"') {
        return false;
    }
    size_t at = line.find('"', line.find(':', key.size() + 2));
    if (at == std::string_view::npos) return false;
    value.clear();
    for (++at; at < line.size() && line[at] != '"'; ++at) {
        if (line[at] == '\\' && at + 1 < line.size()) ++at;
        value.push_back(line[at]);
    }
    return true;
}

/// The files of the iso-codes package have one field on each line.
void readIsoCodes(Catalog& catalog, const char* path) {
    std::ifstream in(path);
    std::string line, alpha2, alpha3, name, common;
    while (std::getline(in, line)) {
        const size_t start = line.find_first_not_of(" \t");
        if (start == std::string::npos) continue;
        const std::string_view text = std::string_view(line).substr(start);
        if (text[0] == '{') {
            alpha2.clear();
            alpha3.clear();
            name.clear();
            common.clear();
        } else if (text[0] == '}') {
            const std::string best = shortName(common.empty() ? name : common);
            if (best.empty() || alpha3.empty()) continue;
            catalog.english.emplace(alpha3, best);
            if (!alpha2.empty()) {
                catalog.english.emplace(alpha2, best);
                catalog.shortCodes.emplace(alpha3, alpha2);
            }
        } else if (!readField(text, "alpha_2", alpha2) &&
                   !readField(text, "alpha_3", alpha3) &&
                   !readField(text, "common_name", common)) {
            readField(text, "name", name);
        }
    }
}

/// Lines of code, tab, and the name in the language itself.
void readOwnNames(Catalog& catalog, const char* path) {
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        const size_t tab = line.find('\t');
        if (tab == std::string::npos || line[0] == '#') continue;
        catalog.own.emplace(lowered(trimmed(line.substr(0, tab))),
                            shortName(trimmed(line.substr(tab + 1))));
    }
}

const Catalog& catalog() {
    static const Catalog built = [] {
        Catalog names;
        names.english = {{"el", "Greek"}, {"grc", "Greek, Ancient"}, {"he", "Hebrew"}};
        names.shortCodes = {{"gre", "el"}, {"hbo", "he"}, {"fre", "fr"}, {"ger", "de"},
                            {"dut", "nl"}, {"chi", "zh"}, {"cze", "cs"}, {"rum", "ro"},
                            {"per", "fa"}, {"arm", "hy"}, {"geo", "ka"}, {"wel", "cy"},
                            {"slo", "sk"}, {"alb", "sq"}, {"bur", "my"}, {"may", "ms"},
                            {"mac", "mk"}, {"baq", "eu"}, {"ice", "is"}, {"mao", "mi"}};
        readIsoCodes(names, "/usr/share/iso-codes/json/iso_639-2.json");
        readIsoCodes(names, "/usr/share/iso-codes/json/iso_639-3.json");
        readOwnNames(names, "/usr/share/xiphos/languages");

        // For computers without those files.
        struct Known {
            const char* code;
            const char* code3;
            const char* name;
            const char* own;
        };
        static constexpr Known known[] = {
            {"en", "eng", "English", "English"},   {"es", "spa", "Spanish", "Español"},
            {"fr", "fra", "French", "Français"},   {"de", "deu", "German", "Deutsch"},
            {"pt", "por", "Portuguese", "Português"}, {"it", "ita", "Italian", "Italiano"},
            {"ru", "rus", "Russian", "Русский"},   {"nl", "nld", "Dutch", "Nederlands"},
            {"el", "ell", "Greek", "Ελληνικά"},    {"la", "lat", "Latin", "Latina"},
            {"ar", "ara", "Arabic", "العربية"},    {"zh", "zho", "Chinese", "中文"},
            {"he", "heb", "Hebrew", "עברית"},      {"uk", "ukr", "Ukrainian", "Українська"},
            {"pl", "pol", "Polish", "Polski"},     {"cs", "ces", "Czech", "Čeština"},
            {"sk", "slk", "Slovak", "Slovenčina"}, {"hu", "hun", "Hungarian", "Magyar"},
            {"ro", "ron", "Romanian", "Română"},   {"bg", "bul", "Bulgarian", "Български"},
            {"sr", "srp", "Serbian", "Српски"},    {"hr", "hrv", "Croatian", "Hrvatski"},
            {"sv", "swe", "Swedish", "Svenska"},   {"no", "nor", "Norwegian", "Norsk"},
            {"da", "dan", "Danish", "Dansk"},      {"fi", "fin", "Finnish", "Suomi"},
            {"et", "est", "Estonian", "Eesti"},    {"lv", "lav", "Latvian", "Latviešu"},
            {"lt", "lit", "Lithuanian", "Lietuvių"}, {"tr", "tur", "Turkish", "Türkçe"},
            {"fa", "fas", "Persian", "فارسی"},     {"hi", "hin", "Hindi", "हिन्दी"},
            {"ko", "kor", "Korean", "한국어"},     {"ja", "jpn", "Japanese", "日本語"},
            {"vi", "vie", "Vietnamese", "Tiếng Việt"}, {"th", "tha", "Thai", "ไทย"},
            {"id", "ind", "Indonesian", "Bahasa Indonesia"}, {"sw", "swa", "Swahili", "Kiswahili"},
            {"af", "afr", "Afrikaans", "Afrikaans"}, {"eo", "epo", "Esperanto", "Esperanto"},
            {"ht", "hat", "Haitian", "Kreyòl ayisyen"}, {"gn", "grn", "Guarani", "Avañe'ẽ"},
            {"syr", "syr", "Syriac", ""},          {"syc", "syc", "Classical Syriac", ""},
            {"cop", "cop", "Coptic", ""},          {"got", "got", "Gothic", ""},
            {"arc", "arc", "Aramaic", ""},         {"chu", "chu", "Church Slavic", ""},
            {"enm", "enm", "English, Middle", ""}, {"ang", "ang", "English, Old", ""},
            {"gun", "gun", "Mbyá Guaraní", ""},    {"gui", "gui", "Eastern Bolivian Guaraní", ""}};
        for (const Known& entry : known) {
            names.english.emplace(entry.code, entry.name);
            if (*entry.own) names.own.emplace(entry.code, entry.own);
            if (std::string_view(entry.code) != entry.code3) {
                names.shortCodes.emplace(entry.code3, entry.code);
            }
        }
        return names;
    }();
    return built;
}

} // namespace

std::string baseLanguageCode(const std::string& code) {
    std::string base = lowered(trimmed(code));
    base = base.substr(0, base.find_first_of("-_"));
    const auto& shortCodes = catalog().shortCodes;
    const auto found = shortCodes.find(base);
    return found == shortCodes.end() ? base : found->second;
}

std::string languageName(const std::string& code) {
    std::string base = baseLanguageCode(code);
    const auto& names = catalog().english;
    const auto found = names.find(base);
    if (found != names.end()) return found->second;
    for (char& c : base) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return base;
}

std::string languageNameWithOwn(const std::string& code) {
    const std::string name = languageName(code);
    const auto& names = catalog().own;
    const auto found = names.find(baseLanguageCode(code));
    if (found == names.end() || found->second.empty() || found->second == name) return name;
    return name + " (" + found->second + ")";
}

} // namespace verdad
