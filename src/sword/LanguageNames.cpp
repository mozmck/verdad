#include "sword/LanguageNames.h"

#include "app/Translations.h"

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
        names.english = {{"el", "Greek"}, {"grc", trLater("Greek, Ancient")}, {"he", "Hebrew"}};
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
            {"en", "eng", trLater("English"), "English"},
            {"es", "spa", trLater("Spanish"), "Español"},
            {"fr", "fra", trLater("French"), "Français"},
            {"de", "deu", trLater("German"), "Deutsch"},
            {"pt", "por", trLater("Portuguese"), "Português"},
            {"it", "ita", trLater("Italian"), "Italiano"},
            {"ru", "rus", trLater("Russian"), "Русский"},
            {"nl", "nld", trLater("Dutch"), "Nederlands"},
            {"el", "ell", trLater("Greek"), "Ελληνικά"},
            {"la", "lat", trLater("Latin"), "Latina"},
            {"ar", "ara", trLater("Arabic"), "العربية"},
            {"zh", "zho", trLater("Chinese"), "中文"},
            {"he", "heb", trLater("Hebrew"), "עברית"},
            {"uk", "ukr", trLater("Ukrainian"), "Українська"},
            {"pl", "pol", trLater("Polish"), "Polski"},
            {"cs", "ces", trLater("Czech"), "Čeština"},
            {"sk", "slk", trLater("Slovak"), "Slovenčina"},
            {"hu", "hun", trLater("Hungarian"), "Magyar"},
            {"ro", "ron", trLater("Romanian"), "Română"},
            {"bg", "bul", trLater("Bulgarian"), "Български"},
            {"sr", "srp", trLater("Serbian"), "Српски"},
            {"hr", "hrv", trLater("Croatian"), "Hrvatski"},
            {"sv", "swe", trLater("Swedish"), "Svenska"},
            {"no", "nor", trLater("Norwegian"), "Norsk"},
            {"da", "dan", trLater("Danish"), "Dansk"},
            {"fi", "fin", trLater("Finnish"), "Suomi"},
            {"et", "est", trLater("Estonian"), "Eesti"},
            {"lv", "lav", trLater("Latvian"), "Latviešu"},
            {"lt", "lit", trLater("Lithuanian"), "Lietuvių"},
            {"tr", "tur", trLater("Turkish"), "Türkçe"},
            {"fa", "fas", trLater("Persian"), "فارسی"},
            {"hi", "hin", trLater("Hindi"), "हिन्दी"},
            {"ko", "kor", trLater("Korean"), "한국어"},
            {"ja", "jpn", trLater("Japanese"), "日本語"},
            {"vi", "vie", trLater("Vietnamese"), "Tiếng Việt"},
            {"th", "tha", trLater("Thai"), "ไทย"},
            {"id", "ind", trLater("Indonesian"), "Bahasa Indonesia"},
            {"sw", "swa", trLater("Swahili"), "Kiswahili"},
            {"af", "afr", trLater("Afrikaans"), "Afrikaans"},
            {"eo", "epo", trLater("Esperanto"), "Esperanto"},
            {"ht", "hat", trLater("Haitian"), "Kreyòl ayisyen"},
            {"gn", "grn", trLater("Guarani"), "Avañe'ẽ"},
            {"syr", "syr", trLater("Syriac"), ""},
            {"syc", "syc", trLater("Classical Syriac"), ""},
            {"cop", "cop", trLater("Coptic"), ""},
            {"got", "got", trLater("Gothic"), ""},
            {"arc", "arc", trLater("Aramaic"), ""},
            {"chu", "chu", trLater("Church Slavic"), ""},
            {"enm", "enm", trLater("English, Middle"), ""},
            {"ang", "ang", trLater("English, Old"), ""},
            {"gun", "gun", trLater("Mbyá Guaraní"), ""},
            {"gui", "gui", trLater("Eastern Bolivian Guaraní"), ""},
        };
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
    if (found != names.end()) return tr(found->second.c_str());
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

std::string languageOwnName(const std::string& code) {
    const auto& names = catalog().own;
    const auto found = names.find(baseLanguageCode(code));
    return found == names.end() || found->second.empty() ? languageName(code) : found->second;
}

} // namespace verdad
