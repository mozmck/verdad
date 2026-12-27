#ifndef VERDAD_PROJECT_UNICODE_TEXT_H
#define VERDAD_PROJECT_UNICODE_TEXT_H

#include <string>

namespace verdad {

bool isValidUtf8(const std::string& text);
void appendUtf8(char32_t code, std::string& out);

/// Unicode normalization form C: letters and accents that can be written as
/// one character are. Uses its own table, so that every computer gives the
/// same answer whatever its operating system. Invalid UTF-8 is returned as is.
std::string normalizeNfc(const std::string& text);

} // namespace verdad

#endif // VERDAD_PROJECT_UNICODE_TEXT_H
