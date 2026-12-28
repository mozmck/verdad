#ifndef VERDAD_SEARCH_INDEXER_H
#define VERDAD_SEARCH_INDEXER_H

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "search/SmartSearch.h"
#include "sword/SwordManager.h"

struct sqlite3;

namespace verdad {

class ImportedModuleManager;
class SemanticSearchService;
class TopicSearchProvider;

/// SQLite FTS5-backed search index for searchable SWORD modules.
/// The database only stores module index data (no tags/settings data).
class SearchIndexer {
public:
    class ScopedSuspend {
    public:
        ScopedSuspend() = default;
        ~ScopedSuspend();

        ScopedSuspend(const ScopedSuspend&) = delete;
        ScopedSuspend& operator=(const ScopedSuspend&) = delete;

        ScopedSuspend(ScopedSuspend&& other) noexcept;
        ScopedSuspend& operator=(ScopedSuspend&& other) noexcept;

    private:
        friend class SearchIndexer;

        explicit ScopedSuspend(SearchIndexer* owner) : owner_(owner) {}
        void release();

        SearchIndexer* owner_ = nullptr;
    };

    struct SearchRequest {
        enum class BibleScope {
            All,
            OldTestament,
            NewTestament,
            CurrentBook,
        };

        std::vector<std::string> resourceTypes;
        std::string moduleName;
        BibleScope bibleScope = BibleScope::All;
        std::string currentBook;
        int maxResults = 0;
    };

    struct SmartSearchOptions {
        SmartSearchOptions(bool spelling = true,
                           bool synonyms = true,
                           bool partialWords = true,
                           bool fuzzy = true)
            : spellingCorrection(spelling)
            , includeSynonyms(synonyms)
            , partialWordMatching(partialWords)
            , fuzzyExpansion(fuzzy) {}

        bool spellingCorrection;
        bool includeSynonyms;
        bool partialWordMatching;
        bool fuzzyExpansion;
    };

    struct RegexSearchProgress {
        int scanned = 0;
        int total = 0;
        int matches = 0;
    };

    using RegexProgressCallback = std::function<bool(const RegexSearchProgress&)>;
    using SemanticProgressCallback =
        std::function<bool(size_t completed, size_t total)>;

    enum class SemanticIndexBuildState {
        NotBuilt,
        Queued,
        Building,
        Ready,
        Incomplete,
        Error
    };

    struct SemanticIndexBuildStatus {
        SemanticIndexBuildState state = SemanticIndexBuildState::NotBuilt;
        std::string language;
        std::string moduleName;
        int percent = 0;
        std::string error;
    };

    enum class SnippetKind {
        Word,
        ExactPhrase,
        Regex,
        Strongs,
        Smart
    };

    explicit SearchIndexer(const std::string& dbPath,
                           const ImportedModuleManager* importedModuleMgr = nullptr);
    ~SearchIndexer();

    SearchIndexer(const SearchIndexer&) = delete;
    SearchIndexer& operator=(const SearchIndexer&) = delete;

    /// Queue one module for background indexing.
    void queueModuleIndex(const std::string& moduleName, bool force = false);

    /// Queue multiple modules for background indexing.
    void queueModuleIndex(const std::vector<std::string>& moduleNames);

    /// Refresh cached searchable-module metadata and prune removed modules.
    void synchronizeModules(const std::vector<ModuleInfo>& modules);

    /// True when the SQLite search backend opened successfully and the FTS schema exists.
    bool indexBackendAvailable() const { return backendAvailable_.load(); }

    /// Attach the optional dense-retrieval service. Ownership remains with the app.
    void setSemanticSearchService(SemanticSearchService* service) {
        semanticSearchService_ = service;
    }

    /// Human-readable backend status when the search index backend is unavailable.
    std::string backendStatusMessage() const;

    bool topicIndexAvailable() const;
    std::uint64_t topicIndexBytes() const;

    /// True if the index currently contains any searchable rows.
    bool hasAnyIndexedData() const;

    /// True if module has a completed index entry.
    bool isModuleIndexed(const std::string& moduleName) const;

    /// When the module was last indexed, in seconds since 1970, or 0.
    long long indexedAt(const std::string& moduleName) const;

    /// True when the current request can be satisfied entirely by indexed data.
    bool canUseIndexedSearch(const SearchRequest& request) const;

    /// True while a background indexing job is currently running.
    bool isIndexing() const { return indexing_.load(); }

    /// Get indexing progress (0-100) for a module.
    /// Returns 100 when indexed, 0 when queued/not started, and -1 when unknown.
    int moduleIndexProgress(const std::string& moduleName) const;

    /// Get currently active indexing task.
    /// Returns true if a module is actively indexing.
    bool activeIndexingTask(std::string& moduleName, int& percent) const;

    /// Queue a semantic Bible index on the persistent background worker.
    /// Returns false when the request is invalid or the index is already ready.
    bool queueSemanticIndex(const std::string& language,
                            const std::string& moduleName);

    /// Cancel the active semantic build and discard queued semantic builds.
    /// A completed-book checkpoint is retained for a later resume.
    void cancelSemanticIndexBuild();
    void cancelSemanticIndexBuildAndWait();

    /// True while a semantic build is active or waiting in the queue.
    bool hasSemanticIndexWork() const;

    /// Return the active semantic build and its current percentage.
    bool activeSemanticIndexingTask(std::string& language,
                                    std::string& moduleName,
                                    int& percent) const;

    /// Return an accurate ready/queued/building/incomplete/error state.
    SemanticIndexBuildStatus semanticIndexStatus(
        const std::string& language,
        const std::string& moduleName) const;

    /// Clear transient semantic build results after removing/replacing a pack.
    void clearSemanticIndexBuildStatus();

    /// Return the last indexing error for a module, if any.
    std::string moduleIndexError(const std::string& moduleName) const;

    /// True when a module has a recorded indexing error.
    bool hasModuleIndexError(const std::string& moduleName) const;

    /// Pause background indexing until the returned guard is destroyed.
    [[nodiscard]] ScopedSuspend suspendBackgroundIndexing();

    /// Search plain indexed text (multi-word or exact phrase).
    /// maxResults <= 0 means no result limit.
    std::vector<SearchResult> searchWord(const SearchRequest& request,
                                         const std::string& query,
                                         bool exactPhrase = false,
                                         int maxResults = 0,
                                         bool includeSnippets = true) const;

    /// Search module content directly without relying on the SQLite index.
    std::vector<SearchResult> searchWordDirect(const SearchRequest& request,
                                               const std::string& query,
                                               bool exactPhrase = false,
                                               int maxResults = 0) const;

    /// Search for Strong's/Lemma references in the compact lemma token index.
    /// maxResults <= 0 means no result limit.
    std::vector<SearchResult> searchStrongs(const SearchRequest& request,
                                            const std::string& strongsQuery,
                                            int maxResults = 0,
                                            bool includeSnippets = true) const;

    /// Search source plain text using a regex pattern, with indexed prefiltering when possible.
    /// maxResults <= 0 means no result limit.
    std::vector<SearchResult> searchRegex(const SearchRequest& request,
                                          const std::string& pattern,
                                          bool caseSensitive = false,
                                          int maxResults = 0,
                                          RegexProgressCallback progressCallback = {},
                                          bool includeSnippets = true) const;

    /// Search module content directly with a regex scan and progress reporting.
    std::vector<SearchResult> searchRegexDirect(const SearchRequest& request,
                                                const std::string& pattern,
                                                bool caseSensitive = false,
                                                int maxResults = 0,
                                                RegexProgressCallback progressCallback = {}) const;

    /// Smart/fuzzy search: expands query with synonyms, phonetic variants,
    /// and edit-distance matching. Results are ranked by indexed FTS relevance.
    /// `language` is an ISO 639-1 code (e.g. "en") for synonym expansion.
    std::vector<SearchResult> searchSmart(const SearchRequest& request,
                                          const std::string& query,
                                          const std::string& language = "en",
                                          int maxResults = 0,
                                          bool includeSnippets = true,
                                          SmartSearchOptions options = SmartSearchOptions()) const;

    /// Fill snippets for existing indexed search rows by reading source module text.
    std::vector<SearchResult> buildResultSnippets(
        const std::vector<SearchResult>& results,
        SnippetKind kind,
        const std::string& query,
        const std::string& language = "en",
        bool caseSensitive = false,
        SmartSearchOptions smartOptions = SmartSearchOptions()) const;

    /// Return indexed dictionary keys for fast dropdown filtering.
    std::vector<std::string> dictionaryKeys(const std::string& moduleName) const;

    /// Build or resume the semantic vector index for one installed Bible.
    /// Passage text is read directly from an isolated SWORD manager and is not
    /// added to module_index.db.
    bool buildSemanticIndex(const std::string& language,
                            const std::string& moduleName,
                            SemanticProgressCallback progress,
                            std::atomic<bool>* cancel,
                            std::string& errorOut) const;

private:
    struct IndexTask {
        std::string moduleName;
        bool force = false;
    };

    struct SemanticIndexTask {
        std::string language;
        std::string moduleName;
    };

    struct ModuleCatalogEntry {
        ModuleInfo info;
        std::string resourceType;
        std::string moduleToken;
        std::string signature;
    };

    struct SourceText {
        bool found = false;
        std::string title;
        std::string plainText;
        std::string xhtml;
    };

    void workerLoop();
    void indexModuleNow(const std::string& moduleName);
    void runSemanticIndexTask(const SemanticIndexTask& task);
    void resumeBackgroundIndexing();
    void waitForWorkerIdle();
    static std::string semanticTaskKey(const std::string& language,
                                       const std::string& moduleName);
    std::vector<std::string> requestModules(const SearchRequest& request) const;
    std::vector<SearchResult> searchDirectInternal(
        const SearchRequest& request,
        const std::function<bool(const SearchResult&,
                                 const std::string&,
                                 std::string&)>& matcher,
        int maxResults,
        RegexProgressCallback progressCallback = {}) const;
    std::vector<SourceText> fetchSourceTextsForResults(
        const std::vector<SearchResult>& results,
        bool includeXhtml) const;

    static std::string buildWordFtsQuery(const SearchRequest& request,
                                         const std::string& query,
                                         bool exactPhrase);
    static std::string buildStrongsFtsQuery(const SearchRequest& request,
                                            const std::string& query);
    std::unordered_map<std::string, std::vector<std::string>>
    buildSmartSpellingAlternatives(const SearchRequest& request,
                                   const std::string& query,
                                   const std::string& language,
                                   SmartSearchOptions options = SmartSearchOptions()) const;

    static void applyPragmas(sqlite3* db);
    static bool ensureSchema(sqlite3* db);

    std::string dbPath_;
    sqlite3* db_ = nullptr;
    const ImportedModuleManager* importedModuleMgr_ = nullptr;
    SemanticSearchService* semanticSearchService_ = nullptr;
    std::unique_ptr<TopicSearchProvider> topicSearchProvider_;
    std::atomic<bool> backendAvailable_{false};
    mutable std::mutex backendStatusMutex_;
    std::string backendStatusMessage_;

    mutable std::mutex dbMutex_;

    std::thread workerThread_;
    mutable std::mutex workerMutex_;
    std::condition_variable workerCv_;
    std::condition_variable workerIdleCv_;
    std::condition_variable semanticIdleCv_;
    std::deque<IndexTask> pendingModules_;
    std::deque<SemanticIndexTask> pendingSemanticIndexes_;
    std::unordered_map<std::string, bool> pendingForces_;
    int suspendDepth_ = 0;
    bool workerTaskRunning_ = false;
    bool semanticTaskRunning_ = false;
    std::string activeSemanticKey_;

    std::atomic<bool> indexing_{false};
    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> semanticAbortRequested_{false};
    std::atomic<bool> semanticUserCancelRequested_{false};
    std::atomic<bool> semanticPauseRequested_{false};
    bool stopWorker_ = false;

    mutable std::mutex catalogMutex_;
    std::unordered_map<std::string, ModuleCatalogEntry> moduleCatalog_;

    mutable std::mutex statusMutex_;
    std::string activeModule_;
    int activeProgress_ = 0;
    std::string activeSemanticLanguage_;
    std::string activeSemanticModule_;
    int activeSemanticProgress_ = 0;
    std::unordered_map<std::string, std::string> semanticBuildErrors_;
    std::unordered_set<std::string> incompleteSemanticBuilds_;
};

} // namespace verdad

#endif // VERDAD_SEARCH_INDEXER_H
