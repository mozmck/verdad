#ifndef VERDAD_APP_H
#define VERDAD_APP_H

#include <array>
#include <cstddef>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include <FL/Enumerations.H>

#include "translation/WikDictManager.h"

namespace verdad {

class SwordManager;
class SearchIndexer;
class SemanticSearchService;
class TagManager;
class ReadingPlanManager;
class ImportedModuleManager;
class MainWindow;
class ModuleCatalog;

/// The kinds of modules that are remembered when they are chosen from a list.
enum class RecentModules { Bibles, Commentaries, Dictionaries, GeneralBooks };

enum class SearchAssistanceMode {
    Exact,
    Spelling,
    Synonyms,
    Smart,
};

enum class SearchResultSort {
    Relevance,
    Canonical,
    Module,
};

/// Main application class - owns all managers and the main window
class VerdadApp {
public:
    enum class UserDataDirectoryMode {
        UseExisting,
        CopyCurrentData,
    };

    enum class ThemeMode {
        Light,
        Dark,
    };

    struct ThemePalette {
        ThemeMode mode = ThemeMode::Light;
        Fl_Color appBackground = fl_rgb_color(0xec, 0xef, 0xf2);
        Fl_Color panelBackground = fl_rgb_color(0xfe, 0xfe, 0xfe);
        Fl_Color contentBackground = fl_rgb_color(0xfe, 0xfe, 0xfe);
        Fl_Color foreground = FL_BLACK;
        Fl_Color mutedForeground = fl_rgb_color(0x55, 0x55, 0x55);
        Fl_Color subtleForeground = fl_rgb_color(0x7b, 0x87, 0x92);
        Fl_Color border = fl_rgb_color(0xd3, 0xdd, 0xe6);
        Fl_Color selectionBackground = fl_rgb_color(0x4b, 0x7f, 0xb8);
        Fl_Color inactiveSelectionBackground = fl_rgb_color(0xa9, 0xc1, 0xde);
        Fl_Color accent = fl_rgb_color(0x1a, 0x52, 0x76);
        Fl_Color accentHover = fl_rgb_color(0x27, 0x4d, 0x68);
        Fl_Color link = fl_rgb_color(0x1a, 0x52, 0x76);
        Fl_Color linkHover = fl_rgb_color(0x27, 0x4d, 0x68);
        Fl_Color wordsOfJesus = fl_rgb_color(0xcc, 0x00, 0x00);
        Fl_Color success = fl_rgb_color(0x1f, 0x7f, 0x1f);
        Fl_Color successBackground = fl_rgb_color(0xe8, 0xf7, 0xec);
        Fl_Color warning = fl_rgb_color(0x7a, 0x5a, 0x0a);
        Fl_Color warningBackground = fl_rgb_color(0xff, 0xf3, 0xbf);
        Fl_Color danger = fl_rgb_color(0xb4, 0x50, 0x28);
        Fl_Color dangerBackground = fl_rgb_color(0xfc, 0xee, 0xe8);
        Fl_Color tagBackground = fl_rgb_color(0xe0, 0xe8, 0xf0);
        Fl_Color tagBorder = fl_rgb_color(0xc0, 0xd0, 0xe0);
        Fl_Color tagHoverBackground = fl_rgb_color(0xc0, 0xd0, 0xe0);
        Fl_Color codeBackground = fl_rgb_color(0xf2, 0xf5, 0xf7);
        Fl_Color highlightBackground = fl_rgb_color(0xff, 0xff, 0x80);
        Fl_Color highlightText = FL_BLACK;
        Fl_Color editorRule = fl_rgb_color(0x78, 0x78, 0x78);
        Fl_Color calendarCurrentMonthBackground = fl_rgb_color(0xfa, 0xfa, 0xfa);
        Fl_Color calendarOtherMonthBackground = fl_rgb_color(0xf0, 0xf0, 0xf0);
        Fl_Color calendarHeaderText = fl_rgb_color(0x55, 0x55, 0x55);
        Fl_Color calendarOtherMonthText = fl_rgb_color(0x8c, 0x8c, 0x8c);
        Fl_Color calendarGrid = fl_rgb_color(0xd2, 0xd2, 0xd2);
        Fl_Color calendarTodayOutline = fl_rgb_color(0x2e, 0x6f, 0xbf);
        Fl_Color calendarRangeOutline = fl_rgb_color(0x1e, 0x53, 0x99);
        Fl_Color calendarSelectedOutline = fl_rgb_color(0x0c, 0x3a, 0x71);
    };

    struct AppearanceSettings {
        std::string language;  // empty for the system's; takes effect after a restart
        ThemeMode themeMode = ThemeMode::Light;
        std::string appFontName = "Sans";
        int appFontSize = 14;
        std::string textFontFamily = "DejaVu Serif";
        int textFontSize = 14;
        double textLineHeight = 1.2;
        int browserLineSpacing = 0;
        int hoverDelayMs = 1000;
        int editorIndentWidth = 4;
        double editorLineHeight = 1.2;
    };

    struct PreviewDictionarySettings {
        std::string greekModule = "StrongsRealGreek";
        std::string hebrewModule = "StrongsRealHebrew";
        std::unordered_map<std::string, std::string> languageModules;
    };

    struct OptionDisplaySettings {
        bool showWordsOfChristRed = true;
        bool showStrongsMarkers = false;
        bool showMorphMarkers = false;
        /// Short meanings below the words of Bibles that have them.
        bool showGlosses = false;
        /// Transliterations below the words of Bibles that have them.
        bool showTransliterations = false;
        bool showFootnoteMarkers = true;
        bool showCrossReferenceMarkers = true;
        /// Highlight tagged verses with their tag's highlight color.
        bool highlightTaggedVerses = false;
        /// Marker color for tags left on the default color ("#rrggbb").
        std::string defaultTagColor = "#4a86c8";
        /// Highlight color for tags left on the default color; "" = none.
        std::string defaultTagHighlightColor;
    };

    struct BibleSettings {
        static constexpr std::size_t kMaxDefaultParallelCompanions = 6;
        /// Interlinear view shows the first parallel modules: the main Bible
        /// plus up to this many companions.
        static constexpr std::size_t kMaxInterlinearCompanions = 3;

        /// Ordered companion modules added after the main Bible when a tab
        /// first enters parallel or interlinear view.
        std::vector<std::string> defaultParallelModules;
    };

    struct ModuleManagerSettings {
        std::string languageFilter = "en";
        int installTimeoutMillis = 0;
        bool showRemoteNetworkWarning = true;
        bool hasSelectedSources = false;
        std::vector<std::string> selectedSources;
        /// The default sources that were shown once. The first two are older than this list.
        std::vector<std::string> knownDefaultSources = {"CrossWire", "Xiphos"};
    };

    struct SearchSettings {
        SearchAssistanceMode assistanceMode = SearchAssistanceMode::Smart;
        SearchResultSort resultSort = SearchResultSort::Relevance;
        bool semanticSearchEnabled = false;
        std::unordered_map<std::string, std::string> semanticReferenceModules;
    };

    enum class TranslationTools { IfThereIsAProject, Show, Hide };

    /// The translation project last used on this computer.
    struct TranslationProjectSettings {
        std::string projectPath;
        std::string person;  // the user's name in the history of projects
        /// Bibles shown beside a verse that is reviewed.
        std::vector<std::string> bibles;
        bool biblesChosen = false;  // otherwise Verdad picks them
        /// Put approved verses into a Bible module.
        bool makeBible = true;
        TranslationTools tools = TranslationTools::IfThereIsAProject;
    };

    VerdadApp();
    ~VerdadApp();

    /// Initialize the application. Returns true on success.
    bool initialize(int argc, char* argv[]);

    /// Run the application event loop. Returns exit code.
    int run();

    /// Get the SWORD manager
    SwordManager& swordManager() { return *swordMgr_; }
    const SwordManager& swordManager() const { return *swordMgr_; }

    /// Get the tag manager
    TagManager& tagManager() { return *tagMgr_; }

    /// Get the reading plan manager.
    ReadingPlanManager& readingPlanManager() { return *readingPlanMgr_; }
    const ReadingPlanManager& readingPlanManager() const { return *readingPlanMgr_; }

    /// Get the imported file/module manager.
    ImportedModuleManager& importedModuleManager() { return *importedModuleMgr_; }
    const ImportedModuleManager& importedModuleManager() const { return *importedModuleMgr_; }

    /// Get the search indexer (may be nullptr if initialization failed)
    SearchIndexer* searchIndexer() { return searchIndexer_.get(); }
    const SearchIndexer* searchIndexer() const { return searchIndexer_.get(); }

    SemanticSearchService* semanticSearch() { return semanticSearch_.get(); }
    const SemanticSearchService* semanticSearch() const { return semanticSearch_.get(); }

    /// Get the main window
    MainWindow* mainWindow() { return mainWindow_.get(); }

    /// Get application data directory
    std::string getDataDir() const;

    /// The folder with the translations of Verdad's texts.
    std::string languageDir() const;

    /// Get application config directory
    std::string getConfigDir() const;

    /// Get syncable user-generated data directory.
    std::string getUserDataDir() const;

    /// Return the default user-generated data directory.
    std::string getDefaultUserDataDir() const;

    /// Get studypad directory under the user-generated data directory.
    std::string getStudypadDir() const;

    /// Return true if a directory appears to contain Verdad user data.
    bool userDataDirectoryHasData(const std::string& directory) const;

    /// Make a stored session path absolute under the current user-data directory.
    std::string resolveUserDataPath(const std::string& storedPath) const;

    /// Store a path relative to the current user-data directory when possible.
    std::string makeUserDataRelativePath(const std::string& path) const;

    /// Switch the active user-data directory.
    bool setUserDataDir(const std::string& directory,
                        UserDataDirectoryMode mode,
                        std::string& errorMessage);

    /// Get the singleton instance
    static VerdadApp* instance() { return instance_; }

    /// Refresh searchable-module metadata and queue background indexing.
    void refreshSearchIndexCatalog(bool prioritizeActiveBible = false);

    /// Current appearance settings.
    const AppearanceSettings& appearanceSettings() const { return appearanceSettings_; }

    /// Current application theme palette.
    const ThemePalette& themePalette() const { return themePalette_; }

    /// Return true when the current appearance theme is dark.
    bool isDarkTheme() const { return appearanceSettings_.themeMode == ThemeMode::Dark; }

    /// Update appearance settings and apply them immediately.
    void setAppearanceSettings(const AppearanceSettings& settings);

    /// Current Strong's preview dictionary preferences.
    const PreviewDictionarySettings& previewDictionarySettings() const {
        return previewDictionarySettings_;
    }

    /// Update default Greek/Hebrew Strong's preview dictionaries.
    void setPreviewDictionarySettings(const PreviewDictionarySettings& settings);

    /// Current offline hover-translation preferences.
    const OfflineTranslationSettings& offlineTranslationSettings() const {
        return offlineTranslationSettings_;
    }

    /// Update offline hover-translation preferences and rescan dictionaries.
    void setOfflineTranslationSettings(const OfflineTranslationSettings& settings);

    /// Return the configured folder or the platform default when unset.
    std::string effectiveOfflineTranslationDictionaryDirectory() const;

    /// Rescan the effective offline dictionary folder.
    const WikDictScanReport& rescanOfflineTranslations();

    /// Current WikDict manager and latest scan status.
    WikDictManager& wikDictManager() { return *wikDictMgr_; }
    const WikDictManager& wikDictManager() const { return *wikDictMgr_; }
    const WikDictScanReport& offlineTranslationScanReport() const {
        return offlineTranslationScanReport_;
    }

    /// Return the cached language metadata for an installed module.
    std::string sourceLanguageForModule(const std::string& moduleName) const;

    /// Return the effective preview dictionary for a Strong's language prefix.
    std::string preferredPreviewDictionary(char strongPrefix) const;

    /// List installed Strong's-capable lexicons for a Greek/Hebrew prefix.
    std::vector<std::string> strongsDictionaryModules(char strongPrefix) const;

    /// List installed word dictionaries for the given source language code.
    std::vector<std::string> wordDictionaryModules(
        const std::string& languageCode) const;

    /// Return the effective default dictionary for plain-word lookups.
    std::string preferredWordDictionary(const std::string& languageCode) const;

    /// Resolve configured UI font to FLTK font enum.
    Fl_Font appFont() const;
    Fl_Font textEditorFont() const;
    Fl_Font boldTextEditorFont() const;

    /// Current Bible display option settings.
    const OptionDisplaySettings& optionDisplaySettings() const {
        return optionDisplaySettings_;
    }

    /// Update Bible display option settings and apply them immediately.
    void setOptionDisplaySettings(const OptionDisplaySettings& settings);

    /// Current default companion modules for parallel and interlinear views.
    const BibleSettings& bibleSettings() const { return bibleSettings_; }

    /// Update the default companion modules used by Bible comparison views.
    void setBibleSettings(const BibleSettings& settings);

    /// The modules of a kind that were chosen last from a list, the latest first.
    const std::vector<std::string>& recentModules(RecentModules kind) const {
        return recentModules_[static_cast<std::size_t>(kind)];
    }

    /// Remember that a module was chosen from a list, and the one that it replaced.
    void addRecentModule(RecentModules kind, const std::string& chosen,
                         const std::string& previous = "");

    /// Build runtime CSS overrides for HTML-rendered text panes.
    std::string textStyleOverrideCss() const;

    /// Current Module Manager filter preferences.
    const ModuleManagerSettings& moduleManagerSettings() const {
        return moduleManagerSettings_;
    }

    /// Update Module Manager filter preferences.
    void setModuleManagerSettings(const ModuleManagerSettings& settings);

    /// The size that the user last gave to a window, or 0 x 0. The windows
    /// use it through WindowSizeKeeper.
    std::pair<int, int> windowSize(const std::string& window) const;
    void setWindowSize(const std::string& window, int width, int height);

    /// The module lists of all sources, kept for as long as Verdad runs.
    ModuleCatalog& moduleCatalog();

    /// Current search assistance defaults.
    const SearchSettings& searchSettings() const { return searchSettings_; }
    SearchAssistanceMode searchAssistanceMode() const {
        return searchSettings_.assistanceMode;
    }

    /// Update search assistance defaults.
    void setSearchSettings(const SearchSettings& settings);
    void setSearchAssistanceMode(SearchAssistanceMode mode);

    /// Current translation project settings.
    const TranslationProjectSettings& translationProjectSettings() const {
        return translationProjectSettings_;
    }

    /// Update the translation project settings.
    void setTranslationProjectSettings(const TranslationProjectSettings& settings) {
        translationProjectSettings_ = settings;
    }

    /// Load preferences from a specific file. When preserveLayout is true,
    /// imported window geometry, splitter sizes, and pane scroll positions
    /// are ignored in favor of the current session layout.
    bool loadPreferencesFromFile(const std::string& prefFile,
                                 bool preserveLayout = false);

    /// Save current preferences and session state to disk.
    void savePreferences();

    /// Get sorted list of available system font family names.
    const std::vector<std::string>& systemFontFamilies() const;

    /// Look up an FLTK font index by family name.  Returns FL_HELVETICA if not found.
    Fl_Font fltkFontFromFamily(const std::string& family) const;

    /// Return the bold variant of a given FLTK font index.
    Fl_Font boldFltkFont(Fl_Font regular) const;

private:
    static VerdadApp* instance_;

    std::unique_ptr<SwordManager> swordMgr_;
    std::unique_ptr<SearchIndexer> searchIndexer_;
    std::unique_ptr<SemanticSearchService> semanticSearch_;
    std::unique_ptr<TagManager> tagMgr_;
    std::unique_ptr<ReadingPlanManager> readingPlanMgr_;
    std::unique_ptr<ImportedModuleManager> importedModuleMgr_;
    std::unique_ptr<WikDictManager> wikDictMgr_;
    std::unique_ptr<MainWindow> mainWindow_;
    AppearanceSettings appearanceSettings_;
    PreviewDictionarySettings previewDictionarySettings_;
    OfflineTranslationSettings offlineTranslationSettings_;
    WikDictScanReport offlineTranslationScanReport_;
    OptionDisplaySettings optionDisplaySettings_;
    BibleSettings bibleSettings_;
    std::array<std::vector<std::string>, 4> recentModules_;  // for each RecentModules
    ModuleManagerSettings moduleManagerSettings_;
    std::map<std::string, std::pair<int, int>> windowSizes_;
    std::unique_ptr<ModuleCatalog> moduleCatalog_;
    SearchSettings searchSettings_;
    TranslationProjectSettings translationProjectSettings_;
    std::string userDataDir_;
    ThemePalette themePalette_;
    std::vector<std::string> systemFontFamilies_;
    /// Map from family name (lowercase) to FLTK font index
    std::unordered_map<std::string, Fl_Font> fontFamilyMap_;
    /// Map from regular font index to bold font index
    std::unordered_map<Fl_Font, Fl_Font> boldVariantMap_;
    std::unordered_map<std::string, std::string> moduleLanguageByName_;

    /// Ensure config directory exists
    void ensureConfigDir();

    /// Ensure the configured user-data directory exists.
    bool ensureUserDataDir();

    /// Load only what is needed before the user's databases and the first window are
    /// opened: the user-data directory and the language.
    void loadEarlyPreferences();

    /// Load the texts in the language that the user chose, or that the system has.
    void startLanguage();

    /// Enumerate all system fonts (called once during init)
    void enumerateSystemFonts();

    /// Load user preferences
    bool loadPreferences();

    /// Apply the configured light/dark palette to FLTK and cache theme colors.
    void applyThemePalette(ThemeMode mode);

    /// Apply parsed preference data to the running app.
    bool applyPreferencesMap(const std::unordered_map<std::string, std::string>& prefs,
                             bool preserveLayout);

    /// Refresh cached module language metadata after SWORD catalog changes.
    void refreshModuleLanguageCache();
};

} // namespace verdad

#endif // VERDAD_APP_H
