#ifndef VERDAD_DRAFT_WINDOW_H
#define VERDAD_DRAFT_WINDOW_H

#include "project/AiServices.h"
#include "project/Drafter.h"
#include "project/GreekSource.h"
#include "project/ProjectDatabase.h"

#include <FL/Fl_Double_Window.H>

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

class HtmlWidget;
class VerdadApp;

/// Window for making first drafts of a translation with an AI model. Drafting
/// runs in the background with its own connection to the project file.
class DraftWindow : public Fl_Double_Window {
public:
    explicit DraftWindow(VerdadApp* app);
    ~DraftWindow() override;

    void open();

    /// Hide the window. Returns false when drafts are being made and the user
    /// wants to go on with that.
    bool requestClose();

    /// Take over fonts and colors after the appearance settings changed.
    void applyAppearance();

private:
    struct Worker;

    void build();
    template <void (DraftWindow::*Method)()>
    void on(Fl_Widget* widget);

    std::filesystem::path projectFolder() const;
    std::filesystem::path aiSettingsFile() const;

    void newProject();
    void chooseProject();
    bool openProject(const std::filesystem::path& path);
    void chooseGreek();
    bool openGreek(const std::filesystem::path& path);
    void editAiSettings();

    void connectSource();
    void fillBooks();
    void changeBook();
    void changeFirstChapter();
    void changeLastChapter();
    void selectVerses(int& first, int& last) const;
    DraftOptions options() const;
    bool readLimit(double& limit) const;
    std::string english(int verse);

    void showSetup();
    void showPlan();
    void showDrafts(bool keepPosition);
    void say(const std::string& text);
    /// The first thing that is still missing, or "".
    std::string whatIsMissing() const;

    /// The user's name, needed for every record. False if they give none.
    bool askName();
    /// Keep the style notes in the project if they were changed.
    bool saveStyle();
    void preview();
    void start();
    void stop();
    static void onPoll(void* data);
    void poll();
    void finish();

    VerdadApp* app_;
    ProjectDatabase project_;
    std::filesystem::path projectPath_;
    GreekSource greek_;
    std::filesystem::path greekPath_;
    std::vector<GreekBook> books_;
    std::unique_ptr<Drafter> drafter_;
    std::vector<DraftPassage> passages_;
    AiSettings ai_;
    std::map<int, std::string> english_;    // verses read from the KJV so far
    std::map<int, std::string> failures_;   // from the last run
    std::unique_ptr<Worker> worker_;

    Fl_Group* form_ = nullptr;
    Fl_Box* projectBox_ = nullptr;
    Fl_Box* greekBox_ = nullptr;
    Fl_Box* modelBox_ = nullptr;
    Fl_Choice* book_ = nullptr;
    Fl_Choice* firstChapter_ = nullptr;
    Fl_Choice* lastChapter_ = nullptr;
    Fl_Choice* which_ = nullptr;
    Fl_Multiline_Input* style_ = nullptr;
    Fl_Box* estimate_ = nullptr;
    Fl_Input* limit_ = nullptr;
    Fl_Button* preview_ = nullptr;
    Fl_Button* start_ = nullptr;
    Fl_Button* stop_ = nullptr;
    Fl_Progress* progress_ = nullptr;
    Fl_Box* status_ = nullptr;
    HtmlWidget* drafts_ = nullptr;
};

} // namespace verdad

#endif // VERDAD_DRAFT_WINDOW_H
