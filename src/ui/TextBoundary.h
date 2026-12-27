#ifndef VERDAD_TEXT_BOUNDARY_H
#define VERDAD_TEXT_BOUNDARY_H

#include <string_view>

namespace verdad {

/// Byte offset just after / just before the UTF-8 code point at `pos`.
int nextUtf8Boundary(std::string_view text, int pos);
int prevUtf8Boundary(std::string_view text, int pos);

// The functions below work on characters as the user sees them: a base letter
// together with any combining marks that follow it, such as "g" + U+0303.

/// Start of the visible character containing the byte at `pos`.
int characterStart(std::string_view text, int pos);
int nextCharacterBoundary(std::string_view text, int pos);
int prevCharacterBoundary(std::string_view text, int pos);

/// Start of the range Backspace should remove when the cursor is at `pos`.
/// Latin, Greek and Cyrillic letters go together with their accents. Other
/// scripts lose one mark at a time so Hebrew points can be corrected.
int backspaceStart(std::string_view text, int pos);

} // namespace verdad

#endif // VERDAD_TEXT_BOUNDARY_H
