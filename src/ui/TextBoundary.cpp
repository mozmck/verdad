#include "ui/TextBoundary.h"

#include <FL/fl_utf8.h>

#include <algorithm>

namespace verdad {
namespace {

bool isContinuationByte(char c) {
    return (static_cast<unsigned char>(c) & 0xC0U) == 0x80U;
}

unsigned codePointAt(std::string_view text, int pos) {
    int length = 0;
    return fl_utf8decode(text.data() + pos, text.data() + text.size(), &length);
}

bool isCombiningMark(unsigned ucs) {
    if (ucs < 0x0300U) return false;

    // FLTK's table predates many marks, so list the blocks it misses.
    struct Range { unsigned first; unsigned last; };
    static constexpr Range kRanges[] = {
        {0x0300, 0x036F}, // combining diacritical marks
        {0x0483, 0x0489}, // Cyrillic
        {0x0591, 0x05BD}, {0x05BF, 0x05BF}, {0x05C1, 0x05C2}, // Hebrew
        {0x05C4, 0x05C5}, {0x05C7, 0x05C7},
        {0x0711, 0x0711}, {0x0730, 0x074A}, // Syriac
        {0x1AB0, 0x1AFF}, {0x1DC0, 0x1DFF}, // diacritics extended/supplement
        {0x200C, 0x200D}, // zero-width (non-)joiner
        {0x20D0, 0x20F0}, // marks for symbols
        {0xFE00, 0xFE0F}, // variation selectors
        {0xFE20, 0xFE2F}, // combining half marks
    };
    for (const Range& range : kRanges) {
        if (ucs >= range.first && ucs <= range.last) return true;
    }
    return fl_nonspacing(ucs) != 0;
}

/// True when the code point at `pos` is a mark attached to the one before it.
/// Marks after whitespace stay separate so stray ones remain visible.
bool joinsPrevious(std::string_view text, int pos) {
    if (pos <= 0 || pos >= static_cast<int>(text.size())) return false;
    if (static_cast<unsigned char>(text[static_cast<size_t>(pos - 1)]) <= 0x20U) return false;
    return isCombiningMark(codePointAt(text, pos));
}

} // namespace

int nextUtf8Boundary(std::string_view text, int pos) {
    const int size = static_cast<int>(text.size());
    pos = std::clamp(pos, 0, size);
    if (pos >= size) return size;
    ++pos;
    while (pos < size && isContinuationByte(text[static_cast<size_t>(pos)])) ++pos;
    return pos;
}

int prevUtf8Boundary(std::string_view text, int pos) {
    pos = std::clamp(pos, 0, static_cast<int>(text.size()));
    if (pos <= 0) return 0;
    --pos;
    while (pos > 0 && isContinuationByte(text[static_cast<size_t>(pos)])) --pos;
    return pos;
}

int characterStart(std::string_view text, int pos) {
    const int size = static_cast<int>(text.size());
    pos = std::clamp(pos, 0, size);
    if (pos == size) return pos;
    while (pos > 0 && isContinuationByte(text[static_cast<size_t>(pos)])) --pos;
    while (joinsPrevious(text, pos)) pos = prevUtf8Boundary(text, pos);
    return pos;
}

int nextCharacterBoundary(std::string_view text, int pos) {
    pos = nextUtf8Boundary(text, pos);
    while (joinsPrevious(text, pos)) pos = nextUtf8Boundary(text, pos);
    return pos;
}

int prevCharacterBoundary(std::string_view text, int pos) {
    return characterStart(text, prevUtf8Boundary(text, pos));
}

int backspaceStart(std::string_view text, int pos) {
    const int start = prevCharacterBoundary(text, pos);
    if (start >= static_cast<int>(text.size())) return start;
    const unsigned base = codePointAt(text, start);
    const bool removeMarksSingly = base >= 0x0590U && base < 0x1E00U;
    return removeMarksSingly ? prevUtf8Boundary(text, pos) : start;
}

} // namespace verdad
