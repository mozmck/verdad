#include "ui/FilterableChoiceWidget.h"

#include "ui/ChoicePopupUtils.h"

#include <FL/Fl.H>
#include <FL/Fl_Browser_.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Hold_Browser.H>
#include <FL/Fl_Menu_Button.H>

#include <algorithm>
#include <array>
#include <cctype>
#include <iterator>
#include <limits>
#include <numeric>
#include <string_view>
#include <utility>

namespace verdad {

class PopupListBrowser : public Fl_Hold_Browser {
public:
    PopupListBrowser(FilterableChoiceWidget* owner, int X, int Y, int W, int H)
        : Fl_Hold_Browser(X, Y, W, H)
        , owner_(owner) {}

    int rowHeight() const { return std::max(1, size() > 0 ? full_height() / size() : incr_height()); }
    int listHeight() const { return full_height(); }

    int handle(int event) override {
        // Typing has to keep going to the text box while the list is used.
        if (event == FL_FOCUS) return 0;

        if (event == FL_PUSH) {
            const bool picks = Fl::event_button() == FL_LEFT_MOUSE ||
                               Fl::event_button() == FL_MIDDLE_MOUSE;
            pressedLine_ = picks ? lineAtEvent() : 0;
        }

        const int releasedLine = event == FL_RELEASE ? lineAtEvent() : 0;
        const int handled = Fl_Hold_Browser::handle(event);

        if (event == FL_RELEASE && pressedLine_ > 0) {
            const int line = releasedLine > 0 ? value() : pressedLine_;
            pressedLine_ = 0;
            if (owner_->popupVisible()) owner_->selectPopupLine(line);
            return 1;
        }
        return handled;
    }

private:
    int lineAtEvent() {
        if (!Fl::event_inside(x(), y(), w() - scrollbarWidth(), h())) return 0;
        void* item = find_item(Fl::event_y());
        return item ? lineno(item) : 0;
    }

    int scrollbarWidth() const {
        if (!scrollbar.visible()) return 0;
        return scrollbar.w();
    }

    FilterableChoiceWidget* owner_ = nullptr;
    int pressedLine_ = 0;
};

class PopupListWindow : public Fl_Double_Window {
public:
    PopupListWindow(FilterableChoiceWidget* owner, int X, int Y, int W, int H)
        : Fl_Double_Window(X, Y, W, H)
        , owner_(owner) {
        box(FL_NO_BOX);
        clear_border();
    }

    ~PopupListWindow() override {
        if (owner_) owner_->onPopupDestroyed();
    }

private:
    FilterableChoiceWidget* owner_ = nullptr;
};

namespace {

/// With room for so many rows below the box, the list doesn't open above it. A list
/// with more items than this is shown as setLongList() gives it.
constexpr int kPopupEnoughRows = 14;
/// Left free between the list and the edge of the window or the screen.
constexpr int kPopupEdgeMargin = 12;
constexpr int kPopupMinWidth = 120;
constexpr int kPopupWidthPadding = 28;
constexpr size_t kPopupMeasuredLabels = 24;
/// The widest list, as a multiple of the size of the letters.
constexpr int kPopupMaxWidthInLetters = 64;

std::string_view trimView(std::string_view text) {
    size_t start = 0;
    while (start < text.size() &&
           std::isspace(static_cast<unsigned char>(text[start]))) {
        ++start;
    }

    size_t end = text.size();
    while (end > start &&
           std::isspace(static_cast<unsigned char>(text[end - 1]))) {
        --end;
    }

    return text.substr(start, end - start);
}

std::string normalizeMatchText(std::string_view text) {
    std::string_view trimmed = trimView(text);
    if (trimmed.empty()) return "";

    std::string lowered(trimmed.size() * 4 + 4, '\0');
    int loweredLen = fl_utf_tolower(
        reinterpret_cast<const unsigned char*>(trimmed.data()),
        static_cast<int>(trimmed.size()),
        lowered.data());
    if (loweredLen <= 0) {
        std::string fallback(trimmed);
        std::transform(fallback.begin(), fallback.end(), fallback.begin(),
                       [](unsigned char c) {
                           return static_cast<char>(std::tolower(c));
                       });
        return fallback;
    }

    lowered.resize(static_cast<size_t>(loweredLen));
    return lowered;
}

std::string browserLineLabel(const std::string& label) {
    return "@." + label;
}

/// Width of the widest label. Only the longest strings are measured, since
/// a dictionary can have tens of thousands of keys.
int widestLabel(const FilterableChoiceWidget& widget,
                const std::vector<std::string>& labels,
                const std::vector<size_t>& shown) {
    std::vector<size_t> longest;
    longest.reserve(shown.size());
    std::copy_if(shown.begin(), shown.end(), std::back_inserter(longest),
                 [](size_t item) { return item != FilterableChoiceWidget::kLineBetween; });
    const size_t count = std::min(kPopupMeasuredLabels, longest.size());
    std::partial_sort(longest.begin(),
                      longest.begin() + static_cast<std::ptrdiff_t>(count),
                      longest.end(),
                      [&](size_t a, size_t b) {
                          return labels[a].size() > labels[b].size();
                      });

    int width = 0;
    for (size_t i = 0; i < count; ++i) {
        width = std::max(width,
                         choice_popup::measureLabelWidth(
                             widget.textfont(), widget.textsize(),
                             labels[longest[i]]));
    }
    return width;
}

std::vector<FilterableChoiceWidget*>& liveWidgets() {
    static std::vector<FilterableChoiceWidget*> widgets;
    return widgets;
}

FilterableChoiceWidget*& openPopupOwner() {
    static FilterableChoiceWidget* owner = nullptr;
    return owner;
}

bool& dispatchRegistered() {
    static bool registered = false;
    return registered;
}

Fl_Event_Dispatch& previousDispatch() {
    static Fl_Event_Dispatch dispatch = nullptr;
    return dispatch;
}

} // namespace

FilterableChoiceWidget::FilterableChoiceWidget(int X, int Y, int W, int H,
                                               const char* label)
    : Fl_Input_Choice(X, Y, W, H, label) {
    input()->when(FL_WHEN_CHANGED | FL_WHEN_ENTER_KEY_ALWAYS);
    input()->callback(onInputChanged, this);
    // The arrow is a mouse target; the text box is the only Tab stop.
    menubutton()->clear_visible_focus();

    liveWidgets().push_back(this);
    registerDispatch();
}

FilterableChoiceWidget::~FilterableChoiceWidget() {
    hidePopup();
    destroyPopup();

    auto& widgets = liveWidgets();
    widgets.erase(std::remove(widgets.begin(), widgets.end(), this), widgets.end());
    unregisterDispatch();
}

int FilterableChoiceWidget::handle(int event) {
    if (event == FL_PUSH && Fl::event_button() == FL_LEFT_MOUSE) {
        if (Fl::event_inside(menubutton())) {
            if (popupVisible()) {
                finishEditing();
            } else {
                openList();
            }
            return 1;
        }

        if (Fl::event_inside(input())) {
            if (Fl::focus() != input() || !popupVisible()) {
                // The click that opens the list selects everything, so typing
                // replaces it. This group keeps the drag and release, which
                // would otherwise move the cursor and lose the selection.
                openList();
                return 1;
            }
        }
    }

    if ((event == FL_DRAG || event == FL_RELEASE) && Fl::pushed() == this) {
        return 1;
    }

    return Fl_Input_Choice::handle(event);
}

void FilterableChoiceWidget::resize(int X, int Y, int W, int H) {
    Fl_Input_Choice::resize(X, Y, W, H);
    if (popupVisible()) updatePopupGeometry();
}

std::string FilterableChoiceWidget::inputText() const {
    const char* text = Fl_Input_Choice::value();
    return text ? text : "";
}

void FilterableChoiceWidget::setItems(const std::vector<std::string>& items) {
    ownedItems_ = items;
    items_ = &ownedItems_;
    itemsChanged();
}

void FilterableChoiceWidget::setItemsView(const std::vector<std::string>* items) {
    items_ = items ? items : &ownedItems_;
    itemsChanged();
}

void FilterableChoiceWidget::itemsChanged() {
    rebuildItemIndex();
    selectedIndex_ = exactItemIndex(selectedItem_);
    if (selectedIndex_ == kNoItem) selectedItem_.clear();
    popupItems_.clear();
    if (popupVisible()) refreshPopupContents();
}

void FilterableChoiceWidget::setSelectedValue(const std::string& value) {
    selectedIndex_ = exactItemIndex(value);
    selectedItem_ = exactItemMatch(value);
    committedValue_ = value;
    filtering_ = false;
    hidePopup();
    showText(value);
}

void FilterableChoiceWidget::selectItem(size_t index) {
    const bool known = index < items().size();
    setSelectedValue(known ? std::string(items()[index]) : std::string());
    if (!known) return;
    selectedIndex_ = index;
    selectedItem_ = items()[index];
}

/// Puts a text into the box. If it is too long for the box, its beginning is seen.
void FilterableChoiceWidget::showText(const std::string& text) {
    Fl_Input_Choice::value(text.c_str());
    input()->insert_position(0);
}

std::string FilterableChoiceWidget::selectedValue() const {
    std::string exact = exactItemMatch(inputText());
    return exact.empty() ? selectedItem_ : exact;
}

std::string FilterableChoiceWidget::matchedValue(const std::string& value) const {
    return exactItemMatch(value);
}

void FilterableChoiceWidget::setNoMatchesLabel(const std::string& label) {
    noMatchesLabel_ = label;
}

void FilterableChoiceWidget::setAllowOtherText(bool allow) {
    allowOtherText_ = allow;
}

void FilterableChoiceWidget::setMaxMatches(size_t maxItems) {
    maxMatches_ = maxItems == 0 ? std::numeric_limits<size_t>::max() : maxItems;
}

void FilterableChoiceWidget::setEnsureItemsCallback(std::function<void()> callback) {
    ensureItemsCallback_ = std::move(callback);
}

void FilterableChoiceWidget::setFinder(
    std::function<std::vector<size_t>(const std::string& typed)> finder) {
    finder_ = std::move(finder);
}

void FilterableChoiceWidget::setLongList(std::function<std::vector<size_t>()> longList) {
    longList_ = std::move(longList);
}

void FilterableChoiceWidget::setCancelCallback(std::function<void()> callback) {
    cancelCallback_ = std::move(callback);
}

void FilterableChoiceWidget::setGivesFocusBack(std::function<void()> otherwise) {
    focusOtherwise_ = std::move(otherwise);
}

void FilterableChoiceWidget::openList() {
    takeInputFocus();
    selectAllText();
    showPopup();
}

const std::vector<std::string>& FilterableChoiceWidget::items() const {
    return items_ ? *items_ : ownedItems_;
}

void FilterableChoiceWidget::destroyPopup() {
    if (!popupWindow_) return;

    Fl_Widget* popup = popupWindow_;
    popupBrowser_ = nullptr;
    popupWindow_ = nullptr;
    if (popup->parent()) {
        popup->parent()->remove(*popup);
    }
    delete popup;
}

void FilterableChoiceWidget::ensureItemsLoaded() {
    if (items().empty() && ensureItemsCallback_) {
        ensureItemsCallback_();
    }
    ensureItemIndex();
}

void FilterableChoiceWidget::ensureItemIndex() {
    if (indexedItems_ == items_ && normalizedItems_.size() == items().size()) {
        return;
    }
    rebuildItemIndex();
}

void FilterableChoiceWidget::rebuildItemIndex() {
    indexedItems_ = items_;
    normalizedItems_.clear();
    exactItemIndex_.clear();

    const auto& sourceItems = items();
    normalizedItems_.reserve(sourceItems.size());
    exactItemIndex_.reserve(sourceItems.size());
    for (size_t i = 0; i < sourceItems.size(); ++i) {
        std::string normalized = normalizeMatchText(sourceItems[i]);
        normalizedItems_.push_back(normalized);
        if (!normalized.empty()) {
            exactItemIndex_.emplace(std::move(normalized), i);
        }
    }
}

size_t FilterableChoiceWidget::exactItemIndex(const std::string& value) const {
    auto* self = const_cast<FilterableChoiceWidget*>(this);
    self->ensureItemIndex();

    std::string wanted = normalizeMatchText(value);
    if (wanted.empty()) return kNoItem;

    auto it = exactItemIndex_.find(wanted);
    return it == exactItemIndex_.end() || it->second >= items().size() ? kNoItem : it->second;
}

std::string FilterableChoiceWidget::exactItemMatch(const std::string& value) const {
    const size_t index = exactItemIndex(value);
    return index == kNoItem ? std::string() : items()[index];
}

std::vector<size_t> FilterableChoiceWidget::matchingItems(
    const std::string& filter) const {
    // Best matches first: the whole name, then names that start with the
    // text, then a word that starts with it, then anything that contains it.
    std::array<std::vector<size_t>, 4> ranked;
    for (size_t i = 0; i < normalizedItems_.size(); ++i) {
        const std::string& item = normalizedItems_[i];
        size_t pos = item.find(filter);
        if (pos == std::string::npos) continue;

        size_t rank = 3;
        if (pos == 0) {
            rank = item.size() == filter.size() ? 0 : 1;
        } else {
            for (; pos != std::string::npos; pos = item.find(filter, pos + 1)) {
                const unsigned char before =
                    static_cast<unsigned char>(item[pos - 1]);
                if (before < 0x80 && !std::isalnum(before)) {
                    rank = 2;
                    break;
                }
            }
        }
        if (ranked[rank].size() < maxMatches_) ranked[rank].push_back(i);
    }

    std::vector<size_t> matches;
    for (const auto& group : ranked) {
        for (size_t index : group) {
            if (matches.size() >= maxMatches_) return matches;
            matches.push_back(index);
        }
    }
    return matches;
}

void FilterableChoiceWidget::ensurePopupCreated() {
    if (popupWindow_) return;

    Fl_Window* hostWindow = window();
    if (!hostWindow) return;

    Fl_Group* savedCurrent = Fl_Group::current();
    Fl_Group::current(hostWindow);
    popupWindow_ = new PopupListWindow(this, x(), y() + h() - 1, w(), 1);
    popupWindow_->begin();
    popupBrowser_ = new PopupListBrowser(this, 0, 0, w(), 1);
    popupBrowser_->box(FL_DOWN_BOX);
    popupBrowser_->has_scrollbar(Fl_Browser_::VERTICAL);
    // Until the list is drawn, FLTK leaves room for a bar that is never there.
    popupBrowser_->hscrollbar.hide();
    popupWindow_->resizable(popupBrowser_);
    popupWindow_->end();
    popupWindow_->hide();
    Fl_Group::current(savedCurrent);
}

void FilterableChoiceWidget::refreshPopupContents() {
    if (!popupBrowser_) return;

    ensureItemIndex();
    popupBrowser_->textfont(input()->textfont());
    popupBrowser_->textsize(input()->textsize());
    popupBrowser_->clear();

    const auto& sourceItems = items();
    const std::string filter =
        filtering_ ? normalizeMatchText(inputText()) : std::string();
    if (filter.empty()) {
        if (longList_ && sourceItems.size() > static_cast<size_t>(kPopupEnoughRows)) {
            popupItems_ = longList_();
        } else {
            popupItems_.resize(sourceItems.size());
            std::iota(popupItems_.begin(), popupItems_.end(), size_t{0});
        }
    } else {
        popupItems_ = finder_ ? finder_(inputText()) : matchingItems(filter);
    }

    if (popupItems_.empty()) {
        popupBrowser_->add(browserLineLabel(noMatchesLabel_).c_str());
        popupWidth_ = choice_popup::measureLabelWidth(textfont(), textsize(),
                                                      noMatchesLabel_);
        popupBrowser_->value(0);
        updatePopupGeometry();
        return;
    }

    int selectedLine = 0;
    for (size_t i = 0; i < popupItems_.size(); ++i) {
        if (popupItems_[i] == kLineBetween) {
            popupBrowser_->add("@-");
            continue;
        }
        const std::string& item = sourceItems[popupItems_[i]];
        popupBrowser_->add(browserLineLabel(item).c_str());
        if (selectedLine == 0 && filter.empty() && popupItems_[i] == selectedIndex_) {
            selectedLine = static_cast<int>(i) + 1;
        }
    }
    selectedLine = std::max(1, selectedLine);
    popupWidth_ = widestLabel(*this, sourceItems, popupItems_);
    popupBrowser_->value(selectedLine);
    updatePopupGeometry();
    popupBrowser_->topline(std::max(1, selectedLine - popupRows() / 2));
}

/// How many rows the open list shows at once.
int FilterableChoiceWidget::popupRows() const {
    return std::max(1, popupBrowser_->h() / popupBrowser_->rowHeight());
}

void FilterableChoiceWidget::updatePopupGeometry() {
    if (!popupWindow_ || !popupBrowser_ || !window()) return;

    const int border = Fl::box_dh(popupBrowser_->box());
    const int minPopupH = popupBrowser_->rowHeight() + border;
    int popupH = std::max(minPopupH, popupBrowser_->listHeight() + border);

    const int hostW = std::max(1, window()->w());
    const int widest = std::max(kPopupMinWidth,
                                kPopupMaxWidthInLetters * static_cast<int>(textsize()));
    const int popupW =
        std::min(std::max(w(), std::clamp(popupWidth_ + kPopupWidthPadding,
                                          kPopupMinWidth, widest)),
                 hostW);

    // The list stays in the window, and a part of that can be off the screen.
    int screenX = 0;
    int screenY = 0;
    int screenW = 0;
    int screenH = 0;
    Fl::screen_work_area(screenX, screenY, screenW, screenH,
                         window()->x_root() + x() + w() / 2, window()->y_root() + y());
    const int top = std::max(0, screenY - window()->y_root());
    const int bottom = std::min(window()->h(), screenY + screenH - window()->y_root());

    const int popupBelowY = y() + h() - 1;
    const int spaceBelow = std::max(0, bottom - kPopupEdgeMargin - popupBelowY);
    const int spaceAbove = std::max(0, y() - top - kPopupEdgeMargin);
    const int enoughH = kPopupEnoughRows * popupBrowser_->rowHeight() + border;
    const bool placeBelow =
        spaceBelow >= std::min(popupH, enoughH) || spaceBelow >= spaceAbove;
    popupH = std::max(minPopupH,
                      std::min(popupH, placeBelow ? spaceBelow : spaceAbove));
    // Whole rows only.
    popupH -= (popupH - border) % popupBrowser_->rowHeight();

    const int popupX = std::clamp(x(), 0, std::max(0, hostW - popupW));
    const int popupY = placeBelow ? popupBelowY : y() - popupH + 1;

    popupWindow_->resize(popupX, popupY, popupW, popupH);
    popupBrowser_->resize(0, 0, popupW, popupH);
}

void FilterableChoiceWidget::takeInputFocus() {
    if (Fl::focus() == input()) return;
    if (focusOtherwise_ && Fl::focus()) {
        focusBefore_ = std::make_unique<Fl_Widget_Tracker>(Fl::focus());
    }
    input()->take_focus();
}

void FilterableChoiceWidget::giveFocusBack() {
    if (!focusOtherwise_ || !ownsFocus()) return;
    Fl_Widget* before = focusBefore_ ? focusBefore_->widget() : nullptr;
    if (!before || !before->visible_r() || !before->active_r() || !before->take_focus()) {
        focusOtherwise_();
    }
}

void FilterableChoiceWidget::selectAllText() {
    // With the cursor at the beginning, a long text doesn't scroll to its end.
    input()->insert_position(0, input()->size());
    input()->redraw();
}

bool FilterableChoiceWidget::showPopup() {
    if (!window() || !visible_r() || !active_r()) return false;

    ensureItemsLoaded();
    if (items().empty()) return false;
    ensurePopupCreated();
    if (!popupWindow_) return false;
    if (openPopupOwner() && openPopupOwner() != this) {
        openPopupOwner()->finishEditing();
    }

    refreshPopupContents();
    openPopupOwner() = this;
    if (popupWindow_->parent() == window()) {
        // Last child is drawn on top.
        window()->remove(*popupWindow_);
        window()->add(*popupWindow_);
    }
    popupWindow_->show();
    takeInputFocus();
    popupWindow_->redraw();
    return true;
}

void FilterableChoiceWidget::hidePopup() {
    if (openPopupOwner() == this) {
        openPopupOwner() = nullptr;
    }
    if (popupWindow_ && popupWindow_->shown()) {
        popupWindow_->hide();
        if (window()) window()->redraw();
    }
}

void FilterableChoiceWidget::restoreCommittedText() {
    hidePopup();
    filtering_ = false;
    showText(committedValue_);
}

void FilterableChoiceWidget::cancelled() {
    if (cancelCallback_) cancelCallback_();
    giveFocusBack();
}

void FilterableChoiceWidget::finishEditing() {
    const bool wasOpen = popupVisible();
    if (filtering_) {
        const size_t exact = exactItemIndex(inputText());
        if (exact != kNoItem && items()[exact] != committedValue_) {
            commitItem(exact);
            return;
        }
    }
    restoreCommittedText();
    if (wasOpen) cancelled();
}

void FilterableChoiceWidget::onPopupDestroyed() {
    popupBrowser_ = nullptr;
    popupWindow_ = nullptr;
}

bool FilterableChoiceWidget::popupVisible() const {
    return popupWindow_ && popupWindow_->shown() && openPopupOwner() == this;
}

int FilterableChoiceWidget::popupSelectionLine() const {
    if (!popupBrowser_ || popupItems_.empty()) return 0;

    const int line = popupBrowser_->value();
    if (line <= 0 || line > static_cast<int>(popupItems_.size())) return 0;
    if (popupItems_[static_cast<size_t>(line - 1)] == kLineBetween) return 0;
    return line;
}

void FilterableChoiceWidget::movePopupSelection(int delta) {
    if (!popupBrowser_ || popupItems_.empty() || delta == 0) return;

    const int last = static_cast<int>(popupItems_.size());
    const int current = popupSelectionLine();
    int line = current <= 0 ? (delta > 0 ? 1 : last)
                            : std::clamp(current + delta, 1, last);
    // There are items before and after the line between.
    if (popupItems_[static_cast<size_t>(line - 1)] == kLineBetween) {
        line += delta > 0 ? 1 : -1;
    }
    popupBrowser_->value(line);
    popupBrowser_->make_visible(line);
    popupBrowser_->redraw();
}

void FilterableChoiceWidget::selectPopupLine(int line) {
    if (line <= 0 || line > static_cast<int>(popupItems_.size())) return;
    const size_t item = popupItems_[static_cast<size_t>(line - 1)];
    if (item != kLineBetween) commitItem(item);
}

void FilterableChoiceWidget::commitItem(size_t index) {
    const bool hadFocus = ownsFocus();
    selectItem(index);

    Fl_Widget_Tracker tracker(this);
    do_callback(FL_REASON_CHANGED);
    if (tracker.deleted()) return;

    // Leave the text selected, so typing again starts a new filter.
    if (hadFocus && ownsFocus()) selectAllText();
    giveFocusBack();
}

bool FilterableChoiceWidget::handlePopupKey(int key) {
    switch (key) {
    case FL_Escape:
        restoreCommittedText();
        selectAllText();
        cancelled();
        return true;
    case FL_Down:
        movePopupSelection(1);
        return true;
    case FL_Up:
        movePopupSelection(-1);
        return true;
    case FL_Page_Down:
        movePopupSelection(std::max(1, popupRows() - 1));
        return true;
    case FL_Page_Up:
        movePopupSelection(-std::max(1, popupRows() - 1));
        return true;
    case FL_Enter:
    case FL_KP_Enter: {
        const int line = popupSelectionLine();
        if (line > 0) {
            selectPopupLine(line);
        } else if (allowOtherText_) {
            hidePopup();
            filtering_ = false;
            committedValue_ = inputText();
            do_callback(FL_REASON_ENTER_KEY);
        }
        return true;
    }
    default:
        return false;
    }
}

bool FilterableChoiceWidget::hasPendingEdits() const {
    return inputText() != committedValue_;
}

bool FilterableChoiceWidget::ownsFocus() const {
    return Fl::focus() ==
           const_cast<FilterableChoiceWidget*>(this)->input();
}

bool FilterableChoiceWidget::popupContainsRootPoint(int rootX, int rootY) const {
    if (!popupWindow_ || !popupWindow_->shown()) return false;

    return rootX >= popupWindow_->x_root() &&
           rootX < popupWindow_->x_root() + popupWindow_->w() &&
           rootY >= popupWindow_->y_root() &&
           rootY < popupWindow_->y_root() + popupWindow_->h();
}

FilterableChoiceWidget* FilterableChoiceWidget::widgetWithFocus() {
    for (FilterableChoiceWidget* widget : liveWidgets()) {
        if (widget->ownsFocus() && widget->active_r() && widget->visible_r()) {
            return widget;
        }
    }
    return nullptr;
}

int FilterableChoiceWidget::dispatchEvent(int event, Fl_Window* window) {
    // Runs before FLTK delivers an event: a press outside the open list ends
    // editing, and list keys are taken before the text box sees them.
    if (event == FL_PUSH) {
        FilterableChoiceWidget* open = openPopupOwner();
        const int rootX = Fl::event_x_root();
        const int rootY = Fl::event_y_root();
        if (open && !choice_popup::rootPointInsideWidget(open, rootX, rootY) &&
            !open->popupContainsRootPoint(rootX, rootY)) {
            open->finishEditing();
        }
    } else if (event == FL_MOUSEWHEEL) {
        // The wheel must not move the box away from under its open list.
        if (FilterableChoiceWidget* open = openPopupOwner()) {
            const int rootX = Fl::event_x_root();
            const int rootY = Fl::event_y_root();
            if (open->popupContainsRootPoint(rootX, rootY) ||
                choice_popup::rootPointInsideWidget(open, rootX, rootY)) {
                Fl_Scrollbar& bar = open->popupBrowser_->scrollbar;
                if (bar.visible()) bar.handle(event);
                return 1;
            }
            open->finishEditing();
        }
    } else if (event == FL_KEYBOARD) {
        if (FilterableChoiceWidget* focused = widgetWithFocus()) {
            const int key = Fl::event_key();
            if (key == FL_Tab) {
                focused->finishEditing();
            } else if (focused->popupVisible()) {
                if (focused->handlePopupKey(key)) return 1;
            } else if (key == FL_Escape && focused->hasPendingEdits()) {
                focused->restoreCommittedText();
                return 1;
            } else if ((key == FL_Down || key == FL_Up) && focused->showPopup()) {
                return 1;
            }
        }
    }

    Fl_Event_Dispatch dispatch = previousDispatch();
    return dispatch ? dispatch(event, window) : Fl::handle_(event, window);
}

void FilterableChoiceWidget::registerDispatch() {
    if (dispatchRegistered()) return;
    previousDispatch() = Fl::event_dispatch();
    Fl::event_dispatch(dispatchEvent);
    dispatchRegistered() = true;
}

void FilterableChoiceWidget::unregisterDispatch() {
    if (!dispatchRegistered() || !liveWidgets().empty()) return;
    if (Fl::event_dispatch() == dispatchEvent) {
        Fl::event_dispatch(previousDispatch());
    }
    previousDispatch() = nullptr;
    dispatchRegistered() = false;
}

void FilterableChoiceWidget::onInputChanged(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<FilterableChoiceWidget*>(data);
    if (!self) return;

    const int key = Fl::event_key();
    if (Fl::event() == FL_KEYBOARD &&
        (key == FL_Enter || key == FL_KP_Enter)) {
        // Only reached with the list closed; the open list takes Enter itself.
        const size_t exact = self->exactItemIndex(self->inputText());
        if (exact != kNoItem) {
            self->commitItem(exact);
        } else if (self->allowOtherText_) {
            self->committedValue_ = self->inputText();
            self->do_callback(FL_REASON_ENTER_KEY);
        }
        return;
    }

    self->filtering_ = true;
    if (self->popupVisible()) {
        self->refreshPopupContents();
    } else if (self->ownsFocus()) {
        self->showPopup();
    }
}

} // namespace verdad
