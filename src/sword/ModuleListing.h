#ifndef VERDAD_MODULE_LISTING_H
#define VERDAD_MODULE_LISTING_H

#include "sword/ModuleCatalog.h"

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace verdad {

/// The groups at the left of the module manager.
enum class ModuleKind { All, Bible, Commentary, Dictionary, Devotional, Book, Picture };
constexpr size_t kModuleKindCount = 7;

const char* moduleKindLabel(ModuleKind kind);
/// The name of a category that a module gives for itself.
std::string moduleCategoryLabel(const std::string& category);
ModuleKind moduleKind(const CatalogModule& module);

/// Damaged modules are installed, but their files are missing or empty.
enum class ModuleStatus { NotInstalled, Damaged, Update, Installed, InstalledIsNewer };

/// Compares two version numbers: below, equal to or above zero. A module
/// without a version counts as version 1.0, as in SWORD.
int compareModuleVersions(const std::string& a, const std::string& b);

/// The modules of one source.
struct SourceModules {
    std::string source;  ///< Name of the source.
    bool local = false;  ///< A folder on this computer.
    std::shared_ptr<const ModuleList> modules;
};

/// The copy of a module in one source.
struct ModuleOffer {
    std::string source;
    bool local = false;
    const CatalogModule* module = nullptr;
};

/// One row of the list: a module with all the sources that have it.
struct ListedModule {
    std::string name;
    std::string languageCode;  ///< Short code, "en".
    std::string languageLabel;
    ModuleKind kind = ModuleKind::Book;
    /// Newest version first, and local sources first among equal versions.
    std::vector<ModuleOffer> offers;
    size_t chosen = 0;         ///< The offer to show and to install.
    const CatalogModule* installed = nullptr;
    bool removable = false;    ///< Installed where the user may remove it.
    bool damaged = false;      ///< Installed without its files.

    /// The chosen offer, or the installed module if no source has it.
    const CatalogModule& shown() const {
        return offers.empty() ? *installed : *offers[chosen].module;
    }
    ModuleStatus status() const;
};

/// The modules on this computer, without imported or generated ones.
struct InstalledModules {
    std::shared_ptr<const ModuleList> modules;
    std::vector<std::string> removable;  ///< Names of those the user may remove.
    std::vector<std::string> damaged;    ///< Names of those without their files.
};

/// What the list has been made from, so the pointers in it stay good.
struct ModuleListing {
    std::vector<SourceModules> sources;
    std::shared_ptr<const ModuleList> installed;
    std::vector<ListedModule> modules;
};

/// Makes one row of every module.
ModuleListing listModules(std::vector<SourceModules> sources, const InstalledModules& installed);

/// `Updates` are those to install again: newer ones, and damaged ones.
enum class ModuleShow { All, NotInstalled, Installed, Updates };

struct ModuleFilter {
    std::string words;     ///< All words must be found in name, title or About.
    std::string language;  ///< Short code; empty for all.
    ModuleShow show = ModuleShow::All;
    ModuleKind kind = ModuleKind::All;
};

/// The columns of the list. `Best` puts the best matches for the words that
/// are searched first; without words it is the same as `Name`.
enum class ModuleSort { Best, Name, Description, Language, Version, Size, Status };

struct FilteredModules {
    std::vector<size_t> rows;  ///< Places in ModuleListing::modules.
    /// How many there are of each kind with the same words, language and show.
    std::array<size_t, kModuleKindCount> counts{};
};

FilteredModules filterModules(const ModuleListing& listing, const ModuleFilter& filter,
                              ModuleSort sort, bool descending);

} // namespace verdad

#endif // VERDAD_MODULE_LISTING_H
