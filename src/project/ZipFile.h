#ifndef VERDAD_PROJECT_ZIP_FILE_H
#define VERDAD_PROJECT_ZIP_FILE_H

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace verdad {

struct ZipEntry {
    std::string name;  // UTF-8, with "/" between folders
    std::string data;
};

/// Write a zip file, replacing one that is there. It never leaves a file that
/// is only partly written.
bool writeZip(const std::filesystem::path& path,
              const std::vector<ZipEntry>& entries,
              std::string& error);

/// Read the files that are wanted from a zip file. Folders are left out.
bool readZip(const std::filesystem::path& path,
             const std::function<bool(const std::string& name)>& wanted,
             std::vector<ZipEntry>& out,
             std::string& error);

/// One file packed on its own, in the gzip format that web servers use.
std::string gzipped(const std::string& data);

/// The contents of a file that gzipped() made. False if it is damaged.
bool gunzipped(const std::string& packed, std::string& out);

} // namespace verdad

#endif // VERDAD_PROJECT_ZIP_FILE_H
