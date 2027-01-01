#include "ui/MainWindow.h"
#include "app/BuildConfig.h"
#include "app/VerdadApp.h"
#include "import/ImportedModuleManager.h"
#include "ui/LeftPane.h"
#include "ui/TagColors.h"
#include "ui/TagPanel.h"
#include "ui/BiblePane.h"
#include "ui/FileDialogs.h"
#include "ui/FilterableChoiceWidget.h"
#include "ui/AgreedWordsWindow.h"
#include "ui/DraftWindow.h"
#include "ui/HtmlWidget.h"
#include "ui/LabelFit.h"
#include "ui/ModuleChoiceUtils.h"
#include "ui/RightPane.h"
#include "ui/ReviewPanel.h"
#include "ui/ModuleManagerDialog.h"
#include "ui/StyledTabs.h"
#include "ui/TextInput.h"
#include "ui/TranslationWorkspace.h"
#include "ui/UiFontUtils.h"
#include "ui/WindowSizeKeeper.h"
#include "ui/WrappingChoice.h"
#include "reading/DateUtils.h"
#include "sword/LanguageNames.h"
#include "sword/SwordManager.h"
#include "search/SearchIndexer.h"
#include "search/SemanticSearch.h"
#include "app/PerfTrace.h"
#include "app/BookNames.h"
#include "app/Translations.h"
#include "tags/TagManager.h"

#include <sqlite3.h>

#include <FL/Fl.H>
#include <FL/fl_ask.H>
#include <FL/Fl_Menu_Item.H>
#include <FL/fl_draw.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Spinner.H>
#include <FL/Fl_Return_Button.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Browser_.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Check_Browser.H>
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Multi_Browser.H>
#include <FL/Fl_Hold_Browser.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Input_.H>
#include <FL/Fl_Menu_.H>
#include <FL/Fl_Multiline_Input.H>
#include <FL/Fl_PNG_Image.H>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace verdad {
namespace {

namespace fs = std::filesystem;
constexpr const char* kVerdadProjectUrl = "https://github.com/mozmck/verdad";
constexpr int kDefaultMaxCachedTabDocs = 4;
constexpr double kDailyDateCheckSeconds = 60.0 * 60.0;
constexpr double kDefaultUserDataSyncPollSeconds = 120.0;
constexpr double kDefaultUserDataSyncDebounceSeconds = 60.0;

std::string trimCopy(const std::string& s) {
    size_t start = 0;
    while (start < s.size() &&
           std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    size_t end = s.size();
    while (end > start &&
           std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return s.substr(start, end - start);
}

std::string lowerAsciiCopy(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) {
                       return static_cast<char>(std::tolower(c));
                   });
    return text;
}

std::string formatStorageSize(std::uint64_t bytes) {
    if (bytes == 0) return trc("size of the stored files", "none");
    constexpr double kMiB = 1024.0 * 1024.0;
    constexpr double kKiB = 1024.0;
    std::ostringstream out;
    if (bytes >= static_cast<std::uint64_t>(kMiB)) {
        out << std::fixed << std::setprecision(1) << (bytes / kMiB) << " MiB";
    } else {
        out << std::fixed << std::setprecision(1) << (bytes / kKiB) << " KiB";
    }
    return out.str();
}

void applyToggleButtonPressedColorRecursively(Fl_Widget* widget) {
    if (!widget) return;

    if (auto* button = dynamic_cast<Fl_Button*>(widget)) {
        if (button->type() == FL_TOGGLE_BUTTON) {
            button->selection_color(fl_darker(button->color()));
        }
    }

    if (auto* group = dynamic_cast<Fl_Group*>(widget)) {
        for (int i = 0; i < group->children(); ++i) {
            applyToggleButtonPressedColorRecursively(group->child(i));
        }
    }
}

int configuredMaxCachedTabDocs() {
    static const int value = []() {
        const char* env = std::getenv("VERDAD_MAX_CACHED_TAB_DOCS");
        if (!env || !*env) return kDefaultMaxCachedTabDocs;

        char* end = nullptr;
        long parsed = std::strtol(env, &end, 10);
        if (end == env) return kDefaultMaxCachedTabDocs;
        if (parsed < 0) return 0;
        if (parsed > 1024) return 1024;
        return static_cast<int>(parsed);
    }();
    return value;
}

double configuredSeconds(const char* envName,
                         double fallback,
                         double minValue,
                         double maxValue) {
    const char* env = std::getenv(envName);
    if (!env || !*env) return fallback;

    char* end = nullptr;
    double parsed = std::strtod(env, &end);
    if (end == env) return fallback;
    return std::clamp(parsed, minValue, maxValue);
}

double userDataSyncPollSeconds() {
    static const double value = configuredSeconds(
        "VERDAD_USER_DATA_SYNC_POLL_SECONDS",
        kDefaultUserDataSyncPollSeconds,
        5.0,
        60.0 * 60.0 * 12.0);
    return value;
}

double userDataSyncDebounceSeconds() {
    static const double value = configuredSeconds(
        "VERDAD_USER_DATA_SYNC_DEBOUNCE_SECONDS",
        kDefaultUserDataSyncDebounceSeconds,
        1.0,
        60.0 * 60.0);
    return value;
}

std::string htmlEscape(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (char c : text) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        default: out.push_back(c); break;
        }
    }
    return out;
}

std::string buildModuleRefLabel(VerdadApp* app,
                                const std::string& module,
                                const std::string& reference) {
    if (!app) return module + ":" + referenceText(reference);
    std::string shortRef = app->swordManager().getShortReference(module, reference);
    if (shortRef.empty()) shortRef = reference;
    return module + ":" + shortReferenceText(shortRef);
}

std::string buildBibleReference(const std::string& book, int chapter, int verse) {
    std::string refBook = trimCopy(book);
    if (refBook.empty()) refBook = "Genesis";
    int refChapter = std::max(1, chapter);
    int refVerse = std::max(1, verse);
    return refBook + " " + std::to_string(refChapter) +
           ":" + std::to_string(refVerse);
}

std::string extractStrongsToken(const std::string& query) {
    static const std::regex strongRe(R"(([HhGg]\d+[A-Za-z]?))");
    std::smatch m;
    if (!std::regex_search(query, m, strongRe)) return "";
    std::string tok = m[1].str();
    for (char& c : tok) {
        if (std::isalpha(static_cast<unsigned char>(c))) {
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }
    }
    return tok;
}

// The names of the pages in English, also in the links of the other languages.
constexpr const char* kHelpFile = "help.html";
constexpr const char* kTranslationGuideFile = "translation-guide.html";

const char* kFallbackHelpHtml = R"(
<div class="help-doc">
  <h2 id="overview">Overview</h2>
  <p>Verdad opens with the search, modules, and tags pane on the left, Bible text in the center, and commentary, dictionary, or general books on the right.</p>
  <h2 id="search">Search</h2>
  <p>The search box supports multi-word, exact-phrase, regex, and Strong's lookups. Select a result to update the preview pane and double-click to navigate.</p>
  <h2 id="regex">Regex</h2>
  <p>Regex uses ECMAScript syntax and is case-insensitive. Use <code>\\b</code> for word boundaries and <code>.*</code> to span text between terms.</p>
  <h2 id="features">Features</h2>
  <p>Use the Bible toolbar to switch modules, toggle paragraph mode, turn red-letter words on or off, manage parallel columns, toggle interlinear display, and show or hide study markers such as Strong's, morphology, notes, and cross references. Default comparison modules are selected in Tools &gt; Settings &gt; Bible.</p>
  <p>Right-clicking in the Bible pane can copy verses or selections with the reference first or last, and the Studypad editor supports copy, cut, paste, and verse-link insertion from the current Bible module.</p>
</div>
)";

std::string readFileOrFallback(const std::string& path,
                               const std::string& fallback) {
    std::ifstream in(path);
    if (!in.is_open()) return fallback;
    return std::string((std::istreambuf_iterator<char>(in)),
                       std::istreambuf_iterator<char>());
}

/// A help page in the language of the windows, such as help.es.html, or in English
/// if there is none.
std::string readHelpPage(const std::string& folder, const std::string& file) {
    std::string translated = file;
    translated.insert(translated.rfind('.'), "." + uiLanguage());
    return readFileOrFallback(folder + "/" + translated,
                              readFileOrFallback(folder + "/" + file, kFallbackHelpHtml));
}

std::vector<std::pair<std::string, std::string>> parseHelpTopics(
    const std::string& html) {
    std::vector<std::pair<std::string, std::string>> topics;
    static const std::regex headingRe(
        R"help(<h2[^>]*id\s*=\s*"([^"]+)"[^>]*>\s*([^<]+?)\s*</h2>)help",
        std::regex::icase);

    auto begin = std::sregex_iterator(html.begin(), html.end(), headingRe);
    auto end = std::sregex_iterator();
    for (auto it = begin; it != end; ++it) {
        topics.push_back({trimCopy((*it)[1].str()), trimCopy((*it)[2].str())});
    }
    return topics;
}

void appendEscapedTextLines(std::ostringstream& out,
                            const std::string& text,
                            const char* cls) {
    std::istringstream ss(text);
    std::string line;
    bool emitted = false;
    while (std::getline(ss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        out << "<span class=\"mag-line " << cls << "\">"
            << htmlEscape(line) << "</span>";
        emitted = true;
    }
    if (!emitted) {
        out << "<span class=\"mag-line " << cls << "\"></span>";
    }
}

std::vector<std::string> extractStrongsTokens(const std::string& strongs) {
    std::vector<std::string> prefixed;
    std::vector<std::string> numeric;
    std::unordered_set<std::string> seen;

    static const std::regex strongRe(
        R"((?:^|[|,;\s:])([HGhg]?\d+[A-Za-z]?)(?=$|[|,;\s]))");
    auto it = std::sregex_iterator(strongs.begin(), strongs.end(), strongRe);
    auto end = std::sregex_iterator();
    for (; it != end; ++it) {
        std::string tok = (*it)[1].str();
        for (char& c : tok) {
            if (std::isalpha(static_cast<unsigned char>(c))) {
                c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            }
        }
        if (tok.empty() || seen.count(tok) != 0) continue;

        if (std::isalpha(static_cast<unsigned char>(tok[0])) &&
            tok[0] != 'H' && tok[0] != 'G') {
            continue;
        }

        seen.insert(tok);
        if (std::isalpha(static_cast<unsigned char>(tok[0]))) {
            prefixed.push_back(tok);
        } else {
            numeric.push_back(tok);
        }
    }

    if (!prefixed.empty()) {
        return prefixed;
    }
    return numeric;
}

char strongPrefixFromToken(const std::string& token) {
    if (token.empty()) return 0;
    if (!std::isalpha(static_cast<unsigned char>(token[0]))) return 0;
    return static_cast<char>(
        std::toupper(static_cast<unsigned char>(token[0])));
}

std::string escapeChoiceLabel(const std::string& label) {
    std::string escaped = label;
    size_t pos = 0;
    while ((pos = escaped.find('/', pos)) != std::string::npos) {
        escaped.replace(pos, 1, "\\/");
        pos += 2;
    }
    return escaped;
}

std::string normalizeLanguageCode(const std::string& languageCode) {
    std::string code = trimCopy(languageCode);
    std::transform(code.begin(), code.end(), code.begin(),
                   [](unsigned char c) {
                       return static_cast<char>(std::tolower(c));
                   });

    size_t sep = code.find_first_of("-_");
    if (sep != std::string::npos) code = code.substr(0, sep);

    if (code == "eng") return "en";
    if (code == "spa") return "es";
    if (code == "fra" || code == "fre") return "fr";
    if (code == "deu" || code == "ger") return "de";
    if (code == "por") return "pt";
    if (code == "ita") return "it";
    if (code == "rus") return "ru";
    if (code == "nld" || code == "dut") return "nl";
    if (code == "ell" || code == "gre") return "el";
    if (code == "heb" || code == "hbo") return "he";
    if (code == "ara") return "ar";
    if (code == "zho" || code == "chi") return "zh";
    if (code == "lat") return "la";

    return code;
}

bool endsWithIgnoreCase(const std::string& text, const std::string& suffix) {
    if (suffix.size() > text.size()) return false;
    size_t offset = text.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); ++i) {
        unsigned char a = static_cast<unsigned char>(text[offset + i]);
        unsigned char b = static_cast<unsigned char>(suffix[i]);
        if (std::tolower(a) != std::tolower(b)) return false;
    }
    return true;
}

bool isSupportedImportFile(const fs::path& path) {
    std::string ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) {
                       return static_cast<char>(std::tolower(c));
                   });
    return ext == ".pdf" || ext == ".txt" || ext == ".md" || ext == ".markdown";
}

/// Lets a group grow at one place when its window gets larger. What crosses
/// that place grows with it, and what is right of it or below it moves.
void growAt(Fl_Group* group, int X, int Y, int W, int H) {
    Fl_Group* const current = Fl_Group::current();
    Fl_Group::current(nullptr);
    auto* place = new Fl_Box(X, Y, W, H);
    Fl_Group::current(current);
    place->hide();
    group->add(place);
    group->resizable(place);
}

class ImportFilesDialog {
public:
    explicit ImportFilesDialog(MainWindow* owner)
        : owner_(owner)
        , app_(VerdadApp::instance()) {}

    bool runModal() {
        if (!owner_ || !app_) return false;

        window_ = new Fl_Double_Window(920, 560, tr("Import Files"));
        window_->begin();

        int x = 14;
        int y = 12;
        auto* intro = new Fl_Box(x, y, 892, 36,
                                 tr("Import PDF, TXT, or Markdown files as searchable modules in "
                                    "General Books."));
        intro->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
        y += 40;

        const int gap = 12;
        const int colW = 440;
        const int browserH = 240;

        // Both lists get half of the room.
        const int listsH = 22 + browserH + 8 + 28;
        auto* lists = new Fl_Group(x, y, 2 * colW + gap, listsH);
        auto* existingGroup = new Fl_Group(x, y, colW, listsH);
        auto* existingLabel = new Fl_Box(x, y, colW, 22, tr("Imported files"));
        existingLabel->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        existingBrowser_ = new Fl_Multi_Browser(x, y + 22, colW, browserH);
        const int listButtonsY = y + 22 + browserH + 8;
        auto* removeImportButton = new Fl_Button(x, listButtonsY, 130, 28, tr("Remove import"));
        removeImportButton->callback(onRemoveImport, this);
        existingGroup->end();
        growAt(existingGroup, x + 340, y + 40, 20, 20);

        const int pendingX = x + colW + gap;
        auto* pendingGroup = new Fl_Group(pendingX, y, colW, listsH);
        auto* pendingLabel = new Fl_Box(pendingX, y, colW, 22, tr("Pending import"));
        pendingLabel->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        pendingBrowser_ = new Fl_Hold_Browser(pendingX, y + 22, colW, browserH);
        auto* addFilesButton = new Fl_Button(pendingX, listButtonsY, 96, 28, tr("Add files..."));
        addFilesButton->callback(onAddFiles, this);
        auto* addFolderButton =
            new Fl_Button(pendingX + 104, listButtonsY, 102, 28, tr("Add folder..."));
        addFolderButton->callback(onAddFolder, this);
        auto* clearPendingButton =
            new Fl_Button(pendingX + 214, listButtonsY, 112, 28, tr("Clear pending"));
        clearPendingButton->callback(onClearPending, this);
        pendingGroup->end();
        growAt(pendingGroup, pendingX + 340, y + 40, 20, 20);
        lists->end();
        y += listsH + 14;

        copyCheck_ = new Fl_Check_Button(x, y, 892, 24,
                                         tr("Copy imported files to the user data directory"));
        copyCheck_->value(1);
        y += 30;

        auto* tagsLabel = new Fl_Box(x, y, 76, 24, tr("Tags"));
        tagsLabel->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        tagsInput_ = new TextInput(x + 80, y, 812, 24);
        y += 32;

        auto* notesLabel = new Fl_Box(x, y, 76, 24, tr("Notes"));
        notesLabel->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        notesInput_ = new MultilineTextInput(x + 80, y, 812, 72);
        y += 82;

        statusBox_ = new Fl_Box(x, y, 892, 48, "");
        statusBox_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);

        auto* buttons = new Fl_Group(x, 560 - 42, 892, 28);
        auto* closeButton = new Fl_Button(920 - 204, 560 - 42, 90, 28, tr("Close"));
        closeButton->callback(onClose, this);
        auto* importButton = new Fl_Return_Button(920 - 104, 560 - 42, 90, 28, tr("Import"));
        importButton->callback(onImport, this);
        buttons->end();
        growAt(buttons, x, 560 - 42, 20, 28);

        window_->end();
        window_->resizable(lists);
        window_->size_range(920, 560);
        ui_font::applyCurrentAppUiFont(window_);
        fitButtons(*window_);
        new WindowSizeKeeper(*window_, *app_, "import");

        refreshExisting();
        refreshPending();
        setStatus(tr("Add individual files or an entire folder, then import them into the "
                     "library."));

        window_->set_modal();
        window_->show();
        while (window_->shown()) {
            Fl::wait();
        }

        delete window_;
        window_ = nullptr;
        return changed_;
    }

private:
    void setStatus(const std::string& text) {
        if (statusBox_) statusBox_->copy_label(text.c_str());
    }

    void refreshExisting() {
        if (!existingBrowser_) return;
        existingRecords_ = app_->importedModuleManager().records();
        existingBrowser_->clear();
        for (const auto& record : existingRecords_) {
            std::string label = record.moduleName + " [" + record.fileType + "]";
            if (!trimCopy(record.tags).empty()) {
                label += " {" + trimCopy(record.tags) + "}";
            }
            existingBrowser_->add(label.c_str());
        }
    }

    void refreshPending() {
        if (!pendingBrowser_) return;
        pendingBrowser_->clear();
        for (const auto& path : pendingPaths_) {
            pendingBrowser_->add(path.c_str());
        }
    }

    void addPath(const std::string& path) {
        std::error_code ec;
        fs::path filePath(path);
        fs::path canonical = fs::weakly_canonical(filePath, ec);
        std::string normalized = (ec ? filePath.lexically_normal() : canonical).string();
        if (!isSupportedImportFile(fs::path(normalized))) return;
        if (std::find(pendingPaths_.begin(), pendingPaths_.end(), normalized) ==
            pendingPaths_.end()) {
            pendingPaths_.push_back(normalized);
        }
    }

    void addFiles() {
        const std::vector<std::string> paths = file_dialogs::openFiles(
            tr("Import Files"),
            tr("Supported Files\t*.{pdf,PDF,txt,TXT,md,MD,markdown,MARKDOWN}"));
        if (paths.empty()) return;

        for (const std::string& path : paths) addPath(path);
        refreshPending();
        setStatus(tr("Added files to the pending import list."));
    }

    void addFolder() {
        const std::string directory =
            file_dialogs::chooseFolder(tr("Choose Folder to Import"));
        if (directory.empty()) return;

        std::error_code ec;
        for (fs::recursive_directory_iterator it(fs::path(directory), ec), end;
             !ec && it != end;
             it.increment(ec)) {
            if (it->is_regular_file() && isSupportedImportFile(it->path())) {
                addPath(it->path().string());
            }
        }

        refreshPending();
        setStatus(tr("Scanned the selected folder for supported files."));
    }

    void clearPending() {
        pendingPaths_.clear();
        refreshPending();
        setStatus(tr("Cleared the pending import list."));
    }

    void removeImport() {
        if (!existingBrowser_) {
            setStatus(tr("Select one or more imported modules to remove."));
            return;
        }

        std::vector<std::string> moduleNames;
        for (int line = 1; line <= existingBrowser_->size(); ++line) {
            if (!existingBrowser_->selected(line)) continue;
            int index = line - 1;
            if (index >= 0 && index < static_cast<int>(existingRecords_.size())) {
                moduleNames.push_back(existingRecords_[static_cast<size_t>(index)].moduleName);
            }
        }

        if (moduleNames.empty()) {
            setStatus(tr("Select one or more imported modules to remove."));
            return;
        }

        int removedCount = 0;
        std::string firstError;
        for (const auto& moduleName : moduleNames) {
            std::string error;
            if (!app_->importedModuleManager().removeModule(moduleName, &error)) {
                if (firstError.empty()) {
                    firstError = error.empty() ? tr("Failed to remove imported file.") : error;
                }
                continue;
            }
            ++removedCount;
        }

        if (removedCount == 0) {
            setStatus(firstError.empty() ? tr("Failed to remove imported file.") : firstError);
            return;
        }

        changed_ = true;
        app_->refreshSearchIndexCatalog();
        owner_->refresh();
        refreshExisting();
        setStatus(trn("Removed imported file.", "Removed {n} imported files.", removedCount));
    }

    void importPending() {
        if (pendingPaths_.empty()) {
            setStatus(tr("No files are queued for import."));
            return;
        }

        ImportedModuleManager::ImportOptions options;
        options.copyFiles = copyCheck_ && copyCheck_->value() != 0;
        options.tags = tagsInput_ ? trimCopy(tagsInput_->value()) : "";
        options.notes = notesInput_ ? trimCopy(notesInput_->value()) : "";

        auto result = app_->importedModuleManager().importPaths(pendingPaths_, options);
        if (result.importedCount() > 0 || result.updatedCount() > 0) {
            changed_ = true;
            app_->refreshSearchIndexCatalog();
            owner_->refresh();
        }

        setStatus(tr("Imported {imported}, updated {updated}, skipped {skipped}, failed {failed}.",
                     {{"imported", std::to_string(result.importedCount())},
                      {"updated", std::to_string(result.updatedCount())},
                      {"skipped", std::to_string(result.skippedCount())},
                      {"failed", std::to_string(result.failureCount())}}));

        refreshExisting();
        if (result.failureCount() == 0) {
            pendingPaths_.clear();
            refreshPending();
        }
    }

    static void onAddFiles(Fl_Widget*, void* data) {
        auto* self = static_cast<ImportFilesDialog*>(data);
        if (self) self->addFiles();
    }

    static void onAddFolder(Fl_Widget*, void* data) {
        auto* self = static_cast<ImportFilesDialog*>(data);
        if (self) self->addFolder();
    }

    static void onClearPending(Fl_Widget*, void* data) {
        auto* self = static_cast<ImportFilesDialog*>(data);
        if (self) self->clearPending();
    }

    static void onRemoveImport(Fl_Widget*, void* data) {
        auto* self = static_cast<ImportFilesDialog*>(data);
        if (self) self->removeImport();
    }

    static void onImport(Fl_Widget*, void* data) {
        auto* self = static_cast<ImportFilesDialog*>(data);
        if (self) self->importPending();
    }

    static void onClose(Fl_Widget*, void* data) {
        auto* self = static_cast<ImportFilesDialog*>(data);
        if (self && self->window_) self->window_->hide();
    }

    MainWindow* owner_ = nullptr;
    VerdadApp* app_ = nullptr;
    Fl_Double_Window* window_ = nullptr;
    Fl_Multi_Browser* existingBrowser_ = nullptr;
    Fl_Hold_Browser* pendingBrowser_ = nullptr;
    Fl_Check_Button* copyCheck_ = nullptr;
    Fl_Input* tagsInput_ = nullptr;
    Fl_Multiline_Input* notesInput_ = nullptr;
    Fl_Box* statusBox_ = nullptr;
    std::vector<std::string> pendingPaths_;
    std::vector<ImportedModuleManager::ModuleRecord> existingRecords_;
    bool changed_ = false;
};

std::string pathLeaf(const std::string& path) {
    if (path.empty()) return "";
    size_t slash = path.find_last_of("/\\");
    if (slash == std::string::npos) return path;
    return path.substr(slash + 1);
}

std::string normalizePath(const std::string& path) {
    if (path.empty()) return "";

    std::error_code ec;
    fs::path normalized(path);
    fs::path absolute = fs::absolute(normalized, ec);
    if (!ec) normalized = absolute;
    normalized = normalized.lexically_normal();
    return normalized.string();
}

bool pathsEqual(const std::string& a, const std::string& b) {
    if (a.empty() || b.empty()) return a.empty() && b.empty();

    std::string left = normalizePath(a);
    std::string right = normalizePath(b);
#ifdef _WIN32
    std::transform(left.begin(), left.end(), left.begin(),
                   [](unsigned char c) {
                       return static_cast<char>(std::tolower(c));
                   });
    std::transform(right.begin(), right.end(), right.begin(),
                   [](unsigned char c) {
                       return static_cast<char>(std::tolower(c));
                   });
#endif
    return left == right;
}

bool pathIsInsideDirectory(const std::string& path, const std::string& directory) {
    if (path.empty() || directory.empty()) return false;

    fs::path target(normalizePath(path));
    fs::path base(normalizePath(directory));
    auto targetIt = target.begin();
    auto baseIt = base.begin();
    for (; baseIt != base.end(); ++baseIt, ++targetIt) {
        if (targetIt == target.end() || *targetIt != *baseIt) return false;
    }
    return true;
}

bool filenameLooksLikeSyncConflict(const fs::path& path) {
    return path.filename().string().find(".sync-conflict-") != std::string::npos;
}

std::string fileMetadataStamp(const fs::path& path) {
    std::error_code ec;
    if (!fs::exists(path, ec) || ec) return "missing";

    std::string type = "other";
    uintmax_t size = 0;
    if (fs::is_directory(path, ec) && !ec) {
        type = "dir";
    } else if (fs::is_regular_file(path, ec) && !ec) {
        type = "file";
        size = fs::file_size(path, ec);
        if (ec) size = 0;
    }

    ec.clear();
    auto writeTime = fs::last_write_time(path, ec);
    long long writeTicks = ec ? 0 : writeTime.time_since_epoch().count();
    return type + ":" + std::to_string(size) + ":" + std::to_string(writeTicks);
}

void hashBytes(uint64_t& hash, const void* data, size_t size) {
    static constexpr uint64_t kFnvPrime = 1099511628211ULL;
    const auto* bytes = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < size; ++i) {
        hash ^= static_cast<uint64_t>(bytes[i]);
        hash *= kFnvPrime;
    }
}

void hashText(uint64_t& hash, const char* text) {
    if (!text) {
        const char marker = '\0';
        hashBytes(hash, &marker, 1);
        return;
    }
    hashBytes(hash, text, std::strlen(text));
    const char marker = '\xff';
    hashBytes(hash, &marker, 1);
}

std::string sqliteContentStamp(const fs::path& path,
                               const std::vector<const char*>& queries) {
    std::error_code ec;
    if (!fs::exists(path, ec) || ec) return "missing";

    sqlite3* db = nullptr;
    int rc = sqlite3_open_v2(path.string().c_str(),
                             &db,
                             SQLITE_OPEN_READONLY | SQLITE_OPEN_FULLMUTEX,
                             nullptr);
    if (rc != SQLITE_OK || !db) {
        if (db) sqlite3_close(db);
        return "db-unreadable:" + fileMetadataStamp(path);
    }

    uint64_t hash = 1469598103934665603ULL;
    int64_t rowCount = 0;
    bool ok = true;

    for (const char* sql : queries) {
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
            ok = false;
            if (stmt) sqlite3_finalize(stmt);
            break;
        }

        hashText(hash, sql);
        int stepRc = SQLITE_ROW;
        while ((stepRc = sqlite3_step(stmt)) == SQLITE_ROW) {
            ++rowCount;
            const char rowMarker = '\x1e';
            hashBytes(hash, &rowMarker, 1);
            int columnCount = sqlite3_column_count(stmt);
            for (int i = 0; i < columnCount; ++i) {
                const char columnMarker = '\x1f';
                hashBytes(hash, &columnMarker, 1);
                if (sqlite3_column_type(stmt, i) == SQLITE_NULL) {
                    hashText(hash, nullptr);
                } else {
                    const auto* text =
                        reinterpret_cast<const char*>(sqlite3_column_text(stmt, i));
                    hashText(hash, text ? text : "");
                }
            }
        }
        if (stepRc != SQLITE_DONE) ok = false;
        sqlite3_finalize(stmt);
        if (!ok) break;
    }

    sqlite3_close(db);
    if (!ok) return "db-error:" + fileMetadataStamp(path);

    std::ostringstream out;
    out << "sqlite-content:" << rowCount << ':' << std::hex << hash;
    return out.str();
}

/// A color setting row: swatch, name, and a button that opens the tag color picker.
struct ColorSettingControl {
    std::string color;
    tag_colors::PickerOptions options;
    Fl_Box* swatch = nullptr;
    Fl_Box* name = nullptr;

    void sync() {
        tag_colors::Rgb rgb;
        if (tag_colors::parseHex(color, rgb)) {
            swatch->box(FL_BORDER_BOX);
            swatch->color(tag_colors::toFlColor(rgb));
            name->copy_label(color.c_str());
        } else {
            swatch->box(FL_BORDER_FRAME);
            swatch->color(FL_DARK3);
            name->copy_label(options.emptyChoiceLabel.empty()
                                 ? tr("None")
                                 : options.emptyChoiceLabel.c_str());
        }
        swatch->redraw();
        name->redraw();
    }

    static void onChoose(Fl_Widget* /*w*/, void* data) {
        auto* self = static_cast<ColorSettingControl*>(data);
        if (!self) return;
        std::string chosen = self->color;
        if (tag_colors::chooseColor(chosen, self->options)) {
            self->color = chosen;
            self->sync();
        }
    }
};

std::string tagsDbContentStamp(const fs::path& path) {
    return sqliteContentStamp(path, {
        "SELECT name, color FROM tags ORDER BY name;",
        "SELECT resource_kind, module_name, source_key, selection_text, tag_name "
        "FROM tag_items ORDER BY resource_kind, module_name, source_key, selection_text, tag_name;",
        "SELECT verse_key, tag_name FROM verse_tags ORDER BY verse_key, tag_name;",
        "SELECT tag_name, parent_name FROM tag_tree ORDER BY tag_name;",
    });
}

std::string readingPlansDbContentStamp(const fs::path& path) {
    return sqliteContentStamp(path, {
        "SELECT id, name, description, color FROM reading_plans ORDER BY id;",
        "SELECT id, plan_id, day_number, title, completed "
        "FROM reading_plan_days ORDER BY id;",
        "SELECT id, day_id, sort_order, reference "
        "FROM reading_plan_day_passages ORDER BY id;",
        "SELECT plan_id, start_date FROM reading_plan_schedules ORDER BY plan_id;",
        "SELECT id, plan_id, day_number, start_date "
        "FROM reading_plan_schedule_offsets ORDER BY id;",
        "SELECT module_name, start_date FROM sword_reading_plan_schedules ORDER BY module_name;",
        "SELECT id, module_name, day_number, start_date "
        "FROM sword_reading_plan_schedule_offsets ORDER BY id;",
        "SELECT module_name, day_number, completed "
        "FROM sword_reading_plan_progress ORDER BY module_name, day_number;",
    });
}

std::string pathStateStamp(const fs::path& path) {
    const std::string filename = path.filename().string();
    if (filename == "tags.db") {
        return tagsDbContentStamp(path);
    }
    if (filename == "reading_plans.db") {
        return readingPlansDbContentStamp(path);
    }

    return fileMetadataStamp(path);
}

void addRequiredSnapshotPath(std::unordered_map<std::string, std::string>& snapshot,
                             const fs::path& path) {
    snapshot[normalizePath(path.string())] = pathStateStamp(path);
}

void addOptionalSnapshotPath(std::unordered_map<std::string, std::string>& snapshot,
                             const fs::path& path) {
    std::error_code ec;
    if (!fs::exists(path, ec) || ec) return;
    snapshot[normalizePath(path.string())] = pathStateStamp(path);
}

std::unordered_map<std::string, std::string> buildUserDataSnapshot(VerdadApp* app) {
    std::unordered_map<std::string, std::string> snapshot;
    if (!app) return snapshot;

    fs::path userDataDir(app->getUserDataDir());
    fs::path studypadDir(app->getStudypadDir());

    addRequiredSnapshotPath(snapshot, userDataDir / "tags.db");
    addRequiredSnapshotPath(snapshot, userDataDir / "reading_plans.db");
    addRequiredSnapshotPath(snapshot, studypadDir);

    std::error_code ec;
    fs::directory_iterator studypadIt(studypadDir, ec);
    fs::directory_iterator end;
    while (!ec && studypadIt != end) {
        if (fs::is_regular_file(studypadIt->path(), ec) && !ec) {
            addOptionalSnapshotPath(snapshot, studypadIt->path());
        }
        ec.clear();
        studypadIt.increment(ec);
    }

    ec.clear();
    fs::directory_iterator dataIt(userDataDir, ec);
    while (!ec && dataIt != end) {
        if (fs::is_regular_file(dataIt->path(), ec) &&
            !ec &&
            filenameLooksLikeSyncConflict(dataIt->path())) {
            addOptionalSnapshotPath(snapshot, dataIt->path());
        }
        ec.clear();
        dataIt.increment(ec);
    }

    return snapshot;
}

std::vector<std::string> changedSnapshotPaths(
    const std::unordered_map<std::string, std::string>& oldSnapshot,
    const std::unordered_map<std::string, std::string>& newSnapshot) {
    std::vector<std::string> changed;
    for (const auto& kv : oldSnapshot) {
        auto it = newSnapshot.find(kv.first);
        if (it == newSnapshot.end() || it->second != kv.second) {
            changed.push_back(kv.first);
        }
    }
    for (const auto& kv : newSnapshot) {
        if (oldSnapshot.find(kv.first) == oldSnapshot.end()) {
            changed.push_back(kv.first);
        }
    }
    std::sort(changed.begin(), changed.end());
    changed.erase(std::unique(changed.begin(), changed.end()), changed.end());
    return changed;
}

bool snapshotHasSyncConflict(
    const std::unordered_map<std::string, std::string>& snapshot) {
    return std::any_of(snapshot.begin(), snapshot.end(),
                       [](const auto& kv) {
                           return filenameLooksLikeSyncConflict(fs::path(kv.first));
                       });
}

bool ensureDirectoryExists(const std::string& path) {
    if (path.empty()) return false;

    std::error_code ec;
    fs::create_directories(path, ec);
    if (ec) return false;
    return fs::is_directory(fs::path(path), ec) && !ec;
}

std::string shellQuote(const std::string& text) {
#ifdef _WIN32
    std::string out = "\"";
    for (char c : text) {
        if (c == '"') out += "\\\"";
        else out.push_back(c);
    }
    out += "\"";
    return out;
#else
    std::string out = "'";
    for (char c : text) {
        if (c == '\'') out += "'\\''";
        else out.push_back(c);
    }
    out += "'";
    return out;
#endif
}

#ifdef _WIN32
std::string powershellQuote(const std::string& text) {
    std::string out = "'";
    for (char c : text) {
        if (c == '\'') out += "''";
        else out.push_back(c);
    }
    out += "'";
    return out;
}

std::string powershellArrayLiteral(const std::vector<std::string>& values) {
    std::string out = "@(";
    for (size_t i = 0; i < values.size(); ++i) {
        if (i > 0) out += ",";
        out += powershellQuote(values[i]);
    }
    out += ")";
    return out;
}

bool runPowerShellArchiveCommand(const std::string& script) {
    std::string cmd = "powershell -NoProfile -ExecutionPolicy Bypass -Command \"";
    cmd += script;
    cmd += "\" >NUL 2>NUL";
    return std::system(cmd.c_str()) == 0;
}
#endif

std::string makeUniqueTempDir(const std::string& prefix) {
    std::error_code ec;
    fs::path base = fs::temp_directory_path(ec);
    if (ec) base = fs::path(".");

    for (int i = 0; i < 100; ++i) {
        auto now = std::chrono::high_resolution_clock::now().time_since_epoch().count();
        fs::path candidate = base / (prefix + std::to_string(now + i));
        if (fs::create_directory(candidate, ec)) {
            return candidate.string();
        }
        ec.clear();
    }
    return "";
}

bool copyBinaryFile(const std::string& fromPath, const std::string& toPath) {
    std::error_code ec;
    fs::copy_file(fromPath, toPath, fs::copy_options::overwrite_existing, ec);
    return !ec;
}

bool copyDirectoryRecursive(const std::string& fromPath,
                            const std::string& toPath) {
    std::error_code ec;
    fs::remove_all(fs::path(toPath), ec);
    ec.clear();
    fs::copy(fs::path(fromPath),
             fs::path(toPath),
             fs::copy_options::recursive | fs::copy_options::overwrite_existing,
             ec);
    return !ec;
}

bool runZipArchive(const std::string& workingDir,
                   const std::string& archivePath,
                   bool includeTagsDb,
                   bool includeReadingPlansDb) {
#ifdef _WIN32
    std::vector<std::string> entries = {"preferences.conf"};
    if (includeTagsDb) entries.push_back("tags.db");
    if (includeReadingPlansDb) entries.push_back("reading_plans.db");
    entries.push_back("studypad");

    std::string script = "Set-Location -LiteralPath " +
                         powershellQuote(workingDir) +
                         "; Compress-Archive -LiteralPath " +
                         powershellArrayLiteral(entries) +
                         " -DestinationPath " +
                         powershellQuote(archivePath) +
                         " -Force";
    if (runPowerShellArchiveCommand(script)) return true;
#endif

    std::string cmd = "cd " + shellQuote(workingDir) +
                      " && zip -rq " + shellQuote(archivePath) +
                      " preferences.conf";
    if (includeTagsDb) cmd += " tags.db";
    if (includeReadingPlansDb) cmd += " reading_plans.db";
    cmd += " studypad";
#ifdef _WIN32
    cmd += " >NUL 2>NUL";
#else
    cmd += " >/dev/null 2>&1";
#endif
    return std::system(cmd.c_str()) == 0;
}

bool runUnzipArchive(const std::string& archivePath,
                     const std::string& outputDir) {
#ifdef _WIN32
    std::string script = "Expand-Archive -LiteralPath " +
                         powershellQuote(archivePath) +
                         " -DestinationPath " +
                         powershellQuote(outputDir) +
                         " -Force";
    if (runPowerShellArchiveCommand(script)) return true;
#endif

    std::string cmd = "unzip -oq " + shellQuote(archivePath) +
                      " -d " + shellQuote(outputDir);
#ifdef _WIN32
    cmd += " >NUL 2>NUL";
#else
    cmd += " >/dev/null 2>&1";
#endif
    return std::system(cmd.c_str()) == 0;
}

bool openExternalUrl(const std::string& url) {
    if (url.empty()) return false;

#ifdef _WIN32
    std::string cmd = "cmd /c start \"\" " + shellQuote(url);
#elif defined(__APPLE__)
    std::string cmd = "open " + shellQuote(url) + " >/dev/null 2>&1";
#else
    std::string cmd = "xdg-open " + shellQuote(url) + " >/dev/null 2>&1";
#endif
    return std::system(cmd.c_str()) == 0;
}

std::string languageDisplayName(const std::string& languageCode) {
    const std::string name = languageName(languageCode);
    return name.empty() ? tr("Default") : name;
}

std::string offlineTranslationPairsLabel(const WikDictScanReport& report) {
    std::ostringstream label;
    label << tr("Detected:") << " ";
    bool hasDetectedResource = false;
    for (const auto& pair : report.pairs) {
        if (hasDetectedResource) label << ", ";
        label << pair.sourceLanguage << " -> " << pair.targetLanguage;
        hasDetectedResource = true;
    }
    for (const auto& language : report.morphologyLanguages) {
        if (hasDetectedResource) label << ", ";
        label << tr("{language} Apertium morphology", {{"language", language}});
        hasDetectedResource = true;
    }
    if (!hasDetectedResource) label << tr("No offline translation resources");
    return label.str();
}

std::string semanticModelText(const SemanticSearchService& service) {
    return tr("Model: {state}. {details}", {{"state", semanticPackStateLabel(service.state())},
                                            {"details", service.statusMessage()}});
}

std::string topicIndexText(const SearchIndexer* indexer) {
    const TextValues size = {{"size", formatStorageSize(indexer ? indexer->topicIndexBytes() : 0)}};
    return indexer && indexer->topicIndexAvailable()
               ? tr("Nave topics: Ready ({size}).", size)
               : tr("Nave topics: Not available ({size}).", size);
}

std::string joinDisplayValues(const std::vector<std::string>& values) {
    std::ostringstream joined;
    constexpr size_t kDisplayedValues = 6;
    const size_t count = std::min(values.size(), kDisplayedValues);
    for (size_t i = 0; i < count; ++i) {
        if (i) joined << ", ";
        joined << values[i];
    }
    if (values.size() > count) {
        joined << ", "
               << trn("+{n} variant", "+{n} variants",
                      static_cast<long long>(values.size() - count));
    }
    return joined.str();
}

std::string offlineTranslationIssuesLabel(const WikDictScanReport& report) {
    if (report.issues.empty()) return tr("Errors: None");

    std::ostringstream label;
    label << tr("Errors:") << " ";
    constexpr size_t kDisplayedIssues = 3;
    const size_t count = std::min(report.issues.size(), kDisplayedIssues);
    for (size_t i = 0; i < count; ++i) {
        if (i) label << "; ";
        if (!report.issues[i].fileName.empty()) {
            label << report.issues[i].fileName << ": ";
        }
        label << report.issues[i].message;
    }
    if (report.issues.size() > count) {
        label << "; "
              << trn("plus {n} more", "plus {n} more",
                     static_cast<long long>(report.issues.size() - count));
    }
    return label.str();
}

void updateOfflineTranslationScanLabels(Fl_Box* detectedBox,
                                        Fl_Box* issuesBox,
                                        const WikDictScanReport& report) {
    if (detectedBox) {
        detectedBox->copy_label(offlineTranslationPairsLabel(report).c_str());
        detectedBox->redraw();
    }
    if (issuesBox) {
        issuesBox->copy_label(offlineTranslationIssuesLabel(report).c_str());
        issuesBox->redraw();
    }
}

std::vector<std::string> dictionaryLanguageCodes(
    VerdadApp* app,
    const VerdadApp::PreviewDictionarySettings& settings) {
    std::set<std::string> codes;

    if (app) {
        for (const auto& mod : app->swordManager().getBibleModules()) {
            std::string code = normalizeLanguageCode(mod.language);
            if (!code.empty()) codes.insert(code);
        }
        if (!app->wordDictionaryModules("en").empty()) codes.insert("en");
    }

    for (const auto& kv : settings.languageModules) {
        std::string code = normalizeLanguageCode(kv.first);
        if (!code.empty()) codes.insert(code);
    }

    std::vector<std::string> ordered(codes.begin(), codes.end());
    std::sort(ordered.begin(), ordered.end(),
              [](const std::string& a, const std::string& b) {
                  return languageDisplayName(a) < languageDisplayName(b);
              });
    return ordered;
}

std::string unescapeChoiceLabel(const char* label) {
    if (!label) return "";

    std::string unescaped;
    for (size_t i = 0; label[i] != '\0'; ++i) {
        if (label[i] == '\\' && label[i + 1] == '/') {
            unescaped.push_back('/');
            ++i;
            continue;
        }
        unescaped.push_back(label[i]);
    }
    return unescaped;
}

int findChoiceIndexByLabel(Fl_Choice* choice, const std::string& label) {
    if (!choice || label.empty()) return -1;

    for (int i = 0; i < choice->size(); ++i) {
        const Fl_Menu_Item* item = choice->menu() ? &choice->menu()[i] : nullptr;
        if (!item || !item->label()) continue;

        if (label == item->label() ||
            label == unescapeChoiceLabel(item->label())) {
            return i;
        }
    }

    return -1;
}

bool populateChoiceWithItems(Fl_Choice* choice,
                             const std::vector<std::string>& items,
                             const std::string& selected,
                             const std::string& emptyLabel) {
    if (!choice) return false;
    choice->clear();

    if (items.empty()) {
        if (!emptyLabel.empty()) {
            choice->add(emptyLabel.c_str());
            choice->value(0);
        }
        choice->deactivate();
        return false;
    }

    choice->activate();
    for (const auto& item : items) {
        choice->add(escapeChoiceLabel(item).c_str());
    }

    int selectedIndex = selected.empty() ? -1 : findChoiceIndexByLabel(choice, selected);

    if (selectedIndex >= 0) {
        choice->value(selectedIndex);
    } else if (choice->size() > 0) {
        choice->value(0);
    }

    return true;
}

std::vector<std::string> preferredPreviewLexicons(VerdadApp* app,
                                                  const std::string& strongToken) {
    std::vector<std::string> preferred;
    if (!app) return preferred;

    char prefix = strongPrefixFromToken(strongToken);
    if (prefix == 'H' || prefix == 'G') {
        std::string module = app->preferredPreviewDictionary(prefix);
        if (!module.empty()) preferred.push_back(module);
        return preferred;
    }

    std::string hebrewModule = app->preferredPreviewDictionary('H');
    if (!hebrewModule.empty()) preferred.push_back(hebrewModule);
    std::string greekModule = app->preferredPreviewDictionary('G');
    if (!greekModule.empty() &&
        std::find(preferred.begin(), preferred.end(), greekModule) == preferred.end()) {
        preferred.push_back(greekModule);
    }
    return preferred;
}

} // namespace

MainWindow::MainWindow(VerdadApp* app, int W, int H, const char* title)
    : Fl_Double_Window(W, H, title)
    , app_(app)
    , menuBar_(nullptr)
    , statusBar_(nullptr)
    , mainTile_(nullptr)
    , leftPane_(nullptr)
    , studyArea_(nullptr)
    , newStudyTabButton_(nullptr)
    , studyTabsWidget_(nullptr)
    , contentTile_(nullptr)
    , biblePane_(nullptr)
    , rightPane_(nullptr) {

    size_range(800, 600);

    const int menuH = 25;
    const int statusH = 22;

    menuBar_ = new Fl_Menu_Bar(0, 0, W, menuH);
    buildMenu();

    mainTile_ = new Fl_Tile(0, menuH, W, std::max(20, H - menuH - statusH));
    mainTile_->begin();

    int leftW = W * 25 / 100;
    leftPane_ = new LeftPane(app_, 0, menuH, leftW, mainTile_->h());

    int studyX = leftW;
    int studyW = W - leftW;
    const int newTabButtonW = 24;
    const int tabButtonPad = 2;
    const int tabsHeaderH = 25;
    studyArea_ = new Fl_Group(studyX, menuH, studyW, mainTile_->h());
    studyArea_->box(FL_FLAT_BOX);
    studyArea_->begin();

    newStudyTabButton_ = new Fl_Button(studyX + tabButtonPad,
                                       menuH + tabButtonPad,
                                       newTabButtonW, 21, "+");
    newStudyTabButton_->callback(onViewNewStudyTab, this);
    newStudyTabButton_->tooltip(tr("Duplicate current study tab"));
    newStudyTabButton_->clear_visible_focus();

    studyTabsWidget_ = new StyledTabs(
        studyX + newTabButtonW + (tabButtonPad * 2),
        menuH,
        studyW - newTabButtonW - (tabButtonPad * 3),
        tabsHeaderH);
    //studyTabsWidget_->box(FL_FLAT_BOX);
    studyTabsWidget_->selection_color(studyTabsWidget_->color());
    // Picking a study tab, even the current one, sends keys to its Bible text.
    studyTabsWidget_->clear_visible_focus();
    studyTabsWidget_->setSelectionCallback([this](Fl_Widget* /*w*/) {
        syncStudyTabSelection();
        focusBiblePane();
    });
    studyTabsWidget_->setCloseCallback([this](Fl_Widget* w) {
        closeStudyTab(w);
    });
    // Close the tabs group so subsequent widgets are added to studyArea_,
    // not as tab page children.
    studyTabsWidget_->end();
    studyArea_->begin();

    int contentY = menuH + tabsHeaderH;
    int contentH = std::max(20, mainTile_->h() - tabsHeaderH);
    contentTile_ = new Fl_Tile(studyX, contentY, studyW, contentH);
    contentTile_->begin();

    int bibleW = studyW * 2 / 3;
    int commentaryW = studyW - bibleW;
    biblePane_ = new BiblePane(app_, studyX, contentY, bibleW, contentH);
    rightPane_ = new RightPane(app_, studyX + bibleW, contentY, commentaryW, contentH);

    contentTile_->end();
    studyArea_->end();
    studyArea_->resizable(contentTile_);

    mainTile_->end();

    statusBar_ = new Fl_Box(0, H - statusH, W, statusH);
    statusBar_->box(FL_THIN_UP_BOX);
    statusBar_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    statusBar_->copy_label(tr("Ready"));

    resizable(mainTile_);
    end();
    callback(onWindowClose, this);

    layoutStudyTabHeader();

    updateStatusBar();
    Fl::add_timeout(0.25, onStatusPoll, this);
    statusPollScheduled_ = true;
    lastDailyDateIso_ = reading::formatIsoDate(reading::today());
    Fl::add_timeout(kDailyDateCheckSeconds, onDailyDateCheck, this);
    dailyDateCheckScheduled_ = true;
    resetUserDataMonitorSnapshot();
    Fl::add_timeout(userDataSyncPollSeconds(), onUserDataSyncPoll, this);
    userDataSyncPollScheduled_ = true;
}

MainWindow::~MainWindow() {
    if (hoverDelayScheduled_) {
        Fl::remove_timeout(onHoverDelayTimeout, this);
        hoverDelayScheduled_ = false;
    }
    if (tabCacheEvictionScheduled_) {
        Fl::remove_timeout(onDeferredTabSnapshotEviction, this);
        tabCacheEvictionScheduled_ = false;
    }
    if (documentRestoreScheduled_) {
        Fl::remove_timeout(onDeferredDocumentRestore, this);
        documentRestoreScheduled_ = false;
    }
    if (statusPollScheduled_) {
        Fl::remove_timeout(onStatusPoll, this);
        statusPollScheduled_ = false;
    }
    if (dailyDateCheckScheduled_) {
        Fl::remove_timeout(onDailyDateCheck, this);
        dailyDateCheckScheduled_ = false;
    }
    if (userDataSyncPollScheduled_) {
        Fl::remove_timeout(onUserDataSyncPoll, this);
        userDataSyncPollScheduled_ = false;
    }
    if (searchHelpWindow_) {
        searchHelpWindow_->hide();
        delete searchHelpWindow_;
        searchHelpWindow_ = nullptr;
    }
    searchHelpTopicBrowser_ = nullptr;
    searchHelpHtml_ = nullptr;
}

void MainWindow::addStudyTab(const std::string& module,
                             const std::string& book,
                             int chapter,
                             int verse) {
    if (!studyTabsWidget_) return;

    captureActiveTabState();

    StudyContext ctx;
    std::string initModule = trimCopy(module);
    std::string initBook = trimCopy(book);
    int initChapter = chapter > 0 ? chapter : 1;
    int initVerse = verse > 0 ? verse : 1;

    if (initModule.empty() && biblePane_) {
        initModule = biblePane_->currentModule();
    }
    if (initModule.empty()) {
        auto bibles = app_->swordManager().getBibleModules();
        if (!bibles.empty()) initModule = bibles.front().name;
    }
    if (initBook.empty()) initBook = "Genesis";

    ctx.state.module = initModule;
    ctx.state.book = initBook;
    ctx.state.chapter = initChapter;
    ctx.state.verse = initVerse;
    ctx.state.paragraphMode = false;
    ctx.state.parallelMode = false;
    ctx.state.interlinearMode = false;
    ctx.state.parallelModules.clear();
    ctx.state.biblePaneWidth = biblePane_ ? biblePane_->w() : 0;
    ensureStudyTabHistorySeeded(ctx.state);

    if (rightPane_) {
        ctx.state.commentaryModule = rightPane_->currentCommentaryModule();
        ctx.state.dictionaryModule = rightPane_->currentDictionaryModule();
    }
    if (!ctx.state.commentaryModule.empty()) {
        ctx.state.commentaryReference = initBook + " " + std::to_string(initChapter) +
                                        ":" + std::to_string(initVerse);
    }
    studyTabsWidget_->begin();
    ctx.tabGroup = new Fl_Group(studyTabsWidget_->x(),
                                studyTabsWidget_->y() + studyTabsWidget_->h(),
                                1, 1);
    ctx.tabGroup->copy_label(studyTabLabel(ctx.state).c_str());
    ctx.tabGroup->end();
    ui_font::applyCurrentAppUiFont(ctx.tabGroup);
    studyTabsWidget_->end();

    studyTabs_.push_back(std::move(ctx));
    int idx = static_cast<int>(studyTabs_.size()) - 1;
    studyTabsWidget_->value(studyTabs_[idx].tabGroup);
    activateStudyTab(idx);
}

void MainWindow::duplicateActiveStudyTab() {
    if (activeStudyTab_ < 0 || activeStudyTab_ >= static_cast<int>(studyTabs_.size())) {
        addStudyTab("", "Genesis", 1, 1);
        return;
    }

    captureActiveTabState();
    captureActiveTabDisplayBuffers();
    const StudyContext& src = studyTabs_[activeStudyTab_];

    StudyContext dst;
    dst.state = src.state;
    dst.bibleBuffer = src.bibleBuffer;
    dst.rightBuffer = src.rightBuffer;
    dst.hasBibleBuffer = src.hasBibleBuffer;
    dst.hasRightBuffer = src.hasRightBuffer;

    studyTabsWidget_->begin();
    dst.tabGroup = new Fl_Group(studyTabsWidget_->x(),
                                studyTabsWidget_->y() + studyTabsWidget_->h(),
                                1, 1);
    dst.tabGroup->copy_label(studyTabLabel(dst.state).c_str());
    dst.tabGroup->end();
    ui_font::applyCurrentAppUiFont(dst.tabGroup);
    studyTabsWidget_->end();

    studyTabs_.push_back(std::move(dst));
    int idx = static_cast<int>(studyTabs_.size()) - 1;
    studyTabsWidget_->value(studyTabs_[idx].tabGroup);
    activateStudyTab(idx);
    layoutStudyTabHeader();
}

void MainWindow::closeActiveStudyTab() {
    if (!studyTabsWidget_ || studyTabs_.size() <= 1) {
        layoutStudyTabHeader();
        return;
    }
    if (activeStudyTab_ < 0 || activeStudyTab_ >= static_cast<int>(studyTabs_.size())) {
        layoutStudyTabHeader();
        return;
    }

    captureActiveTabState();
    int closeIndex = activeStudyTab_;
    Fl_Group* doomedTabGroup = studyTabs_[closeIndex].tabGroup;
    if (appliedStudyTabGroup_ == doomedTabGroup) {
        appliedStudyTabGroup_ = nullptr;
    }

    if (doomedTabGroup) {
        studyTabsWidget_->remove(doomedTabGroup);
        delete doomedTabGroup;
    }
    studyTabs_.erase(studyTabs_.begin() + closeIndex);

    if (studyTabs_.empty()) {
        activeStudyTab_ = -1;
        addStudyTab("", "Genesis", 1, 1);
        layoutStudyTabHeader();
        return;
    }

    int nextIndex = std::min(closeIndex, static_cast<int>(studyTabs_.size()) - 1);
    studyTabsWidget_->value(studyTabs_[nextIndex].tabGroup);
    activeStudyTab_ = -1;
    activateStudyTab(nextIndex);
    layoutStudyTabHeader();
}

void MainWindow::closeStudyTab(Fl_Widget* tabGroup) {
    if (!studyTabsWidget_ || studyTabs_.size() <= 1 || !tabGroup) return;

    if (appliedStudyTabGroup_ == tabGroup) {
        appliedStudyTabGroup_ = nullptr;
    }

    // Find the index of the tab to close.
    int closeIndex = -1;
    for (size_t i = 0; i < studyTabs_.size(); ++i) {
        if (studyTabs_[i].tabGroup == tabGroup) {
            closeIndex = static_cast<int>(i);
            break;
        }
    }
    if (closeIndex < 0) return;

    // If closing the active tab, capture its state first.
    if (closeIndex == activeStudyTab_)
        captureActiveTabState();

    studyTabsWidget_->remove(tabGroup);
    delete tabGroup;
    studyTabs_.erase(studyTabs_.begin() + closeIndex);

    // Adjust activeStudyTab_ after erasing.
    if (activeStudyTab_ > closeIndex)
        --activeStudyTab_;
    else if (activeStudyTab_ == closeIndex)
        activeStudyTab_ = -1;

    if (studyTabs_.empty()) {
        activeStudyTab_ = -1;
        addStudyTab("", "Genesis", 1, 1);
        layoutStudyTabHeader();
        return;
    }

    int nextIndex = (activeStudyTab_ >= 0)
        ? activeStudyTab_
        : std::min(closeIndex, static_cast<int>(studyTabs_.size()) - 1);
    studyTabsWidget_->value(studyTabs_[nextIndex].tabGroup);
    if (activeStudyTab_ < 0)
        activateStudyTab(nextIndex);
    layoutStudyTabHeader();
}

void MainWindow::clearStudyTabs() {
    if (!studyTabsWidget_) return;

    for (auto& ctx : studyTabs_) {
        if (ctx.tabGroup) {
            studyTabsWidget_->remove(ctx.tabGroup);
            delete ctx.tabGroup;
        }
    }

    studyTabs_.clear();
    activeStudyTab_ = -1;
    appliedStudyTabGroup_ = nullptr;
    studyTabsWidget_->redraw();
    layoutStudyTabHeader();
}

void MainWindow::activateStudyTab(int index) {
    perf::ScopeTimer timer("MainWindow::activateStudyTab");
    if (index < 0 || index >= static_cast<int>(studyTabs_.size())) return;
    Fl_Widget* targetGroup = studyTabs_[index].tabGroup;
    if (studyTabsWidget_ && targetGroup && studyTabsWidget_->value() != targetGroup) {
        studyTabsWidget_->value(targetGroup);
    }
    if (activeStudyTab_ == index && appliedStudyTabGroup_ == targetGroup) {
        syncBibleHistoryUi();
        updateActiveStudyTabLabel();
        updateStatusBar();
        focusBiblePane();
        return;
    }

    perf::StepTimer step;
    int from = activeStudyTab_;
    captureStudyTabState(from);
    perf::logf("activateStudyTab from=%d to=%d captureActiveTabState: %.3f ms",
               from, index, step.elapsedMs());
    step.reset();
    const bool cacheDocs = configuredMaxCachedTabDocs() > 0;
    if (cacheDocs) {
        captureStudyTabDisplayBuffers(from);
        scheduleTabSnapshotEviction();
    } else {
        evictOldTabSnapshots();
    }
    perf::logf("activateStudyTab from=%d to=%d captureActiveTabDisplayBuffers: %.3f ms",
               from, index, step.elapsedMs());
    step.reset();
    hideWordInfo();
    perf::logf("activateStudyTab from=%d to=%d hideWordInfo: %.3f ms",
               from, index, step.elapsedMs());
    step.reset();
    activeStudyTab_ = index;
    studyTabs_[index].lastUsed = ++tabUseCounter_;
    applyTabState(index);
    perf::logf("activateStudyTab from=%d to=%d applyTabState: %.3f ms",
               from, index, step.elapsedMs());
    step.reset();
    syncBibleHistoryUi();
    perf::logf("activateStudyTab from=%d to=%d syncBibleHistoryUi: %.3f ms",
               from, index, step.elapsedMs());
    step.reset();
    updateActiveStudyTabLabel();
    perf::logf("activateStudyTab from=%d to=%d updateActiveStudyTabLabel: %.3f ms",
               from, index, step.elapsedMs());
    step.reset();
    layoutStudyTabHeader();
    perf::logf("activateStudyTab from=%d to=%d layoutStudyTabHeader: %.3f ms",
               from, index, step.elapsedMs());
    updateStatusBar();
    focusBiblePane();
}

void MainWindow::focusBiblePane() {
    if (biblePane_) biblePane_->focusText();
}

void MainWindow::ensureDefaultStudyTab() {
    if (!studyTabs_.empty()) return;
    addStudyTab("", "Genesis", 1, 1);
}

void MainWindow::layoutStudyTabHeader() {
    if (!studyArea_ || !studyTabsWidget_ || !newStudyTabButton_) {
        return;
    }

    const int tabButtonPad = 2;
    const int newW = newStudyTabButton_->w();

    int headerY = studyArea_->y();
    int headerW = studyArea_->w();
    int tabsH = studyTabsWidget_->h();

    newStudyTabButton_->resize(studyArea_->x() + tabButtonPad,
                               headerY + tabButtonPad,
                               newW,
                               newStudyTabButton_->h());

    int tabsX = studyArea_->x() + newW + (tabButtonPad * 2);
    int tabsW = headerW - newW - (tabButtonPad * 3);
    studyTabsWidget_->resize(tabsX, headerY, std::max(40, tabsW), tabsH);

    studyTabsWidget_->updateCloseButtons();
    newStudyTabButton_->redraw();
    studyTabsWidget_->redraw();
}

std::string MainWindow::studyTabLabel(const StudyTabState& state) const {
    StudyHistoryEntry entry = historyEntryFromState(state);
    std::string label = historyEntryLabel(entry);
    if (!label.empty()) return label;
    return "Bible:" + referenceText(
        buildBibleReference(state.book, state.chapter, state.verse));
}

std::string MainWindow::historyEntryLabel(const StudyHistoryEntry& entry) const {
    std::string module = trimCopy(entry.module);
    std::string reference = trimCopy(entry.reference);
    if (reference.empty()) return "";
    if (module.empty()) return referenceText(reference);
    return buildModuleRefLabel(app_, module, reference);
}

MainWindow::StudyHistoryEntry MainWindow::historyEntryFromState(const StudyTabState& state) const {
    return StudyHistoryEntry{
        state.module,
        buildBibleReference(state.book, state.chapter, state.verse)
    };
}

MainWindow::StudyHistoryEntry MainWindow::currentBibleHistoryEntry() const {
    if (!biblePane_) return {};
    return StudyHistoryEntry{
        biblePane_->currentModule(),
        buildBibleReference(biblePane_->currentBook(),
                            biblePane_->currentChapter(),
                            biblePane_->currentVerse())
    };
}

void MainWindow::normalizeStudyHistory(StudyTabState& state) {
    state.history.erase(
        std::remove_if(state.history.begin(), state.history.end(),
                       [](const StudyHistoryEntry& entry) {
                           return trimCopy(entry.reference).empty();
                       }),
        state.history.end());

    if (state.history.empty()) {
        state.historyIndex = -1;
        return;
    }

    state.historyIndex = std::clamp(
        state.historyIndex, 0, static_cast<int>(state.history.size()) - 1);
}

void MainWindow::ensureStudyTabHistorySeeded(StudyTabState& state) {
    normalizeStudyHistory(state);
    if (!state.history.empty()) return;

    StudyHistoryEntry entry = historyEntryFromState(state);
    if (trimCopy(entry.reference).empty()) return;

    state.history.push_back(entry);
    state.historyIndex = 0;
}

void MainWindow::recordActiveStudyHistory() {
    if (activeStudyTab_ < 0 || activeStudyTab_ >= static_cast<int>(studyTabs_.size())) return;

    StudyTabState& state = studyTabs_[activeStudyTab_].state;
    normalizeStudyHistory(state);

    StudyHistoryEntry entry = currentBibleHistoryEntry();
    if (trimCopy(entry.reference).empty()) {
        syncBibleHistoryUi();
        return;
    }

    auto sameEntry = [](const StudyHistoryEntry& lhs, const StudyHistoryEntry& rhs) {
        return lhs.module == rhs.module && lhs.reference == rhs.reference;
    };

    if (state.history.empty()) {
        state.history.push_back(entry);
        state.historyIndex = 0;
        syncBibleHistoryUi();
        return;
    }

    if (state.historyIndex < 0 || state.historyIndex >= static_cast<int>(state.history.size())) {
        state.historyIndex = static_cast<int>(state.history.size()) - 1;
    }

    // The same place, from when no Bible was installed yet.
    StudyHistoryEntry& current = state.history[state.historyIndex];
    if (trimCopy(current.module).empty() && current.reference == entry.reference) {
        current.module = entry.module;
    }

    if (sameEntry(current, entry)) {
        syncBibleHistoryUi();
        return;
    }

    if (state.historyIndex + 1 < static_cast<int>(state.history.size())) {
        state.history.erase(state.history.begin() + state.historyIndex + 1,
                            state.history.end());
    }

    state.history.push_back(entry);
    state.historyIndex = static_cast<int>(state.history.size()) - 1;

    if (state.history.size() > static_cast<size_t>(kMaxStudyHistoryEntries)) {
        const size_t overflow = state.history.size() - kMaxStudyHistoryEntries;
        state.history.erase(state.history.begin(), state.history.begin() + overflow);
        state.historyIndex = std::max(0, state.historyIndex - static_cast<int>(overflow));
    }

    syncBibleHistoryUi();
}

void MainWindow::syncBibleHistoryUi() {
    if (!biblePane_) return;
    if (activeStudyTab_ < 0 || activeStudyTab_ >= static_cast<int>(studyTabs_.size())) {
        biblePane_->setNavigationHistory({}, -1, false, false);
        return;
    }

    StudyTabState& state = studyTabs_[activeStudyTab_].state;
    normalizeStudyHistory(state);
    if (state.history.empty()) {
        if (!suppressHistoryRecording_) {
            ensureStudyTabHistorySeeded(state);
        } else {
            biblePane_->setNavigationHistory({}, -1, false, false);
            return;
        }
    }

    std::vector<std::string> labels;
    labels.reserve(state.history.size());
    for (const auto& entry : state.history) {
        labels.push_back(historyEntryLabel(entry));
    }

    const bool canGoBack = state.historyIndex > 0;
    const bool canGoForward =
        state.historyIndex >= 0 &&
        state.historyIndex + 1 < static_cast<int>(state.history.size());
    biblePane_->setNavigationHistory(labels, state.historyIndex,
                                     canGoBack, canGoForward);
}

void MainWindow::onBibleStudyContextChanged() {
    if (activeStudyTab_ < 0 || activeStudyTab_ >= static_cast<int>(studyTabs_.size())) return;
    if (applyingTabState_) return;

    captureActiveTabState();
    if (!suppressHistoryRecording_) {
        recordActiveStudyHistory();
    } else {
        syncBibleHistoryUi();
    }
    updateActiveStudyTabLabel();
    updateStatusBar();
}

void MainWindow::navigateHistoryBack() {
    if (activeStudyTab_ < 0 || activeStudyTab_ >= static_cast<int>(studyTabs_.size())) return;
    StudyTabState& state = studyTabs_[activeStudyTab_].state;
    normalizeStudyHistory(state);
    navigateToHistoryIndex(state.historyIndex - 1);
}

void MainWindow::navigateHistoryForward() {
    if (activeStudyTab_ < 0 || activeStudyTab_ >= static_cast<int>(studyTabs_.size())) return;
    StudyTabState& state = studyTabs_[activeStudyTab_].state;
    normalizeStudyHistory(state);
    navigateToHistoryIndex(state.historyIndex + 1);
}

void MainWindow::navigateToHistoryMenuIndex(int menuIndex) {
    navigateToHistoryIndex(menuIndex);
}

void MainWindow::navigateToHistoryIndex(int index) {
    if (activeStudyTab_ < 0 || activeStudyTab_ >= static_cast<int>(studyTabs_.size())) return;

    StudyTabState& state = studyTabs_[activeStudyTab_].state;
    normalizeStudyHistory(state);
    if (index < 0 || index >= static_cast<int>(state.history.size())) {
        syncBibleHistoryUi();
        return;
    }
    if (index == state.historyIndex) {
        syncBibleHistoryUi();
        return;
    }

    StudyHistoryEntry entry = state.history[index];
    std::string reference = trimCopy(entry.reference);
    if (reference.empty()) {
        syncBibleHistoryUi();
        return;
    }

    state.historyIndex = index;
    bool wasSuppressing = suppressHistoryRecording_;
    suppressHistoryRecording_ = true;
    if (!trimCopy(entry.module).empty()) {
        navigateTo(entry.module, reference);
    } else {
        navigateTo(reference);
    }
    suppressHistoryRecording_ = wasSuppressing;

    captureActiveTabState();
    syncBibleHistoryUi();
    updateActiveStudyTabLabel();
}

void MainWindow::updateActiveStudyTabLabel() {
    if (activeStudyTab_ < 0 ||
        activeStudyTab_ >= static_cast<int>(studyTabs_.size()) ||
        !studyTabsWidget_) {
        return;
    }

    if (!applyingTabState_) captureActiveTabState();

    StudyContext& ctx = studyTabs_[activeStudyTab_];
    if (!ctx.tabGroup) return;

    std::string label = studyTabLabel(ctx.state);
    ctx.tabGroup->copy_label(label.c_str());
    studyTabsWidget_->redraw();
}

void MainWindow::captureStudyTabState(int index) {
    if (applyingTabState_) return;
    if (index < 0 || index >= static_cast<int>(studyTabs_.size())) return;

    StudyContext& ctx = studyTabs_[index];
    if (biblePane_) {
        ctx.state.module = biblePane_->currentModule();
        ctx.state.book = biblePane_->currentBook();
        ctx.state.chapter = biblePane_->currentChapter();
        ctx.state.verse = biblePane_->currentVerse();
        ctx.state.paragraphMode = biblePane_->isParagraphMode();
        ctx.state.parallelMode = biblePane_->isParallel();
        ctx.state.interlinearMode = biblePane_->isInterlinear();
        ctx.state.parallelModules = biblePane_->parallelModules();
        ctx.state.biblePaneWidth = biblePane_->w();
        ctx.state.bibleScrollY = biblePane_->scrollY();
    }

    if (rightPane_) {
        ctx.state.commentaryModule = rightPane_->currentCommentaryModule();
        ctx.state.commentaryReference = rightPane_->currentCommentaryReference();
        ctx.state.commentaryScrollY = rightPane_->commentaryScrollY();
        ctx.state.dictionaryModule = rightPane_->currentDictionaryModule();
        ctx.state.dictionaryKey = rightPane_->currentDictionaryKey();
    }

    if (!suppressHistoryRecording_) {
        ensureStudyTabHistorySeeded(ctx.state);
    }
}

void MainWindow::captureActiveTabState() {
    captureStudyTabState(activeStudyTab_);
}

void MainWindow::captureStudyTabDisplayBuffers(int index) {
    perf::ScopeTimer timer("MainWindow::captureActiveTabDisplayBuffers");
    if (applyingTabState_) return;
    if (index < 0 || index >= static_cast<int>(studyTabs_.size())) return;

    StudyContext& ctx = studyTabs_[index];
    perf::StepTimer step;
    if (biblePane_) {
        BiblePane::DisplayBuffer b = biblePane_->takeDisplayBuffer();
        ctx.bibleBuffer.doc = std::move(b.doc);
        ctx.bibleBuffer.html = std::move(b.html);
        ctx.bibleBuffer.baseUrl = std::move(b.baseUrl);
        ctx.bibleBuffer.scrollY = b.scrollY;
        ctx.bibleBuffer.contentHeight = b.contentHeight;
        ctx.bibleBuffer.renderWidth = b.renderWidth;
        ctx.bibleBuffer.storedSelectedVerse = b.storedSelectedVerse;
        ctx.bibleBuffer.scrollbarVisible = b.scrollbarVisible;
        ctx.bibleBuffer.valid = b.valid;
        ctx.hasBibleBuffer = b.valid;
        perf::logf("captureActiveTabDisplayBuffers tab=%d biblePane_->takeDisplayBuffer: %.3f ms (valid=%d)",
                   index, step.elapsedMs(), b.valid ? 1 : 0);
        step.reset();
    }
    if (rightPane_) {
        RightPane::DisplayBuffer r = rightPane_->takeDisplayBuffer();

        ctx.rightBuffer.commentary.doc = std::move(r.commentary.doc);
        ctx.rightBuffer.commentary.html = std::move(r.commentary.html);
        ctx.rightBuffer.commentary.baseUrl = std::move(r.commentary.baseUrl);
        ctx.rightBuffer.commentary.scrollY = r.commentary.scrollY;
        ctx.rightBuffer.commentary.contentHeight = r.commentary.contentHeight;
        ctx.rightBuffer.commentary.renderWidth = r.commentary.renderWidth;
        ctx.rightBuffer.commentary.scrollbarVisible = r.commentary.scrollbarVisible;
        ctx.rightBuffer.commentary.valid = r.commentary.valid;

        ctx.rightBuffer.dictionary.doc = std::move(r.dictionary.doc);
        ctx.rightBuffer.dictionary.html = std::move(r.dictionary.html);
        ctx.rightBuffer.dictionary.baseUrl = std::move(r.dictionary.baseUrl);
        ctx.rightBuffer.dictionary.scrollY = r.dictionary.scrollY;
        ctx.rightBuffer.dictionary.contentHeight = r.dictionary.contentHeight;
        ctx.rightBuffer.dictionary.renderWidth = r.dictionary.renderWidth;
        ctx.rightBuffer.dictionary.scrollbarVisible = r.dictionary.scrollbarVisible;
        ctx.rightBuffer.dictionary.valid = r.dictionary.valid;

        ctx.hasRightBuffer = ctx.rightBuffer.commentary.valid ||
                             ctx.rightBuffer.dictionary.valid;
        perf::logf("captureActiveTabDisplayBuffers tab=%d rightPane_->takeDisplayBuffer: %.3f ms (c=%d d=%d)",
                   index,
                   step.elapsedMs(),
                   ctx.rightBuffer.commentary.valid ? 1 : 0,
                   ctx.rightBuffer.dictionary.valid ? 1 : 0);
    }
}

void MainWindow::captureActiveTabDisplayBuffers() {
    captureStudyTabDisplayBuffers(activeStudyTab_);
}

void MainWindow::evictOldTabSnapshots() {
    const int maxCachedDocs = configuredMaxCachedTabDocs();
    auto clearBuffer = [](auto& buf) {
        buf.doc.reset();
        buf.html.clear();
        buf.baseUrl.clear();
        buf.scrollY = 0;
        buf.contentHeight = 0;
        buf.renderWidth = 0;
        buf.scrollbarVisible = false;
        buf.valid = false;
    };

    if (maxCachedDocs <= 0) {
        for (int i = 0; i < static_cast<int>(studyTabs_.size()); ++i) {
            if (i == activeStudyTab_) continue;
            auto& t = studyTabs_[i];
            if (t.hasBibleBuffer) {
                clearBuffer(t.bibleBuffer);
                t.hasBibleBuffer = false;
            }
            if (t.hasRightBuffer) {
                clearBuffer(t.rightBuffer.commentary);
                clearBuffer(t.rightBuffer.dictionary);
                t.hasRightBuffer = false;
            }
        }
        return;
    }

    // Count tabs that hold a cached litehtml doc (bible or right pane).
    int cached = 0;
    for (const auto& t : studyTabs_) {
        if (t.hasBibleBuffer || t.hasRightBuffer) ++cached;
    }
    if (cached <= maxCachedDocs) return;

    // Build list of candidate tabs sorted by lastUsed (oldest first).
    std::vector<int> candidates;
    for (int i = 0; i < static_cast<int>(studyTabs_.size()); ++i) {
        if (i == activeStudyTab_) continue;
        auto& t = studyTabs_[i];
        if (t.hasBibleBuffer || t.hasRightBuffer)
            candidates.push_back(i);
    }
    std::sort(candidates.begin(), candidates.end(),
              [this](int a, int b) {
                  return studyTabs_[a].lastUsed < studyTabs_[b].lastUsed;
              });

    // Evict docs from oldest tabs until we're within budget.
    // The uncached restore path rebuilds from study state, so once a tab falls
    // out of the doc cache budget we can drop the stored HTML as well.
    for (int idx : candidates) {
        if (cached <= maxCachedDocs) break;
        auto& t = studyTabs_[idx];
        if (t.hasBibleBuffer) {
            clearBuffer(t.bibleBuffer);
            t.hasBibleBuffer = false;
        }
        if (t.hasRightBuffer) {
            clearBuffer(t.rightBuffer.commentary);
            clearBuffer(t.rightBuffer.dictionary);
            t.hasRightBuffer = false;
        }
        --cached;
        perf::logf("evictOldTabSnapshots: evicted tab %d (lastUsed=%llu)",
                   idx, static_cast<unsigned long long>(t.lastUsed));
    }
}

void MainWindow::applyTabState(int index) {
    perf::ScopeTimer timer("MainWindow::applyTabState");
    if (index < 0 || index >= static_cast<int>(studyTabs_.size())) return;
    if (!biblePane_ || !rightPane_) return;

    StudyContext& ctx = studyTabs_[index];
    applyingTabState_ = true;
    perf::StepTimer step;
    bool restoredBible = false;

    biblePane_->setStudyState(
        ctx.state.module,
        ctx.state.book,
        ctx.state.chapter,
        ctx.state.verse,
        ctx.state.paragraphMode,
        ctx.state.parallelMode,
        ctx.state.interlinearMode,
        ctx.state.parallelModules);
    perf::logf("applyTabState tab=%d biblePane_->setStudyState: %.3f ms",
               index, step.elapsedMs());
    step.reset();
    if (ctx.hasBibleBuffer) {
        restoredBible = true;
        BiblePane::DisplayBuffer b;
        b.doc = std::move(ctx.bibleBuffer.doc);
        b.html = std::move(ctx.bibleBuffer.html);
        b.baseUrl = std::move(ctx.bibleBuffer.baseUrl);
        b.scrollY = ctx.bibleBuffer.scrollY;
        b.contentHeight = ctx.bibleBuffer.contentHeight;
        b.renderWidth = ctx.bibleBuffer.renderWidth;
        b.storedSelectedVerse = ctx.bibleBuffer.storedSelectedVerse;
        b.scrollbarVisible = ctx.bibleBuffer.scrollbarVisible;
        b.valid = ctx.bibleBuffer.valid;
        biblePane_->restoreDisplayBuffer(std::move(b));
        ctx.bibleBuffer = HtmlDocBuffer{};
        ctx.hasBibleBuffer = false;
        perf::logf("applyTabState tab=%d biblePane_->restoreDisplayBuffer: %.3f ms",
                   index, step.elapsedMs());
        step.reset();
    } else {
        biblePane_->refresh();
        perf::logf("applyTabState tab=%d biblePane_->refresh: %.3f ms",
                   index, step.elapsedMs());
        step.reset();
    }
    if (leftPane_ && biblePane_) {
        leftPane_->setSearchModule(biblePane_->currentModule());
        perf::logf("applyTabState tab=%d leftPane_->setSearchModule: %.3f ms",
                   index, step.elapsedMs());
        step.reset();
    }

    rightPane_->setStudyState(
        ctx.state.commentaryModule,
        ctx.state.commentaryReference,
        ctx.state.dictionaryModule,
        ctx.state.dictionaryKey);
    perf::logf("applyTabState tab=%d rightPane_->setStudyState: %.3f ms",
               index, step.elapsedMs());
    step.reset();
    bool restoredRight = ctx.hasRightBuffer;
    if (restoredRight) {
        RightPane::DisplayBuffer r;
        r.commentary.doc = std::move(ctx.rightBuffer.commentary.doc);
        r.commentary.html = std::move(ctx.rightBuffer.commentary.html);
        r.commentary.baseUrl = std::move(ctx.rightBuffer.commentary.baseUrl);
        r.commentary.scrollY = ctx.rightBuffer.commentary.scrollY;
        r.commentary.contentHeight = ctx.rightBuffer.commentary.contentHeight;
        r.commentary.renderWidth = ctx.rightBuffer.commentary.renderWidth;
        r.commentary.scrollbarVisible = ctx.rightBuffer.commentary.scrollbarVisible;
        r.commentary.valid = ctx.rightBuffer.commentary.valid;

        r.dictionary.doc = std::move(ctx.rightBuffer.dictionary.doc);
        r.dictionary.html = std::move(ctx.rightBuffer.dictionary.html);
        r.dictionary.baseUrl = std::move(ctx.rightBuffer.dictionary.baseUrl);
        r.dictionary.scrollY = ctx.rightBuffer.dictionary.scrollY;
        r.dictionary.contentHeight = ctx.rightBuffer.dictionary.contentHeight;
        r.dictionary.renderWidth = ctx.rightBuffer.dictionary.renderWidth;
        r.dictionary.scrollbarVisible = ctx.rightBuffer.dictionary.scrollbarVisible;
        r.dictionary.valid = ctx.rightBuffer.dictionary.valid;

        rightPane_->restoreDisplayBuffer(std::move(r));
        ctx.rightBuffer = RightDocBuffers{};
        ctx.hasRightBuffer = false;
        perf::logf("applyTabState tab=%d rightPane_->restoreDisplayBuffer: %.3f ms",
                   index, step.elapsedMs());
        step.reset();
    } else {
        rightPane_->refresh();
        perf::logf("applyTabState tab=%d rightPane_->refresh: %.3f ms",
                   index, step.elapsedMs());
        step.reset();
    }
    if (!restoredBible && ctx.state.bibleScrollY >= 0) {
        biblePane_->setScrollY(ctx.state.bibleScrollY);
        perf::logf("applyTabState tab=%d biblePane_->setScrollY: %.3f ms",
                   index, step.elapsedMs());
        step.reset();
    }
    if (!restoredRight && ctx.state.commentaryScrollY >= 0) {
        rightPane_->setCommentaryScrollY(ctx.state.commentaryScrollY);
        perf::logf("applyTabState tab=%d rightPane_->setCommentaryScrollY: %.3f ms",
                   index, step.elapsedMs());
        step.reset();
    }
    if (rightPane_->currentTopTab() == RightPane::TopTab::Review) rightPane_->showReviewTab();
    biblePane_->redrawChrome();
    rightPane_->redrawChrome();
    perf::logf("applyTabState tab=%d redrawChrome panes: %.3f ms",
               index, step.elapsedMs());
    step.reset();
    if (studyTabsWidget_) {
        studyTabsWidget_->damage(FL_DAMAGE_ALL);
        studyTabsWidget_->redraw();
        perf::logf("applyTabState tab=%d studyTabsWidget redraw: %.3f ms",
                   index, step.elapsedMs());
        step.reset();
    }

    appliedStudyTabGroup_ = ctx.tabGroup;
    applyingTabState_ = false;
}

void MainWindow::showReferenceNotFound(const std::string& reference) {
    showTransientStatus(tr("Reference not found: {reference}",
                           {{"reference", referenceText(reference)}}), 3.0);
}

void MainWindow::navigateTo(const std::string& reference) {
    if (biblePane_) {
        const bool found = biblePane_->navigateToReference(reference);
        std::string module = trimCopy(biblePane_->currentModule());
        std::string ref = trimCopy(reference);
        if (!found) {
            showReferenceNotFound(ref);
        } else if (!module.empty() && !ref.empty()) {
            showTransientStatus(
                tr("Opened {place}", {{"place", buildModuleRefLabel(app_, module, ref)}}), 2.2);
        }
        focusBiblePane();
    }
}

void MainWindow::navigateTo(const std::string& module, const std::string& reference) {
    if (biblePane_) {
        const bool alreadySuppressing = suppressHistoryRecording_;
        if (!alreadySuppressing) {
            suppressHistoryRecording_ = true;
        }

        std::string mod = trimCopy(module);
        if (!mod.empty() && mod != trimCopy(biblePane_->currentModule())) {
            biblePane_->setModule(mod);
        }
        const bool found = biblePane_->navigateToReference(reference);

        if (!alreadySuppressing) {
            suppressHistoryRecording_ = false;
            captureActiveTabState();
            recordActiveStudyHistory();
            updateActiveStudyTabLabel();
            updateStatusBar();
        }

        std::string ref = trimCopy(reference);
        if (!found) {
            showReferenceNotFound(ref);
        } else if (!mod.empty() && !ref.empty()) {
            showTransientStatus(
                tr("Opened {place}", {{"place", buildModuleRefLabel(app_, mod, ref)}}), 2.2);
        }
        focusBiblePane();
    }
}

void MainWindow::openInNewStudyTab(const std::string& module,
                                   const std::string& reference) {
    std::string refText = trimCopy(reference);
    std::string mod = trimCopy(module);
    if (refText.empty()) return;

    SwordManager::VerseRef parsed;
    bool parsedOk = false;
    try {
        parsed = SwordManager::parseVerseRef(refText);
        parsedOk = !parsed.book.empty();
    } catch (...) {
        parsed = SwordManager::VerseRef{};
    }

    std::string book = parsedOk ? parsed.book : "Genesis";
    int chapter = (parsedOk && parsed.chapter > 0) ? parsed.chapter : 1;
    int verse = (parsedOk && parsed.verse > 0) ? parsed.verse : 1;

    addStudyTab(mod, book, chapter, verse);
    if (!mod.empty()) {
        navigateTo(mod, refText);
    } else {
        navigateTo(refText);
    }
}

void MainWindow::showCommentary(const std::string& reference) {
    if (rightPane_) {
        rightPane_->showCommentary(reference);
        if (auto* review = rightPane_->reviewPanel()) review->followBible(reference);
        if (!applyingTabState_) captureActiveTabState();
    }
}

void MainWindow::showCommentary(const std::string& module,
                                const std::string& reference) {
    if (rightPane_) {
        rightPane_->showCommentary(module, reference);
        if (!applyingTabState_) captureActiveTabState();
    }
}

void MainWindow::showCommentary(const std::string& module,
                                const std::string& reference,
                                const std::string& searchHighlight) {
    if (rightPane_) {
        rightPane_->showCommentary(module, reference, searchHighlight);
        if (!applyingTabState_) captureActiveTabState();
    }
}

void MainWindow::showDictionary(const std::string& key) {
    if (rightPane_) {
        rightPane_->showDictionaryEntry(key);
        if (!applyingTabState_) captureActiveTabState();
    }
}

void MainWindow::showDictionaryEntry(const std::string& module,
                                     const std::string& key) {
    if (rightPane_) {
        rightPane_->showDictionaryEntry(module, key);
        if (!applyingTabState_) captureActiveTabState();
    }
}

void MainWindow::showDictionary(const std::string& key,
                                const std::string& contextModule) {
    if (rightPane_) {
        rightPane_->showDictionaryLookup(key, contextModule);
        if (!applyingTabState_) captureActiveTabState();
    }
}

void MainWindow::showGeneralBookEntry(const std::string& module,
                                      const std::string& key) {
    if (rightPane_) {
        rightPane_->showGeneralBookEntry(module, key);
        if (!applyingTabState_) captureActiveTabState();
    }
}

void MainWindow::showGeneralBookEntry(const std::string& module,
                                      const std::string& key,
                                      const std::string& searchHighlight) {
    if (rightPane_) {
        rightPane_->showGeneralBookEntry(module, key, searchHighlight);
        if (!applyingTabState_) captureActiveTabState();
    }
}

void MainWindow::showWordInfo(const std::string& word, const std::string& href,
                               const std::string& strong, const std::string& morph,
                               int /*screenX*/, int /*screenY*/,
                               const std::string& sourceModule) {
    pendingWordInfo_.word = word;
    pendingWordInfo_.href = href;
    pendingWordInfo_.strong = strong;
    pendingWordInfo_.morph = morph;
    pendingWordInfo_.sourceModule = sourceModule;
    pendingWordInfo_.tabIndex = activeStudyTab_;

    if (hoverDelayScheduled_) {
        Fl::remove_timeout(onHoverDelayTimeout, this);
    }
    double hoverDelaySec = 1.0;
    if (app_) {
        hoverDelaySec = std::clamp(
            app_->appearanceSettings().hoverDelayMs / 1000.0,
            0.1, 5.0);
    }
    Fl::add_timeout(hoverDelaySec, onHoverDelayTimeout, this);
    hoverDelayScheduled_ = true;
}

void MainWindow::showWordInfoNow(const std::string& word,
                                 const std::string& href,
                                 const std::string& strong,
                                 const std::string& morph,
                                 const std::string& sourceModule) {
    if (hoverDelayScheduled_) {
        Fl::remove_timeout(onHoverDelayTimeout, this);
        hoverDelayScheduled_ = false;
    }

    pendingWordInfo_.word = word;
    pendingWordInfo_.href = href;
    pendingWordInfo_.strong = strong;
    pendingWordInfo_.morph = morph;
    pendingWordInfo_.sourceModule = sourceModule;
    pendingWordInfo_.tabIndex = activeStudyTab_;
    applyPendingWordInfo();
}

void MainWindow::hideWordInfo() {
    if (hoverDelayScheduled_) {
        Fl::remove_timeout(onHoverDelayTimeout, this);
        hoverDelayScheduled_ = false;
    }
    pendingWordInfo_ = PendingWordInfo{};
}

void MainWindow::onHoverDelayTimeout(void* data) {
    auto* self = static_cast<MainWindow*>(data);
    if (!self) return;
    self->hoverDelayScheduled_ = false;
    self->applyPendingWordInfo();
}

void MainWindow::applyPendingWordInfo() {
    if (pendingWordInfo_.tabIndex != activeStudyTab_) return;

    std::string strongNum = pendingWordInfo_.strong;
    if (strongNum.empty()) {
        strongNum = SwordManager::strongsNumberFromLink(pendingWordInfo_.href);
    }
    while (!strongNum.empty() &&
           (strongNum.front() == '/' ||
            std::isspace(static_cast<unsigned char>(strongNum.front())))) {
        strongNum.erase(strongNum.begin());
    }

    std::string morphCode = pendingWordInfo_.morph;
    if (morphCode.empty() && pendingWordInfo_.href.find("morph:") == 0) {
        morphCode = pendingWordInfo_.href.substr(6);
    }

    std::vector<std::string> strongTokens = extractStrongsTokens(strongNum);
    std::string morphKey = trimCopy(morphCode);
    if (strongTokens.empty() && morphKey.empty()) {
        if (!app_ || !app_->offlineTranslationSettings().enabled ||
            !pendingWordInfo_.href.empty()) {
            return;
        }

        std::string sourceLanguage = app_->sourceLanguageForModule(
            pendingWordInfo_.sourceModule);
        std::optional<OfflineTranslationResult> translation =
            app_->wikDictManager().lookup(
                sourceLanguage, "en", pendingWordInfo_.word);
        if (!translation) return;

        std::ostringstream translationHtml;
        translationHtml << "<div class=\"mag-lite mag-translation\">";
        translationHtml << "<span class=\"mag-line mag-wordline\">"
                        << htmlEscape(translation->sourceWord) << "</span>";
        translationHtml << "<span class=\"mag-line mag-translation-label\">"
                        << htmlEscape(languageDisplayName(
                               translation->targetLanguage))
                        << "</span>";
        if (translation->morphologyDerived) {
            for (const auto& analysis : translation->morphologyAnalyses) {
                translationHtml
                    << "<span class=\"mag-line mag-translation-metadata\"><b>"
                    << trc("form of a word", "From:") << " </b>" << htmlEscape(analysis.lemma);
                if (!analysis.partOfSpeech.empty()) {
                    translationHtml << " ("
                                    << htmlEscape(analysis.partOfSpeech)
                                    << ")";
                }
                translationHtml << "</span>";
                if (!analysis.grammaticalVariants.empty()) {
                    translationHtml
                        << "<span class=\"mag-line mag-translation-metadata\">"
                        << htmlEscape(joinDisplayValues(
                               analysis.grammaticalVariants))
                        << "</span>";
                }
                for (const auto& gloss : analysis.glosses) {
                    translationHtml
                        << "<span class=\"mag-line mag-translation-gloss\">"
                        << htmlEscape(gloss)
                        << "</span>";
                }
            }
        } else {
            for (const auto& gloss : translation->glosses) {
                translationHtml
                    << "<span class=\"mag-line mag-translation-gloss\">"
                    << htmlEscape(gloss)
                    << "</span>";
            }
        }
        translationHtml
            << "<span class=\"mag-line mag-translation-attribution\">"
            << htmlEscape(translation->attribution) << "</span></div>";

        if (leftPane_) {
            leftPane_->setPreviewText(translationHtml.str());
        }
        return;
    }

    std::ostringstream html;
    html << "<div class=\"mag-lite\">";
    bool hasDefinition = false;
    std::string displayWord = trimCopy(pendingWordInfo_.word);
    if (!displayWord.empty()) {
        html << "<span class=\"mag-line mag-wordline\">"
             << htmlEscape(displayWord) << "</span>";
        html << "<span class=\"mag-line mag-gap\"></span>";
    }

    for (const auto& tok : strongTokens) {
        html << "<span class=\"mag-line mag-label\">"
             << htmlEscape(tr("Strong's {number}", {{"number", tok}})) << "</span>";
        std::string def = app_->swordManager().getStrongsDefinition(
            tok, preferredPreviewLexicons(app_, tok), true);
        if (!def.empty()) {
            hasDefinition = true;
            html << "<div class=\"mag-defline\">" << def << "</div>";
            html << "<span class=\"mag-line mag-gap\"></span>";
        }
    }

    if (!morphKey.empty()) {
        html << "<span class=\"mag-line mag-morph-label\">"
             << htmlEscape(tr("Morph: {code}", {{"code", morphKey}})) << "</span>";
        std::string def = app_->swordManager().getMorphDefinition(morphKey);
        if (!def.empty()) {
            hasDefinition = true;
            appendEscapedTextLines(html, def, "mag-defline");
        }
    }

    if (!hasDefinition) return;
    html << "</div>";

    if (leftPane_) {
        leftPane_->setPreviewText(html.str());
    }
}

void MainWindow::showSearchResults(const std::string& query,
                                   const std::string& moduleOverride) {
    if (leftPane_) {
        std::string strongTok = extractStrongsToken(query);
        if (!strongTok.empty()) {
            showTransientStatus(tr("Strong's lookup: {number}", {{"number", strongTok}}), 2.8);
        } else {
            std::string q = trimCopy(query);
            if (!q.empty()) {
                if (q.size() > 40) q = q.substr(0, 40) + "...";
                showTransientStatus(tr("Search: {words}", {{"words", q}}), 2.0);
            }
        }
        leftPane_->doSearch(query, moduleOverride);
        leftPane_->showSearchTab();
    }
}

void MainWindow::showTransientStatus(const std::string& text, double seconds) {
    std::string msg = trimCopy(text);
    if (msg.empty()) return;

    transientStatusText_ = msg;
    transientStatusUntil_ = std::chrono::steady_clock::now() +
                            std::chrono::milliseconds(
                                static_cast<int>(std::clamp(seconds, 0.4, 10.0) * 1000.0));
    updateStatusBar();
}

void MainWindow::refresh() {
    if (leftPane_) leftPane_->refresh();
    if (biblePane_) biblePane_->refreshModules();
    if (biblePane_) biblePane_->refresh();
    if (rightPane_) rightPane_->refresh();
    captureActiveTabState();
}

void MainWindow::applyBibleSettings() {
    for (size_t i = 0; i < studyTabs_.size(); ++i) {
        if (static_cast<int>(i) == activeStudyTab_) continue;
        studyTabs_[i].bibleBuffer = HtmlDocBuffer{};
        studyTabs_[i].hasBibleBuffer = false;
    }

    if (biblePane_ && biblePane_->isInterlinear()) {
        biblePane_->refresh();
        captureActiveTabState();
    }
}

void MainWindow::bibleModulesChanged(const std::vector<std::string>& removed,
                                     const std::string& instead) {
    captureActiveTabState();
    bool activeChanged = false;
    for (std::size_t i = 0; i < studyTabs_.size(); ++i) {
        auto& tab = studyTabs_[i];
        bool changed = false;
        auto replace = [&](std::string& module) {
            if (std::find(removed.begin(), removed.end(), module) == removed.end()) return;
            module = instead;
            changed = true;
        };
        for (auto& entry : tab.state.history) replace(entry.module);
        changed = false;
        replace(tab.state.module);
        for (auto& module : tab.state.parallelModules) replace(module);
        if (!changed) continue;
        tab.bibleBuffer = HtmlDocBuffer{};
        tab.hasBibleBuffer = false;
        if (tab.tabGroup) tab.tabGroup->copy_label(studyTabLabel(tab.state).c_str());
        activeChanged = activeChanged || static_cast<int>(i) == activeStudyTab_;
    }
    if (leftPane_) leftPane_->refresh();
    if (biblePane_) biblePane_->refreshModules();
    if (activeChanged) applyTabState(activeStudyTab_);
}

void MainWindow::bibleTextChanged(const std::string& module, bool onScreen) {
    for (std::size_t i = 0; i < studyTabs_.size(); ++i) {
        auto& tab = studyTabs_[i];
        const auto& others = tab.state.parallelModules;
        if (static_cast<int>(i) == activeStudyTab_ ||
            (tab.state.module != module &&
             std::find(others.begin(), others.end(), module) == others.end())) {
            continue;
        }
        tab.bibleBuffer = HtmlDocBuffer{};
        tab.hasBibleBuffer = false;
    }
    if (onScreen && biblePane_ && biblePane_->shows(module)) {
        const int scroll = biblePane_->scrollY();
        biblePane_->refresh();
        biblePane_->setScrollY(scroll);
    }
}

void MainWindow::refreshTagDecorations(bool refreshTagPanel) {
    for (size_t i = 0; i < studyTabs_.size(); ++i) {
        if (static_cast<int>(i) == activeStudyTab_) continue;
        studyTabs_[i].bibleBuffer = HtmlDocBuffer{};
        studyTabs_[i].hasBibleBuffer = false;
    }

    if (biblePane_) {
        const int scroll = biblePane_->scrollY();
        biblePane_->refresh();
        biblePane_->setScrollY(scroll);
    }
    if (refreshTagPanel && leftPane_ && leftPane_->tagPanel()) {
        leftPane_->tagPanel()->refresh();
    }
}

void MainWindow::applyAppearanceSettings(Fl_Font appFont,
                                         int appFontSize,
                                         const std::string& textCssOverride) {
    const int clampedSize = std::clamp(appFontSize, 8, 36);
    const bool cssChanged =
        appearanceApplied_ && (textCssOverride != lastAppliedTextCss_);
    const bool darkTheme = app_ && app_->isDarkTheme();
    // Tag marker and highlight colors are blended against the theme's
    // background when the chapter HTML is built, so a theme change needs a
    // re-render rather than just new CSS.
    const bool themeChanged =
        appearanceApplied_ && darkTheme != lastAppliedDarkTheme_;
    const bool uiFontChanged =
        appearanceApplied_ &&
        (appFont != lastAppliedAppFont_ ||
         clampedSize != lastAppliedAppFontSize_);

    // Re-apply widget fonts only when needed.
    if (!appearanceApplied_ || uiFontChanged) {
        Fl_Font boldFont = app_ ? app_->boldFltkFont(appFont) : appFont;
        ui_font::applyUiFontRecursively(this, appFont, boldFont, clampedSize);
        if (searchHelpWindow_) {
            ui_font::applyUiFontRecursively(
                searchHelpWindow_, appFont, boldFont, clampedSize);
        }
    }

    applyToggleButtonPressedColorRecursively(this);
    if (draftWindow_) draftWindow_->applyAppearance();
    if (agreedWordsWindow_) agreedWordsWindow_->applyAppearance();

    // Re-apply HTML CSS only when needed.
    if (!appearanceApplied_ || cssChanged) {
        if (leftPane_) leftPane_->setHtmlStyleOverride(textCssOverride);
        if (biblePane_) biblePane_->setHtmlStyleOverride(textCssOverride);
        if (rightPane_) rightPane_->setHtmlStyleOverride(textCssOverride);
        if (searchHelpHtml_) searchHelpHtml_->setStyleOverrideCss(textCssOverride);
    }
    if (leftPane_ && app_) {
        leftPane_->setBrowserLineSpacing(app_->appearanceSettings().browserLineSpacing);
    }
    if (biblePane_ && app_) {
        biblePane_->setBrowserLineSpacing(app_->appearanceSettings().browserLineSpacing);
    }
    if (rightPane_ && app_) {
        rightPane_->setEditorIndentWidth(app_->appearanceSettings().editorIndentWidth);
        rightPane_->setEditorLineHeight(app_->appearanceSettings().editorLineHeight);
        rightPane_->setEditorTextFont(
            app_->textEditorFont(),
            app_->boldTextEditorFont(),
            app_->appearanceSettings().textFontSize);
    }
    if (biblePane_) biblePane_->syncOptionButtons();
    if (leftPane_) leftPane_->redrawChrome();
    if (biblePane_) biblePane_->redrawChrome();
    if (rightPane_) rightPane_->redrawChrome();

    // Only drop inactive tab buffers when text rendering style actually changed.
    if (cssChanged) {
        for (size_t i = 0; i < studyTabs_.size(); ++i) {
            if (static_cast<int>(i) == activeStudyTab_) continue;
            studyTabs_[i].bibleBuffer = HtmlDocBuffer{};
            studyTabs_[i].rightBuffer = RightDocBuffers{};
            studyTabs_[i].hasBibleBuffer = false;
            studyTabs_[i].hasRightBuffer = false;
        }
    }

    lastAppliedAppFont_ = appFont;
    lastAppliedAppFontSize_ = clampedSize;
    lastAppliedTextCss_ = textCssOverride;
    lastAppliedDarkTheme_ = darkTheme;
    appearanceApplied_ = true;
    if (themeChanged) {
        refreshTagDecorations();
    }

    if (searchHelpWindow_) {
        searchHelpWindow_->redraw();
    }

    redraw();
}

MainWindow::SessionState MainWindow::captureSessionState() {
    captureActiveTabState();

    SessionState state;
    state.windowX = x();
    state.windowY = y();
    state.windowW = w();
    state.windowH = h();
    if (leftPane_) {
        state.leftPaneWidth = leftPane_->w();
        state.leftPanePreviewHeight = leftPane_->previewHeight();
    }
    state.activeStudyTab = activeStudyTab_;
    if (rightPane_) {
        state.dictionaryPaneHeight = rightPane_->dictionaryPaneHeight();
        switch (rightPane_->currentTopTab()) {
        case RightPane::TopTab::GeneralBooks:
            state.rightPaneTab = RightPaneTab::GeneralBooks;
            break;
        case RightPane::TopTab::DevotionsPlans:
            state.rightPaneTab = RightPaneTab::DevotionsPlans;
            break;
        case RightPane::TopTab::Documents:
            state.rightPaneTab = RightPaneTab::Documents;
            break;
        case RightPane::TopTab::Review:
            state.rightPaneTab = RightPaneTab::Review;
            break;
        case RightPane::TopTab::Commentary:
        default:
            state.rightPaneTab = RightPaneTab::Commentary;
            break;
        }
        state.generalBookModule = rightPane_->currentGeneralBookModule();
        state.generalBookKey = rightPane_->currentGeneralBookKey();
        state.documentPath = rightPane_->currentDocumentPath();
        state.dailyWorkspace = rightPane_->currentDailyWorkspaceState();
    }
    if (documentRestoreScheduled_) {
        if (pendingDocumentsTabActive_) {
            state.rightPaneTab = RightPaneTab::Documents;
        }
        if (!pendingDocumentRestorePath_.empty()) {
            state.documentPath = pendingDocumentRestorePath_;
        }
    }

    int sharedBiblePaneWidth = biblePane_ ? biblePane_->w() : 0;
    for (const auto& ctx : studyTabs_) {
        StudyTabState tab = ctx.state;
        ensureStudyTabHistorySeeded(tab);
        if (tab.biblePaneWidth <= 0) {
            tab.biblePaneWidth = sharedBiblePaneWidth;
        }
        state.studyTabs.push_back(tab);
    }

    return state;
}

void MainWindow::restoreSessionState(const SessionState& state) {
    // Restore window geometry first.
    int rx = state.windowX >= 0 ? state.windowX : x();
    int ry = state.windowY >= 0 ? state.windowY : y();
    int rw = state.windowW > 100 ? state.windowW : w();
    int rh = state.windowH > 100 ? state.windowH : h();
    resize(rx, ry, rw, rh);
    if (state.windowX >= 0 && state.windowY >= 0) {
        // On Windows with more than one screen, FLTK opens the first window at the
        // mouse unless it is told on which screen the window belongs.
        screen_num(Fl::screen_num(rx, ry, rw, rh));
    }

    // Restore top-level splitter width.
    if (mainTile_ && leftPane_ && studyArea_) {
        int menuH = menuBar_ ? menuBar_->h() : 25;
        int statusH = statusBar_ ? statusBar_->h() : 22;
        int totalW = w();
        int totalH = std::max(20, h() - menuH - statusH);
        int minLeft = 180;
        int maxLeft = std::max(minLeft, totalW - 220);
        int leftW = std::clamp(state.leftPaneWidth, minLeft, maxLeft);

        static_cast<Fl_Widget*>(leftPane_)->resize(0, menuH, leftW, totalH);
        studyArea_->resize(leftW, menuH, totalW - leftW, totalH);
        if (state.leftPanePreviewHeight > 0) {
            leftPane_->setPreviewHeight(state.leftPanePreviewHeight);
        }

        if (studyTabsWidget_) {
            const int tabsHeaderH = studyTabsWidget_->h();
            layoutStudyTabHeader();
            if (contentTile_) {
                int contentY = studyArea_->y() + tabsHeaderH;
                int contentH = std::max(20, studyArea_->h() - tabsHeaderH);
                contentTile_->resize(studyArea_->x(), contentY, studyArea_->w(), contentH);
            }
        }
    }

    clearStudyTabs();

    if (state.studyTabs.empty() || !studyTabsWidget_) {
        addStudyTab("", "Genesis", 1, 1);
        if (rightPane_) {
            DailyWorkspaceState dailyState = state.dailyWorkspace;
            dailyState.calendarVisible = false;
            rightPane_->setDailyWorkspaceState(dailyState);
            if (state.dictionaryPaneHeight > 0) {
                rightPane_->setDictionaryPaneHeight(state.dictionaryPaneHeight);
            }
            if (!state.generalBookModule.empty()) {
                rightPane_->showGeneralBookEntry(state.generalBookModule,
                                                 state.generalBookKey);
            } else if (state.rightPaneTab == RightPaneTab::GeneralBooks &&
                       !rightPane_->currentGeneralBookModule().empty()) {
                rightPane_->showGeneralBookEntry(rightPane_->currentGeneralBookModule(),
                                                 rightPane_->currentGeneralBookKey());
            }
            switch (state.rightPaneTab) {
            case RightPaneTab::Documents:
                rightPane_->setDocumentsTabActive(true);
                break;
            case RightPaneTab::Review:
                restoreReviewTab();
                break;
            case RightPaneTab::DevotionsPlans:
                rightPane_->setDevotionsPlansTabActive(true);
                break;
            case RightPaneTab::GeneralBooks:
                rightPane_->setDictionaryTabActive(true);
                break;
            case RightPaneTab::Commentary:
            default:
                rightPane_->setDictionaryTabActive(false);
                break;
            }
            scheduleDeferredDocumentRestore(state.documentPath,
                                            state.rightPaneTab == RightPaneTab::Documents);
        }
        redraw();
        return;
    }

    for (const auto& tabState : state.studyTabs) {
        StudyContext ctx;
        ctx.state = tabState;
        normalizeStudyHistory(ctx.state);
        if (ctx.state.history.empty()) {
            ensureStudyTabHistorySeeded(ctx.state);
        }

        studyTabsWidget_->begin();
        ctx.tabGroup = new Fl_Group(studyTabsWidget_->x(),
                                    studyTabsWidget_->y() + studyTabsWidget_->h(),
                                    1, 1);
        ctx.tabGroup->copy_label(studyTabLabel(ctx.state).c_str());
        ctx.tabGroup->end();
        ui_font::applyCurrentAppUiFont(ctx.tabGroup);
        studyTabsWidget_->end();

        studyTabs_.push_back(std::move(ctx));
    }

    if (contentTile_ && biblePane_ && rightPane_) {
        int desired = 0;
        if (!state.studyTabs.empty()) {
            int idx = std::clamp(state.activeStudyTab, 0,
                                 static_cast<int>(state.studyTabs.size()) - 1);
            desired = state.studyTabs[idx].biblePaneWidth;
        }
        if (desired <= 0) {
            for (const auto& t : state.studyTabs) {
                if (t.biblePaneWidth > 0) {
                    desired = t.biblePaneWidth;
                    break;
                }
            }
        }
        if (desired > 0) {
            int tileX = contentTile_->x();
            int tileY = contentTile_->y();
            int tileW = contentTile_->w();
            int tileH = contentTile_->h();
            int bibleW = std::clamp(desired, 140, std::max(140, tileW - 140));
            static_cast<Fl_Widget*>(biblePane_)->resize(tileX, tileY, bibleW, tileH);
            static_cast<Fl_Widget*>(rightPane_)
                ->resize(tileX + bibleW, tileY, tileW - bibleW, tileH);
            contentTile_->redraw();
        }
    }

    if (rightPane_) {
        DailyWorkspaceState dailyState = state.dailyWorkspace;
        dailyState.calendarVisible = false;
        rightPane_->setDailyWorkspaceState(dailyState);
        if (state.dictionaryPaneHeight > 0) {
            rightPane_->setDictionaryPaneHeight(state.dictionaryPaneHeight);
        }
        if (!state.generalBookModule.empty()) {
            rightPane_->showGeneralBookEntry(state.generalBookModule,
                                             state.generalBookKey);
        } else if (state.rightPaneTab == RightPaneTab::GeneralBooks &&
                   !rightPane_->currentGeneralBookModule().empty()) {
            rightPane_->showGeneralBookEntry(rightPane_->currentGeneralBookModule(),
                                             rightPane_->currentGeneralBookKey());
        }
        switch (state.rightPaneTab) {
        case RightPaneTab::Documents:
            rightPane_->setDocumentsTabActive(true);
            break;
        case RightPaneTab::Review:
            restoreReviewTab();
            break;
        case RightPaneTab::DevotionsPlans:
            rightPane_->setDevotionsPlansTabActive(true);
            break;
        case RightPaneTab::GeneralBooks:
            rightPane_->setDictionaryTabActive(true);
            break;
        case RightPaneTab::Commentary:
        default:
            rightPane_->setDictionaryTabActive(false);
            break;
        }
    }

    if (!studyTabs_.empty()) {
        int idx = std::clamp(state.activeStudyTab, 0,
                             static_cast<int>(studyTabs_.size()) - 1);
        studyTabsWidget_->value(studyTabs_[idx].tabGroup);
        activeStudyTab_ = -1;
        activateStudyTab(idx);
    }

    if (rightPane_) {
        scheduleDeferredDocumentRestore(state.documentPath,
                                        state.rightPaneTab == RightPaneTab::Documents);
    }

    redraw();
    updateStatusBar();
}

void MainWindow::resize(int X, int Y, int W, int H) {
    Fl_Double_Window::resize(X, Y, W, H);

    const int menuH = menuBar_ ? menuBar_->h() : 25;
    const int statusH = statusBar_ ? statusBar_->h() : 22;
    const int bodyH = std::max(20, H - menuH - statusH);

    if (menuBar_) {
        menuBar_->resize(0, 0, W, menuH);
    }
    if (mainTile_) {
        mainTile_->resize(0, menuH, W, bodyH);
    }
    if (statusBar_) {
        statusBar_->resize(0, menuH + bodyH, W, statusH);
    }
}

void MainWindow::updateStatusBar() {
    if (!statusBar_) return;

    std::string text;
    auto now = std::chrono::steady_clock::now();

    if (!transientStatusText_.empty() && now < transientStatusUntil_) {
        text = transientStatusText_;
    } else if (!transientStatusText_.empty()) {
        transientStatusText_.clear();
    }

    if (text.empty() && app_ && app_->searchIndexer()) {
        std::string language;
        std::string module;
        int pct = 0;
        if (app_->searchIndexer()->activeSemanticIndexingTask(
                language, module, pct)) {
            semanticIndexingObserved_ = true;
            observedSemanticLanguage_ = language;
            observedSemanticModule_ = module;
            text = tr("Building semantic index {module} ({language}): {percent}%",
                      {{"module", module},
                       {"language", languageDisplayName(language)},
                       {"percent", std::to_string(pct)}});
        } else if (app_->searchIndexer()->hasSemanticIndexWork()) {
            text = tr("Semantic index build queued...");
        } else if (semanticIndexingObserved_) {
            semanticIndexingObserved_ = false;
            const auto status = app_->searchIndexer()->semanticIndexStatus(
                observedSemanticLanguage_, observedSemanticModule_);
            if (status.state == SearchIndexer::SemanticIndexBuildState::Ready) {
                text = tr("Semantic index ready: {module} ({language}).",
                          {{"module", observedSemanticModule_},
                           {"language", languageDisplayName(observedSemanticLanguage_)}});
            } else if (status.state ==
                       SearchIndexer::SemanticIndexBuildState::Error) {
                text = tr("Semantic index failed: {module}. See Settings > Search.",
                          {{"module", observedSemanticModule_}});
            } else {
                text = tr("Semantic index incomplete: {module}. Build indexes will resume it.",
                          {{"module", observedSemanticModule_}});
            }
            transientStatusText_ = text;
            transientStatusUntil_ = now + std::chrono::milliseconds(5000);
        } else if (app_->searchIndexer()->activeIndexingTask(module, pct)) {
            text = tr("Indexing {module}: {percent}%",
                      {{"module", module}, {"percent", std::to_string(pct)}});
        } else if (app_->searchIndexer()->isIndexing()) {
            text = tr("Indexing modules...");
        }
    }

    if (text.empty()) {
        std::string module;
        std::string reference;
        if (biblePane_) {
            module = trimCopy(biblePane_->currentModule());
            std::string book = trimCopy(biblePane_->currentBook());
            int chapter = std::max(1, biblePane_->currentChapter());
            int verse = std::max(1, biblePane_->currentVerse());
            if (!book.empty()) {
                reference = book + " " + std::to_string(chapter) + ":" +
                            std::to_string(verse);
            }
        }

        if (!module.empty() && !reference.empty() && app_) {
            text = std::string(tr("Ready")) + " | " + buildModuleRefLabel(app_, module, reference);
        } else {
            text = tr("Ready");
        }
    }

    if (text != lastStatusBarText_) {
        lastStatusBarText_ = text;
        statusBar_->copy_label(lastStatusBarText_.c_str());
        statusBar_->redraw();
    }
}

void MainWindow::onStatusPoll(void* data) {
    auto* self = static_cast<MainWindow*>(data);
    if (!self) return;
    if (!self->shown()) return;

    self->updateStatusBar();
    Fl::repeat_timeout(0.25, onStatusPoll, self);
    self->statusPollScheduled_ = true;
}

void MainWindow::checkDailyDateRollover() {
    const std::string todayIso = reading::formatIsoDate(reading::today());
    if (lastDailyDateIso_.empty()) {
        lastDailyDateIso_ = todayIso;
        return;
    }
    if (todayIso == lastDailyDateIso_) return;

    lastDailyDateIso_ = todayIso;
    if (rightPane_) {
        rightPane_->refreshDailyDatesForToday();
    }
}

void MainWindow::onDailyDateCheck(void* data) {
    auto* self = static_cast<MainWindow*>(data);
    if (!self) return;

    self->dailyDateCheckScheduled_ = false;
    self->checkDailyDateRollover();
    Fl::repeat_timeout(kDailyDateCheckSeconds, onDailyDateCheck, self);
    self->dailyDateCheckScheduled_ = true;
}

void MainWindow::resetUserDataMonitorSnapshot() {
    userDataSnapshot_ = buildUserDataSnapshot(app_);
    pendingUserDataSnapshot_.clear();
    pendingUserDataChangedPaths_.clear();
    pendingUserDataChange_ = false;
}

void MainWindow::pollUserDataSyncChanges() {
    auto currentSnapshot = buildUserDataSnapshot(app_);
    std::vector<std::string> changed =
        changedSnapshotPaths(userDataSnapshot_, currentSnapshot);
    if (changed.empty()) {
        pendingUserDataSnapshot_.clear();
        pendingUserDataChangedPaths_.clear();
        pendingUserDataChange_ = false;
        return;
    }

    auto now = std::chrono::steady_clock::now();
    if (!pendingUserDataChange_ ||
        pendingUserDataSnapshot_ != currentSnapshot) {
        pendingUserDataSnapshot_ = std::move(currentSnapshot);
        pendingUserDataChangedPaths_ = std::move(changed);
        pendingUserDataChangeSince_ = now;
        pendingUserDataChange_ = true;
        return;
    }

    auto quietFor = std::chrono::duration<double>(now - pendingUserDataChangeSince_).count();
    if (quietFor < userDataSyncDebounceSeconds()) return;

    applyUserDataSyncChanges();
}

void MainWindow::applyUserDataSyncChanges() {
    if (!app_ || !pendingUserDataChange_) return;

    bool tagsChanged = false;
    bool readingPlansChanged = false;
    bool studypadChanged = false;
    bool currentDocumentChanged = false;

    fs::path userDataDir(app_->getUserDataDir());
    fs::path studypadDir(app_->getStudypadDir());
    std::string currentDocumentPath =
        rightPane_ ? rightPane_->currentDocumentPath() : std::string();
    currentDocumentPath = normalizePath(currentDocumentPath);

    for (const std::string& pathText : pendingUserDataChangedPaths_) {
        fs::path path(pathText);
        if (pathsEqual(pathText, (userDataDir / "tags.db").string())) {
            tagsChanged = true;
        } else if (pathsEqual(pathText, (userDataDir / "reading_plans.db").string())) {
            readingPlansChanged = true;
        }

        if (pathIsInsideDirectory(pathText, studypadDir.string())) {
            studypadChanged = true;
            if (!currentDocumentPath.empty() && pathsEqual(pathText, currentDocumentPath)) {
                currentDocumentChanged = true;
            }
        }

        if (filenameLooksLikeSyncConflict(path)) {
            studypadChanged = studypadChanged ||
                              pathIsInsideDirectory(pathText, studypadDir.string());
        }
    }

    bool conflictDetected = snapshotHasSyncConflict(pendingUserDataSnapshot_);
    bool dirtyDocumentConflict = false;
    std::string conflictCopyPath;
    if (currentDocumentChanged && rightPane_ &&
        rightPane_->currentDocumentHasUnsavedChanges()) {
        dirtyDocumentConflict = true;
        conflictCopyPath = rightPane_->saveCurrentDocumentConflictCopy();
    }

    if (tagsChanged) {
        if (!app_->tagManager().load((userDataDir / "tags.db").string())) {
            showTransientStatus(tr("Failed to reload synced tags."), 8.0);
        }
        refreshTagDecorations();
    }
    if (readingPlansChanged) {
        if (!app_->readingPlanManager().load((userDataDir / "reading_plans.db").string())) {
            showTransientStatus(tr("Failed to reload synced reading plans."), 8.0);
        }
    }

    if (tagsChanged || readingPlansChanged) {
        refresh();
    }
    if (studypadChanged && rightPane_) {
        rightPane_->refreshDocumentsForExternalChange(
            currentDocumentChanged && !dirtyDocumentConflict);
    }

    if (dirtyDocumentConflict) {
        if (!conflictCopyPath.empty()) {
            showTransientStatus(tr("Synced studypad changed; local edits were saved as a conflict "
                                   "copy."),
                                8.0);
        } else {
            showTransientStatus(tr("Synced studypad changed; unsaved local edits were kept."),
                                8.0);
        }
    } else if (conflictDetected) {
        showTransientStatus(tr("Syncthing conflict file detected in user data folder."), 8.0);
    } else if (tagsChanged || readingPlansChanged || studypadChanged) {
        showTransientStatus(tr("Reloaded synced user data."), 3.5);
    }

    userDataSnapshot_ = buildUserDataSnapshot(app_);
    pendingUserDataSnapshot_.clear();
    pendingUserDataChangedPaths_.clear();
    pendingUserDataChange_ = false;
}

void MainWindow::onUserDataSyncPoll(void* data) {
    auto* self = static_cast<MainWindow*>(data);
    if (!self) return;

    self->userDataSyncPollScheduled_ = false;
    if (!self->shown()) return;

    self->pollUserDataSyncChanges();
    self->offerReviewTab();
    Fl::repeat_timeout(userDataSyncPollSeconds(), onUserDataSyncPoll, self);
    self->userDataSyncPollScheduled_ = true;
}

void MainWindow::scheduleTabSnapshotEviction() {
    if (tabCacheEvictionScheduled_) return;
    Fl::add_timeout(0.0, onDeferredTabSnapshotEviction, this);
    tabCacheEvictionScheduled_ = true;
}

void MainWindow::onDeferredTabSnapshotEviction(void* data) {
    auto* self = static_cast<MainWindow*>(data);
    if (!self) return;

    self->tabCacheEvictionScheduled_ = false;
    self->evictOldTabSnapshots();
}

int MainWindow::handle(int event) {
    if (event == FL_RELEASE) {
        // Refresh layout chrome after a potential splitter drag completes
        if (newStudyTabButton_) newStudyTabButton_->redraw();
        if (studyTabsWidget_) {
            studyTabsWidget_->damage(FL_DAMAGE_ALL);
            studyTabsWidget_->redraw();
        }
        if (leftPane_) leftPane_->redrawChrome();
        if (biblePane_) biblePane_->redrawChrome();
        if (rightPane_) rightPane_->redrawChrome();
        if (studyArea_) {
            studyArea_->damage(FL_DAMAGE_ALL);
            studyArea_->redraw();
        }
        if (contentTile_) {
            contentTile_->damage(FL_DAMAGE_ALL);
            contentTile_->redraw();
        }
        damage(FL_DAMAGE_ALL);
        redraw();
    }

    if (event == FL_PUSH || event == FL_RELEASE || event == FL_MOUSEWHEEL) {
        updateStatusBar();
    }

    if (event == FL_SHORTCUT) {
        const bool command = (Fl::event_state() & FL_COMMAND) != 0;
        const int key = Fl::event_key();
        if (command && (key == 'p' || key == 'P')) {
            onViewParallel(nullptr, this);
            return 1;
        }
        if (command && (key == 't' || key == 'T')) {
            onViewNewStudyTab(nullptr, this);
            return 1;
        }
        if (Fl::event_key() == FL_Escape) {
            hideWordInfo();
            return 1;
        }
    }

    int handled = Fl_Double_Window::handle(event);

    if ((event == FL_PUSH || event == FL_RELEASE ||
         event == FL_KEYDOWN || event == FL_SHORTCUT) &&
        !applyingTabState_) {
        syncStudyTabSelection();
    }

    return handled;
}

void MainWindow::syncStudyTabSelection() {
    if (!studyTabsWidget_) return;

    Fl_Widget* active = studyTabsWidget_->value();
    if (!active) return;

    for (size_t i = 0; i < studyTabs_.size(); ++i) {
        if (studyTabs_[i].tabGroup != active) continue;
        if (static_cast<int>(i) != activeStudyTab_ ||
            appliedStudyTabGroup_ != active) {
            perf::logf("syncStudyTabSelection target index=%zu", i);
            activateStudyTab(static_cast<int>(i));
        }
        return;
    }
}

void MainWindow::scheduleDeferredDocumentRestore(const std::string& path,
                                                 bool documentsTabActive) {
    pendingDocumentRestorePath_ =
        endsWithIgnoreCase(path, ".studypad") ? path : std::string();
    pendingDocumentsTabActive_ = documentsTabActive;
    Fl::remove_timeout(onDeferredDocumentRestore, this);
    if (pendingDocumentRestorePath_.empty() && !pendingDocumentsTabActive_) {
        documentRestoreScheduled_ = false;
        return;
    }
    Fl::add_timeout(0.15, onDeferredDocumentRestore, this);
    documentRestoreScheduled_ = true;
}

void MainWindow::restoreDeferredDocumentSession() {
    documentRestoreScheduled_ = false;
    if (!rightPane_) return;

    const bool keepDocumentsActive = pendingDocumentsTabActive_;
    if (!pendingDocumentRestorePath_.empty()) {
        rightPane_->openDocument(pendingDocumentRestorePath_, keepDocumentsActive);
    }
    if (keepDocumentsActive) {
        rightPane_->setDocumentsTabActive(true);
    }

    rightPane_->redrawChrome();

    pendingDocumentRestorePath_.clear();
    pendingDocumentsTabActive_ = false;

    // Restoring a studypad focuses its editor; startup still begins in the Bible.
    focusBiblePane();
}

void MainWindow::onStudyTabChange(Fl_Widget* /*w*/, void* data) {
    perf::ScopeTimer timer("MainWindow::onStudyTabChange");
    auto* self = static_cast<MainWindow*>(data);
    if (!self) return;
    self->syncStudyTabSelection();
}

void MainWindow::onDeferredDocumentRestore(void* data) {
    auto* self = static_cast<MainWindow*>(data);
    if (!self) return;
    self->restoreDeferredDocumentSession();
}

bool MainWindow::exportSettingsArchive(const std::string& archivePath,
                                       std::string& errorMessage) {
    errorMessage.clear();
    if (!app_) {
        errorMessage = tr("Application state is not available.");
        return false;
    }

    fs::path destination(archivePath);
    if (destination.empty()) {
        errorMessage = tr("Choose a destination for the settings archive.");
        return false;
    }

    if (!destination.parent_path().empty() &&
        !ensureDirectoryExists(destination.parent_path().string())) {
        errorMessage = tr("Failed to prepare the destination directory.");
        return false;
    }

    app_->tagManager().save();
    app_->readingPlanManager().save();
    app_->tagManager().checkpoint();
    app_->readingPlanManager().checkpoint();
    app_->savePreferences();

    fs::path configDir(app_->getConfigDir());
    fs::path userDataDir(app_->getUserDataDir());
    fs::path prefsPath = configDir / "preferences.conf";
    fs::path tagsPath = userDataDir / "tags.db";
    fs::path readingPlansPath = userDataDir / "reading_plans.db";
    fs::path studypadPath = userDataDir / "studypad";

    std::error_code ec;
    if (!fs::exists(prefsPath, ec) || ec) {
        errorMessage = tr("preferences.conf was not found in the config directory.");
        return false;
    }

    std::string tempDir = makeUniqueTempDir("verdad-settings-export-");
    if (tempDir.empty()) {
        errorMessage = tr("Failed to create a temporary export directory.");
        return false;
    }

    auto cleanup = [&]() {
        std::error_code cleanupError;
        fs::remove_all(fs::path(tempDir), cleanupError);
    };

    fs::path stagingDir(tempDir);
    if (!copyBinaryFile(prefsPath.string(), (stagingDir / "preferences.conf").string())) {
        cleanup();
        errorMessage = tr("Failed to stage preferences.conf for export.");
        return false;
    }

    bool includeTagsDb = fs::exists(tagsPath, ec) && !ec;
    if (includeTagsDb &&
        !copyBinaryFile(tagsPath.string(), (stagingDir / "tags.db").string())) {
        cleanup();
        errorMessage = tr("Failed to stage tags.db for export.");
        return false;
    }

    bool includeReadingPlansDb = fs::exists(readingPlansPath, ec) && !ec;
    if (includeReadingPlansDb &&
        !copyBinaryFile(readingPlansPath.string(),
                        (stagingDir / "reading_plans.db").string())) {
        cleanup();
        errorMessage = tr("Failed to stage reading_plans.db for export.");
        return false;
    }

    fs::path stagingStudypad = stagingDir / "studypad";
    if (fs::exists(studypadPath, ec) && !ec) {
        if (!copyDirectoryRecursive(studypadPath.string(), stagingStudypad.string())) {
            cleanup();
            errorMessage = tr("Failed to stage the studypad directory for export.");
            return false;
        }
    } else if (!ensureDirectoryExists(stagingStudypad.string())) {
        cleanup();
        errorMessage = tr("Failed to create an empty studypad staging directory.");
        return false;
    }

    std::error_code removeError;
    fs::remove(destination, removeError);

    if (!runZipArchive(stagingDir.string(),
                       destination.string(),
                       includeTagsDb,
                       includeReadingPlansDb)) {
        cleanup();
        errorMessage = tr("zip failed to create the settings archive.");
        return false;
    }

    cleanup();
    return true;
}

bool MainWindow::importSettingsArchive(const std::string& archivePath,
                                       std::string& errorMessage) {
    errorMessage.clear();
    if (!app_) {
        errorMessage = tr("Application state is not available.");
        return false;
    }

    fs::path archive(archivePath);
    std::error_code ec;
    if (!fs::exists(archive, ec) || ec) {
        errorMessage = tr("The selected settings archive does not exist.");
        return false;
    }

    std::string tempDir = makeUniqueTempDir("verdad-settings-import-");
    if (tempDir.empty()) {
        errorMessage = tr("Failed to create a temporary import directory.");
        return false;
    }

    auto cleanup = [&]() {
        std::error_code cleanupError;
        fs::remove_all(fs::path(tempDir), cleanupError);
    };

    if (!runUnzipArchive(archive.string(), tempDir)) {
        cleanup();
        errorMessage = tr("unzip failed to extract the selected archive.");
        return false;
    }

    fs::path extractedDir(tempDir);
    fs::path extractedPrefs = extractedDir / "preferences.conf";
    fs::path extractedTags = extractedDir / "tags.db";
    fs::path extractedReadingPlans = extractedDir / "reading_plans.db";
    fs::path extractedStudypad = extractedDir / "studypad";
    if (!fs::exists(extractedPrefs, ec) || ec) {
        cleanup();
        errorMessage = tr("The archive does not contain preferences.conf.");
        return false;
    }

    fs::path configDir(app_->getConfigDir());
    fs::path userDataDir(app_->getUserDataDir());
    if (!ensureDirectoryExists(configDir.string())) {
        cleanup();
        errorMessage = tr("Failed to prepare the application config directory.");
        return false;
    }
    if (!ensureDirectoryExists(userDataDir.string())) {
        cleanup();
        errorMessage = tr("Failed to prepare the user data directory.");
        return false;
    }

    if (!copyBinaryFile(extractedPrefs.string(),
                        (configDir / "preferences.conf").string())) {
        cleanup();
        errorMessage = tr("Failed to copy preferences.conf into the config directory.");
        return false;
    }

    if (fs::exists(extractedTags, ec) && !ec) {
        if (!copyBinaryFile(extractedTags.string(),
                            (userDataDir / "tags.db").string())) {
            cleanup();
            errorMessage = tr("Failed to copy tags.db into the user data directory.");
            return false;
        }
    }

    if (fs::exists(extractedReadingPlans, ec) && !ec) {
        if (!copyBinaryFile(extractedReadingPlans.string(),
                            (userDataDir / "reading_plans.db").string())) {
            cleanup();
            errorMessage = tr("Failed to copy reading_plans.db into the user data directory.");
            return false;
        }
    }

    if (fs::exists(extractedStudypad, ec) && !ec) {
        if (!copyDirectoryRecursive(extractedStudypad.string(),
                                    (userDataDir / "studypad").string())) {
            cleanup();
            errorMessage =
            tr("Failed to copy the studypad directory into the user data directory.");
            return false;
        }
    }

    cleanup();

    fs::path tagsPath = userDataDir / "tags.db";
    if (fs::exists(tagsPath, ec) && !ec) {
        app_->tagManager().load(tagsPath.string());
    }
    fs::path readingPlansPath = userDataDir / "reading_plans.db";
    if (fs::exists(readingPlansPath, ec) && !ec) {
        app_->readingPlanManager().load(readingPlansPath.string());
    }

    if (!app_->loadPreferencesFromFile((configDir / "preferences.conf").string(), true)) {
        errorMessage = tr("Failed to apply the imported preferences.");
        return false;
    }

    refresh();
    app_->savePreferences();
    resetUserDataMonitorSnapshot();
    return true;
}

bool MainWindow::requestClose() {
    if (rightPane_ && !rightPane_->maybeSaveDocumentChanges()) return false;
    // The program ends when its last window closes.
    if (draftWindow_ && !draftWindow_->requestClose()) return false;
    if (agreedWordsWindow_ && !agreedWordsWindow_->requestClose()) return false;
    if (rightPane_ && rightPane_->reviewPanel()) rightPane_->reviewPanel()->keepUnfinished();
    Fl_Double_Window::hide();
    return true;
}

void MainWindow::buildMenu() {
    std::string menu;
    const auto add = [&](const char* text, int shortcut, Fl_Callback* call, int flags = 0) {
        menuBar_->add((menu + "/" + text).c_str(), shortcut, call, this, flags);
    };
    menu = tr("&File");
    add(tr("&New Studypad"), FL_COMMAND + 'n', onFileNewDocument);
    add(tr("&Save Studypad"), FL_COMMAND + 's', onFileSaveDocument);
    add(tr("&Export Studypad to ODT..."), 0, onFileExportDocumentOdt);
    add(tr("&Quit"), FL_COMMAND + 'q', onFileQuit);
    menu = tr("&Tools");
    add(tr("&Module Manager..."), 0, onFileModuleManager);
    add(tr("&Import Files..."), 0, onToolsImportFiles);
    add(tr("Show &Translation Tools"), 0, onToolsTranslation, FL_MENU_TOGGLE);
    add(tr("&Draft with AI..."), 0, onToolsDraftWithAi);
    add(tr("&Agreed Words..."), 0, onToolsAgreedWords);
    add(tr("&Settings..."), 0, onViewSettings);
    add(tr("&Import Settings..."), 0, onToolsImportSettings);
    add(tr("&Export Settings..."), 0, onToolsExportSettings);
    menu = tr("&Help");
    add(tr("&Help Topics"), FL_F + 1, onHelpSearch);
    add(tr("&Translation Guide"), 0, onHelpTranslation);
    add(tr("&About Verdad"), 0, onHelpAbout);
    updateTranslationMenu();
}

void MainWindow::onWindowClose(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<MainWindow*>(data);
    if (!self) return;
    self->requestClose();
}

void MainWindow::onFileQuit(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<MainWindow*>(data);
    if (!self) return;
    self->requestClose();
}

void MainWindow::onFileModuleManager(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<MainWindow*>(data);
    if (!self || !self->app_) return;

    ModuleManagerDialog dlg(self->app_);
    dlg.openModal();
}

void MainWindow::onFileNewDocument(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<MainWindow*>(data);
    if (!self || !self->rightPane_) return;
    self->rightPane_->newDocument();
}

void MainWindow::onFileSaveDocument(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<MainWindow*>(data);
    if (!self || !self->rightPane_) return;
    self->rightPane_->saveDocument();
}

void MainWindow::onFileExportDocumentOdt(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<MainWindow*>(data);
    if (!self || !self->rightPane_) return;
    self->rightPane_->exportDocumentToOdt();
}

void MainWindow::onToolsImportFiles(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<MainWindow*>(data);
    if (!self || !self->app_) return;

    ImportFilesDialog dialog(self);
    bool changed = dialog.runModal();
    if (changed) {
        self->showTransientStatus(tr("Updated imported files"), 2.8);
    }
}

TranslationWorkspace& MainWindow::translation() {
    if (!translation_) translation_ = std::make_shared<TranslationWorkspace>(app_);
    return *translation_;
}

void MainWindow::offerReviewTab() {
    const auto wanted = app_->translationProjectSettings().tools;
    if (!rightPane_ || rightPane_->reviewPanel() ||
        wanted == VerdadApp::TranslationTools::Hide ||
        (wanted != VerdadApp::TranslationTools::Show && !translation().hasProjects())) {
        return;
    }
    translation();
    rightPane_->addReviewTab(translation_);
    updateTranslationMenu();
    // Verses that others approved go into the Bible module without waiting
    // for somebody to look at the Review tab.
    translation_->start(true);
}

void MainWindow::restoreReviewTab() {
    if (app_->translationProjectSettings().tools != VerdadApp::TranslationTools::Hide) {
        reviewTranslation();
    }
}

void MainWindow::showTranslationTools(bool show) {
    if (show) {
        reviewTranslation();
    } else {
        // Drafting may still be going on.
        if (draftWindow_ && !draftWindow_->requestClose()) return updateTranslationMenu();
        draftWindow_.reset();
        if (agreedWordsWindow_ && !agreedWordsWindow_->requestClose()) {
            return updateTranslationMenu();
        }
        agreedWordsWindow_.reset();
        if (translation_ && !translation_->close()) return updateTranslationMenu();
        if (rightPane_) rightPane_->removeReviewTab();
    }
    auto settings = app_->translationProjectSettings();
    settings.tools = show ? VerdadApp::TranslationTools::Show : VerdadApp::TranslationTools::Hide;
    app_->setTranslationProjectSettings(settings);
    app_->savePreferences();
    updateTranslationMenu();
}

void MainWindow::updateTranslationMenu() {
    if (!menuBar_) return;
    const bool shown = rightPane_ && rightPane_->reviewPanel();
    const int tools = menuBar_->find_index(onToolsTranslation);
    if (tools >= 0) menuBar_->mode(tools, FL_MENU_TOGGLE | (shown ? FL_MENU_VALUE : 0));
    for (const auto callback : {onToolsDraftWithAi, onToolsAgreedWords}) {
        const int item = menuBar_->find_index(callback);
        if (item >= 0) menuBar_->mode(item, shown ? 0 : FL_MENU_INVISIBLE);
    }
    menuBar_->update();
}

void MainWindow::reviewTranslation(int verse, bool compare) {
    if (!rightPane_) return;
    translation();
    rightPane_->addReviewTab(translation_);
    rightPane_->showReviewTab();
    if (verse && rightPane_->reviewPanel()) {
        compare ? rightPane_->reviewPanel()->compareChapter(verse)
                : rightPane_->reviewPanel()->showVerse(verse);
    }
    updateTranslationMenu();
}

void MainWindow::onToolsTranslation(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<MainWindow*>(data);
    if (self && self->rightPane_) self->showTranslationTools(!self->rightPane_->reviewPanel());
}

void MainWindow::onToolsDraftWithAi(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<MainWindow*>(data);
    if (!self || !self->app_) return;

    if (!self->draftWindow_) {
        // A window made while another one is being filled would go inside it.
        Fl_Group::current(nullptr);
        self->translation();
        self->draftWindow_ = std::make_unique<DraftWindow>(self->app_, self->translation_);
    }
    self->draftWindow_->open();
}

void MainWindow::onToolsAgreedWords(Fl_Widget* /*w*/, void* data) {
    if (auto* self = static_cast<MainWindow*>(data)) self->showAgreedWords();
}

void MainWindow::showAgreedWords(const std::string& strong) {
    if (!app_) return;
    if (!agreedWordsWindow_) {
        Fl_Group::current(nullptr);  // as for the window above
        translation();
        agreedWordsWindow_ = std::make_unique<AgreedWordsWindow>(app_, translation_);
    }
    agreedWordsWindow_->open(strong);
}

void MainWindow::onToolsImportSettings(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<MainWindow*>(data);
    if (!self) return;

    const std::string path = file_dialogs::openFile(
        tr("Import Settings"), tr("ZIP Files\t*.{zip,ZIP}\nAll Files\t*"));
    if (path.empty()) return;

    int confirm = fl_choice(tr("Import settings from \"%s\"?\n\n"
                               "This will replace the current preferences, tags, and studypads, "
                               "then reopen the imported study tabs.\n"
                               "Unsaved studypad edits will be lost."),
                            tr("Cancel"),
                            tr("Import"),
                            nullptr,
                            pathLeaf(path).c_str());
    if (confirm != 1) return;

    std::string errorMessage;
    if (!self->importSettingsArchive(path, errorMessage)) {
        fl_alert(tr("Failed to import settings:\n%s"), errorMessage.c_str());
        return;
    }

    self->showTransientStatus(tr("Imported settings"), 2.8);
}

void MainWindow::onToolsExportSettings(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<MainWindow*>(data);
    if (!self) return;

    const std::string chosen = file_dialogs::saveFile(
        tr("Export Settings"), tr("ZIP Files\t*.{zip,ZIP}\nAll Files\t*"),
        "verdad_settings.zip", ".zip");
    if (chosen.empty()) return;
    const fs::path archivePath(chosen);

    std::string errorMessage;
    if (!self->exportSettingsArchive(archivePath.string(), errorMessage)) {
        fl_alert(tr("Failed to export settings:\n%s"), errorMessage.c_str());
        return;
    }

    self->showTransientStatus(
        tr("Exported {name}", {{"name", archivePath.filename().string()}}), 2.8);
}

void MainWindow::onViewParallel(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<MainWindow*>(data);
    if (self->biblePane_) {
        self->biblePane_->toggleParallel();
        self->biblePane_->redrawChrome();
    }
    if (self->rightPane_) {
        self->rightPane_->redrawChrome();
    }
}

void MainWindow::onViewSettings(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<MainWindow*>(data);
    if (!self || !self->app_) return;

    auto current = self->app_->appearanceSettings();
    auto currentBible = self->app_->bibleSettings();
    auto currentSearch = self->app_->searchSettings();
    auto currentPreview = self->app_->previewDictionarySettings();
    auto currentOfflineTranslation =
        self->app_->offlineTranslationSettings();
    std::string defaultOfflineTranslationDirectory =
        (fs::path(self->app_->getConfigDir()) / "dictionaries").string();
    std::string currentOfflineTranslationDirectory =
        self->app_->effectiveOfflineTranslationDictionaryDirectory();
    std::string currentUserDataDir = self->app_->getUserDataDir();
    std::vector<std::string> greekDictionaryModules =
        self->app_->strongsDictionaryModules('G');
    std::vector<std::string> hebrewDictionaryModules =
        self->app_->strongsDictionaryModules('H');
    std::vector<std::string> languageCodes =
        dictionaryLanguageCodes(self->app_, currentPreview);
    std::vector<ModuleInfo> bibleModules =
        self->app_->swordManager().getBibleModules();

    // Some languages need more room for the labels than English, and so does a large font.
    const int labelW =
        std::max(200, 200 * self->app_->appearanceSettings().appFontSize / 14);
    const int dialogW = labelW + 550;
    constexpr int rowStep = 34;
    constexpr int tabsX = 12;
    constexpr int tabsY = 12;
    constexpr int tabsHeaderH = 28;
    constexpr int groupPadX = 20;
    constexpr int groupPadY = 18;
    constexpr int fieldW = 470;
    const int fieldXOffset = labelW + 20;
    constexpr int spinnerW = 90;

    int appearanceRowCount = 9;
    int bibleRowCount = 11;
    int dictionaryRowCount = 7 + static_cast<int>(languageCodes.size());
    int searchRowCount = 15;
    int editorRowCount = 2;
    int dataRowCount = 1;
    int maxRowCount = std::max({appearanceRowCount,
                                bibleRowCount,
                                dictionaryRowCount,
                                searchRowCount,
                                editorRowCount,
                                dataRowCount});
    int tabsH = tabsHeaderH + (groupPadY * 2) + (maxRowCount * rowStep);
    int buttonsY = tabsY + tabsH + 12;
    int dialogH = buttonsY + 44;

    Fl_Double_Window* dlg = new Fl_Double_Window(dialogW, dialogH, tr("Settings"));
    dlg->set_modal();
    dlg->begin();

    Fl_Tabs* tabs = new Fl_Tabs(tabsX, tabsY, dialogW - (tabsX * 2), tabsH);
    tabs->begin();

    int groupX = tabsX;
    int groupY = tabsY + tabsHeaderH;
    int groupW = tabs->w();
    int groupH = tabsH - tabsHeaderH;
    int labelX = groupX + groupPadX;
    int fieldX = groupX + fieldXOffset;

    const std::vector<std::string> fonts = self->app_->systemFontFamilies();

    Fl_Group* appearanceTab =
        new Fl_Group(groupX, groupY, groupW, groupH, tr("Appearance"));
    appearanceTab->begin();

    int rowY = groupY + groupPadY;
    Fl_Box* languageLabel = new Fl_Box(labelX, rowY, labelW, 24, tr("Language:"));
    languageLabel->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    Fl_Choice* languageChoice = new Fl_Choice(fieldX, rowY, spinnerW + 120, 24);
    languageChoice->add(tr("Same as the system"));
    languageChoice->value(0);
    std::vector<std::string> languages = availableLanguages(self->app_->languageDir());
    for (const std::string& code : languages) {
        const int item = languageChoice->add(languageOwnName(code).c_str());
        if (code == current.language) languageChoice->value(item);
    }
    languages.insert(languages.begin(), "");
    auto* languageNote = new Fl_Box(fieldX + spinnerW + 130, rowY, 250, 24,
                                    tr("Changes after a restart"));
    languageNote->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    rowY += rowStep;

    Fl_Box* themeLabel = new Fl_Box(labelX, rowY, labelW, 24, tr("Theme:"));
    themeLabel->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    Fl_Choice* themeChoice = new Fl_Choice(fieldX, rowY, spinnerW + 40, 24);
    themeChoice->add(tr("Light"));
    themeChoice->add(tr("Dark"));
    themeChoice->value(current.themeMode == VerdadApp::ThemeMode::Dark ? 1 : 0);
    rowY += rowStep;

    Fl_Box* appFontLabel = new Fl_Box(labelX, rowY, labelW, 24, tr("Application font:"));
    appFontLabel->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    auto* appFontChoice = new FilterableChoiceWidget(fieldX, rowY, fieldW, 24);
    appFontChoice->setNoMatchesLabel(tr("No matching fonts"));
    appFontChoice->setItems(fonts);
    appFontChoice->setSelectedValue(current.appFontName);
    rowY += rowStep;

    Fl_Box* appSizeLabel = new Fl_Box(labelX, rowY, labelW, 24, tr("Application size:"));
    appSizeLabel->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    Fl_Spinner* appSizeSpinner = new Fl_Spinner(fieldX, rowY, spinnerW, 24);
    appSizeSpinner->minimum(8);
    appSizeSpinner->maximum(36);
    appSizeSpinner->step(1);
    appSizeSpinner->value(current.appFontSize);
    rowY += rowStep;

    Fl_Box* textFontLabel = new Fl_Box(labelX, rowY, labelW, 24, tr("Text font:"));
    textFontLabel->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    auto* textFontChoice = new FilterableChoiceWidget(fieldX, rowY, fieldW, 24);
    textFontChoice->setNoMatchesLabel(tr("No matching fonts"));
    textFontChoice->setItems(fonts);
    textFontChoice->setSelectedValue(current.textFontFamily);
    rowY += rowStep;

    Fl_Box* textSizeLabel = new Fl_Box(labelX, rowY, labelW, 24, tr("Text size:"));
    textSizeLabel->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    Fl_Spinner* textSizeSpinner = new Fl_Spinner(fieldX, rowY, spinnerW, 24);
    textSizeSpinner->minimum(8);
    textSizeSpinner->maximum(36);
    textSizeSpinner->step(1);
    textSizeSpinner->value(current.textFontSize);
    rowY += rowStep;

    Fl_Box* textLineHeightLabel =
        new Fl_Box(labelX, rowY, labelW, 24, tr("Pane line height:"));
    textLineHeightLabel->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    Fl_Spinner* textLineHeightSpinner = new Fl_Spinner(fieldX, rowY, spinnerW, 24);
    textLineHeightSpinner->minimum(1.0);
    textLineHeightSpinner->maximum(2.0);
    textLineHeightSpinner->step(0.05);
    textLineHeightSpinner->value(current.textLineHeight);
    rowY += rowStep;

    Fl_Box* browserSpacingLabel =
        new Fl_Box(labelX, rowY, labelW, 24, tr("Browser line spacing:"));
    browserSpacingLabel->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    Fl_Spinner* browserSpacingSpinner = new Fl_Spinner(fieldX, rowY, spinnerW, 24);
    browserSpacingSpinner->minimum(0);
    browserSpacingSpinner->maximum(16);
    browserSpacingSpinner->step(1);
    browserSpacingSpinner->value(current.browserLineSpacing);
    rowY += rowStep;

    Fl_Box* hoverLabel = new Fl_Box(labelX, rowY, labelW, 24, tr("Hover delay (ms):"));
    hoverLabel->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    Fl_Spinner* hoverDelaySpinner = new Fl_Spinner(fieldX, rowY, spinnerW, 24);
    hoverDelaySpinner->minimum(100);
    hoverDelaySpinner->maximum(5000);
    hoverDelaySpinner->step(100);
    hoverDelaySpinner->value(current.hoverDelayMs);

    growAt(appearanceTab, fieldX + 310, groupY + groupH - 6, 150, 4);
    appearanceTab->end();

    Fl_Group* bibleTab =
        new Fl_Group(groupX, groupY, groupW, groupH, tr("Bible"));
    bibleTab->begin();

    rowY = groupY + groupPadY;
    auto* bibleHelp = new Fl_Box(
        labelX, rowY, groupW - (groupPadX * 2), 24,
        tr("The toolbar Bible stays first; companions are added in this order."));
    bibleHelp->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    rowY += rowStep;

    std::vector<std::string> parallelChoiceModules;
    parallelChoiceModules.reserve(bibleModules.size() + 1);
    parallelChoiceModules.push_back("");
    for (const auto& module : bibleModules) {
        parallelChoiceModules.push_back(module.name);
    }

    std::vector<Fl_Choice*> defaultParallelChoices;
    const size_t maxDefaultParallel =
        VerdadApp::BibleSettings::kMaxDefaultParallelCompanions;
    for (size_t i = 0; i < maxDefaultParallel; ++i) {
        auto* label = new Fl_Box(labelX, rowY, labelW, 24);
        label->copy_label(tr("Parallel {number}:", {{"number", std::to_string(i + 2)}}).c_str());
        label->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        auto* choice = new WrappingChoice(fieldX, rowY, fieldW, 24);
        choice->add(tr("(None)"));
        for (const auto& module : bibleModules) {
            choice->add(module_choice::escapeMenuLabel(
                module_choice::formatLabel(module)).c_str());
        }
        choice->value(0);
        if (i < currentBible.defaultParallelModules.size()) {
            auto it = std::find(parallelChoiceModules.begin(),
                                parallelChoiceModules.end(),
                                currentBible.defaultParallelModules[i]);
            if (it != parallelChoiceModules.end()) {
                choice->value(static_cast<int>(it - parallelChoiceModules.begin()));
            }
        }
        choice->tooltip(i < VerdadApp::BibleSettings::kMaxInterlinearCompanions
                            ? tr("Default companion for parallel and interlinear views")
                            : tr("Default companion for parallel view"));
        defaultParallelChoices.push_back(choice);
        rowY += rowStep;
    }

    auto* interlinearHelp = new Fl_Box(
        labelX, rowY, groupW - (groupPadX * 2), 24,
        tr("Interlinear view uses the toolbar Bible and parallels 2 through 4."));
    interlinearHelp->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    rowY += rowStep;

    const auto& currentOptions = self->app_->optionDisplaySettings();
    ColorSettingControl defaultTagColorControl;
    defaultTagColorControl.color = currentOptions.defaultTagColor;
    defaultTagColorControl.options.title = tr("Default Tag Color");
    ColorSettingControl defaultHighlightControl;
    defaultHighlightControl.color = currentOptions.defaultTagHighlightColor;
    defaultHighlightControl.options.title = tr("Default Highlight Color");
    defaultHighlightControl.options.emptyChoiceLabel = tr("None");

    auto addColorRow = [&](const char* labelText, ColorSettingControl& control,
                           const char* tooltip) {
        auto* label = new Fl_Box(labelX, rowY, labelW, 24, labelText);
        label->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        control.swatch = new Fl_Box(fieldX, rowY + 2, 36, 20);
        auto* button = new Fl_Button(fieldX + 44, rowY, 90, 24, tr("Choose..."));
        button->callback(ColorSettingControl::onChoose, &control);
        button->tooltip(tooltip);
        control.name = new Fl_Box(fieldX + 142, rowY, 160, 24);
        control.name->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        control.sync();
        rowY += rowStep;
    };
    addColorRow(tr("Default tag color:"), defaultTagColorControl,
                tr("Marker color for tags whose color is set to Default"));
    addColorRow(tr("Default highlight:"), defaultHighlightControl,
                tr("Highlight color for tags whose color is set to Default"));
    auto* tagColorHelp = new Fl_Box(
        labelX, rowY, groupW - (groupPadX * 2), 24,
        tr("Tag defaults apply to every tag whose color is set to Default."));
    tagColorHelp->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);

    growAt(bibleTab, fieldX + 310, groupY + groupH - 6, 150, 4);
    bibleTab->end();

    Fl_Group* dictionariesTab =
        new Fl_Group(groupX, groupY, groupW, groupH, tr("Dictionaries"));
    dictionariesTab->begin();

    rowY = groupY + groupPadY;
    Fl_Box* greekDictLabel = new Fl_Box(labelX, rowY, labelW, 24, tr("Greek Strong's dict:"));
    greekDictLabel->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    Fl_Choice* greekDictChoice = new WrappingChoice(fieldX, rowY, fieldW, 24);
    bool hasGreekPreviewDictionaries = populateChoiceWithItems(
        greekDictChoice,
        greekDictionaryModules,
        self->app_->preferredPreviewDictionary('G'),
        tr("No Greek dictionaries installed"));
    rowY += rowStep;

    Fl_Box* hebrewDictLabel = new Fl_Box(labelX, rowY, labelW, 24, tr("Hebrew Strong's dict:"));
    hebrewDictLabel->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    Fl_Choice* hebrewDictChoice = new WrappingChoice(fieldX, rowY, fieldW, 24);
    bool hasHebrewPreviewDictionaries = populateChoiceWithItems(
        hebrewDictChoice,
        hebrewDictionaryModules,
        self->app_->preferredPreviewDictionary('H'),
        tr("No Hebrew dictionaries installed"));
    rowY += rowStep;

    struct LanguageRow {
        std::string languageCode;
        Fl_Choice* choice = nullptr;
        bool hasChoices = false;
    };
    std::vector<LanguageRow> languageRows;
    languageRows.reserve(languageCodes.size());

    for (const auto& code : languageCodes) {
        std::string labelText = languageDisplayName(code) + ":";
        auto* label = new Fl_Box(labelX, rowY, labelW, 24);
        label->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_CLIP);
        label->copy_label(labelText.c_str());
        label->copy_tooltip(tr("Dictionary for words in {language}",
                               {{"language", languageDisplayName(code)}}).c_str());

        auto* choice = new WrappingChoice(fieldX, rowY, fieldW, 24);
        std::vector<std::string> modules = self->app_->wordDictionaryModules(code);
        std::string emptyLabel = tr("No {language} dictionaries installed",
                                    {{"language", languageDisplayName(code)}});
        bool hasChoices = populateChoiceWithItems(
            choice,
            modules,
            self->app_->preferredWordDictionary(code),
            emptyLabel.c_str());

        languageRows.push_back(LanguageRow{code, choice, hasChoices});
        rowY += rowStep;
    }

    auto* offlineTranslationCheck = new Fl_Check_Button(
        labelX,
        rowY,
        groupW - (groupPadX * 2),
        24,
        tr("Show offline English translations on word hover"));
    offlineTranslationCheck->value(currentOfflineTranslation.enabled ? 1 : 0);
    rowY += rowStep;

    constexpr int dictionaryButtonW = 70;
    constexpr int dictionaryButtonGap = 8;
    Fl_Box* offlineDirectoryLabel =
        new Fl_Box(labelX, rowY, labelW, 24, tr("Dictionary folder:"));
    offlineDirectoryLabel->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    const int dictionaryInputW = fieldW - (dictionaryButtonW * 2) -
                                 (dictionaryButtonGap * 2);
    auto* offlineDirectoryInput =
        new Fl_Input(fieldX, rowY, dictionaryInputW, 24);
    offlineDirectoryInput->value(currentOfflineTranslationDirectory.c_str());
    auto* offlineBrowseButton = new Fl_Button(
        fieldX + dictionaryInputW + dictionaryButtonGap,
        rowY,
        dictionaryButtonW,
        24,
        tr("Browse"));
    auto* offlineRescanButton = new Fl_Button(
        fieldX + dictionaryInputW + dictionaryButtonGap + dictionaryButtonW +
            dictionaryButtonGap,
        rowY,
        dictionaryButtonW,
        24,
        tr("Rescan"));
    rowY += rowStep;

    auto* offlineDetectedBox = new Fl_Box(
        labelX, rowY, groupW - (groupPadX * 2), 24);
    offlineDetectedBox->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    rowY += rowStep;

    auto* offlineIssuesBox = new Fl_Box(
        labelX, rowY, groupW - (groupPadX * 2), (rowStep * 2) - 8);
    offlineIssuesBox->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);

    struct OfflineTranslationUiState {
        Fl_Input* directoryInput = nullptr;
        Fl_Box* detectedBox = nullptr;
        Fl_Box* issuesBox = nullptr;
        std::string defaultDirectory;
        WikDictManager manager;
    };
    OfflineTranslationUiState offlineTranslationUiState{
        offlineDirectoryInput,
        offlineDetectedBox,
        offlineIssuesBox,
        defaultOfflineTranslationDirectory,
        WikDictManager{}};
    WikDictScanReport initialOfflineReport =
        offlineTranslationUiState.manager.scan(
            currentOfflineTranslationDirectory);
    updateOfflineTranslationScanLabels(
        offlineDetectedBox, offlineIssuesBox, initialOfflineReport);

    offlineBrowseButton->callback(
        [](Fl_Widget*, void* data) {
            auto* state = static_cast<OfflineTranslationUiState*>(data);
            if (!state || !state->directoryInput) return;

            const std::string folder = file_dialogs::chooseFolder(
                tr("Choose Offline Dictionary Folder"), state->directoryInput->value());
            if (!folder.empty()) state->directoryInput->value(folder.c_str());
        },
        &offlineTranslationUiState);

    offlineRescanButton->callback(
        [](Fl_Widget*, void* data) {
            auto* state = static_cast<OfflineTranslationUiState*>(data);
            if (!state || !state->directoryInput) return;

            std::string directory = trimCopy(
                state->directoryInput->value()
                    ? state->directoryInput->value()
                    : "");
            if (directory.empty()) directory = state->defaultDirectory;
            WikDictScanReport report = state->manager.scan(directory);
            updateOfflineTranslationScanLabels(
                state->detectedBox, state->issuesBox, report);
        },
        &offlineTranslationUiState);

    growAt(dictionariesTab, fieldX + 200, groupY + groupH - 6, 100, 4);
    dictionariesTab->end();

    Fl_Group* searchTab =
        new Fl_Group(groupX, groupY, groupW, groupH, tr("Search"));
    searchTab->begin();

    rowY = groupY + groupPadY;
    auto* assistanceLabel = new Fl_Box(
        labelX, rowY, labelW, 24, tr("Default assistance:"));
    assistanceLabel->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    auto* assistanceChoice = new WrappingChoice(fieldX, rowY, 190, 24);
    assistanceChoice->add(tr("Exact"));
    assistanceChoice->add(tr("Spelling"));
    assistanceChoice->add(tr("Synonyms"));
    assistanceChoice->add(tr("Smart"));
    assistanceChoice->value(static_cast<int>(currentSearch.assistanceMode));
    rowY += rowStep;

    auto* resultSortLabel = new Fl_Box(
        labelX, rowY, labelW, 24, tr("Default result order:"));
    resultSortLabel->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    auto* resultSortChoice = new WrappingChoice(fieldX, rowY, 190, 24);
    resultSortChoice->add(tr("Relevance"));
    resultSortChoice->add(tr("Canonical"));
    resultSortChoice->add(tr("By module"));
    resultSortChoice->value(static_cast<int>(currentSearch.resultSort));
    rowY += rowStep;

    auto* semanticEnabledCheck = new Fl_Check_Button(
        labelX, rowY, groupW - (groupPadX * 2), 24,
        tr("Use semantic retrieval when a verified model pack and index are ready"));
    semanticEnabledCheck->value(currentSearch.semanticSearchEnabled ? 1 : 0);
    rowY += rowStep;

    SemanticSearchService* semanticService = self->app_->semanticSearch();
    std::string semanticStatus =
        tr("Model: Not installed. Enhanced BM25 and Bible topics remain active.");
    if (semanticService) semanticStatus = semanticModelText(*semanticService);
    auto* semanticStatusBox = new Fl_Box(
        labelX, rowY - 6, groupW - (groupPadX * 2), 36);
    semanticStatusBox->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
    semanticStatusBox->copy_label(semanticStatus.c_str());
    rowY += rowStep;

    SearchIndexer* searchIndexer = self->app_->searchIndexer();
    std::string generatedIndexStatus = tr("Semantic index status is being checked.");
    auto* generatedIndexStatusBox = new Fl_Box(
        labelX, rowY, groupW - (groupPadX * 2), 24);
    generatedIndexStatusBox->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    generatedIndexStatusBox->copy_label(generatedIndexStatus.c_str());
    rowY += rowStep;

    auto* referenceLabel = new Fl_Box(
        labelX, rowY, labelW, 24, tr("Reference Bibles:"));
    referenceLabel->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    auto* semanticReferenceBrowser = new Fl_Check_Browser(
        fieldX, rowY, fieldW, (rowStep * 4) - 8);
    semanticReferenceBrowser->tooltip(
        tr("Select at most one reference Bible for each language. Only selected languages build "
           "vector indexes."));

    struct SemanticReferenceRow {
        std::string language;
        std::string module;
    };
    std::vector<SemanticReferenceRow> semanticReferenceRows;
    semanticReferenceRows.reserve(bibleModules.size());
    for (const auto& module : bibleModules) {
        std::string language = lowerAsciiCopy(trimCopy(module.language));
        if (language.empty()) language = "und";
        std::string label = languageDisplayName(language) + " - " +
                            module_choice::formatLabel(module);
        if (searchIndexer) {
            const auto status = searchIndexer->semanticIndexStatus(
                language, module.name);
            switch (status.state) {
            case SearchIndexer::SemanticIndexBuildState::Ready:
                label += std::string(" [") + tr("ready") + "]";
                break;
            case SearchIndexer::SemanticIndexBuildState::Building:
                label += " [" + tr("building {percent}%",
                                   {{"percent", std::to_string(status.percent)}}) + "]";
                break;
            case SearchIndexer::SemanticIndexBuildState::Queued:
                label += std::string(" [") + tr("queued") + "]";
                break;
            case SearchIndexer::SemanticIndexBuildState::Incomplete:
                label += std::string(" [") + tr("incomplete") + "]";
                break;
            case SearchIndexer::SemanticIndexBuildState::Error:
                label += std::string(" [") + tr("error") + "]";
                break;
            case SearchIndexer::SemanticIndexBuildState::NotBuilt:
                break;
            }
        }
        auto selected = currentSearch.semanticReferenceModules.find(language);
        const bool checked = selected != currentSearch.semanticReferenceModules.end() &&
                             selected->second == module.name;
        semanticReferenceBrowser->add(label.c_str(), checked ? 1 : 0);
        semanticReferenceRows.push_back({language, module.name});
    }
    struct SemanticReferenceBrowserState {
        Fl_Check_Browser* browser = nullptr;
        const std::vector<SemanticReferenceRow>* rows = nullptr;
    };
    SemanticReferenceBrowserState semanticReferenceState{
        semanticReferenceBrowser, &semanticReferenceRows};
    semanticReferenceBrowser->when(FL_WHEN_CHANGED);
    semanticReferenceBrowser->callback(
        [](Fl_Widget*, void* data) {
            auto* state = static_cast<SemanticReferenceBrowserState*>(data);
            if (!state || !state->browser || !state->rows) return;
            const int changed = state->browser->value();
            if (changed <= 0 ||
                changed > static_cast<int>(state->rows->size()) ||
                !state->browser->checked(changed)) return;
            const std::string& language = (*state->rows)[changed - 1].language;
            for (size_t i = 0; i < state->rows->size(); ++i) {
                if (static_cast<int>(i) + 1 != changed &&
                    (*state->rows)[i].language == language) {
                    state->browser->checked(static_cast<int>(i) + 1, 0);
                }
            }
        },
        &semanticReferenceState);
    rowY += rowStep * 4;

    auto* semanticHelp = new Fl_Box(
        labelX, rowY, groupW - (groupPadX * 2), 54,
        tr("Without the optional pack, Smart search uses enhanced BM25 plus Nave/TSK. "
           "Upstream model files are not directly installable; create the verified ZIP "
           "with tools/semantic/build_linux_pack.py."));
    semanticHelp->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
    rowY += 60;

    auto* semanticDownloadButton = new Fl_Button(
        fieldX, rowY, 155, 26, tr("Model source..."));
    auto* semanticInstallButton = new Fl_Button(
        fieldX + 165, rowY, 135, 26, tr("Install from file..."));
    auto* semanticRemoveButton = new Fl_Button(
        fieldX + 310, rowY, 85, 26, tr("Remove"));
    if (!semanticService ||
        semanticService->packManager().state() == SemanticPackState::NotInstalled) {
        semanticRemoveButton->deactivate();
    }

    struct SemanticPackUiState {
        SemanticSearchService* service = nullptr;
        SearchIndexer* indexer = nullptr;
        Fl_Box* status = nullptr;
        Fl_Box* indexStatus = nullptr;
        Fl_Button* removeButton = nullptr;
        Fl_Check_Browser* references = nullptr;
        const std::vector<SemanticReferenceRow>* referenceRows = nullptr;
        Fl_Button* installButton = nullptr;
        Fl_Button* buildButton = nullptr;
        Fl_Button* cancelBuildButton = nullptr;
    };
    SemanticPackUiState semanticPackUiState;
    semanticPackUiState.service = semanticService;
    semanticPackUiState.indexer = searchIndexer;
    semanticPackUiState.status = semanticStatusBox;
    semanticPackUiState.indexStatus = generatedIndexStatusBox;
    semanticPackUiState.removeButton = semanticRemoveButton;
    semanticPackUiState.references = semanticReferenceBrowser;
    semanticPackUiState.referenceRows = &semanticReferenceRows;
    semanticPackUiState.installButton = semanticInstallButton;
    semanticDownloadButton->callback(
        [](Fl_Widget*, void*) {
            openExternalUrl(
                "https://huggingface.co/intfloat/multilingual-e5-small/tree/main/onnx");
        });
    semanticDownloadButton->tooltip(
        tr("Open the upstream model files. Verdad requires the ZIP produced by "
           "tools/semantic/build_linux_pack.py."));
    semanticInstallButton->callback(
        [](Fl_Widget*, void* data) {
            auto* state = static_cast<SemanticPackUiState*>(data);
            if (!state || !state->service) return;
            if (state->indexer && state->indexer->hasSemanticIndexWork()) {
                fl_message("%s", tr("Cancel the current semantic index build before replacing "
                                    "the model pack."));
                return;
            }
            const std::string packPath = file_dialogs::openFile(
                tr("Install Semantic Search Pack"), tr("Semantic pack\t*.zip"));
            if (packPath.empty()) return;

            std::string tempDir = makeUniqueTempDir("verdad-semantic-pack-");
            if (tempDir.empty() || !runUnzipArchive(packPath, tempDir)) {
                if (!tempDir.empty()) {
                    std::error_code cleanupError;
                    fs::remove_all(tempDir, cleanupError);
                }
                fl_alert("%s", tr("Unable to extract the semantic search pack."));
                return;
            }
            fs::path packRoot(tempDir);
            if (!fs::exists(packRoot / "manifest.conf")) {
                std::error_code ec;
                for (const auto& entry : fs::directory_iterator(packRoot, ec)) {
                    if (entry.is_directory(ec) &&
                        fs::exists(entry.path() / "manifest.conf", ec)) {
                        packRoot = entry.path();
                        break;
                    }
                }
            }
            std::string error;
            const bool installed = state->service->packManager().installFromDirectory(
                packRoot.string(), error);
            std::error_code cleanupError;
            fs::remove_all(tempDir, cleanupError);
            if (!installed) {
                fl_alert("%s", error.c_str());
                return;
            }
            if (!state->service->reloadInstalledPack(error)) {
                fl_alert(tr("The pack was verified, but its worker could not start:\n%s"),
                         error.c_str());
            }
            if (state->indexer) state->indexer->clearSemanticIndexBuildStatus();
            state->status->copy_label(semanticModelText(*state->service).c_str());
            state->status->redraw();
            const std::string indexMessage = topicIndexText(state->indexer) + " " +
                tr("Semantic indexes: {size}.",
                   {{"size", formatStorageSize(state->service->indexBytes())}});
            state->indexStatus->copy_label(indexMessage.c_str());
            state->indexStatus->redraw();
            state->removeButton->activate();
            if (state->buildButton && state->service->state() == SemanticPackState::Ready) {
                state->buildButton->activate();
            }
        },
        &semanticPackUiState);
    semanticRemoveButton->callback(
        [](Fl_Widget*, void* data) {
            auto* state = static_cast<SemanticPackUiState*>(data);
            if (!state || !state->service) return;
            if (state->indexer && state->indexer->hasSemanticIndexWork()) {
                fl_message("%s",
                           tr("Cancel the semantic index build before removing the model pack."));
                return;
            }
            if (fl_choice("%s", tr("Cancel"), tr("Remove"), nullptr,
                          tr("Remove the semantic model pack and generated indexes?")) != 1) return;
            std::string error;
            state->service->deactivatePack();
            if (!state->service->removeIndexes(error) ||
                !state->service->packManager().remove(error)) {
                fl_alert("%s", error.c_str());
                return;
            }
            if (state->indexer) state->indexer->clearSemanticIndexBuildStatus();
            state->status->copy_label(semanticModelText(*state->service).c_str());
            state->status->redraw();
            const std::string indexMessage =
                topicIndexText(state->indexer) + " " + tr("Semantic indexes: none.");
            state->indexStatus->copy_label(indexMessage.c_str());
            state->indexStatus->redraw();
            state->removeButton->deactivate();
            if (state->buildButton) state->buildButton->deactivate();
        },
        &semanticPackUiState);
    rowY += rowStep;

    auto* semanticBuildButton = new Fl_Button(
        fieldX, rowY, 155, 26, tr("Build indexes"));
    auto* semanticCancelBuildButton = new Fl_Button(
        fieldX + 165, rowY, 135, 26, tr("Cancel build"));
    semanticPackUiState.buildButton = semanticBuildButton;
    semanticPackUiState.cancelBuildButton = semanticCancelBuildButton;
    semanticCancelBuildButton->deactivate();
    if (!semanticService || semanticService->state() != SemanticPackState::Ready) {
        semanticBuildButton->deactivate();
    }
    semanticCancelBuildButton->callback(
        [](Fl_Widget*, void* data) {
            auto* state = static_cast<SemanticPackUiState*>(data);
            if (!state || !state->indexer) return;
            state->indexer->cancelSemanticIndexBuild();
            if (state->indexStatus) {
                state->indexStatus->copy_label(
                    tr("Semantic index: Cancelling; completed-book progress will be retained."));
                state->indexStatus->redraw();
            }
        },
        &semanticPackUiState);
    semanticBuildButton->callback(
        [](Fl_Widget*, void* data) {
            auto* state = static_cast<SemanticPackUiState*>(data);
            if (!state || !state->service || !state->indexer ||
                !state->references || !state->referenceRows ||
                state->indexer->hasSemanticIndexWork()) {
                return;
            }

            std::vector<SemanticReferenceRow> selected;
            std::unordered_map<std::string, std::string> references;
            for (size_t i = 0; i < state->referenceRows->size(); ++i) {
                if (state->references->checked(static_cast<int>(i) + 1)) {
                    const auto& row = (*state->referenceRows)[i];
                    selected.push_back(row);
                    references[row.language] = row.module;
                }
            }
            if (selected.empty()) {
                fl_alert("%s", tr("Select at least one reference Bible first."));
                return;
            }

            std::string error;
            if (!state->service->runtimeReady() &&
                !state->service->reloadInstalledPack(error)) {
                fl_alert(tr("The semantic worker is unavailable:\n%s"), error.c_str());
                return;
            }
            state->service->setReferenceModules(references);
            size_t queued = 0;
            for (const auto& selectedBible : selected) {
                if (state->indexer->queueSemanticIndex(
                        selectedBible.language, selectedBible.module)) {
                    ++queued;
                }
            }
            if (queued == 0) {
                state->indexStatus->copy_label(
                    tr("Semantic index: All selected reference Bibles are already ready."));
            } else {
                state->indexStatus->copy_label(
                    tr("Semantic index build queued. It will continue after Settings closes."));
            }
            state->indexStatus->redraw();
            state->buildButton->deactivate();
            state->cancelBuildButton->activate();
            state->removeButton->deactivate();
            if (state->installButton) state->installButton->deactivate();
        },
        &semanticPackUiState);

    auto refreshSemanticUi = [&]() {
        if (!semanticService || !searchIndexer) return;

        const SemanticPackState packState =
            semanticService->packManager().state();
        std::string modelMessage =
            tr("Model pack: {state}. {details}",
               {{"state", semanticPackStateLabel(packState)},
                {"details", semanticService->packManager().statusMessage()}});
        if (packState == SemanticPackState::Ready &&
            !semanticService->runtimeReady()) {
            modelMessage += " " + tr("Worker unavailable: {problem}",
                                     {{"problem", semanticService->statusMessage()}});
        }
        semanticStatusBox->copy_label(modelMessage.c_str());
        semanticStatusBox->redraw();

        size_t selectedCount = 0;
        size_t readyCount = 0;
        bool incomplete = false;
        bool queued = false;
        SearchIndexer::SemanticIndexBuildStatus active;
        SearchIndexer::SemanticIndexBuildStatus failed;
        std::string activeLanguage;
        std::string activeModule;
        int activePercent = 0;
        if (searchIndexer->activeSemanticIndexingTask(
                activeLanguage, activeModule, activePercent)) {
            active.state = SearchIndexer::SemanticIndexBuildState::Building;
            active.language = activeLanguage;
            active.moduleName = activeModule;
            active.percent = activePercent;
        }
        for (size_t i = 0; i < semanticReferenceRows.size(); ++i) {
            if (!semanticReferenceBrowser->checked(static_cast<int>(i) + 1)) {
                continue;
            }
            ++selectedCount;
            const auto status = searchIndexer->semanticIndexStatus(
                semanticReferenceRows[i].language,
                semanticReferenceRows[i].module);
            switch (status.state) {
            case SearchIndexer::SemanticIndexBuildState::Ready:
                ++readyCount;
                break;
            case SearchIndexer::SemanticIndexBuildState::Building:
                active = status;
                break;
            case SearchIndexer::SemanticIndexBuildState::Queued:
                queued = true;
                break;
            case SearchIndexer::SemanticIndexBuildState::Incomplete:
                incomplete = true;
                break;
            case SearchIndexer::SemanticIndexBuildState::Error:
                if (failed.error.empty()) failed = status;
                break;
            case SearchIndexer::SemanticIndexBuildState::NotBuilt:
                break;
            }
        }

        std::string indexMessage;
        const std::string stored = formatStorageSize(semanticService->indexBytes());
        const bool working = searchIndexer->hasSemanticIndexWork();
        const TextValues counts = {{"ready", std::to_string(readyCount)},
                                   {"all", std::to_string(selectedCount)},
                                   {"size", stored}};
        if (!active.moduleName.empty()) {
            indexMessage = tr("Semantic: Building {module}: {percent}% ({size} stored).",
                              {{"module", active.moduleName + "/" + active.language},
                               {"percent", std::to_string(active.percent)},
                               {"size", stored}});
        } else if (!failed.error.empty()) {
            std::string shortError = failed.error;
            if (shortError.size() > 60) shortError.resize(60);
            indexMessage = tr("Semantic: Error {module}: {problem}",
                              {{"module", failed.moduleName + "/" + failed.language},
                               {"problem", shortError}});
        } else if (working && selectedCount == 0) {
            indexMessage = tr("Semantic: Build queued ({size} stored).", counts);
        } else if (selectedCount == 0) {
            indexMessage = tr("Semantic: Not configured ({size} stored).", counts);
        } else if (readyCount == selectedCount) {
            if (selectedCount == 1) {
                for (size_t i = 0; i < semanticReferenceRows.size(); ++i) {
                    if (semanticReferenceBrowser->checked(static_cast<int>(i) + 1)) {
                        indexMessage = tr("Semantic: Ready {module} ({size}).",
                                          {{"module", semanticReferenceRows[i].module + "/" +
                                                          semanticReferenceRows[i].language},
                                           {"size", stored}});
                        break;
                    }
                }
            } else {
                indexMessage = tr("Semantic: Ready ({ready} of {all}, {size}).", counts);
            }
        } else if (queued) {
            indexMessage = tr("Semantic: Queued ({ready} of {all} ready).", counts);
        } else if (incomplete) {
            indexMessage = tr("Semantic: Incomplete ({ready} of {all} ready; {size} stored).",
                              counts);
        } else {
            indexMessage = tr("Semantic: Not ready ({ready} of {all}; {size} stored).", counts);
        }
        indexMessage = topicIndexText(searchIndexer) + " " + indexMessage;
        generatedIndexStatusBox->copy_label(indexMessage.c_str());
        generatedIndexStatusBox->redraw();

        const bool canBuild = packState == SemanticPackState::Ready &&
                              semanticService->runtimeReady() &&
                              selectedCount > 0 && readyCount < selectedCount &&
                              !working;
        if (canBuild) semanticBuildButton->activate();
        else semanticBuildButton->deactivate();
        if (working) semanticCancelBuildButton->activate();
        else semanticCancelBuildButton->deactivate();
        if (working) {
            semanticInstallButton->deactivate();
            semanticRemoveButton->deactivate();
        } else {
            semanticInstallButton->activate();
            if (packState == SemanticPackState::NotInstalled) {
                semanticRemoveButton->deactivate();
            } else {
                semanticRemoveButton->activate();
            }
        }
    };
    refreshSemanticUi();

    growAt(searchTab, fieldX + 400, semanticReferenceBrowser->y() + 20, 60, 20);
    searchTab->end();

    Fl_Group* editorTab =
        new Fl_Group(groupX, groupY, groupW, groupH, tr("Editor"));
    editorTab->begin();

    rowY = groupY + groupPadY;
    Fl_Box* indentLabel = new Fl_Box(labelX, rowY, labelW, 24, tr("Editor tab width:"));
    indentLabel->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    Fl_Spinner* indentSpinner = new Fl_Spinner(fieldX, rowY, spinnerW, 24);
    indentSpinner->minimum(1);
    indentSpinner->maximum(8);
    indentSpinner->step(1);
    indentSpinner->value(current.editorIndentWidth);
    rowY += rowStep;

    Fl_Box* editorLineHeightLabel =
        new Fl_Box(labelX, rowY, labelW, 24, tr("Studypad line height:"));
    editorLineHeightLabel->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    Fl_Spinner* editorLineHeightSpinner =
        new Fl_Spinner(fieldX, rowY, spinnerW, 24);
    editorLineHeightSpinner->minimum(1.0);
    editorLineHeightSpinner->maximum(2.0);
    editorLineHeightSpinner->step(0.05);
    editorLineHeightSpinner->value(current.editorLineHeight);

    growAt(editorTab, fieldX + 310, groupY + groupH - 6, 150, 4);
    editorTab->end();

    Fl_Group* dataTab =
        new Fl_Group(groupX, groupY, groupW, groupH, tr("Data"));
    dataTab->begin();

    rowY = groupY + groupPadY;
    Fl_Box* userDataDirLabel = new Fl_Box(labelX, rowY, labelW, 24, tr("User data folder:"));
    userDataDirLabel->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    constexpr int browseButtonW = 68;
    Fl_Input* userDataDirInput =
        new Fl_Input(fieldX, rowY, fieldW - browseButtonW - 8, 24);
    userDataDirInput->value(currentUserDataDir.c_str());
    Fl_Button* userDataBrowseButton =
        new Fl_Button(fieldX + fieldW - browseButtonW, rowY, browseButtonW, 24, tr("Browse"));

    growAt(dataTab, fieldX + 200, groupY + groupH - 6, 100, 4);
    dataTab->end();

    tabs->end();
    tabs->value(appearanceTab);
    tabs->resizable(appearanceTab);

    auto* buttons = new Fl_Group(tabsX, buttonsY, dialogW - (tabsX * 2), 28);
    Fl_Button* cancelBtn = new Fl_Button(dialogW - tabsX - 188, buttonsY, 90, 28, tr("Cancel"));
    Fl_Return_Button* applyBtn =
        new Fl_Return_Button(dialogW - tabsX - 90, buttonsY, 90, 28, tr("OK"));
    buttons->end();
    growAt(buttons, tabsX, buttonsY, 20, 28);
    dlg->resizable(tabs);
    dlg->size_range(dialogW, dialogH);

    struct DialogState {
        bool accepted = false;
    };
    auto* state = new DialogState();

    struct BrowseState {
        Fl_Input* input = nullptr;
    };
    auto* browseState = new BrowseState{userDataDirInput};

    cancelBtn->callback(
        [](Fl_Widget* w, void* data) {
            auto* st = static_cast<DialogState*>(data);
            st->accepted = false;
            if (w && w->window()) w->window()->hide();
        },
        state);

    applyBtn->callback(
        [](Fl_Widget* w, void* data) {
            auto* st = static_cast<DialogState*>(data);
            st->accepted = true;
            if (w && w->window()) w->window()->hide();
        },
        state);

    userDataBrowseButton->callback(
        [](Fl_Widget*, void* data) {
            auto* st = static_cast<BrowseState*>(data);
            if (!st || !st->input) return;

            const std::string folder = file_dialogs::chooseFolder(
                tr("Choose User Data Folder"), st->input->value());
            if (!folder.empty()) st->input->value(folder.c_str());
        },
        browseState);

    dlg->end();
    new WindowSizeKeeper(*dlg, *self->app_, "settings");
    ui_font::applyCurrentAppUiFont(dlg);
    fitButtons(*dlg);
    dlg->show();
    while (dlg->shown()) {
        Fl::wait(0.25);
        refreshSemanticUi();
    }

    if (!state->accepted && semanticService) {
        semanticService->setReferenceModules(currentSearch.semanticReferenceModules);
    }

    if (state->accepted) {
        VerdadApp::AppearanceSettings updated = current;
        VerdadApp::BibleSettings updatedBible = currentBible;
        VerdadApp::SearchSettings updatedSearch = currentSearch;
        VerdadApp::PreviewDictionarySettings updatedPreview = currentPreview;
        OfflineTranslationSettings updatedOfflineTranslation =
            currentOfflineTranslation;
        std::string requestedUserDataDir =
            trimCopy(userDataDirInput->value() ? userDataDirInput->value() : "");

        if (requestedUserDataDir.empty()) {
            fl_alert("%s", tr("Choose a user data folder."));
            delete browseState;
            delete state;
            delete dlg;
            return;
        }

        updated.language = languages[static_cast<size_t>(std::max(0, languageChoice->value()))];
        updated.themeMode =
            (themeChoice->value() == 1)
                ? VerdadApp::ThemeMode::Dark
                : VerdadApp::ThemeMode::Light;
        std::string appFontName = appFontChoice->selectedValue();
        if (!appFontName.empty()) {
            updated.appFontName = appFontName;
        }
        updated.appFontSize = static_cast<int>(appSizeSpinner->value());

        std::string textFontName = textFontChoice->selectedValue();
        if (!textFontName.empty()) {
            updated.textFontFamily = textFontName;
        }
        updated.textFontSize = static_cast<int>(textSizeSpinner->value());
        updated.textLineHeight = textLineHeightSpinner->value();
        updated.browserLineSpacing = static_cast<int>(browserSpacingSpinner->value());
        updated.hoverDelayMs = static_cast<int>(hoverDelaySpinner->value());
        updated.editorIndentWidth = static_cast<int>(indentSpinner->value());
        updated.editorLineHeight = editorLineHeightSpinner->value();

        updatedSearch.assistanceMode = static_cast<SearchAssistanceMode>(
            std::clamp(assistanceChoice->value(), 0, 3));
        updatedSearch.resultSort = static_cast<SearchResultSort>(
            std::clamp(resultSortChoice->value(), 0, 2));
        updatedSearch.semanticSearchEnabled = semanticEnabledCheck->value() != 0;
        updatedSearch.semanticReferenceModules.clear();
        for (size_t i = 0; i < semanticReferenceRows.size(); ++i) {
            if (semanticReferenceBrowser->checked(static_cast<int>(i) + 1)) {
                updatedSearch.semanticReferenceModules[
                    semanticReferenceRows[i].language] =
                    semanticReferenceRows[i].module;
            }
        }

        updatedBible.defaultParallelModules.clear();
        for (Fl_Choice* choice : defaultParallelChoices) {
            const int index = choice ? choice->value() : -1;
            if (index <= 0 ||
                index >= static_cast<int>(parallelChoiceModules.size())) {
                continue;
            }
            const std::string& module = parallelChoiceModules[index];
            if (std::find(updatedBible.defaultParallelModules.begin(),
                          updatedBible.defaultParallelModules.end(), module) ==
                updatedBible.defaultParallelModules.end()) {
                updatedBible.defaultParallelModules.push_back(module);
            }
        }

        const Fl_Menu_Item* greekDictItem = greekDictChoice->mvalue();
        if (hasGreekPreviewDictionaries && greekDictItem && greekDictItem->label()) {
            updatedPreview.greekModule = greekDictItem->label();
        }

        const Fl_Menu_Item* hebrewDictItem = hebrewDictChoice->mvalue();
        if (hasHebrewPreviewDictionaries && hebrewDictItem && hebrewDictItem->label()) {
            updatedPreview.hebrewModule = hebrewDictItem->label();
        }

        for (const auto& row : languageRows) {
            if (!row.hasChoices || !row.choice) continue;

            const Fl_Menu_Item* item = row.choice->mvalue();
            if (item && item->label()) {
                updatedPreview.languageModules[row.languageCode] = item->label();
            }
        }

        updatedOfflineTranslation.enabled =
            offlineTranslationCheck->value() != 0;
        std::string requestedOfflineDirectory = trimCopy(
            offlineDirectoryInput->value()
                ? offlineDirectoryInput->value()
                : "");
        if (requestedOfflineDirectory.empty() ||
            (currentOfflineTranslation.dictionaryDirectory.empty() &&
             pathsEqual(requestedOfflineDirectory,
                        currentOfflineTranslationDirectory))) {
            updatedOfflineTranslation.dictionaryDirectory.clear();
        } else {
            updatedOfflineTranslation.dictionaryDirectory =
                requestedOfflineDirectory;
        }

        if (!pathsEqual(requestedUserDataDir, currentUserDataDir)) {
            if (self->rightPane_ && !self->rightPane_->maybeSaveDocumentChanges()) {
                delete browseState;
                delete state;
                delete dlg;
                return;
            }

            VerdadApp::UserDataDirectoryMode dataMode =
                VerdadApp::UserDataDirectoryMode::CopyCurrentData;
            if (self->app_->userDataDirectoryHasData(requestedUserDataDir)) {
                int choice = fl_choice("%s", tr("Cancel"), tr("Use Existing"), tr("Replace"),
                                       tr("The selected folder already contains Verdad user data."));
                if (choice == 0) {
                    delete browseState;
                    delete state;
                    delete dlg;
                    return;
                }
                dataMode = (choice == 1)
                               ? VerdadApp::UserDataDirectoryMode::UseExisting
                               : VerdadApp::UserDataDirectoryMode::CopyCurrentData;
            }

            // A project can't be copied safely while work is added to it.
            if (self->translation_ && !self->translation_->close()) {
                delete browseState;
                delete state;
                delete dlg;
                return;
            }

            std::string oldUserDataDir = self->app_->getUserDataDir();
            std::string errorMessage;
            if (!self->app_->setUserDataDir(requestedUserDataDir,
                                            dataMode,
                                            errorMessage)) {
                fl_alert("%s", errorMessage.c_str());
                if (self->translation_) self->translation_->start();
                delete browseState;
                delete state;
                delete dlg;
                return;
            }

            if (self->rightPane_) {
                self->rightPane_->onUserDataDirectoryChanged(
                    oldUserDataDir,
                    self->app_->getUserDataDir());
            }
            if (self->translation_) self->translation_->start();
            self->refresh();
            self->resetUserDataMonitorSnapshot();
            self->showTransientStatus(tr("User data folder updated."), 3.0);
        }

        self->app_->setPreviewDictionarySettings(updatedPreview);
        self->app_->setOfflineTranslationSettings(updatedOfflineTranslation);
        self->app_->setBibleSettings(updatedBible);

        auto updatedOptions = self->app_->optionDisplaySettings();
        const std::string newTagColor =
            tag_colors::normalizeHex(defaultTagColorControl.color);
        const std::string newHighlightColor =
            tag_colors::normalizeHex(defaultHighlightControl.color);
        if (!newTagColor.empty() &&
            (newTagColor != updatedOptions.defaultTagColor ||
             newHighlightColor != updatedOptions.defaultTagHighlightColor)) {
            updatedOptions.defaultTagColor = newTagColor;
            updatedOptions.defaultTagHighlightColor = newHighlightColor;
            self->app_->setOptionDisplaySettings(updatedOptions);
            self->refreshTagDecorations();
        }
        self->app_->setSearchSettings(updatedSearch);
        self->app_->setAppearanceSettings(updated);
        self->app_->savePreferences();
    }

    delete browseState;
    delete state;
    delete dlg;
}

void MainWindow::onViewNewStudyTab(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<MainWindow*>(data);
    if (!self) return;
    self->duplicateActiveStudyTab();
}

void MainWindow::onViewCloseStudyTab(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<MainWindow*>(data);
    if (!self) return;
    self->closeActiveStudyTab();
}

void MainWindow::onHelpSearch(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<MainWindow*>(data);
    if (!self) return;
    self->showHelpWindow(kHelpFile);
}

void MainWindow::onHelpTranslation(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<MainWindow*>(data);
    if (!self) return;
    self->showHelpWindow(kTranslationGuideFile);
}

void MainWindow::selectHelpTopic(int index) {
    if (!searchHelpHtml_ ||
        index < 0 ||
        index >= static_cast<int>(searchHelpTopics_.size())) {
        return;
    }

    if (searchHelpTopicBrowser_ &&
        searchHelpTopicBrowser_->value() != index + 1) {
        searchHelpTopicBrowser_->value(index + 1);
    }
    searchHelpHtml_->scrollToAnchor(searchHelpTopics_[static_cast<size_t>(index)].first);
}

void MainWindow::onHelpTopicSelect(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<MainWindow*>(data);
    if (!self || !self->searchHelpTopicBrowser_) return;

    int line = self->searchHelpTopicBrowser_->value();
    if (line > 0) {
        self->selectHelpTopic(line - 1);
    }
}

void MainWindow::showHelpWindow(const std::string& file, const std::string& topic) {
    if (!searchHelpWindow_) {
        searchHelpWindow_ = new Fl_Double_Window(980, 680, tr("Help Topics"));
        searchHelpWindow_->begin();

        searchHelpTopicBrowser_ = new Fl_Hold_Browser(10, 10, 270, 626);
        searchHelpTopicBrowser_->box(FL_DOWN_BOX);
        searchHelpTopicBrowser_->callback(onHelpTopicSelect, this);

        searchHelpHtml_ = new HtmlWidget(286, 10, 684, 626);
        std::string cssFile = app_->getDataDir() + "/master.css";
        std::ifstream cssStream(cssFile);
        if (cssStream.is_open()) {
            std::string css((std::istreambuf_iterator<char>(cssStream)),
                            std::istreambuf_iterator<char>());
            searchHelpHtml_->setMasterCSS(css);
        }
        searchHelpHtml_->setStyleOverrideCss(lastAppliedTextCss_);
        searchHelpHtml_->setLinkCallback(
            [this](const std::string& url) {
                // "#topic" in the same file, or "file#topic" in another one.
                const auto hash = url.find('#');
                const std::string target = url.substr(0, hash);
                const std::string anchor =
                    hash == std::string::npos ? "" : url.substr(hash + 1);
                if (target == kHelpFile || target == kTranslationGuideFile) {
                    showHelpWindow(target, anchor);
                } else if (target.empty() && searchHelpHtml_) {
                    searchHelpHtml_->scrollToAnchor(anchor);
                }
            });

        auto* closeBtn = new Fl_Return_Button(880, 646, 90, 24, tr("Close"));
        closeBtn->callback(
            [](Fl_Widget* w, void* /*data*/) {
                if (w && w->window()) w->window()->hide();
            },
            nullptr);

        searchHelpWindow_->callback(
            [](Fl_Widget* w, void* /*data*/) {
                if (w) w->hide();
            },
            nullptr);
        searchHelpWindow_->resizable(searchHelpHtml_);
        searchHelpWindow_->end();
        searchHelpWindow_->size_range(600, 300);
        new WindowSizeKeeper(*searchHelpWindow_, *app_, "help");
    }

    searchHelpDocumentHtml_ = readHelpPage(app_->getDataDir(), file);
    searchHelpTopics_ = parseHelpTopics(searchHelpDocumentHtml_);

    if (searchHelpTopicBrowser_) {
        searchHelpTopicBrowser_->clear();
        for (const auto& topic : searchHelpTopics_) {
            searchHelpTopicBrowser_->add(topic.second.c_str());
        }
    }
    if (searchHelpHtml_) {
        searchHelpHtml_->setHtml(searchHelpDocumentHtml_);
    }
    searchHelpWindow_->copy_label(file == kTranslationGuideFile ? tr("Translation Guide")
                                                                : tr("Help Topics"));
    if (appearanceApplied_ && searchHelpWindow_) {
        Fl_Font boldFont = app_ ? app_->boldFltkFont(lastAppliedAppFont_)
                                : lastAppliedAppFont_;
        ui_font::applyUiFontRecursively(searchHelpWindow_,
                                        lastAppliedAppFont_,
                                        boldFont,
                                        lastAppliedAppFontSize_);
        if (searchHelpHtml_) searchHelpHtml_->setStyleOverrideCss(lastAppliedTextCss_);
    }

    const auto wanted = std::find_if(searchHelpTopics_.begin(), searchHelpTopics_.end(),
                                     [&](const auto& item) { return item.first == topic; });
    if (wanted != searchHelpTopics_.end()) {
        selectHelpTopic(static_cast<int>(wanted - searchHelpTopics_.begin()));
    } else if (searchHelpHtml_) {
        searchHelpHtml_->setScrollY(0);
    }

    searchHelpWindow_->show();
    searchHelpWindow_->take_focus();
}

void MainWindow::onHelpAbout(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<MainWindow*>(data);
    if (!self) return;

    constexpr int kDialogW = 420;
    constexpr int kDialogH = 446;
    constexpr int kIconSize = 192;

    Fl_Double_Window dialog(kDialogW, kDialogH, tr("About Verdad"));
    dialog.set_modal();
    dialog.begin();

    Fl_Box iconBox((kDialogW - kIconSize) / 2, 18, kIconSize, kIconSize);
    iconBox.box(FL_NO_BOX);

    std::unique_ptr<Fl_PNG_Image> aboutIcon;
    std::string aboutIconPath;
    if (self->app_) {
        aboutIconPath = self->app_->getDataDir() + "/verdad_icon.png";
        aboutIcon = std::make_unique<Fl_PNG_Image>(aboutIconPath.c_str());
        if (aboutIcon && aboutIcon->w() > 0 && aboutIcon->h() > 0) {
            iconBox.image(aboutIcon.get());
        }
    }

    Fl_Box titleBox(20, 220, kDialogW - 40, 30, tr("Verdad Bible Study"));
    titleBox.box(FL_NO_BOX);
    titleBox.align(FL_ALIGN_CENTER | FL_ALIGN_INSIDE);
    titleBox.labelsize(24);

    const std::string versionLabel =
        tr("Version {number}", {{"number", build_config::kVersion}});
    Fl_Box versionBox(20, 252, kDialogW - 40, 22, versionLabel.c_str());
    versionBox.box(FL_NO_BOX);
    versionBox.align(FL_ALIGN_CENTER | FL_ALIGN_INSIDE);
    versionBox.labelsize(14);

    Fl_Box detailsBox(
        44, 286, kDialogW - 88, 68,
        tr("A Bible study application using:\n"
           "FLTK for the user interface\n"
           "litehtml for XHTML rendering\n"
           "SWORD library for Bible modules"));
    detailsBox.box(FL_NO_BOX);
    detailsBox.align(FL_ALIGN_CENTER | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
    detailsBox.labelsize(14);

    Fl_Button projectLinkButton(44, 360, kDialogW - 88, 24, kVerdadProjectUrl);
    projectLinkButton.box(FL_NO_BOX);
    projectLinkButton.down_box(FL_NO_BOX);
    projectLinkButton.clear_visible_focus();
    projectLinkButton.align(FL_ALIGN_CENTER | FL_ALIGN_INSIDE);
    projectLinkButton.labelcolor(self->app_ ? self->app_->themePalette().link
                                            : fl_rgb_color(0, 102, 204));
    projectLinkButton.tooltip(tr("Open the Verdad GitHub project page."));
    projectLinkButton.callback(
        [](Fl_Widget* /*w*/, void* /*data*/) {
            if (!openExternalUrl(kVerdadProjectUrl)) {
                fl_alert(tr("Failed to open:\n%s"), kVerdadProjectUrl);
            }
        },
        nullptr);

    Fl_Return_Button closeButton((kDialogW - 96) / 2, 394, 96, 28, tr("Close"));
    auto hideDialog = [](Fl_Widget* /*w*/, void* data) {
        auto* win = static_cast<Fl_Window*>(data);
        if (win) win->hide();
    };
    closeButton.callback(hideDialog, &dialog);
    dialog.callback(hideDialog, &dialog);

    dialog.end();

    if (self->appearanceApplied_) {
        Fl_Font appFont = self->lastAppliedAppFont_;
        Fl_Font boldFont = self->app_ ? self->app_->boldFltkFont(appFont) : appFont;
        ui_font::applyUiFontRecursively(
            &dialog, appFont, boldFont, self->lastAppliedAppFontSize_);
        titleBox.labelfont(boldFont);
        titleBox.labelsize(std::max(24, self->lastAppliedAppFontSize_ + 10));
        versionBox.labelsize(std::max(14, self->lastAppliedAppFontSize_));
        detailsBox.labelsize(std::max(14, self->lastAppliedAppFontSize_));
        projectLinkButton.labelsize(std::max(13, self->lastAppliedAppFontSize_));
    } else {
        titleBox.labelfont(FL_HELVETICA_BOLD);
        projectLinkButton.labelsize(13);
    }

    dialog.show();
    closeButton.take_focus();
    while (dialog.shown()) {
        Fl::wait();
    }
}

} // namespace verdad
