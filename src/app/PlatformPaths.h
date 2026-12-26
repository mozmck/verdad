#ifndef VERDAD_PLATFORM_PATHS_H
#define VERDAD_PLATFORM_PATHS_H

#include <string>

namespace verdad {

/// Return the absolute path of the currently running executable.
std::string executablePath();

/// Return the directory containing the currently running executable.
std::string executableDir();

/// Make optional command-line tools (pdftotext, soffice) findable. Apps opened
/// from Finder get a minimal PATH without Homebrew, MacPorts, or LibreOffice.
/// No-op on other platforms.
void extendToolSearchPath();

} // namespace verdad

#endif // VERDAD_PLATFORM_PATHS_H
