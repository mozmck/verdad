#include "ui/MacMouseTracking.h"

#include "app/PerfTrace.h"

// Before Cocoa, which can define a macro with the name of Fl::check().
#include <FL/Fl.H>
#include <FL/Fl_Window.H>
#include <FL/platform.H>

#import <Cocoa/Cocoa.h>

namespace verdad {

namespace {

/// Whether the mouse is in the contents of a window and no other window is in between.
bool mouseIsIn(NSWindow* window) {
    if (!window || ![window isVisible]) return false;
    if (!NSPointInRect([window mouseLocationOutsideOfEventStream],
                       [[window contentView] frame])) {
        return false;
    }
    return [NSWindow windowNumberAtPoint:[NSEvent mouseLocation]
               belowWindowWithWindowNumber:0] == [window windowNumber];
}

/// Sees every event before FLTK does. FLTK ignores the event if this returns 1.
int checkEvent(void* systemEvent, void* /*data*/) {
    NSEvent* event = static_cast<NSEvent*>(systemEvent);
    const NSEventType type = [event type];
    if (type != NSEventTypeMouseMoved && type != NSEventTypeMouseExited) return 0;
    // While a menu or popup is open, it gets all events.
    if (Fl::grab()) return 0;

    Fl_Window* window = fl_find((FLWindow*)[event window]);
    if (!window) return 0;

    if (type == NSEventTypeMouseExited) {
        // The buttons of the title bar have tracking areas of their own.
        if ([[event trackingArea] owner] != [[event window] contentView]) return 0;
        const Fl_Widget* below = Fl::belowmouse();
        const Fl_Window* hovered = below ? below->top_window() : nullptr;
        if (!hovered || !mouseIsIn((NSWindow*)fl_xid(hovered))) return 0;
        perf::logf("MacMouseTracking ignored an exit while the mouse is in the window");
        return 1;
    }

    if (Fl::belowmouse() || window->parent()) return 0;
    if (Fl::modal() && Fl::modal() != window) return 0;
    if (!mouseIsIn([event window])) return 0;
    perf::logf("MacMouseTracking found the mouse in a window without an enter event");
    Fl::handle(FL_ENTER, window);
    // FLTK now handles the move too, with the new position of the mouse.
    return 0;
}

} // namespace

void keepMouseTracking() {
    Fl::add_system_handler(checkEvent, nullptr);
}

} // namespace verdad
