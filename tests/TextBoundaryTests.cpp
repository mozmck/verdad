#include "ui/BidiLayout.h"
#include "ui/TextBoundary.h"

#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace {
int failures = 0;

void expect(int actual, int expected, const std::string& description) {
    if (actual != expected) {
        std::cerr << description << ": got " << actual
                  << ", expected " << expected << "\n";
        ++failures;
    }
}

/// `starts` lists where each visible character begins, plus the text's end.
void expectCharacters(const std::string& text, const std::vector<int>& starts,
                      const std::string& name) {
    for (size_t i = 0; i + 1 < starts.size(); ++i) {
        expect(verdad::nextCharacterBoundary(text, starts[i]), starts[i + 1],
               name + ": next from " + std::to_string(starts[i]));
        expect(verdad::prevCharacterBoundary(text, starts[i + 1]), starts[i],
               name + ": previous from " + std::to_string(starts[i + 1]));
        for (int pos = starts[i]; pos < starts[i + 1]; ++pos) {
            expect(verdad::characterStart(text, pos), starts[i],
                   name + ": start of byte " + std::to_string(pos));
        }
    }
}

/// `expected` is the text as it appears on screen, read from left to right.
void expectDisplay(const std::string& text, const std::string& expected, bool rtl,
                   const std::string& description) {
    const verdad::BidiParagraph bidi = verdad::resolveBidiParagraph(text);
    std::vector<std::string> characters;
    std::vector<unsigned char> levels;
    for (int pos = 0; pos < static_cast<int>(text.size());) {
        const int next = verdad::nextCharacterBoundary(text, pos);
        characters.push_back(text.substr(pos, next - pos));
        levels.push_back(bidi.levels.empty() ? 0 : bidi.levels[pos]);
        pos = next;
    }
    std::string display;
    for (int index : verdad::bidiVisualOrder(levels)) {
        const std::string& character = characters[index];
        if (character.size() == 1 && levels[index] % 2 != 0) {
            display += static_cast<char>(verdad::bidiMirrored(character[0]));
        } else {
            display += character;
        }
    }
    if (display != expected || bidi.isRtl() != rtl) {
        std::cerr << description << ": got [" << display << "] rtl=" << bidi.isRtl()
                  << ", expected [" << expected << "] rtl=" << rtl << "\n";
        ++failures;
    }
}
}

int main() {
    using namespace verdad;
    const std::string tilde = "\xCC\x83";      // U+0303
    const std::string acute = "\xCC\x81";      // U+0301

    expectCharacters("abc", {0, 1, 2, 3}, "ASCII");
    expectCharacters("\xC3\xB1" "a", {0, 2, 3}, "precomposed n-tilde");
    expectCharacters("og" + tilde + "ua", {0, 1, 4, 5, 6}, "g with tilde");
    expectCharacters("y" + tilde + acute + "x", {0, 5, 6}, "stacked marks");
    // U+0358 is missing from FLTK's own table.
    expectCharacters("o\xCD\x98x", {0, 3, 4}, "newer diacritic");
    // Bet with dagesh and sheva, then resh with qamats qatan (U+05C7).
    const std::string hebrew = "\xD7\x91\xD6\xBC\xD6\xB0\xD7\xA8\xD7\x87";
    expectCharacters(hebrew, {0, 6, 10}, "pointed Hebrew");

    // Marks with no letter to attach to stand alone.
    expectCharacters(tilde + "a", {0, 2, 3}, "leading mark");
    expectCharacters("a\n" + tilde, {0, 1, 2, 4}, "mark after newline");
    expectCharacters("a " + tilde, {0, 1, 2, 4}, "mark after space");

    expect(backspaceStart("og" + tilde, 4), 1, "backspace over g-tilde");
    expect(backspaceStart("ab", 2), 1, "backspace over ASCII");
    expect(backspaceStart("\xE1\xBC\x80\xCD\x85", 5), 0, "backspace over Greek");
    expect(backspaceStart(hebrew, 6), 4, "backspace over one Hebrew point");
    expect(backspaceStart(hebrew, 2), 0, "backspace over a bare Hebrew letter");

    expect(nextCharacterBoundary("", 0), 0, "next in empty text");
    expect(prevCharacterBoundary("", 0), 0, "previous in empty text");
    expect(backspaceStart("", 0), 0, "backspace in empty text");

    // Hebrew letters alef, bet and gimel, and a bet carrying a dagesh.
    const std::string a = "\xD7\x90", b = "\xD7\x91", g = "\xD7\x92";
    const std::string pointed = b + "\xD6\xBC";
    expectDisplay("plain (text) 1:1", "plain (text) 1:1", false, "Latin only");
    expectDisplay(a + b + g, g + b + a, true, "Hebrew word");
    expectDisplay(a + pointed + g, g + pointed + a, true, "points stay on their letter");
    expectDisplay(a + b + " " + g + a, a + g + " " + b + a, true, "Hebrew words");
    expectDisplay("say " + a + b + " " + g + " now", "say " + g + " " + b + a + " now",
                  false, "Hebrew phrase in English");
    expectDisplay(a + b + " means father", b + a + " means father", false,
                  "English note opening with Hebrew");
    expectDisplay(a + b + g + a + " 12:34", "12:34 " + a + g + b + a, true,
                  "verse number in Hebrew");
    expectDisplay("(" + a + b + ") " + g, g + " (" + b + a + ")", true,
                  "brackets are mirrored");
    expectDisplay("", "", false, "empty paragraph");

    // Punctuation that is drawn apart from the Hebrew word beside it.
    const auto expectDrawn = [](const std::string& text, const std::string& expected,
                                const std::string& description) {
        const std::string drawn = verdad::rtlTextForDrawing(text);
        if (drawn == expected) return;
        std::cerr << description << ": got [" << drawn << "], expected [" << expected << "]\n";
        ++failures;
    };
    expectDrawn("(", ")", "lone bracket");
    expectDrawn("),", ",(", "bracket and comma");
    expectDrawn("\xC2\xAB[", "]\xC2\xBB", "angle quote and square bracket");
    expectDrawn("(" + a + b + ")", "(" + a + b + ")", "word that fl_draw() mirrors itself");
    expectDrawn("(12)", "(12)", "number");
    expectDrawn("(see)", "(see)", "English word");
    expectDrawn("", "", "nothing");
    if (verdad::resolveBidiParagraph("),").isRtl() ||
        !verdad::resolveBidiParagraph("),", true).isRtl() ||
        verdad::resolveBidiParagraph("(12)", true).isRtl()) {
        std::cerr << "Punctuation doesn't follow the direction of the text around it\n";
        ++failures;
    }

    if (failures == 0) std::cout << "All text boundary tests passed\n";
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
