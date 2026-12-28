#ifndef VERDAD_RIGHT_PANE_H
#define VERDAD_RIGHT_PANE_H

#include <FL/Fl_Group.H>
#include <FL/Fl_Scroll.H>
#include <FL/Fl_Tabs.H>
#include <FL/Fl_Tile.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Multiline_Input.H>
#include <FL/Fl_Tree.H>
#include <FL/Enumerations.H>
#include <memory>
#include <string>
#include <vector>
#include <deque>
#include <unordered_map>

#include "reading/DateUtils.h"
#include "reading/ReadingPlanManager.h"
#include "tags/TagManager.h"
#include "sword/SwordManager.h"
#include "ui/DailyWorkspaceState.h"

namespace verdad {

class VerdadApp;
class HtmlWidget;
class HtmlEditorWidget;
class FilterableChoiceWidget;
class MonthCalendarWidget;
class ReviewPanel;
class TranslationWorkspace;

struct DailyReadingPlanChoiceItem {
    enum class Kind {
        EditablePlan,
        SwordModule,
    };

    Kind kind = Kind::EditablePlan;
    int planId = 0;
    std::string moduleName;
};

struct SwordReadingPlanTemplateDay {
    int sequenceNumber = 0;
    std::string moduleKey;
};

/// Right pane for commentary, dictionary, and general books.
/// Commentary/General Books are top tabs; dictionary is a resizable bottom pane.
class RightPane : public Fl_Group {
public:
    enum class TopTab {
        Commentary,
        GeneralBooks,
        DevotionsPlans,
        Documents,
        Review,
    };

    struct HtmlState {
        std::shared_ptr<void> doc;
        std::string html;
        std::string baseUrl;
        int scrollY = 0;
        int contentHeight = 0;
        int renderWidth = 0;
        bool scrollbarVisible = false;
        bool valid = false;
    };

    struct DisplayBuffer {
        HtmlState commentary;
        HtmlState dictionary;
    };

    RightPane(VerdadApp* app, int X, int Y, int W, int H);
    ~RightPane() override;

    /// Show commentary for a verse reference
    void showCommentary(const std::string& reference);

    /// Show commentary using a specific module
    void showCommentary(const std::string& moduleName, const std::string& reference);
    void showCommentary(const std::string& moduleName,
                        const std::string& reference,
                        const std::string& searchHighlight);

    /// Show a dictionary/lexicon entry
    void showDictionaryEntry(const std::string& key);

    /// Show a dictionary entry using the best default for a source module.
    void showDictionaryLookup(const std::string& key,
                              const std::string& contextModule);

    /// Show a dictionary entry in a specific module
    void showDictionaryEntry(const std::string& moduleName, const std::string& key);

    /// Show a general book entry
    void showGeneralBookEntry(const std::string& key);

    /// Show a general book entry in a specific module
    void showGeneralBookEntry(const std::string& moduleName, const std::string& key);
    void showGeneralBookEntry(const std::string& moduleName,
                              const std::string& key,
                              const std::string& searchHighlight);

    /// Tag the current commentary/general-book selection.
    void tagCurrentCommentarySelection(const std::string& selectionText);
    void tagCurrentGeneralBookSelection(const std::string& selectionText);

    /// Set the current commentary module.
    /// When activateCurrentVerse is true, load the module at the active Bible verse.
    void setCommentaryModule(const std::string& moduleName,
                             bool activateCurrentVerse = false);

    /// Set the current dictionary module
    void setDictionaryModule(const std::string& moduleName,
                             bool loadKeys = true);

    /// Set the current general book module
    void setGeneralBookModule(const std::string& moduleName,
                              bool loadToc = true);

    /// Current commentary module
    const std::string& currentCommentaryModule() const { return currentCommentary_; }

    /// Current commentary reference
    const std::string& currentCommentaryReference() const { return currentCommentaryRef_; }

    /// Current dictionary module
    const std::string& currentDictionaryModule() const { return currentDictionary_; }

    /// Current dictionary key
    const std::string& currentDictionaryKey() const { return currentDictKey_; }

    /// Current general book module
    const std::string& currentGeneralBookModule() const { return currentGeneralBook_; }

    /// Current general book key
    const std::string& currentGeneralBookKey() const { return currentGeneralBookKey_; }

    /// Legacy naming kept for session compatibility.
    /// Returns true if the secondary tab is active (now General Books), false for Commentary.
    bool isDictionaryTabActive() const;
    TopTab currentTopTab() const { return visibleTopTab(); }

    bool isDocumentsTabActive() const;
    void setDocumentsTabActive(bool active);

    /// Add the Review tab, for people who work on a translation.
    void addReviewTab(std::shared_ptr<TranslationWorkspace> workspace);
    /// Null until the tab is added.
    ReviewPanel* reviewPanel() const { return reviewPanel_; }
    void showReviewTab();
    void removeReviewTab();
    const std::string& currentDocumentPath() const { return currentDocumentPath_; }

    bool isDevotionsPlansTabActive() const;
    void setDevotionsPlansTabActive(bool active);
    void setDailyDevotionModule(const std::string& moduleName,
                                bool activateTab = false);
    void setDailyReadingPlanModule(const std::string& moduleName,
                                   bool activateTab = false);
    DailyWorkspaceState currentDailyWorkspaceState() const;
    void setDailyWorkspaceState(const DailyWorkspaceState& state);
    /// Move Daily workspace dates to today's devotional and completion-aware plan day.
    void refreshDailyDatesForToday();
    std::string selectedDailyReadingPlanLabel() const;
    std::string selectedDailyReadingPlanSummaryHtml(const std::string& dateIso,
                                                    bool includePlanLabel = true) const;

    bool newDocument();
    bool openDocument(const std::string& path, bool activateTab);
    bool saveDocument();
    bool exportDocumentToOdt();
    bool maybeSaveDocumentChanges();
    bool currentDocumentHasUnsavedChanges() const;
    void refreshDocumentsForExternalChange(bool reloadCurrentDocument);
    std::string saveCurrentDocumentConflictCopy();
    void onUserDataDirectoryChanged(const std::string& oldDirectory,
                                    const std::string& newDirectory);

    /// Legacy naming kept for session compatibility.
    /// Select visible tab: true = General Books, false = Commentary.
    void setDictionaryTabActive(bool dictionaryActive);

    /// Current dictionary pane height in pixels.
    int dictionaryPaneHeight() const;

    /// Current commentary scroll Y.
    int commentaryScrollY() const;

    /// Restore commentary scroll Y.
    void setCommentaryScrollY(int y);

    /// Set dictionary pane height in pixels (clamped to valid splitter range).
    void setDictionaryPaneHeight(int height);

    /// Apply modules/keys/tab selection without rendering new text.
    void setStudyState(const std::string& commentaryModule,
                       const std::string& commentaryReference,
                       const std::string& dictionaryModule,
                       const std::string& dictionaryKey);

    /// Capture currently rendered text/scroll for fast restore.
    DisplayBuffer captureDisplayBuffer() const;

    /// Move currently rendered text/scroll out of widgets for zero-copy tab switching.
    DisplayBuffer takeDisplayBuffer();

    /// Restore previously captured rendered text/scroll.
    void restoreDisplayBuffer(const DisplayBuffer& buffer);

    /// Restore previously captured rendered text/scroll (move).
    void restoreDisplayBuffer(DisplayBuffer&& buffer);

    /// Redraw tabs/chrome during live layout changes.
    void redrawChrome();

    /// Refresh display
    void refresh();

    /// Apply runtime HTML style overrides to all right-pane HTML widgets.
    void setHtmlStyleOverride(const std::string& css);
    void setEditorIndentWidth(int width);
    void setEditorLineHeight(double lineHeight);
    void setEditorTextFont(Fl_Font regularFont, Fl_Font boldFont, int size);

protected:
    void resize(int X, int Y, int W, int H) override;
    int handle(int event) override;

private:
    VerdadApp* app_;

    // Main vertical split: top tabs + bottom dictionary pane.
    Fl_Tile* contentTile_;
    Fl_Box* contentResizeBox_;

    // Tabs for commentary and general books (top pane)
    Fl_Tabs* tabs_;

    // Commentary tab (top pane)
    Fl_Group* commentaryGroup_;
    Fl_Choice* commentaryChoice_;
    Fl_Button* commentaryEditButton_;
    Fl_Button* commentarySaveButton_;
    Fl_Button* commentaryCancelButton_;
    HtmlWidget* commentaryHtml_;
    HtmlEditorWidget* commentaryEditor_;
    std::vector<std::string> commentaryChoiceModules_;
    std::vector<std::string> commentaryChoiceLabels_;
    std::string currentCommentary_;
    std::string currentCommentaryRef_;
    std::string loadedCommentaryModule_;
    std::string loadedCommentaryChapterKey_;
    std::unordered_map<std::string, std::string> commentaryChapterCache_;
    std::deque<std::string> commentaryChapterCacheOrder_;
    size_t commentaryChapterCacheBytes_ = 0;
    static constexpr size_t kCommentaryChapterCacheLimit = 32;
    static constexpr size_t kCommentaryChapterCacheByteLimit = 16 * 1024 * 1024;
    int highlightedCommentaryVerse_ = 0;
    std::string htmlStyleOverrideCss_;
    std::string searchHighlight_;
    bool commentaryEditing_ = false;
    std::string commentaryEditModule_;
    std::string commentaryEditReference_;

    // Dictionary pane (bottom pane)
    Fl_Group* dictionaryPaneGroup_;
    Fl_Button* dictionaryBackButton_;
    FilterableChoiceWidget* dictionaryKeyInput_;
    Fl_Button* dictionaryForwardButton_;
    Fl_Choice* dictionaryChoice_;
    HtmlWidget* dictionaryHtml_;
    std::vector<std::string> dictionaryChoiceModules_;
    std::vector<std::string> dictionaryChoiceLabels_;
    std::shared_ptr<const std::vector<std::string>> dictionaryKeys_;
    std::unordered_map<std::string, int> dictionaryKeyIndices_;
    std::string dictionaryKeysModule_;
    std::string currentDictionary_;
    std::string currentDictKey_;

    // General books tab (top pane)
    Fl_Group* generalBooksGroup_;
    Fl_Choice* generalBookChoice_;
    Fl_Button* generalBookBackButton_;
    Fl_Button* generalBookForwardButton_;
    Fl_Button* generalBookContentsButton_;
    HtmlWidget* generalBookHtml_;
    Fl_Group* generalBookTocPanel_;
    Fl_Box* generalBookTocPanelHeader_;
    Fl_Tree* generalBookTocTree_;
    std::vector<std::string> generalBookChoiceModules_;
    std::vector<std::string> generalBookChoiceLabels_;
    std::string currentGeneralBook_;
    std::string currentGeneralBookKey_;
    std::string commentaryContextWord_;
    std::string commentaryContextQuery_;
    std::string generalBookContextWord_;
    std::string generalBookContextQuery_;
    std::vector<GeneralBookTocEntry> generalBookToc_;
    std::unordered_map<const Fl_Tree_Item*, int> generalBookTreeItemIndices_;
    std::unordered_map<std::string, std::string> generalBookSectionCache_;
    std::deque<std::string> generalBookSectionCacheOrder_;
    int generalBookLoadedStart_ = -1;
    int generalBookLoadedEnd_ = -1;
    bool generalBookTocVisible_ = false;
    bool generalBookTreeSyncing_ = false;
    static constexpr size_t kGeneralBookSectionCacheLimit = 48;

    // Devotions & Plans tab (global, not tied to study tabs)
    Fl_Group* devotionsPlansGroup_;
    Fl_Button* dailyModeButton_;
    Fl_Choice* dailyDevotionalChoice_;
    Fl_Choice* dailyReadingPlanChoice_;
    Fl_Button* dailyPrevDayButton_;
    Fl_Button* dailyDateButton_;
    Fl_Button* dailyTodayButton_;
    Fl_Button* dailyNextDayButton_;
    Fl_Button* dailyNewPlanButton_;
    Fl_Button* dailyEditPlanButton_;
    Fl_Button* dailyDeletePlanButton_;
    Fl_Button* dailyCompleteButton_;
    Fl_Button* dailyCompleteThroughButton_;
    Fl_Button* dailyRescheduleButton_;
    Fl_Group* dailyCalendarGroup_;
    Fl_Button* dailyPrevMonthButton_;
    Fl_Button* dailyNextMonthButton_;
    Fl_Box* dailyMonthLabel_;
    MonthCalendarWidget* dailyCalendarWidget_;
    HtmlWidget* dailyHtml_;
    Fl_Group* dailyPlanEditorGroup_;
    Fl_Input* dailyPlanNameInput_;
    Fl_Multiline_Input* dailyPlanDescriptionInput_;
    Fl_Box* dailyPlanDayHelpBox_;
    Fl_Scroll* dailyPlanDayScroll_;
    Fl_Group* dailyPlanDayListGroup_;
    Fl_Button* dailyPlanSaveButton_;
    Fl_Button* dailyPlanCancelButton_;
    struct DailyPlanEditorDayRow {
        Fl_Box* label = nullptr;
        Fl_Input* input = nullptr;
    };
    std::vector<DailyPlanEditorDayRow> dailyPlanDayRows_;
    std::vector<std::string> dailyDevotionalModules_;
    std::vector<std::string> dailyDevotionalLabels_;
    std::vector<DailyReadingPlanChoiceItem> dailyReadingPlanChoices_;
    mutable std::unordered_map<std::string, std::vector<SwordReadingPlanTemplateDay>>
        swordReadingPlanTemplateCache_;
    DailyWorkspaceState dailyWorkspaceState_;
    ReadingPlan dailyPlanEditorWorkingPlan_;
    bool dailyPlanEditorDirty_ = false;

    // Studypad tab (global, not tied to study tabs)
    Fl_Group* documentsGroup_;
    Fl_Choice* documentChoice_;
    Fl_Button* documentNewButton_;
    Fl_Button* documentSaveButton_;
    Fl_Button* documentExportButton_;
    Fl_Button* documentDeleteButton_;
    HtmlEditorWidget* documentsEditor_;
    ReviewPanel* reviewPanel_ = nullptr;
    std::string masterCss_;
    std::vector<std::string> documentChoicePaths_;
    std::string currentDocumentPath_;
    bool documentChoiceSyncing_ = false;
    TopTab activeTopTab_ = TopTab::Commentary;
    bool secondaryTabIsGeneralBooks_ = false;

    /// Populate commentary module choices
    void populateCommentaryModules();

    /// Build normalized "Book Chapter" key from a verse reference.
    std::string commentaryChapterKeyForReference(const std::string& reference,
                                                 int* verseOut = nullptr) const;

    /// Commentary chapter cache helpers.
    bool lookupCommentaryCache(const std::string& cacheKey, std::string& htmlOut);
    void storeCommentaryCache(const std::string& cacheKey, const std::string& html);
    void invalidateCommentaryCache(const std::string& moduleName,
                                   const std::string& reference);

    /// Populate dictionary module choices
    void populateDictionaryModules(bool eagerKeyLoad);
    void ensureDictionaryKeysLoaded();
    void populateDictionaryKeyChoices();
    void updateDictionaryNavigationChrome();
    int currentDictionaryKeyIndex() const;
    void showAdjacentDictionaryEntry(int delta);
    void showDictionaryEntryInternal(const std::string& moduleName,
                                     const std::string& key);

    /// Populate general book module choices
    void populateGeneralBookModules(bool eagerLoad);
    void populateGeneralBookToc();
    void rebuildGeneralBookTocTree();
    void syncGeneralBookTreeSelection();
    void showGeneralBookTocOverlay(bool show);
    void toggleGeneralBookTocOverlay();
    void updateGeneralBookNavigationChrome();
    void showAdjacentGeneralBookEntry(int delta);
    void rebuildGeneralBookWindow(int preserveIndex,
                                  bool alignPreserveToTop = false);
    void ensureGeneralBookViewportFilled();
    int currentGeneralBookTocIndex() const;
    std::string generalBookSectionHtml(int tocIndex);
    std::string buildGeneralBookWindowHtml();
    void restoreGeneralBookLoadedRangeFromHtml(const std::string& html);
    std::string applySearchHighlightToHtml(const std::string& html) const;
    void onGeneralBookHover(const std::string& word,
                            const std::string& href,
                            const std::string& strong,
                            const std::string& morph,
                            const std::string& module,
                            int x, int y);
    void onGeneralBookContextMenu(const std::string& word,
                                  const std::string& href,
                                  const std::string& strong,
                                  const std::string& morph,
                                  const std::string& module,
                                  int x, int y);
    void onCommentaryHover(const std::string& word,
                           const std::string& href,
                           const std::string& strong,
                           const std::string& morph,
                           const std::string& module,
                           int x, int y);
    void onCommentaryContextMenu(const std::string& word,
                                 const std::string& href,
                                 const std::string& strong,
                                 const std::string& morph,
                                 const std::string& module,
                                 int x, int y);
    static void onGeneralBookSearchWord(Fl_Widget* w, void* data);
    static void onGeneralBookLookupDictionary(Fl_Widget* w, void* data);
    static void onGeneralBookAddTag(Fl_Widget* w, void* data);
    static void onCommentarySearchWord(Fl_Widget* w, void* data);
    static void onCommentaryLookupDictionary(Fl_Widget* w, void* data);
    static void onCommentaryAddTag(Fl_Widget* w, void* data);

    /// Populate and refresh the Devotions & Plans workspace.
    void populateDailyDevotionModules();
    void populateReadingPlanChoices();
    void refreshDailyWorkspace(bool forceCalendarReload = false);
    void updateDailyWorkspaceControls();
    void updateDailyCalendarMeta();
    void updateDailyCalendarHeader();
    void ensureDailyWorkspaceDates();
    std::string currentDailyDateIso() const;
    void setCurrentDailyDateIso(const std::string& dateIso);
    std::vector<std::string> selectedDailyCalendarDateIsos() const;
    std::vector<std::string> actionableSelectedReadingPlanDateIsos(bool* allCompleted = nullptr) const;
    std::vector<std::string> actionableReadingPlanDatesThroughCurrent(bool* allCompleted = nullptr) const;
    std::string defaultReadingPlanDateIso() const;
    std::string defaultEditableReadingPlanDateIso(int planId) const;
    std::string defaultSwordReadingPlanDateIso(const std::string& moduleName) const;
    const std::vector<SwordReadingPlanTemplateDay>& swordReadingPlanTemplateDays(
        const std::string& moduleName) const;
    const SwordReadingPlanTemplateDay* swordReadingPlanTemplateDayForDate(
        const std::string& moduleName,
        const std::string& dateIso,
        int* dayNumberOut = nullptr) const;
    bool swordReadingPlanHasContentForDate(const std::string& moduleName,
                                           const std::string& dateIso) const;
    std::string dailyDevotionalHeadingLabel(const std::string& moduleName) const;
    void enterDailyPlanEditMode();
    void exitDailyPlanEditMode(bool discardChanges);
    void loadDailyPlanEditor();
    void rebuildDailyPlanDayRows();
    void layoutDailyPlanEditorDayRows();
    void applyDailyPlanEditorDistributedPaste(int startIndex,
                                              const std::string& pastedText);
    void updateDailyPlanEditorSummaryFields();
    void applyDailyPlanEditorSummaryFields();
    void applyDailyPlanEditorDayCell(int index);
    void applyDailyPlanEditorDayCells();
    bool validateDailyPlanEditorPlan(ReadingPlan& out, std::string& errorMessage);
    bool maybeDiscardDailyPlanEditorChanges();
    int dailyPlanEditorDayIndexForWidget(const Fl_Widget* widget) const;
    void showDailyDevotionEntry(const std::string& moduleName,
                                const std::string& dateIso);
    void showReadingPlanDay(int planId, const std::string& dateIso);
    void showSwordReadingPlanDay(const std::string& moduleName,
                                 const std::string& dateIso);
    void openReadingPlanPassage(const std::string& reference);
    void onDailyContentLink(const std::string& url);

    void layoutTopTabContents(int tabsX, int tabsY, int tabsW, int tabsH);
    TopTab visibleTopTab() const;
    void updateCommentaryEditorChrome();
    /// Gives the commentary choice the room of the buttons that are hidden.
    void layoutCommentaryControls();
    void updateDocumentChrome();
    void refreshDocumentChoices();
    bool beginCommentaryEdit();
    bool saveCommentaryEdit(bool exitEditMode);
    void cancelCommentaryEdit();
    bool deleteCurrentDocument();
    bool saveDocumentAs();
    bool saveDocumentToPath(const std::string& path);
    bool exportDocumentToOdtPath(const std::string& path);
    bool isManagedStudypadPath(const std::string& path) const;
    void showDocumentReference(const std::string& reference);
    void loadCommentaryEditorForCurrentEntry();
    void applyCommentaryStyleOverride();
    void syncCommentarySelectionClass(int oldVerse, int newVerse);
    void restoreDisplayBufferFallbacks(bool commentaryRestored,
                                       bool dictionaryRestored);
    void updateCommentarySelection(int verse);
    std::string activeBibleReference() const;
    enum class HtmlSource { Commentary, GeneralBook, Dictionary };
    void onHtmlLink(const std::string& url, HtmlSource source);

    // Callbacks
    static void onCommentaryModuleChange(Fl_Widget* w, void* data);
    static void onCommentaryEdit(Fl_Widget* w, void* data);
    static void onCommentarySave(Fl_Widget* w, void* data);
    static void onCommentaryCancel(Fl_Widget* w, void* data);
    static void onDictionaryModuleChange(Fl_Widget* w, void* data);
    static void onDictionaryKeyInput(Fl_Widget* w, void* data);
    static void onDictionaryBack(Fl_Widget* w, void* data);
    static void onDictionaryForward(Fl_Widget* w, void* data);
    static void onTopTabChange(Fl_Widget* w, void* data);
    static void onGeneralBookModuleChange(Fl_Widget* w, void* data);
    static void onGeneralBookBack(Fl_Widget* w, void* data);
    static void onGeneralBookForward(Fl_Widget* w, void* data);
    static void onGeneralBookContents(Fl_Widget* w, void* data);
    static void onGeneralBookTreeSelect(Fl_Widget* w, void* data);
    static void onDailyModeChange(Fl_Widget* w, void* data);
    static void onDailyDevotionalModuleChange(Fl_Widget* w, void* data);
    static void onDailyReadingPlanChange(Fl_Widget* w, void* data);
    static void onDailyPrevDay(Fl_Widget* w, void* data);
    static void onDailyDateButton(Fl_Widget* w, void* data);
    static void onDailyToday(Fl_Widget* w, void* data);
    static void onDailyNextDay(Fl_Widget* w, void* data);
    static void onDailyPrevMonth(Fl_Widget* w, void* data);
    static void onDailyNextMonth(Fl_Widget* w, void* data);
    static void onDailyCalendarDateSelected(const reading::Date& date, RightPane* self);
    static void onDailyNewPlan(Fl_Widget* w, void* data);
    static void onDailyEditPlan(Fl_Widget* w, void* data);
    static void onDailyDeletePlan(Fl_Widget* w, void* data);
    static void onDailyToggleComplete(Fl_Widget* w, void* data);
    static void onDailyToggleCompleteThrough(Fl_Widget* w, void* data);
    static void onDailyReschedule(Fl_Widget* w, void* data);
    static void onDailyPlanEditorFieldChanged(Fl_Widget* w, void* data);
    static void onDailyPlanSave(Fl_Widget* w, void* data);
    static void onDailyPlanCancel(Fl_Widget* w, void* data);
    static void onDocumentChoiceChange(Fl_Widget* w, void* data);
    static void onDocumentNew(Fl_Widget* w, void* data);
    static void onDocumentSave(Fl_Widget* w, void* data);
    static void onDocumentExportOdt(Fl_Widget* w, void* data);
    static void onDocumentDelete(Fl_Widget* w, void* data);
};

} // namespace verdad

#endif // VERDAD_RIGHT_PANE_H
