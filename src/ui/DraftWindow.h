#ifndef VERDAD_DRAFT_WINDOW_H
#define VERDAD_DRAFT_WINDOW_H

#include "project/AiServices.h"
#include "project/Drafter.h"
#include "ui/TranslationWorkspace.h"

#include <FL/Fl_Double_Window.H>

#include <array>
#include <cstddef>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

class Fl_Box;
class Fl_Button;
class Fl_Choice;
class Fl_Group;
class Fl_Input;
class Fl_Multiline_Input;
class Fl_Progress;

namespace verdad {

class DraftLogWindow;
class HtmlWidget;
class VerdadApp;

/// Window for making first drafts of a translation with AI models. Every model
/// that is on works in the background, at the same time as the others and with
/// its own connection to the project.
class DraftWindow : public Fl_Double_Window, private TranslationView {
public:
    DraftWindow(VerdadApp* app, std::shared_ptr<TranslationWorkspace> workspace);
    ~DraftWindow() override;

    void open();

    /// Hide the window. Returns false when drafts are being made and the user
    /// wants to go on with that.
    bool requestClose();

    /// Take over fonts and colors after the appearance settings changed.
    void applyAppearance();

private:
    struct Worker;

    /// A model that is on, and what it would draft.
    struct Model {
        std::size_t number = 0;  // in the AI settings
        std::string name;
        std::string problem;  // why it can't draft, or ""
        DraftOptions options;
        std::vector<DraftPassage> passages;
        DraftEstimate estimate;
    };
    /// A line that shows how far one of several models is.
    struct Row {
        Fl_Box* name = nullptr;
        Fl_Progress* progress = nullptr;
        Fl_Box* text = nullptr;
    };

    void build();
    /// Make room for a line for each model, if there are several.
    void layoutRows();
    template <void (DraftWindow::*Method)()>
    void on(Fl_Widget* widget);

    bool leaveProject() override;
    void projectChanged() override;
    void workChanged() override;

    std::filesystem::path aiSettingsFile() const;
    std::filesystem::path logFile() const;
    void showProjectMenu();
    void editAiSettings();
    void review();

    /// A new drafter knows the verses that were approved most recently.
    void makeDrafter();
    void fillBooks();
    void changeBook();
    void changeFirstChapter();
    void changeLastChapter();
    void selectVerses(int& first, int& last) const;
    /// Work out what each model that is on would draft.
    void planModels();
    bool readLimit(double& limit) const;

    void showSetup();
    /// The user chose something else to draft.
    void changePlan();
    void showPlan();
    void showDrafts(bool keepPosition);
    void say(const std::string& text);
    /// Show how far a model is: in its line, or below the buttons if it is the
    /// only one.
    void sayFor(std::size_t model, const std::string& text);
    Fl_Progress* progressOf(std::size_t model) const;
    /// The first thing that is still missing, or "".
    std::string whatIsMissing() const;

    /// Keep the style notes in the project if they were changed.
    bool saveStyle();
    void preview();
    void showLog();
    void start();
    void stop();
    /// Ask to stop if drafts are being made. False to go on with that.
    bool stopDrafting();
    static void onPoll(void* data);
    void poll();
    void showNews(Worker& worker);
    void finish();

    VerdadApp* app_;
    std::shared_ptr<TranslationWorkspace> workspace_;
    std::unique_ptr<Drafter> drafter_;
    AiSettings ai_;
    std::vector<Model> models_;
    std::map<std::size_t, std::string> results_;  // of the last run, by number of the model
    std::map<int, std::string> failures_;         // from the last run
    std::vector<std::unique_ptr<Worker>> workers_;
    int shownInLog_ = 0;
    std::unique_ptr<DraftLogWindow> logWindow_;

    Fl_Group* form_ = nullptr;
    Fl_Button* projectButton_ = nullptr;
    Fl_Box* modelBox_ = nullptr;
    Fl_Choice* book_ = nullptr;
    Fl_Choice* firstChapter_ = nullptr;
    Fl_Choice* lastChapter_ = nullptr;
    Fl_Choice* which_ = nullptr;
    Fl_Multiline_Input* style_ = nullptr;
    Fl_Box* estimate_ = nullptr;
    Fl_Input* limit_ = nullptr;
    Fl_Button* preview_ = nullptr;
    Fl_Button* log_ = nullptr;
    Fl_Button* start_ = nullptr;
    Fl_Button* stop_ = nullptr;
    Fl_Progress* progress_ = nullptr;
    Fl_Box* status_ = nullptr;
    std::array<Row, 4> rows_;
    HtmlWidget* drafts_ = nullptr;
};

} // namespace verdad

#endif // VERDAD_DRAFT_WINDOW_H
