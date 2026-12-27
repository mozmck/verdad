#ifndef VERDAD_PROJECT_DIGEST_H
#define VERDAD_PROJECT_DIGEST_H

#include <string>

namespace verdad {

/// SHA-1 as 40 hex digits. Used to name and compare things, not for security.
std::string sha1Hex(const std::string& data);

/// A new random UUID (version 4).
std::string randomUuid();

/// The same UUID (version 5) every time for the same name.
std::string nameUuid(const std::string& name);

/// Whether the text is a UUID written the usual way in lower case.
bool isUuid(const std::string& text);

} // namespace verdad

#endif // VERDAD_PROJECT_DIGEST_H
