#pragma once

#include <string>

namespace verdad {

/// A UTF-8 text in capitals by the rules of Unicode, as ICU writes them: "λόγος"
/// becomes "ΛΌΓΟΣ", and "ᾅδης" becomes "ἍΙΔΗΣ". Bytes that aren't UTF-8 stay.
///
/// Lexicons keep their headwords in these capitals. SWORD writes a word in capitals
/// before it looks for it, but Verdad builds it without ICU, and its own table lacks
/// "ς", and Greek vowels with a grave or a circumflex.
std::string inCapitals(const std::string& text);

} // namespace verdad
