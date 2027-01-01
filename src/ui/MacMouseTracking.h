#ifndef VERDAD_MAC_MOUSE_TRACKING_H
#define VERDAD_MAC_MOUSE_TRACKING_H

namespace verdad {

/// Keeps FLTK's knowledge of the widget below the mouse right on macOS.
///
/// FLTK learns from the enter and exit events of a window whether the mouse is in it, and
/// ignores every move while it thinks that it isn't. These events can get lost, or an exit
/// can come while the mouse is still in the window: FLTK makes a new tracking area each
/// time macOS asks for one, and popups come and go below the mouse. Tooltips and the words
/// in the preview then stop until the mouse leaves the window and comes back.
///
/// Call it once, before the first window is shown.
void keepMouseTracking();

} // namespace verdad

#endif // VERDAD_MAC_MOUSE_TRACKING_H
