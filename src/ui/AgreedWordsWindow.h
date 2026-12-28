#ifndef VERDAD_AGREED_WORDS_WINDOW_H
#define VERDAD_AGREED_WORDS_WINDOW_H

#include "project/AgreedWords.h"
#include "ui/TranslationWorkspace.h"

#include <FL/Fl_Double_Window.H>

#include <memory>
#include <string>

class Fl_Box;
class Fl_Button;
class Fl_Check_Button;
class Fl_Group;
class Fl_Input;

namespace verdad {

class HtmlWidget;
class LetterBar;
class VerdadApp;
class WordingInput;

/// Window with the list of Greek words that the translation should always
/// translate alike, a place to change them, and the verses that have a word.
class AgreedWordsWindow : public Fl_Double_Window, private TranslationView {
public:
    AgreedWordsWindow(VerdadApp* app, std::shared_ptr<TranslationWorkspace> workspace);
    ~AgreedWordsWindow() override;

    /// Show the window, with this word (a Strong's number) if there is one.
    void open(const std::string& strong = "");

    /// Hide the window. False if the user wants to go on with a wording that
    /// isn't saved.
    bool requestClose();

    /// Take over fonts and colors after the appearance settings changed.
    void applyAppearance();

    void resize(int X, int Y, int W, int H) override;

private:
    static constexpr std::size_t kNewest = static_cast<std::size_t>(-1);

    bool leaveProject() override;
    void projectChanged() override;
    void workChanged() override;

    void build();
    void layout();
    template <void (AgreedWordsWindow::*Method)()>
    void on(Fl_Widget* widget);

    void render(bool keepPosition);
    std::string listPage() const;
    std::string versesPage() const;
    void followLink(const std::string& url);

    void search();
    /// Put a word in the form, with one of its wordings if it has several.
    bool choose(const std::string& strong, std::size_t entry = kNewest);
    void fillForm();
    const WordingEntry* entry() const;  // the one in the form, if it is in the list
    bool isTouched() const;
    /// Ask about a wording that isn't saved. False to stay with it.
    bool mayLeaveWord();
    bool saveWord();
    void save();
    void remove();
    void showVerses();
    std::string usesText() const;

    VerdadApp* app_;
    std::shared_ptr<TranslationWorkspace> workspace_;
    std::unique_ptr<AgreedWords> words_;  // while a project is open
    AgreedWord word_;                     // the one in the form
    std::size_t entry_ = kNewest;         // which of its wordings
    bool showingVerses_ = false;          // of this word, in place of the list

    Fl_Box* findLabel_ = nullptr;
    Fl_Input* find_ = nullptr;
    HtmlWidget* page_ = nullptr;
    Fl_Group* form_ = nullptr;
    Fl_Box* heading_ = nullptr;
    Fl_Box* wordingLabel_ = nullptr;
    WordingInput* wording_ = nullptr;
    LetterBar* letters_ = nullptr;
    Fl_Box* noteLabel_ = nullptr;
    WordingInput* note_ = nullptr;
    Fl_Check_Button* agreed_ = nullptr;
    Fl_Button* save_ = nullptr;
    Fl_Button* remove_ = nullptr;
    Fl_Button* verses_ = nullptr;
    Fl_Box* message_ = nullptr;
    Fl_Button* close_ = nullptr;
};

} // namespace verdad

#endif // VERDAD_AGREED_WORDS_WINDOW_H
