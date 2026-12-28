#ifndef VERDAD_REVIEW_PANEL_H
#define VERDAD_REVIEW_PANEL_H

#include "project/Reviewer.h"
#include "ui/TranslationWorkspace.h"

#include <FL/Fl_Group.H>

#include <map>
#include <memory>
#include <string>
#include <vector>

class Fl_Box;
class Fl_Button;
class Fl_Choice;
class Fl_Input;
class Fl_Menu_Button;

namespace verdad {

class HtmlWidget;
class LetterBar;
class VerdadApp;
class WordingInput;

/// The Review tab: a chapter of the translation with the state of each verse or
/// with the drafts of different models side by side, or one verse with the
/// Greek, its drafts and a place to edit and approve it.
/// It goes along with the Bible pane, in both directions.
class ReviewPanel : public Fl_Group, private TranslationView {
public:
    ReviewPanel(VerdadApp* app,
                std::shared_ptr<TranslationWorkspace> workspace,
                int X, int Y, int W, int H);
    ~ReviewPanel() override;

    void resize(int X, int Y, int W, int H) override;

    /// Bring the tab up to date. Call this when it is chosen.
    void open();

    /// Show one verse (BBCCCVVV) for reviewing.
    void showVerse(int verse);

    /// Show the drafts of a verse's chapter side by side.
    void compareChapter(int verse);

    /// The Bible pane shows another verse.
    void followBible(const std::string& reference);

    /// Keep wording that isn't approved yet, for the next time.
    void keepUnfinished();

    void takeKeyboard();

    void setMasterCss(const std::string& css);
    void setStyleOverrideCss(const std::string& css);
    void setTextFont(Fl_Font font, int size);

private:
    /// What the user has written for a verse but not decided yet.
    struct Unfinished {
        std::string baseId;
        std::string text;
        std::string note;
        std::vector<std::string> reasons;
    };
    /// Something to show beside the drafts of a model in the comparison.
    struct Column {
        enum class Kind { Drafts, Approved, Bible };
        Kind kind = Kind::Drafts;
        std::string key;    // for remembering the user's choice
        std::string title;
        DraftColumn drafts;
        bool shown = false;
    };
    enum class Filter { All, WaitingForMe, NotApproved, SecondLook, Approved };

    bool leaveProject() override;
    void projectChanged() override;
    void workChanged() override;

    void build();
    void layout();
    template <void (ReviewPanel::*Method)()>
    void on(Fl_Widget* widget);

    bool isReady() const { return workspace_->isReady(); }
    Reviewer reviewer() const;
    std::string link(const std::string& target, const std::string& text) const;

    // Going from one verse or chapter to another
    bool isOnTop() const;
    void goToBiblePlace();
    void showMenu();
    void sync();
    void changeBook();
    void changeChapter();
    void changeVerse();
    void changeFilter();
    void goBack();
    void goOn();
    void showList();
    void showComparison();
    void showChapter(int chapter, int verse);
    void goToVerse(int verse, bool withKeyboard);
    bool matches(const ReviewItem& item) const;
    int findVerse(int from, int direction) const;
    void moveBible();
    void followLink(const std::string& url);

    // Showing things
    void fillChoices();
    void renderAll(bool keepPosition);
    std::string messagePage(const std::string& message) const;
    std::string listPage() const;
    std::string comparisonPage() const;
    std::vector<Column> columns() const;
    void chooseColumns();
    std::string versePage() const;
    void showChecks();

    // Writing and deciding
    void loadUnfinished();
    void saveUnfinished();
    void startVerse();
    bool isTouched() const;
    void setNote(const Unfinished& from);
    ReviewNote note() const;
    void showReasons();
    void useWording(const std::string& id);
    bool needsNote(const char* why);
    void approve();
    void askForAnotherLook();
    void rejectDraft();
    void addComment();
    void decideFinally();
    void undoChanges();
    void finish(bool saved, const std::string& error, const std::string& what);

    VerdadApp* app_;
    std::shared_ptr<TranslationWorkspace> workspace_;
    std::string projectId_;
    int chapter_ = 0;   // BBCCC
    int selected_ = 0;  // the Bible pane's verse, in the list
    int verse_ = 0;     // the verse that is shown, or 0 for the list
    VerseReview review_;
    std::string baseId_;  // the wording that the text in the editor began as
    std::string baseText_;
    std::map<int, Unfinished> unfinished_;
    bool comparing_ = false;   // the chapter is shown side by side, not as a list
    std::map<std::string, bool> columnChoices_;  // shown or not, if the user said so
    std::string notice_;       // HTML about the last decision
    bool movingBible_ = false;
    bool stale_ = true;        // something changed while the tab was hidden
    bool filling_ = false;     // the editor is changed by us

    Fl_Button* project_ = nullptr;
    Fl_Button* sync_ = nullptr;
    Fl_Choice* filter_ = nullptr;
    Fl_Choice* bookChoice_ = nullptr;
    Fl_Choice* chapterChoice_ = nullptr;
    Fl_Choice* verseChoice_ = nullptr;
    Fl_Button* back_ = nullptr;
    Fl_Button* on_ = nullptr;
    Fl_Button* list_ = nullptr;
    Fl_Button* compare_ = nullptr;
    HtmlWidget* page_ = nullptr;
    Fl_Group* editing_ = nullptr;
    LetterBar* letters_ = nullptr;
    WordingInput* wording_ = nullptr;
    Fl_Box* checks_ = nullptr;
    Fl_Input* noteInput_ = nullptr;
    Fl_Menu_Button* reasons_ = nullptr;
    Fl_Button* approve_ = nullptr;
    Fl_Button* flag_ = nullptr;
    Fl_Menu_Button* more_ = nullptr;
};

} // namespace verdad

#endif // VERDAD_REVIEW_PANEL_H
