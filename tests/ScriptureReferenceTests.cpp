#include "app/BookNames.h"
#include "app/Translations.h"
#include "reading/ReadingPlanGenerator.h"
#include "sword/ScriptureReference.h"
#include "sword/SwordManager.h"

#include <rawtext.h>
#include <versekey.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace {
int failures = 0;

void check(const std::string& text,
           const std::vector<std::pair<std::string, std::string>>& expected) {
    const auto refs = verdad::scripture::verseReferences(text);
    const auto ranges = verdad::scripture::verseReferenceRanges(text);
    if (refs.size() != expected.size() || ranges.size() != expected.size()) {
        std::cerr << "Wrong reference count for: " << text << " (got "
                  << refs.size() << ", expected " << expected.size() << ")\n";
        ++failures;
        return;
    }
    for (size_t i = 0; i < refs.size(); ++i) {
        const auto& ref = refs[i];
        int start = -1, end = -1;
        const std::string target = verdad::scripture::verseReferenceAtPosition(
            text, ref.start + 1, &start, &end);
        if (text.substr(ref.start, ref.end - ref.start) != expected[i].first ||
            ref.reference != expected[i].second || target != ref.reference ||
            start != ref.start || end != ref.end ||
            ranges[i] != std::make_pair(ref.start, ref.end)) {
            std::cerr << "Incorrect link for: " << text << " -> " << ref.reference << '\n';
            ++failures;
        }
    }
}

void expectSame(const std::string& given, const std::string& wanted, const std::string& what) {
    if (given == wanted) return;
    std::cerr << verdad::uiLanguage() << ": " << what << ": \"" << given << "\" instead of \""
              << wanted << "\"\n";
    ++failures;
}

/// Bibles that have the first verse of every book, or only of the New Testament.
void addBibles(const std::filesystem::path& library) {
    std::filesystem::create_directories(library / "mods.d");
    for (const std::string name : {"Whole", "NewTestament"}) {
        const std::filesystem::path data = library / "modules" / name;
        std::filesystem::create_directories(data);
        std::ofstream(library / "mods.d" / (name + ".conf"))
            << '[' << name << "]\nDataPath=./modules/" << name << "/\nModDrv=RawText\n"
            << "SourceType=OSIS\nEncoding=UTF-8\nLang=en\nDescription=" << name << '\n';
        const std::string path = data.string() + "/";
        sword::RawText::createModule(path.c_str());
        sword::RawText module(path.c_str());
        sword::VerseKey key;
        for (key.setText(name == "Whole" ? "Genesis 1:1" : "Matthew 1:1"); !key.popError();
             key.setBook(key.getBook() + 1)) {
            module.setKey(key);
            module.setEntry("text");
        }
    }
}

/// The book that the Bible pane opens for what was typed, or "" if it stays where it is.
std::string openedBook(verdad::SwordManager& sword, const std::string& bible,
                       const std::string& typed) {
    return verdad::scripture::canonicalBookLabelForModule(
        sword, bible,
        verdad::SwordManager::parseVerseRef(verdad::englishReference(typed)).book);
}

/// The first reading and the number of readings, or what is wrong.
std::string planFor(verdad::SwordManager& sword, const std::string& bible,
                    const std::string& typed) {
    verdad::ReadingPlanGenerationRequest request;
    request.moduleName = bible;
    request.name = "Plan";
    request.startDateIso = "2027-01-01";
    request.timeframeKind = verdad::ReadingPlanTimeframeKind::Days;
    request.timeframeValue = 1;
    request.scopeRules.push_back(
        {verdad::ReadingPlanScopeKind::Books, 3, {verdad::englishReference(typed)}});
    verdad::ReadingPlan plan;
    std::string error;
    if (!verdad::generateReadingPlan(sword, request, plan, &error)) return error;
    const auto& passages = plan.days.front().passages;
    return passages.front().reference + ", " + std::to_string(passages.size());
}

/// Names of books that somebody types, which are the same in windows of every language.
void testTypedBooks(verdad::SwordManager& sword) {
    const std::vector<std::pair<std::string, std::string>> books = {
        {"I Samuel", "I Samuel"}, {"1 Samuel", "I Samuel"}, {"1 samuel", "I Samuel"},
        {"1Samuel", "I Samuel"}, {"1 Sam.", "I Samuel"}, {"2 Kings", "II Kings"},
        {"3 John", "III John"}, {"John", "John"}, {"Jn", "John"},
        {"Revelation", "Revelation of John"}, {"Rev", "Revelation of John"},
        {"Psalm", "Psalms"}, {"Song of Songs", "Song of Solomon"},
        {"Canticles", "Song of Solomon"}, {"Phm", "Philemon"},
        // Several books begin like this. SWORD chooses one.
        {"Jo", "John"}, {"Ma", "Matthew"},
        // A book that this Bible doesn't have.
        {"Tobit", "Tobit"},
        // Not a book.
        {"Nada", ""}, {"nada", ""}, {"grace", ""}, {"x", ""}, {"", ""}, {"5", ""},
    };
    for (const auto& [typed, wanted] : books) {
        expectSame(openedBook(sword, "Whole", typed + " 1:1"), wanted, "opened for " + typed);
    }
    expectSame(openedBook(sword, "Whole", "Nada 3:16"), "", "an unknown book");
    expectSame(openedBook(sword, "Whole", "3:16"), "", "a verse without a book");
    expectSame(openedBook(sword, "Whole", "16"), "", "a number");
    expectSame(openedBook(sword, "Whole", "1 John"), "I John", "a book without a chapter");
    expectSame(openedBook(sword, "NewTestament", "Genesis 1:1"), "Genesis",
               "a book that is only in other Bibles");
    expectSame(openedBook(sword, "NewTestament", "1 John 1:1"), "I John",
               "a book of the New Testament");
    expectSame(openedBook(sword, "NewTestament", "Nada 3:16"), "", "an unknown book");

    for (const std::string typed : {"I Samuel", "1 Samuel", "1 samuel", "1Samuel", "1 Sam"}) {
        expectSame(planFor(sword, "Whole", typed), "I Samuel 1, 93", "a plan with " + typed);
    }
    for (const std::string typed : {"Revelation of John", "Revelation", "revelation", "Rev"}) {
        expectSame(planFor(sword, "Whole", typed), "Revelation 1, 66", "a plan with " + typed);
    }
    expectSame(planFor(sword, "Whole", "2 Kings"), "II Kings 1, 75", "a plan");
    expectSame(planFor(sword, "Whole", "Psalm"), "Psalms 1, 450", "a plan");
    expectSame(planFor(sword, "NewTestament", "Revelation"), "Revelation 1, 66", "a plan");
    for (const auto& [bible, typed] : std::vector<std::pair<std::string, std::string>>{
             {"Whole", "Nada"}, {"NewTestament", "Genesis"}}) {
        expectSame(planFor(sword, bible, typed),
                   verdad::tr("Could not find the book \"{book}\" in the selected Bible module.",
                              {{"book", verdad::referenceText(typed)}}),
                   "a plan with an unknown book");
    }
}

void testTypedBooks(const std::string& languages) {
#ifndef _WIN32
    const std::filesystem::path home = std::filesystem::temp_directory_path() /
        ("verdad-typed-books-" + std::to_string(std::random_device{}()));
    addBibles(home / ".sword");
    // Use only the Bibles above, never the ones installed on this computer.
    setenv("HOME", home.c_str(), 1);
    setenv("SWORD_PATH", (home / ".sword").c_str(), 1);
    {
        verdad::SwordManager sword;
        if (!sword.initialize()) {
            std::cerr << "The test Bibles don't open\n";
            ++failures;
        }
        testTypedBooks(sword);
        expectSame(openedBook(sword, "Whole", "Mateo 5:3"), "", "Spanish in English windows");

        verdad::loadLanguage(languages, "es");
        testTypedBooks(sword);
        expectSame(openedBook(sword, "Whole", "Mateo 5:3"), "Matthew", "typed in Spanish");
        expectSame(openedBook(sword, "Whole", "1 Reyes 2"), "I Kings", "typed in Spanish");
        expectSame(planFor(sword, "Whole", "1 Samuel"), "I Samuel 1, 93", "typed in Spanish");
        expectSame(planFor(sword, "Whole", "Apocalipsis"), "Revelation 1, 66",
                   "typed in Spanish");
        verdad::loadLanguage(languages, "en");
    }
    std::error_code ignored;
    std::filesystem::remove_all(home, ignored);
#endif
}
}

int main(int argc, char** argv) {
    if (argc != 2) return EXIT_FAILURE;
    testTypedBooks(argv[1]);
    // The two reference lists from the Millenium studypad.
    check("(Mt 12:22-29; Luke 8:30-31; 10:18-20; 13:16; John 12:31-32; "
          "16:8-11; 17:15; Acts 26:18; Rom 16:20; Col 2:14-15; Eph 4:8; "
          "2 Thess 2:7; Heb 2:14-15; 1 Pet 3:19; 2 Pet 2:4; 1 John 2:13; "
          "3:8; 4:3-5; 5:18; Jude 6; Rev 12:10)", {
        {"Mt 12:22-29", "Matthew 12:22-29"},
        {"Luke 8:30-31", "Luke 8:30-31"}, {"10:18-20", "Luke 10:18-20"},
        {"13:16", "Luke 13:16"}, {"John 12:31-32", "John 12:31-32"},
        {"16:8-11", "John 16:8-11"}, {"17:15", "John 17:15"},
        {"Acts 26:18", "Acts 26:18"}, {"Rom 16:20", "Romans 16:20"},
        {"Col 2:14-15", "Colossians 2:14-15"}, {"Eph 4:8", "Ephesians 4:8"},
        {"2 Thess 2:7", "II Thessalonians 2:7"}, {"Heb 2:14-15", "Hebrews 2:14-15"},
        {"1 Pet 3:19", "I Peter 3:19"}, {"2 Pet 2:4", "II Peter 2:4"},
        {"1 John 2:13", "I John 2:13"}, {"3:8", "I John 3:8"},
        {"4:3-5", "I John 4:3-5"}, {"5:18", "I John 5:18"},
        {"Jude 6", "Jude 1:6"}, {"Rev 12:10", "Revelation of John 12:10"}
    });
    check("Ro 2:29; Ro 9:6-8; Gal 3:15-29; Gal 6:16; Eph 2:11-22; "
          "Phil 3:3; 1 Peter 2:9-10; Heb 8:6-13", {
        {"Ro 2:29", "Romans 2:29"}, {"Ro 9:6-8", "Romans 9:6-8"},
        {"Gal 3:15-29", "Galatians 3:15-29"}, {"Gal 6:16", "Galatians 6:16"},
        {"Eph 2:11-22", "Ephesians 2:11-22"}, {"Phil 3:3", "Philippians 3:3"},
        {"1 Peter 2:9-10", "I Peter 2:9-10"}, {"Heb 8:6-13", "Hebrews 8:6-13"}
    });
    check("See 1 John 2:13; 3:8 and read 2 Thess 2:7", {
        {"1 John 2:13", "I John 2:13"}, {"3:8", "I John 3:8"},
        {"2 Thess 2:7", "II Thessalonians 2:7"}
    });
    check("See mt.12:22–29,30; Mk 1:1; Lk 2:1; Jn 3:16, 18; 4:1-3", {
        {"mt.12:22–29", "Matthew 12:22-29"}, {"30", "Matthew 12:30"},
        {"Mk 1:1", "Mark 1:1"}, {"Lk 2:1", "Luke 2:1"},
        {"Jn 3:16", "John 3:16"}, {"18", "John 3:18"}, {"4:1-3", "John 4:1-3"}
    });
    check("II Tim 2:3; 1Jn 2:13; 3:8; Phlm 4, 6; 2 John 5; Obad 3", {
        {"II Tim 2:3", "II Timothy 2:3"}, {"1Jn 2:13", "I John 2:13"},
        {"3:8", "I John 3:8"}, {"Phlm 4", "Philemon 1:4"},
        {"6", "Philemon 1:6"}, {"2 John 5", "II John 1:5"}, {"Obad 3", "Obadiah 1:3"}
    });
    check("John 3:35—4:3, 5; 5 : 1 - 3", {
        {"John 3:35—4:3", "John 3:35-4:3"}, {"5", "John 4:5"},
        {"5 : 1 - 3", "John 5:1-3"}
    });
    check("John 3:16; 99:1; 4:5", {{"John 3:16", "John 3:16"}});
    check("John 3:16 and 18; 19", {{"John 3:16", "John 3:16"}});
    check("John 3:16. 18, 20", {{"John 3:16", "John 3:16"}});
    check("John 3:16;\n4:5", {{"John 3:16", "John 3:16"}});
    check("John 3:16;; 18", {{"John 3:16", "John 3:16"}});
    check("John 3; 18; 3:16; 4:5", {});
    check("Unknown 3:16; John 0:1; John 3:0; John 3:99; John 3:20-16; "
          "Jude 26; John 3:36-4:99; John 9999999999999999:1", {});
    check("xJohn 3:16; _John 3:16; John 3:16xyz; John 3:16:7", {});
    check("Génesis 1:1; María 3:4; éJohn 3:16", {});

    // The names in the language of the windows are found too. The links stay in English.
    verdad::loadLanguage(argv[1], "es");
    check("Véase Génesis 1:1-3; 2:4 y éxodo 3:14; también 1 Juan 2:13, Jud 6 y 1ª Pedro 2:9.", {
        {"Génesis 1:1-3", "Genesis 1:1-3"}, {"2:4", "Genesis 2:4"},
        {"éxodo 3:14", "Exodus 3:14"}, {"1 Juan 2:13", "I John 2:13"},
        {"Jud 6", "Jude 1:6"}, {"1ª Pedro 2:9", "I Peter 2:9"}
    });
    check("(Gá 3:28; Stg 1:5; 1 S 3:4; Ap 1:1–3; San Mateo 5:3)", {
        {"Gá 3:28", "Galatians 3:28"}, {"Stg 1:5", "James 1:5"}, {"1 S 3:4", "I Samuel 3:4"},
        {"Ap 1:1–3", "Revelation of John 1:1-3"}, {"San Mateo 5:3", "Matthew 5:3"}
    });
    check("1 John 2:13; Rom 8:1; Rev 1:1", {
        {"1 John 2:13", "I John 2:13"}, {"Rom 8:1", "Romans 8:1"},
        {"Rev 1:1", "Revelation of John 1:1"}
    });
    check("María 3:4; ñJuan 3:16; Juan 3:16ñ; Mateo 5; gracia 3:4", {});
    if (failures) return EXIT_FAILURE;
    std::cout << "Scripture reference regressions passed.\n";
    return EXIT_SUCCESS;
}
