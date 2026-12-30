#ifndef VERDAD_FILTERABLE_CHOICE_WIDGET_H
#define VERDAD_FILTERABLE_CHOICE_WIDGET_H

#include "app/Translations.h"

#include <FL/Fl_Input_Choice.H>

#include <functional>
#include <limits>
#include <string>
#include <unordered_map>
#include <vector>

namespace verdad {

class PopupListWindow;
class PopupListBrowser;

/// Dropdown whose list can be narrowed by typing.
///
/// Clicking the text selects all of it and opens the whole list with the
/// current item highlighted, so the next key typed starts a new filter. The
/// list is only narrowed by text typed since it was opened. Enter or a click
/// takes an item; Escape, Tab, or a click elsewhere puts the old text back,
/// unless what was typed is the full name of an item.
class FilterableChoiceWidget : public Fl_Input_Choice {
public:
    FilterableChoiceWidget(int X, int Y, int W, int H, const char* label = nullptr);
    ~FilterableChoiceWidget() override;

    int handle(int event) override;
    void resize(int X, int Y, int W, int H) override;

    void setItems(const std::vector<std::string>& items);
    void setItemsView(const std::vector<std::string>* items);
    void setSelectedValue(const std::string& value);
    std::string selectedValue() const;
    std::string matchedValue(const std::string& value) const;

    void setNoMatchesLabel(const std::string& label);
    /// Accept typed text that is not in the list when Enter is pressed.
    void setAllowOtherText(bool allow);
    /// Limit how many matches are listed while filtering.
    void setMaxMatches(size_t maxItems);
    void setEnsureItemsCallback(std::function<void()> callback);

private:
    friend class PopupListWindow;
    friend class PopupListBrowser;

    std::vector<std::string> ownedItems_;
    const std::vector<std::string>* items_ = &ownedItems_;
    std::string selectedItem_;
    std::string committedValue_;
    std::string noMatchesLabel_ = tr("No matches");
    bool filtering_ = false; // text was typed since the last choice
    bool allowOtherText_ = false;
    size_t maxMatches_ = std::numeric_limits<size_t>::max();
    std::function<void()> ensureItemsCallback_;
    std::vector<size_t> popupItems_; // indexes into items()
    int popupWidth_ = 0;
    const std::vector<std::string>* indexedItems_ = nullptr;
    std::vector<std::string> normalizedItems_;
    std::unordered_map<std::string, size_t> exactItemIndex_;
    PopupListWindow* popupWindow_ = nullptr;
    PopupListBrowser* popupBrowser_ = nullptr;

    std::string inputText() const;
    std::string exactItemMatch(const std::string& value) const;
    const std::vector<std::string>& items() const;
    void itemsChanged();
    void destroyPopup();
    void ensureItemsLoaded();
    void ensureItemIndex();
    void rebuildItemIndex();
    std::vector<size_t> matchingItems(const std::string& filter) const;
    void ensurePopupCreated();
    void refreshPopupContents();
    void updatePopupGeometry();
    void selectAllText();
    void takeInputFocus();
    bool showPopup();
    void hidePopup();
    void restoreCommittedText();
    void finishEditing();
    void onPopupDestroyed();
    bool popupVisible() const;
    int popupSelectionLine() const;
    void movePopupSelection(int delta);
    void selectPopupLine(int line);
    void commitItem(const std::string& item);
    bool handlePopupKey(int key);
    bool hasPendingEdits() const;
    bool ownsFocus() const;
    bool popupContainsRootPoint(int rootX, int rootY) const;

    static FilterableChoiceWidget* widgetWithFocus();
    static int dispatchEvent(int event, Fl_Window* window);
    static void registerDispatch();
    static void unregisterDispatch();
    static void onInputChanged(Fl_Widget* w, void* data);
};

} // namespace verdad

#endif // VERDAD_FILTERABLE_CHOICE_WIDGET_H
