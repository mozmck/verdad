#include "ui/WordingInput.h"

#include "app/Translations.h"
#include "ui/TextBoundary.h"

#include <FL/Fl.H>
#include <FL/Fl_Button.H>

#include <algorithm>
#include <iterator>
#include <utility>

namespace verdad {
namespace {

constexpr int kLetterW = 30;

/// Letters of Guarani, small and capital.
constexpr const char* kGuaraniLetters[][2] = {
    {"ã", "Ã"}, {"ẽ", "Ẽ"}, {"ĩ", "Ĩ"}, {"õ", "Õ"},
    {"ũ", "Ũ"}, {"ỹ", "Ỹ"}, {"g̃", "G̃"}, {"ñ", "Ñ"},
};

} // namespace

WordingInput::WordingInput(int X, int Y, int W, int H) : MultilineTextInput(X, Y, W, H) {
    wrap(1);
    tab_nav(1);
    when(FL_WHEN_CHANGED);
}

void WordingInput::setFinishCallback(std::function<void()> callback, bool withEnter) {
    finish_ = std::move(callback);
    finishWithEnter_ = withEnter;
}

int WordingInput::handle(int event) {
    if (event == FL_KEYBOARD) {
        const int key = Fl::event_key();
        if (key == FL_Enter || key == FL_KP_Enter) {
            if ((finishWithEnter_ || Fl::event_state(FL_COMMAND)) && finish_) finish_();
            return 1;
        }
        if (!Fl::event_state(FL_CTRL | FL_ALT | FL_META) && !Fl::compose_state &&
            handleLetterKey(key)) {
            return 1;
        }
    }
    const int handled = MultilineTextInput::handle(event);
    // The mouse and the up and down keys can end up inside a letter.
    if (handled && size() > 0) {
        const std::string all = text();
        const int at = characterStart(all, insert_position());
        const int other = characterStart(all, mark());
        if (at != insert_position() || other != mark()) insert_position(at, other);
    }
    return handled;
}

bool WordingInput::handleLetterKey(int key) {
    const std::string all = text();
    const int at = insert_position();
    const bool selecting = Fl::event_state(FL_SHIFT) != 0;
    const bool selected = at != mark();
    switch (key) {
    case FL_Left:
    case FL_Right: {
        const int to = key == FL_Left ? prevCharacterBoundary(all, at)
                                      : nextCharacterBoundary(all, at);
        insert_position(to, selecting ? mark() : to);
        return true;
    }
    case FL_BackSpace:
        if (selected || at == 0) return false;
        replace(backspaceStart(all, at), at, nullptr);
        return true;
    case FL_Delete:
        if (selected || selecting || at == size()) return false;
        replace(at, nextCharacterBoundary(all, at), nullptr);
        return true;
    default:
        return false;
    }
}

LetterBar::LetterBar(int X, int Y, int W, int H) : Fl_Group(X, Y, W, H) {
    for (const auto& pair : kGuaraniLetters) {
        auto* button = new Fl_Button(X, Y, kLetterW, H, pair[0]);
        button->tooltip(tr("Type this letter. Hold Shift for the capital."));
        // Keep the cursor where it is.
        button->clear_visible_focus();
        button->callback([](Fl_Widget* w, void*) {
            auto* bar = static_cast<LetterBar*>(w->parent());
            bar->type(kGuaraniLetters[bar->find(w)][Fl::event_state(FL_SHIFT) ? 1 : 0]);
        });
    }
    end();
    LetterBar::resize(X, Y, W, H);
}

void LetterBar::showFor(const std::string& language) {
    language == "gn" ? show() : hide();
}

void LetterBar::resize(int X, int Y, int W, int H) {
    Fl_Widget::resize(X, Y, W, H);
    const int width = std::min(kLetterW, W / std::max(1, children()));
    for (int i = 0; i < children(); ++i) child(i)->resize(X + i * width, Y, width, H);
}

void LetterBar::type(const char* letter) {
    if (inputs_.empty()) return;
    const auto found = std::find(inputs_.begin(), inputs_.end(), Fl::focus());
    Fl_Input_* input = found == inputs_.end() ? inputs_.front() : *found;
    input->replace(input->insert_position(), input->mark(), letter);
    input->take_focus();
}

} // namespace verdad
