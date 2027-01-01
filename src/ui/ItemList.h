#ifndef VERDAD_ITEM_LIST_H
#define VERDAD_ITEM_LIST_H

#include <cstddef>
#include <string>
#include <vector>

namespace verdad {

struct ModuleInfo;

/// The items to choose one from in a box, such as modules or studypads.
class ItemList {
public:
    static constexpr std::size_t npos = static_cast<std::size_t>(-1);

    /// The id stands for the item in the program. The label is shown, and words of the
    /// label and of alsoFound are found.
    void add(const std::string& id, const std::string& label, const std::string& alsoFound = "");

    /// Adds modules in alphabetical order, whatever their capitals are. They are shown
    /// as "KJV: King James Version", and found by their language too.
    void addModules(const std::vector<ModuleInfo>& modules);

    /// How many items were added before the modules, such as "All Bible modules".
    std::size_t generalItems() const { return generalItems_; }

    bool empty() const { return ids_.empty(); }
    std::size_t size() const { return ids_.size(); }

    const std::string& id(std::size_t row) const { return ids_[row]; }
    const std::vector<std::string>& labels() const { return labels_; }

    /// The id of the first item, or an empty text.
    std::string firstId() const { return empty() ? std::string() : ids_.front(); }

    /// The row of an item, or npos.
    std::size_t rowOf(const std::string& id) const;
    bool has(const std::string& id) const { return rowOf(id) != npos; }

    /// The label of an item, or the id itself if it isn't in the list.
    const std::string& labelOf(const std::string& id) const;

    /// The same list without these items.
    ItemList without(const std::vector<std::string>& ids) const;

    /// The rows that have all the words that were typed, in any order and at any place.
    /// Capitals and accents don't matter. The best come first: the item with that name,
    /// then those that start with the text, then words that start with it. All rows if
    /// no word was typed.
    std::vector<std::size_t> find(const std::string& typed) const;

private:
    std::vector<std::string> ids_;
    std::vector<std::string> labels_;
    std::vector<std::string> foldedLabels_;
    std::vector<std::string> foldedAlsoFound_;
    std::size_t generalItems_ = 0;
};

} // namespace verdad

#endif // VERDAD_ITEM_LIST_H
