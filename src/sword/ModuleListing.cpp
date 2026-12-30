#include "sword/ModuleListing.h"

#include "app/Translations.h"
#include "sword/LanguageNames.h"

#include <swversion.h>

#include <algorithm>
#include <cctype>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace verdad {
namespace {

bool startsWith(const std::string& text, const char* start) {
    return text.rfind(start, 0) == 0;
}

/// Where a word was found, best place first.
enum Place { WholeName, NameStart, DescriptionWord, InName, InDescription, InAbout, Nowhere };

bool startsAWord(const std::string& text, size_t at) {
    if (at == 0) return true;
    const unsigned char before = static_cast<unsigned char>(text[at - 1]);
    return before < 0x80 && !std::isalnum(before);
}

Place findWord(const CatalogModule& module, const std::string& word) {
    const size_t inName = module.foldedName.find(word);
    if (inName == 0) {
        return module.foldedName.size() == word.size() ? WholeName : NameStart;
    }
    size_t at = module.foldedDescription.find(word);
    for (size_t next = at; next != std::string::npos;
         next = module.foldedDescription.find(word, next + 1)) {
        if (startsAWord(module.foldedDescription, next)) return DescriptionWord;
    }
    if (inName != std::string::npos) return InName;
    if (at != std::string::npos) return InDescription;
    return module.foldedAbout.find(word) != std::string::npos ? InAbout : Nowhere;
}

/// The worst place of all words, so a module that has every word in its title
/// comes before one that has some of them in its About text only.
Place findWords(const CatalogModule& module, const std::vector<std::string>& words) {
    Place worst = WholeName;
    for (const std::string& word : words) {
        worst = std::max(worst, findWord(module, word));
        if (worst == Nowhere) break;
    }
    return worst;
}

bool shows(ModuleShow show, ModuleStatus status) {
    switch (show) {
    case ModuleShow::NotInstalled: return status == ModuleStatus::NotInstalled;
    case ModuleShow::Installed: return status != ModuleStatus::NotInstalled;
    case ModuleShow::Updates:
        return status == ModuleStatus::Update || status == ModuleStatus::Damaged;
    case ModuleShow::All: break;
    }
    return true;
}

} // namespace

const char* moduleKindLabel(ModuleKind kind) {
    switch (kind) {
    case ModuleKind::All: return tr("All types");
    case ModuleKind::Bible: return tr("Bibles");
    case ModuleKind::Commentary: return tr("Commentaries");
    case ModuleKind::Dictionary: return tr("Dictionaries");
    case ModuleKind::Devotional: return tr("Devotionals");
    case ModuleKind::Book: return tr("Books");
    case ModuleKind::Picture: return tr("Maps and Images");
    }
    return "";
}

std::string moduleCategoryLabel(const std::string& category) {
    // The categories that SWORD knows, and those of Verdad.
    static constexpr const char* known[] = {
        trLater("Biblical Texts"),
        trLater("Commentaries"),
        trLater("Lexicons / Dictionaries"),
        trLater("Glossaries"),
        trLater("Daily Devotional"),
        trLater("Generic Books"),
        trLater("Essays"),
        trLater("Maps"),
        trLater("Images"),
        trLater("Cults / Unorthodox / Questionable Material"),
        trLater("Imported Files"),
    };
    for (const char* name : known) {
        if (category == name) return tr(name);
    }
    return category;
}

ModuleKind moduleKind(const CatalogModule& module) {
    if (module.category == "Daily Devotional") return ModuleKind::Devotional;
    if (module.category == "Maps" || module.category == "Images") return ModuleKind::Picture;
    if (startsWith(module.type, "Biblical Text")) return ModuleKind::Bible;
    if (startsWith(module.type, "Commentar")) return ModuleKind::Commentary;
    if (startsWith(module.type, "Lexicon")) return ModuleKind::Dictionary;
    return ModuleKind::Book;
}

int compareModuleVersions(const std::string& a, const std::string& b) {
    return sword::SWVersion(a.empty() ? "1.0" : a.c_str())
        .compare(sword::SWVersion(b.empty() ? "1.0" : b.c_str()));
}

ModuleStatus ListedModule::status() const {
    if (!installed) return ModuleStatus::NotInstalled;
    if (damaged) return ModuleStatus::Damaged;
    if (offers.empty()) return ModuleStatus::Installed;
    const int order = compareModuleVersions(shown().version, installed->version);
    return order > 0 ? ModuleStatus::Update
         : order < 0 ? ModuleStatus::InstalledIsNewer
                     : ModuleStatus::Installed;
}

ModuleListing listModules(std::vector<SourceModules> sources, const InstalledModules& installed) {
    ModuleListing listing;
    listing.sources = std::move(sources);
    listing.installed = installed.modules;

    std::unordered_map<std::string, size_t> rowOf;
    const auto rowFor = [&](const std::string& name) -> ListedModule& {
        const auto added = rowOf.emplace(name, listing.modules.size());
        if (added.second) {
            listing.modules.emplace_back();
            listing.modules.back().name = name;
        }
        return listing.modules[added.first->second];
    };

    for (const SourceModules& source : listing.sources) {
        if (!source.modules) continue;
        for (const CatalogModule& module : *source.modules) {
            rowFor(module.name).offers.push_back({source.source, source.local, &module});
        }
    }
    if (listing.installed) {
        for (const CatalogModule& module : *listing.installed) {
            rowFor(module.name).installed = &module;
        }
    }
    const std::unordered_set<std::string> removable(installed.removable.begin(),
                                                    installed.removable.end());
    const std::unordered_set<std::string> damaged(installed.damaged.begin(),
                                                  installed.damaged.end());

    std::unordered_map<std::string, std::string> labels;
    for (ListedModule& row : listing.modules) {
        std::stable_sort(row.offers.begin(), row.offers.end(),
                         [](const ModuleOffer& a, const ModuleOffer& b) {
                             const int order = compareModuleVersions(a.module->version,
                                                                     b.module->version);
                             return order != 0 ? order > 0 : a.local && !b.local;
                         });
        const CatalogModule& shown = row.shown();
        row.kind = moduleKind(shown);
        row.languageCode = baseLanguageCode(shown.language);
        std::string& label = labels[row.languageCode];
        if (label.empty()) label = languageName(row.languageCode);
        row.languageLabel = label;
        row.removable = row.installed && removable.count(row.name) != 0;
        row.damaged = row.installed && damaged.count(row.name) != 0;
    }
    return listing;
}

FilteredModules filterModules(const ModuleListing& listing, const ModuleFilter& filter,
                              ModuleSort sort, bool descending) {
    std::vector<std::string> words;
    std::istringstream typed(foldForSearch(filter.words));
    for (std::string word; typed >> word;) words.push_back(word);

    FilteredModules result;
    std::vector<Place> places(listing.modules.size(), WholeName);
    for (size_t i = 0; i < listing.modules.size(); ++i) {
        const ListedModule& row = listing.modules[i];
        if (!filter.language.empty() && row.languageCode != filter.language) continue;
        if (!shows(filter.show, row.status())) continue;
        places[i] = findWords(row.shown(), words);
        if (places[i] == Nowhere) continue;

        ++result.counts[static_cast<size_t>(ModuleKind::All)];
        ++result.counts[static_cast<size_t>(row.kind)];
        if (filter.kind == ModuleKind::All || filter.kind == row.kind) {
            result.rows.push_back(i);
        }
    }

    const auto compare = [&](size_t a, size_t b) -> int {
        const ListedModule& left = listing.modules[a];
        const ListedModule& right = listing.modules[b];
        switch (sort) {
        case ModuleSort::Best: return places[a] - places[b];
        case ModuleSort::Description:
            return left.shown().foldedDescription.compare(right.shown().foldedDescription);
        case ModuleSort::Language: return left.languageLabel.compare(right.languageLabel);
        case ModuleSort::Version:
            return compareModuleVersions(left.shown().version, right.shown().version);
        case ModuleSort::Size: {
            const long long difference =
                left.shown().installSize - right.shown().installSize;
            return difference < 0 ? -1 : difference > 0 ? 1 : 0;
        }
        case ModuleSort::Status: {
            // What needs something first, then what is not installed.
            const auto order = [](const ListedModule& row) {
                switch (row.status()) {
                case ModuleStatus::Damaged: return 0;
                case ModuleStatus::Update: return 1;
                case ModuleStatus::NotInstalled: return 2;
                case ModuleStatus::InstalledIsNewer: return 3;
                case ModuleStatus::Installed: return 4;
                }
                return 5;
            };
            return order(left) - order(right);
        }
        case ModuleSort::Name: break;
        }
        return left.shown().foldedName.compare(right.shown().foldedName);
    };
    std::sort(result.rows.begin(), result.rows.end(), [&](size_t a, size_t b) {
        if (sort == ModuleSort::Size) {
            // Unknown isn't small: those come last in both directions.
            const bool known = listing.modules[a].shown().installSize > 0;
            if (known != (listing.modules[b].shown().installSize > 0)) return known;
        }
        int order = compare(a, b);
        if (order != 0) return descending ? order > 0 : order < 0;
        order = listing.modules[a].shown().foldedName.compare(
            listing.modules[b].shown().foldedName);
        return order != 0 ? order < 0 : listing.modules[a].name < listing.modules[b].name;
    });
    return result;
}

} // namespace verdad
