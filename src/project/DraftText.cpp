#include "project/DraftText.h"

#include "app/Translations.h"
#include "project/UnicodeText.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <set>

namespace verdad {
namespace {

struct CheckVersion {
    const char* name;
    const char* version;
};

// Raise a version when its check starts to give different results.
constexpr CheckVersion kChecks[] = {
    {"characters", "1"},
    {"english", "1"},
    {"length", "1"},
    {"unsure", "1"},
};

constexpr std::size_t kSameEnglishWords = 5;

// The messages of the checks. web/review/texts.js has them too.
constexpr const char* kUnexpected = trLater("Unexpected characters: {found}");
constexpr const char* kStillEnglish = trLater("Part of the text is still in English");
constexpr const char* kVeryShort = trLater("Very short; something may be left out");
constexpr const char* kVeryLong = trLater("Very long; something may be added");
constexpr const char* kUnsure = trLater("The model is unsure of: {found}");

/// A message in English that ends with what was found.
std::string problemMessage(const std::string& text, const std::string& found) {
    return text.substr(0, text.find('{')) + found;
}

std::vector<std::uint32_t> codePoints(const std::string& text) {
    std::vector<std::uint32_t> out;
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        const std::size_t length = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
        std::uint32_t code = length == 1 ? lead : lead & (0x7Fu >> length);
        for (std::size_t j = 1; j < length && i + j < text.size(); ++j) {
            code = code << 6 | (static_cast<unsigned char>(text[i + j]) & 0x3F);
        }
        out.push_back(code);
        i += length;
    }
    return out;
}

bool isAsciiLetter(std::uint32_t c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool isLetter(std::uint32_t c) {
    return isAsciiLetter(c) || (c >= 0xC0 && c != 0xD7 && c != 0xF7 && c < 0x2B0) ||
           (c >= 0x1E00 && c < 0x1F00) || c == 0x303;
}

bool isApostrophe(std::uint32_t c) {
    return c == '\'' || c == '`' || c == 0xB4 || c == 0x2B9 || c == 0x2BB || c == 0x2BC ||
           c == 0x2BD || c == 0x2C8 || c == 0x2018 || c == 0x2019 || c == 0x201B ||
           c == 0x2032;
}

/// Letters with accents that Guarani uses, besides g with a tilde.
bool isGuaraniLetter(std::uint32_t c) {
    static const std::set<std::uint32_t> letters = {
        0xC1, 0xC9, 0xCD, 0xD3, 0xDA, 0xDD, 0xE1, 0xE9, 0xED, 0xF3, 0xFA, 0xFD,  // acute
        0xC3, 0xD1, 0xD5, 0xE3, 0xF1, 0xF5, 0x128, 0x129, 0x168, 0x169,          // tilde
        0x1EBC, 0x1EBD, 0x1EF8, 0x1EF9,
        0xDC, 0xFC,
    };
    return letters.count(c) > 0;
}

bool isOrdinaryPunctuation(std::uint32_t c) {
    static const std::set<std::uint32_t> others = {
        0xA1, 0xAB, 0xBB, 0xBF, 0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2026,
    };
    return c < 0x80 ? std::string(" .,;:!?'\"()-").find(static_cast<char>(c)) !=
                          std::string::npos
                    : others.count(c) > 0;
}

std::string strangeCharacters(const std::string& text, const std::string& language) {
    const auto codes = codePoints(text);
    std::set<std::uint32_t> strange;
    for (std::size_t i = 0; i < codes.size(); ++i) {
        const std::uint32_t c = codes[i];
        bool good = isAsciiLetter(c) || isOrdinaryPunctuation(c);
        if (!good && language == "gn") {
            good = isGuaraniLetter(c) ||
                   (c == 0x303 && i > 0 && (codes[i - 1] == 'g' || codes[i - 1] == 'G'));
        } else if (!good) {
            // Other languages may use any letter but Greek ones.
            good = c >= 0x80 && !(c >= 0x370 && c < 0x400) && !(c >= 0x1F00 && c < 0x2000);
        }
        if (!good) strange.insert(c);
    }
    std::string out;
    for (const std::uint32_t c : strange) {
        if (!out.empty()) out += ' ';
        appendUtf8(c, out);
    }
    return out;
}

std::vector<std::string> plainWords(const std::string& text) {
    std::vector<std::string> out;
    std::string word;
    for (const char c : text + " ") {
        const auto byte = static_cast<unsigned char>(c);
        if (byte >= 0x80 || std::isalnum(byte)) {
            word += static_cast<char>(std::tolower(byte));
        } else if (!word.empty()) {
            out.push_back(std::move(word));
            word.clear();
        }
    }
    return out;
}

/// Longest run of words that both texts have.
std::size_t longestSharedRun(const std::string& first, const std::string& second) {
    const auto a = plainWords(first);
    const auto b = plainWords(second);
    std::size_t best = 0;
    std::vector<std::size_t> previous(b.size() + 1);
    for (const auto& word : a) {
        std::vector<std::size_t> current(b.size() + 1);
        for (std::size_t j = 0; j < b.size(); ++j) {
            if (word == b[j]) best = std::max(best, current[j + 1] = previous[j] + 1);
        }
        previous = std::move(current);
    }
    return best;
}

Json schemaOf(const char* type) {
    Json out = Json::object();
    out.set("type", type);
    return out;
}

Json objectSchema(Json properties) {
    Json required = Json::array();
    for (const auto& name : properties.keys()) required.push(name);
    Json out = schemaOf("object");
    out.set("properties", std::move(properties));
    out.set("required", std::move(required));
    out.set("additionalProperties", false);
    return out;
}

Json listSchema(Json items) {
    Json out = schemaOf("array");
    out.set("items", std::move(items));
    return out;
}

} // namespace

Json draftAnswerSchema() {
    Json verse = Json::object();
    verse.set("number", schemaOf("integer"));
    verse.set("text", schemaOf("string"));
    verse.set("unsure", listSchema(schemaOf("string")));
    Json answer = Json::object();
    answer.set("verses", listSchema(objectSchema(std::move(verse))));
    return objectSchema(std::move(answer));
}

std::string cleanDraftText(const std::string& text, const std::string& language) {
    const auto codes = codePoints(normalizeNfc(text));
    std::string out;
    bool space = false;
    for (std::size_t i = 0; i < codes.size(); ++i) {
        std::uint32_t c = codes[i];
        if (c == ' ' || (c >= 0x09 && c <= 0x0D) || c == 0xA0 || c == 0x2028 || c == 0x202F) {
            space = !out.empty();
            continue;
        }
        if (c == 0x200B || c == 0xFEFF || c == 0xAD) continue;  // invisible
        if (language == "gn" && isApostrophe(c) && i > 0 && i + 1 < codes.size() &&
            isLetter(codes[i - 1]) && isLetter(codes[i + 1])) {
            c = '\'';
        }
        if (space) out += ' ';
        space = false;
        appendUtf8(c, out);
    }
    return out;
}

bool readDraftAnswer(const std::string& answer,
                     const std::vector<int>& numbers,
                     const std::string& language,
                     std::vector<DraftedVerse>& out,
                     std::string& error) {
    out.clear();
    auto fail = [&](const std::string& message) {
        error = message;
        out.clear();
        return false;
    };
    // Some models put words or a code mark around the JSON.
    const auto first = answer.find('{');
    const auto last = answer.rfind('}');
    Json json;
    std::string problem;
    if (first == std::string::npos || last == std::string::npos || last < first ||
        !Json::parse(answer.substr(first, last - first + 1), json, problem)) {
        return fail(tr("the answer isn't in the form asked for"));
    }
    const Json* verses = json.find("verses");
    if (!verses || !verses->isArray()) {
        return fail(tr("the answer isn't in the form asked for"));
    }

    std::set<int> waiting(numbers.begin(), numbers.end());
    for (const Json& item : verses->items()) {
        DraftedVerse verse;
        const Json* number = item.find("number");
        if (number) verse.number = static_cast<int>(number->integer());
        const TextValues label{{"verse", std::to_string(verse.number)}};
        if (!waiting.erase(verse.number)) {
            return fail(tr("verse {verse} is repeated or wasn't asked for", label));
        }
        verse.text = cleanDraftText(item.text("text"), language);
        if (verse.text.empty()) return fail(tr("verse {verse} is empty", label));
        const auto codes = codePoints(verse.text);
        if (std::any_of(codes.begin(), codes.end(), [](std::uint32_t c) {
                return c < 0x20 || (c >= 0x7F && c < 0xA0) || c == 0xFFFD;
            })) {
            return fail(tr("verse {verse} has damaged characters", label));
        }
        if (const Json* unsure = item.find("unsure")) {
            for (const Json& word : unsure->items()) {
                const std::string text = cleanDraftText(word.string(), language);
                if (!text.empty()) verse.unsure.push_back(text);
            }
        }
        out.push_back(std::move(verse));
    }
    if (!waiting.empty()) {
        return fail(tr("verse {verse} is missing", {{"verse", std::to_string(*waiting.begin())}}));
    }
    std::sort(out.begin(), out.end(), [](const DraftedVerse& a, const DraftedVerse& b) {
        return a.number < b.number;
    });
    return true;
}

Json draftCheckVersions() {
    Json out = Json::object();
    for (const auto& check : kChecks) out.set(check.name, check.version);
    return out;
}

std::string draftCheckVersion(const std::string& check) {
    for (const auto& known : kChecks) {
        if (check == known.name) return known.version;
    }
    return "";
}

std::string draftProblemText(const std::string& message) {
    for (const char* text : {kStillEnglish, kVeryShort, kVeryLong}) {
        if (message == text) return tr(text);
    }
    // These end with the characters or words that are meant.
    for (const char* text : {kUnexpected, kUnsure}) {
        const std::string known = text;
        const std::size_t length = known.find('{');
        if (message.compare(0, length, known, 0, length) == 0) {
            return tr(text, {{"found", message.substr(length)}});
        }
    }
    return message;
}

std::vector<DraftProblem> checkDraft(const DraftedVerse& draft,
                                     const std::string& language,
                                     const std::string& greek,
                                     const std::string& english) {
    std::vector<DraftProblem> out;
    const std::string strange = strangeCharacters(draft.text, language);
    if (!strange.empty()) {
        out.push_back({"characters", false, problemMessage(kUnexpected, strange)});
    }

    const std::size_t shared = longestSharedRun(draft.text, english);
    if (shared >= kSameEnglishWords ||
        (shared >= 2 && plainWords(draft.text) == plainWords(english))) {
        out.push_back({"english", true, kStillEnglish});
    }

    const std::size_t length = codePoints(draft.text).size();
    const std::size_t greekLength = codePoints(greek).size();
    if (length * 5 < greekLength * 2) {
        out.push_back({"length", false, kVeryShort});
    } else if (length > greekLength * 5 / 2 + 40) {
        out.push_back({"length", false, kVeryLong});
    }

    if (!draft.unsure.empty()) {
        std::string words;
        for (const auto& word : draft.unsure) words += (words.empty() ? "" : ", ") + word;
        out.push_back({"unsure", false, problemMessage(kUnsure, words)});
    }
    return out;
}

} // namespace verdad
