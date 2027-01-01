#include "ui/WheelSpeed.h"

#include <FL/Fl.H>
#include <FL/Fl_Browser_.H>
#include <FL/Fl_Scroll.H>
#include <FL/Fl_Scrollbar.H>
#include <FL/Fl_Table.H>
#include <FL/Fl_Tree.H>
#include <FL/Fl_Window.H>

#include <algorithm>

namespace verdad {
namespace {

#ifdef __APPLE__
// FLTK makes at least one whole step of every small movement on a trackpad or a Mac
// mouse, and sends many of them.
constexpr int kRowsPerStep = 1;
#else
constexpr int kRowsPerStep = 3;
#endif

/// The scrollbar for moving up and down that a group shows, if any.
Fl_Scrollbar* verticalBar(const Fl_Group& group) {
    for (int i = 0; i < group.children(); ++i) {
        auto* bar = dynamic_cast<Fl_Scrollbar*>(group.child(i));
        if (bar && bar->visible() && !(bar->type() & FL_HORIZONTAL)) return bar;
    }
    return nullptr;
}

/// The height of a row, or 0 if the group has no rows.
int rowHeight(Fl_Group& group, const Fl_Scrollbar& bar) {
    if (auto* table = dynamic_cast<Fl_Table*>(&group)) {
        const int row = table->top_row();
        return row >= 0 && row < table->rows() ? table->row_height(row) : 0;
    }
    if (auto* tree = dynamic_cast<Fl_Tree*>(&group)) {
        const Fl_Tree_Item* item = tree->first_visible_item();
        return item ? item->h() : 0;
    }
    // A browser gives its scrollbar the height of a row, and so do our boxes.
    if (dynamic_cast<Fl_Browser_*>(&group) || dynamic_cast<Fl_Scroll*>(&group)) {
        return bar.linesize();
    }
    return 0;
}

/// The scrollbar of the innermost group with rows at a place in `group`.
Fl_Scrollbar* barAt(Fl_Group& group, int x, int y) {
    for (int i = group.children(); i-- > 0;) {
        Fl_Widget* child = group.child(i);
        Fl_Group* inner = child->as_group();
        if (!inner || !child->visible() || x < child->x() || x >= child->x() + child->w() ||
            y < child->y() || y >= child->y() + child->h()) {
            continue;
        }
        // Places in a window count from its own corner.
        const bool isWindow = child->as_window() != nullptr;
        if (Fl_Scrollbar* bar = barAt(*inner, isWindow ? x - child->x() : x,
                                      isWindow ? y - child->y() : y)) {
            return bar;
        }
    }
    Fl_Scrollbar* bar = verticalBar(group);
    return bar && rowHeight(group, *bar) > 0 ? bar : nullptr;
}

/// Gives a scrollbar the longer step for as long as this exists.
class LongerStep {
public:
    explicit LongerStep(Fl_Scrollbar* bar)
        : bar_(bar)
        , tracker_(bar)
        , before_(bar ? bar->linesize() : 0) {
        if (!bar || !bar->parent()) return;
        const int row = rowHeight(*bar->parent(), *bar);
        if (row > 0) bar->linesize(wheelDistance(row, bar->h()));
    }
    ~LongerStep() {
        if (bar_ && tracker_.exists()) bar_->linesize(before_);
    }
    LongerStep(const LongerStep&) = delete;
    LongerStep& operator=(const LongerStep&) = delete;

private:
    Fl_Scrollbar* bar_;
    Fl_Widget_Tracker tracker_;
    int before_;
};

Fl_Event_Dispatch nextDispatch = nullptr;

int dispatchEvent(int event, Fl_Window* window) {
    const bool scrolls = event == FL_MOUSEWHEEL && window && Fl::event_dy() != 0;
    LongerStep step(scrolls ? barAt(*window, Fl::event_x(), Fl::event_y()) : nullptr);
    return nextDispatch ? nextDispatch(event, window) : Fl::handle_(event, window);
}

} // namespace

void speedUpWheel() {
    if (Fl::event_dispatch() == dispatchEvent) return;
    nextDispatch = Fl::event_dispatch();
    Fl::event_dispatch(dispatchEvent);
}

int wheelDistance(int rowHeight, int visibleHeight) {
    return std::max(rowHeight, std::min(kRowsPerStep * rowHeight, visibleHeight / 2));
}

void scrollWithWheel(Fl_Scrollbar& bar) {
    if (!bar.visible()) return;
    LongerStep step(&bar);
    bar.handle(FL_MOUSEWHEEL);
}

} // namespace verdad
