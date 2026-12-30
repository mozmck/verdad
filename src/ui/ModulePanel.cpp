#include "ui/ModulePanel.h"
#include "app/VerdadApp.h"
#include "app/Translations.h"
#include "ui/MainWindow.h"
#include "ui/LeftPane.h"
#include "ui/BiblePane.h"
#include "ui/FilterInput.h"
#include "ui/ModuleChoiceUtils.h"
#include "ui/RightPane.h"
#include "sword/LanguageNames.h"
#include "sword/ModuleCatalog.h"
#include "sword/ModuleListing.h"
#include "sword/SwordManager.h"

#include <FL/Fl.H>
#include <algorithm>
#include <cctype>
#include <sstream>

namespace verdad {
namespace {

constexpr const char* kBibleGroup = trLater("Biblical Texts");
constexpr const char* kCommentaryGroup = trLater("Commentaries");
constexpr const char* kDevotionalGroup = trLater("Daily Devotionals");
constexpr const char* kReadingPlanGroup = trLater("Reading Plans");
constexpr const char* kDictionaryGroup = trLater("Dictionaries");
constexpr const char* kGeneralBookGroup = trLater("General Books");

enum class ModuleGroup {
    Bible,
    Commentary,
    DailyDevotion,
    ReadingPlan,
    Dictionary,
    GeneralBook,
    Unknown,
};

struct ModuleTreeSelection {
    ModuleGroup group = ModuleGroup::Unknown;
    std::string groupLabel;
    std::string moduleName;

    bool valid() const {
        return group != ModuleGroup::Unknown && !moduleName.empty();
    }
};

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

bool equalsIgnoreCaseAscii(const std::string& lhs,
                           const std::string& rhs) {
    if (lhs.size() != rhs.size()) return false;
    for (size_t i = 0; i < lhs.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(lhs[i])) !=
            std::tolower(static_cast<unsigned char>(rhs[i]))) {
            return false;
        }
    }
    return true;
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

ModuleGroup moduleGroupFromLabel(const std::string& label) {
    if (label == tr(kBibleGroup)) return ModuleGroup::Bible;
    if (label == tr(kCommentaryGroup)) return ModuleGroup::Commentary;
    if (label == tr(kDevotionalGroup)) return ModuleGroup::DailyDevotion;
    if (label == tr(kReadingPlanGroup)) return ModuleGroup::ReadingPlan;
    if (label == tr(kDictionaryGroup)) return ModuleGroup::Dictionary;
    if (label == tr(kGeneralBookGroup)) return ModuleGroup::GeneralBook;
    return ModuleGroup::Unknown;
}

std::string formatLanguageLabel(const ModuleInfo& info) {
    const std::string raw = trimCopy(info.language);
    if (raw.empty()) return "";

    const std::string display = languageName(raw);
    const std::string code = baseLanguageCode(raw);
    if (display.empty()) return raw;
    if (code.empty() || equalsIgnoreCaseAscii(display, raw) ||
        equalsIgnoreCaseAscii(display, code)) {
        return display;
    }
    return display + " (" + code + ")";
}

void appendMetaRow(std::ostringstream& html,
                   const char* label,
                   const std::string& value) {
    const std::string trimmed = trimCopy(value);
    if (trimmed.empty()) return;

    html << "<tr><td class=\"label\">" << htmlEscape(label) << "</td><td>"
         << htmlEscape(trimmed) << "</td></tr>";
}

ModuleTreeSelection selectionForItem(
    Fl_Tree_Item* item,
    const std::unordered_map<const Fl_Tree_Item*, std::string>& itemModuleNames) {
    ModuleTreeSelection selection;
    if (!item || item->children() > 0) return selection;

    Fl_Tree_Item* parent = item->parent();
    if (!parent) return selection;

    selection.groupLabel = parent->label() ? parent->label() : "";
    selection.group = moduleGroupFromLabel(selection.groupLabel);
    auto it = itemModuleNames.find(item);
    if (it != itemModuleNames.end()) {
        selection.moduleName = it->second;
    } else {
        selection.moduleName = item->label() ? item->label() : "";
    }
    return selection;
}

std::vector<ModuleInfo> modulesForGroup(VerdadApp* app, ModuleGroup group) {
    if (!app) return {};

    switch (group) {
    case ModuleGroup::Bible:
        return app->swordManager().getBibleModules();
    case ModuleGroup::Commentary:
        return app->swordManager().getCommentaryModules();
    case ModuleGroup::DailyDevotion:
        return app->swordManager().getDailyDevotionModules();
    case ModuleGroup::ReadingPlan:
        return app->swordManager().getDailyReadingPlanModules();
    case ModuleGroup::Dictionary:
        return app->swordManager().getDictionaryModules();
    case ModuleGroup::GeneralBook:
        return app->swordManager().getGeneralBookModules();
    case ModuleGroup::Unknown:
        break;
    }

    return {};
}

const ModuleInfo* lookupModuleInfo(VerdadApp* app,
                                   ModuleGroup group,
                                   const std::string& moduleName,
                                   std::vector<ModuleInfo>& modulesOut) {
    modulesOut = modulesForGroup(app, group);
    for (const auto& module : modulesOut) {
        if (module.name == moduleName) {
            return &module;
        }
    }
    return nullptr;
}

std::string buildModulePreviewHtml(const ModuleTreeSelection& selection,
                                   const ModuleInfo* info) {
    std::ostringstream html;
    html << "<div class=\"module-preview\">";
    html << "<h3>" << htmlEscape(selection.moduleName) << "</h3>";

    const std::string description =
        (info && !info->description.empty())
            ? info->description
            : tr("No description available for this module.");
    html << "<p class=\"module-preview-summary\">"
         << htmlEscape(description) << "</p>";

    html << "<table class=\"module-preview-meta\">";
    appendMetaRow(html, tr("Type"), selection.groupLabel);
    if (info) {
        if (!info->abbreviation.empty() &&
            !equalsIgnoreCaseAscii(trimCopy(info->abbreviation),
                                   trimCopy(selection.moduleName))) {
            appendMetaRow(html, tr("Abbreviation"), info->abbreviation);
        }
        appendMetaRow(html, tr("Version"), info->version);
        appendMetaRow(html, tr("Markup"), info->markup);
        if (!info->category.empty() &&
            !equalsIgnoreCaseAscii(moduleCategoryLabel(trimCopy(info->category)),
                                   trimCopy(selection.groupLabel))) {
            appendMetaRow(html, tr("Category"), moduleCategoryLabel(trimCopy(info->category)));
        }
        appendMetaRow(html, tr("Language"), formatLanguageLabel(*info));
        appendMetaRow(html, tr("License"), info->distributionLicense);
        appendMetaRow(html, tr("Text source"), info->textSource);
    }
    html << "</table>";

    if (info && !info->featureLabels.empty()) {
        html << "<div class=\"module-preview-section\">"
             << "<div class=\"module-preview-section-title\">" << tr("Features") << "</div>"
             << "<ul>";
        for (const auto& feature : info->featureLabels) {
            html << "<li>" << htmlEscape(tr(feature.c_str())) << "</li>";
        }
        html << "</ul></div>";
    }

    if (info && !trimCopy(info->aboutHtml).empty()) {
        html << "<div class=\"module-preview-section\">"
             << "<div class=\"module-preview-section-title\">" << tr("About") << "</div>"
             << "<div class=\"module-preview-about\">"
             << info->aboutHtml
             << "</div></div>";
    }

    html << "</div>";
    return html.str();
}

void previewSelectedModule(VerdadApp* app,
                           MainWindow* mainWindow,
                           const ModuleTreeSelection& selection) {
    if (!app || !mainWindow || !selection.valid()) return;

    std::vector<ModuleInfo> modules;
    const ModuleInfo* infoPtr =
        lookupModuleInfo(app, selection.group, selection.moduleName, modules);

    if (auto* leftPane = mainWindow->leftPane()) {
        leftPane->setPreviewText(buildModulePreviewHtml(selection, infoPtr));
    }
}

void activateSelectedModule(MainWindow* mainWindow,
                            const ModuleTreeSelection& selection) {
    if (!mainWindow || !selection.valid()) return;

    BiblePane* biblePane = mainWindow->biblePane();
    RightPane* rightPane = mainWindow->rightPane();
    if (!biblePane || !rightPane) return;

    switch (selection.group) {
    case ModuleGroup::Bible:
        biblePane->setModule(selection.moduleName);
        break;
    case ModuleGroup::Commentary:
        rightPane->setDocumentsTabActive(false);
        rightPane->setDevotionsPlansTabActive(false);
        rightPane->setDictionaryTabActive(false);
        rightPane->setCommentaryModule(selection.moduleName, true);
        break;
    case ModuleGroup::DailyDevotion:
        rightPane->setDocumentsTabActive(false);
        rightPane->setDevotionsPlansTabActive(true);
        rightPane->setDailyDevotionModule(selection.moduleName, true);
        break;
    case ModuleGroup::ReadingPlan:
        rightPane->setDocumentsTabActive(false);
        rightPane->setDevotionsPlansTabActive(true);
        rightPane->setDailyReadingPlanModule(selection.moduleName, true);
        break;
    case ModuleGroup::Dictionary:
        rightPane->setDevotionsPlansTabActive(false);
        rightPane->setDictionaryModule(selection.moduleName);
        if (!rightPane->currentDictionaryKey().empty()) {
            rightPane->showDictionaryEntry(selection.moduleName,
                                           rightPane->currentDictionaryKey());
        }
        break;
    case ModuleGroup::GeneralBook:
        rightPane->setGeneralBookModule(selection.moduleName);
        rightPane->setDocumentsTabActive(false);
        rightPane->setDevotionsPlansTabActive(false);
        rightPane->setDictionaryTabActive(true);
        rightPane->showGeneralBookEntry(selection.moduleName,
                                        rightPane->currentGeneralBookKey());
        break;
    case ModuleGroup::Unknown:
        break;
    }
}

} // namespace

ModulePanel::ModulePanel(VerdadApp* app, int X, int Y, int W, int H)
    : Fl_Group(X, Y, W, H)
    , app_(app) {

    begin();

    constexpr int kFilterH = 26;
    filter_ = new FilterInput(X + 2, Y + 2, W - 4, kFilterH, tr("Filter by name or language"));
    filter_->onChange = [this] { populateTree(); };
    filter_->onDown = [this] {
        if (Fl_Tree_Item* item = firstModule()) {
            tree_->take_focus();
            tree_->set_item_focus(item);
            tree_->select_only(item);
        }
    };
    filter_->onEnter = [this] {
        if (filter_->size() == 0) return;
        const ModuleTreeSelection selection = selectionForItem(firstModule(), itemModuleNames_);
        previewSelectedModule(app_, app_->mainWindow(), selection);
        activateSelectedModule(app_->mainWindow(), selection);
    };

    const int treeY = Y + 2 + kFilterH + 2;
    tree_ = new Fl_Tree(X + 2, treeY, W - 4, Y + H - 2 - treeY);
    tree_->showroot(0);
    tree_->selectmode(FL_TREE_SELECT_SINGLE);
    tree_->item_reselect_mode(FL_TREE_SELECTABLE_ALWAYS);
    tree_->callback(onTreeSelect, this);
    tree_->when(FL_WHEN_CHANGED | FL_WHEN_RELEASE);

    end();
    resizable(tree_);

    readModules();
    populateTree();
}

ModulePanel::~ModulePanel() = default;

void ModulePanel::refresh() {
    readModules();
    populateTree();
}

void ModulePanel::readModules() {
    SwordManager& manager = app_->swordManager();
    groups_ = {{tr(kBibleGroup), manager.getBibleModules()},
               {tr(kCommentaryGroup), manager.getCommentaryModules()},
               {tr(kDevotionalGroup), manager.getDailyDevotionModules()},
               {tr(kReadingPlanGroup), manager.getDailyReadingPlanModules()},
               {tr(kDictionaryGroup), manager.getDictionaryModules()},
               {tr(kGeneralBookGroup), manager.getGeneralBookModules()}};
}

Fl_Tree_Item* ModulePanel::firstModule() const {
    for (Fl_Tree_Item* item = tree_->first(); item; item = tree_->next(item)) {
        if (itemModuleNames_.count(item)) return item;
    }
    return nullptr;
}

void ModulePanel::populateTree() {
    itemModuleNames_.clear();
    tree_->clear();
    tree_->deselect_all();

    std::vector<std::string> words;
    std::istringstream typed(foldForSearch(filter_->value()));
    for (std::string word; typed >> word;) words.push_back(word);

    for (const auto& [groupName, modules] : groups_) {
        Fl_Tree_Item* groupItem = nullptr;
        for (const ModuleInfo& module : modules) {
            const std::string label = module_choice::formatLabel(module);
            const std::string text =
                words.empty() ? "" : foldForSearch(label + " " + languageName(module.language));
            if (!std::all_of(words.begin(), words.end(), [&](const std::string& word) {
                    return text.find(word) != std::string::npos;
                })) {
                continue;
            }
            if (!groupItem) groupItem = tree_->add(groupName.c_str());
            if (!groupItem) break;
            if (Fl_Tree_Item* item = tree_->add(groupItem, label.c_str())) {
                itemModuleNames_[item] = module.name;
            }
        }
    }

    // Open all top-level groups
    for (Fl_Tree_Item* item = tree_->first(); item; item = tree_->next(item)) {
        if (item->depth() == 0 && item->children() > 0) {
            item->open();
        }
    }

    tree_->redraw();
}

void ModulePanel::onTreeSelect(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<ModulePanel*>(data);
    if (!self || !self->tree_) return;

    ModuleTreeSelection selection =
        selectionForItem(self->tree_->callback_item(), self->itemModuleNames_);
    if (!selection.valid()) return;

    MainWindow* mainWindow = self->app_ ? self->app_->mainWindow() : nullptr;
    Fl_Tree_Reason reason = self->tree_->callback_reason();
    if (reason == FL_TREE_REASON_SELECTED ||
        reason == FL_TREE_REASON_RESELECTED) {
        previewSelectedModule(self->app_, mainWindow, selection);
    }

    if (reason == FL_TREE_REASON_RESELECTED) {
        activateSelectedModule(mainWindow, selection);
    }
}

void ModulePanel::onTreeDoubleClick(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<ModulePanel*>(data);
    if (!self || !self->tree_) return;

    ModuleTreeSelection selection =
        selectionForItem(self->tree_->callback_item(), self->itemModuleNames_);
    if (!selection.valid()) return;

    MainWindow* mainWindow = self->app_ ? self->app_->mainWindow() : nullptr;
    previewSelectedModule(self->app_, mainWindow, selection);
    activateSelectedModule(mainWindow, selection);
}

} // namespace verdad
