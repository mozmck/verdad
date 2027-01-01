#include "ui/LeftPane.h"
#include "app/VerdadApp.h"
#include "app/BookNames.h"
#include "app/Translations.h"
#include "ui/ModulePanel.h"
#include "ui/SearchPanel.h"
#include "ui/TagPanel.h"
#include "ui/HtmlWidget.h"
#include "ui/MainWindow.h"
#include "ui/BiblePane.h"
#include "ui/FocusUtils.h"
#include "ui/LabelFit.h"
#include "ui/StyledTabs.h"
#include "ui/TextInput.h"
#include "sword/SwordManager.h"
#include "search/SemanticSearch.h"

#include <FL/Fl.H>
#include <FL/fl_ask.H>
#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace verdad {

namespace {

/// Search input that starts the deferred semantic worker as soon as the user
/// begins a search, so the model loads while they type instead of at startup.
class SearchInput : public TextInput {
public:
    SearchInput(VerdadApp* app, int X, int Y, int W, int H)
        : TextInput(X, Y, W, H), app_(app) {}

    int handle(int event) override {
        // FL_FOCUS alone is not a user action: the window focuses this input on show.
        if ((event == FL_PUSH || event == FL_KEYBOARD) && app_ &&
            app_->searchSettings().assistanceMode == SearchAssistanceMode::Smart) {
            if (SemanticSearchService* semantic = app_->semanticSearch()) {
                semantic->warmUpAsync();
            }
        }
        return TextInput::handle(event);
    }

private:
    VerdadApp* app_;
};

void layoutTabPanels(Fl_Tabs* tabs,
                     ModulePanel* modulePanel,
                     SearchPanel* searchPanel,
                     TagPanel* tagPanel) {
    if (!tabs || !modulePanel || !searchPanel || !tagPanel) return;

    int panelX = tabs->x();
    int panelY = tabs->y();
    int panelW = tabs->w();
    int panelH = tabs->h();
    tabs->client_area(panelX, panelY, panelW, panelH);

    panelW = std::max(10, panelW);
    panelH = std::max(10, panelH);
    modulePanel->resize(panelX, panelY, panelW, panelH);
    searchPanel->resize(panelX, panelY, panelW, panelH);
    tagPanel->resize(panelX, panelY, panelW, panelH);
}

std::string trimCopy(const std::string& text) {
    size_t start = 0;
    while (start < text.size() &&
           std::isspace(static_cast<unsigned char>(text[start]))) {
        ++start;
    }

    size_t end = text.size();
    while (end > start &&
           std::isspace(static_cast<unsigned char>(text[end - 1]))) {
        --end;
    }

    return text.substr(start, end - start);
}

std::string htmlEscape(const std::string& text) {
    std::string out;
    out.reserve(text.size() + 16);
    for (char c : text) {
        switch (c) {
        case '&':
            out += "&amp;";
            break;
        case '<':
            out += "&lt;";
            break;
        case '>':
            out += "&gt;";
            break;
        case '"':
            out += "&quot;";
            break;
        default:
            out.push_back(c);
            break;
        }
    }
    return out;
}

} // namespace

LeftPane::LeftPane(VerdadApp* app, int X, int Y, int W, int H)
    : Fl_Group(X, Y, W, H)
    , app_(app)
    , searchGroup_(nullptr)
    , searchInput_(nullptr)
    , searchButton_(nullptr)
    , searchModeGroup_(nullptr)
    , exactSearchModeButton_(nullptr)
    , spellingSearchModeButton_(nullptr)
    , synonymsSearchModeButton_(nullptr)
    , smartSearchModeButton_(nullptr)
    , contentTile_(nullptr)
    , contentResizeBox_(nullptr)
    , tabs_(nullptr)
    , modulePanel_(nullptr)
    , searchPanel_(nullptr)
    , tagPanel_(nullptr)
    , previewWidget_(nullptr) {
    box(FL_FLAT_BOX);
    //color(FL_BACKGROUND2_COLOR);

    begin();

    int padding = 2;
    int searchH = 30;
    int modeH = 24;
    int previewH = 150;
    int minTabH = 80;
    int minPreviewH = 60;
    int buttonW = 60;

    // Search box at top (always visible)
    searchGroup_ = new Fl_Group(X + padding, Y + padding,
                                W - 2 * padding, searchH);
    searchGroup_->begin();

    searchInput_ = new SearchInput(app_, X + padding, Y + padding,
                                 W - 2 * padding - buttonW - 2, searchH);
    searchInput_->box(FL_DOWN_BOX);
    searchInput_->color(FL_BACKGROUND2_COLOR);
    searchInput_->when(FL_WHEN_ENTER_KEY);
    searchInput_->callback(onSearchInput, this);
    searchInput_->tooltip(tr("Enter search text and press Enter"));

    searchButton_ = new Fl_Button(X + W - padding - buttonW, Y + padding,
                                   buttonW, searchH, tr("Search"));
    searchButton_->callback(onSearch, this);

    searchGroup_->end();
    searchGroup_->resizable(searchInput_);

    searchModeGroup_ = new Fl_Group(X + padding, Y + padding + searchH + padding,
                                    W - 2 * padding, modeH);
    searchModeGroup_->begin();

    auto makeModeButton = [&](int index,
                              const char* label,
                              const char* tooltip) {
        int modeW = std::max(20, W - 2 * padding);
        int buttonX = X + padding + (modeW * index) / 4;
        int buttonWLocal = (modeW * (index + 1)) / 4 - (modeW * index) / 4;
        Fl_Button* button = new Fl_Button(buttonX,
                                          Y + padding + searchH + padding,
                                          buttonWLocal,
                                          modeH,
                                          label);
        button->type(FL_TOGGLE_BUTTON);
        button->box(FL_THIN_UP_BOX);
        button->down_box(FL_THIN_DOWN_BOX);
        button->labelsize(12);
        button->tooltip(tooltip);
        button->callback(onSearchMode, this);
        return button;
    };

    exactSearchModeButton_ = makeModeButton(
        0, tr("Exact"), tr("Search exact query terms"));
    spellingSearchModeButton_ = makeModeButton(
        1, tr("Spelling"), tr("Search exact terms plus spelling corrections"));
    synonymsSearchModeButton_ = makeModeButton(
        2, tr("Synonyms"), tr("Search spelling corrections, synonyms, and partial words"));
    smartSearchModeButton_ = makeModeButton(
        3, tr("Smart"),
        tr("Synonyms plus questions in plain words, Nave topics, and the optional "
           "semantic model"));

    searchModeGroup_->end();
    syncSearchAssistanceButtons();

    // Splitter area in the middle/bottom (tabs + preview)
    int contentY = Y + padding + searchH + padding + modeH + padding;
    int contentW = std::max(20, W - 2 * padding);
    int contentH = std::max(minTabH + minPreviewH, H - (contentY - Y) - padding);
    contentTile_ = new Fl_Tile(X + padding, contentY, contentW, contentH);
    contentTile_->begin();

    // FLTK tile splitter logic expects an explicit resizable bounds widget.
    contentResizeBox_ = new Fl_Box(X + padding, contentY, contentW, contentH);
    contentResizeBox_->box(FL_NO_BOX);

    int previewInitH = std::min(previewH, contentH - minTabH);
    previewInitH = std::max(minPreviewH, previewInitH);
    int tabsInitH = std::max(minTabH, contentH - previewInitH);
    tabs_ = new StyledTabs(X + padding, contentY, contentW, tabsInitH);
    tabs_->selection_color(tabs_->color());
    tabs_->begin();

    // Modules tab
    modulePanel_ = new ModulePanel(app_, X + padding, contentY + 25,
                                   contentW, std::max(10, tabsInitH - 25));
    modulePanel_->label(tr("Modules"));

    // Search results tab
    searchPanel_ = new SearchPanel(app_, X + padding, contentY + 25,
                                   contentW, std::max(10, tabsInitH - 25));
    searchPanel_->label(tr("Search"));

    // Tags tab
    tagPanel_ = new TagPanel(app_, X + padding, contentY + 25,
                             contentW, std::max(10, tabsInitH - 25));
    tagPanel_->label(tr("Tags"));

    tabs_->end();
    tabs_->resizable(modulePanel_);
    tabs_->value(modulePanel_); // Default to modules tab
    tabs_->callback(onTabChanged, this);
    // Switching panels leaves focus where it was, or returns it to the Bible
    // text when that widget is now hidden.
    static_cast<StyledTabs*>(tabs_)->setTabClickFocusHandler([this](Fl_Widget* previousFocus) {
        if (previousFocus && previousFocus != tabs_ &&
            previousFocus->visible_r() && previousFocus->take_focus()) {
            return;
        }
        if (app_ && app_->mainWindow()) app_->mainWindow()->focusBiblePane();
    });
    layoutTabPanels(tabs_, modulePanel_, searchPanel_, tagPanel_);
    syncTabPanelVisibility();

    // Preview area at bottom
    int previewY = contentY + tabsInitH;
    previewWidget_ = new HtmlWidget(X + padding, previewY,
                                    contentW, std::max(minPreviewH, contentH - tabsInitH));
    previewWidget_->setAllowHorizontalScroll(true);

    // Use the same stylesheet as other HTML panes so MAG markup renders correctly.
    std::string cssFile = app_->getDataDir() + "/master.css";
    std::ifstream cssStream(cssFile);
    if (cssStream.is_open()) {
        std::string css((std::istreambuf_iterator<char>(cssStream)),
                         std::istreambuf_iterator<char>());
        previewWidget_->setMasterCSS(css);
    }
    previewWidget_->setLinkCallback(
        [this](const std::string& url) { onPreviewLink(url); });

    contentTile_->end();
    contentTile_->resizable(contentResizeBox_);
    contentTile_->init_sizes();

    end();
    resizable(contentTile_);

    // Buttons, drop-downs, and tabs leave focus where the user is working,
    // such as the search entry or the Bible text.
    ui_focus::clearChromeFocus(this);
}

LeftPane::~LeftPane() = default;

void LeftPane::resize(int X, int Y, int W, int H) {
    Fl_Group::resize(X, Y, W, H);

    if (!searchGroup_ || !searchInput_ || !searchButton_ || !searchModeGroup_ ||
        !exactSearchModeButton_ || !spellingSearchModeButton_ ||
        !synonymsSearchModeButton_ || !smartSearchModeButton_ || !contentTile_ ||
        !contentResizeBox_ ||
        !tabs_ ||
        !modulePanel_ || !searchPanel_ || !tagPanel_ ||
        !previewWidget_) {
        return;
    }

    const int padding = 2;
    const int searchH = 30;
    const int modeH = 24;
    const int minTabH = 80;
    const int minPreviewH = 60;
    const int buttonW = fittingWidth(*searchButton_, 60);

    searchGroup_->resize(X + padding, Y + padding,
                         std::max(20, W - 2 * padding), searchH);

    int searchW = std::max(10, W - 2 * padding - buttonW - 2);
    searchInput_->resize(X + padding, Y + padding, searchW, searchH);
    searchButton_->resize(X + W - padding - buttonW, Y + padding, buttonW, searchH);

    const int modeY = Y + padding + searchH + padding;
    const int modeW = std::max(20, W - 2 * padding);
    searchModeGroup_->resize(X + padding, modeY, modeW, modeH);
    shareRow({exactSearchModeButton_, spellingSearchModeButton_, synonymsSearchModeButton_,
              smartSearchModeButton_},
             X + padding, modeY, modeW, modeH, 0);

    int oldTabsH = tabs_->h();
    int tileY = Y + padding + searchH + padding + modeH + padding;
    int tileW = std::max(20, W - 2 * padding);
    int tileH = std::max(minTabH + minPreviewH, H - (tileY - Y) - padding);

    contentTile_->resize(X + padding, tileY, tileW, tileH);
    contentResizeBox_->resize(X + padding, tileY, tileW, tileH);

    int tabsH = std::clamp(oldTabsH, minTabH, std::max(minTabH, tileH - minPreviewH));
    tabs_->resize(X + padding, tileY, tileW, tabsH);
    previewWidget_->resize(X + padding, tileY + tabsH, tileW, tileH - tabsH);

    layoutTabPanels(tabs_, modulePanel_, searchPanel_, tagPanel_);

    tabs_->redraw();
    contentTile_->init_sizes();
}

void LeftPane::doSearch(const std::string& query,
                        const std::string& moduleOverride) {
    searchInput_->value(query.c_str());
    if (searchPanel_) {
        searchPanel_->search(query, moduleOverride);
        showSearchTab();
    }
}

void LeftPane::setSearchAssistanceMode(SearchAssistanceMode mode) {
    if (!app_) return;
    if (app_->searchAssistanceMode() != mode) {
        app_->setSearchAssistanceMode(mode);
        return;
    }
    syncSearchAssistanceButtons();
}

void LeftPane::setSearchResultSort(SearchResultSort sort) {
    if (searchPanel_) searchPanel_->setResultSort(sort);
}

void LeftPane::syncSearchAssistanceButtons() {
    if (!exactSearchModeButton_ || !spellingSearchModeButton_ ||
        !synonymsSearchModeButton_ || !smartSearchModeButton_) {
        return;
    }

    SearchAssistanceMode mode = app_
        ? app_->searchAssistanceMode()
        : SearchAssistanceMode::Smart;
    exactSearchModeButton_->value(mode == SearchAssistanceMode::Exact);
    spellingSearchModeButton_->value(mode == SearchAssistanceMode::Spelling);
    synonymsSearchModeButton_->value(mode == SearchAssistanceMode::Synonyms);
    smartSearchModeButton_->value(mode == SearchAssistanceMode::Smart);
    if (searchModeGroup_) searchModeGroup_->redraw();
}

void LeftPane::setSearchModule(const std::string& moduleName) {
    if (searchPanel_) {
        searchPanel_->setSelectedModule(moduleName);
    }
}

void LeftPane::showSearchTab() {
    if (tabs_ && searchPanel_) {
        tabs_->value(searchPanel_);
        syncTabPanelVisibility();
        tabs_->redraw();
    }
}

void LeftPane::showModuleTab() {
    if (tabs_ && modulePanel_) {
        tabs_->value(modulePanel_);
        syncTabPanelVisibility();
        tabs_->redraw();
    }
}

void LeftPane::showTagTab() {
    if (tabs_ && tagPanel_) {
        tabs_->value(tagPanel_);
        syncTabPanelVisibility();
        tabs_->redraw();
    }
}

void LeftPane::syncTabPanelVisibility() {
    if (!tabs_ || !modulePanel_ || !searchPanel_ || !tagPanel_) return;

    Fl_Widget* active = tabs_->value();
    if (active == modulePanel_) {
        modulePanel_->show();
        searchPanel_->hide();
        tagPanel_->hide();
    } else if (active == searchPanel_) {
        modulePanel_->hide();
        searchPanel_->show();
        tagPanel_->hide();
    } else if (active == tagPanel_) {
        modulePanel_->hide();
        searchPanel_->hide();
        tagPanel_->show();
    } else {
        modulePanel_->show();
        searchPanel_->hide();
        tagPanel_->hide();
    }
}

void LeftPane::setPreviewText(const std::string& html,
                              const std::string& sourceModule,
                              const std::string& sourceKey) {
    previewSourceModule_ = sourceModule;
    previewSourceKey_ = sourceKey;
    previewKind_ = PreviewKind::Plain;
    if (previewWidget_) {
        previewWidget_->setHtml(html);
    }
}

void LeftPane::setResourcePreviewText(const std::string& html,
                                      const std::string& sourceModule,
                                      const std::string& sourceKey,
                                      PreviewKind kind) {
    previewSourceModule_ = sourceModule;
    previewSourceKey_ = sourceKey;
    previewKind_ = kind;
    if (previewWidget_) {
        previewWidget_->setHtml(html);
    }
}

void LeftPane::setVersePreviewText(const std::string& html,
                                   const std::string& verseModule,
                                   const std::string& verseKey) {
    previewSourceModule_ = verseModule;
    previewSourceKey_ = verseKey;
    if (!previewWidget_) return;

    std::string label = referenceText(trimCopy(verseKey));
    // SWORD's short form drops the end of a range, so keep ranges as given.
    if (app_ && label.find('-') == std::string::npos) {
        std::string shortRef =
            trimCopy(app_->swordManager().getShortReference(verseModule, verseKey));
        if (!shortRef.empty()) label = shortReferenceText(shortRef);
    }
    if (label.empty()) label = verseKey;

    std::ostringstream wrapped;
    wrapped << "<div class=\"preview-verse-block\">\n";
    if (!label.empty()) {
        wrapped << "<div class=\"preview-verse-ref\">"
                << "<a class=\"preview-verse-link\" href=\"open-preview-verse\">"
                << htmlEscape(label) << "</a></div>\n";
    }
    wrapped << html << "\n";
    wrapped << "</div>\n";

    previewWidget_->setHtml(wrapped.str());
}

void LeftPane::showReferenceResults(const std::string& moduleName,
                                    const std::vector<std::string>& references,
                                    const std::string& statusSuffix) {
    if (!searchPanel_) return;
    searchPanel_->showReferenceResults(moduleName, references, statusSuffix);
    showSearchTab();
}

void LeftPane::setHtmlStyleOverride(const std::string& css) {
    if (previewWidget_) {
        previewWidget_->setStyleOverrideCss(css);
    }
}

void LeftPane::setBrowserLineSpacing(int pixels) {
    if (searchPanel_) searchPanel_->setResultLineSpacing(pixels);
    if (tagPanel_) tagPanel_->setVerseListLineSpacing(pixels);
}

int LeftPane::previewHeight() const {
    return previewWidget_ ? previewWidget_->h() : 0;
}

void LeftPane::setPreviewHeight(int height) {
    if (!contentTile_ || !contentResizeBox_ || !tabs_ || !modulePanel_ ||
        !searchPanel_ || !tagPanel_ || !previewWidget_) {
        return;
    }

    const int minTabH = 80;
    const int minPreviewH = 60;

    const int tileX = contentTile_->x();
    const int tileY = contentTile_->y();
    const int tileW = contentTile_->w();
    const int tileH = contentTile_->h();
    if (tileH <= 0) return;

    int previewH = std::clamp(height, minPreviewH,
                              std::max(minPreviewH, tileH - minTabH));
    int tabsH = std::max(minTabH, tileH - previewH);

    contentResizeBox_->resize(tileX, tileY, tileW, tileH);
    tabs_->resize(tileX, tileY, tileW, tabsH);
    previewWidget_->resize(tileX, tileY + tabsH, tileW, tileH - tabsH);

    layoutTabPanels(tabs_, modulePanel_, searchPanel_, tagPanel_);

    contentTile_->init_sizes();
    contentTile_->damage(FL_DAMAGE_ALL);
    contentTile_->redraw();
}

void LeftPane::redrawChrome() {
    damage(FL_DAMAGE_ALL);
    if (tabs_) {
        tabs_->damage(FL_DAMAGE_ALL);
        tabs_->redraw();
    }
    if (searchInput_) searchInput_->redraw();
    if (searchButton_) searchButton_->redraw();
    if (searchModeGroup_) searchModeGroup_->redraw();
    if (tabs_) tabs_->redraw();
}

void LeftPane::refresh() {
    if (modulePanel_) modulePanel_->refresh();
    if (searchPanel_) searchPanel_->refresh();
    if (tagPanel_) tagPanel_->refresh();
}

void LeftPane::onPreviewLink(const std::string& url) {
    if (!previewWidget_ || !app_) return;
    if (!url.empty() && url[0] == '#') {
        previewWidget_->scrollToAnchor(url.substr(1));
        return;
    }

    if (!app_->mainWindow()) return;

    if (url == "open-preview-verse") {
        if (previewSourceKey_.empty()) return;
        if (!trimCopy(previewSourceModule_).empty()) {
            app_->mainWindow()->navigateTo(previewSourceModule_, previewSourceKey_);
        } else {
            app_->mainWindow()->navigateTo(previewSourceKey_);
        }
        return;
    }

    if (url == "open-preview-resource") {
        if (previewSourceKey_.empty()) return;
        if (previewKind_ == PreviewKind::Commentary) {
            app_->mainWindow()->showCommentary(previewSourceModule_,
                                               previewSourceKey_);
        } else if (previewKind_ == PreviewKind::GeneralBook) {
            app_->mainWindow()->showGeneralBookEntry(previewSourceModule_,
                                                     previewSourceKey_);
        } else if (!trimCopy(previewSourceModule_).empty()) {
            app_->mainWindow()->navigateTo(previewSourceModule_, previewSourceKey_);
        } else {
            app_->mainWindow()->navigateTo(previewSourceKey_);
        }
        return;
    }

    std::string activeBibleModule;
    if (app_->mainWindow()->biblePane()) {
        activeBibleModule = app_->mainWindow()->biblePane()->currentModule();
    }

    if (!SwordManager::strongsNumberFromLink(url).empty() ||
        url.rfind("morph:", 0) == 0) {
        app_->mainWindow()->showWordInfoNow("", url, "", "");
        return;
    }

    std::string dictionaryModule, dictionaryKey;
    if (app_->swordManager().dictionaryEntryFromLink(
            url, dictionaryModule, dictionaryKey)) {
        setPreviewText(app_->swordManager().getDictionaryEntry(
                           dictionaryModule, dictionaryKey),
                       dictionaryModule, dictionaryKey);
        return;
    }

    std::vector<std::string> refs = app_->swordManager().verseReferencesFromLink(
        url, previewSourceKey_, activeBibleModule);
    if (refs.size() > 1) {
        showReferenceResults(activeBibleModule, refs, tr("(linked verses)"));
        return;
    }
    if (refs.size() == 1) {
        setVersePreviewText(
            app_->swordManager().getVerseText(activeBibleModule, refs.front()),
            activeBibleModule,
            refs.front());
        return;
    }

    std::string html = app_->swordManager().buildLinkPreviewHtml(
        previewSourceModule_,
        previewSourceKey_,
        url,
        activeBibleModule);
    if (!html.empty()) {
        setPreviewText(html, previewSourceModule_, previewSourceKey_);
    }
}

void LeftPane::onSearch(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<LeftPane*>(data);
    const char* text = self->searchInput_->value();
    if (text && text[0]) {
        self->doSearch(text);
    }
}

void LeftPane::onSearchInput(Fl_Widget* /*w*/, void* data) {
    // Enter key pressed in search input
    auto* self = static_cast<LeftPane*>(data);
    const char* text = self->searchInput_->value();
    if (text && text[0]) {
        self->doSearch(text);
    }
}

void LeftPane::onSearchMode(Fl_Widget* w, void* data) {
    auto* self = static_cast<LeftPane*>(data);
    if (!self || !self->app_) return;

    SearchAssistanceMode mode = SearchAssistanceMode::Smart;
    if (w == self->exactSearchModeButton_) {
        mode = SearchAssistanceMode::Exact;
    } else if (w == self->spellingSearchModeButton_) {
        mode = SearchAssistanceMode::Spelling;
    } else if (w == self->synonymsSearchModeButton_) {
        mode = SearchAssistanceMode::Synonyms;
    }

    self->app_->setSearchAssistanceMode(mode);
    self->syncSearchAssistanceButtons();

    const char* text = self->searchInput_ ? self->searchInput_->value() : nullptr;
    if (self->tabs_ && self->searchPanel_ &&
        self->tabs_->value() == self->searchPanel_ &&
        text && text[0]) {
        self->doSearch(text);
    }
}

void LeftPane::onTabChanged(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<LeftPane*>(data);
    if (!self) return;
    self->syncTabPanelVisibility();
    self->redraw();
}

} // namespace verdad
