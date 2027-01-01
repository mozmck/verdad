#include "ui/ScrollBox.h"

#include <FL/Fl.H>
#include <FL/Fl_Group.H>

#include <algorithm>

namespace verdad {
namespace {

constexpr int kScrollbarSize = 14;
/// About the height of a row. An arrow of the scrollbar moves the rows by this much.
constexpr int kRowStep = 34;
/// Left free above and below a row that is scrolled into view.
constexpr int kRowMargin = 8;

} // namespace

class ScrollBox::Rows : public Fl_Group {
public:
    Rows(ScrollBox& box, int X, int Y, int W, int H)
        : Fl_Group(X, Y, W, H)
        , box_(box) {}

    int handle(int event) override {
        const int handled = Fl_Group::handle(event);
        if (handled && (event == FL_FOCUS || event == FL_KEYBOARD)) box_.showFocused();
        return handled;
    }

private:
    ScrollBox& box_;
};

ScrollBox::ScrollBox(int X, int Y, int W, int H)
    : Fl_Scroll(X, Y, W, H) {
    box(FL_DOWN_FRAME);
    type(Fl_Scroll::VERTICAL);
    scrollbar_size(kScrollbarSize);
    // The keyboard goes from row to row, not to the scrollbar.
    scrollbar.clear_visible_focus();
    scrollbar.linesize(kRowStep);

    // The room for the scrollbar stays free, so nothing moves when it appears.
    const int border = Fl::box_dx(box());
    rows_ = new Rows(*this, X + border, Y + border,
                     W - Fl::box_dw(box()) - kScrollbarSize, innerHeight());
}

void ScrollBox::endRows(int height) {
    rows_->end();
    // Only the group gets its height here. Its own resize() would move the rows.
    rows_->Fl_Widget::resize(rows_->x(), rows_->y(), rows_->w(), height);
    rows_->init_sizes();
    end();
}

int ScrollBox::innerHeight() const {
    return h() - Fl::box_dh(box());
}

void ScrollBox::resize(int X, int Y, int W, int H) {
    Fl_Scroll::resize(X, Y, W, H);
    rows_->size(W - Fl::box_dw(box()) - kScrollbarSize, rows_->h());
    // In a larger box, no empty space stays below the last row.
    const int last = std::max(0, rows_->h() - innerHeight());
    if (yposition() > last) scroll_to(xposition(), last);
}

void ScrollBox::showFocused() {
    const Fl_Widget* focused = Fl::focus();
    if (!focused || !rows_->contains(focused)) return;

    const int top = focused->y() - rows_->y() - kRowMargin;
    const int bottom = top + focused->h() + 2 * kRowMargin;
    int position = yposition();
    if (bottom > position + innerHeight()) position = bottom - innerHeight();
    if (top < position) position = top;
    position = std::clamp(position, 0, std::max(0, rows_->h() - innerHeight()));
    if (position != yposition()) scroll_to(xposition(), position);
}

} // namespace verdad
