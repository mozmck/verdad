#ifndef VERDAD_FOCUS_UTILS_H
#define VERDAD_FOCUS_UTILS_H

#include <FL/Fl_Button.H>
#include <FL/Fl_Group.H>
#include <FL/Fl_Input_Choice.H>
#include <FL/Fl_Menu_.H>
#include <FL/Fl_Scrollbar.H>
#include <FL/Fl_Window.H>

namespace verdad::ui_focus {

/// Controls that act on content rather than hold it: buttons, drop-downs,
/// and scrollbars. Tab strips are not included: FLTK restores focus through
/// each group's last-focused child, and a tab strip that refuses focus breaks
/// that chain for everything on its pages. StyledTabs handles tab clicks.
inline bool isChromeWidget(const Fl_Widget* widget) {
    return dynamic_cast<const Fl_Button*>(widget) ||
           dynamic_cast<const Fl_Menu_*>(widget) ||
           dynamic_cast<const Fl_Scrollbar*>(widget);
}

/// Stop pane chrome under root from taking keyboard focus when clicked, so
/// focus stays in the text or editor the user is working in. Text inputs,
/// editors, lists, and trees keep their normal focus behavior. Input-choice
/// widgets are left alone because their input and button share focus logic.
inline void clearChromeFocus(Fl_Widget* root) {
    if (!root) return;
    if (isChromeWidget(root)) root->clear_visible_focus();

    Fl_Group* group = root->as_group();
    if (!group || dynamic_cast<Fl_Input_Choice*>(group)) return;

    for (int i = 0; i < group->children(); ++i) {
        Fl_Widget* child = group->child(i);
        if (!child || child->as_window()) continue;
        clearChromeFocus(child);
    }
}

} // namespace verdad::ui_focus

#endif // VERDAD_FOCUS_UTILS_H
