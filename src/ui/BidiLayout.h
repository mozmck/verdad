#ifndef VERDAD_BIDI_LAYOUT_H
#define VERDAD_BIDI_LAYOUT_H

#include <string>
#include <string_view>
#include <vector>

namespace verdad {

/// Text direction of one paragraph. Odd levels run right to left.
struct BidiParagraph {
    int baseLevel = 0;
    /// One level per byte, or empty when the paragraph is entirely left to right.
    std::vector<unsigned char> levels;

    bool isRtl() const { return (baseLevel % 2) != 0; }
};

/// Resolve directions following the Unicode bidirectional algorithm (UAX #9),
/// without explicit embedding controls or paired-bracket resolution.
///
/// A paragraph is right to left when its first letter is and most of its
/// letters are, so a note that merely opens with a Hebrew word stays left to
/// right. Text without letters or digits is right to left when it stands
/// `insideRtl` text.
BidiParagraph resolveBidiParagraph(std::string_view paragraph, bool insideRtl = false);

/// Logical indices of a line's characters in left-to-right display order.
std::vector<int> bidiVisualOrder(const std::vector<unsigned char>& levels);

/// The character to draw in right-to-left text, for example ")" for "(".
unsigned bidiMirrored(unsigned ucs);

/// How to draw a piece of right-to-left text with fl_draw(), which orders and
/// mirrors characters only when it finds a right-to-left letter among them.
/// Punctuation standing alone, such as "(" before a linked Hebrew word, comes
/// back mirrored and in display order, and other text as it is.
std::string rtlTextForDrawing(std::string_view text);

} // namespace verdad

#endif // VERDAD_BIDI_LAYOUT_H
