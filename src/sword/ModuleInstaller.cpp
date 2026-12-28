#include "sword/ModuleInstaller.h"

#include "sword/ModuleInstallManager.h"

#include <swconfig.h>
#include <swmgr.h>
#include <zipcomprs.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>

namespace verdad {
namespace {

namespace fs = std::filesystem;

std::string lowered(std::string text) {
    for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

bool confHasModule(const fs::path& conf, const std::string& module) {
    std::ifstream file(conf, std::ios::binary);
    const std::string text = "\n" + std::string(std::istreambuf_iterator<char>(file),
                                                std::istreambuf_iterator<char>());
    return text.find("\n[" + module + "]") != std::string::npos;
}

/// The .conf file with a section for the module, or an empty path.
fs::path findConf(const fs::path& folder, const std::string& module) {
    // Nearly always it has the name of the module in lower case.
    std::error_code problem;
    const fs::path usual = folder / (lowered(module) + ".conf");
    if (fs::is_regular_file(usual, problem) && confHasModule(usual, module)) return usual;
    for (fs::directory_iterator file(folder, problem), end; !problem && file != end;
         file.increment(problem)) {
        if (file->path().extension() == ".conf" && confHasModule(file->path(), module)) {
            return file->path();
        }
    }
    return {};
}

std::string entryOf(const sword::ConfigEntMap& section, const char* key) {
    const auto entry = section.find(key);
    return entry == section.end() ? std::string() : std::string(entry->second.c_str());
}

/// Whether there is a file with something in it whose name starts with this.
bool hasFilledFile(const fs::path& folder, const std::string& start = "") {
    std::error_code problem;
    for (fs::recursive_directory_iterator file(folder, problem), end; !problem && file != end;
         file.increment(problem)) {
        std::error_code unreadable;
        if (file->is_regular_file(unreadable) && file->file_size(unreadable) > 0 &&
            !unreadable && file->path().filename().u8string().rfind(start, 0) == 0) {
            return true;
        }
    }
    return false;
}

bool isWithin(const fs::path& path, const fs::path& folder) {
    const fs::path inner = (path / "").lexically_normal();
    const fs::path outer = (folder / "").lexically_normal();
    // Both end with an empty part, which has to be left out for the outer one.
    // MSVC doesn't take the iterators of a path for std::prev().
    auto end = outer.end();
    --end;
    return std::mismatch(outer.begin(), end, inner.begin(), inner.end()).first == end;
}

/// Whether all names in a zip archive stay in the folder it is unpacked to.
/// SWORD writes the files to wherever their names lead.
bool staysInside(const fs::path& archive) {
    std::ifstream file(archive, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(file)),
                            std::istreambuf_iterator<char>());
    const auto number = [&](size_t at, int size) {
        size_t value = 0;
        for (int i = size - 1; i >= 0; --i) {
            value = value << 8 | static_cast<unsigned char>(bytes[at + static_cast<size_t>(i)]);
        }
        return value;
    };
    const size_t end = bytes.rfind("PK\x05\x06");
    if (end == std::string::npos || end + 22 > bytes.size()) return false;
    size_t at = number(end + 16, 4);
    for (size_t left = number(end + 10, 2); left > 0; --left) {
        if (at + 46 > bytes.size() || bytes.compare(at, 4, "PK\x01\x02") != 0) return false;
        const size_t length = number(at + 28, 2);
        if (at + 46 + length > bytes.size()) return false;
        const std::string name = bytes.substr(at + 46, length);
        const fs::path path(name);
        if (name.find_first_of("\\:") != std::string::npos ||
            std::find(path.begin(), path.end(), "..") != path.end()) {
            return false;
        }
        at += 46 + length + number(at + 30, 2) + number(at + 32, 2);
    }
    return true;
}

bool moveFolder(const fs::path& from, const fs::path& to) {
    std::error_code problem;
    fs::create_directories(to.parent_path(), problem);
    fs::rename(from, to, problem);
    if (!problem) return true;
    // Another disk, or another module has files in the same folder.
    problem.clear();
    fs::create_directories(to, problem);
    fs::copy(from, to, fs::copy_options::recursive | fs::copy_options::overwrite_existing,
             problem);
    return !problem;
}

/// Files that readers of their own fill, so a new one may have none.
bool isFilledByReader(const std::string& driver) {
    const std::string name = lowered(driver);
    return name == "rawfiles" || name == "hrefcom";
}

/// Deletes the folder when it goes out of scope.
struct WorkFolder {
    explicit WorkFolder(fs::path path)
        : path(std::move(path)) {
        std::error_code problem;
        fs::remove_all(this->path, problem);
        fs::create_directories(this->path / "mods.d", problem);
    }
    ~WorkFolder() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
    WorkFolder(const WorkFolder&) = delete;
    WorkFolder& operator=(const WorkFolder&) = delete;
    fs::path path;
};

} // namespace

ModuleInstaller::ModuleInstaller(VerdadInstallMgr& manager, sword::SWMgr& library,
                                 fs::path workFolder)
    : manager_(manager)
    , library_(library)
    , work_(std::move(workFolder)) {}

bool ModuleInstaller::stageConf(const fs::path& folder, const std::string& module) {
    const fs::path conf = findConf(folder / "mods.d", module);
    std::error_code problem;
    return !conf.empty() && fs::copy_file(conf, work_ / "mods.d" / conf.filename(), problem) &&
           !problem;
}

bool ModuleInstaller::readStaged(const std::string& module, Staged& staged) const {
    staged.conf = findConf(work_ / "mods.d", module);
    if (staged.conf.empty()) return false;
    // SWORD knows for each kind of module what its DataPath means.
    sword::SWMgr reader(work_.string().c_str(), true, nullptr, false, false);
    const auto section = reader.config->getSections().find(module.c_str());
    if (section == reader.config->getSections().end()) return false;
    staged.mayBeEmpty = isFilledByReader(entryOf(section->second, "ModDrv"));
    const std::string data = entryOf(section->second, "AbsoluteDataPath");
    if (data.empty()) return false;

    staged.data = fs::path(data).lexically_normal();
    if (staged.data.filename().empty()) staged.data = staged.data.parent_path();
    const auto relativeTo = [&](const fs::path& path) {
        return path.lexically_relative(work_.lexically_normal());
    };
    std::error_code problem;
    if (!fs::is_directory(staged.data, problem) &&
        hasFilledFile(staged.data.parent_path(), staged.data.filename().u8string())) {
        // It is the start of the names of the files.
        staged.data = staged.data.parent_path();
    }
    staged.relative = relativeTo(staged.data);
    // Nothing but a folder of its own below "modules" may be replaced.
    const auto parts = std::distance(staged.relative.begin(), staged.relative.end());
    return parts >= 2 && *staged.relative.begin() == "modules" &&
           std::find(staged.relative.begin(), staged.relative.end(), "..") ==
               staged.relative.end();
}

int ModuleInstaller::installFromSource(sword::InstallSource& source, const fs::path& listFolder,
                                       const std::string& module) {
    const WorkFolder work(work_);
    Staged staged;
    if (!stageConf(listFolder, module) || !readStaged(module, staged)) return 1;

    // One archive with all files, if a source has it.
    int result = -999;
    const std::string packagePath = "packages/" + module + ".zip";
    const fs::path package = work_ / "package.zip";
    for (sword::InstallSource* each = &source; each && result != 0; each = each->chainedSource) {
        result = manager_.remoteCopy(each, packagePath.c_str(), package.string().c_str(), false);
        if (isStopped()) return -1;
    }
    if (result == 0) {
        // Its .conf file is the one that belongs to the files.
        const fs::path unpacked = work_ / "unpacked";
        result = staysInside(package) ? sword::ZipCompress::unZip(package.string().c_str(),
                                                                  unpacked.string().c_str())
                                      : -1000;
        const fs::path conf =
            result == 0 ? findConf(unpacked / "mods.d", module) : fs::path();
        std::error_code problem;
        if (result == 0) fs::rename(unpacked / "modules", work_ / "modules", problem);
        if (problem) result = -1000;
        if (result == 0 && !conf.empty()) {
            fs::remove(staged.conf, problem);
            fs::rename(conf, work_ / "mods.d" / conf.filename(), problem);
        }
        if (result == 0 && !readStaged(module, staged)) return 1;
    }

    // Otherwise file by file. A source for packages only can't list a folder.
    for (sword::InstallSource* each = &source; each && result != 0; each = each->chainedSource) {
        if (each->packagePreference) continue;
        std::error_code problem;
        fs::remove_all(work_ / "modules", problem);
        result = manager_.remoteCopy(each, staged.relative.generic_string().c_str(),
                                    staged.data.string().c_str(), true);
        if (isStopped()) return -1;
    }
    if (result != 0) return sword::InstallMgr::REMOTE_ERROR_BASE + result;

    const sword::InstallSource& identity =
        source.packagePreference && source.chainedSource ? *source.chainedSource : source;
    return moveIntoLibrary(module, identity.caption.c_str(), identity.uid.c_str());
}

int ModuleInstaller::installFromFolder(const fs::path& folder, const std::string& module) {
    const WorkFolder work(work_);
    Staged staged;
    if (!stageConf(folder, module) || !readStaged(module, staged)) return 1;
    std::error_code problem;
    fs::path from = folder / staged.relative;
    if (!fs::is_directory(from, problem) &&
        hasFilledFile(from.parent_path(), from.filename().u8string())) {
        from = from.parent_path();
        staged.data = staged.data.parent_path();
    }
    fs::create_directories(staged.data, problem);
    problem.clear();
    if (fs::is_directory(from, problem)) {
        fs::copy(from, staged.data, fs::copy_options::recursive, problem);
    }
    if (problem) return sword::InstallMgr::COPYDIR_ERROR_BASE - 1;
    return moveIntoLibrary(module, "local", "local");
}

int ModuleInstaller::moveIntoLibrary(const std::string& module, const std::string& sourceName,
                                     const std::string& sourceId) {
    Staged staged;
    if (!readStaged(module, staged)) return 1;
    std::error_code problem;
    if (staged.mayBeEmpty) fs::create_directories(staged.data, problem);
    else if (!hasFilledFile(staged.data)) return sword::InstallMgr::COPYDIR_ERROR_BASE - 1;

    auto& sections = library_.config->getSections();
    const auto old = sections.find(module.c_str());
    {
        sword::SWConfig conf(staged.conf.string().c_str());
        conf.setValue(module.c_str(), "InstallSourceID", sourceId.c_str());
        conf.setValue(module.c_str(), "InstallSourceCaption", sourceName.c_str());
        auto& section = conf.getSections()[module.c_str()];
        if (old != sections.end() && section.count("CipherKey") &&
            entryOf(section, "CipherKey").empty()) {
            const std::string key = entryOf(old->second, "CipherKey");
            if (!key.empty()) conf.setValue(module.c_str(), "CipherKey", key.c_str());
        }
        conf.save();
    }

    const fs::path root = fs::path(library_.prefixPath).lexically_normal();
    const fs::path confs = fs::path(library_.configPath);
    if (old != sections.end()) {
        const fs::path oldData = entryOf(old->second, "AbsoluteDataPath");
        // A few modules have their files in one folder with another module.
        bool shared = staged.mayBeEmpty || !moduleHasOwnFolder(oldData.string(), root);
        for (const auto& other : sections) {
            const std::string data = entryOf(other.second, "AbsoluteDataPath");
            if (other.first != old->first && !data.empty() && isWithin(data, oldData)) {
                shared = true;
            }
        }
        if (shared) {
            fs::remove(findConf(confs, module), problem);
        } else {
            manager_.removeModule(&library_, module.c_str());
        }
    }

    if (!moveFolder(staged.data, root / staged.relative)) {
        return sword::InstallMgr::COPYDIR_ERROR_BASE - 1;
    }
    const fs::path conf = confs / staged.conf.filename();
    fs::copy_file(staged.conf, conf, fs::copy_options::overwrite_existing, problem);
    if (problem) return sword::InstallMgr::COPYFILE_ERROR_BASE - 1;
    // SWORD makes it again.
    fs::remove(confs / "modules-conf.cache", problem);
    return 0;
}

bool moduleHasOwnFolder(const std::string& dataPath, const fs::path& library) {
    if (dataPath.empty()) return false;
    const fs::path folder = library / "modules";
    return isWithin(dataPath, folder) && !isWithin(folder, dataPath);
}

bool moduleHasFiles(const std::string& dataPath, const std::string& driver) {
    if (dataPath.empty() || isFilledByReader(driver)) return true;
    fs::path path = fs::path(dataPath).lexically_normal();
    if (path.filename().empty()) path = path.parent_path();
    std::error_code problem;
    return fs::is_directory(path, problem)
               ? hasFilledFile(path)
               : hasFilledFile(path.parent_path(), path.filename().u8string());
}

} // namespace verdad
