#ifndef VERDAD_LABEL_FIT_H
#define VERDAD_LABEL_FIT_H

#include <vector>

class Fl_Button;
class Fl_Group;
class Fl_Widget;

namespace verdad {

/// The width a button or label needs for its text, with some room around it.
int fittingWidth(const Fl_Widget& widget);

/// The same, but not less than this.
int fittingWidth(const Fl_Widget& widget, int least);

/// Lays buttons out as a row that fills a width: all as wide as the others if their
/// texts fit, else each as its text needs.
void shareRow(const std::vector<Fl_Button*>& buttons, int x, int y, int w, int h, int gap);

/// Widens the buttons of a dialog whose text is too long, as it can be in another
/// language or with a large font. The others in the row move into free space, or a
/// field in the row gets shorter. To be called after the fonts are set, while the
/// dialog still has the size it was laid out for.
void fitButtons(Fl_Group& group);

/// For people who translate Verdad: reports the buttons, choices and labels whose
/// text doesn't fit, in every window as it is shown. Only does something when the
/// environment has VERDAD_CHECK_LABELS.
void watchLabels();

} // namespace verdad

#endif // VERDAD_LABEL_FIT_H
