#include "project/GreekSource.h"

#include "app/Translations.h"
#include "project/Digest.h"
#include "project/SqliteStatement.h"
#include "project/UnicodeText.h"

#include <algorithm>
#include <cstdlib>

namespace verdad {
namespace {

std::string describeEnding(const std::string& ending) {
    std::string out;
    for (const char c : ending) {
        const char* word = nullptr;
        switch (c) {
        case '1': word = "First Person"; break;
        case '2': word = "Second Person"; break;
        case '3': word = "Third Person"; break;
        // Case comes first, then number and gender.
        case 'N': word = out.find("Plural") == std::string::npos &&
                                 out.find("Singular") == std::string::npos
                             ? "Nominative" : "Neuter"; break;
        case 'G': word = "Genitive"; break;
        case 'D': word = "Dative"; break;
        case 'A': word = "Accusative"; break;
        case 'S': word = "Singular"; break;
        case 'P': word = "Plural"; break;
        case 'M': word = "Masculine"; break;
        case 'F': word = "Feminine"; break;
        default: return ending;
        }
        out += (out.empty() ? "" : " ") + std::string(word);
    }
    return out;
}

/// The published descriptions call particles participles, don't say what kind
/// of word some codes stand for, and are missing for some pronouns.
std::string describeParsing(const std::string& code, const std::string& published) {
    if (code.compare(0, 3, "PRT") == 0) return "Particle";
    const char* kind = nullptr;
    if (code.size() > 2 && code[1] == '-') {
        switch (code[0]) {
        case 'T': kind = "Article"; break;
        case 'P': kind = "Personal Pronoun"; break;
        case 'F': kind = "Reflexive Pronoun"; break;
        case 'D': kind = "Demonstrative Pronoun"; break;
        case 'C': kind = "Reciprocal Pronoun"; break;
        case 'K': kind = "Correlative Pronoun"; break;
        case 'I': kind = "Interrogative Pronoun"; break;
        case 'X': kind = "Indefinite Pronoun"; break;
        case 'Q': kind = "Correlative or Interrogative Pronoun"; break;
        case 'S': kind = "Possessive Pronoun"; break;
        default: break;
        }
    }
    if (!kind) return published.empty() ? code : published;
    if (code[0] == 'S' && code.size() == 7) {
        // "S-1PASF" is "our", said of one feminine thing.
        return std::string(kind) + " " + describeEnding(code.substr(2, 2)) + ", " +
               describeEnding(code.substr(4));
    }
    const std::string rest =
        published.empty() ? describeEnding(code.substr(2, code.find('-', 2) - 2)) : published;
    return std::string(kind) + " " + rest;
}

/// What the descriptions are made of. Longer ones come first.
constexpr const char* kGrammarTerms[] = {
    trLater("Correlative or Interrogative Pronoun"),
    trLater("Middle or Passive Deponent"),
    trLater("Demonstrative Pronoun"),
    trLater("Interrogative Pronoun"),
    trLater("Correlative Pronoun"),
    trLater("Possessive Pronoun"),
    trLater("Indefinite Pronoun"),
    trLater("Reciprocal Pronoun"),
    trLater("Reflexive Pronoun"),
    trLater("Middle or Passive"),
    trLater("Personal Pronoun"),
    trLater("Second Pluperfect"),
    trLater("Middle Deponent"),
    trLater("Passive Deponent"),
    trLater("Second Perfect"),
    trLater("Second Aorist"),
    trLater("Second Future"),
    trLater("Second Person"),
    trLater("First Person"),
    trLater("Third Person"),
    trLater("Proper name"),
    trLater("Conjunction"),
    trLater("Conditional"),
    trLater("Indeclinable"),
    trLater("Interjection"),
    trLater("Preposition"),
    trLater("Subjunctive"),
    trLater("Accusative"),
    trLater("Imperative"),
    trLater("Indicative"),
    trLater("Infinitive"),
    trLater("Nominative"),
    trLater("Participle"),
    trLater("Pluperfect"),
    trLater("Adjective"),
    trLater("Imperfect"),
    trLater("Masculine"),
    trLater("Deponent"),
    trLater("Feminine"),
    trLater("Genitive"),
    trLater("Optative"),
    trLater("Particle"),
    trLater("Singular"),
    trLater("Aramaic"),
    trLater("Article"),
    trLater("Numeral"),
    trLater("Passive"),
    trLater("Perfect"),
    trLater("Present"),
    trLater("Pronoun"),
    trLater("Active"),
    trLater("Adverb"),
    trLater("Aorist"),
    trLater("Dative"),
    trLater("Future"),
    trLater("Hebrew"),
    trLater("Letter"),
    trLater("Middle"),
    trLater("Neuter"),
    trLater("Plural"),
    trLater("Noun"),
    trLater("Verb"),
    trLater("or"),
};

bool isContentCode(const std::string& code) {
    const std::string kind = code.substr(0, code.find('-'));
    return kind == "N" || kind == "V" || kind == "A" || kind == "ADV" || kind == "HEB" ||
           kind == "ARAM";
}

} // namespace

std::string GreekWord::parsingText() const {
    std::string out;
    for (std::size_t at = 0; at < parsing.size();) {
        std::size_t length = 0;
        for (const char* term : kGrammarTerms) {
            const std::size_t size = std::char_traits<char>::length(term);
            const std::size_t end = at + size;
            if (parsing.compare(at, size, term) != 0) continue;
            if (end < parsing.size() && parsing[end] != ' ' && parsing[end] != ',') continue;
            out += tr(term);
            length = size;
            break;
        }
        // Anything else stays as it is, up to the next word.
        if (length == 0) {
            length = std::min(parsing.find(' ', at), parsing.size()) - at;
            out += parsing.substr(at, length);
        }
        at += length;
        while (at < parsing.size() && (parsing[at] == ' ' || parsing[at] == ',')) {
            out += parsing[at++];
        }
    }
    return out;
}

const std::string& GreekWord::shortGloss(const std::string& language) const {
    for (const auto& wanted : {language, std::string("en")}) {
        const auto found = shortGlosses.find(wanted);
        if (found != shortGlosses.end()) return found->second;
    }
    return gloss;
}

const std::string& GreekLexeme::meaning(const std::string& language) const {
    const auto found = language == "en" ? shortGlosses.end() : shortGlosses.find(language);
    return found == shortGlosses.end() ? gloss : found->second;
}

GreekSource::~GreekSource() {
    close();
}

void GreekSource::close() {
    if (db_) sqlite3_close(db_);
    db_ = nullptr;
    textId_.clear();
    version_.clear();
    edition_ = 0;
}

bool GreekSource::open(const std::filesystem::path& path, std::string& error) {
    close();
    if (sqlite3_open_v2(path.u8string().c_str(), &db_, SQLITE_OPEN_READONLY, nullptr) !=
        SQLITE_OK) {
        error = tr("The Greek text could not be opened: {problem}",
                   {{"problem", db_ ? sqlite3_errmsg(db_) : tr("out of memory")}});
        close();
        return false;
    }
    textId_ = metadata("text_id");
    // The importer's own version matters too, since it can change the text.
    version_ = metadata("source_sha256") + "/" + metadata("generator_version");
    edition_ = std::atoi(metadata("generator_version").c_str());
    SqliteStatement check(db_, "SELECT id, text FROM verses LIMIT 1");
    if (textId_.empty() || !check.row()) {
        error = tr("This file isn't a Greek text made for Verdad.");
        close();
        return false;
    }
    return true;
}

std::map<std::string, std::string> GreekSource::glossTerms() const {
    std::map<std::string, std::string> out;
    SqliteStatement query(db_, "SELECT substr(key, 13), value FROM metadata "
                               "WHERE substr(key, 1, 12) = 'gloss_terms_'");
    while (query.row()) out[query.text(0)] = query.text(1);
    return out;
}

std::string GreekSource::metadata(const std::string& key) const {
    SqliteStatement query(db_, "SELECT value FROM metadata WHERE key = ?");
    query.bind(key);
    return query.row() ? query.text(0) : std::string();
}

std::string GreekSource::verseText(int verse) const {
    SqliteStatement query(db_, "SELECT text FROM verses WHERE id = ?");
    query.bind(std::int64_t{verse});
    return query.row() ? query.text(0) : std::string();
}

std::string GreekSource::fingerprint(int verse) const {
    const std::string text = verseText(verse);
    return text.empty() ? std::string() : makeFingerprint(textId_, text);
}

std::vector<int> GreekSource::verses(int first, int last) const {
    std::vector<int> out;
    SqliteStatement query(db_, "SELECT id FROM verses WHERE id BETWEEN ? AND ? ORDER BY id");
    query.bind(std::int64_t{first}).bind(std::int64_t{last});
    while (query.row()) out.push_back(static_cast<int>(query.integer(0)));
    return out;
}

std::vector<GreekBook> GreekSource::books() const {
    std::vector<GreekBook> out;
    SqliteStatement query(
        db_, "SELECT b.number, b.name, max(v.chapter) FROM books b "
             "JOIN verses v ON v.book = b.number GROUP BY b.number ORDER BY b.number");
    while (query.row()) {
        GreekBook book;
        book.number = static_cast<int>(query.integer(0));
        book.name = query.text(1);
        book.chapters = static_cast<int>(query.integer(2));
        out.push_back(std::move(book));
    }
    return out;
}

std::vector<GreekWord> GreekSource::words(int verse) const {
    std::map<std::string, std::map<std::string, std::string>> glosses;
    // Older files don't have this table, so they give nothing here.
    SqliteStatement words(
        db_, "SELECT DISTINCT g.strong, g.language, g.gloss FROM words w "
             "JOIN glosses g ON g.strong = w.strong WHERE w.verse_id = ?");
    words.bind(std::int64_t{verse});
    while (words.row()) glosses[words.text(0)][words.text(1)] = words.text(2);

    std::vector<GreekWord> out;
    SqliteStatement query(
        db_, "SELECT w.surface, l.lemma, w.strong, w.morph, m.description, l.gloss "
             "FROM words w JOIN lexemes l ON l.strong = w.strong "
             "JOIN morphology m ON m.code = w.morph "
             "WHERE w.verse_id = ? ORDER BY w.position");
    query.bind(std::int64_t{verse});
    while (query.row()) {
        GreekWord word;
        word.text = query.text(0);
        word.lemma = query.text(1);
        word.strong = query.text(2);
        word.parsing = describeParsing(query.text(3), query.text(4));
        word.gloss = query.text(5);
        word.shortGlosses = glosses[word.strong];
        word.hasContent = isContentCode(query.text(3));
        out.push_back(std::move(word));
    }
    return out;
}

std::map<std::string, int> GreekSource::verseCounts() const {
    std::map<std::string, int> out;
    SqliteStatement query(
        db_, "SELECT strong, count(DISTINCT verse_id) FROM words GROUP BY strong");
    while (query.row()) out[query.text(0)] = static_cast<int>(query.integer(1));
    return out;
}

std::vector<GreekLexeme> GreekSource::lexemes() const {
    std::map<std::string, std::map<std::string, std::string>> glosses;
    SqliteStatement words(db_, "SELECT strong, language, gloss FROM glosses");
    while (words.row()) glosses[words.text(0)][words.text(1)] = words.text(2);

    std::vector<GreekLexeme> out;
    SqliteStatement query(
        db_, "SELECT l.strong, l.lemma, l.gloss, count(DISTINCT w.verse_id) AS verses "
             "FROM lexemes l JOIN words w ON w.strong = l.strong "
             "GROUP BY l.strong ORDER BY verses DESC, l.lemma");
    while (query.row()) {
        GreekLexeme lexeme;
        lexeme.strong = query.text(0);
        lexeme.lemma = query.text(1);
        lexeme.gloss = query.text(2);
        lexeme.shortGlosses = std::move(glosses[lexeme.strong]);
        lexeme.verses = static_cast<int>(query.integer(3));
        out.push_back(std::move(lexeme));
    }
    return out;
}

std::vector<int> GreekSource::versesWith(const std::string& strong) const {
    std::vector<int> out;
    SqliteStatement query(
        db_, "SELECT DISTINCT verse_id FROM words WHERE strong = ? ORDER BY verse_id");
    query.bind(strong);
    while (query.row()) out.push_back(static_cast<int>(query.integer(0)));
    return out;
}

std::string GreekSource::makeFingerprint(const std::string& textId,
                                         const std::string& verseText) {
    std::string name = textId;
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : static_cast<char>(c);
    });
    return name + ":" + sha1Hex(normalizeNfc(verseText)).substr(0, 8);
}

} // namespace verdad
