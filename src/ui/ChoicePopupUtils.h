#ifndef VERDAD_CHOICE_POPUP_UTILS_H
#define VERDAD_CHOICE_POPUP_UTILS_H

#include <FL/Fl_Hold_Browser.H>
#include <FL/Fl_Window.H>
#include <FL/fl_draw.H>

#include <algorithm>
#include <string>
#include <vector>
#include <utility>

namespace verdad::choice_popup {

class PopupOwner {
public:
    virtual ~PopupOwner() = default;

    virtual Fl_Widget* popupAnchorWidget() const = 0;
    virtual void showOwnedPopup() = 0;
    virtual void hideOwnedPopup() = 0;
    virtual bool popupIsVisible() const = 0;
    virtual void takeOwnedFocus() = 0;
};

inline constexpr int kPopupDefaultMinColumnW = 90;
inline constexpr int kPopupDefaultMaxColumnW = 450;
inline constexpr int kPopupDefaultMinCappedColumnW = 240;

inline std::vector<PopupOwner*>& popupOwners() {
    static std::vector<PopupOwner*> owners;
    return owners;
}

inline PopupOwner*& activePopupOwner() {
    static PopupOwner* owner = nullptr;
    return owner;
}

inline void registerPopupOwner(PopupOwner* owner) {
    if (!owner) return;
    popupOwners().push_back(owner);
}

inline void unregisterPopupOwner(PopupOwner* owner) {
    if (!owner) return;

    auto& owners = popupOwners();
    owners.erase(std::remove(owners.begin(), owners.end(), owner), owners.end());
    if (activePopupOwner() == owner) {
        activePopupOwner() = nullptr;
    }
}

inline std::pair<int, int> rootPosition(const Fl_Widget* widget) {
    if (!widget) return {0, 0};

    int rootX = 0;
    int rootY = 0;
    Fl_Window* top = widget->top_window_offset(rootX, rootY);
    if (top) {
        rootX += top->x_root();
        rootY += top->y_root();
    }
    return {rootX, rootY};
}

inline bool rootPointInsideWidget(const Fl_Widget* widget, int rootX, int rootY) {
    if (!widget || !widget->visible_r()) return false;

    const auto [widgetX, widgetY] = rootPosition(widget);
    return rootX >= widgetX &&
           rootX < widgetX + widget->w() &&
           rootY >= widgetY &&
           rootY < widgetY + widget->h();
}

inline PopupOwner* popupOwnerAtRootPoint(int rootX, int rootY) {
    auto& owners = popupOwners();
    for (auto it = owners.rbegin(); it != owners.rend(); ++it) {
        PopupOwner* owner = *it;
        if (!owner) continue;

        Fl_Widget* anchor = owner->popupAnchorWidget();
        if (!anchor || !anchor->active_r() || !anchor->visible_r()) continue;
        if (rootPointInsideWidget(anchor, rootX, rootY)) {
            return owner;
        }
    }
    return nullptr;
}

inline std::string displayLabelForMenuText(const char* text) {
    if (!text) return "";

    std::string label;
    label.reserve(std::char_traits<char>::length(text));

    bool escaped = false;
    for (const char* p = text; *p; ++p) {
        const char c = *p;
        if (escaped) {
            label.push_back(c);
            escaped = false;
            continue;
        }

        if (c == '\\') {
            escaped = true;
            continue;
        }

        if (c == '&') {
            if (p[1] == '&') {
                label.push_back('&');
                ++p;
            }
            continue;
        }

        label.push_back(c);
    }

    if (escaped) {
        label.push_back('\\');
    }

    return label;
}

inline int measureLabelWidth(Fl_Font font, Fl_Fontsize size, const std::string& label) {
    fl_font(font, size);
    int width = 0;
    int height = 0;
    fl_measure(label.c_str(), width, height, 0);
    return width;
}

inline int maxColumnWidthForWorkArea(int workW) {
    return std::clamp(workW / 3,
                      kPopupDefaultMinCappedColumnW,
                      kPopupDefaultMaxColumnW);
}

inline int clampPopupColumnWidth(int desiredWidth, int workW, int minWidth) {
    return std::clamp(desiredWidth,
                      minWidth,
                      std::max(minWidth, maxColumnWidthForWorkArea(workW)));
}

inline void positionBrowserForOpen(Fl_Hold_Browser* browser, int selectedLine) {
    if (!browser || browser->size() <= 0) return;

    browser->topline(1);

    if (selectedLine <= 0) return;

    selectedLine = std::clamp(selectedLine, 1, browser->size());
    if (!browser->displayed(browser->size())) {
        browser->middleline(selectedLine);
    }
}

/// Scroll just enough to show a line, so stepping through a long column
/// doesn't re-center it on every key press.
inline void revealBrowserLine(Fl_Hold_Browser* browser, int line) {
    if (!browser || line <= 0 || line > browser->size()) return;
    browser->make_visible(line);
}

/// Move a keyboard cursor through popup columns that are filled top to
/// bottom, then left to right. Up/Down continue into the neighboring column
/// at either end of a column; Left/Right switch columns and keep the row
/// where they can. Empty or inactive columns are skipped. Returns false for
/// keys that are not cursor keys.
inline bool stepPopupCursor(const std::vector<Fl_Hold_Browser*>& columns,
                            int key,
                            int& column,
                            int& line) {
    if (key != FL_Up && key != FL_Down && key != FL_Left && key != FL_Right &&
        key != FL_Home && key != FL_End) {
        return false;
    }

    const int count = static_cast<int>(columns.size());
    auto usable = [&](int index) {
        if (index < 0 || index >= count) return false;
        const Fl_Hold_Browser* browser = columns[static_cast<size_t>(index)];
        return browser && browser->size() > 0 && browser->active_r();
    };
    auto firstUsable = [&](int from, int step) {
        for (int index = from; index >= 0 && index < count; index += step) {
            if (usable(index)) return index;
        }
        return -1;
    };
    auto columnSize = [&](int index) {
        return columns[static_cast<size_t>(index)]->size();
    };

    if (!usable(column)) {
        column = firstUsable(0, 1);
        line = 0;
        if (column < 0) return true;
    }
    line = std::clamp(line, 1, columnSize(column));

    switch (key) {
    case FL_Up:
        if (line > 1) {
            --line;
        } else if (int previous = firstUsable(column - 1, -1); previous >= 0) {
            column = previous;
            line = columnSize(previous);
        }
        break;
    case FL_Down:
        if (line < columnSize(column)) {
            ++line;
        } else if (int next = firstUsable(column + 1, 1); next >= 0) {
            column = next;
            line = 1;
        }
        break;
    case FL_Left:
    case FL_Right: {
        const int step = (key == FL_Left) ? -1 : 1;
        if (int target = firstUsable(column + step, step); target >= 0) {
            column = target;
            line = std::min(line, columnSize(target));
        }
        break;
    }
    case FL_Home:
        column = firstUsable(0, 1);
        line = 1;
        break;
    case FL_End:
        column = firstUsable(count - 1, -1);
        line = columnSize(column);
        break;
    default:
        break;
    }

    return true;
}

} // namespace verdad::choice_popup

#endif // VERDAD_CHOICE_POPUP_UTILS_H
