#include "ui/DraftWindow.h"

#include "app/VerdadApp.h"
#include "project/ChatClient.h"
#include "project/DraftLog.h"
#include "sword/SwordManager.h"
#include "ui/AiSettingsDialog.h"
#include "ui/BiblePane.h"
#include "ui/DraftLogWindow.h"
#include "ui/HtmlWidget.h"
#include "ui/MainWindow.h"
#include "ui/UiFontUtils.h"
#include "ui/WindowSizeKeeper.h"

#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Multiline_Input.H>
#include <FL/Fl_Progress.H>
#include <FL/Fl_Return_Button.H>
#include <FL/Fl_Text_Buffer.H>
#include <FL/Fl_Text_Display.H>
#include <FL/fl_ask.H>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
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
        setPlainLabel(title_, "Request " + std::to_string(shown_ + 1) + " of " +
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
    std::atomic<int> logged{0};       // requests that are in the log
    int shownInLog = 0;               // only for the window
    DraftSummary summary;             // read it only when done
};

template <void (DraftWindow::*Method)()>
void DraftWindow::on(Fl_Widget* widget) {
    widget->callback(
        [](Fl_Widget*, void* data) { (static_cast<DraftWindow*>(data)->*Method)(); }, this);
}

DraftWindow::DraftWindow(VerdadApp* app, std::shared_ptr<TranslationWorkspace> workspace)
    : Fl_Double_Window(900, 730, "Draft with AI")
    , app_(app)
    , workspace_(std::move(workspace)) {
    build();
    callback([](Fl_Widget* w, void*) { static_cast<DraftWindow*>(w)->requestClose(); });

    std::string error;
    if (!loadAiSettings(aiSettingsFile(), ai_, error)) fl_alert("%s", error.c_str());
    workspace_->addView(this);
    workspace_->start();
    projectChanged();
}

DraftWindow::~DraftWindow() {
    workspace_->removeView(this);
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

    form_ = new Fl_Group(0, 0, w(), 316);
    label(14, 12, 100, "Project");
    projectButton_ = new Fl_Button(118, 12, right - 118 - 200, 26);
    projectButton_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_CLIP);
    on<&DraftWindow::showProjectMenu>(projectButton_);
    auto* review = new Fl_Button(right - 192, 12, 192, 26, "Review Drafts");
    review->tooltip("Read, edit and approve the drafts of these chapters in the main window");
    on<&DraftWindow::review>(review);

    label(14, 46, 100, "AI model");
    modelBox_ = label(118, 46, right - 118 - 200, "");
    auto* settings = new Fl_Button(right - 192, 46, 192, 26, "AI Settings...");
    on<&DraftWindow::editAiSettings>(settings);

    label(14, 88, 100, "Book");
    book_ = new Fl_Choice(118, 88, 190, 26);
    on<&DraftWindow::changeBook>(book_);
    label(324, 88, 74, "Chapters");
    firstChapter_ = new Fl_Choice(398, 88, 66, 26);
    on<&DraftWindow::changeFirstChapter>(firstChapter_);
    auto* to = label(466, 88, 28, "to");
    to->align(FL_ALIGN_CENTER | FL_ALIGN_INSIDE);
    lastChapter_ = new Fl_Choice(496, 88, 66, 26);
    on<&DraftWindow::changeLastChapter>(lastChapter_);
    which_ = new Fl_Choice(580, 88, right - 580, 26);
    which_->add("Only verses that need a draft");
    which_->add("Also verses that aren't approved yet");
    which_->value(0);
    on<&DraftWindow::showPlan>(which_);

    label(14, 124, 100, "Style notes");
    style_ = new Fl_Multiline_Input(118, 124, right - 118, 84);
    style_->wrap(1);
    style_->tooltip("Given to the AI with every request, and kept in the project.");

    label(14, 218, 100, "Estimate");
    estimate_ = label(118, 218, 520, "");
    label(right - 226, 218, 140, "Stop at  $")->align(FL_ALIGN_RIGHT | FL_ALIGN_INSIDE);
    limit_ = new Fl_Input(right - 80, 218, 80, 26);
    limit_->value("5.00");
    limit_->tooltip("Drafting stops before a passage that would probably go over this. If the "
                    "model thinks longer than expected, that passage can still cost more.");

    preview_ = new Fl_Button(118, 254, 200, 30, "Show What Will Be Sent...");
    on<&DraftWindow::preview>(preview_);
    start_ = new Fl_Button(right - 260, 254, 140, 30, "Start Drafting");
    on<&DraftWindow::start>(start_);
    form_->end();

    log_ = new Fl_Button(326, 254, 120, 30, "Show Log...");
    log_->tooltip("Every request to the AI on this computer: how long it took, how much the "
                  "model thought, what it cost, and what came of it");
    on<&DraftWindow::showLog>(log_);
    stop_ = new Fl_Button(right - 112, 254, 112, 30, "Stop");
    on<&DraftWindow::stop>(stop_);
    progress_ = new Fl_Progress(14, 294, 200, 22);
    progress_->minimum(0);
    status_ = new Fl_Box(224, 296, right - 224, 52);
    status_->align(FL_ALIGN_TOP | FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);

    drafts_ = new HtmlWidget(14, 352, right - 14, h() - 366);
    // A click on a verse opens it in the Review tab.
    drafts_->setLinkCallback([this](const std::string& url) {
        if (url.compare(0, 6, "verse:") != 0 || !app_->mainWindow()) return;
        app_->mainWindow()->reviewTranslation(std::atoi(url.c_str() + 6));
        app_->mainWindow()->show();
    });
    std::ifstream css(app_->getDataDir() + "/master.css");
    if (css.is_open()) {
        drafts_->setMasterCSS(std::string(std::istreambuf_iterator<char>(css),
                                          std::istreambuf_iterator<char>()));
    }
    end();
    resizable(drafts_);
    size_range(820, 560);
    applyAppearance();
    new WindowSizeKeeper(*this, *app_, "draft");
}

void DraftWindow::applyAppearance() {
    ui_font::applyCurrentAppUiFont(this);
    const auto& palette = app_->themePalette();
    progress_->color(palette.panelBackground, palette.selectionBackground);
    drafts_->setStyleOverrideCss(app_->textStyleOverrideCss());
    if (logWindow_) logWindow_->applyAppearance();
    redraw();
}

fs::path DraftWindow::aiSettingsFile() const {
    return fs::path(app_->getConfigDir()) / "ai-services.conf";
}

fs::path DraftWindow::logFile() const {
    return fs::path(app_->getConfigDir()) / "drafting-log.jsonl";
}

void DraftWindow::open() {
    // Start where the user is reading, unless there is a choice already.
    if (!shown() && !worker_ && app_->mainWindow() && app_->mainWindow()->biblePane()) {
        const auto* bible = app_->mainWindow()->biblePane();
        const int verse = workspace_->verseFor(bible->currentBook() + " " +
                                               std::to_string(bible->currentChapter()) + ":1");
        const auto& books = workspace_->books();
        for (std::size_t i = 0; i < books.size(); ++i) {
            if (books[i].number != verse / 1000000) continue;
            book_->value(static_cast<int>(i));
            changeBook();
            firstChapter_->value(verse / 1000 % 1000 - 1);
            lastChapter_->value(verse / 1000 % 1000 - 1);
        }
        makeDrafter();
        showPlan();
        showDrafts(false);
    }
    show();
    take_focus();
}

bool DraftWindow::stopDrafting() {
    if (!worker_) return true;
    if (shown()) show();
    const int answer = fl_choice("Drafts are still being made. The ones that are ready "
                                 "are saved.\nStop now?",
                                 "Keep Drafting", "Stop", nullptr);
    if (answer != 1) return false;
    if (worker_) {
        worker_->stop = Drafter::Now;
        finish();
    }
    return true;
}

bool DraftWindow::requestClose() {
    if (!stopDrafting()) return false;
    if (logWindow_) logWindow_->hide();
    hide();
    return true;
}

// --- Project, Greek text and AI service --------------------------------------

void DraftWindow::showProjectMenu() {
    workspace_->showMenu(projectButton_);
}

void DraftWindow::makeDrafter() {
    drafter_.reset();
    if (!workspace_->isReady()) return;
    drafter_ = std::make_unique<Drafter>(
        workspace_->project(), workspace_->greek(),
        [this](int verse) { return workspace_->bibleText(kEnglishModule, verse); });
}

bool DraftWindow::leaveProject() {
    return stopDrafting();
}

void DraftWindow::projectChanged() {
    failures_.clear();
    makeDrafter();
    const auto& folder = workspace_->folder();
    style_->value(folder.isOpen() ? workspace_->project().policy().text("style").c_str() : "");
    fillBooks();
    showSetup();
}

void DraftWindow::workChanged() {
    if (!shown() || worker_) return;
    makeDrafter();
    const std::string status = status_->label() ? status_->label() : "";
    showPlan();
    if (whatIsMissing().empty()) status_->copy_label(status.c_str());
    showDrafts(true);
}

void DraftWindow::review() {
    int first = 0;
    int last = 0;
    selectVerses(first, last);
    if (!app_->mainWindow() || !workspace_->isReady() || !first) return;
    const auto verses = workspace_->greek().verses(first, last);
    if (verses.empty()) return;
    app_->mainWindow()->show();
    app_->mainWindow()->reviewTranslation(verses.front());
}

void DraftWindow::editAiSettings() {
    if (!AiSettingsDialog::open(aiSettingsFile())) return;
    std::string error;
    if (!loadAiSettings(aiSettingsFile(), ai_, error)) fl_alert("%s", error.c_str());
    showSetup();
}

// --- Choosing verses ---------------------------------------------------------

void DraftWindow::fillBooks() {
    const int before = std::max(0, book_->value());
    book_->clear();
    for (const auto& book : workspace_->books()) book_->add(book.name.c_str());
    if (!workspace_->books().empty()) book_->value(std::min(before, static_cast<int>(workspace_->books().size()) - 1));
    changeBook();
}

void DraftWindow::changeBook() {
    firstChapter_->clear();
    lastChapter_->clear();
    const int book = book_->value();
    if (book >= 0 && book < static_cast<int>(workspace_->books().size())) {
        for (int i = 1; i <= workspace_->books()[static_cast<std::size_t>(book)].chapters; ++i) {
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
    if (book < 0 || book >= static_cast<int>(workspace_->books().size())) return;
    const int base = workspace_->books()[static_cast<std::size_t>(book)].number * 1000000;
    first = base + (firstChapter_->value() + 1) * 1000;
    last = base + (lastChapter_->value() + 1) * 1000 + 999;
}

DraftOptions DraftWindow::options() const {
    DraftOptions out;
    selectVerses(out.firstVerse, out.lastVerse);
    out.redraft = which_->value() == 1;
    out.author = workspace_->person();
    const AiService& service = ai_.currentService();
    out.service = service.id;
    out.model = service.model;
    out.effort = service.effort;
    out.inputPrice = service.inputPrice;
    out.outputPrice = service.outputPrice;
    readLimit(out.spendingLimit);
    out.usualThinking =
        usualThinking(DraftLog(logFile()).entries(), out.service, out.model, out.effort);
    return out;
}

bool DraftWindow::readLimit(double& limit) const {
    std::string text = trimmedText(limit_->value());
    std::replace(text.begin(), text.end(), ',', '.');
    std::istringstream in(text);
    in.imbue(std::locale::classic());
    limit = 0.0;
    return in >> limit && in.eof() && limit > 0.0 && limit < 1e6;
}

// --- Showing things ----------------------------------------------------------

void DraftWindow::say(const std::string& text) {
    setPlainLabel(status_, text);
}

std::string DraftWindow::whatIsMissing() const {
    const std::string first = workspace_->whatIsMissing();
    if (!first.empty()) return first;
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
    const auto& folder = workspace_->folder();
    setPlainLabel(projectButton_, (folder.isOpen() ? folder.info().name : "Choose") +
                                      " \xE2\x96\xBE");
    const AiService& service = ai_.currentService();
    std::string model = service.name + ": " +
                        (service.model.empty() ? "no model chosen" : service.model);
    if (!service.activeKey().empty()) model += "  (key " + keyHint(service.activeKey()) + ")";
    else if (!service.keyPage.empty()) model += "  (no key)";
    setPlainLabel(modelBox_, model);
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
            text = countedText(estimate.verses, "verse", "verses") + " in " +
                   countedText(estimate.requests, "request", "requests");
            if (wanted.inputPrice >= 0.0 && wanted.outputPrice >= 0.0 && !wanted.model.empty()) {
                text += estimate.cost > 0.0 ? ", roughly " + dollars(estimate.cost) : ", free";
                if (estimate.most > estimate.cost * 1.3) {
                    text += ", at worst " + dollars(estimate.most);
                }
            }
        }
    }
    setPlainLabel(estimate_, text);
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
        const auto results = workspace_->project().verseResults(first, last);
        int chapter = 0;
        for (const int verse : workspace_->greek().verses(first, last)) {
            if (verse / 1000 != chapter) {
                chapter = verse / 1000;
                const std::string key = workspace_->reference(verse);
                html << "<h3 class=\"draft-chapter\">" << htmlText(key.substr(0, key.find(':')))
                     << "</h3>";
            }
            const auto found = results.find(verse);
            const VerseResult result = found == results.end() ? VerseResult() : found->second;
            const auto records = workspace_->project().recordsForVerse(verse);
            const std::string wording = currentWording(result, records);
            html << "<div class=\"draft-verse\"><a class=\"review-open\" href=\"verse:" << verse
                 << "\"><span class=\"draft-number\">" << verse % 1000 << "</span> "
                 << htmlText(wording) << " <span class=\"draft-state\">"
                 << verseStateText(result.state) << "</span></a></div>";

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

bool DraftWindow::saveStyle() {
    ProjectDatabase& project = workspace_->project();
    Json changes = Json::object();
    changes.set("style", trimmedText(style_->value()));
    if (project.changePolicy(workspace_->person(), changes)) return true;
    fl_alert("%s", project.lastError().c_str());
    return false;
}

void DraftWindow::preview() {
    if (!drafter_ || worker_ || !workspace_->askPerson() || !saveStyle()) return;
    showPlan();
    if (passages_.empty()) return;
    PreviewDialog(*drafter_, passages_, options(), ai_.currentService().url,
                  app_->textEditorFont(), app_->appearanceSettings().textFontSize)
        .open();
}

void DraftWindow::showLog() {
    if (!logWindow_) logWindow_ = std::make_unique<DraftLogWindow>(app_, logFile());
    logWindow_->open();
}

void DraftWindow::start() {
    if (!drafter_ || worker_ || !whatIsMissing().empty() || !workspace_->askPerson()) return;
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
    worker.thread = std::thread([&worker, wanted, client, app = app_,
                                 books = workspace_->books(), place = workspace_->folder().path(),
                                 index = workspace_->indexFolder(), log = DraftLog(logFile())] {
        auto work = [&]() -> DraftSummary {
            DraftSummary failed;
            failed.end = DraftSummary::End::Error;
            ProjectFolder folder;
            GreekSource source;
            if (!folder.open(place, index)) {
                failed.message = folder.lastError();
                return failed;
            }
            if (!source.open(folder.greekPath(), failed.message)) return failed;
            ProjectDatabase& database = folder.database();
            if (!database.setSource(source.version(), [&source](int verse) {
                    return source.fingerprint(verse);
                })) {
                failed.message = database.lastError();
                return failed;
            }
            Drafter drafter(database, source, [&](int verse) {
                return readBibleText(*app, kEnglishModule, books, verse);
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
                },
                [&](const DraftLogEntry& entry) {
                    // Drafting goes on without a log if it can't be written.
                    std::string error;
                    if (log.add(entry, error)) ++worker.logged;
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
    if (changed) {
        workspace_->workDone();
        showDrafts(true);
    }
    if (worker_->shownInLog != worker_->logged) {
        worker_->shownInLog = worker_->logged;
        if (logWindow_) logWindow_->refresh();
    }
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
    workspace_->workDone();
    makeDrafter();
    showPlan();
    showDrafts(true);

    std::string text = countedText(summary.saved, "verse", "verses") + " saved";
    if (summary.withProblems > 0) {
        text += ", " + std::to_string(summary.withProblems) + " with something to look at";
    }
    if (!summary.failed.empty()) {
        text += ", " + std::to_string(summary.failed.size()) + " without a draft";
    }
    text += ". " + dollars(summary.spent) + " spent.";
    if (summary.end == DraftSummary::End::Stopped) text = "Stopped. " + text;
    if (!summary.message.empty()) text += " " + summary.message;
    if (!summary.advice.empty()) text += " " + summary.advice;
    say(text);
    if (logWindow_) logWindow_->refresh();
}

} // namespace verdad
