#ifndef VERDAD_PROJECT_GREEK_SOURCE_H
#define VERDAD_PROJECT_GREEK_SOURCE_H

#include <filesystem>
#include <map>
#include <string>
#include <vector>

struct sqlite3;

namespace verdad {

/// One word of the source text, with what the lexicons say about it.
struct GreekWord {
    /// A few words to show under it, in this language if there is a gloss in
    /// it, or else in English.
    const std::string& shortGloss(const std::string& language) const;
    /// The parsing in the language of the program.
    std::string parsingText() const;

    std::string text;     // with accents, without punctuation
    std::string lemma;    // dictionary form
    std::string strong;   // Strong's number, such as "G191"
    std::string parsing;  // in English, such as "Article Nominative Singular Masculine"
    std::string gloss;    // English definition of the dictionary form
    std::map<std::string, std::string> shortGlosses;  // by language; none in older files
    bool hasContent = false;  // a noun, verb, adjective, adverb or foreign word
};

/// An entry in the word list of the source text.
struct GreekLexeme {
    /// What it means: the short gloss in this language if it isn't English and
    /// there is one, or else the English definition.
    const std::string& meaning(const std::string& language) const;

    std::string strong;
    std::string lemma;
    std::string gloss;  // English definition
    std::map<std::string, std::string> shortGlosses;  // by language, as in GreekWord
    int verses = 0;  // how many verses it occurs in
};

struct GreekBook {
    int number = 0;  // 40 to 66
    std::string name;
    int chapters = 0;
};

/// Read-only access to a source text made by tools/import_greek_source_text.py.
class GreekSource {
public:
    GreekSource() = default;
    ~GreekSource();
    GreekSource(const GreekSource&) = delete;
    GreekSource& operator=(const GreekSource&) = delete;

    bool open(const std::filesystem::path& path, std::string& error);
    void close();
    bool isOpen() const { return db_ != nullptr; }

    /// Short name of the text, such as "TR1894".
    const std::string& textId() const { return textId_; }

    /// Changes whenever the text is rebuilt from different source data.
    const std::string& version() const { return version_; }

    /// A number that is higher in a newer file of the text.
    int edition() const { return edition_; }

    /// Where the short glosses come from and their license, by language.
    std::map<std::string, std::string> glossTerms() const;

    /// Text of a verse (BBCCCVVV), or "" when the text doesn't have it.
    std::string verseText(int verse) const;

    /// Short code that changes when the text of the verse changes, such as
    /// "tr1894:1383f072". Empty when the text doesn't have the verse.
    std::string fingerprint(int verse) const;

    /// IDs of the verses from first to last, in order.
    std::vector<int> verses(int first, int last) const;

    std::vector<GreekBook> books() const;
    std::vector<GreekWord> words(int verse) const;

    /// How many verses each Strong's number occurs in.
    std::map<std::string, int> verseCounts() const;

    /// Every word of the text, the most common first.
    std::vector<GreekLexeme> lexemes() const;

    /// The verses that have a word, in order.
    std::vector<int> versesWith(const std::string& strong) const;

    static std::string makeFingerprint(const std::string& textId,
                                       const std::string& verseText);

private:
    std::string metadata(const std::string& key) const;

    sqlite3* db_ = nullptr;
    std::string textId_;
    std::string version_;
    int edition_ = 0;
};

} // namespace verdad

#endif // VERDAD_PROJECT_GREEK_SOURCE_H
