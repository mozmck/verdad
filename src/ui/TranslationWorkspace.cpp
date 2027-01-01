#include "ui/TranslationWorkspace.h"

#include "app/VerdadApp.h"
#include "app/Translations.h"
#include "project/FileUtils.h"
#include "project/ReviewServer.h"
#include "search/SearchIndexer.h"
#include "sword/ScriptureReference.h"
#include "sword/SwordManager.h"
#include "sword/SwordPaths.h"
#include "ui/BiblePane.h"
#include "ui/FileDialogs.h"
#include "ui/LabelFit.h"
#include "ui/MainWindow.h"
#include "ui/ModuleChoiceUtils.h"
#include "ui/TextInput.h"
#include "ui/UiFontUtils.h"
#include "ui/WebReviewDialog.h"

#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Input_Choice.H>
#include <FL/Fl_Menu_Button.H>
#include <FL/Fl_Multiline_Input.H>
#include <FL/Fl_Return_Button.H>
#include <FL/fl_ask.H>

#include <algorithm>
#include <ctime>
#include <locale>
#include <set>
#include <sstream>

namespace verdad {
namespace {

namespace fs = std::filesystem;

constexpr double kTickSeconds = 3.0;
constexpr int kMostReviewers = 5;
constexpr double kSoonSeconds = 0.05;
constexpr double kBusySeconds = 0.5;
constexpr double kIndexSeconds = 30.0;  // search doesn't have to know every verse at once
constexpr int kFirstVerse = 40001001;   // Matthew 1:1
constexpr int kLastVerse = 66999999;

constexpr const char* kDefaultName = "Guaraní New Testament";
constexpr const char* kDefaultLanguage = "modern standard Paraguayan Guaraní";
constexpr const char* kDefaultCode = "gn";
constexpr const char* kDefaultStyle =
    "Use a fairly pure Guaraní. Prefer a native word to a Spanish loanword wherever ordinary "
    "readers know the native word. Keep a loanword that everybody uses when the native word "
    "is little known. Don't invent words.";

/// A project's folder is named after it, without anything a disk may refuse.
std::string fileNameFor(const std::string& name) {
    std::string out;
    for (const char c : name) {
        const bool bad = static_cast<unsigned char>(c) < 0x20 ||
                         std::string("<>:\"/\\|?*").find(c) != std::string::npos;
        out += bad ? '_' : c;
    }
    while (!out.empty() && (out.back() == '.' || out.back() == ' ')) out.pop_back();
    while (!out.empty() && out.front() == '.') out.erase(0, 1);
    return out.empty() ? "translation" : out;
}

/// A run marks its records with "run:", so a person can't be called that.
bool isUsableName(const std::string& person) {
    return !person.empty() && person.compare(0, 4, "run:") != 0;
}

std::string today() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char text[16] = "";
    std::strftime(text, sizeof(text), "%Y-%m-%d", &local);
    return text;
}

std::string sizeText(std::uintmax_t bytes) {
    if (bytes < 1000 * 1000) return std::to_string(std::max<std::uintmax_t>(1, bytes / 1000)) + " KB";
    return std::to_string((bytes + 500 * 1000) / (1000 * 1000)) + " MB";
}

/// Text for a menu: "&" underlines a letter and "/" starts a submenu.
std::string menuText(const std::string& text) {
    return module_choice::previewMenuLabel("", text, 80);
}

/// A dialog that is open until the user accepts it or closes it.
class FormDialog {
public:
    FormDialog(int width, int height, const char* title)
        : dialog_(width, height, title) {
        dialog_.set_modal();
    }
    virtual ~FormDialog() = default;

    bool open() {
        ui_font::applyCurrentAppUiFont(&dialog_);
        fitButtons(dialog_);
        dialog_.show();
        while (dialog_.shown()) Fl::wait();
        return accepted_;
    }

protected:
    /// Check and keep what was entered. False leaves the dialog open.
    virtual bool accept() = 0;

    void finish(const char* acceptLabel) {
        const int y = dialog_.h() - 44;
        auto* cancel = new Fl_Button(dialog_.w() - 214, y, 90, 28, tr("Cancel"));
        cancel->callback([](Fl_Widget* w, void*) { w->window()->hide(); });
        auto* ok = new Fl_Return_Button(dialog_.w() - 116, y, 100, 28, acceptLabel);
        ok->callback(
            [](Fl_Widget* w, void* data) {
                auto* self = static_cast<FormDialog*>(data);
                if (!self->accept()) return;
                self->accepted_ = true;
                w->window()->hide();
            },
            this);
        dialog_.end();
    }

    static Fl_Box* label(int x, int y, int width, int height, const std::string& text) {
        auto* box = new Fl_Box(x, y, width, height);
        box->align(FL_ALIGN_LEFT | FL_ALIGN_TOP | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
        setPlainLabel(box, text);
        return box;
    }

    Fl_Double_Window dialog_;

private:
    bool accepted_ = false;
};

struct NewProject {
    std::string name;
    std::string person;
    std::string language;
    std::string code;
    std::string style;
};

/// Asks for the details of a new project.
class NewProjectDialog : public FormDialog {
public:
    explicit NewProjectDialog(NewProject& project)
        : FormDialog(620, 400, tr("New Translation Project"))
        , project_(project) {
        name_ = input(16, tr("Project name"), project.name);
        person_ = input(50, tr("Your name"), project.person);
        person_->tooltip(tr("Goes into the history of the project with everything you do. Use the "
                            "same name on each of your computers."));
        language_ = input(84, tr("Translate into"), project.language);
        language_->tooltip(tr("Described the way you would to a translator."));
        code_ = input(118, tr("Language code"), project.code);
        code_->tooltip(tr("The short code of the language, such as gn for Guaraní."));
        label(16, 156, 120, 26, tr("Style notes"));
        style_ = new MultilineTextInput(140, 152, 464, 110);
        style_->wrap(1);
        style_->tab_nav(1);
        style_->value(project.style.c_str());
        label(140, 270, 464, 74,
              tr("The style notes are given to the AI. You can change them later.\n"
                 "The project gets a folder of its own in \"translations\" in your user data "
                 "folder. If that folder is synced, so is the project."));
        finish(tr("Create"));
    }

protected:
    bool accept() override {
        NewProject out;
        out.name = trimmedText(name_->value());
        out.person = trimmedText(person_->value());
        out.language = trimmedText(language_->value());
        out.code = trimmedText(code_->value());
        out.style = trimmedText(style_->value());
        if (out.name.empty() || !isUsableName(out.person) || out.language.empty() ||
            out.code.empty()) {
            fl_alert("%s",
                     tr("Please fill in the project name, your name, the language and its code."));
            return false;
        }
        project_ = out;
        return true;
    }

private:
    static Fl_Input* input(int y, const char* text, const std::string& value) {
        label(16, y + 4, 120, 26, text);
        auto* out = new TextInput(140, y, 464, 26);
        out->value(value.c_str());
        return out;
    }

    NewProject& project_;
    Fl_Input* name_ = nullptr;
    Fl_Input* person_ = nullptr;
    Fl_Input* language_ = nullptr;
    Fl_Input* code_ = nullptr;
    Fl_Multiline_Input* style_ = nullptr;
};

/// Asks who the user is, and offers the names that are known already.
class PersonDialog : public FormDialog {
public:
    PersonDialog(std::string& person, const std::set<std::string>& known)
        : FormDialog(460, 190, tr("Your Name"))
        , person_(person) {
        label(16, 12, 428, 72,
              tr("Your name goes into the history of the project with everything you do. Use the "
                 "same name on each of your computers, so that you count as one person."));
        name_ = new Fl_Input_Choice(16, 92, 428, 28);
        for (const auto& name : known) name_->add(menuText(name).c_str());
        name_->value(person.c_str());
        finish(tr("OK"));
    }

protected:
    bool accept() override {
        const std::string name = trimmedText(name_->value());
        if (!isUsableName(name)) {
            fl_alert("%s", tr("Enter your name."));
            return false;
        }
        person_ = name;
        return true;
    }

private:
    std::string& person_;
    Fl_Input_Choice* name_ = nullptr;
};

/// Asks how many people have to agree about a verse.
class ReviewersDialog : public FormDialog {
public:
    explicit ReviewersDialog(ReviewPolicy& policy)
        : FormDialog(520, 200, tr("Number of Reviewers"))
        , policy_(policy) {
        label(16, 16, 400, 26, tr("People who must approve each verse"));
        each_ = choice(12, policy.reviewers);
        label(16, 54, 400, 44,
              tr("People who must approve a verse that has a question or a serious problem"));
        flagged_ = choice(54, policy.reviewersFlagged);
        label(16, 106, 488, 44,
              tr("This is the same for everybody who works on the project. A final decision by "
                 "one person is always enough."));
        finish(tr("OK"));
    }

protected:
    bool accept() override {
        policy_.reviewers = each_->value() + 1;
        policy_.reviewersFlagged = std::max(policy_.reviewers, flagged_->value() + 1);
        return true;
    }

private:
    static Fl_Choice* choice(int y, int value) {
        auto* out = new Fl_Choice(434, y, 70, 26);
        for (int i = 1; i <= kMostReviewers; ++i) out->add(std::to_string(i).c_str());
        out->value(std::clamp(value, 1, kMostReviewers) - 1);
        return out;
    }

    ReviewPolicy& policy_;
    Fl_Choice* each_ = nullptr;
    Fl_Choice* flagged_ = nullptr;
};

/// Asks whether to make a Bible module, and for its short name.
class BibleDialog : public FormDialog {
public:
    /// The problem function says what is wrong with a name, or "".
    BibleDialog(bool& wanted, std::string& name,
                std::function<std::string(const std::string&)> problem)
        : FormDialog(560, 250, tr("Bible Module"))
        , wanted_(wanted)
        , name_(name)
        , problem_(std::move(problem)) {
        check_ = new Fl_Check_Button(
            16, 14, 528, 26, tr("Put approved verses into a Bible module on this computer"));
        check_->value(wanted ? 1 : 0);
        label(16, 54, 100, 26, tr("Short name"));
        input_ = new TextInput(120, 50, 200, 26);
        input_->value(name.c_str());
        label(16, 90, 528, 104,
              tr("The module always has the verses that are approved, and no others. You find it "
                 "in the list of Bibles in the Bible pane. Other programs that use SWORD modules "
                 "can read it too.\n"
                 "The short name is the same for everybody who works on the project."));
        finish(tr("OK"));
    }

protected:
    bool accept() override {
        const std::string name = trimmedText(input_->value());
        const std::string trouble = check_->value() || name != name_ ? problem_(name) : "";
        if (!trouble.empty()) {
            fl_alert("%s", trouble.c_str());
            return false;
        }
        wanted_ = check_->value() != 0;
        name_ = name;
        return true;
    }

private:
    bool& wanted_;
    std::string& name_;
    std::function<std::string(const std::string&)> problem_;
    Fl_Check_Button* check_ = nullptr;
    Fl_Input* input_ = nullptr;
};

} // namespace

// --- Text --------------------------------------------------------------------

std::string trimmedText(const char* value) {
    const std::string text = value ? value : "";
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return "";
    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

std::string htmlText(const std::string& text) {
    std::string out;
    for (const char c : text) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        default: out += c;
        }
    }
    return out;
}

std::string markedHtml(const std::vector<TextPart>& parts) {
    std::string out;
    for (const auto& part : parts) {
        // The space after a marked word isn't marked.
        const std::size_t end = part.marked ? part.text.find_last_not_of(' ') + 1 : 0;
        if (end > 0) {
            out += "<span class=\"review-changed\">" + htmlText(part.text.substr(0, end)) +
                   "</span>";
        }
        out += htmlText(part.text.substr(end));
    }
    return out;
}

void setPlainLabel(Fl_Widget* widget, const std::string& text) {
    std::string escaped;
    for (const char c : text) escaped += c == '@' ? "@@" : std::string(1, c);
    widget->copy_label(escaped.c_str());
    widget->redraw();
}


std::string dollars(double amount) {
    if (amount > 0.0 && amount < 0.005) return tr("less than $0.01");
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out.setf(std::ios::fixed);
    out.precision(2);
    out << amount;
    return "$" + out.str();
}

std::string verseStateText(VerseState state, const ApprovalCount& approvals) {
    if (state == VerseState::SecondReview && approvals.isPartial()) {
        return tr("{given} of {needed} approvals", {{"given", std::to_string(approvals.given)},
                                                    {"needed", std::to_string(approvals.needed)}});
    }
    switch (state) {
    case VerseState::NoDraft: return tr("no draft");
    case VerseState::Recheck: return tr("the Greek has changed");
    case VerseState::ToReview: return tr("to review");
    case VerseState::ToSettle: return tr("to settle");
    case VerseState::Redraft: return tr("needs a new draft");
    case VerseState::SecondReview: return tr("needs a second review");
    case VerseState::Approved: return trc("a verse", "approved");
    }
    return "";
}

namespace {

std::string verseKey(const std::vector<GreekBook>& books, int verse) {
    for (const auto& book : books) {
        if (book.number == verse / 1000000) {
            return book.name + " " + std::to_string(verse / 1000 % 1000) + ":" +
                   std::to_string(verse % 1000);
        }
    }
    return "";
}

} // namespace

std::string readBibleText(VerdadApp& app,
                          const std::string& module,
                          const std::vector<GreekBook>& books,
                          int verse) {
    const std::string text = app.swordManager().getVersePlainText(module, verseKey(books, verse));
    std::string out;
    for (const char c : text) {
        const bool space = c == ' ' || c == '\n' || c == '\r' || c == '\t';
        if (!space) out += c;
        else if (!out.empty() && out.back() != ' ') out += ' ';
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

// --- The project that is open --------------------------------------------------

TranslationWorkspace::TranslationWorkspace(VerdadApp* app)
    : app_(app)
    , bible_(fs::path(defaultUserSwordDataPath()), [app] { app->swordManager().initialize(); }) {}

TranslationWorkspace::~TranslationWorkspace() {
    Fl::remove_timeout(onTick, this);
    Fl::remove_timeout(onUpdateBible, this);
    Fl::remove_timeout(onIndexBible, this);
}

void TranslationWorkspace::addView(TranslationView* view) {
    views_.push_back(view);
}

void TranslationWorkspace::removeView(TranslationView* view) {
    views_.erase(std::remove(views_.begin(), views_.end(), view), views_.end());
}

void TranslationWorkspace::tellProject() {
    const auto views = views_;
    for (auto* view : views) view->projectChanged();
}

void TranslationWorkspace::tellWork() {
    const auto views = views_;
    for (auto* view : views) view->workChanged();
}

bool TranslationWorkspace::mayLeave() {
    if (!folder_.isOpen()) return true;
    const auto views = views_;
    return std::all_of(views.begin(), views.end(),
                       [](TranslationView* view) { return view->leaveProject(); });
}

fs::path TranslationWorkspace::projectsFolder() const {
    return fs::u8path(app_->getUserDataDir()) / "translations";
}

fs::path TranslationWorkspace::indexFolder() const {
    return fs::u8path(app_->getConfigDir()) / "translation-index";
}

bool TranslationWorkspace::hasProjects() const {
    std::error_code problem;
    const auto& last = app_->translationProjectSettings().projectPath;
    return (!last.empty() && fs::exists(fs::path(last) / ProjectFolder::kInfoFile, problem)) ||
           !ProjectFolder::projectsIn(projectsFolder()).empty();
}

void TranslationWorkspace::start(bool quietly) {
    if (folder_.isOpen()) return;
    std::error_code problem;
    fs::path path = app_->translationProjectSettings().projectPath;
    if (path.empty() || !fs::exists(path / ProjectFolder::kInfoFile, problem)) {
        // On a second computer, the project may have come with the user data.
        const auto projects = ProjectFolder::projectsIn(projectsFolder());
        if (projects.size() != 1) return;
        path = projects.begin()->second;
    }
    openFolder(path, quietly);
}

void TranslationWorkspace::closeNow() {
    Fl::remove_timeout(onTick, this);
    Fl::remove_timeout(onUpdateBible, this);
    folder_.close();
    greek_.close();
    books_.clear();
    verses_.clear();
    trouble_.clear();
    greekTrouble_.clear();
    bibleTrouble_.clear();
    position_ = 0;
}

bool TranslationWorkspace::close() {
    if (!mayLeave()) return false;
    closeNow();
    tellProject();
    return true;
}

bool TranslationWorkspace::openFolder(const fs::path& path, bool quietly) {
    // Look at it first, so that a damaged one doesn't take the place of the
    // one that is open.
    ProjectInfo info;
    std::string error;
    if (!ProjectFolder::readInfo(path, info, error)) {
        if (!quietly) fl_alert("%s\n%s", path.u8string().c_str(), error.c_str());
        return false;
    }
    if (!mayLeave()) return false;
    closeNow();
    if (!folder_.open(path, indexFolder())) {
        error = folder_.lastError();
        tellProject();
        if (!quietly) fl_alert("%s\n%s", path.u8string().c_str(), error.c_str());
        return false;
    }
    openGreek();
    refresh();
    position_ = project().lastPosition();
    // Written to the disk later: the preferences may still be loading.
    auto settings = app_->translationProjectSettings();
    settings.projectPath = folder_.path().string();
    app_->setTranslationProjectSettings(settings);
    tellProject();
    Fl::add_timeout(kTickSeconds, onTick, this);
    updateBibleSoon();
    return true;
}

/// The Greek text is in the project's folder, so that a copy of the folder is
/// complete. If it isn't there yet, take it from another project.
bool TranslationWorkspace::openGreek() {
    std::error_code problem;
    std::string error;
    const fs::path own = folder_.greekPath();
    if (!fs::exists(own, problem)) {
        std::vector<fs::path> places{projectsFolder() / ProjectFolder::kGreekFile};
        for (const auto& [name, folder] : ProjectFolder::projectsIn(projectsFolder())) {
            places.push_back(folder / ProjectFolder::kGreekFile);
        }
        for (const auto& place : places) {
            GreekSource check;
            std::string data;
            if (!fs::exists(place, problem) || !check.open(place, error)) continue;
            check.close();
            if (readWholeFile(place, data, error) && writeWholeFile(own, data, error)) break;
        }
    }
    greekTrouble_.clear();
    if (!fs::exists(own, problem)) return false;
    if (!greek_.open(own, error)) {
        greekTrouble_ = error;
        return false;
    }
    books_ = greek_.books();
    if (!project().setSource(greek_.version(),
                             [this](int verse) { return greek_.fingerprint(verse); })) {
        greekTrouble_ = project().lastError();
        greek_.close();
        return false;
    }
    return true;
}

bool TranslationWorkspace::takeGreek(const std::string& data, std::string& error) {
    int edition = 0;
    if (!tryGreek(data, edition, error) || !mayLeave()) return false;
    greek_.close();
    const bool isWritten = writeWholeFile(folder_.greekPath(), data, error);
    openGreek();
    position_ = project().lastPosition();
    tellProject();
    return isWritten;
}

/// Whether this is a Greek text that can be used, and its edition.
bool TranslationWorkspace::tryGreek(const std::string& data, int& edition,
                                    std::string& error) const {
    error.clear();
    fs::path trial = folder_.greekPath();
    trial += ".new";
    GreekSource source;
    const bool isGood = writeWholeFile(trial, data, error) && source.open(trial, error);
    edition = source.edition();
    source.close();
    std::error_code ignored;
    fs::remove(trial, ignored);
    return isGood;
}

std::string TranslationWorkspace::whatIsMissing() const {
    if (!folder_.isOpen()) {
        const auto projects = ProjectFolder::projectsIn(projectsFolder());
        return projects.empty() ? tr("To begin, make a new project or open one with the Project "
                                     "menu. If the project is on a review page, choose Review "
                                     "Page there and sign in.")
                                : tr("Choose a project in the Project menu.");
    }
    if (!greek_.isOpen()) {
        if (!greekTrouble_.empty()) {
            return tr("The Greek text can't be used: {problem}", {{"problem", greekTrouble_}});
        }
        return tr("The project needs the Greek text. If the project is synced, it may still be on "
                  "its way. Otherwise, choose the file tr1894.sqlite3 with Greek Text in the "
                  "Project menu.");
    }
    return "";
}

void TranslationWorkspace::onTick(void* data) {
    static_cast<TranslationWorkspace*>(data)->tick();
}

bool TranslationWorkspace::refresh() {
    ProjectFolder::News news;
    if (!folder_.refresh(news)) {
        trouble_ = folder_.lastError();
        return false;
    }
    if (!news.problems.empty()) {
        trouble_ = tr("Some of the work in the project's files can't be read: {problem}",
                      {{"problem", news.problems[0]}});
    } else if (news.waiting > 0) {
        trouble_ = tr("Some of the work from another computer is still on its way.");
    } else {
        trouble_.clear();
    }
    return true;
}

void TranslationWorkspace::tick() {
    if (!folder_.isOpen()) return;
    Fl::repeat_timeout(kTickSeconds, onTick, this);
    const std::string troubleBefore = trouble_;
    std::error_code problem;
    const bool hadGreek = greek_.isOpen();
    if (!hadGreek && greekTrouble_.empty() && fs::exists(folder_.greekPath(), problem)) openGreek();
    refresh();
    if (greek_.isOpen() != hadGreek) {
        position_ = project().lastPosition();
        tellProject();
        updateBibleSoon();
    } else if (project().lastPosition() != position_ || trouble_ != troubleBefore) {
        workDone();
    }
}

void TranslationWorkspace::workDone() {
    position_ = project().lastPosition();
    tellWork();
    updateBibleSoon();
}

// --- The Bible module with the approved verses ----------------------------------

std::string TranslationWorkspace::bibleName() const {
    const std::string chosen = folder_.database().policy().text("bible_name");
    return ApprovedBible::isUsableName(chosen) ? chosen
                                                : ApprovedBible::nameFor(folder_.info().name);
}

/// Update it after whoever told us about the change has finished.
void TranslationWorkspace::updateBibleSoon() {
    Fl::remove_timeout(onUpdateBible, this);
    Fl::add_timeout(kSoonSeconds, onUpdateBible, this);
}

void TranslationWorkspace::onUpdateBible(void* data) {
    if (Fl::grab() || Fl::modal()) {
        // A menu or a dialog is open, and it may be a list of modules.
        Fl::repeat_timeout(kBusySeconds, onUpdateBible, data);
        return;
    }
    static_cast<TranslationWorkspace*>(data)->updateBible();
}

void TranslationWorkspace::updateBible() {
    if (!isReady()) return;
    const std::string name = bibleName();
    const bool wanted = app_->translationProjectSettings().makeBible;
    ApprovedBible::Changes changes;
    bool ok = false;
    if (wanted) {
        std::map<int, std::string> verses;
        for (const auto& [verse, result] : project().verseResults(kFirstVerse, kLastVerse)) {
            if (result.state == VerseState::Approved) verses[verse] = result.text;
        }
        ok = bible_.update({folder_.info().id, folder_.info().name, folder_.info().language, name},
                           verses, changes);
    } else {
        ok = bible_.remove(folder_.info().id, changes);
    }

    auto* window = app_->mainWindow();
    if (changes.modules) {
        verses_.clear();
        std::string instead = name;
        if (!wanted) {
            const auto bibles = app_->swordManager().getBibleModules();
            const auto shown = shownBibles();
            instead = !shown.empty() ? shown.front() : bibles.empty() ? "" : bibles.front().name;
        }
        if (window) window->bibleModulesChanged(changes.removed, instead);
        app_->refreshSearchIndexCatalog();
        if (window && wanted) {
            window->showTransientStatus(
                tr("The approved verses are in the Bible {name} now.", {{"name", name}}), 8);
        }
    }
    if (!changes.verses.empty()) {
        for (const int verse : changes.verses) verses_.erase({name, verse});
        app_->swordManager().clearRenderCaches();
        if (window) window->bibleTextChanged(name, isInFront(changes.verses));
    }
    if (wanted && bibleNeedsIndex(name) && !Fl::has_timeout(onIndexBible, this)) {
        Fl::add_timeout(kIndexSeconds, onIndexBible, this);
    }
    const std::string trouble = ok ? "" : bible_.lastError();
    if (trouble != bibleTrouble_) {
        bibleTrouble_ = trouble;
        tellWork();
    }
}

/// Whether the Bible pane is at a chapter with one of these verses.
bool TranslationWorkspace::isInFront(const std::set<int>& verses) const {
    const auto* pane = app_->mainWindow() ? app_->mainWindow()->biblePane() : nullptr;
    if (!pane) return false;
    const int chapter = verseFor(pane->currentBook() + " " +
                                 std::to_string(pane->currentChapter()) + ":1") / 1000;
    const auto first = verses.lower_bound(chapter * 1000);
    return chapter && first != verses.end() && *first / 1000 == chapter;
}

bool TranslationWorkspace::bibleNeedsIndex(const std::string& name) const {
    const auto* indexer = app_->searchIndexer();
    const long changed = ApprovedBible::changedAt(fs::path(defaultUserSwordDataPath()), name);
    return indexer && changed && changed >= indexer->indexedAt(name);
}

void TranslationWorkspace::onIndexBible(void* data) {
    auto* self = static_cast<TranslationWorkspace*>(data);
    if (!self->folder_.isOpen()) return;
    const std::string name = self->bibleName();
    if (self->bibleNeedsIndex(name)) self->app_->searchIndexer()->queueModuleIndex(name, true);
}

// --- Verses and people ---------------------------------------------------------

std::string TranslationWorkspace::reference(int verse) const {
    return verseKey(books_, verse);
}

int TranslationWorkspace::verseFor(const std::string& reference) const {
    const auto parsed = SwordManager::parseVerseRef(reference);
    if (parsed.book.empty() || parsed.chapter < 1) return 0;
    const auto wanted = scripture::bookLookupKeys(parsed.book);
    int number = 0;
    for (const auto& book : books_) {
        for (const auto& key : scripture::bookLookupKeys(book.name)) {
            for (const auto& other : wanted) {
                if (other == key) number = book.number;
                // Some Bibles say "Revelation of John".
                else if (!number && other.compare(0, key.size(), key) == 0) number = book.number;
            }
        }
    }
    const int verse = number * 1000000 + parsed.chapter * 1000 + std::max(1, parsed.verse);
    return number && !greek_.verseText(verse).empty() ? verse : 0;
}

std::string TranslationWorkspace::bibleText(const std::string& module, int verse) {
    const auto key = std::make_pair(module, verse);
    const auto known = verses_.find(key);
    if (known != verses_.end()) return known->second;
    return verses_[key] = readBibleText(*app_, module, books_, verse);
}

std::vector<std::string> TranslationWorkspace::shownBibles() const {
    std::vector<std::string> installed;
    for (const auto& module : app_->swordManager().getBibleModules()) {
        installed.push_back(module.name);
    }
    auto isInstalled = [&](const std::string& name) {
        return std::find(installed.begin(), installed.end(), name) != installed.end();
    };
    const auto& settings = app_->translationProjectSettings();
    std::vector<std::string> out;
    if (settings.biblesChosen) {
        std::copy_if(settings.bibles.begin(), settings.bibles.end(), std::back_inserter(out),
                     isInstalled);
        return out;
    }
    if (isInstalled("KJV")) out.push_back("KJV");
    for (const char* spanish : {"SpaRVG", "RVG", "SpaRV"}) {
        if (!isInstalled(spanish)) continue;
        out.push_back(spanish);
        break;
    }
    return out;
}

const std::string& TranslationWorkspace::person() const {
    return app_->translationProjectSettings().person;
}

bool TranslationWorkspace::changePerson() {
    std::set<std::string> known;
    if (folder_.isOpen()) {
        for (const auto& record : project().liveRecords(RecordKind::Person)) {
            known.insert(record.body.text("person"));
        }
    }
    auto settings = app_->translationProjectSettings();
    return PersonDialog(settings.person, known).open() && setPerson(settings.person);
}

bool TranslationWorkspace::setPerson(const std::string& name) {
    auto settings = app_->translationProjectSettings();
    settings.person = name;
    app_->setTranslationProjectSettings(settings);
    if (!folder_.isOpen()) return true;
    for (const auto& record : project().liveRecords(RecordKind::Person)) {
        if (record.body.text("person") == name) return true;
    }
    Json body = Json::object();
    body.set("person", name);
    body.set("name", name);
    if (project().add(makeRecord(RecordKind::Person, 0, name, body)) !=
        ProjectDatabase::AddResult::Added) {
        fl_alert("%s", project().lastError().c_str());
        return false;
    }
    return true;
}

bool TranslationWorkspace::mayManage(const char* refusal) {
    if (!folder_.isOpen() || project().setting(kOthersManage).empty()) return true;
    fl_message("%s", refusal);
    return false;
}

bool TranslationWorkspace::askPerson() {
    // The settings may have come from a file that somebody changed by hand.
    if (isUsableName(person())) return true;
    if (!changePerson()) return false;
    app_->savePreferences();
    tellProject();
    return true;
}

// --- The Project menu ----------------------------------------------------------

void TranslationWorkspace::showMenu(Fl_Widget* button) {
    std::vector<Action> actions;
    Fl_Group* before = Fl_Group::current();
    Fl_Group::current(nullptr);
    Fl_Menu_Button menu(button->x(), button->y(), button->w(), button->h());
    Fl_Group::current(before);
    ui_font::applyCurrentAppMenuFont(&menu);
    auto add = [&](const std::string& text, int flags, Action action) {
        // The number of the action travels with its item.
        actions.push_back(std::move(action));
        menu.add(text.c_str(), 0, nullptr, reinterpret_cast<void*>(actions.size()), flags);
    };
    const int ifOpen = folder_.isOpen() ? 0 : FL_MENU_INACTIVE;
    const int ifReady = isReady() ? 0 : FL_MENU_INACTIVE;

    const auto projects = ProjectFolder::projectsIn(projectsFolder());
    std::error_code problem;
    bool openIsThere = !folder_.isOpen();
    std::vector<std::pair<std::string, fs::path>> places(projects.begin(), projects.end());
    for (const auto& [name, path] : places) {
        openIsThere = openIsThere || fs::equivalent(path, folder_.path(), problem);
    }
    if (!openIsThere) places.emplace_back(folder_.info().name, folder_.path());
    for (std::size_t i = 0; i < places.size(); ++i) {
        const fs::path path = places[i].second;
        const bool current = folder_.isOpen() && fs::equivalent(path, folder_.path(), problem);
        const bool last = i + 1 == places.size();
        add(menuText(places[i].first),
            FL_MENU_RADIO | (current ? FL_MENU_VALUE : 0) | (last ? FL_MENU_DIVIDER : 0),
            [this, path, current] {
                if (!current) openFolder(path);
            });
    }
    add(tr("New Project..."), 0, [this] { newProject(); });
    add(tr("Open a Copy or Another Folder..."), FL_MENU_DIVIDER, [this] { openOther(); });
    add(tr("Agreed Words..."), ifReady, [this] {
        if (app_->mainWindow()) app_->mainWindow()->showAgreedWords();
    });
    add(tr("Review Page..."), 0, [this] { web_review::openDialog(*app_, *this); });
    add(tr("Sync with the Review Page"),
        web_review::isSetUp(*app_) ? ifReady | FL_MENU_DIVIDER
                                   : FL_MENU_INACTIVE | FL_MENU_DIVIDER,
        [this] { web_review::sync(*app_, *this); });
    add(tr("Save a Copy to Send..."), ifOpen, [this] { sendCopy(); });
    add(tr("Greek Text..."), ifOpen, [this] { chooseGreek(); });
    add(tr("Number of Reviewers..."), ifOpen, [this] { chooseReviewers(); });
    add(tr("Bible Module..."), ifOpen, [this] { chooseBible(); });
    add(tr("Your Name..."), FL_MENU_DIVIDER, [this] {
        if (changePerson()) tellProject();
    });
    const auto shown = shownBibles();
    for (const auto& module : app_->swordManager().getBibleModules()) {
        const bool on = std::find(shown.begin(), shown.end(), module.name) != shown.end();
        const std::string language =
            module.language.empty() ? trc("a language", "other") : module.language;
        add(tr("Bibles to Compare") + ("/" + menuText(language)) + "/" +
                menuText(module_choice::formatLabel(module)),
            FL_MENU_TOGGLE | (on ? FL_MENU_VALUE : 0),
            [this, name = module.name] { toggleBible(name); });
    }

    const Fl_Menu_Item* picked = menu.popup();
    const auto number = picked ? reinterpret_cast<std::size_t>(picked->user_data()) : 0;
    if (number == 0 || number > actions.size()) return;
    actions[number - 1]();
    app_->savePreferences();
}

void TranslationWorkspace::toggleBible(const std::string& module) {
    auto settings = app_->translationProjectSettings();
    settings.bibles = shownBibles();
    const auto found = std::find(settings.bibles.begin(), settings.bibles.end(), module);
    if (found != settings.bibles.end()) settings.bibles.erase(found);
    else settings.bibles.push_back(module);
    settings.biblesChosen = true;
    app_->setTranslationProjectSettings(settings);
    tellProject();
}

/// A folder for a new project that isn't in use yet.
fs::path TranslationWorkspace::freeFolder(const std::string& name) const {
    std::error_code problem;
    const std::string base = fileNameFor(name);
    fs::path out = projectsFolder() / fs::u8path(base);
    for (int i = 2; fs::exists(out, problem); ++i) {
        out = projectsFolder() / fs::u8path(base + " " + std::to_string(i));
    }
    return out;
}

fs::path TranslationWorkspace::findProject(const std::string& id) const {
    if (folder_.isOpen() && folder_.info().id == id) return folder_.path();
    for (const auto& [name, folder] : ProjectFolder::projectsIn(projectsFolder())) {
        ProjectInfo info;
        std::string error;
        if (ProjectFolder::readInfo(folder, info, error) && info.id == id) return folder;
    }
    return {};
}

bool TranslationWorkspace::hasProject(const std::string& id) const {
    return !findProject(id).empty();
}

bool TranslationWorkspace::openProject(const ProjectCopy& copy) {
    fs::path here = findProject(copy.info.id);
    std::error_code problem;
    std::string error;
    if (here.empty()) {
        here = freeFolder(copy.info.name);
        fs::create_directories(projectsFolder(), problem);
        if (!ProjectFolder::createFrom(copy, here, error)) {
            fl_alert("%s", error.c_str());
            return false;
        }
    }
    return (folder_.isOpen() && fs::equivalent(here, folder_.path(), problem)) || openFolder(here);
}

void TranslationWorkspace::newProject() {
    NewProject details{kDefaultName, person(), kDefaultLanguage, kDefaultCode, kDefaultStyle};
    if (!NewProjectDialog(details).open()) return;
    if (ProjectFolder::projectsIn(projectsFolder()).count(details.name)) {
        fl_alert("%s",
                 tr("There is already a project with this name. Open it, or choose another name."));
        return;
    }
    const fs::path path = freeFolder(details.name);
    std::error_code problem;
    std::string error;
    fs::create_directories(projectsFolder(), problem);
    if (!ProjectFolder::create(path, details.name, details.code, error)) {
        fl_alert("%s", error.c_str());
        return;
    }
    auto settings = app_->translationProjectSettings();
    settings.person = details.person;
    app_->setTranslationProjectSettings(settings);
    if (!openFolder(path)) return;

    Json person = Json::object();
    person.set("person", details.person);
    person.set("name", details.person);
    Json policy = Json::object();
    policy.set("reviewers", 1);
    policy.set("reviewers_flagged", 2);
    policy.set("language_name", details.language);
    policy.set("style", details.style);
    if (!project().addAll({makeRecord(RecordKind::Person, 0, details.person, person),
                           makeRecord(RecordKind::Policy, 0, details.person, policy)}, "").ok) {
        fl_alert("%s", project().lastError().c_str());
    }
    position_ = project().lastPosition();
    tellProject();
}

void TranslationWorkspace::openOther() {
    const std::string chosen = file_dialogs::openFile(
        tr("Open a Zip File, or the project.json of a Project's Folder"),
        tr("Translation Projects\t{*.zip,project.json,*.jsonl}"));
    if (chosen.empty()) return;
    const fs::path path = fs::u8path(chosen);
    const bool isFolder = path.filename() == ProjectFolder::kInfoFile;

    ProjectCopy copy;
    std::string error;
    if (!ProjectFolder::readCopy(path, copy, error)) {
        fl_alert("%s\n%s", path.u8string().c_str(), error.c_str());
        return;
    }
    // Is it a copy of a project that is here already?
    fs::path here;
    if (copy.info.id.empty()) {
        if (!folder_.isOpen()) {
            fl_alert("%s", tr("Open the project that this work belongs to first."));
            return;
        }
        here = folder_.path();
    } else {
        here = findProject(copy.info.id);
    }
    std::error_code problem;
    if (isFolder) {
        const fs::path folder = path.parent_path();
        const bool same = !here.empty() && fs::equivalent(folder, here, problem);
        int answer = 1;
        if (!here.empty() && !same) {
            answer = fl_choice(tr("You have the project \"%s\" already, in\n%s\n\nAdd the work in "
                                  "this folder to it, or work in this folder from now on?"),
                               tr("Cancel"), tr("Use This Folder"), tr("Add Its Work"),
                               copy.info.name.c_str(), here.u8string().c_str());
        }
        if (answer == 0) return;
        if (answer == 1) {
            if (!folder_.isOpen() || !fs::equivalent(folder, folder_.path(), problem)) {
                openFolder(folder);
            }
            return;
        }
    }
    if (here.empty()) {
        openProject(copy);
        return;
    }
    if (!folder_.isOpen() || !fs::equivalent(here, folder_.path(), problem)) {
        if (!openFolder(here)) return;
    }
    // A copy may bring the Greek text that is missing here, or a newer one.
    int edition = 0;
    if (!copy.greek.empty() && tryGreek(copy.greek, edition, error) &&
        (!greek_.isOpen() || edition > greek_.edition()) && !takeGreek(copy.greek, error) &&
        !error.empty()) {
        fl_alert("%s", error.c_str());
    }
    addWork(copy);
}

void TranslationWorkspace::addWork(const ProjectCopy& copy) {
    const auto trial = folder_.addCopy(copy, true);
    if (!trial.ok) {
        fl_alert("%s", trial.error.c_str());
        return;
    }
    const int unusable = static_cast<int>(trial.problems.size() + copy.problems.size());
    std::string text;
    if (unusable > 0) {
        text = "\n\n" + tr("Some of it can't be used: {problem}",
                           {{"problem",
                             trial.problems.empty() ? copy.problems[0] : trial.problems[0]}});
    }
    if (trial.added == 0) {
        fl_message(tr("There is nothing new in this copy. \"%s\" has all of its work already.%s"),
                   folder_.info().name.c_str(), text.c_str());
        return;
    }
    int byAi = 0;
    std::string people;
    for (const auto& [author, number] : trial.addedByAuthor) {
        if (author.compare(0, 4, "run:") == 0) byAi += number;
        else people += "\n    " + author + ": " + std::to_string(number);
    }
    if (byAi > 0) people += std::string("\n    ") + tr("AI drafts and checks:") + " " +
                            std::to_string(byAi);
    if (fl_choice(tr("Add this work to \"%s\"?\n%s\n\nWork that is here already stays as it is.%s"),
                  tr("Cancel"), tr("Add"), nullptr, folder_.info().name.c_str(), people.c_str(),
                  text.c_str()) != 1) {
        return;
    }
    const auto result = folder_.addCopy(copy, false);
    if (!result.ok) fl_alert("%s", result.error.c_str());
    workDone();
}

void TranslationWorkspace::sendCopy() {
    const std::string chosen = file_dialogs::saveFile(
        tr("Save a Copy to Send"), tr("Zip Files\t*.zip"),
        fileNameFor(folder_.info().name) + " " + today() + ".zip", ".zip");
    if (chosen.empty()) return;
    const fs::path path = fs::u8path(chosen);

    const int answer = fl_choice("%s", tr("Cancel"), tr("Has It Already"), tr("First Time"),
                                 tr("Does the person who gets this have the project already?"
                                    "\n\nSomebody who gets it for the first time also needs the "
                                    "Greek text. It makes the file about 6 MB larger."));
    if (answer == 0) return;
    if (!folder_.sendCopy(path, answer == 2)) {
        fl_alert("%s", folder_.lastError().c_str());
        return;
    }
    std::error_code problem;
    const auto size = fs::file_size(path, problem);
    fl_message(tr("The copy is ready (%s):\n%s\n\nIn Verdad, it is opened with \"Open a Copy or "
                  "Another Folder\" in the Project menu."),
               sizeText(problem ? 0 : size).c_str(), path.u8string().c_str());
}

void TranslationWorkspace::chooseGreek() {
    const fs::path chosen = fs::u8path(file_dialogs::openFile(
        tr("Choose the Greek Text (tr1894.sqlite3)"), tr("Greek Text\t*.sqlite3")));
    if (chosen.empty()) return;

    GreekSource check;
    std::string error;
    if (!check.open(chosen, error)) {
        fl_alert("%s", error.c_str());
        return;
    }
    check.close();
    std::error_code problem;
    if (fs::equivalent(chosen, folder_.greekPath(), problem)) return;
    std::string data;
    if (!readWholeFile(chosen, data, error) || !takeGreek(data, error)) {
        if (!error.empty()) fl_alert("%s", error.c_str());
    }
}

void TranslationWorkspace::chooseReviewers() {
    if (!mayManage(tr("In this project, only administrators of the review page can change how "
                      "many people review a verse."))) {
        return;
    }
    const ReviewPolicy before = project().reviewPolicy();
    ReviewPolicy policy = before;
    if (!ReviewersDialog(policy).open() || !askPerson()) return;
    if (policy.reviewers == before.reviewers &&
        policy.reviewersFlagged == before.reviewersFlagged) {
        return;
    }
    Json changes = Json::object();
    changes.set("reviewers", policy.reviewers);
    changes.set("reviewers_flagged", policy.reviewersFlagged);
    if (!project().changePolicy(person(), changes)) fl_alert("%s", project().lastError().c_str());
    workDone();
}

void TranslationWorkspace::chooseBible() {
    const std::string before = bibleName();
    std::string name = before;
    bool wanted = app_->translationProjectSettings().makeBible;
    auto problem = [this](const std::string& text) -> std::string {
        if (!ApprovedBible::isUsableName(text)) {
            return tr("The short name must begin with a letter. It can have up to 24 letters "
                      "(A to Z, without accents) and digits.");
        }
        for (const auto& module : app_->swordManager().getModules()) {
            if (module_choice::equalsIgnoreCaseAscii(module.name, text) &&
                !bible_.belongsTo(module.name, folder_.info().id)) {
                return tr("There is already a module with the short name {name}.",
                          {{"name", module.name}});
            }
        }
        return "";
    };
    if (!BibleDialog(wanted, name, problem).open()) return;
    if (name != before) {
        if (!mayManage(tr("In this project, only administrators of the review page can change "
                          "the short name of the Bible.")) ||
            !askPerson()) {
            return;
        }
        Json changes = Json::object();
        changes.set("bible_name", name);
        if (!project().changePolicy(person(), changes)) {
            fl_alert("%s", project().lastError().c_str());
        }
    }
    auto settings = app_->translationProjectSettings();
    settings.makeBible = wanted;
    app_->setTranslationProjectSettings(settings);
    workDone();
}

} // namespace verdad
