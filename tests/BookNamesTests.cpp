#include "app/BookNames.h"
#include "app/Translations.h"

#include <versekey.h>
#include <versificationmgr.h>

#include <cstdlib>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace verdad;

namespace {
int failures = 0;

void expectSame(const std::string& given, const std::string& wanted, const std::string& what) {
    if (given == wanted) return;
    std::cerr << "FAILED: " << uiLanguage() << ": " << what << ": \"" << given
              << "\" instead of \"" << wanted << "\"\n";
    ++failures;
}

void expect(bool condition, const std::string& what) {
    if (condition) return;
    std::cerr << "FAILED: " << uiLanguage() << ": " << what << '\n';
    ++failures;
}

/// The names of the books in every kind of Bible that SWORD knows, by their OSIS names.
std::map<std::string, std::string> swordBooks() {
    std::map<std::string, std::string> books;
    auto* manager = sword::VersificationMgr::getSystemVersificationMgr();
    for (const auto& name : manager->getVersificationSystems()) {
        const auto* system = manager->getVersificationSystem(name.c_str());
        for (int i = 0; i < system->getBookCount(); ++i) {
            books[system->getBook(i)->getOSISName()] = system->getBook(i)->getLongName();
        }
    }
    return books;
}

/// The names in Verdad's Greek text, which are not quite SWORD's.
const std::vector<std::string> kGreekTextBooks = {
    "Matthew", "Mark", "Luke", "John", "Acts", "Romans", "1 Corinthians", "2 Corinthians",
    "Galatians", "Ephesians", "Philippians", "Colossians", "1 Thessalonians",
    "2 Thessalonians", "1 Timothy", "2 Timothy", "Titus", "Philemon", "Hebrews", "James",
    "1 Peter", "2 Peter", "1 John", "2 John", "3 John", "Jude", "Revelation"};

/// What SWORD understands, or "" if it is not a place in the Bible.
std::string swordReference(const std::string& reference) {
    sword::VerseKey key;
    key.setAutoNormalize(true);
    key.setText(reference.c_str());
    return key.popError() ? "" : key.getText();
}

/// What has to be true in every language.
void testLanguage() {
    std::set<std::string> names;
    std::set<std::string> shortNames;
    for (const auto& [osis, book] : swordBooks()) {
        const std::string verse = book + " 2:3";
        const std::string shown = referenceText(verse);
        const std::string shownShort = shortReferenceText(verse);
        expect(names.insert(shown).second, "two books with the name " + shown);
        expect(shortNames.insert(shownShort).second, "two books with the name " + shownShort);
        expectSame(englishReference(shown), verse, "back from " + shown);
        expectSame(englishReference(shownShort), verse, "back from " + shownShort);
        expectSame(englishReference(referenceText(book)), book, "back from the name " + book);
        // English names go on working, and mean the same book as before.
        expectSame(englishReference(verse), verse, "in English");
        expectSame(swordBook(book), book, "the same book");
    }
    for (const auto& book : kGreekTextBooks) {
        const std::string wanted = swordReference(book + " 1:1");
        expectSame(swordReference(englishReference(referenceText(book + " 1:1"))), wanted,
                   "a book of the Greek text");
        expectSame(swordReference(englishReference(book + " 1:1")), wanted,
                   "a book of the Greek text in English");
        expectSame(swordBook(book) + " 1:1", wanted, "SWORD's name of a book of the Greek text");
    }
    for (const auto& [name, wanted] : std::vector<std::pair<std::string, std::string>>{
             {"1 Samuel", "I Samuel"}, {"1Samuel", "I Samuel"}, {"i samuel", "I Samuel"},
             {"1 Sam.", "I Samuel"}, {"2 Kgs", "II Kings"}, {"III John", "III John"},
             {"1 Jn", "I John"}, {"Rev", "Revelation of John"}, {"Psalm", "Psalms"},
             {"Song of Songs", "Song of Solomon"}, {"Jud", "Judges"}, {"Jude", "Jude"},
             {"Philem", "Philemon"},
             // Not clear, or not a book.
             {"Phi", ""}, {"Jo", ""}, {"Samuel", ""}, {"Nada", ""}, {"John 3", ""},
             {"3:16", ""}, {"16", ""}, {"", ""}}) {
        expectSame(swordBook(name), wanted, "the book \"" + name + "\"");
    }
}

void testEnglish() {
    // Nothing changes for somebody who uses Verdad in English.
    for (const char* text : {"I John 2:3", "1 John 2:3", "Jn 3:16", "Gen. 1:1", "gen 1", "",
                             "Mateo 5:3", "Matthew 5:3; 6:1", "nothing at all"}) {
        expectSame(referenceText(text), text, "shown");
        expectSame(shortReferenceText(text), text, "shown short");
        expectSame(englishReference(text), text, "typed");
        expectSame(englishReference(text, "John 1:1"), text, "changed");
    }
    expectSame(englishBook("Mateo"), "", "a Spanish name in English windows");
}

/// A language that has only a few of the names, in letters that aren't Latin.
void testUnfinishedLanguage() {
    expect(useTranslations("xx", R"(msgid ""
msgstr "Language: xx\n"

msgctxt "a book"
msgid "John"
msgstr "От Иоанна"

msgctxt "short names of a book"
msgid "John"
msgstr "Ин, Иоанн"

msgctxt "a book"
msgid "1 John"
msgstr "1 Иоанна"

msgctxt "a book"
msgid "Matthew"
msgstr "马太福音"
)"), "an unfinished language is read");
    testLanguage();
    expectSame(referenceText("John 3:16; I John 1:9; Mark 1:1"),
               "От Иоанна 3:16; 1 Иоанна 1:9; Mark 1:1", "shown");
    expectSame(shortReferenceText("John 3:16; I John 1:9"), "Ин 3:16; 1 Иоанна 1:9",
               "shown short");
    expectSame(englishReference("Иоанн 3:16; 1Иоанна 1:9"), "John 3:16; I John 1:9", "typed");
    expectSame(referenceText("Matthew 5:3"), "马太福音 5:3", "shown in Chinese");
    expectSame(englishReference("马太福音5:3，马太福音 6:1"), "Matthew 5:3，Matthew 6:1",
               "typed in Chinese");
}

void testSpanish() {
    for (const auto& [osis, book] : swordBooks()) {
        expectSame(englishBook(referenceText(book)), book, "a translation of " + osis);
    }

    const std::vector<std::vector<std::string>> shown = {
        // saved, shown, shown where there is little room
        {"Matthew 5:3", "Mateo 5:3", "Mt 5:3"},
        {"I John 2:3", "1 Juan 2:3", "1 Jn 2:3"},
        {"1 John 2", "1 Juan 2", "1 Jn 2"},
        {"1John 2:3", "1 Juan 2:3", "1 Jn 2:3"},
        {"Gen 1:1", "Génesis 1:1", "Gn 1:1"},
        {"Gen. 1:1", "Génesis 1:1", "Gn 1:1"},
        {"Matt.5.3", "Mateo 5.3", "Mt 5.3"},
        {"Revelation of John 22:21", "Apocalipsis 22:21", "Ap 22:21"},
        {"Revelation 22:21", "Apocalipsis 22:21", "Ap 22:21"},
        {"Song of Solomon 2:1", "Cantares 2:1", "Cnt 2:1"},
        {"Psalms 119:1-8", "Salmos 119:1-8", "Sal 119:1-8"},
        {"II Kings", "2 Reyes", "2 R"},
        {"Matthew 5:3-7:29", "Mateo 5:3-7:29", "Mt 5:3-7:29"},
        {"Matthew 28:20 - Mark 1:1", "Mateo 28:20 - Marcos 1:1", "Mt 28:20 - Mr 1:1"},
        {"Genesis 1; Matthew 1:1-3, 5; I John 2", "Génesis 1; Mateo 1:1-3, 5; 1 Juan 2",
         "Gn 1; Mt 1:1-3, 5; 1 Jn 2"},
        {"Genesis 1:3; 2 John 1:4", "Génesis 1:3; 2 Juan 1:4", "Gn 1:3; 2 Jn 1:4"},
        {"I Maccabees 1:1", "1 Macabeos 1:1", "1 Macabeos 1:1"},
        {"Esther (Greek) 1:1", "Ester (griego) 1:1", "Ester (griego) 1:1"},
        {"", "", ""},
        {"5:3", "5:3", "5:3"},
        {"Some heading 5", "Some heading 5", "Some heading 5"},
    };
    for (const auto& texts : shown) {
        expectSame(referenceText(texts[0]), texts[1], "shown");
        expectSame(shortReferenceText(texts[0]), texts[2], "shown short");
    }

    const std::vector<std::pair<std::string, std::string>> typed = {
        {"Mateo 5:3", "Matthew 5:3"},
        {"mateo 5:3", "Matthew 5:3"},
        {"MATEO 5:3", "Matthew 5:3"},
        {"  Mateo  5:3 ", "  Matthew  5:3 "},
        {"Mateo5:3", "Matthew 5:3"},
        {"Mt. 5:3", "Matthew 5:3"},
        {"1 Juan 2", "I John 2"},
        {"1Juan 2", "I John 2"},
        {"1ª Juan 2", "I John 2"},
        {"1.ª Juan 2", "I John 2"},
        {"I Juan 2", "I John 2"},
        {"II Reyes 2:1", "II Kings 2:1"},
        {"III Juan 1:2", "III John 1:2"},
        {"Juan 3:16", "John 3:16"},
        {"Juan", "John"},
        {"exodo 3", "Exodus 3"},
        {"Éxodo 3", "Exodus 3"},
        {"ÉXODO 3", "Exodus 3"},
        {"E\xCC\x81xodo 3", "Exodus 3"},  // an accent as a letter of its own
        {"Salmo 23", "Psalms 23"},
        {"Cantar de los Cantares 1:2", "Song of Solomon 1:2"},
        {"gén 1", "Genesis 1"},
        {"1 cor 13:4", "I Corinthians 13:4"},
        {"Hechos 2; Rom 8:1; 1 P 2:9", "Acts 2; Romans 8:1; I Peter 2:9"},
        {"Judas 6", "Jude 6"},
        {"Jud 6", "Jude 6"},
        {"Mateo 28:20-Marcos 1:1", "Matthew 28:20-Mark 1:1"},
        {"Mateo 1:1, 2 Juan 1:4", "Matthew 1:1, II John 1:4"},
        {"1 Macabeos 1:1", "I Maccabees 1:1"},
        {"San Juan 3:16", "John 3:16"},
        // English goes on working and stays as it was typed.
        {"Matthew 5:3", "Matthew 5:3"},
        {"1 John 2", "1 John 2"},
        {"Jn 3:16", "John 3:16"},
        {"Acts 2:38", "Acts 2:38"},
        {"rev 1:1", "rev 1:1"},
        {"James 1:5", "James 1:5"},
        // Not clear, or not a book.
        {"Ma 5", "Ma 5"},
        {"M 5:3", "M 5:3"},
        {"5:3", "5:3"},
        {"16", "16"},
        {"", ""},
        {"gracia 5", "gracia 5"},
    };
    for (const auto& [text, wanted] : typed) {
        expectSame(englishReference(text), wanted, "typed \"" + text + "\"");
    }
    for (const auto& [text, wanted] : std::vector<std::pair<std::string, std::string>>{
             {"Mateo 5:3", "Matthew 5:3"}, {"1 Juan 2", "I John 2:1"},
             {"1 Juan 2:3", "I John 2:3"}, {"Salmo 23:1", "Psalms 23:1"},
             {"Apocalipsis 1:1", "Revelation of John 1:1"}}) {
        expectSame(swordReference(englishReference(text)), wanted, "understood by SWORD");
    }

    // A reference that isn't changed stays as it was saved, however it was written.
    for (const char* saved : {"I John 2:3", "1 John 2:3", "Gen 1:1", "Revelation 1:1"}) {
        expectSame(englishReference(referenceText(saved), saved), saved, "not changed");
    }
    expectSame(englishReference("1 Juan 2:4", "1 John 2:3"), "I John 2:4", "changed");

    expectSame(englishBook("1 Tesalonicenses"), "I Thessalonians", "a book");
    expectSame(englishBook("Stg"), "James", "a short name");
    expectSame(englishBook("Mate"), "", "only a beginning");
    expectSame(englishBook("de"), "", "a word");
    expectSame(englishBook(""), "", "nothing");
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const std::string folder = argv[1];

    testEnglish();
    testLanguage();
    for (const auto& language : availableLanguages(folder)) {
        loadLanguage(folder, language);
        expectSame(uiLanguage(), language, "the language in use");
        testLanguage();
    }
    loadLanguage(folder, "es");
    testSpanish();
    testUnfinishedLanguage();
    loadLanguage(folder, "en");
    testEnglish();

    if (failures) return 1;
    std::cout << "Book names passed\n";
    return 0;
}
