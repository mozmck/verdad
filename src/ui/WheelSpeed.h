#ifndef VERDAD_WHEEL_SPEED_H
#define VERDAD_WHEEL_SPEED_H

class Fl_Scrollbar;

namespace verdad {

/// Lets a step of the mouse wheel move every list, tree, table, and box with rows by
/// three rows. FLTK moves them by one row or less. Call it once, before any window
/// is made.
void speedUpWheel();

/// How many pixels a step of the wheel moves rows or lines of this height: three of
/// them, but not more than half of what is in view.
int wheelDistance(int rowHeight, int visibleHeight);

/// Moves a list, tree, table, or box with its scrollbar, as the wheel would if the
/// mouse were over it. For use while a wheel event is handled.
void scrollWithWheel(Fl_Scrollbar& bar);

} // namespace verdad

#endif // VERDAD_WHEEL_SPEED_H
