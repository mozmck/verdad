#ifndef VERDAD_TRANSLATION_WORKSPACE_H
#define VERDAD_TRANSLATION_WORKSPACE_H

#include "project/GreekSource.h"
#include "project/ProjectFolder.h"
#include "project/Reviewer.h"
#include "sword/ApprovedBible.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

class Fl_Widget;

namespace verdad {

class VerdadApp;

/// Something that shows the translation project that is open.
class TranslationView {
public:
    virtual ~TranslationView() = default;

    /// The project is about to be closed. False keeps it open.
    virtual bool leaveProject() { return true; }

    /// Another project, Greek text, person or choice of Bibles is in use.
    virtual void projectChanged() = 0;

    /// There is new work, from this computer or another one.
    virtual void workChanged() = 0;
};

/// The translation project that is open, shared by the Review tab and the
/// windows for drafting and for agreed words. It watches the project's folder for work that arrives
/// from other computers.
class TranslationWorkspace {
public:
    explicit TranslationWorkspace(VerdadApp* app);
    ~TranslationWorkspace();
    TranslationWorkspace(const TranslationWorkspace&) = delete;
    TranslationWorkspace& operator=(const TranslationWorkspace&) = delete;

    void addView(TranslationView* view);
    void removeView(TranslationView* view);

    /// Whether this user has any translation project.
    bool hasProjects() const;

    /// Open the project that was used last, or the only one there is. Does
    /// nothing if a project is open. Quietly means without telling the user
    /// if it can't be opened.
    void start(bool quietly = false);

    /// Close the project, for example to move the user data folder. False if
    /// the user wants to go on with something that needs it.
    bool close();

    /// Whether a project and its Greek text are open.
    bool isReady() const { return folder_.isOpen() && greek_.isOpen(); }

    /// What the user has to do before a project can be used, or "".
    std::string whatIsMissing() const;

    /// Something that is wrong with the project's files or its Bible module,
    /// or "".
    const std::string& trouble() const { return trouble_.empty() ? bibleTrouble_ : trouble_; }

    const ProjectFolder& folder() const { return folder_; }
    ProjectDatabase& project() { return folder_.database(); }
    const GreekSource& greek() const { return greek_; }
    const std::vector<GreekBook>& books() const { return books_; }

    /// Put another file of the Greek text in place of the project's own. False
    /// with an error if it can't be used or written, or without one if the user
    /// wants to finish something first.
    bool takeGreek(const std::string& data, std::string& error);
    std::filesystem::path indexFolder() const;

    std::string reference(int verse) const;  // such as "Mark 4:3"

    /// The verse (BBCCCVVV) of a reference in the Bible pane, whose books may
    /// have longer names, or 0 if the Greek text doesn't have it.
    int verseFor(const std::string& reference) const;

    /// Text of a verse in an installed Bible, in one line.
    std::string bibleText(const std::string& module, int verse);

    /// Installed Bibles to show beside a verse that is reviewed.
    std::vector<std::string> shownBibles() const;

    /// The user's name in the history of the project, or "".
    const std::string& person() const;

    /// Ask for the name if it isn't known. False if the user gives none.
    bool askPerson();

    /// Use another name from now on.
    bool setPerson(const std::string& name);

    /// Tell every view that the name is another one now.
    void personChanged() { tellProject(); }

    /// Whether this user may decide something for everybody in the project,
    /// such as "make final decisions". If not, it says why.
    bool mayManage(const std::string& what);

    /// Whether this computer has the project with an ID.
    bool hasProject(const std::string& id) const;

    /// Open the project of a copy, and make it first if it isn't here.
    bool openProject(const ProjectCopy& copy);

    /// Tell every view about records that were added just now.
    void workDone();

    /// Show the menu for choosing and sending projects.
    void showMenu(Fl_Widget* button);

private:
    using Action = std::function<void()>;

    std::filesystem::path projectsFolder() const;
    static void onTick(void* data);
    void tick();
    bool refresh();
    void tellProject();
    void tellWork();
    bool mayLeave();
    void closeNow();

    bool openFolder(const std::filesystem::path& path, bool quietly = false);
    bool openGreek();
    bool tryGreek(const std::string& data, int& edition, std::string& error) const;
    std::filesystem::path freeFolder(const std::string& name) const;
    std::filesystem::path findProject(const std::string& id) const;  // or empty

    void newProject();
    void openOther();
    void addWork(const ProjectCopy& copy);
    void sendCopy();
    void chooseGreek();
    void chooseReviewers();
    void chooseBible();
    bool changePerson();
    void toggleBible(const std::string& module);

    // The Bible module with the approved verses
    std::string bibleName() const;
    void updateBibleSoon();
    static void onUpdateBible(void* data);
    static void onIndexBible(void* data);
    void updateBible();
    bool isInFront(const std::set<int>& verses) const;
    bool bibleNeedsIndex(const std::string& name) const;

    VerdadApp* app_;
    std::vector<TranslationView*> views_;
    ProjectFolder folder_;
    GreekSource greek_;
    std::vector<GreekBook> books_;
    std::map<std::pair<std::string, int>, std::string> verses_;  // Bible texts read so far
    std::int64_t position_ = 0;  // the last record the views know about
    std::string trouble_;
    std::string greekTrouble_;
    ApprovedBible bible_;
    std::string bibleTrouble_;
};

// --- Text for the windows that show a project ---------------------------------

std::string trimmedText(const char* value);
std::string htmlText(const std::string& text);

/// A text whose marked parts stand out, for a page.
std::string markedHtml(const std::vector<TextPart>& parts);

/// Set a label that may have an "@", which FLTK takes for a symbol.
void setPlainLabel(Fl_Widget* widget, const std::string& text);

/// "1 verse" or "2 verses".
std::string countedText(int number, const char* one, const char* many);

/// An amount of money, such as "$0.45".
std::string dollars(double amount);

/// The state in words, or "1 of 2 approvals" if some of them are still missing.
std::string verseStateText(VerseState state, const ApprovalCount& approvals);

/// The text of a verse in one line, from a Bible module. This can be called
/// from any thread.
std::string readBibleText(VerdadApp& app,
                          const std::string& module,
                          const std::vector<GreekBook>& books,
                          int verse);

} // namespace verdad

#endif // VERDAD_TRANSLATION_WORKSPACE_H
