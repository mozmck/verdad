#include "ui/WindowSizeKeeper.h"

#include "app/VerdadApp.h"

#include <FL/Fl.H>
#include <FL/Fl_Window.H>

#include <algorithm>
#include <utility>

namespace verdad {

WindowSizeKeeper::WindowSizeKeeper(Fl_Window& window, VerdadApp& app, std::string name)
    : Fl_Widget(0, 0, 0, 0)
    , app_(app)
    , name_(std::move(name)) {
    // Making a widget puts it in the group that is being filled, if any.
    if (parent() != &window) window.add(*this);

    // The screen may be smaller now than it was the last time.
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    Fl::screen_work_area(x, y, width, height);
    int leastWidth = 1;
    int leastHeight = 1;
    window.get_size_range(&leastWidth, &leastHeight, nullptr, nullptr, nullptr, nullptr,
                          nullptr);
    std::pair<int, int> size = app_.windowSize(name_);
    if (size.first <= 0) size = {window.w(), window.h()};
    const int W = std::max(leastWidth, std::min(size.first, width));
    const int H = std::max(leastHeight, std::min(size.second, height - 40));

    // In the middle of the window it belongs to. If the window manager has to
    // move it there, it gets events for another place under the mouse first.
    const Fl_Window* owner = Fl::first_window();
    int X = x + (width - W) / 2;
    int Y = y + (height - H) / 2;
    if (owner && owner != &window) {
        X = owner->x() + (owner->w() - W) / 2;
        Y = owner->y() + (owner->h() - H) / 2;
        Fl::screen_work_area(x, y, width, height, owner->x() + owner->w() / 2,
                             owner->y() + owner->h() / 2);
    }
    window.resize(std::max(x, std::min(X, x + width - W)),
                  std::max(y + 30, std::min(Y, y + height - H)), W, H);
}

int WindowSizeKeeper::handle(int event) {
    // A window tells all its widgets that it is being closed.
    if (event == FL_HIDE && window() && !window()->fullscreen_active()) {
        app_.setWindowSize(name_, window()->w(), window()->h());
    }
    return 0;
}

} // namespace verdad
