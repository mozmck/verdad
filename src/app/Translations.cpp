#include "app/Translations.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <string_view>

#if defined(_WIN32)
#include <windows.h>
#elif defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#endif

namespace verdad {
namespace {

namespace fs = std::filesystem;

/// One form, or two for texts with a number. The key of a text with a context is
/// "context\4text", as in the files of gettext.
using Texts = std::map<std::string, std::vector<std::string>, std::less<>>;

struct Language {
    std::string code = "en";
    Texts texts;
};

Language& current() {
    static Language language;
    return language;
}

const char* find(std::string_view key, std::size_t form, const char* otherwise) {
    const Texts& texts = current().texts;
    const auto found = texts.find(key);
    if (found == texts.end() || form >= found->second.size()) return otherwise;
    return found->second[form].c_str();
}

std::string withValues(const char* text, const TextValues& values) {
    std::string out;
    for (const char* at = text; *at;) {
        const auto value = std::find_if(values.begin(), values.end(), [at](const auto& item) {
            const std::string name = std::string("{") + item.first + "}";
            return std::string_view(at).substr(0, name.size()) == name;
        });
        if (value == values.end()) {
            out += *at++;
        } else {
            out += value->second;
            at += std::string_view(value->first).size() + 2;
        }
    }
    return out;
}

/// The text between the quotation marks of a line. False if it isn't as it should be.
bool readQuoted(std::string_view line, std::string& out) {
    const std::size_t first = line.find('"');
    const std::size_t last = line.rfind('"');
    if (first == last || line.find_first_not_of(" \t\r", last + 1) != std::string_view::npos) {
        return false;
    }
    for (std::size_t i = first + 1; i < last; ++i) {
        if (line[i] != '\\') {
            out += line[i];
        } else if (++i == last) {
            return false;
        } else {
            out += line[i] == 'n' ? '\n' : line[i] == 't' ? '\t' : line[i];
        }
    }
    return true;
}

struct Entry {
    std::string context, text, several;
    std::vector<std::string> forms;
    bool unsure = false;  // "fuzzy": the English text has changed since
};

void add(Entry& entry, Texts& texts) {
    const bool done = std::none_of(entry.forms.begin(), entry.forms.end(),
                                   [](const std::string& form) { return form.empty(); });
    // The entry without a text has information about the file.
    if (!entry.text.empty() && !entry.unsure && done && !entry.forms.empty()) {
        texts[entry.context.empty() ? entry.text : entry.context + '\4' + entry.text] =
            std::move(entry.forms);
    }
    entry = {};
}

bool readPo(const std::string& po, Texts& texts) {
    std::istringstream lines(po);
    std::string line;
    Entry entry;
    std::string* part = nullptr;
    while (std::getline(lines, line)) {
        const auto startsWith = [&line](const char* word) { return line.rfind(word, 0) == 0; };
        if (startsWith("#") || startsWith("msgctxt") || startsWith("msgid ")) {
            // A new entry begins after the translation of the one before.
            if (!entry.forms.empty()) add(entry, texts);
        }
        if (startsWith("#")) {
            if (startsWith("#,") && line.find("fuzzy") != std::string::npos) entry.unsure = true;
            continue;
        }
        if (startsWith("msgctxt")) {
            part = &entry.context;
        } else if (startsWith("msgid_plural")) {
            part = &entry.several;
        } else if (startsWith("msgid")) {
            part = &entry.text;
        } else if (startsWith("msgstr")) {
            part = &entry.forms.emplace_back();
        } else if (line.find_first_not_of(" \t\r") == std::string::npos) {
            continue;
        } else if (!startsWith("\"")) {
            return false;
        }
        if (!part || !readQuoted(line, *part)) return false;
    }
    if (!entry.forms.empty()) add(entry, texts);
    return !texts.empty();
}

std::string baseCode(const std::string& language) {
    return language.substr(0, language.find_first_of("-_.@"));
}

/// The languages that the user chose in the system, the best one first.
std::vector<std::string> systemLanguages() {
    std::vector<std::string> out;
#if defined(_WIN32)
    ULONG count = 0;
    ULONG size = 0;
    if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, nullptr, &size)) {
        std::wstring names(size, L'\0');
        if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, names.data(), &size)) {
            // Names such as es-MX, each with a zero after it.
            std::string name;
            for (const wchar_t c : names) {
                if (c) {
                    name += static_cast<char>(c);
                } else if (!name.empty()) {
                    out.push_back(std::move(name));
                    name.clear();
                }
            }
        }
    }
#elif defined(__APPLE__)
    if (CFArrayRef names = CFLocaleCopyPreferredLanguages()) {
        for (CFIndex i = 0; i < CFArrayGetCount(names); ++i) {
            char name[64];
            if (CFStringGetCString(static_cast<CFStringRef>(CFArrayGetValueAtIndex(names, i)),
                                   name, sizeof(name), kCFStringEncodingUTF8)) {
                out.emplace_back(name);
            }
        }
        CFRelease(names);
    }
#else
    // Only the first one that is set counts, as in other programs.
    for (const char* name : {"LC_ALL", "LC_MESSAGES", "LANG"}) {
        const char* value = std::getenv(name);
        if (!value || !*value) continue;
        out.emplace_back(value);
        break;
    }
#endif
    return out;
}

} // namespace

const char* tr(const char* text) {
    return find(text, 0, text);
}

std::string tr(const char* text, const TextValues& values) {
    return withValues(tr(text), values);
}

const char* trc(const char* context, const char* text) {
    return find(std::string(context) + '\4' + text, 0, text);
}

std::string trn(const char* one, const char* several, long long count,
                const TextValues& values) {
    TextValues all = values;
    all.emplace_back("n", std::to_string(count));
    // This is right for English, Spanish and most languages with two forms.
    return withValues(find(one, count == 1 ? 0 : 1, count == 1 ? one : several), all);
}

const std::string& uiLanguage() {
    return current().code;
}

std::vector<std::string> availableLanguages(const std::string& folder) {
    std::vector<std::string> out = {"en"};
    std::error_code problem;
    for (const auto& file : fs::directory_iterator(fs::u8path(folder), problem)) {
        if (file.path().extension() == ".po") out.push_back(file.path().stem().u8string());
    }
    std::sort(out.begin(), out.end());
    return out;
}

void loadLanguage(const std::string& folder, const std::string& wanted) {
    std::vector<std::string> choices = {wanted};
    if (wanted.empty()) choices = systemLanguages();
    for (const std::string& choice : choices) {
        const std::string code = baseCode(choice);
        if (code == "en") break;
        std::ifstream file(fs::u8path(folder) / fs::u8path(code + ".po"), std::ios::binary);
        if (code.empty() || !file) continue;
        const std::string po((std::istreambuf_iterator<char>(file)),
                             std::istreambuf_iterator<char>());
        if (useTranslations(code, po)) return;
    }
    current() = {};
}

bool useTranslations(const std::string& language, const std::string& po) {
    Language next;
    next.code = language;
    if (!readPo(po, next.texts)) return false;
    current() = std::move(next);
    return true;
}

} // namespace verdad
