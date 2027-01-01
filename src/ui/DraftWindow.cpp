#include "ui/DraftWindow.h"

#include "app/VerdadApp.h"
#include "app/BookNames.h"
#include "app/Translations.h"
#include "project/ChatClient.h"
#include "project/DraftLog.h"
#include "project/DraftText.h"
#include "project/Reviewer.h"
#include "sword/SwordManager.h"
#include "ui/AiSettingsDialog.h"
#include "ui/BiblePane.h"
#include "ui/DraftLogWindow.h"
#include "ui/HtmlWidget.h"
#include "ui/LabelFit.h"
#include "ui/MainWindow.h"
#include "ui/TextInput.h"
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
#include <set>
#include <sstream>
#include <thread>
#include <utility>

namespace verdad {
namespace {

namespace fs = std::filesystem;

constexpr double kPollSeconds = 0.2;
constexpr int kWidth = 900;  // before the user changes the size
constexpr int kRowsTop = 294;
constexpr int kRowH = 24;
constexpr const char* kEnglishModule = "KJV";

/// Such as ", roughly $0.94, at worst $2.66".
std::string costText(const DraftEstimate& estimate) {
    if (estimate.cost <= 0.0) return std::string(", ") + tr("free");
    std::string text = ", " + tr("roughly {amount}", {{"amount", dollars(estimate.cost)}});
    if (estimate.most > estimate.cost * 1.3) {
        text += ", " + tr("at worst {amount}", {{"amount", dollars(estimate.most)}});
    }
    return text;
}

std::string requestCount(int count) {
    return trn("{n} request", "{n} requests", count);
}

/// What a plan comes to, such as "45 verses in 4 requests, roughly $0.94".
std::string planText(const DraftEstimate& estimate) {
    if (estimate.requests == 0) return tr("Nothing to draft in these chapters");
    return trn("{n} verse in {requests}", "{n} verses in {requests}", estimate.verses,
               {{"requests", requestCount(estimate.requests)}}) +
           costText(estimate);
}

std::string soFarText(double amount) {
    return tr("{amount} so far.", {{"amount", dollars(amount)}});
}

std::string spentText(double amount) {
    return tr("{amount} spent.", {{"amount", dollars(amount)}});
}

/// What a model has saved and spent.
std::string resultText(const DraftSummary& summary) {
    std::string text = trn("{n} verse saved", "{n} verses saved", summary.saved);
    if (summary.withProblems > 0) {
        text += ", " + trn("{n} with something to look at", "{n} with something to look at",
                           summary.withProblems);
    }
    if (!summary.failed.empty()) {
        text += ", " + trn("{n} without a draft", "{n} without a draft",
                           static_cast<long long>(summary.failed.size()));
    }
    text += ". " + spentText(summary.spent);
    switch (summary.end) {
    case DraftSummary::End::Stopped: return tr("Stopped.") + (" " + text);
    case DraftSummary::End::SpendingLimit: return tr("Spending limit reached.") + (" " + text);
    case DraftSummary::End::Error: return tr("Stopped early.") + (" " + text);
    case DraftSummary::End::Finished: break;
    }
    return text;
}

/// Why a model stopped early, or what to do better next time.
std::string adviceText(const DraftSummary& summary) {
    return summary.message + (summary.message.empty() || summary.advice.empty() ? "" : " ") +
           summary.advice;
}

/// The result in the line of one of several models. What went wrong comes first,
/// because the line may be too short for everything.
std::string lineText(const DraftSummary& summary) {
    if (summary.end != DraftSummary::End::Error) return resultText(summary);
    return summary.message + " " + resultText(summary);
}

/// A request that would be sent.
struct PlannedRequest {
    const DraftPassage* passage = nullptr;
    const DraftOptions* options = nullptr;
    std::string address;
    bool isFirst = false;  // of its model
};

/// Shows the requests of a plan one by one.
class PreviewDialog {
public:
    PreviewDialog(const Drafter& drafter,
                  std::vector<PlannedRequest> requests,
                  Fl_Font font,
                  int fontSize)
        : drafter_(drafter)
        , requests_(std::move(requests))
        , dialog_(860, 680, tr("What Will Be Sent")) {
        dialog_.set_modal();
        title_ = new Fl_Box(16, 10, 828, 26);
        title_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        text_ = new Fl_Text_Display(16, 42, 828, 588);
        text_->buffer(buffer_);
        text_->wrap_mode(Fl_Text_Display::WRAP_AT_BOUNDS, 0);
        previous_ = new Fl_Button(16, 640, 100, 28, tr("Previous"));
        previous_->callback([](Fl_Widget*, void* data) {
            static_cast<PreviewDialog*>(data)->move(-1);
        }, this);
        next_ = new Fl_Button(124, 640, 100, 28, tr("Next"));
        next_->callback([](Fl_Widget*, void* data) {
            static_cast<PreviewDialog*>(data)->move(1);
        }, this);
        auto* close = new Fl_Return_Button(754, 640, 90, 28, tr("Close"));
        close->callback([](Fl_Widget* w, void*) { w->window()->hide(); });
        dialog_.end();
        dialog_.resizable(text_);
        ui_font::applyCurrentAppUiFont(&dialog_);
        fitButtons(dialog_);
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
        const PlannedRequest& planned = requests_[shown_];
        const ChatRequest request = drafter_.request(*planned.passage, *planned.options);
        setPlainLabel(title_, tr("Request {number} of {all}: {verses}, {model}",
                                 {{"number", std::to_string(shown_ + 1)},
                                  {"all", std::to_string(requests_.size())},
                                  {"verses", referenceText(drafter_.reference(*planned.passage))},
                                  {"model", draftingModelName(request.model, request.effort)}}));
        std::string text = tr("Sent to: {address}\nModel: {model}",
                              {{"address", planned.address}, {"model", request.model}}) +
                           "\n";
        if (!request.effort.empty()) {
            text += tr("Thinking: {amount}", {{"amount", tr(request.effort.c_str())}}) + "\n";
        }
        if (!planned.isFirst) {
            text += std::string(tr("(This model's drafts of the verses before this passage are "
                                   "added when they are ready.)")) +
                    "\n";
        }
        text += std::string("\n=== ") + tr("Instructions") + " ===\n\n" + request.instructions +
                "\n=== " + tr("Text") + " ===\n\n" + request.text;
        buffer_->text(text.c_str());
        text_->scroll(0, 0);
        shown_ > 0 ? previous_->activate() : previous_->deactivate();
        shown_ + 1 < requests_.size() ? next_->activate() : next_->deactivate();
    }

    const Drafter& drafter_;
    std::vector<PlannedRequest> requests_;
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

/// What the drafting thread of a model and the window share.
struct DraftWindow::Worker {
    std::size_t model = 0;  // in models_
    std::thread thread;
    std::atomic<int> stop{Drafter::Continue};
    std::atomic<bool> done{false};
    std::mutex mutex;
    std::vector<DraftProgress> news;  // guarded by the mutex
    std::atomic<int> logged{0};       // requests that are in the log
    double spent = 0.0;               // only for the window, like the next one
    bool finished = false;
    DraftSummary summary;             // read it only when done
};

template <void (DraftWindow::*Method)()>
void DraftWindow::on(Fl_Widget* widget) {
    widget->callback(
        [](Fl_Widget*, void* data) { (static_cast<DraftWindow*>(data)->*Method)(); }, this);
}

DraftWindow::DraftWindow(VerdadApp* app, std::shared_ptr<TranslationWorkspace> workspace)
    : Fl_Double_Window(kWidth, 730, tr("Draft with AI"))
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
    for (auto& worker : workers_) worker->stop = Drafter::Now;
    for (auto& worker : workers_) {
        if (worker->thread.joinable()) worker->thread.join();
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
    label(14, 12, 100, tr("Project"));
    projectButton_ = new Fl_Button(118, 12, right - 118 - 200, 26);
    projectButton_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_CLIP);
    on<&DraftWindow::showProjectMenu>(projectButton_);
    auto* review = new Fl_Button(right - 192, 12, 192, 26, tr("Review Drafts"));
    review->tooltip(tr("Read, edit and approve the drafts of these chapters in the main window"));
    on<&DraftWindow::review>(review);

    label(14, 46, 100, tr("AI model"));
    modelBox_ = label(118, 46, right - 118 - 200, "");
    auto* settings = new Fl_Button(right - 192, 46, 192, 26, tr("AI Settings..."));
    on<&DraftWindow::editAiSettings>(settings);

    label(14, 88, 100, tr("Book"));
    book_ = new Fl_Choice(118, 88, 190, 26);
    on<&DraftWindow::changeBook>(book_);
    label(324, 88, 74, tr("Chapters"));
    firstChapter_ = new Fl_Choice(398, 88, 66, 26);
    on<&DraftWindow::changeFirstChapter>(firstChapter_);
    auto* to = label(466, 88, 28, trc("from chapter 1 to 3", "to"));
    to->align(FL_ALIGN_CENTER | FL_ALIGN_INSIDE);
    lastChapter_ = new Fl_Choice(496, 88, 66, 26);
    on<&DraftWindow::changeLastChapter>(lastChapter_);
    which_ = new Fl_Choice(580, 88, right - 580, 26);
    which_->add(tr("Verses the model hasn't drafted yet"));  // in the order of DraftVerses
    which_->add(tr("Only verses without any draft"));
    which_->add(tr("All verses that aren't approved yet"));
    which_->value(0);
    on<&DraftWindow::changePlan>(which_);

    label(14, 124, 100, tr("Style notes"));
    style_ = new MultilineTextInput(118, 124, right - 118, 84);
    style_->wrap(1);
    style_->tooltip(tr("Given to the AI with every request, and kept in the project."));

    label(14, 218, 100, tr("Estimate"));
    estimate_ = label(118, 218, 520, "");
    label(right - 226, 218, 140, tr("Stop at  $"))->align(FL_ALIGN_RIGHT | FL_ALIGN_INSIDE);
    limit_ = new Fl_Input(right - 80, 218, 80, 26);
    limit_->value("5.00");
    limit_->tooltip(tr("For all models together. Drafting stops before a passage that would "
                       "probably go over this. If a model thinks longer than expected, that "
                       "passage can still cost more."));

    preview_ = new Fl_Button(118, 254, 200, 30, tr("Show What Will Be Sent..."));
    on<&DraftWindow::preview>(preview_);
    start_ = new Fl_Button(right - 260, 254, 140, 30, tr("Start Drafting"));
    on<&DraftWindow::start>(start_);
    form_->end();

    log_ = new Fl_Button(326, 254, 120, 30, tr("Show Log..."));
    log_->tooltip(tr("Every request to the AI on this computer: how long it took, how much the "
                     "model thought, what it cost, and what came of it"));
    on<&DraftWindow::showLog>(log_);
    stop_ = new Fl_Button(right - 112, 254, 112, 30, tr("Stop"));
    on<&DraftWindow::stop>(stop_);
    progress_ = new Fl_Progress(0, 0, 0, 0);  // layoutRows() places these
    progress_->minimum(0);
    status_ = new Fl_Box(0, 0, 0, 0);
    status_->align(FL_ALIGN_TOP | FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
    for (Row& row : rows_) {
        row.name = new Fl_Box(0, 0, 0, 0);
        row.progress = new Fl_Progress(0, 0, 0, 0);
        row.progress->minimum(0);
        row.text = new Fl_Box(0, 0, 0, 0);
        for (Fl_Box* box : {row.name, row.text}) {
            box->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_CLIP);
        }
    }

    drafts_ = new HtmlWidget(14, 352, right - 14, h() - 366);
    // A click on a verse opens it in the Review tab.
    drafts_->setLinkCallback([this](const std::string& url) {
        const auto colon = url.find(':');
        const std::string kind = url.substr(0, colon);
        if ((kind != "verse" && kind != "compare") || !app_->mainWindow()) return;
        app_->mainWindow()->reviewTranslation(std::atoi(url.c_str() + colon + 1),
                                              kind == "compare");
        app_->mainWindow()->show();
    });
    layoutRows();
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

void DraftWindow::layoutRows() {
    // Everything is placed anew, because the window may have another size than
    // the last time, and what was hidden then was stretched with it. The
    // positions from left to right are those in a window that is kWidth wide.
    auto place = [this](Fl_Widget* widget, int left, int y, int right, int height) {
        const int x = left * w() / kWidth;
        widget->resize(x, y, right * w() / kWidth - x, height);
    };
    const std::size_t count = models_.size() > 1 ? models_.size() : 0;
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        const int y = kRowsTop + static_cast<int>(i) * kRowH;
        Row& row = rows_[i];
        place(row.name, 14, y, 294, kRowH - 2);
        place(row.progress, 300, y + 1, 410, kRowH - 5);
        place(row.text, 418, y, kWidth - 14, kRowH - 2);
        for (Fl_Widget* widget : {static_cast<Fl_Widget*>(row.name),
                                  static_cast<Fl_Widget*>(row.progress),
                                  static_cast<Fl_Widget*>(row.text)}) {
            i < count ? widget->show() : widget->hide();
        }
    }
    place(progress_, 14, kRowsTop, 214, 22);
    count ? progress_->hide() : progress_->show();
    const int top = count ? kRowsTop + static_cast<int>(count) * kRowH + 4 : kRowsTop + 2;
    place(status_, count ? 14 : 224, top, kWidth - 14, 52);
    drafts_->resize(14, top + 56, w() - 28, h() - 14 - (top + 56));
    init_sizes();
    redraw();
}

void DraftWindow::applyAppearance() {
    ui_font::applyCurrentAppUiFont(this);
    fitButtons(*this);
    // These are in one row, but not in one group.
    const int left = preview_->x();
    const int right = w() - 14;
    const auto place = [this](Fl_Button* button, int x, int width) {
        button->resize(x, preview_->y(), width, preview_->h());
    };
    place(preview_, left, fittingWidth(*preview_, 200));
    place(log_, left + preview_->w() + 8, fittingWidth(*log_, 120));
    const int stopW = fittingWidth(*stop_, 112);
    const int startW = fittingWidth(*start_, 140);
    place(stop_, right - stopW, stopW);
    place(start_, right - stopW - 8 - startW, startW);
    form_->init_sizes();
    init_sizes();
    const auto& palette = app_->themePalette();
    progress_->color(palette.panelBackground, palette.selectionBackground);
    for (auto& row : rows_) {
        row.progress->color(palette.panelBackground, palette.selectionBackground);
    }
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
    if (!shown() && workers_.empty() && app_->mainWindow() && app_->mainWindow()->biblePane()) {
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
        changePlan();
        showDrafts(false);
    }
    show();
    take_focus();
}

bool DraftWindow::stopDrafting() {
    if (workers_.empty()) return true;
    if (shown()) show();
    const int answer = fl_choice("%s", tr("Keep Drafting"), tr("Stop"), nullptr,
                                 tr("Drafts are still being made. The ones that are ready "
                                    "are saved.\nStop now?"));
    if (answer != 1) return false;
    if (!workers_.empty()) {
        for (auto& worker : workers_) worker->stop = Drafter::Now;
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
    results_.clear();
    makeDrafter();
    const auto& folder = workspace_->folder();
    style_->value(folder.isOpen() ? workspace_->project().policy().text("style").c_str() : "");
    fillBooks();
    showSetup();
}

void DraftWindow::workChanged() {
    if (!shown() || !workers_.empty()) return;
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
    results_.clear();
    showSetup();
}

// --- Choosing verses ---------------------------------------------------------

void DraftWindow::fillBooks() {
    const int before = std::max(0, book_->value());
    book_->clear();
    for (const auto& book : workspace_->books()) book_->add(referenceText(book.name).c_str());
    const int count = static_cast<int>(workspace_->books().size());
    if (count > 0) book_->value(std::min(before, count - 1));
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
    changePlan();
    showDrafts(false);
}

void DraftWindow::changeFirstChapter() {
    lastChapter_->value(std::max(firstChapter_->value(), lastChapter_->value()));
    changePlan();
    showDrafts(false);
}

void DraftWindow::changeLastChapter() {
    firstChapter_->value(std::min(firstChapter_->value(), lastChapter_->value()));
    changePlan();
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

void DraftWindow::planModels() {
    models_.clear();
    const auto log = DraftLog(logFile()).entries();
    int place = 1;
    for (std::size_t i = 0; i < ai_.models.size(); ++i) {
        const DraftingModel& chosen = ai_.models[i];
        if (!chosen.on) continue;
        Model model;
        model.number = i;
        model.name = chosen.model.empty() ? tr("Model {n}", {{"n", std::to_string(i + 1)}})
                                          : draftingModelName(chosen.model, chosen.effort);
        model.problem = ai_.problemWith(i);
        DraftOptions& options = model.options;
        selectVerses(options.firstVerse, options.lastVerse);
        options.which = static_cast<DraftVerses>(which_->value());
        options.author = workspace_->person();
        options.service = chosen.service;
        options.model = chosen.model;
        options.effort = chosen.effort;
        options.inputPrice = chosen.inputPrice;
        options.outputPrice = chosen.outputPrice;
        options.usualThinking =
            usualThinking(log, options.service, options.model, options.effort);
        if (model.problem.empty()) {
            options.place = place++;
            if (drafter_) {
                model.passages = drafter_->plan(options);
                model.estimate = drafter_->estimate(model.passages, options);
            }
        }
        models_.push_back(std::move(model));
    }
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

Fl_Progress* DraftWindow::progressOf(std::size_t model) const {
    return models_.size() > 1 ? rows_[model].progress : progress_;
}

void DraftWindow::sayFor(std::size_t model, const std::string& text) {
    if (models_.size() < 2) return say(text);
    setPlainLabel(rows_[model].text, text);
    // The line may be too short for all of it.
    rows_[model].text->copy_tooltip(text.c_str());
}

std::string DraftWindow::whatIsMissing() const {
    const std::string first = workspace_->whatIsMissing();
    if (!first.empty()) return first;
    if (models_.empty()) return tr("Open the AI Settings next, and check a model.");
    std::string skipped;
    for (const auto& model : models_) {
        if (model.problem.empty()) return "";
        skipped += (skipped.empty() ? "" : ", ") + model.problem;
    }
    return tr("Open the AI Settings next. The model can't be used: {problem}.",
              {{"problem", skipped}});
}

void DraftWindow::showSetup() {
    const auto& folder = workspace_->folder();
    setPlainLabel(projectButton_, (folder.isOpen() ? folder.info().name : tr("Choose")) +
                                      std::string(" \xE2\x96\xBE"));
    showPlan();
    showDrafts(false);
}

void DraftWindow::changePlan() {
    results_.clear();
    showPlan();
}

void DraftWindow::showPlan() {
    if (!workers_.empty()) return;
    const std::size_t before = models_.size();
    planModels();
    if (models_.size() != before) layoutRows();

    DraftEstimate all;
    int usable = 0;
    for (std::size_t i = 0; i < models_.size(); ++i) {
        const Model& model = models_[i];
        const auto result = results_.find(model.number);
        if (result == results_.end()) progressOf(i)->value(0);
        if (models_.size() > 1) {
            setPlainLabel(rows_[i].name, model.name);
            rows_[i].name->copy_tooltip(
                (ai_.serviceOf(ai_.models[model.number]).name + ": " + model.name).c_str());
            sayFor(i, !model.problem.empty()
                          ? tr("Skipped: {problem}", {{"problem", model.problem}})
                      : result != results_.end() ? result->second
                                                 : planText(model.estimate));
        }
        if (!model.problem.empty()) continue;
        ++usable;
        all.verses += model.estimate.verses;
        all.requests += model.estimate.requests;
        all.cost += model.estimate.cost;
        all.most += model.estimate.most;
    }

    std::string about = tr("No model is checked in the AI Settings");
    if (models_.size() == 1) {
        const DraftingModel& only = ai_.models[models_[0].number];
        const AiService& service = ai_.serviceOf(only);
        about = service.name + ": " +
                    (only.model.empty() ? tr("no model chosen") : models_[0].name);
        if (!service.activeKey().empty()) {
            about += "  (" + tr("key {key}", {{"key", keyHint(service.activeKey())}}) + ")";
        } else if (!service.keyPage.empty()) {
            about += std::string("  (") + tr("no key") + ")";
        }
    } else if (!models_.empty()) {
        about = trn("{n} model", "{n} models at the same time", usable);
        const int skipped = static_cast<int>(models_.size()) - usable;
        if (skipped > 0) {
            about += ", " + trn("{n} skipped (see below)", "{n} skipped (see below)", skipped);
        }
    }
    setPlainLabel(modelBox_, about);
    setPlainLabel(estimate_, !drafter_ || usable == 0 ? ""
                             : usable == 1 || all.requests == 0
                                 ? planText(all)
                                 : trn("{n} request to all models together",
                                       "{n} requests to all models together", all.requests) +
                                       costText(all));
    const std::string missing = whatIsMissing();
    say(missing);
    const bool ready = drafter_ && all.requests > 0;
    ready ? preview_->activate() : preview_->deactivate();
    ready && missing.empty() ? start_->activate() : start_->deactivate();
    stop_->copy_label(tr("Stop"));
    stop_->deactivate();
}

void DraftWindow::showDrafts(bool keepPosition) {
    int first = 0;
    int last = 0;
    selectVerses(first, last);
    std::ostringstream html;
    html << "<html><body><div class=\"drafts\">";
    if (drafter_ && first) {
        const Reviewer reviewer(workspace_->project(), workspace_->greek(), workspace_->person());
        std::ostringstream verses;
        std::set<std::string> models;  // of the present chapter
        int chapter = 0;
        auto endChapter = [&] {
            if (!chapter) return;
            const std::string key = workspace_->reference(chapter * 1000 + 1);
            html << "<h3 class=\"draft-chapter\">"
                 << htmlText(referenceText(key.substr(0, key.rfind(':'))))
                 << "</h3>";
            if (models.size() > 1) {
                html << "<p><a class=\"review-link\" href=\"compare:" << chapter * 1000 + 1
                     << "\">"
                     << trn("Compare the drafts of the "
                            "model", "Compare the drafts of the {n} models",
                            static_cast<long long>(models.size()))
                     << "</a></p>";
            }
            html << verses.str();
            verses.str("");
            models.clear();
        };
        for (const int verse : workspace_->greek().verses(first, last)) {
            if (verse / 1000 != chapter) {
                endChapter();
                chapter = verse / 1000;
            }
            const VerseReview review = reviewer.look(verse);
            int drafts = 0;
            for (const auto& wording : review.wordings) {
                if (!wording.isDraft) continue;
                ++drafts;
                models.insert(wording.author);
            }
            const VerseWording* wording = review.wording(review.startId);
            verses << "<div class=\"draft-verse\"><a class=\"review-open\" href=\"verse:" << verse
                   << "\"><span class=\"draft-number\">" << verse % 1000 << "</span> "
                   << (wording ? htmlText(wording->text) : "") << " <span class=\"draft-state\">"
                   << verseStateText(review.result.state, review.approvals)
                   << (drafts > 1 ? ", " + trn("{n} draft", "{n} drafts", drafts) : "")
                   << "</span></a></div>";
            if (wording) {
                for (const auto& problem : wording->problems) {
                    verses << "<div class=\"" << (problem.serious ? "draft-problem" : "draft-note")
                           << "\">" << htmlText(draftProblemText(problem.message)) << "</div>";
                }
            }
            const auto failure = failures_.find(verse);
            if (failure != failures_.end()) {
                verses << "<div class=\"draft-problem\">" << htmlText(failure->second) << "</div>";
            }
        }
        endChapter();
    }
    html << "</div></body></html>";
    const int position = drafts_->scrollY();
    drafts_->setHtml(html.str());
    drafts_->setScrollY(keepPosition ? position : 0);
}

// --- Drafting ----------------------------------------------------------------

bool DraftWindow::saveStyle() {
    ProjectDatabase& project = workspace_->project();
    const std::string style = trimmedText(style_->value());
    if (style != project.policy().text("style") &&
        !workspace_->mayManage(tr("In this project, only administrators of the review page can "
                                  "change the style notes."))) {
        return false;
    }
    Json changes = Json::object();
    changes.set("style", style);
    if (project.changePolicy(workspace_->person(), changes)) return true;
    fl_alert("%s", project.lastError().c_str());
    return false;
}

void DraftWindow::preview() {
    if (!drafter_ || !workers_.empty() || !workspace_->askPerson() || !saveStyle()) return;
    showPlan();
    std::vector<PlannedRequest> requests;
    for (const auto& model : models_) {
        const std::string& address = ai_.serviceOf(ai_.models[model.number]).url;
        for (const auto& passage : model.passages) {
            requests.push_back(
                {&passage, &model.options, address, &passage == &model.passages.front()});
        }
    }
    if (requests.empty()) return;
    PreviewDialog(*drafter_, std::move(requests), app_->textEditorFont(),
                  app_->appearanceSettings().textFontSize)
        .open();
}

void DraftWindow::showLog() {
    if (!logWindow_) logWindow_ = std::make_unique<DraftLogWindow>(app_, logFile());
    logWindow_->open();
}

void DraftWindow::start() {
    if (!drafter_ || !workers_.empty() || !whatIsMissing().empty() || !workspace_->askPerson()) {
        return;
    }
    double limit = 0.0;
    if (!readLimit(limit)) {
        fl_alert("%s", tr("Enter the most you want to spend, such as 5.00."));
        return;
    }
    if (!saveStyle()) return;
    results_.clear();
    failures_.clear();
    shownInLog_ = 0;
    showPlan();

    const auto budget = std::make_shared<DraftBudget>(limit);
    for (std::size_t i = 0; i < models_.size(); ++i) {
        const Model& model = models_[i];
        if (model.passages.empty()) continue;
        workers_.push_back(std::make_unique<Worker>());
        Worker& worker = *workers_.back();
        worker.model = i;
        const AiService& service = ai_.serviceOf(ai_.models[model.number]);
        const ChatClient client(service.url, service.activeKey(),
                                [&worker] { return worker.stop == Drafter::Now; });
        worker.thread = std::thread([&worker, client, budget, app = app_, wanted = model.options,
                                     passages = model.passages, books = workspace_->books(),
                                     place = workspace_->folder().path(),
                                     index = workspace_->indexFolder(),
                                     log = DraftLog(logFile())] {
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
                    passages, wanted, *budget,
                    [&](const ChatRequest& request) { return client.send(request); },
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
                worker.summary.message =
                    tr("Something went wrong: {problem}", {{"problem", problem.what()}});
            }
            worker.done = true;
        });
        progressOf(i)->maximum(static_cast<float>(model.estimate.verses));
        sayFor(i, tr("Starting..."));
    }
    if (workers_.empty()) return;

    form_->deactivate();
    stop_->activate();
    if (models_.size() > 1) say("");
    Fl::add_timeout(kPollSeconds, onPoll, this);
}

void DraftWindow::stop() {
    if (workers_.empty()) return;
    const bool first = std::all_of(workers_.begin(), workers_.end(), [](const auto& worker) {
        return worker->finished || worker->stop == Drafter::Continue;
    });
    for (auto& worker : workers_) worker->stop = first ? Drafter::AfterPassage : Drafter::Now;
    if (first) {
        stop_->copy_label(tr("Stop Now"));
        say(workers_.size() > 1
                ? tr("Stopping after the passages that were sent. \"Stop Now\" doesn't wait for "
                     "the answers, but they may still be charged.")
                : tr("Stopping after this passage. \"Stop Now\" doesn't wait for the answer, but "
                     "it may still be charged."));
    } else {
        stop_->deactivate();
        say(tr("Stopping..."));
    }
}

void DraftWindow::onPoll(void* data) {
    static_cast<DraftWindow*>(data)->poll();
}

void DraftWindow::showNews(Worker& worker) {
    std::vector<DraftProgress> news;
    {
        const std::lock_guard<std::mutex> lock(worker.mutex);
        news.swap(worker.news);
    }
    const bool several = models_.size() > 1;
    bool changed = false;
    for (const auto& item : news) {
        progressOf(worker.model)->maximum(static_cast<float>(std::max(1, item.versesTotal)));
        progressOf(worker.model)->value(static_cast<float>(item.versesDone));
        worker.spent = item.spent;
        changed = changed || item.kind == DraftProgress::Kind::Saved;
        // What the Stop button says matters more.
        if (!several && worker.stop != Drafter::Continue) continue;
        const std::string verses = referenceText(item.passage);
        std::string text = verses.empty() ? item.message : verses + ": " + item.message;
        if (item.kind == DraftProgress::Kind::Saved) {
            text = tr("{verses}: saved.", {{"verses", verses}});
        }
        sayFor(worker.model, several ? dollars(item.spent) + "  " + text
                                     : text + "  " + soFarText(item.spent));
    }
    if (changed) {
        workspace_->workDone();
        showDrafts(true);
    }
}

void DraftWindow::poll() {
    if (workers_.empty()) return;
    int working = 0;
    int logged = 0;
    double spent = 0.0;
    for (auto& worker : workers_) {
        const bool done = worker->done;  // before the last news is read
        if (!worker->finished) showNews(*worker);
        if (done && !worker->finished) {
            worker->finished = true;
            worker->spent = worker->summary.spent;
            if (workers_.size() > 1) sayFor(worker->model, lineText(worker->summary));
        }
        working += !worker->finished;
        logged += worker->logged;
        spent += worker->spent;
    }
    if (shownInLog_ != logged) {
        shownInLog_ = logged;
        if (logWindow_) logWindow_->refresh();
    }
    if (working == 0) {
        finish();
        return;
    }
    const bool stopping = std::any_of(workers_.begin(), workers_.end(), [](const auto& worker) {
        return worker->stop != Drafter::Continue;
    });
    if (models_.size() > 1 && !stopping) {
        say(trn("{n} model is drafting.", "{n} models are drafting.", working) + " " +
            soFarText(spent));
    }
    Fl::repeat_timeout(kPollSeconds, onPoll, this);
}

void DraftWindow::finish() {
    if (workers_.empty()) return;
    Fl::remove_timeout(onPoll, this);
    for (auto& worker : workers_) worker->thread.join();
    const bool several = models_.size() > 1;
    int saved = 0;
    double spent = 0.0;
    std::string text;
    std::vector<std::pair<std::string, std::string>> reasons;  // with the models
    for (const auto& worker : workers_) {
        const DraftSummary& summary = worker->summary;
        const Model& model = models_[worker->model];
        saved += summary.saved;
        spent += summary.spent;
        results_[model.number] = lineText(summary);
        for (const auto& [verse, reason] : summary.failed) {
            std::string& failure = failures_[verse];
            failure += (failure.empty() ? "" : " ") +
                       (several ? tr("No draft by {model}: {reason}",
                                     {{"model", model.name}, {"reason", reason}})
                                : reason);
        }
        const std::string advice = adviceText(summary);
        if (advice.empty()) continue;
        // Several models often stop for the same reason, such as the limit.
        const auto known = std::find_if(reasons.begin(), reasons.end(), [&](const auto& item) {
            return item.first == advice;
        });
        if (known == reasons.end()) reasons.emplace_back(advice, model.name);
        else known->second += "; " + model.name;
    }
    for (const auto& [advice, names] : reasons) {
        text += " " + (several ? names + ": " : "") + advice;
    }
    text = (several ? trn("{n} draft saved.", "{n} drafts saved.", saved) + " " + spentText(spent)
                    : resultText(workers_.front()->summary)) + text;
    workers_.clear();
    form_->activate();
    workspace_->workDone();
    makeDrafter();
    showPlan();
    showDrafts(true);
    say(text);
    status_->copy_tooltip(text.c_str());
    if (logWindow_) logWindow_->refresh();
}

} // namespace verdad
