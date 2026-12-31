#ifndef VERDAD_SWORD_MANAGER_H
#define VERDAD_SWORD_MANAGER_H

#include "app/Translations.h"

#include <string>
#include <vector>
#include <memory>
#include <functional>
#include <map>
#include <cctype>
#include <mutex>
#include <list>
#include <unordered_map>

// Forward declarations for SWORD library types
namespace sword {
    class SWMgr;
    class SWModule;
    class SWKey;
    class SWConfig;
    class VerseKey;
    class InstallMgr;
}

namespace verdad {

class ImportedModuleManager;

/// Information about a SWORD module
struct ModuleInfo {
    std::string name;           // Module abbreviation (e.g. "KJV")
    std::string description;    // Full description
    std::string type;           // "Biblical Texts", "Commentaries", "Lexicons / Dictionaries", etc.
    std::string language;       // Language code
    std::string abbreviation;   // Optional long-form abbreviation/title
    std::string version;        // Module version from config
    std::string markup;         // SourceType / markup family
    std::string category;       // Optional installer/display category
    std::string aboutHtml;      // Long about text rendered to HTML
    std::string distributionLicense;
    std::string textSource;
    std::vector<std::string> featureLabels;
    bool hasStrongs = false;
    bool hasMorph = false;
    bool isGreekLexicon = false;  // Dictionary for Greek Strong's numbers
    bool isHebrewLexicon = false; // Dictionary for Hebrew Strong's numbers
};

inline std::string searchResourceTypeTokenForModuleType(const std::string& type) {
    std::string lower;
    lower.reserve(type.size());
    for (char c : type) {
        lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }

    if (lower == "biblical texts") return "bible";
    if (lower == "commentaries") return "commentary";
    if (lower == "lexicons / dictionaries") return "dictionary";
    if (lower == "genbook" ||
        lower.find("genbook") != std::string::npos ||
        lower.find("general book") != std::string::npos ||
        lower.find("generic book") != std::string::npos) {
        return "general_book";
    }

    return "";
}

inline bool isSearchableResourceTypeToken(const std::string& token) {
    return token == "bible" ||
           token == "commentary" ||
           token == "dictionary" ||
           token == "general_book";
}

inline bool isBibleSearchResourceTypeToken(const std::string& token) {
    return token == "bible";
}

inline std::string searchResourceTypeLabel(const std::string& token) {
    if (token == "bible") return tr("Bible");
    if (token == "commentary") return tr("Commentary");
    if (token == "dictionary") return tr("Dictionary");
    if (token == "general_book") return tr("General Book");
    return tr("Resource");
}

/// A single search result
struct SearchResult {
    std::string key;            // e.g. "Genesis 1:1"
    std::string text;           // Preview text
    std::string module;         // Source module name
    std::string resourceType;   // bible/commentary/dictionary/general_book
    std::string title;          // Display title/location
};

struct GeneralBookTocEntry {
    std::string key;
    std::string label;
    int depth = 0;
    bool hasChildren = false;
};

/// Strongs/morphology info for a word
struct WordInfo {
    std::string word;           // The actual word
    std::string strongsNumber;  // e.g. "H1234" or "G5678"
    std::string strongsDef;     // Strong's definition text
    std::string morphCode;      // Morphology code
    std::string morphDef;       // Morphology definition
    std::string lemma;          // Original language lemma
};

/// Manages all SWORD library interactions
class SwordManager {
public:
    using VerseDecorationCallback = std::function<std::string(const std::string& verseRef)>;

    struct PreparedChapterVerse {
        int verse = 0;
        bool startsParagraph = false;
        std::string preverseHeadingHtml;
    };

    struct PreparedChapter {
        std::string moduleName;
        std::string book;
        int chapter = 0;
        std::string chapterHeadingHtml;
        std::vector<PreparedChapterVerse> verses;
    };

    SwordManager();
    ~SwordManager();

    // Prevent copying
    SwordManager(const SwordManager&) = delete;
    SwordManager& operator=(const SwordManager&) = delete;

    /// Initialize the SWORD manager. Returns true on success.
    bool initialize();

    /// Attach the imported-module provider used to surface file imports as modules.
    void setImportedModuleManager(const ImportedModuleManager* importedModuleMgr);

    /// Get list of all available modules
    std::vector<ModuleInfo> getModules() const;

    /// Calls `visit` for every installed SWORD module, but not for documents
    /// that Verdad imported. `value` gives an entry of its .conf file, or null.
    void visitSwordModules(
        const std::function<void(const std::string& name,
                                 const std::function<const char*(const char* key)>& value)>&
            visit) const;

    /// Get modules filtered by type
    std::vector<ModuleInfo> getModulesByType(const std::string& type) const;

    /// Get list of available Bible modules
    std::vector<ModuleInfo> getBibleModules() const;

    /// Get list of available commentary modules
    std::vector<ModuleInfo> getCommentaryModules() const;

    /// Get list of available dictionary/lexicon modules
    std::vector<ModuleInfo> getDictionaryModules() const;

    /// Get list of available daily devotion modules.
    std::vector<ModuleInfo> getDailyDevotionModules() const;

    /// Get list of available daily reading-plan modules.
    std::vector<ModuleInfo> getDailyReadingPlanModules() const;

    /// Get list of available general book modules
    std::vector<ModuleInfo> getGeneralBookModules() const;

    /// Get rendered XHTML text for a verse/passage
    /// @param moduleName  Module to use (e.g. "KJV")
    /// @param key         Verse reference (e.g. "Genesis 1:1" or "Gen 1:1-5")
    /// @return XHTML string
    std::string getVerseText(const std::string& moduleName, const std::string& key);

    /// Get plain text for a verse/passage without Strong's, morph, note, or cross-ref markers.
    std::string getVersePlainText(const std::string& moduleName,
                                  const std::string& key);

    /// Get rendered XHTML for inserting verse text into the editor while
    /// preserving inline styling but omitting Strong's, morph, note, and cross-ref markers.
    std::string getVerseInsertText(const std::string& moduleName,
                                   const std::string& key);

    /// Get rendered XHTML for an entire chapter
    /// @param moduleName    Module to use
    /// @param book          Book name (e.g. "Genesis")
    /// @param chapter       Chapter number
    /// @param paragraphMode If true, display verses inline (paragraph style);
    ///                      if false (default), display one verse per line
    /// @param selectedVerse Verse number to highlight in the output
    /// @return XHTML string with all verses
    std::string getChapterText(const std::string& moduleName,
                               const std::string& book, int chapter,
                               bool paragraphMode = false,
                               int selectedVerse = 0,
                               VerseDecorationCallback verseDecorator = {});

    /// Prepare width-independent chapter structure for reuse across rerenders.
    std::shared_ptr<const PreparedChapter> prepareChapterText(
        const std::string& moduleName,
        const std::string& book,
        int chapter);

    /// Render chapter HTML from a prepared chapter structure.
    std::string renderPreparedChapterText(
        const PreparedChapter& prepared,
        bool paragraphMode = false,
        int selectedVerse = 0,
        VerseDecorationCallback verseDecorator = {});

    /// Get rendered XHTML for parallel Bibles showing the same chapter
    /// @param moduleNames    List of modules to show in parallel
    /// @param book           Book name
    /// @param chapter        Chapter number
    /// @param paragraphMode  If true, display verses inline (paragraph style);
    ///                       if false (default), display one verse per line
    /// @param selectedVerse  Verse number to highlight in the output
    /// @return XHTML table with parallel columns
    std::string getParallelText(const std::vector<std::string>& moduleNames,
                                const std::string& book, int chapter,
                                bool paragraphMode = false,
                                int selectedVerse = 0,
                                VerseDecorationCallback verseDecorator = {});

    /// Get rendered XHTML for modules stacked verse-by-verse. The first module
    /// is the main Bible and later modules are companion lines.
    std::string getInterlinearText(
        const std::vector<std::string>& moduleNames,
        const std::string& book,
        int chapter,
        int selectedVerse = 0,
        VerseDecorationCallback verseDecorator = {});

    /// Get commentary text for a given verse reference
    std::string getCommentaryText(const std::string& moduleName,
                                  const std::string& key);

    /// Return whether the given module supports writing entries.
    bool moduleIsWritable(const std::string& moduleName) const;

    /// Return the raw source text stored for an entry.
    std::string getRawEntry(const std::string& moduleName,
                            const std::string& key);

    /// Write raw source text to an entry. Empty text deletes the entry.
    bool setRawEntry(const std::string& moduleName,
                     const std::string& key,
                     const std::string& text);

    /// Delete a module entry.
    bool deleteEntry(const std::string& moduleName,
                     const std::string& key);

    /// Get dictionary/lexicon entry
    std::string getDictionaryEntry(const std::string& moduleName,
                                   const std::string& key,
                                   std::string* resolvedKeyOut = nullptr);

    /// Get a daily devotion entry using an ISO date or mm.dd key.
    std::string getDailyDevotionEntry(const std::string& moduleName,
                                      const std::string& key,
                                      std::string* resolvedKeyOut = nullptr);

    /// Extract one-line month summaries keyed by ISO date for calendar cells.
    std::unordered_map<std::string, std::string> getDailyDevotionMonthSummaries(
        const std::string& moduleName,
        int year,
        int month);

    /// Extract one-line month summaries keyed by ISO date for SWORD reading plans.
    std::unordered_map<std::string, std::string> getDailyReadingPlanMonthSummaries(
        const std::string& moduleName,
        int year,
        int month);

    /// Return traversable keys for a dictionary or lexicon module.
    std::shared_ptr<const std::vector<std::string>> getDictionaryKeys(
        const std::string& moduleName);

    /// Get a single general book entry for a TOC key.
    std::string getGeneralBookEntry(const std::string& moduleName,
                                    const std::string& key);

    /// Return the flattened TOC for a general book module.
    std::vector<GeneralBookTocEntry> getGeneralBookToc(
        const std::string& moduleName) const;

    /// Resolve an explicit SWORD dictionary link, keeping it out of verse lookup.
    bool dictionaryEntryFromLink(const std::string& url,
                                 std::string& moduleName,
                                 std::string& key) const;

    /// Extract a Strong's key from a strong(s): or SWORD showStrongs link.
    static std::string strongsNumberFromLink(const std::string& url);

    /// Resolve a verse-link URL into one or more normalized verse references.
    std::vector<std::string> verseReferencesFromLink(
        const std::string& url,
        const std::string& defaultKey = "",
        const std::string& verseModuleForRefs = "") const;

    /// Expand a reference such as "Genesis 1:1-5" into individual verse keys
    /// using the module's versification. Stops after maxRefs verses.
    std::vector<std::string> expandVerseReferences(const std::string& moduleName,
                                                   const std::string& reference,
                                                   size_t maxRefs = 200) const;

    /// Build preview HTML for a supported SWORD link target.
    std::string buildLinkPreviewHtml(const std::string& sourceModule,
                                     const std::string& sourceKey,
                                     const std::string& url,
                                     const std::string& verseModuleForRefs = "");

    /// Extract a verse reference from a supported SWORD link URL.
    static std::string verseReferenceFromLink(const std::string& url);

    /// Search a module for text
    /// @param moduleName   Module to search
    /// @param searchText   Text to search for
    /// @param searchType   0=regex, 1=phrase, -1=multi-word, -2=entry attribute (e.g. Strong's)
    /// @param scope        Optional scope (e.g. "Gen-Rev")
    /// @param callback     Progress callback (0.0 to 1.0)
    /// @return Vector of search results
    std::vector<SearchResult> search(const std::string& moduleName,
                                     const std::string& searchText,
                                     int searchType = -1,
                                     const std::string& scope = "",
                                     std::function<void(float)> callback = nullptr);

    /// Search for a Strong's number across a module
    std::vector<SearchResult> searchStrongs(const std::string& moduleName,
                                            const std::string& strongsNumber);

    /// Get word information (Strong's, morphology) for a given position in rendered text
    /// This parses SWORD entry attributes after rendering
    WordInfo getWordInfo(const std::string& moduleName,
                         const std::string& verseKey,
                         const std::string& word);

    /// Get Strong's definition; HTML output preserves linked lexicon references.
    std::string getStrongsDefinition(
        const std::string& strongsNumber,
        const std::vector<std::string>& preferredLexicons = {},
        bool asHtml = false);

    /// Get primary Greek/Hebrew lemma text for a Strong's key (for compact UI labels).
    std::string getStrongsLemma(
        const std::string& strongsNumber,
        const std::vector<std::string>& preferredLexicons = {});

    /// Get the definitions of a word's morphology codes, one on each line.
    /// @param morphCode  One code, or several with spaces between them
    std::string getMorphDefinition(const std::string& morphCode);

    /// Get list of book names for a module.
    /// By default only books that have entries in the module are returned.
    std::vector<std::string> getBookNames(const std::string& moduleName,
                                           bool onlyPresent = true);

    /// Get list of book names for a single testament in a Bible module.
    /// Testament values are 1 = Old Testament, 2 = New Testament.
    /// Only books that have entries in the module are returned.
    std::vector<std::string> getBookNamesForTestament(const std::string& moduleName,
                                                      int testament);

    /// Get the number of chapters in a book
    int getChapterCount(const std::string& moduleName, const std::string& book);

    /// Get the number of verses in a chapter
    int getVerseCount(const std::string& moduleName, const std::string& book, int chapter);

    /// Get a module's description
    std::string getModuleDescription(const std::string& moduleName) const;

    /// Check if module has Strong's numbers
    bool moduleHasStrongs(const std::string& moduleName) const;

    /// Check if module has morphology
    bool moduleHasMorph(const std::string& moduleName) const;

    /// Check if module gives a short meaning (gloss) for its words
    bool moduleHasGlosses(const std::string& moduleName) const;

    /// Check if module gives the words in other letters (transliterations)
    bool moduleHasTransliterations(const std::string& moduleName) const;

    /// Check if module is a daily devotional / reading-plan style resource.
    bool moduleIsDailyDevotion(const std::string& moduleName) const;

    /// Check if a daily devotion resource should be treated as a reading plan.
    bool moduleIsDailyReadingPlan(const std::string& moduleName) const;

    /// Parse a verse key string into components
    struct VerseRef {
        std::string book;
        int chapter = 0;
        int verse = 0;
        int verseEnd = 0; // 0 if single verse
    };
    static VerseRef parseVerseRef(const std::string& ref);

    /// Return true when a reference has a recognized Bible book and valid
    /// chapter/verse in the requested versification (KJV by default).
    static bool isValidVerseRef(const std::string& ref,
                                const std::string& versificationName = "");

    /// The name of the book that SWORD opens for a short name, also for one that several
    /// books begin with, such as "Jo". "" if there is none.
    std::string bookFromAbbreviation(const std::string& moduleName,
                                     const std::string& name) const;

    /// Convert a verse reference into SWORD short form (e.g. "Genesis 1:1" -> "Gen 1:1").
    /// Uses module versification when available.
    std::string getShortReference(const std::string& moduleName,
                                  const std::string& reference) const;

    /// Get all entry attributes for the last rendered verse
    /// Used for extracting Strong's and morph data from rendered text
    std::map<std::string, std::map<std::string, std::string>>
        getEntryAttributes(const std::string& moduleName);

    /// Clear in-memory render caches used for chapter/commentary HTML generation.
    void clearRenderCaches();

private:
    struct PostProcessCacheEntry {
        std::string value;
        std::list<const std::string*>::iterator lruIt;
    };
    struct VerseHtmlCacheEntry {
        std::string value;
        std::list<std::string>::iterator lruIt;
    };
    struct PreparedChapterCacheEntry {
        std::shared_ptr<const PreparedChapter> value;
        std::list<std::string>::iterator lruIt;
    };

    std::unique_ptr<sword::SWMgr> mgr_;
    std::unique_ptr<sword::SWConfig> bundledSysConfig_;
    mutable std::mutex mutex_;
    const ImportedModuleManager* importedModuleMgr_ = nullptr;
    mutable std::unordered_map<std::string, PostProcessCacheEntry> postProcessCache_;
    mutable std::list<const std::string*> postProcessLru_;
    static constexpr size_t kPostProcessCacheLimit = 1024;
    mutable std::unordered_map<std::string, VerseHtmlCacheEntry> verseHtmlCache_;
    mutable std::list<std::string> verseHtmlLru_;
    static constexpr size_t kVerseHtmlCacheLimit = 2048;
    mutable std::unordered_map<std::string, VerseHtmlCacheEntry> commentaryVerseHtmlCache_;
    mutable std::list<std::string> commentaryVerseHtmlLru_;
    static constexpr size_t kCommentaryVerseHtmlCacheLimit = 4096;
    mutable std::unordered_map<std::string, PreparedChapterCacheEntry> preparedChapterCache_;
    mutable std::list<std::string> preparedChapterLru_;
    static constexpr size_t kPreparedChapterCacheLimit = 12;
    mutable std::unordered_map<
        std::string,
        std::shared_ptr<const std::vector<std::string>>> dictionaryKeyCache_;

    /// Get rendered chapter heading for the requested chapter.
    /// Caller must hold mutex_.
    std::string renderedChapterHeadingLocked(sword::SWModule* mod,
                                             const std::string& book,
                                             int chapter) const;

    /// Get a SWORD module by name (returns nullptr if not found)
    sword::SWModule* getModule(const std::string& name) const;

    /// Configure module filters for XHTML output
    void configureFilters(sword::SWModule* mod);

    /// Build ModuleInfo from a SWORD module
    ModuleInfo buildModuleInfo(sword::SWModule* mod) const;

    /// Post-process SWORD XHTML output: strip visible Strong's/morph codes and
    /// wrap words with data-strong/data-morph attributes for hover (Mag) support.
    std::string postProcessHtml(const std::string& html) const;

    void clearRenderCachesLocked();
    bool tryGetVerseHtmlCacheLocked(const std::string& key,
                                    std::string& valueOut) const;
    void storeVerseHtmlCacheLocked(const std::string& key,
                                   const std::string& value) const;
    bool tryGetPreparedChapterCacheLocked(
        const std::string& key,
        std::shared_ptr<const PreparedChapter>& valueOut) const;
    void storePreparedChapterCacheLocked(
        const std::string& key,
        std::shared_ptr<const PreparedChapter> value) const;
    std::shared_ptr<const PreparedChapter> prepareChapterTextLocked(
        sword::SWModule* mod,
        const std::string& moduleName,
        const std::string& book,
        int chapter) const;
    std::string renderPreparedChapterTextLocked(
        const PreparedChapter& prepared,
        bool paragraphMode,
        int selectedVerse,
        const VerseDecorationCallback& verseDecorator) const;
    std::string renderPreverseHeadingHtmlLocked(
        sword::SWModule* mod,
        const std::vector<std::string>& rawHeadings) const;
    std::string getOrRenderVerseHtmlLocked(sword::SWModule* mod,
                                           const std::string& moduleName,
                                           const std::string& verseRef) const;
};

} // namespace verdad

#endif // VERDAD_SWORD_MANAGER_H
