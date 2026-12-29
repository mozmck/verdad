#ifndef VERDAD_PROJECT_AGREED_WORDS_H
#define VERDAD_PROJECT_AGREED_WORDS_H

#include "project/GreekSource.h"
#include "project/Reviewer.h"
#include "project/VerseState.h"

#include <map>
#include <string>
#include <vector>

namespace verdad {

/// A wording that somebody entered for a Greek word.
struct WordingEntry {
    std::string wording;
    std::string note;     // when to use it, or what to use elsewhere
    bool agreed = false;  // or only proposed
    std::string author;
    std::string madeAt;
};

/// The wordings that a project has for Greek words, by Strong's number. A word
/// has several when people changed it separately, until somebody chooses.
std::map<std::string, std::vector<WordingEntry>> wordingsOf(const ProjectDatabase& project);

/// A Greek word with the wordings for it, if there are any.
struct AgreedWord {
    GreekLexeme word;
    std::vector<WordingEntry> entries;
};

/// A verse that has a Greek word, and its wording now.
struct WordUse {
    int verse = 0;
    VerseState state = VerseState::NoDraft;
    std::string text;
};

/// The list of words that a translation should always translate alike. The
/// wordings that are agreed are given to the AI with every passage that has
/// the word.
class AgreedWords {
public:
    AgreedWords(ProjectDatabase& project, const GreekSource& greek);

    /// The words in the list, the most common first.
    std::vector<AgreedWord> list() const;

    /// Words of the Greek text that fit what somebody typed: Greek with or
    /// without accents, an English meaning, a wording or a Strong's number.
    /// Those in the list come first.
    std::vector<AgreedWord> find(const std::string& query) const;

    AgreedWord word(const std::string& strong) const;

    /// Put a wording in the list, in place of what is there for this word.
    bool save(const std::string& person, const std::string& strong, const std::string& wording,
              const std::string& note, bool agreed);

    bool remove(const std::string& person, const std::string& strong);

    /// The verses with this word that have been translated, with the wording
    /// that this person may see.
    std::vector<WordUse> uses(const std::string& strong, const std::string& person) const;

    /// Why the last change wasn't saved, in words for the user.
    const std::string& lastError() const { return error_; }

private:
    bool fail(const std::string& message);
    bool put(const std::string& person, Json body);

    ProjectDatabase& project_;
    const GreekSource& greek_;
    std::vector<GreekLexeme> lexemes_;
    std::vector<std::string> folded_;  // lemma and meaning, for finding them
    std::string error_;
};

/// Mark the words of a text that have an agreed wording in them, whatever is
/// put before or after it.
std::vector<TextPart> markWording(const std::string& text,
                                  const std::vector<WordingEntry>& entries);

} // namespace verdad

#endif // VERDAD_PROJECT_AGREED_WORDS_H
