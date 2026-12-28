#ifndef VERDAD_MODULE_CATALOG_H
#define VERDAD_MODULE_CATALOG_H

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace verdad {

/// What the module manager needs to know of a module, from its .conf file.
/// All text is UTF-8.
struct CatalogModule {
    std::string name;
    std::string description;
    std::string about;        ///< Plain text; paragraphs are divided by '\n'.
    std::string type;         ///< As SWORD names it: "Biblical Texts", ...
    std::string category;     ///< "Daily Devotional", "Maps", ... or empty.
    std::string language;     ///< As in the .conf file, "en" if it has none.
    std::string version;
    std::string date;         ///< SwordVersionDate.
    std::string license;
    long long installSize = 0; ///< Bytes; 0 if not given.
    bool locked = false;       ///< Needs a key that must be asked for.

    /// `name`, `description` and `about` in the form that searches compare,
    /// see foldForSearch().
    std::string foldedName;
    std::string foldedDescription;
    std::string foldedAbout;
};

using ModuleList = std::vector<CatalogModule>;

/// Lower case without accents.
std::string foldForSearch(const std::string& text);

/// Makes a module from the entries of its .conf section. `value` gives the
/// first value of a key, or null. Returns false for a section that isn't a
/// module that can be used.
bool makeCatalogModule(const std::string& name,
                       const std::function<const char*(const char* key)>& value,
                       CatalogModule& module);

/// Reads the modules of a SWORD folder (one with mods.d or mods.conf) from the
/// .conf files alone. Setting up a sword::SWMgr for the same folder takes ten
/// times as long or more, as it prepares every module for use.
ModuleList readModuleFolder(const std::filesystem::path& root);

/// The module lists of folders. What was read is kept in memory, and as one
/// small file for each folder on disk, since the thousands of .conf files of
/// a source are slow to read on a hard disk. May be used from any thread.
class ModuleCatalog {
public:
    /// `cacheFolder` is created when needed. Empty: keep nothing on disk.
    explicit ModuleCatalog(std::filesystem::path cacheFolder);

    /// `replacedWhole` tells that the files of the folder are never changed
    /// one by one (the lists of remote sources), so it is enough to look at
    /// the folder itself to see whether it has changed.
    std::shared_ptr<const ModuleList> load(const std::filesystem::path& root,
                                           bool replacedWhole);

    /// The list if it is in memory and up to date. Doesn't read any file.
    std::shared_ptr<const ModuleList> loaded(const std::filesystem::path& root,
                                             bool replacedWhole);

private:
    struct Entry {
        std::string stamp;
        std::shared_ptr<const ModuleList> modules;
    };

    std::filesystem::path cacheFile(const std::string& key) const;

    std::filesystem::path cacheFolder_;
    std::mutex mutex_;
    std::unordered_map<std::string, Entry> entries_;
};

} // namespace verdad

#endif // VERDAD_MODULE_CATALOG_H
