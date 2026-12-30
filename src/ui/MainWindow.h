#ifndef VERDAD_MAIN_WINDOW_H
#define VERDAD_MAIN_WINDOW_H

#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Menu_Bar.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Group.H>
#include <FL/Fl_Tile.H>
#include <FL/Fl_Tabs.H>
#include <memory>
#include <string>
#include <vector>
#include <chrono>
#include <unordered_map>

#include "ui/DailyWorkspaceState.h"

class Fl_Box;
class Fl_Hold_Browser;

namespace verdad {

class VerdadApp;
class LeftPane;
class BiblePane;
class RightPane;
class StyledTabs;
class HtmlWidget;
class AgreedWordsWindow;
class DraftWindow;
class TranslationWorkspace;

/// Main application window with left pane + tabbed Bible/Commentary workspaces.
class MainWindow : public Fl_Double_Window {
public:
    enum class RightPaneTab {
        Commentary,
        GeneralBooks,
        DevotionsPlans,
        Documents,
        Review,
    };

    struct StudyHistoryEntry {
        std::string module;
        std::string reference;
    };

    struct StudyTabState {
        std::string module;
        std::string book;
        int chapter = 1;
        int verse = 1;
        bool paragraphMode = false;
        bool parallelMode = false;
        bool interlinearMode = false;
        std::vector<std::string> parallelModules;
        int biblePaneWidth = 0;
        int bibleScrollY = -1;

        std::string commentaryModule;
        std::string commentaryReference;
        int commentaryScrollY = -1;
        std::string dictionaryModule;
        std::string dictionaryKey;
        std::vector<StudyHistoryEntry> history;
        int historyIndex = -1;
    };

    struct SessionState {
        int windowX = -1;
        int windowY = -1;
        int windowW = 1200;
        int windowH = 800;
        int leftPaneWidth = 300;
        int leftPanePreviewHeight = 150;
        int dictionaryPaneHeight = 0;
        int activeStudyTab = 0;
        RightPaneTab rightPaneTab = RightPaneTab::Commentary;
        std::string generalBookModule;
        std::string generalBookKey;
        std::string documentPath;
        DailyWorkspaceState dailyWorkspace;
        std::vector<StudyTabState> studyTabs;
    };

    MainWindow(VerdadApp* app, int W, int H, const char* title);
    ~MainWindow() override;

    /// Navigate to a verse reference in the active workspace tab
    void navigateTo(const std::string& reference);

    /// Navigate to a verse in a specific module in the active workspace tab
    void navigateTo(const std::string& module, const std::string& reference);

    /// Open a verse in a new study tab and activate it.
    void openInNewStudyTab(const std::string& module, const std::string& reference);

    /// Show commentary for a verse in the active workspace tab
    void showCommentary(const std::string& reference);
    void showCommentary(const std::string& module, const std::string& reference);
    void showCommentary(const std::string& module,
                        const std::string& reference,
                        const std::string& searchHighlight);

    /// Show dictionary entry in the active workspace tab
    void showDictionary(const std::string& key);
    void showDictionaryEntry(const std::string& module, const std::string& key);

    /// Show dictionary entry using the best default for the source module.
    void showDictionary(const std::string& key,
                        const std::string& contextModule);

    /// Show a general-book entry in the active workspace tab.
    void showGeneralBookEntry(const std::string& module, const std::string& key);
    void showGeneralBookEntry(const std::string& module,
                              const std::string& key,
                              const std::string& searchHighlight);

    /// Queue Mag viewer info update in the left pane preview.
    void showWordInfo(const std::string& word, const std::string& href,
                      const std::string& strong, const std::string& morph,
                      int screenX, int screenY,
                      const std::string& sourceModule = "");

    /// Immediately render Strong's/morph info into the left preview pane.
    void showWordInfoNow(const std::string& word, const std::string& href,
                         const std::string& strong, const std::string& morph,
                         const std::string& sourceModule = "");

    /// Cancel pending hover update (does not clear current MAG content).
    void hideWordInfo();

    /// Show search results in the left pane
    void showSearchResults(const std::string& query,
                           const std::string& moduleOverride = "");

    /// Show a short-lived status message in the bottom status bar.
    void showTransientStatus(const std::string& text, double seconds = 2.5);

    /// Say in the status bar that there is no such place in the Bible.
    void showReferenceNotFound(const std::string& reference);

    /// Add the Review tab if this user has a translation project, unless they
    /// don't want to see the translation tools.
    void offerReviewTab();

    /// Show or hide the Review tab and the window for drafting.
    void showTranslationTools(bool show);

    /// Show the Review tab, with this verse (BBCCCVVV) if there is one, or with
    /// the drafts of its chapter side by side.
    void reviewTranslation(int verse = 0, bool compare = false);

    /// Show the words that the translation should always translate alike, and
    /// begin with this one (a Strong's number) if there is one.
    void showAgreedWords(const std::string& strong = "");

    /// Called by BiblePane when module/book/chapter context changes.
    void updateActiveStudyTabLabel();

    /// Called by BiblePane after the active study tab's Bible context changes.
    void onBibleStudyContextChanged();

    /// Move backward through the active study tab history.
    void navigateHistoryBack();

    /// Move forward through the active study tab history.
    void navigateHistoryForward();

    /// Navigate to a history item selected from the Bible toolbar dropdown.
    void navigateToHistoryMenuIndex(int menuIndex);

    /// Get left pane
    LeftPane* leftPane() { return leftPane_; }

    /// Get active Bible pane
    BiblePane* biblePane() { return biblePane_; }

    /// Get active right pane
    RightPane* rightPane() { return rightPane_; }

    /// Give keyboard focus to the active Bible text, the default home for
    /// keys after navigation and toolbar use.
    void focusBiblePane();

    /// Refresh all panes
    void refresh();

    /// Re-render tag markers and highlights after tags or tag display
    /// settings change. Cached Bible documents in other tabs are dropped so
    /// they re-render when shown.
    void refreshTagDecorations(bool refreshTagPanel = true);

    /// Fill the lists of modules again. Tabs that show a Bible that was
    /// removed get another one instead.
    void bibleModulesChanged(const std::vector<std::string>& removed,
                             const std::string& instead);

    /// Some verses of a Bible were changed, on the screen or elsewhere.
    void bibleTextChanged(const std::string& module, bool onScreen);

    /// Apply UI font and text rendering style settings.
    void applyAppearanceSettings(Fl_Font appFont,
                                 int appFontSize,
                                 const std::string& textCssOverride);

    /// Refresh comparison views and discard cached Bible documents after their
    /// global companion-module settings change.
    void applyBibleSettings();

    /// Ensure the window has at least one study tab.
    void ensureDefaultStudyTab();

    /// True when session state has created at least one study tab.
    bool hasStudyTabs() const { return !studyTabs_.empty(); }

    /// Capture all session-restorable state.
    SessionState captureSessionState();

    /// Restore session state (window geometry, splitters, study tabs and pane state).
    void restoreSessionState(const SessionState& state);

protected:
    void resize(int X, int Y, int W, int H) override;
    int handle(int event) override;

private:
    struct HtmlDocBuffer {
        std::shared_ptr<void> doc;
        std::string html;
        std::string baseUrl;
        int scrollY = 0;
        int contentHeight = 0;
        int renderWidth = 0;
        int storedSelectedVerse = 0;
        bool scrollbarVisible = false;
        bool valid = false;
    };

    struct RightDocBuffers {
        HtmlDocBuffer commentary;
        HtmlDocBuffer dictionary;
    };

    struct PendingWordInfo {
        std::string word;
        std::string href;
        std::string strong;
        std::string morph;
        std::string sourceModule;
        int tabIndex = -1;
    };

    struct StudyContext {
        Fl_Group* tabGroup = nullptr;
        StudyTabState state;
        HtmlDocBuffer bibleBuffer;
        RightDocBuffers rightBuffer;
        bool hasBibleBuffer = false;
        bool hasRightBuffer = false;
        uint64_t lastUsed = 0;  ///< Monotonic counter for LRU eviction
    };

    VerdadApp* app_;

    // Menu bar
    Fl_Menu_Bar* menuBar_;
    Fl_Box* statusBar_;

    // Top-level layout
    Fl_Tile* mainTile_;
    LeftPane* leftPane_;
    Fl_Group* studyArea_;
    Fl_Button* newStudyTabButton_;
    StyledTabs* studyTabsWidget_;
    Fl_Tile* contentTile_;

    // Active workspace panes
    BiblePane* biblePane_;
    RightPane* rightPane_;

    // All workspace tabs
    std::vector<StudyContext> studyTabs_;
    int activeStudyTab_ = -1;
    Fl_Widget* appliedStudyTabGroup_ = nullptr;
    uint64_t tabUseCounter_ = 0;
    static constexpr int kMaxStudyHistoryEntries = 30;
    bool applyingTabState_ = false;
    bool suppressHistoryRecording_ = false;
    bool appearanceApplied_ = false;
    Fl_Font lastAppliedAppFont_ = FL_HELVETICA;
    int lastAppliedAppFontSize_ = 12;
    std::string lastAppliedTextCss_;
    bool lastAppliedDarkTheme_ = false;

    // Delayed hover state for MAG updates
    PendingWordInfo pendingWordInfo_;
    bool hoverDelayScheduled_ = false;

    bool tabCacheEvictionScheduled_ = false;
    bool statusPollScheduled_ = false;
    bool semanticIndexingObserved_ = false;
    bool dailyDateCheckScheduled_ = false;
    bool userDataSyncPollScheduled_ = false;
    std::string lastDailyDateIso_;
    std::string lastStatusBarText_;
    std::string transientStatusText_;
    std::string observedSemanticLanguage_;
    std::string observedSemanticModule_;
    std::chrono::steady_clock::time_point transientStatusUntil_{};
    std::unordered_map<std::string, std::string> userDataSnapshot_;
    std::unordered_map<std::string, std::string> pendingUserDataSnapshot_;
    std::vector<std::string> pendingUserDataChangedPaths_;
    std::chrono::steady_clock::time_point pendingUserDataChangeSince_{};
    bool pendingUserDataChange_ = false;

    /// Add a new Bible/Commentary workspace tab.
    void addStudyTab(const std::string& module,
                     const std::string& book,
                     int chapter,
                     int verse = 1);

    /// Duplicate the currently active workspace tab.
    void duplicateActiveStudyTab();

    /// Close the currently active workspace tab.
    void closeActiveStudyTab();

    /// Close a specific study tab by its widget pointer.
    void closeStudyTab(Fl_Widget* tabGroup);

    /// Remove all study tabs and reset active pointers.
    void clearStudyTabs();

    /// Activate a workspace tab by index.
    void activateStudyTab(int index);

    /// Build a label like "KJV:Gen 1:1" for the given tab state.
    std::string studyTabLabel(const StudyTabState& state) const;
    std::string historyEntryLabel(const StudyHistoryEntry& entry) const;
    StudyHistoryEntry currentBibleHistoryEntry() const;
    StudyHistoryEntry historyEntryFromState(const StudyTabState& state) const;
    void normalizeStudyHistory(StudyTabState& state);
    void ensureStudyTabHistorySeeded(StudyTabState& state);
    void recordActiveStudyHistory();
    void syncBibleHistoryUi();
    void navigateToHistoryIndex(int index);

    /// Capture current shared pane state into the given tab context.
    void captureStudyTabState(int index);

    /// Capture current shared pane state into the active tab context.
    void captureActiveTabState();

    /// Move current rendered pane buffers into the given tab context for fast restore.
    void captureStudyTabDisplayBuffers(int index);

    /// Move current rendered pane buffers into the active tab context for fast restore.
    void captureActiveTabDisplayBuffers();

    /// Evict litehtml doc from least-recently-used tabs to limit memory.
    void evictOldTabSnapshots();

    /// Apply a tab context into the shared Bible/Right panes.
    void applyTabState(int index);

    /// Update bottom status bar text.
    void updateStatusBar();

    /// Periodic status poll callback.
    static void onStatusPoll(void* data);

    /// Refresh daily devotional/plan dates when the local date changes.
    void checkDailyDateRollover();
    static void onDailyDateCheck(void* data);
    void resetUserDataMonitorSnapshot();
    void pollUserDataSyncChanges();
    void applyUserDataSyncChanges();
    static void onUserDataSyncPoll(void* data);

    /// Schedule eviction of old tab render buffers after the current UI work.
    void scheduleTabSnapshotEviction();

    /// Timeout callback used to evict old tab render buffers after tab switch.
    static void onDeferredTabSnapshotEviction(void* data);

    /// Apply the currently queued word info to the MAG viewer.
    void applyPendingWordInfo();

    /// FLTK timeout callback used for delayed MAG updates.
    static void onHoverDelayTimeout(void* data);

    /// Ensure the shared pane state matches the tab widget's selected child.
    void syncStudyTabSelection();

    /// Callback when study tabs selection changes.
    static void onStudyTabChange(Fl_Widget* w, void* data);
    static void onDeferredDocumentRestore(void* data);

    /// Layout tab header controls (+, tabs, close).
    void layoutStudyTabHeader();

    /// Build the menu bar
    void buildMenu();
    bool requestClose();
    bool exportSettingsArchive(const std::string& archivePath,
                               std::string& errorMessage);
    bool importSettingsArchive(const std::string& archivePath,
                               std::string& errorMessage);
    void scheduleDeferredDocumentRestore(const std::string& path,
                                         bool documentsTabActive);
    void restoreDeferredDocumentSession();

    // Menu callbacks
    static void onWindowClose(Fl_Widget* w, void* data);
    static void onFileQuit(Fl_Widget* w, void* data);
    static void onFileModuleManager(Fl_Widget* w, void* data);
    static void onFileNewDocument(Fl_Widget* w, void* data);
    static void onFileSaveDocument(Fl_Widget* w, void* data);
    static void onFileExportDocumentOdt(Fl_Widget* w, void* data);
    static void onToolsImportFiles(Fl_Widget* w, void* data);
    static void onToolsTranslation(Fl_Widget* w, void* data);
    void updateTranslationMenu();
    void restoreReviewTab();
    static void onToolsDraftWithAi(Fl_Widget* w, void* data);
    static void onToolsAgreedWords(Fl_Widget* w, void* data);
    TranslationWorkspace& translation();
    static void onToolsImportSettings(Fl_Widget* w, void* data);
    static void onToolsExportSettings(Fl_Widget* w, void* data);
    static void onViewParallel(Fl_Widget* w, void* data);
    static void onViewSettings(Fl_Widget* w, void* data);
    static void onViewNewStudyTab(Fl_Widget* w, void* data);
    static void onViewCloseStudyTab(Fl_Widget* w, void* data);
    static void onHelpSearch(Fl_Widget* w, void* data);
    static void onHelpTranslation(Fl_Widget* w, void* data);
    static void onHelpAbout(Fl_Widget* w, void* data);

    /// Show a help file of the data folder, at one of its topics if one is given.
    void showHelpWindow(const std::string& file, const std::string& topic = "");
    void selectHelpTopic(int index);
    static void onHelpTopicSelect(Fl_Widget* w, void* data);

    std::shared_ptr<TranslationWorkspace> translation_;
    std::unique_ptr<DraftWindow> draftWindow_;
    std::unique_ptr<AgreedWordsWindow> agreedWordsWindow_;
    Fl_Double_Window* searchHelpWindow_ = nullptr;
    Fl_Hold_Browser* searchHelpTopicBrowser_ = nullptr;
    HtmlWidget* searchHelpHtml_ = nullptr;
    std::vector<std::pair<std::string, std::string>> searchHelpTopics_;
    std::string searchHelpDocumentHtml_;
    std::string pendingDocumentRestorePath_;
    bool pendingDocumentsTabActive_ = false;
    bool documentRestoreScheduled_ = false;
};

} // namespace verdad

#endif // VERDAD_MAIN_WINDOW_H
