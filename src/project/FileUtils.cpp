#include "project/FileUtils.h"

#include "app/Translations.h"
#include "project/Digest.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <memory>
#include <utility>

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace verdad {
namespace {

namespace fs = std::filesystem;

struct CloseFile {
    void operator()(std::FILE* file) const { std::fclose(file); }
};
using File = std::unique_ptr<std::FILE, CloseFile>;

File openFile(const fs::path& path, const char* mode) {
#ifdef _WIN32
    const std::wstring wide(mode, mode + std::char_traits<char>::length(mode));
    return File(_wfopen(path.c_str(), wide.c_str()));
#else
    return File(std::fopen(path.c_str(), mode));
#endif
}

/// Write everything and wait until it is on the disk.
bool writeSafely(File file, const std::string& data) {
    if (!file) return false;
    bool ok = std::fwrite(data.data(), 1, data.size(), file.get()) == data.size() &&
              std::fflush(file.get()) == 0;
#ifdef _WIN32
    ok = ok && _commit(_fileno(file.get())) == 0;
#else
    ok = ok && fsync(fileno(file.get())) == 0;
#endif
    return std::fclose(file.release()) == 0 && ok;
}

std::string cannotRead(const fs::path& path) {
    return tr("Could not read {file}.", {{"file", path.u8string()}});
}

std::string cannotWrite(const fs::path& path) {
    return tr("Could not write {file}.", {{"file", path.u8string()}});
}

/// Where the last complete line of a file ends.
bool endOfLines(const fs::path& path, std::uintmax_t size, std::uintmax_t& end) {
    std::ifstream in(path, std::ios::binary);
    constexpr std::uintmax_t kPart = 4096;
    for (end = size; end > 0;) {
        const std::uintmax_t part = std::min(kPart, end);
        std::string data(static_cast<std::size_t>(part), '\0');
        in.seekg(static_cast<std::streamoff>(end - part));
        if (!in.read(&data[0], static_cast<std::streamsize>(part))) return false;
        const auto newline = data.rfind('\n');
        if (newline != std::string::npos) {
            end = end - part + newline + 1;
            return true;
        }
        end -= part;
    }
    return in.good();
}

} // namespace

bool readFileFrom(const fs::path& path,
                  std::int64_t position,
                  std::string& out,
                  std::string& error) {
    out.clear();
    std::ifstream in(path, std::ios::binary);
    in.seekg(0, std::ios::end);
    const std::int64_t size = in ? static_cast<std::int64_t>(in.tellg()) : -1;
    if (size >= position) {
        out.resize(static_cast<std::size_t>(size - position));
        in.seekg(static_cast<std::streamoff>(position));
        if (in.read(&out[0], static_cast<std::streamsize>(out.size()))) return true;
    }
    out.clear();
    error = cannotRead(path);
    return false;
}

bool readWholeFile(const fs::path& path, std::string& out, std::string& error) {
    return readFileFrom(path, 0, out, error);
}

bool writeWholeFile(const fs::path& path, const std::string& data, std::string& error) {
    fs::path part = path;
    part += "." + randomUuid().substr(0, 8) + ".tmp";
    std::error_code problem;
    if (writeSafely(openFile(part, "wb"), data)) {
        fs::rename(part, path, problem);
        if (!problem) return true;
    }
    fs::remove(part, problem);
    error = cannotWrite(path);
    return false;
}

bool writePrivateFile(const fs::path& path, const std::string& data, std::string& error) {
    std::error_code problem;
    fs::create_directories(path.parent_path(), problem);
    problem.clear();
    fs::path part = path;
    part += "." + randomUuid().substr(0, 8) + ".tmp";
    File file = openFile(part, "wb");
#ifndef _WIN32
    // Before there is anything in it.
    if (file) fs::permissions(part, fs::perms::owner_read | fs::perms::owner_write, problem);
#endif
    if (!problem && writeSafely(std::move(file), data)) {
        fs::rename(part, path, problem);
        if (!problem) return true;
    }
    fs::remove(part, problem);
    error = cannotWrite(path);
    return false;
}

bool appendLines(const fs::path& path, const std::string& lines, std::string& error) {
    std::error_code problem;
    std::uintmax_t size = 0;
    if (fs::exists(path, problem)) {
        std::uintmax_t end = 0;
        size = fs::file_size(path, problem);
        if (problem || !endOfLines(path, size, end)) {
            error = cannotRead(path);
            return false;
        }
        if (end != size) fs::resize_file(path, end, problem);
        if (problem) {
            error = cannotWrite(path);
            return false;
        }
        size = end;
    }
    if (writeSafely(openFile(path, "ab"), lines)) return true;
    if (fs::exists(path, problem)) fs::resize_file(path, size, problem);
    error = cannotWrite(path) + " " +
            tr("The disk may be full, or you may not be allowed to change this folder.");
    return false;
}

std::string computerName() {
#ifdef _WIN32
    wchar_t name[256];
    DWORD size = 256;
    return GetComputerNameW(name, &size) ? fs::path(std::wstring(name, size)).u8string() : "";
#else
    char name[256] = {};
    return gethostname(name, sizeof(name) - 1) == 0 ? name : "";
#endif
}

} // namespace verdad
