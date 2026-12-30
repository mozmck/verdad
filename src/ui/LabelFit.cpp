#include "ui/LabelFit.h"

#include <FL/Fl.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Group.H>
#include <FL/Fl_Input_.H>
#include <FL/Fl_Input_Choice.H>
#include <FL/Fl_Light_Button.H>
#include <FL/Fl_Return_Button.H>
#include <FL/Fl_Tabs.H>
#include <FL/Fl_Window.H>
#include <FL/fl_draw.H>

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <set>
#include <string>
#include <vector>

namespace verdad {
namespace {

constexpr int kEdge = 10;        // left free at the edges of a group
constexpr int kSpace = 8;        // left free between two widgets
constexpr int kLeastField = 140; // a field doesn't get shorter than this

/// One widget of a row, with the label at its left if it has one there.
struct RowItem {
    Fl_Widget* widget;
    int left;
    int right;
    int grows = 0;
    int spaceBefore = 0;  // taken from the free space at its left
    int shrinks = 0;
};

int labelWidth(const Fl_Widget& widget) {
    int width = 0;
    int height = 0;
    widget.measure_label(width, height);
    return width;
}

/// Whether it is a button with its text in it, and not one with a mark beside it.
Fl_Button* textButton(Fl_Widget* widget) {
    auto* button = dynamic_cast<Fl_Button*>(widget);
    if (!button || dynamic_cast<Fl_Light_Button*>(button)) return nullptr;
    if (!button->label() || !*button->label() || button->labeltype() != FL_NORMAL_LABEL) {
        return nullptr;
    }
    return (button->align() & ~FL_ALIGN_CLIP) == FL_ALIGN_CENTER ? button : nullptr;
}

/// What stands beside a button, from left to right. Empty if it isn't a simple row.
std::vector<RowItem> rowOf(Fl_Group& group, const Fl_Button& button) {
    std::vector<RowItem> row;
    const int middle = button.y() + button.h() / 2;
    for (int i = 0; i < group.children(); ++i) {
        Fl_Widget* other = group.child(i);
        if (other->y() > middle || other->y() + other->h() <= middle || other->w() <= 0) continue;
        // A frame around the row isn't part of it.
        if (other != &button && other->x() <= button.x() &&
            other->x() + other->w() >= button.x() + button.w()) {
            continue;
        }
        int left = other->x();
        const Fl_Align align = other->align();
        if (other->label() && (align & FL_ALIGN_LEFT) && !(align & FL_ALIGN_INSIDE)) {
            left -= labelWidth(*other) + 4;
        }
        row.push_back({other, left, other->x() + other->w()});
    }
    std::sort(row.begin(), row.end(),
              [](const RowItem& a, const RowItem& b) { return a.left < b.left; });
    for (std::size_t i = 1; i < row.size(); ++i) {
        if (row[i].left < row[i - 1].right) return {};
    }
    return row;
}

/// How much shorter a widget may get.
int spareWidth(const Fl_Widget& widget) {
    const bool field = dynamic_cast<const Fl_Input_*>(&widget) ||
                       dynamic_cast<const Fl_Input_Choice*>(&widget);
    return field ? std::max(0, widget.w() - kLeastField) : 0;
}

/// Makes room for the buttons of a row that are too narrow.
bool fitRow(const Fl_Group& group, std::vector<RowItem>& row) {
    int missing = 0;
    for (RowItem& item : row) {
        const Fl_Button* button = textButton(item.widget);
        if (!button) continue;
        // A label that nearly touches the edges is still easy to read.
        if (labelWidth(*button) + (dynamic_cast<const Fl_Return_Button*>(button) ? 28 : 6) <=
            button->w()) {
            continue;
        }
        item.grows = std::max(0, fittingWidth(*button) - button->w());
        missing += item.grows;
    }
    if (missing == 0) return false;
    const int wanted = missing;

    // The widest free space gives first, so that a row keeps to its side.
    const int groupLeft = group.as_window() ? 0 : group.x();
    int atEnd = groupLeft + group.w() - row.back().right - kEdge;
    if (atEnd >= missing) missing = 0;  // a row that starts at the left stays there
    while (missing > 0) {
        int best = std::max(0, atEnd);
        RowItem* giver = nullptr;
        bool byShrinking = false;
        for (std::size_t i = 0; i < row.size(); ++i) {
            const int before = i == 0 ? groupLeft + kEdge : row[i - 1].right + kSpace;
            const int space = row[i].left - before - row[i].spaceBefore;
            const int spare = spareWidth(*row[i].widget) - row[i].shrinks;
            if (space > best) {
                best = space;
                giver = &row[i];
                byShrinking = false;
            }
            if (spare > best) {
                best = spare;
                giver = &row[i];
                byShrinking = true;
            }
        }
        if (best <= 0) break;
        const int taken = std::min(best, missing);
        missing -= taken;
        if (!giver) {
            atEnd -= taken;
        } else {
            (byShrinking ? giver->shrinks : giver->spaceBefore) += taken;
        }
    }

    int moved = 0;
    for (RowItem& item : row) {
        moved -= item.spaceBefore;
        // Without enough room, all of them stay a bit too narrow.
        const int grows = item.grows * (wanted - missing) / wanted;
        if (missing > 0 && item.grows > 0) item.widget->align(FL_ALIGN_CENTER | FL_ALIGN_CLIP);
        Fl_Widget& widget = *item.widget;
        widget.resize(widget.x() + moved, widget.y(), widget.w() + grows - item.shrinks,
                      widget.h());
        moved += grows - item.shrinks;
    }
    return true;
}

void report(const Fl_Widget& widget, const std::string& text, int needed, int there,
            const char* unit) {
    static std::set<std::string> known;
    if (needed <= there || !known.insert(text + unit).second) return;
    const char* window = widget.window() ? widget.window()->label() : nullptr;
    std::cerr << "Doesn't fit: \"" << text << "\" needs " << needed << " and has " << there
              << unit << " in \"" << (window ? window : "") << "\"\n";
}

/// Where the space for a label at the left of a widget begins.
int leftLimit(const Fl_Widget& widget) {
    const Fl_Group* group = widget.parent();
    int limit = group->as_window() ? 0 : group->x();
    for (int i = 0; i < group->children(); ++i) {
        const Fl_Widget* other = group->child(i);
        if (other == &widget || !other->visible() || other->x() >= widget.x()) continue;
        const int middle = widget.y() + widget.h() / 2;
        if (other->y() <= middle && other->y() + other->h() > middle) {
            limit = std::max(limit, other->x() + other->w());
        }
    }
    return limit;
}

void checkLabel(Fl_Widget& widget) {
    if (!widget.label() || !*widget.label() || !widget.parent()) return;
    const Fl_Align align = widget.align();
    const std::string text = widget.label();
    int width = 0;
    int height = 0;
    if (align & FL_ALIGN_WRAP) {
        width = widget.w() - Fl::box_dw(widget.box());
        const int there = widget.h() - Fl::box_dh(widget.box());
        widget.measure_label(width, height);
        report(widget, text, height, there, " of height");
        report(widget, text, width, widget.w() - Fl::box_dw(widget.box()), " of width");
        return;
    }
    widget.measure_label(width, height);
    if (!(align & FL_ALIGN_POSITION_MASK) || (align & FL_ALIGN_INSIDE)) {
        int there = widget.w() - Fl::box_dw(widget.box());
        // The mark of a check button is as wide as the text is high.
        if (dynamic_cast<Fl_Light_Button*>(&widget)) there -= widget.labelsize() + 2;
        report(widget, text, width, there, " of width");
    } else if ((align & FL_ALIGN_LEFT) && !(align & (FL_ALIGN_TOP | FL_ALIGN_BOTTOM))) {
        report(widget, text, width, widget.x() - leftLimit(widget), " at the left");
    }
}

void checkChoice(Fl_Choice& choice) {
    const int there = choice.w() - Fl::box_dw(choice.box()) - 20;  // without the arrow
    for (int i = 0; i < choice.size() - 1; ++i) {
        const Fl_Menu_Item& item = choice.menu()[i];
        if (!item.label()) continue;
        fl_font(choice.textfont(), choice.textsize());
        report(choice, item.label(), static_cast<int>(fl_width(item.label())), there,
               " in the choice");
    }
}

void checkGroup(Fl_Group& group) {
    for (int i = 0; i < group.children(); ++i) {
        Fl_Widget& widget = *group.child(i);
        if (!widget.visible()) continue;
        if (!dynamic_cast<Fl_Tabs*>(&group)) checkLabel(widget);
        if (auto* choice = dynamic_cast<Fl_Choice*>(&widget)) {
            checkChoice(*choice);
        } else if (Fl_Group* inner = widget.as_group()) {
            checkGroup(*inner);
        }
    }
}

void check(void*) {
    for (Fl_Window* window = Fl::first_window(); window; window = Fl::next_window(window)) {
        checkGroup(*window);
    }
    Fl::repeat_timeout(0.5, check);
}

} // namespace

int fittingWidth(const Fl_Widget& widget) {
    const bool hasMark = dynamic_cast<const Fl_Return_Button*>(&widget);
    return labelWidth(widget) + (hasMark ? 36 : 16);
}

int fittingWidth(const Fl_Widget& widget, int least) {
    return std::max(least, fittingWidth(widget));
}

void shareRow(const std::vector<Fl_Button*>& buttons, int x, int y, int w, int h, int gap) {
    const int count = static_cast<int>(buttons.size());
    const int width = std::max(count, w - gap * (count - 1));
    std::vector<int> needed;
    int total = 0;
    bool same = true;
    for (const Fl_Button* button : buttons) {
        const bool hasBox = dynamic_cast<const Fl_Light_Button*>(button);
        needed.push_back(labelWidth(*button) + (hasBox ? button->labelsize() + 8 : 6));
        total += needed.back();
        same = same && needed.back() <= width / count;
    }
    for (int i = 0, before = 0; i < count; ++i) {
        const int from = same ? width * i / count : width * before / total;
        before += needed[i];
        const int to = same ? width * (i + 1) / count : width * before / total;
        buttons[i]->resize(x + from + gap * i, y, to - from, h);
        // If the pane is too narrow, a text doesn't get into the next button.
        buttons[i]->align(buttons[i]->align() | FL_ALIGN_CLIP);
    }
}

void fitButtons(Fl_Group& group) {
    std::set<const Fl_Widget*> done;
    bool changed = false;
    for (int i = 0; i < group.children(); ++i) {
        Fl_Widget* widget = group.child(i);
        if (Fl_Button* button = textButton(widget)) {
            if (done.count(button)) continue;
            std::vector<RowItem> row = rowOf(group, *button);
            for (const RowItem& item : row) done.insert(item.widget);
            changed = (!row.empty() && fitRow(group, row)) || changed;
        } else if (Fl_Group* inner = widget->as_group()) {
            fitButtons(*inner);
        }
    }
    if (changed) group.init_sizes();
}

void watchLabels() {
    if (std::getenv("VERDAD_CHECK_LABELS")) Fl::add_timeout(1.0, check);
}

} // namespace verdad
