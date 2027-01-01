#include "ui/FilterInput.h"

#include <FL/Fl.H>
#include <FL/Fl_Window.H>
#include <FL/fl_draw.H>

#include <algorithm>
#include <utility>

namespace verdad {

FilterInput::FilterInput(int X, int Y, int W, int H, std::string hint)
    : TextInput(X, Y, W, H)
    , hint_(std::move(hint)) {
    when(FL_WHEN_CHANGED);
    callback([](Fl_Widget* widget, void*) {
        auto* self = static_cast<FilterInput*>(widget);
        if (self->onChange) self->onChange();
    });
}

int FilterInput::crossX() const {
    return x() + w() - h();
}

bool FilterInput::overCross() const {
    return size() > 0 && Fl::event_inside(crossX(), y(), h(), h());
}

void FilterInput::clearText() {
    value("");
    redraw();
    if (onChange) onChange();
}

int FilterInput::handle(int event) {
    switch (event) {
    case FL_PUSH:
        if (overCross() && Fl::event_button() == FL_LEFT_MOUSE) {
            pressedCross_ = true;
            take_focus();
            return 1;
        }
        break;
    case FL_DRAG:
        if (pressedCross_) return 1;
        break;
    case FL_RELEASE:
        if (pressedCross_) {
            pressedCross_ = false;
            if (overCross()) clearText();
            return 1;
        }
        break;
    case FL_MOVE:
    case FL_ENTER:
        if (overCross() && window()) {
            window()->cursor(FL_CURSOR_DEFAULT);
            return 1;
        }
        break;
    case FL_KEYBOARD:
        switch (Fl::event_key()) {
        case FL_Escape:
            if (size() == 0) break;
            clearText();
            return 1;
        case FL_Down:
            if (!onDown) break;
            onDown();
            return 1;
        case FL_Enter:
        case FL_KP_Enter:
            if (!onEnter) break;
            onEnter();
            return 1;
        default: break;
        }
        break;
    default: break;
    }
    const int handled = TextInput::handle(event);
    // The hint and the cross depend on whether there is text.
    if (event == FL_KEYBOARD || event == FL_PASTE) redraw();
    return handled;
}

void FilterInput::draw() {
    TextInput::draw();
    if (size() > 0) {
        const int arm = std::max(3, h() / 8);
        const int X = crossX() + h() / 2;
        const int Y = y() + h() / 2;
        const int side = h() - Fl::box_dh(box()) - 2;
        fl_color(color());
        fl_rectf(crossX(), Y - side / 2, h() - Fl::box_dx(box()) - 1, side);
        fl_color(active_r() ? textcolor() : fl_inactive(textcolor()));
        fl_line_style(FL_SOLID, 2);
        fl_line(X - arm, Y - arm, X + arm, Y + arm);
        fl_line(X - arm, Y + arm, X + arm, Y - arm);
        fl_line_style(0);
        return;
    }
    const int X = x() + Fl::box_dx(box()) + 5;
    fl_push_clip(X, y(), w() - Fl::box_dw(box()) - 8, h());
    fl_font(textfont(), textsize());
    fl_color(fl_color_average(textcolor(), color(), 0.5f));
    fl_draw(hint_.c_str(), X, y(), w(), h(), FL_ALIGN_LEFT | FL_ALIGN_INSIDE, nullptr, 0);
    fl_pop_clip();
}

} // namespace verdad
