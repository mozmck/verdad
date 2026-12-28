#ifndef VERDAD_WORDING_INPUT_H
#define VERDAD_WORDING_INPUT_H

#include <FL/Fl_Group.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Multiline_Input.H>

#include <functional>
#include <string>
#include <vector>

namespace verdad {

/// Editor for wording in the language of a translation. It moves over and
/// removes a letter together with its accents, and has no line breaks.
class WordingInput : public Fl_Multiline_Input {
public:
    WordingInput(int X, int Y, int W, int H);

    /// Called for Ctrl+Enter, and for Enter as well if that is wanted.
    void setFinishCallback(std::function<void()> callback, bool withEnter = false);

    std::string text() const { return std::string(value(), static_cast<std::size_t>(size())); }

    int handle(int event) override;

private:
    bool handleLetterKey(int key);

    std::function<void()> finish_;
    bool finishWithEnter_ = false;
};

/// Buttons for letters of the language that most keyboards don't have. They
/// type in the input that has the cursor.
class LetterBar : public Fl_Group {
public:
    LetterBar(int X, int Y, int W, int H);

    /// The first of the inputs is used if none of them has the cursor.
    void setInputs(std::vector<Fl_Input_*> inputs) { inputs_ = std::move(inputs); }

    /// Show the buttons if there are any for this language.
    void showFor(const std::string& language);

    void resize(int X, int Y, int W, int H) override;

private:
    void type(const char* letter);

    std::vector<Fl_Input_*> inputs_;
};

} // namespace verdad

#endif // VERDAD_WORDING_INPUT_H
