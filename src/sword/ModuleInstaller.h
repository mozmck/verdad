#ifndef VERDAD_MODULE_INSTALLER_H
#define VERDAD_MODULE_INSTALLER_H

#include <filesystem>
#include <functional>
#include <string>

namespace sword {
class InstallSource;
class SWMgr;
}

namespace verdad {

class VerdadInstallMgr;

/// Puts modules into a library, in place of InstallMgr::installModule().
///
/// That one looks the module up in the source and in ~/.sword at once. If the
/// module is installed already, it takes the installed files for those of the
/// source: it copies them onto themselves, which empties them, or deletes them,
/// and reports success. It also leaves the old files behind when the new
/// version has another folder.
///
/// Here all files arrive in a folder of their own first. Only then they take
/// the place of the installed ones, so a module stays as it was when its new
/// version can't be fetched.
///
/// `library` must have been made without the modules of the home folder. The
/// functions return 0, -1 when stopped, or an error as installModule() does.
class ModuleInstaller {
public:
    /// `workFolder` is made and deleted. It should be on the disk of the
    /// library.
    ModuleInstaller(VerdadInstallMgr& manager, sword::SWMgr& library,
                    std::filesystem::path workFolder);

    /// Tells whether the user wants to stop. The results of a transfer don't:
    /// some transports have the same one for a missing file.
    std::function<bool()> stopped;

    /// From an online source, with the list that is stored for it in
    /// `listFolder` (the one with mods.d in it).
    int installFromSource(sword::InstallSource& source, const std::filesystem::path& listFolder,
                          const std::string& module);

    /// From a folder that has mods.d and modules in it.
    int installFromFolder(const std::filesystem::path& folder, const std::string& module);

private:
    struct Staged {
        std::filesystem::path conf;
        std::filesystem::path data;      ///< Where its files are, or have to go.
        std::filesystem::path relative;  ///< The same within a library.
        bool mayBeEmpty = false;         ///< Such as a personal commentary.
    };

    bool stageConf(const std::filesystem::path& folder, const std::string& module);
    bool readStaged(const std::string& module, Staged& staged) const;
    bool isStopped() const { return stopped && stopped(); }
    int moveIntoLibrary(const std::string& module, const std::string& sourceName,
                        const std::string& sourceId);

    VerdadInstallMgr& manager_;
    sword::SWMgr& library_;
    std::filesystem::path work_;
};

/// Whether the files of an installed module are there and not all empty.
/// `dataPath` is its AbsoluteDataPath, and `driver` its ModDrv.
bool moduleHasFiles(const std::string& dataPath, const std::string& driver);

/// Whether an installed module has a folder of its own below "modules" in the
/// library, so removing it can't delete anything else.
bool moduleHasOwnFolder(const std::string& dataPath, const std::filesystem::path& library);

} // namespace verdad

#endif // VERDAD_MODULE_INSTALLER_H
