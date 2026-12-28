#ifndef VERDAD_FILE_DIALOGS_H
#define VERDAD_FILE_DIALOGS_H

#include <string>
#include <vector>

namespace verdad {
/// The one place that opens a box to choose files or folders. It always is the
/// box of the desktop, and it opens in the folder that was used the last time
/// for the same purpose (the title tells purposes apart).
namespace file_dialogs {

/// Paths are UTF-8. An empty result means that nothing was chosen; if the box
/// could not be opened, the user has been told.
/// `filter` is in FLTK's form: "Zip Files\t*.zip\nAll Files\t*".

std::string openFile(const char* title, const char* filter);

std::vector<std::string> openFiles(const char* title, const char* filter);

/// `current` is the folder to start in, if it exists.
std::string chooseFolder(const char* title, const std::string& current = "");

/// `suggested` is a file name or a full path. `extension` (".zip") is added
/// if the name was typed without it. Asks before an existing file is replaced.
std::string saveFile(const char* title, const char* filter,
                     const std::string& suggested, const std::string& extension);

} // namespace file_dialogs
} // namespace verdad

#endif // VERDAD_FILE_DIALOGS_H
