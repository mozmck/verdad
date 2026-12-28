#ifndef VERDAD_PROJECT_FILE_UTILS_H
#define VERDAD_PROJECT_FILE_UTILS_H

#include <cstdint>
#include <filesystem>
#include <string>

namespace verdad {

/// Read a file from a position to its end.
bool readFileFrom(const std::filesystem::path& path,
                  std::int64_t position,
                  std::string& out,
                  std::string& error);
bool readWholeFile(const std::filesystem::path& path, std::string& out, std::string& error);

/// Write a file under another name first, so that it is never half written.
bool writeWholeFile(const std::filesystem::path& path,
                    const std::string& data,
                    std::string& error);

/// The same for a file with passwords or keys, which only this user can read.
bool writePrivateFile(const std::filesystem::path& path,
                      const std::string& data,
                      std::string& error);

/// Add lines to the end of a file and wait until they are on the disk. A last
/// line without an end, left by a crash, is removed first. If this fails, the
/// file is as it was.
bool appendLines(const std::filesystem::path& path,
                 const std::string& lines,
                 std::string& error);

/// The name of this computer.
std::string computerName();

} // namespace verdad

#endif // VERDAD_PROJECT_FILE_UTILS_H
