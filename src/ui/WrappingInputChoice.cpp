#include "ui/WrappingInputChoice.h"

#include <FL/Fl.H>
#include <FL/Fl_Group.H>
#include <FL/Fl_Browser_.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Hold_Browser.H>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace verdad {

namespace {

constexpr int kPopupPadding = 4;
constexpr int kPopupGap = 4;
constexpr int kPopupScrollbarAllowance = 24;
constexpr int kPopupLinePadding = 14;
constexpr int kPopupBrowserBorder = 4;
constexpr int kPopupScreenEdgeMargin = 12;

int browserLineHeightForChoice(const WrappingInputChoice* choice) {
    if (!choice) return 20;

    return std::max(20,
                    static_cast<int>(choice->textsize()) +
                        std::max(4, Fl::menu_linespacing()) + 4);
}

int measureEntryWidth(const WrappingInputChoice* choice, const std::string& label) {
    if (!choice) return choice_popup::kPopupDefaultMinColumnW;

    return std::max(choice_popup::kPopupDefaultMinColumnW,
                    choice_popup::measureLabelWidth(choice->textfont(),
                                                    choice->textsize(),
                                                    label) +
                        kPopupScrollbarAllowance + kPopupLinePadding);
}

} // namespace

class WrappingInputChoicePopupWindow : public Fl_Double_Window {
public:
    WrappingInputChoicePopupWindow(WrappingInputChoice* owner, int X, int Y, int W, int H)
        : Fl_Double_Window(X, Y, W, H)
        , owner_(owner) {
        box(FL_UP_BOX);
        color(FL_BACKGROUND2_COLOR);
        set_menu_window();
        clear_border();
    }

    int handle(int event) override {
        if (owner_) {
            if (event == FL_PUSH &&
                !owner_->popupContainsRootPoint(Fl::event_x_root(), Fl::event_y_root())) {
                choice_popup::PopupOwner* target =
                    choice_popup::popupOwnerAtRootPoint(Fl::event_x_root(), Fl::event_y_root());
                owner_->hidePopup();
                if (target && target != owner_) {
                    if (Fl::visible_focus()) Fl::focus(target->popupAnchorWidget());
                    target->showOwnedPopup();
                } else if (target == owner_) {
                    owner_->takeOwnedFocus();
                }
                return 1;
            }

            // The popup's grab keeps focus off the column browsers, so every
            // key reaches this window first and is handled here.
            if ((event == FL_KEYBOARD || event == FL_SHORTCUT) &&
                owner_->handlePopupKey(Fl::event_key())) {
                return 1;
            }
        }

        return Fl_Double_Window::handle(event);
    }

private:
    WrappingInputChoice* owner_ = nullptr;
};

class WrappingInputChoiceColumnBrowser : public Fl_Hold_Browser {
public:
    WrappingInputChoiceColumnBrowser(WrappingInputChoice* owner,
                                     int columnIndex,
                                     int X, int Y, int W, int H)
        : Fl_Hold_Browser(X, Y, W, H)
        , owner_(owner)
        , columnIndex_(columnIndex) {
        when(FL_WHEN_RELEASE | FL_WHEN_NOT_CHANGED);
        callback(WrappingInputChoice::onPopupPicked, owner_);
        box(FL_BORDER_BOX);
        has_scrollbar(Fl_Browser_::VERTICAL);
    }

    int preferredWidgetHeight() const {
        const Fl_Boxtype borderBox = box() ? box() : FL_DOWN_BOX;
        return std::max(0, full_height()) + Fl::box_dh(borderBox);
    }

    int minimumWidgetHeight() const {
        const Fl_Boxtype borderBox = box() ? box() : FL_DOWN_BOX;
        return std::max(1, incr_height()) + Fl::box_dh(borderBox);
    }

    int heightForRows(int rows) const {
        const Fl_Boxtype borderBox = box() ? box() : FL_DOWN_BOX;
        return (std::max(1, rows) * std::max(1, incr_height())) +
               Fl::box_dh(borderBox);
    }

    int handle(int event) override {
        if (event == FL_PUSH && owner_) {
            owner_->noteColumnPressed(columnIndex_);
        }
        return Fl_Hold_Browser::handle(event);
    }

private:
    WrappingInputChoice* owner_ = nullptr;
    int columnIndex_ = 0;
};

WrappingInputChoice::WrappingInputChoice(int X, int Y, int W, int H, const char* label)
    : Fl_Input_Choice(X, Y, W, H, label) {
    choice_popup::registerPopupOwner(this);
}

WrappingInputChoice::~WrappingInputChoice() {
    hidePopup();
    destroyPopup();
    choice_popup::unregisterPopupOwner(this);
}

void WrappingInputChoice::setPopupInitialIndex(int index) {
    popupInitialIndex_ = index;
}

bool WrappingInputChoice::consumeMenuSelectionCallback() {
    const bool wasMenuSelection = menuSelectionPending_;
    menuSelectionPending_ = false;
    return wasMenuSelection;
}

int WrappingInputChoice::handle(int event) {
    const bool keyboardOpen =
        (event == FL_KEYBOARD || event == FL_SHORTCUT) &&
        Fl::focus() == menubutton() &&
        (Fl::event_key() == ' ' || Fl::event_key() == FL_Down || Fl::event_key() == FL_Up) &&
        !(Fl::event_state() & (FL_SHIFT | FL_CTRL | FL_ALT | FL_META));

    switch (event) {
    case FL_PUSH:
        if (!eventInMenuButton()) {
            if (Fl::event_button() != FL_LEFT_MOUSE ||
                !Fl::event_inside(input()) || Fl::focus() == input()) {
                break;
            }
            // First click selects the whole text, so typing replaces it. This
            // group keeps the drag and release, which would move the cursor.
            input()->take_focus();
            input()->insert_position(input()->size(), 0);
            return 1;
        }
        if (Fl::visible_focus()) Fl::focus(menubutton());
        showPopup();
        return 1;
    case FL_KEYBOARD:
    case FL_SHORTCUT:
        if (!keyboardOpen) break;
        if (Fl::visible_focus()) Fl::focus(menubutton());
        showPopup();
        return 1;
    case FL_DRAG:
    case FL_RELEASE:
        if (Fl::pushed() == this) return 1;
        break;
    default:
        break;
    }

    return Fl_Input_Choice::handle(event);
}

void WrappingInputChoice::resize(int X, int Y, int W, int H) {
    Fl_Input_Choice::resize(X, Y, W, H);
    if (popupVisible()) {
        hidePopup();
    }
}

void WrappingInputChoice::destroyPopup() {
    if (!popupWindow_) return;

    if (Fl::grab() == popupWindow_) {
        Fl::grab(nullptr);
    }
    if (choice_popup::activePopupOwner() == this) {
        choice_popup::activePopupOwner() = nullptr;
    }

    delete popupWindow_;
    popupWindow_ = nullptr;
    popupBrowsers_.clear();
    popupColumnEntries_.clear();
    popupEntries_.clear();
}

bool WrappingInputChoice::eventInMenuButton() const {
    const int ex = Fl::event_x();
    const int ey = Fl::event_y();
    return ex >= menu_x() &&
           ex < menu_x() + menu_w() &&
           ey >= menu_y() &&
           ey < menu_y() + menu_h();
}

bool WrappingInputChoice::supportsCustomPopup() const {
    Fl_Menu_Button* button = const_cast<WrappingInputChoice*>(this)->menubutton();
    if (!button || !button->menu() || button->size() <= 0) return false;

    for (int i = 0; i < button->size(); ++i) {
        const Fl_Menu_Item& item = button->menu()[i];
        if (!item.label() || !item.visible()) continue;
        if (item.submenu()) return false;
        if (item.labeltype() != FL_NORMAL_LABEL) return false;
    }

    return true;
}

bool WrappingInputChoice::buildPopup() {
    menubutton()->menu_end();
    popupEntries_.clear();

    for (int i = 0; i < menubutton()->size(); ++i) {
        const Fl_Menu_Item& item = menubutton()->menu()[i];
        if (!item.label() || !item.visible() || item.submenu()) continue;

        PopupEntry entry;
        entry.menuIndex = i;
        entry.label = choice_popup::displayLabelForMenuText(item.label());
        entry.active = item.active();
        popupEntries_.push_back(std::move(entry));
    }

    if (popupEntries_.empty()) return false;

    int anchorX = 0;
    int anchorY = 0;
    Fl_Window* top = top_window_offset(anchorX, anchorY);
    const int topRootX = top ? top->x_root() : 0;
    const int topRootY = top ? top->y_root() : 0;
    const int rootX = anchorX + topRootX;
    const int rootY = anchorY + topRootY;
    const int screenNum = window() ? window()->screen_num() : Fl::screen_num(rootX, rootY);
    int workX = 0;
    int workY = 0;
    int workW = 0;
    int workH = 0;
    Fl::screen_work_area(workX, workY, workW, workH, screenNum);

    const int popupY = rootY + h() - 1;
    const int workRight = workX + workW;
    const int workBottom = workY + workH;
    const int availableHeight = std::max(
        browserLineHeightForChoice(this) + kPopupBrowserBorder + (kPopupPadding * 2),
        workBottom - popupY - kPopupScreenEdgeMargin);
    const int availableWidth = std::max(
        w(),
        workW - (kPopupScreenEdgeMargin * 2));

    const int lineHeight = browserLineHeightForChoice(this);
    const int maxVisibleRows = std::max(
        1,
        (availableHeight - (kPopupPadding * 2) - kPopupBrowserBorder) /
            std::max(1, lineHeight));
    const int idealColumns = std::max(
        1,
        static_cast<int>(std::ceil(
            static_cast<double>(popupEntries_.size()) /
            static_cast<double>(maxVisibleRows))));

    struct Layout {
        int columnCount = 1;
        std::vector<std::vector<int>> entries;
        std::vector<int> widths;
        int visibleRows = 1;
        int popupW = 0;
    };

    Layout chosen;
    for (int columnCount = idealColumns; columnCount >= 1; --columnCount) {
        Layout attempt;
        attempt.columnCount = columnCount;
        attempt.entries.assign(static_cast<size_t>(columnCount), {});
        attempt.widths.assign(static_cast<size_t>(columnCount),
                              choice_popup::kPopupDefaultMinColumnW);

        const int baseItemsPerColumn =
            static_cast<int>(popupEntries_.size()) / columnCount;
        const int extraItems =
            static_cast<int>(popupEntries_.size()) % columnCount;
        size_t entryIndex = 0;
        int widestTotal = kPopupPadding * 2 + (kPopupGap * std::max(0, columnCount - 1));
        int maxColumnItems = 0;

        for (int column = 0; column < columnCount; ++column) {
            auto& columnEntries = attempt.entries[static_cast<size_t>(column)];
            const int targetItems = baseItemsPerColumn + (column < extraItems ? 1 : 0);
            while (entryIndex < popupEntries_.size() &&
                   static_cast<int>(columnEntries.size()) < targetItems) {
                columnEntries.push_back(static_cast<int>(entryIndex));
                const int desiredWidth =
                    measureEntryWidth(this, popupEntries_[entryIndex].label);
                attempt.widths[static_cast<size_t>(column)] = std::max(
                    attempt.widths[static_cast<size_t>(column)],
                    choice_popup::clampPopupColumnWidth(desiredWidth,
                                                        workW,
                                                        choice_popup::kPopupDefaultMinColumnW));
                ++entryIndex;
            }

            widestTotal += attempt.widths[static_cast<size_t>(column)];
            maxColumnItems = std::max(maxColumnItems,
                                      static_cast<int>(columnEntries.size()));
        }

        attempt.visibleRows = std::max(1, std::min(maxVisibleRows, maxColumnItems));
        attempt.popupW = widestTotal;

        chosen = std::move(attempt);
        if (chosen.popupW <= availableWidth) {
            break;
        }
    }

    if (chosen.popupW > availableWidth && chosen.widths.size() == 1) {
        chosen.widths[0] = std::max(1, availableWidth - (kPopupPadding * 2));
        chosen.popupW = availableWidth;
    }

    const int popupW = std::min(chosen.popupW, availableWidth);
    const int minPopupX = workX + std::min(kPopupScreenEdgeMargin, std::max(0, workW - popupW));
    const int maxPopupX = std::max(minPopupX, workRight - kPopupScreenEdgeMargin - popupW);
    const int popupX = std::clamp(rootX, minPopupX, maxPopupX);
    Fl_Group* savedCurrent = Fl_Group::current();
    Fl_Group::current(nullptr);
    popupWindow_ = new WrappingInputChoicePopupWindow(this, popupX, popupY, popupW, 1);
    popupWindow_->begin();

    popupColumnEntries_ = std::move(chosen.entries);
    popupBrowsers_.reserve(popupColumnEntries_.size());

    int columnX = kPopupPadding;
    for (size_t column = 0; column < popupColumnEntries_.size(); ++column) {
        const int columnW = chosen.widths[column];
        auto* browser = new WrappingInputChoiceColumnBrowser(
            this,
            static_cast<int>(column),
            columnX,
            kPopupPadding,
            columnW,
            1);
        browser->textfont(textfont());
        browser->textsize(textsize());
        browser->selection_color(selection_color());

        for (int entryIndex : popupColumnEntries_[column]) {
            browser->add(popupEntries_[static_cast<size_t>(entryIndex)].label.c_str());
        }

        const int line = selectedLineForColumn(static_cast<int>(column));
        if (line > 0 && line <= browser->size()) {
            browser->value(line);
        }

        popupBrowsers_.push_back(browser);
        columnX += columnW + kPopupGap;
    }

    int desiredBodyH = 0;
    int minimumBodyH = 0;
    for (auto* browser : popupBrowsers_) {
        auto* popupBrowser = static_cast<WrappingInputChoiceColumnBrowser*>(browser);
        if (!popupBrowser) continue;

        const int visibleBodyH =
            chosen.visibleRows >= popupBrowser->size()
                ? popupBrowser->preferredWidgetHeight()
                : popupBrowser->heightForRows(chosen.visibleRows);
        desiredBodyH = std::max(desiredBodyH, visibleBodyH);
        minimumBodyH = std::max(minimumBodyH, popupBrowser->minimumWidgetHeight());
    }

    const int desiredPopupH = (kPopupPadding * 2) + std::max(desiredBodyH, minimumBodyH);
    const int minimumPopupH = (kPopupPadding * 2) + minimumBodyH;
    int popupH = desiredPopupH;
    if (availableHeight > 0) {
        popupH = std::min(popupH, availableHeight);
    }
    popupH = std::max(minimumPopupH, popupH);
    const int bodyH = std::max(minimumBodyH, popupH - (kPopupPadding * 2));

    popupWindow_->resize(popupX, popupY, popupW, popupH);
    for (size_t i = 0; i < popupBrowsers_.size(); ++i) {
        auto* browser = popupBrowsers_[i];
        if (!browser) continue;
        browser->resize(browser->x(), kPopupPadding, browser->w(), bodyH);
        choice_popup::positionBrowserForOpen(browser, selectedLineForColumn(static_cast<int>(i)));
    }

    popupWindow_->end();
    popupWindow_->hide();
    Fl_Group::current(savedCurrent);
    return true;
}

bool WrappingInputChoice::showPopup() {
    if (!window() || !visible_r() || !active_r() || !supportsCustomPopup()) {
        return false;
    }

    if (choice_popup::activePopupOwner() &&
        choice_popup::activePopupOwner() != this) {
        choice_popup::activePopupOwner()->hideOwnedPopup();
    }

    destroyPopup();
    if (!buildPopup() || !popupWindow_ || popupBrowsers_.empty()) {
        destroyPopup();
        return false;
    }

    choice_popup::activePopupOwner() = this;
    // Grab before show so FLTK maps the popup like a menu, not a normal window.
    Fl::grab(popupWindow_);
    popupWindow_->show();
    // buildPopup() already scrolled each column to its selection; scrolling
    // again before the first draw would use stale scrollbar layout.
    focusColumn(currentPopupColumn(), 0, false);
    popupWindow_->redraw();
    redraw();
    return true;
}

void WrappingInputChoice::hidePopup() {
    if (Fl::grab() == popupWindow_) {
        Fl::grab(nullptr);
    }
    if (choice_popup::activePopupOwner() == this) {
        choice_popup::activePopupOwner() = nullptr;
    }
    if (popupWindow_ && popupWindow_->shown()) {
        popupWindow_->hide();
        redraw();
    }
}

bool WrappingInputChoice::popupVisible() const {
    return popupWindow_ && popupWindow_->shown() &&
           choice_popup::activePopupOwner() == this;
}

bool WrappingInputChoice::popupContainsRootPoint(int rootX, int rootY) const {
    if (!popupWindow_ || !popupWindow_->shown()) return false;

    return rootX >= popupWindow_->x_root() &&
           rootX < popupWindow_->x_root() + popupWindow_->w() &&
           rootY >= popupWindow_->y_root() &&
           rootY < popupWindow_->y_root() + popupWindow_->h();
}

int WrappingInputChoice::selectedMenuIndex() const {
    Fl_Menu_Button* button = const_cast<WrappingInputChoice*>(this)->menubutton();
    if (popupInitialIndex_ >= 0 && button && popupInitialIndex_ < button->size()) {
        return popupInitialIndex_;
    }
    return button ? button->value() : -1;
}

int WrappingInputChoice::currentPopupColumn() const {
    const int currentIndex = selectedMenuIndex();
    if (currentIndex < 0) return 0;

    for (size_t column = 0; column < popupColumnEntries_.size(); ++column) {
        const auto& entries = popupColumnEntries_[column];
        auto it = std::find_if(entries.begin(), entries.end(),
                               [&](int entryIndex) {
                                   return popupEntries_[static_cast<size_t>(entryIndex)].menuIndex ==
                                          currentIndex;
                               });
        if (it != entries.end()) {
            return static_cast<int>(column);
        }
    }

    return 0;
}

int WrappingInputChoice::selectedLineForColumn(int columnIndex) const {
    if (columnIndex < 0 ||
        columnIndex >= static_cast<int>(popupColumnEntries_.size())) {
        return 0;
    }

    const int currentIndex = selectedMenuIndex();
    if (currentIndex < 0) {
        return popupColumnEntries_[static_cast<size_t>(columnIndex)].empty() ? 0 : 1;
    }

    const auto& entries = popupColumnEntries_[static_cast<size_t>(columnIndex)];
    for (size_t line = 0; line < entries.size(); ++line) {
        if (popupEntries_[static_cast<size_t>(entries[line])].menuIndex == currentIndex) {
            return static_cast<int>(line) + 1;
        }
    }

    return entries.empty() ? 0 : 1;
}

void WrappingInputChoice::focusColumn(int columnIndex, int preferredLine, bool reveal) {
    if (!popupVisible() || popupBrowsers_.empty()) return;

    columnIndex = std::clamp(columnIndex, 0, static_cast<int>(popupBrowsers_.size()) - 1);
    Fl_Hold_Browser* target = popupBrowsers_[static_cast<size_t>(columnIndex)];
    if (!target) return;

    int line = preferredLine;
    if (line <= 0) {
        line = selectedLineForColumn(columnIndex);
    }
    if (line <= 0) {
        line = 1;
    }
    line = std::clamp(line, 1, std::max(1, target->size()));

    for (size_t i = 0; i < popupBrowsers_.size(); ++i) {
        if (static_cast<int>(i) != columnIndex && popupBrowsers_[i]) {
            popupBrowsers_[i]->deselect();
        }
    }

    activeColumn_ = columnIndex;
    target->value(line);
    if (reveal) choice_popup::revealBrowserLine(target, line);
}

void WrappingInputChoice::noteColumnPressed(int columnIndex) {
    if (columnIndex < 0 || columnIndex >= static_cast<int>(popupBrowsers_.size())) return;

    activeColumn_ = columnIndex;
    for (size_t i = 0; i < popupBrowsers_.size(); ++i) {
        if (static_cast<int>(i) != columnIndex && popupBrowsers_[i]) {
            popupBrowsers_[i]->deselect();
        }
    }
}

bool WrappingInputChoice::handlePopupKey(int key) {
    if (!popupVisible() || popupBrowsers_.empty()) return false;

    const bool columnValid =
        activeColumn_ >= 0 && activeColumn_ < static_cast<int>(popupBrowsers_.size());
    Fl_Hold_Browser* active =
        columnValid ? popupBrowsers_[static_cast<size_t>(activeColumn_)] : nullptr;

    switch (key) {
    case FL_Enter:
    case FL_KP_Enter:
        if (active) selectBrowserLine(active, active->value());
        return true;
    case FL_Escape:
    case FL_Tab:
        hidePopup();
        takeOwnedFocus();
        return true;
    default:
        break;
    }

    int column = activeColumn_;
    int line = active ? active->value() : 0;
    if (!choice_popup::stepPopupCursor(popupBrowsers_, key, column, line)) {
        return false;
    }
    if (column >= 0) focusColumn(column, line);
    return true;
}

void WrappingInputChoice::selectBrowserLine(Fl_Hold_Browser* browser, int line) {
    const int columnIndex = columnIndexForBrowser(browser);
    if (columnIndex < 0 || line <= 0 ||
        columnIndex >= static_cast<int>(popupColumnEntries_.size())) {
        return;
    }

    const auto& entries = popupColumnEntries_[static_cast<size_t>(columnIndex)];
    if (line > static_cast<int>(entries.size())) return;

    const PopupEntry& entry =
        popupEntries_[static_cast<size_t>(entries[static_cast<size_t>(line - 1)])];
    if (!entry.active || !menubutton() || !menubutton()->menu() ||
        entry.menuIndex < 0 || entry.menuIndex >= menubutton()->size()) {
        return;
    }

    const Fl_Menu_Item* item = &menubutton()->menu()[entry.menuIndex];
    popupInitialIndex_ = entry.menuIndex;
    hidePopup();

    menubutton()->picked(item);
    const char* menuText = menubutton()->text();
    const char* currentText = value();
    if (!menuText) menuText = "";
    if (!currentText) currentText = "";

    if (std::strcmp(currentText, menuText) == 0) {
        Fl_Widget::clear_changed();
        menuSelectionPending_ = false;
        if (when() & FL_WHEN_NOT_CHANGED) {
            do_callback(FL_REASON_RESELECTED);
        }
        return;
    }

    menuSelectionPending_ = true;
    value(menuText);
    input()->set_changed();
    Fl_Widget::set_changed();
    if (when() & (FL_WHEN_CHANGED | FL_WHEN_RELEASE)) {
        do_callback(FL_REASON_CHANGED);
    }
}

int WrappingInputChoice::columnIndexForBrowser(const Fl_Hold_Browser* browser) const {
    for (size_t i = 0; i < popupBrowsers_.size(); ++i) {
        if (popupBrowsers_[i] == browser) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void WrappingInputChoice::onPopupPicked(Fl_Widget* widget, void* data) {
    auto* self = static_cast<WrappingInputChoice*>(data);
    auto* browser = static_cast<Fl_Hold_Browser*>(widget);
    if (!self || !browser) return;

    self->selectBrowserLine(browser, browser->value());
}

Fl_Widget* WrappingInputChoice::popupAnchorWidget() const {
    return const_cast<WrappingInputChoice*>(this);
}

void WrappingInputChoice::showOwnedPopup() {
    showPopup();
}

void WrappingInputChoice::hideOwnedPopup() {
    hidePopup();
}

bool WrappingInputChoice::popupIsVisible() const {
    return popupVisible();
}

void WrappingInputChoice::takeOwnedFocus() {
    if (Fl::visible_focus()) Fl::focus(menubutton());
}

} // namespace verdad
