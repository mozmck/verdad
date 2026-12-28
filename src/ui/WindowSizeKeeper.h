#ifndef VERDAD_WINDOW_SIZE_KEEPER_H
#define VERDAD_WINDOW_SIZE_KEEPER_H

#include <FL/Fl_Widget.H>

#include <string>

namespace verdad {

class VerdadApp;

/// Lets a window open at the size that the user gave it the last time. Make
/// one with `new` when the window is finished and not shown yet; the window
/// owns it. It takes no room.
class WindowSizeKeeper : public Fl_Widget {
public:
    /// `name` is the window's name in the preferences.
    WindowSizeKeeper(Fl_Window& window, VerdadApp& app, std::string name);

    int handle(int event) override;

protected:
    void draw() override {}

private:
    VerdadApp& app_;
    std::string name_;
};

} // namespace verdad

#endif // VERDAD_WINDOW_SIZE_KEEPER_H
