#include "sword/SwordManager.h"
#include "app/BookNames.h"
#include "app/Translations.h"
#include "import/ImportedModuleManager.h"
#include "sword/Capitals.h"
#include "sword/LexiconEntries.h"
#include "sword/ScriptureLink.h"
#include "sword/ScriptureReference.h"
#include "sword/SwordPaths.h"
#include "sword/SwordText.h"
#include "app/PerfTrace.h"
#include "reading/DateUtils.h"
#include "search/SearchSnippet.h"

#include <swmgr.h>
#include <swconfig.h>
#include <swmodule.h>
#include <swkey.h>
#include <treekey.h>
#include <versekey.h>
#include <listkey.h>
#include <markupfiltmgr.h>
#include <osisxhtml.h>
#include <rtfhtml.h>
#include <swbuf.h>
#include <utilxml.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <ctime>
#include <regex>
#include <sstream>
#include <cstring>
#include <cctype>
#include <cstdlib>
#include <string_view>

namespace verdad {
namespace {

std::string htmlEscapeAttr(const std::string& s);

/// A line that takes the place of a text.
std::string notice(const std::string& text) {
    return "<p><i>" + htmlEscapeAttr(text) + "</i></p>";
}

std::string moduleNotFound(const std::string& name) {
    return notice(tr("Module not found: {name}", {{"name", name}}));
}

std::string noEntryFound(const std::string& key) {
    return notice(tr("No entry found for: {name}", {{"name", key}}));
}

std::string noCommentary(const std::string& key) {
    return notice(tr("No commentary available for {place}", {{"place", referenceText(key)}}));
}

std::string trimCopy(const std::string& s) {
    size_t start = 0;
    while (start < s.size() &&
           std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    size_t end = s.size();
    while (end > start &&
           std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return s.substr(start, end - start);
}

bool containsNonWhitespace(std::string_view text) {
    for (char ch : text) {
        if (!std::isspace(static_cast<unsigned char>(ch))) {
            return true;
        }
    }
    return false;
}

/// Extra class for a block holding this module's text. litehtml only puts
/// Hebrew and Arabic lines in reading order when the block says so.
const char* directionClass(const sword::SWModule* mod) {
    return mod && mod->getDirection() == sword::DIRECTION_RTL ? " rtl" : "";
}

void appendInt(std::string& out, int value) {
    char buf[24];
    auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), value);
    if (ec == std::errc()) {
        out.append(buf, static_cast<size_t>(ptr - buf));
        return;
    }
    out += std::to_string(value);
}

/// The heading of a chapter for which the module has none.
std::string plainChapterHeading(int chapter) {
    return "<div class=\"chapter-heading\">" +
           tr("CHAPTER {number}.", {{"number", std::to_string(chapter)}}) + "</div>\n";
}

size_t countCharOccurrences(const std::string& text, char needle) {
    return static_cast<size_t>(
        std::count(text.begin(), text.end(), needle));
}

size_t countSubstringOccurrences(const std::string& text,
                                 const char* needle) {
    if (!needle || !*needle) return 0;

    size_t count = 0;
    size_t pos = 0;
    const std::string match(needle);
    while ((pos = text.find(match, pos)) != std::string::npos) {
        ++count;
        pos += match.size();
    }
    return count;
}

std::string safeConfigEntry(const char* value) {
    return value ? std::string(value) : std::string();
}

std::string moduleMetadataLocaleSuffix() {
    const char* vars[] = {"LC_ALL", "LC_MESSAGES", "LANG"};
    for (const char* var : vars) {
        const char* raw = std::getenv(var);
        if (!raw || !*raw) continue;

        std::string locale(raw);
        size_t cut = locale.find_first_of(".@");
        if (cut != std::string::npos) locale.erase(cut);
        cut = locale.find_first_of("-_");
        if (cut != std::string::npos) locale.erase(cut);
        if (locale.size() < 2) continue;
        if (!std::isalpha(static_cast<unsigned char>(locale[0])) ||
            !std::isalpha(static_cast<unsigned char>(locale[1]))) {
            continue;
        }

        std::string suffix = locale.substr(0, 2);
        std::transform(suffix.begin(), suffix.end(), suffix.begin(),
                       [](unsigned char c) {
                           return static_cast<char>(std::tolower(c));
                       });
        if (suffix == "c" || suffix == "po") continue;
        return suffix;
    }

    return "";
}

std::string moduleConfigEntry(sword::SWModule* mod, const char* key) {
    if (!mod || !key || !*key) return "";
    return safeConfigEntry(mod->getConfigEntry(key));
}

std::string localizedModuleConfigEntry(sword::SWModule* mod, const char* key) {
    if (!mod || !key || !*key) return "";

    const std::string localeSuffix = moduleMetadataLocaleSuffix();
    if (!localeSuffix.empty()) {
        const std::string localizedKey = std::string(key) + "_" + localeSuffix;
        std::string localizedValue = moduleConfigEntry(mod, localizedKey.c_str());
        if (!localizedValue.empty()) return localizedValue;
    }

    return moduleConfigEntry(mod, key);
}

std::string formattedModuleConfigEntryHtml(sword::SWModule* mod, const char* key) {
    const std::string raw = localizedModuleConfigEntry(mod, key);
    if (raw.empty()) return "";

    sword::SWBuf buffer(raw.c_str());
    sword::RTFHTML filter;
    filter.processText(buffer, nullptr, nullptr);
    return std::string(buffer.c_str());
}

bool moduleHasConfigValue(sword::SWModule* mod,
                          const char* section,
                          const char* value) {
    return mod && section && value && *value &&
           mod->getConfig().has(section, value);
}

template <size_t N>
bool moduleHasAnyGlobalOption(sword::SWModule* mod,
                              const char* const (&values)[N]) {
    for (const char* value : values) {
        if (moduleHasConfigValue(mod, "GlobalOptionFilter", value)) {
            return true;
        }
    }
    return false;
}

bool moduleHasFeature(sword::SWModule* mod, const char* value) {
    return moduleHasConfigValue(mod, "Feature", value);
}

bool isDailyDevotionModule(sword::SWModule* mod) {
    return moduleHasFeature(mod, "DailyDevotion");
}

std::string lowerAsciiCopy(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) {
                       return static_cast<char>(std::tolower(c));
                   });
    return text;
}

bool isDailyReadingPlanModule(sword::SWModule* mod) {
    if (!isDailyDevotionModule(mod)) return false;

    std::string metadata;
    metadata.reserve(512);
    metadata += safeConfigEntry(mod->getName());
    metadata += '\n';
    metadata += moduleConfigEntry(mod, "Abbreviation");
    metadata += '\n';
    metadata += localizedModuleConfigEntry(mod, "Description");
    metadata += '\n';
    metadata += safeConfigEntry(mod->getDescription());
    metadata += '\n';
    metadata += localizedModuleConfigEntry(mod, "About");
    metadata = lowerAsciiCopy(metadata);

    static const char* kReadingPlanMarkers[] = {
        "reading plan",
        "reading calendar",
        "calendar for reading",
        "plan for reading",
        "bible reading calendar",
        "read through the bible",
        "through the bible in one year",
        "through the bible in a year",
        "ot once and nt twice",
        "read ot once and nt twice",
        "bible companion",
        "m'cheyne",
        "mcheyne",
    };

    for (const char* marker : kReadingPlanMarkers) {
        if (metadata.find(marker) != std::string::npos) return true;
    }

    return false;
}

bool parseDailyDevotionMonthDay(const std::string& raw, int& monthOut, int& dayOut) {
    const std::string trimmed = trimCopy(raw);
    if (trimmed.empty()) return false;

    const size_t sep = trimmed.find_first_of("./-");
    if (sep == std::string::npos) return false;
    if (trimmed.find_first_of("./-", sep + 1) != std::string::npos) return false;

    const std::string monthText = trimmed.substr(0, sep);
    const std::string dayText = trimmed.substr(sep + 1);
    if (monthText.empty() || dayText.empty()) return false;

    auto parsePart = [](const std::string& text, int& valueOut) {
        int value = 0;
        const char* start = text.data();
        const char* end = text.data() + text.size();
        auto [ptr, ec] = std::from_chars(start, end, value);
        if (ec != std::errc() || ptr != end) return false;
        valueOut = value;
        return true;
    };

    int month = 0;
    int day = 0;
    if (!parsePart(monthText, month) || !parsePart(dayText, day)) return false;
    if (month < 1 || month > 12 || day < 1 || day > 31) return false;

    monthOut = month;
    dayOut = day;
    return true;
}

std::string formatDailyDevotionKey(int month, int day) {
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%02d.%02d", month, day);
    return std::string(buffer);
}

std::string normalizeDailyDevotionKey(const std::string& raw) {
    int month = 0;
    int day = 0;
    if (parseDailyDevotionMonthDay(raw, month, day)) {
        return formatDailyDevotionKey(month, day);
    }
    return trimCopy(raw);
}

std::string todayDailyDevotionKey() {
    std::time_t now = std::time(nullptr);
    std::tm localTime{};
#if defined(_WIN32)
    localtime_s(&localTime, &now);
#else
    localtime_r(&now, &localTime);
#endif
    return formatDailyDevotionKey(localTime.tm_mon + 1, localTime.tm_mday);
}

std::string dailyDevotionLookupKey(const std::string& raw) {
    reading::Date date{};
    if (reading::parseIsoDate(trimCopy(raw), date)) {
        return formatDailyDevotionKey(date.month, date.day);
    }
    return normalizeDailyDevotionKey(raw);
}

std::string balanceDivs(std::string html);
std::string stripTags(const std::string& html);
std::string collapseWhitespaceCopy(const std::string& text);

/// The texts of the entries that a headword has, in one text. Some modules have an entry
/// twice, or one with nothing but a stray tag, and these are left out.
std::string joinEntries(const std::vector<std::string>& entries, const std::string& divider) {
    if (entries.empty()) return "";
    if (entries.size() == 1) return entries.front();

    std::string out;
    std::vector<std::string> seen;
    for (const std::string& entry : entries) {
        std::string shown = entry.find("<img") == std::string::npos
            ? collapseWhitespaceCopy(stripTags(entry)) : entry;
        if (shown.empty() || std::find(seen.begin(), seen.end(), shown) != seen.end()) continue;
        seen.push_back(std::move(shown));
        if (!out.empty()) out += divider;
        out += entry;
    }
    return out.empty() ? entries.front() : out;
}

const char* const kEntryDivider = "\n<hr class=\"entry-divider\" />\n";

/// All that a daily devotion has for a day.
std::string dailyDevotionHtml(sword::SWModule* mod, const std::string& key,
                              std::string* resolvedKeyOut = nullptr) {
    std::vector<std::string> entries;
    forEachEntry(*mod, key, [&] {
        std::string html = mod->renderText().c_str();
        if (mod->popError()) return;
        const std::string headword = trimCopy(safeConfigEntry(mod->getKeyText()));
        if (resolvedKeyOut && !headword.empty()) *resolvedKeyOut = headword;
        if (containsNonWhitespace(html)) entries.push_back(balanceDivs(std::move(html)));
    });
    return joinEntries(entries, kEntryDivider);
}

std::string renderDailyDevotionEntryHtml(sword::SWModule* mod,
                                         const std::string& key,
                                         std::string* resolvedKeyOut = nullptr) {
    if (!mod) return "";
    if (resolvedKeyOut) resolvedKeyOut->clear();

    std::string lookupKey = normalizeDailyDevotionKey(key);
    if (lookupKey.empty()) {
        lookupKey = todayDailyDevotionKey();
    }

    std::string resolvedKey = lookupKey;
    const std::string html = dailyDevotionHtml(mod, lookupKey, &resolvedKey);
    if (resolvedKeyOut) *resolvedKeyOut = resolvedKey;
    if (html.empty()) return "";

    std::ostringstream out;
    out << "<div class=\"dictionary daily-devotion\">\n";
    out << "<div class=\"entry-key\">" << htmlEscapeAttr(resolvedKey) << "</div>\n";
    out << html;
    out << "\n</div>\n";
    return out.str();
}

bool sameBookChapter(const sword::VerseKey* vk,
                     char testament,
                     char book,
                     int chapter) {
    return vk &&
           vk->getTestament() == testament &&
           vk->getBook() == book &&
           vk->getChapter() == chapter;
}

sword::VerseKey* verseKeyForModule(sword::SWModule* mod) {
    if (!mod) return nullptr;

    sword::VerseKey* vk = dynamic_cast<sword::VerseKey*>(mod->getKey());
    if (!vk) {
        sword::VerseKey tempKey;
        mod->setKey(tempKey);
        vk = dynamic_cast<sword::VerseKey*>(mod->getKey());
    }
    return vk;
}

/// Collect a module's books for one testament in its versification order.
/// SWORD normalizes setTestament() to the Old Testament when the requested
/// testament has no books (for example Leningrad has no New Testament), so
/// verify the testament actually stuck before listing any books.
std::vector<std::string> collectBookNamesForTestament(sword::SWModule* mod,
                                                      int testament,
                                                      bool onlyPresent) {
    std::vector<std::string> books;
    if (!mod || (testament != 1 && testament != 2)) return books;

    sword::VerseKey* moduleKey = verseKeyForModule(mod);
    if (!moduleKey) return books;

    // A translation that is still being made (see ApprovedBible) can be opened
    // at every book of the New Testament, whatever it has so far.
    if (testament == 2 && mod->getConfigEntry("VerdadProject")) onlyPresent = false;

    sword::VerseKey key;
    key.setVersificationSystem(moduleKey->getVersificationSystem());
    key.setTestament(static_cast<char>(testament));
    if (key.getTestament() != testament) return books;

    const int bookMax = key.getBookMax();
    for (int b = 1; b <= bookMax; ++b) {
        key.setBook(static_cast<char>(b));
        if (key.getTestament() != testament || key.getBook() != b) continue;
        if (onlyPresent) {
            key.setChapter(1);
            key.setVerse(1);
            if (!mod->hasEntry(&key)) continue;
        }
        books.push_back(key.getBookName());
    }
    return books;
}

std::string chapterRenderCacheKey(const std::string& moduleName,
                                  const std::string& book,
                                  int chapter) {
    std::string key;
    key.reserve(moduleName.size() + book.size() + 24);
    key += moduleName;
    key += '|';
    key += book;
    key += '|';
    appendInt(key, chapter);
    return key;
}

bool verseStartsParagraphBoundary(std::string_view verseText) {
    size_t pos = 0;
    while (pos < verseText.size()) {
        if (verseText[pos] == '<') {
            size_t close = verseText.find('>', pos);
            if (close == std::string_view::npos) break;
            pos = close + 1;
            continue;
        }
        unsigned char ch = static_cast<unsigned char>(verseText[pos]);
        if (std::isspace(ch)) {
            ++pos;
            continue;
        }
        break;
    }

    return pos + 1 < verseText.size() &&
           static_cast<unsigned char>(verseText[pos]) == 0xC2 &&
           static_cast<unsigned char>(verseText[pos + 1]) == 0xB6;
}

std::vector<std::string> collectPreverseHeadingMarkup(sword::SWModule* mod) {
    std::vector<std::pair<int, std::string>> ordered;
    if (!mod) return {};

    auto& attrs = mod->getEntryAttributes();
    auto headingIt = attrs.find("Heading");
    if (headingIt == attrs.end()) return {};

    auto preverseIt = headingIt->second.find("Preverse");
    if (preverseIt == headingIt->second.end()) return {};

    ordered.reserve(preverseIt->second.size());
    int fallbackOrder = 0;
    for (auto const& entry : preverseIt->second) {
        std::string raw = trimCopy(entry.second.c_str());
        if (raw.empty()) continue;

        int order = fallbackOrder++;
        const char* key = entry.first.c_str();
        if (key && *key) {
            int parsed = 0;
            auto [ptr, ec] = std::from_chars(key, key + std::strlen(key), parsed);
            if (ec == std::errc() && ptr == key + std::strlen(key)) {
                order = parsed;
            }
        }

        ordered.emplace_back(order, std::move(raw));
    }

    std::sort(ordered.begin(),
              ordered.end(),
              [](const auto& lhs, const auto& rhs) {
                  return lhs.first < rhs.first;
              });

    std::vector<std::string> headings;
    headings.reserve(ordered.size());
    for (auto& entry : ordered) {
        headings.push_back(std::move(entry.second));
    }
    return headings;
}

class ScopedGlobalOptionOverride {
public:
    ScopedGlobalOptionOverride(sword::SWMgr* mgr,
                               std::initializer_list<std::pair<const char*, const char*>> values)
        : mgr_(mgr) {
        if (!mgr_) return;
        overrides_.reserve(values.size());
        for (const auto& entry : values) {
            if (!entry.first || !entry.second) continue;
            const char* current = mgr_->getGlobalOption(entry.first);
            overrides_.push_back(OptionState{
                entry.first,
                current ? std::string(current) : std::string()
            });
            mgr_->setGlobalOption(entry.first, entry.second);
        }
    }

    ~ScopedGlobalOptionOverride() {
        if (!mgr_) return;
        for (auto it = overrides_.rbegin(); it != overrides_.rend(); ++it) {
            mgr_->setGlobalOption(it->name.c_str(), it->value.c_str());
        }
    }

private:
    struct OptionState {
        std::string name;
        std::string value;
    };

    sword::SWMgr* mgr_ = nullptr;
    std::vector<OptionState> overrides_;
};

void appendFeatureLabel(std::vector<std::string>& labels,
                        const std::string& label) {
    if (label.empty()) return;
    if (std::find(labels.begin(), labels.end(), label) == labels.end()) {
        labels.push_back(label);
    }
}

// SWORD renamed OSISRuby to OSISGlosses; modules use either name.
constexpr const char* kGlossFilters[] = {"OSISGlosses", "OSISRuby"};
constexpr const char* kTransliterationFilters[] = {"OSISXlit"};

constexpr const char* kTransliterationOpenTag =
    "<span class=\"verdad-inline-marker xlit-marker\">";

/// SWORD writes the transliteration of a word as plain text after the word, and
/// cuts off the wrong text when the word has a gloss too. This writes it in a
/// marker of its own, which postProcessHtml() puts below the word.
class TransliterationFilter : public sword::OSISXHTML {
public:
    char processText(sword::SWBuf& text,
                     const sword::SWKey* key = nullptr,
                     const sword::SWModule* module = nullptr) override {
        // SWORD breaks off a tag at an entity, as in xlit="Latn:ra&apos;ah", so
        // the "&" is replaced by a control character while it reads the tags.
        static constexpr char kAmpersand = '\x01';
        std::string marked = text.c_str();
        size_t pos = 0;
        while ((pos = marked.find("xlit=", pos)) != std::string::npos) {
            pos += 5;
            if (pos >= marked.size()) break;
            const size_t end = marked.find(marked[pos], pos + 1);
            if (end == std::string::npos) break;
            std::replace(marked.begin() + pos, marked.begin() + end, '&', kAmpersand);
            pos = end;
        }
        if (marked.find(kAmpersand) == std::string::npos) {
            return OSISXHTML::processText(text, key, module);
        }

        text = marked.c_str();
        const char result = OSISXHTML::processText(text, key, module);
        std::string rendered = text.c_str();
        std::replace(rendered.begin(), rendered.end(), kAmpersand, '&');
        text = rendered.c_str();
        return result;
    }

protected:
    class WordData : public MyUserData {
    public:
        using MyUserData::MyUserData;
        std::string transliteration;
        unsigned long wordStart = 0;
    };

    sword::BasicFilterUserData* createUserData(const sword::SWModule* module,
                                               const sword::SWKey* key) override {
        return new WordData(module, key);
    }

    bool handleToken(sword::SWBuf& buf,
                     const char* token,
                     sword::BasicFilterUserData* userData) override {
        auto* data = static_cast<WordData*>(userData);
        const std::string_view text(token);

        if (text.size() > 1 && text[0] == 'w' &&
            std::isspace(static_cast<unsigned char>(text[1])) &&
            text.find("xlit") != std::string_view::npos) {
            sword::XMLTag word(token);
            if (const char* value = word.getAttribute("xlit")) {
                if (!word.isEmpty()) {
                    // The value starts with the script, as in "Latn:logos".
                    const char* colon = std::strchr(value, ':');
                    data->transliteration = colon ? colon + 1 : value;
                    data->wordStart = buf.length();
                }
                word.setAttribute("xlit", nullptr);
                return OSISXHTML::handleToken(buf, word.toString(), userData);
            }
        }

        if (text != "/w") return OSISXHTML::handleToken(buf, token, userData);

        const bool hasText =
            !data->suspendTextPassThru && buf.length() > data->wordStart;
        const bool handled = OSISXHTML::handleToken(buf, token, userData);
        if (hasText && !data->transliteration.empty()) {
            buf.append(kTransliterationOpenTag);
            buf.append(data->transliteration.c_str());
            buf.append("</span>");
        }
        data->transliteration.clear();
        return handled;
    }
};

class BibleFilterMgr : public sword::MarkupFilterMgr {
public:
    BibleFilterMgr() : MarkupFilterMgr(sword::FMT_XHTML) {
        delete fromosis;
        fromosis = new TransliterationFilter();
    }
};

std::vector<std::string> moduleFeatureLabels(sword::SWModule* mod) {
    std::vector<std::string> labels;

    static const char* kHeadings[] = {"ThMLHeadings", "OSISHeadings"};
    static const char* kFootnotes[] = {"GBFFootnotes", "ThMLFootnotes", "OSISFootnotes"};
    static const char* kCrossRefs[] = {"ThMLScripref", "OSISScripref"};
    static const char* kStrongs[] = {"GBFStrongs", "ThMLStrongs", "OSISStrongs"};
    static const char* kMorph[] = {"GBFMorph", "ThMLMorph", "OSISMorph"};
    static const char* kLemmas[] = {"ThMLLemma", "OSISLemma"};
    static const char* kRedLetter[] = {"GBFRedLetterWords", "OSISRedLetterWords"};
    static const char* kGreekAccents[] = {"UTF8GreekAccents"};
    static const char* kHebrewPoints[] = {"UTF8HebrewPoints"};
    static const char* kCantillation[] = {"UTF8Cantillation"};
    static const char* kVariants[] = {"ThMLVariants", "OSISVariants"};
    static const char* kEnum[] = {"OSISEnum"};
    static const char* kMorphemeSeg[] = {"OSISMorphSegmentation"};

    if (moduleHasAnyGlobalOption(mod, kHeadings)) {
        appendFeatureLabel(labels, trLater("Headings"));
    }
    if (moduleHasAnyGlobalOption(mod, kFootnotes)) {
        appendFeatureLabel(labels, trLater("Footnotes"));
    }
    if (moduleHasAnyGlobalOption(mod, kCrossRefs)) {
        appendFeatureLabel(labels, trLater("Cross references"));
    }
    if (moduleHasFeature(mod, "StrongsNumbers") ||
        moduleHasAnyGlobalOption(mod, kStrongs)) {
        appendFeatureLabel(labels, trLater("Strong's numbers"));
    }
    if (moduleHasAnyGlobalOption(mod, kMorph) ||
        moduleHasFeature(mod, "GreekParse") ||
        moduleHasFeature(mod, "HebrewParse")) {
        appendFeatureLabel(labels, trLater("Morphological tags"));
    }
    if (moduleHasAnyGlobalOption(mod, kLemmas)) {
        appendFeatureLabel(labels, trLater("Lemmas"));
    }
    if (moduleHasAnyGlobalOption(mod, kRedLetter)) {
        appendFeatureLabel(labels, trLater("Words of Christ in red"));
    }
    if (moduleHasAnyGlobalOption(mod, kGreekAccents)) {
        appendFeatureLabel(labels, trLater("Greek accents"));
    }
    if (moduleHasAnyGlobalOption(mod, kHebrewPoints)) {
        appendFeatureLabel(labels, trLater("Hebrew vowel points"));
    }
    if (moduleHasAnyGlobalOption(mod, kCantillation)) {
        appendFeatureLabel(labels, trLater("Hebrew cantillation"));
    }
    if (moduleHasAnyGlobalOption(mod, kVariants)) {
        appendFeatureLabel(labels, trLater("Variant readings"));
    }
    if (moduleHasAnyGlobalOption(mod, kTransliterationFilters)) {
        appendFeatureLabel(labels, trLater("Transliteration forms"));
    }
    if (moduleHasAnyGlobalOption(mod, kEnum)) {
        appendFeatureLabel(labels, trLater("Enumerations"));
    }
    if (moduleHasAnyGlobalOption(mod, kGlossFilters)) {
        appendFeatureLabel(labels, trLater("Glosses"));
    }
    if (moduleHasAnyGlobalOption(mod, kMorphemeSeg)) {
        appendFeatureLabel(labels, trLater("Morpheme segmentation"));
    }
    if (moduleHasFeature(mod, "GreekDef")) {
        appendFeatureLabel(labels, trLater("Greek definitions"));
    }
    if (moduleHasFeature(mod, "HebrewDef")) {
        appendFeatureLabel(labels, trLater("Hebrew definitions"));
    }
    if (isDailyDevotionModule(mod)) {
        appendFeatureLabel(labels, trLater("Daily devotion"));
    }

    return labels;
}

std::string extractChapterHeadingHtml(const std::string& raw) {
    static const std::regex chapterTitleRe(
        R"(<title\b[^>]*\btype\s*=\s*["']chapter["'][^>]*>([\s\S]*?)</title>)",
        std::regex::icase);
    static const std::regex anyTitleRe(
        R"(<title\b[^>]*>([\s\S]*?)</title>)",
        std::regex::icase);
    static const std::regex chapterAttrRe(
        R"chapter(<chapter\b[^>]*\bchapterTitle\s*=\s*"([^"]+)")chapter",
        std::regex::icase);

    std::smatch match;
    if (std::regex_search(raw, match, chapterTitleRe)) {
        return trimCopy(match[1].str());
    }
    if (std::regex_search(raw, match, anyTitleRe)) {
        return trimCopy(match[1].str());
    }
    if (std::regex_search(raw, match, chapterAttrRe)) {
        return htmlEscapeAttr(trimCopy(match[1].str()));
    }
    return "";
}

bool decodeNextUtf8(const std::string& s, size_t& i, uint32_t& cp) {
    if (i >= s.size()) return false;
    unsigned char c0 = static_cast<unsigned char>(s[i]);
    if (c0 < 0x80) {
        cp = c0;
        ++i;
        return true;
    }
    if ((c0 & 0xE0) == 0xC0 && i + 1 < s.size()) {
        unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
        cp = (static_cast<uint32_t>(c0 & 0x1F) << 6) |
             static_cast<uint32_t>(c1 & 0x3F);
        i += 2;
        return true;
    }
    if ((c0 & 0xF0) == 0xE0 && i + 2 < s.size()) {
        unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
        unsigned char c2 = static_cast<unsigned char>(s[i + 2]);
        cp = (static_cast<uint32_t>(c0 & 0x0F) << 12) |
             (static_cast<uint32_t>(c1 & 0x3F) << 6) |
             static_cast<uint32_t>(c2 & 0x3F);
        i += 3;
        return true;
    }
    if ((c0 & 0xF8) == 0xF0 && i + 3 < s.size()) {
        unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
        unsigned char c2 = static_cast<unsigned char>(s[i + 2]);
        unsigned char c3 = static_cast<unsigned char>(s[i + 3]);
        cp = (static_cast<uint32_t>(c0 & 0x07) << 18) |
             (static_cast<uint32_t>(c1 & 0x3F) << 12) |
             (static_cast<uint32_t>(c2 & 0x3F) << 6) |
             static_cast<uint32_t>(c3 & 0x3F);
        i += 4;
        return true;
    }
    // Invalid leading byte; skip it.
    cp = c0;
    ++i;
    return true;
}

bool isCjkCodepoint(uint32_t cp) {
    // CJK Unified Ideographs + Extensions + Compatibility + Japanese/Korean ranges.
    return
        (cp >= 0x3400 && cp <= 0x4DBF) ||
        (cp >= 0x4E00 && cp <= 0x9FFF) ||
        (cp >= 0xF900 && cp <= 0xFAFF) ||
        (cp >= 0x20000 && cp <= 0x2EBEF) ||
        (cp >= 0x30000 && cp <= 0x3134F) ||
        (cp >= 0x3040 && cp <= 0x30FF) ||
        (cp >= 0x31F0 && cp <= 0x31FF) ||
        (cp >= 0xAC00 && cp <= 0xD7AF);
}

bool containsCjkText(const std::string& s) {
    size_t i = 0;
    uint32_t cp = 0;
    while (decodeNextUtf8(s, i, cp)) {
        if (isCjkCodepoint(cp)) return true;
    }
    return false;
}

std::string stripCjkText(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        size_t start = i;
        uint32_t cp = 0;
        if (!decodeNextUtf8(s, i, cp)) break;
        if (!isCjkCodepoint(cp)) {
            out.append(s.substr(start, i - start));
        }
    }
    return trimCopy(out);
}

/// StrongsGreek marks the entries that have no definition with their number,
/// as in "@@@@5656". Leave that mark out.
std::string withoutMissingEntryMark(const std::string& text) {
    static const std::regex markRe(R"(\s*@@@@\d+[A-Za-z]?)");
    return std::regex_replace(text, markRe, "");
}

/// True when there is more than a number and punctuation in the text.
bool hasLetters(const std::string& text) {
    return std::any_of(text.begin(), text.end(), [](unsigned char c) {
        return c >= 0x80 || std::isalpha(c);
    });
}

std::string cleanupLexiconText(const std::string& s) {
    // Preserve full lexicon payload; only trim outer whitespace.
    return trimCopy(s);
}

bool isLikelyMorphFragmentToken(const std::string& token) {
    return token.size() == 2 &&
           std::isdigit(static_cast<unsigned char>(token[0])) &&
           std::isalpha(static_cast<unsigned char>(token[1]));
}

std::string normalizeStrongsKey(const std::string& strongsNumber) {
    std::string key = trimCopy(strongsNumber);
    if (key.empty()) return key;

    static const std::regex keyRe(R"(([A-Za-z]?\d+[A-Za-z]?))");
    std::smatch match;
    if (!std::regex_search(key, match, keyRe)) return "";
    key = match[1].str();

    for (char& c : key) {
        if (std::isalpha(static_cast<unsigned char>(c))) {
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }
    }

    if (!key.empty() && std::isalpha(static_cast<unsigned char>(key[0]))) {
        // Strong's prefixes are H (Hebrew) or G (Greek). Reject unknown prefixes
        // to avoid lookups drifting to stale/incorrect lexicon keys.
        if (key[0] != 'H' && key[0] != 'G') return "";
    }
    return key;
}

/// The Strong's number that a headword is, or nothing for a headword that only has
/// a digit in it, such as "ἌΝ_1" or "V-2AAI-3S".
std::string strongsKeyFromHeadword(const std::string& headword) {
    static const std::regex wholeRe(R"(\s*(?:strong'?s\s*:?\s*)?([HG]?\d+[A-Z]?)\s*)",
                                    std::regex::icase);
    std::smatch match;
    if (!std::regex_match(headword, match, wholeRe)) return "";
    return normalizeStrongsKey(match[1].str());
}

std::string canonicalLexKey(const std::string& keyText) {
    std::string key = strongsKeyFromHeadword(keyText);
    if (key.empty()) return key;

    size_t i = 0;
    std::string prefix;
    if (std::isalpha(static_cast<unsigned char>(key[i]))) {
        prefix.push_back(key[i]);
        ++i;
    }

    size_t j = i;
    while (j < key.size() && std::isdigit(static_cast<unsigned char>(key[j]))) ++j;
    if (j == i) return key;

    std::string digits = key.substr(i, j - i);
    size_t nz = digits.find_first_not_of('0');
    digits = (nz == std::string::npos) ? "0" : digits.substr(nz);

    std::string suffix = key.substr(j);
    return prefix + digits + suffix;
}

bool keyMatchesRequest(const std::string& requestedKey, const std::string& resolvedKey) {
    std::string req = canonicalLexKey(requestedKey);
    std::string got = canonicalLexKey(resolvedKey);
    if (req.empty() || got.empty()) return false;
    if (req == got) return true;

    // Allow prefixed/unprefixed equivalent forms (e.g. H7225 vs 7225).
    if (req.size() > 1 && std::isalpha(static_cast<unsigned char>(req[0])) &&
        req.substr(1) == got) {
        return true;
    }
    if (got.size() > 1 && std::isalpha(static_cast<unsigned char>(got[0])) &&
        got.substr(1) == req) {
        return true;
    }
    return false;
}

char strongPrefixFromKey(const std::string& key) {
    if (!key.empty() && std::isalpha(static_cast<unsigned char>(key[0]))) {
        return static_cast<char>(
            std::toupper(static_cast<unsigned char>(key[0])));
    }
    return 0;
}

std::vector<std::string> strongLexiconsForPrefix(char prefix) {
    if (prefix == 'H') {
        return {"StrongsHebrew", "TWOT", "StrongsRealHebrew"};
    }
    if (prefix == 'G') {
        return {"StrongsGreek", "Thayer", "StrongsRealGreek"};
    }
    return {"StrongsHebrew", "TWOT", "StrongsRealHebrew",
            "StrongsGreek", "Thayer", "StrongsRealGreek"};
}

void appendUniqueLexicon(std::vector<std::string>& out,
                         const std::string& lexicon) {
    if (lexicon.empty()) return;
    if (std::find(out.begin(), out.end(), lexicon) != out.end()) return;
    out.push_back(lexicon);
}

std::vector<std::string> strongLexiconsForPrefix(
        char prefix,
        const std::vector<std::string>& preferredLexicons) {
    std::vector<std::string> lexicons;
    for (const auto& name : preferredLexicons) {
        appendUniqueLexicon(lexicons, name);
    }

    for (const auto& name : strongLexiconsForPrefix(prefix)) {
        appendUniqueLexicon(lexicons, name);
    }
    return lexicons;
}

std::vector<std::string> strongLookupKeys(const std::string& key, char prefix) {
    std::vector<std::string> keys;
    keys.push_back(key);
    if (prefix && key.length() > 1) {
        keys.push_back(key.substr(1));
    } else if (!key.empty() &&
               std::isdigit(static_cast<unsigned char>(key[0]))) {
        keys.push_back("H" + key);
        keys.push_back("G" + key);
    }
    return keys;
}

/// The text of all entries that a lexicon has for a Strong's number.
std::string readLexiconEntry(sword::SWModule* lex, const std::string& key) {
    if (!lex || key.empty()) return "";

    std::vector<std::string> entries;
    forEachEntry(*lex, key, [&] {
        const std::string text = copySwordText(lex->stripText());
        if (lex->popError()) return;
        const char* resolvedKey = lex->getKeyText();
        if (!resolvedKey || !keyMatchesRequest(key, resolvedKey)) return;
        entries.push_back(cleanupLexiconText(withoutMissingEntryMark(text)));
    });
    const std::string text = joinEntries(entries, "\n\n");
    return hasLetters(text) ? text : "";
}

char toLowerAsciiChar(char c) {
    return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
}

bool equalsNoCase(char a, char b) {
    return toLowerAsciiChar(a) == toLowerAsciiChar(b);
}

std::string toLowerAscii(const std::string& s) {
    std::string out = s;
    for (char& c : out) c = toLowerAsciiChar(c);
    return out;
}

bool lexiconEntryMatchesRequest(const std::string& requestedKey,
                                const std::string& resolvedKey) {
    std::string strongKey = strongsKeyFromHeadword(requestedKey);
    if (!strongKey.empty()) {
        return keyMatchesRequest(strongKey, resolvedKey);
    }

    // SWORD keeps headwords in capitals, also those in Greek.
    const std::string requested = inCapitals(trimCopy(requestedKey));
    return !requested.empty() && requested == inCapitals(trimCopy(resolvedKey));
}

/// SWORD leaves the label of a sense, such as "2" or "Qal", in an attribute, where
/// nobody sees it. This puts it before the text. Lexicons write "1. ", "(a) ", or
/// just "1", some with the period in the text instead, and "0" for no number.
std::string withSenseLabels(const std::string& html) {
    static const std::string senseStart = "<span class=\"sense\" n=\"";
    static const std::string lineBreak = "<br/>";

    std::string out;
    size_t cursor = 0;
    size_t labelEnd = std::string::npos; // Where the text after the last label starts
    while (true) {
        const size_t start = html.find(senseStart, cursor);
        if (start == std::string::npos) break;
        const size_t labelStart = start + senseStart.size();
        const size_t quote = html.find('"', labelStart);
        if (quote == std::string::npos || html.compare(quote, 2, "\">") != 0) break;

        // A sense that starts right after the label of another stays on its line.
        size_t textEnd = start;
        if (start >= cursor + lineBreak.size() &&
            html.compare(start - lineBreak.size(), lineBreak.size(), lineBreak) == 0 &&
            start - lineBreak.size() == labelEnd) {
            textEnd = labelEnd;
        }
        out.append(html, cursor, textEnd - cursor);
        out.append(html, start, quote + 2 - start);
        cursor = quote + 2;

        std::string label = trimCopy(html.substr(labelStart, quote - labelStart));
        if (label.empty() || label == "0") continue;

        const auto skipSpaces = [&html](size_t pos) {
            while (pos < html.size() && std::isspace(static_cast<unsigned char>(html[pos]))) ++pos;
            return pos;
        };
        size_t text = skipSpaces(cursor);
        if (label.back() != '.' && label.back() != ')') {
            label += '.';
            if (html.compare(text, 1, ".") == 0 && html.compare(text, 2, "..") != 0) {
                text = skipSpaces(text + 1);
            }
        }
        out += "<span class=\"sense-label\">" + label + "</span> ";
        cursor = labelEnd = text;
    }
    out.append(html, cursor, std::string::npos);
    return out;
}

/// SWORD drops the text of a TEI reference that has markup of its own, as in
/// "contr. from <ref><foreign>ἐάν</foreign></ref>", and closes a link that it never
/// opened if there is no target. This takes out the markup inside a link, and the
/// reference tags around a text that links to nothing.
std::string withReadableReferences(const std::string& tei) {
    static const std::string refStart = "<ref";
    static const std::string refEnd = "</ref>";

    std::string out;
    size_t cursor = 0;
    while (true) {
        const size_t start = tei.find(refStart, cursor);
        if (start == std::string::npos) break;
        const size_t tagEnd = tei.find('>', start);
        if (tagEnd == std::string::npos) break;

        const char next = tei[start + refStart.size()];
        const bool isReference =
            next == '>' || std::isspace(static_cast<unsigned char>(next));
        const size_t end = tei.find(refEnd, tagEnd);
        if (!isReference || tei[tagEnd - 1] == '/' || end == std::string::npos) {
            out.append(tei, cursor, tagEnd + 1 - cursor);
            cursor = tagEnd + 1;
            continue;
        }

        out.append(tei, cursor, start - cursor);
        const std::string tag = tei.substr(start, tagEnd + 1 - start);
        const std::string text = tei.substr(tagEnd + 1, end - tagEnd - 1);
        const sword::XMLTag reference(tag.c_str());
        const char* passage = reference.getAttribute("osisRef");
        const char* target = passage ? passage : reference.getAttribute("target");
        if (target && *target) {
            out += tag;
            bool inTag = false;
            for (const char c : text) {
                if (c == '<') inTag = true;
                if (!inTag) out += c;
                if (c == '>') inTag = false;
            }
            out += refEnd;
        } else {
            out += text;
        }
        cursor = end + refEnd.size();
    }
    out.append(tei, cursor, std::string::npos);
    return out;
}

/// Each entry that a lexicon has for a headword, as HTML.
std::vector<std::string> renderLexiconEntries(sword::SWModule* lex,
                                              const std::string& requestedKey,
                                              const std::string& lookupKey,
                                              std::string* resolvedKeyOut = nullptr) {
    std::vector<std::string> entries;
    if (!lex || lookupKey.empty()) return entries;

    forEachEntry(*lex, lookupKey, [&] {
        const std::string html = lex->getMarkup() == sword::FMT_TEI
            ? lex->renderText(withReadableReferences(lex->getRawEntry()).c_str()).c_str()
            : lex->renderText().c_str();
        if (lex->popError()) return;

        const char* resolvedKey = lex->getKeyText();
        if (!resolvedKey || !lexiconEntryMatchesRequest(requestedKey, resolvedKey)) return;
        if (resolvedKeyOut) *resolvedKeyOut = resolvedKey;
        entries.push_back(withSenseLabels(withoutMissingEntryMark(html)));
    });
    return entries;
}

bool containsNoCase(const std::string& haystack, const std::string& needle) {
    if (needle.empty()) return true;
    if (needle.size() > haystack.size()) return false;

    for (size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
        bool match = true;
        for (size_t j = 0; j < needle.size(); ++j) {
            if (!equalsNoCase(haystack[i + j], needle[j])) {
                match = false;
                break;
            }
        }
        if (match) return true;
    }
    return false;
}

/// Whether a dictionary explains the Strong's numbers of a language. The config
/// says so with a feature. The name only tells for a module without any, as names
/// also match glossaries and lists of morphology codes.
bool isStrongsLexicon(sword::SWModule* mod, const ModuleInfo& info,
                      const char* feature, const std::string& language) {
    if (info.type != "Lexicons / Dictionaries") return false;
    if (!moduleConfigEntry(mod, "Feature").empty()) {
        return moduleHasFeature(mod, feature);
    }
    return containsNoCase(info.name, language) ||
           containsNoCase(info.description, language) ||
           info.name == (language == "Greek" ? "Thayer" : "TWOT");
}

size_t findNoCase(const std::string& haystack,
                  const std::string& needle,
                  size_t start = 0) {
    if (needle.empty()) return start <= haystack.size() ? start : std::string::npos;
    if (needle.size() > haystack.size() || start >= haystack.size()) return std::string::npos;

    for (size_t i = start; i + needle.size() <= haystack.size(); ++i) {
        bool match = true;
        for (size_t j = 0; j < needle.size(); ++j) {
            if (!equalsNoCase(haystack[i + j], needle[j])) {
                match = false;
                break;
            }
        }
        if (match) return i;
    }
    return std::string::npos;
}

size_t findTagEnd(const std::string& html, size_t tagStart) {
    if (tagStart >= html.size() || html[tagStart] != '<') return std::string::npos;
    bool inQuote = false;
    char quote = 0;
    for (size_t i = tagStart + 1; i < html.size(); ++i) {
        char c = html[i];
        if (inQuote) {
            if (c == quote) {
                inQuote = false;
            }
            continue;
        }
        if (c == '"' || c == '\'') {
            inQuote = true;
            quote = c;
            continue;
        }
        if (c == '>') return i;
    }
    return std::string::npos;
}

bool parseTag(const std::string& html,
              size_t tagStart,
              size_t& tagEnd,
              std::string& tagName,
              bool& isClosing,
              bool& isSelfClosing) {
    tagEnd = findTagEnd(html, tagStart);
    if (tagEnd == std::string::npos) return false;

    size_t i = tagStart + 1;
    while (i < tagEnd && std::isspace(static_cast<unsigned char>(html[i]))) ++i;

    isClosing = false;
    if (i < tagEnd && html[i] == '/') {
        isClosing = true;
        ++i;
        while (i < tagEnd && std::isspace(static_cast<unsigned char>(html[i]))) ++i;
    }

    size_t nameStart = i;
    while (i < tagEnd) {
        unsigned char c = static_cast<unsigned char>(html[i]);
        if (std::isalnum(c) || c == '_' || c == '-' || c == ':') {
            ++i;
            continue;
        }
        break;
    }
    if (i == nameStart) return false;

    tagName = toLowerAscii(html.substr(nameStart, i - nameStart));

    isSelfClosing = false;
    if (tagEnd > tagStart + 1) {
        size_t back = tagEnd;
        while (back > tagStart + 1 &&
               std::isspace(static_cast<unsigned char>(html[back - 1]))) {
            --back;
        }
        if (back > tagStart + 1 && html[back - 1] == '/') isSelfClosing = true;
    }

    return true;
}

// Older lexicons spell out references instead of supplying anchors. Link only
// explicit Strong's keys and "see GREEK/HEBREW for ...", never arbitrary numbers.
std::string linkifyLexiconReferences(const std::string& html) {
    static const std::regex referenceRe(
        R"(\b(?:([HG])(\d+[A-Za-z]?)|see\s+(GREEK|HEBREW)\s+for\s+(\d+[A-Za-z]?))\b)",
        std::regex::icase);
    std::string out;
    bool inAnchor = false;
    size_t cursor = 0;
    auto appendText = [&](const std::string& text) {
        if (inAnchor) {
            out += text;
            return;
        }
        size_t pos = 0;
        for (auto it = std::sregex_iterator(text.begin(), text.end(), referenceRe);
             it != std::sregex_iterator(); ++it) {
            const auto& match = *it;
            const bool spelledOut = match[3].matched;
            const auto& number = spelledOut ? match[4] : match[2];
            size_t start = spelledOut ? match.position(4) : match.position();
            size_t length = spelledOut ? number.length() : match.length();
            char prefix = static_cast<char>(std::toupper(static_cast<unsigned char>(
                (spelledOut ? match[3] : match[1]).str()[0])));
            out += text.substr(pos, start - pos);
            out += "<a href=\"strongs:" + std::string(1, prefix) + number.str() + "\">";
            out += text.substr(start, length) + "</a>";
            pos = start + length;
        }
        out += text.substr(pos);
    };
    while (cursor < html.size()) {
        size_t tagStart = html.find('<', cursor);
        if (tagStart == std::string::npos) break;
        appendText(html.substr(cursor, tagStart - cursor));
        size_t tagEnd;
        std::string tagName;
        bool closing, selfClosing;
        if (!parseTag(html, tagStart, tagEnd, tagName, closing, selfClosing)) {
            out += '<';
            cursor = tagStart + 1;
            continue;
        }
        out.append(html, tagStart, tagEnd - tagStart + 1);
        if (tagName == "a" && !selfClosing) inAnchor = !closing;
        cursor = tagEnd + 1;
    }
    appendText(html.substr(cursor));
    return out;
}

bool extractAttributeValue(const std::string& tag,
                           const std::string& attrName,
                           std::string& valueOut) {
    valueOut.clear();
    if (tag.size() < 3) return false;

    std::string attrLower = toLowerAscii(attrName);

    size_t i = 1;
    while (i < tag.size() && tag[i] != '>' &&
           !std::isspace(static_cast<unsigned char>(tag[i]))) {
        ++i;
    }

    while (i < tag.size()) {
        while (i < tag.size() &&
               std::isspace(static_cast<unsigned char>(tag[i]))) {
            ++i;
        }
        if (i >= tag.size() || tag[i] == '>' || tag[i] == '/') break;

        size_t nameStart = i;
        while (i < tag.size()) {
            unsigned char c = static_cast<unsigned char>(tag[i]);
            if (std::isalnum(c) || c == '_' || c == '-' || c == ':') {
                ++i;
                continue;
            }
            break;
        }
        if (i == nameStart) {
            ++i;
            continue;
        }

        std::string name = toLowerAscii(tag.substr(nameStart, i - nameStart));

        while (i < tag.size() &&
               std::isspace(static_cast<unsigned char>(tag[i]))) {
            ++i;
        }

        std::string val;
        if (i < tag.size() && tag[i] == '=') {
            ++i;
            while (i < tag.size() &&
                   std::isspace(static_cast<unsigned char>(tag[i]))) {
                ++i;
            }

            if (i < tag.size() && (tag[i] == '"' || tag[i] == '\'')) {
                char q = tag[i++];
                size_t valStart = i;
                while (i < tag.size() && tag[i] != q) ++i;
                val = tag.substr(valStart, i - valStart);
                if (i < tag.size() && tag[i] == q) ++i;
            } else {
                size_t valStart = i;
                while (i < tag.size() && tag[i] != '>' &&
                       !std::isspace(static_cast<unsigned char>(tag[i]))) {
                    ++i;
                }
                val = tag.substr(valStart, i - valStart);
            }
        } else {
            val.clear();
        }

        if (name == attrLower) {
            valueOut = val;
            return true;
        }
    }

    return false;
}

std::string decodeHtmlEntities(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        if (s[i] != '&') {
            out.push_back(s[i++]);
            continue;
        }
        if (i + 5 <= s.size() &&
            equalsNoCase(s[i + 1], 'a') &&
            equalsNoCase(s[i + 2], 'm') &&
            equalsNoCase(s[i + 3], 'p') &&
            s[i + 4] == ';') {
            out.push_back('&');
            i += 5;
            continue;
        }
        if (i + 4 <= s.size() &&
            equalsNoCase(s[i + 1], 'l') &&
            equalsNoCase(s[i + 2], 't') &&
            s[i + 3] == ';') {
            out.push_back('<');
            i += 4;
            continue;
        }
        if (i + 4 <= s.size() &&
            equalsNoCase(s[i + 1], 'g') &&
            equalsNoCase(s[i + 2], 't') &&
            s[i + 3] == ';') {
            out.push_back('>');
            i += 4;
            continue;
        }
        if (i + 6 <= s.size() &&
            equalsNoCase(s[i + 1], 'q') &&
            equalsNoCase(s[i + 2], 'u') &&
            equalsNoCase(s[i + 3], 'o') &&
            equalsNoCase(s[i + 4], 't') &&
            s[i + 5] == ';') {
            out.push_back('"');
            i += 6;
            continue;
        }
        if (i + 6 <= s.size() &&
            equalsNoCase(s[i + 1], 'a') &&
            equalsNoCase(s[i + 2], 'p') &&
            equalsNoCase(s[i + 3], 'o') &&
            equalsNoCase(s[i + 4], 's') &&
            s[i + 5] == ';') {
            out.push_back('\'');
            i += 6;
            continue;
        }
        if (i + 5 <= s.size() && s[i + 1] == '#' &&
            s[i + 2] == '3' && s[i + 3] == '9' && s[i + 4] == ';') {
            out.push_back('\'');
            i += 5;
            continue;
        }

        out.push_back(s[i++]);
    }
    return out;
}

bool isGreekCodepoint(uint32_t cp) {
    return (cp >= 0x0370 && cp <= 0x03FF) ||
           (cp >= 0x1F00 && cp <= 0x1FFF);
}

bool isHebrewCodepoint(uint32_t cp) {
    return (cp >= 0x0590 && cp <= 0x05FF) ||
           (cp >= 0xFB1D && cp <= 0xFB4F);
}

bool isUnicodeCombiningMark(uint32_t cp) {
    return (cp >= 0x0300 && cp <= 0x036F) ||
           (cp >= 0x1DC0 && cp <= 0x1DFF) ||
           (cp >= 0x20D0 && cp <= 0x20FF) ||
           (cp >= 0xFE20 && cp <= 0xFE2F);
}

bool matchesStrongsScript(uint32_t cp, char prefix) {
    if (prefix == 'G') return isGreekCodepoint(cp);
    if (prefix == 'H') return isHebrewCodepoint(cp);
    return isGreekCodepoint(cp) || isHebrewCodepoint(cp);
}

std::string extractScriptToken(const std::string& text, char prefix) {
    size_t i = 0;
    while (i < text.size()) {
        size_t start = i;
        uint32_t cp = 0;
        if (!decodeNextUtf8(text, i, cp)) break;
        if (!matchesStrongsScript(cp, prefix)) continue;

        size_t end = i;
        while (end < text.size()) {
            size_t next = end;
            uint32_t cp2 = 0;
            if (!decodeNextUtf8(text, next, cp2)) break;
            if (matchesStrongsScript(cp2, prefix) ||
                isUnicodeCombiningMark(cp2)) {
                end = next;
                continue;
            }
            break;
        }

        std::string token = trimCopy(text.substr(start, end - start));
        if (!token.empty()) return token;
        i = end;
    }

    return "";
}

std::string extractBracketToken(const std::string& text, char open, char close) {
    size_t begin = text.find(open);
    if (begin == std::string::npos) return "";
    size_t end = text.find(close, begin + 1);
    if (end == std::string::npos || end <= begin + 1) return "";
    return trimCopy(text.substr(begin + 1, end - begin - 1));
}

std::string extractStrongsLemmaFromDefinition(const std::string& definition,
                                              char prefix) {
    std::string text = trimCopy(decodeHtmlEntities(definition));
    if (text.empty()) return "";

    static const std::regex leadKey(R"(^[HhGg]?\d+[A-Za-z]?\s+)");
    text = std::regex_replace(text, leadKey, "");
    text = trimCopy(text);
    if (text.empty()) return "";

    std::string lemma = extractScriptToken(text, prefix);
    if (!lemma.empty()) return lemma;

    // Fallback for lexicons without script text.
    return extractBracketToken(text, '{', '}');
}

std::vector<std::string> splitList(const std::string& text, char delim) {
    std::vector<std::string> items;
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find(delim, start);
        std::string item = trimCopy(text.substr(
            start,
            (end == std::string::npos ? text.size() : end) - start));
        if (!item.empty()) items.push_back(item);
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return items;
}

const sword::VersificationMgr::System* versificationSystemForName(
        const std::string& versificationName) {
    sword::VersificationMgr* mgr =
        sword::VersificationMgr::getSystemVersificationMgr();
    if (!mgr) return nullptr;

    std::string name = trimCopy(versificationName);
    if (!name.empty()) {
        if (const auto* system = mgr->getVersificationSystem(name.c_str())) {
            return system;
        }
    }
    return mgr->getVersificationSystem("KJV");
}

template <typename Callback>
void forEachBookAlias(const sword::VersificationMgr::System* system,
                      Callback&& callback) {
    if (!system) return;

    const int bookCount = system->getBookCount();
    for (int bookIndex = 0; bookIndex < bookCount; ++bookIndex) {
        const sword::VersificationMgr::Book* book = system->getBook(bookIndex);
        if (!book) continue;

        const char* aliases[] = {
            book->getLongName(),
            book->getOSISName(),
            book->getPreferredAbbreviation()
        };
        for (const char* alias : aliases) {
            if (!alias || !*alias) continue;
            callback(bookIndex + 1, alias, book);
        }
    }
}

int resolveBookNumberExact(const std::string& bookName,
                           const sword::VersificationMgr::System* system) {
    const std::string wanted = scripture::normalizeBookLookupKey(bookName);
    if (wanted.empty()) return -1;

    int resolvedBook = -1;
    forEachBookAlias(system,
                     [&](int bookNumber, const char* alias,
                         const sword::VersificationMgr::Book* /*book*/) {
        if (resolvedBook >= 0) return;
        if (scripture::normalizeBookLookupKey(alias) == wanted) {
            resolvedBook = bookNumber;
        }
    });
    return resolvedBook;
}

int boundedLevenshteinDistance(const std::string& lhs,
                               const std::string& rhs,
                               int maxDistance) {
    if (lhs == rhs) return 0;
    const int lhsLen = static_cast<int>(lhs.size());
    const int rhsLen = static_cast<int>(rhs.size());
    if (std::abs(lhsLen - rhsLen) > maxDistance) {
        return maxDistance + 1;
    }

    std::vector<int> prev(rhsLen + 1);
    std::vector<int> cur(rhsLen + 1);
    for (int j = 0; j <= rhsLen; ++j) prev[j] = j;

    for (int i = 1; i <= lhsLen; ++i) {
        cur[0] = i;
        int rowBest = cur[0];
        for (int j = 1; j <= rhsLen; ++j) {
            int cost = (lhs[i - 1] == rhs[j - 1]) ? 0 : 1;
            cur[j] = std::min({
                prev[j] + 1,
                cur[j - 1] + 1,
                prev[j - 1] + cost
            });
            rowBest = std::min(rowBest, cur[j]);
        }
        if (rowBest > maxDistance) return maxDistance + 1;
        prev.swap(cur);
    }

    return prev[rhsLen];
}

std::string leadingDigits(const std::string& text) {
    size_t pos = 0;
    while (pos < text.size() &&
           std::isdigit(static_cast<unsigned char>(text[pos]))) {
        ++pos;
    }
    return text.substr(0, pos);
}

std::string canonicalBookTokenForNumber(
        int bookNumber,
        const sword::VersificationMgr::System* system) {
    if (!system || bookNumber <= 0) return "";
    const sword::VersificationMgr::Book* book = system->getBook(bookNumber - 1);
    if (!book) return "";

    const char* candidates[] = {
        book->getOSISName(),
        book->getPreferredAbbreviation(),
        book->getLongName()
    };
    for (const char* candidate : candidates) {
        if (candidate && *candidate) return candidate;
    }
    return "";
}

std::string linkedVerseBookOverride(const std::string& bookName) {
    const std::string wanted = scripture::normalizeBookLookupKey(bookName);
    if (wanted == "jud") return "Judges";
    return "";
}

bool bookSupportsChapter(int bookNumber,
                         int chapter,
                         const sword::VersificationMgr::System* system) {
    if (!system || bookNumber <= 0 || chapter <= 0) return true;
    const sword::VersificationMgr::Book* book = system->getBook(bookNumber - 1);
    return book && book->getChapterMax() >= chapter;
}

void appendBookCandidate(std::vector<int>& candidates, int bookNumber) {
    if (bookNumber <= 0) return;
    if (std::find(candidates.begin(), candidates.end(), bookNumber) ==
        candidates.end()) {
        candidates.push_back(bookNumber);
    }
}

int resolveBookNumberByPrefix(const std::string& bookName,
                              int chapter,
                              const sword::VersificationMgr::System* system) {
    const std::string wanted = scripture::normalizeBookLookupKey(bookName);
    if (wanted.empty() || !system) return -1;

    const std::string wantedDigits = leadingDigits(wanted);
    std::vector<int> candidates;
    forEachBookAlias(system,
                     [&](int bookNumber, const char* alias,
                         const sword::VersificationMgr::Book* /*book*/) {
        std::string aliasKey = scripture::normalizeBookLookupKey(alias);
        if (aliasKey.empty()) return;
        if (!wantedDigits.empty() && leadingDigits(aliasKey) != wantedDigits) {
            return;
        }
        if (aliasKey.rfind(wanted, 0) != 0 &&
            wanted.rfind(aliasKey, 0) != 0) {
            return;
        }
        if (!bookSupportsChapter(bookNumber, chapter, system)) {
            return;
        }
        appendBookCandidate(candidates, bookNumber);
    });

    return (candidates.size() == 1) ? candidates.front() : -1;
}

std::string repairSingleLinkedVerseRef(const std::string& rawRef,
                                       const std::string& versificationName) {
    std::string ref = scripture::normalizeSingleLinkedVerseRef(rawRef);
    size_t lastSpace = ref.rfind(' ');
    if (lastSpace == std::string::npos) return ref;

    std::string bookPart = trimCopy(ref.substr(0, lastSpace));
    std::string tail = trimCopy(ref.substr(lastSpace + 1));
    if (bookPart.empty() || tail.empty()) return ref;

    SwordManager::VerseRef parsed;
    try {
        parsed = SwordManager::parseVerseRef(ref);
    } catch (...) {
        return ref;
    }
    if (parsed.book.empty() || parsed.chapter <= 0) return ref;

    const auto* system = versificationSystemForName(versificationName);
    if (!system) return ref;

    if (std::string overrideBook = linkedVerseBookOverride(parsed.book);
        !overrideBook.empty()) {
        return scripture::normalizeSingleLinkedVerseRef(overrideBook + " " + tail);
    }

    if (resolveBookNumberExact(parsed.book, system) >= 0) return ref;

    if (int prefixBook = resolveBookNumberByPrefix(parsed.book,
                                                   parsed.chapter,
                                                   system);
        prefixBook > 0) {
        std::string repairedBook = canonicalBookTokenForNumber(prefixBook, system);
        if (!repairedBook.empty()) {
            return scripture::normalizeSingleLinkedVerseRef(repairedBook + " " + tail);
        }
    }

    const std::string wanted = scripture::normalizeBookLookupKey(parsed.book);
    if (wanted.empty()) return ref;

    const std::string wantedDigits = leadingDigits(wanted);
    const int maxDistance =
        (wanted.size() <= 5) ? 1 : (wanted.size() <= 9 ? 2 : 3);

    int bestBook = -1;
    int bestDistance = maxDistance + 1;
    bool ambiguous = false;

    forEachBookAlias(system,
                     [&](int bookNumber, const char* alias,
                         const sword::VersificationMgr::Book* /*book*/) {
        std::string aliasKey = scripture::normalizeBookLookupKey(alias);
        if (aliasKey.empty()) return;
        if (!wantedDigits.empty() && leadingDigits(aliasKey) != wantedDigits) {
            return;
        }
        if (!bookSupportsChapter(bookNumber, parsed.chapter, system)) {
            return;
        }

        int distance = boundedLevenshteinDistance(wanted, aliasKey, maxDistance);
        if (distance > maxDistance) return;

        if (distance < bestDistance) {
            bestDistance = distance;
            bestBook = bookNumber;
            ambiguous = false;
            return;
        }
        if (distance == bestDistance && bookNumber != bestBook) {
            ambiguous = true;
        }
    });

    if (bestBook <= 0 || ambiguous) return ref;

    std::string repairedBook = canonicalBookTokenForNumber(bestBook, system);
    if (repairedBook.empty()) return ref;
    return scripture::normalizeSingleLinkedVerseRef(repairedBook + " " + tail);
}

std::string repairLinkedVerseRef(const std::string& rawRef,
                                 const std::string& versificationName) {
    std::vector<std::string> parts = splitList(rawRef, '-');
    if (parts.size() <= 1) {
        return repairSingleLinkedVerseRef(rawRef, versificationName);
    }

    std::ostringstream out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) out << '-';
        out << repairSingleLinkedVerseRef(parts[i], versificationName);
    }
    return trimCopy(out.str());
}

bool resolvedRefsMatchExpected(const std::vector<std::string>& resolvedRefs,
                               const std::string& expectedRef,
                               const std::string& versificationName) {
    if (resolvedRefs.empty()) return false;

    std::string expected = trimCopy(expectedRef);
    if (expected.empty()) return true;

    std::vector<std::string> rangeParts = splitList(expected, '-');
    if (!rangeParts.empty()) expected = rangeParts.front();

    SwordManager::VerseRef wanted;
    SwordManager::VerseRef got;
    try {
        wanted = SwordManager::parseVerseRef(expected);
        got = SwordManager::parseVerseRef(resolvedRefs.front());
    } catch (...) {
        return true;
    }

    if (wanted.book.empty() || wanted.chapter <= 0) return true;
    if (got.book.empty() || got.chapter <= 0) return false;
    if (got.chapter != wanted.chapter) return false;
    if (wanted.verse > 0 && got.verse != wanted.verse) return false;

    const auto* system = versificationSystemForName(versificationName);
    if (!system) return true;

    int wantedBook = resolveBookNumberExact(wanted.book, system);
    int gotBook = resolveBookNumberExact(got.book, system);
    if (wantedBook >= 0 && gotBook >= 0) {
        return wantedBook == gotBook;
    }

    return scripture::normalizeBookLookupKey(wanted.book) ==
           scripture::normalizeBookLookupKey(got.book);
}

void appendGeneralBookTocEntries(sword::TreeKey* treeKey,
                                 int depth,
                                 std::vector<GeneralBookTocEntry>& out) {
    if (!treeKey) return;

    do {
        GeneralBookTocEntry entry;
        entry.key = treeKey->getText();
        entry.label = treeKey->getLocalName();
        entry.depth = depth;
        entry.hasChildren = treeKey->hasChildren();
        out.push_back(std::move(entry));

        if (treeKey->hasChildren() && treeKey->firstChild()) {
            appendGeneralBookTocEntries(treeKey, depth + 1, out);
            treeKey->parent();
        }
    } while (treeKey->nextSibling());
}

int findGeneralBookTocIndex(const std::vector<GeneralBookTocEntry>& toc,
                            const std::string& key) {
    std::string wanted = trimCopy(key);
    if (toc.empty() || wanted.empty()) return -1;

    for (size_t i = 0; i < toc.size(); ++i) {
        if (toc[i].key == wanted) return static_cast<int>(i);
    }

    std::string wantedLower = toLowerAscii(wanted);
    for (size_t i = 0; i < toc.size(); ++i) {
        if (toLowerAscii(toc[i].label) == wantedLower) {
            return static_cast<int>(i);
        }
    }

    return -1;
}

std::string renderGeneralBookSectionHtml(const sword::SWModule* mod,
                                         const GeneralBookTocEntry& entry,
                                         const std::string& text) {
    if (trimCopy(text).empty()) return "";

    std::ostringstream html;
    html << "<div class=\"general-book" << directionClass(mod) << "\">\n";
    html << "<div class=\"entry-key\">" << htmlEscapeAttr(entry.label)
         << "</div>\n";
    html << text << "\n";
    html << "</div>\n";
    return html.str();
}

bool isWordByte(unsigned char c) {
    return std::isalnum(c) || c == '\'' || c == '-' || c >= 0x80;
}

struct HoverMeta {
    std::string strong;
    std::string morph;

    bool empty() const {
        return strong.empty() && morph.empty();
    }
};

struct OutputTarget {
    size_t start = 0;
    size_t end = 0;
    bool valid = false;
};

void splitTokens(const std::string& src,
                 char delim,
                 std::vector<std::string>& out) {
    size_t i = 0;
    while (i < src.size()) {
        while (i < src.size() && (src[i] == delim ||
               std::isspace(static_cast<unsigned char>(src[i])))) {
            ++i;
        }
        if (i >= src.size()) break;

        size_t j = i;
        while (j < src.size() && src[j] != delim &&
               !std::isspace(static_cast<unsigned char>(src[j]))) {
            ++j;
        }

        std::string tok = trimCopy(src.substr(i, j - i));
        if (!tok.empty()) out.push_back(tok);
        i = j;
    }
}

void appendUniqueTokens(std::string& dst, const std::string& src, char delim) {
    std::vector<std::string> existing;
    splitTokens(dst, delim, existing);

    std::vector<std::string> incoming;
    splitTokens(src, delim, incoming);

    for (const auto& tok : incoming) {
        bool found = false;
        for (const auto& ex : existing) {
            if (ex == tok) {
                found = true;
                break;
            }
        }
        if (found) continue;
        if (!dst.empty()) dst.push_back(delim);
        dst += tok;
        existing.push_back(tok);
    }
}

void addStrongToken(HoverMeta& meta, const std::string& token) {
    std::string norm = normalizeStrongsKey(token);
    if (norm.empty()) return;
    if (isLikelyMorphFragmentToken(norm)) return;
    if (meta.strong.empty()) meta.strong = norm;
    else appendUniqueTokens(meta.strong, norm, '|');
}

std::string normalizeMorph(const std::string& morphRaw) {
    std::string morph = trimCopy(decodeHtmlEntities(morphRaw));
    {
        size_t start = 0;
        while (start < morph.size() &&
               (morph[start] == '/' || morph[start] == '\\')) {
            ++start;
        }
        if (start > 0) morph.erase(0, start);
    }

    size_t colonPos = morph.find(':');
    if (colonPos != std::string::npos &&
        morph.substr(0, colonPos).find(' ') == std::string::npos) {
        morph = morph.substr(colonPos + 1);
    }

    return trimCopy(morph);
}

void addMorphToken(HoverMeta& meta, const std::string& morphRaw) {
    std::string norm = normalizeMorph(morphRaw);
    if (norm.empty()) return;
    if (meta.morph.empty()) meta.morph = norm;
    else appendUniqueTokens(meta.morph, norm, ' ');
}

std::string htmlEscapeAttr(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '"': out += "&quot;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        default: out.push_back(c); break;
        }
    }
    return out;
}

std::string buildWordSpanOpenTag(const HoverMeta& meta) {
    std::string out = R"(<span class="w")";
    if (!meta.strong.empty()) {
        out += R"( data-strong=")";
        out += htmlEscapeAttr(meta.strong);
        out += '"';
    }
    if (!meta.morph.empty()) {
        out += R"( data-morph=")";
        out += htmlEscapeAttr(meta.morph);
        out += '"';
    }
    out += '>';
    return out;
}

std::string buildInlineMarkerHtml(const std::string& innerHtml,
                                  const HoverMeta& meta) {
    if (trimCopy(innerHtml).empty() || meta.empty()) return "";

    std::string classes = "verdad-inline-marker";
    if (!meta.strong.empty()) classes += " strongs-marker";
    if (!meta.morph.empty()) classes += " morph-marker";

    std::string out = "<span class=\"" + classes + "\">";
    out += innerHtml;
    out += "</span>";
    return out;
}

std::string buildStrongsMarkerHtml(const HoverMeta& meta) {
    if (meta.strong.empty()) return "";

    std::vector<std::string> tokens;
    splitTokens(meta.strong, '|', tokens);
    if (tokens.empty()) return "";

    std::string out = "<span class=\"verdad-inline-marker strongs-marker\"><small>";
    for (size_t i = 0; i < tokens.size(); ++i) {
        if (i) out += ' ';
        const std::string escaped = htmlEscapeAttr(tokens[i]);
        out += "<a class=\"strongs\" href=\"strongs:";
        out += escaped;
        out += "\">";
        out += escaped;
        out += "</a>";
    }
    out += "</small></span>";
    return out;
}

/// Read SWORD's markup for a glossed word,
/// "<ruby><rb>word</rb><rp>(</rp><rt>gloss</rt><rp>)</rp></ruby>".
/// Returns the position after it, or npos when `pos` is something else.
size_t parseGlossedWord(const std::string& html,
                        size_t pos,
                        std::string& wordHtml,
                        std::string& glossHtml) {
    static const std::string kOpen = "<ruby><rb>";
    static const std::string kMiddle = "</rb><rp>(</rp><rt>";
    static const std::string kClose = "</rt><rp>)</rp></ruby>";

    if (html.compare(pos, kOpen.size(), kOpen) != 0) return std::string::npos;
    const size_t wordStart = pos + kOpen.size();
    const size_t wordEnd = html.find(kMiddle, wordStart);
    if (wordEnd == std::string::npos) return std::string::npos;
    const size_t glossStart = wordEnd + kMiddle.size();
    const size_t glossEnd = html.find(kClose, glossStart);
    if (glossEnd == std::string::npos) return std::string::npos;

    wordHtml = html.substr(wordStart, wordEnd - wordStart);
    glossHtml = trimCopy(html.substr(glossStart, glossEnd - glossStart));
    return glossEnd + kClose.size();
}

std::string stripTags(const std::string& html) {
    std::string out;
    out.reserve(html.size());
    bool inTag = false;
    for (char c : html) {
        if (c == '<') {
            inTag = true;
            continue;
        }
        if (c == '>') {
            inTag = false;
            continue;
        }
        if (!inTag) out.push_back(c);
    }
    return decodeHtmlEntities(out);
}

std::string collapseWhitespaceCopy(const std::string& text) {
    std::string out;
    out.reserve(text.size());

    bool inSpace = false;
    for (char c : text) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (!out.empty()) inSpace = true;
            continue;
        }

        if (inSpace) {
            out.push_back(' ');
            inSpace = false;
        }
        out.push_back(c);
    }

    return trimCopy(out);
}

/// Turn SWORD's rendered morphology markup into one line with the fields
/// apart. The plain-text TEI filter drops <lb/> tags, which runs Robinson's
/// fields together ("VerbTense: peRfect"); each line break becomes a
/// middle dot surrounded by spaces.
std::string morphologyDefinitionText(const std::string& html) {
    static const std::regex breakRe(R"(<br\s*/?>)", std::regex::icase);
    std::istringstream lines(stripTags(std::regex_replace(html, breakRe, "\n")));

    std::string out;
    std::string line;
    while (std::getline(lines, line)) {
        const std::string field = collapseWhitespaceCopy(line);
        if (field.empty()) continue;
        if (!out.empty()) out += " \xC2\xB7 ";
        out += field;
    }
    return out;
}

/// Morphology codes are not Strong's numbers: "A-GPM" and "CONJ" have no
/// digits, and "VZ-AAI3P" has digits after a letter. Comparing them directly
/// keeps the Strong's normalization from rejecting valid morphology keys.
bool morphKeyMatchesRequest(const std::string& requestedKey,
                              const std::string& resolvedKey) {
    const std::string requested = toLowerAscii(trimCopy(requestedKey));
    if (requested.empty()) return false;
    return requested == toLowerAscii(trimCopy(resolvedKey));
}

/// True for the number some Bibles add after a verb's code, as in
/// "V-AAI-3S G5656" or "TH8804". It only names the tense, voice, and mood.
bool isTenseNumber(const std::string& code) {
    const size_t letters = code.size() > 1 && code[0] == 'T' ? 1 : 0;
    if (code.size() < letters + 2 ||
        (code[letters] != 'G' && code[letters] != 'H')) {
        return false;
    }
    return code.find_first_not_of("0123456789", letters + 1) ==
           std::string::npos;
}

/// Move the lexicon to the entry for a morphology code. SWORD keeps lexicon
/// keys in capitals, so OSHM's "HVqp3ms" (qal) and "HVQp3ms" (qal passive) are
/// two entries with one key, and SWORD stops at either of them. OSHM gives the
/// exact code in the entry's n attribute.
bool findMorphLexiconEntry(sword::SWModule* lex, const std::string& code) {
    const auto hasKey = [&]() {
        const char* resolvedKey = lex->getKeyText();
        return resolvedKey && morphKeyMatchesRequest(code, resolvedKey);
    };
    const auto isExact = [&]() {
        const std::string entry = lex->getRawEntry();
        const size_t start = entry.find("<entryFree");
        std::string exactCode;
        return start == std::string::npos ||
               !extractAttributeValue(entry.substr(start), "n", exactCode) ||
               decodeHtmlEntities(exactCode) == code;
    };

    lex->setKey(code.c_str());
    if (lex->popError()) return false;
    (void)lex->getRawEntry();  // Moves the key to the entry that SWORD found.
    if (lex->popError() || !hasKey()) return false;
    if (isExact()) return true;

    for (const int step : {-1, 1}) {
        while (true) {
            lex->increment(step);
            if (lex->popError() || !hasKey()) break;
            if (isExact()) return true;
        }
    }
    return false;
}

/// Like readLexiconEntry, but keeps the breaks between morphology fields.
std::string readMorphLexiconEntry(sword::SWModule* lex,
                                   const std::string& code) {
    if (!lex || code.empty() || !findMorphLexiconEntry(lex, code)) return "";

    const std::string html = lex->renderText().c_str();
    if (lex->popError()) return "";
    return morphologyDefinitionText(html);
}

struct HtmlWordToken {
    std::string text;
    size_t start = 0;
    size_t end = 0;
};

struct EntryPhraseMeta {
    std::vector<std::string> words;
    HoverMeta meta;
};

bool tryDecodeHtmlEntityChar(std::string_view html,
                             size_t pos,
                             char& decodedOut,
                             size_t& consumedOut) {
    if (pos >= html.size() || html[pos] != '&') return false;

    if (pos + 5 <= html.size() &&
        equalsNoCase(html[pos + 1], 'a') &&
        equalsNoCase(html[pos + 2], 'm') &&
        equalsNoCase(html[pos + 3], 'p') &&
        html[pos + 4] == ';') {
        decodedOut = '&';
        consumedOut = 5;
        return true;
    }
    if (pos + 4 <= html.size() &&
        equalsNoCase(html[pos + 1], 'l') &&
        equalsNoCase(html[pos + 2], 't') &&
        html[pos + 3] == ';') {
        decodedOut = '<';
        consumedOut = 4;
        return true;
    }
    if (pos + 4 <= html.size() &&
        equalsNoCase(html[pos + 1], 'g') &&
        equalsNoCase(html[pos + 2], 't') &&
        html[pos + 3] == ';') {
        decodedOut = '>';
        consumedOut = 4;
        return true;
    }
    if (pos + 6 <= html.size() &&
        equalsNoCase(html[pos + 1], 'q') &&
        equalsNoCase(html[pos + 2], 'u') &&
        equalsNoCase(html[pos + 3], 'o') &&
        equalsNoCase(html[pos + 4], 't') &&
        html[pos + 5] == ';') {
        decodedOut = '"';
        consumedOut = 6;
        return true;
    }
    if (pos + 6 <= html.size() &&
        equalsNoCase(html[pos + 1], 'a') &&
        equalsNoCase(html[pos + 2], 'p') &&
        equalsNoCase(html[pos + 3], 'o') &&
        equalsNoCase(html[pos + 4], 's') &&
        html[pos + 5] == ';') {
        decodedOut = '\'';
        consumedOut = 6;
        return true;
    }
    if (pos + 5 <= html.size() &&
        html[pos + 1] == '#' &&
        html[pos + 2] == '3' &&
        html[pos + 3] == '9' &&
        html[pos + 4] == ';') {
        decodedOut = '\'';
        consumedOut = 5;
        return true;
    }

    return false;
}

std::vector<std::string> extractVisibleWords(const std::string& text) {
    std::vector<std::string> words;
    size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() &&
               !isWordByte(static_cast<unsigned char>(text[i]))) {
            ++i;
        }
        if (i >= text.size()) break;

        size_t start = i;
        while (i < text.size() &&
               isWordByte(static_cast<unsigned char>(text[i]))) {
            ++i;
        }

        if (i > start) {
            words.push_back(text.substr(start, i - start));
        }
    }
    return words;
}

void extractEntryLemmaStrongs(const std::string& value, HoverMeta& meta) {
    static const std::regex strongRe(
        R"((?:^|[|,;\s:])([HGhg]?\d+[A-Za-z]?)(?=$|[|,;\s]))");

    auto it = std::sregex_iterator(value.begin(), value.end(), strongRe);
    auto end = std::sregex_iterator();
    for (; it != end; ++it) {
        addStrongToken(meta, (*it)[1].str());
    }
}

std::vector<EntryPhraseMeta> collectMultiWordEntryPhraseMeta(sword::SWModule* mod) {
    std::vector<EntryPhraseMeta> phrases;
    if (!mod) return phrases;

    auto& attrs = mod->getEntryAttributes();
    auto wordIt = attrs.find("Word");
    if (wordIt == attrs.end()) return phrases;

    for (const auto& entry : wordIt->second) {
        const auto& wordAttrs = entry.second;

        auto textIt = wordAttrs.find("Text");
        if (textIt == wordAttrs.end()) continue;

        const std::string plainText =
            collapseWhitespaceCopy(stripTags(textIt->second.c_str()));
        std::vector<std::string> words = extractVisibleWords(plainText);
        if (words.size() < 2) continue;

        HoverMeta meta;
        auto lemmaIt = wordAttrs.find("Lemma");
        if (lemmaIt != wordAttrs.end()) {
            extractEntryLemmaStrongs(lemmaIt->second.c_str(), meta);
        }

        auto morphIt = wordAttrs.find("Morph");
        if (morphIt != wordAttrs.end()) {
            addMorphToken(meta, morphIt->second.c_str());
        }

        if (meta.empty()) continue;
        phrases.push_back(EntryPhraseMeta{std::move(words), std::move(meta)});
    }

    return phrases;
}

std::vector<HtmlWordToken> tokenizeRenderedHtmlWords(const std::string& html) {
    std::vector<HtmlWordToken> words;
    if (html.empty()) return words;

    HtmlWordToken current;
    bool inWord = false;
    int hiddenMarkerDepth = 0;
    size_t pendingStart = std::string::npos;

    auto finishWord = [&](size_t htmlEnd) {
        if (!inWord) return;
        current.end = htmlEnd;
        if (!current.text.empty() && current.end > current.start) {
            words.push_back(current);
        }
        current = HtmlWordToken{};
        inWord = false;
        pendingStart = std::string::npos;
    };

    size_t pos = 0;
    while (pos < html.size()) {
        if (html[pos] == '<') {
            size_t tagEnd = std::string::npos;
            std::string tagName;
            bool isClosing = false;
            bool isSelfClosing = false;
            if (!parseTag(html, pos, tagEnd, tagName, isClosing, isSelfClosing)) {
                if (hiddenMarkerDepth > 0) {
                    ++pos;
                    continue;
                }
                finishWord(pos);
                pendingStart = std::string::npos;
                ++pos;
                continue;
            }

            std::string rawTag = html.substr(pos, tagEnd - pos + 1);
            if (hiddenMarkerDepth > 0) {
                if (!isClosing && tagName == "span") {
                    std::string cls;
                    if (!isSelfClosing &&
                        extractAttributeValue(rawTag, "class", cls) &&
                        containsNoCase(cls, "verdad-inline-marker")) {
                        ++hiddenMarkerDepth;
                    }
                } else if (isClosing && tagName == "span") {
                    --hiddenMarkerDepth;
                }
                pos = tagEnd + 1;
                continue;
            }

            if (!isClosing && tagName == "span") {
                std::string cls;
                if (extractAttributeValue(rawTag, "class", cls) &&
                    containsNoCase(cls, "verdad-inline-marker")) {
                    finishWord(pos);
                    pendingStart = std::string::npos;
                    if (!isSelfClosing) hiddenMarkerDepth = 1;
                    pos = tagEnd + 1;
                    continue;
                }
            }

            if (!inWord) {
                const bool hardBoundary =
                    tagName == "br" ||
                    tagName == "div" ||
                    tagName == "p" ||
                    tagName == "li" ||
                    tagName == "table" ||
                    tagName == "tr" ||
                    tagName == "td" ||
                    tagName == "th" ||
                    tagName == "hr";
                if (hardBoundary) {
                    pendingStart = std::string::npos;
                } else if (pendingStart == std::string::npos) {
                    pendingStart = pos;
                }
            }

            pos = tagEnd + 1;
            continue;
        }

        if (hiddenMarkerDepth > 0) {
            ++pos;
            continue;
        }

        const size_t htmlStart = pos;
        char decoded = 0;
        size_t consumed = 0;
        if (html[pos] == '&' &&
            tryDecodeHtmlEntityChar(std::string_view(html), pos, decoded, consumed)) {
            pos += consumed;
        } else {
            decoded = html[pos++];
        }

        if (isWordByte(static_cast<unsigned char>(decoded))) {
            if (!inWord) {
                current = HtmlWordToken{};
                current.start =
                    (pendingStart != std::string::npos) ? pendingStart : htmlStart;
                inWord = true;
            }
            current.text.push_back(decoded);
        } else {
            finishWord(htmlStart);
            pendingStart = std::string::npos;
        }
    }

    finishWord(html.size());
    return words;
}

std::string applyMultiWordEntryAttrsToRenderedHtml(const std::string& html,
                                                   sword::SWModule* mod) {
    if (!mod || html.empty()) return html;

    const std::vector<EntryPhraseMeta> phrases = collectMultiWordEntryPhraseMeta(mod);
    if (phrases.empty()) return html;

    const std::vector<HtmlWordToken> htmlWords = tokenizeRenderedHtmlWords(html);
    if (htmlWords.empty()) return html;

    struct PendingWrap {
        size_t start = 0;
        size_t end = 0;
        size_t existingOpenStart = std::string::npos;
        size_t existingOpenEnd = std::string::npos;
        HoverMeta meta;
    };

    auto startsWithWordWrapper = [&html](size_t pos) {
        static const std::string prefix = R"(<span class="w")";
        return pos < html.size() &&
               html.compare(pos, prefix.size(), prefix) == 0;
    };

    std::vector<PendingWrap> wraps;
    size_t searchWordIndex = 0;
    for (const auto& phrase : phrases) {
        if (phrase.words.size() < 2 || phrase.meta.empty()) continue;

        size_t matchIndex = std::string::npos;
        for (size_t i = searchWordIndex;
             i + phrase.words.size() <= htmlWords.size();
             ++i) {
            bool matched = true;
            for (size_t j = 0; j < phrase.words.size(); ++j) {
                if (htmlWords[i + j].text != phrase.words[j]) {
                    matched = false;
                    break;
                }
            }
            if (matched) {
                matchIndex = i;
                break;
            }
        }

        if (matchIndex == std::string::npos) continue;

        if (startsWithWordWrapper(htmlWords[matchIndex].start)) {
            searchWordIndex = matchIndex + phrase.words.size();
            continue;
        }

        const size_t lastWordIndex = matchIndex + phrase.words.size() - 1;
        PendingWrap wrap;
        wrap.start = htmlWords[matchIndex].start;
        wrap.end = htmlWords[lastWordIndex].end;
        wrap.meta = phrase.meta;

        if (startsWithWordWrapper(htmlWords[lastWordIndex].start)) {
            size_t openEnd = html.find('>', htmlWords[lastWordIndex].start);
            if (openEnd != std::string::npos) {
                wrap.existingOpenStart = htmlWords[lastWordIndex].start;
                wrap.existingOpenEnd = openEnd;
            }
        }
        wraps.push_back(std::move(wrap));
        searchWordIndex = matchIndex + phrase.words.size();
    }

    if (wraps.empty()) return html;

    std::sort(wraps.begin(), wraps.end(),
              [](const PendingWrap& lhs, const PendingWrap& rhs) {
                  if (lhs.start != rhs.start) return lhs.start > rhs.start;
                  return lhs.end > rhs.end;
              });

    std::string out = html;
    for (const auto& wrap : wraps) {
        if (wrap.end <= wrap.start || wrap.end > out.size()) continue;
        if (wrap.existingOpenStart != std::string::npos &&
            wrap.existingOpenEnd != std::string::npos &&
            wrap.existingOpenEnd >= wrap.existingOpenStart &&
            wrap.existingOpenEnd < out.size() &&
            wrap.existingOpenStart >= wrap.start) {
            const std::string openTag =
                out.substr(wrap.existingOpenStart,
                           wrap.existingOpenEnd - wrap.existingOpenStart + 1);
            HoverMeta mergedMeta;
            std::string existingStrong;
            std::string existingMorph;
            if (extractAttributeValue(openTag, "data-strong", existingStrong)) {
                mergedMeta.strong = decodeHtmlEntities(existingStrong);
            }
            if (extractAttributeValue(openTag, "data-morph", existingMorph)) {
                mergedMeta.morph = decodeHtmlEntities(existingMorph);
            }
            if (!wrap.meta.strong.empty()) {
                appendUniqueTokens(mergedMeta.strong, wrap.meta.strong, '|');
            }
            if (!wrap.meta.morph.empty()) {
                appendUniqueTokens(mergedMeta.morph, wrap.meta.morph, ' ');
            }

            out.erase(wrap.existingOpenStart,
                      wrap.existingOpenEnd - wrap.existingOpenStart + 1);
            out.insert(wrap.start, buildWordSpanOpenTag(mergedMeta));
            continue;
        }

        out.insert(wrap.end, "</span>");
        out.insert(wrap.start, buildWordSpanOpenTag(wrap.meta));
    }

    return out;
}

bool classListHasToken(const std::string& classes, const char* token) {
    if (!token || !*token) return false;
    const size_t tokenLen = std::strlen(token);

    size_t pos = 0;
    while (pos < classes.size()) {
        while (pos < classes.size() &&
               std::isspace(static_cast<unsigned char>(classes[pos]))) {
            ++pos;
        }
        size_t start = pos;
        while (pos < classes.size() &&
               !std::isspace(static_cast<unsigned char>(classes[pos]))) {
            ++pos;
        }
        if (pos > start && pos - start == tokenLen) {
            bool match = true;
            for (size_t i = 0; i < tokenLen; ++i) {
                if (!equalsNoCase(classes[start + i], token[i])) {
                    match = false;
                    break;
                }
            }
            if (match) return true;
        }
    }

    return false;
}

std::string summarizeDailyDevotionHtml(const std::string& html) {
    static const std::regex headingRe(
        R"(<h[1-4][^>]*>\s*(.*?)\s*</h[1-4]>)",
        std::regex::icase);

    std::smatch match;
    if (std::regex_search(html, match, headingRe)) {
        std::string heading = collapseWhitespaceCopy(stripTags(match[1].str()));
        if (!heading.empty()) return heading;
    }

    std::string plain = collapseWhitespaceCopy(stripTags(html));
    if (plain.empty()) return "";
    if (plain.size() <= 72) return plain;
    return plain.substr(0, 69) + "...";
}

std::string summarizeDailyReadingPlanHtml(const std::string& html) {
    static const std::regex linkRe(
        R"(<a\b[^>]*href\s*=\s*["'][^"']+["'][^>]*>\s*(.*?)\s*</a>)",
        std::regex::icase);

    std::smatch match;
    if (std::regex_search(html, match, linkRe)) {
        std::string linkedText = collapseWhitespaceCopy(stripTags(match[1].str()));
        if (!linkedText.empty()) return reading::addEllipsis(linkedText, 72);
    }

    std::string plain = collapseWhitespaceCopy(stripTags(html));
    if (plain.empty()) return "";

    size_t cut = plain.find(';');
    if (cut == std::string::npos) {
        cut = plain.find("  ");
    }
    if (cut != std::string::npos) {
        plain = trimCopy(plain.substr(0, cut));
    }

    return reading::addEllipsis(plain, 72);
}

struct CommentaryBuildPerf {
    size_t verses = 0;
    size_t emptyEntries = 0;
    size_t cacheHits = 0;
    size_t cacheMisses = 0;
    size_t entryBytes = 0;
    double entryBuildMs = 0.0;
    double renderTextMs = 0.0;
    double normalizeMs = 0.0;
    double closeTagsMs = 0.0;
    double plainTextMs = 0.0;
};

void logCommentaryBuildPerf(const std::string& moduleName,
                            const std::string& key,
                            size_t htmlBytes,
                            double assembleMs,
                            const CommentaryBuildPerf& perfStats) {
    if (!perf::enabled()) return;

    perf::logf(
        "SwordManager::getCommentaryText build %s %s: html=%zu verses=%zu empty=%zu cacheHits=%zu cacheMisses=%zu entryBytes=%zu entryBuild=%.3f ms renderText=%.3f ms normalize=%.3f ms closeTags=%.3f ms plainText=%.3f ms assemble=%.3f ms",
        moduleName.c_str(),
        key.c_str(),
        htmlBytes,
        perfStats.verses,
        perfStats.emptyEntries,
        perfStats.cacheHits,
        perfStats.cacheMisses,
        perfStats.entryBytes,
        perfStats.entryBuildMs,
        perfStats.renderTextMs,
        perfStats.normalizeMs,
        perfStats.closeTagsMs,
        perfStats.plainTextMs,
        assembleMs);
}

std::string firstStrongTokenFromText(const std::string& text) {
    std::string t = trimCopy(decodeHtmlEntities(text));
    if (t.empty()) return "";

    for (size_t i = 0; i < t.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(t[i]);
        bool prefix = (c == 'H' || c == 'h' || c == 'G' || c == 'g');
        bool digitStart = std::isdigit(c);
        if (!prefix && !digitStart) continue;

        size_t j = i;
        if (prefix) ++j;
        size_t digitsStart = j;
        while (j < t.size() &&
               std::isdigit(static_cast<unsigned char>(t[j]))) {
            ++j;
        }
        if (j == digitsStart) continue;

        while (j < t.size() &&
               std::isalpha(static_cast<unsigned char>(t[j]))) {
            ++j;
        }

        std::string token = normalizeStrongsKey(t.substr(i, j - i));
        if (isLikelyMorphFragmentToken(token)) continue;
        if (!token.empty()) return token;
    }

    return "";
}

bool looksLikeStrongsDisplay(const std::string& text) {
    std::string t = trimCopy(decodeHtmlEntities(text));
    if (t.empty()) return true;

    {
        size_t start = 0;
        while (start < t.size() && (t[start] == '<' || t[start] == '(' ||
               t[start] == '[' || std::isspace(static_cast<unsigned char>(t[start])))) {
            ++start;
        }
        if (start > 0) t.erase(0, start);
    }
    while (!t.empty() && (t.back() == '>' || t.back() == ')' ||
           t.back() == ']' || std::isspace(static_cast<unsigned char>(t.back())))) {
        t.pop_back();
    }
    if (t.empty()) return true;

    std::string norm = normalizeStrongsKey(t);
    if (!norm.empty() && !isLikelyMorphFragmentToken(norm)) return true;
    if (isLikelyMorphFragmentToken(t)) return false;

    bool hasDigit = false;
    for (char c : t) {
        if (std::isdigit(static_cast<unsigned char>(c))) hasDigit = true;
        if (!std::isalnum(static_cast<unsigned char>(c))) return false;
    }
    return hasDigit;
}

bool looksLikeMorphDisplay(const std::string& text) {
    std::string t = trimCopy(decodeHtmlEntities(text));
    if (t.empty()) return true;

    if (t.front() == '(' && t.back() == ')') {
        t = trimCopy(t.substr(1, t.size() - 2));
    }
    if (t.empty()) return true;

    bool hasUpper = false;
    bool hasDash = false;
    for (char c : t) {
        if (std::isupper(static_cast<unsigned char>(c))) hasUpper = true;
        if (c == '-' || c == ':' || c == '/' || c == '+') hasDash = true;
        if (!(std::isalnum(static_cast<unsigned char>(c)) ||
              c == '-' || c == ':' || c == '/' || c == '+' || c == '.')) {
            return false;
        }
    }
    return hasUpper || hasDash;
}

void extractLemmaStrongs(const std::string& lemmaRaw, HoverMeta& meta) {
    std::string lemma = decodeHtmlEntities(lemmaRaw);
    std::string lower = toLowerAscii(lemma);

    size_t pos = 0;
    while (true) {
        size_t found = lower.find("strong:", pos);
        if (found == std::string::npos) break;

        size_t i = found + 7;
        while (i < lemma.size() &&
               (lemma[i] == '/' || std::isspace(static_cast<unsigned char>(lemma[i])))) {
            ++i;
        }

        size_t start = i;
        if (i < lemma.size() &&
            std::isalpha(static_cast<unsigned char>(lemma[i]))) {
            ++i;
        }
        size_t digitsStart = i;
        while (i < lemma.size() &&
               std::isdigit(static_cast<unsigned char>(lemma[i]))) {
            ++i;
        }
        if (i == digitsStart) {
            pos = found + 1;
            continue;
        }
        while (i < lemma.size() &&
               std::isalpha(static_cast<unsigned char>(lemma[i]))) {
            ++i;
        }

        addStrongToken(meta, lemma.substr(start, i - start));
        pos = i;
    }
}

void extractHrefMeta(const std::string& hrefRaw,
                     HoverMeta& meta,
                     bool* isStrongLink = nullptr,
                     bool* isMorphLink = nullptr) {
    if (isStrongLink) *isStrongLink = false;
    if (isMorphLink) *isMorphLink = false;

    std::string href = trimCopy(decodeHtmlEntities(hrefRaw));
    if (href.empty()) return;
    std::string lower = toLowerAscii(href);

    auto consumeSchemeValue = [&href](size_t prefixLen) -> std::string {
        if (href.size() <= prefixLen) return "";
        std::string value = href.substr(prefixLen);
        while (!value.empty() &&
               (value.front() == '/' || std::isspace(static_cast<unsigned char>(value.front())))) {
            value.erase(value.begin());
        }
        size_t stop = 0;
        while (stop < value.size() &&
               !std::isspace(static_cast<unsigned char>(value[stop])) &&
               value[stop] != '&' && value[stop] != '?' && value[stop] != '#') {
            ++stop;
        }
        return value.substr(0, stop);
    };

    if (lower.rfind("strongs:", 0) == 0) {
        if (isStrongLink) *isStrongLink = true;
        addStrongToken(meta, consumeSchemeValue(8));
        return;
    }
    if (lower.rfind("strong:", 0) == 0) {
        if (isStrongLink) *isStrongLink = true;
        addStrongToken(meta, consumeSchemeValue(7));
        return;
    }
    if (lower.rfind("morph:", 0) == 0) {
        if (isMorphLink) *isMorphLink = true;
        addMorphToken(meta, consumeSchemeValue(6));
        return;
    }

    if (!containsNoCase(lower, "passagestudy.jsp")) return;

    if (containsNoCase(lower, "showstrongs")) {
        if (isStrongLink) *isStrongLink = true;
        std::string value = scripture::extractQueryValue(href, "value");
        std::string type = toLowerAscii(scripture::extractQueryValue(href, "type"));
        std::string prefix;
        if (type.find("ebrew") != std::string::npos) prefix = "H";
        else if (type.find("reek") != std::string::npos) prefix = "G";
        addStrongToken(meta, prefix + value);
    }

    if (containsNoCase(lower, "showmorph")) {
        if (isMorphLink) *isMorphLink = true;
        addMorphToken(meta, scripture::extractQueryValue(href, "value"));
    }
}

HoverMeta extractMetaFromWTag(const std::string& openTag) {
    HoverMeta meta;

    std::string lemma;
    if (extractAttributeValue(openTag, "lemma", lemma)) {
        extractLemmaStrongs(lemma, meta);
    }

    std::string morph;
    if (extractAttributeValue(openTag, "morph", morph)) {
        addMorphToken(meta, morph);
    }

    return meta;
}

bool parseSmallBlockMeta(const std::string& block, HoverMeta& meta) {
    bool marker =
        containsNoCase(block, "showstrongs") ||
        containsNoCase(block, "showmorph") ||
        containsNoCase(block, "class=\"strongs\"") ||
        containsNoCase(block, "class='strongs'") ||
        containsNoCase(block, "class=\"morph\"") ||
        containsNoCase(block, "class='morph'") ||
        containsNoCase(block, "strongs:") ||
        containsNoCase(block, "morph:");

    size_t pos = 0;
    while (pos < block.size()) {
        size_t aPos = findNoCase(block, "<a", pos);
        if (aPos == std::string::npos) break;

        size_t aEnd = std::string::npos;
        std::string tagName;
        bool isClosing = false;
        bool isSelfClosing = false;
        if (!parseTag(block, aPos, aEnd, tagName, isClosing, isSelfClosing)) {
            pos = aPos + 2;
            continue;
        }

        if (!isClosing && tagName == "a") {
            std::string aTag = block.substr(aPos, aEnd - aPos + 1);
            std::string href;
            if (extractAttributeValue(aTag, "href", href)) {
                bool isStrong = false;
                bool isMorph = false;
                extractHrefMeta(href, meta, &isStrong, &isMorph);
                marker = marker || isStrong || isMorph;
            }
        }

        pos = aEnd + 1;
    }

    // The text of a morph link can be a tense number, "(G5656)" or "(8799)",
    // which is not the Strong's number of a word.
    if (marker && meta.strong.empty() && meta.morph.empty()) {
        std::string token = firstStrongTokenFromText(stripTags(block));
        if (!token.empty()) addStrongToken(meta, token);
    }

    if (marker && meta.morph.empty() &&
        containsNoCase(block, "morph")) {
        std::string plain = trimCopy(stripTags(block));
        if (looksLikeMorphDisplay(plain)) addMorphToken(meta, plain);
    }

    return marker;
}

bool hoverMetaHasStrong(const HoverMeta& meta, const std::string& strongsNumber) {
    if (meta.strong.empty() || strongsNumber.empty()) return false;

    std::vector<std::string> tokens;
    splitTokens(meta.strong, '|', tokens);
    for (const auto& token : tokens) {
        if (normalizeStrongsKey(token) == strongsNumber) {
            return true;
        }
    }
    return false;
}

void updateSnippetLastWordRange(const std::string& text,
                                size_t baseOffset,
                                size_t& startOut,
                                size_t& endOut,
                                bool& validOut) {
    validOut = false;
    if (text.empty()) return;

    size_t end = text.size();
    while (end > 0 &&
           !isWordByte(static_cast<unsigned char>(text[end - 1]))) {
        --end;
    }
    if (end == 0) return;

    size_t start = end;
    while (start > 0 &&
           isWordByte(static_cast<unsigned char>(text[start - 1]))) {
        --start;
    }

    startOut = baseOffset + start;
    endOut = baseOffset + end;
    validOut = (end > start);
}

void appendSnippetVisibleText(const std::string& rawText,
                              std::string& plainOut,
                              std::vector<bool>& maskOut,
                              size_t& lastWordStart,
                              size_t& lastWordEnd,
                              bool& lastWordValid) {
    std::string decoded = decodeHtmlEntities(rawText);
    if (decoded.empty()) return;

    size_t base = plainOut.size();
    plainOut += decoded;
    maskOut.insert(maskOut.end(), decoded.size(), false);
    updateSnippetLastWordRange(decoded, base,
                               lastWordStart, lastWordEnd, lastWordValid);
}

std::string buildStrongsSearchSnippet(const std::string& html,
                                      const std::string& strongsNumber) {
    std::string wanted = normalizeStrongsKey(strongsNumber);
    if (wanted.empty()) return search_snippet::truncateWords(stripTags(html));

    std::string plain;
    std::vector<bool> mask;
    size_t lastWordStart = 0;
    size_t lastWordEnd = 0;
    bool lastWordValid = false;

    size_t pos = 0;
    while (pos < html.size()) {
        if (html[pos] != '<') {
            size_t nextTag = html.find('<', pos);
            size_t end = (nextTag == std::string::npos) ? html.size() : nextTag;
            appendSnippetVisibleText(html.substr(pos, end - pos),
                                     plain, mask,
                                     lastWordStart, lastWordEnd, lastWordValid);
            pos = end;
            continue;
        }

        size_t tagEnd = std::string::npos;
        std::string tagName;
        bool isClosing = false;
        bool isSelfClosing = false;
        if (!parseTag(html, pos, tagEnd, tagName, isClosing, isSelfClosing)) {
            ++pos;
            continue;
        }

        std::string rawTag = html.substr(pos, tagEnd - pos + 1);
        if (!isClosing && tagName == "w") {
            size_t closePos = findNoCase(html, "</w", tagEnd + 1);
            if (closePos != std::string::npos) {
                size_t closeEnd = std::string::npos;
                std::string closeName;
                bool closeIsClosing = false;
                bool closeIsSelfClosing = false;
                if (parseTag(html, closePos, closeEnd, closeName,
                             closeIsClosing, closeIsSelfClosing) &&
                    closeIsClosing && closeName == "w") {
                    HoverMeta meta = extractMetaFromWTag(rawTag);
                    std::string inner = html.substr(tagEnd + 1, closePos - (tagEnd + 1));
                    std::string innerText = stripTags(inner);
                    size_t before = plain.size();
                    appendSnippetVisibleText(innerText, plain, mask,
                                             lastWordStart, lastWordEnd, lastWordValid);
                    if (hoverMetaHasStrong(meta, wanted)) {
                        for (size_t i = before; i < plain.size() && i < mask.size(); ++i) {
                            mask[i] = true;
                        }
                    }
                    pos = closeEnd + 1;
                    continue;
                }
            }
        }

        if (!isClosing && tagName == "small") {
            size_t closePos = findNoCase(html, "</small>", tagEnd + 1);
            if (closePos != std::string::npos) {
                size_t blockEnd = closePos + 8;
                std::string block = html.substr(pos, blockEnd - pos);
                HoverMeta meta;
                if (parseSmallBlockMeta(block, meta) &&
                    lastWordValid &&
                    hoverMetaHasStrong(meta, wanted)) {
                    for (size_t i = lastWordStart;
                         i < lastWordEnd && i < mask.size(); ++i) {
                        mask[i] = true;
                    }
                }
                pos = blockEnd;
                continue;
            }
        }

        if (!isClosing && tagName == "a") {
            size_t closePos = findNoCase(html, "</a>", tagEnd + 1);
            if (closePos != std::string::npos) {
                HoverMeta meta;
                std::string href;
                bool isStrong = false;
                bool isMorph = false;
                if (extractAttributeValue(rawTag, "href", href)) {
                    extractHrefMeta(href, meta, &isStrong, &isMorph);
                }

                std::string inner = html.substr(tagEnd + 1, closePos - (tagEnd + 1));
                std::string innerText = stripTags(inner);
                std::string plainInner = trimCopy(innerText);
                bool codeText = isStrong && looksLikeStrongsDisplay(plainInner);

                size_t before = plain.size();
                appendSnippetVisibleText(innerText, plain, mask,
                                         lastWordStart, lastWordEnd, lastWordValid);
                if (!codeText && hoverMetaHasStrong(meta, wanted)) {
                    for (size_t i = before; i < plain.size() && i < mask.size(); ++i) {
                        mask[i] = true;
                    }
                }

                pos = closePos + 4;
                continue;
            }
        }

        pos = tagEnd + 1;
    }

    return search_snippet::buildHighlightedMarkup(plain, mask);
}

bool isInlineStrongMarkerTag(const std::string& rawTag, const std::string& tagName) {
    if (rawTag.size() < 4 || rawTag.front() != '<' || rawTag.back() != '>') return false;
    if (rawTag.find(' ') != std::string::npos ||
        rawTag.find('\t') != std::string::npos ||
        rawTag.find('\n') != std::string::npos ||
        rawTag.find('\r') != std::string::npos) {
        return false;
    }

    char firstRaw = rawTag[1];
    bool prefixed = (firstRaw == 'H' || firstRaw == 'G');
    bool digitOnly = std::isdigit(static_cast<unsigned char>(firstRaw));
    if (!prefixed && !digitOnly) return false;

    size_t i = 0;
    if (!tagName.empty() && (tagName[0] == 'h' || tagName[0] == 'g')) i = 1;
    size_t digits = 0;
    while (i < tagName.size() &&
           std::isdigit(static_cast<unsigned char>(tagName[i]))) {
        ++i;
        ++digits;
    }
    return i == tagName.size() && digits >= 1 && digits <= 6;
}

bool tryConsumeEscapedStrongMarker(std::string_view text, size_t& pos) {
    if (pos + 4 > text.size()) return false;
    if (!(text[pos] == '&' && equalsNoCase(text[pos + 1], 'l') &&
          equalsNoCase(text[pos + 2], 't') && text[pos + 3] == ';')) {
        return false;
    }

    size_t i = pos + 4;
    if (i >= text.size()) return false;

    if (text[i] == 'H' || text[i] == 'h' || text[i] == 'G' || text[i] == 'g') {
        ++i;
    }

    size_t digitsStart = i;
    while (i < text.size() &&
           std::isdigit(static_cast<unsigned char>(text[i])) &&
           (i - digitsStart) < 6) {
        ++i;
    }
    if (i == digitsStart) return false;

    if (i + 4 <= text.size() && text[i] == '&' &&
        equalsNoCase(text[i + 1], 'g') &&
        equalsNoCase(text[i + 2], 't') &&
        text[i + 3] == ';') {
        pos = i + 4;
        return true;
    }
    return false;
}

bool tryConsumeGbfMorphMarker(std::string_view text, size_t& pos) {
    if (pos >= text.size() || text[pos] != '(') return false;
    size_t i = pos + 1;
    size_t digits = 0;
    while (i < text.size() &&
           std::isdigit(static_cast<unsigned char>(text[i])) &&
           digits < 5) {
        ++i;
        ++digits;
    }
    if (digits < 4 || digits > 5) return false;

    if (i < text.size() &&
        std::isalpha(static_cast<unsigned char>(text[i]))) {
        ++i;
    }
    if (i < text.size() && text[i] == ')') {
        pos = i + 1;
        return true;
    }
    return false;
}

void appendCollapsedHtmlFragment(std::string& out,
                                 std::string_view html,
                                 bool& prevPlainSpace,
                                 OutputTarget* target = nullptr) {
    bool inTag = false;
    bool inWord = false;
    size_t wordStart = 0;

    auto finishWord = [&](size_t wordEnd) {
        if (!target || !inWord) return;
        target->start = wordStart;
        target->end = wordEnd;
        target->valid = true;
        inWord = false;
    };

    for (char c : html) {
        if (c == '<') {
            finishWord(out.size());
            inTag = true;
            prevPlainSpace = false;
            out.push_back(c);
            continue;
        }
        if (c == '>') {
            inTag = false;
            prevPlainSpace = false;
            out.push_back(c);
            continue;
        }
        if (!inTag && c == ' ') {
            finishWord(out.size());
            if (prevPlainSpace) continue;
            prevPlainSpace = true;
            out.push_back(c);
            continue;
        }

        if (!inTag) {
            prevPlainSpace = false;
            if (isWordByte(static_cast<unsigned char>(c))) {
                if (!inWord) {
                    wordStart = out.size();
                    inWord = true;
                }
            } else {
                finishWord(out.size());
            }
        }

        out.push_back(c);
    }

    finishWord(out.size());
}

void appendSanitizedText(std::string& out,
                         std::string_view text,
                         OutputTarget& target,
                         bool& prevPlainSpace) {
    bool inWord = false;
    size_t wordStart = 0;

    auto finishWord = [&](size_t wordEnd) {
        if (!inWord) return;
        target.start = wordStart;
        target.end = wordEnd;
        target.valid = true;
        inWord = false;
    };

    for (size_t i = 0; i < text.size();) {
        size_t cursor = i;
        if (tryConsumeEscapedStrongMarker(text, cursor) ||
            tryConsumeGbfMorphMarker(text, cursor)) {
            finishWord(out.size());
            if (!prevPlainSpace) {
                out.push_back(' ');
                prevPlainSpace = true;
            }
            i = cursor;
            continue;
        }

        char ch = text[i++];
        if (ch == ' ') {
            finishWord(out.size());
            if (prevPlainSpace) continue;
            out.push_back(' ');
            prevPlainSpace = true;
            continue;
        }

        prevPlainSpace = false;
        if (isWordByte(static_cast<unsigned char>(ch))) {
            if (!inWord) {
                wordStart = out.size();
                inWord = true;
            }
        } else {
            finishWord(out.size());
        }

        out.push_back(ch);
    }

    finishWord(out.size());
}

void mergeMeta(HoverMeta& base, const HoverMeta& update) {
    if (!update.strong.empty()) appendUniqueTokens(base.strong, update.strong, '|');
    if (!update.morph.empty()) appendUniqueTokens(base.morph, update.morph, ' ');
}

/// Whether the target is a word in a wrapper made by buildWordSpanOpenTag().
bool isWrappedWord(const std::string& out, const OutputTarget& target) {
    static const std::string prefix = R"(<span class="w")";
    return target.end - target.start >= prefix.size() + 7 &&
           out.compare(target.start, prefix.size(), prefix) == 0 &&
           out.compare(target.end - 7, 7, "</span>") == 0;
}

void applyMetaToTarget(std::string& out,
                       OutputTarget& target,
                       const HoverMeta& meta) {
    if (!target.valid || target.end <= target.start || meta.empty()) return;
    if (target.end > out.size()) {
        target.valid = false;
        return;
    }

    if (isWrappedWord(out, target)) {
        size_t openEnd = out.find('>', target.start);
        if (openEnd != std::string::npos && openEnd < target.end) {
            std::string openTag = out.substr(target.start, openEnd - target.start + 1);
            HoverMeta merged;
            std::string existingStrong;
            std::string existingMorph;
            if (extractAttributeValue(openTag, "data-strong", existingStrong)) {
                merged.strong = decodeHtmlEntities(existingStrong);
            }
            if (extractAttributeValue(openTag, "data-morph", existingMorph)) {
                merged.morph = decodeHtmlEntities(existingMorph);
            }
            mergeMeta(merged, meta);

            std::string newOpen = buildWordSpanOpenTag(merged);
            out.replace(target.start, openEnd - target.start + 1, newOpen);
            ptrdiff_t delta = static_cast<ptrdiff_t>(newOpen.size()) -
                              static_cast<ptrdiff_t>(openEnd - target.start + 1);
            target.end = static_cast<size_t>(
                static_cast<ptrdiff_t>(target.end) + delta);
            return;
        }
    }

    std::string inner = out.substr(target.start, target.end - target.start);
    std::string wrapped = buildWordSpanOpenTag(meta) + inner + "</span>";
    out.replace(target.start, target.end - target.start, wrapped);
    target.end = target.start + wrapped.size();
    target.valid = true;
}

bool appendInlineMarkerToTarget(std::string& out,
                                OutputTarget& target,
                                const std::string& markerHtml) {
    if (!target.valid || target.end <= target.start || markerHtml.empty()) {
        return false;
    }
    if (target.end > out.size()) {
        target.valid = false;
        return false;
    }

    if (!isWrappedWord(out, target)) return false;

    const size_t closePos = target.end - 7;
    out.insert(closePos, markerHtml);
    target.end += markerHtml.size();
    return true;
}

HoverMeta extractMetaFromTarget(const std::string& out,
                                OutputTarget& target) {
    HoverMeta meta;
    if (!target.valid || target.end <= target.start || target.end > out.size()) {
        return meta;
    }

    if (!isWrappedWord(out, target)) return meta;

    const size_t openEnd = out.find('>', target.start);
    if (openEnd == std::string::npos || openEnd >= target.end) return meta;

    const std::string openTag =
        out.substr(target.start, openEnd - target.start + 1);
    std::string existingStrong;
    std::string existingMorph;
    if (extractAttributeValue(openTag, "data-strong", existingStrong)) {
        meta.strong = decodeHtmlEntities(existingStrong);
    }
    if (extractAttributeValue(openTag, "data-morph", existingMorph)) {
        meta.morph = decodeHtmlEntities(existingMorph);
    }
    return meta;
}

bool findGeneratedMarkerSpanEnd(const std::string& out,
                                size_t openPos,
                                size_t limit,
                                size_t& endOut) {
    int depth = 0;
    size_t pos = openPos;
    while (pos < limit) {
        if (out[pos] != '<') {
            ++pos;
            continue;
        }

        size_t tagEnd = std::string::npos;
        std::string tagName;
        bool isClosing = false;
        bool isSelfClosing = false;
        if (!parseTag(out, pos, tagEnd, tagName, isClosing, isSelfClosing)) {
            ++pos;
            continue;
        }

        if (tagName == "span") {
            if (!isClosing) {
                ++depth;
                if (isSelfClosing) --depth;
            } else {
                --depth;
                if (depth == 0) {
                    endOut = tagEnd + 1;
                    return true;
                }
            }
        }

        pos = tagEnd + 1;
    }

    return false;
}

size_t findFirstTopLevelMarkerSpan(const std::string& inner) {
    int spanDepth = 0;
    size_t pos = 0;
    while (pos < inner.size()) {
        if (inner[pos] != '<') {
            ++pos;
            continue;
        }

        size_t tagEnd = std::string::npos;
        std::string tagName;
        bool isClosing = false;
        bool isSelfClosing = false;
        if (!parseTag(inner, pos, tagEnd, tagName, isClosing, isSelfClosing)) {
            ++pos;
            continue;
        }

        if (tagName == "span") {
            if (!isClosing) {
                std::string rawTag = inner.substr(pos, tagEnd - pos + 1);
                std::string cls;
                if (spanDepth == 0 &&
                    extractAttributeValue(rawTag, "class", cls) &&
                    classListHasToken(cls, "verdad-inline-marker")) {
                    return pos;
                }
                ++spanDepth;
                if (isSelfClosing) --spanDepth;
            } else if (spanDepth > 0) {
                --spanDepth;
            }
        }

        pos = tagEnd + 1;
    }

    return std::string::npos;
}

/// Put a transliteration right below its word, above any other markers.
void addTransliterationToTarget(std::string& out,
                                OutputTarget& target,
                                const std::string& markerHtml) {
    if (!target.valid || target.end <= target.start || target.end > out.size()) return;

    if (!isWrappedWord(out, target)) {
        const std::string openTag = buildWordSpanOpenTag(HoverMeta{});
        out.insert(target.end, "</span>");
        out.insert(target.start, openTag);
        target.end += openTag.size() + 7;
    }

    const size_t innerStart = out.find('>', target.start) + 1;
    const size_t innerEnd = target.end - 7;
    const size_t markerPos =
        findFirstTopLevelMarkerSpan(out.substr(innerStart, innerEnd - innerStart));
    out.insert(markerPos == std::string::npos ? innerEnd : innerStart + markerPos,
               markerHtml);
    target.end += markerHtml.size();
}

std::string wrapWordWrapperTextForMarkerLayout(const std::string& html) {
    if (html.empty()) return html;

    std::string out;
    out.reserve(html.size() + html.size() / 10);

    size_t pos = 0;
    while (pos < html.size()) {
        if (html[pos] != '<') {
            out.push_back(html[pos]);
            ++pos;
            continue;
        }

        size_t tagEnd = std::string::npos;
        std::string tagName;
        bool isClosing = false;
        bool isSelfClosing = false;
        if (!parseTag(html, pos, tagEnd, tagName, isClosing, isSelfClosing)) {
            out.push_back(html[pos]);
            ++pos;
            continue;
        }

        if (isClosing || isSelfClosing || tagName != "span") {
            out.append(html, pos, tagEnd - pos + 1);
            pos = tagEnd + 1;
            continue;
        }

        const std::string openTag = html.substr(pos, tagEnd - pos + 1);
        std::string cls;
        if (!extractAttributeValue(openTag, "class", cls) ||
            !classListHasToken(cls, "w")) {
            out += openTag;
            pos = tagEnd + 1;
            continue;
        }

        size_t wrapperEnd = std::string::npos;
        if (!findGeneratedMarkerSpanEnd(html, pos, html.size(), wrapperEnd) ||
            wrapperEnd < tagEnd + 8) {
            out += openTag;
            pos = tagEnd + 1;
            continue;
        }

        const size_t innerStart = tagEnd + 1;
        const size_t innerLen = wrapperEnd - 7 - innerStart;
        const std::string inner = html.substr(innerStart, innerLen);

        if (inner.compare(0, 17, R"(<span class="wt">)") == 0) {
            out.append(html, pos, wrapperEnd - pos);
            pos = wrapperEnd;
            continue;
        }

        const size_t markerPos = findFirstTopLevelMarkerSpan(inner);
        if (markerPos == std::string::npos || markerPos == 0) {
            out.append(html, pos, wrapperEnd - pos);
            pos = wrapperEnd;
            continue;
        }

        static const std::string kPlainWord = R"(<span class="w")";
        std::string classes = "w";
        if (inner.find("gloss-marker", markerPos) != std::string::npos) {
            classes += " glossed";
        }
        if (inner.find("xlit-marker", markerPos) != std::string::npos) {
            classes += " transliterated";
        }
        if (openTag.compare(0, kPlainWord.size(), kPlainWord) == 0) {
            out += "<span class=\"" + classes + "\"";
            out.append(openTag, kPlainWord.size(), std::string::npos);
        } else {
            out += openTag;
        }
        out += R"(<span class="wt">)";
        out.append(inner, 0, markerPos);
        out += "</span>";
        out.append(inner, markerPos, std::string::npos);
        out += "</span>";

        pos = wrapperEnd;
    }

    return out;
}

size_t trailingPunctuationTokenLength(std::string_view text, size_t pos) {
    if (pos >= text.size()) return 0;

    const unsigned char ch = static_cast<unsigned char>(text[pos]);
    switch (ch) {
    case '.':
    case ',':
    case ';':
    case ':':
    case '!':
    case '?':
    case ')':
    case ']':
    case '}':
    case '"':
    case '\'':
        return 1;
    case 0xC2: // middle dot, the Greek semicolon
        if (pos + 2 <= text.size() &&
            static_cast<unsigned char>(text[pos + 1]) == 0xB7) {
            return 2;
        }
        break;
    case 0xE2:
        if (pos + 3 <= text.size() &&
            static_cast<unsigned char>(text[pos + 1]) == 0x80) {
            const unsigned char third =
                static_cast<unsigned char>(text[pos + 2]);
            if (third == 0x99 || // right single quotation mark
                third == 0x9D || // right double quotation mark
                third == 0xA6) { // ellipsis
                return 3;
            }
        }
        break;
    case '&': {
        static constexpr std::string_view kEntities[] = {
            "&quot;",
            "&apos;",
            "&rsquo;",
            "&rdquo;",
            "&hellip;",
            "&#34;",
            "&#39;",
            "&#8217;",
            "&#8221;",
            "&#8230;",
        };
        for (std::string_view entity : kEntities) {
            if (pos + entity.size() > text.size()) continue;

            bool match = true;
            for (size_t i = 0; i < entity.size(); ++i) {
                if (!equalsNoCase(text[pos + i], entity[i])) {
                    match = false;
                    break;
                }
            }
            if (match) return entity.size();
        }
        break;
    }
    default:
        break;
    }

    return 0;
}

std::string attachTrailingPunctuationToWordWrappers(const std::string& html) {
    if (html.empty()) return html;

    // Keep immediately-adjacent closing punctuation inside the same word
    // wrapper so litehtml does not wrap it onto a line by itself.
    std::string out;
    out.reserve(html.size() + html.size() / 32);

    size_t pos = 0;
    while (pos < html.size()) {
        if (html[pos] != '<') {
            out.push_back(html[pos]);
            ++pos;
            continue;
        }

        size_t tagEnd = std::string::npos;
        std::string tagName;
        bool isClosing = false;
        bool isSelfClosing = false;
        if (!parseTag(html, pos, tagEnd, tagName, isClosing, isSelfClosing)) {
            out.push_back(html[pos]);
            ++pos;
            continue;
        }

        if (isClosing || isSelfClosing || tagName != "span") {
            out.append(html, pos, tagEnd - pos + 1);
            pos = tagEnd + 1;
            continue;
        }

        const std::string openTag = html.substr(pos, tagEnd - pos + 1);
        std::string cls;
        if (!extractAttributeValue(openTag, "class", cls) ||
            !classListHasToken(cls, "w")) {
            out += openTag;
            pos = tagEnd + 1;
            continue;
        }

        size_t wrapperEnd = std::string::npos;
        if (!findGeneratedMarkerSpanEnd(html, pos, html.size(), wrapperEnd) ||
            wrapperEnd < tagEnd + 8) {
            out += openTag;
            pos = tagEnd + 1;
            continue;
        }

        size_t punctuationEnd = wrapperEnd;
        while (true) {
            const size_t tokenLen =
                trailingPunctuationTokenLength(html, punctuationEnd);
            if (tokenLen == 0) break;
            punctuationEnd += tokenLen;
        }

        if (punctuationEnd == wrapperEnd) {
            out.append(html, pos, wrapperEnd - pos);
            pos = wrapperEnd;
            continue;
        }

        size_t insertPos = wrapperEnd - 7; // before </span>
        const size_t innerStart = tagEnd + 1;
        const size_t innerLen = insertPos - innerStart;
        const std::string inner = html.substr(innerStart, innerLen);
        const size_t markerPos = findFirstTopLevelMarkerSpan(inner);
        if (markerPos != std::string::npos) {
            insertPos = innerStart + markerPos;
        }

        out.append(html, pos, insertPos - pos);
        out.append(html, wrapperEnd, punctuationEnd - wrapperEnd);
        out.append(html, insertPos, wrapperEnd - insertPos);
        pos = punctuationEnd;
    }

    return out;
}

void removeGeneratedMarkerSpansFromTarget(std::string& out,
                                          OutputTarget& target,
                                          const char* markerClass) {
    if (!target.valid || !markerClass || !*markerClass ||
        target.end <= target.start || target.end > out.size()) {
        return;
    }

    size_t searchPos = target.start;
    while (searchPos < target.end) {
        size_t markerPos = findNoCase(out, "<span", searchPos);
        if (markerPos == std::string::npos || markerPos >= target.end) break;

        size_t tagEnd = std::string::npos;
        std::string tagName;
        bool isClosing = false;
        bool isSelfClosing = false;
        if (!parseTag(out, markerPos, tagEnd, tagName, isClosing, isSelfClosing) ||
            isClosing || tagName != "span") {
            searchPos = markerPos + 5;
            continue;
        }

        const std::string openTag = out.substr(markerPos, tagEnd - markerPos + 1);
        if (!containsNoCase(openTag, "verdad-inline-marker") ||
            !containsNoCase(openTag, markerClass)) {
            searchPos = tagEnd + 1;
            continue;
        }

        size_t markerEnd = std::string::npos;
        if (!findGeneratedMarkerSpanEnd(out, markerPos, target.end, markerEnd)) {
            searchPos = tagEnd + 1;
            continue;
        }

        const size_t eraseLen = markerEnd - markerPos;
        out.erase(markerPos, eraseLen);
        target.end -= eraseLen;
        searchPos = markerPos;
    }
}

bool refreshStrongsMarkerOnTarget(std::string& out, OutputTarget& target) {
    HoverMeta meta = extractMetaFromTarget(out, target);
    if (meta.strong.empty()) return false;

    removeGeneratedMarkerSpansFromTarget(out, target, "strongs-marker");
    const std::string markerHtml = buildStrongsMarkerHtml(meta);
    if (markerHtml.empty()) return false;
    return appendInlineMarkerToTarget(out, target, markerHtml);
}

bool mayContainMorphOrStrongsMarkup(const std::string& html) {
    return
        html.find("<small") != std::string::npos ||
        html.find("<SMALL") != std::string::npos ||
        html.find("passagestudy.jsp") != std::string::npos ||
        html.find("<w") != std::string::npos ||
        html.find("<W") != std::string::npos ||
        html.find("<ruby>") != std::string::npos ||
        html.find(kTransliterationOpenTag) != std::string::npos ||
        html.find("strongs:") != std::string::npos ||
        html.find("STRONGS:") != std::string::npos ||
        html.find("morph:") != std::string::npos ||
        html.find("MORPH:") != std::string::npos ||
        html.find("&lt;H") != std::string::npos ||
        html.find("&lt;G") != std::string::npos ||
        html.find("&lt;h") != std::string::npos ||
        html.find("&lt;g") != std::string::npos ||
        html.find("&lt;0") != std::string::npos ||
        html.find("&lt;1") != std::string::npos ||
        html.find("&lt;2") != std::string::npos ||
        html.find("&lt;3") != std::string::npos ||
        html.find("&lt;4") != std::string::npos ||
        html.find("&lt;5") != std::string::npos ||
        html.find("&lt;6") != std::string::npos ||
        html.find("&lt;7") != std::string::npos ||
        html.find("&lt;8") != std::string::npos ||
        html.find("&lt;9") != std::string::npos;
}

bool isParallelInlineTag(const std::string& tagName) {
    return
        tagName == "a" ||
        tagName == "span" ||
        tagName == "sup" ||
        tagName == "sub" ||
        tagName == "i" ||
        tagName == "b" ||
        tagName == "em" ||
        tagName == "strong" ||
        tagName == "small" ||
        tagName == "u" ||
        tagName == "font" ||
        tagName == "mark";
}

enum class ParallelInlineTag : unsigned char {
    unknown = 0,
    a,
    span,
    sup,
    sub,
    i,
    b,
    em,
    strong,
    small,
    u,
    font,
    mark,
};

bool equalsAsciiNoCase(std::string_view lhs, const char* rhs) {
    if (!rhs) return lhs.empty();

    size_t i = 0;
    for (; i < lhs.size() && rhs[i]; ++i) {
        if (!equalsNoCase(lhs[i], rhs[i])) return false;
    }
    return i == lhs.size() && rhs[i] == '\0';
}

ParallelInlineTag classifyParallelInlineTag(std::string_view tagName) {
    if (equalsAsciiNoCase(tagName, "a")) return ParallelInlineTag::a;
    if (equalsAsciiNoCase(tagName, "span")) return ParallelInlineTag::span;
    if (equalsAsciiNoCase(tagName, "sup")) return ParallelInlineTag::sup;
    if (equalsAsciiNoCase(tagName, "sub")) return ParallelInlineTag::sub;
    if (equalsAsciiNoCase(tagName, "i")) return ParallelInlineTag::i;
    if (equalsAsciiNoCase(tagName, "b")) return ParallelInlineTag::b;
    if (equalsAsciiNoCase(tagName, "em")) return ParallelInlineTag::em;
    if (equalsAsciiNoCase(tagName, "strong")) return ParallelInlineTag::strong;
    if (equalsAsciiNoCase(tagName, "small")) return ParallelInlineTag::small;
    if (equalsAsciiNoCase(tagName, "u")) return ParallelInlineTag::u;
    if (equalsAsciiNoCase(tagName, "font")) return ParallelInlineTag::font;
    if (equalsAsciiNoCase(tagName, "mark")) return ParallelInlineTag::mark;
    return ParallelInlineTag::unknown;
}

bool isParallelSpacerTag(std::string_view tagName) {
    return
        equalsAsciiNoCase(tagName, "div") ||
        equalsAsciiNoCase(tagName, "p") ||
        equalsAsciiNoCase(tagName, "li") ||
        equalsAsciiNoCase(tagName, "tr") ||
        equalsAsciiNoCase(tagName, "table") ||
        equalsAsciiNoCase(tagName, "tbody") ||
        equalsAsciiNoCase(tagName, "thead") ||
        equalsAsciiNoCase(tagName, "tfoot") ||
        equalsAsciiNoCase(tagName, "td") ||
        equalsAsciiNoCase(tagName, "th") ||
        equalsAsciiNoCase(tagName, "ul") ||
        equalsAsciiNoCase(tagName, "ol") ||
        equalsAsciiNoCase(tagName, "h1") ||
        equalsAsciiNoCase(tagName, "h2") ||
        equalsAsciiNoCase(tagName, "h3") ||
        equalsAsciiNoCase(tagName, "h4") ||
        equalsAsciiNoCase(tagName, "h5") ||
        equalsAsciiNoCase(tagName, "h6");
}

bool isParallelBrTag(std::string_view tagName) {
    return equalsAsciiNoCase(tagName, "br");
}

bool parseTagView(std::string_view html,
                  size_t tagStart,
                  size_t& tagEnd,
                  std::string_view& tagName,
                  bool& isClosing,
                  bool& isSelfClosing) {
    if (tagStart >= html.size() || html[tagStart] != '<') return false;

    bool inQuote = false;
    char quote = 0;
    tagEnd = std::string::npos;
    for (size_t i = tagStart + 1; i < html.size(); ++i) {
        const char c = html[i];
        if (inQuote) {
            if (c == quote) inQuote = false;
            continue;
        }
        if (c == '"' || c == '\'') {
            inQuote = true;
            quote = c;
            continue;
        }
        if (c == '>') {
            tagEnd = i;
            break;
        }
    }
    if (tagEnd == std::string::npos) return false;

    size_t i = tagStart + 1;
    while (i < tagEnd && std::isspace(static_cast<unsigned char>(html[i]))) ++i;

    isClosing = false;
    if (i < tagEnd && html[i] == '/') {
        isClosing = true;
        ++i;
        while (i < tagEnd && std::isspace(static_cast<unsigned char>(html[i]))) ++i;
    }

    const size_t nameStart = i;
    while (i < tagEnd) {
        unsigned char c = static_cast<unsigned char>(html[i]);
        if (std::isalnum(c) || c == '_' || c == '-' || c == ':') {
            ++i;
            continue;
        }
        break;
    }
    if (i == nameStart) return false;

    tagName = html.substr(nameStart, i - nameStart);

    isSelfClosing = false;
    if (tagEnd > tagStart + 1) {
        size_t back = tagEnd;
        while (back > tagStart + 1 &&
               std::isspace(static_cast<unsigned char>(html[back - 1]))) {
            --back;
        }
        if (back > tagStart + 1 && html[back - 1] == '/') isSelfClosing = true;
    }

    return true;
}

bool hasOpenTag(const std::vector<ParallelInlineTag>& openTags,
                ParallelInlineTag tag) {
    for (auto it = openTags.rbegin(); it != openTags.rend(); ++it) {
        if (*it == tag) return true;
    }
    return false;
}

void eraseLastOpenTag(std::vector<ParallelInlineTag>& openTags,
                      ParallelInlineTag tag) {
    for (auto it = openTags.rbegin(); it != openTags.rend(); ++it) {
        if (*it == tag) {
            openTags.erase(std::next(it).base());
            return;
        }
    }
}

void eraseLastOpenTag(std::vector<std::string>& openTags,
                      const std::string& tagName) {
    for (auto it = openTags.rbegin(); it != openTags.rend(); ++it) {
        if (*it == tagName) {
            openTags.erase(std::next(it).base());
            return;
        }
    }
}

void appendParallelClosingTag(std::string& out, ParallelInlineTag tag) {
    switch (tag) {
    case ParallelInlineTag::a: out += "</a>"; break;
    case ParallelInlineTag::span: out += "</span>"; break;
    case ParallelInlineTag::sup: out += "</sup>"; break;
    case ParallelInlineTag::sub: out += "</sub>"; break;
    case ParallelInlineTag::i: out += "</i>"; break;
    case ParallelInlineTag::b: out += "</b>"; break;
    case ParallelInlineTag::em: out += "</em>"; break;
    case ParallelInlineTag::strong: out += "</strong>"; break;
    case ParallelInlineTag::small: out += "</small>"; break;
    case ParallelInlineTag::u: out += "</u>"; break;
    case ParallelInlineTag::font: out += "</font>"; break;
    case ParallelInlineTag::mark: out += "</mark>"; break;
    case ParallelInlineTag::unknown: break;
    }
}

void appendSanitizedParallelVerseHtml(std::string& out,
                                      const std::string& html) {
    if (html.empty()) return;
    if (html.find('<') == std::string::npos) {
        out += html;
        return;
    }

    std::string_view htmlView(html);
    out.reserve(out.size() + html.size() + 16);
    std::vector<ParallelInlineTag> openTags;
    openTags.reserve(8);
    bool prevPlainSpace = false;

    auto appendPlainChar = [&](char ch) {
        if (ch == ' ') {
            if (prevPlainSpace) return;
            prevPlainSpace = true;
        } else {
            prevPlainSpace = false;
        }
        out.push_back(ch);
    };

    auto appendTagRange = [&](const char* text, size_t len) {
        out.append(text, len);
        prevPlainSpace = false;
    };

    size_t pos = 0;
    while (pos < htmlView.size()) {
        if (htmlView[pos] != '<') {
            appendPlainChar(htmlView[pos]);
            ++pos;
            continue;
        }

        size_t tagEnd = std::string::npos;
        std::string_view tagName;
        bool isClosing = false;
        bool isSelfClosing = false;
        if (!parseTagView(htmlView, pos, tagEnd, tagName, isClosing, isSelfClosing)) {
            out.push_back(htmlView[pos]);
            ++pos;
            continue;
        }

        if (isParallelBrTag(tagName)) {
            out += "<br/>";
            prevPlainSpace = false;
            pos = tagEnd + 1;
            continue;
        }

        const ParallelInlineTag inlineTag = classifyParallelInlineTag(tagName);
        if (inlineTag != ParallelInlineTag::unknown) {
            if (isClosing) {
                if (hasOpenTag(openTags, inlineTag)) {
                    appendTagRange(html.data() + pos, tagEnd - pos + 1);
                    eraseLastOpenTag(openTags, inlineTag);
                }
            } else {
                appendTagRange(html.data() + pos, tagEnd - pos + 1);
                if (!isSelfClosing) {
                    openTags.push_back(inlineTag);
                }
            }
            pos = tagEnd + 1;
            continue;
        }

        if (isParallelSpacerTag(tagName)) {
            if (!prevPlainSpace && !out.empty()) {
                out.push_back(' ');
                prevPlainSpace = true;
            }
        }

        pos = tagEnd + 1;
    }

    while (!openTags.empty()) {
        appendParallelClosingTag(out, openTags.back());
        prevPlainSpace = false;
        openTags.pop_back();
    }
}

std::string closeDanglingInlineTags(std::string html) {
    if (html.empty()) return html;

    std::vector<std::string> openTags;
    size_t pos = 0;
    while (pos < html.size()) {
        if (html[pos] != '<') {
            ++pos;
            continue;
        }

        size_t tagEnd = std::string::npos;
        std::string tagName;
        bool isClosing = false;
        bool isSelfClosing = false;
        if (!parseTag(html, pos, tagEnd, tagName, isClosing, isSelfClosing)) {
            ++pos;
            continue;
        }

        if (isParallelInlineTag(tagName)) {
            if (isClosing) {
                eraseLastOpenTag(openTags, tagName);
            } else if (!isSelfClosing) {
                openTags.push_back(tagName);
            }
        }

        pos = tagEnd + 1;
    }

    if (openTags.empty()) return html;

    while (!openTags.empty()) {
        html += "</";
        html += openTags.back();
        html += ">";
        openTags.pop_back();
    }
    return html;
}

/// Make an entry close exactly the <div>s it opens. SWORD gives a block that runs
/// on into the next entry as a lone start or end tag, and a section as its end
/// tag only. Such an end tag would close the block Verdad puts around the entry,
/// and the text after it would lose its styles.
std::string balanceDivs(std::string html) {
    std::string out;
    size_t copied = 0;
    int depth = 0;
    for (size_t pos = html.find('<'); pos != std::string::npos;
         pos = html.find('<', pos + 1)) {
        size_t tagEnd = std::string::npos;
        std::string tagName;
        bool isClosing = false;
        bool isSelfClosing = false;
        if (!parseTag(html, pos, tagEnd, tagName, isClosing, isSelfClosing)) continue;
        if (tagName == "div") {
            if (!isClosing) {
                ++depth;
            } else if (depth > 0) {
                --depth;
            } else {
                out.append(html, copied, pos - copied);
                copied = tagEnd + 1;
            }
        }
        pos = tagEnd;
    }
    if (copied == 0 && depth == 0) return html;

    out.append(html, copied, std::string::npos);
    while (depth-- > 0) out += "</div>";
    return out;
}

bool looksLikeHtmlMarkup(const std::string& text) {
    static const std::regex tagRe(
        R"(<\s*/?\s*(?:p|div|br|hr|ul|ol|li|strong|b|em|i|small|span|a)\b)",
        std::regex::icase);
    return std::regex_search(text, tagRe);
}

std::string plainTextToHtml(const std::string& text) {
    std::string trimmed = trimCopy(text);
    if (trimmed.empty()) return "";

    std::ostringstream html;
    std::istringstream input(text);
    std::string line;
    bool inParagraph = false;
    bool firstLineInParagraph = true;

    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();

        if (trimCopy(line).empty()) {
            if (inParagraph) {
                html << "</p>\n";
                inParagraph = false;
            }
            firstLineInParagraph = true;
            continue;
        }

        if (!inParagraph) {
            html << "<p>";
            inParagraph = true;
            firstLineInParagraph = true;
        }

        if (!firstLineInParagraph) html << "<br/>";
        html << htmlEscapeAttr(line);
        firstLineInParagraph = false;
    }

    if (inParagraph) html << "</p>\n";
    return html.str();
}

namespace {

// Case-insensitive search for a tag pattern starting at pos.
// Returns position or std::string::npos.
size_t findTagCI(const std::string& s, const std::string& tagLower, size_t pos = 0) {
    for (; pos + tagLower.size() <= s.size(); ++pos) {
        bool match = true;
        for (size_t j = 0; j < tagLower.size() && match; ++j) {
            match = (std::tolower(static_cast<unsigned char>(s[pos + j])) ==
                     static_cast<unsigned char>(tagLower[j]));
        }
        if (match) return pos;
    }
    return std::string::npos;
}

size_t skipWhitespace(const std::string& input, size_t pos) {
    while (pos < input.size() &&
           std::isspace(static_cast<unsigned char>(input[pos]))) {
        ++pos;
    }
    return pos;
}

// Replace self-closing <p /> and empty <p></p> tags with gap div
std::string replaceSelfClosingAndEmptyParagraphs(const std::string& input) {
    static const std::string gap = "<div class=\"commentary-gap\">&nbsp;</div>";
    if (input.empty()) return input;

    std::string result;
    result.reserve(input.size());
    size_t i = 0;
    while (i < input.size()) {
        if (input[i] != '<') {
            result.push_back(input[i]);
            ++i;
            continue;
        }

        size_t tagEnd = std::string::npos;
        std::string tagName;
        bool isClosing = false;
        bool isSelfClosing = false;
        if (!parseTag(input, i, tagEnd, tagName, isClosing, isSelfClosing) ||
            isClosing || tagName != "p") {
            result.push_back(input[i]);
            ++i;
            continue;
        }

        if (isSelfClosing) {
            result += gap;
            i = tagEnd + 1;
            continue;
        }

        size_t next = skipWhitespace(input, tagEnd + 1);
        if (next < input.size() && input[next] == '<') {
            size_t closeEnd = std::string::npos;
            std::string closeName;
            bool closeIsClosing = false;
            bool closeIsSelfClosing = false;
            if (parseTag(input, next, closeEnd, closeName, closeIsClosing, closeIsSelfClosing) &&
                closeIsClosing && closeName == "p") {
                result += gap;
                i = closeEnd + 1;
                continue;
            }
        }

        result.append(input, i, tagEnd + 1 - i);
        i = tagEnd + 1;
    }
    return result;
}

// Collapse runs of 2+ <br> tags into a single gap div
std::string collapseMultipleBreaks(const std::string& input) {
    static const std::string gap = "<div class=\"commentary-gap\">&nbsp;</div>";
    if (input.empty()) return input;

    std::string result;
    result.reserve(input.size());
    size_t i = 0;
    while (i < input.size()) {
        if (input[i] != '<') {
            result.push_back(input[i]);
            ++i;
            continue;
        }

        size_t tagEnd = std::string::npos;
        std::string tagName;
        bool isClosing = false;
        bool isSelfClosing = false;
        if (!parseTag(input, i, tagEnd, tagName, isClosing, isSelfClosing) ||
            isClosing || tagName != "br") {
            result.push_back(input[i]);
            ++i;
            continue;
        }

        int brCount = 0;
        size_t pos = i;
        size_t sequenceEnd = i;
        while (pos < input.size()) {
            if (input[pos] != '<') {
                size_t next = skipWhitespace(input, pos);
                if (next == pos) break;
                pos = next;
                sequenceEnd = pos;
                continue;
            }

            size_t close = std::string::npos;
            std::string closeName;
            bool closeIsClosing = false;
            bool closeIsSelfClosing = false;
            if (!parseTag(input, pos, close, closeName, closeIsClosing, closeIsSelfClosing) ||
                closeIsClosing || closeName != "br") {
                break;
            }
            ++brCount;
            pos = close + 1;
            sequenceEnd = pos;
        }

        if (brCount >= 2) {
            result += gap;
        } else {
            result.append(input, i, tagEnd + 1 - i);
        }
        i = sequenceEnd;
    }
    return result;
}

// Collapse repeated gap divs into one
std::string collapseRepeatedGaps(const std::string& input) {
    static const std::string gapTag = "<div class=\"commentary-gap\">&nbsp;</div>";
    if (input.empty()) return input;

    std::string result;
    result.reserve(input.size());
    size_t i = 0;
    while (i < input.size()) {
        if (input.compare(i, gapTag.size(), gapTag) != 0) {
            result.push_back(input[i]);
            ++i;
            continue;
        }

        result += gapTag;
        i += gapTag.size();
        while (true) {
            size_t next = skipWhitespace(input, i);
            if (input.compare(next, gapTag.size(), gapTag) == 0) {
                i = next + gapTag.size();
            } else {
                break;
            }
        }
    }
    return result;
}

} // anonymous namespace

std::string normalizeCommentaryMarkup(std::string text) {
    if (!containsNonWhitespace(text)) return text;
    if (findTagCI(text, "<p") == std::string::npos &&
        findTagCI(text, "<br") == std::string::npos) {
        return text;
    }

    text = replaceSelfClosingAndEmptyParagraphs(text);
    text = collapseMultipleBreaks(text);
    text = collapseRepeatedGaps(text);
    return text;
}

std::string commentaryEntryHtml(sword::SWModule* mod,
                                CommentaryBuildPerf* perfStats = nullptr) {
    if (!mod) {
        return "";
    }

    std::string raw;
    if (mod->isWritable()) {
        const char* rawEntry = mod->getRawEntry();
        raw = rawEntry ? rawEntry : "";
        if (looksLikeHtmlMarkup(raw)) {
            perf::StepTimer step;
            raw = normalizeCommentaryMarkup(std::move(raw));
            if (perfStats) perfStats->normalizeMs += step.elapsedMs();
            step.reset();
            raw = balanceDivs(closeDanglingInlineTags(std::move(raw)));
            if (perfStats) {
                perfStats->closeTagsMs += step.elapsedMs();
            }
            return raw;
        }
    }

    perf::StepTimer step;
    std::string rendered = std::string(mod->renderText().c_str());
    if (perfStats) perfStats->renderTextMs += step.elapsedMs();
    if (containsNonWhitespace(rendered)) {
        step.reset();
        rendered = normalizeCommentaryMarkup(std::move(rendered));
        if (perfStats) perfStats->normalizeMs += step.elapsedMs();
        step.reset();
        rendered = balanceDivs(closeDanglingInlineTags(std::move(rendered)));
        if (perfStats) {
            perfStats->closeTagsMs += step.elapsedMs();
        }
        return rendered;
    }
    if (containsNonWhitespace(raw)) {
        step.reset();
        std::string plain = plainTextToHtml(raw);
        if (perfStats) {
            perfStats->plainTextMs += step.elapsedMs();
        }
        return plain;
    }
    return "";
}

} // namespace

SwordManager::SwordManager() = default;
SwordManager::~SwordManager() = default;

void SwordManager::setImportedModuleManager(
        const ImportedModuleManager* importedModuleMgr) {
    std::lock_guard<std::mutex> lock(mutex_);
    importedModuleMgr_ = importedModuleMgr;
}

void SwordManager::clearRenderCachesLocked() {
    postProcessCache_.clear();
    postProcessLru_.clear();
    verseHtmlCache_.clear();
    verseHtmlLru_.clear();
    commentaryVerseHtmlCache_.clear();
    commentaryVerseHtmlLru_.clear();
    preparedChapterCache_.clear();
    preparedChapterLru_.clear();
}

void SwordManager::clearRenderCaches() {
    std::lock_guard<std::mutex> lock(mutex_);
    clearRenderCachesLocked();
}

bool SwordManager::tryGetVerseHtmlCacheLocked(const std::string& key,
                                              std::string& valueOut) const {
    auto it = verseHtmlCache_.find(key);
    if (it == verseHtmlCache_.end()) return false;

    verseHtmlLru_.splice(verseHtmlLru_.begin(), verseHtmlLru_, it->second.lruIt);
    valueOut = it->second.value;
    return true;
}

void SwordManager::storeVerseHtmlCacheLocked(const std::string& key,
                                             const std::string& value) const {
    auto it = verseHtmlCache_.find(key);
    if (it != verseHtmlCache_.end()) {
        it->second.value = value;
        verseHtmlLru_.splice(verseHtmlLru_.begin(), verseHtmlLru_, it->second.lruIt);
        return;
    }

    verseHtmlLru_.push_front(key);
    verseHtmlCache_.emplace(key, VerseHtmlCacheEntry{value, verseHtmlLru_.begin()});

    if (verseHtmlCache_.size() > kVerseHtmlCacheLimit) {
        const std::string& evictKey = verseHtmlLru_.back();
        verseHtmlCache_.erase(evictKey);
        verseHtmlLru_.pop_back();
    }
}

bool SwordManager::tryGetPreparedChapterCacheLocked(
    const std::string& key,
    std::shared_ptr<const PreparedChapter>& valueOut) const {
    auto it = preparedChapterCache_.find(key);
    if (it == preparedChapterCache_.end()) return false;

    preparedChapterLru_.splice(preparedChapterLru_.begin(),
                               preparedChapterLru_,
                               it->second.lruIt);
    valueOut = it->second.value;
    return true;
}

void SwordManager::storePreparedChapterCacheLocked(
    const std::string& key,
    std::shared_ptr<const PreparedChapter> value) const {
    auto it = preparedChapterCache_.find(key);
    if (it != preparedChapterCache_.end()) {
        it->second.value = std::move(value);
        preparedChapterLru_.splice(preparedChapterLru_.begin(),
                                   preparedChapterLru_,
                                   it->second.lruIt);
        return;
    }

    preparedChapterLru_.push_front(key);
    preparedChapterCache_.emplace(key,
                                  PreparedChapterCacheEntry{
                                      std::move(value),
                                      preparedChapterLru_.begin(),
                                  });

    if (preparedChapterCache_.size() > kPreparedChapterCacheLimit) {
        const std::string& evictKey = preparedChapterLru_.back();
        preparedChapterCache_.erase(evictKey);
        preparedChapterLru_.pop_back();
    }
}

std::string SwordManager::getOrRenderVerseHtmlLocked(sword::SWModule* mod,
                                                     const std::string& moduleName,
                                                     const std::string& verseRef) const {
    if (!mod) return "";

    const std::string cacheKey = moduleName + "|" + verseRef;
    std::string verseText;
    if (tryGetVerseHtmlCacheLocked(cacheKey, verseText)) {
        return verseText;
    }

    mod->setKey(verseRef.c_str());
    if (mod->popError()) return "";

    verseText = std::string(mod->renderText().c_str());
    if (verseText.empty()) return "";

    verseText = postProcessHtml(verseText);
    verseText = applyMultiWordEntryAttrsToRenderedHtml(verseText, mod);
    verseText = wrapWordWrapperTextForMarkerLayout(verseText);
    storeVerseHtmlCacheLocked(cacheKey, verseText);
    return verseText;
}

std::string SwordManager::renderPreverseHeadingHtmlLocked(
    sword::SWModule* mod,
    const std::vector<std::string>& rawHeadings) const {
    if (!mod || rawHeadings.empty()) return "";

    std::string html;
    for (const auto& rawHeading : rawHeadings) {
        std::string rendered = std::string(mod->renderText(rawHeading.c_str()).c_str());
        if (rendered.empty()) continue;

        rendered = postProcessHtml(rendered);
        html += rendered;
        if (!html.empty() && html.back() != '\n') {
            html += '\n';
        }
    }

    return html;
}

std::shared_ptr<const SwordManager::PreparedChapter>
SwordManager::prepareChapterTextLocked(sword::SWModule* mod,
                                       const std::string& moduleName,
                                       const std::string& book,
                                       int chapter) const {
    if (!mod) return {};

    const std::string cacheKey = chapterRenderCacheKey(moduleName, book, chapter);
    std::shared_ptr<const PreparedChapter> cached;
    if (tryGetPreparedChapterCacheLocked(cacheKey, cached)) {
        return cached;
    }

    sword::VerseKey* vk = verseKeyForModule(mod);
    if (!vk) return {};

    auto prepared = std::make_shared<PreparedChapter>();
    prepared->moduleName = moduleName;
    prepared->book = book;
    prepared->chapter = chapter;

    const std::string ref = book + " " + std::to_string(chapter) + ":1";
    vk->setText(ref.c_str());

    prepared->chapterHeadingHtml = renderedChapterHeadingLocked(mod, book, chapter);
    vk->setText(ref.c_str());

    const char currentTestament = vk->getTestament();
    const char currentBook = vk->getBook();
    const int currentChapter = vk->getChapter();
    while (!mod->popError() &&
           sameBookChapter(vk, currentTestament, currentBook, currentChapter)) {
        const int verse = vk->getVerse();
        const std::string verseRef = book + " " + std::to_string(chapter) +
                                     ":" + std::to_string(verse);
        const std::string verseCacheKey = moduleName + "|" + verseRef;
        std::string verseText;
        std::vector<std::string> rawPreverseHeadings;
        if (!tryGetVerseHtmlCacheLocked(verseCacheKey, verseText)) {
            verseText = std::string(mod->renderText().c_str());
            rawPreverseHeadings = collectPreverseHeadingMarkup(mod);
            if (!verseText.empty()) {
                verseText = postProcessHtml(verseText);
                verseText = applyMultiWordEntryAttrsToRenderedHtml(verseText, mod);
                verseText = wrapWordWrapperTextForMarkerLayout(verseText);
                storeVerseHtmlCacheLocked(verseCacheKey, verseText);
            }
        } else {
            mod->renderText(nullptr, -1, false);
            rawPreverseHeadings = collectPreverseHeadingMarkup(mod);
        }

        std::string preverseHeadingHtml =
            renderPreverseHeadingHtmlLocked(mod, rawPreverseHeadings);
        if (!verseText.empty() || !preverseHeadingHtml.empty()) {
            prepared->verses.push_back(PreparedChapterVerse{
                verse,
                verseStartsParagraphBoundary(verseText),
                std::move(preverseHeadingHtml),
            });
        }

        (*mod)++;
    }

    storePreparedChapterCacheLocked(cacheKey, prepared);
    return prepared;
}

std::string SwordManager::renderPreparedChapterTextLocked(
    const PreparedChapter& prepared,
    bool paragraphMode,
    int selectedVerse,
    const VerseDecorationCallback& verseDecorator) const {
    sword::SWModule* mod = getModule(prepared.moduleName);
    if (!mod) {
        return moduleNotFound(prepared.moduleName);
    }

    const char* verseTag = paragraphMode ? "span" : "div";
    std::string html;
    html.reserve(prepared.chapterHeadingHtml.size() +
                 prepared.verses.size() * 96 + 128);
    html += "<div class=\"chapter";
    html += directionClass(mod);
    html += "\">\n";

    if (prepared.chapterHeadingHtml.empty()) {
        html += plainChapterHeading(prepared.chapter);
    } else {
        html += prepared.chapterHeadingHtml;
    }

    for (const auto& verseInfo : prepared.verses) {
        if (paragraphMode && verseInfo.verse > 1 &&
            verseInfo.startsParagraph &&
            verseInfo.preverseHeadingHtml.empty()) {
            html += "<br><br>\n";
        }

        if (!verseInfo.preverseHeadingHtml.empty()) {
            html += verseInfo.preverseHeadingHtml;
        }

        std::string verseClass = "verse";
        if (selectedVerse > 0 && verseInfo.verse == selectedVerse) {
            verseClass += " verse-selected";
        }

        html += "<";
        html += verseTag;
        html += " class=\"";
        html += verseClass;
        html += "\" id=\"v";
        appendInt(html, verseInfo.verse);
        html += "\">";
        html += "<a class=\"versenum-link\" href=\"verse:";
        appendInt(html, verseInfo.verse);
        html += "\"><sup class=\"versenum\">";
        appendInt(html, verseInfo.verse);
        html += "</sup></a> ";

        const std::string verseRef = prepared.book + " " +
                                     std::to_string(prepared.chapter) + ":" +
                                     std::to_string(verseInfo.verse);
        html += getOrRenderVerseHtmlLocked(mod, prepared.moduleName, verseRef);
        if (verseDecorator) {
            html += verseDecorator(verseRef);
        }

        html += "</";
        html += verseTag;
        html += ">\n";
    }

    html += "</div>\n";
    return html;
}

bool SwordManager::initialize() {
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        mgr_.reset();
        bundledSysConfig_.reset();
        clearRenderCachesLocked();
        dictionaryKeyCache_.clear();

        // Create SWORD manager with XHTML markup filter
        auto* filterMgr = new BibleFilterMgr();
        const std::string bundlePath = bundledSwordDataPath();
        if (!bundlePath.empty()) {
            bundledSysConfig_ = std::make_unique<sword::SWConfig>();
            bundledSysConfig_->setValue("Install", "DataPath", bundlePath.c_str());

            auto& install = bundledSysConfig_->getSection("Install");
#if defined(__APPLE__)
            if (bundlePath != "/usr/local/share/sword") {
                install.insert({sword::SWBuf("AugmentPath"),
                                sword::SWBuf("/usr/local/share/sword")});
            }
            if (bundlePath != "/opt/homebrew/share/sword") {
                install.insert({sword::SWBuf("AugmentPath"),
                                sword::SWBuf("/opt/homebrew/share/sword")});
            }
#elif !defined(_WIN32)
            if (bundlePath != "/usr/share/sword") {
                install.insert({sword::SWBuf("AugmentPath"),
                                sword::SWBuf("/usr/share/sword")});
            }
            if (bundlePath != "/usr/local/share/sword") {
                install.insert({sword::SWBuf("AugmentPath"),
                                sword::SWBuf("/usr/local/share/sword")});
            }
#endif

            mgr_ = std::make_unique<sword::SWMgr>(
                nullptr, bundledSysConfig_.get(), true, filterMgr);
        } else {
            mgr_ = std::make_unique<sword::SWMgr>(filterMgr);
        }

        if (!mgr_) {
            return false;
        }

        for (const auto& path : allUserSwordDataPaths()) {
            mgr_->augmentModules(path.c_str());
        }

        // Enable global options for the markers that can be shown with the words
        mgr_->setGlobalOption("Strong's Numbers", "On");
        mgr_->setGlobalOption("Morphological Tags", "On");
        mgr_->setGlobalOption("Lemmas", "On");
        mgr_->setGlobalOption("Glosses", "On");
        mgr_->setGlobalOption("Transliterated Forms", "On");
        mgr_->setGlobalOption("Headings", "On");
        mgr_->setGlobalOption("Footnotes", "On");
        mgr_->setGlobalOption("Cross-references", "On");
        mgr_->setGlobalOption("Words of Christ in Red", "On");

        return true;
    } catch (...) {
        return false;
    }
}

void SwordManager::visitSwordModules(
    const std::function<void(const std::string& name,
                             const std::function<const char*(const char* key)>& value)>&
        visit) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!mgr_) return;
    for (const auto& entry : mgr_->Modules) {
        const sword::SWModule* module = entry.second;
        if (!module) continue;
        visit(entry.first.c_str(),
              [module](const char* key) { return module->getConfigEntry(key); });
    }
}

std::vector<ModuleInfo> SwordManager::getModules() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<ModuleInfo> modules;

    if (mgr_) {
        for (auto it = mgr_->Modules.begin(); it != mgr_->Modules.end(); ++it) {
            modules.push_back(buildModuleInfo(it->second));
        }
    }

    if (importedModuleMgr_) {
        auto importedModules = importedModuleMgr_->modules();
        modules.insert(modules.end(), importedModules.begin(), importedModules.end());
    }

    std::sort(modules.begin(), modules.end(),
              [](const ModuleInfo& a, const ModuleInfo& b) {
                  return a.name < b.name;
              });

    return modules;
}

std::vector<ModuleInfo> SwordManager::getModulesByType(const std::string& type) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<ModuleInfo> modules;

    if (!mgr_) return modules;

    for (auto it = mgr_->Modules.begin(); it != mgr_->Modules.end(); ++it) {
        sword::SWModule* mod = it->second;
        if (mod->getType() == type) {
            modules.push_back(buildModuleInfo(mod));
        }
    }

    std::sort(modules.begin(), modules.end(),
              [](const ModuleInfo& a, const ModuleInfo& b) {
                  return a.name < b.name;
              });

    return modules;
}

std::vector<ModuleInfo> SwordManager::getBibleModules() const {
    return getModulesByType("Biblical Texts");
}

std::vector<ModuleInfo> SwordManager::getCommentaryModules() const {
    return getModulesByType("Commentaries");
}

std::vector<ModuleInfo> SwordManager::getDictionaryModules() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<ModuleInfo> modules;

    if (!mgr_) return modules;

    for (auto it = mgr_->Modules.begin(); it != mgr_->Modules.end(); ++it) {
        sword::SWModule* mod = it->second;
        if (!mod || isDailyDevotionModule(mod)) continue;
        const char* typeRaw = mod->getType();
        if (typeRaw && std::string(typeRaw) == "Lexicons / Dictionaries") {
            modules.push_back(buildModuleInfo(mod));
        }
    }

    std::sort(modules.begin(), modules.end(),
              [](const ModuleInfo& a, const ModuleInfo& b) {
                  return a.name < b.name;
              });

    return modules;
}

std::vector<ModuleInfo> SwordManager::getDailyDevotionModules() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<ModuleInfo> modules;

    if (!mgr_) return modules;

    for (auto it = mgr_->Modules.begin(); it != mgr_->Modules.end(); ++it) {
        sword::SWModule* mod = it->second;
        if (!mod || !isDailyDevotionModule(mod) || isDailyReadingPlanModule(mod)) {
            continue;
        }
        modules.push_back(buildModuleInfo(mod));
    }

    std::sort(modules.begin(), modules.end(),
              [](const ModuleInfo& a, const ModuleInfo& b) {
                  return a.name < b.name;
              });

    return modules;
}

std::vector<ModuleInfo> SwordManager::getDailyReadingPlanModules() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<ModuleInfo> modules;

    if (!mgr_) return modules;

    for (auto it = mgr_->Modules.begin(); it != mgr_->Modules.end(); ++it) {
        sword::SWModule* mod = it->second;
        if (!mod || !isDailyReadingPlanModule(mod)) continue;
        modules.push_back(buildModuleInfo(mod));
    }

    std::sort(modules.begin(), modules.end(),
              [](const ModuleInfo& a, const ModuleInfo& b) {
                  return a.name < b.name;
              });

    return modules;
}

std::vector<ModuleInfo> SwordManager::getGeneralBookModules() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<ModuleInfo> modules;

    if (mgr_) {
        for (auto it = mgr_->Modules.begin(); it != mgr_->Modules.end(); ++it) {
            sword::SWModule* mod = it->second;
            if (!mod) continue;

            const char* typeRaw = mod->getType();
            std::string type = typeRaw ? typeRaw : "";
            std::string lower = toLowerAscii(type);
            bool isGeneralBook =
                lower == "genbook" ||
                containsNoCase(lower, "genbook") ||
                containsNoCase(lower, "general book") ||
                containsNoCase(lower, "generic book");
            if (isGeneralBook) {
                modules.push_back(buildModuleInfo(mod));
            }
        }
    }

    if (importedModuleMgr_) {
        auto importedModules = importedModuleMgr_->modules();
        modules.insert(modules.end(), importedModules.begin(), importedModules.end());
    }

    std::sort(modules.begin(), modules.end(),
              [](const ModuleInfo& a, const ModuleInfo& b) {
                  return a.name < b.name;
              });

    return modules;
}

std::vector<GeneralBookTocEntry> SwordManager::getGeneralBookToc(
    const std::string& moduleName) const {
    if (importedModuleMgr_ && importedModuleMgr_->hasModule(moduleName)) {
        return importedModuleMgr_->toc(moduleName);
    }

    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<GeneralBookTocEntry> toc;

    sword::SWModule* mod = getModule(moduleName);
    if (!mod) return toc;

    std::unique_ptr<sword::SWKey> key(mod->createKey());
    auto* treeKey = dynamic_cast<sword::TreeKey*>(key.get());
    if (!treeKey) return toc;

    treeKey->root();
    if (treeKey->hasChildren() && treeKey->firstChild()) {
        appendGeneralBookTocEntries(treeKey, 0, toc);
    }

    return toc;
}

std::string SwordManager::getVerseText(const std::string& moduleName,
                                        const std::string& key) {
    std::lock_guard<std::mutex> lock(mutex_);
    sword::SWModule* mod = getModule(moduleName);
    if (!mod) return moduleNotFound(moduleName);

    mod->setKey(key.c_str());
    std::string text = std::string(mod->renderText().c_str());
    std::vector<std::string> rawPreverseHeadings = collectPreverseHeadingMarkup(mod);

    if (text.empty() && rawPreverseHeadings.empty()) {
        return notice(tr("No text available for {place}", {{"place", referenceText(key)}}));
    }

    if (!text.empty()) {
        text = postProcessHtml(text);
        text = applyMultiWordEntryAttrsToRenderedHtml(text, mod);
        text = wrapWordWrapperTextForMarkerLayout(text);
    }

    std::string preverseHeadingHtml =
        renderPreverseHeadingHtmlLocked(mod, rawPreverseHeadings);

    VerseRef ref;
    try {
        ref = parseVerseRef(key);
    } catch (...) {
        ref = VerseRef{};
    }

    std::ostringstream html;
    html << "<div class=\"chapter" << directionClass(mod) << "\">\n";
    if (!preverseHeadingHtml.empty()) {
        html << preverseHeadingHtml;
    }
    if (ref.verse > 0) {
        html << "<div class=\"verse\" id=\"v" << ref.verse << "\">";
        html << "<a class=\"versenum-link\" href=\"verse:" << ref.verse << "\">"
             << "<sup class=\"versenum\">" << ref.verse << "</sup></a> ";
    } else {
        html << "<div class=\"verse\">";
    }
    html << text;
    html << "</div>\n</div>\n";

    return html.str();
}

std::string SwordManager::getVersePlainText(const std::string& moduleName,
                                            const std::string& key) {
    std::lock_guard<std::mutex> lock(mutex_);
    sword::SWModule* mod = getModule(moduleName);
    if (!mod || !mgr_) return "";

    mod->setKey(key.c_str());
    if (mod->popError()) return "";

    ScopedGlobalOptionOverride options(mgr_.get(), {
        {"Strong's Numbers", "Off"},
        {"Morphological Tags", "Off"},
        {"Lemmas", "Off"},
        {"Glosses", "Off"},
        {"Transliterated Forms", "Off"},
        {"Footnotes", "Off"},
        {"Cross-references", "Off"},
        {"Headings", "Off"},
    });

    return copySwordText(mod->stripText());
}

std::string SwordManager::getVerseInsertText(const std::string& moduleName,
                                             const std::string& key) {
    std::lock_guard<std::mutex> lock(mutex_);
    sword::SWModule* mod = getModule(moduleName);
    if (!mod || !mgr_) return "";

    mod->setKey(key.c_str());
    if (mod->popError()) return "";

    ScopedGlobalOptionOverride options(mgr_.get(), {
        {"Strong's Numbers", "Off"},
        {"Morphological Tags", "Off"},
        {"Lemmas", "Off"},
        {"Glosses", "Off"},
        {"Transliterated Forms", "Off"},
        {"Footnotes", "Off"},
        {"Cross-references", "Off"},
        {"Headings", "Off"},
    });

    std::string text = std::string(mod->renderText().c_str());
    if (text.empty()) return "";
    text = postProcessHtml(text);

    VerseRef ref;
    try {
        ref = parseVerseRef(key);
    } catch (...) {
        ref = VerseRef{};
    }

    std::ostringstream html;
    if (ref.verse > 0) {
        html << "<small><strong>" << ref.verse << "</strong></small> ";
    }
    html << text;
    return html.str();
}

std::string SwordManager::getChapterText(const std::string& moduleName,
                                          const std::string& book,
                                          int chapter,
                                          bool paragraphMode,
                                          int selectedVerse,
                                          VerseDecorationCallback verseDecorator) {
    perf::ScopeTimer timer("SwordManager::getChapterText");
    std::lock_guard<std::mutex> lock(mutex_);
    sword::SWModule* mod = getModule(moduleName);
    if (!mod) return moduleNotFound(moduleName);

    perf::StepTimer step;
    auto prepared = prepareChapterTextLocked(mod, moduleName, book, chapter);
    perf::logf("SwordManager::getChapterText prepare %s %s %d: %.3f ms",
               moduleName.c_str(), book.c_str(), chapter, step.elapsedMs());
    if (!prepared) return notice(tr("Cannot create verse key"));

    step.reset();
    std::string html = renderPreparedChapterTextLocked(*prepared,
                                                       paragraphMode,
                                                       selectedVerse,
                                                       verseDecorator);
    perf::logf("SwordManager::getChapterText renderPrepared %s %s %d: %.3f ms",
               moduleName.c_str(), book.c_str(), chapter, step.elapsedMs());
    return html;
}

std::shared_ptr<const SwordManager::PreparedChapter>
SwordManager::prepareChapterText(const std::string& moduleName,
                                 const std::string& book,
                                 int chapter) {
    perf::ScopeTimer timer("SwordManager::prepareChapterText");
    std::lock_guard<std::mutex> lock(mutex_);
    sword::SWModule* mod = getModule(moduleName);
    if (!mod) return {};
    return prepareChapterTextLocked(mod, moduleName, book, chapter);
}

std::string SwordManager::renderPreparedChapterText(
    const PreparedChapter& prepared,
    bool paragraphMode,
    int selectedVerse,
    VerseDecorationCallback verseDecorator) {
    perf::ScopeTimer timer("SwordManager::renderPreparedChapterText");
    std::lock_guard<std::mutex> lock(mutex_);
    return renderPreparedChapterTextLocked(prepared,
                                           paragraphMode,
                                           selectedVerse,
                                           verseDecorator);
}

std::string SwordManager::getParallelText(
    const std::vector<std::string>& moduleNames,
    const std::string& book, int chapter,
    bool paragraphMode,
    int selectedVerse,
    VerseDecorationCallback verseDecorator) {
    perf::ScopeTimer timer("SwordManager::getParallelText");

    (void)paragraphMode; // Parallel view uses column layout; mode not applicable
    if (moduleNames.empty()) return "";

    std::lock_guard<std::mutex> lock(mutex_);
    perf::StepTimer step;

    // Determine verse count from first valid module
    int verseCount = 0;
    for (const auto& modName : moduleNames) {
        sword::SWModule* mod = getModule(modName);
        if (mod) {
            sword::VerseKey* vk = dynamic_cast<sword::VerseKey*>(mod->getKey());
            if (!vk) {
                sword::VerseKey tempKey;
                mod->setKey(tempKey);
                vk = dynamic_cast<sword::VerseKey*>(mod->getKey());
            }
            if (vk) {
                std::string ref = book + " " + std::to_string(chapter) + ":1";
                vk->setText(ref.c_str());
                if (!mod->popError()) {
                    // O(1) count; avoids per-verse cursor walk every render.
                    verseCount = vk->getVerseMax();
                }
            }
            break;
        }
    }

    if (verseCount == 0) verseCount = 31; // fallback
    const double verseCountMs = step.elapsedMs();
    step.reset();

    // Column width split for inline-block parallel layout.
    int numCols = static_cast<int>(moduleNames.size());
    int colWidth = 100 / numCols;
    int lastColWidth = 100 - colWidth * (numCols - 1);

    std::string html;
    html.reserve(static_cast<size_t>(verseCount) * moduleNames.size() * 96 + 512);
    html += "<div class=\"parallel\">\n";

    std::string chapterHeadingHtml;
    for (const auto& modName : moduleNames) {
        sword::SWModule* mod = getModule(modName);
        if (!mod) continue;
        chapterHeadingHtml = renderedChapterHeadingLocked(mod, book, chapter);
        if (!chapterHeadingHtml.empty()) break;
    }
    if (chapterHeadingHtml.empty()) {
        html += plainChapterHeading(chapter);
    } else {
        html += chapterHeadingHtml;
    }
    const double headingMs = step.elapsedMs();
    step.reset();

    struct ParallelColumnInfo {
        std::string moduleName;
        std::string moduleAttr;
        std::string columnAttr;
        std::string outerOpen;
        std::string innerOpen;
        sword::SWModule* mod = nullptr;
    };

    std::vector<ParallelColumnInfo> columns;
    columns.reserve(moduleNames.size());
    for (size_t i = 0; i < moduleNames.size(); ++i) {
        const bool isLast = (i + 1 == moduleNames.size());
        const int width = isLast ? lastColWidth : colWidth;
        const char* colClass = isLast ? "parallel-col-last" : "parallel-col";
        const char* cellClass = isLast ? "parallel-cell-last" : "parallel-cell";

        ParallelColumnInfo info;
        info.moduleName = moduleNames[i];
        info.moduleAttr = htmlEscapeAttr(moduleNames[i]);
        appendInt(info.columnAttr, static_cast<int>(i));
        info.mod = getModule(moduleNames[i]);

        info.outerOpen.reserve(info.moduleAttr.size() * 2 + info.columnAttr.size() * 2 + 96);
        info.outerOpen += "<div class=\"";
        info.outerOpen += colClass;
        info.outerOpen += "\" data-module=\"";
        info.outerOpen += info.moduleAttr;
        info.outerOpen += "\" data-parallel-col=\"";
        info.outerOpen += info.columnAttr;
        info.outerOpen += "\" style=\"width: ";
        appendInt(info.outerOpen, width);
        info.outerOpen += "%;\">";

        info.innerOpen.reserve(32);
        info.innerOpen += "<div class=\"";
        info.innerOpen += cellClass;
        info.innerOpen += directionClass(info.mod);
        info.innerOpen += "\">";

        columns.push_back(std::move(info));
    }

    size_t cacheHits = 0;
    size_t cacheMisses = 0;
    size_t renderCalls = 0;
    size_t sanitizedVerses = 0;
    double renderTextMs = 0.0;
    double postProcessMs = 0.0;
    double sanitizeMs = 0.0;
    perf::StepTimer verseLoopTimer;

    // Verse rows
    for (int v = 1; v <= verseCount; ++v) {
        const std::string verseRef = book + " " + std::to_string(chapter)
                                     + ":" + std::to_string(v);
        std::string rowClasses = "parallel-row";
        if (selectedVerse > 0 && v == selectedVerse) {
            rowClasses += " verse-selected";
        }
        html += "<div class=\"";
        html += rowClasses;
        html += "\" id=\"v";
        appendInt(html, v);
        html += "\">\n";
        for (size_t i = 0; i < columns.size(); ++i) {
            const auto& column = columns[i];
            html += column.outerOpen;
            html += column.innerOpen;
            if (column.mod) {
                column.mod->setKey(verseRef.c_str());
                if (!column.mod->popError()) {
                    std::string cacheKey = column.moduleName + "|" + verseRef;
                    std::string verseText;
                    if (!tryGetVerseHtmlCacheLocked(cacheKey, verseText)) {
                        ++cacheMisses;
                        perf::StepTimer renderStep;
                        verseText = std::string(column.mod->renderText().c_str());
                        renderTextMs += renderStep.elapsedMs();
                        ++renderCalls;
                        if (!verseText.empty()) {
                            perf::StepTimer postProcessStep;
                            verseText = postProcessHtml(verseText);
                            verseText = applyMultiWordEntryAttrsToRenderedHtml(verseText,
                                                                               column.mod);
                            verseText = wrapWordWrapperTextForMarkerLayout(verseText);
                            postProcessMs += postProcessStep.elapsedMs();
                            storeVerseHtmlCacheLocked(cacheKey, verseText);
                        }
                    } else {
                        ++cacheHits;
                    }
                    perf::StepTimer sanitizeStep;
                    html += "<a class=\"versenum-link\" href=\"verse:";
                    appendInt(html, v);
                    html += "\"><sup class=\"versenum\">";
                    appendInt(html, v);
                    html += "</sup></a> ";
                    appendSanitizedParallelVerseHtml(html, verseText);
                    sanitizeMs += sanitizeStep.elapsedMs();
                    ++sanitizedVerses;
                }
            }
            if (i + 1 == columns.size() && verseDecorator) {
                html += verseDecorator(verseRef);
            }
            html += "</div></div>\n";
        }
        html += "</div>\n";
    }
    const double verseLoopMs = verseLoopTimer.elapsedMs();
    double otherMs = verseLoopMs - renderTextMs - postProcessMs - sanitizeMs;
    if (otherMs < 0.0) otherMs = 0.0;

    html += "</div>\n";

    if (perf::enabled()) {
        perf::logf(
            "SwordManager::getParallelText %s %d cols=%zu verses=%d cacheHits=%zu cacheMisses=%zu renderCalls=%zu sanitized=%zu verseCount=%.3f ms heading=%.3f ms verseLoop=%.3f ms renderText=%.3f ms postProcess=%.3f ms sanitize=%.3f ms other=%.3f ms html=%zu",
            book.c_str(),
            chapter,
            moduleNames.size(),
            verseCount,
            cacheHits,
            cacheMisses,
            renderCalls,
            sanitizedVerses,
            verseCountMs,
            headingMs,
            verseLoopMs,
            renderTextMs,
            postProcessMs,
            sanitizeMs,
            otherMs,
            html.size());
    }

    return html;
}

std::string SwordManager::getInterlinearText(
    const std::vector<std::string>& moduleNames,
    const std::string& book,
    int chapter,
    int selectedVerse,
    VerseDecorationCallback verseDecorator) {
    perf::ScopeTimer timer("SwordManager::getInterlinearText");
    if (moduleNames.empty()) return "";

    std::lock_guard<std::mutex> lock(mutex_);

    int verseCount = 0;
    for (const auto& moduleName : moduleNames) {
        sword::SWModule* mod = getModule(moduleName);
        if (!mod) continue;

        sword::VerseKey* key = verseKeyForModule(mod);
        if (!key) continue;

        const std::string ref = book + " " + std::to_string(chapter) + ":1";
        key->setText(ref.c_str());
        if (!mod->popError()) {
            verseCount = key->getVerseMax();
            break;
        }
    }
    if (verseCount <= 0) return "";

    std::string html;
    html.reserve(static_cast<size_t>(verseCount) * moduleNames.size() * 112 + 512);
    html += "<div class=\"interlinear\">\n";

    std::string chapterHeadingHtml;
    for (const auto& moduleName : moduleNames) {
        sword::SWModule* mod = getModule(moduleName);
        if (!mod) continue;
        chapterHeadingHtml = renderedChapterHeadingLocked(mod, book, chapter);
        if (!chapterHeadingHtml.empty()) break;
    }
    if (chapterHeadingHtml.empty()) {
        html += plainChapterHeading(chapter);
    } else {
        html += chapterHeadingHtml;
    }

    struct InterlinearModuleInfo {
        std::string name;
        std::string nameAttr;
        std::string columnAttr;
        sword::SWModule* module = nullptr;
    };

    std::vector<InterlinearModuleInfo> modules;
    modules.reserve(moduleNames.size());
    for (size_t i = 0; i < moduleNames.size(); ++i) {
        InterlinearModuleInfo info;
        info.name = moduleNames[i];
        info.nameAttr = htmlEscapeAttr(moduleNames[i]);
        appendInt(info.columnAttr, static_cast<int>(i));
        info.module = getModule(moduleNames[i]);
        modules.push_back(std::move(info));
    }

    for (int verse = 1; verse <= verseCount; ++verse) {
        const std::string verseRef = book + " " + std::to_string(chapter) +
                                     ":" + std::to_string(verse);
        html += "<div class=\"interlinear-verse";
        if (selectedVerse > 0 && verse == selectedVerse) {
            html += " verse-selected";
        }
        html += "\" id=\"v";
        appendInt(html, verse);
        html += "\">\n";

        for (size_t i = 0; i < modules.size(); ++i) {
            const auto& module = modules[i];
            html += "<div class=\"interlinear-line";
            if (i == 0) html += " interlinear-main";
            html += "\" data-module=\"";
            html += module.nameAttr;
            html += "\" data-parallel-col=\"";
            html += module.columnAttr;
            html += "\"><span class=\"interlinear-number-gutter\">";

            if (i == 0) {
                html += "<a class=\"versenum-link\" href=\"verse:";
                appendInt(html, verse);
                html += "\"><sup class=\"versenum\">";
                appendInt(html, verse);
                html += "</sup></a> ";
            }
            html += "</span>";

            html += "<span class=\"interlinear-module\">"
                    "<a class=\"interlinear-module-link\" href=\"interlinear-module:";
            html += module.columnAttr;
            html += "\" title=\"" + htmlEscapeAttr(tr("Choose a different Bible")) + "\">";
            html += module.nameAttr;
            html += "</a></span> <span class=\"interlinear-text";
            html += directionClass(module.module);
            html += "\">";

            std::string verseText = getOrRenderVerseHtmlLocked(
                module.module, module.name, verseRef);
            if (verseText.empty()) {
                html += "<i class=\"interlinear-missing\">" +
                        htmlEscapeAttr(tr("No text")) + "</i>";
            } else {
                appendSanitizedParallelVerseHtml(html, verseText);
            }
            if (i == 0 && verseDecorator) {
                html += verseDecorator(verseRef);
            }
            html += "</span></div>\n";
        }
        html += "</div>\n";
    }

    html += "</div>\n";
    return html;
}

std::string SwordManager::getCommentaryText(const std::string& moduleName,
                                             const std::string& key) {
    std::lock_guard<std::mutex> lock(mutex_);
    sword::SWModule* mod = getModule(moduleName);
    if (!mod) return moduleNotFound(moduleName);

    VerseRef ref;
    bool hasChapterContext = false;
    try {
        ref = parseVerseRef(key);
        hasChapterContext = !ref.book.empty() && ref.chapter > 0;
    } catch (...) {
        ref = VerseRef{};
    }

    CommentaryBuildPerf perfStats;
    auto finalizeHtml = [&](std::string html, double assembleMs) {
        logCommentaryBuildPerf(moduleName, key, html.size(), assembleMs, perfStats);
        return html;
    };

    if (!hasChapterContext) {
        mod->setKey(key.c_str());
        perf::StepTimer entryTimer;
        std::string text = commentaryEntryHtml(mod, &perfStats);
        perfStats.entryBuildMs += entryTimer.elapsedMs();
        perfStats.cacheMisses = 1;
        perfStats.verses = 1;

        if (text.empty()) {
            perfStats.emptyEntries = 1;
            return finalizeHtml(noCommentary(key), 0.0);
        }
        perfStats.entryBytes += text.size();

        perf::StepTimer assembleTimer;
        std::string html;
        html.reserve(text.size() + key.size() + 64);
        html += "<div class=\"commentary";
        html += directionClass(mod);
        html += "\">\n";
        html += "<h3>";
        html += referenceText(key);
        html += "</h3>\n";
        html += text;
        html += "</div>\n";
        return finalizeHtml(std::move(html), assembleTimer.elapsedMs());
    }

    sword::VerseKey* vk = dynamic_cast<sword::VerseKey*>(mod->getKey());
    if (!vk) {
        sword::VerseKey tempKey;
        mod->setKey(tempKey);
        vk = dynamic_cast<sword::VerseKey*>(mod->getKey());
    }
    if (!vk) {
        mod->setKey(key.c_str());
        perf::StepTimer entryTimer;
        std::string text = commentaryEntryHtml(mod, &perfStats);
        perfStats.entryBuildMs += entryTimer.elapsedMs();
        perfStats.cacheMisses = 1;
        perfStats.verses = 1;
        if (text.empty()) {
            perfStats.emptyEntries = 1;
            return finalizeHtml(noCommentary(key), 0.0);
        }
        perfStats.entryBytes += text.size();
        perf::StepTimer assembleTimer;
        std::string html;
        std::string escapedKey = htmlEscapeAttr(referenceText(key));
        html.reserve(text.size() + escapedKey.size() + 96);
        html += "<div class=\"commentary-heading\"><h3>";
        html += escapedKey;
        html += "</h3></div>\n";
        html += "<div class=\"commentary";
        html += directionClass(mod);
        html += "\">\n";
        html += text;
        html += "</div>\n";
        return finalizeHtml(std::move(html), assembleTimer.elapsedMs());
    }

    std::string startRef = ref.book + " " + std::to_string(ref.chapter) + ":1";
    vk->setText(startRef.c_str());
    if (mod->popError()) {
        return finalizeHtml(noCommentary(key), 0.0);
    }

    auto tryGetCommentaryVerseHtmlCache =
        [this](const std::string& cacheKey, std::string& valueOut) -> bool {
        auto it = commentaryVerseHtmlCache_.find(cacheKey);
        if (it == commentaryVerseHtmlCache_.end()) return false;

        commentaryVerseHtmlLru_.splice(commentaryVerseHtmlLru_.begin(),
                                       commentaryVerseHtmlLru_,
                                       it->second.lruIt);
        valueOut = it->second.value;
        return true;
    };

    auto storeCommentaryVerseHtmlCache =
        [this](const std::string& cacheKey, const std::string& value) {
        auto it = commentaryVerseHtmlCache_.find(cacheKey);
        if (it != commentaryVerseHtmlCache_.end()) {
            it->second.value = value;
            commentaryVerseHtmlLru_.splice(commentaryVerseHtmlLru_.begin(),
                                           commentaryVerseHtmlLru_,
                                           it->second.lruIt);
            return;
        }

        commentaryVerseHtmlLru_.push_front(cacheKey);
        commentaryVerseHtmlCache_.emplace(cacheKey, VerseHtmlCacheEntry{
            value, commentaryVerseHtmlLru_.begin()
        });

        if (commentaryVerseHtmlCache_.size() > kCommentaryVerseHtmlCacheLimit) {
            const std::string& evictKey = commentaryVerseHtmlLru_.back();
            commentaryVerseHtmlCache_.erase(evictKey);
            commentaryVerseHtmlLru_.pop_back();
        }
    };

    perf::StepTimer assembleTimer;
    const char testament = vk->getTestament();
    const char book = vk->getBook();
    const int chapter = vk->getChapter();
    std::string html;
    std::string escapedBook = htmlEscapeAttr(referenceText(ref.book));
    html.reserve(4096);
    html += "<div class=\"commentary-heading\"><h3>";
    html += escapedBook;
    html += " ";
    html += std::to_string(ref.chapter);
    html += "</h3></div>\n";
    html += "<div class=\"commentary\">\n";

    while (!mod->popError() && sameBookChapter(vk, testament, book, chapter)) {
        int verse = vk->getVerse();
        std::string verseRef =
            ref.book + " " + std::to_string(ref.chapter) + ":" + std::to_string(verse);
        std::string cacheKey = moduleName + "|" + verseRef;
        std::string verseText;
        if (tryGetCommentaryVerseHtmlCache(cacheKey, verseText)) {
            ++perfStats.cacheHits;
        } else {
            perf::StepTimer entryTimer;
            verseText = commentaryEntryHtml(mod, &perfStats);
            perfStats.entryBuildMs += entryTimer.elapsedMs();
            ++perfStats.cacheMisses;
            storeCommentaryVerseHtmlCache(cacheKey, verseText);
        }

        ++perfStats.verses;
        perfStats.entryBytes += verseText.size();
        bool hasVerseText = containsNonWhitespace(verseText);
        if (!hasVerseText) {
            ++perfStats.emptyEntries;
        }

        bool separated = verse > 1;
        html += "<div class=\"commentary-verse";
        if (separated) {
            html += " commentary-separated";
        }
        html += "\" id=\"v";
        html += std::to_string(verse);
        html += "\">";
        html += "<div class=\"commentary-gutter\"><a class=\"versenum-link\" href=\"bible-verse:";
        html += std::to_string(verse);
        html += "\"><span class=\"commentary-versenum\" id=\"cv";
        html += std::to_string(verse);
        html += "\">";
        html += std::to_string(verse);
        html += "</span></a></div>";
        html += "<div class=\"commentary-text\">";
        html += "<div class=\"commentary-scroll-anchor\" id=\"vpos";
        html += std::to_string(verse);
        html += "\"></div>";
        if (separated) {
            html += "<div class=\"commentary-separator\"></div>";
        }
        html += "<div class=\"commentary-entry";
        html += directionClass(mod);
        html += "\">";
        if (hasVerseText) {
            html += verseText;
        } else {
            html += "<span class=\"commentary-empty\"></span>";
        }
        html += "</div></div>";
        html += "</div>\n";
        (*mod)++;
    }

    html += "</div>\n";
    return finalizeHtml(std::move(html), assembleTimer.elapsedMs());
}

bool SwordManager::moduleIsWritable(const std::string& moduleName) const {
    std::lock_guard<std::mutex> lock(mutex_);
    sword::SWModule* mod = getModule(moduleName);
    return mod && mod->isWritable();
}

std::string SwordManager::getRawEntry(const std::string& moduleName,
                                      const std::string& key) {
    std::lock_guard<std::mutex> lock(mutex_);
    sword::SWModule* mod = getModule(moduleName);
    if (!mod) return "";

    mod->setKey(key.c_str());
    if (mod->popError()) return "";

    const char* raw = mod->getRawEntry();
    return raw ? raw : "";
}

bool SwordManager::setRawEntry(const std::string& moduleName,
                               const std::string& key,
                               const std::string& text) {
    std::lock_guard<std::mutex> lock(mutex_);
    sword::SWModule* mod = getModule(moduleName);
    if (!mod || !mod->isWritable()) return false;

    mod->setKey(key.c_str());
    if (mod->popError()) return false;

    if (trimCopy(text).empty()) {
        mod->deleteEntry();
    } else {
        mod->setEntry(text.c_str());
    }
    bool ok = !mod->popError();
    if (ok) {
        clearRenderCachesLocked();
        dictionaryKeyCache_.erase(moduleName);
    }
    return ok;
}

bool SwordManager::deleteEntry(const std::string& moduleName,
                               const std::string& key) {
    std::lock_guard<std::mutex> lock(mutex_);
    sword::SWModule* mod = getModule(moduleName);
    if (!mod || !mod->isWritable()) return false;

    mod->setKey(key.c_str());
    if (mod->popError()) return false;

    mod->deleteEntry();
    bool ok = !mod->popError();
    if (ok) {
        clearRenderCachesLocked();
        dictionaryKeyCache_.erase(moduleName);
    }
    return ok;
}

std::shared_ptr<const std::vector<std::string>> SwordManager::getDictionaryKeys(
        const std::string& moduleName) {
    std::lock_guard<std::mutex> lock(mutex_);

    auto cached = dictionaryKeyCache_.find(moduleName);
    if (cached != dictionaryKeyCache_.end()) {
        return cached->second;
    }

    std::vector<std::string> keys;
    sword::SWModule* mod = getModule(moduleName);
    if (!mod) {
        return std::make_shared<const std::vector<std::string>>();
    }

    if (std::unique_ptr<sword::SWKey> createdKey(mod->createKey());
        createdKey) {
        if (auto* treeKey = dynamic_cast<sword::TreeKey*>(createdKey.get())) {
            std::vector<GeneralBookTocEntry> toc;
            treeKey->root();
            if (treeKey->hasChildren() && treeKey->firstChild()) {
                appendGeneralBookTocEntries(treeKey, 0, toc);
            }
            keys.reserve(toc.size());
            for (const auto& entry : toc) {
                std::string key = trimCopy(entry.key);
                if (!key.empty()) keys.push_back(std::move(key));
            }
        } else if (const auto* lexicon = dynamic_cast<const sword::SWLD*>(mod)) {
            for (const std::string& headword : headwordsOf(*lexicon)) {
                std::string key = trimCopy(headword);
                if (!key.empty()) keys.push_back(std::move(key));
            }
        }
    }

    auto sharedKeys =
        std::shared_ptr<const std::vector<std::string>>(
            std::make_shared<std::vector<std::string>>(std::move(keys)));
    auto [it, inserted] =
        dictionaryKeyCache_.emplace(moduleName, std::move(sharedKeys));
    (void)inserted;
    return it->second;
}

std::string SwordManager::getDictionaryEntry(const std::string& moduleName,
                                             const std::string& key,
                                             std::string* resolvedKeyOut) {
    std::lock_guard<std::mutex> lock(mutex_);
    sword::SWModule* mod = getModule(moduleName);
    if (!mod) return moduleNotFound(moduleName);
    if (resolvedKeyOut) resolvedKeyOut->clear();

    if (isDailyDevotionModule(mod)) {
        std::string html = renderDailyDevotionEntryHtml(mod, key, resolvedKeyOut);
        const std::string requestedKey = trimCopy(key);
        const std::string displayKey =
            requestedKey.empty() ? todayDailyDevotionKey() : normalizeDailyDevotionKey(requestedKey);
        if (html.empty()) {
            return noEntryFound(displayKey);
        }
        return html;
    }

    std::string requestedKey = trimCopy(key);
    std::string displayKey = requestedKey;
    std::string text;

    const std::string strongKey = strongsKeyFromHeadword(requestedKey);
    std::vector<std::string> lookupKeys;
    if (!strongKey.empty()) {
        displayKey = strongKey;
        lookupKeys = strongLookupKeys(strongKey, strongPrefixFromKey(strongKey));
    } else if (!requestedKey.empty()) {
        // SWORD can't write every letter in capitals, and some modules tell small letters
        // from capitals. Words that are spelled alike can have a number each, as in "ἌΝ_1".
        const std::string capitals = inCapitals(requestedKey);
        for (const char* number : {"", "_1"}) {
            lookupKeys.push_back(requestedKey + number);
            if (capitals != requestedKey) lookupKeys.push_back(capitals + number);
        }
    }

    std::string resolvedKey;
    for (const auto& lookupKey : lookupKeys) {
        text = joinEntries(
            renderLexiconEntries(mod, strongKey.empty() ? lookupKey : requestedKey,
                                 lookupKey, &resolvedKey),
            kEntryDivider);
        if (!text.empty()) break;
    }

    if (!resolvedKey.empty()) {
        displayKey = resolvedKey;
    }

    if (text.empty()) {
        return noEntryFound(requestedKey);
    }
    if (resolvedKeyOut) {
        *resolvedKeyOut = resolvedKey.empty() ? displayKey : resolvedKey;
    }

    std::ostringstream html;
    html << "<div class=\"dictionary" << directionClass(mod) << "\">\n";
    html << "<div class=\"entry-key\">" << htmlEscapeAttr(displayKey) << "</div>\n";
    if (moduleHasFeature(mod, "GreekDef") || moduleHasFeature(mod, "HebrewDef")) {
        text = linkifyLexiconReferences(text);
    }
    html << text;
    html << "</div>\n";
    return html.str();
}

std::string SwordManager::getDailyDevotionEntry(const std::string& moduleName,
                                                const std::string& key,
                                                std::string* resolvedKeyOut) {
    std::lock_guard<std::mutex> lock(mutex_);
    sword::SWModule* mod = getModule(moduleName);
    if (!mod) {
        return moduleNotFound(moduleName);
    }
    if (!isDailyDevotionModule(mod)) {
        return notice(tr("Module is not a daily devotion: {name}", {{"name", moduleName}}));
    }

    std::string lookupKey = dailyDevotionLookupKey(key);
    std::string html = renderDailyDevotionEntryHtml(mod, lookupKey, resolvedKeyOut);
    if (!html.empty()) return html;

    const std::string displayKey = lookupKey.empty() ? todayDailyDevotionKey() : lookupKey;
    return noEntryFound(displayKey);
}

std::unordered_map<std::string, std::string>
SwordManager::getDailyDevotionMonthSummaries(const std::string& moduleName,
                                             int year,
                                             int month) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::unordered_map<std::string, std::string> summaries;

    sword::SWModule* mod = getModule(moduleName);
    if (!mod || !isDailyDevotionModule(mod) ||
        year < 1 || month < 1 || month > 12) {
        return summaries;
    }

    std::unique_ptr<sword::SWKey> restoreKey(
        mod->getKey() ? mod->getKey()->clone() : nullptr);
    const int dayCount = reading::daysInMonth(year, month);
    for (int day = 1; day <= dayCount; ++day) {
        const std::string lookupKey = formatDailyDevotionKey(month, day);
        const std::string html = dailyDevotionHtml(mod, lookupKey);
        if (html.empty()) continue;

        std::string summary = summarizeDailyDevotionHtml(html);
        if (summary.empty()) continue;

        summaries.emplace(
            reading::formatIsoDate(reading::Date{year, month, day}),
            std::move(summary));
    }

    if (restoreKey) {
        mod->setKey(*restoreKey);
        mod->popError();
    }

    return summaries;
}

std::unordered_map<std::string, std::string>
SwordManager::getDailyReadingPlanMonthSummaries(const std::string& moduleName,
                                                int year,
                                                int month) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::unordered_map<std::string, std::string> summaries;

    sword::SWModule* mod = getModule(moduleName);
    if (!mod || !isDailyReadingPlanModule(mod) ||
        year < 1 || month < 1 || month > 12) {
        return summaries;
    }

    std::unique_ptr<sword::SWKey> restoreKey(
        mod->getKey() ? mod->getKey()->clone() : nullptr);
    const int dayCount = reading::daysInMonth(year, month);
    for (int day = 1; day <= dayCount; ++day) {
        const std::string lookupKey = formatDailyDevotionKey(month, day);
        const std::string html = dailyDevotionHtml(mod, lookupKey);
        if (html.empty()) continue;

        std::string summary = summarizeDailyReadingPlanHtml(html);
        if (summary.empty()) continue;

        summaries.emplace(
            reading::formatIsoDate(reading::Date{year, month, day}),
            std::move(summary));
    }

    if (restoreKey) {
        mod->setKey(*restoreKey);
        mod->popError();
    }

    return summaries;
}

std::string SwordManager::getGeneralBookEntry(const std::string& moduleName,
                                              const std::string& key) {
    if (importedModuleMgr_ && importedModuleMgr_->hasModule(moduleName)) {
        return importedModuleMgr_->entryHtml(moduleName, key);
    }

    std::lock_guard<std::mutex> lock(mutex_);
    sword::SWModule* mod = getModule(moduleName);
    if (!mod) return moduleNotFound(moduleName);

    std::vector<GeneralBookTocEntry> toc;
    {
        std::unique_ptr<sword::SWKey> tocKey(mod->createKey());
        auto* treeKey = dynamic_cast<sword::TreeKey*>(tocKey.get());
        if (treeKey) {
            treeKey->root();
            if (treeKey->hasChildren() && treeKey->firstChild()) {
                appendGeneralBookTocEntries(treeKey, 0, toc);
            }
        }
    }

    std::string lookupKey = trimCopy(key);
    if (lookupKey.empty() && !toc.empty()) {
        lookupKey = toc.front().key;
    }

    if (lookupKey.empty()) {
        std::ostringstream html;
        html << "<div class=\"general-book\">\n";
        html << "<div class=\"entry-key\">" << htmlEscapeAttr(moduleName) << "</div>\n";
        const char* desc = mod->getDescription();
        if (desc && *desc) {
            html << "<p>" << desc << "</p>\n";
        }
        html << notice(tr("Select a table-of-contents item to open a section.")) << "\n";
        html << "</div>\n";
        return html.str();
    }

    int tocIndex = findGeneralBookTocIndex(toc, lookupKey);
    if (tocIndex >= 0) {
        const GeneralBookTocEntry& entry = toc[static_cast<size_t>(tocIndex)];
        mod->setKey(entry.key.c_str());
        if (mod->popError()) {
            return noEntryFound(lookupKey);
        }
        std::string text = std::string(mod->renderText().c_str());
        text = this->postProcessHtml(text);
        std::string html = renderGeneralBookSectionHtml(mod, entry, text);
        if (!trimCopy(html).empty()) {
            return html;
        }
        if (entry.hasChildren) {
            std::ostringstream placeholder;
            placeholder << "<div class=\"general-book\">\n";
            placeholder << "<div class=\"entry-key\">"
                        << htmlEscapeAttr(entry.label) << "</div>\n";
            placeholder << notice(tr("No direct text for this heading. Subsections appear below "
                                     "or can be opened from Contents."))
                        << "\n";
            placeholder << "</div>\n";
            return placeholder.str();
        }
        return noEntryFound(lookupKey);
    }

    mod->setKey(lookupKey.c_str());
    if (!mod->popError()) {
        std::string text = std::string(mod->renderText().c_str());
        text = this->postProcessHtml(text);
        if (!trimCopy(text).empty()) {
            std::ostringstream html;
            html << "<div class=\"general-book" << directionClass(mod) << "\">\n";
            html << "<div class=\"entry-key\">" << htmlEscapeAttr(lookupKey) << "</div>\n";
            html << text;
            html << "</div>\n";
            return html.str();
        }
    }
    return noEntryFound(lookupKey);
}

bool SwordManager::dictionaryEntryFromLink(const std::string& url,
                                            std::string& moduleName,
                                            std::string& key) const {
    moduleName.clear();
    key.clear();
    const std::string decoded = trimCopy(decodeHtmlEntities(url));
    if (toLowerAscii(decoded).rfind("sword://", 0) != 0) return false;
    const size_t slash = decoded.find('/', 8);
    if (slash == std::string::npos) return false;
    const std::string targetModule = scripture::urlDecode(decoded.substr(8, slash - 8));
    const std::string targetKey = scripture::urlDecode(decoded.substr(slash + 1));
    if (targetModule.empty() || targetKey.empty()) return false;

    std::lock_guard<std::mutex> lock(mutex_);
    sword::SWModule* mod = getModule(targetModule);
    if (!mod || !mod->getType() ||
        std::string(mod->getType()) != "Lexicons / Dictionaries") {
        return false;
    }
    moduleName = targetModule;
    key = targetKey;
    return true;
}

std::string SwordManager::strongsNumberFromLink(const std::string& url) {
    HoverMeta meta;
    extractHrefMeta(url, meta);
    return meta.strong;
}

std::string SwordManager::verseReferenceFromLink(const std::string& url) {
    std::string decoded = trimCopy(decodeHtmlEntities(url));
    if (decoded.empty()) return "";

    std::string lower = toLowerAscii(decoded);
    if (lower.rfind("sword://", 0) == 0) {
        return trimCopy(decoded.substr(8));
    }

    if (!containsNoCase(lower, "passagestudy.jsp")) return "";
    std::string action = toLowerAscii(scripture::extractQueryValue(decoded, "action"));
    std::string type = toLowerAscii(scripture::extractQueryValue(decoded, "type"));
    if (action == "showref" && (type.empty() || type == "scripref")) {
        return scripture::normalizeLinkedVerseRef(
            scripture::extractQueryValue(decoded, "value"));
    }

    return "";
}

std::vector<std::string> SwordManager::verseReferencesFromLink(
    const std::string& url,
    const std::string& defaultKey,
    const std::string& verseModuleForRefs) const {
    std::string dictionaryModule, dictionaryKey;
    if (dictionaryEntryFromLink(url, dictionaryModule, dictionaryKey)) return {};

    std::string decoded = trimCopy(decodeHtmlEntities(url));
    if (decoded.empty()) return {};

    std::string rawRefs;
    std::string lower = toLowerAscii(decoded);
    if (lower.rfind("sword://", 0) == 0) {
        rawRefs = trimCopy(decoded.substr(8));
    } else if (containsNoCase(lower, "passagestudy.jsp")) {
        std::string action = toLowerAscii(scripture::extractQueryValue(decoded, "action"));
        std::string type = toLowerAscii(scripture::extractQueryValue(decoded, "type"));
        if (action == "showref" && (type.empty() || type == "scripref")) {
            rawRefs = trimCopy(scripture::extractQueryValue(decoded, "value"));
        }
    }

    if (rawRefs.empty()) return {};

    sword::VerseKey vk;
    vk.setAutoNormalize(true);

    std::string verseModule = trimCopy(verseModuleForRefs);
    std::string versificationName;
    if (!verseModule.empty()) {
        std::lock_guard<std::mutex> lock(mutex_);
        sword::SWModule* mod = getModule(verseModule);
        if (mod) {
            const char* v11n = mod->getConfigEntry("Versification");
            if (v11n && *v11n) {
                versificationName = v11n;
                vk.setVersificationSystem(v11n);
            }
        }
    }

    std::string defaultRef = trimCopy(defaultKey);
    auto parseRefs = [&](const std::string& refText) {
        std::vector<std::string> parsed;
        sword::ListKey refs = vk.parseVerseList(
            refText.c_str(),
            defaultRef.empty() ? nullptr : defaultRef.c_str(),
            true);
        for (refs = sword::TOP; !refs.popError(); refs++) {
            const char* current = refs.getText();
            if (!current || !*current) continue;
            std::string normalized = trimCopy(current);
            if (!normalized.empty()) parsed.push_back(std::move(normalized));
        }
        return parsed;
    };

    auto parseClauseRefs = [&](const std::string& refText,
                               const std::string& clauseDefaultRef) {
        auto parseWithDefault = [&](const std::string& candidate,
                                    const std::string& currentDefaultRef) {
            std::vector<std::string> parsed;
            sword::ListKey refs = vk.parseVerseList(
                candidate.c_str(),
                currentDefaultRef.empty() ? nullptr : currentDefaultRef.c_str(),
                true);
            for (refs = sword::TOP; !refs.popError(); refs++) {
                const char* current = refs.getText();
                if (!current || !*current) continue;
                std::string normalized = trimCopy(current);
                if (!normalized.empty()) parsed.push_back(std::move(normalized));
            }
            return parsed;
        };

        std::vector<std::string> out;
        std::string itemDefaultRef = clauseDefaultRef;
        std::vector<std::string> items = splitList(refText, ',');
        if (items.empty()) items.push_back(refText);

        for (const auto& item : items) {
            std::string normalizedItem = scripture::normalizeLinkedVerseRef(item);
            if (normalizedItem.empty()) continue;

            std::string repairedItem =
                repairLinkedVerseRef(normalizedItem, versificationName);

            std::vector<std::string> parsed =
                parseWithDefault(normalizedItem, itemDefaultRef);
            if (!parsed.empty() &&
                resolvedRefsMatchExpected(parsed, repairedItem, versificationName)) {
                itemDefaultRef = parsed.back();
                out.insert(out.end(), parsed.begin(), parsed.end());
                continue;
            }

            if (!repairedItem.empty() && repairedItem != normalizedItem) {
                std::vector<std::string> repairedParsed =
                    parseWithDefault(repairedItem, itemDefaultRef);
                if (!repairedParsed.empty() &&
                    resolvedRefsMatchExpected(repairedParsed,
                                              repairedItem,
                                              versificationName)) {
                    itemDefaultRef = repairedParsed.back();
                    out.insert(out.end(),
                               repairedParsed.begin(),
                               repairedParsed.end());
                    continue;
                }
                if (!repairedParsed.empty()) {
                    itemDefaultRef = repairedParsed.back();
                    out.insert(out.end(),
                               repairedParsed.begin(),
                               repairedParsed.end());
                    continue;
                }
            }

            if (!parsed.empty()) {
                itemDefaultRef = parsed.back();
                out.insert(out.end(), parsed.begin(), parsed.end());
                continue;
            }

            if (!repairedItem.empty()) {
                itemDefaultRef = repairedItem;
                out.push_back(repairedItem);
                continue;
            }

            itemDefaultRef = normalizedItem;
            out.push_back(normalizedItem);
        }

        return out;
    };

    std::string normalizedRawRefs = scripture::normalizeLinkedVerseRef(rawRefs);
    std::string repairedRefs =
        repairLinkedVerseRef(normalizedRawRefs, versificationName);

    if (rawRefs.find(';') != std::string::npos ||
        rawRefs.find(',') != std::string::npos) {
        std::vector<std::string> out;
        std::string clauseDefaultRef = defaultRef;
        std::vector<std::string> clauses = splitList(rawRefs, ';');
        for (const auto& clause : clauses) {
            std::vector<std::string> clauseRefs =
                parseClauseRefs(clause, clauseDefaultRef);
            if (clauseRefs.empty()) continue;
            clauseDefaultRef = clauseRefs.back();
            out.insert(out.end(), clauseRefs.begin(), clauseRefs.end());
        }
        if (!out.empty()) return out;
    }

    std::vector<std::string> out = parseRefs(rawRefs);
    if (!out.empty() &&
        resolvedRefsMatchExpected(out, repairedRefs, versificationName)) {
        return out;
    }

    if (!repairedRefs.empty() && repairedRefs != rawRefs) {
        std::vector<std::string> repairedOut = parseRefs(repairedRefs);
        if (!repairedOut.empty() &&
            resolvedRefsMatchExpected(repairedOut,
                                      repairedRefs,
                                      versificationName)) {
            return repairedOut;
        }
    }

    if (!repairedRefs.empty()) {
        return {repairedRefs};
    }
    if (!normalizedRawRefs.empty()) {
        return {normalizedRawRefs};
    }

    return {};
}

std::string SwordManager::buildLinkPreviewHtml(const std::string& sourceModule,
                                               const std::string& sourceKey,
                                               const std::string& url,
                                               const std::string& verseModuleForRefs) {
    auto resolveVerseModule = [&]() -> std::string {
        std::string moduleName = trimCopy(verseModuleForRefs);
        if (!moduleName.empty()) return moduleName;

        if (!trimCopy(sourceModule).empty()) {
            std::lock_guard<std::mutex> lock(mutex_);
            sword::SWModule* source = getModule(sourceModule);
            if (source && source->getType() &&
                std::string(source->getType()) == "Biblical Texts") {
                return sourceModule;
            }
        }

        auto bibles = getBibleModules();
        if (!bibles.empty()) return bibles.front().name;
        return "";
    };

    std::string dictionaryModule, dictionaryKey;
    if (dictionaryEntryFromLink(url, dictionaryModule, dictionaryKey)) {
        return getDictionaryEntry(dictionaryModule, dictionaryKey);
    }

    std::vector<std::string> verseRefs = verseReferencesFromLink(
        url, sourceKey, verseModuleForRefs);
    if (verseRefs.size() == 1) {
        std::string verseModule = resolveVerseModule();
        if (verseModule.empty()) return "";
        return getVerseText(verseModule, verseRefs.front());
    }
    if (verseRefs.size() > 1) {
        return "";
    }

    std::string decoded = trimCopy(decodeHtmlEntities(url));
    if (decoded.empty() || !containsNoCase(decoded, "passagestudy.jsp")) {
        return "";
    }

    std::string action = toLowerAscii(scripture::extractQueryValue(decoded, "action"));
    if (action != "shownote") return "";

    std::string noteModule = trimCopy(scripture::extractQueryValue(decoded, "module"));
    if (noteModule.empty()) noteModule = trimCopy(sourceModule);
    std::string noteValue = trimCopy(scripture::extractQueryValue(decoded, "value"));
    std::string noteType = toLowerAscii(scripture::extractQueryValue(decoded, "type"));
    std::string passage = trimCopy(scripture::extractQueryValue(decoded, "passage"));
    if (passage.empty()) passage = trimCopy(sourceKey);
    if (noteModule.empty() || noteValue.empty() || passage.empty()) return "";

    std::string renderedBody;
    std::string refList;
    std::string noteLabel;
    std::string noteKind;
    std::string noteOsisRef;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        sword::SWModule* mod = getModule(noteModule);
        if (!mod) return "";

        mod->setProcessEntryAttributes(true);
        mod->setKey(passage.c_str());
        (void)mod->renderText();
        auto& attrs = mod->getEntryAttributes();
        auto typeIt = attrs.find("Footnote");
        if (typeIt == attrs.end()) return "";
        auto entryIt = typeIt->second.find(noteValue.c_str());
        if (entryIt == typeIt->second.end()) return "";

        auto bodyIt = entryIt->second.find("body");
        if (bodyIt != entryIt->second.end()) {
            renderedBody = std::string(
                mod->renderText(bodyIt->second.c_str(), -1, true).c_str());
            renderedBody = postProcessHtml(renderedBody);
        }
        auto refListIt = entryIt->second.find("refList");
        if (refListIt != entryIt->second.end()) {
            refList = refListIt->second.c_str();
        }
        auto labelIt = entryIt->second.find("n");
        if (labelIt != entryIt->second.end()) {
            noteLabel = labelIt->second.c_str();
        }
        auto kindIt = entryIt->second.find("type");
        if (kindIt != entryIt->second.end()) {
            noteKind = toLowerAscii(kindIt->second.c_str());
        }
        auto osisIt = entryIt->second.find("osisRef");
        if (osisIt != entryIt->second.end()) {
            noteOsisRef = osisIt->second.c_str();
        }
    }

    if (noteKind.empty()) noteKind = noteType;

    if ((noteKind == "crossreference" || noteType == "x") && !refList.empty()) {
        std::string verseModule = resolveVerseModule();
        if (verseModule.empty()) return "";

        std::vector<std::string> refs = splitList(refList, ';');
        constexpr size_t kMaxPreviewRefs = 8;
        const size_t shown = std::min(refs.size(), kMaxPreviewRefs);

        std::ostringstream html;
        html << "<div class=\"link-preview crossref-preview\">\n";
        const std::string place =
            referenceText(scripture::normalizeLinkedVerseRef(noteOsisRef));
        html << "<div class=\"entry-key\">"
             << htmlEscapeAttr(noteOsisRef.empty()
                                   ? std::string(tr("Cross references"))
                                   : tr("Cross references for {place}", {{"place", place}}))
             << "</div>\n";
        for (size_t i = 0; i < shown; ++i) {
            std::string ref = scripture::normalizeLinkedVerseRef(refs[i]);
            if (ref.empty()) continue;
            html << "<div class=\"crossref-item\">\n";
            html << getVerseText(verseModule, ref);
            html << "</div>\n";
        }
        if (refs.size() > shown) {
            html << notice(tr("Showing {number} of {all} cross references.",
                              {{"number", std::to_string(shown)},
                               {"all", std::to_string(refs.size())}}))
                 << "\n";
        }
        html << "</div>\n";
        return html.str();
    }

    if (!renderedBody.empty()) {
        std::ostringstream html;
        html << "<div class=\"link-preview note-preview\">\n";
        const std::string place =
            referenceText(scripture::normalizeLinkedVerseRef(noteOsisRef));
        const TextValues values{{"label", noteLabel}, {"place", place}};
        const std::string title =
            noteOsisRef.empty()
                ? (noteLabel.empty() ? std::string(tr("Footnote"))
                                     : tr("Footnote {label}", values))
                : (noteLabel.empty() ? tr("Footnote on {place}", values)
                                     : tr("Footnote {label} on {place}", values));
        html << "<div class=\"entry-key\">" << htmlEscapeAttr(title) << "</div>\n";
        html << renderedBody << "\n";
        html << "</div>\n";
        return html.str();
    }

    return "";
}

std::vector<SearchResult> SwordManager::search(
    const std::string& moduleName,
    const std::string& searchText,
    int searchType,
    const std::string& scope,
    std::function<void(float)> callback) {

    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<SearchResult> results;

    if (moduleName.empty() || searchText.empty()) return results;

    sword::SWModule* mod = getModule(moduleName);
    if (!mod) return results;

    ScopedGlobalOptionOverride options(mgr_.get(), {
        {"Glosses", "Off"},
        {"Transliterated Forms", "Off"},
    });

    // Set up scope key if provided
    sword::ListKey scopeKey;
    sword::SWKey* scopePtr = nullptr;
    if (!scope.empty()) {
        sword::VerseKey vk;
        scopeKey = vk.parseVerseList(scope.c_str(), "", true);
        scopePtr = &scopeKey;
    }

    // Perform search with optional progress callback
    void (*percentUpdate)(char, void*) = [](char, void*) {};
    void* percentUserData = nullptr;
    if (callback) {
        percentUpdate = [](char percent, void* userData) {
            auto* cb = static_cast<std::function<void(float)>*>(userData);
            (*cb)(static_cast<float>(percent) / 100.0f);
        };
        percentUserData = &callback;
    }
    sword::ListKey& resultKeys = mod->search(
        searchText.c_str(), searchType, 0, scopePtr,
        nullptr, percentUpdate, percentUserData
    );

    // Collect results
    for (resultKeys = sword::TOP; !resultKeys.popError(); resultKeys++) {
        const char* keyText = resultKeys.getText();
        if (!keyText || !*keyText) {
            continue;
        }

        SearchResult result;
        result.key = keyText;
        result.module = moduleName;
        result.title = keyText;
        result.resourceType = searchResourceTypeTokenForModuleType(
            mod->getType() ? mod->getType() : "");

        // Get preview text
        mod->setKey(keyText);
        result.text = copySwordText(mod->stripText());

        results.push_back(result);
    }

    return results;
}

std::vector<SearchResult> SwordManager::searchStrongs(
    const std::string& moduleName,
    const std::string& strongsNumber) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<SearchResult> results;

    std::string normalizedStrong = normalizeStrongsKey(strongsNumber);
    if (moduleName.empty() || normalizedStrong.empty()) return results;

    sword::SWModule* mod = getModule(moduleName);
    if (!mod) return results;

    ScopedGlobalOptionOverride options(mgr_.get(), {
        {"Glosses", "Off"},
        {"Transliterated Forms", "Off"},
    });
    std::string query = "Word//Lemma./" + normalizedStrong;
    sword::ListKey& resultKeys = mod->search(query.c_str(), -2);

    for (resultKeys = sword::TOP; !resultKeys.popError(); resultKeys++) {
        const char* keyText = resultKeys.getText();
        if (!keyText || !*keyText) continue;

        SearchResult result;
        result.key = keyText;
        result.module = moduleName;
        result.title = keyText;
        result.resourceType = searchResourceTypeTokenForModuleType(
            mod->getType() ? mod->getType() : "");

        mod->setKey(keyText);
        std::string rendered = std::string(mod->renderText().c_str());
        result.text = buildStrongsSearchSnippet(rendered, normalizedStrong);
        if (result.text.empty()) {
            result.text = search_snippet::truncateWords(copySwordText(mod->stripText()));
        }

        results.push_back(std::move(result));
    }

    return results;
}

WordInfo SwordManager::getWordInfo(const std::string& moduleName,
                                    const std::string& verseKey,
                                    const std::string& word) {
    WordInfo info;
    info.word = word;

    // First phase: extract Strong's/morph codes under the lock
    {
        std::lock_guard<std::mutex> lock(mutex_);
        sword::SWModule* mod = getModule(moduleName);
        if (!mod) return info;

        // Render the verse to populate entry attributes
        mod->setKey(verseKey.c_str());
        mod->renderText();

        // Search through word attributes to find matching word
        auto& attrs = mod->getEntryAttributes();
        auto wordIt = attrs.find("Word");
        if (wordIt != attrs.end()) {
            for (auto& entry : wordIt->second) {
                auto& wordAttrs = entry.second;

                auto textIt = wordAttrs.find("Text");
                if (textIt != wordAttrs.end()) {
                    std::string attrWord = textIt->second.c_str();
                    std::string wordLower = word;
                    std::string attrLower = attrWord;
                    std::transform(wordLower.begin(), wordLower.end(),
                                   wordLower.begin(),
                                   [](unsigned char c) { return std::tolower(c); });
                    std::transform(attrLower.begin(), attrLower.end(),
                                   attrLower.begin(),
                                   [](unsigned char c) { return std::tolower(c); });

                    if (wordLower == attrLower) {
                        auto lemmaIt = wordAttrs.find("Lemma");
                        if (lemmaIt != wordAttrs.end()) {
                            info.strongsNumber = lemmaIt->second.c_str();
                            auto colonPos = info.strongsNumber.find(':');
                            if (colonPos != std::string::npos) {
                                info.strongsNumber = info.strongsNumber.substr(colonPos + 1);
                            }
                        }

                        auto morphIt = wordAttrs.find("Morph");
                        if (morphIt != wordAttrs.end()) {
                            info.morphCode = morphIt->second.c_str();
                            auto colonPos = info.morphCode.find(':');
                            if (colonPos != std::string::npos) {
                                info.morphCode = info.morphCode.substr(colonPos + 1);
                            }
                        }

                        break;
                    }
                }
            }
        }
    } // lock released here

    // Second phase: look up definitions without holding the lock
    if (!info.strongsNumber.empty()) {
        info.strongsDef = getStrongsDefinition(info.strongsNumber);
    }

    if (!info.morphCode.empty()) {
        info.morphDef = getMorphDefinition(info.morphCode);
    }

    return info;
}

std::string SwordManager::getStrongsDefinition(
        const std::string& strongsNumber,
        const std::vector<std::string>& preferredLexicons,
        bool asHtml) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!mgr_) return "";

    std::string key = normalizeStrongsKey(strongsNumber);
    if (key.empty()) return "";

    char prefix = strongPrefixFromKey(key);
    std::vector<std::string> lexicons =
        strongLexiconsForPrefix(prefix, preferredLexicons);
    std::vector<std::string> lookupKeys = strongLookupKeys(key, prefix);

    std::string fallbackWithoutCjk;
    for (const auto& lexName : lexicons) {
        sword::SWModule* lex = getModule(lexName);
        if (!lex) continue;
        for (const auto& lookupKey : lookupKeys) {
            std::string text = readLexiconEntry(lex, lookupKey);
            if (text.empty()) continue;
            if (!containsCjkText(text)) {
                if (!asHtml) return text;
                std::vector<std::string> entries = renderLexiconEntries(lex, key, lookupKey);
                for (std::string& html : entries) {
                    if (html.find('<') != std::string::npos) continue;
                    html = htmlEscapeAttr(html);
                    size_t pos = 0;
                    while ((pos = html.find('\n', pos)) != std::string::npos) {
                        html.replace(pos, 1, "<br />");
                        pos += 6;
                    }
                }
                return linkifyLexiconReferences(joinEntries(entries, kEntryDivider));
            }
            if (fallbackWithoutCjk.empty()) {
                std::string stripped = stripCjkText(text);
                if (!stripped.empty()) fallbackWithoutCjk = stripped;
            }
        }
    }

    return asHtml ? linkifyLexiconReferences(htmlEscapeAttr(fallbackWithoutCjk))
                  : fallbackWithoutCjk;
}

std::string SwordManager::getStrongsLemma(
        const std::string& strongsNumber,
        const std::vector<std::string>& preferredLexicons) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!mgr_) return "";

    std::string key = normalizeStrongsKey(strongsNumber);
    if (key.empty()) return "";

    char prefix = strongPrefixFromKey(key);
    std::vector<std::string> lexicons =
        strongLexiconsForPrefix(prefix, preferredLexicons);
    std::vector<std::string> lookupKeys = strongLookupKeys(key, prefix);

    for (const auto& lexName : lexicons) {
        sword::SWModule* lex = getModule(lexName);
        if (!lex) continue;
        for (const auto& lookupKey : lookupKeys) {
            std::string text = readLexiconEntry(lex, lookupKey);
            if (text.empty()) continue;
            if (containsCjkText(text)) {
                text = stripCjkText(text);
                if (text.empty()) continue;
            }
            std::string lemma = extractStrongsLemmaFromDefinition(text, prefix);
            if (!lemma.empty()) return lemma;
        }
    }

    return "";
}

std::string SwordManager::getMorphDefinition(const std::string& morphCode) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!mgr_) return "";

    const auto define = [this](const std::string& code) -> std::string {
        std::string fallbackWithoutCjk;
        // StrongsMorph has the numbers that the KJV uses for Hebrew verbs. It is
        // built by tools/build_hebrew_verb_codes.py.
        for (const char* lexName : {"Robinson", "Packard", "OSHM", "StrongsMorph"}) {
            const std::string text =
                readMorphLexiconEntry(getModule(lexName), code);
            if (text.empty()) continue;
            if (!containsCjkText(text)) return text;
            if (fallbackWithoutCjk.empty()) {
                fallbackWithoutCjk = stripCjkText(text);
            }
        }
        return fallbackWithoutCjk;
    };

    std::vector<std::string> codes;
    splitTokens(morphCode, ' ', codes);

    // Robinson only points a tense number to a shorter code ("V-AAI"), which
    // adds nothing after the word's full code. Show it when there is no other.
    std::string out;
    for (const bool tenseNumbers : {false, true}) {
        if (!out.empty()) break;
        for (const auto& code : codes) {
            if (isTenseNumber(code) != tenseNumbers) continue;
            const std::string text = define(code);
            if (text.empty()) continue;
            if (!out.empty()) out += '\n';
            out += text;
        }
    }
    return out;
}

std::vector<std::string> SwordManager::getBookNames(const std::string& moduleName,
                                                    bool onlyPresent) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> books;

    sword::SWModule* mod = getModule(moduleName);
    if (!mod) return books;

    for (int t = 1; t <= 2; ++t) {  // Old and New Testament
        std::vector<std::string> testamentBooks =
            collectBookNamesForTestament(mod, t, onlyPresent);
        books.insert(books.end(),
                      testamentBooks.begin(),
                      testamentBooks.end());
    }

    return books;
}

std::vector<std::string> SwordManager::getBookNamesForTestament(
    const std::string& moduleName,
    int testament) {
    std::lock_guard<std::mutex> lock(mutex_);

    if (testament != 1 && testament != 2) return {};

    sword::SWModule* mod = getModule(moduleName);
    if (!mod) return {};

    return collectBookNamesForTestament(mod, testament, true);
}

int SwordManager::getChapterCount(const std::string& moduleName,
                                   const std::string& book) {
    std::lock_guard<std::mutex> lock(mutex_);

    sword::SWModule* mod = getModule(moduleName);
    if (!mod) return 0;

    sword::VerseKey* vk = verseKeyForModule(mod);
    if (!vk) return 0;

    std::string ref = book + " 1:1";
    vk->setText(ref.c_str());

    return vk->getChapterMax();
}

int SwordManager::getVerseCount(const std::string& moduleName,
                                 const std::string& book, int chapter) {
    std::lock_guard<std::mutex> lock(mutex_);

    sword::SWModule* mod = getModule(moduleName);
    if (!mod) return 0;

    sword::VerseKey* vk = dynamic_cast<sword::VerseKey*>(mod->getKey());
    if (!vk) {
        sword::VerseKey tempKey;
        mod->setKey(tempKey);
        vk = dynamic_cast<sword::VerseKey*>(mod->getKey());
    }
    if (!vk) return 0;

    std::string ref = book + " " + std::to_string(chapter) + ":1";
    vk->setText(ref.c_str());

    return vk->getVerseMax();
}

std::string SwordManager::getModuleDescription(const std::string& moduleName) const {
    if (importedModuleMgr_ && importedModuleMgr_->hasModule(moduleName)) {
        return importedModuleMgr_->moduleInfo(moduleName).description;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    sword::SWModule* mod = getModule(moduleName);
    if (!mod) return "";
    return mod->getDescription();
}

bool SwordManager::moduleHasStrongs(const std::string& moduleName) const {
    std::lock_guard<std::mutex> lock(mutex_);
    sword::SWModule* mod = getModule(moduleName);
    if (!mod) return false;
    auto feat = mod->getConfigEntry("Feature");
    if (feat) {
        std::string features(feat);
        return features.find("StrongsNumbers") != std::string::npos;
    }
    // Also check GlobalOptionFilter
    auto filter = mod->getConfigEntry("GlobalOptionFilter");
    if (filter) {
        std::string filters(filter);
        return filters.find("Strongs") != std::string::npos;
    }
    return false;
}

bool SwordManager::moduleHasMorph(const std::string& moduleName) const {
    std::lock_guard<std::mutex> lock(mutex_);
    sword::SWModule* mod = getModule(moduleName);
    if (!mod) return false;
    auto filter = mod->getConfigEntry("GlobalOptionFilter");
    if (filter) {
        std::string filters(filter);
        return filters.find("Morph") != std::string::npos;
    }
    return false;
}

bool SwordManager::moduleHasGlosses(const std::string& moduleName) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return moduleHasAnyGlobalOption(getModule(moduleName), kGlossFilters);
}

bool SwordManager::moduleHasTransliterations(const std::string& moduleName) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return moduleHasAnyGlobalOption(getModule(moduleName), kTransliterationFilters);
}

bool SwordManager::moduleIsDailyDevotion(const std::string& moduleName) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return isDailyDevotionModule(getModule(moduleName));
}

bool SwordManager::moduleIsDailyReadingPlan(const std::string& moduleName) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return isDailyReadingPlanModule(getModule(moduleName));
}

SwordManager::VerseRef SwordManager::parseVerseRef(const std::string& ref) {
    VerseRef result;

    // Simple parser: "Book Chapter:Verse" or "Book Chapter:Verse-EndVerse"
    // Examples: "Genesis 1:1", "1 John 3:16", "Gen 1:1-5"
    size_t lastSpace = ref.rfind(' ');
    if (lastSpace == std::string::npos) {
        result.book = ref;
        return result;
    }

    std::string afterBook = ref.substr(lastSpace + 1);
    result.book = ref.substr(0, lastSpace);

    size_t colonPos = afterBook.find(':');
    if (colonPos != std::string::npos) {
        try {
            result.chapter = std::stoi(afterBook.substr(0, colonPos));
            std::string verseStr = afterBook.substr(colonPos + 1);

            size_t dashPos = verseStr.find('-');
            if (dashPos != std::string::npos) {
                result.verse = std::stoi(verseStr.substr(0, dashPos));
                result.verseEnd = std::stoi(verseStr.substr(dashPos + 1));
            } else {
                result.verse = std::stoi(verseStr);
            }
        } catch (...) {
            result.book = ref;
            result.chapter = 0;
            result.verse = 0;
            result.verseEnd = 0;
        }
    } else {
        // Just chapter number
        try {
            result.chapter = std::stoi(afterBook);
        } catch (...) {
            // Might be part of the book name (e.g., "1 John")
            result.book = ref;
        }
    }

    return result;
}

bool SwordManager::isValidVerseRef(const std::string& ref,
                                   const std::string& versificationName) {
    VerseRef parsed;
    try {
        parsed = parseVerseRef(trimCopy(ref));
    } catch (...) {
        return false;
    }
    if (parsed.book.empty() || parsed.chapter <= 0 || parsed.verse <= 0) {
        return false;
    }

    const auto* system = versificationSystemForName(versificationName);
    if (!system) return false;

    int bookNumber = resolveBookNumberExact(parsed.book, system);
    if (bookNumber <= 0) {
        std::string overrideBook = linkedVerseBookOverride(parsed.book);
        if (!overrideBook.empty()) {
            bookNumber = resolveBookNumberExact(overrideBook, system);
        }
    }
    if (bookNumber <= 0) {
        bookNumber = resolveBookNumberByPrefix(parsed.book, parsed.chapter, system);
    }
    if (bookNumber <= 0) return false;

    const sword::VersificationMgr::Book* book =
        system->getBook(bookNumber - 1);
    if (!book || parsed.chapter > book->getChapterMax()) return false;

    const int verseMax = book->getVerseMax(parsed.chapter);
    if (parsed.verse > verseMax) return false;
    if (parsed.verseEnd > 0 &&
        (parsed.verseEnd < parsed.verse || parsed.verseEnd > verseMax)) {
        return false;
    }

    return true;
}

std::vector<std::string> SwordManager::expandVerseReferences(
    const std::string& moduleName,
    const std::string& reference,
    size_t maxRefs) const {
    std::vector<std::string> refs;
    std::string ref = trimCopy(reference);
    if (ref.empty() || maxRefs == 0) return refs;

    std::lock_guard<std::mutex> lock(mutex_);

    sword::VerseKey vk;
    vk.setAutoNormalize(true);
    sword::SWModule* mod = moduleName.empty() ? nullptr : getModule(moduleName);
    if (mod) {
        const char* v11n = mod->getConfigEntry("Versification");
        if (v11n && *v11n) {
            vk.setVersificationSystem(v11n);
        }
    }

    sword::ListKey list = vk.parseVerseList(ref.c_str(), nullptr, true);
    for (list = sword::TOP; !list.popError() && refs.size() < maxRefs; list++) {
        const char* text = list.getText();
        if (text && *text) refs.emplace_back(text);
    }
    return refs;
}

std::string SwordManager::bookFromAbbreviation(const std::string& moduleName,
                                               const std::string& name) const {
    // SWORD would read other numbers as a chapter or a verse of any book.
    if (name.find_first_of("0123456789:;,", 1) != std::string::npos ||
        std::none_of(name.begin(), name.end(),
                     [](unsigned char c) { return std::isalpha(c); })) {
        return "";
    }

    std::lock_guard<std::mutex> lock(mutex_);

    sword::VerseKey key;
    sword::SWModule* mod = moduleName.empty() ? nullptr : getModule(moduleName);
    const char* versification = mod ? mod->getConfigEntry("Versification") : nullptr;
    if (versification && *versification) key.setVersificationSystem(versification);
    key.setText((name + " 1:1").c_str());
    return key.popError() ? "" : key.getBookName();
}

std::string SwordManager::getShortReference(const std::string& moduleName,
                                            const std::string& reference) const {
    std::string ref = trimCopy(reference);
    if (ref.empty()) return "";

    std::lock_guard<std::mutex> lock(mutex_);

    sword::VerseKey vk;
    vk.setAutoNormalize(true);

    sword::SWModule* mod = moduleName.empty() ? nullptr : getModule(moduleName);
    if (mod) {
        const char* v11n = mod->getConfigEntry("Versification");
        if (v11n && *v11n) {
            vk.setVersificationSystem(v11n);
        }
    }

    vk.setText(ref.c_str());
    if (vk.popError()) {
        return ref;
    }

    const char* shortText = vk.getShortText();
    if (shortText && *shortText) return shortText;

    const char* longText = vk.getText();
    if (longText && *longText) return longText;

    return ref;
}

std::map<std::string, std::map<std::string, std::string>>
SwordManager::getEntryAttributes(const std::string& moduleName) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::map<std::string, std::map<std::string, std::string>> result;

    sword::SWModule* mod = getModule(moduleName);
    if (!mod) return result;

    auto& attrs = mod->getEntryAttributes();
    auto wordIt = attrs.find("Word");
    if (wordIt != attrs.end()) {
        for (auto& entry : wordIt->second) {
            std::map<std::string, std::string> wordAttrs;
            for (auto& attr : entry.second) {
                wordAttrs[attr.first.c_str()] = attr.second.c_str();
            }
            result[entry.first.c_str()] = wordAttrs;
        }
    }

    return result;
}

std::string SwordManager::renderedChapterHeadingLocked(sword::SWModule* mod,
                                                       const std::string& book,
                                                       int chapter) const {
    if (!mod || book.empty() || chapter <= 0) return "";

    sword::VerseKey* vk = dynamic_cast<sword::VerseKey*>(mod->getKey());
    if (!vk) {
        sword::VerseKey tempKey;
        mod->setKey(tempKey);
        vk = dynamic_cast<sword::VerseKey*>(mod->getKey());
    }
    if (!vk) return "";

    const std::string oldKey = mod->getKeyText();
    const bool oldIntros = vk->isIntros();
    const bool oldProcessAttrs = mod->isProcessEntryAttributes();

    auto restoreState = [&]() {
        mod->setProcessEntryAttributes(oldProcessAttrs);
        vk->setIntros(oldIntros);
        if (!oldKey.empty()) {
            vk->setText(oldKey.c_str());
        }
    };

    vk->setIntros(true);
    mod->setProcessEntryAttributes(true);

    std::string raw;
    try {
        std::ostringstream introKey;
        introKey << book << " " << chapter << ":0";
        vk->setText(introKey.str().c_str());
        raw = std::string(mod->renderText().c_str());
    } catch (...) {
        restoreState();
        return "";
    }
    restoreState();

    std::string heading = extractChapterHeadingHtml(raw);
    if (trimCopy(stripTags(heading)).empty()) return "";

    return "<div class=\"chapter-heading\">" + postProcessHtml(heading) + "</div>\n";
}

sword::SWModule* SwordManager::getModule(const std::string& name) const {
    if (!mgr_) return nullptr;
    auto it = mgr_->Modules.find(name.c_str());
    if (it != mgr_->Modules.end()) {
        return it->second;
    }
    return nullptr;
}

void SwordManager::configureFilters(sword::SWModule* mod) {
    // Filters are configured globally in the manager
    // This method can be used for per-module filter adjustments if needed
    (void)mod;
}

std::string SwordManager::postProcessHtml(const std::string& html) const {
    auto ppStart = std::chrono::steady_clock::now();
    bool cacheHit = false;
    bool bypassed = false;

    auto cacheIt = postProcessCache_.find(html);
    if (cacheIt != postProcessCache_.end()) {
        cacheHit = true;
        postProcessLru_.splice(postProcessLru_.begin(),
                               postProcessLru_,
                               cacheIt->second.lruIt);
        if (perf::enabled()) {
            double ms = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - ppStart).count();
            if (ms > 1.0) {
                perf::logf("SwordManager::postProcessHtml hit len=%zu: %.3f ms",
                           html.size(), ms);
            }
        }
        return cacheIt->second.value;
    }

    auto cacheStore = [this](const std::string& key, const std::string& value) {
        auto it = postProcessCache_.find(key);
        if (it != postProcessCache_.end()) {
            it->second.value = value;
            postProcessLru_.splice(postProcessLru_.begin(),
                                   postProcessLru_,
                                   it->second.lruIt);
            return;
        }

        auto [inserted, ok] = postProcessCache_.emplace(key, PostProcessCacheEntry{
            value, {}
        });
        postProcessLru_.push_front(&inserted->first);
        inserted->second.lruIt = postProcessLru_.begin();

        if (postProcessCache_.size() > kPostProcessCacheLimit) {
            const std::string* evictKey = postProcessLru_.back();
            postProcessCache_.erase(*evictKey);
            postProcessLru_.pop_back();
        }
    };

    if (!mayContainMorphOrStrongsMarkup(html)) {
        bypassed = true;
        cacheStore(html, html);
        if (perf::enabled()) {
            double ms = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - ppStart).count();
            if (ms > 1.0) {
                perf::logf("SwordManager::postProcessHtml bypass len=%zu: %.3f ms",
                           html.size(), ms);
            }
        }
        return html;
    }

    std::string out;
    out.reserve(html.size() + 32);
    OutputTarget lastTarget;
    bool prevPlainSpace = false;

    size_t pos = 0;
    while (pos < html.size()) {
        if (html[pos] != '<') {
            size_t nextTag = html.find('<', pos);
            size_t end = (nextTag == std::string::npos) ? html.size() : nextTag;
            appendSanitizedText(out,
                                std::string_view(html).substr(pos, end - pos),
                                lastTarget,
                                prevPlainSpace);
            pos = end;
            continue;
        }

        size_t tagEnd = std::string::npos;
        std::string tagName;
        bool isClosing = false;
        bool isSelfClosing = false;
        if (!parseTag(html, pos, tagEnd, tagName, isClosing, isSelfClosing)) {
            appendSanitizedText(out,
                                std::string_view(html).substr(pos, 1),
                                lastTarget,
                                prevPlainSpace);
            ++pos;
            continue;
        }

        std::string rawTag = html.substr(pos, tagEnd - pos + 1);
        if (!isClosing && isInlineStrongMarkerTag(rawTag, tagName)) {
            pos = tagEnd + 1;
            continue;
        }

        if (!isClosing && rawTag == kTransliterationOpenTag) {
            const size_t closePos = html.find("</span>", tagEnd + 1);
            if (closePos != std::string::npos) {
                const size_t blockEnd = closePos + 7; // strlen("</span>")
                addTransliterationToTarget(out, lastTarget,
                                           html.substr(pos, blockEnd - pos));
                pos = blockEnd;
                continue;
            }
        }

        if (!isClosing && tagName == "ruby") {
            std::string word;
            std::string gloss;
            const size_t blockEnd = parseGlossedWord(html, pos, word, gloss);
            if (blockEnd != std::string::npos) {
                // Any Strong's and morphology codes that follow are added to
                // this same wrapper, below the gloss.
                const size_t start = out.size();
                std::string wrapped = buildWordSpanOpenTag(HoverMeta{}) + word;
                if (!gloss.empty()) {
                    wrapped += "<span class=\"verdad-inline-marker gloss-marker\">" +
                               gloss + "</span>";
                }
                wrapped += "</span>";
                appendCollapsedHtmlFragment(out, wrapped, prevPlainSpace);
                lastTarget.start = start;
                lastTarget.end = out.size();
                lastTarget.valid = true;
                pos = blockEnd;
                continue;
            }
        }

        if (!isClosing && tagName == "w") {
            size_t closePos = findNoCase(html, "</w", tagEnd + 1);
            if (closePos != std::string::npos) {
                size_t closeEnd = std::string::npos;
                std::string closeName;
                bool closeIsClosing = false;
                bool closeIsSelfClosing = false;
                if (parseTag(html, closePos, closeEnd, closeName,
                             closeIsClosing, closeIsSelfClosing) &&
                    closeIsClosing && closeName == "w") {
                    std::string content =
                        html.substr(tagEnd + 1, closePos - (tagEnd + 1));
                    HoverMeta meta = extractMetaFromWTag(rawTag);

                    if (!meta.empty()) {
                        size_t start = out.size();
                        const std::string openTag = buildWordSpanOpenTag(meta);
                        appendCollapsedHtmlFragment(out, openTag, prevPlainSpace);
                        appendCollapsedHtmlFragment(out, content, prevPlainSpace);
                        appendCollapsedHtmlFragment(out, "</span>", prevPlainSpace);
                        lastTarget.start = start;
                        lastTarget.end = out.size();
                        lastTarget.valid = true;
                    } else {
                        appendCollapsedHtmlFragment(out, content, prevPlainSpace, &lastTarget);
                    }

                    pos = closeEnd + 1;
                    continue;
                }
            }

            appendCollapsedHtmlFragment(out, rawTag, prevPlainSpace);
            pos = tagEnd + 1;
            continue;
        }

        if (!isClosing && tagName == "small") {
            size_t closePos = findNoCase(html, "</small>", tagEnd + 1);
            if (closePos != std::string::npos) {
                size_t blockEnd = closePos + 8; // strlen("</small>")
                std::string block = html.substr(pos, blockEnd - pos);

                HoverMeta blockMeta;
                bool isMarkerBlock = parseSmallBlockMeta(block, blockMeta);
                if (isMarkerBlock) {
                    applyMetaToTarget(out, lastTarget, blockMeta);
                    bool handledMarker = false;
                    if (!blockMeta.strong.empty()) {
                        handledMarker = refreshStrongsMarkerOnTarget(out, lastTarget);
                        if (!handledMarker) {
                            const std::string markerHtml = buildStrongsMarkerHtml(blockMeta);
                            appendCollapsedHtmlFragment(out, markerHtml, prevPlainSpace);
                            handledMarker = !markerHtml.empty();
                        }
                    }
                    if (!blockMeta.morph.empty()) {
                        const HoverMeta morphOnly{"", blockMeta.morph};
                        const std::string markerHtml =
                            buildInlineMarkerHtml(block, morphOnly);
                        if (!appendInlineMarkerToTarget(out, lastTarget, markerHtml)) {
                            appendCollapsedHtmlFragment(out, markerHtml, prevPlainSpace);
                        }
                        handledMarker = handledMarker || !markerHtml.empty();
                    }
                    if (!handledMarker) {
                        const std::string markerHtml =
                            buildInlineMarkerHtml(block, blockMeta);
                        if (!appendInlineMarkerToTarget(out, lastTarget, markerHtml)) {
                            appendCollapsedHtmlFragment(out, markerHtml, prevPlainSpace);
                        }
                    }
                } else {
                    appendCollapsedHtmlFragment(out, block, prevPlainSpace, &lastTarget);
                }

                pos = blockEnd;
                continue;
            }

            appendCollapsedHtmlFragment(out, rawTag, prevPlainSpace);
            pos = tagEnd + 1;
            continue;
        }

        if (!isClosing && tagName == "a") {
            std::string href;
            bool hasHref = extractAttributeValue(rawTag, "href", href);
            bool isStrongLink = false;
            bool isMorphLink = false;
            HoverMeta linkMeta;
            if (hasHref) {
                extractHrefMeta(href, linkMeta, &isStrongLink, &isMorphLink);
            }

            bool isSpecialLink = isStrongLink || isMorphLink;
            if (isSpecialLink) {
                size_t closePos = findNoCase(html, "</a>", tagEnd + 1);
                if (closePos != std::string::npos) {
                    size_t afterClose = closePos + 4; // strlen("</a>")
                    std::string inner =
                        html.substr(tagEnd + 1, closePos - (tagEnd + 1));
                    std::string plainInner = trimCopy(stripTags(inner));
                    bool codeText =
                        (isStrongLink && looksLikeStrongsDisplay(plainInner)) ||
                        (isMorphLink && looksLikeMorphDisplay(plainInner));

                    if (!linkMeta.empty() && !inner.empty() && !codeText) {
                        size_t start = out.size();
                        const std::string openTag = buildWordSpanOpenTag(linkMeta);
                        appendCollapsedHtmlFragment(out, openTag, prevPlainSpace);
                        appendCollapsedHtmlFragment(out, inner, prevPlainSpace);
                        appendCollapsedHtmlFragment(out, "</span>", prevPlainSpace);
                        lastTarget.start = start;
                        lastTarget.end = out.size();
                        lastTarget.valid = true;
                    } else {
                        if (!linkMeta.empty()) {
                            applyMetaToTarget(out, lastTarget, linkMeta);
                            if (codeText) {
                                bool handledMarker = false;
                                if (!linkMeta.strong.empty()) {
                                    handledMarker = refreshStrongsMarkerOnTarget(out, lastTarget);
                                    if (!handledMarker) {
                                        const std::string markerHtml =
                                            buildStrongsMarkerHtml(linkMeta);
                                        appendCollapsedHtmlFragment(out, markerHtml, prevPlainSpace);
                                        handledMarker = !markerHtml.empty();
                                    }
                                }
                                if (!linkMeta.morph.empty()) {
                                    const HoverMeta morphOnly{"", linkMeta.morph};
                                    const std::string markerHtml =
                                        buildInlineMarkerHtml(inner, morphOnly);
                                    if (!appendInlineMarkerToTarget(out, lastTarget, markerHtml)) {
                                        appendCollapsedHtmlFragment(out, markerHtml, prevPlainSpace);
                                    }
                                    handledMarker = handledMarker || !markerHtml.empty();
                                }
                                if (!handledMarker) {
                                    const std::string markerHtml =
                                        buildInlineMarkerHtml(inner, linkMeta);
                                    if (!appendInlineMarkerToTarget(out, lastTarget, markerHtml)) {
                                        appendCollapsedHtmlFragment(out, markerHtml, prevPlainSpace);
                                    }
                                }
                            }
                        } else if (!inner.empty() && !codeText) {
                            appendCollapsedHtmlFragment(out, inner, prevPlainSpace, &lastTarget);
                        }
                    }

                    pos = afterClose;
                    continue;
                }
            }
        }

        appendCollapsedHtmlFragment(out, rawTag, prevPlainSpace);
        pos = tagEnd + 1;
    }

    out = attachTrailingPunctuationToWordWrappers(out);
    cacheStore(html, out);
    if (perf::enabled()) {
        double ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - ppStart).count();
        if (ms > 1.0) {
            perf::logf("SwordManager::postProcessHtml miss len=%zu out=%zu cacheHit=%d bypass=%d: %.3f ms",
                       html.size(), out.size(), cacheHit ? 1 : 0, bypassed ? 1 : 0, ms);
        }
    }
    return out;
}

ModuleInfo SwordManager::buildModuleInfo(sword::SWModule* mod) const {
    ModuleInfo info;
    info.name = mod->getName();
    info.description = localizedModuleConfigEntry(mod, "Description");
    if (info.description.empty()) {
        info.description = safeConfigEntry(mod->getDescription());
    }
    info.type = mod->getType();

    auto lang = mod->getLanguage();
    info.language = lang ? lang : "en";
    info.abbreviation = moduleConfigEntry(mod, "Abbreviation");
    info.version = moduleConfigEntry(mod, "Version");
    info.markup = moduleConfigEntry(mod, "SourceType");
    info.category = moduleConfigEntry(mod, "Category");
    info.aboutHtml = formattedModuleConfigEntryHtml(mod, "About");
    info.distributionLicense = moduleConfigEntry(mod, "DistributionLicense");
    info.textSource = moduleConfigEntry(mod, "TextSource");
    info.featureLabels = moduleFeatureLabels(mod);

    info.hasStrongs = moduleHasFeature(mod, "StrongsNumbers") ||
                      std::find(info.featureLabels.begin(),
                                info.featureLabels.end(),
                                "Strong's numbers") != info.featureLabels.end();
    info.hasMorph = std::find(info.featureLabels.begin(),
                              info.featureLabels.end(),
                              "Morphological tags") != info.featureLabels.end();
    info.isGreekLexicon = isStrongsLexicon(mod, info, "GreekDef", "Greek");
    info.isHebrewLexicon = isStrongsLexicon(mod, info, "HebrewDef", "Hebrew");

    return info;
}

} // namespace verdad
