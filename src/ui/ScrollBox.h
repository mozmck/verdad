#ifndef VERDAD_SCROLL_BOX_H
#define VERDAD_SCROLL_BOX_H

#include <FL/Fl_Scroll.H>

namespace verdad {

/// A box with rows of widgets that gets a scrollbar when they don't all fit.
///
/// The rows are in one group, which is always as wide as the box. What grows in it
/// is decided by its resizable(), as in every group. A row that gets the keyboard
/// focus comes into view.
class ScrollBox : public Fl_Scroll {
public:
    /// New widgets go in rows() until endRows().
    ScrollBox(int X, int Y, int W, int H);

    Fl_Group* rows() const { return rows_; }
    /// Ends the rows. `height` is how much room they take.
    void endRows(int height);

    void resize(int X, int Y, int W, int H) override;

private:
    class Rows;

    int innerHeight() const;
    void showFocused();

    Fl_Group* rows_ = nullptr;
};

} // namespace verdad

#endif // VERDAD_SCROLL_BOX_H
