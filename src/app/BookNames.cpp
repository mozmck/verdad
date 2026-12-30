#include "app/BookNames.h"

#include "app/Translations.h"
#include "project/UnicodeText.h"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <string>

namespace verdad {
namespace {

struct Book {
    const char* name;        // SWORD's name, which is the one that is saved
    const char* text;        // the name to translate
    const char* shortNames;  // to translate; null for a book that has none
    const char* others;      // more names in English, for finding the book
};

constexpr const char* kName = "a book";
constexpr const char* kShortNames = "short names of a book";

constexpr int kUsualBooks = 66;

/// The 66 books, and then what some Bibles have besides them. The translation of
/// the short names may be a list with commas: the first one is shown, and the others
/// are only accepted when somebody types them.
constexpr Book kBooks[] = {
    {"Genesis", trcLater("a book", "Genesis"),
     trcLater("short names of a book", "Gen"), "Ge, Gn"},
    {"Exodus", trcLater("a book", "Exodus"),
     trcLater("short names of a book", "Exod"), "Ex, Exo"},
    {"Leviticus", trcLater("a book", "Leviticus"),
     trcLater("short names of a book", "Lev"), "Le, Lv"},
    {"Numbers", trcLater("a book", "Numbers"),
     trcLater("short names of a book", "Num"), "Nu, Nm, Nb"},
    {"Deuteronomy", trcLater("a book", "Deuteronomy"),
     trcLater("short names of a book", "Deut"), "De, Dt"},
    {"Joshua", trcLater("a book", "Joshua"),
     trcLater("short names of a book", "Josh"), "Jos"},
    {"Judges", trcLater("a book", "Judges"),
     trcLater("short names of a book", "Judg"), "Jdg, Jud"},
    {"Ruth", trcLater("a book", "Ruth"),
     trcLater("short names of a book", "Ruth"), "Ru, Rth"},
    {"I Samuel", trcLater("a book", "1 Samuel"),
     trcLater("short names of a book", "1 Sam"), "1 Sa, 1 Sm"},
    {"II Samuel", trcLater("a book", "2 Samuel"),
     trcLater("short names of a book", "2 Sam"), "2 Sa, 2 Sm"},
    {"I Kings", trcLater("a book", "1 Kings"),
     trcLater("short names of a book", "1 Kgs"), "1 Ki, 1 Kin"},
    {"II Kings", trcLater("a book", "2 Kings"),
     trcLater("short names of a book", "2 Kgs"), "2 Ki, 2 Kin"},
    {"I Chronicles", trcLater("a book", "1 Chronicles"),
     trcLater("short names of a book", "1 Chr"), "1 Ch"},
    {"II Chronicles", trcLater("a book", "2 Chronicles"),
     trcLater("short names of a book", "2 Chr"), "2 Ch"},
    {"Ezra", trcLater("a book", "Ezra"),
     trcLater("short names of a book", "Ezra"), "Ezr"},
    {"Nehemiah", trcLater("a book", "Nehemiah"),
     trcLater("short names of a book", "Neh"), "Ne"},
    {"Esther", trcLater("a book", "Esther"),
     trcLater("short names of a book", "Esth"), "Es, Est"},
    {"Job", trcLater("a book", "Job"),
     trcLater("short names of a book", "Job"), "Jb"},
    {"Psalms", trcLater("a book", "Psalms"),
     trcLater("short names of a book", "Ps"), "Psalm, Psa, Psm"},
    {"Proverbs", trcLater("a book", "Proverbs"),
     trcLater("short names of a book", "Prov"), "Pr, Prv"},
    {"Ecclesiastes", trcLater("a book", "Ecclesiastes"),
     trcLater("short names of a book", "Eccl"), "Ec, Ecc, Qoh"},
    {"Song of Solomon", trcLater("a book", "Song of Solomon"),
     trcLater("short names of a book", "Song"), "Song of Songs, Canticles, So, SoS"},
    {"Isaiah", trcLater("a book", "Isaiah"),
     trcLater("short names of a book", "Isa"), "Is"},
    {"Jeremiah", trcLater("a book", "Jeremiah"),
     trcLater("short names of a book", "Jer"), "Je, Jr"},
    {"Lamentations", trcLater("a book", "Lamentations"),
     trcLater("short names of a book", "Lam"), "La"},
    {"Ezekiel", trcLater("a book", "Ezekiel"),
     trcLater("short names of a book", "Ezek"), "Eze, Ezk"},
    {"Daniel", trcLater("a book", "Daniel"),
     trcLater("short names of a book", "Dan"), "Da, Dn"},
    {"Hosea", trcLater("a book", "Hosea"),
     trcLater("short names of a book", "Hos"), "Ho"},
    {"Joel", trcLater("a book", "Joel"),
     trcLater("short names of a book", "Joel"), "Jl"},
    {"Amos", trcLater("a book", "Amos"),
     trcLater("short names of a book", "Amos"), "Am"},
    {"Obadiah", trcLater("a book", "Obadiah"),
     trcLater("short names of a book", "Obad"), "Ob"},
    {"Jonah", trcLater("a book", "Jonah"),
     trcLater("short names of a book", "Jonah"), "Jon, Jnh"},
    {"Micah", trcLater("a book", "Micah"),
     trcLater("short names of a book", "Mic"), "Mi"},
    {"Nahum", trcLater("a book", "Nahum"),
     trcLater("short names of a book", "Nah"), "Na"},
    {"Habakkuk", trcLater("a book", "Habakkuk"),
     trcLater("short names of a book", "Hab"), "Hb"},
    {"Zephaniah", trcLater("a book", "Zephaniah"),
     trcLater("short names of a book", "Zeph"), "Zep, Zp"},
    {"Haggai", trcLater("a book", "Haggai"),
     trcLater("short names of a book", "Hag"), "Hg"},
    {"Zechariah", trcLater("a book", "Zechariah"),
     trcLater("short names of a book", "Zech"), "Zec, Zc"},
    {"Malachi", trcLater("a book", "Malachi"),
     trcLater("short names of a book", "Mal"), "Ml"},
    {"Matthew", trcLater("a book", "Matthew"),
     trcLater("short names of a book", "Matt"), "Mt"},
    {"Mark", trcLater("a book", "Mark"),
     trcLater("short names of a book", "Mark"), "Mk, Mr"},
    {"Luke", trcLater("a book", "Luke"),
     trcLater("short names of a book", "Luke"), "Lk, Lu"},
    {"John", trcLater("a book", "John"),
     trcLater("short names of a book", "John"), "Jn, Jhn"},
    {"Acts", trcLater("a book", "Acts"),
     trcLater("short names of a book", "Acts"), "Ac, Acts of the Apostles"},
    {"Romans", trcLater("a book", "Romans"),
     trcLater("short names of a book", "Rom"), "Ro, Rm"},
    {"I Corinthians", trcLater("a book", "1 Corinthians"),
     trcLater("short names of a book", "1 Cor"), "1 Co"},
    {"II Corinthians", trcLater("a book", "2 Corinthians"),
     trcLater("short names of a book", "2 Cor"), "2 Co"},
    {"Galatians", trcLater("a book", "Galatians"),
     trcLater("short names of a book", "Gal"), "Ga"},
    {"Ephesians", trcLater("a book", "Ephesians"),
     trcLater("short names of a book", "Eph"), ""},
    {"Philippians", trcLater("a book", "Philippians"),
     trcLater("short names of a book", "Phil"), "Php"},
    {"Colossians", trcLater("a book", "Colossians"),
     trcLater("short names of a book", "Col"), ""},
    {"I Thessalonians", trcLater("a book", "1 Thessalonians"),
     trcLater("short names of a book", "1 Thess"), "1 Th, 1 Ts"},
    {"II Thessalonians", trcLater("a book", "2 Thessalonians"),
     trcLater("short names of a book", "2 Thess"), "2 Th, 2 Ts"},
    {"I Timothy", trcLater("a book", "1 Timothy"),
     trcLater("short names of a book", "1 Tim"), "1 Ti, 1 Tm"},
    {"II Timothy", trcLater("a book", "2 Timothy"),
     trcLater("short names of a book", "2 Tim"), "2 Ti, 2 Tm"},
    {"Titus", trcLater("a book", "Titus"),
     trcLater("short names of a book", "Titus"), "Tit"},
    {"Philemon", trcLater("a book", "Philemon"),
     trcLater("short names of a book", "Phlm"), "Phm"},
    {"Hebrews", trcLater("a book", "Hebrews"),
     trcLater("short names of a book", "Heb"), "He"},
    {"James", trcLater("a book", "James"),
     trcLater("short names of a book", "Jas"), "Jam, Jm"},
    {"I Peter", trcLater("a book", "1 Peter"),
     trcLater("short names of a book", "1 Pet"), "1 Pe, 1 Pt"},
    {"II Peter", trcLater("a book", "2 Peter"),
     trcLater("short names of a book", "2 Pet"), "2 Pe, 2 Pt"},
    {"I John", trcLater("a book", "1 John"),
     trcLater("short names of a book", "1 John"), "1 Jn, 1 Jhn"},
    {"II John", trcLater("a book", "2 John"),
     trcLater("short names of a book", "2 John"), "2 Jn, 2 Jhn"},
    {"III John", trcLater("a book", "3 John"),
     trcLater("short names of a book", "3 John"), "3 Jn, 3 Jhn"},
    {"Jude", trcLater("a book", "Jude"),
     trcLater("short names of a book", "Jude"), ""},
    {"Revelation of John", trcLater("a book", "Revelation"),
     trcLater("short names of a book", "Rev"), "Re, Rv, Apocalypse"},
    {"I Esdras", trcLater("a book", "1 Esdras"), nullptr, "1 Esd"},
    {"II Esdras", trcLater("a book", "2 Esdras"), nullptr, "2 Esd"},
    {"Tobit", trcLater("a book", "Tobit"), nullptr, "Tob"},
    {"Judith", trcLater("a book", "Judith"), nullptr, "Jdt"},
    {"Esther (Greek)", trcLater("a book", "Esther (Greek)"), nullptr, "EsthGr"},
    {"Additions to Esther", trcLater("a book", "Additions to Esther"), nullptr, "AddEsth"},
    {"Wisdom", trcLater("a book", "Wisdom"), nullptr, "Wis"},
    {"Sirach", trcLater("a book", "Sirach"), nullptr, "Sir, Ecclesiasticus"},
    {"Baruch", trcLater("a book", "Baruch"), nullptr, "Bar"},
    {"Epistle of Jeremiah", trcLater("a book", "Epistle of Jeremiah"), nullptr, "EpJer"},
    {"Additions to Daniel", trcLater("a book", "Additions to Daniel"), nullptr, "AddDan"},
    {"Prayer of Azariah", trcLater("a book", "Prayer of Azariah"), nullptr, "PrAzar"},
    {"Susanna", trcLater("a book", "Susanna"), nullptr, "Sus"},
    {"Bel and the Dragon", trcLater("a book", "Bel and the Dragon"), nullptr, "Bel"},
    {"Fourteenth Vision of Daniel", trcLater("a book", "Fourteenth Vision of Daniel"),
     nullptr, "FVD"},
    {"I Maccabees", trcLater("a book", "1 Maccabees"), nullptr, "1 Macc"},
    {"II Maccabees", trcLater("a book", "2 Maccabees"), nullptr, "2 Macc"},
    {"III Maccabees", trcLater("a book", "3 Maccabees"), nullptr, "3 Macc"},
    {"IV Maccabees", trcLater("a book", "4 Maccabees"), nullptr, "4 Macc"},
    {"Prayer of Manasses", trcLater("a book", "Prayer of Manasses"), nullptr, "PrMan"},
    {"Additional Psalm", trcLater("a book", "Additional Psalm"), nullptr, "AddPs"},
    {"Odes", trcLater("a book", "Odes"), nullptr, ""},
    {"Psalms of Solomon", trcLater("a book", "Psalms of Solomon"), nullptr, "PssSol"},
    {"Laodiceans", trcLater("a book", "Laodiceans"), nullptr, "EpLao"},
    {"I Enoch", trcLater("a book", "1 Enoch"), nullptr, "1 En"},
};

/// Books by the keys of their names.
using Index = std::map<std::string, const Book*>;

bool isDigit(char c) {
    return c >= '0' && c <= '9';
}

/// How many bytes the letter at this place has. 0 if there is something else, such as
/// a space, a dash, or a quotation mark, also one that isn't ASCII.
std::size_t letterAt(const std::string& text, std::size_t at) {
    const auto byte = [&text](std::size_t i) {
        return i < text.size() ? static_cast<unsigned char>(text[i]) : 0u;
    };
    const unsigned lead = byte(at);
    if (lead < 0x80) return std::isalpha(static_cast<int>(lead)) ? 1 : 0;
    if (lead < 0xC3) return 0;                                             // up to U+00BF
    if (lead == 0xE2 && (byte(at + 1) == 0x80 || byte(at + 1) == 0x81)) return 0;  // dashes
    if (lead == 0xE3 && byte(at + 1) == 0x80) return 0;                    // Chinese signs
    if (lead == 0xEF && byte(at + 1) == 0xBC) return 0;                    // wide signs
    const std::size_t length = lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
    return at + length <= text.size() ? length : 0;
}

/// How many bytes the sign at this place has, if it can stand inside of a name.
std::size_t joinerAt(const std::string& text, std::size_t at) {
    if (at >= text.size()) return 0;
    for (const char* joiner : {" ", "\t", ".", "'", "-", "(", "\xE2\x80\x99", "\xC2\xA0",
                               "\xC2\xAA", "\xC2\xBA", "\xC2\xB0"}) {
        const std::string sign = joiner;
        if (text.compare(at, sign.size(), sign) == 0) return sign.size();
    }
    return 0;
}

/// The end of the name that begins here, such as "1. Samuel" or "Esther (Greek)".
/// The same place if none does.
std::size_t nameEnd(const std::string& text, std::size_t start) {
    std::size_t at = start;
    if (isDigit(text[at])) {
        // The number of the book, but not of a verse.
        if (text[at] > '4' || (at > 0 && text[at - 1] == ':')) return start;
        ++at;
        while (const std::size_t sign = joinerAt(text, at)) at += sign;
    }
    if (!letterAt(text, at)) return start;
    std::size_t end = at;
    while (at < text.size()) {
        if (const std::size_t letter = letterAt(text, at)) {
            end = at += letter;
        } else if (const std::size_t sign = joinerAt(text, at)) {
            at += sign;
        } else {
            break;
        }
    }
    if (end < text.size() && text[end] == ')' &&
        text.find('(', start) < end) {
        ++end;
    }
    return end;
}

/// The same for every way to write a name: "II Kings", "2 kings" and "2KINGS".
std::string keyOf(const std::string& name) {
    const std::string text = foldLetters(name);
    std::string key;
    std::size_t at = 0;
    const std::size_t word = text.find_first_not_of("iv");
    if (word != std::string::npos && !letterAt(text, word)) {
        const std::string roman = text.substr(0, word);
        key = roman == "i" ? "1" : roman == "ii" ? "2" : roman == "iii" ? "3"
              : roman == "iv" ? "4" : "";
        if (!key.empty()) at = word;
    }
    while (at < text.size()) {
        const std::size_t length = isDigit(text[at]) ? 1 : letterAt(text, at);
        key.append(text, at, length);
        at += std::max<std::size_t>(1, length);
    }
    return key;
}

/// Adds the names of a list with commas. A name that is there already stays.
void addNames(Index& index, const std::string& names, const Book& book) {
    for (std::size_t start = 0; start <= names.size();) {
        const std::size_t end = std::min(names.find(',', start), names.size());
        const std::string key = keyOf(names.substr(start, end - start));
        if (!key.empty()) index.emplace(key, &book);
        start = end + 1;
    }
}

/// The translation, or null if there is none.
const char* translation(const char* context, const char* text) {
    if (!text) return nullptr;
    const char* translated = trc(context, text);
    return translated == text ? nullptr : translated;
}

/// Only the full names in English, which mean the same book in every language.
const Index& englishNames() {
    static const Index index = [] {
        Index out;
        for (const Book& book : kBooks) {
            addNames(out, book.name, book);
            addNames(out, book.text, book);
        }
        return out;
    }();
    return index;
}

/// The short names in English too.
const Index& allEnglishNames() {
    static const Index index = [] {
        Index out = englishNames();
        for (const Book& book : kBooks) {
            if (book.shortNames) addNames(out, book.shortNames, book);
            addNames(out, book.others, book);
        }
        return out;
    }();
    return index;
}

/// The names in the language of the user, which is always the same one except in tests.
std::shared_ptr<const Index> ownNames() {
    static std::mutex mutex;
    static std::string language;
    static std::shared_ptr<const Index> index;
    const std::lock_guard<std::mutex> lock(mutex);
    if (index && language == uiLanguage()) return index;

    auto out = std::make_shared<Index>();
    for (const Book& book : kBooks) {
        if (const char* name = translation(kName, book.text)) addNames(*out, name, book);
    }
    for (const Book& book : kBooks) {
        if (const char* names = translation(kShortNames, book.shortNames)) {
            addNames(*out, names, book);
        }
    }
    language = uiLanguage();
    index = std::move(out);
    return index;
}

const Book* find(const Index& index, const std::string& key) {
    const auto found = index.find(key);
    return found == index.end() ? nullptr : found->second;
}

/// The only book with a name that begins like this. The 66 books go before the others.
const Book* findBeginning(const Index& index, const std::string& key) {
    const Book* first[2] = {};
    bool several[2] = {};
    for (auto at = index.lower_bound(key);
         at != index.end() && at->first.compare(0, key.size(), key) == 0; ++at) {
        const int rank = at->second - kBooks < kUsualBooks ? 0 : 1;
        if (!first[rank]) first[rank] = at->second;
        several[rank] = several[rank] || first[rank] != at->second;
    }
    const int rank = first[0] ? 0 : 1;
    return several[rank] ? nullptr : first[rank];
}

/// The book that somebody means with an English name, a short one, or its beginning.
const Book* findEnglish(const std::string& name) {
    const std::string key = keyOf(name);
    const Book* book = find(allEnglishNames(), key);
    return book || key.size() < 3 ? book : findBeginning(allEnglishNames(), key);
}

/// The text with other names of the books. A name for which `rename` gives "" stays.
template <typename Rename>
std::string renameBooks(const std::string& text, const Rename& rename) {
    std::string out;
    std::size_t at = 0;
    while (at < text.size()) {
        const std::size_t end = nameEnd(text, at);
        const std::string name = end > at ? rename(text.substr(at, end - at)) : "";
        if (!name.empty()) {
            out += name;
            at = end;
            if (at < text.size() && text[at] == '.') ++at;  // "Gen. 1:1"
            if (at < text.size() && isDigit(text[at])) out += ' ';
        } else if (isDigit(text[at])) {
            while (at < text.size() && isDigit(text[at])) out += text[at++];
        } else {
            const std::size_t next = std::max(end, at + 1);
            out.append(text, at, next - at);
            at = next;
        }
    }
    return out;
}

std::string shownReference(const std::string& reference, bool isShort) {
    if (uiLanguage() == "en") return reference;
    return renameBooks(reference, [isShort](const std::string& name) -> std::string {
        const Book* book = findEnglish(name);
        if (!book) return "";
        if (isShort) {
            if (const char* names = translation(kShortNames, book->shortNames)) {
                const std::string all = names;
                return all.substr(0, all.find(','));
            }
        }
        const char* shown = translation(kName, book->text);
        return shown ? shown : "";
    });
}

} // namespace

std::string referenceText(const std::string& reference) {
    return shownReference(reference, false);
}

std::string shortReferenceText(const std::string& reference) {
    return shownReference(reference, true);
}

std::string englishReference(const std::string& typed) {
    if (uiLanguage() == "en") return typed;
    const auto own = ownNames();
    return renameBooks(typed, [&own](const std::string& name) -> std::string {
        const std::string key = keyOf(name);
        if (const Book* book = find(*own, key)) return book->name;
        if (key.size() < 2 || find(englishNames(), key)) return "";
        // SWORD understands what is left, such as short names in English.
        const Book* book = findBeginning(*own, key);
        return book ? book->name : "";
    });
}

std::string englishReference(const std::string& typed, const std::string& saved) {
    return typed == referenceText(saved) ? saved : englishReference(typed);
}

std::string englishBook(const std::string& name) {
    if (uiLanguage() == "en") return "";
    const Book* book = find(*ownNames(), keyOf(name));
    return book ? book->name : "";
}

std::string swordBook(const std::string& name) {
    const Book* book = findEnglish(name);
    return book ? book->name : "";
}

} // namespace verdad
