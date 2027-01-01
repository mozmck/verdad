#include "app/VerdadApp.h"
#include "project/ProjectFolder.h"
#include "app/PlatformPaths.h"
#include "app/PerfTrace.h"
#include "app/Translations.h"
#include "import/ImportedModuleManager.h"
#include "reading/ReadingPlanManager.h"
#include "sword/ModuleCatalog.h"
#include "sword/SwordManager.h"
#include "search/SearchIndexer.h"
#include "search/SemanticSearch.h"
#include "tags/TagManager.h"
#include "ui/MainWindow.h"
#include "ui/TagColors.h"
#include "ui/BiblePane.h"
#include "ui/LabelFit.h"
#include "ui/LeftPane.h"
#include "ui/WheelSpeed.h"
#if defined(__APPLE__)
#include "ui/MacMouseTracking.h"
#endif

#include <FL/Fl.H>
#include <FL/Fl_File_Icon.H>
#include <FL/Fl_Tooltip.H>
#include <FL/fl_ask.H>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <iomanip>
#include <set>
#include <sstream>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#else
#include <unistd.h>
#include <pwd.h>
#endif

namespace verdad {
namespace {

namespace fs = std::filesystem;
using PreferenceMap = std::unordered_map<std::string, std::string>;

constexpr char kWindowSizePrefix[] = "window_size_";
constexpr size_t kMaxRecentModules = 6;
/// In the order of the enum RecentModules.
constexpr const char* kRecentModulesKeys[] = {"recent_bibles", "recent_commentaries",
                                              "recent_dictionaries", "recent_general_books"};

std::string joinPath(const std::string& base, const std::string& leaf) {
    return (fs::path(base) / leaf).string();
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

bool ensureDirectoryExists(const std::string& path) {
    if (path.empty()) return false;

    std::error_code ec;
    fs::create_directories(fs::path(path), ec);
    if (ec) return false;
    return fs::is_directory(fs::path(path), ec) && !ec;
}

/// The translated text with the path in it, and what the system said about it.
std::string failure(const char* text, const fs::path& path, const std::error_code& ec = {}) {
    std::string out = tr(text, {{"path", path.string()}});
    if (ec) out += ": " + ec.message();
    return out;
}

bool copyBinaryFileReplacing(const fs::path& fromPath,
                             const fs::path& toPath,
                             std::string& errorMessage) {
    std::error_code ec;
    if (!fs::exists(fromPath, ec) || ec) {
        ec.clear();
        fs::remove(toPath, ec);
        if (ec) {
            errorMessage = failure(trLater("Failed to remove {path}"), toPath, ec);
            return false;
        }
        return true;
    }
    if (!ensureDirectoryExists(toPath.parent_path().string())) {
        errorMessage = failure(trLater("Failed to prepare {path}"), toPath.parent_path());
        return false;
    }
    fs::copy_file(fromPath, toPath, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        errorMessage = tr("Failed to copy {from} to {to}: {problem}",
                          {{"from", fromPath.string()},
                           {"to", toPath.string()},
                           {"problem", ec.message()}});
        return false;
    }
    return true;
}

bool copyDirectoryReplacing(const fs::path& fromPath,
                            const fs::path& toPath,
                            std::string& errorMessage) {
    std::error_code ec;
    if (!fs::exists(fromPath, ec) || ec) {
        ec.clear();
        fs::remove_all(toPath, ec);
        if (ec) {
            errorMessage = failure(trLater("Failed to clear {path}"), toPath, ec);
            return false;
        }
        if (!ensureDirectoryExists(toPath.string())) {
            errorMessage = failure(trLater("Failed to prepare {path}"), toPath);
            return false;
        }
        return true;
    }

    fs::remove_all(toPath, ec);
    if (ec) {
        errorMessage = failure(trLater("Failed to clear {path}"), toPath, ec);
        return false;
    }

    fs::copy(fromPath,
             toPath,
             fs::copy_options::recursive | fs::copy_options::overwrite_existing,
             ec);
    if (ec) {
        errorMessage = tr("Failed to copy {from} to {to}: {problem}",
                          {{"from", fromPath.string()},
                           {"to", toPath.string()},
                           {"problem", ec.message()}});
        return false;
    }
    return true;
}

bool copyUserDataDirectory(const std::string& fromDirectory,
                           const std::string& toDirectory,
                           std::string& errorMessage) {
    fs::path from(fromDirectory);
    fs::path to(toDirectory);

    if (!ensureDirectoryExists(to.string())) {
        errorMessage = failure(trLater("Failed to prepare {path}"), to);
        return false;
    }

    if (!copyBinaryFileReplacing(from / "tags.db", to / "tags.db", errorMessage)) {
        return false;
    }
    if (!copyBinaryFileReplacing(from / "reading_plans.db",
                                 to / "reading_plans.db",
                                 errorMessage)) {
        return false;
    }
    if (!copyDirectoryReplacing(from / "studypad", to / "studypad", errorMessage)) {
        return false;
    }

    // Translation projects can hold years of work, so never replace one.
    return ProjectFolder::copyAll(from / "translations", to / "translations", errorMessage);
}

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

std::string lowerCopy(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) {
                       return static_cast<char>(std::tolower(c));
                   });
    return text;
}

int parseIntOr(const std::string& text, int fallback) {
    try {
        if (text.empty()) return fallback;
        return std::stoi(text);
    } catch (...) {
        return fallback;
    }
}

bool parseBoolOr(const std::string& text, bool fallback) {
    std::string v = trimCopy(text);
    std::transform(v.begin(), v.end(), v.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (v == "1" || v == "true" || v == "yes" || v == "on") return true;
    if (v == "0" || v == "false" || v == "no" || v == "off") return false;
    return fallback;
}

std::vector<std::string> splitCsv(const std::string& text) {
    std::vector<std::string> out;
    std::stringstream ss(text);
    std::string item;
    while (std::getline(ss, item, ',')) {
        item = trimCopy(item);
        if (!item.empty()) out.push_back(item);
    }
    return out;
}

std::string joinCsv(const std::vector<std::string>& items) {
    std::ostringstream out;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i) out << ',';
        out << items[i];
    }
    return out.str();
}

std::string normalizeAppFontName(const std::string& name) {
    std::string n = trimCopy(name);
    // Migrate legacy FLTK alias names to actual system font names
    if (n.empty() || n == "Helvetica") return "Sans";
    if (n == "Times") return "Serif";
    if (n == "Courier") return "Monospace";
    return n;
}

int clampFontSize(int size) {
    return std::clamp(size, 8, 36);
}

int clampHoverDelayMs(int ms) {
    return std::clamp(ms, 100, 5000);
}

int clampModuleManagerTimeoutMillis(int ms) {
    return std::clamp(ms, 10000, 900000);
}

int clampBrowserLineSpacing(int pixels) {
    return std::clamp(pixels, 0, 16);
}

int clampEditorIndentWidth(int width) {
    return std::clamp(width, 1, 8);
}

double parseDoubleOr(const std::string& text, double fallback) {
    try {
        if (text.empty()) return fallback;
        return std::stod(text);
    } catch (...) {
        return fallback;
    }
}

double clampLineHeight(double value) {
    return std::clamp(value, 1.0, 2.0);
}

std::string formatPreferenceDouble(double value) {
    std::ostringstream out;
    out << std::fixed << std::setprecision(2) << value;
    return out.str();
}

std::string normalizePreviewDictionaryModule(const std::string& moduleName,
                                             const char* fallback) {
    std::string name = trimCopy(moduleName);
    if (!name.empty()) return name;
    return fallback ? std::string(fallback) : std::string();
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

bool containsNoCase(const std::string& haystack, const std::string& needle) {
    if (needle.empty()) return true;
    if (needle.size() > haystack.size()) return false;

    for (size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
        bool match = true;
        for (size_t j = 0; j < needle.size(); ++j) {
            if (std::tolower(static_cast<unsigned char>(haystack[i + j])) !=
                std::tolower(static_cast<unsigned char>(needle[j]))) {
                match = false;
                break;
            }
        }
        if (match) return true;
    }
    return false;
}

/// Whether a dictionary belongs to Greek or Hebrew study, so that its keys are not
/// words to look up. This also covers glossaries and lists of morphology codes.
bool isStrongsKeyedDictionary(const ModuleInfo& mod) {
    if (mod.isGreekLexicon || mod.isHebrewLexicon) return true;

    return containsNoCase(mod.name, "Greek") ||
           containsNoCase(mod.description, "Greek") ||
           containsNoCase(mod.name, "Hebrew") ||
           containsNoCase(mod.description, "Hebrew") ||
           containsNoCase(mod.name, "Strong") ||
           containsNoCase(mod.description, "Strong's");
}

bool hasDictionaryModuleName(const std::vector<ModuleInfo>& modules,
                             const std::string& moduleName) {
    if (moduleName.empty()) return false;
    for (const auto& mod : modules) {
        if (mod.name == moduleName) return true;
    }
    return false;
}

std::string escapeCssString(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (char c : text) {
        if (c == '"' || c == '\\') out.push_back('\\');
        out.push_back(c);
    }
    return out;
}

const char* themeModeToken(VerdadApp::ThemeMode mode) {
    switch (mode) {
    case VerdadApp::ThemeMode::Dark:
        return "dark";
    case VerdadApp::ThemeMode::Light:
    default:
        return "light";
    }
}

VerdadApp::ThemeMode themeModeFromToken(const std::string& text,
                                        VerdadApp::ThemeMode fallback) {
    std::string token = trimCopy(text);
    std::transform(token.begin(), token.end(), token.begin(),
                   [](unsigned char c) {
                       return static_cast<char>(std::tolower(c));
                   });
    if (token == "dark") return VerdadApp::ThemeMode::Dark;
    if (token == "light") return VerdadApp::ThemeMode::Light;
    return fallback;
}

const char* searchAssistanceModeToken(SearchAssistanceMode mode) {
    switch (mode) {
    case SearchAssistanceMode::Exact:
        return "exact";
    case SearchAssistanceMode::Spelling:
        return "spelling";
    case SearchAssistanceMode::Synonyms:
        return "synonyms";
    case SearchAssistanceMode::Smart:
    default:
        return "smart";
    }
}

SearchAssistanceMode searchAssistanceModeFromToken(
    const std::string& text,
    SearchAssistanceMode fallback) {
    std::string token = trimCopy(text);
    std::transform(token.begin(), token.end(), token.begin(),
                   [](unsigned char c) {
                       return static_cast<char>(std::tolower(c));
                   });
    if (token == "exact" || token == "none") return SearchAssistanceMode::Exact;
    if (token == "spelling" || token == "spell") return SearchAssistanceMode::Spelling;
    if (token == "synonyms" || token == "synonym") return SearchAssistanceMode::Synonyms;
    if (token == "smart" || token == "smarter") return SearchAssistanceMode::Smart;
    return fallback;
}

const char* searchResultSortToken(SearchResultSort sort) {
    switch (sort) {
    case SearchResultSort::Canonical: return "canonical";
    case SearchResultSort::Module: return "module";
    case SearchResultSort::Relevance:
    default: return "relevance";
    }
}

SearchResultSort searchResultSortFromToken(const std::string& text,
                                           SearchResultSort fallback) {
    const std::string token = lowerCopy(trimCopy(text));
    if (token == "relevance") return SearchResultSort::Relevance;
    if (token == "canonical") return SearchResultSort::Canonical;
    if (token == "module" || token == "by_module") return SearchResultSort::Module;
    return fallback;
}

VerdadApp::ThemePalette makeThemePalette(VerdadApp::ThemeMode mode) {
    VerdadApp::ThemePalette palette;
    palette.mode = mode;
    if (mode == VerdadApp::ThemeMode::Dark) {
        palette.appBackground = fl_rgb_color(0x20, 0x23, 0x27);
        palette.panelBackground = fl_rgb_color(0x2a, 0x30, 0x38);
        palette.contentBackground = fl_rgb_color(0x2a, 0x30, 0x38);
        palette.foreground = fl_rgb_color(0xe6, 0xe9, 0xee);  //FL_WHITE; //
        palette.mutedForeground = fl_rgb_color(0xb0, 0xb8, 0xc2);
        palette.subtleForeground = fl_rgb_color(0x87, 0x92, 0xa0);
        palette.border = fl_rgb_color(0x46, 0x50, 0x5d);
        palette.selectionBackground = fl_rgb_color(0x3d, 0x6d, 0xa3);
        palette.inactiveSelectionBackground = fl_rgb_color(0x3a, 0x46, 0x54);
        palette.accent = fl_rgb_color(0x8f, 0xc2, 0xff);
        palette.accentHover = fl_rgb_color(0xb1, 0xd4, 0xff);
        palette.link = fl_rgb_color(0x86, 0xb7, 0xff);
        palette.linkHover = fl_rgb_color(0xb1, 0xd4, 0xff);
        palette.wordsOfJesus = fl_rgb_color(0xff, 0x8e, 0x7d);
        palette.success = fl_rgb_color(0x7f, 0xd4, 0x8e);
        palette.successBackground = fl_rgb_color(0x23, 0x3a, 0x2b);
        palette.warning = fl_rgb_color(0xe7, 0xc7, 0x6d);
        palette.warningBackground = fl_rgb_color(0x45, 0x38, 0x14);
        palette.danger = fl_rgb_color(0xff, 0x9b, 0x7a);
        palette.dangerBackground = fl_rgb_color(0x47, 0x2c, 0x25);
        palette.tagBackground = fl_rgb_color(0x2c, 0x41, 0x58);
        palette.tagBorder = fl_rgb_color(0x41, 0x61, 0x7e);
        palette.tagHoverBackground = fl_rgb_color(0x35, 0x50, 0x6b);
        palette.codeBackground = fl_rgb_color(0x24, 0x2b, 0x33);
        palette.highlightBackground = fl_rgb_color(0x69, 0x5a, 0x14);
        palette.highlightText = fl_rgb_color(0xff, 0xf7, 0xd6);
        palette.editorRule = fl_rgb_color(0x7a, 0x86, 0x94);
        palette.calendarCurrentMonthBackground = fl_rgb_color(0x22, 0x27, 0x2e);
        palette.calendarOtherMonthBackground = fl_rgb_color(0x1b, 0x20, 0x26);
        palette.calendarHeaderText = fl_rgb_color(0xa8, 0xb2, 0xbf);
        palette.calendarOtherMonthText = fl_rgb_color(0x66, 0x70, 0x7d);
        palette.calendarGrid = fl_rgb_color(0x40, 0x48, 0x55);
        palette.calendarTodayOutline = fl_rgb_color(0x74, 0xa7, 0xff);
        palette.calendarRangeOutline = fl_rgb_color(0x4d, 0x83, 0xc7);
        palette.calendarSelectedOutline = fl_rgb_color(0xb8, 0xd6, 0xff);
    }
    return palette;
}

void unpackColor(Fl_Color color, uchar& red, uchar& green, uchar& blue) {
    Fl::get_color(color, red, green, blue);
}

std::string cssHex(Fl_Color color) {
    uchar red = 0;
    uchar green = 0;
    uchar blue = 0;
    unpackColor(color, red, green, blue);

    std::ostringstream out;
    out << '#'
        << std::hex << std::setfill('0')
        << std::setw(2) << static_cast<int>(red)
        << std::setw(2) << static_cast<int>(green)
        << std::setw(2) << static_cast<int>(blue);
    return out.str();
}

bool readPreferencesFile(const std::string& prefFile, PreferenceMap& prefsOut) {
    std::ifstream file(prefFile);
    if (!file.is_open()) return false;

    prefsOut.clear();
    std::string line;
    while (std::getline(file, line)) {
        if (line.empty() || line[0] == '#') continue;

        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;

        std::string key = trimCopy(line.substr(0, eq));
        std::string value = line.substr(eq + 1);
        prefsOut[key] = value;
    }
    return true;
}

bool directoryExists(const std::string& path) {
    if (path.empty()) return false;
    std::error_code ec;
    return std::filesystem::is_directory(path, ec);
}

std::vector<std::string> candidateDataDirs() {
    std::vector<std::string> dirs;

    std::string exeDir = executableDir();
    if (!exeDir.empty()) {
        namespace fs = std::filesystem;
        fs::path dir(exeDir);
#if defined(__APPLE__)
        // Inside .app bundle: Contents/MacOS/../Resources
        dirs.push_back((dir.parent_path() / "Resources").string());
#endif
        // Build tree or portable install
        dirs.push_back((dir / "data").string());
        // FHS-like install
        dirs.push_back((dir.parent_path() / "share" / "verdad").string());
    }

#if defined(__APPLE__)
    dirs.push_back("/usr/local/share/verdad");
    dirs.push_back("/opt/homebrew/share/verdad");
#elif !defined(_WIN32)
    dirs.push_back("/usr/local/share/verdad");
    dirs.push_back("/usr/share/verdad");
#endif
    dirs.push_back("./data");
    return dirs;
}

const char* rightPaneTabToken(MainWindow::RightPaneTab tab) {
    switch (tab) {
    case MainWindow::RightPaneTab::Commentary:
        return "commentary";
    case MainWindow::RightPaneTab::GeneralBooks:
        return "general_books";
    case MainWindow::RightPaneTab::DevotionsPlans:
        return "daily";
    case MainWindow::RightPaneTab::Documents:
        return "documents";
    case MainWindow::RightPaneTab::Review:
        return "review";
    }
    return "commentary";
}

MainWindow::RightPaneTab rightPaneTabFromToken(const std::string& text) {
    const std::string token = trimCopy(text);
    if (token == "general_books") return MainWindow::RightPaneTab::GeneralBooks;
    if (token == "daily") return MainWindow::RightPaneTab::DevotionsPlans;
    if (token == "documents") return MainWindow::RightPaneTab::Documents;
    if (token == "review") return MainWindow::RightPaneTab::Review;
    return MainWindow::RightPaneTab::Commentary;
}

MainWindow::SessionState sessionStateFromPreferences(const PreferenceMap& prefs) {
    auto lookup = [&](const std::string& key) -> std::string {
        auto it = prefs.find(key);
        return it != prefs.end() ? it->second : std::string();
    };

    MainWindow::SessionState state;
    state.windowX = parseIntOr(lookup("window_x"), -1);
    state.windowY = parseIntOr(lookup("window_y"), -1);
    state.windowW = parseIntOr(lookup("window_w"), 1200);
    state.windowH = parseIntOr(lookup("window_h"), 800);
    state.leftPaneWidth = parseIntOr(lookup("left_pane_w"), 300);
    state.leftPanePreviewHeight = parseIntOr(lookup("left_pane_preview_h"), 150);
    state.dictionaryPaneHeight = parseIntOr(lookup("dictionary_pane_h"), 0);
    state.activeStudyTab = parseIntOr(lookup("active_study_tab"), 0);
    state.rightPaneTab = rightPaneTabFromToken(lookup("rightpane_tab"));
    state.generalBookModule = lookup("general_book_module");
    state.generalBookKey = lookup("general_book_key");
    state.documentPath = lookup("document_path");
    state.dailyWorkspace.tabActive =
        (state.rightPaneTab == MainWindow::RightPaneTab::DevotionsPlans);
    state.dailyWorkspace.mode = DailyWorkspaceMode::Devotionals;
    state.dailyWorkspace.devotionalModule = lookup("daily_workspace_devotional_module");
    state.dailyWorkspace.readingPlanSource =
        dailyReadingPlanSourceFromToken(trimCopy(lookup("daily_workspace_plan_source")));
    state.dailyWorkspace.readingPlanId =
        parseIntOr(lookup("daily_workspace_plan_id"), 0);
    state.dailyWorkspace.swordReadingPlanModule =
        lookup("daily_workspace_sword_plan_module");

    std::string firstLegacyGeneralBookModule;
    std::string firstLegacyGeneralBookKey;
    int firstLegacyDictionaryPaneHeight = 0;

    int tabCount = std::max(0, parseIntOr(lookup("study_tab_count"), 0));
    tabCount = std::min(tabCount, 64);
    for (int i = 0; i < tabCount; ++i) {
        std::string pfx = "study_tab_" + std::to_string(i) + "_";
        MainWindow::StudyTabState tab;
        auto lookup = [&](const std::string& key) -> std::string {
            auto it = prefs.find(pfx + key);
            return it != prefs.end() ? it->second : std::string();
        };

        tab.module = lookup("module");
        tab.book = lookup("book");
        tab.chapter = parseIntOr(lookup("chapter"), 1);
        tab.verse = parseIntOr(lookup("verse"), 1);
        tab.paragraphMode = parseBoolOr(lookup("paragraph_mode"), false);
        tab.parallelMode = parseBoolOr(lookup("parallel_mode"), false);
        tab.interlinearMode = parseBoolOr(lookup("interlinear_mode"), false);
        if (tab.interlinearMode) tab.parallelMode = false;
        tab.parallelModules = splitCsv(lookup("parallel_modules"));
        tab.biblePaneWidth = parseIntOr(lookup("bible_pane_w"), 0);
        tab.bibleScrollY = parseIntOr(lookup("bible_scroll_y"), -1);
        tab.commentaryModule = lookup("commentary_module");
        tab.commentaryReference = lookup("commentary_ref");
        tab.commentaryScrollY = parseIntOr(lookup("commentary_scroll_y"), -1);
        tab.dictionaryModule = lookup("dictionary_module");
        tab.dictionaryKey = lookup("dictionary_key");
        int historyCount = std::clamp(parseIntOr(lookup("history_count"), 0), 0, 100);
        for (int h = 0; h < historyCount; ++h) {
            MainWindow::StudyHistoryEntry entry;
            entry.module = lookup("history_" + std::to_string(h) + "_module");
            entry.reference = lookup("history_" + std::to_string(h) + "_ref");
            if (!trimCopy(entry.reference).empty()) {
                tab.history.push_back(std::move(entry));
            }
        }
        tab.historyIndex = parseIntOr(lookup("history_index"),
                                      tab.history.empty()
                                          ? -1
                                          : static_cast<int>(tab.history.size()) - 1);
        int legacyDictionaryPaneHeight = parseIntOr(lookup("dictionary_pane_h"), 0);
        std::string legacyGeneralBookModule = lookup("general_book_module");
        std::string legacyGeneralBookKey = lookup("general_book_key");
        if (firstLegacyGeneralBookModule.empty() && !legacyGeneralBookModule.empty()) {
            firstLegacyGeneralBookModule = legacyGeneralBookModule;
            firstLegacyGeneralBookKey = legacyGeneralBookKey;
        }
        if (firstLegacyDictionaryPaneHeight <= 0 && legacyDictionaryPaneHeight > 0) {
            firstLegacyDictionaryPaneHeight = legacyDictionaryPaneHeight;
        }

        state.studyTabs.push_back(std::move(tab));
    }

    if (state.dictionaryPaneHeight <= 0) {
        if (firstLegacyDictionaryPaneHeight > 0) {
            state.dictionaryPaneHeight = firstLegacyDictionaryPaneHeight;
        }
    }

    if (state.generalBookModule.empty()) {
        if (!firstLegacyGeneralBookModule.empty()) {
            state.generalBookModule = firstLegacyGeneralBookModule;
            state.generalBookKey = firstLegacyGeneralBookKey;
        }
    }

    return state;
}

void preserveCurrentLayout(MainWindow::SessionState& imported,
                           const MainWindow::SessionState& current) {
    imported.windowX = current.windowX;
    imported.windowY = current.windowY;
    imported.windowW = current.windowW;
    imported.windowH = current.windowH;
    imported.leftPaneWidth = current.leftPaneWidth;
    imported.leftPanePreviewHeight = current.leftPanePreviewHeight;
    imported.dictionaryPaneHeight = current.dictionaryPaneHeight;

    for (auto& tab : imported.studyTabs) {
        tab.biblePaneWidth = 0;
        tab.bibleScrollY = -1;
        tab.commentaryScrollY = -1;
    }
}

} // namespace

VerdadApp* VerdadApp::instance_ = nullptr;

VerdadApp::VerdadApp()
    : swordMgr_(std::make_unique<SwordManager>())
    , searchIndexer_(nullptr)
    , tagMgr_(std::make_unique<TagManager>())
    , readingPlanMgr_(std::make_unique<ReadingPlanManager>())
    , importedModuleMgr_(std::make_unique<ImportedModuleManager>())
    , wikDictMgr_(std::make_unique<WikDictManager>()) {
    instance_ = this;
}

VerdadApp::~VerdadApp() {
    savePreferences();
    // Stop background indexing before destroying the semantic service or the
    // imported-module provider referenced by SearchIndexer.
    searchIndexer_.reset();
    semanticSearch_.reset();
    if (instance_ == this) {
        instance_ = nullptr;
    }
}

bool VerdadApp::initialize(int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    perf::ScopeTimer timer("VerdadApp::initialize");
    perf::StepTimer step;
    auto logStep = [&step](const char* label) {
        perf::logf("VerdadApp::initialize %s: %.3f ms", label, step.elapsedMs());
        step.reset();
    };

    // Ensure config directory exists
    ensureConfigDir();
    loadEarlyPreferences();
    startLanguage();
    speedUpWheel();
    ensureUserDataDir();
    logStep("config dirs");

    // Initialize SWORD
    if (!swordMgr_->initialize()) {
        fl_alert("%s", tr("Failed to initialize SWORD library.\n"
                          "Please ensure SWORD modules are installed."));
        // Continue anyway - app can still run without modules
    }
    logStep("swordMgr_->initialize");

    // Load tags from the SQLite tag database.
    tagMgr_->load(joinPath(getUserDataDir(), "tags.db"));
    logStep("tagMgr_->load");
    readingPlanMgr_->load(joinPath(getUserDataDir(), "reading_plans.db"));
    logStep("readingPlanMgr_->load");
    importedModuleMgr_->load(joinPath(getConfigDir(), "imports.db"),
                             joinPath(getConfigDir(), "imports"));
    logStep("importedModuleMgr_->load");
    swordMgr_->setImportedModuleManager(importedModuleMgr_.get());
    refreshModuleLanguageCache();
    logStep("refreshModuleLanguageCache");

    // Initialize FTS5 index database (separate from tags/settings data).
    searchIndexer_ = std::make_unique<SearchIndexer>(
        joinPath(getConfigDir(), "module_index.db"),
        importedModuleMgr_.get());
    logStep("SearchIndexer");
    semanticSearch_ = std::make_unique<SemanticSearchService>(
        joinPath(getConfigDir(), "semantic_search"));
    searchIndexer_->setSemanticSearchService(semanticSearch_.get());
    logStep("SemanticSearchService");

    // Set up FLTK
    // Otherwise the title bar of messages and questions is empty.
    fl_message_title_default(tr("Verdad"));
    applyThemePalette(appearanceSettings_.themeMode);
    Fl_File_Icon::load_system_icons();
    Fl::set_fonts("-*");
#if defined(__APPLE__)
    keepMouseTracking();
#endif
    logStep("FLTK setup");

    // Create main window
    mainWindow_ = std::make_unique<MainWindow>(this, 1200, 800, tr("Verdad Bible Study"));
    logStep("MainWindow");

    // Load user preferences
    bool loadedPreferences = loadPreferences();
    logStep("loadPreferences");

    // Enumerate system fonts lazily when the settings dialog needs them.
    if (!loadedPreferences) {
        // Ensure appearance is applied even when no preference file exists.
        setAppearanceSettings(appearanceSettings_);
        if (mainWindow_) {
            mainWindow_->ensureDefaultStudyTab();
        }
        rescanOfflineTranslations();
    }

    return true;
}

int VerdadApp::run() {
    if (mainWindow_) {
        mainWindow_->offerReviewTab();
        mainWindow_->show();
        mainWindow_->focusBiblePane();
    }

    Fl::add_timeout(0.05, [](void* data) {
        auto* app = static_cast<VerdadApp*>(data);
        if (!app) return;

        perf::ScopeTimer timer("VerdadApp::run deferred refreshSearchIndexCatalog");
        app->refreshSearchIndexCatalog(true);

        MainWindow* window = app->mainWindow();
        SearchIndexer* indexer = app->searchIndexer();
        if (!window || !indexer) return;

        if (!indexer->indexBackendAvailable()) {
            std::string status = indexer->backendStatusMessage();
            if (status.empty()) {
                status = tr("Search index unavailable; using slower direct scanning.");
            }
            window->showTransientStatus(status, 4.5);
        } else if (!indexer->hasAnyIndexedData()) {
            window->showTransientStatus(tr("Building search index in background."), 3.6);
        }
    }, this);

    watchLabels();
    return Fl::run();
}

void VerdadApp::refreshSearchIndexCatalog(bool prioritizeActiveBible) {
    if (!searchIndexer_ || !swordMgr_) return;

    std::vector<ModuleInfo> modules = swordMgr_->getModules();
    moduleLanguageByName_.clear();
    moduleLanguageByName_.reserve(modules.size());
    for (const auto& module : modules) {
        if (!module.name.empty()) {
            moduleLanguageByName_[module.name] = module.language;
        }
    }
    searchIndexer_->synchronizeModules(modules);

    std::string activeModule;
    if (prioritizeActiveBible && mainWindow_ && mainWindow_->biblePane()) {
        activeModule = trimCopy(mainWindow_->biblePane()->currentModule());
        if (!activeModule.empty()) {
            searchIndexer_->queueModuleIndex(activeModule);
        }
    }

    std::vector<std::string> searchableModules;
    searchableModules.reserve(modules.size());
    for (const auto& module : modules) {
        if (module.name.empty()) continue;
        if (!isSearchableResourceTypeToken(
                searchResourceTypeTokenForModuleType(module.type))) {
            continue;
        }
        searchableModules.push_back(module.name);
    }
    searchIndexer_->queueModuleIndex(searchableModules);
}

std::string VerdadApp::getDataDir() const {
    for (const std::string& dataDir : candidateDataDirs()) {
        if (directoryExists(dataDir)) {
            return dataDir;
        }
    }

    return "./data";
}

std::string VerdadApp::getConfigDir() const {
#ifdef _WIN32
    char path[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathA(NULL, CSIDL_APPDATA, NULL, 0, path))) {
        return (std::filesystem::path(path) / "Verdad").string();
    }
    return (std::filesystem::path(".") / "verdad_config").string();
#elif defined(__APPLE__)
    const char* home = getenv("HOME");
    if (home) {
        return (std::filesystem::path(home) / "Library" / "Application Support" / "Verdad").string();
    }
    return (std::filesystem::path(".") / "verdad_config").string();
#else
    const char* home = getenv("HOME");
    if (!home) {
        struct passwd* pw = getpwuid(getuid());
        if (pw) home = pw->pw_dir;
    }
    if (home) {
        return (std::filesystem::path(home) / ".config" / "verdad").string();
    }
    return (std::filesystem::path(".") / ".config" / "verdad").string();
#endif
}

std::string VerdadApp::getDefaultUserDataDir() const {
    return getConfigDir();
}

std::string VerdadApp::getUserDataDir() const {
    if (!userDataDir_.empty()) return userDataDir_;
    return getDefaultUserDataDir();
}

std::string VerdadApp::getStudypadDir() const {
    return joinPath(getUserDataDir(), "studypad");
}

bool VerdadApp::userDataDirectoryHasData(const std::string& directory) const {
    std::string normalized = normalizePath(directory);
    if (normalized.empty()) return false;

    fs::path dir(normalized);
    std::error_code ec;
    if (fs::exists(dir / "tags.db", ec) && !ec) return true;
    ec.clear();
    if (fs::exists(dir / "reading_plans.db", ec) && !ec) return true;
    ec.clear();

    fs::path studypadDir = dir / "studypad";
    fs::directory_iterator it(studypadDir, ec);
    fs::directory_iterator end;
    while (!ec && it != end) {
        return true;
    }
    return false;
}

std::string VerdadApp::resolveUserDataPath(const std::string& storedPath) const {
    std::string path = trimCopy(storedPath);
    if (path.empty()) return "";

    fs::path stored(path);
    if (stored.is_relative()) {
        return normalizePath((fs::path(getUserDataDir()) / stored).string());
    }

    std::string extension = stored.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) {
                       return static_cast<char>(std::tolower(c));
                   });
    if (extension == ".studypad" && !stored.filename().empty()) {
        fs::path candidate = fs::path(getStudypadDir()) / stored.filename();
        std::error_code ec;
        if (fs::exists(candidate, ec) && !ec) {
            return normalizePath(candidate.string());
        }
    }

    std::string normalized = normalizePath(path);
    std::error_code ec;
    if (fs::exists(fs::path(normalized), ec) && !ec) {
        return normalized;
    }

    if (extension == ".studypad" && !stored.filename().empty()) {
        return normalizePath((fs::path(getStudypadDir()) / stored.filename()).string());
    }

    return normalized;
}

std::string VerdadApp::makeUserDataRelativePath(const std::string& path) const {
    std::string normalized = normalizePath(path);
    if (normalized.empty()) return "";
    if (!pathIsInsideDirectory(normalized, getUserDataDir())) return normalized;

    std::error_code ec;
    fs::path relative = fs::relative(fs::path(normalized),
                                    fs::path(getUserDataDir()),
                                    ec);
    if (ec || relative.empty()) return normalized;
    return relative.generic_string();
}

bool VerdadApp::setUserDataDir(const std::string& directory,
                               UserDataDirectoryMode mode,
                               std::string& errorMessage) {
    errorMessage.clear();

    std::string target = normalizePath(trimCopy(directory));
    if (target.empty()) {
        errorMessage = tr("Choose a user data directory.");
        return false;
    }

    std::string current = getUserDataDir();
    if (pathsEqual(target, current)) {
        userDataDir_ = normalizePath(current);
        return true;
    }

    if (!ensureDirectoryExists(target)) {
        errorMessage = failure(trLater("Failed to prepare {path}"), target);
        return false;
    }

    if (mode == UserDataDirectoryMode::CopyCurrentData) {
        tagMgr_->save();
        readingPlanMgr_->save();
        tagMgr_->checkpoint();
        readingPlanMgr_->checkpoint();
        if (!copyUserDataDirectory(current, target, errorMessage)) {
            return false;
        }
    } else if (!ensureDirectoryExists((fs::path(target) / "studypad").string())) {
        errorMessage =
            failure(trLater("Failed to prepare {path}"), fs::path(target) / "studypad");
        return false;
    }

    const std::string targetTags = joinPath(target, "tags.db");
    const std::string targetPlans = joinPath(target, "reading_plans.db");
    const std::string currentTags = joinPath(current, "tags.db");
    const std::string currentPlans = joinPath(current, "reading_plans.db");

    bool tagsLoaded = tagMgr_->load(targetTags);
    bool plansLoaded = tagsLoaded && readingPlanMgr_->load(targetPlans);
    if (!tagsLoaded || !plansLoaded) {
        tagMgr_->load(currentTags);
        readingPlanMgr_->load(currentPlans);
        errorMessage = failure(trLater("Failed to reopen user data from {path}"), target);
        return false;
    }

    // Go on with the translation project in the new folder.
    ProjectInfo project;
    std::string ignored;
    if (!translationProjectSettings_.projectPath.empty() &&
        ProjectFolder::readInfo(translationProjectSettings_.projectPath, project, ignored)) {
        for (const auto& [name, folder] :
             ProjectFolder::projectsIn(fs::path(target) / "translations")) {
            ProjectInfo found;
            if (ProjectFolder::readInfo(folder, found, ignored) && found.id == project.id) {
                translationProjectSettings_.projectPath = normalizePath(folder.string());
                break;
            }
        }
    }

    userDataDir_ = target;
    return true;
}

void VerdadApp::ensureConfigDir() {
    std::string dir = getConfigDir();
    std::error_code ec;
    fs::create_directories(dir, ec);
}

bool VerdadApp::ensureUserDataDir() {
    if (!ensureDirectoryExists(getUserDataDir())) return false;
    return ensureDirectoryExists(getStudypadDir());
}

std::string VerdadApp::languageDir() const {
    return joinPath(getDataDir(), "lang");
}

void VerdadApp::startLanguage() {
    loadLanguage(languageDir(), appearanceSettings_.language);
    // FLTK has its own texts for the boxes with messages and questions.
    fl_ok = tr("OK");
    fl_cancel = tr("Cancel");
    fl_yes = tr("Yes");
    fl_no = tr("No");
    fl_close = tr("Close");
}

void VerdadApp::loadEarlyPreferences() {
    userDataDir_ = normalizePath(getDefaultUserDataDir());

    PreferenceMap prefs;
    if (!readPreferencesFile(joinPath(getConfigDir(), "preferences.conf"), prefs)) {
        return;
    }

    const auto language = prefs.find("language");
    if (language != prefs.end()) appearanceSettings_.language = trimCopy(language->second);

    auto it = prefs.find("user_data_dir");
    if (it == prefs.end()) return;

    std::string configured = trimCopy(it->second);
    if (!configured.empty()) {
        userDataDir_ = normalizePath(configured);
    }
}

bool VerdadApp::loadPreferences() {
    return loadPreferencesFromFile(joinPath(getConfigDir(), "preferences.conf"), false);
}

bool VerdadApp::loadPreferencesFromFile(const std::string& prefFile,
                                        bool preserveLayout) {
    PreferenceMap prefs;
    if (!readPreferencesFile(prefFile, prefs)) return false;
    return applyPreferencesMap(prefs, preserveLayout);
}

bool VerdadApp::applyPreferencesMap(const PreferenceMap& prefs,
                                    bool preserveLayout) {
    if (!mainWindow_) return false;

    auto lookup = [&](const std::string& key) -> std::string {
        auto it = prefs.find(key);
        return it != prefs.end() ? it->second : std::string();
    };

    AppearanceSettings importedAppearance = appearanceSettings_;
    importedAppearance.language = trimCopy(lookup("language"));
    importedAppearance.themeMode =
        themeModeFromToken(lookup("theme"), importedAppearance.themeMode);
    importedAppearance.appFontName =
        normalizeAppFontName(lookup("app_font"));
    importedAppearance.appFontSize =
        clampFontSize(parseIntOr(lookup("app_font_size"),
                                 importedAppearance.appFontSize));
    if (!lookup("text_font_family").empty()) {
        importedAppearance.textFontFamily = lookup("text_font_family");
    }
    importedAppearance.textFontSize =
        clampFontSize(parseIntOr(lookup("text_font_size"),
                                 importedAppearance.textFontSize));
    importedAppearance.textLineHeight =
        clampLineHeight(parseDoubleOr(lookup("text_line_height"),
                                      importedAppearance.textLineHeight));
    importedAppearance.browserLineSpacing =
        clampBrowserLineSpacing(parseIntOr(lookup("browser_line_spacing"),
                                           importedAppearance.browserLineSpacing));
    importedAppearance.hoverDelayMs =
        clampHoverDelayMs(parseIntOr(lookup("hover_delay_ms"),
                                     importedAppearance.hoverDelayMs));
    importedAppearance.editorIndentWidth =
        clampEditorIndentWidth(parseIntOr(lookup("editor_indent_width"),
                                          importedAppearance.editorIndentWidth));
    importedAppearance.editorLineHeight =
        clampLineHeight(parseDoubleOr(lookup("editor_line_height"),
                                      importedAppearance.editorLineHeight));

    OptionDisplaySettings importedOptions = optionDisplaySettings_;
    importedOptions.showWordsOfChristRed =
        parseBoolOr(lookup("show_words_of_christ_red"),
                    importedOptions.showWordsOfChristRed);
    importedOptions.showStrongsMarkers =
        parseBoolOr(lookup("show_strongs_markers"),
                    importedOptions.showStrongsMarkers);
    importedOptions.showMorphMarkers =
        parseBoolOr(lookup("show_morph_markers"),
                    importedOptions.showMorphMarkers);
    importedOptions.showGlosses =
        parseBoolOr(lookup("show_glosses"),
                    importedOptions.showGlosses);
    importedOptions.showTransliterations =
        parseBoolOr(lookup("show_transliterations"),
                    importedOptions.showTransliterations);
    importedOptions.showFootnoteMarkers =
        parseBoolOr(lookup("show_footnote_markers"),
                    importedOptions.showFootnoteMarkers);
    importedOptions.showCrossReferenceMarkers =
        parseBoolOr(lookup("show_cross_reference_markers"),
                    importedOptions.showCrossReferenceMarkers);
    importedOptions.highlightTaggedVerses =
        parseBoolOr(lookup("highlight_tagged_verses"),
                    importedOptions.highlightTaggedVerses);
    if (prefs.find("default_tag_color") != prefs.end()) {
        std::string color = tag_colors::normalizeHex(lookup("default_tag_color"));
        if (!color.empty()) importedOptions.defaultTagColor = color;
    }
    if (prefs.find("default_tag_highlight_color") != prefs.end()) {
        importedOptions.defaultTagHighlightColor =
            tag_colors::normalizeHex(lookup("default_tag_highlight_color"));
    }

    BibleSettings importedBible = bibleSettings_;
    if (prefs.find("default_parallel_modules") != prefs.end()) {
        importedBible.defaultParallelModules =
            splitCsv(lookup("default_parallel_modules"));
    }
    if (importedBible.defaultParallelModules.empty() &&
        prefs.find("interlinear_modules") != prefs.end()) {
        // Older builds kept separate interlinear defaults.
        importedBible.defaultParallelModules =
            splitCsv(lookup("interlinear_modules"));
    }

    for (size_t i = 0; i < recentModules_.size(); ++i) {
        recentModules_[i] = splitCsv(lookup(kRecentModulesKeys[i]));
        if (recentModules_[i].size() > kMaxRecentModules) {
            recentModules_[i].resize(kMaxRecentModules);
        }
    }

    SearchSettings importedSearch = searchSettings_;
    importedSearch.assistanceMode =
        searchAssistanceModeFromToken(lookup("search_assistance_mode"),
                                      importedSearch.assistanceMode);
    if (lookup("search_assistance_mode").empty()) {
        const int currentModeLevel = static_cast<int>(importedSearch.assistanceMode);
        const bool spelling =
            parseBoolOr(lookup("search_spelling_correction"),
                        currentModeLevel >= static_cast<int>(SearchAssistanceMode::Spelling));
        const bool synonyms =
            parseBoolOr(lookup("search_include_synonyms"),
                        currentModeLevel >= static_cast<int>(SearchAssistanceMode::Synonyms));
        const bool smart =
            parseBoolOr(lookup("search_smarter_search"),
                        importedSearch.assistanceMode == SearchAssistanceMode::Smart);

        if (smart) {
            importedSearch.assistanceMode = SearchAssistanceMode::Smart;
        } else if (synonyms) {
            importedSearch.assistanceMode = SearchAssistanceMode::Synonyms;
        } else if (spelling) {
            importedSearch.assistanceMode = SearchAssistanceMode::Spelling;
        } else {
            importedSearch.assistanceMode = SearchAssistanceMode::Exact;
        }
    }
    importedSearch.resultSort = searchResultSortFromToken(
        lookup("search_result_sort"), importedSearch.resultSort);
    importedSearch.semanticSearchEnabled = parseBoolOr(
        lookup("semantic_search_enabled"), importedSearch.semanticSearchEnabled);
    for (const auto& [key, value] : prefs) {
        constexpr const char* prefix = "semantic_reference_";
        if (key.rfind(prefix, 0) != 0) continue;
        std::string language = lowerCopy(trimCopy(key.substr(std::strlen(prefix))));
        std::string module = trimCopy(value);
        if (!language.empty() && !module.empty()) {
            importedSearch.semanticReferenceModules[language] = module;
        }
    }

    PreviewDictionarySettings importedPreview = previewDictionarySettings_;
    importedPreview.greekModule =
        normalizePreviewDictionaryModule(lookup("preview_dict_greek"),
                                         importedPreview.greekModule.c_str());
    importedPreview.hebrewModule =
        normalizePreviewDictionaryModule(lookup("preview_dict_hebrew"),
                                         importedPreview.hebrewModule.c_str());
    importedPreview.languageModules.clear();
    for (const auto& kv : prefs) {
        static const std::string prefix = "default_dict_lang_";
        if (kv.first.compare(0, prefix.size(), prefix) != 0) continue;

        std::string code = normalizeLanguageCode(kv.first.substr(prefix.size()));
        std::string module = trimCopy(kv.second);
        if (!code.empty() && !module.empty()) {
            importedPreview.languageModules[code] = module;
        }
    }

    OfflineTranslationSettings importedOfflineTranslation =
        offlineTranslationSettings_;
    importedOfflineTranslation.enabled = parseBoolOr(
        lookup("offline_translation_hover_enabled"),
        importedOfflineTranslation.enabled);
    importedOfflineTranslation.dictionaryDirectory = trimCopy(
        lookup("offline_translation_dictionary_dir"));

    ModuleManagerSettings importedModuleManager = moduleManagerSettings_;
    {
        std::string languageFilter = trimCopy(lookup("module_manager_language"));
        if (languageFilter == "all") {
            importedModuleManager.languageFilter.clear();
        } else if (!languageFilter.empty()) {
            importedModuleManager.languageFilter = normalizeLanguageCode(languageFilter);
        }

        const int timeoutMillis =
            parseIntOr(lookup("module_manager_timeout_ms"), 0);
        importedModuleManager.installTimeoutMillis =
            timeoutMillis > 0
                ? clampModuleManagerTimeoutMillis(timeoutMillis)
                : 0;
        importedModuleManager.showRemoteNetworkWarning =
            parseBoolOr(lookup("module_manager_show_remote_warning"),
                        importedModuleManager.showRemoteNetworkWarning);

        importedModuleManager.knownDefaultSources =
            prefs.count("module_manager_default_sources")
                ? splitCsv(lookup("module_manager_default_sources"))
                : ModuleManagerSettings().knownDefaultSources;

        auto sourceCountIt = prefs.find("module_manager_source_count");
        importedModuleManager.selectedSources.clear();
        importedModuleManager.hasSelectedSources =
            (sourceCountIt != prefs.end());
        if (sourceCountIt != prefs.end()) {
            int sourceCount = std::max(0, parseIntOr(sourceCountIt->second, 0));
            sourceCount = std::min(sourceCount, 512);
            for (int i = 0; i < sourceCount; ++i) {
                std::string value = trimCopy(
                    lookup("module_manager_source_" + std::to_string(i)));
                if (!value.empty()) {
                    importedModuleManager.selectedSources.push_back(value);
                }
            }
        }
    }

    for (const auto& entry : prefs) {
        int width = 0;
        int height = 0;
        const std::string prefix(kWindowSizePrefix);
        if (entry.first.compare(0, prefix.size(), prefix) == 0 &&
            std::sscanf(entry.second.c_str(), "%dx%d", &width, &height) == 2) {
            setWindowSize(entry.first.substr(prefix.size()), width, height);
        }
    }

    TranslationProjectSettings importedProject = translationProjectSettings_;
    if (!lookup("translation_project").empty()) {
        importedProject.projectPath = resolveUserDataPath(lookup("translation_project"));
    }
    if (!lookup("translation_person").empty()) {
        importedProject.person = trimCopy(lookup("translation_person"));
    }
    if (prefs.count("translation_bibles")) {
        importedProject.bibles = splitCsv(lookup("translation_bibles"));
        importedProject.biblesChosen = true;
    }
    if (prefs.count("translation_bible_module")) {
        importedProject.makeBible = lookup("translation_bible_module") != "0";
    }
    if (prefs.count("translation_tools")) {
        importedProject.tools = lookup("translation_tools") == "0" ? TranslationTools::Hide
                                                                    : TranslationTools::Show;
    }

    setTranslationProjectSettings(importedProject);
    setPreviewDictionarySettings(importedPreview);
    setOfflineTranslationSettings(importedOfflineTranslation);
    setOptionDisplaySettings(importedOptions);
    setBibleSettings(importedBible);
    setSearchSettings(importedSearch);
    setAppearanceSettings(importedAppearance);
    setModuleManagerSettings(importedModuleManager);

    // New session format: restore full window/tabs/splitter state.
    if (prefs.find("study_tab_count") != prefs.end()) {
        MainWindow::SessionState state = sessionStateFromPreferences(prefs);
        state.documentPath = resolveUserDataPath(state.documentPath);
        if (preserveLayout && mainWindow_) {
            preserveCurrentLayout(state, mainWindow_->captureSessionState());
        }

        mainWindow_->restoreSessionState(state);
        return true;
    }

    // Legacy format fallback. The file may also have no session at all.
    mainWindow_->ensureDefaultStudyTab();
    if (mainWindow_->biblePane()) {
        auto itMod = prefs.find("bible_module");
        if (itMod != prefs.end() && !itMod->second.empty()) {
            mainWindow_->biblePane()->setModule(itMod->second);
        }

        auto itBook = prefs.find("bible_book");
        if (itBook != prefs.end() && !itBook->second.empty()) {
            int chapter = 1;
            int verse = 1;
            auto itCh = prefs.find("bible_chapter");
            if (itCh != prefs.end()) chapter = parseIntOr(itCh->second, 1);
            auto itVs = prefs.find("bible_verse");
            if (itVs != prefs.end()) verse = parseIntOr(itVs->second, 1);
            mainWindow_->biblePane()->navigateTo(itBook->second, chapter, verse);
        }
    }

    return true;
}

void VerdadApp::savePreferences() {
    std::string prefFile = joinPath(getConfigDir(), "preferences.conf");
    std::ofstream file(prefFile);
    if (!file.is_open()) return;

    file << "# Verdad preferences\n";

    if (mainWindow_) {
        file << "language=" << appearanceSettings_.language << "\n";
        file << "theme=" << themeModeToken(appearanceSettings_.themeMode) << "\n";
        file << "app_font=" << appearanceSettings_.appFontName << "\n";
        file << "app_font_size=" << appearanceSettings_.appFontSize << "\n";
        file << "text_font_family=" << appearanceSettings_.textFontFamily << "\n";
        file << "text_font_size=" << appearanceSettings_.textFontSize << "\n";
        file << "text_line_height="
             << formatPreferenceDouble(appearanceSettings_.textLineHeight) << "\n";
        file << "browser_line_spacing=" << appearanceSettings_.browserLineSpacing << "\n";
        file << "hover_delay_ms=" << appearanceSettings_.hoverDelayMs << "\n";
        file << "editor_indent_width=" << appearanceSettings_.editorIndentWidth << "\n";
        file << "editor_line_height="
             << formatPreferenceDouble(appearanceSettings_.editorLineHeight) << "\n";
        file << "show_words_of_christ_red="
             << (optionDisplaySettings_.showWordsOfChristRed ? 1 : 0) << "\n";
        file << "show_strongs_markers=" << (optionDisplaySettings_.showStrongsMarkers ? 1 : 0) << "\n";
        file << "show_morph_markers=" << (optionDisplaySettings_.showMorphMarkers ? 1 : 0) << "\n";
        file << "show_glosses=" << (optionDisplaySettings_.showGlosses ? 1 : 0) << "\n";
        file << "show_transliterations=" << (optionDisplaySettings_.showTransliterations ? 1 : 0) << "\n";
        file << "show_footnote_markers=" << (optionDisplaySettings_.showFootnoteMarkers ? 1 : 0) << "\n";
        file << "show_cross_reference_markers=" << (optionDisplaySettings_.showCrossReferenceMarkers ? 1 : 0) << "\n";
        file << "highlight_tagged_verses=" << (optionDisplaySettings_.highlightTaggedVerses ? 1 : 0) << "\n";
        file << "default_tag_color=" << optionDisplaySettings_.defaultTagColor << "\n";
        file << "default_tag_highlight_color=" << optionDisplaySettings_.defaultTagHighlightColor << "\n";
        file << "default_parallel_modules="
             << joinCsv(bibleSettings_.defaultParallelModules) << "\n";
        for (size_t i = 0; i < recentModules_.size(); ++i) {
            file << kRecentModulesKeys[i] << "=" << joinCsv(recentModules_[i]) << "\n";
        }
        const int searchModeLevel = static_cast<int>(searchSettings_.assistanceMode);
        file << "search_assistance_mode="
             << searchAssistanceModeToken(searchSettings_.assistanceMode) << "\n";
        file << "search_spelling_correction="
             << (searchModeLevel >= static_cast<int>(SearchAssistanceMode::Spelling) ? 1 : 0) << "\n";
        file << "search_include_synonyms="
             << (searchModeLevel >= static_cast<int>(SearchAssistanceMode::Synonyms) ? 1 : 0) << "\n";
        file << "search_smarter_search="
             << (searchSettings_.assistanceMode == SearchAssistanceMode::Smart ? 1 : 0) << "\n";
        file << "search_result_sort="
             << searchResultSortToken(searchSettings_.resultSort) << "\n";
        file << "semantic_search_enabled="
             << (searchSettings_.semanticSearchEnabled ? 1 : 0) << "\n";
        std::vector<std::string> semanticLanguages;
        semanticLanguages.reserve(searchSettings_.semanticReferenceModules.size());
        for (const auto& [language, module] : searchSettings_.semanticReferenceModules) {
            if (!language.empty() && !module.empty()) semanticLanguages.push_back(language);
        }
        std::sort(semanticLanguages.begin(), semanticLanguages.end());
        for (const auto& language : semanticLanguages) {
            file << "semantic_reference_" << language << "="
                 << searchSettings_.semanticReferenceModules.at(language) << "\n";
        }
        file << "preview_dict_greek=" << previewDictionarySettings_.greekModule << "\n";
        file << "preview_dict_hebrew=" << previewDictionarySettings_.hebrewModule << "\n";
        file << "offline_translation_hover_enabled="
             << (offlineTranslationSettings_.enabled ? 1 : 0) << "\n";
        file << "offline_translation_dictionary_dir="
             << offlineTranslationSettings_.dictionaryDirectory << "\n";
        std::vector<std::string> languageCodes;
        languageCodes.reserve(previewDictionarySettings_.languageModules.size());
        for (const auto& kv : previewDictionarySettings_.languageModules) {
            if (kv.first.empty() || trimCopy(kv.second).empty()) continue;
            languageCodes.push_back(kv.first);
        }
        std::sort(languageCodes.begin(), languageCodes.end());
        for (const auto& code : languageCodes) {
            file << "default_dict_lang_" << code << "="
                 << previewDictionarySettings_.languageModules.at(code) << "\n";
        }
        file << "module_manager_language="
             << (moduleManagerSettings_.languageFilter.empty()
                     ? std::string("all")
                     : moduleManagerSettings_.languageFilter)
             << "\n";
        for (const auto& entry : windowSizes_) {
            file << kWindowSizePrefix << entry.first << "=" << entry.second.first << "x"
                 << entry.second.second << "\n";
        }
        if (moduleManagerSettings_.installTimeoutMillis > 0) {
            file << "module_manager_timeout_ms="
                 << moduleManagerSettings_.installTimeoutMillis << "\n";
        }
        if (!translationProjectSettings_.projectPath.empty()) {
            file << "translation_project="
                 << makeUserDataRelativePath(translationProjectSettings_.projectPath) << "\n";
        }
        if (!translationProjectSettings_.person.empty()) {
            file << "translation_person=" << translationProjectSettings_.person << "\n";
        }
        if (translationProjectSettings_.biblesChosen) {
            file << "translation_bibles="
                 << joinCsv(translationProjectSettings_.bibles) << "\n";
        }
        if (!translationProjectSettings_.makeBible) file << "translation_bible_module=0\n";
        if (translationProjectSettings_.tools != TranslationTools::IfThereIsAProject) {
            file << "translation_tools="
                 << (translationProjectSettings_.tools == TranslationTools::Show ? 1 : 0) << "\n";
        }
        file << "module_manager_show_remote_warning="
             << (moduleManagerSettings_.showRemoteNetworkWarning ? 1 : 0) << "\n";
        file << "module_manager_default_sources="
             << joinCsv(moduleManagerSettings_.knownDefaultSources) << "\n";
        if (moduleManagerSettings_.hasSelectedSources) {
            file << "module_manager_source_count="
                 << moduleManagerSettings_.selectedSources.size() << "\n";
            for (size_t i = 0; i < moduleManagerSettings_.selectedSources.size(); ++i) {
                file << "module_manager_source_" << i << "="
                     << moduleManagerSettings_.selectedSources[i] << "\n";
            }
        }

        MainWindow::SessionState state = mainWindow_->captureSessionState();
        file << "window_x=" << state.windowX << "\n";
        file << "window_y=" << state.windowY << "\n";
        file << "window_w=" << state.windowW << "\n";
        file << "window_h=" << state.windowH << "\n";
        file << "left_pane_w=" << state.leftPaneWidth << "\n";
        file << "left_pane_preview_h=" << state.leftPanePreviewHeight << "\n";
        file << "dictionary_pane_h=" << state.dictionaryPaneHeight << "\n";
        file << "active_study_tab=" << state.activeStudyTab << "\n";
        file << "rightpane_tab=" << rightPaneTabToken(state.rightPaneTab) << "\n";
        file << "general_book_module=" << state.generalBookModule << "\n";
        file << "general_book_key=" << state.generalBookKey << "\n";
        file << "document_path=" << makeUserDataRelativePath(state.documentPath) << "\n";
        file << "user_data_dir=" << getUserDataDir() << "\n";
        file << "daily_workspace_mode="
             << dailyWorkspaceModeToken(state.dailyWorkspace.mode) << "\n";
        file << "daily_workspace_devotional_module="
             << state.dailyWorkspace.devotionalModule << "\n";
        file << "daily_workspace_plan_source="
             << dailyReadingPlanSourceToken(state.dailyWorkspace.readingPlanSource) << "\n";
        file << "daily_workspace_plan_id="
             << state.dailyWorkspace.readingPlanId << "\n";
        file << "daily_workspace_sword_plan_module="
             << state.dailyWorkspace.swordReadingPlanModule << "\n";
        file << "study_tab_count=" << state.studyTabs.size() << "\n";

        for (size_t i = 0; i < state.studyTabs.size(); ++i) {
            const auto& t = state.studyTabs[i];
            std::string pfx = "study_tab_" + std::to_string(i) + "_";
            file << pfx << "module=" << t.module << "\n";
            file << pfx << "book=" << t.book << "\n";
            file << pfx << "chapter=" << t.chapter << "\n";
            file << pfx << "verse=" << t.verse << "\n";
            file << pfx << "paragraph_mode=" << (t.paragraphMode ? 1 : 0) << "\n";
            file << pfx << "parallel_mode=" << (t.parallelMode ? 1 : 0) << "\n";
            file << pfx << "interlinear_mode=" << (t.interlinearMode ? 1 : 0) << "\n";
            file << pfx << "parallel_modules=" << joinCsv(t.parallelModules) << "\n";
            file << pfx << "bible_pane_w=" << t.biblePaneWidth << "\n";
            file << pfx << "bible_scroll_y=" << t.bibleScrollY << "\n";
            file << pfx << "commentary_module=" << t.commentaryModule << "\n";
            file << pfx << "commentary_ref=" << t.commentaryReference << "\n";
            file << pfx << "commentary_scroll_y=" << t.commentaryScrollY << "\n";
            file << pfx << "dictionary_module=" << t.dictionaryModule << "\n";
            file << pfx << "dictionary_key=" << t.dictionaryKey << "\n";
            file << pfx << "history_count=" << t.history.size() << "\n";
            file << pfx << "history_index=" << t.historyIndex << "\n";
            for (size_t h = 0; h < t.history.size(); ++h) {
                const auto& entry = t.history[h];
                file << pfx << "history_" << h << "_module=" << entry.module << "\n";
                file << pfx << "history_" << h << "_ref=" << entry.reference << "\n";
            }
        }

        // Also keep legacy keys for backwards compatibility with older builds.
        if (mainWindow_->biblePane()) {
            file << "bible_module=" << mainWindow_->biblePane()->currentModule() << "\n";
            file << "bible_book=" << mainWindow_->biblePane()->currentBook() << "\n";
            file << "bible_chapter=" << mainWindow_->biblePane()->currentChapter() << "\n";
            file << "bible_verse=" << mainWindow_->biblePane()->currentVerse() << "\n";
        }
    }
}

void VerdadApp::applyThemePalette(ThemeMode mode) {
    themePalette_ = makeThemePalette(mode);

    uchar red = 0;
    uchar green = 0;
    uchar blue = 0;

    Fl::scheme("gtk+");

    unpackColor(themePalette_.appBackground, red, green, blue);
    Fl::background(red, green, blue);

    unpackColor(themePalette_.panelBackground, red, green, blue);
    Fl::background2(red, green, blue);

    unpackColor(themePalette_.foreground, red, green, blue);
    Fl::foreground(red, green, blue);

    unpackColor(themePalette_.selectionBackground, red, green, blue);
    Fl::set_color(FL_SELECTION_COLOR, red, green, blue);

    unpackColor(themePalette_.mutedForeground, red, green, blue);
    Fl::set_color(FL_INACTIVE_COLOR, red, green, blue);
}

void VerdadApp::setAppearanceSettings(const AppearanceSettings& settings) {
    appearanceSettings_.language = settings.language;
    appearanceSettings_.themeMode = settings.themeMode;
    appearanceSettings_.appFontName = normalizeAppFontName(settings.appFontName);
    appearanceSettings_.appFontSize = clampFontSize(settings.appFontSize);
    appearanceSettings_.textFontFamily =
        trimCopy(settings.textFontFamily).empty()
            ? std::string("DejaVu Serif")
            : trimCopy(settings.textFontFamily);
    appearanceSettings_.textFontSize = clampFontSize(settings.textFontSize);
    appearanceSettings_.textLineHeight = clampLineHeight(settings.textLineHeight);
    appearanceSettings_.browserLineSpacing =
        clampBrowserLineSpacing(settings.browserLineSpacing);
    appearanceSettings_.hoverDelayMs = clampHoverDelayMs(settings.hoverDelayMs);
    appearanceSettings_.editorIndentWidth =
        clampEditorIndentWidth(settings.editorIndentWidth);
    appearanceSettings_.editorLineHeight = clampLineHeight(settings.editorLineHeight);

    applyThemePalette(appearanceSettings_.themeMode);

    const Fl_Font uiFont = appFont();
    const Fl_Fontsize uiFontSize = static_cast<Fl_Fontsize>(appearanceSettings_.appFontSize);
    fl_message_font(uiFont, uiFontSize);
    Fl_Tooltip::font(uiFont);
    Fl_Tooltip::size(uiFontSize);
    Fl_Tooltip::color(themePalette_.codeBackground);
    Fl_Tooltip::textcolor(themePalette_.foreground);

    if (mainWindow_) {
        mainWindow_->applyAppearanceSettings(
            appFont(),
            appearanceSettings_.appFontSize,
            textStyleOverrideCss());
    }
}

void VerdadApp::setPreviewDictionarySettings(
    const PreviewDictionarySettings& settings) {
    PreviewDictionarySettings normalized = settings;
    normalized.greekModule =
        normalizePreviewDictionaryModule(normalized.greekModule,
                                         "StrongsRealGreek");
    normalized.hebrewModule =
        normalizePreviewDictionaryModule(normalized.hebrewModule,
                                         "StrongsRealHebrew");

    std::unordered_map<std::string, std::string> normalizedLanguageModules;
    for (const auto& kv : normalized.languageModules) {
        std::string code = normalizeLanguageCode(kv.first);
        std::string module = trimCopy(kv.second);
        if (!code.empty() && !module.empty()) {
            normalizedLanguageModules[code] = module;
        }
    }

    previewDictionarySettings_.greekModule = std::move(normalized.greekModule);
    previewDictionarySettings_.hebrewModule = std::move(normalized.hebrewModule);
    previewDictionarySettings_.languageModules = std::move(normalizedLanguageModules);
}

void VerdadApp::setOfflineTranslationSettings(
        const OfflineTranslationSettings& settings) {
    offlineTranslationSettings_.enabled = settings.enabled;
    offlineTranslationSettings_.dictionaryDirectory =
        trimCopy(settings.dictionaryDirectory);
    rescanOfflineTranslations();
}

std::string VerdadApp::effectiveOfflineTranslationDictionaryDirectory() const {
    std::string configured = trimCopy(
        offlineTranslationSettings_.dictionaryDirectory);
    if (!configured.empty()) return configured;
    return joinPath(getConfigDir(), "dictionaries");
}

const WikDictScanReport& VerdadApp::rescanOfflineTranslations() {
    offlineTranslationScanReport_ = wikDictMgr_->scan(
        effectiveOfflineTranslationDictionaryDirectory());
    return offlineTranslationScanReport_;
}

std::string VerdadApp::sourceLanguageForModule(
        const std::string& moduleName) const {
    std::string name = trimCopy(moduleName);
    auto it = moduleLanguageByName_.find(name);
    return it != moduleLanguageByName_.end() ? it->second : std::string();
}

void VerdadApp::refreshModuleLanguageCache() {
    moduleLanguageByName_.clear();
    if (!swordMgr_) return;

    std::vector<ModuleInfo> modules = swordMgr_->getModules();
    moduleLanguageByName_.reserve(modules.size());
    for (const auto& module : modules) {
        if (!module.name.empty()) {
            moduleLanguageByName_[module.name] = module.language;
        }
    }
}

void VerdadApp::setOptionDisplaySettings(
    const OptionDisplaySettings& settings) {
    optionDisplaySettings_ = settings;

    if (mainWindow_) {
        mainWindow_->applyAppearanceSettings(
            appFont(),
            appearanceSettings_.appFontSize,
            textStyleOverrideCss());
    }
}

void VerdadApp::setBibleSettings(const BibleSettings& settings) {
    auto normalizeModules = [](const std::vector<std::string>& modules,
                               size_t maximum) {
        std::vector<std::string> normalized;
        normalized.reserve(std::min(modules.size(), maximum));
        for (const auto& module : modules) {
            std::string name = trimCopy(module);
            if (name.empty() ||
                std::find(normalized.begin(), normalized.end(), name) !=
                    normalized.end()) {
                continue;
            }
            normalized.push_back(std::move(name));
            if (normalized.size() >= maximum) break;
        }
        return normalized;
    };

    bibleSettings_.defaultParallelModules = normalizeModules(
        settings.defaultParallelModules,
        BibleSettings::kMaxDefaultParallelCompanions);

    if (mainWindow_) {
        mainWindow_->applyBibleSettings();
    }
}

void VerdadApp::addRecentModule(RecentModules kind, const std::string& chosen,
                                const std::string& previous) {
    auto& recent = recentModules_[static_cast<size_t>(kind)];
    for (const std::string& name : {previous, chosen}) {
        if (name.empty()) continue;
        recent.erase(std::remove(recent.begin(), recent.end(), name), recent.end());
        recent.insert(recent.begin(), name);
    }
    if (recent.size() > kMaxRecentModules) recent.resize(kMaxRecentModules);
}

void VerdadApp::setModuleManagerSettings(
    const ModuleManagerSettings& settings) {
    ModuleManagerSettings normalized = settings;
    normalized.languageFilter = normalizeLanguageCode(normalized.languageFilter);
    normalized.installTimeoutMillis =
        normalized.installTimeoutMillis > 0
            ? clampModuleManagerTimeoutMillis(normalized.installTimeoutMillis)
            : 0;

    std::vector<std::string> cleanedSources;
    cleanedSources.reserve(normalized.selectedSources.size());
    for (const auto& source : normalized.selectedSources) {
        std::string trimmed = trimCopy(source);
        if (trimmed.empty()) continue;
        if (std::find(cleanedSources.begin(), cleanedSources.end(), trimmed) ==
            cleanedSources.end()) {
            cleanedSources.push_back(trimmed);
        }
    }
    normalized.selectedSources = std::move(cleanedSources);

    moduleManagerSettings_ = std::move(normalized);
}

std::pair<int, int> VerdadApp::windowSize(const std::string& window) const {
    const auto found = windowSizes_.find(window);
    return found == windowSizes_.end() ? std::pair<int, int>{0, 0} : found->second;
}

void VerdadApp::setWindowSize(const std::string& window, int width, int height) {
    if (width > 0 && height > 0) windowSizes_[window] = {width, height};
}

ModuleCatalog& VerdadApp::moduleCatalog() {
    if (!moduleCatalog_) {
        moduleCatalog_ = std::make_unique<ModuleCatalog>(
            std::filesystem::path(getConfigDir()) / "module-lists");
    }
    return *moduleCatalog_;
}

void VerdadApp::setSearchSettings(const SearchSettings& settings) {
    searchSettings_ = settings;
    if (semanticSearch_) {
        semanticSearch_->setEnabled(searchSettings_.semanticSearchEnabled);
        semanticSearch_->setReferenceModules(
            searchSettings_.semanticReferenceModules);
    }
    if (mainWindow_ && mainWindow_->leftPane()) {
        mainWindow_->leftPane()->setSearchAssistanceMode(searchSettings_.assistanceMode);
        mainWindow_->leftPane()->setSearchResultSort(searchSettings_.resultSort);
    }
}

void VerdadApp::setSearchAssistanceMode(SearchAssistanceMode mode) {
    SearchSettings settings = searchSettings_;
    settings.assistanceMode = mode;
    setSearchSettings(settings);
}

std::string VerdadApp::preferredPreviewDictionary(char strongPrefix) const {
    char prefix = static_cast<char>(
        std::toupper(static_cast<unsigned char>(strongPrefix)));
    std::vector<std::string> candidates = strongsDictionaryModules(prefix);

    std::string configured;
    std::vector<std::string> preferredNames;
    if (prefix == 'G') {
        configured = trimCopy(previewDictionarySettings_.greekModule);
        preferredNames = {"StrongsRealGreek", "StrongsGreek", "Thayer"};
    } else if (prefix == 'H') {
        configured = trimCopy(previewDictionarySettings_.hebrewModule);
        preferredNames = {"StrongsRealHebrew", "StrongsHebrew", "TWOT"};
    } else {
        return "";
    }

    if (!configured.empty() &&
        std::find(candidates.begin(), candidates.end(), configured) != candidates.end()) {
        return configured;
    }

    auto dicts = swordManager().getDictionaryModules();
    for (const auto& name : preferredNames) {
        if (hasDictionaryModuleName(dicts, name)) return name;
    }

    if (!candidates.empty()) return candidates.front();
    return "";
}

std::vector<std::string> VerdadApp::strongsDictionaryModules(char strongPrefix) const {
    char prefix = static_cast<char>(
        std::toupper(static_cast<unsigned char>(strongPrefix)));
    std::vector<std::string> names;

    for (const auto& mod : swordManager().getDictionaryModules()) {
        if (mod.name.empty()) continue;

        if ((prefix == 'G' && mod.isGreekLexicon) ||
            (prefix == 'H' && mod.isHebrewLexicon)) {
            names.push_back(mod.name);
        }
    }

    return names;
}

std::vector<std::string> VerdadApp::wordDictionaryModules(
    const std::string& languageCode) const {
    std::vector<std::string> names;
    std::string normalizedCode = normalizeLanguageCode(languageCode);

    for (const auto& mod : swordManager().getDictionaryModules()) {
        if (mod.name.empty() || isStrongsKeyedDictionary(mod)) continue;

        std::string modLanguage = normalizeLanguageCode(mod.language);
        if (!normalizedCode.empty() && modLanguage != normalizedCode) continue;

        names.push_back(mod.name);
    }

    return names;
}

std::string VerdadApp::preferredWordDictionary(
    const std::string& languageCode) const {
    std::string normalizedCode = normalizeLanguageCode(languageCode);
    auto installedDicts = swordManager().getDictionaryModules();

    auto configuredModule = [&](const std::string& code) -> std::string {
        if (code.empty()) return "";
        auto it = previewDictionarySettings_.languageModules.find(code);
        if (it == previewDictionarySettings_.languageModules.end()) return "";

        std::string module = trimCopy(it->second);
        if (module.empty()) return "";
        if (!hasDictionaryModuleName(installedDicts, module)) return "";
        return module;
    };

    std::string configured = configuredModule(normalizedCode);
    if (!configured.empty()) return configured;

    auto candidates = wordDictionaryModules(normalizedCode);
    if (!candidates.empty()) return candidates.front();

    if (!normalizedCode.empty()) return "";

    std::string englishConfigured = configuredModule("en");
    if (!englishConfigured.empty()) return englishConfigured;

    auto englishCandidates = wordDictionaryModules("en");
    if (!englishCandidates.empty()) return englishCandidates.front();

    auto anyCandidates = wordDictionaryModules("");
    if (!anyCandidates.empty()) return anyCandidates.front();

    return "";
}

const std::vector<std::string>& VerdadApp::systemFontFamilies() const {
    if (systemFontFamilies_.empty()) {
        const_cast<VerdadApp*>(this)->enumerateSystemFonts();
    }
    return systemFontFamilies_;
}

Fl_Font VerdadApp::appFont() const {
    return fltkFontFromFamily(appearanceSettings_.appFontName);
}

Fl_Font VerdadApp::textEditorFont() const {
    return fltkFontFromFamily(appearanceSettings_.textFontFamily);
}

Fl_Font VerdadApp::boldTextEditorFont() const {
    return boldFltkFont(textEditorFont());
}

std::string VerdadApp::textStyleOverrideCss() const {
    std::string family = escapeCssString(appearanceSettings_.textFontFamily);
    int size = clampFontSize(appearanceSettings_.textFontSize);
    double lineHeight = clampLineHeight(appearanceSettings_.textLineHeight);
    const auto& options = optionDisplaySettings_;
    const auto& palette = themePalette_;

    std::ostringstream css;
    css << "body,\n"
        << "div.chapter,\n"
        << "div.verse,\n"
        << "div.parallel-col,\n"
        << "div.parallel-col-last,\n"
        << "div.parallel-cell,\n"
        << "div.parallel-cell-last,\n"
        << "div.interlinear,\n"
        << "div.interlinear-line,\n"
        << "div.commentary-heading,\n"
        << "div.commentary,\n"
        << "div.commentary-text,\n"
        << "div.dictionary,\n"
        << "div.general-book,\n"
        << "div.mag-lite {\n"
        << "  font-family: \"" << family << "\" !important;\n"
        << "  font-size: " << size << "px !important;\n"
        << "  line-height: " << lineHeight << " !important;\n"
        << "}\n";

    css << "span.verdad-inline-marker { display: none; }\n";
    css << "span.draft-number,\nh3.draft-chapter { color: " << cssHex(palette.accent) << "; }\n"
        << "span.draft-state,\ndiv.draft-note { color: " << cssHex(palette.mutedForeground)
        << "; }\n"
        << "div.draft-problem { color: " << cssHex(palette.danger) << "; }\n"
        << "span.review-number,\nh3.review-title,\nh4.review-heading { color: "
        << cssHex(palette.accent) << "; }\n"
        << "span.review-state,\ndiv.review-state,\nspan.review-gloss,\nspan.review-note,\n"
        << "div.review-note { color: " << cssHex(palette.mutedForeground) << "; }\n"
        << "div.review-problem { color: " << cssHex(palette.danger) << "; }\n"
        << "a.review-open,\na.review-greek-word { color: " << cssHex(palette.foreground)
        << "; }\n"
        << "a.review-link { color: " << cssHex(palette.link) << "; }\n"
        << "a.review-agreed { color: " << cssHex(palette.success) << "; }\n"
        << "a.review-add { color: " << cssHex(palette.mutedForeground) << "; }\n"
        // Tables don't take over the size of the text around them, as in old browsers.
        << "table.comparison,\ntable.agreed-words,\ntable.draft-log { font-size: " << size << "px; }\n"
        << "table.comparison th,\ntable.comparison td,\ntable.agreed-words td,\n"
           "table.draft-log th,\ntable.draft-log td { border-top: "
        << "1px solid " << cssHex(palette.border) << "; }\n"
        << "table.comparison th { color: " << cssHex(palette.accent) << "; }\n"
        << "div.review-selected,\ntr.review-selected td { background-color: "
        << cssHex(palette.tagBackground) << "; }\n";
    // This stylesheet wins over master.css and over inline styles. The current
    // verse gets its color from an "!important" inline style, so the colors of
    // verse text must not be "!important" here.
    if (appearanceSettings_.themeMode == ThemeMode::Light) {
        css << "body,\n"
            << "div.chapter,\n"
            << "div.verse,\n"
            << "div.commentary,\n"
            << "div.commentary-heading,\n"
            << "div.commentary-text,\n"
            << "div.dictionary,\n"
            << "div.general-book,\n"
            << "div.mag-lite,\n"
            << "div.mag,\n"
            << "div.help-doc,\n"
            << "div.daily-devotion-body,\n"
            << "div.module-preview,\n"
            << "div.link-preview,\n"
            << "div.chapter-heading,\n"
            << ".sechead,\n"
            << ".sectionhead,\n"
            << ".colophon,\n"
            << "table.module-preview-meta td.label,\n"
            << "div.daily-reading-summary,\n"
            << "div.daily-reading-summary .daily-reading-summary-empty,\n"
            << "div.mag-lite .mag-morph-label,\n"
            << "div.mag-lite .mag-defline,\n"
            << "div.mag-strongs,\n"
            << "div.mag-morph,\n"
            << "div.mag-def,\n"
            << "div.module-preview-about,\n"
            << "div.module-preview p.module-preview-summary {\n"
            << "  color: " << cssHex(palette.foreground) << ";\n"
            << "}\n";
    }
    if (appearanceSettings_.themeMode == ThemeMode::Dark) {
        css << "body {\n"
            << "  color: " << cssHex(palette.foreground) << " !important;\n"
            << "  background-color: " << cssHex(palette.contentBackground) << " !important;\n"
            << "}\n"
            << "div.mag-lite,\n"
            << "div.mag,\n"
            << "div.commentary,\n"
            << "div.commentary-heading,\n"
            << "div.dictionary,\n"
            << "div.general-book,\n"
            << "div.help-doc,\n"
            << "div.daily-devotion-body,\n"
            << "div.module-preview,\n"
            << "div.link-preview {\n"
            << "  color: " << cssHex(palette.foreground) << " !important;\n"
            << "}\n"
            << "div.mag-lite {\n"
            << "  background-color: " << cssHex(palette.contentBackground) << " !important;\n"
            << "}\n"
            << "sup.versenum,\n"
            << "span.chapnum,\n"
            << ".title,\n"
            << ".moduleHeader,\n"
            << ".testamentHeader,\n"
            << ".bookHeader,\n"
            << ".chapterHeader,\n"
            << "div.dictionary .entry-key,\n"
            << "div.link-preview .entry-key,\n"
            << "div.general-book .entry-key,\n"
            << "div.general-book-toc-title,\n"
            << "div.general-book-section h4,\n"
            << "div.module-preview h3,\n"
            << "div.module-preview-section-title,\n"
            << "div.help-doc h1,\n"
            << "div.help-doc h2,\n"
            << "h2.daily-devotion-heading,\n"
            << "div.mag-word,\n"
            << "div.mag-lite .mag-wordline,\n"
            << "div.mag-lite .mag-label,\n"
            << "div.preview-verse-ref > a.preview-verse-link,\n"
            << "div.commentary-gutter > a.versenum-link > span.commentary-versenum {\n"
            << "  color: " << cssHex(palette.accent) << " !important;\n"
            << "}\n"
            << "a.footnote,\n"
            << "a.noteMarker,\n"
            << "div.commentary a,\n"
            << "div.dictionary a,\n"
            << "div.general-book a,\n"
            << "div.help-doc a,\n"
            << "div.daily-reading-summary a,\n"
            << "div.module-preview a,\n"
            << "div.link-preview a,\n"
            << "div.mag-lite a[href],\n"
            << "a.preview-verse-link {\n"
            << "  color: " << cssHex(palette.link) << " !important;\n"
            << "}\n"
            << "a.strongs,\n"
            << "span.strongs,\n"
            << "span.verdad-inline-marker a.strongs,\n"
            << "span.verdad-inline-marker a.morph {\n"
            << "  color: inherit !important;\n"
            << "}\n"
            << "a.footnote:hover,\n"
            << "a.noteMarker:hover,\n"
            << "div.commentary a:hover,\n"
            << "div.dictionary a:hover,\n"
            << "div.general-book a:hover,\n"
            << "div.help-doc a:hover,\n"
            << "div.daily-reading-summary a:hover,\n"
            << "div.module-preview a:hover,\n"
            << "div.link-preview a:hover,\n"
            << "div.mag-lite a[href]:hover,\n"
            << "a.preview-verse-link:hover {\n"
            << "  color: " << cssHex(palette.linkHover) << " !important;\n"
            << "}\n"
            << "div.chapter-heading,\n"
            << ".colophon,\n"
            << "table.module-preview-meta td.label,\n"
            << "div.daily-reading-summary,\n"
            << "div.daily-reading-summary .daily-reading-summary-separator,\n"
            << "div.daily-reading-summary .daily-reading-summary-empty,\n"
            << "div.mag-lite .mag-morph-label,\n"
            << "div.mag-lite .mag-defline,\n"
            << "div.mag-lite .mag-translation-label,\n"
            << "div.mag-lite .mag-translation-gloss,\n"
            << "div.mag-lite .mag-translation-metadata,\n"
            << "div.mag-lite .mag-translation-attribution,\n"
            << "div.mag-strongs,\n"
            << "div.mag-morph,\n"
            << "div.mag-def,\n"
            << "span.verdad-inline-marker {\n"
            << "  color: " << cssHex(palette.mutedForeground) << " !important;\n"
            << "}\n"
            << "div.daily-reading-summary .daily-reading-summary-plan,\n"
            << "div.daily-reading-summary .daily-reading-summary-item-label {\n"
            << "  color: " << cssHex(palette.accent) << " !important;\n"
            << "}\n"
            << ".sechead,\n"
            << ".sectionhead,\n"
            << "div.module-preview-about,\n"
            << "div.module-preview p.module-preview-summary {\n"
            << "  color: " << cssHex(palette.foreground) << " !important;\n"
            << "}\n"
            << "span.searchhit,\n"
            << ".highlight {\n"
            << "  background-color: " << cssHex(palette.highlightBackground) << " !important;\n"
            << "  color: " << cssHex(palette.highlightText) << " !important;\n"
            << "}\n"
            << "div.parallel-col {\n"
            << "  border-right-color: " << cssHex(palette.border) << " !important;\n"
            << "}\n"
            << "div.interlinear-verse {\n"
            << "  border-bottom-color: " << cssHex(palette.border) << " !important;\n"
            << "}\n"
            << "span.interlinear-module,\n"
            << "a.interlinear-module-link,\n"
            << "i.interlinear-missing {\n"
            << "  color: " << cssHex(palette.mutedForeground) << " !important;\n"
            << "}\n"
            << "div.commentary-separator,\n"
            << "hr.daily-devotion-divider,\n"
            << "hr.entry-divider {\n"
            << "  border-top-color: " << cssHex(palette.border) << " !important;\n"
            << "}\n"
            << "div.commentary-verse.commentary-selected > div.commentary-gutter > a.versenum-link > span.commentary-versenum,\n"
            << "a.verse-tag {\n"
            << "  background-color: " << cssHex(palette.tagBackground) << " !important;\n"
            << "  border-color: " << cssHex(palette.tagBorder) << " !important;\n"
            << "  color: " << cssHex(palette.link) << " !important;\n"
            << "}\n"
            << "div.commentary-verse.commentary-selected > div.commentary-gutter > a.versenum-link:hover > span.commentary-versenum,\n"
            << "a.verse-tag:hover {\n"
            << "  background-color: " << cssHex(palette.tagHoverBackground) << " !important;\n"
            << "}\n"
            << "div.general-book-toc,\n"
            << "div.help-doc code {\n"
            << "  background: " << cssHex(palette.codeBackground) << " !important;\n"
            << "  border-color: " << cssHex(palette.border) << " !important;\n"
            << "  color: " << cssHex(palette.foreground) << " !important;\n"
            << "}\n"
            << "span.verdad-inline-marker {\n"
            << "  color: " << cssHex(palette.warning) << " !important;\n"
            << "}\n";
    }
    if (options.showWordsOfChristRed) {
        // The links stay "!important" in the dark theme, which has a color for
        // the links of notes above.
        const char* linkPriority =
            appearanceSettings_.themeMode == ThemeMode::Dark ? " !important" : "";
        css << ".wordsOfJesus,\n"
            << "span.wordsofchrist,\n"
            << ".wordsofchrist,\n"
            << ".jesusWords {\n"
            << "  color: " << cssHex(palette.wordsOfJesus) << ";\n"
            << "}\n"
            << ".wordsOfJesus a,\n"
            << "span.wordsofchrist a,\n"
            << ".wordsofchrist a,\n"
            << ".jesusWords a {\n"
            << "  color: " << cssHex(palette.wordsOfJesus) << linkPriority << ";\n"
            << "}\n";
    } else {
        css << ".wordsOfJesus,\n"
            << ".wordsOfJesus a,\n"
            << "span.wordsofchrist,\n"
            << "span.wordsofchrist a,\n"
            << ".wordsofchrist,\n"
            << ".wordsofchrist a,\n"
            << ".jesusWords,\n"
            << ".jesusWords a {\n"
            << "  color: inherit !important;\n"
            << "}\n";
    }
    if (options.showStrongsMarkers || options.showMorphMarkers) {
        css << "span.w { display: inline-table; vertical-align: top; text-align: center; white-space: nowrap; }\n";
        css << "span.w > span.wt { display: table-row; }\n";
    }
    if (options.showGlosses) {
        css << "span.w.glossed { display: inline-table; vertical-align: top; text-align: center; white-space: nowrap; }\n";
        css << "span.w.glossed > span.wt { display: table-row; }\n";
        // Long glosses wrap, so that the words stay close together.
        css << "span.w > span.verdad-inline-marker.gloss-marker { display: block; max-width: "
            << size * 8 << "px; color: " << cssHex(palette.mutedForeground) << " !important; }\n";
    }
    if (options.showTransliterations) {
        css << "span.w.transliterated { display: inline-table; vertical-align: top; text-align: center; white-space: nowrap; }\n";
        css << "span.w.transliterated > span.wt { display: table-row; }\n";
        css << "span.w > span.verdad-inline-marker.xlit-marker { display: block; color: "
            << cssHex(palette.mutedForeground) << " !important; }\n";
    }
    if (options.showStrongsMarkers) {
        css << "span.w > span.verdad-inline-marker.strongs-marker { display: table-row; margin-left: 0; line-height: 1.05; text-align: center; }\n";
    }
    if (options.showMorphMarkers) {
        css << "span.w > span.verdad-inline-marker.morph-marker { display: table-row; margin-left: 0; line-height: 1.05; text-align: center; }\n";
        css << "span.w > span.verdad-inline-marker.morph-marker em.morph { display: inline; }\n";
    }
    if (!options.showFootnoteMarkers) {
        css << "a.noteMarker:not(.crossReference), a.footnote:not(.crossReference) { display: none; }\n";
    }
    if (!options.showCrossReferenceMarkers) {
        css << "a.noteMarker.crossReference, a.footnote.crossReference { display: none; }\n";
    }
    if (appearanceSettings_.themeMode == ThemeMode::Dark) {
        css << ".verse-selected,\n"
            << ".verse-selected * {\n"
            << "  color: " << cssHex(palette.success) << " !important;\n"
            << "}\n";
    }

    return css.str();
}

/// Minimal suffix stripping — only remove suffixes that distinguish the regular
/// face of a family (where the bold variant uses a different naming convention).
/// E.g. "aakar medium" (regular) vs "aakar Bold", "CentSchbook BT Roman" vs
/// "CentSchbook BT Bold".  Weight/width variants like " Thin", " Narrow",
/// " Medium" are NOT stripped — they denote separate sub-families.
static std::string stripRegularSuffix(const char* name) {
    if (!name) return {};
    std::string s(name);
    static const char* suffixes[] = {
        " Regular", " medium", " Book", " Roman", nullptr
    };
    for (int i = 0; suffixes[i]; ++i) {
        size_t slen = std::strlen(suffixes[i]);
        if (s.size() > slen && s.compare(s.size() - slen, slen, suffixes[i]) == 0) {
            return s.substr(0, s.size() - slen);
        }
    }
    return s;
}

void VerdadApp::enumerateSystemFonts() {
    if (!systemFontFamilies_.empty() || !fontFamilyMap_.empty()) return;

    Fl_Font count = Fl::set_fonts("-*");

    std::set<std::string> families;

    // Build a name-based lookup: lowercase bold name → font index.
    std::unordered_map<std::string, Fl_Font> boldByName;
    for (Fl_Font f = 0; f < count; ++f) {
        int attrs = 0;
        const char* name = Fl::get_font_name(f, &attrs);
        if (!name || !name[0]) continue;
        // Only pure bold (attrs==1), not bold-italic (attrs==3).
        if (attrs != 1) continue;
        std::string lower(name);
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c) { return std::tolower(c); });
        if (boldByName.find(lower) == boldByName.end())
            boldByName[lower] = f;
    }

    // Build fontFamilyMap_ and boldVariantMap_ from regular fonts.
    for (Fl_Font f = 0; f < count; ++f) {
        int attrs = 0;
        const char* name = Fl::get_font_name(f, &attrs);
        if (!name || !name[0] || attrs != 0) continue;

        std::string familyName(name);
        if (familyName[0] == ' ') continue;

        // Font family list and name→index map.
        std::string lower = familyName;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c) { return std::tolower(c); });
        if (fontFamilyMap_.find(lower) == fontFamilyMap_.end())
            fontFamilyMap_[lower] = f;
        families.insert(familyName);

        // Find the bold variant by name: look up "name Bold" first.
        std::string boldTarget = lower + " bold";
        auto it = boldByName.find(boldTarget);
        if (it != boldByName.end()) {
            boldVariantMap_[f] = it->second;
            continue;
        }

        // Fallback: strip regular-only suffixes and retry.
        // E.g. "aakar medium" → "aakar" → look up "aakar bold".
        std::string stripped = stripRegularSuffix(name);
        if (stripped != familyName) {
            std::string strippedLower = stripped;
            std::transform(strippedLower.begin(), strippedLower.end(),
                           strippedLower.begin(),
                           [](unsigned char c) { return std::tolower(c); });
            std::string target2 = strippedLower + " bold";
            auto it2 = boldByName.find(target2);
            if (it2 != boldByName.end())
                boldVariantMap_[f] = it2->second;
        }
    }

    systemFontFamilies_.assign(families.begin(), families.end());
}

Fl_Font VerdadApp::fltkFontFromFamily(const std::string& family) const {
    if (fontFamilyMap_.empty()) {
        const_cast<VerdadApp*>(this)->enumerateSystemFonts();
    }

    std::string lower = family;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return std::tolower(c); });

    // Handle common aliases
    if (lower == "helvetica" || lower == "arial") lower = "sans";
    else if (lower == "times" || lower == "times new roman") lower = "serif";
    else if (lower == "courier" || lower == "courier new") lower = "monospace";

    auto it = fontFamilyMap_.find(lower);
    if (it != fontFamilyMap_.end()) return it->second;

    // Generic families are not guaranteed to appear in the enumerated system
    // font list (notably on Windows and macOS). Map them to FLTK's built-in
    // families, whose native backends provide per-glyph font fallback, before
    // attempting a substring match that could pick an unrelated font.
    if (lower == "sans" || lower == "sans-serif" ||
        lower == "system-ui" || lower == "ui-sans-serif") {
        return FL_HELVETICA;
    }
    if (lower == "serif" || lower == "ui-serif") {
        return FL_TIMES;
    }
    if (lower == "monospace" || lower == "mono" ||
        lower == "ui-monospace") {
        return FL_COURIER;
    }

    // Fallback: try partial match
    for (const auto& kv : fontFamilyMap_) {
        if (kv.first.find(lower) != std::string::npos ||
            lower.find(kv.first) != std::string::npos) {
            return kv.second;
        }
    }
    return FL_HELVETICA;
}

Fl_Font VerdadApp::boldFltkFont(Fl_Font regular) const {
    if (boldVariantMap_.empty() && fontFamilyMap_.empty()) {
        const_cast<VerdadApp*>(this)->enumerateSystemFonts();
    }

    auto it = boldVariantMap_.find(regular);
    if (it != boldVariantMap_.end()) return it->second;
    return regular;  // no bold variant found; return font unchanged
}

} // namespace verdad
