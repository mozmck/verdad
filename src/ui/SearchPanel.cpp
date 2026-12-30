#include "ui/SearchPanel.h"
#include "app/VerdadApp.h"
#include "app/BookNames.h"
#include "app/Translations.h"
#include "ui/MainWindow.h"
#include "ui/LeftPane.h"
#include "ui/BiblePane.h"
#include "ui/BidiLayout.h"
#include "ui/ModuleChoiceUtils.h"
#include "ui/VerseReferenceSort.h"
#include "ui/VerseListCopyMenu.h"
#include "ui/WrappingChoice.h"
#include "reading/DateUtils.h"
#include "search/SearchIndexer.h"
#include "search/SearchSnippet.h"
#include "search/SmartSearch.h"
#include "sword/SwordManager.h"

#include <FL/Fl.H>
#include <FL/fl_ask.H>
#include <FL/Fl_Hold_Browser.H>
#include <FL/Fl_Tabs.H>
#include <FL/fl_draw.H>


#include <algorithm>
#include <cctype>
#include <map>
#include <regex>
#include <sstream>
#include <unordered_set>

namespace verdad {
class SearchResultBrowser : public Fl_Hold_Browser {
public:
    SearchResultBrowser(SearchPanel* owner, int X, int Y, int W, int H)
        : Fl_Hold_Browser(X, Y, W, H)
        , owner_(owner) {}

    int item_height(void* item) const override;
    int item_width(void* item) const override;
    void item_draw(void* item, int X, int Y, int W, int H) const override;

    int handle(int event) override {
        if (event == FL_PUSH) {
            int button = Fl::event_button();
            if (button == FL_RIGHT_MOUSE) {
                pressedLine_ = 0;
                if (owner_) {
                    owner_->showVerseListContextMenu(Fl::event_x(), Fl::event_y());
                }
                return 1;
            }
            if (button == FL_LEFT_MOUSE || button == FL_MIDDLE_MOUSE) {
                pressedLine_ = lineAtEvent();
            } else {
                pressedLine_ = 0;
            }
        }

        const int button = (event == FL_RELEASE) ? Fl::event_button() : 0;
        const int line = (event == FL_RELEASE) ? lineAtEvent() : 0;
        const bool isDoubleClick = (event == FL_RELEASE) ? (Fl::event_clicks() > 0) : false;
        const int handled = Fl_Hold_Browser::handle(event);

        if (event == FL_RELEASE && owner_ &&
            (button == FL_LEFT_MOUSE || button == FL_MIDDLE_MOUSE)) {
            int targetLine = line;
            if (pressedLine_ > 0 && (targetLine <= 0 || targetLine == pressedLine_)) {
                targetLine = pressedLine_;
            }
            owner_->activateResultLine(targetLine > 0 ? targetLine : value(),
                                       button, isDoubleClick);
            pressedLine_ = 0;
            return 1;
        }

        return handled;
    }

    private:
    int lineAtEvent() {
        // Fl_Browser_::find_item expects the window-relative event y-coordinate.
        void* item = find_item(Fl::event_y());
        return item ? lineno(item) : 0;
    }

    SearchPanel* owner_ = nullptr;
    int pressedLine_ = 0;
};

namespace {

constexpr double kPreviewUpdateDelaySec = 0.08;
constexpr double kStatusPollDelaySec = 0.1;
constexpr int kLazySnippetBatchSize = 80;
constexpr int kLazySnippetPrefetchRows = 120;
constexpr size_t kResultBrowserBatchRows = 1500;
constexpr size_t kFullResultMetricsLimit = 5000;
constexpr unsigned char kLazySnippetLoaded = 0;
constexpr unsigned char kLazySnippetUnloaded = 1;
constexpr unsigned char kLazySnippetPending = 2;

const VerdadApp::ThemePalette& currentThemePalette() {
    static const VerdadApp::ThemePalette fallback;
    if (auto* app = VerdadApp::instance()) return app->themePalette();
    return fallback;
}

std::string trimCopy(const std::string& text) {
    size_t start = 0;
    while (start < text.size() &&
           std::isspace(static_cast<unsigned char>(text[start]))) {
        ++start;
    }

    size_t end = text.size();
    while (end > start &&
           std::isspace(static_cast<unsigned char>(text[end - 1]))) {
        --end;
    }

    return text.substr(start, end - start);
}

/// The search index has the references with English names, so a query that is only a
/// reference, such as "Juan 3:16", needs them too. Other words stay as they are.
std::string queryWithEnglishReference(const std::string& query) {
    const std::string english = englishReference(query);
    if (english == query || query.find_first_of("0123456789") == std::string::npos) {
        return query;
    }
    const bool isReference = SwordManager::isValidVerseRef(english) ||
                             SwordManager::isValidVerseRef(english + ":1");
    return isReference ? english : query;
}

std::string normalizeStrongsQuery(const std::string& query) {
    std::string q = trimCopy(query);
    if (q.empty()) return "";

    std::string lower = q;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    if (lower.rfind("strong's:", 0) == 0) {
        q = trimCopy(q.substr(9));
        lower = trimCopy(lower.substr(9));
    } else if (lower.rfind("strongs:", 0) == 0) {
        q = trimCopy(q.substr(8));
        lower = trimCopy(lower.substr(8));
    } else if (lower.rfind("lemma:", 0) == 0) {
        q = trimCopy(q.substr(6));
        lower = trimCopy(lower.substr(6));
    }

    static const std::regex kWhole(R"(^[HhGg]?\d+[A-Za-z]?$)");
    if (std::regex_match(q, kWhole)) return q;

    // Also accept Strong's searches embedded in labels like:
    // "Search Strong's: G3588".
    static const std::regex kToken(R"(([HhGg]?\d+[A-Za-z]?))");
    if (lower.find("strong") != std::string::npos ||
        lower.find("lemma") != std::string::npos) {
        std::smatch m;
        if (std::regex_search(q, m, kToken)) {
            return m[1].str();
        }
    }

    return "";
}

std::string normalizeWordToken(const std::string& raw) {
    auto isWordChar = [](unsigned char c) {
        return std::isalnum(c) || c == '\'' || c == '-' || c >= 0x80;
    };

    size_t start = 0;
    size_t end = raw.size();
    while (start < end) {
        unsigned char uc = static_cast<unsigned char>(raw[start]);
        if (uc >= 0x80 || isWordChar(uc)) break;
        ++start;
    }
    while (end > start) {
        unsigned char uc = static_cast<unsigned char>(raw[end - 1]);
        if (uc >= 0x80 || isWordChar(uc)) break;
        --end;
    }
    return raw.substr(start, end - start);
}

std::vector<std::string> tokenizeWords(const std::string& text) {
    std::vector<std::string> tokens;
    std::unordered_set<std::string> seen;
    std::istringstream ss(text);
    std::string raw;
    while (ss >> raw) {
        std::string token = normalizeWordToken(raw);
        if (token.empty()) continue;
        std::string lower = token;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c) {
                           return static_cast<char>(std::tolower(c));
                       });
        if (seen.insert(lower).second) {
            tokens.push_back(token);
        }
    }
    return tokens;
}

std::string normalizeSmartSearchLanguage(std::string language) {
    std::transform(language.begin(), language.end(), language.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    size_t sep = language.find_first_of("-_");
    if (sep != std::string::npos) {
        language = language.substr(0, sep);
    }
    return language;
}

SearchIndexer::SmartSearchOptions smartSearchOptionsForMode(
    SearchAssistanceMode mode) {
    SearchIndexer::SmartSearchOptions options;
    const int level = static_cast<int>(mode);
    options.spellingCorrection =
        level >= static_cast<int>(SearchAssistanceMode::Spelling);
    options.includeSynonyms =
        level >= static_cast<int>(SearchAssistanceMode::Synonyms);
    options.partialWordMatching =
        level >= static_cast<int>(SearchAssistanceMode::Synonyms);
    options.fuzzyExpansion = mode == SearchAssistanceMode::Smart;
    return options;
}

std::string detectSmartSearchLanguage(
    const std::string& moduleName,
    const std::vector<std::string>& resourceTypes,
    const std::vector<ModuleInfo>& searchableModules) {
    if (!moduleName.empty()) {
        for (const auto& mod : searchableModules) {
            std::string language = normalizeSmartSearchLanguage(mod.language);
            if (mod.name == moduleName &&
                !language.empty() &&
                smart_search::hasSynonymDatabase(language)) {
                return language;
            }
        }
        return "";
    }

    std::unordered_set<std::string> languages;
    for (const auto& mod : searchableModules) {
        std::string resourceType =
            searchResourceTypeTokenForModuleType(mod.type);
        if (!resourceTypes.empty() &&
            std::find(resourceTypes.begin(), resourceTypes.end(), resourceType) ==
                resourceTypes.end()) {
            continue;
        }
        std::string language = normalizeSmartSearchLanguage(mod.language);
        if (language.empty() || !smart_search::hasSynonymDatabase(language)) {
            continue;
        }
        languages.insert(language);
        if (languages.size() > 1) return "";
    }

    return languages.empty() ? "" : *languages.begin();
}

std::vector<std::string> extractStrongsTokens(const std::string& text) {
    std::vector<std::string> terms;
    std::unordered_set<std::string> seen;

    auto addTerm = [&](const std::string& term) {
        std::string token = trimCopy(term);
        if (token.empty()) return;
        for (char& c : token) {
            if (std::isalpha(static_cast<unsigned char>(c))) {
                c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            }
        }
        if (seen.insert(token).second) {
            terms.push_back(token);
        }
    };

    auto addNumericForms = [&](const std::string& digitsRaw,
                               const std::string& suffix) {
        std::string digits = digitsRaw;
        if (digits.empty()) return;

        addTerm(digits + suffix);

        size_t nz = digits.find_first_not_of('0');
        std::string baseDigits = (nz == std::string::npos) ? "0" : digits.substr(nz);
        addTerm(baseDigits + suffix);

        for (int width : {4, 5}) {
            if (static_cast<int>(baseDigits.size()) <= width) {
                addTerm(std::string(width - baseDigits.size(), '0') +
                        baseDigits + suffix);
            }
        }
    };

    static const std::regex kTokenRe(R"(([HhGg]?\d+[A-Za-z]?))");
    auto it = std::sregex_iterator(text.begin(), text.end(), kTokenRe);
    auto end = std::sregex_iterator();
    for (; it != end; ++it) {
        std::string token = trimCopy((*it)[1].str());
        if (token.empty()) continue;

        for (char& c : token) {
            if (std::isalpha(static_cast<unsigned char>(c))) {
                c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            }
        }

        char prefix = 0;
        size_t pos = 0;
        if (std::isalpha(static_cast<unsigned char>(token[0]))) {
            prefix = token[0];
            pos = 1;
        }

        size_t digitStart = pos;
        while (pos < token.size() &&
               std::isdigit(static_cast<unsigned char>(token[pos]))) {
            ++pos;
        }
        if (digitStart == pos) {
            addTerm(token);
            continue;
        }

        std::string digits = token.substr(digitStart, pos - digitStart);
        std::string suffix = token.substr(pos);

        if (prefix == 'H' || prefix == 'G') {
            addTerm(std::string(1, prefix) + digits + suffix);
            addNumericForms(digits, suffix);
            size_t nz = digits.find_first_not_of('0');
            std::string baseDigits = (nz == std::string::npos) ? "0" : digits.substr(nz);
            for (int width : {4, 5}) {
                if (static_cast<int>(baseDigits.size()) <= width) {
                    addTerm(std::string(1, prefix) +
                            std::string(width - baseDigits.size(), '0') +
                            baseDigits + suffix);
                }
            }
        } else {
            addNumericForms(digits, suffix);
            addTerm("H" + digits + suffix);
            addTerm("G" + digits + suffix);
        }
    }

    return terms;
}

constexpr int kResultRefColumnWidth = 100;
constexpr int kResultRefColumnMaxWidth = 360;
constexpr int kResultLinePadding = 4;
constexpr int kResultColumnGap = 8;
constexpr const char* kCurrentBibleModuleToken = "__current_bible__";
constexpr const char* kAllModulesToken = "__all_modules__";

struct MarkupChunk {
    std::string text;
    bool highlight = false;
};

std::string lowerAsciiCopy(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) {
                       return static_cast<char>(std::tolower(c));
                   });
    return text;
}

std::string htmlEscape(const std::string& text) {
    std::string out;
    out.reserve(text.size() + 16);
    for (char c : text) {
        switch (c) {
        case '&':
            out += "&amp;";
            break;
        case '<':
            out += "&lt;";
            break;
        case '>':
            out += "&gt;";
            break;
        case '"':
            out += "&quot;";
            break;
        default:
            out.push_back(c);
            break;
        }
    }
    return out;
}

void appendMarkupChunk(std::vector<MarkupChunk>& chunks,
                       const std::string& text,
                       bool highlight) {
    if (text.empty()) return;
    if (!chunks.empty() && chunks.back().highlight == highlight) {
        chunks.back().text += text;
        return;
    }
    chunks.push_back({text, highlight});
}

std::vector<MarkupChunk> parseHighlightedMarkup(const std::string& markup) {
    std::vector<MarkupChunk> chunks;
    bool highlight = false;

    for (size_t pos = 0; pos < markup.size();) {
        if (markup[pos] != '<') {
            size_t nextTag = markup.find('<', pos);
            size_t end = (nextTag == std::string::npos) ? markup.size() : nextTag;
            appendMarkupChunk(chunks, markup.substr(pos, end - pos), highlight);
            pos = end;
            continue;
        }

        size_t tagEnd = markup.find('>', pos);
        if (tagEnd == std::string::npos) {
            appendMarkupChunk(chunks, markup.substr(pos), highlight);
            break;
        }

        std::string tag = markup.substr(pos, tagEnd - pos + 1);
        std::string lowerTag = lowerAsciiCopy(tag);
        if (lowerTag.rfind("<span", 0) == 0 &&
            lowerTag.find("searchhit") != std::string::npos) {
            highlight = true;
        } else if (lowerTag.rfind("</span", 0) == 0) {
            highlight = false;
        }

        pos = tagEnd + 1;
    }

    return chunks;
}

std::vector<MarkupChunk> normalizeMarkupWhitespace(
    const std::vector<MarkupChunk>& chunks) {
    std::vector<MarkupChunk> normalized;
    bool pendingSpace = false;
    bool spaceHighlight = false;
    bool hasOutput = false;

    for (const auto& chunk : chunks) {
        for (char c : chunk.text) {
            if (std::isspace(static_cast<unsigned char>(c))) {
                if (hasOutput) {
                    pendingSpace = true;
                    spaceHighlight = chunk.highlight;
                }
                continue;
            }

            if (pendingSpace) {
                appendMarkupChunk(normalized, " ", spaceHighlight);
                pendingSpace = false;
            }

            appendMarkupChunk(normalized, std::string(1, c), chunk.highlight);
            hasOutput = true;
        }
    }

    return normalized;
}

/// Split a highlighted line into pieces that each run in one direction, in
/// left-to-right screen order. fl_draw() only orders text within one piece, so
/// without this a hit inside a Hebrew line would scramble the words around it.
std::vector<MarkupChunk> chunksInVisualOrder(const std::vector<MarkupChunk>& chunks) {
    if (chunks.size() < 2) return chunks;

    std::string line;
    for (const auto& chunk : chunks) line += chunk.text;
    const BidiParagraph bidi = resolveBidiParagraph(line);
    if (bidi.levels.empty()) return chunks;

    std::vector<MarkupChunk> pieces;
    std::vector<unsigned char> levels;
    size_t pos = 0;
    for (const auto& chunk : chunks) {
        for (char c : chunk.text) {
            const unsigned char level = bidi.levels[pos++];
            if (pieces.empty() || levels.back() != level ||
                pieces.back().highlight != chunk.highlight) {
                pieces.push_back({"", chunk.highlight});
                levels.push_back(level);
            }
            pieces.back().text.push_back(c);
        }
    }

    std::vector<MarkupChunk> ordered;
    ordered.reserve(pieces.size());
    for (int index : bidiVisualOrder(levels)) {
        MarkupChunk& piece = pieces[static_cast<size_t>(index)];
        if (levels[static_cast<size_t>(index)] % 2 != 0) {
            piece.text = rtlTextForDrawing(piece.text);
        }
        ordered.push_back(std::move(piece));
    }
    return ordered;
}

void drawMarkupChunks(const std::vector<MarkupChunk>& chunks,
                      int X, int Y, int W, int H,
                      Fl_Color fg,
                      Fl_Color highlightBg,
                      Fl_Color highlightFg) {
    fl_push_clip(X, Y, W, H);
    fl_color(fg);

    int cursorX = X;
    const int baseline = Y + ((H + fl_height()) / 2) - fl_descent();
    for (const auto& chunk : chunksInVisualOrder(chunks)) {
        if (chunk.text.empty()) continue;

        int chunkWidth = static_cast<int>(fl_width(chunk.text.c_str()));
        if (chunk.highlight) {
            fl_color(highlightBg);
            fl_rectf(cursorX - 1, Y + 2, chunkWidth + 2, std::max(0, H - 4));
            fl_color(highlightFg);
        } else {
            fl_color(fg);
        }

        fl_draw(chunk.text.c_str(), cursorX, baseline);
        cursorX += chunkWidth;
        if (cursorX >= X + W) break;
    }

    fl_pop_clip();
}

void markRange(std::vector<bool>& mask, size_t start, size_t end) {
    if (start >= end || start >= mask.size()) return;
    end = std::min(end, mask.size());
    for (size_t i = start; i < end; ++i) {
        mask[i] = true;
    }
}

void markRegexMatches(std::vector<bool>& mask,
                      const std::string& text,
                      const std::regex& re) {
    auto begin = std::sregex_iterator(text.begin(), text.end(), re);
    auto end = std::sregex_iterator();
    for (auto it = begin; it != end; ++it) {
        size_t pos = static_cast<size_t>((*it).position());
        size_t len = static_cast<size_t>((*it).length());
        if (len == 0) continue;
        markRange(mask, pos, pos + len);
    }
}

std::string wrapHighlightMask(const std::string& text,
                              const std::vector<bool>& mask) {
    if (text.empty() || mask.empty()) return text;

    std::string out;
    out.reserve(text.size() + 32);
    bool inHighlight = false;
    for (size_t i = 0; i < text.size(); ++i) {
        bool shouldHighlight = i < mask.size() && mask[i];
        if (shouldHighlight && !inHighlight) {
            out += "<span class=\"searchhit\">";
            inHighlight = true;
        } else if (!shouldHighlight && inHighlight) {
            out += "</span>";
            inHighlight = false;
        }
        out.push_back(text[i]);
    }
    if (inHighlight) out += "</span>";
    return out;
}

std::string highlightPlainSnippetMarkup(
    const std::string& text,
    const std::vector<std::string>& terms,
    const std::string& phrase,
    const std::regex* regexPattern,
    bool phraseMode,
    bool cropToSnippet = false) {

    if (text.empty()) return "";

    std::vector<bool> mask(text.size(), false);
    if (regexPattern) {
        markRegexMatches(mask, text, *regexPattern);
    } else if (phraseMode && !phrase.empty()) {
        smart_search::markTerms(mask, text, {phrase}, false);
        if (std::find(mask.begin(), mask.end(), true) == mask.end()) {
            smart_search::markTerms(mask, text, terms, true);
        }
    } else {
        smart_search::markTerms(mask, text, terms, true);
    }

    if (cropToSnippet) {
        return search_snippet::buildHighlightedMarkup(text, mask);
    }
    return wrapHighlightMask(text, mask);
}

bool extractTagAttribute(const std::string& tag,
                         const std::string& name,
                         std::string& valueOut) {
    std::string lowerTag = lowerAsciiCopy(tag);
    std::string needle = lowerAsciiCopy(name) + "=";
    size_t pos = lowerTag.find(needle);
    if (pos == std::string::npos) return false;

    size_t valueStart = pos + needle.size();
    if (valueStart >= tag.size()) return false;

    char quote = tag[valueStart];
    if (quote == '"' || quote == '\'') {
        ++valueStart;
        size_t end = tag.find(quote, valueStart);
        if (end == std::string::npos) return false;
        valueOut = tag.substr(valueStart, end - valueStart);
        return true;
    }

    size_t end = valueStart;
    while (end < tag.size() &&
           !std::isspace(static_cast<unsigned char>(tag[end])) &&
           tag[end] != '>') {
        ++end;
    }
    valueOut = tag.substr(valueStart, end - valueStart);
    return !valueOut.empty();
}

bool classListHasToken(const std::string& classList,
                       const std::string& token) {
    std::istringstream ss(classList);
    std::string part;
    while (ss >> part) {
        if (part == token) return true;
    }
    return false;
}

std::string addClassTokenToTag(const std::string& tag,
                               const std::string& token) {
    std::string classes;
    if (extractTagAttribute(tag, "class", classes)) {
        if (classListHasToken(classes, token)) return tag;

        size_t pos = lowerAsciiCopy(tag).find("class=");
        if (pos == std::string::npos) return tag;
        size_t valueStart = pos + 6;
        if (valueStart >= tag.size()) return tag;
        char quote = tag[valueStart];
        if (quote != '"' && quote != '\'') return tag;
        ++valueStart;
        size_t valueEnd = tag.find(quote, valueStart);
        if (valueEnd == std::string::npos) return tag;

        std::string out = tag;
        out.insert(valueEnd, " " + token);
        return out;
    }

    size_t insertPos = tag.rfind('>');
    if (insertPos == std::string::npos) return tag;
    std::string out = tag;
    out.insert(insertPos, " class=\"" + token + "\"");
    return out;
}

bool strongsAttrMatches(const std::string& attr,
                        const std::vector<std::string>& queryTokens) {
    if (attr.empty() || queryTokens.empty()) return false;

    std::unordered_set<std::string> wanted;
    for (const auto& token : queryTokens) {
        wanted.insert(lowerAsciiCopy(token));
    }

    size_t start = 0;
    while (start <= attr.size()) {
        size_t end = attr.find('|', start);
        std::string token = attr.substr(start, end - start);
        token = trimCopy(token);
        if (!token.empty() && wanted.count(lowerAsciiCopy(token)) != 0) {
            return true;
        }
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return false;
}

int resultRefColumnLimit(int browserWidth) {
    const int proportionalLimit = browserWidth > 0
        ? (browserWidth * 2) / 5
        : kResultRefColumnMaxWidth;
    return std::max(kResultRefColumnWidth,
                    std::min(kResultRefColumnMaxWidth, proportionalLimit));
}

int boundedResultRefColumnWidth(int measuredWidth, int browserWidth) {
    return std::clamp(measuredWidth,
                      kResultRefColumnWidth,
                      resultRefColumnLimit(browserWidth));
}

std::string searchingText(int percent) {
    return tr("(searching {percent}%)", {{"percent", std::to_string(percent)}});
}

/// Short enough for the line above the results.
std::string shortened(const std::string& text) {
    return reading::addEllipsis(text, 67);
}

} // namespace

int SearchResultBrowser::item_height(void* item) const {
    return Fl_Hold_Browser::item_height(item);
}

int SearchResultBrowser::item_width(void* item) const {
    if (!owner_) return w();
    int line = lineno(item);
    if (line <= 0) return w();
    return std::max(w(), owner_->resultLineWidth(line));
}

void SearchResultBrowser::item_draw(void* item,
                                    int X, int Y, int W, int H) const {
    const auto& palette = currentThemePalette();
    const bool selected = item_selected(item) != 0;
    Fl_Color bg = selected ? selection_color() : color();
    Fl_Color fg = fl_contrast(textcolor(), bg);
    Fl_Color highlightBg = palette.highlightBackground;
    Fl_Color highlightFg = palette.highlightText;

    fl_color(bg);
    fl_rectf(X, Y, W, H);

    if (!owner_) return;

    int line = lineno(item);
    if (line <= 0 || line > static_cast<int>(owner_->results_.size())) return;
    if (line > static_cast<int>(owner_->resultDisplayKeys_.size())) return;

    fl_font(textfont(), textsize());

    const std::string& refLabel = owner_->resultDisplayKeys_[line - 1];
    const int refColumnWidth = owner_->resultRefColumnWidth_;
    const auto refChunks = normalizeMarkupWhitespace(
        parseHighlightedMarkup(refLabel));
    drawMarkupChunks(refChunks,
                     X + kResultLinePadding,
                     Y, refColumnWidth - kResultLinePadding, H,
                     fg, highlightBg, highlightFg);

    const std::string& snippetMarkup = owner_->results_[line - 1].text;
    if (snippetMarkup.empty()) return;

    int snippetX = X + refColumnWidth + kResultColumnGap;
    int snippetW = std::max(0, W - (snippetX - X) - kResultLinePadding);
    if (snippetW <= 0) return;

    const auto snippetChunks = normalizeMarkupWhitespace(
        parseHighlightedMarkup(snippetMarkup));
    drawMarkupChunks(snippetChunks, snippetX, Y, snippetW, H,
                     fg, highlightBg, highlightFg);
}

SearchPanel::SearchPanel(VerdadApp* app, int X, int Y, int W, int H)
    : Fl_Group(X, Y, W, H)
    , app_(app)
    , targetChoice_(nullptr)
    , moduleChoice_(nullptr)
    , resourceTypeChoice_(nullptr)
    , bibleScopeChoice_(nullptr)
    , searchType_(nullptr)
    , sortChoice_(nullptr)
    , resultStatus_(nullptr)
    , searchProgress_(nullptr)
    , resultBrowser_(nullptr) {

    begin();

    int padding = 2;
    int choiceH = 25;
    int colGap = 2;
    int colW = (W - 2 * padding - colGap) / 2;

    int cy = Y + padding;

    targetChoice_ = new WrappingChoice(X + padding, cy, colW, choiceH);
    targetChoice_->add(tr("Bible only"));
    targetChoice_->add(tr("Library only"));
    targetChoice_->add(tr("All resources"));
    targetChoice_->value(0);
    targetChoice_->tooltip(tr("Search in: Bibles, the other resources, or all"));
    targetChoice_->callback(onFilterChoiceChanged, this);

    moduleChoice_ = new WrappingChoice(X + padding + colW + colGap, cy, colW, choiceH);
    moduleChoice_->tooltip(tr("Module: search only this one"));
    moduleChoice_->callback(onFilterChoiceChanged, this);

    cy += choiceH + padding;

    resourceTypeChoice_ = new WrappingChoice(X + padding, cy, colW, choiceH);
    resourceTypeChoice_->tooltip(tr("Type of the resources to search"));
    resourceTypeChoice_->callback(onFilterChoiceChanged, this);

    searchType_ = new WrappingChoice(X + padding + colW + colGap, cy, colW, choiceH);
    searchType_->add(tr("Multi-word"));
    searchType_->add(tr("Exact phrase"));
    searchType_->add(tr("Regex"));
    searchType_->value(0);
    searchType_->tooltip(tr("Match: how the words are searched.\n\n"
                            "Multi-word: rail* finds rail, railing, railer, etc.\n"
                            "Regex: use \\brail\\w* for words starting with rail."));

    cy += choiceH + padding;

    bibleScopeChoice_ = new WrappingChoice(X + padding, cy, colW, choiceH);
    bibleScopeChoice_->tooltip(tr("Scope: the part of the Bible to search"));
    bibleScopeChoice_->callback(onFilterChoiceChanged, this);

    sortChoice_ = new WrappingChoice(X + padding + colW + colGap, cy, colW, choiceH);
    sortChoice_->add(tr("Relevance"));
    sortChoice_->add(tr("Canonical"));
    sortChoice_->add(tr("By module"));
    sortChoice_->value(app_ ? static_cast<int>(app_->searchSettings().resultSort) : 0);
    sortChoice_->tooltip(tr("Sort: the order of the results"));
    sortChoice_->callback(onSortChoiceChanged, this);

    cy += choiceH + padding;

    resultStatus_ = new Fl_Box(X + padding, cy, W - 2 * padding, 20);
    resultStatus_->box(FL_THIN_DOWN_BOX);
    resultStatus_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);

    searchProgress_ = new Fl_Progress(X + padding, cy, W - 2 * padding, 20);
    searchProgress_->box(FL_THIN_DOWN_BOX);
    searchProgress_->color(FL_BACKGROUND2_COLOR, FL_DARK_GREEN);
    searchProgress_->minimum(0.0f);
    searchProgress_->maximum(1.0f);
    searchProgress_->value(0.0f);
    searchProgress_->hide();

    cy += 20 + padding;

    // Result list (occupies full area below selectors).
    resultBrowser_ = new SearchResultBrowser(this, X + padding, cy,
                                             W - 2 * padding, H - (cy - Y) - padding);
    static int widths[] = { 100, 0 };  // widths for each column
    resultBrowser_->column_widths(widths); // assign array to widget
    resultBrowser_->has_scrollbar(Fl_Browser_::BOTH);
    resultBrowser_->linespacing(app_ ? app_->appearanceSettings().browserLineSpacing : 0);
    // Preview updates should follow selection changes, but navigation/opening
    // is handled directly from mouse-release events in SearchResultBrowser.
    resultBrowser_->when(FL_WHEN_CHANGED);
    resultBrowser_->callback(onResultSelect, this);

    const auto addLabel = [this](const char* text, Fl_Choice* choice, int row, int column) {
        auto* box = new Fl_Box(choice->x(), choice->y(), 10, choice->h(), text);
        box->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        box->hide();
        filterLabels_.push_back({box, choice, row, column});
    };
    addLabel(tr("In:"), targetChoice_, 0, 0);
    addLabel(tr("Module:"), moduleChoice_, 0, 1);
    addLabel(tr("Type:"), resourceTypeChoice_, 1, 0);
    addLabel(tr("Match:"), searchType_, 1, 1);
    addLabel(tr("Scope:"), bibleScopeChoice_, 2, 0);
    addLabel(tr("Sort:"), sortChoice_, 2, 1);

    end();
    resizable(resultBrowser_);

    populateResourceTypes();
    populateBibleScopes();
    populateModules();
    updateFilterControls();

    if (app_ && app_->searchIndexer()) {
        indexingIndicatorActive_ = true;
        Fl::add_timeout(kStatusPollDelaySec, onIndexingPoll, this);
        updateIndexingIndicator();
    }
}

void SearchPanel::resize(int X, int Y, int W, int H) {
    Fl_Group::resize(X, Y, W, H);
    layoutChildren();
}

void SearchPanel::draw() {
    // The font is set after the panel was made, and when the settings change.
    if (!filterLabels_.empty() && filterLabels_[0].box->labelsize() != labelFontSize_) {
        layoutChildren();
    }
    Fl_Group::draw();
}

void SearchPanel::layoutChildren() {
    if (filterLabels_.empty() || !resultBrowser_) return;
    constexpr int kPad = 2;
    constexpr int kRowH = 25;
    constexpr int kStatusH = 20;
    /// What a dropdown needs to show the usual names.
    constexpr int kLeastChoiceW = 110;

    labelFontSize_ = filterLabels_[0].box->labelsize();
    const int columnW = std::max(20, (w() - 3 * kPad) / 2);
    int labelW[2] = {0, 0};
    for (const FilterLabel& label : filterLabels_) {
        fl_font(label.box->labelfont(), label.box->labelsize());
        labelW[label.column] = std::max(
            labelW[label.column], static_cast<int>(fl_width(label.box->label())) + 8);
    }
    // All or none: a label for some of them would look like a mistake.
    const int least = kLeastChoiceW * std::max(10, labelFontSize_) / 14;
    const bool showLabels = columnW - std::max(labelW[0], labelW[1]) >= least;

    for (const FilterLabel& label : filterLabels_) {
        const int X = x() + kPad + label.column * (columnW + kPad);
        const int Y = y() + kPad + label.row * (kRowH + kPad);
        const int before = showLabels ? labelW[label.column] : 0;
        if (showLabels) label.box->show();
        else label.box->hide();
        label.box->resize(X, Y, before, kRowH);
        label.choice->resize(X + before, Y, columnW - before, kRowH);
    }

    const int innerW = std::max(20, w() - 2 * kPad);
    int Y = y() + kPad + 3 * (kRowH + kPad);
    if (resultStatus_) resultStatus_->resize(x() + kPad, Y, innerW, kStatusH);
    if (searchProgress_) searchProgress_->resize(x() + kPad, Y, innerW, kStatusH);
    Y += kStatusH + kPad;
    resultBrowser_->resize(x() + kPad, Y, innerW, std::max(20, y() + h() - kPad - Y));
}

SearchPanel::~SearchPanel() {
    cancelPendingResultAppend();
    cancelLazySnippetLoading();
    cancelActiveSearch();
    cancelPendingPreviewUpdate();
    if (indexingIndicatorActive_) {
        Fl::remove_timeout(onIndexingPoll, this);
        indexingIndicatorActive_ = false;
    }
}

void SearchPanel::refresh() {
    populateResourceTypes();
    populateBibleScopes();
    populateModules();
    updateFilterControls();
    updateIndexingIndicator();
    redraw();
}

void SearchPanel::setResultLineSpacing(int pixels) {
    if (!resultBrowser_) return;
    const int spacing = std::clamp(pixels, 0, 16);
    if (resultBrowser_->linespacing() == spacing) return;
    resultBrowser_->linespacing(spacing);
    rebuildResultBrowserItems();
}

void SearchPanel::setResultSort(SearchResultSort sort) {
    if (!sortChoice_) return;
    const int value = std::clamp(static_cast<int>(sort), 0, 2);
    if (sortChoice_->value() == value) return;
    sortChoice_->value(value);
    if (results_.empty()) return;
    std::string canonicalModule;
    if (app_ && app_->mainWindow() && app_->mainWindow()->biblePane()) {
        canonicalModule = trimCopy(app_->mainWindow()->biblePane()->currentModule());
    }
    sortResultsForDisplay(canonicalModule);
    rebuildResultBrowserItems();
}

void SearchPanel::resetResultView() {
    cancelPendingResultAppend();
    pendingPreviewModule_.clear();
    pendingPreviewKey_.clear();
    pendingPreviewResourceType_.clear();
    pendingPreviewTitle_.clear();
    lastPreviewModule_.clear();
    lastPreviewKey_.clear();
    resultDisplayKeys_.clear();
    resultLineWidths_.clear();
    displayedResultCount_ = 0;
    singleModuleResultLabels_ = false;
    lazySnippetContext_ = LazySnippetContext{};
    lazySnippetStates_.clear();
    resultRefColumnWidth_ = kResultRefColumnWidth;
    results_.clear();
    if (resultBrowser_) {
        resultBrowser_->clear();
        resultBrowser_->value(0);
    }
    statusResultCountOverride_ = -1;
    if (searchProgress_) {
        searchProgress_->value(searchProgress_->minimum());
        searchProgress_->copy_label("");
        searchProgress_->hide();
    }
    setResultCountLabel();
}

void SearchPanel::finalizeSearchResults(const std::string& moduleName,
                                        bool usedIndexer,
                                        bool usedDirectFallback,
                                        bool indexingPending,
                                        bool fallbackDeferred) {
    statusResultCountOverride_ = -1;
    sortResultsForDisplay(moduleName);

    resultDisplayKeys_.assign(results_.size(), "");
    rebuildResultBrowserItems();

    std::string labelSuffix;
    if (usedDirectFallback) {
        labelSuffix += tr("(direct scan)");
    }
    if (indexingPending) {
        if (!labelSuffix.empty()) labelSuffix += " ";
        labelSuffix += tr("(indexing...)");
    }
    if (fallbackDeferred) {
        if (!labelSuffix.empty()) labelSuffix += " ";
        labelSuffix += tr("(waiting for module index)");
    }
    std::string summary = resultSummarySuffix();
    if (!summary.empty()) {
        if (!labelSuffix.empty()) labelSuffix += " ";
        labelSuffix += summary;
    }
    setResultCountLabel(labelSuffix);

    SearchIndexer* indexer = app_ ? app_->searchIndexer() : nullptr;
    if (indexer && indexingPending) {
        startIndexingIndicator(moduleName);
    } else {
        stopIndexingIndicator();
    }

    if (app_ && app_->mainWindow()) {
        std::string mod = trimCopy(moduleName);
        const std::string count =
            trn("{n} result", "{n} results", static_cast<long long>(results_.size()));
        if (usedDirectFallback) {
            SearchIndexer* indexer = app_ ? app_->searchIndexer() : nullptr;
            std::string notice;
            if (indexer && !indexer->indexBackendAvailable()) {
                notice = indexer->backendStatusMessage();
                if (notice.empty()) {
                    notice = tr("Search index unavailable; using slower direct scan.");
                }
            } else if (indexingPending) {
                notice = tr("Search index still building; using slower direct scan.");
            } else {
                notice = tr("Using slower direct scan for this search.");
            }
            app_->mainWindow()->showTransientStatus(notice + " " + count + ".", 3.6);
        } else {
            app_->mainWindow()->showTransientStatus(
                (mod.empty() ? std::string(tr("Search"))
                             : tr("Search ({module})", {{"module", mod}})) + ": " + count,
                2.6);
        }
    }

    requestLazySnippetsForVisibleResults();
    redraw();
}

void SearchPanel::cancelActiveSearch() {
    cancelAsyncSearch_.store(true);
    if (searchThread_.joinable()) {
        searchThread_.join();
    }
    cancelAsyncSearch_.store(false);

    std::lock_guard<std::mutex> lock(asyncSearchMutex_);
    asyncSearchState_ = AsyncSearchState{};
}

void SearchPanel::cancelLazySnippetLoading() {
    cancelLazySnippets_.store(true);
    if (lazySnippetThread_.joinable()) {
        lazySnippetThread_.join();
    }
    cancelLazySnippets_.store(false);

    std::lock_guard<std::mutex> lock(lazySnippetMutex_);
    lazySnippetWorkerActive_ = false;
    lazySnippetUpdates_.clear();
    ++lazySnippetGeneration_;
    lazySnippetContext_ = LazySnippetContext{};
    lazySnippetStates_.clear();
}

void SearchPanel::cancelPendingResultAppend() {
    if (!resultAppendScheduled_) return;
    Fl::remove_timeout(onDeferredResultAppend, this);
    resultAppendScheduled_ = false;
}

void SearchPanel::prepareLazySnippetLoading(const LazySnippetContext& context) {
    lazySnippetContext_ = context;
    if (!lazySnippetContext_.active || results_.empty()) {
        lazySnippetStates_.clear();
        return;
    }

    lazySnippetStates_.assign(results_.size(), kLazySnippetUnloaded);
    for (size_t i = 0; i < results_.size(); ++i) {
        if (!results_[i].text.empty()) {
            lazySnippetStates_[i] = kLazySnippetLoaded;
        }
    }
}

void SearchPanel::requestLazySnippetsForVisibleResults() {
    if (!lazySnippetContext_.active || !resultBrowser_) return;
    if (lazySnippetStates_.size() != results_.size()) return;

    SearchIndexer* indexer = app_ ? app_->searchIndexer() : nullptr;
    if (!indexer) return;

    if (lazySnippetThread_.joinable()) {
        bool workerActive = false;
        {
            std::lock_guard<std::mutex> lock(lazySnippetMutex_);
            workerActive = lazySnippetWorkerActive_;
        }
        if (workerActive) return;
        lazySnippetThread_.join();
    }

    const int lineHeight = std::max(1, resultBrowser_->textsize() +
                                       resultBrowser_->linespacing() + 4);
    const int visibleRows = std::max(20, resultBrowser_->h() / lineHeight + 4);
    const int topLine = std::max(1, resultBrowser_->topline());
    const int selectedLine = resultBrowser_->value();

    std::vector<size_t> indexes;
    indexes.reserve(kLazySnippetBatchSize);

    auto addIndex = [&](int oneBasedLine) {
        if (oneBasedLine <= 0 ||
            oneBasedLine > static_cast<int>(lazySnippetStates_.size())) {
            return;
        }
        size_t index = static_cast<size_t>(oneBasedLine - 1);
        if (lazySnippetStates_[index] != kLazySnippetUnloaded) return;
        if (std::find(indexes.begin(), indexes.end(), index) != indexes.end()) return;
        indexes.push_back(index);
    };

    addIndex(selectedLine);

    const int endLine = std::min(static_cast<int>(lazySnippetStates_.size()),
                                 topLine + visibleRows + kLazySnippetPrefetchRows);
    for (int line = topLine; line <= endLine &&
         static_cast<int>(indexes.size()) < kLazySnippetBatchSize; ++line) {
        addIndex(line);
    }

    if (indexes.empty()) return;

    std::vector<SearchResult> batch;
    batch.reserve(indexes.size());
    for (size_t index : indexes) {
        lazySnippetStates_[index] = kLazySnippetPending;
        batch.push_back(results_[index]);
    }

    LazySnippetContext context = lazySnippetContext_;
    int generation = 0;
    {
        std::lock_guard<std::mutex> lock(lazySnippetMutex_);
        generation = lazySnippetGeneration_;
        lazySnippetWorkerActive_ = true;
    }

    cancelLazySnippets_.store(false);
    lazySnippetThread_ = std::thread([this, indexer, context, indexes = std::move(indexes),
                                      batch = std::move(batch), generation]() mutable {
        std::vector<SearchResult> snippets;
        if (!cancelLazySnippets_.load()) {
            snippets = indexer->buildResultSnippets(batch,
                                                    context.kind,
                                                    context.query,
                                                    context.language,
                                                    context.caseSensitive,
                                                    context.smartOptions);
        }

        std::lock_guard<std::mutex> lock(lazySnippetMutex_);
        if (!cancelLazySnippets_.load() && generation == lazySnippetGeneration_) {
            const size_t count = std::min(indexes.size(), snippets.size());
            for (size_t i = 0; i < count; ++i) {
                lazySnippetUpdates_.push_back({indexes[i], std::move(snippets[i])});
            }
        }
        lazySnippetWorkerActive_ = false;
    });
}

bool SearchPanel::updateLazySnippetUi() {
    std::vector<LazySnippetUpdate> updates;
    bool workerActive = false;
    {
        std::lock_guard<std::mutex> lock(lazySnippetMutex_);
        workerActive = lazySnippetWorkerActive_;
        updates.swap(lazySnippetUpdates_);
    }

    if (!workerActive && lazySnippetThread_.joinable()) {
        lazySnippetThread_.join();
    }

    bool applied = false;
    for (auto& update : updates) {
        if (update.index >= results_.size() ||
            update.index >= lazySnippetStates_.size()) {
            continue;
        }

        results_[update.index].text = std::move(update.result.text);
        if (!update.result.title.empty()) {
            results_[update.index].title = std::move(update.result.title);
        }
        lazySnippetStates_[update.index] = kLazySnippetLoaded;
        if (update.index < resultDisplayKeys_.size()) {
            resultDisplayKeys_[update.index] = resultDisplayLabel(results_[update.index]);
        }
        rebuildResultMetric(update.index);
        applied = true;
    }

    if (applied && resultBrowser_) {
        resultBrowser_->redraw();
    }

    requestLazySnippetsForVisibleResults();
    return applied || workerActive;
}

void SearchPanel::startAsyncRegexSearch(const SearchIndexer::SearchRequest& request,
                                        const std::string& moduleName,
                                        const std::string& query,
                                        bool usedDirectFallback,
                                        bool indexingPending,
                                        SearchIndexer* indexer,
                                        bool lazySnippets,
                                        const LazySnippetContext& lazyContext) {
    if (!indexer) return;

    {
        std::lock_guard<std::mutex> lock(asyncSearchMutex_);
        asyncSearchState_ = AsyncSearchState{};
        asyncSearchState_.active = true;
        asyncSearchState_.usedIndexer = !usedDirectFallback;
        asyncSearchState_.usedDirectFallback = usedDirectFallback;
        asyncSearchState_.indexingPending = indexingPending;
        asyncSearchState_.moduleName = moduleName;
        asyncSearchState_.lazySnippets = lazySnippets;
        asyncSearchState_.lazyContext = lazyContext;
    }

    statusResultCountOverride_ = 0;
    setResultCountLabel(searchingText(0));
    if (searchProgress_) {
        searchProgress_->minimum(0.0f);
        searchProgress_->maximum(1.0f);
        searchProgress_->value(0.0f);
        searchProgress_->show();
    }

    cancelAsyncSearch_.store(false);
    searchThread_ = std::thread([this, request, moduleName, query,
                                 usedDirectFallback, indexingPending, indexer,
                                 lazySnippets, lazyContext]() {
        auto progressCallback = [this](const SearchIndexer::RegexSearchProgress& progress) {
            if (cancelAsyncSearch_.load()) return false;

            std::lock_guard<std::mutex> lock(asyncSearchMutex_);
            if (!asyncSearchState_.active) return false;
            asyncSearchState_.scanned = progress.scanned;
            asyncSearchState_.total = progress.total;
            asyncSearchState_.matches = progress.matches;
            return !cancelAsyncSearch_.load();
        };

        std::vector<SearchResult> results = usedDirectFallback
            ? indexer->searchRegexDirect(request, query, false, 0, progressCallback)
            : indexer->searchRegex(request, query, false, 0, progressCallback, !lazySnippets);

        std::lock_guard<std::mutex> lock(asyncSearchMutex_);
        asyncSearchState_.active = false;
        asyncSearchState_.completed = true;
        asyncSearchState_.cancelled = cancelAsyncSearch_.load();
        asyncSearchState_.usedIndexer = !usedDirectFallback;
        asyncSearchState_.usedDirectFallback = usedDirectFallback;
        asyncSearchState_.indexingPending = indexingPending;
        asyncSearchState_.fallbackDeferred = false;
        asyncSearchState_.moduleName = moduleName;
        asyncSearchState_.lazySnippets = lazySnippets;
        asyncSearchState_.lazyContext = lazyContext;
        asyncSearchState_.results = std::move(results);
        asyncSearchState_.matches = static_cast<int>(asyncSearchState_.results.size());
        if (asyncSearchState_.total < asyncSearchState_.scanned) {
            asyncSearchState_.total = asyncSearchState_.scanned;
        }
    });
}

bool SearchPanel::updateSearchProgressUi() {
    bool active = false;
    bool completed = false;
    int scanned = 0;
    int total = 0;
    int matches = 0;

    {
        std::lock_guard<std::mutex> lock(asyncSearchMutex_);
        active = asyncSearchState_.active;
        completed = asyncSearchState_.completed;
        scanned = asyncSearchState_.scanned;
        total = asyncSearchState_.total;
        matches = asyncSearchState_.matches;
    }

    if (completed) {
        applyCompletedAsyncSearch();
        return false;
    }

    if (!active) return false;

    statusResultCountOverride_ = matches;
    const int safeTotal = std::max(1, std::max(total, scanned));
    const int safeScanned = std::clamp(scanned, 0, safeTotal);
    const int percent = (safeScanned * 100) / safeTotal;
    setResultCountLabel(searchingText(percent));

    if (searchProgress_) {
        searchProgress_->minimum(0.0f);
        searchProgress_->maximum(static_cast<float>(safeTotal));
        searchProgress_->value(static_cast<float>(safeScanned));
        if (!searchProgress_->visible()) searchProgress_->show();
    }

    return true;
}

void SearchPanel::applyCompletedAsyncSearch() {
    AsyncSearchState completed;
    {
        std::lock_guard<std::mutex> lock(asyncSearchMutex_);
        if (!asyncSearchState_.completed) return;
        completed = std::move(asyncSearchState_);
        asyncSearchState_ = AsyncSearchState{};
    }

    if (searchThread_.joinable()) {
        searchThread_.join();
    }
    cancelAsyncSearch_.store(false);

    statusResultCountOverride_ = -1;
    if (searchProgress_) {
        searchProgress_->value(searchProgress_->minimum());
        searchProgress_->copy_label("");
        searchProgress_->hide();
    }

    if (completed.cancelled) {
        setResultCountLabel();
        redraw();
        return;
    }

    results_ = std::move(completed.results);
    if (completed.lazySnippets) {
        prepareLazySnippetLoading(completed.lazyContext);
    }
    finalizeSearchResults(completed.moduleName,
                          completed.usedIndexer,
                          completed.usedDirectFallback,
                          completed.indexingPending,
                          completed.fallbackDeferred);
}

void SearchPanel::search(const std::string& query,
                         const std::string& moduleOverride) {
    cancelActiveSearch();
    cancelLazySnippetLoading();
    cancelPendingPreviewUpdate();
    resetHighlightState();
    resetResultView();
    populateBibleScopes();
    populateModules();
    updateFilterControls();

    std::string trimmedQuery = trimCopy(query);
    if (searchType_->value() != 2) trimmedQuery = queryWithEnglishReference(trimmedQuery);
    currentSearchQuery_ = trimmedQuery;
    if (trimmedQuery.empty()) return;

    std::string moduleName = effectiveModuleSelection(moduleOverride);
    if (!moduleName.empty()) {
        setSelectedModule(moduleName);
    }
    std::vector<std::string> resourceTypes = effectiveResourceTypes();
    moduleName = effectiveModuleSelection(moduleOverride);
    singleModuleResultLabels_ = !moduleName.empty();

    SearchIndexer::SearchRequest request;
    request.resourceTypes = resourceTypes;
    request.moduleName = moduleName;
    if (bibleScopeActive() && bibleScopeChoice_) {
        switch (bibleScopeChoice_->value()) {
        case 1:
            request.bibleScope = SearchIndexer::SearchRequest::BibleScope::OldTestament;
            break;
        case 2:
            request.bibleScope = SearchIndexer::SearchRequest::BibleScope::NewTestament;
            break;
        case 3:
            request.bibleScope = SearchIndexer::SearchRequest::BibleScope::CurrentBook;
            request.currentBook = currentBibleScopeBook();
            break;
        case 0:
        default:
            request.bibleScope = SearchIndexer::SearchRequest::BibleScope::All;
            break;
        }
    }

    // Get search type
    const bool exactPhrase = (searchType_->value() == 1);
    const bool regexSearch = (searchType_->value() == 2);
    const SearchAssistanceMode assistanceMode = app_
        ? app_->searchAssistanceMode()
        : SearchAssistanceMode::Smart;
    const bool assistedSearch =
        !exactPhrase && !regexSearch &&
        assistanceMode != SearchAssistanceMode::Exact;
    const SearchIndexer::SmartSearchOptions smartOptions =
        smartSearchOptionsForMode(assistanceMode);
    std::string strongsQuery = normalizeStrongsQuery(trimmedQuery);
    bool isStrongs = !strongsQuery.empty() && requestCanUseStrongs(resourceTypes);
    if (isStrongs) trimmedQuery = strongsQuery;

    if (regexSearch && !isStrongs) {
        try {
            highlightRegex_ = std::regex(trimmedQuery,
                                         std::regex::ECMAScript |
                                         std::regex::icase);
            highlightRegexValid_ = true;
        } catch (const std::regex_error&) {
            highlightRegexValid_ = false;
            fl_alert("%s", tr("Invalid regex pattern."));
            setResultCountLabel(tr("(invalid regex)"));
            return;
        }
    }

    if (isStrongs) {
        highlightMode_ = HighlightMode::Strongs;
        highlightStrongs_ = extractStrongsTokens(strongsQuery);
    } else if (regexSearch) {
        highlightMode_ = HighlightMode::Regex;
    } else if (assistedSearch) {
        // Assisted search highlights query terms and enabled expansions. The
        // indexer builds result snippets with the same option set.
        highlightMode_ = HighlightMode::Terms;
        std::string smartLang = detectSmartSearchLanguage(
            moduleName, resourceTypes, searchableModules_);
        highlightTerms_ = smart_search::coreQueryTerms(trimmedQuery, smartLang,
                                                       smartOptions.includeSynonyms,
                                                       smartOptions.fuzzyExpansion);
        std::vector<std::string> expandedTerms;
        std::unordered_set<std::string> seen;
        for (const auto& term : highlightTerms_) {
            const bool explicitPrefix = term.back() == '*';
            auto syns = smartOptions.includeSynonyms && !explicitPrefix
                ? smart_search::expandSynonyms(term, smartLang)
                : std::vector<std::string>{term};
            for (const auto& syn : syns) {
                if (seen.insert(lowerAsciiCopy(syn)).second) expandedTerms.push_back(syn);
            }
            if (!explicitPrefix && smartOptions.partialWordMatching &&
                smart_search::allowsPartialMatch(term)) {
                expandedTerms.push_back(term + "*");
            }
        }
        highlightTerms_ = std::move(expandedTerms);
    } else if (exactPhrase) {
        highlightMode_ = HighlightMode::Phrase;
        highlightPhrase_ = trimmedQuery;
        highlightTerms_ = tokenizeWords(trimmedQuery);
    } else {
        highlightMode_ = HighlightMode::Terms;
        highlightTerms_ = smart_search::queryTerms(trimmedQuery);
    }

    bool indexingPending = false;
    bool usedIndexer = false;
    bool usedDirectFallback = false;
    bool fallbackDeferred = false;
    bool lazySnippets = false;
    LazySnippetContext lazyContext;
    SearchIndexer* indexer = app_->searchIndexer();
    std::vector<std::string> relevantModules;
    std::vector<std::string> bibleFallbackModules;
    if (indexer) {
        if (!moduleName.empty()) {
            relevantModules.push_back(moduleName);
            for (const auto& module : searchableModules_) {
                if (module.name == moduleName &&
                    searchResourceTypeTokenForModuleType(module.type) == "bible") {
                    bibleFallbackModules.push_back(moduleName);
                    break;
                }
            }
        } else {
            for (const auto& module : searchableModules_) {
                std::string resourceType =
                    searchResourceTypeTokenForModuleType(module.type);
                if (resourceType == "bible") {
                    bibleFallbackModules.push_back(module.name);
                }
                if (!resourceTypes.empty() &&
                    std::find(resourceTypes.begin(), resourceTypes.end(), resourceType) ==
                        resourceTypes.end()) {
                    continue;
                }
                relevantModules.push_back(module.name);
            }
        }

        for (const auto& name : relevantModules) {
            indexer->queueModuleIndex(name);
            if (!indexer->isModuleIndexed(name) &&
                !indexer->hasModuleIndexError(name)) {
                indexingPending = true;
            }
        }
    }

    const bool indexedSearchReady = indexer && indexer->canUseIndexedSearch(request);
    const bool directFallbackAllowed =
        !moduleName.empty() ||
        (resourceTypes.size() == 1 && resourceTypes.front() == "bible");
    if (indexer && !indexedSearchReady) {
        usedDirectFallback = directFallbackAllowed;
        fallbackDeferred = !directFallbackAllowed;
    }

    if (indexer && regexSearch && !isStrongs) {
        stopIndexingIndicator();
        if (!usedDirectFallback) {
            lazySnippets = true;
            lazyContext.active = true;
            lazyContext.kind = SearchIndexer::SnippetKind::Regex;
            lazyContext.query = trimmedQuery;
            lazyContext.caseSensitive = false;
        }
        startAsyncRegexSearch(request, moduleName, trimmedQuery,
                              usedDirectFallback, indexingPending, indexer,
                              lazySnippets, lazyContext);
        redraw();
        return;
    }

    // Prefer indexed searches when the index exists.
    if (indexer && indexedSearchReady) {
        usedIndexer = true;
        lazySnippets = true;
        lazyContext.active = true;
        if (isStrongs) {
            lazyContext.kind = SearchIndexer::SnippetKind::Strongs;
            lazyContext.query = strongsQuery;
            results_ = indexer->searchStrongs(request, strongsQuery, 0, false);
        } else if (assistedSearch) {
            std::string smartLang = detectSmartSearchLanguage(
                moduleName, resourceTypes, searchableModules_);
            lazyContext.kind = SearchIndexer::SnippetKind::Smart;
            lazyContext.query = trimmedQuery;
            lazyContext.language = smartLang;
            lazyContext.smartOptions = smartOptions;
            results_ = indexer->searchSmart(request, trimmedQuery, smartLang, 0,
                                            false, smartOptions);
        } else {
            lazyContext.kind = exactPhrase
                ? SearchIndexer::SnippetKind::ExactPhrase
                : SearchIndexer::SnippetKind::Word;
            lazyContext.query = trimmedQuery;
            results_ = indexer->searchWord(request, trimmedQuery, exactPhrase, 0, false);
        }
    }

    bool runSwordFallback = false;
    int swordSearchType = -1;
    std::string swordQuery = isStrongs ? strongsQuery : trimmedQuery;
    const bool canRunSwordFallback = isStrongs
        ? !bibleFallbackModules.empty()
        : ((resourceTypes.size() == 1 && resourceTypes.front() == "bible") &&
           !relevantModules.empty());
    if (!indexer && canRunSwordFallback) {
        if (isStrongs) {
            runSwordFallback = true;
        } else if (regexSearch) {
            // Avoid unstable SWORD regex search path.
            fallbackDeferred = true;
        } else {
            runSwordFallback = true;
            swordSearchType = exactPhrase ? 1 : -1;
        }
    } else if (isStrongs && results_.empty() &&
               (usedDirectFallback || indexingPending || !indexedSearchReady) &&
               canRunSwordFallback) {
        // Allow immediate Strong's lookups before the fast lemma index is ready.
        runSwordFallback = true;
    }

    if (usedDirectFallback && !isStrongs && !regexSearch && indexer) {
        if (assistedSearch) {
            results_ = indexer->searchWordDirect(request, trimmedQuery, false);
        } else {
            results_ = indexer->searchWordDirect(request, trimmedQuery, exactPhrase);
        }
    } else if (runSwordFallback && !swordQuery.empty()) {
        swordSearchInProgress_ = true;
        setResultCountLabel(tr("(searching...)"));
        Fl::flush();

        const std::vector<std::string>& swordModules =
            isStrongs ? bibleFallbackModules : relevantModules;
        for (const auto& targetModule : swordModules) {
            std::string scope;
            switch (request.bibleScope) {
            case SearchIndexer::SearchRequest::BibleScope::OldTestament:
                scope = "Genesis-Malachi";
                break;
            case SearchIndexer::SearchRequest::BibleScope::NewTestament:
                scope = "Matthew-Revelation";
                break;
            case SearchIndexer::SearchRequest::BibleScope::CurrentBook:
                scope = request.currentBook;
                break;
            case SearchIndexer::SearchRequest::BibleScope::All:
                break;
            }

            std::vector<SearchResult> moduleResults;
            if (isStrongs) {
                moduleResults = app_->swordManager().searchStrongs(targetModule, swordQuery);
            } else {
                moduleResults = app_->swordManager().search(
                    targetModule, swordQuery, swordSearchType, scope,
                    [this](float progress) {
                        int pct = static_cast<int>(
                            std::clamp(progress, 0.0f, 1.0f) * 100.0f);
                        setResultCountLabel(searchingText(pct));
                        Fl::flush();
                    });
            }

            results_.insert(results_.end(),
                            std::make_move_iterator(moduleResults.begin()),
                            std::make_move_iterator(moduleResults.end()));
        }

        swordSearchInProgress_ = false;
        updateIndexingIndicator();
    } else {
        updateIndexingIndicator();
    }

    if (!isStrongs &&
        (runSwordFallback || usedDirectFallback) &&
        !results_.empty()) {
        const std::regex* regexPattern = highlightRegexValid_
                                             ? &highlightRegex_
                                             : nullptr;
        const bool phraseMode = (highlightMode_ == HighlightMode::Phrase);
        for (auto& result : results_) {
            std::string snippet = search_snippet::collapseWhitespace(result.text);
            result.text = highlightPlainSnippetMarkup(
                snippet, highlightTerms_, highlightPhrase_,
                regexPattern, phraseMode, true);
            if (result.title.empty()) result.title = result.key;
            if (result.resourceType.empty()) result.resourceType = "bible";
        }
    }
    if (lazySnippets) {
        prepareLazySnippetLoading(lazyContext);
    }
    finalizeSearchResults(moduleName, usedIndexer, usedDirectFallback,
                          indexingPending, fallbackDeferred);
}

void SearchPanel::showReferenceResults(const std::string& moduleName,
                                       const std::vector<std::string>& references,
                                       const std::string& statusSuffix) {
    cancelActiveSearch();
    cancelLazySnippetLoading();
    cancelPendingPreviewUpdate();
    resetHighlightState();
    currentSearchQuery_.clear();
    resetResultView();
    stopIndexingIndicator();

    std::string module = trimCopy(moduleName);
    if (module.empty() &&
        app_ && app_->mainWindow() && app_->mainWindow()->biblePane()) {
        module = trimCopy(app_->mainWindow()->biblePane()->currentModule());
    }
    if (module.empty()) {
        setResultCountLabel(tr("(no active module)"));
        return;
    }

    setSelectedModule(module);
    singleModuleResultLabels_ = true;

    for (const auto& rawRef : references) {
        std::string ref = trimCopy(rawRef);
        if (ref.empty()) continue;

        SearchResult result;
        result.resourceType = "bible";
        result.module = module;
        result.key = ref;
        result.title = ref;
        result.text = search_snippet::truncateWords(
            app_->swordManager().getVersePlainText(module, ref));
        if (result.text.empty()) result.text = referenceText(ref);
        results_.push_back(std::move(result));
    }

    for (const auto& r : results_) {
        resultDisplayKeys_.push_back(resultDisplayLabel(r));
    }
    rebuildResultBrowserItems();

    setResultCountLabel(statusSuffix.empty() ? tr("(linked references)") : statusSuffix);

    if (!results_.empty()) {
        resultBrowser_->value(1);
        schedulePreviewUpdate(results_.front());
    }

    redraw();
}

void SearchPanel::clear() {
    cancelActiveSearch();
    cancelLazySnippetLoading();
    cancelPendingPreviewUpdate();
    resetHighlightState();
    resetResultView();
    stopIndexingIndicator();
    updateIndexingIndicator();
}

void SearchPanel::rebuildResultBrowserItems() {
    if (!resultBrowser_) return;

    const int selectedLine = resultBrowser_->value();
    cancelPendingResultAppend();
    resultBrowser_->clear();
    resultBrowser_->value(0);
    displayedResultCount_ = 0;

    appendResultBrowserBatch();

    if (selectedLine > 0 &&
        selectedLine <= static_cast<int>(displayedResultCount_)) {
        resultBrowser_->value(selectedLine);
    }
    resultBrowser_->redraw();
}

void SearchPanel::appendResultBrowserBatch() {
    if (!resultBrowser_) return;
    resultAppendScheduled_ = false;

    const size_t start = displayedResultCount_;
    const size_t end = std::min(results_.size(), start + kResultBrowserBatchRows);
    for (size_t i = start; i < end; ++i) {
        ensureResultDisplayLabel(i);
        resultBrowser_->add(" ");
    }
    displayedResultCount_ = end;

    rebuildResultMetrics();
    resultBrowser_->redraw();
    requestLazySnippetsForVisibleResults();

    if (displayedResultCount_ < results_.size()) {
        resultAppendScheduled_ = true;
        Fl::add_timeout(0.001, onDeferredResultAppend, this);
    }
}

const SearchResult* SearchPanel::selectedResult() const {
    int idx = resultBrowser_->value();
    if (idx > 0 && idx <= static_cast<int>(results_.size())) {
        return &results_[idx - 1];
    }
    return nullptr;
}

void SearchPanel::populateModules() {
    if (!moduleChoice_) return;

    const std::string previousSelection =
        module_choice::selectedModuleName(moduleChoice_, moduleChoiceModules_);

    searchableModules_.clear();
    if (app_) {
        searchableModules_ = app_->swordManager().getModules();
        searchableModules_.erase(
            std::remove_if(searchableModules_.begin(), searchableModules_.end(),
                           [](const ModuleInfo& module) {
                               return module.name.empty() ||
                                      !isSearchableResourceTypeToken(
                                          searchResourceTypeTokenForModuleType(module.type));
                           }),
            searchableModules_.end());
    }

    SearchDomain domain = searchDomain();
    std::vector<std::string> allowedTypes = effectiveResourceTypes();

    moduleChoice_->clear();
    moduleChoiceModules_.clear();
    moduleChoiceLabels_.clear();

    if (domain == SearchDomain::BibleOnly) {
        std::string currentModule;
        if (app_ && app_->mainWindow() && app_->mainWindow()->biblePane()) {
            currentModule = trimCopy(app_->mainWindow()->biblePane()->currentModule());
        }
        std::string currentLabel = tr("Current Bible module");
        if (!currentModule.empty()) currentLabel += " (" + currentModule + ")";
        moduleChoice_->add(currentLabel.c_str());
        moduleChoiceModules_.push_back(kCurrentBibleModuleToken);
        moduleChoiceLabels_.push_back(std::move(currentLabel));

        moduleChoice_->add(tr("All Bible modules"));
        moduleChoiceModules_.push_back(kAllModulesToken);
        moduleChoiceLabels_.push_back(tr("All Bible modules"));
    } else if (domain == SearchDomain::LibraryOnly) {
        moduleChoice_->add(tr("All library modules"));
        moduleChoiceModules_.push_back(kAllModulesToken);
        moduleChoiceLabels_.push_back(tr("All library modules"));
    } else {
        moduleChoice_->add(tr("All searchable modules"));
        moduleChoiceModules_.push_back(kAllModulesToken);
        moduleChoiceLabels_.push_back(tr("All searchable modules"));
    }

    for (const auto& module : searchableModules_) {
        std::string resourceType = searchResourceTypeTokenForModuleType(module.type);
        if (resourceType == "dictionary") continue;
        if (!allowedTypes.empty() &&
            std::find(allowedTypes.begin(), allowedTypes.end(), resourceType) ==
                allowedTypes.end()) {
            continue;
        }
        std::string label = module_choice::formatLabel(module);
        moduleChoice_->add(module_choice::escapeMenuLabel(label).c_str());
        moduleChoiceModules_.push_back(module.name);
        moduleChoiceLabels_.push_back(std::move(label));
    }

    if (!previousSelection.empty() &&
        module_choice::applyChoiceValue(moduleChoice_,
                                        moduleChoiceModules_,
                                        moduleChoiceLabels_,
                                        previousSelection)) {
        return;
    }

    if (moduleChoice_->size() > 0) {
        moduleChoice_->value(0);
        module_choice::syncTooltipToSelection(moduleChoice_, moduleChoiceLabels_);
    }
}

void SearchPanel::populateResourceTypes() {
    if (!resourceTypeChoice_) return;

    const int previous = resourceTypeChoice_->value();
    resourceTypeChoice_->clear();
    resourceTypeChoiceTokens_.clear();
    resourceTypeChoiceLabels_.clear();

    SearchDomain domain = searchDomain();
    auto addTypeChoice = [&](const std::string& label, const std::string& token) {
        resourceTypeChoice_->add(label.c_str());
        resourceTypeChoiceTokens_.push_back(token);
        resourceTypeChoiceLabels_.push_back(label);
    };

    if (domain == SearchDomain::BibleOnly) {
        addTypeChoice(tr("Bible"), "bible");
    } else if (domain == SearchDomain::LibraryOnly) {
        addTypeChoice(tr("All library types"), "");
        addTypeChoice(tr("Commentaries"), "commentary");
        addTypeChoice(tr("General books"), "general_book");
    } else {
        addTypeChoice(tr("All types"), "");
        addTypeChoice(tr("Bible"), "bible");
        addTypeChoice(tr("Commentaries"), "commentary");
        addTypeChoice(tr("General books"), "general_book");
    }

    int index = previous;
    if (index < 0 || index >= resourceTypeChoice_->size()) index = 0;
    resourceTypeChoice_->value(index);
}

void SearchPanel::populateBibleScopes() {
    if (!bibleScopeChoice_) return;

    const int previous = bibleScopeChoice_->value();
    bibleScopeChoice_->clear();
    bibleScopeChoice_->add(tr("All Bible"));
    bibleScopeChoice_->add(tr("Old Testament"));
    bibleScopeChoice_->add(tr("New Testament"));

    std::string currentBookLabel = tr("Current Book");
    std::string currentBook = currentBibleScopeBook();
    if (!currentBook.empty()) currentBookLabel += " (" + referenceText(currentBook) + ")";
    bibleScopeChoice_->add(currentBookLabel.c_str());

    int index = previous;
    if (index < 0 || index >= bibleScopeChoice_->size()) index = 0;
    bibleScopeChoice_->value(index);
}

void SearchPanel::updateFilterControls() {
    if (!resourceTypeChoice_ || !bibleScopeChoice_) return;

    if (searchDomain() == SearchDomain::BibleOnly) {
        resourceTypeChoice_->deactivate();
    } else {
        resourceTypeChoice_->activate();
    }

    if (bibleScopeActive()) {
        bibleScopeChoice_->activate();
    } else {
        bibleScopeChoice_->deactivate();
        bibleScopeChoice_->value(0);
    }
}

SearchPanel::SearchDomain SearchPanel::searchDomain() const {
    if (!targetChoice_) return SearchDomain::BibleOnly;
    switch (targetChoice_->value()) {
    case 1:
        return SearchDomain::LibraryOnly;
    case 2:
        return SearchDomain::AllResources;
    case 0:
    default:
        return SearchDomain::BibleOnly;
    }
}

SearchPanel::ResultSort SearchPanel::resultSort() const {
    if (!sortChoice_) return ResultSort::Relevance;
    switch (sortChoice_->value()) {
    case 1:
        return ResultSort::Canonical;
    case 2:
        return ResultSort::Module;
    case 0:
    default:
        return ResultSort::Relevance;
    }
}

std::vector<std::string> SearchPanel::effectiveResourceTypes() const {
    SearchDomain domain = searchDomain();
    if (domain == SearchDomain::BibleOnly) {
        return {"bible"};
    }

    std::string selectedType;
    if (resourceTypeChoice_) {
        int index = resourceTypeChoice_->value();
        if (index >= 0 && index < static_cast<int>(resourceTypeChoiceTokens_.size())) {
            selectedType = resourceTypeChoiceTokens_[static_cast<size_t>(index)];
        }
    }

    if (!selectedType.empty()) {
        return {selectedType};
    }
    if (domain == SearchDomain::LibraryOnly) {
        return {"commentary", "general_book"};
    }
    return {"bible", "commentary", "general_book"};
}

std::string SearchPanel::effectiveModuleSelection(const std::string& moduleOverride) const {
    std::string explicitModule = trimCopy(moduleOverride);
    if (!explicitModule.empty()) return explicitModule;

    std::string selected = module_choice::selectedModuleName(moduleChoice_, moduleChoiceModules_);
    if (selected == kCurrentBibleModuleToken) {
        if (app_ && app_->mainWindow() && app_->mainWindow()->biblePane()) {
            return trimCopy(app_->mainWindow()->biblePane()->currentModule());
        }
        return "";
    }
    if (selected == kAllModulesToken) return "";
    return selected;
}

std::string SearchPanel::currentBibleScopeBook() const {
    if (!app_ || !app_->mainWindow() || !app_->mainWindow()->biblePane()) return "";
    return trimCopy(app_->mainWindow()->biblePane()->currentBook());
}

bool SearchPanel::bibleScopeActive() const {
    return searchDomain() == SearchDomain::BibleOnly;
}

bool SearchPanel::requestCanUseStrongs(const std::vector<std::string>& resourceTypes) const {
    if (resourceTypes.empty()) return true;
    return std::find(resourceTypes.begin(), resourceTypes.end(), "bible") != resourceTypes.end();
}

bool SearchPanel::resultIsBibleLike(const SearchResult& result) const {
    return result.resourceType.empty() || result.resourceType == "bible";
}

std::string SearchPanel::resultLocationLabel(const SearchResult& result) const {
    if (!result.title.empty()) return result.title;
    return result.key;
}

std::string SearchPanel::shownLocation(const SearchResult& result) const {
    const std::string location = resultLocationLabel(result);
    const bool isVerse = resultIsBibleLike(result) || result.resourceType == "commentary";
    return isVerse ? referenceText(location) : location;
}

std::string SearchPanel::resultDisplayLabel(const SearchResult& result) const {
    std::string location = shownLocation(result);
    if (resultIsBibleLike(result) && app_) {
        std::string shortKey = app_->swordManager().getShortReference(result.module, result.key);
        if (!shortKey.empty()) location = shortReferenceText(shortKey);
    }

    if (singleModuleResultLabels_) return location;

    std::string label = result.module;
    if (!label.empty()) label += " ";
    label += "[" + searchResourceTypeLabel(
        result.resourceType.empty() ? "bible" : result.resourceType) + "]";
    if (!location.empty()) {
        label += " ";
        label += location;
    }
    return label;
}

std::string SearchPanel::resultSummarySuffix() const {
    if (results_.empty()) return "";

    std::map<std::string, int> typeCounts;
    std::map<std::string, int> moduleCounts;
    for (const auto& result : results_) {
        std::string type = result.resourceType.empty() ? "bible" : result.resourceType;
        ++typeCounts[type];
        if (!result.module.empty()) ++moduleCounts[result.module];
    }

    std::ostringstream out;
    out << "(";
    int shownModules = 0;
    for (const auto& [module, count] : moduleCounts) {
        if (shownModules > 0) out << ", ";
        out << module << " " << count;
        ++shownModules;
        if (shownModules >= 3) break;
    }
    if (static_cast<int>(moduleCounts.size()) > shownModules) {
        out << ", " << trn("+{n} more", "+{n} more",
                           static_cast<int>(moduleCounts.size()) - shownModules);
    }

    bool firstType = true;
    for (const auto& [type, count] : typeCounts) {
        out << (firstType ? "; " : ", ")
            << searchResourceTypeLabel(type) << " " << count;
        firstType = false;
    }
    out << ")";
    return out.str();
}

void SearchPanel::sortResultsForDisplay(const std::string& canonicalModuleHint) {
    if (results_.size() < 2 || !app_) return;

    switch (resultSort()) {
    case ResultSort::Relevance:
        return;
    case ResultSort::Canonical: {
        std::vector<SearchResult> verseLike;
        std::vector<SearchResult> other;
        verseLike.reserve(results_.size());
        other.reserve(results_.size());
        for (const auto& result : results_) {
            if (resultIsBibleLike(result)) {
                verseLike.push_back(result);
            } else {
                other.push_back(result);
            }
        }

        std::string canonicalModule = canonicalModuleHint;
        if (canonicalModule.empty() &&
            app_->mainWindow() && app_->mainWindow()->biblePane()) {
            canonicalModule = trimCopy(app_->mainWindow()->biblePane()->currentModule());
        }
        if (!canonicalModule.empty()) {
            verse_reference_sort::sortSearchResultsCanonical(
                app_->swordManager(), canonicalModule, verseLike);
        }
        std::stable_sort(other.begin(), other.end(),
                         [](const SearchResult& lhs, const SearchResult& rhs) {
                             if (lhs.module != rhs.module) return lhs.module < rhs.module;
                             return lhs.title < rhs.title;
                         });
        results_.clear();
        results_.insert(results_.end(), verseLike.begin(), verseLike.end());
        results_.insert(results_.end(), other.begin(), other.end());
        return;
    }
    case ResultSort::Module:
        std::stable_sort(results_.begin(), results_.end(),
                         [this](const SearchResult& lhs, const SearchResult& rhs) {
                             if (lhs.module != rhs.module) return lhs.module < rhs.module;
                             return resultLocationLabel(lhs) < resultLocationLabel(rhs);
                         });
        return;
    }
}

void SearchPanel::setSelectedModule(const std::string& moduleName) {
    std::string name = trimCopy(moduleName);
    if (!moduleChoice_ || name.empty()) return;
    if (module_choice::selectedModuleName(moduleChoice_, moduleChoiceModules_) == name) {
        // The selection did not change; only the current-book label of the Bible scope can differ.
        populateBibleScopes();
        return;
    }
    for (const auto& module : searchableModules_) {
        if (module.name != name) continue;
        if (targetChoice_) {
            targetChoice_->value(
                searchResourceTypeTokenForModuleType(module.type) == "bible" ? 0 : 1);
        }
        populateResourceTypes();
        populateBibleScopes();
        populateModules();
        updateFilterControls();
        break;
    }
    module_choice::applyChoiceValue(moduleChoice_, moduleChoiceModules_,
                                    moduleChoiceLabels_, name);
}

void SearchPanel::resetHighlightState() {
    highlightMode_ = HighlightMode::None;
    highlightTerms_.clear();
    highlightStrongs_.clear();
    highlightPhrase_.clear();
    highlightRegexValid_ = false;
    currentSearchQuery_.clear();
}

int SearchPanel::measureMarkupWidth(const std::string& markup) const {
    const auto chunks = normalizeMarkupWhitespace(parseHighlightedMarkup(markup));
    int width = 0;
    for (const auto& chunk : chunks) {
        if (chunk.text.empty()) continue;
        width += static_cast<int>(fl_width(chunk.text.c_str()));
    }
    return width;
}

void SearchPanel::ensureResultDisplayLabel(size_t index) {
    if (index >= results_.size()) return;
    if (resultDisplayKeys_.size() != results_.size()) {
        resultDisplayKeys_.assign(results_.size(), "");
    }
    if (resultDisplayKeys_[index].empty()) {
        resultDisplayKeys_[index] = resultDisplayLabel(results_[index]);
    }
}

void SearchPanel::rebuildResultMetrics() {
    resultLineWidths_.clear();
    if (!resultBrowser_) return;

    fl_font(resultBrowser_->textfont(), resultBrowser_->textsize());

    const size_t metricCount = results_.size() > kFullResultMetricsLimit
        ? std::min(displayedResultCount_, results_.size())
        : results_.size();

    int measuredRefColumnWidth = kResultRefColumnWidth;
    for (size_t i = 0; i < metricCount; ++i) {
        ensureResultDisplayLabel(i);
        int width = measureMarkupWidth(resultDisplayKeys_[i]) + (kResultLinePadding * 2);
        measuredRefColumnWidth = std::max(measuredRefColumnWidth, width);
    }
    resultRefColumnWidth_ = boundedResultRefColumnWidth(measuredRefColumnWidth,
                                                        resultBrowser_->w());

    resultLineWidths_.assign(results_.size(), resultBrowser_->w());
    for (size_t i = 0; i < metricCount; ++i) {
        int width = resultRefColumnWidth_ + (kResultLinePadding * 2);
        if (i < results_.size() && !results_[i].text.empty()) {
            width += kResultColumnGap + measureMarkupWidth(results_[i].text);
        }
        resultLineWidths_[i] = width;
    }
}

void SearchPanel::rebuildResultMetric(size_t index) {
    if (!resultBrowser_ || index >= results_.size()) return;
    fl_font(resultBrowser_->textfont(), resultBrowser_->textsize());

    ensureResultDisplayLabel(index);
    if (index < resultDisplayKeys_.size()) {
        int refWidth = measureMarkupWidth(resultDisplayKeys_[index]) +
                       (kResultLinePadding * 2);
        if (refWidth > resultRefColumnWidth_ &&
            resultRefColumnWidth_ < resultRefColumnLimit(resultBrowser_->w())) {
            rebuildResultMetrics();
            return;
        }
    }

    if (index >= resultLineWidths_.size()) {
        rebuildResultMetrics();
        return;
    }

    int width = resultRefColumnWidth_ + (kResultLinePadding * 2);
    if (!results_[index].text.empty()) {
        width += kResultColumnGap + measureMarkupWidth(results_[index].text);
    }
    resultLineWidths_[index] = width;
}

int SearchPanel::resultLineWidth(int line) const {
    if (line <= 0 || line > static_cast<int>(resultLineWidths_.size())) {
        return resultBrowser_ ? resultBrowser_->w() : 0;
    }
    return resultLineWidths_[line - 1];
}

std::string SearchPanel::applyPreviewHighlights(const std::string& html) const {
    if (html.empty() || highlightMode_ == HighlightMode::None) {
        return html;
    }

    if (highlightMode_ == HighlightMode::Strongs) {
        if (highlightStrongs_.empty()) return html;

        std::string out;
        out.reserve(html.size() + 32);
        for (size_t pos = 0; pos < html.size();) {
            if (html[pos] != '<') {
                size_t nextTag = html.find('<', pos);
                size_t end = (nextTag == std::string::npos) ? html.size() : nextTag;
                out.append(html, pos, end - pos);
                pos = end;
                continue;
            }

            size_t tagEnd = html.find('>', pos);
            if (tagEnd == std::string::npos) {
                out.append(html, pos, html.size() - pos);
                break;
            }

            std::string tag = html.substr(pos, tagEnd - pos + 1);
            std::string lowerTag = lowerAsciiCopy(tag);
            if (lowerTag.rfind("<span", 0) == 0 &&
                lowerTag.find("</span") != 0) {
                std::string classes;
                std::string strongsAttr;
                if (extractTagAttribute(tag, "class", classes) &&
                    classListHasToken(classes, "w") &&
                    extractTagAttribute(tag, "data-strong", strongsAttr) &&
                    strongsAttrMatches(strongsAttr, highlightStrongs_)) {
                    out += addClassTokenToTag(tag, "searchhit");
                } else {
                    out += tag;
                }
            } else {
                out += tag;
            }

            pos = tagEnd + 1;
        }
        return out;
    }

    const std::regex* regexPattern = highlightRegexValid_ ? &highlightRegex_ : nullptr;
    if (highlightTerms_.empty() && highlightPhrase_.empty() && !regexPattern) {
        return html;
    }

    const bool phraseMode = (highlightMode_ == HighlightMode::Phrase);
    std::string out;
    out.reserve(html.size() + 48);
    for (size_t pos = 0; pos < html.size();) {
        if (html[pos] == '<') {
            size_t tagEnd = html.find('>', pos);
            if (tagEnd == std::string::npos) {
                out.append(html, pos, html.size() - pos);
                break;
            }
            out.append(html, pos, tagEnd - pos + 1);
            pos = tagEnd + 1;
            continue;
        }

        size_t nextTag = html.find('<', pos);
        size_t end = (nextTag == std::string::npos) ? html.size() : nextTag;
        out += highlightPlainSnippetMarkup(
            html.substr(pos, end - pos),
            highlightTerms_,
            highlightPhrase_,
            regexPattern,
            phraseMode);
        pos = end;
    }
    return out;
}

void SearchPanel::setResultCountLabel(const std::string& suffix) {
    if (!resultStatus_) return;
    if (!suffix.empty()) {
        statusSuffix_ = suffix;
    } else {
        statusSuffix_.clear();
    }
    const int resultCount = (statusResultCountOverride_ >= 0)
                                ? statusResultCountOverride_
                                : static_cast<int>(results_.size());
    std::string label = tr("Results: {n}", {{"n", std::to_string(resultCount)}});
    if (!statusSuffix_.empty()) {
        label += " " + statusSuffix_;
    }
    if (label == currentResultLabel_) return;
    currentResultLabel_ = label;
    resultStatus_->copy_label(label.c_str());
    if (searchProgress_) {
        searchProgress_->copy_label(label.c_str());
    }
}

void SearchPanel::startIndexingIndicator(const std::string& moduleName) {
    std::string module = trimCopy(moduleName);
    if (module.empty()) return;
    if (!app_ || !app_->searchIndexer()) return;

    indexingModule_ = module;
    updateIndexingIndicator();
}

void SearchPanel::stopIndexingIndicator() {
    indexingModule_.clear();
}

void SearchPanel::updateIndexingIndicator() {
    if (!indexingIndicatorActive_) return;
    if (swordSearchInProgress_) return;

    // Only update indexing status in the Search tab.
    if (!isSearchTabActive()) {
        return;
    }

    SearchIndexer* indexer = app_ ? app_->searchIndexer() : nullptr;
    if (!indexer) {
        setResultCountLabel();
        return;
    }
    if (!indexer->indexBackendAvailable()) {
        std::string status = indexer->backendStatusMessage();
        if (status.empty()) status = tr("search index unavailable");
        setResultCountLabel(
            tr("(index unavailable: {problem})", {{"problem", shortened(status)}}));
        return;
    }

    std::string displayModule;
    int progress = -1;

    std::string activeModule;
    int activePercent = 0;
    if (indexer->activeIndexingTask(activeModule, activePercent)) {
        displayModule = module_choice::displayLabelForModuleName(
            moduleChoiceModules_, moduleChoiceLabels_, activeModule);
        progress = activePercent;
    } else if (!indexingModule_.empty()) {
        int p = indexer->moduleIndexProgress(indexingModule_);
        if (p >= 0 && p < 100) {
            displayModule = module_choice::displayLabelForModuleName(
                moduleChoiceModules_, moduleChoiceLabels_, indexingModule_);
            progress = p;
        }
    } else if (moduleChoice_ && moduleChoice_->mvalue() &&
               moduleChoice_->mvalue()->label()) {
        std::string selected = module_choice::selectedModuleName(
            moduleChoice_, moduleChoiceModules_);
        int p = indexer->moduleIndexProgress(selected);
        if (p >= 0 && p < 100) {
            displayModule = module_choice::displayLabelForModuleName(
                moduleChoiceModules_, moduleChoiceLabels_, selected);
            progress = p;
        }
    }

    if (displayModule.empty() || progress < 0 || progress >= 100) {
        std::string selected = effectiveModuleSelection();
        std::string error = selected.empty() ? "" : indexer->moduleIndexError(selected);
        if (!error.empty()) {
            setResultCountLabel(tr("(index error: {problem})", {{"problem", shortened(error)}}));
            return;
        }
        setResultCountLabel();
        return;
    }

    setResultCountLabel(tr("(indexing {module}: {percent}%)",
                           {{"module", displayModule}, {"percent", std::to_string(progress)}}));
}

bool SearchPanel::isSearchTabActive() const {
    if (!visible_r()) return false;
    auto* tabs = dynamic_cast<Fl_Tabs*>(parent());
    if (!tabs) return true;
    return tabs->value() == this;
}

void SearchPanel::cancelPendingPreviewUpdate() {
    if (!previewUpdateScheduled_) return;
    Fl::remove_timeout(onDeferredPreviewUpdate, this);
    previewUpdateScheduled_ = false;
}

void SearchPanel::schedulePreviewUpdate(const SearchResult& result) {
    pendingPreviewModule_ = result.module;
    pendingPreviewKey_ = result.key;
    pendingPreviewResourceType_ = result.resourceType;
    pendingPreviewTitle_ = shownLocation(result);
    if (previewUpdateScheduled_) {
        Fl::remove_timeout(onDeferredPreviewUpdate, this);
    }

    previewUpdateScheduled_ = true;
    // Debounce rapid keyboard navigation so the browser can repaint smoothly.
    Fl::add_timeout(kPreviewUpdateDelaySec, onDeferredPreviewUpdate, this);
}

void SearchPanel::applyPendingPreviewUpdate() {
    previewUpdateScheduled_ = false;

    if (pendingPreviewKey_.empty()) return;
    if (pendingPreviewModule_ == lastPreviewModule_ &&
        pendingPreviewKey_ == lastPreviewKey_) {
        return;
    }
    if (!app_ || !app_->mainWindow() || !app_->mainWindow()->leftPane()) return;

    std::string html;
    std::string resourceType = pendingPreviewResourceType_.empty()
                                   ? "bible"
                                   : pendingPreviewResourceType_;
    if (resourceType == "commentary") {
        html = app_->swordManager().getCommentaryText(
            pendingPreviewModule_, pendingPreviewKey_);
    } else if (resourceType == "dictionary") {
        html = app_->swordManager().getDictionaryEntry(
            pendingPreviewModule_, pendingPreviewKey_);
    } else if (resourceType == "general_book") {
        html = app_->swordManager().getGeneralBookEntry(
            pendingPreviewModule_, pendingPreviewKey_);
    } else {
        html = app_->swordManager().getVerseText(
            pendingPreviewModule_, pendingPreviewKey_);
    }
    html = applyPreviewHighlights(html);
    if (resourceType == "bible") {
        app_->mainWindow()->leftPane()->setVersePreviewText(
            html, pendingPreviewModule_, pendingPreviewKey_);
    } else {
        std::ostringstream wrapped;
        wrapped << "<div class=\"preview-verse-block\">\n";
        wrapped << "<div class=\"preview-verse-ref\">"
                << htmlEscape(pendingPreviewModule_);
        if (!pendingPreviewTitle_.empty()) {
            wrapped << " [" << htmlEscape(searchResourceTypeLabel(resourceType))
                    << "] " << htmlEscape(pendingPreviewTitle_);
        }
        wrapped << "</div>\n";
        wrapped << html << "\n</div>\n";
        app_->mainWindow()->leftPane()->setPreviewText(
            wrapped.str(), pendingPreviewModule_, pendingPreviewKey_);
    }
    lastPreviewModule_ = pendingPreviewModule_;
    lastPreviewKey_ = pendingPreviewKey_;
}

void SearchPanel::activateResultLine(int line, int mouseButton, bool isDoubleClick) {
    if (!app_ || !app_->mainWindow()) return;
    if (line <= 0 || line > static_cast<int>(results_.size())) return;

    const SearchResult& result = results_[line - 1];

    if (mouseButton == FL_MIDDLE_MOUSE) {
        if (resultIsBibleLike(result)) {
            app_->mainWindow()->openInNewStudyTab(result.module, result.key);
        }
        return;
    }

    if (mouseButton == FL_LEFT_MOUSE && isDoubleClick) {
        if (result.resourceType == "commentary") {
            app_->mainWindow()->showCommentary(result.module, result.key, currentSearchQuery_);
        } else if (result.resourceType == "dictionary") {
            app_->mainWindow()->showDictionaryEntry(result.module, result.key);
        } else if (result.resourceType == "general_book") {
            app_->mainWindow()->showGeneralBookEntry(result.module, result.key, currentSearchQuery_);
        } else {
            app_->mainWindow()->navigateTo(result.module, result.key);
        }
    }
}

void SearchPanel::showVerseListContextMenu(int screenX, int screenY) {
    if (!app_ || results_.empty()) return;

    if (std::any_of(results_.begin(), results_.end(),
                    [this](const SearchResult& result) {
                        return !resultIsBibleLike(result);
                    })) {
        return;
    }

    std::vector<verse_list_copy::Entry> entries;
    entries.reserve(results_.size());
    for (const auto& result : results_) {
        std::string key = trimCopy(result.key);
        if (key.empty()) continue;
        entries.push_back({result.module, key});
    }

    verse_list_copy::showVerseListCopyMenu(
        app_->swordManager(), entries, screenX, screenY);
}

void SearchPanel::onIndexingPoll(void* data) {
    auto* self = static_cast<SearchPanel*>(data);
    if (!self || !self->indexingIndicatorActive_) return;

    const bool searchActive = self->updateSearchProgressUi();
    self->updateLazySnippetUi();
    if (!searchActive) {
        self->updateIndexingIndicator();
    }
    Fl::repeat_timeout(kStatusPollDelaySec, onIndexingPoll, self);
}

void SearchPanel::onDeferredPreviewUpdate(void* data) {
    auto* self = static_cast<SearchPanel*>(data);
    if (!self) return;
    self->applyPendingPreviewUpdate();
}

void SearchPanel::onDeferredResultAppend(void* data) {
    auto* self = static_cast<SearchPanel*>(data);
    if (!self) return;
    self->appendResultBrowserBatch();
}

void SearchPanel::onFilterChoiceChanged(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<SearchPanel*>(data);
    if (!self) return;
    self->populateResourceTypes();
    self->populateBibleScopes();
    self->populateModules();
    self->updateFilterControls();
    self->updateIndexingIndicator();
    self->redraw();
}

void SearchPanel::onSortChoiceChanged(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<SearchPanel*>(data);
    if (!self) return;
    if (self->app_ && self->sortChoice_) {
        auto settings = self->app_->searchSettings();
        settings.resultSort = static_cast<SearchResultSort>(
            std::clamp(self->sortChoice_->value(), 0, 2));
        self->app_->setSearchSettings(settings);
        self->app_->savePreferences();
    }
    if (self->results_.empty()) return;
    SearchPanel::LazySnippetContext lazyContext = self->lazySnippetContext_;
    const bool resumeLazySnippets = lazyContext.active;
    self->cancelPendingResultAppend();
    self->cancelLazySnippetLoading();
    std::string canonicalModule;
    if (self->app_ && self->app_->mainWindow() && self->app_->mainWindow()->biblePane()) {
        canonicalModule = trimCopy(self->app_->mainWindow()->biblePane()->currentModule());
    }
    self->sortResultsForDisplay(canonicalModule);
    self->resultDisplayKeys_.assign(self->results_.size(), "");
    if (resumeLazySnippets) {
        self->prepareLazySnippetLoading(lazyContext);
    }
    self->rebuildResultBrowserItems();
    self->setResultCountLabel(self->resultSummarySuffix());
    self->redraw();
}

void SearchPanel::onResultSelect(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<SearchPanel*>(data);

    const SearchResult* result = self->selectedResult();
    if (!result) {
        return;
    }

    self->requestLazySnippetsForVisibleResults();
    self->schedulePreviewUpdate(*result);
}

void SearchPanel::onResultDoubleClick(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<SearchPanel*>(data);

    const SearchResult* result = self->selectedResult();
    if (!result) return;

    if (self->app_->mainWindow()) {
        if (result->resourceType == "commentary") {
            self->app_->mainWindow()->showCommentary(result->module, result->key, self->currentSearchQuery_);
        } else if (result->resourceType == "dictionary") {
            self->app_->mainWindow()->showDictionaryEntry(result->module, result->key);
        } else if (result->resourceType == "general_book") {
            self->app_->mainWindow()->showGeneralBookEntry(result->module, result->key, self->currentSearchQuery_);
        } else {
            self->app_->mainWindow()->navigateTo(result->module, result->key);
        }
    }
}

} // namespace verdad
