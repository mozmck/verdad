#ifndef VERDAD_ITEM_CHOICE_H
#define VERDAD_ITEM_CHOICE_H

#include "ui/FilterableChoiceWidget.h"
#include "ui/ItemList.h"

#include <memory>
#include <string>
#include <vector>

namespace verdad {

/// A box to choose a module, a studypad, or the like from a list that gets shorter with
/// typing. At the top of a long list are the general items, such as "All Bible modules",
/// and those that were chosen last.
class ItemChoice : public FilterableChoiceWidget {
public:
    ItemChoice(int X, int Y, int W, int H);

    /// The items to choose from. Several boxes can share a list. The chosen item stays
    /// if the new list has it too.
    void setList(std::shared_ptr<const ItemList> list);
    void setList(ItemList list);
    const ItemList& list() const { return *list_; }

    /// The ids of the items that were chosen last, the latest first. The pointer has to
    /// stay good; what it points to may change.
    void setRecent(const std::vector<std::string>* ids) { recent_ = ids; }

    /// Shows an item as the chosen one, and its whole label as the tooltip. An id that
    /// isn't in the list, such as a module that was removed, is shown as it is.
    void setChosen(const std::string& id);

    /// The id of the chosen item, or an empty text.
    std::string chosen() const;

private:
    std::vector<std::size_t> longList() const;
    std::vector<std::size_t> recentRows() const;

    std::shared_ptr<const ItemList> list_ = std::make_shared<ItemList>();
    const std::vector<std::string>* recent_ = nullptr;
};

} // namespace verdad

#endif // VERDAD_ITEM_CHOICE_H
