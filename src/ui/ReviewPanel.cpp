#include "ui/ReviewPanel.h"

#include "app/VerdadApp.h"
#include "app/BookNames.h"
#include "app/Translations.h"
#include "project/AgreedWords.h"
#include "project/DraftText.h"
#include "ui/BiblePane.h"
#include "ui/FocusUtils.h"
#include "ui/HtmlWidget.h"
#include "ui/LabelFit.h"
#include "ui/MainWindow.h"
#include "ui/ModuleChoiceUtils.h"
#include "ui/TextInput.h"
#include "ui/UiFontUtils.h"
#include "ui/WebReviewDialog.h"
#include "ui/WordingInput.h"

#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Menu_Button.H>
#include <FL/fl_ask.H>

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <sstream>
#include <utility>

namespace verdad {
namespace {

constexpr int kRowH = 25;
constexpr int kGap = 2;
constexpr int kNavW = 28;
constexpr int kListW = 48;
constexpr int kSyncW = 48;
constexpr int kCompareW = 74;
constexpr int kNumberW = 58;
constexpr int kReasonsW = 116;
constexpr int kMoreW = 70;
constexpr int kChecksH = 34;
constexpr int kMinPageH = 60;
constexpr int kFirstVerse = 40001001;
constexpr int kLastVerse = 66999999;
constexpr int kHeadEvery = 12;  // verses, so that the names of the columns stay in sight
constexpr const char* kUnfinishedKey = "unfinished";
constexpr const char* kColumnsKey = "compared_columns";
constexpr const char* kEnglishModule = "KJV";

std::string joined(const std::vector<std::string>& items) {
    std::string out;
    for (const auto& item : items) out += (out.empty() ? "" : ", ") + item;
    return out;
}

std::string day(const std::string& madeAt) {
    return madeAt.substr(0, 10);
}

/// What a state means for the person who looks at the verse.
std::string explanation(const VerseReview& review) {
    switch (review.result.state) {
    case VerseState::NoDraft:
        return tr("There is no draft yet. You can write the verse here, or have it drafted with "
                  "\"Draft with AI\" in the Tools menu.");
    case VerseState::Recheck:
        return tr("The Greek text was corrected after this verse was approved. Compare them, and "
                  "approve the verse again.");
    case VerseState::ToSettle:
        return tr("This verse still has to be settled: the reviewers chose different wordings, or "
                  "a question was answered and the person who asked hasn't agreed yet. Approve the "
                  "wording that should stay, or choose \"Final Decision\" under More.");
    case VerseState::Redraft:
        return tr("This verse waits for a new draft. You can also write it here.");
    case VerseState::SecondReview:
        if (review.decided) {
            const int missing = review.approvals.needed - review.approvals.given;
            return review.approvals.isPartial() && missing > 1
                       ? trn("This verse waits for the review of {n} other person.",
                             "This verse waits for the reviews of {n} other people.", missing)
                       : tr("This verse waits for another person's review.");
        }
        if (review.hiddenDecisions > 0) {
            return trn("Somebody has reviewed this verse already. To get your own opinion, their "
                       "decision is shown only after yours.",
                       "{n} people have reviewed this verse already. To get your own opinion, "
                       "their decisions are shown only after yours.",
                       std::max(1, review.approvals.given));
        }
        return tr("Somebody asks for your opinion about this verse.");
    case VerseState::ToReview:
    case VerseState::Approved:
        return "";
    }
    return "";
}

const char* remarkText(VerseRemark::Kind kind) {
    switch (kind) {
    case VerseRemark::Kind::Flag: return tr("asks for another look");
    case VerseRemark::Kind::Rejection: return tr("rejected a draft");
    case VerseRemark::Kind::Comment: return trc("Somebody comments", "comments");
    case VerseRemark::Kind::FinalDecision: return tr("made a final decision");
    case VerseRemark::Kind::WithDecision: return trc("Somebody decided", "decided");
    }
    return "";
}

/// The people who approved a wording, as a piece of a page.
std::string approvedBy(const VerseWording& wording) {
    return tr("approved by {people}", {{"people", htmlText(joined(wording.acceptedBy))}});
}

} // namespace

template <void (ReviewPanel::*Method)()>
void ReviewPanel::on(Fl_Widget* widget) {
    widget->callback(
        [](Fl_Widget*, void* data) { (static_cast<ReviewPanel*>(data)->*Method)(); }, this);
}

ReviewPanel::ReviewPanel(VerdadApp* app,
                         std::shared_ptr<TranslationWorkspace> workspace,
                         int X, int Y, int W, int H)
    : Fl_Group(X, Y, W, H, tr("Review"))
    , app_(app)
    , workspace_(std::move(workspace)) {
    build();
    layout();
    workspace_->addView(this);
}

ReviewPanel::~ReviewPanel() {
    workspace_->removeView(this);
}

void ReviewPanel::build() {
    // Places are set in layout().
    project_ = new Fl_Button(x(), y(), 10, kRowH);
    on<&ReviewPanel::showMenu>(project_);
    sync_ = new Fl_Button(x(), y(), kSyncW, kRowH, tr("Sync"));
    sync_->tooltip(tr("Get new work from the review page, and send yours"));
    on<&ReviewPanel::sync>(sync_);
    filter_ = new Fl_Choice(x(), y(), 10, kRowH);
    // In the order of the enum Filter.
    for (const char* text : {tr("Show all verses"), tr("Waiting for me"), tr("Not approved yet"),
                             tr("Needing a second look"), tr("Approved")}) {
        filter_->add(text);
    }
    filter_->value(static_cast<int>(Filter::WaitingForMe));
    filter_->tooltip(tr("Which verses the list and the arrows go to"));
    on<&ReviewPanel::changeFilter>(filter_);

    bookChoice_ = new Fl_Choice(x(), y(), 10, kRowH);
    on<&ReviewPanel::changeBook>(bookChoice_);
    chapterChoice_ = new Fl_Choice(x(), y(), 10, kRowH);
    chapterChoice_->tooltip(tr("Chapter"));
    on<&ReviewPanel::changeChapter>(chapterChoice_);
    verseChoice_ = new Fl_Choice(x(), y(), 10, kRowH);
    verseChoice_->tooltip(tr("Verse"));
    on<&ReviewPanel::changeVerse>(verseChoice_);
    back_ = new Fl_Button(x(), y(), kNavW, kRowH, "@<-");
    on<&ReviewPanel::goBack>(back_);
    on_ = new Fl_Button(x(), y(), kNavW, kRowH, "@->");
    on<&ReviewPanel::goOn>(on_);
    list_ = new Fl_Button(x(), y(), kListW, kRowH, tr("List"));
    list_->tooltip(tr("Show the verses of the chapter"));
    on<&ReviewPanel::showList>(list_);
    compare_ = new Fl_Button(x(), y(), kCompareW, kRowH, tr("Compare"));
    compare_->tooltip(tr("Show the drafts of different AI models for the chapter side by side"));
    on<&ReviewPanel::showComparison>(compare_);

    page_ = new HtmlWidget(x(), y(), 10, 10);
    page_->setLinkCallback([this](const std::string& url) { followLink(url); });
    // Greek words show their dictionary entry in the preview, as in the Bible.
    page_->setHoverCallback([this](const std::string& word, const std::string& href,
                                   const std::string& strong, const std::string& morph,
                                   const std::string&, int x, int y) {
        MainWindow* window = app_->mainWindow();
        if (!window) return;
        if (href.compare(0, 8, "strongs:") == 0) {
            window->showWordInfo(word, href, strong, morph, x, y);
        } else {
            window->hideWordInfo();
        }
    });

    editing_ = new Fl_Group(x(), y(), 10, 10);
    letters_ = new LetterBar(x(), y(), 10, kRowH);
    wording_ = new WordingInput(x(), y(), 10, 10);
    on<&ReviewPanel::showChecks>(wording_);
    wording_->setFinishCallback([this] { approve(); });
    checks_ = new Fl_Box(x(), y(), 10, kChecksH);
    checks_->align(FL_ALIGN_LEFT | FL_ALIGN_TOP | FL_ALIGN_INSIDE | FL_ALIGN_WRAP |
                   FL_ALIGN_CLIP);
    noteInput_ = new TextInput(x(), y(), 10, kRowH);
    noteInput_->tooltip(tr("A note for the other reviewers and for the next draft. It is saved "
                           "with your decision."));
    reasons_ = new Fl_Menu_Button(x(), y(), kReasonsW, kRowH, tr("Reason"));
    reasons_->tooltip(tr("What the note or your change is about"));
    for (const auto& reason : kReviewReasons) {
        reasons_->add(tr(reason.label), 0, nullptr, nullptr, FL_MENU_TOGGLE);
    }
    on<&ReviewPanel::showReasons>(reasons_);
    letters_->setInputs({wording_, noteInput_});
    approve_ = new Fl_Button(x(), y(), 10, kRowH, tr("Approve"));
    approve_->tooltip(tr("Approve the wording above as it is now (Ctrl+Enter)"));
    on<&ReviewPanel::approve>(approve_);
    flag_ = new Fl_Button(x(), y(), 10, kRowH, tr("Ask Somebody"));
    flag_->tooltip(tr("Ask for another person's opinion. Write your question in the note."));
    on<&ReviewPanel::askForAnotherLook>(flag_);
    more_ = new Fl_Menu_Button(x(), y(), kMoreW, kRowH, tr("More"));
    auto add = [this](const char* text, int flags, void (*callback)(Fl_Widget*, void*)) {
        more_->add(text, 0, callback, this, flags);
    };
    add(tr("Reject This Draft"), 0,
        [](Fl_Widget*, void* data) { static_cast<ReviewPanel*>(data)->rejectDraft(); });
    add(tr("Save the Note as a Comment"), 0,
        [](Fl_Widget*, void* data) { static_cast<ReviewPanel*>(data)->addComment(); });
    add(tr("Final Decision..."), FL_MENU_DIVIDER,
        [](Fl_Widget*, void* data) { static_cast<ReviewPanel*>(data)->decideFinally(); });
    add(tr("Undo My Changes"), 0,
        [](Fl_Widget*, void* data) { static_cast<ReviewPanel*>(data)->undoChanges(); });
    editing_->end();
    editing_->hide();
    end();
    ui_focus::clearChromeFocus(this);
}

void ReviewPanel::resize(int X, int Y, int W, int H) {
    Fl_Widget::resize(X, Y, W, H);
    layout();
}

void ReviewPanel::layout() {
    const int left = x() + kGap;
    const int width = std::max(60, w() - 2 * kGap);
    int top = y() + kGap;
    const int syncW = fittingWidth(*sync_, kSyncW);
    const int filterW =
        std::min(std::max(190, 190 * filter_->textsize() / 14), (width - syncW) / 2);
    const int projectW = std::max(20, width - filterW - syncW - 2 * kGap);
    project_->resize(left, top, projectW, kRowH);
    sync_->resize(left + projectW + kGap, top, syncW, kRowH);
    filter_->resize(left + width - filterW, top, filterW, kRowH);

    top += kRowH + kGap;
    int right = left + width;
    auto fromRight = [&](Fl_Widget* widget, int wanted) {
        right -= wanted;
        widget->resize(right, top, wanted, kRowH);
        right -= kGap;
    };
    fromRight(compare_, fittingWidth(*compare_, kCompareW));
    fromRight(list_, fittingWidth(*list_, kListW));
    fromRight(on_, kNavW);
    fromRight(back_, kNavW);
    fromRight(verseChoice_, kNumberW);
    fromRight(chapterChoice_, kNumberW);
    bookChoice_->resize(left, top, std::max(20, right - left), kRowH);
    top += kRowH + kGap;

    int bottom = y() + h() - kGap;
    if (editing_->visible()) {
        const int below = bottom;
        bottom -= kRowH;
        const int approveW = (width - kMoreW - 2 * kGap) / 2;
        approve_->resize(left, bottom, approveW, kRowH);
        flag_->resize(left + approveW + kGap, bottom, width - kMoreW - 2 * kGap - approveW, kRowH);
        more_->resize(left + width - kMoreW, bottom, kMoreW, kRowH);
        bottom -= kRowH + kGap;
        const int reasonsW = std::min(kReasonsW, width / 3);
        noteInput_->resize(left, bottom, width - reasonsW - kGap, kRowH);
        reasons_->resize(left + width - reasonsW, bottom, reasonsW, kRowH);
        bottom -= kChecksH;
        checks_->resize(left, bottom, width, kChecksH);
        const bool letters = letters_->visible();
        const int room = bottom - top - kMinPageH - (letters ? kRowH + kGap : 0);
        const int line = wording_->textsize() * 14 / 10;
        const int wordingH = std::clamp(4 * line + 8, line + 8, std::max(line + 8, room / 2));
        bottom -= wordingH;
        wording_->resize(left, bottom, width, wordingH);
        if (letters) {
            bottom -= kRowH + kGap;
            letters_->resize(left, bottom, width, kRowH);
        }
        editing_->Fl_Widget::resize(left, bottom, width, below - bottom);
        editing_->init_sizes();
        bottom -= kGap;
    }
    page_->resize(left, top, width, std::max(20, bottom - top));
    init_sizes();
    redraw();
}

void ReviewPanel::setMasterCss(const std::string& css) {
    page_->setMasterCSS(css);
}

void ReviewPanel::setStyleOverrideCss(const std::string& css) {
    page_->setStyleOverrideCss(css);
}

void ReviewPanel::setTextFont(Fl_Font font, int size) {
    wording_->textfont(font);
    wording_->textsize(size);
    layout();
}

void ReviewPanel::takeKeyboard() {
    if (verse_) wording_->take_focus();
    else if (app_->mainWindow()) app_->mainWindow()->focusBiblePane();
}

Reviewer ReviewPanel::reviewer() const {
    return Reviewer(workspace_->project(), workspace_->greek(), workspace_->person());
}

/// Whether this tab is the chosen one. The window itself may not be shown yet.
bool ReviewPanel::isOnTop() const {
    for (const Fl_Widget* w = this; w && !w->as_window(); w = w->parent()) {
        if (!w->visible()) return false;
    }
    return true;
}

void ReviewPanel::showMenu() {
    workspace_->showMenu(project_);
}

void ReviewPanel::sync() {
    web_review::sync(*app_, *workspace_);
}

// --- News about the project ----------------------------------------------------

void ReviewPanel::open() {
    workspace_->start();
    if (stale_) {
        stale_ = false;
        fillChoices();
        renderAll(false);
    }
    goToBiblePlace();
}

/// Show the place of the Bible pane, or the first chapter if there is none.
void ReviewPanel::goToBiblePlace() {
    if (auto* bible = app_->mainWindow() ? app_->mainWindow()->biblePane() : nullptr) {
        followBible(bible->currentBook() + " " + std::to_string(bible->currentChapter()) + ":" +
                    std::to_string(bible->currentVerse()));
    }
    if (chapter_ == 0 && isReady()) showChapter(kFirstVerse / 1000, 0);
}

bool ReviewPanel::leaveProject() {
    keepUnfinished();
    return true;
}

void ReviewPanel::projectChanged() {
    const auto& folder = workspace_->folder();
    const bool same = folder.isOpen() && folder.info().id == projectId_;
    if (same && verse_) {
        keepUnfinished();
    } else if (folder.isOpen()) {
        // If the project was closed and is now in another folder, take along
        // what is unfinished.
        const auto before = same ? unfinished_ : decltype(unfinished_)();
        projectId_ = folder.info().id;
        verse_ = 0;
        notice_.clear();
        loadUnfinished();
        for (const auto& [verse, work] : before) unfinished_[verse] = work;
        if (!before.empty()) saveUnfinished();
    }
    if (!isReady()) verse_ = 0;
    if (!isOnTop()) {
        stale_ = true;
        return;
    }
    fillChoices();
    if (verse_) startVerse();
    renderAll(false);
    if (chapter_ == 0) goToBiblePlace();
}

void ReviewPanel::workChanged() {
    if (!isOnTop()) {
        stale_ = true;
        return;
    }
    if (verse_) {
        const VerseReview now = reviewer().look(verse_);
        // Never change what somebody is writing.
        if (!isTouched() && now.startId != baseId_) {
            startVerse();
        } else {
            review_ = now;
        }
    }
    renderAll(true);
}

// --- Going from one verse or chapter to another ----------------------------------

void ReviewPanel::fillChoices() {
    const auto& folder = workspace_->folder();
    setPlainLabel(project_, (folder.isOpen() ? folder.info().name : tr("Project")) +
                                std::string(" \xE2\x96\xBE"));
    const std::string tip = folder.isOpen()
                                ? tr("The project is in the folder\n{folder}",
                                     {{"folder", folder.path().u8string()}})
                                : tr("Make or open a translation project");
    project_->copy_tooltip(tip.c_str());
    letters_->showFor(folder.isOpen() ? folder.info().language : "");

    const auto& books = workspace_->books();
    bookChoice_->clear();
    chapterChoice_->clear();
    verseChoice_->clear();
    const std::vector<Fl_Widget*> needProject{sync_, filter_, bookChoice_, chapterChoice_, verseChoice_,
                                              back_, on_, list_, compare_};
    for (auto* widget : needProject) isReady() ? widget->activate() : widget->deactivate();
    if (!isReady()) return;
    for (std::size_t i = 0; i < books.size(); ++i) {
        bookChoice_->add(referenceText(books[i].name).c_str());
        if (books[i].number != chapter_ / 1000) continue;
        bookChoice_->value(static_cast<int>(i));
        for (int c = 1; c <= books[i].chapters; ++c) chapterChoice_->add(std::to_string(c).c_str());
        chapterChoice_->value(chapter_ % 1000 - 1);
    }
    if (chapter_ == 0) return;
    for (const int verse : workspace_->greek().verses(chapter_ * 1000, chapter_ * 1000 + 999)) {
        const int index = verseChoice_->add(std::to_string(verse % 1000).c_str());
        if (verse == verse_) verseChoice_->value(index);
    }
    if (!verse_) verseChoice_->value(-1);
}

void ReviewPanel::changeBook() {
    const auto& books = workspace_->books();
    const int index = bookChoice_->value();
    if (index < 0 || index >= static_cast<int>(books.size())) return;
    notice_.clear();
    showChapter(books[static_cast<std::size_t>(index)].number * 1000 + 1, 0);
    moveBible();
}

void ReviewPanel::changeChapter() {
    notice_.clear();
    showChapter(chapter_ / 1000 * 1000 + chapterChoice_->value() + 1, 0);
    moveBible();
}

void ReviewPanel::changeVerse() {
    const auto verses = workspace_->greek().verses(chapter_ * 1000, chapter_ * 1000 + 999);
    const int index = verseChoice_->value();
    if (index < 0 || index >= static_cast<int>(verses.size())) return;
    notice_.clear();
    goToVerse(verses[static_cast<std::size_t>(index)], true);
}

void ReviewPanel::changeFilter() {
    notice_.clear();
    showList();
}

void ReviewPanel::showList() {
    comparing_ = false;
    showChapter(chapter_, verse_ ? verse_ : selected_);
}

void ReviewPanel::showComparison() {
    comparing_ = true;
    notice_.clear();
    showChapter(chapter_, verse_ ? verse_ : selected_);
}

/// Show a chapter as a list or side by side, with one of its verses marked.
void ReviewPanel::showChapter(int chapter, int verse) {
    if (!isReady()) return;
    keepUnfinished();
    const bool same = chapter == chapter_ && !verse_;
    chapter_ = chapter;
    verse_ = 0;
    selected_ = verse;
    fillChoices();
    renderAll(same);
    if (verse) page_->scrollToAnchor("v" + std::to_string(verse % 1000));
}

void ReviewPanel::showVerse(int verse) {
    workspace_->start();
    stale_ = false;
    notice_.clear();
    goToVerse(verse, true);
}

void ReviewPanel::compareChapter(int verse) {
    workspace_->start();
    stale_ = false;
    notice_.clear();
    comparing_ = true;
    showChapter(verse / 1000, verse);
    moveBible();
}

void ReviewPanel::goToVerse(int verse, bool withKeyboard) {
    if (!isReady() || workspace_->greek().verseText(verse).empty()) return;
    keepUnfinished();
    verse_ = selected_ = verse;
    chapter_ = verse / 1000;
    startVerse();
    fillChoices();
    renderAll(false);
    moveBible();
    if (withKeyboard) wording_->take_focus();
}

bool ReviewPanel::matches(const ReviewItem& item) const {
    switch (static_cast<Filter>(filter_->value())) {
    case Filter::All: return true;
    case Filter::WaitingForMe: return item.waitsForMe;
    case Filter::NotApproved:
        return item.state != VerseState::Approved && item.state != VerseState::NoDraft;
    case Filter::SecondLook:
        return item.state == VerseState::SecondReview || item.state == VerseState::ToSettle ||
               item.state == VerseState::Recheck;
    case Filter::Approved: return item.state == VerseState::Approved;
    }
    return true;
}

/// The next verse that the filter lets through, or 0. The direction is 1 or -1.
int ReviewPanel::findVerse(int from, int direction) const {
    const auto items = direction > 0 ? reviewer().items(from + 1, kLastVerse)
                                     : reviewer().items(kFirstVerse, from - 1);
    int found = 0;
    for (const auto& item : items) {
        if (!matches(item)) continue;
        found = item.verse;
        if (direction > 0) break;
    }
    return found;
}

void ReviewPanel::goBack() {
    if (!isReady()) return;
    if (const int verse = findVerse(verse_ ? verse_ : chapter_ * 1000, -1)) {
        notice_.clear();
        verse_ ? goToVerse(verse, true) : showChapter(verse / 1000, verse);
        moveBible();
    }
}

void ReviewPanel::goOn() {
    if (!isReady()) return;
    if (const int verse = findVerse(verse_ ? verse_ : chapter_ * 1000 + 999, 1)) {
        notice_.clear();
        verse_ ? goToVerse(verse, true) : showChapter(verse / 1000, verse);
        moveBible();
    }
}

void ReviewPanel::followBible(const std::string& reference) {
    if (movingBible_ || !isOnTop() || !isReady()) return;
    const int verse = workspace_->verseFor(reference);
    if (!verse || verse == selected_) return;
    notice_.clear();
    if (verse_) goToVerse(verse, false);
    else showChapter(verse / 1000, verse);
}

/// Show the same place in the Bible pane.
void ReviewPanel::moveBible() {
    auto* bible = app_->mainWindow() ? app_->mainWindow()->biblePane() : nullptr;
    if (!bible || movingBible_ || !chapter_) return;
    const int verse = selected_ ? selected_ : chapter_ * 1000 + 1;
    const std::string reference = workspace_->reference(verse);
    const std::string shown = bible->currentBook() + " " +
                              std::to_string(bible->currentChapter()) + ":" +
                              std::to_string(bible->currentVerse());
    if (workspace_->verseFor(shown) == verse) return;
    movingBible_ = true;
    bible->navigateTo(reference.substr(0, reference.rfind(' ')), verse / 1000 % 1000,
                      verse % 1000);
    movingBible_ = false;
}

void ReviewPanel::followLink(const std::string& url) {
    const auto colon = url.find(':');
    const std::string kind = url.substr(0, colon);
    const std::string target = colon == std::string::npos ? "" : url.substr(colon + 1);
    if (kind == "verse") {
        notice_.clear();
        goToVerse(std::atoi(target.c_str()), true);
    } else if (kind == "use") {
        useWording(target);
    } else if (kind == "choose") {  // verse and wording
        notice_.clear();
        goToVerse(std::atoi(target.c_str()), true);
        useWording(target.substr(target.find(':') + 1));
    } else if (kind == "columns") {
        chooseColumns();
    } else if (kind == "word" && app_->mainWindow()) {
        app_->mainWindow()->showAgreedWords(target);
    } else if (kind == "strongs" && app_->mainWindow()) {
        app_->mainWindow()->showDictionary(target);
    } else if (kind == "menu") {
        showMenu();
    }
}

// --- Showing things ----------------------------------------------------------------

std::string ReviewPanel::link(const std::string& target, const std::string& text) const {
    return "<a class=\"review-link\" href=\"" + target + "\">" + htmlText(text) + "</a>";
}

void ReviewPanel::renderAll(bool keepPosition) {
    const bool editing = isReady() && verse_;
    if (editing != static_cast<bool>(editing_->visible())) {
        editing ? editing_->show() : editing_->hide();
    }
    layout();
    const std::string html = !isReady()   ? messagePage(workspace_->whatIsMissing())
                             : verse_     ? versePage()
                             : comparing_ ? comparisonPage()
                                          : listPage();
    const int position = page_->scrollY();
    page_->setHtml(html);
    page_->setScrollY(keepPosition ? position : 0);
    if (editing) showChecks();
}

std::string ReviewPanel::messagePage(const std::string& message) const {
    return "<html><body><div class=\"review\"><p>" + htmlText(message) + "</p><p>" +
           link("menu:", tr("Open the Project menu")) + "</p></div></body></html>";
}

std::string ReviewPanel::listPage() const {
    std::ostringstream html;
    html << "<html><body><div class=\"review\">" << notice_;
    if (!workspace_->trouble().empty()) {
        html << "<div class=\"review-problem\">" << htmlText(workspace_->trouble()) << "</div>";
    }
    const Reviewer me = reviewer();
    const auto items = me.items(chapter_ * 1000, chapter_ * 1000 + 999);
    int approved = 0;
    int waiting = 0;
    for (const auto& item : items) {
        approved += item.state == VerseState::Approved;
        waiting += item.waitsForMe;
    }
    const std::string name = workspace_->reference(chapter_ * 1000 + 1);
    html << "<h3 class=\"review-title\">"
         << htmlText(referenceText(name.substr(0, name.rfind(':'))))
         << "</h3><div class=\"review-state\">"
         << trn("{approved} of {n} verse approved, {waiting} waiting for you",
                "{approved} of {n} verses approved, {waiting} waiting for you",
                static_cast<long long>(items.size()),
                {{"approved", std::to_string(approved)}, {"waiting", std::to_string(waiting)}})
         << "</div>";

    int shown = 0;
    for (const auto& item : items) {
        if (!matches(item)) continue;
        ++shown;
        const std::string text = me.wordingNow(item.verse);
        const std::string number = std::to_string(item.verse % 1000);
        html << "<div id=\"v" << number << "\" class=\""
             << (item.verse == selected_ ? "review-line review-selected" : "review-line")
             << "\"><a class=\"review-open\" href=\"verse:" << item.verse
             << "\"><span class=\"review-number\">" << number << "</span> " << htmlText(text)
             << " <span class=\"review-state\">" << verseStateText(item.state, item.approvals)
             << (unfinished_.count(item.verse)
                     ? std::string(", ") + tr("with your unfinished changes")
                     : "")
             << "</span></a></div>";
    }
    if (shown == 0) {
        const auto verseLink = [this](int verse) {
            return TextValues{{"verse", link("verse:" + std::to_string(verse),
                                             referenceText(workspace_->reference(verse)))}};
        };
        html << "<p>"
             << tr("No verse of this chapter is in the list \"{list}\".",
                   {{"list", htmlText(filter_->text())}})
             << "</p>";
        if (const int next = findVerse(chapter_ * 1000 + 999, 1)) {
            html << "<p>" << tr("The next one is {verse}.", verseLink(next)) << "</p>";
        } else if (const int before = findVerse(chapter_ * 1000, -1)) {
            html << "<p>" << tr("The last one is {verse}.", verseLink(before)) << "</p>";
        }
    }
    html << "</div></body></html>";
    return html.str();
}

/// Everything that can be shown side by side for the chapter.
std::vector<ReviewPanel::Column> ReviewPanel::columns() const {
    const int first = chapter_ * 1000;
    const int last = first + 999;
    std::vector<Column> out;
    auto add = [&](Column::Kind kind, const std::string& key, const std::string& title,
                   bool usual) -> Column& {
        const auto chosen = columnChoices_.find(key);
        out.push_back({kind, key, title, {}, chosen == columnChoices_.end() ? usual
                                                                            : chosen->second});
        return out.back();
    };
    for (auto& drafts : reviewer().draftColumns(first, last)) {
        const std::string age = std::to_string(drafts.age);
        const TextValues model{{"model", drafts.model}};
        const std::string title =
            drafts.age == 0   ? drafts.model
            : drafts.age == 1 ? tr("{model} (the draft before)", model)
                              : trn("{model} ({n} draft before)", "{model} ({n} drafts before)",
                                    drafts.age, model);
        add(Column::Kind::Drafts, "draft:" + age + ":" + drafts.model, title, drafts.usual)
            .drafts = std::move(drafts);
    }
    const auto results = workspace_->project().verseResults(first, last);
    if (std::any_of(results.begin(), results.end(),
                    [](const auto& item) { return !item.second.text.empty(); })) {
        add(Column::Kind::Approved, "approved", tr("Approved"), false);
    }
    for (const auto& module : workspace_->shownBibles()) {
        add(Column::Kind::Bible, "bible:" + module, module, false);
    }
    return out;
}

void ReviewPanel::chooseColumns() {
    if (!isReady() || !chapter_) return;
    const auto all = columns();
    Fl_Group* before = Fl_Group::current();
    Fl_Group::current(nullptr);
    Fl_Menu_Button menu(Fl::event_x(), Fl::event_y(), 1, 1);
    Fl_Group::current(before);
    ui_font::applyCurrentAppMenuFont(&menu);
    for (std::size_t i = 0; i < all.size(); ++i) {
        const bool lastOfKind = i + 1 < all.size() && all[i + 1].kind != all[i].kind;
        menu.add(module_choice::previewMenuLabel("", all[i].title, 80).c_str(), 0, nullptr,
                 nullptr, FL_MENU_TOGGLE | (all[i].shown ? FL_MENU_VALUE : 0) |
                              (lastOfKind ? FL_MENU_DIVIDER : 0));
    }
    const Fl_Menu_Item* picked = menu.popup();
    if (!picked) return;
    const Column& column = all[static_cast<std::size_t>(picked - menu.menu())];
    columnChoices_[column.key] = !column.shown;
    Json choices = Json::object();
    for (const auto& [key, shown] : columnChoices_) choices.set(key, shown);
    workspace_->project().setSetting(kColumnsKey, choices.dump());
    renderAll(true);
}

std::string ReviewPanel::comparisonPage() const {
    auto all = columns();
    const auto models = std::count_if(all.begin(), all.end(), [](const Column& column) {
        return column.kind == Column::Kind::Drafts && column.drafts.age == 0;
    });
    all.erase(std::remove_if(all.begin(), all.end(),
                             [](const Column& column) { return !column.shown; }),
              all.end());

    std::ostringstream html;
    html << "<html><body><div class=\"review\">" << notice_;
    const std::string name = workspace_->reference(chapter_ * 1000 + 1);
    html << "<h3 class=\"review-title\">"
         << tr("{chapter}, side by side",
               {{"chapter", htmlText(referenceText(name.substr(0, name.rfind(':'))))}})
         << "</h3>";
    if (models < 2) {
        html << "<p>" << (models == 0 ? tr("There are no drafts of this chapter yet.")
                                      : tr("Only one AI model has drafted this chapter."))
             << " "
             << tr("To compare models, open \"Draft with AI\" in the Tools menu, check the models "
                   "in the AI Settings, and draft the chapter.")
             << "</p>";
    } else {
        const auto wordings = std::count_if(all.begin(), all.end(), [](const Column& column) {
            return column.kind != Column::Kind::Bible;
        });
        html << "<div class=\"review-state\">"
             << tr("Click a wording to open its verse with that wording.") << " "
             << (wordings > 2 ? tr("Where a wording is much like the first one, the words that "
                                   "differ from it are marked.")
                              : tr("Where two wordings are much alike, the words that differ are "
                                   "marked."))
             << "</div>";
    }
    html << "<p>" << link("columns:", tr("Choose what to show")) << "</p>";
    if (all.empty()) return html.str() + "</div></body></html>";

    const auto verses = workspace_->greek().verses(chapter_ * 1000, chapter_ * 1000 + 999);
    const auto results =
        workspace_->project().verseResults(chapter_ * 1000, chapter_ * 1000 + 999);
    std::map<int, ApprovalCount> approvals;
    for (const auto& item : reviewer().items(chapter_ * 1000, chapter_ * 1000 + 999)) {
        approvals[item.verse] = item.approvals;
    }
    std::string head = "<tr><th class=\"comparison-number\"></th>";
    for (const auto& column : all) {
        head += "<th>" + htmlText(column.title);
        if (column.kind == Column::Kind::Drafts) {
            const auto count = static_cast<int>(column.drafts.drafts.size());
            int problems = 0;
            for (const auto& item : column.drafts.drafts) problems += !item.second.problems.empty();
            head += "<div class=\"review-state\">" + trn("{n} verse", "{n} verses", count);
            if (problems > 0) {
                head += ", " + trn("{n} with something to look at",
                                   "{n} with something to look at", problems);
            }
            head += "</div>";
        }
        head += "</th>";
    }
    head += "</tr>";

    html << "<table class=\"comparison\">";
    int row = 0;
    for (const int verse : verses) {
        if (row++ % kHeadEvery == 0) html << head;
        const auto found = results.find(verse);
        const VerseResult result = found == results.end() ? VerseResult() : found->second;

        // What each column says, and which ones can be compared.
        std::vector<std::string> texts;
        std::vector<std::size_t> translations;
        for (const auto& column : all) {
            std::string text;
            if (column.kind == Column::Kind::Bible) {
                text = workspace_->bibleText(column.title, verse);
            } else {
                const auto draft = column.drafts.drafts.find(verse);
                if (column.kind == Column::Kind::Approved) text = result.text;
                else if (draft != column.drafts.drafts.end()) text = draft->second.text;
                if (!text.empty()) translations.push_back(texts.size());
            }
            texts.push_back(std::move(text));
        }

        const std::string number = std::to_string(verse % 1000);
        // Rows have no place of their own on the page, so the cell has the name.
        html << "<tr" << (verse == selected_ ? " class=\"review-selected\"" : "")
             << "><td id=\"v" << number
             << "\" class=\"comparison-number\"><a class=\"review-open\" href=\"verse:" << verse
             << "\"><span class=\"review-number\">" << number << "</span></a>";
        if (result.state != VerseState::NoDraft && result.state != VerseState::ToReview) {
            html << "<div class=\"review-state\">"
                 << verseStateText(result.state, approvals[verse]) << "</div>";
        }
        html << "</td>";
        for (std::size_t i = 0; i < all.size(); ++i) {
            html << "<td>";
            const auto draft = all[i].drafts.drafts.find(verse);
            const bool isDraft = draft != all[i].drafts.drafts.end();
            if (texts[i].empty() || all[i].kind == Column::Kind::Bible) {
                html << htmlText(texts[i]) << "</td>";
                continue;
            }
            // Compare with the first one, and two with each other.
            std::size_t other = translations.front();
            if (other == i && translations.size() == 2) other = translations.back();
            html << "<a class=\"review-open\" href=\""
                 << (isDraft ? "choose:" + std::to_string(verse) + ":" + draft->second.id
                             : "verse:" + std::to_string(verse))
                 << "\">" << markedHtml(markFewChanges(texts[i], texts[other])) << "</a>";
            if (isDraft) {
                const VerseWording& wording = draft->second;
                if (wording.rejected) {
                    html << " <span class=\"review-state\">" << tr("rejected") << "</span>";
                }
                if (!wording.acceptedBy.empty()) {
                    html << " <span class=\"review-state\">" << approvedBy(wording) << "</span>";
                }
                for (const auto& problem : wording.problems) {
                    html << "<div class=\"" << (problem.serious ? "review-problem" : "review-note")
                         << "\">" << htmlText(draftProblemText(problem.message)) << "</div>";
                }
            }
            html << "</td>";
        }
        html << "</tr>";
    }
    html << "</table></div></body></html>";
    return html.str();
}

std::string ReviewPanel::versePage() const {
    std::ostringstream html;
    html << "<html><body><div class=\"review\">" << notice_;
    if (!workspace_->trouble().empty()) {
        html << "<div class=\"review-problem\">" << htmlText(workspace_->trouble()) << "</div>";
    }
    html << "<h3 class=\"review-title\">" << htmlText(referenceText(workspace_->reference(verse_)))
         << " <span class=\"review-state\">"
         << verseStateText(review_.result.state, review_.approvals) << "</span></h3>";
    const std::string about = explanation(review_);
    if (!about.empty()) html << "<div class=\"review-note\">" << htmlText(about) << "</div>";

    html << "<div class=\"review-greek\">";
    const auto agreed = wordingsOf(workspace_->project());
    for (const auto& word : workspace_->greek().words(verse_)) {
        const std::string details = word.lemma + " (" + word.strong + "): " + word.gloss +
                                    (word.parsing.empty() ? "" : "\n" + word.parsingText());
        html << "<span class=\"review-word\"><a class=\"review-greek-word\" href=\"strongs:"
             << htmlText(word.strong) << "\" title=\"" << htmlText(details) << "\">"
             << htmlText(word.text) << "</a><br/><span class=\"review-gloss\">"
             << htmlText(word.shortGloss(uiLanguage()));
        // The wording that was agreed on, or a way to add one.
        const auto entries = agreed.find(word.strong);
        if (entries == agreed.end() && word.hasContent) {
            html << " <a class=\"review-add\" href=\"word:" << htmlText(word.strong)
                 << "\" title=\""
                 << htmlText(tr("Agree on a wording for {word}", {{"word", word.lemma}}))
                 << "\">+</a>";
        }
        html << "</span>";
        if (entries != agreed.end()) {
            html << "<br/><a class=\"review-agreed\" href=\"word:" << htmlText(word.strong)
                 << "\" title=\"" << htmlText(tr("In the list of agreed words")) << "\">";
            for (std::size_t i = 0; i < entries->second.size(); ++i) {
                html << (i ? " / " : "") << htmlText(entries->second[i].wording)
                     << (entries->second[i].agreed ? "" : "?");
            }
            html << "</a>";
        }
        html << "</span> ";
    }
    html << "</div>";
    for (const auto& module : workspace_->shownBibles()) {
        const std::string text = workspace_->bibleText(module, verse_);
        if (text.empty()) continue;
        html << "<div class=\"review-bible\"><span class=\"review-number\">" << htmlText(module)
             << "</span> " << htmlText(text) << "</div>";
    }

    // The verses around it, for the flow of the text.
    std::string around;
    for (const int verse : {verse_ - 1, verse_ + 1}) {
        const std::string text = reviewer().wordingNow(verse);
        if (text.empty()) continue;
        around += "<div class=\"review-bible\"><a class=\"review-open\" href=\"verse:" +
                  std::to_string(verse) + "\"><span class=\"review-number\">" +
                  std::to_string(verse % 1000) + "</span> " + htmlText(text) + "</a></div>";
    }

    if (!review_.wordings.empty()) {
        html << "<h4 class=\"review-heading\">" << tr("Wordings") << "</h4>";
        if (review_.wordings.size() > 1) {
            html << "<div class=\"review-state\">"
                 << tr("Marked words differ from the wording below them.") << "</div>";
        }
    }
    for (std::size_t i = 0; i < review_.wordings.size(); ++i) {
        const VerseWording& item = review_.wordings[i];
        html << "<div class=\"review-line\">";
        const bool hasOlder = i + 1 < review_.wordings.size();
        const std::string& below = hasOlder ? review_.wordings[i + 1].text : item.text;
        // Two models rarely have much in common.
        html << markedHtml(item.isDraft ? markFewChanges(item.text, below)
                                        : markChanges(item.text, below));
        html << " <span class=\"review-state\">"
             << tr(item.isDraft ? trLater("draft by {author}") : trLater("by {author}"),
                   {{"author", htmlText(item.author)}})
             << ", " << day(item.madeAt);
        if (item.rejected) html << ", " << tr("rejected");
        if (!item.acceptedBy.empty()) html << ", " << approvedBy(item);
        html << "</span>";
        if (review_.wordings.size() > 1 || !item.rejected) {
            html << " " << link("use:" + item.id, trc("Use this wording", "Use"));
        }
        html << "</div>";
        for (const auto& problem : item.problems) {
            html << "<div class=\"" << (problem.serious ? "review-problem" : "review-note")
                 << "\">" << htmlText(draftProblemText(problem.message)) << "</div>";
        }
    }

    if (!review_.remarks.empty()) {
        html << "<h4 class=\"review-heading\">" << tr("Notes") << "</h4>";
    }
    for (const auto& remark : review_.remarks) {
        html << "<div class=\"review-line\"><span class=\"review-number\">"
             << htmlText(remark.author) << "</span> " << remarkText(remark.kind);
        std::vector<std::string> labels;
        for (const auto& reason : remark.reasons) labels.push_back(reviewReasonLabel(reason));
        if (!labels.empty()) html << " (" << htmlText(joined(labels)) << ")";
        if (!remark.text.empty()) html << ": " << htmlText(remark.text);
        html << " <span class=\"review-state\">" << day(remark.madeAt) << "</span></div>";
    }
    if (!around.empty()) {
        html << "<h4 class=\"review-heading\">" << tr("Before and after") << "</h4>" << around;
    }
    html << "</div></body></html>";
    return html.str();
}

void ReviewPanel::showChecks() {
    if (filling_ || !verse_ || !isReady()) return;
    const std::string language = workspace_->folder().info().language;
    const std::string text = cleanDraftText(wording_->text(), language);
    std::string message;
    bool serious = false;
    if (!text.empty()) {
        for (const auto& problem :
             checkDraft({verse_ % 1000, text, {}}, language,
                        workspace_->greek().verseText(verse_),
                        workspace_->bibleText(kEnglishModule, verse_))) {
            message += (message.empty() ? "" : ". ") + draftProblemText(problem.message);
            serious = serious || problem.serious;
        }
    }
    if (message.empty() && !baseText_.empty() && text != baseText_) {
        message = tr("Changed from the wording you started with");
    }
    checks_->labelcolor(serious ? app_->themePalette().danger : FL_FOREGROUND_COLOR);
    setPlainLabel(checks_, message);
}

// --- Writing and deciding --------------------------------------------------------------

/// What this computer keeps for the project that is open.
void ReviewPanel::loadUnfinished() {
    unfinished_.clear();
    columnChoices_.clear();
    if (!workspace_->folder().isOpen()) return;
    Json saved;
    std::string error;
    if (Json::parse(workspace_->project().setting(kColumnsKey), saved, error)) {
        for (std::size_t i = 0; i < saved.keys().size(); ++i) {
            columnChoices_[saved.keys()[i]] = saved.items()[i].boolean();
        }
    }
    if (!Json::parse(workspace_->project().setting(kUnfinishedKey), saved, error)) return;
    for (std::size_t i = 0; i < saved.keys().size(); ++i) {
        const Json& item = saved.items()[i];
        Unfinished work;
        work.baseId = item.text("base");
        work.text = item.text("text");
        work.note = item.text("note");
        if (const Json* reasons = item.find("reasons")) {
            for (const Json& reason : reasons->items()) work.reasons.push_back(reason.string());
        }
        unfinished_[std::atoi(saved.keys()[i].c_str())] = work;
    }
}

/// It is only kept on this computer, beside the index of the project.
void ReviewPanel::saveUnfinished() {
    if (!workspace_->folder().isOpen()) return;
    Json out = Json::object();
    for (const auto& [verse, work] : unfinished_) {
        Json item = Json::object();
        item.set("base", work.baseId);
        item.set("text", work.text);
        item.set("note", work.note);
        Json reasons = Json::array();
        for (const auto& reason : work.reasons) reasons.push(reason);
        item.set("reasons", std::move(reasons));
        out.set(std::to_string(verse), std::move(item));
    }
    const std::string text = out.dump();
    if (workspace_->project().setting(kUnfinishedKey) != text) {
        workspace_->project().setSetting(kUnfinishedKey, text);
    }
}

bool ReviewPanel::isTouched() const {
    const ReviewNote written = note();
    return wording_->text() != baseText_ || !written.text.empty() || !written.reasons.empty();
}

void ReviewPanel::keepUnfinished() {
    if (!verse_ || !workspace_->folder().isOpen()) return;
    if (isTouched()) {
        const ReviewNote written = note();
        unfinished_[verse_] = {baseId_, wording_->text(), written.text, written.reasons};
    } else {
        unfinished_.erase(verse_);
    }
    saveUnfinished();
}

/// Fill the editor for the verse that is shown now.
void ReviewPanel::startVerse() {
    review_ = reviewer().look(verse_);
    const auto found = unfinished_.find(verse_);
    Unfinished work;
    if (found != unfinished_.end()) work = found->second;
    baseId_ = found != unfinished_.end() ? work.baseId : review_.startId;
    ProjectRecord base;
    baseText_.clear();
    if (!baseId_.empty() && workspace_->project().find(baseId_, base)) {
        baseText_ = base.body.text("text");
    }
    filling_ = true;
    wording_->value(found != unfinished_.end() ? work.text.c_str() : baseText_.c_str());
    wording_->insert_position(wording_->size());
    filling_ = false;
    setNote(work);
}

void ReviewPanel::setNote(const Unfinished& from) {
    noteInput_->value(from.note.c_str());
    for (int i = 0; i < static_cast<int>(std::size(kReviewReasons)); ++i) {
        const bool on = std::count(from.reasons.begin(), from.reasons.end(),
                                   kReviewReasons[i].id) > 0;
        reasons_->mode(i, FL_MENU_TOGGLE | (on ? FL_MENU_VALUE : 0));
    }
    showReasons();
}

ReviewNote ReviewPanel::note() const {
    ReviewNote out;
    out.text = trimmedText(noteInput_->value());
    for (int i = 0; i < static_cast<int>(std::size(kReviewReasons)); ++i) {
        if (reasons_->mode(i) & FL_MENU_VALUE) out.reasons.push_back(kReviewReasons[i].id);
    }
    return out;
}

void ReviewPanel::showReasons() {
    std::vector<std::string> labels;
    for (const auto& reason : note().reasons) labels.push_back(reviewReasonLabel(reason));
    const int count = static_cast<int>(labels.size());
    reasons_->copy_label(count == 0   ? tr("Reason")
                         : count == 1 ? labels[0].c_str()
                                      : trn("{n} reason", "{n} reasons", count).c_str());
    reasons_->copy_tooltip(count == 0 ? tr("What the note or your change is about")
                                      : joined(labels).c_str());
    reasons_->redraw();
}

void ReviewPanel::useWording(const std::string& id) {
    const VerseWording* chosen = review_.wording(id);
    if (!chosen) return;
    baseId_ = chosen->id;
    baseText_ = chosen->text;
    // This way it can be undone in the editor.
    wording_->replace(0, wording_->size(), baseText_.c_str());
    showChecks();
    wording_->take_focus();
}

bool ReviewPanel::needsNote(const char* why) {
    if (!note().text.empty()) return true;
    noteInput_->take_focus();
    fl_alert("%s", why);
    return false;
}

/// What was done names the verse with {verse}.
void ReviewPanel::finish(bool saved, const std::string& error, const char* what) {
    if (!saved) {
        fl_alert("%s", error.c_str());
        return;
    }
    const int verse = verse_;
    unfinished_.erase(verse);
    saveUnfinished();
    verse_ = 0;  // what is in the editor is done with
    workspace_->workDone();

    const ReviewItem item = reviewer().items(verse, verse).at(0);
    const VerseState state = item.state;
    std::string text = tr(what, {{"verse", link("verse:" + std::to_string(verse),
                                                referenceText(workspace_->reference(verse)))}});
    const auto add = [&text](const std::string& more) { text += " " + htmlText(more); };
    if (state == VerseState::SecondReview && item.approvals.isPartial()) {
        add(tr("It has {given} of {needed} approvals now.",
               {{"given", std::to_string(item.approvals.given)},
                {"needed", std::to_string(item.approvals.needed)}}));
    } else if (state == VerseState::SecondReview) {
        add(tr("It waits for another person now."));
    } else if (state == VerseState::ToSettle) {
        add(tr("It still has to be settled with the others."));
    } else if (state != VerseState::Approved && state != VerseState::Redraft) {
        add("(" + verseStateText(state, item.approvals) + ")");
    }
    const int next = findVerse(verse, 1);
    if (!next) add(tr("There are no more verses in this list after it."));
    notice_ = "<div class=\"review-notice\">" + text + "</div>";
    goToVerse(next ? next : verse, true);
}

void ReviewPanel::approve() {
    if (!verse_ || !workspace_->askPerson()) return;
    Reviewer person = reviewer();
    const bool saved = person.approve(verse_, baseId_, wording_->text(), note());
    finish(saved, person.lastError(), trLater("{verse} is approved by you."));
}

void ReviewPanel::askForAnotherLook() {
    if (!verse_ || !needsNote(tr("Write your question in the note first.")) ||
        !workspace_->askPerson()) {
        return;
    }
    Reviewer person = reviewer();
    const bool saved = person.flag(verse_, baseId_, note());
    finish(saved, person.lastError(), trLater("{verse} has your question now."));
}

void ReviewPanel::rejectDraft() {
    if (!verse_ ||
        !needsNote(tr("Write in the note what is wrong with the draft first. The AI is given your "
                      "note, so that the next draft can be better.")) ||
        !workspace_->askPerson()) {
        return;
    }
    Reviewer person = reviewer();
    const int verse = verse_;
    const bool saved = person.reject(verse, baseId_, note());
    if (saved && workspace_->project().verseResult(verse).state == VerseState::ToReview) {
        // Go on with the draft of another model.
        unfinished_.erase(verse);
        saveUnfinished();
        verse_ = 0;
        workspace_->workDone();
        notice_ = std::string("<div class=\"review-notice\">") +
                  tr("You rejected a draft of this verse. Here is another one.") + "</div>";
        goToVerse(verse, true);
        return;
    }
    finish(saved, person.lastError(), trLater("{verse} waits for a new draft now."));
}

void ReviewPanel::addComment() {
    if (!verse_ || !needsNote(tr("Write your comment in the note first.")) ||
        !workspace_->askPerson()) {
        return;
    }
    Reviewer person = reviewer();
    if (!person.comment(verse_, baseId_, note().text)) {
        fl_alert("%s", person.lastError().c_str());
        return;
    }
    setNote({});
    workspace_->workDone();
}

void ReviewPanel::decideFinally() {
    if (!verse_ ||
        !workspace_->mayManage(tr("In this project, only administrators of the review page can "
                                  "make final decisions.")) ||
        !needsNote(tr("Write the reason for the final decision in the note first.")) ||
        !workspace_->askPerson()) {
        return;
    }
    const std::string question =
        tr("Approve {verse} with the wording in the editor, in place of everybody's decisions?",
           {{"verse", referenceText(workspace_->reference(verse_))}});
    if (fl_choice("%s", tr("Cancel"), tr("Final Decision"), nullptr, question.c_str()) != 1) return;
    Reviewer person = reviewer();
    const bool saved = person.decideFinally(verse_, baseId_, wording_->text(), note().text);
    finish(saved, person.lastError(), trLater("{verse} is approved by your final decision."));
}

void ReviewPanel::undoChanges() {
    if (!verse_) return;
    unfinished_.erase(verse_);
    startVerse();
    saveUnfinished();
    renderAll(true);
    wording_->take_focus();
}

} // namespace verdad
