#include "project/UnicodeText.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <utility>
#include <vector>

namespace verdad {
namespace {

struct Decomposition {
    std::uint32_t code;
    std::uint32_t first;
    std::uint32_t second;  // 0 when the character has a one-character form
    bool composes;         // first + second may be joined into code again
};

struct CombiningRange {
    std::uint32_t first;
    std::uint32_t last;
    std::uint8_t order;
};

#include "project/UnicodeTables.inc"

// Korean syllables are composed by arithmetic instead of a table.
constexpr char32_t kSyllableBase = 0xAC00;
constexpr char32_t kLeadBase = 0x1100;
constexpr char32_t kVowelBase = 0x1161;
constexpr char32_t kTailBase = 0x11A7;
constexpr char32_t kLeadCount = 19;
constexpr char32_t kVowelCount = 21;
constexpr char32_t kTailCount = 28;
constexpr char32_t kSyllableCount = kLeadCount * kVowelCount * kTailCount;

bool decodeUtf8(const std::string& text, std::vector<char32_t>& out) {
    out.clear();
    for (std::size_t i = 0; i < text.size();) {
        const unsigned char lead = static_cast<unsigned char>(text[i]);
        int extra = 0;
        char32_t code = 0;
        char32_t smallest = 0;
        if (lead < 0x80) {
            code = lead;
        } else if (lead >= 0xC2 && lead <= 0xDF) {
            extra = 1; code = lead & 0x1F; smallest = 0x80;
        } else if (lead >= 0xE0 && lead <= 0xEF) {
            extra = 2; code = lead & 0x0F; smallest = 0x800;
        } else if (lead >= 0xF0 && lead <= 0xF4) {
            extra = 3; code = lead & 0x07; smallest = 0x10000;
        } else {
            return false;
        }
        if (text.size() - i <= static_cast<std::size_t>(extra)) return false;
        for (int j = 1; j <= extra; ++j) {
            const unsigned char next = static_cast<unsigned char>(text[i + j]);
            if ((next & 0xC0) != 0x80) return false;
            code = (code << 6) | (next & 0x3F);
        }
        if (code < smallest || code > 0x10FFFF ||
            (code >= 0xD800 && code <= 0xDFFF)) {
            return false;
        }
        out.push_back(code);
        i += static_cast<std::size_t>(extra) + 1;
    }
    return true;
}

int combiningOrder(char32_t code) {
    const auto* range = std::lower_bound(
        std::begin(kCombiningRanges), std::end(kCombiningRanges), code,
        [](const CombiningRange& item, char32_t value) { return item.last < value; });
    if (range == std::end(kCombiningRanges) || code < range->first) return 0;
    return range->order;
}

void decompose(char32_t code, std::vector<char32_t>& out) {
    if (code >= kSyllableBase && code < kSyllableBase + kSyllableCount) {
        const char32_t index = code - kSyllableBase;
        out.push_back(kLeadBase + index / (kVowelCount * kTailCount));
        out.push_back(kVowelBase + index / kTailCount % kVowelCount);
        if (index % kTailCount) out.push_back(kTailBase + index % kTailCount);
        return;
    }
    const auto* item = std::lower_bound(
        std::begin(kDecompositions), std::end(kDecompositions), code,
        [](const Decomposition& entry, char32_t value) { return entry.code < value; });
    if (item == std::end(kDecompositions) || item->code != code) {
        out.push_back(code);
        return;
    }
    decompose(item->first, out);
    if (item->second) decompose(item->second, out);
}

/// The single character for first + second, or 0.
char32_t compose(char32_t first, char32_t second) {
    if (first >= kLeadBase && first < kLeadBase + kLeadCount &&
        second >= kVowelBase && second < kVowelBase + kVowelCount) {
        return kSyllableBase + ((first - kLeadBase) * kVowelCount +
                                (second - kVowelBase)) * kTailCount;
    }
    if (first >= kSyllableBase && first < kSyllableBase + kSyllableCount &&
        (first - kSyllableBase) % kTailCount == 0 &&
        second > kTailBase && second < kTailBase + kTailCount) {
        return first + (second - kTailBase);
    }

    using Entry = std::pair<std::pair<char32_t, char32_t>, char32_t>;
    static const std::vector<Entry> entries = [] {
        std::vector<Entry> out;
        for (const auto& item : kDecompositions) {
            if (item.composes) out.push_back({{item.first, item.second}, item.code});
        }
        std::sort(out.begin(), out.end());
        return out;
    }();
    const std::pair<char32_t, char32_t> pair{first, second};
    const auto found = std::lower_bound(
        entries.begin(), entries.end(), pair,
        [](const Entry& entry, const std::pair<char32_t, char32_t>& value) {
            return entry.first < value;
        });
    return found != entries.end() && found->first == pair ? found->second : 0;
}

} // namespace

bool isValidUtf8(const std::string& text) {
    std::vector<char32_t> codes;
    return decodeUtf8(text, codes);
}

void appendUtf8(char32_t code, std::string& out) {
    if (code < 0x80) {
        out.push_back(static_cast<char>(code));
    } else if (code < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (code >> 6)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else if (code < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (code >> 12)));
        out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (code >> 18)));
        out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    }
}

std::string normalizeNfc(const std::string& text) {
    std::vector<char32_t> input;
    if (!decodeUtf8(text, input)) return text;
    // Nothing below U+0300 can change.
    if (std::all_of(input.begin(), input.end(),
                    [](char32_t code) { return code < 0x300; })) {
        return text;
    }

    std::vector<char32_t> codes;
    codes.reserve(input.size() * 2);
    for (char32_t code : input) decompose(code, codes);

    // Put runs of accents into their standard order.
    std::vector<int> orders(codes.size());
    std::transform(codes.begin(), codes.end(), orders.begin(), combiningOrder);
    for (std::size_t i = 1; i < codes.size(); ++i) {
        for (std::size_t j = i;
             j > 0 && orders[j] != 0 && orders[j - 1] > orders[j]; --j) {
            std::swap(codes[j], codes[j - 1]);
            std::swap(orders[j], orders[j - 1]);
        }
    }

    // Join each accent to the letter before it where one character exists.
    std::vector<char32_t> joined;
    joined.reserve(codes.size());
    std::size_t letter = codes.size();  // index in joined; codes.size() = none
    int previousOrder = 0;              // of the last character kept after it
    for (std::size_t i = 0; i < codes.size(); ++i) {
        const bool adjacent = letter + 1 == joined.size();
        if (letter != codes.size() && (adjacent || previousOrder < orders[i])) {
            if (const char32_t single = compose(joined[letter], codes[i])) {
                joined[letter] = single;
                continue;
            }
        }
        if (orders[i] == 0) letter = joined.size();
        previousOrder = orders[i];
        joined.push_back(codes[i]);
    }

    std::string out;
    out.reserve(text.size());
    for (char32_t code : joined) appendUtf8(code, out);
    return out;
}

std::string foldLetters(const std::string& text) {
    std::vector<char32_t> input;
    if (!decodeUtf8(text, input)) return text;
    std::vector<char32_t> codes;
    for (char32_t code : input) decompose(code, codes);
    std::string out;
    out.reserve(text.size());
    for (char32_t code : codes) {
        if (combiningOrder(code) != 0) continue;
        if ((code >= 'A' && code <= 'Z') || (code >= 0x391 && code <= 0x3A9)) code += 0x20;
        if (code == 0x3C2) code = 0x3C3;
        appendUtf8(code, out);
    }
    return out;
}

} // namespace verdad
