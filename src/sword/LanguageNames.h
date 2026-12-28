#ifndef VERDAD_LANGUAGE_NAMES_H
#define VERDAD_LANGUAGE_NAMES_H

#include <string>

namespace verdad {

/// The short code that stands for a language everywhere in Verdad: "en" for
/// "en", "eng" and "en-US"; "he" for "hbo". Empty for an empty code.
std::string baseLanguageCode(const std::string& code);

/// English name, such as "German". The code in capitals if it isn't known,
/// and empty for an empty code.
std::string languageName(const std::string& code);

/// English name with the language's own name after it, if they differ:
/// "German (Deutsch)". For lists that are searched by typing.
std::string languageNameWithOwn(const std::string& code);

} // namespace verdad

#endif // VERDAD_LANGUAGE_NAMES_H
