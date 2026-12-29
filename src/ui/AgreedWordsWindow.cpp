#include "ui/AgreedWordsWindow.h"

#include "app/VerdadApp.h"
#include "ui/HtmlWidget.h"
#include "ui/MainWindow.h"
#include "ui/UiFontUtils.h"
#include "ui/WindowSizeKeeper.h"
#include "ui/WordingInput.h"

#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Input.H>
#include <FL/fl_ask.H>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <sstream>
#include <utility>

namespace verdad {
namespace {

constexpr int kMargin = 14;
constexpr int kGap = 8;
constexpr int kRowH = 28;
constexpr int kLabelW = 84;
constexpr int kHeadingH = 42;
constexpr std::size_t kMostWords = 100;   // of a search
constexpr std::size_t kMostVerses = 200;  // of each kind

constexpr const char* kWholeListLink =
    "<p><a class=\"review-link\" href=\"list:\">Show the whole list</a></p>";

std::string wordingsText(const AgreedWord& word) {
    std::string out;
    for (const auto& entry : word.entries) out += (out.empty() ? "" : " / ") + entry.wording;
    return out;
}

} // namespace

template <void (AgreedWordsWindow::*Method)()>
void AgreedWordsWindow::on(Fl_Widget* widget) {
    widget->callback(
        [](Fl_Widget*, void* data) { (static_cast<AgreedWordsWindow*>(data)->*Method)(); },
        this);
}

AgreedWordsWindow::AgreedWordsWindow(VerdadApp* app,
                                     std::shared_ptr<TranslationWorkspace> workspace)
    : Fl_Double_Window(780, 660, "Agreed Words")
    , app_(app)
    , workspace_(std::move(workspace)) {
    build();
    callback([](Fl_Widget* w, void*) { static_cast<AgreedWordsWindow*>(w)->requestClose(); });
    workspace_->addView(this);
    workspace_->start();
    projectChanged();
}

AgreedWordsWindow::~AgreedWordsWindow() {
    workspace_->removeView(this);
}

void AgreedWordsWindow::build() {
    // Places are set in layout().
    auto label = [](const char* text) {
        auto* box = new Fl_Box(0, 0, kLabelW, kRowH, text);
        box->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        return box;
    };
    findLabel_ = label("Find a word");
    find_ = new Fl_Input(0, 0, 10, kRowH);
    find_->tooltip("Greek with or without accents, an English meaning, a wording of the "
                   "translation, or a Strong's number");
    find_->when(FL_WHEN_CHANGED);
    on<&AgreedWordsWindow::search>(find_);
    page_ = new HtmlWidget(0, 0, 10, 10);
    page_->setLinkCallback([this](const std::string& url) { followLink(url); });
    std::ifstream css(app_->getDataDir() + "/master.css");
    if (css.is_open()) {
        page_->setMasterCSS(std::string(std::istreambuf_iterator<char>(css),
                                        std::istreambuf_iterator<char>()));
    }

    form_ = new Fl_Group(0, 0, 10, 10);
    heading_ = new Fl_Box(0, 0, 10, kHeadingH);
    heading_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP | FL_ALIGN_CLIP);
    wordingLabel_ = label("Wording");
    wording_ = new WordingInput(0, 0, 10, kRowH);
    wording_->tooltip("The word itself, or only the part of it that is the same in every form");
    wording_->setFinishCallback([this] { save(); }, true);
    letters_ = new LetterBar(0, 0, 10, kRowH);
    noteLabel_ = label("Note");
    note_ = new WordingInput(0, 0, 10, kRowH);
    note_->tooltip("When to use this wording, and what to use elsewhere. The AI is given the "
                   "note too.");
    note_->setFinishCallback([this] { save(); }, true);
    letters_->setInputs({wording_, note_});
    agreed_ = new Fl_Check_Button(0, 0, 10, kRowH, "Agreed: the AI has to use this wording");
    agreed_->tooltip("Leave this off for a suggestion that you still want to talk about. It "
                     "stays in the list, but the AI isn't told.");
    save_ = new Fl_Button(0, 0, 10, kRowH, "Save");
    on<&AgreedWordsWindow::save>(save_);
    remove_ = new Fl_Button(0, 0, 10, kRowH, "Take Out of the List");
    on<&AgreedWordsWindow::remove>(remove_);
    verses_ = new Fl_Button(0, 0, 10, kRowH, "Show Verses");
    verses_->tooltip("Show how the verses with this Greek word are translated now");
    on<&AgreedWordsWindow::showVerses>(verses_);
    form_->end();
    message_ = new Fl_Box(0, 0, 10, kRowH);
    message_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP | FL_ALIGN_CLIP);
    close_ = new Fl_Button(0, 0, 10, kRowH, "Close");
    close_->callback(
        [](Fl_Widget*, void* data) { static_cast<AgreedWordsWindow*>(data)->requestClose(); },
        this);
    end();
    size_range(560, 460);
    applyAppearance();
    new WindowSizeKeeper(*this, *app_, "agreed_words");
}

void AgreedWordsWindow::resize(int X, int Y, int W, int H) {
    Fl_Double_Window::resize(X, Y, W, H);
    if (close_) layout();
}

void AgreedWordsWindow::layout() {
    const int width = w() - 2 * kMargin;
    const int fields = kMargin + kLabelW;
    findLabel_->resize(kMargin, kMargin, kLabelW, kRowH);
    find_->resize(fields, kMargin, width - kLabelW, kRowH);

    int bottom = h() - kMargin - kRowH;
    close_->resize(w() - kMargin - 90, bottom, 90, kRowH);
    message_->resize(kMargin, bottom, width - 90 - kGap, kRowH);

    const int below = bottom - kGap;
    bottom = below - kRowH;
    save_->resize(fields, bottom, 110, kRowH);
    remove_->resize(fields + 110 + kGap, bottom, 180, kRowH);
    verses_->resize(fields + 290 + 2 * kGap, bottom, 130, kRowH);
    bottom -= kRowH + 2;
    agreed_->resize(fields, bottom, width - kLabelW, kRowH);
    const int inputH = std::max(kRowH, wording_->textsize() * 14 / 10 + 8);
    bottom -= inputH + 2;
    noteLabel_->resize(kMargin, bottom, kLabelW, inputH);
    note_->resize(fields, bottom, width - kLabelW, inputH);
    if (letters_->visible()) {
        bottom -= kRowH + 4;
        letters_->resize(fields, bottom, width - kLabelW, kRowH);
    }
    bottom -= inputH + 2;
    wordingLabel_->resize(kMargin, bottom, kLabelW, inputH);
    wording_->resize(fields, bottom, width - kLabelW, inputH);
    bottom -= kHeadingH;
    heading_->resize(kMargin, bottom, width, kHeadingH);
    form_->Fl_Widget::resize(kMargin, bottom, width, below - bottom);
    form_->init_sizes();
    const int top = kMargin + kRowH + kGap;
    page_->resize(kMargin, top, width, std::max(20, bottom - top));
    init_sizes();
    redraw();
}

void AgreedWordsWindow::applyAppearance() {
    ui_font::applyCurrentAppUiFont(this);
    for (auto* input : {wording_, note_}) {
        input->textfont(app_->textEditorFont());
        input->textsize(app_->appearanceSettings().textFontSize);
    }
    page_->setStyleOverrideCss(app_->textStyleOverrideCss());
    layout();
}

void AgreedWordsWindow::open(const std::string& strong) {
    show();
    take_focus();
    if (strong.empty() || !words_) {
        find_->take_focus();
        return;
    }
    if (!choose(strong)) return;
    // A word that isn't in the list is shown by looking for it.
    find_->value(word_.entries.empty() ? strong.c_str() : "");
    showingVerses_ = false;
    render(false);
    page_->scrollToAnchor(strong);
    wording_->take_focus();
}

bool AgreedWordsWindow::requestClose() {
    if (shown() && !mayLeaveWord()) return false;
    fillForm();
    hide();
    return true;
}

// --- News about the project ----------------------------------------------------

bool AgreedWordsWindow::leaveProject() {
    return mayLeaveWord();
}

void AgreedWordsWindow::projectChanged() {
    words_.reset();
    word_ = AgreedWord();
    showingVerses_ = false;
    if (workspace_->isReady()) {
        words_ = std::make_unique<AgreedWords>(workspace_->project(), workspace_->greek());
    }
    letters_->showFor(words_ ? workspace_->folder().info().language : "");
    words_ ? find_->activate() : find_->deactivate();
    layout();
    fillForm();
    render(false);
}

void AgreedWordsWindow::workChanged() {
    if (!words_) return;
    // Never change what somebody is writing.
    if (!word_.word.strong.empty() && !isTouched()) {
        word_ = words_->word(word_.word.strong);
        fillForm();
    }
    if (shown()) render(true);
}

// --- The list and the verses -----------------------------------------------------

void AgreedWordsWindow::render(bool keepPosition) {
    const std::string html = "<html><body><div class=\"review\">" +
                             (!words_          ? "<p>" + htmlText(workspace_->whatIsMissing()) + "</p>"
                              : showingVerses_ ? versesPage()
                                               : listPage()) +
                             "</div></body></html>";
    const int position = page_->scrollY();
    page_->setHtml(html);
    page_->setScrollY(keepPosition ? position : 0);
}

std::string AgreedWordsWindow::listPage() const {
    const std::string query = trimmedText(find_->value());
    const auto words = query.empty() ? words_->list() : words_->find(query);
    if (words.empty()) {
        return query.empty()
                   ? "<h3 class=\"review-title\">There are no agreed words yet</h3>"
                     "<p>Put a word in this list when the whole translation should use the same "
                     "wording for it, such as the words for faith, grace, repent or baptize. The "
                     "AI is given the wordings with every passage that has the word.</p>"
                     "<p>To begin, type an English meaning or a Greek word above. In the Review "
                     "tab you can also click the + beside a word.</p>"
                   : "<p>No word of the Greek text fits \"" + htmlText(query) + "\".</p>" + kWholeListLink;
    }

    std::ostringstream html;
    html << "<table class=\"agreed-words\">";
    for (std::size_t i = 0; i < std::min(words.size(), kMostWords); ++i) {
        const AgreedWord& word = words[i];
        const std::string open =
            "<a class=\"review-open\" href=\"word:" + htmlText(word.word.strong) + "\">";
        html << "<tr" << (word.word.strong == word_.word.strong ? " class=\"review-selected\"" : "")
             << "><td id=\"" << htmlText(word.word.strong) << "\" class=\"agreed-greek\">" << open
             << htmlText(word.word.lemma.empty() ? word.word.strong : word.word.lemma)
             << "</a></td><td class=\"agreed-meaning\">" << open << htmlText(word.word.gloss)
             << "</a> <span class=\"review-state\">"
             << countedText(word.word.verses, "verse", "verses") << "</span></td><td>";
        if (word.entries.empty()) {
            html << open << "<span class=\"review-state\">no wording yet</span></a>";
        }
        for (std::size_t n = 0; n < word.entries.size(); ++n) {
            const WordingEntry& entry = word.entries[n];
            html << "<div><a class=\"review-open\" href=\"word:" << htmlText(word.word.strong)
                 << ":" << n << "\"><span class=\"review-number\">" << htmlText(entry.wording)
                 << "</span></a>";
            if (!entry.agreed) html << " <span class=\"review-state\">not agreed yet</span>";
            if (word.entries.size() > 1) {
                html << " <span class=\"review-state\">by " << htmlText(entry.author)
                     << "</span>";
            }
            if (!entry.note.empty()) {
                html << "<div class=\"review-note\">" << htmlText(entry.note) << "</div>";
            }
            html << "</div>";
        }
        if (word.entries.size() > 1) {
            html << "<div class=\"review-problem\">This word was changed in two places. Click the "
                    "wording that should stay, and save it.</div>";
        }
        html << "</td></tr>";
    }
    html << "</table>";
    if (words.size() > kMostWords) {
        html << "<p class=\"review-state\">There are " << words.size() - kMostWords
             << " more. Type more of the word.</p>";
    }
    if (!query.empty()) html << kWholeListLink;
    return html.str();
}

std::string AgreedWordsWindow::versesPage() const {
    std::ostringstream html;
    html << "<p><a class=\"review-link\" href=\"back:\">Back to the list</a></p>"
         << "<h3 class=\"review-title\">Verses with " << htmlText(word_.word.lemma) << "</h3>";
    const auto uses = words_->uses(word_.word.strong, workspace_->person());
    if (uses.empty()) {
        html << "<p>None of the verses with this word is translated yet.</p>";
    } else if (!word_.entries.empty()) {
        html << "<div class=\"review-state\">The wording of the list is marked where a verse has "
                "it. Click a verse to open it in the Review tab.</div>";
    }
    for (const bool approved : {true, false}) {
        std::size_t count = 0;
        for (const auto& use : uses) {
            if ((use.state == VerseState::Approved) != approved) continue;
            if (count++ == 0) {
                html << "<h4 class=\"review-heading\">"
                     << (approved ? "Approved" : "Not approved yet") << "</h4>";
            }
            if (count > kMostVerses) continue;
            html << "<div class=\"review-line\"><a class=\"review-open\" href=\"verse:"
                 << use.verse << "\"><span class=\"review-number\">"
                 << htmlText(workspace_->reference(use.verse)) << "</span> "
                 << markedHtml(markWording(use.text, word_.entries)) << "</a></div>";
        }
        if (count > kMostVerses) {
            html << "<p class=\"review-state\">There are " << count - kMostVerses << " more.</p>";
        }
    }
    return html.str();
}

void AgreedWordsWindow::followLink(const std::string& url) {
    const auto colon = url.find(':');
    const std::string kind = url.substr(0, colon);
    const std::string target = colon == std::string::npos ? "" : url.substr(colon + 1);
    if (!words_) return;
    if (kind == "word") {
        const auto number = target.find(':');
        if (!choose(target.substr(0, number),
                    number == std::string::npos
                        ? kNewest
                        : static_cast<std::size_t>(std::atoi(target.c_str() + number + 1)))) {
            return;
        }
        render(true);
        wording_->take_focus();
    } else if (kind == "verse" && app_->mainWindow()) {
        app_->mainWindow()->show();
        app_->mainWindow()->reviewTranslation(std::atoi(target.c_str()));
    } else if (kind == "list" || kind == "back") {
        if (kind == "list") find_->value("");
        showingVerses_ = false;
        render(false);
        if (!word_.word.strong.empty()) page_->scrollToAnchor(word_.word.strong);
    }
}

void AgreedWordsWindow::search() {
    showingVerses_ = false;
    render(false);
}

// --- One word ----------------------------------------------------------------------

bool AgreedWordsWindow::choose(const std::string& strong, std::size_t entry) {
    if (strong == word_.word.strong && (entry == kNewest || entry == entry_)) return true;
    if (!mayLeaveWord()) return false;
    word_ = words_->word(strong);
    entry_ = entry;
    fillForm();
    return true;
}

const WordingEntry* AgreedWordsWindow::entry() const {
    if (word_.entries.empty()) return nullptr;
    return &word_.entries[std::min(entry_, word_.entries.size() - 1)];
}

void AgreedWordsWindow::fillForm() {
    const GreekLexeme& word = word_.word;
    std::string heading = "Choose a word in the list, or find another one, to give it a wording.";
    if (!word.strong.empty()) {
        heading = word.lemma + " (" + word.strong + ")";
        if (!word.gloss.empty()) heading += ": " + word.gloss;
    }
    setPlainLabel(heading_, heading);
    const WordingEntry* shown = entry();
    wording_->value(shown ? shown->wording.c_str() : "");
    note_->value(shown ? shown->note.c_str() : "");
    for (auto* input : {wording_, note_}) input->insert_position(input->size());
    agreed_->value(!shown || shown->agreed);
    setPlainLabel(message_, "");
    word.strong.empty() || !words_ ? form_->deactivate() : form_->activate();
    word_.entries.empty() ? remove_->deactivate() : remove_->activate();
}

bool AgreedWordsWindow::isTouched() const {
    if (word_.word.strong.empty()) return false;
    const std::string wording = trimmedText(wording_->text().c_str());
    const std::string note = trimmedText(note_->text().c_str());
    const WordingEntry* before = entry();
    if (!before) return !wording.empty() || !note.empty();
    return wording != before->wording || note != before->note ||
           (agreed_->value() != 0) != before->agreed;
}

bool AgreedWordsWindow::mayLeaveWord() {
    if (!isTouched()) return true;
    show();
    const int answer = fl_choice("The changes to %s aren't saved yet.", "Go Back", "Save",
                                 "Don't Save", word_.word.lemma.c_str());
    return answer == 2 || (answer == 1 && saveWord());
}

bool AgreedWordsWindow::saveWord() {
    if (!words_ || word_.word.strong.empty() || !workspace_->askPerson()) return false;
    if (!words_->save(workspace_->person(), word_.word.strong, wording_->text(), note_->text(),
                      agreed_->value() != 0)) {
        fl_alert("%s", words_->lastError().c_str());
        return false;
    }
    word_ = words_->word(word_.word.strong);
    fillForm();
    workspace_->workDone();
    return true;
}

/// Where the word is already translated, since that may have to change.
std::string AgreedWordsWindow::usesText() const {
    const auto uses = words_->uses(word_.word.strong, workspace_->person());
    if (uses.empty()) return "";
    const auto approved = std::count_if(uses.begin(), uses.end(), [](const WordUse& use) {
        return use.state == VerseState::Approved;
    });
    const int drafts = static_cast<int>(uses.size()) - static_cast<int>(approved);
    std::string out;
    if (approved > 0) {
        out = countedText(static_cast<int>(approved), "approved verse", "approved verses");
    }
    if (drafts > 0) {
        out += (out.empty() ? "" : " and ") + countedText(drafts, "draft", "drafts");
    }
    return "The Greek word is in " + out + ": see \"Show Verses\".";
}

void AgreedWordsWindow::save() {
    if (!saveWord()) return;
    setPlainLabel(message_, "Saved. " + usesText());
    page_->scrollToAnchor(word_.word.strong);
    // Ready for the next word.
    find_->take_focus();
    find_->insert_position(find_->size(), 0);
}

void AgreedWordsWindow::remove() {
    if (!words_ || word_.entries.empty() || !workspace_->askPerson()) return;
    const std::string lemma = word_.word.lemma;
    if (fl_choice("Take %s (%s) out of the list? The verses that are translated stay as they "
                  "are.",
                  "Cancel", "Take Out", nullptr, lemma.c_str(), wordingsText(word_).c_str()) != 1) {
        return;
    }
    if (!words_->remove(workspace_->person(), word_.word.strong)) {
        fl_alert("%s", words_->lastError().c_str());
        return;
    }
    word_ = AgreedWord();
    showingVerses_ = false;
    fillForm();
    workspace_->workDone();
    setPlainLabel(message_, lemma + " isn't in the list any more.");
}

void AgreedWordsWindow::showVerses() {
    if (!words_ || word_.word.strong.empty()) return;
    showingVerses_ = true;
    render(false);
}

} // namespace verdad
