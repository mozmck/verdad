#include "ui/BidiLayout.h"

#include "ui/TextBoundary.h"

#include <FL/fl_utf8.h>

#include <algorithm>
#include <cstddef>

namespace verdad {
namespace {

// Bidirectional character types, named as in UAX #9.
enum class Type {
    L,  // left-to-right letter
    R,  // right-to-left letter
    AL, // Arabic letter
    EN, // European digit
    AN, // Arabic digit
    ES, // plus or minus
    CS, // separator within numbers
    ET, // currency, percent and similar
    ON, // spaces, punctuation and symbols
};

bool inRange(unsigned ucs, unsigned first, unsigned last) {
    return ucs >= first && ucs <= last;
}

Type typeOf(unsigned ucs) {
    if (ucs < 0x80U) {
        if (inRange(ucs, '0', '9')) return Type::EN;
        if (inRange(ucs, 'A', 'Z') || inRange(ucs, 'a', 'z')) return Type::L;
        switch (ucs) {
        case '+': case '-': return Type::ES;
        case ',': case '.': case '/': case ':': return Type::CS;
        case '#': case '$': case '%': return Type::ET;
        default: return Type::ON;
        }
    }
    if (ucs < 0xC0U) {
        if (ucs == 0xA0U) return Type::CS;
        if (inRange(ucs, 0xA2, 0xA5) || ucs == 0xB0U || ucs == 0xB1U) return Type::ET;
        if (ucs == 0xB2U || ucs == 0xB3U || ucs == 0xB9U) return Type::EN;
        return (ucs == 0xAAU || ucs == 0xB5U || ucs == 0xBAU) ? Type::L : Type::ON;
    }
    if (ucs == 0xD7U || ucs == 0xF7U) return Type::ON;
    if (ucs < 0x0590U) return Type::L;

    if (inRange(ucs, 0x0600, 0x0605) || inRange(ucs, 0x0660, 0x0669) ||
        inRange(ucs, 0x066B, 0x066C) || ucs == 0x06DDU) return Type::AN;
    if (inRange(ucs, 0x06F0, 0x06F9)) return Type::EN;
    if (ucs == 0x060CU) return Type::CS;
    if (ucs == 0x066AU) return Type::ET;
    if (inRange(ucs, 0x0600, 0x07BF) || inRange(ucs, 0x0860, 0x08FF) ||
        inRange(ucs, 0xFB50, 0xFDFF) || inRange(ucs, 0xFE70, 0xFEFE)) return Type::AL;
    if (inRange(ucs, 0x0590, 0x05FF) || inRange(ucs, 0x07C0, 0x085F) ||
        inRange(ucs, 0xFB1D, 0xFB4F) || ucs == 0x200FU) return Type::R;

    if (ucs == 0x200EU) return Type::L;
    if (inRange(ucs, 0x2030, 0x2034) || inRange(ucs, 0x20A0, 0x20CF)) return Type::ET;
    if (inRange(ucs, 0x2000, 0x206F) || inRange(ucs, 0x2190, 0x2BFF) ||
        inRange(ucs, 0x3000, 0x3004) || inRange(ucs, 0x3008, 0x3020) ||
        inRange(ucs, 0x1F000, 0x1FAFF) || ucs == 0xFEFFU) return Type::ON;
    return Type::L;
}

bool isRtlLetter(Type type) { return type == Type::R || type == Type::AL; }

void resolveWeakTypes(std::vector<Type>& types, Type base) {
    const size_t count = types.size();

    // W2 and W3: digits after Arabic letters are Arabic digits.
    Type strong = base;
    for (Type& type : types) {
        if (type == Type::L || isRtlLetter(type)) strong = type;
        else if (type == Type::EN && strong == Type::AL) type = Type::AN;
        if (type == Type::AL) type = Type::R;
    }
    // W4: a single separator between digits belongs to the number.
    for (size_t i = 1; i + 1 < count; ++i) {
        const Type before = types[i - 1];
        if (before != types[i + 1]) continue;
        if (types[i] == Type::CS && (before == Type::EN || before == Type::AN)) types[i] = before;
        else if (types[i] == Type::ES && before == Type::EN) types[i] = before;
    }
    // W5 and W6: signs such as "%" join a neighbouring number.
    for (size_t i = 0; i < count;) {
        if (types[i] != Type::ET) {
            if (types[i] == Type::ES || types[i] == Type::CS) types[i] = Type::ON;
            ++i;
            continue;
        }
        size_t end = i;
        while (end < count && types[end] == Type::ET) ++end;
        const bool besideNumber = (i > 0 && types[i - 1] == Type::EN) ||
                                  (end < count && types[end] == Type::EN);
        std::fill(types.begin() + static_cast<std::ptrdiff_t>(i),
                  types.begin() + static_cast<std::ptrdiff_t>(end),
                  besideNumber ? Type::EN : Type::ON);
        i = end;
    }
    // W7: digits in left-to-right text behave like its letters.
    strong = base;
    for (Type& type : types) {
        if (type == Type::L || type == Type::R) strong = type;
        else if (type == Type::EN && strong == Type::L) type = Type::L;
    }
}

/// N1 and N2: neutrals follow their neighbours when those agree, and the
/// paragraph otherwise.
void resolveNeutrals(std::vector<Type>& types, Type base) {
    const size_t count = types.size();
    auto direction = [](Type type) { return type == Type::L ? Type::L : Type::R; };
    for (size_t i = 0; i < count;) {
        if (types[i] != Type::ON) {
            ++i;
            continue;
        }
        size_t end = i;
        while (end < count && types[end] == Type::ON) ++end;
        const Type before = i > 0 ? direction(types[i - 1]) : base;
        const Type after = end < count ? direction(types[end]) : base;
        std::fill(types.begin() + static_cast<std::ptrdiff_t>(i),
                  types.begin() + static_cast<std::ptrdiff_t>(end),
                  before == after ? before : base);
        i = end;
    }
}

} // namespace

BidiParagraph resolveBidiParagraph(std::string_view paragraph, bool insideRtl) {
    BidiParagraph result;
    const int size = static_cast<int>(paragraph.size());

    std::vector<int> starts;
    std::vector<Type> types;
    int ltrLetters = 0;
    int rtlLetters = 0;
    bool hasDigits = false;
    bool startsRtl = false;
    for (int pos = 0; pos < size; pos = nextCharacterBoundary(paragraph, pos)) {
        int length = 0;
        const Type type = typeOf(fl_utf8decode(paragraph.data() + pos,
                                               paragraph.data() + size, &length));
        if (isRtlLetter(type)) {
            if (ltrLetters == 0 && rtlLetters == 0) startsRtl = true;
            ++rtlLetters;
        } else if (type == Type::L) {
            ++ltrLetters;
        } else if (type == Type::EN || type == Type::AN) {
            hasDigits = true;
        }
        starts.push_back(pos);
        types.push_back(type);
    }
    if (rtlLetters == 0) {
        if (insideRtl && ltrLetters == 0 && !hasDigits) {
            result.baseLevel = 1;
            result.levels.assign(paragraph.size(), 1);
        }
        return result;
    }

    result.baseLevel = (startsRtl && rtlLetters > ltrLetters) ? 1 : 0;
    const Type base = result.isRtl() ? Type::R : Type::L;
    resolveWeakTypes(types, base);
    resolveNeutrals(types, base);

    // I1 and I2: turn the resolved types into levels.
    result.levels.resize(paragraph.size());
    for (size_t i = 0; i < types.size(); ++i) {
        int level = result.baseLevel;
        if (result.isRtl()) level += types[i] == Type::R ? 0 : 1;
        else if (types[i] == Type::R) level += 1;
        else if (types[i] != Type::L) level += 2;
        const int end = i + 1 < starts.size() ? starts[i + 1] : size;
        std::fill(result.levels.begin() + starts[i], result.levels.begin() + end,
                  static_cast<unsigned char>(level));
    }
    return result;
}

std::vector<int> bidiVisualOrder(const std::vector<unsigned char>& levels) {
    std::vector<int> order(levels.size());
    int highest = 0;
    for (size_t i = 0; i < levels.size(); ++i) {
        order[i] = static_cast<int>(i);
        highest = std::max(highest, static_cast<int>(levels[i]));
    }
    // L2: from the highest level down, reverse each run at that level or above.
    for (int level = highest; level > 0; --level) {
        for (size_t i = 0; i < levels.size();) {
            if (levels[i] < level) {
                ++i;
                continue;
            }
            size_t end = i;
            while (end < levels.size() && levels[end] >= level) ++end;
            std::reverse(order.begin() + static_cast<std::ptrdiff_t>(i),
                         order.begin() + static_cast<std::ptrdiff_t>(end));
            i = end;
        }
    }
    return order;
}

unsigned bidiMirrored(unsigned ucs) {
    switch (ucs) {
    case '(': return ')';
    case ')': return '(';
    case '[': return ']';
    case ']': return '[';
    case '{': return '}';
    case '}': return '{';
    case '<': return '>';
    case '>': return '<';
    case 0x00AB: return 0x00BB; // double angle quotes
    case 0x00BB: return 0x00AB;
    case 0x2039: return 0x203A; // single angle quotes
    case 0x203A: return 0x2039;
    default: return ucs;
    }
}

std::string rtlTextForDrawing(std::string_view text) {
    // Pieces with letters or digits don't become right to left by their surroundings.
    if (!resolveBidiParagraph(text).levels.empty() ||
        resolveBidiParagraph(text, true).levels.empty()) {
        return std::string(text);
    }

    std::string display;
    display.reserve(text.size());
    for (int end = static_cast<int>(text.size()); end > 0;) {
        const int start = prevCharacterBoundary(text, end);
        int length = 0;
        const unsigned ucs = fl_utf8decode(text.data() + start, text.data() + end, &length);
        const unsigned mirrored = bidiMirrored(ucs);
        if (mirrored != ucs) {
            char encoded[4];
            display.append(encoded, static_cast<size_t>(fl_utf8encode(mirrored, encoded)));
        } else {
            display.append(text.substr(start, end - start));
        }
        end = start;
    }
    return display;
}

} // namespace verdad
