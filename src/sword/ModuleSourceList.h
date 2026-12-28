#ifndef VERDAD_MODULE_SOURCE_LIST_H
#define VERDAD_MODULE_SOURCE_LIST_H

#include "sword/ModuleInstallManager.h"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace verdad {

/// A place that modules come from: a server, or a folder on this computer.
struct ModuleSource {
    /// Another way to reach the same server, used when the first one fails.
    struct Fallback {
        std::string type;
        std::string host;
        std::string path;
        std::string user;
        std::string password;
        std::string uid;
    };

    std::string name;
    std::string type;      ///< HTTPS, HTTP, FTP, or DIR for a folder.
    std::string host;      ///< The folder, for a local source.
    std::string path;
    std::string user;
    std::string password;
    std::string uid;
    bool local = false;
    bool packagePreference = false;
    std::vector<Fallback> fallbacks;

    /// The folder with mods.d: of the source itself, or of the list that was
    /// fetched from it.
    std::filesystem::path folder;

    /// "https://host/path", or the folder.
    std::string address() const;
    /// Whether it sends everything unencrypted.
    bool insecure() const;
};

/// The sources in SWORD's InstallMgr.conf, which Verdad shares with other
/// programs. Every change is written at once. The functions that return an
/// error text return an empty one when all went well.
class ModuleSourceList {
public:
    /// `folder` is the folder of InstallMgr.conf; it is made if needed.
    ModuleSourceList(std::string folder, const std::string& masterListPath);
    ~ModuleSourceList();

    const std::string& folder() const { return folder_; }
    /// In the order of their names.
    const std::vector<ModuleSource>& sources() const { return sources_; }
    const ModuleSource* find(const std::string& name) const;

    /// Reads the file again.
    void load();

    std::string addRemote(const std::string& name, const std::string& address);
    /// `name` may be empty: the folder's name is used. Returns the name that
    /// was given to the source in `added`.
    std::string addLocal(const std::string& folder, std::string& added);
    std::string change(const std::string& oldName, const std::string& name,
                       const std::string& address);
    void remove(const std::string& name);

    /// Adds the sources of the standard list and corrects those that moved.
    std::string addStandardSources();

    long timeoutMillis() const;
    void setTimeoutMillis(long millis);

    /// For installing modules. The pointers to its sources are good until
    /// something in this list changes.
    VerdadInstallMgr& manager() { return *manager_; }
    sword::InstallSource* remote(const std::string& name);

    void setStatusReporter(sword::StatusReporter* reporter);

private:
    void save();
    std::string checkName(const std::string& name, const std::string& except) const;
    std::string freeUid(const std::string& start) const;

    std::string folder_;
    std::unique_ptr<VerdadInstallMgr> manager_;
    std::vector<ModuleSource> sources_;
};

/// Takes "https://host/path" apart into `source`. Returns what is wrong with
/// the address, or an empty text.
std::string parseSourceAddress(const std::string& address, ModuleSource& source);

/// Finds the SWORD folder in a folder that the user chose: the folder itself,
/// the one above it if mods.d was chosen, or the only one in it that has
/// modules. Empty if there is none.
std::filesystem::path findModuleFolder(const std::filesystem::path& chosen);

} // namespace verdad

#endif // VERDAD_MODULE_SOURCE_LIST_H
