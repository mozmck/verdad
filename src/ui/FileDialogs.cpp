#include "ui/FileDialogs.h"

#include "app/Translations.h"

#include <FL/Fl_Native_File_Chooser.H>
#include <FL/fl_ask.H>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <map>
#include <system_error>

namespace verdad {
namespace file_dialogs {
namespace {

namespace fs = std::filesystem;

std::string& lastFolder(const char* title) {
    static std::map<std::string, std::string> folders;
    return folders[title];
}

bool isFolder(const std::string& path) {
    std::error_code problem;
    return !path.empty() && fs::is_directory(fs::u8path(path), problem);
}

std::string parentOf(const std::string& path) {
    return fs::u8path(path).parent_path().u8string();
}

bool hasExtension(const std::string& path, const std::string& extension) {
    return path.size() > extension.size() &&
           std::equal(extension.rbegin(), extension.rend(), path.rbegin(),
                      [](unsigned char a, unsigned char b) {
                          return std::tolower(a) == std::tolower(b);
                      });
}

/// Shows the box. Returns false if nothing was chosen.
bool show(Fl_Native_File_Chooser& chooser, const char* title) {
    chooser.title(title);
    const std::string folder = lastFolder(title);
    if (!chooser.directory() && isFolder(folder)) chooser.directory(folder.c_str());

    const int result = chooser.show();
    if (result < 0) {
        const char* detail = chooser.errmsg();
        fl_alert(tr("The box to choose files could not be opened.%s%s"),
                 detail && *detail ? "\n" : "", detail ? detail : "");
    }
    return result == 0 && chooser.filename() && *chooser.filename();
}

} // namespace

std::string openFile(const char* title, const char* filter) {
    Fl_Native_File_Chooser chooser(Fl_Native_File_Chooser::BROWSE_FILE);
    chooser.filter(filter);
    if (!show(chooser, title)) return "";

    const std::string path = chooser.filename();
    lastFolder(title) = parentOf(path);
    return path;
}

std::vector<std::string> openFiles(const char* title, const char* filter) {
    Fl_Native_File_Chooser chooser(Fl_Native_File_Chooser::BROWSE_MULTI_FILE);
    chooser.filter(filter);
    if (!show(chooser, title)) return {};

    std::vector<std::string> paths;
    for (int i = 0; i < chooser.count(); ++i) {
        const char* path = chooser.filename(i);
        if (path && *path) paths.emplace_back(path);
    }
    if (paths.empty()) paths.emplace_back(chooser.filename());
    lastFolder(title) = parentOf(paths.front());
    return paths;
}

std::string chooseFolder(const char* title, const std::string& current) {
    Fl_Native_File_Chooser chooser(Fl_Native_File_Chooser::BROWSE_DIRECTORY);
    chooser.options(Fl_Native_File_Chooser::NEW_FOLDER);
    if (isFolder(current)) chooser.directory(current.c_str());
    if (!show(chooser, title)) return "";

    const std::string path = chooser.filename();
    lastFolder(title) = path;
    return path;
}

std::string saveFile(const char* title, const char* filter,
                     const std::string& suggested, const std::string& extension) {
    Fl_Native_File_Chooser chooser(Fl_Native_File_Chooser::BROWSE_SAVE_FILE);
    chooser.options(Fl_Native_File_Chooser::SAVEAS_CONFIRM |
                    Fl_Native_File_Chooser::NEW_FOLDER);
    chooser.filter(filter);
    const std::string folder = parentOf(suggested);
    if (isFolder(folder)) chooser.directory(folder.c_str());
    chooser.preset_file(fs::u8path(suggested).filename().u8string().c_str());
    if (!show(chooser, title)) return "";

    std::string path = chooser.filename();
    if (!extension.empty() && !hasExtension(path, extension)) {
        path += extension;
        // The box asked about the name without the extension only.
        std::error_code problem;
        if (fs::exists(fs::u8path(path), problem) &&
            fl_choice(tr("\"%s\" exists already. Replace "
                         "it?"), tr("Cancel"), tr("Replace"), nullptr,
                      fs::u8path(path).filename().u8string().c_str()) != 1) {
            return "";
        }
    }
    lastFolder(title) = parentOf(path);
    return path;
}

} // namespace file_dialogs
} // namespace verdad
