#ifndef VERDAD_FILTERABLE_CHOICE_WIDGET_H
#define VERDAD_FILTERABLE_CHOICE_WIDGET_H

#include "app/Translations.h"

#include <FL/Fl_Input_Choice.H>

#include <functional>
#include <limits>
#include <memory>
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
    static constexpr size_t kNoItem = static_cast<size_t>(-1);
    /// In the result of the function of setLongList(): a line between two items.
    static constexpr size_t kLineBetween = static_cast<size_t>(-2);

    FilterableChoiceWidget(int X, int Y, int W, int H, const char* label = nullptr);
    ~FilterableChoiceWidget() override;

    int handle(int event) override;
    void resize(int X, int Y, int W, int H) override;

    void setItems(const std::vector<std::string>& items);
    void setItemsView(const std::vector<std::string>* items);
    void setSelectedValue(const std::string& value);
    std::string selectedValue() const;
    /// The same by the place in the list, for items that can have the same text. With
    /// kNoItem the box is emptied.
    void selectItem(size_t index);
    size_t selectedIndex() const { return selectedIndex_; }
    std::string matchedValue(const std::string& value) const;

    void setNoMatchesLabel(const std::string& label);
    /// Accept typed text that is not in the list when Enter is pressed.
    void setAllowOtherText(bool allow);
    /// Limit how many matches are listed while filtering.
    void setMaxMatches(size_t maxItems);
    void setEnsureItemsCallback(std::function<void()> callback);

    /// Finds the items for the typed text, best ones first, instead of those that have
    /// it somewhere in them. It gets the text as it was typed.
    void setFinder(std::function<std::vector<size_t>(const std::string& typed)> finder);
    /// Gives the items of the whole list as they are shown if it is long, for example with
    /// those used last at the top too. It is asked each time the list opens.
    void setLongList(std::function<std::vector<size_t>()> longList);
    /// Called when the open list closes and nothing was chosen.
    void setCancelCallback(std::function<void()> callback);
    /// Lets what had the keyboard focus before have it again when the list closes, as
    /// with a menu. The function is called if that is hidden or gone.
    void setGivesFocusBack(std::function<void()> otherwise);

    /// Takes the keyboard focus and opens the whole list.
    void openList();
    /// Whether what is typed goes to this box.
    bool ownsFocus() const;

private:
    friend class PopupListWindow;
    friend class PopupListBrowser;

    std::vector<std::string> ownedItems_;
    const std::vector<std::string>* items_ = &ownedItems_;
    size_t selectedIndex_ = kNoItem;
    std::string selectedItem_; // its text
    std::string committedValue_;
    std::string noMatchesLabel_ = tr("No matches");
    bool filtering_ = false; // text was typed since the last choice
    bool allowOtherText_ = false;
    size_t maxMatches_ = std::numeric_limits<size_t>::max();
    std::function<void()> ensureItemsCallback_;
    std::function<std::vector<size_t>(const std::string&)> finder_;
    std::function<std::vector<size_t>()> longList_;
    std::function<void()> cancelCallback_;
    std::function<void()> focusOtherwise_;
    std::unique_ptr<Fl_Widget_Tracker> focusBefore_;
    std::vector<size_t> popupItems_; // indexes into items(), or kLineBetween
    int popupWidth_ = 0;
    const std::vector<std::string>* indexedItems_ = nullptr;
    std::vector<std::string> normalizedItems_;
    std::unordered_map<std::string, size_t> exactItemIndex_;
    PopupListWindow* popupWindow_ = nullptr;
    PopupListBrowser* popupBrowser_ = nullptr;

    std::string inputText() const;
    size_t exactItemIndex(const std::string& value) const;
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
    int popupRows() const;
    void selectAllText();
    void takeInputFocus();
    void giveFocusBack();
    bool showPopup();
    void hidePopup();
    void showText(const std::string& text);
    void restoreCommittedText();
    void cancelled();
    void finishEditing();
    void onPopupDestroyed();
    bool popupVisible() const;
    int popupSelectionLine() const;
    void movePopupSelection(int delta);
    void selectPopupLine(int line);
    void commitItem(size_t index);
    bool handlePopupKey(int key);
    bool hasPendingEdits() const;
    bool popupContainsRootPoint(int rootX, int rootY) const;

    static FilterableChoiceWidget* widgetWithFocus();
    static int dispatchEvent(int event, Fl_Window* window);
    static void registerDispatch();
    static void unregisterDispatch();
    static void onInputChanged(Fl_Widget* w, void* data);
};

} // namespace verdad

#endif // VERDAD_FILTERABLE_CHOICE_WIDGET_H
