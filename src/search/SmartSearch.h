#ifndef VERDAD_SMART_SEARCH_H
#define VERDAD_SMART_SEARCH_H

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace verdad {
namespace smart_search {

/// Compute Levenshtein edit distance between two strings (case-insensitive).
/// Returns the minimum number of single-character edits needed.
int editDistance(const std::string& a, const std::string& b);

/// Compute Damerau-Levenshtein distance (allows transpositions).
int damerauLevenshteinDistance(const std::string& a, const std::string& b);

/// Score how well `candidate` matches `query` (0.0 = no match, 1.0 = exact).
/// Considers edit distance, prefix matching, and substring containment.
double fuzzyScore(const std::string& query, const std::string& candidate);

/// Expand a query word into a set of synonym alternatives.
/// Returns the original word plus any known synonyms.
/// Language is an ISO code (e.g. "en", "es", "de").
std::vector<std::string> expandSynonyms(const std::string& word,
                                         const std::string& language = "en");

/// Check if a synonym database exists for the given language.
bool hasSynonymDatabase(const std::string& language);

/// Get all supported synonym languages.
std::vector<std::string> supportedSynonymLanguages();

/// Strip diacritical marks from a UTF-8 string, mapping accented characters
/// to their base ASCII equivalents.  Handles Latin-based scripts (covers the
/// languages used in Bible translations: Spanish, Portuguese, French, German).
std::string stripDiacritics(const std::string& text);

/// Reduce Greek and Hebrew to bare lower-case letters, so words match with or
/// without accents, breathings, vowel points or cantillation. Final letter
/// forms become the normal letter, and maqaf and other punctuation next to
/// these letters become a space. Everything else, Latin accents included, is
/// left for the FTS tokenizer. The index and every query must both use this.
std::string foldSearchText(std::string_view text);

struct FoldedText {
    std::string text;
    /// Where each byte of `text` starts in the source, plus the source length.
    /// Empty when folding changed nothing.
    std::vector<size_t> sourceOffsets;

    /// Source position for a position in `text`. A dropped mark belongs to
    /// the letter before it, so a match ending here covers its marks too.
    size_t sourceOffset(size_t pos) const {
        return sourceOffsets.empty() ? pos : sourceOffsets[pos];
    }
};

/// foldSearchText() for highlighting matches in the original text. With
/// `foldLatin`, accented Latin letters are reduced as by stripDiacritics().
FoldedText foldSearchTextWithOffsets(std::string_view text, bool foldLatin);

/// Mark every occurrence of `terms` in `text`, ignoring case and Greek or
/// Hebrew accents and points. A trailing '*' extends a term to the end of the
/// word it starts. With `foldLatin`, Latin accents are ignored too.
void markTerms(std::vector<bool>& mask,
               const std::string& text,
               const std::vector<std::string>& terms,
               bool requireWordBoundaries,
               bool foldLatin = false);

/// Whether a word is long enough for "Partial words" to match it as a prefix.
bool allowsPartialMatch(const std::string& term);

/// Generate phonetic key for approximate sound matching (simplified Metaphone).
std::string metaphoneKey(const std::string& word);

/// Generate common misspelling variants of a word for search expansion.
/// Returns candidate forms that are likely typos of the input.
std::vector<std::string> generateTypoVariants(const std::string& word);

struct QueryExpansionOptions {
    bool includeSpelling = true;
    bool includeSynonyms = true;
    bool includePartialWords = true;
    /// Smart level only: treat question/wrapper words ("what does the Bible
    /// say about") as optional and plan relaxed fallback queries.  The lower
    /// levels require every word the user typed, like Exact does.
    bool naturalLanguage = true;
};

enum class RetrievalSource {
    ExactPhrase,
    OriginalTerms,
    NaveExactTopic,
    Semantic,
    Synonyms,
    Spelling,
    NaveExpandedTopic,
    AutomaticPrefix,
    TskCorroboration,
    CombinedExpansions,
    RelaxedTerms
};

struct SmartQuerySource {
    RetrievalSource source = RetrievalSource::OriginalTerms;
    std::string ftsQuery;
    double weight = 1.0;
    int tier = 2;
    /// The one strict source that is a superset of all the others.  Only it
    /// must be read in full; the rest contribute ranking and tiers.
    bool complete = false;
};

/// A decomposed Smart query.  Each source is retrieved and ranked separately,
/// so an automatic prefix or spelling correction cannot outrank the words the
/// user actually entered merely because it has a better FTS score.
struct SmartQueryPlan {
    std::vector<std::string> originalTerms;
    std::vector<std::string> coreTerms;
    std::vector<std::string> softTerms;
    std::vector<std::string> quotedTerms;
    std::vector<std::string> excludedTerms;
    /// Original wording with leading/trailing soft words trimmed.  Used for
    /// the exact-phrase boost and for Nave topic title lookups.
    std::string phrase;
    /// Every source here requires all core terms (directly or via an
    /// enabled expansion), so their union is the precise result set.
    std::vector<SmartQuerySource> lexicalSources;
    /// Smart only: each query drops one core term.  Used as a fallback when
    /// the strict sources find little.
    std::vector<SmartQuerySource> relaxedSources;
};

struct WeightedRankList {
    RetrievalSource source = RetrievalSource::OriginalTerms;
    double weight = 1.0;
    std::vector<std::string> resultIds;
    size_t originalTermCoverage = 0;
    /// Lower tiers always sort first; RRF only orders results within a tier.
    /// A candidate takes the best tier of the candidate lists containing it.
    int tier = 1;
    /// Boost lists reorder candidates found by other lists but never add
    /// results of their own.
    bool boostOnly = false;
    /// Members sort ahead of non-members of the same tier.  Used for the Nave
    /// topic the query names exactly: its verses are curated for that topic.
    bool promote = false;
};

struct RankedCandidate {
    std::string id;
    double fusedScore = 0.0;
    int tier = INT32_MAX;
    bool promoted = false;
    size_t originalTermCoverage = 0;
    size_t bestLexicalRank = static_cast<size_t>(-1);
    size_t semanticRank = static_cast<size_t>(-1);
    std::int64_t canonicalOrder = INT64_MAX;
};

/// Build independently ranked lexical retrieval sources for Smart search.
SmartQueryPlan buildSmartQueryPlan(
    const std::string& query,
    const std::string& language = "en",
    const std::unordered_map<std::string, std::vector<std::string>>& spellingAlternatives = {},
    QueryExpansionOptions options = {});

/// Tiered, weighted reciprocal-rank fusion.  Returned IDs are ordered by tier,
/// then fused score; ties are resolved by best source rank, canonical order,
/// and then stable lexical ID order.
std::vector<std::string> fuseRankedResults(
    const std::vector<WeightedRankList>& rankedLists,
    size_t maxResults = 0,
    double rankConstant = 60.0,
    const std::unordered_map<std::string, std::int64_t>& canonicalOrders = {});

/// Split search input, preserving quoted phrases and a trailing '*' as an
/// explicit word prefix. Unary '-' exclusions are intentionally omitted from
/// this positive-term view; SmartQueryPlan records them separately.
/// With synonyms enabled, recognize known multi-word expressions as phrases.
std::vector<std::string> queryTerms(const std::string& query,
                                  const std::string& language = "en",
                                  bool includeSynonyms = false);

/// The positive terms a query requires: queryTerms() minus the optional
/// wrapper words Smart ignores ("what does the Bible say about").  Used for
/// highlighting so optional words are not marked in every snippet.
std::vector<std::string> coreQueryTerms(const std::string& query,
                                        const std::string& language,
                                        bool includeSynonyms,
                                        bool naturalLanguage);

/// Build an FTS5 query using synonyms and vocabulary-validated corrections.
/// Each query term is expanded with enabled alternatives, then
/// combined with OR within each word group and AND across word groups.
std::string buildSmartFtsQuery(const std::string& query,
                               const std::string& language = "en",
                               const std::unordered_map<std::string, std::vector<std::string>>& spellingAlternatives = {},
                               QueryExpansionOptions options = {});

/// A match result with scoring metadata for smart search ranking.
struct ScoredMatch {
    int rowIndex = -1;          // Index into result set
    double relevanceScore = 0;  // BM25-like base relevance
    double fuzzyScore = 0;      // Fuzzy match quality (0-1)
    double combinedScore = 0;   // Weighted combination for final sort
    bool exactMatch = false;    // At least one query term matched exactly
    bool synonymMatch = false;  // Match came via synonym expansion
};

/// Score and rank results from a smart search. Takes the original query terms
/// and the text of each result, returning scored entries sorted best-first.
std::vector<ScoredMatch> scoreSmartResults(
    const std::vector<std::string>& queryTerms,
    const std::vector<std::string>& resultTexts,
    const std::string& language = "en");

} // namespace smart_search
} // namespace verdad

#endif // VERDAD_SMART_SEARCH_H
