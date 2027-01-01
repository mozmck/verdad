#include "sword/Capitals.h"
#include "sword/SwordManager.h"

#include <filemgr.h>
#include <rawld.h>
#include <swbuf.h>
#include <utilstr.h>
#include <versekey.h>
#include <zipcomprs.h>
#include <zverse.h>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <regex>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace {
int failures = 0;

void expect(bool condition, const std::string& description, const std::string& html) {
    if (condition) return;
    std::cerr << "FAILED: " << description << "\n  in: " << html << '\n';
    ++failures;
}

void addConfig(const fs::path& library, const std::string& name,
                const std::string& entries, const std::string& sourceType = "OSIS") {
    fs::create_directories(library / "mods.d");
    std::ofstream(library / "mods.d" / (name + ".conf"))
        << '[' << name << "]\nSourceType=" << sourceType
        << "\nEncoding=UTF-8\nLang=en\nDescription=" << name
        << '\n' << entries;
}

/// Writes a compressed commentary, the kind most modules are. SWORD itself only
/// opens them for reading.
class CommentaryWriter : public sword::zVerse {
public:
    explicit CommentaryWriter(const std::string& path)
        : zVerse(path.c_str(), sword::FileMgr::RDWR, CHAPTERBLOCKS, new sword::ZipCompress()) {}

    void add(const char* reference, const char* text) {
        const sword::VerseKey key(reference);
        doSetText(key.getTestament(), key.getTestamentIndex(), text, -1);
    }
};

/// Writes a lexicon in which several entries can share one key, as the verb
/// stems in OSHM do. SWORD itself replaces an entry that has the same key.
void writeSharedKeyLexicon(
        const std::string& path,
        const std::vector<std::pair<std::string, std::string>>& entries) {
    std::ofstream index(path + ".idx", std::ios::binary);
    std::ofstream data(path + ".dat", std::ios::binary);
    std::uint32_t start = 0;
    const auto writeNumber = [&index](std::uint32_t value, int bytes) {
        for (int i = 0; i < bytes; ++i) index.put(static_cast<char>(value >> (8 * i)));
    };
    for (const auto& [key, text] : entries) {
        const std::string record = key + "\r\n" + text;
        const auto size = static_cast<std::uint32_t>(record.size());
        writeNumber(start, 4);
        writeNumber(size, 2);
        data << record;
        start += size;
    }
}

/// True when the block opened by `openTag` lasts until the end of the page and
/// every other block is closed inside it.
bool wrapsRestOfPage(const std::string& html, const std::string& openTag) {
    size_t pos = html.find(openTag);
    if (pos == std::string::npos) return false;
    int depth = 0;
    for (; pos != std::string::npos; pos = html.find('<', pos + 1)) {
        if (html.compare(pos, 5, "<div ") == 0 || html.compare(pos, 5, "<div>") == 0) {
            ++depth;
        } else if (html.compare(pos, 6, "</div>") == 0 && --depth == 0) {
            return html.find_first_not_of(" \r\n", pos + 6) == std::string::npos;
        }
    }
    return false;
}
}

int main() {
    const fs::path home = fs::temp_directory_path() /
        ("verdad-entry-markup-" + std::to_string(std::random_device{}()));
    const fs::path library = home / ".sword";
    const fs::path notes = library / "modules" / "notes";
    const fs::path days = library / "modules" / "days";
    const fs::path morph = library / "modules" / "morph";
    fs::create_directories(notes);
    fs::create_directories(days);
    fs::create_directories(morph);
    setenv("HOME", home.c_str(), 1);
    setenv("SWORD_PATH", library.c_str(), 1);

    // Blocks that run from one entry into the next, and one that never ends.
    addConfig(library, "Notes", "DataPath=./modules/notes/\nModDrv=zCom\n"
                                "BlockType=CHAPTER\nCompressType=ZIP\n");
    const std::string notesPath = notes.string() + "/";
    sword::zVerse::createModule(notesPath.c_str(), CHAPTERBLOCKS);
    {
        CommentaryWriter module(notesPath);
        module.add("Mark 4:1", R"(One <div sID="b1" type="introduction"/>first)");
        module.add("Mark 4:3", R"(<div eID="b1" type="introduction"/>Three <reference osisRef="Acts.3.26">Acts 3:26</reference>)");
        module.add("Mark 4:5", R"(Five <div sID="b2"/>last)");
        module.add("Mark 4:9", R"(Nine <reference osisRef="Gen.12.3">Gen 12:3</reference>)");
    }

    addConfig(library, "Days", "DataPath=./modules/days/days\nModDrv=RawLD\n"
                               "Feature=DailyDevotion\n");
    const std::string daysPath = (days / "days").string();
    sword::RawLD::createModule(daysPath.c_str());
    {
        sword::RawLD module(daysPath.c_str());
        module.setKey("01.01");
        module.setEntry(R"(<div type="section">Morning</div> <reference osisRef="Josh.5.12">Josh 5:12</reference>)");
    }

    addConfig(library, "Robinson", "DataPath=./modules/morph/robinson\nModDrv=RawLD\n",
               "TEI");
    const std::string morphPath = (morph / "robinson").string();
    sword::RawLD::createModule(morphPath.c_str());
    {
        sword::RawLD module(morphPath.c_str());
        module.setKey("V-RAI-3P");
        module.setEntry(R"(<entryFree sortKey="V-RAI-3P"> <title><hi rend="bold">V-RAI-3P</hi></title> <def> <hi rend="italic">Part of Speech</hi>: Verb<lb/><hi rend="italic">Tense</hi>: peRfect<lb/><hi rend="italic">Voice</hi>: Active<lb/><hi rend="italic">Mood</hi>: Indicative<lb/><hi rend="italic">Person</hi>: third<lb/><hi rend="italic">Number</hi>: Plural </def> </entryFree>)");
        module.setKey("A-GPM");
        module.setEntry(R"(<entryFree sortKey="A-GPM"> <title><hi rend="bold">A-GPM</hi></title> <def> <hi rend="italic">Part of Speech</hi>: Adjective<lb/><hi rend="italic">Case</hi>: Genitive<lb/><hi rend="italic">Number</hi>: Plural<lb/><hi rend="italic">Gender</hi>: Masculine </def> </entryFree>)");
        module.setKey("VZ-AAI3P");
        module.setEntry(R"(<entryFree sortKey="VZ-AAI3P"> <title><hi rend="bold">VZ-AAI3P</hi></title> <def><lb/><hi rend="italic">Part of speech:</hi> verb  <lb/><hi rend="italic">Mood:</hi> indicative </def> </entryFree>)");
        module.setKey("G5656");
        module.setEntry(R"(<entryFree sortKey="G5656"> <title><hi rend="bold">G5656</hi></title> <def> <ref target="V-AAI">V-AAI</ref> </def> </entryFree>)");
    }

    addConfig(library, "StrongsMorph", "DataPath=./modules/morph/strongsmorph\nModDrv=RawLD\n",
              "TEI");
    const std::string verbPath = (morph / "strongsmorph").string();
    sword::RawLD::createModule(verbPath.c_str());
    {
        sword::RawLD module(verbPath.c_str());
        module.setKey("TH8675");
        module.setEntry(R"(<entryFree sortKey="TH8675"> <title><hi rend="bold">TH8675</hi></title> <def> <hi rend="italic">Kethiv</hi>: another word </def> </entryFree>)");
        module.setKey("TH8799");
        module.setEntry(R"(<entryFree sortKey="TH8799"> <title><hi rend="bold">TH8799</hi></title> <def> <hi rend="italic">Stem</hi>: Qal<lb/><hi rend="italic">Mood</hi>: Imperfect </def> </entryFree>)");
    }

    addConfig(library, "StrongsGreek",
              "DataPath=./modules/morph/strongsgreek\nModDrv=RawLD\nFeature=GreekDef\n", "TEI");
    const std::string strongsPath = (morph / "strongsgreek").string();
    sword::RawLD::createModule(strongsPath.c_str());
    {
        sword::RawLD module(strongsPath.c_str());
        module.setKey("00031A");
        module.setEntry(R"(<entryFree n="0031a"> <orth>ἀγγέλλω</orth><lb/> <orth rend="bold" type="trans">ajggevllw</orth> <def> @@@@0031a </def> </entryFree>)");
        module.setKey("05656");
        module.setEntry(R"(<entryFree n="5656"> <def> @@@@5656 </def> </entryFree>)");
    }

    // SWORD writes only one entry for a key, so the two verb stems that share
    // one in OSHM are added to the index by hand.
    // The config tells which language a lexicon is for, whatever its name says.
    const std::pair<const char*, const char*> lexicons[] = {
        {"BDBGlosses_Strongs", "Feature=HebrewDef\n"},
        {"GreekHebrew", "Feature=GreekDef\n"},
        {"HebrewCodes", "Feature=HebrewParse\n"},
        {"PlainHebrew", ""},
        {"Webster", ""},
        {"GreekWords", ""},
    };
    for (const auto& [name, feature] : lexicons) {
        addConfig(library, name,
                  std::string("DataPath=./modules/morph/") + name + "\nModDrv=RawLD\n" + feature,
                  "TEI");
        sword::RawLD::createModule((morph / name).string().c_str());
    }
    {
        sword::RawLD module((morph / "BDBGlosses_Strongs").string().c_str());
        module.setKey("H7121");
        module.setEntry("<entryFree n=\"H7121\"><hi rend=\"italic\">proclaim</hi> "
                        "<sense n=\"Qal\">.<sense n=\"1\">.  <sense n=\"a\">. cry</sense> "
                        "<sense n=\"b\">. shout</sense></sense></sense></entryFree>");
    }
    {
        sword::RawLD module((morph / "GreekHebrew").string().c_str());
        module.setKey("G0001");
        module.setEntry("<entryFree n=\"G0001\"><sense n=\"0\">none</sense>"
                        "<sense n=\"II\">roman</sense><sense n=\"2. \">period</sense>"
                        "<sense n=\"(b) \">brackets</sense><sense>plain</sense>"
                        "<sense n=\"3\">... dots</sense></entryFree>");
    }
    {
        sword::RawLD module((morph / "GreekWords").string().c_str());
        for (const char* headword : {"00001", "ΛΌΓΟΣ", "ΔΈΩ", "ΔΈΩ_2", "ἌΝ_1", "ἌΝ_2", "TH0002",
                                     "ΣΩ͂ΜΑ", "ἍΙΔΗΣ", "ΑΥ̓́ΞΗΣΙΣ", "ῬΗ͂ΜΑ"}) {
            module.setKey(headword);
            module.setEntry((std::string("<entryFree>entry ") + headword + "</entryFree>").c_str());
        }
        module.setKey("ΕΙΔΟΝ");
        module.setEntry("<entryFree>from <ref><foreign xml:lang=\"grc\">ὁράω</foreign></ref>, "
                        "<ref target=\"λόγος\"><foreign xml:lang=\"grc\">λόγος</foreign></ref>, "
                        "<ref osisRef=\"John.1.1\"><hi rend=\"italic\">Jo</hi> 1:1</ref>, "
                        "<ref osisRef=\"John.1.2\">1:2</ref>, <ref>plain</ref>.</entryFree>");
    }
    addConfig(library, "OSHM", "DataPath=./modules/morph/oshm\nModDrv=RawLD\n", "TEI");
    writeSharedKeyLexicon((morph / "oshm").string(), {
        {"HVHP3MS", R"(<entryFree n="HVhp3ms"> Hebrew: Verb hiphil perfect</entryFree>)"},
        {"HVHP3MS", R"(<entryFree n="HVHp3ms"> Hebrew: Verb hophal perfect</entryFree>)"},
        {"HVPP3MS", R"(<entryFree n="HVpp3ms"> Hebrew: Verb piel perfect</entryFree>)"},
        {"HVQP3MS", R"(<entryFree n="HVqp3ms"> Hebrew: Verb qal perfect</entryFree>)"},
        {"HVQP3MS", R"(<entryFree n="HVQp3ms"> Hebrew: Verb qal passive perfect</entryFree>)"},
    });

    {
        verdad::SwordManager sword;
        const bool ready = sword.initialize();
        expect(ready, "the test library opens", library.string());

        const std::string chapter = sword.getCommentaryText("Notes", "Mark 4:3");
        for (const char* text : {"first", "Acts 3:26", "last", "Gen 12:3"}) {
            expect(chapter.find(text) != std::string::npos, std::string("shows ") + text, chapter);
        }
        expect(wrapsRestOfPage(chapter, "<div class=\"commentary\">"),
               "every commentary entry stays inside the commentary block", chapter);
        for (size_t pos = chapter.find("<div class=\"commentary-verse"); pos != std::string::npos;) {
            const size_t next = chapter.find("<div class=\"commentary-verse", pos + 1);
            const std::string row = chapter.substr(
                pos, next == std::string::npos ? chapter.rfind("</div>") - pos : next - pos);
            expect(wrapsRestOfPage(row, "<div class=\"commentary-verse"),
                   "every commentary entry stays inside its own row", row);
            pos = next;
        }

        const std::string day = sword.getDictionaryEntry("Days", "01.01");
        expect(day.find("Josh 5:12") != std::string::npos, "shows the devotional", day);
        expect(wrapsRestOfPage(day, "<div class=\"dictionary daily-devotion\">"),
               "the devotional stays inside its block", day);

        const std::string morphText = sword.getMorphDefinition("V-RAI-3P");
        expect(morphText ==
                   "V-RAI-3P Part of Speech: Verb · Tense: peRfect · "
                   "Voice: Active · Mood: Indicative · Person: third · Number: Plural",
               "separates morphology fields in a TEI lexicon entry", morphText);

        const std::string adjectiveText = sword.getMorphDefinition("A-GPM");
        expect(adjectiveText ==
                   "A-GPM Part of Speech: Adjective · Case: Genitive · "
                   "Number: Plural · Gender: Masculine",
               "finds a morphology code that has no digits", adjectiveText);

        const std::string packardText = sword.getMorphDefinition("VZ-AAI3P");
        expect(packardText ==
                   "VZ-AAI3P · Part of speech: verb · Mood: indicative",
               "finds a morphology code with digits after a letter", packardText);

        const std::string twoCodes = sword.getMorphDefinition("A-GPM VZ-AAI3P");
        expect(twoCodes == adjectiveText + "\n" + packardText,
               "explains each code of a word that has two", twoCodes);

        const std::string withNumber = sword.getMorphDefinition("V-RAI-3P G5656");
        expect(withNumber == morphText,
               "leaves out a tense number after the full code", withNumber);

        const std::string numberOnly = sword.getMorphDefinition("G5656");
        expect(numberOnly == "G5656 V-AAI", "shows a tense number that is alone", numberOnly);

        const std::string unknown = sword.getMorphDefinition("NO-SUCH A-GPM");
        expect(unknown == adjectiveText, "skips a code that no lexicon has", unknown);

        const std::string hebrewVerb = sword.getMorphDefinition("TH8675 TH8799");
        expect(hebrewVerb == "TH8675 Kethiv: another word\n"
                             "TH8799 Stem: Qal · Mood: Imperfect",
               "explains the numbers for Hebrew verbs", hebrewVerb);

        for (const bool asHtml : {false, true}) {
            const std::string empty = sword.getStrongsDefinition("G5656", {}, asHtml);
            expect(empty.empty(), "an entry with only a mark has no definition", empty);

            const std::string word = sword.getStrongsDefinition("G0031a", {}, asHtml);
            expect(word.find("ἀγγέλλω") != std::string::npos &&
                       word.find("@@@@") == std::string::npos,
                   "an entry without a definition shows its word but not the mark", word);
        }

        std::string greek, hebrew;
        for (const verdad::ModuleInfo& module : sword.getDictionaryModules()) {
            if (module.isGreekLexicon) greek += module.name + ' ';
            if (module.isHebrewLexicon) hebrew += module.name + ' ';
        }
        expect(greek == "GreekHebrew GreekWords StrongsGreek ", "finds the Greek lexicons", greek);
        expect(hebrew == "BDBGlosses_Strongs PlainHebrew ", "finds the Hebrew lexicons", hebrew);
        const std::string gloss =
            sword.getStrongsDefinition("H07121", {"BDBGlosses_Strongs"}, true);
        expect(gloss.find("proclaim") != std::string::npos,
               "reads a lexicon whose keys start with the letter", gloss);

        // The text of an entry as the reader sees it, with | for a line break.
        const auto lines = [](const std::string& html) {
            std::string text = std::regex_replace(html, std::regex("<br\\s*/?>"), "|");
            text = std::regex_replace(text, std::regex("<[^>]*>"), "");
            text = std::regex_replace(text, std::regex("\\s+"), " ");
            return std::regex_replace(text, std::regex("^ | $| (?=\\|)"), "");
        };
        const std::string stems = lines(gloss);
        expect(stems == "H7121proclaim|Qal. 1. a. cry|b. shout",
               "shows the stem and the numbers of the senses", stems);
        const std::string labels =
            lines(sword.getStrongsDefinition("G0001", {"GreekHebrew"}, true));
        expect(labels == "G0001|none|II. roman|2. period|(b) brackets|plain|3. ... dots",
               "shows each kind of label once", labels);
        expect(gloss.find("<span class=\"sense-label\">Qal.</span>") != std::string::npos,
               "marks the label for the style sheet", gloss);

        const std::string references = sword.getDictionaryEntry("GreekWords", "ΕΙΔΟΝ");
        const std::string readable = lines(references);
        expect(readable.find("from ὁράω, λόγος, Jo 1:1, 1:2, plain.") != std::string::npos,
               "shows the words of references that have markup", readable);
        const auto count = [&references](const std::string& text) {
            size_t found = 0;
            for (size_t at = 0; (at = references.find(text, at)) != std::string::npos; ++at) ++found;
            return found;
        };
        expect(count("<a ") == 3 && count("</a>") == 3,
               "links only the references that have a target", references);

        // What is asked for, and the headword of the entry that it opens.
        const std::pair<const char*, const char*> headwords[] = {
            {"ἌΝ_1", "ἌΝ_1"}, {"ἌΝ_2", "ἌΝ_2"}, {"ΔΈΩ_2", "ΔΈΩ_2"}, {"ΔΈΩ", "ΔΈΩ"},
            {"λόγος", "ΛΌΓΟΣ"}, {"ἄν", "ἌΝ_1"}, {"ἄν_2", "ἌΝ_2"}, {"δέω", "ΔΈΩ"},
            {"TH0002", "TH0002"}, {"G1", "00001"}, {"1", "00001"}, {"Strong's G0001", "00001"},
            {"σῶμα", "ΣΩ͂ΜΑ"}, {"ᾅδης", "ἍΙΔΗΣ"}, {"αὔξησις", "ΑΥ̓́ΞΗΣΙΣ"}, {"ῥῆμα", "ῬΗ͂ΜΑ"},
            {"G2", ""}, {"H0002", ""}, {"ἌΝ_3", ""}, {"λόγο", ""},
        };
        for (const auto& [asked, headword] : headwords) {
            std::string found;
            const std::string html = sword.getDictionaryEntry("GreekWords", asked, &found);
            const bool right = *headword
                ? found == headword && html.find(std::string("entry ") + headword + "<") != std::string::npos
                : found.empty() && html.find("entry-key") == std::string::npos;
            expect(right, std::string("opens the headword asked for: ") + asked, found + ' ' + html);
        }

        // Headwords are written in the capitals of ICU, which SWORD has on Linux only.
        const auto capitalsOfSword = [](const std::string& text) {
            return std::string(sword::SWBuf(text.c_str()).toUpper().c_str());
        };
        const std::pair<SW_u32, SW_u32> letters[] = {{0x20, 0x17F}, {0x370, 0x58F}, {0x1E00, 0x1FFF}};
        for (const auto& [first, last] : letters) {
            if (capitalsOfSword("ς") != "Σ") break;
            for (SW_u32 letter = first; letter <= last; ++letter) {
                // In a word, as toUpper() cuts off capitals that take three times the room.
                sword::SWBuf text = "word ";
                sword::getUTF8FromUniChar(letter, &text);
                const std::string capitals = verdad::inCapitals(text.c_str());
                expect(capitals == capitalsOfSword(text.c_str()),
                       std::string("writes in capitals: ") + text.c_str(), capitals);
            }
        }
        const std::pair<const char*, const char*> texts[] = {
            {"λόγος", "ΛΌΓΟΣ"}, {"ᾅδης", "ἍΙΔΗΣ"}, {"Señor", "SEÑOR"}, {"אָב", "אָב"}, {"", ""},
            {"a\xFFz \xCF", "A\xFFZ \xCF"},
        };
        for (const auto& [text, expected] : texts) {
            const std::string capitals = verdad::inCapitals(text);
            expect(capitals == expected, std::string("writes in capitals: ") + text, capitals);
        }

        // SWORD starts from the entry it found last, so the order matters.
        const std::pair<const char*, const char*> verbs[] = {
            {"HVqp3ms", "HVqp3ms Hebrew: Verb qal perfect"},
            {"HVQp3ms", "HVQp3ms Hebrew: Verb qal passive perfect"},
            {"HVhp3ms", "HVhp3ms Hebrew: Verb hiphil perfect"},
            {"HVQp3ms", "HVQp3ms Hebrew: Verb qal passive perfect"},
            {"HVHp3ms", "HVHp3ms Hebrew: Verb hophal perfect"},
            {"HVqp3ms", "HVqp3ms Hebrew: Verb qal perfect"},
            {"HVhp3ms", "HVhp3ms Hebrew: Verb hiphil perfect"},
            {"HVPp3ms", ""},
        };
        for (const auto& [code, definition] : verbs) {
            const std::string text = sword.getMorphDefinition(code);
            expect(text == definition,
                   std::string("tells Hebrew verb stems apart by case: ") + code, text);
        }
    }

    std::error_code ignored;
    fs::remove_all(home, ignored);
    if (failures == 0) std::cout << "All entry markup tests passed\n";
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
