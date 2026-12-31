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

namespace fs = std::filesystem;

namespace {
int failures = 0;

void expect(bool condition, const std::string& description) {
    if (condition) return;
    std::cerr << "FAILED: " << description << '\n';
    ++failures;
}

bool contains(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

void expectContains(const std::string& text, const std::string& part,
                    const std::string& description) {
    expect(contains(text, part), description + "\n  wanted: " + part + "\n  in: " + text);
}

void expectMissing(const std::string& text, const std::string& part,
                   const std::string& description) {
    expect(!contains(text, part), description + "\n  unwanted: " + part + "\n  in: " + text);
}

void addModule(const fs::path& library, const std::string& name,
               const std::string& filters,
               const std::vector<std::pair<std::string, std::string>>& verses) {
    const fs::path data = library / "modules" / name;
    fs::create_directories(data);
    fs::create_directories(library / "mods.d");
    std::ofstream(library / "mods.d" / (name + ".conf"))
        << '[' << name << "]\nDataPath=./modules/" << name << "/\nModDrv=RawText\n"
        << "SourceType=OSIS\nEncoding=UTF-8\nLang=grc\nDescription=" << name << '\n'
        << filters;

    const std::string path = data.string() + "/";
    sword::RawText::createModule(path.c_str());
    sword::RawText module(path.c_str());
    for (const auto& verse : verses) {
        module.setKey(sword::VerseKey(verse.first.c_str()));
        module.setEntry(verse.second.c_str());
    }
}

const std::string kGloss = R"(<span class="verdad-inline-marker gloss-marker">)";
const std::string kXlit = R"(<span class="verdad-inline-marker xlit-marker">)";

void testBibleText(verdad::SwordManager& sword) {
    const std::string html = sword.getChapterText("Glossed", "John", 1, false, 0, {});

    expectContains(html,
                   R"(<span class="w glossed" data-strong="G3588" data-morph="T-NSM">)"
                   R"(<span class="wt">ὁ</span>)" + kGloss + "the</span>"
                   R"(<span class="verdad-inline-marker strongs-marker">)",
                   "the gloss comes between the word and its Strong's number");
    expectContains(html, R"(<span class="wt">λόγος·</span>)" + kGloss + "a word, speech</span>",
                   "punctuation stays with the word, above the gloss");
    expectContains(html, kGloss + "a “bath”: a measure</span>",
                   "a gloss with a colon is shown whole");
    expectContains(html, R"(<span class="w glossed"><span class="wt">ἦν</span>)" + kGloss +
                             "was</span></span>",
                   "a word with only a gloss shows it");
    expectContains(html, R"(<span class="w" data-strong="G2316">)",
                   "a word without a gloss is not marked as glossed");
    expectMissing(html, "<ruby>", "SWORD's own gloss markup is replaced");

    for (const std::string& text :
         {sword.getParallelText({"Glossed", "Plain"}, "John", 1, false, 0, {}),
          sword.getInterlinearText({"Glossed", "Plain"}, "John", 1, 0, {}),
          sword.getVerseText("Glossed", "John 1:1")}) {
        expectContains(text, kGloss + "the</span>", "every view has the glosses");
    }
}

void testTransliterations(verdad::SwordManager& sword) {
    const std::string html = sword.getChapterText("Transliterated", "John", 1, false, 0, {});

    expectContains(html,
                   R"(<span class="w glossed transliterated" data-strong="G3588" data-morph="T-NSM">)"
                   R"(<span class="wt">ὁ</span>)" + kXlit + "ho</span>" + kGloss + "the</span>"
                   R"(<span class="verdad-inline-marker strongs-marker">)",
                   "the transliteration comes right below the word, above its gloss");
    expectContains(html, R"(<span class="w glossed transliterated"><span class="wt">λόγος·</span>)" +
                             kXlit + "logos</span>" + kGloss + "a word</span></span>",
                   "a word with a gloss is whole, and punctuation stays with it");
    expectContains(html, R"(<span class="w transliterated" data-strong="G2258">)"
                         R"(<span class="wt">ἦν</span>)" + kXlit + "ēn</span>"
                         R"(<span class="verdad-inline-marker strongs-marker">)",
                   "the transliteration comes above the Strong's number");
    expectContains(html, R"(<span class="w transliterated"><span class="wt">Θεὸς</span>)" + kXlit +
                             "the&apos;os</span></span>",
                   "a word with only a transliteration, without a script but with an "
                   "entity, shows it");
    expectContains(html, R"(<span class="wt">Κύριος</span>)" + kXlit + "kurios</span>",
                   "a word with markup inside shows its transliteration");
    expectContains(html, R"(<span class="wt">Θεοῦ</span>)" + kXlit + "theou</span>",
                   "a tag broken over two lines is read");
    expectMissing(html, "nothing", "a transliteration without a word is left out");
    expectMissing(html, "Latn", "the name of the script is not shown");

    for (const std::string& text :
         {sword.getParallelText({"Transliterated", "Plain"}, "John", 1, false, 0, {}),
          sword.getInterlinearText({"Transliterated", "Plain"}, "John", 1, 0, {}),
          sword.getVerseText("Transliterated", "John 1:1")}) {
        expectContains(text, kXlit + "ho</span>", "every view has the transliterations");
    }

    const std::string plain = sword.getVersePlainText("Transliterated", "John 1:1");
    expectContains(plain, "λόγος", "copied text has the words");
    expectMissing(plain, "logos", "copied text has no transliterations");
    expectMissing(sword.getVerseInsertText("Transliterated", "John 1:1"), "logos",
                  "text inserted in a studypad has no transliterations");
    expect(sword.search("Transliterated", "logos", -2, "", {}).empty(),
           "searching does not find transliterations");
    expect(sword.search("Transliterated", "λόγος", -2, "", {}).size() == 1,
           "searching finds the words");

    sword.clearRenderCaches();
    expectContains(sword.getVerseText("Transliterated", "John 1:1"), kXlit,
                   "copying and searching leave the transliterations on for display");
}

void testCopiedText(verdad::SwordManager& sword) {
    const std::string plain = sword.getVersePlainText("Glossed", "John 1:1");
    expectContains(plain, "λόγος", "copied text has the words");
    expectMissing(plain, "speech", "copied text has no glosses");
    expectMissing(sword.getVerseInsertText("Glossed", "John 1:1"), "speech",
                  "text inserted in a studypad has no glosses");

    expect(sword.search("Glossed", "speech", -2, "", {}).empty(),
           "searching does not find glosses");
    const auto found = sword.search("Glossed", "λόγος", -2, "", {});
    expect(found.size() == 1, "searching finds the words");
    if (!found.empty()) {
        expectMissing(found.front().text, "speech", "search results have no glosses");
    }

    sword.clearRenderCaches();
    expectContains(sword.getVerseText("Glossed", "John 1:1"), kGloss,
                   "copying and searching leave the glosses on for display");
}

void testModules(const verdad::SwordManager& sword) {
    expect(sword.moduleHasGlosses("Glossed"), "a module with OSISGlosses has glosses");
    expect(sword.moduleHasGlosses("OldName"), "a module with OSISRuby has glosses");
    expect(!sword.moduleHasGlosses("Plain"), "a module without the filter has none");
    expect(!sword.moduleHasGlosses("Missing"), "a missing module has none");
    expect(sword.moduleHasTransliterations("Transliterated"),
           "a module with OSISXlit has transliterations");
    expect(!sword.moduleHasTransliterations("Glossed"),
           "a module without OSISXlit has no transliterations");
}

void testTenseNumbers(verdad::SwordManager& sword) {
    const std::string html = sword.getChapterText("TenseNumbers", "John", 1, false, 0, {});
    expectContains(html, R"(<span class="w" data-strong="G1080" data-morph="V-AAI-3S G5656">)",
                   "a Greek tense number is not one of the word's Strong's numbers");
    expectContains(html, R"(<span class="w" data-strong="H0559" data-morph="TH8799">)",
                   "a Hebrew tense number is not one of the word's Strong's numbers");
    expectMissing(html, "strongs:8799", "a tense number has no Strong's link");
}
}

int main() {
    const fs::path home = fs::temp_directory_path() /
        ("verdad-gloss-test-" + std::to_string(std::random_device{}()));
    const fs::path library = home / ".sword";
    const std::string strongs = "GlobalOptionFilter=OSISStrongs\nGlobalOptionFilter=OSISMorph\n";
    addModule(library, "Glossed", strongs + "GlobalOptionFilter=OSISGlosses\n", {
        {"John 1:1",
         R"(<w lemma="strong:G3588" morph="robinson:T-NSM" gloss="the">ὁ</w> )"
         R"(<w lemma="strong:G3056" gloss="a word, speech">λόγος</w>· )"
         R"(<w gloss="was">ἦν</w> <w lemma="strong:G2316">Θεὸς</w>)"},
        {"John 1:2", R"(<w lemma="strong:G943" gloss=":a “bath”: a measure">βάτος</w>)"},
    });
    addModule(library, "Transliterated",
              strongs + "GlobalOptionFilter=OSISGlosses\nGlobalOptionFilter=OSISXlit\n", {
        {"John 1:1",
         R"(<w lemma="strong:G3588" morph="robinson:T-NSM" gloss="the" xlit="Latn:ho">ὁ</w> )"
         R"(<w gloss="a word" xlit="Latn:logos">λόγος</w>· )"
         R"(<w lemma="strong:G2258" xlit="Latn:ēn">ἦν</w> )"
         R"(<w xlit="Latn:nothing"></w><w xlit="Latn:nothing"/>)"
         R"(<w xlit="the&apos;os">Θεὸς</w>)"},
        {"John 1:2", R"(<w xlit="Latn:kurios"><divineName>Κύριος</divineName></w> )"
                     "<w\nxlit=\"Latn:theou\">Θεοῦ</w>"},
    });
    addModule(library, "OldName", "GlobalOptionFilter=OSISRuby\n", {});
    addModule(library, "Plain", strongs, {{"John 1:1", R"(<w lemma="strong:G3588">ὁ</w>)"}});

    addModule(library, "TenseNumbers", strongs, {
        {"John 1:1",
         R"(<w lemma="strong:G1080" morph="robinson:V-AAI-3S strongsMorph:G5656">ἐγέννησεν</w> )"
         R"(<w lemma="strong:H0559" morph="strongMorph:TH8799">said</w>)"},
    });

    // Use only the modules above, never the ones installed on this computer.
    setenv("HOME", home.c_str(), 1);
    setenv("SWORD_PATH", library.c_str(), 1);

    {
        verdad::SwordManager sword;
        expect(sword.initialize(), "the test library opens");
        testBibleText(sword);
        testCopiedText(sword);
        testTransliterations(sword);
        testModules(sword);
        testTenseNumbers(sword);
    }

    std::error_code ignored;
    fs::remove_all(home, ignored);
    if (failures) return EXIT_FAILURE;
    std::cout << "Gloss tests passed.\n";
    return EXIT_SUCCESS;
}
