#include "ui/ItemList.h"

#include "sword/LanguageNames.h"
#include "sword/ModuleCatalog.h"
#include "sword/ModuleLabel.h"
#include "sword/SwordManager.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <numeric>
#include <utility>

namespace verdad {
namespace {

/// Where the typed text was found, best place first.
enum Place { WholeName, NameStart, LabelWord, InLabel, InAlsoFound, Nowhere };

bool isSeparator(char c) {
    const auto byte = static_cast<unsigned char>(c);
    return byte < 0x80 && !std::isalnum(byte);
}

/// The words of a text, without the punctuation: "Reina-Valera" has two.
std::vector<std::string> wordsOf(const std::string& text) {
    std::vector<std::string> words;
    std::string word;
    for (const char c : text) {
        if (!isSeparator(c)) {
            word.push_back(c);
        } else if (!word.empty()) {
            words.push_back(std::exchange(word, {}));
        }
    }
    if (!word.empty()) words.push_back(std::move(word));
    return words;
}

Place findWord(const std::string& word, const std::string& label, const std::string& alsoFound) {
    const std::size_t first = label.find(word);
    for (std::size_t at = first; at != std::string::npos; at = label.find(word, at + 1)) {
        if (at == 0 || isSeparator(label[at - 1])) return LabelWord;
    }
    if (first != std::string::npos) return InLabel;
    return alsoFound.find(word) != std::string::npos ? InAlsoFound : Nowhere;
}

} // namespace

void ItemList::add(const std::string& id, const std::string& label,
                   const std::string& alsoFound) {
    ids_.push_back(id);
    labels_.push_back(label);
    foldedLabels_.push_back(foldForSearch(label));
    foldedAlsoFound_.push_back(foldForSearch(alsoFound));
}

void ItemList::addModules(const std::vector<ModuleInfo>& modules) {
    generalItems_ = size();
    std::vector<std::string> folded;
    folded.reserve(modules.size());
    for (const ModuleInfo& module : modules) folded.push_back(foldForSearch(module.name));

    std::vector<std::size_t> order(modules.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        const int compared = folded[a].compare(folded[b]);
        return compared != 0 ? compared < 0 : modules[a].name < modules[b].name;
    });

    for (const std::size_t i : order) {
        add(modules[i].name, module_choice::formatLabel(modules[i]),
            languageNameWithOwn(modules[i].language));
    }
}

std::size_t ItemList::rowOf(const std::string& id) const {
    const auto found = std::find(ids_.begin(), ids_.end(), id);
    return found == ids_.end() ? npos : static_cast<std::size_t>(found - ids_.begin());
}

const std::string& ItemList::labelOf(const std::string& id) const {
    const std::size_t row = rowOf(id);
    return row == npos ? id : labels_[row];
}

ItemList ItemList::without(const std::vector<std::string>& ids) const {
    ItemList rest;
    for (std::size_t i = 0; i < size(); ++i) {
        if (std::find(ids.begin(), ids.end(), ids_[i]) != ids.end()) continue;
        if (i < generalItems_) ++rest.generalItems_;
        rest.ids_.push_back(ids_[i]);
        rest.labels_.push_back(labels_[i]);
        rest.foldedLabels_.push_back(foldedLabels_[i]);
        rest.foldedAlsoFound_.push_back(foldedAlsoFound_[i]);
    }
    return rest;
}

std::vector<std::size_t> ItemList::find(const std::string& typed) const {
    const std::string text = module_choice::trimCopy(foldForSearch(typed));
    const std::vector<std::string> words = wordsOf(text);

    std::array<std::vector<std::size_t>, Nowhere> found;
    for (std::size_t i = 0; i < size(); ++i) {
        const std::string& label = foldedLabels_[i];
        Place place = WholeName;
        if (!words.empty()) {
            if (label.compare(0, text.size(), text) == 0) {
                // The name of a module goes up to the colon.
                const bool whole = label.size() == text.size() || label[text.size()] == ':';
                place = whole ? WholeName : NameStart;
            } else {
                // As good as the place of the word that fits worst.
                place = LabelWord;
                for (const std::string& word : words) {
                    place = std::max(place, findWord(word, label, foldedAlsoFound_[i]));
                    if (place == Nowhere) break;
                }
            }
        }
        if (place != Nowhere) found[place].push_back(i);
    }

    std::vector<std::size_t> rows;
    for (const auto& group : found) rows.insert(rows.end(), group.begin(), group.end());
    return rows;
}

} // namespace verdad
