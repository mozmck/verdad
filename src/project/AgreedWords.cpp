#include "project/AgreedWords.h"

#include "app/Translations.h"

#include "project/DraftText.h"
#include "project/ProjectDatabase.h"
#include "project/UnicodeText.h"

#include <algorithm>
#include <cctype>
#include <tuple>
#include <utility>

namespace verdad {
namespace {

constexpr const char* kAgreed = "approved";
constexpr const char* kProposed = "proposed";
constexpr const char* kRemoved = "removed";

bool isLetterByte(char c) {
    const auto byte = static_cast<unsigned char>(c);
    return byte >= 0x80 || std::isalnum(byte);
}

std::vector<std::string> wordsOf(const std::string& text) {
    std::vector<std::string> out;
    std::string word;
    for (const char c : text + " ") {
        if (c != ' ') {
            word += c;
        } else if (!word.empty()) {
            out.push_back(std::move(word));
            word.clear();
        }
    }
    return out;
}

enum class Match { None, Start, Whole };

/// Whether the text has a word that is, or begins with, this one.
Match matchWord(const std::string& text, const std::string& word) {
    Match best = Match::None;
    for (std::size_t at = text.find(word); at != std::string::npos; at = text.find(word, at + 1)) {
        if (at > 0 && isLetterByte(text[at - 1])) continue;
        const std::size_t end = at + word.size();
        if (end == text.size() || !isLetterByte(text[end])) return Match::Whole;
        best = Match::Start;
    }
    return best;
}

/// The Strong's number that was typed, such as "G25" for "25", or "".
std::string strongNumber(const std::string& query) {
    const std::string digits =
        !query.empty() && (query[0] == 'g' || query[0] == 'G') ? query.substr(1) : query;
    const bool number =
        !digits.empty() && std::all_of(digits.begin(), digits.end(), [](unsigned char c) {
            return std::isdigit(c);
        });
    const std::size_t first = digits.find_first_not_of('0');
    return number && first != std::string::npos ? "G" + digits.substr(first) : "";
}

} // namespace

std::map<std::string, std::vector<WordingEntry>> wordingsOf(const ProjectDatabase& project) {
    std::map<std::string, std::vector<WordingEntry>> out;
    for (const auto& record : project.liveRecords(RecordKind::Term)) {
        if (record.body.text("status") == kRemoved) continue;
        WordingEntry entry;
        entry.wording = record.body.text("wording");
        entry.note = record.body.text("note");
        entry.agreed = record.body.text("status") == kAgreed;
        entry.author = record.author;
        entry.madeAt = record.madeAt;
        auto& entries = out[record.body.text("strong")];
        const bool repeated =
            std::any_of(entries.begin(), entries.end(), [&](const WordingEntry& other) {
                return other.wording == entry.wording && other.note == entry.note &&
                       other.agreed == entry.agreed;
            });
        if (!repeated) entries.push_back(std::move(entry));
    }
    return out;
}

AgreedWords::AgreedWords(ProjectDatabase& project, const GreekSource& greek)
    : project_(project)
    , greek_(greek)
    , lexemes_(greek.lexemes()) {
    folded_.reserve(lexemes_.size());
    for (const auto& lexeme : lexemes_) {
        std::string text = lexeme.lemma + " " + lexeme.gloss;
        const std::string& meaning = lexeme.meaning(uiLanguage());
        if (meaning != lexeme.gloss) text += " " + meaning;
        folded_.push_back(foldLetters(text));
    }
}

bool AgreedWords::fail(const std::string& message) {
    error_ = message;
    return false;
}

std::vector<AgreedWord> AgreedWords::list() const {
    auto wordings = wordingsOf(project_);
    std::vector<AgreedWord> out;
    for (const auto& lexeme : lexemes_) {
        const auto found = wordings.find(lexeme.strong);
        if (found == wordings.end()) continue;
        out.push_back({lexeme, std::move(found->second)});
        wordings.erase(found);
    }
    // Words that another Greek text has.
    for (auto& [strong, entries] : wordings) {
        GreekLexeme lexeme;
        lexeme.strong = strong;
        out.push_back({std::move(lexeme), std::move(entries)});
    }
    return out;
}

AgreedWord AgreedWords::word(const std::string& strong) const {
    AgreedWord out;
    out.word.strong = strong;
    for (const auto& lexeme : lexemes_) {
        if (lexeme.strong == strong) out.word = lexeme;
    }
    const auto wordings = wordingsOf(project_);
    if (const auto found = wordings.find(strong); found != wordings.end()) {
        out.entries = found->second;
    }
    return out;
}

std::vector<AgreedWord> AgreedWords::find(const std::string& query) const {
    const auto wanted = wordsOf(foldLetters(query));
    const std::string number = wanted.size() == 1 ? strongNumber(wanted[0]) : "";
    if (wanted.empty()) return {};

    const auto wordings = wordingsOf(project_);
    // Entries of the list first, then whole words, then the most common.
    std::vector<std::tuple<bool, bool, std::size_t>> found;
    for (std::size_t i = 0; i < lexemes_.size(); ++i) {
        const auto entries = wordings.find(lexemes_[i].strong);
        const bool listed = entries != wordings.end();
        if (!number.empty()) {
            if (lexemes_[i].strong == number) found.emplace_back(!listed, false, i);
            continue;
        }
        std::string text = folded_[i];
        if (listed) {
            for (const auto& entry : entries->second) {
                text += " " + foldLetters(entry.wording + " " + entry.note);
            }
        }
        bool all = true;
        bool whole = true;
        for (const auto& part : wanted) {
            const Match match = matchWord(text, part);
            all = all && match != Match::None;
            whole = whole && match == Match::Whole;
        }
        if (all) found.emplace_back(!listed, !whole, i);
    }
    std::sort(found.begin(), found.end());

    std::vector<AgreedWord> out;
    for (const auto& item : found) {
        const GreekLexeme& lexeme = lexemes_[std::get<2>(item)];
        const auto entries = wordings.find(lexeme.strong);
        out.push_back({lexeme, entries == wordings.end() ? std::vector<WordingEntry>()
                                                         : entries->second});
    }
    return out;
}

bool AgreedWords::put(const std::string& person, Json body) {
    if (person.empty()) return fail(tr("Enter your name first."));
    std::vector<ProjectRecord> before;
    for (auto& record : project_.liveRecords(RecordKind::Term)) {
        if (record.body.text("strong") == body.text("strong")) before.push_back(std::move(record));
    }
    if (before.size() == 1 && before[0].body == body) return true;
    std::vector<std::string> replaces;
    for (const auto& record : before) replaces.push_back(record.id);
    return project_.add(makeRecord(RecordKind::Term, 0, person, std::move(body),
                                   std::move(replaces))) == ProjectDatabase::AddResult::Added ||
           fail(project_.lastError());
}

bool AgreedWords::save(const std::string& person,
                       const std::string& strong,
                       const std::string& wording,
                       const std::string& note,
                       bool agreed) {
    const std::string cleanWording = cleanDraftText(wording, project_.language());
    const std::string cleanNote = cleanDraftText(note, project_.language());
    if (cleanWording.empty()) return fail(tr("Write the wording first."));
    Json body = Json::object();
    body.set("strong", strong);
    body.set("wording", cleanWording);
    body.set("status", agreed ? kAgreed : kProposed);
    if (!cleanNote.empty()) body.set("note", cleanNote);
    return put(person, std::move(body));
}

bool AgreedWords::remove(const std::string& person, const std::string& strong) {
    const auto entries = word(strong).entries;
    if (entries.empty()) return true;
    // Records are never deleted, so this one says that the word is taken out.
    Json body = Json::object();
    body.set("strong", strong);
    body.set("wording", entries.back().wording);
    body.set("status", kRemoved);
    return put(person, std::move(body));
}

std::vector<WordUse> AgreedWords::uses(const std::string& strong,
                                       const std::string& person) const {
    std::vector<WordUse> out;
    const auto verses = greek_.versesWith(strong);
    if (verses.empty()) return out;
    const auto results = project_.verseResults(verses.front(), verses.back());
    for (const int verse : verses) {
        const auto result = results.find(verse);
        if (result == results.end()) continue;
        WordUse use;
        use.verse = verse;
        use.state = result->second.state;
        use.text = wordingSeenBy(person, result->second, project_.recordsForVerse(verse));
        if (!use.text.empty()) out.push_back(std::move(use));
    }
    return out;
}

std::vector<TextPart> markWording(const std::string& text,
                                  const std::vector<WordingEntry>& entries) {
    const auto pieces = wordPieces(text);
    std::vector<std::string> folded;
    for (const auto& piece : pieces) folded.push_back(foldLetters(piece));
    std::vector<bool> marks(pieces.size());
    for (const auto& entry : entries) {
        const auto wanted = wordsOf(foldLetters(entry.wording));
        if (wanted.empty() || wanted.size() > pieces.size()) continue;
        for (std::size_t i = 0; i + wanted.size() <= pieces.size(); ++i) {
            bool same = true;
            for (std::size_t j = 0; j < wanted.size(); ++j) {
                same = same && folded[i + j].find(wanted[j]) != std::string::npos;
            }
            if (!same) continue;
            for (std::size_t j = 0; j < wanted.size(); ++j) marks[i + j] = true;
        }
    }
    std::vector<TextPart> out;
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        if (out.empty() || out.back().marked != marks[i]) out.push_back({"", marks[i]});
        out.back().text += pieces[i];
    }
    return out;
}

} // namespace verdad
