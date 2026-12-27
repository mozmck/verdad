#include "ui/DraftWindow.h"

#include "app/VerdadApp.h"
#include "project/ChatClient.h"
#include "sword/SwordManager.h"
#include "ui/AiSettingsDialog.h"
#include "ui/BiblePane.h"
#include "ui/HtmlWidget.h"
#include "ui/MainWindow.h"
#include "ui/UiFontUtils.h"

#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Multiline_Input.H>
#include <FL/Fl_Native_File_Chooser.H>
#include <FL/Fl_Progress.H>
#include <FL/Fl_Return_Button.H>
#include <FL/Fl_Text_Buffer.H>
#include <FL/Fl_Text_Display.H>
#include <FL/fl_ask.H>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <locale>
#include <mutex>
#include <sstream>
#include <thread>

namespace verdad {
namespace {

namespace fs = std::filesystem;

constexpr double kPollSeconds = 0.2;
constexpr const char* kEnglishModule = "KJV";
constexpr const char* kGreekFile = "tr1894.sqlite3";

constexpr const char* kDefaultName = "Guaraní New Testament";
constexpr const char* kDefaultLanguage = "modern standard Paraguayan Guaraní";
constexpr const char* kDefaultCode = "gn";
constexpr const char* kDefaultStyle =
    "Use a fairly pure Guaraní. Prefer a native word to a Spanish loanword wherever ordinary "
    "readers know the native word. Keep a loanword that everybody uses when the native word "
    "is little known. Don't invent words.";

std::string trimmed(const char* value) {
    const std::string text = value ? value : "";
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return "";
    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

/// FLTK draws a symbol where a label has "@".
void setLabel(Fl_Widget* widget, const std::string& text) {
    std::string escaped;
    for (const char c : text) escaped += c == '@' ? "@@" : std::string(1, c);
    widget->copy_label(escaped.c_str());
    widget->redraw();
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

std::string dollars(double amount) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out.setf(std::ios::fixed);
    out.precision(2);
    out << amount;
    if (amount > 0.0 && amount < 0.005) return "less than $0.01";
    return "$" + out.str();
}

std::string counted(int number, const char* one, const char* many) {
    return std::to_string(number) + " " + (number == 1 ? one : many);
}

const char* stateText(VerseState state) {
    switch (state) {
    case VerseState::NoDraft: return "no draft";
    case VerseState::Recheck: return "the Greek has changed";
    case VerseState::ToReview: return "to review";
    case VerseState::ToSettle: return "to settle";
    case VerseState::Redraft: return "needs a new draft";
    case VerseState::SecondReview: return "needs a second review";
    case VerseState::Approved: return "approved";
    }
    return "";
}

/// A project's file is named after it, without anything a disk may refuse.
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

std::string verseKey(const std::vector<GreekBook>& books, int verse) {
    for (const auto& book : books) {
        if (book.number == verse / 1000000) {
            return book.name + " " + std::to_string(verse / 1000 % 1000) + ":" +
                   std::to_string(verse % 1000);
        }
    }
    return "";
}

std::string englishText(SwordManager& sword, const std::vector<GreekBook>& books, int verse) {
    std::string text = sword.getVersePlainText(kEnglishModule, verseKey(books, verse));
    std::string out;
    for (const char c : text) {
        const bool space = c == ' ' || c == '\n' || c == '\r' || c == '\t';
        if (!space) out += c;
        else if (!out.empty() && out.back() != ' ') out += ' ';
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

struct NewProject {
    std::string name;
    std::string person;
    std::string language;
    std::string code;
    std::string style;
};

/// Asks for the details of a new project.
class NewProjectDialog {
public:
    explicit NewProjectDialog(NewProject& project)
        : project_(project)
        , dialog_(620, 380, "New Translation Project") {
        dialog_.set_modal();
        name_ = input(16, "Project name", project.name);
        person_ = input(50, "Your name", project.person);
        person_->tooltip("Goes into the history of the project with everything you do.");
        language_ = input(84, "Translate into", project.language);
        language_->tooltip("Described the way you would to a translator.");
        code_ = input(118, "Language code", project.code);
        code_->tooltip("The short code of the language, such as gn for Guaraní.");
        label(152, "Style notes");
        style_ = new Fl_Multiline_Input(140, 152, 464, 110);
        style_->wrap(1);
        style_->value(project.style.c_str());
        auto* help = new Fl_Box(140, 268, 464, 50);
        help->align(FL_ALIGN_LEFT | FL_ALIGN_TOP | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
        setLabel(help, "The style notes are given to the AI. You can change them later.\n"
                       "The project is kept in \"translations\" in your user data folder.");

        auto* cancel = new Fl_Button(620 - 214, 336, 90, 28, "Cancel");
        cancel->callback([](Fl_Widget* w, void*) { w->window()->hide(); });
        auto* create = new Fl_Return_Button(620 - 116, 336, 100, 28, "Create");
        create->callback(
            [](Fl_Widget*, void* data) { static_cast<NewProjectDialog*>(data)->accept(); }, this);
        dialog_.end();
        ui_font::applyCurrentAppUiFont(&dialog_);
    }

    bool open() {
        dialog_.show();
        while (dialog_.shown()) Fl::wait();
        return accepted_;
    }

private:
    static void label(int y, const char* text) {
        auto* box = new Fl_Box(16, y, 120, 26, text);
        box->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    }

    static Fl_Input* input(int y, const char* text, const std::string& value) {
        label(y, text);
        auto* out = new Fl_Input(140, y, 464, 26);
        out->value(value.c_str());
        return out;
    }

    void accept() {
        NewProject out;
        out.name = trimmed(name_->value());
        out.person = trimmed(person_->value());
        out.language = trimmed(language_->value());
        out.code = trimmed(code_->value());
        out.style = trimmed(style_->value());
        if (out.name.empty() || !isUsableName(out.person) || out.language.empty() ||
            out.code.empty()) {
            fl_alert("Please fill in the project name, your name, the language and its code.");
            return;
        }
        project_ = out;
        accepted_ = true;
        dialog_.hide();
    }

    NewProject& project_;
    Fl_Double_Window dialog_;
    Fl_Input* name_ = nullptr;
    Fl_Input* person_ = nullptr;
    Fl_Input* language_ = nullptr;
    Fl_Input* code_ = nullptr;
    Fl_Multiline_Input* style_ = nullptr;
    bool accepted_ = false;
};

/// Shows the requests of a plan one by one.
class PreviewDialog {
public:
    PreviewDialog(const Drafter& drafter,
                  const std::vector<DraftPassage>& passages,
                  const DraftOptions& options,
                  const std::string& address,
                  Fl_Font font,
                  int fontSize)
        : drafter_(drafter)
        , passages_(passages)
        , options_(options)
        , address_(address)
        , dialog_(860, 680, "What Will Be Sent") {
        dialog_.set_modal();
        title_ = new Fl_Box(16, 10, 828, 26);
        title_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        text_ = new Fl_Text_Display(16, 42, 828, 588);
        text_->buffer(buffer_);
        text_->wrap_mode(Fl_Text_Display::WRAP_AT_BOUNDS, 0);
        previous_ = new Fl_Button(16, 640, 100, 28, "Previous");
        previous_->callback([](Fl_Widget*, void* data) {
            static_cast<PreviewDialog*>(data)->move(-1);
        }, this);
        next_ = new Fl_Button(124, 640, 100, 28, "Next");
        next_->callback([](Fl_Widget*, void* data) {
            static_cast<PreviewDialog*>(data)->move(1);
        }, this);
        auto* close = new Fl_Return_Button(754, 640, 90, 28, "Close");
        close->callback([](Fl_Widget* w, void*) { w->window()->hide(); });
        dialog_.end();
        dialog_.resizable(text_);
        ui_font::applyCurrentAppUiFont(&dialog_);
        text_->textfont(font);
        text_->textsize(fontSize);
        move(0);
    }

    ~PreviewDialog() { text_->buffer(nullptr); }

    void open() {
        dialog_.show();
        while (dialog_.shown()) Fl::wait();
    }

private:
    void move(int step) {
        shown_ += static_cast<std::size_t>(step);
        const DraftPassage& passage = passages_[shown_];
        const ChatRequest request = drafter_.request(passage, options_);
        setLabel(title_, "Request " + std::to_string(shown_ + 1) + " of " +
                             std::to_string(passages_.size()) + ": " +
                             drafter_.reference(passage));
        std::string text = "Sent to: " + address_ + "\nModel: " + request.model + "\n";
        if (!request.effort.empty()) text += "Thinking: " + request.effort + "\n";
        if (shown_ > 0) {
            text += "(Drafts of the verses before this passage are added when they are ready.)\n";
        }
        text += "\n=== Instructions ===\n\n" + request.instructions + "\n=== Text ===\n\n" +
                request.text;
        buffer_->text(text.c_str());
        text_->scroll(0, 0);
        shown_ > 0 ? previous_->activate() : previous_->deactivate();
        shown_ + 1 < passages_.size() ? next_->activate() : next_->deactivate();
    }

    const Drafter& drafter_;
    const std::vector<DraftPassage>& passages_;
    const DraftOptions& options_;
    std::string address_;
    std::size_t shown_ = 0;
    std::unique_ptr<Fl_Text_Buffer> ownedBuffer_ = std::make_unique<Fl_Text_Buffer>();
    Fl_Text_Buffer* buffer_ = ownedBuffer_.get();
    Fl_Double_Window dialog_;
    Fl_Box* title_ = nullptr;
    Fl_Text_Display* text_ = nullptr;
    Fl_Button* previous_ = nullptr;
    Fl_Button* next_ = nullptr;
};

} // namespace

/// What the drafting thread and the window share.
struct DraftWindow::Worker {
    std::thread thread;
    std::atomic<int> stop{Drafter::Continue};
    std::atomic<bool> done{false};
    std::mutex mutex;
    std::vector<DraftProgress> news;  // guarded by the mutex
    DraftSummary summary;             // read it only when done
};

template <void (DraftWindow::*Method)()>
void DraftWindow::on(Fl_Widget* widget) {
    widget->callback(
        [](Fl_Widget*, void* data) { (static_cast<DraftWindow*>(data)->*Method)(); }, this);
}

DraftWindow::DraftWindow(VerdadApp* app)
    : Fl_Double_Window(900, 760, "Draft with AI")
    , app_(app) {
    build();
    callback([](Fl_Widget* w, void*) { static_cast<DraftWindow*>(w)->requestClose(); });

    std::string error;
    if (!loadAiSettings(aiSettingsFile(), ai_, error)) fl_alert("%s", error.c_str());
    std::error_code problem;
    const fs::path greek = projectFolder() / kGreekFile;
    if (fs::exists(greek, problem)) openGreek(greek);
    const std::string last = app_->translationProjectSettings().projectPath;
    if (!last.empty() && fs::exists(last, problem)) openProject(last);
    fillBooks();
    showSetup();
}

DraftWindow::~DraftWindow() {
    Fl::remove_timeout(onPoll, this);
    if (worker_) {
        worker_->stop = Drafter::Now;
        worker_->thread.join();
    }
}

void DraftWindow::build() {
    const int right = w() - 14;
    auto label = [](int x, int y, int width, const char* text) {
        auto* box = new Fl_Box(x, y, width, 26, text);
        box->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        return box;
    };

    form_ = new Fl_Group(0, 0, w(), 346);
    label(14, 12, 100, "Project");
    projectBox_ = label(118, 12, right - 118 - 200, "");
    auto* create = new Fl_Button(right - 192, 12, 92, 26, "New...");
    on<&DraftWindow::newProject>(create);
    auto* choose = new Fl_Button(right - 92, 12, 92, 26, "Open...");
    on<&DraftWindow::chooseProject>(choose);

    label(14, 44, 100, "Greek text");
    greekBox_ = label(118, 44, right - 118 - 200, "");
    auto* greek = new Fl_Button(right - 192, 44, 192, 26, "Choose File...");
    on<&DraftWindow::chooseGreek>(greek);

    label(14, 76, 100, "AI model");
    modelBox_ = label(118, 76, right - 118 - 200, "");
    auto* settings = new Fl_Button(right - 192, 76, 192, 26, "AI Settings...");
    on<&DraftWindow::editAiSettings>(settings);

    label(14, 118, 100, "Book");
    book_ = new Fl_Choice(118, 118, 190, 26);
    on<&DraftWindow::changeBook>(book_);
    label(324, 118, 74, "Chapters");
    firstChapter_ = new Fl_Choice(398, 118, 66, 26);
    on<&DraftWindow::changeFirstChapter>(firstChapter_);
    auto* to = label(466, 118, 28, "to");
    to->align(FL_ALIGN_CENTER | FL_ALIGN_INSIDE);
    lastChapter_ = new Fl_Choice(496, 118, 66, 26);
    on<&DraftWindow::changeLastChapter>(lastChapter_);
    which_ = new Fl_Choice(580, 118, right - 580, 26);
    which_->add("Only verses that need a draft");
    which_->add("Also verses that aren't approved yet");
    which_->value(0);
    on<&DraftWindow::showPlan>(which_);

    label(14, 154, 100, "Style notes");
    style_ = new Fl_Multiline_Input(118, 154, right - 118, 84);
    style_->wrap(1);
    style_->tooltip("Given to the AI with every request, and kept in the project.");

    label(14, 248, 100, "Estimate");
    estimate_ = label(118, 248, 520, "");
    label(right - 226, 248, 140, "Stop at  $")->align(FL_ALIGN_RIGHT | FL_ALIGN_INSIDE);
    limit_ = new Fl_Input(right - 80, 248, 80, 26);
    limit_->value("5.00");
    limit_->tooltip("Drafting stops before a passage that would probably go over this.");

    preview_ = new Fl_Button(118, 284, 200, 30, "Show What Will Be Sent...");
    on<&DraftWindow::preview>(preview_);
    start_ = new Fl_Button(right - 260, 284, 140, 30, "Start Drafting");
    on<&DraftWindow::start>(start_);
    form_->end();

    stop_ = new Fl_Button(right - 112, 284, 112, 30, "Stop");
    on<&DraftWindow::stop>(stop_);
    progress_ = new Fl_Progress(14, 324, 200, 22);
    progress_->minimum(0);
    status_ = new Fl_Box(224, 320, right - 224, 40);
    status_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);

    drafts_ = new HtmlWidget(14, 366, right - 14, h() - 380);
    std::ifstream css(app_->getDataDir() + "/master.css");
    if (css.is_open()) {
        drafts_->setMasterCSS(std::string(std::istreambuf_iterator<char>(css),
                                          std::istreambuf_iterator<char>()));
    }
    end();
    resizable(drafts_);
    size_range(820, 560);
    applyAppearance();
}

void DraftWindow::applyAppearance() {
    ui_font::applyCurrentAppUiFont(this);
    const auto& palette = app_->themePalette();
    progress_->color(palette.panelBackground, palette.selectionBackground);
    drafts_->setStyleOverrideCss(app_->textStyleOverrideCss());
    redraw();
}

fs::path DraftWindow::projectFolder() const {
    return fs::path(app_->getUserDataDir()) / "translations";
}

fs::path DraftWindow::aiSettingsFile() const {
    return fs::path(app_->getConfigDir()) / "ai-services.conf";
}

void DraftWindow::open() {
    // Start where the user is reading, unless there is a choice already.
    if (!shown() && !worker_ && app_->mainWindow() && app_->mainWindow()->biblePane()) {
        const std::string name = app_->mainWindow()->biblePane()->currentBook();
        const int chapter = app_->mainWindow()->biblePane()->currentChapter();
        for (std::size_t i = 0; i < books_.size(); ++i) {
            if (books_[i].name != name || chapter < 1 || chapter > books_[i].chapters) continue;
            book_->value(static_cast<int>(i));
            changeBook();
            firstChapter_->value(chapter - 1);
            lastChapter_->value(chapter - 1);
        }
        showPlan();
        showDrafts(false);
    }
    show();
    take_focus();
}

bool DraftWindow::requestClose() {
    if (worker_) {
        if (shown()) show();
        const int answer = fl_choice("Drafts are still being made. The ones that are ready "
                                     "are saved.\nStop now?",
                                     "Keep Drafting", "Stop", nullptr);
        if (answer != 1) return false;
        if (worker_) {
            worker_->stop = Drafter::Now;
            finish();
        }
    }
    hide();
    return true;
}

// --- Project, Greek text and AI service --------------------------------------

void DraftWindow::newProject() {
    NewProject details{kDefaultName, app_->translationProjectSettings().person,
                       kDefaultLanguage, kDefaultCode, kDefaultStyle};
    if (!NewProjectDialog(details).open()) return;

    std::error_code problem;
    fs::create_directories(projectFolder(), problem);
    const fs::path path = projectFolder() / fs::u8path(fileNameFor(details.name) + ".vtp");
    if (fs::exists(path, problem)) {
        fl_alert("There is already a project with this name. Open it, or choose another name.");
        return;
    }

    Json person = Json::object();
    person.set("person", details.person);
    person.set("name", details.person);
    Json policy = Json::object();
    policy.set("reviewers", 1);
    policy.set("reviewers_flagged", 2);
    policy.set("language_name", details.language);
    policy.set("style", details.style);
    ProjectDatabase fresh;
    if (!fresh.create(path, details.name, details.code) ||
        !fresh.addAll({makeRecord(RecordKind::Person, 0, details.person, person),
                       makeRecord(RecordKind::Policy, 0, details.person, policy)}, "").ok) {
        fl_alert("%s", fresh.lastError().c_str());
        return;
    }
    fresh.close();
    app_->setTranslationProjectSettings({path.string(), details.person});
    openProject(path);
}

void DraftWindow::chooseProject() {
    Fl_Native_File_Chooser chooser;
    chooser.title("Open a Translation Project");
    chooser.type(Fl_Native_File_Chooser::BROWSE_FILE);
    chooser.filter("Translation Projects\t*.vtp");
    chooser.directory(projectFolder().u8string().c_str());
    if (chooser.show() != 0 || !chooser.filename()) return;
    openProject(fs::u8path(chooser.filename()));
}

bool DraftWindow::openProject(const fs::path& path) {
    ProjectDatabase check;
    if (!check.open(path)) {
        fl_alert("%s\n%s", path.u8string().c_str(), check.lastError().c_str());
        return false;
    }
    check.close();
    drafter_.reset();
    if (!project_.open(path)) {
        fl_alert("%s", project_.lastError().c_str());
        return false;
    }
    projectPath_ = path;
    failures_.clear();
    auto settings = app_->translationProjectSettings();
    settings.projectPath = path.string();
    app_->setTranslationProjectSettings(settings);
    app_->savePreferences();

    std::string style;
    for (const auto& policy : project_.liveRecords(RecordKind::Policy)) {
        if (!policy.body.text("style").empty()) style = policy.body.text("style");
    }
    style_->value(style.c_str());
    connectSource();
    showSetup();
    return true;
}

void DraftWindow::chooseGreek() {
    Fl_Native_File_Chooser chooser;
    chooser.title("Choose the Greek Text (tr1894.sqlite3)");
    chooser.type(Fl_Native_File_Chooser::BROWSE_FILE);
    chooser.filter("Greek Text\t*.sqlite3");
    if (chooser.show() != 0 || !chooser.filename()) return;

    const fs::path chosen = fs::u8path(chooser.filename());
    GreekSource check;
    std::string error;
    if (!check.open(chosen, error)) {
        fl_alert("%s", error.c_str());
        return;
    }
    check.close();
    // Keep a copy with the projects, so that it is found next time.
    const fs::path kept = projectFolder() / kGreekFile;
    std::error_code problem;
    fs::create_directories(projectFolder(), problem);
    if (!fs::equivalent(chosen, kept, problem)) {
        drafter_.reset();
        greek_.close();
        fs::copy_file(chosen, kept, fs::copy_options::overwrite_existing, problem);
        if (problem) fl_alert("The Greek text could not be copied to %s.", kept.u8string().c_str());
    }
    openGreek(fs::exists(kept, problem) ? kept : chosen);
    fillBooks();
    showSetup();
}

bool DraftWindow::openGreek(const fs::path& path) {
    drafter_.reset();
    std::string error;
    if (!greek_.open(path, error)) {
        fl_alert("%s\n%s", path.u8string().c_str(), error.c_str());
        return false;
    }
    greekPath_ = path;
    books_ = greek_.books();
    english_.clear();
    connectSource();
    return true;
}

void DraftWindow::editAiSettings() {
    if (!AiSettingsDialog::open(aiSettingsFile())) return;
    std::string error;
    if (!loadAiSettings(aiSettingsFile(), ai_, error)) fl_alert("%s", error.c_str());
    showSetup();
}

void DraftWindow::connectSource() {
    drafter_.reset();
    if (!project_.isOpen() || !greek_.isOpen()) return;
    if (!project_.setSource(greek_.version(),
                            [this](int verse) { return greek_.fingerprint(verse); })) {
        fl_alert("%s", project_.lastError().c_str());
        return;
    }
    drafter_ = std::make_unique<Drafter>(project_, greek_,
                                         [this](int verse) { return english(verse); });
}

std::string DraftWindow::english(int verse) {
    const auto known = english_.find(verse);
    if (known != english_.end()) return known->second;
    return english_[verse] = englishText(app_->swordManager(), books_, verse);
}

// --- Choosing verses ---------------------------------------------------------

void DraftWindow::fillBooks() {
    const int before = std::max(0, book_->value());
    book_->clear();
    for (const auto& book : books_) book_->add(book.name.c_str());
    if (!books_.empty()) book_->value(std::min(before, static_cast<int>(books_.size()) - 1));
    changeBook();
}

void DraftWindow::changeBook() {
    firstChapter_->clear();
    lastChapter_->clear();
    const int book = book_->value();
    if (book >= 0 && book < static_cast<int>(books_.size())) {
        for (int i = 1; i <= books_[static_cast<std::size_t>(book)].chapters; ++i) {
            firstChapter_->add(std::to_string(i).c_str());
            lastChapter_->add(std::to_string(i).c_str());
        }
        firstChapter_->value(0);
        lastChapter_->value(0);
    }
    showPlan();
    showDrafts(false);
}

void DraftWindow::changeFirstChapter() {
    lastChapter_->value(std::max(firstChapter_->value(), lastChapter_->value()));
    showPlan();
    showDrafts(false);
}

void DraftWindow::changeLastChapter() {
    firstChapter_->value(std::min(firstChapter_->value(), lastChapter_->value()));
    showPlan();
    showDrafts(false);
}

void DraftWindow::selectVerses(int& first, int& last) const {
    first = last = 0;
    const int book = book_->value();
    if (book < 0 || book >= static_cast<int>(books_.size())) return;
    const int base = books_[static_cast<std::size_t>(book)].number * 1000000;
    first = base + (firstChapter_->value() + 1) * 1000;
    last = base + (lastChapter_->value() + 1) * 1000 + 999;
}

DraftOptions DraftWindow::options() const {
    DraftOptions out;
    selectVerses(out.firstVerse, out.lastVerse);
    out.redraft = which_->value() == 1;
    out.author = app_->translationProjectSettings().person;
    const AiService& service = ai_.currentService();
    out.service = service.id;
    out.model = service.model;
    out.effort = service.effort;
    out.inputPrice = service.inputPrice;
    out.outputPrice = service.outputPrice;
    readLimit(out.spendingLimit);
    return out;
}

bool DraftWindow::readLimit(double& limit) const {
    std::string text = trimmed(limit_->value());
    std::replace(text.begin(), text.end(), ',', '.');
    std::istringstream in(text);
    in.imbue(std::locale::classic());
    limit = 0.0;
    return in >> limit && in.eof() && limit > 0.0 && limit < 1e6;
}

// --- Showing things ----------------------------------------------------------

void DraftWindow::say(const std::string& text) {
    setLabel(status_, text);
}

std::string DraftWindow::whatIsMissing() const {
    if (!project_.isOpen()) return "To begin, make a new project or open one.";
    if (!greek_.isOpen()) {
        return "Choose the Greek text next. It is the file tr1894.sqlite3.";
    }
    const AiService& service = ai_.currentService();
    if (service.activeKey().empty() && !service.keyPage.empty()) {
        return "Open the AI Settings next, and enter your API key.";
    }
    if (service.url.empty() || service.model.empty()) {
        return "Open the AI Settings next, and choose a model.";
    }
    if (!service.pricesKnown()) {
        return "The price of this model isn't known. Enter it in the AI Settings.";
    }
    return "";
}

void DraftWindow::showSetup() {
    setLabel(projectBox_, project_.isOpen() ? project_.name() : "None");
    setLabel(greekBox_, greek_.isOpen() ? greek_.textId() : "None");
    const AiService& service = ai_.currentService();
    std::string model = service.name + ": " +
                        (service.model.empty() ? "no model chosen" : service.model);
    if (!service.activeKey().empty()) model += "  (key " + keyHint(service.activeKey()) + ")";
    else if (!service.keyPage.empty()) model += "  (no key)";
    setLabel(modelBox_, model);
    showPlan();
    showDrafts(false);
}

void DraftWindow::showPlan() {
    if (worker_) return;
    passages_.clear();
    std::string text;
    const std::string missing = whatIsMissing();
    if (drafter_) {
        const DraftOptions wanted = options();
        passages_ = drafter_->plan(wanted);
        const DraftEstimate estimate = drafter_->estimate(passages_, wanted);
        if (passages_.empty()) {
            text = "Nothing to draft in these chapters";
        } else {
            text = counted(estimate.verses, "verse", "verses") + " in " +
                   counted(estimate.requests, "request", "requests");
            if (wanted.inputPrice >= 0.0 && wanted.outputPrice >= 0.0 && !wanted.model.empty()) {
                text += estimate.cost > 0.0 ? ", roughly " + dollars(estimate.cost) : ", free";
            }
        }
    }
    setLabel(estimate_, text);
    say(missing);
    const bool ready = drafter_ && !passages_.empty();
    ready ? preview_->activate() : preview_->deactivate();
    ready && missing.empty() ? start_->activate() : start_->deactivate();
    stop_->copy_label("Stop");
    stop_->deactivate();
    progress_->value(0);
}

void DraftWindow::showDrafts(bool keepPosition) {
    int first = 0;
    int last = 0;
    selectVerses(first, last);
    std::ostringstream html;
    html << "<html><body><div class=\"drafts\">";
    if (drafter_ && first) {
        const auto results = project_.verseResults(first, last);
        int chapter = 0;
        for (const int verse : greek_.verses(first, last)) {
            if (verse / 1000 != chapter) {
                chapter = verse / 1000;
                const std::string key = verseKey(books_, verse);
                html << "<h3 class=\"draft-chapter\">" << htmlText(key.substr(0, key.find(':')))
                     << "</h3>";
            }
            const auto found = results.find(verse);
            const VerseResult result = found == results.end() ? VerseResult() : found->second;
            const auto records = project_.recordsForVerse(verse);
            const std::string wording = currentWording(result, records);
            html << "<div class=\"draft-verse\"><span class=\"draft-number\">" << verse % 1000
                 << "</span> " << htmlText(wording) << " <span class=\"draft-state\">"
                 << stateText(result.state) << "</span></div>";

            // Notes about the wording that is shown.
            std::string shownId;
            for (const auto& record : records) {
                if (record.kind == RecordKind::Draft && record.body.text("text") == wording) {
                    shownId = record.id;
                }
            }
            for (const auto& record : records) {
                if (record.kind != RecordKind::Check || record.about() != shownId ||
                    record.body.text("result") == "pass") {
                    continue;
                }
                const bool serious = record.body.text("result") == "fail";
                html << "<div class=\"" << (serious ? "draft-problem" : "draft-note") << "\">"
                     << htmlText(record.body.text("message")) << "</div>";
            }
            const auto failure = failures_.find(verse);
            if (failure != failures_.end() && result.state == VerseState::NoDraft) {
                html << "<div class=\"draft-problem\">" << htmlText(failure->second) << "</div>";
            }
        }
    }
    html << "</div></body></html>";
    const int position = drafts_->scrollY();
    drafts_->setHtml(html.str());
    drafts_->setScrollY(keepPosition ? position : 0);
}

// --- Drafting ----------------------------------------------------------------

bool DraftWindow::askName() {
    auto settings = app_->translationProjectSettings();
    while (!isUsableName(settings.person)) {
        const char* name = fl_input("Your name, for the history of the project:");
        if (!name) return false;
        settings.person = trimmed(name);
        app_->setTranslationProjectSettings(settings);
    }
    return true;
}

bool DraftWindow::saveStyle() {
    const auto policies = project_.liveRecords(RecordKind::Policy);
    const std::string style = trimmed(style_->value());
    Json body = Json::object();
    std::vector<std::string> replaces;
    for (const auto& policy : policies) {
        for (std::size_t i = 0; i < policy.body.size(); ++i) {
            body.set(policy.body.keys()[i], policy.body.items()[i]);
        }
        replaces.push_back(policy.id);
    }
    // Settings that were changed on two computers become one again.
    if (policies.size() == 1 && body.text("style") == style) return true;
    const ReviewPolicy strictest = project_.reviewPolicy();
    body.set("reviewers", strictest.reviewers);
    body.set("reviewers_flagged", strictest.reviewersFlagged);
    body.set("style", style);
    const auto record = makeRecord(RecordKind::Policy, 0,
                                   app_->translationProjectSettings().person, body, replaces);
    if (project_.add(record) == ProjectDatabase::AddResult::Added) return true;
    fl_alert("%s", project_.lastError().c_str());
    return false;
}

void DraftWindow::preview() {
    if (!drafter_ || worker_ || !askName() || !saveStyle()) return;
    showPlan();
    if (passages_.empty()) return;
    PreviewDialog(*drafter_, passages_, options(), ai_.currentService().url,
                  app_->textEditorFont(), app_->appearanceSettings().textFontSize)
        .open();
}

void DraftWindow::start() {
    if (!drafter_ || worker_ || !whatIsMissing().empty() || !askName()) return;
    double limit = 0.0;
    if (!readLimit(limit)) {
        fl_alert("Enter the most you want to spend, such as 5.00.");
        return;
    }
    if (!saveStyle()) return;
    showPlan();
    if (passages_.empty()) return;

    failures_.clear();
    worker_ = std::make_unique<Worker>();
    Worker& worker = *worker_;
    const DraftOptions wanted = options();
    const AiService service = ai_.currentService();
    const ChatClient client(service.url, service.activeKey(),
                            [&worker] { return worker.stop == Drafter::Now; });
    SwordManager& sword = app_->swordManager();
    worker.thread = std::thread([&worker, &sword, wanted, client, project = projectPath_,
                                 greek = greekPath_, books = books_] {
        auto work = [&]() -> DraftSummary {
            DraftSummary failed;
            failed.end = DraftSummary::End::Error;
            GreekSource source;
            ProjectDatabase database;
            if (!source.open(greek, failed.message)) return failed;
            if (!database.open(project) ||
                !database.setSource(source.version(), [&source](int verse) {
                    return source.fingerprint(verse);
                })) {
                failed.message = database.lastError();
                return failed;
            }
            Drafter drafter(database, source, [&](int verse) {
                return englishText(sword, books, verse);
            });
            return drafter.run(
                wanted, [&](const ChatRequest& request) { return client.send(request); },
                [&](double seconds) {
                    const auto until = std::chrono::steady_clock::now() +
                                       std::chrono::duration<double>(seconds);
                    while (std::chrono::steady_clock::now() < until) {
                        if (worker.stop != Drafter::Continue) return false;
                        std::this_thread::sleep_for(std::chrono::milliseconds(50));
                    }
                    return true;
                },
                worker.stop,
                [&](const DraftProgress& progress) {
                    const std::lock_guard<std::mutex> lock(worker.mutex);
                    worker.news.push_back(progress);
                });
        };
        try {
            worker.summary = work();
        } catch (const std::exception& problem) {
            worker.summary.end = DraftSummary::End::Error;
            worker.summary.message = std::string("Something went wrong: ") + problem.what();
        }
        worker.done = true;
    });

    form_->deactivate();
    stop_->activate();
    progress_->maximum(static_cast<float>(drafter_->estimate(passages_, wanted).verses));
    progress_->value(0);
    say("Starting...");
    Fl::add_timeout(kPollSeconds, onPoll, this);
}

void DraftWindow::stop() {
    if (!worker_) return;
    if (worker_->stop == Drafter::Continue) {
        worker_->stop = Drafter::AfterPassage;
        stop_->copy_label("Stop Now");
        say("Stopping after this passage. \"Stop Now\" doesn't wait for the answer, but it "
            "may still be charged.");
    } else {
        worker_->stop = Drafter::Now;
        stop_->deactivate();
        say("Stopping...");
    }
}

void DraftWindow::onPoll(void* data) {
    static_cast<DraftWindow*>(data)->poll();
}

void DraftWindow::poll() {
    if (!worker_) return;
    std::vector<DraftProgress> news;
    {
        const std::lock_guard<std::mutex> lock(worker_->mutex);
        news.swap(worker_->news);
    }
    bool changed = false;
    for (const auto& item : news) {
        progress_->maximum(static_cast<float>(std::max(1, item.versesTotal)));
        progress_->value(static_cast<float>(item.versesDone));
        changed = changed || item.kind == DraftProgress::Kind::Saved;
        if (worker_->stop != Drafter::Continue) continue;
        std::string text = item.passage.empty() ? item.message
                                                : item.passage + ": " + item.message;
        if (item.kind == DraftProgress::Kind::Saved) text = item.passage + ": saved.";
        say(text + "  " + dollars(item.spent) + " so far.");
    }
    if (changed) showDrafts(true);
    if (worker_->done) {
        finish();
        return;
    }
    Fl::repeat_timeout(kPollSeconds, onPoll, this);
}

void DraftWindow::finish() {
    if (!worker_) return;
    Fl::remove_timeout(onPoll, this);
    worker_->thread.join();
    const DraftSummary summary = worker_->summary;
    worker_.reset();
    form_->activate();
    failures_ = summary.failed;
    connectSource();
    showPlan();
    showDrafts(true);

    std::string text = counted(summary.saved, "verse", "verses") + " saved";
    if (summary.withProblems > 0) {
        text += ", " + std::to_string(summary.withProblems) + " with something to look at";
    }
    if (!summary.failed.empty()) {
        text += ", " + std::to_string(summary.failed.size()) + " without a draft";
    }
    text += ". " + dollars(summary.spent) + " spent.";
    if (summary.end == DraftSummary::End::Stopped) text = "Stopped. " + text;
    if (!summary.message.empty()) text += " " + summary.message;
    say(text);
}

} // namespace verdad
