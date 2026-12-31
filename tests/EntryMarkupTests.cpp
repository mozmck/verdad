#include "sword/SwordManager.h"

#include <filemgr.h>
#include <rawld.h>
#include <versekey.h>
#include <zipcomprs.h>
#include <zverse.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <string>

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
    }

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
    }

    std::error_code ignored;
    fs::remove_all(home, ignored);
    if (failures == 0) std::cout << "All entry markup tests passed\n";
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
