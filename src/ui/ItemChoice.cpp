#include "ui/ItemChoice.h"

#include <algorithm>
#include <numeric>
#include <utility>

namespace verdad {

ItemChoice::ItemChoice(int X, int Y, int W, int H) : FilterableChoiceWidget(X, Y, W, H) {
    setFinder([this](const std::string& typed) { return list_->find(typed); });
    setLongList([this] { return longList(); });
}

void ItemChoice::setList(std::shared_ptr<const ItemList> list) {
    const bool hadChosen = selectedIndex() != kNoItem;
    const std::string id = chosen();
    // The old list is in use until the new one is set.
    const std::shared_ptr<const ItemList> old = std::exchange(list_, std::move(list));
    setItemsView(&list_->labels());
    if (hadChosen) selectItem(list_->rowOf(id));
}

void ItemChoice::setList(ItemList list) {
    setList(std::make_shared<const ItemList>(std::move(list)));
}

void ItemChoice::setChosen(const std::string& id) {
    const std::size_t row = list_->rowOf(id);
    if (row == ItemList::npos) setSelectedValue(id);
    else selectItem(row);
    const std::string& label = list_->labelOf(id);
    copy_tooltip(label.empty() ? nullptr : label.c_str());
}

std::string ItemChoice::chosen() const {
    const std::size_t row = selectedIndex();
    return row < list_->size() ? list_->id(row) : std::string();
}

/// The rows in the order of the open list.
std::vector<std::size_t> ItemChoice::longList() const {
    const std::size_t general = list_->generalItems();
    std::vector<std::size_t> rows(general);
    std::iota(rows.begin(), rows.end(), std::size_t{0});
    const std::vector<std::size_t> recent = recentRows();
    rows.insert(rows.end(), recent.begin(), recent.end());
    if (!rows.empty()) rows.push_back(kLineBetween);
    for (std::size_t row = general; row < list_->size(); ++row) rows.push_back(row);
    return rows;
}

/// The rows that were chosen last, and the current one.
std::vector<std::size_t> ItemChoice::recentRows() const {
    const std::size_t general = list_->generalItems();
    std::vector<std::size_t> rows;
    if (recent_) {
        for (const std::string& id : *recent_) {
            const std::size_t row = list_->rowOf(id);
            if (row != ItemList::npos && row >= general) rows.push_back(row);
        }
    }

    const std::size_t current = selectedIndex();
    if (current == kNoItem || current < general) return rows;
    const auto found = std::find(rows.begin(), rows.end(), current);
    // Without another item to go to, the list opens at the place of the current one.
    if (general == 0 && rows.size() == (found == rows.end() ? 0u : 1u)) return {};
    if (found == rows.end()) rows.insert(rows.begin(), current);
    return rows;
}

} // namespace verdad
