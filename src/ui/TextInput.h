#ifndef VERDAD_TEXT_INPUT_H
#define VERDAD_TEXT_INPUT_H

#include <FL/Fl_Input.H>
#include <FL/Fl_Multiline_Input.H>

namespace verdad {

/// A field for words, which always draws itself whole. While someone types, FLTK only
/// draws the height of the line again. Capitals with an accent are taller than that on
/// a scaled screen, and "Ỹ" would look like "Y" until the next full drawing.
template <class Base>
class WholeDrawnInput : public Base {
public:
    using Base::Base;

protected:
    void draw() override {
        this->clear_damage(FL_DAMAGE_ALL);
        Base::draw();
    }
};

using TextInput = WholeDrawnInput<Fl_Input>;
using MultilineTextInput = WholeDrawnInput<Fl_Multiline_Input>;

} // namespace verdad

#endif // VERDAD_TEXT_INPUT_H
