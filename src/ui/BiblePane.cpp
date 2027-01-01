#include "ui/BiblePane.h"
#include "app/VerdadApp.h"
#include "ui/BibleBookChoice.h"
#include "ui/FocusUtils.h"
#include "ui/HtmlWidget.h"
#include "ui/ItemChoice.h"
#include "ui/LabelFit.h"
#include "ui/MainWindow.h"
#include "ui/LeftPane.h"
#include "ui/ModuleChoiceUtils.h"
#include "ui/RightPane.h"
#include "ui/WrappingChoice.h"
#include "ui/WrappingInputChoice.h"
#include "ui/TagColors.h"
#include "ui/TagPanel.h"
#include "ui/VerseContext.h"
#include "reading/DateUtils.h"
#include "sword/ScriptureLink.h"
#include "sword/ScriptureReference.h"
#include "sword/SwordManager.h"
#include "tags/TagManager.h"
#include "app/BookNames.h"
#include "app/PerfTrace.h"
#include "app/Translations.h"

#include <FL/Fl.H>
#include <FL/Fl_SVG_Image.H>
#include <FL/fl_draw.H>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <functional>
#include <iomanip>
#include <sstream>

namespace verdad {

namespace {
constexpr int kNavH = 30;
constexpr int kContentPadding = 2;
constexpr int kParallelHeaderH = 28;
constexpr int kParallelHeaderSpacing = 6;
constexpr int kFloatingChoiceW = 280;
constexpr int kFloatingChoiceH = 24;
constexpr int kDailyReadingBarH = 30;
constexpr int kDailyReadingCompleteW = 92;
constexpr int kDailyReadingPlanButtonW = 30;
constexpr int kToolbarIconSize = 16;
constexpr int kDisplayOptionsIconSize = 18;
constexpr int kStrongsIconSize = 20;
constexpr int kInterlinearIconSize = 17;
constexpr int kHistoryChoiceWidth = 150; // Fits most refs while leaving room for history buttons.
constexpr int kParagraphButtonW = 25;
constexpr int kParallelButtonW = 25;
constexpr int kInterlinearButtonW = 28;
constexpr int kDisplayOptionsMenuButtonW = 40;
constexpr int kRedWordsButtonW = 34;
constexpr int kStrongsButtonW = 34;
constexpr int kMorphButtonW = 52;
constexpr int kGlossButtonW = 46;
constexpr int kTransliterationButtonW = 58;
constexpr int kFootnotesButtonW = 50;
constexpr int kCrossRefsButtonW = 46;
constexpr int kHighlightButtonW = 50;

enum DisplayOptionMenuIndex {
    kDisplayOptionParagraph = 0,
    kDisplayOptionRedWords,
    kDisplayOptionStrongs,
    kDisplayOptionMorph,
    kDisplayOptionGlosses,
    kDisplayOptionTransliterations,
    kDisplayOptionFootnotes,
    kDisplayOptionCrossRefs,
    kDisplayOptionHighlightTags,
};

enum class BibleToolbarIcon {
    DisplayOptions,
    Strongs,
    Interlinear,
    DailyReadingPlan,
};

WrappingInputChoice* historyInputChoice(Fl_Input_Choice* choice) {
    return static_cast<WrappingInputChoice*>(choice);
}

const VerdadApp::ThemePalette& currentThemePalette() {
    static const VerdadApp::ThemePalette fallback;
    if (auto* app = VerdadApp::instance()) return app->themePalette();
    return fallback;
}

std::string colorHex(Fl_Color color) {
    uchar red = 0;
    uchar green = 0;
    uchar blue = 0;
    Fl::get_color(color, red, green, blue);

    std::ostringstream out;
    out << '#'
        << std::hex << std::setfill('0')
        << std::setw(2) << static_cast<int>(red)
        << std::setw(2) << static_cast<int>(green)
        << std::setw(2) << static_cast<int>(blue);
    return out.str();
}

class CenteredIconMenuButton : public Fl_Menu_Button {
public:
    using Fl_Menu_Button::Fl_Menu_Button;

    void draw() override {
        Fl_Color bg = active_r() ? color() : fl_inactive(color());
        draw_box(box(), bg);

        Fl_Image* icon = active_r() || !deimage() ? image() : deimage();
        if (icon) {
            const int iconX = x() + ((w() - icon->w()) / 2);
            const int iconY = y() + ((h() - icon->h()) / 2);
            icon->draw(iconX, iconY);
        }

        if (Fl::focus() == this) {
            draw_focus();
        }
    }
};

int bibleToolbarIconSize(BibleToolbarIcon icon) {
    switch (icon) {
    case BibleToolbarIcon::DisplayOptions:
        return kDisplayOptionsIconSize;
    case BibleToolbarIcon::Strongs:
        return kStrongsIconSize;
    case BibleToolbarIcon::Interlinear:
        return kInterlinearIconSize;
    case BibleToolbarIcon::DailyReadingPlan:
        return kToolbarIconSize;
    }

    return kToolbarIconSize;
}

std::string bibleToolbarIconSvg(BibleToolbarIcon icon) {
    const auto& palette = currentThemePalette();
    const std::string foreground = colorHex(palette.foreground);
    const std::string success = colorHex(palette.success);

    switch (icon) {
    case BibleToolbarIcon::DisplayOptions:
        return R"SVG(
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16">
  <path d="M2.4 4.4h11.2M2.4 8h11.2M2.4 11.6h11.2"
        fill="none"
        stroke=")SVG" + foreground + R"SVG("
        stroke-width="1.8"
        stroke-linecap="round"/>
  <circle cx="5.5" cy="4.4" r="1.6" fill=")SVG" + foreground + R"SVG("/>
  <circle cx="10.5" cy="8" r="1.6" fill=")SVG" + foreground + R"SVG("/>
  <circle cx="7.1" cy="11.6" r="1.6" fill=")SVG" + foreground + R"SVG("/>
</svg>
)SVG";
    case BibleToolbarIcon::Strongs:
        return R"SVG(
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 350 2250 1300">
  <path fill=")SVG" + foreground + R"SVG("
        d="M673 857q20 -72 35 -122t26.5 -80.5t20.5 -44.5t17 -14q14 0 36 11t43 26.5t36 31t15 24.5q0 25 -11.5 62.5t-30.5 82t-43 93t-48.5 94.5t-48.5 87t-42 70q-2 5 -3.5 22t-1.5 37q0 36 10.5 63t28.5 44.5t42.5 26.5t52.5 9q40 0 83.5 -18.5t74.5 -65.5l9 4q7 20 7 53q0 39 -15 73.5t-41 60t-62.5 40t-79.5 14.5q-39 0 -72 -14t-58 -45t-39 -80t-14 -118l-3 -1q-82 129 -165.5 197.5t-158.5 68.5q-39 0 -67.5 -16.5t-49 -43.5t-34 -61.5t-21 -71.5t-10.5 -72.5t-3 -63.5q0 -65 9 -136.5t27.5 -140t47 -130.5t67 -109t87 -74.5t107.5 -27.5q45 0 81 22.5t65.5 58.5t52.5 81.5t41 92.5zM649 950q-16 -40 -34 -75.5t-40 -62.5t-48 -43t-58 -16q-42 0 -79.5 21.5t-69.5 57.5t-58 83.5t-44 99t-27.5 103.5t-9.5 97q0 30 5.5 58.5t18 51t34.5 36.5t55 14q44 0 87.5 -20t84.5 -55t80 -84t74 -106q5 -35 12 -76t17 -84z"/>
  <path fill=")SVG" + foreground + R"SVG("
        d="M1409 1535q-23 -17 -44.5 -26.5t-51.5 -9.5q-32 0 -74.5 11.5t-108.5 34.5q-7 -7 -14.5 -19t-10.5 -25q31 -24 69.5 -51t83.5 -55q-35 -38 -59 -70t-39 -59.5t-21.5 -53.5t-6.5 -52q0 -32 9.5 -66.5t30 -75t52.5 -88t77 -106.5q-28 -30 -52.5 -55t-43 -48t-29 -44.5t-10.5 -45.5q0 -29 13 -56q23 -48 48.5 -91.5t51.5 -88.5q11 -3 25 -1.5t25 6.5q-1 8 -1 17v16q0 21 3 40.5t11 39.5t22 42t37 48q42 45 89.5 92.5t96.5 94t98 91t94 85.5q32 -34 54.5 -60.5t37 -46.5t21 -36t6.5 -31q0 -23 -15.5 -43.5t-52.5 -52.5q-30 -26 -49 -44t-29.5 -32.5t-14 -26.5t-3.5 -26q0 -24 29.5 -67.5t101.5 -109.5q8 -2 21 2t23 9q-1 10 -1.5 17t-0.5 13q0 11 3 20t12 19.5t25 25.5t42 38q58 52 81 82.5t23 55.5q0 19 -8.5 47t-35.5 69.5t-76.5 99.5t-131.5 137q43 39 73.5 67.5t52.5 49.5t37.5 36t28.5 27q39 36 60 65t21 52q0 18 -8 37q-20 46 -38 90t-37 93q-25 2 -44 -3q-15 -40 -35.5 -74t-44 -64t-49.5 -57t-52 -53q-53 -52 -114.5 -110t-121.5 -113t-113.5 -103t-91.5 -81q-44 58 -58.5 99.5t-14.5 78.5q0 30 13.5 61t43 68t76.5 82t115 105q2 5 0 10z"/>
</svg>
)SVG";
    case BibleToolbarIcon::Interlinear:
        // Outlined from Linux Libertine O Regular so the icon does not depend
        // on the font being installed at runtime.
        return R"SVG(
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 26.25 20.8">
  <g fill=")SVG" + foreground + R"SVG(" transform="translate(0 20.703125)">
    <path d="M6.109375-3.90625v-12.828125c0-2.65625.546875-2.8125 2.78125-2.90625.203125-.203125.203125-.875 0-1.0625-1.40625.03125-2.9375.0625-4.15625.0625-1.09375 0-2.625-.03125-4.125-.0625-.1875.1875-.1875.859375 0 1.0625 2.234375.09375 2.78125.25 2.78125 2.90625V-3.90625c0 2.65625-.546875 2.8125-2.78125 2.921875-.1875.1875-.1875.859375 0 1.046875C2.046875.03125 3.578125 0 4.765625 0c1.125 0 2.6875.03125 4.125.0625.203125-.1875.203125-.859375 0-1.046875-2.234375-.109375-2.78125-.265625-2.78125-2.921875Z"/>
    <path transform="translate(10)" d="M4.765625 0h6.78125c.90625 0 3.84375.0625 3.84375.0625.328125-1.59375.640625-3.671875.828125-5.34375-.3125-.125-.671875-.1875-1.046875-.15625-.640625 2.296875-1.828125 4.1875-5.21875 4.1875h-2.015625c-1.25 0-1.828125-.609375-1.828125-2.234375v-13.25c0-2.65625.546875-2.8125 2.78125-2.90625.203125-.203125.203125-.875 0-1.0625-1.4375.03125-2.9375.0625-4.15625.0625-1.1875 0-2.65625-.03125-4.125-.0625-.1875.1875-.1875.859375 0 1.0625 2.234375.09375 2.78125.25 2.78125 2.90625V-3.90625c0 2.65625-.546875 2.8125-2.78125 2.921875-.1875.1875-.1875.859375 0 1.046875C1.859375.03125 3.6875 0 4.765625 0Z"/>
  </g>
</svg>
)SVG";
    case BibleToolbarIcon::DailyReadingPlan:
        return R"SVG(
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16">
  <rect x="2.5" y="4.1" width="11" height="9.4" rx="1.6"
        fill="none"
        stroke=")SVG" + foreground + R"SVG("
        stroke-width="1.4"/>
  <path d="M5 3.1v2.2M11 3.1v2.2M2.5 6.8h11"
        fill="none"
        stroke=")SVG" + foreground + R"SVG("
        stroke-width="1.4"
        stroke-linecap="round"/>
  <path d="M5.2 9.8l1.4 1.4 3.3-3.3"
        fill="none"
        stroke=")SVG" + success + R"SVG("
        stroke-width="1.6"
        stroke-linecap="round"
        stroke-linejoin="round"/>
</svg>
)SVG";
    }

    return "";
}

Fl_SVG_Image* makeBibleToolbarIcon(BibleToolbarIcon icon) {
    std::string svg = bibleToolbarIconSvg(icon);
    const int iconSize = bibleToolbarIconSize(icon);
    auto* image = new Fl_SVG_Image(nullptr, svg.c_str());
    if (image->fail()) {
        delete image;
        return nullptr;
    }
    image->scale(iconSize, iconSize, 1, 1);
    return image;
}

void configureBibleToolbarIcon(Fl_Widget* widget, BibleToolbarIcon icon) {
    if (!widget) return;

    Fl_SVG_Image* image = makeBibleToolbarIcon(icon);
    if (!image) return;

    widget->label(nullptr);
    widget->bind_image(image);

    const int iconSize = bibleToolbarIconSize(icon);
    Fl_Image* inactiveImage = image->copy(iconSize, iconSize);
    if (inactiveImage) {
        inactiveImage->inactive();
        widget->bind_deimage(inactiveImage);
    }
}

void setToggleMenuItemValue(Fl_Menu_Button* button, int index, bool enabled) {
    if (!button || index < 0 || index >= button->size()) return;
    button->mode(index, FL_MENU_TOGGLE | (enabled ? FL_MENU_VALUE : 0));
}

std::string htmlEscape(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (char c : text) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        default: out.push_back(c); break;
        }
    }
    return out;
}

struct TagColorContext {
    std::string defaultMarkerColor;
    std::string defaultHighlightColor;
    tag_colors::Rgb contentBackground;
    bool darkTheme = false;
    bool highlight = false;
};

TagColorContext tagColorContext(VerdadApp* app) {
    TagColorContext ctx;
    const auto& options = app->optionDisplaySettings();
    ctx.defaultMarkerColor = tag_colors::normalizeHex(options.defaultTagColor);
    if (ctx.defaultMarkerColor.empty()) {
        ctx.defaultMarkerColor = tag_colors::kInitialDefaultMarkerColor;
    }
    ctx.defaultHighlightColor = tag_colors::normalizeHex(options.defaultTagHighlightColor);
    ctx.contentBackground = tag_colors::fromFlColor(app->themePalette().contentBackground);
    ctx.darkTheme = app->isDarkTheme();
    ctx.highlight = options.highlightTaggedVerses;
    return ctx;
}

/// Pick the color to show for a set of tags: the first tag with its own
/// color wins, otherwise the default (which may be empty).
std::string pickTagColor(const std::vector<Tag>& tags, const std::string& fallback) {
    for (const auto& tag : tags) {
        std::string color = tag_colors::normalizeHex(tag.color);
        if (!color.empty()) return color;
    }
    return tags.empty() ? std::string() : fallback;
}

/// Build the "Tag" markers for a verse. When highlighting is on, also returns
/// the verse's highlight style through highlightStyleOut.
std::string buildVerseTagMarkersHtml(VerdadApp* app,
                                     const TagColorContext& colors,
                                     const std::string& verseRef,
                                     std::string* highlightStyleOut) {
    if (!app) return "";

    const TagManager& tagMgr = app->tagManager();
    VerseTagCoverage coverage = tagMgr.getVerseTagCoverage(verseRef);
    if (coverage.empty()) {
        // Fall back to exact matching for keys the range parser cannot read.
        coverage.starting = tagMgr.getTagsForVerse(verseRef);
        if (coverage.starting.empty()) return "";
    }

    if (highlightStyleOut && colors.highlight) {
        std::vector<Tag> all = coverage.starting;
        all.insert(all.end(), coverage.continuing.begin(), coverage.continuing.end());
        const std::string color = pickTagColor(all, colors.defaultHighlightColor);
        *highlightStyleOut = tag_colors::highlightStyle(
            color, colors.contentBackground, colors.darkTheme);
    }

    const std::string escapedVerseRef = htmlEscape(verseRef);
    auto appendMarker = [&](std::ostringstream& html,
                            const std::vector<Tag>& tags,
                            bool continued,
                            const std::string& heading,
                            const std::vector<std::string>& ranges) {
        std::ostringstream tooltip;
        if (!heading.empty()) tooltip << heading;
        for (size_t i = 0; i < tags.size(); ++i) {
            if (i || !heading.empty()) tooltip << "\n";
            tooltip << tagMgr.tagPath(tags[i].name);
        }
        for (const auto& range : ranges) {
            tooltip << "\n" << tr("Range: {verses}", {{"verses", referenceText(range)}});
        }

        html << "<a class=\"verse-tag-marker"
             << (continued ? " verse-tag-continued" : "") << "\""
             << " href=\"tags:" << escapedVerseRef << "\""
             << " title=\"" << htmlEscape(tooltip.str()) << "\"";
        const std::string style = tag_colors::markerStyle(
            pickTagColor(tags, colors.defaultMarkerColor),
            colors.contentBackground, colors.darkTheme, continued);
        if (!style.empty()) {
            html << " style=\"" << htmlEscape(style) << "\"";
        }
        html << ">" << trc("beside a verse", "Tag") << "</a>";
    };

    std::ostringstream html;
    html << "<span class=\"verse-tags\">";
    if (!coverage.starting.empty()) {
        appendMarker(html, coverage.starting, false, "", coverage.startingRanges);
    }
    if (!coverage.continuing.empty()) {
        appendMarker(html, coverage.continuing, true,
                     tr("Continued from an earlier verse:"), {});
    }
    html << "</span>";
    return html.str();
}

int verseNumberFromRef(const std::string& verseRef) {
    const size_t colon = verseRef.rfind(':');
    if (colon == std::string::npos) return 0;
    try {
        return std::stoi(verseRef.substr(colon + 1));
    } catch (...) {
        return 0;
    }
}

/// Add inline highlight styles to the verse elements (id="vN") in rendered
/// chapter HTML.
void applyVerseHighlights(std::string& html,
                          const std::vector<std::pair<int, std::string>>& highlights) {
    for (const auto& entry : highlights) {
        if (entry.first <= 0 || entry.second.empty()) continue;
        const std::string idAttr = "id=\"v" + std::to_string(entry.first) + "\"";
        const size_t pos = html.find(idAttr);
        if (pos == std::string::npos) continue;
        html.insert(pos + idAttr.size(),
                    " style=\"" + htmlEscape(entry.second) + "\"");
    }
}

/// Shown in place of the chapter.
std::string chapterNotice(const std::string& text) {
    return "<div class=\"chapter\"><p><i>" + htmlEscape(text) + "</i></p></div>";
}

std::string verseElementId(int verse) {
    return verse > 0 ? "v" + std::to_string(verse) : "";
}

std::string selectedVerseInlineStyleSnippet() {
    return "--verdad-selected-verse:1;color:" +
           colorHex(currentThemePalette().success) + " !important;";
}

std::string monthDayLabel(const std::string& isoDate) {
    reading::Date date{};
    if (!reading::parseIsoDate(isoDate, date)) {
        date = reading::today();
    }
    return reading::formatMonthAndDay(date);
}

std::string decodeBasicHtmlEntities(const std::string& text) {
    std::string out;
    out.reserve(text.size());

    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '&') {
            out.push_back(text[i]);
            continue;
        }

        size_t semi = text.find(';', i + 1);
        if (semi == std::string::npos) {
            out.push_back(text[i]);
            continue;
        }

        const std::string entity = text.substr(i, semi - i + 1);
        if (entity == "&amp;") out.push_back('&');
        else if (entity == "&lt;") out.push_back('<');
        else if (entity == "&gt;") out.push_back('>');
        else if (entity == "&quot;") out.push_back('"');
        else if (entity == "&#39;") out.push_back('\'');
        else if (entity == "&nbsp;") out.push_back(' ');
        else {
            out += entity;
            i = semi;
            continue;
        }
        i = semi;
    }

    return out;
}

std::string stripSimpleHtml(const std::string& html) {
    std::string text;
    text.reserve(html.size());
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
        if (!inTag) text.push_back(c);
    }
    return decodeBasicHtmlEntities(text);
}

class DailyReadingBarWidget : public Fl_Widget {
public:
    struct Chunk {
        std::string text;
        std::string link;
    };

    using LinkCallback = std::function<void(const std::string&)>;

    DailyReadingBarWidget(int X, int Y, int W, int H, const char* label = nullptr)
        : Fl_Widget(X, Y, W, H, label) {
        box(FL_FLAT_BOX);
        color(FL_BACKGROUND_COLOR);
        labelfont(FL_HELVETICA);
        labelsize(12);
    }

    void setChunks(std::vector<Chunk> chunks) {
        chunks_ = std::move(chunks);
        redraw();
    }

    void setLinkCallback(LinkCallback callback) {
        linkCallback_ = std::move(callback);
    }

    int handle(int event) override {
        switch (event) {
        case FL_MOVE:
        case FL_ENTER: {
            updateHover(linkIndexAt(Fl::event_x(), Fl::event_y()));
            return 1;
        }
        case FL_LEAVE:
            updateHover(-1);
            return 1;
        case FL_PUSH:
            if (Fl::event_button() == FL_LEFT_MOUSE) {
                int index = linkIndexAt(Fl::event_x(), Fl::event_y());
                if (index >= 0 && index < static_cast<int>(hitRects_.size()) &&
                    linkCallback_) {
                    linkCallback_(hitRects_[static_cast<size_t>(index)].link);
                    return 1;
                }
            }
            break;
        default:
            break;
        }
        return Fl_Widget::handle(event);
    }

    void draw() override {
        const auto& palette = currentThemePalette();
        fl_push_clip(x(), y(), w(), h());
        fl_color(color());
        fl_rectf(x(), y(), w(), h());

        hitRects_.clear();

        fl_font(labelfont(), labelsize());
        const int baseline = y() + ((h() + fl_height()) / 2) - fl_descent();
        int cursorX = x() + 4;
        const int maxX = x() + w() - 4;

        for (const auto& chunk : chunks_) {
            if (chunk.text.empty() || cursorX >= maxX) continue;

            int chunkW = 0;
            int chunkH = 0;
            fl_measure(chunk.text.c_str(), chunkW, chunkH, 0);
            if (chunkW <= 0) continue;

            const int drawW = std::min(chunkW, maxX - cursorX);
            if (drawW <= 0) break;

            const bool isLink = !chunk.link.empty();
            fl_color(isLink ? palette.link : palette.foreground);
            fl_draw(chunk.text.c_str(),
                    cursorX,
                    y(),
                    drawW,
                    h(),
                    FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_CLIP);

            if (isLink) {
                HitRect rect;
                rect.x = cursorX;
                rect.y = y();
                rect.w = drawW;
                rect.h = h();
                rect.link = chunk.link;
                hitRects_.push_back(std::move(rect));

                if (hoveredLink_ == static_cast<int>(hitRects_.size()) - 1) {
                    fl_color(palette.link);
                    fl_line(cursorX, baseline + 1, cursorX + drawW, baseline + 1);
                }
            }

            cursorX += drawW;
        }

        fl_pop_clip();
    }

private:
    struct HitRect {
        int x = 0;
        int y = 0;
        int w = 0;
        int h = 0;
        std::string link;
    };

    int linkIndexAt(int mouseX, int mouseY) const {
        for (size_t i = 0; i < hitRects_.size(); ++i) {
            const auto& rect = hitRects_[i];
            if (mouseX >= rect.x && mouseX < rect.x + rect.w &&
                mouseY >= rect.y && mouseY < rect.y + rect.h) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    void updateHover(int hoveredLink) {
        if (hoveredLink_ == hoveredLink) return;
        hoveredLink_ = hoveredLink;
        if (window()) {
            window()->cursor(hoveredLink_ >= 0 ? FL_CURSOR_HAND : FL_CURSOR_DEFAULT);
        }
        redraw();
    }

    std::vector<Chunk> chunks_;
    std::vector<HitRect> hitRects_;
    LinkCallback linkCallback_;
    int hoveredLink_ = -1;
};

std::vector<DailyReadingBarWidget::Chunk> chunksFromSummaryHtml(const std::string& html) {
    std::vector<DailyReadingBarWidget::Chunk> chunks;
    size_t cursor = 0;

    while (cursor < html.size()) {
        size_t anchorStart = html.find("<a", cursor);
        if (anchorStart == std::string::npos) {
            std::string text = stripSimpleHtml(html.substr(cursor));
            if (!text.empty()) chunks.push_back({text, ""});
            break;
        }

        if (anchorStart > cursor) {
            std::string text = stripSimpleHtml(html.substr(cursor, anchorStart - cursor));
            if (!text.empty()) chunks.push_back({text, ""});
        }

        size_t hrefStart = html.find("href=\"", anchorStart);
        if (hrefStart == std::string::npos) break;
        hrefStart += 6;
        size_t hrefEnd = html.find('"', hrefStart);
        if (hrefEnd == std::string::npos) break;

        size_t contentStart = html.find('>', hrefEnd);
        if (contentStart == std::string::npos) break;
        ++contentStart;

        size_t anchorEnd = html.find("</a>", contentStart);
        if (anchorEnd == std::string::npos) break;

        std::string link = html.substr(hrefStart, hrefEnd - hrefStart);
        std::string text = stripSimpleHtml(html.substr(contentStart, anchorEnd - contentStart));
        if (!text.empty()) chunks.push_back({text, link});

        cursor = anchorEnd + 4;
    }

    return chunks;
}

bool summaryHtmlHasReadingLinks(const std::string& html) {
    return html.find("<a ") != std::string::npos ||
           html.find("<a href=") != std::string::npos;
}

} // namespace

BiblePane::BiblePane(VerdadApp* app, int X, int Y, int W, int H)
    : Fl_Group(X, Y, W, H)
    , app_(app)
    , navBar_(nullptr)
    , bookChoice_(nullptr)
    , chapterChoice_(nullptr)
    , moduleChoice_(nullptr)
    , prevButton_(nullptr)
    , nextButton_(nullptr)
    , historyLeftSeparator_(nullptr)
    , historyBackButton_(nullptr)
    , historyChoice_(nullptr)
    , historyForwardButton_(nullptr)
    , historyRightSeparator_(nullptr)
    , moduleRightSeparator_(nullptr)
    , parallelButton_(nullptr)
    , interlinearButton_(nullptr)
    , paragraphButton_(nullptr)
    , redWordsToggleButton_(nullptr)
    , parallelAddButton_(nullptr)
    , strongsToggleButton_(nullptr)
    , morphToggleButton_(nullptr)
    , footnotesToggleButton_(nullptr)
    , crossRefsToggleButton_(nullptr)
    , displayOptionsMenuButton_(nullptr)
    , crossRefsRightSeparator_(nullptr)
    , navSpacer_(nullptr)
    , parallelHeader_(nullptr)
    , dailyReadingBar_(nullptr)
    , dailyReadingBarWidget_(nullptr)
    , dailyReadingCompleteButton_(nullptr)
    , dailyReadingPlanButton_(nullptr)
    , toolbarIconsInitialized_(false)
    , toolbarIconsForDarkTheme_(false)
    , htmlWidget_(nullptr)
    , currentBook_("Genesis")
    , currentChapter_(1) {
    box(FL_FLAT_BOX);
    //color(FL_BACKGROUND2_COLOR);

    begin();

    navBar_ = new Fl_Group(X, Y, W, kNavH);
    //navBar_->box(FL_FLAT_BOX);
    //navBar_->color(FL_BACKGROUND2_COLOR);
    navBar_->begin();
    buildNavBar();
    navBar_->end();
    // Buttons that don't fit must not be drawn on the pane beside this one.
    navBar_->clip_children(1);

    int contentY = Y + kNavH + kContentPadding;
    int contentH = H - kNavH - kContentPadding;

    parallelHeader_ = new Fl_Group(X, contentY, W, kParallelHeaderH);
    //parallelHeader_->box(FL_FLAT_BOX);
    //parallelHeader_->color(FL_BACKGROUND2_COLOR);
    parallelHeader_->end();
    parallelHeader_->hide();

    dailyReadingBar_ = new Fl_Group(X, Y + H - kDailyReadingBarH, W, kDailyReadingBarH);
    dailyReadingBar_->box(FL_THIN_UP_BOX);
    dailyReadingBar_->color(FL_BACKGROUND_COLOR);
    dailyReadingBar_->begin();
    dailyReadingBarWidget_ = new DailyReadingBarWidget(
        X + 4,
        dailyReadingBar_->y() + 2,
        std::max(20, W - kDailyReadingCompleteW - kDailyReadingPlanButtonW - 16),
        std::max(20, kDailyReadingBarH - 4));
    static_cast<DailyReadingBarWidget*>(dailyReadingBarWidget_)->setLinkCallback(
        [this](const std::string& url) { onDailyReadingBarLink(url); });
    dailyReadingCompleteButton_ = new Fl_Check_Button(
        X + W - kDailyReadingPlanButtonW - kDailyReadingCompleteW - 6,
        dailyReadingBar_->y() + 5,
        kDailyReadingCompleteW,
        std::max(20, kDailyReadingBarH - 10),
        tr("Completed"));
    dailyReadingCompleteButton_->callback(onDailyReadingComplete, this);
    dailyReadingPlanButton_ = new Fl_Button(X + W - kDailyReadingPlanButtonW - 4,
                                            dailyReadingBar_->y() + 3,
                                            kDailyReadingPlanButtonW,
                                            std::max(20, kDailyReadingBarH - 6),
                                            nullptr);
    configureBibleToolbarIcon(dailyReadingPlanButton_, BibleToolbarIcon::DailyReadingPlan);
    dailyReadingPlanButton_->callback(onDailyReadingPlanButton, this);
    dailyReadingPlanButton_->tooltip(tr("Reading Plan"));
    dailyReadingBar_->end();

    htmlWidget_ = new HtmlWidget(X, contentY, W, std::max(20, contentH - kDailyReadingBarH));

    std::string cssFile = app_->getDataDir() + "/master.css";
    std::ifstream cssStream(cssFile);
    if (cssStream.is_open()) {
        std::string css((std::istreambuf_iterator<char>(cssStream)),
                         std::istreambuf_iterator<char>());
        htmlWidget_->setMasterCSS(css);
    }

    htmlWidget_->setLinkCallback(
        [this](const std::string& url) { onLinkClicked(url); });
    htmlWidget_->setHoverCallback(
        [this](const std::string& word, const std::string& href,
               const std::string& strong, const std::string& morph,
               const std::string& module,
               int x, int y) {
            onWordHover(word, href, strong, morph, module, x, y);
        });
    htmlWidget_->setContextCallback(
        [this](const std::string& word, const std::string& href,
               const std::string& strong, const std::string& morph,
               const std::string& module,
               int x, int y) {
            onContextMenu(word, href, strong, morph, module, x, y);
        });

    // The last child is the first to get the events of the mouse.
    floatingChoice_ = newBibleChoice(X, contentY, kFloatingChoiceW, kFloatingChoiceH);
    floatingChoice_->callback(onFloatingChoice, this);
    floatingChoice_->setCancelCallback([this] { closeFloatingChoice(); });
    floatingChoice_->hide();

    end();
    resizable(htmlWidget_);

    // Toolbar controls never keep focus; the Bible text does.
    ui_focus::clearChromeFocus(this);
    historyChoice_->menubutton()->clear_visible_focus();

    if (parallelAddButton_) {
        parallelAddButton_->hide();
    }
    syncToolbarIcons();
    syncOptionButtons();
    layoutNavBarControls();
    refreshDailyReadingPlanBar();

}

BiblePane::~BiblePane() {
    clearParallelHeader();
}

void BiblePane::draw() {
    Fl_Group::draw();
    // The text is often drawn without the rest, and then it covers what lies on it.
    if (floatingChoice_->visible()) draw_child(*floatingChoice_);
}

int BiblePane::handle(int event) {
    // Escape in the location entry discards the typed text.
    if (event == FL_KEYBOARD && historyChoice_ &&
        Fl::focus() == historyChoice_->input() &&
        Fl::event_key() == FL_Escape) {
        syncReferenceInput();
        focusText();
        return 1;
    }

    // Keep these keys local to the Bible text, leaving toolbar inputs and
    // modified shortcuts to their normal handlers.
    if (event == FL_KEYBOARD && Fl::focus() == htmlWidget_ &&
        !(Fl::event_state() & (FL_SHIFT | FL_CTRL | FL_ALT | FL_META))) {
        switch (Fl::event_key()) {
        case FL_Left:
            prevChapter();
            return 1;
        case FL_Right:
            nextChapter();
            return 1;
        case FL_Up:
            moveVerse(-1);
            return 1;
        case FL_Down:
            moveVerse(1);
            return 1;
        case FL_Page_Up:
            navigateBook(-1);
            return 1;
        case FL_Page_Down:
            navigateBook(1);
            return 1;
        default:
            break;
        }
    }
    return Fl_Group::handle(event);
}

void BiblePane::resize(int X, int Y, int W, int H) {
    Fl_Group::resize(X, Y, W, H);

    if (!navBar_ || !bookChoice_ || !chapterChoice_ || !moduleChoice_ ||
        !prevButton_ || !nextButton_ || !historyLeftSeparator_ ||
        !historyBackButton_ || !historyChoice_ || !historyForwardButton_ ||
        !historyRightSeparator_ || !moduleRightSeparator_ ||
        !parallelButton_ || !interlinearButton_ || !paragraphButton_ ||
        !redWordsToggleButton_ ||
        !parallelAddButton_ ||
        !strongsToggleButton_ || !morphToggleButton_ || !glossToggleButton_ ||
        !transliterationToggleButton_ ||
        !footnotesToggleButton_ || !crossRefsToggleButton_ ||
        !highlightToggleButton_ ||
        !displayOptionsMenuButton_ || !crossRefsRightSeparator_ ||
        !navSpacer_ || !parallelHeader_ || !dailyReadingBar_ ||
        !dailyReadingBarWidget_ || !dailyReadingCompleteButton_ ||
        !dailyReadingPlanButton_ || !htmlWidget_) {
        return;
    }

    closeFloatingChoice();

    const int navH = kNavH;
    const int padding = kContentPadding;
    layoutNavBarControls();

    int contentY = Y + navH + padding;
    int headerH = (parallelMode_ ? kParallelHeaderH : 0);
    parallelHeader_->resize(X, contentY, W, headerH);
    if (parallelMode_) {
        parallelHeader_->show();
    } else {
        parallelHeader_->hide();
    }
    parallelHeader_->damage(FL_DAMAGE_ALL);
    layoutParallelHeader();

    layoutDailyReadingBar();
    int textY = contentY + headerH;
    int textH = std::max(20, H - navH - padding - headerH - kDailyReadingBarH);
    htmlWidget_->resize(X, textY, W, textH);
}

void BiblePane::layoutNavBarControls() {
    if (!navBar_ || !bookChoice_ || !chapterChoice_ || !moduleChoice_ ||
        !prevButton_ || !nextButton_ || !historyLeftSeparator_ ||
        !historyBackButton_ || !historyChoice_ || !historyForwardButton_ ||
        !historyRightSeparator_ || !moduleRightSeparator_ ||
        !parallelButton_ || !interlinearButton_ || !paragraphButton_ ||
        !redWordsToggleButton_ ||
        !parallelAddButton_ || !strongsToggleButton_ || !morphToggleButton_ ||
        !glossToggleButton_ || !transliterationToggleButton_ ||
        !footnotesToggleButton_ || !crossRefsToggleButton_ ||
        !highlightToggleButton_ ||
        !displayOptionsMenuButton_ || !crossRefsRightSeparator_ ||
        !navSpacer_) {
        return;
    }

    const int spacing = 2;
    const int buttonW = 30;
    const int historyBtnW = 24;
    const int separatorW = 4;
    const int bookW = 120;
    const int chapW = 50;
    const int moduleW = 100;
    const int historyW = kHistoryChoiceWidth;

    navBar_->resize(x(), y(), w(), kNavH);
    const int cy = y() + 2;
    const int nh = kNavH - 4;
    int cx = x() + 2;

    prevButton_->resize(cx, cy, buttonW, nh);
    cx += buttonW + spacing;

    bookChoice_->resize(cx, cy, bookW, nh);
    cx += bookW + spacing;

    chapterChoice_->resize(cx, cy, chapW, nh);
    cx += chapW + spacing;

    nextButton_->resize(cx, cy, buttonW, nh);
    cx += buttonW + spacing;

    historyLeftSeparator_->resize(cx, cy + 4, separatorW, std::max(10, nh - 8));
    cx += separatorW + spacing;

    historyBackButton_->resize(cx, cy, historyBtnW, nh);
    cx += historyBtnW + spacing;

    historyChoice_->resize(cx, cy, historyW, nh);
    cx += historyW + spacing;

    historyForwardButton_->resize(cx, cy, historyBtnW, nh);
    cx += historyBtnW + spacing;

    historyRightSeparator_->resize(cx, cy + 4, separatorW, std::max(10, nh - 8));
    cx += separatorW + spacing;

    moduleChoice_->resize(cx, cy, moduleW, nh);
    cx += moduleW + spacing;

    moduleRightSeparator_->resize(cx, cy + 4, separatorW, std::max(10, nh - 8));
    cx += separatorW + spacing;

    const int visibleComparisonControlsW =
        kParallelButtonW + spacing + kInterlinearButtonW +
        ((parallelMode_ || interlinearMode_) ? spacing + kParallelButtonW : 0);
    const int expandedDisplayOptionsW =
        kParagraphButtonW + spacing +
        kRedWordsButtonW + spacing +
        kStrongsButtonW + spacing +
        kMorphButtonW + spacing +
        kGlossButtonW + spacing +
        kTransliterationButtonW + spacing +
        kFootnotesButtonW + spacing +
        kCrossRefsButtonW + spacing +
        kHighlightButtonW +
        spacing + separatorW + spacing +
        visibleComparisonControlsW;
    const bool collapseDisplayOptions = cx + expandedDisplayOptionsW > x() + w() - 2;

    if (collapseDisplayOptions) {
        displayOptionsMenuButton_->show();
        displayOptionsMenuButton_->resize(cx, cy, kDisplayOptionsMenuButtonW, nh);
        paragraphButton_->hide();
        redWordsToggleButton_->hide();
        strongsToggleButton_->hide();
        morphToggleButton_->hide();
        glossToggleButton_->hide();
        transliterationToggleButton_->hide();
        footnotesToggleButton_->hide();
        crossRefsToggleButton_->hide();
        highlightToggleButton_->hide();
        cx += kDisplayOptionsMenuButtonW + spacing;
    } else {
        displayOptionsMenuButton_->hide();

        paragraphButton_->show();
        paragraphButton_->resize(cx, cy, kParagraphButtonW, nh);
        cx += kParagraphButtonW + spacing;

        redWordsToggleButton_->show();
        redWordsToggleButton_->resize(cx, cy, kRedWordsButtonW, nh);
        cx += kRedWordsButtonW + spacing;

        strongsToggleButton_->show();
        strongsToggleButton_->resize(cx, cy, kStrongsButtonW, nh);
        cx += kStrongsButtonW + spacing;

        morphToggleButton_->show();
        morphToggleButton_->resize(cx, cy, kMorphButtonW, nh);
        cx += kMorphButtonW + spacing;

        glossToggleButton_->show();
        glossToggleButton_->resize(cx, cy, kGlossButtonW, nh);
        cx += kGlossButtonW + spacing;

        transliterationToggleButton_->show();
        transliterationToggleButton_->resize(cx, cy, kTransliterationButtonW, nh);
        cx += kTransliterationButtonW + spacing;

        footnotesToggleButton_->show();
        footnotesToggleButton_->resize(cx, cy, kFootnotesButtonW, nh);
        cx += kFootnotesButtonW + spacing;

        crossRefsToggleButton_->show();
        crossRefsToggleButton_->resize(cx, cy, kCrossRefsButtonW, nh);
        cx += kCrossRefsButtonW + spacing;

        highlightToggleButton_->show();
        highlightToggleButton_->resize(cx, cy, kHighlightButtonW, nh);
        cx += kHighlightButtonW + spacing;
    }

    crossRefsRightSeparator_->resize(cx, cy + 4, separatorW, std::max(10, nh - 8));
    cx += separatorW + spacing;

    parallelButton_->resize(cx, cy, kParallelButtonW, nh);
    cx += kParallelButtonW + spacing;

    interlinearButton_->resize(cx, cy, kInterlinearButtonW, nh);
    cx += kInterlinearButtonW + spacing;

    parallelAddButton_->resize(cx, cy, kParallelButtonW, nh);
    if (parallelMode_ || interlinearMode_) {
        parallelAddButton_->show();
        cx += kParallelButtonW + spacing;
    } else {
        parallelAddButton_->hide();
    }

    int spacerW = std::max(0, (x() + w() - 2) - cx);
    navSpacer_->resize(cx, cy, spacerW, nh);
}

bool BiblePane::navigateTo(const std::string& book, int chapter, int verse) {
    if (moduleName_.empty()) return false;
    const std::string canonicalBook = app_
        ? scripture::canonicalBookLabelForModule(app_->swordManager(), moduleName_, book)
        : module_choice::trimCopy(book);
    if (canonicalBook.empty()) return false;

    if (canonicalBook == currentBook_ && chapter == currentChapter_) {
        selectVerse(verse);
        return true;
    }

    currentBook_ = canonicalBook;
    currentChapter_ = chapter;
    int maxVerse = app_->swordManager().getVerseCount(moduleName_, currentBook_, currentChapter_);
    if (maxVerse <= 0) maxVerse = 1;
    currentVerse_ = std::max(1, std::min(verse, maxVerse));

    selectCurrentBook();

    updateDisplay();
    syncReferenceInput();
    if (htmlWidget_ && currentVerse_ > 0) {
        htmlWidget_->scrollToAnchor("v" + std::to_string(currentVerse_));
    }
    populateChapters();
    notifyContextChanged();

    if (app_->mainWindow()) {
        std::string ref = currentBook_ + " " + std::to_string(currentChapter_) +
                          ":" + std::to_string(currentVerse_);
        app_->mainWindow()->showCommentary(ref);
    }
    return true;
}

bool BiblePane::navigateToReference(const std::string& reference) {
    auto ref = SwordManager::parseVerseRef(reference);
    if (ref.book.empty()) return false;

    int chapter = ref.chapter > 0 ? ref.chapter : 1;
    int verse = ref.verse > 0 ? ref.verse : 1;
    return navigateTo(ref.book, chapter, verse);
}

void BiblePane::focusText() {
    // Focus can't move while a popup holds the grab, and a modal dialog
    // keeps it until it closes.
    if (!htmlWidget_ || Fl::grab()) return;
    Fl_Window* top = htmlWidget_->top_window();
    if (!top || !top->shown()) return;
    if (Fl::modal() && Fl::modal() != top) return;
    htmlWidget_->take_focus();
}

void BiblePane::setModule(const std::string& moduleName) {
    if (moduleName.empty()) return;
    moduleName_ = moduleName;
    placeParallelModuleAt(0, moduleName_);

    moduleChoice_->setChosen(moduleName_);

    populateBooks();
    updateDisplay();
    notifyContextChanged();
}

std::string BiblePane::currentModule() const {
    return moduleName_;
}

std::string BiblePane::currentBook() const {
    return currentBook_;
}

int BiblePane::currentChapter() const {
    return currentChapter_;
}

int BiblePane::currentVerse() const {
    return currentVerse_;
}

int BiblePane::scrollY() const {
    return htmlWidget_ ? htmlWidget_->scrollY() : 0;
}

void BiblePane::setScrollY(int y) {
    if (htmlWidget_) {
        htmlWidget_->setScrollY(y);
    }
}

void BiblePane::toggleParallel() {
    parallelMode_ = !parallelMode_;

    if (parallelMode_) {
        interlinearMode_ = false;
        seedParallelCompanions();
    }

    if (parallelButton_) {
        parallelButton_->value(parallelMode_ ? 1 : 0);
    }
    if (interlinearButton_) interlinearButton_->value(0);
    layoutNavBarControls();
    updateDisplay();
    notifyContextChanged();
}

void BiblePane::toggleInterlinear() {
    if (!interlinearMode_) {
        seedParallelCompanions();
        const auto modules = effectiveInterlinearModules();
        if (modules.size() <= 1) {
            if (app_ && app_->mainWindow()) {
                app_->mainWindow()->showTransientStatus(
                    tr("Interlinear view needs at least two Bible modules."),
                    4.0);
            }
            if (interlinearButton_) interlinearButton_->value(0);
            return;
        }
        interlinearMode_ = true;
        parallelMode_ = false;
    } else {
        interlinearMode_ = false;
    }

    if (parallelButton_) parallelButton_->value(0);
    if (interlinearButton_) {
        interlinearButton_->value(interlinearMode_ ? 1 : 0);
    }
    layoutNavBarControls();
    updateDisplay();
    notifyContextChanged();
}

void BiblePane::toggleParagraphMode() {
    paragraphMode_ = !paragraphMode_;
    syncOptionButtons();
    updateDisplay();
}

void BiblePane::setParallelModules(const std::vector<std::string>& modules) {
    parallelModules_ = modules;
    normalizeParallelModules();
    if (parallelMode_) {
        updateDisplay();
    }
}

void BiblePane::nextChapter() {
    navigateChapter(1);
}

void BiblePane::prevChapter() {
    navigateChapter(-1);
}

void BiblePane::navigateBook(int direction) {
    if (!app_ || moduleName_.empty() || currentBook_.empty()) return;

    const auto books = app_->swordManager().getBookNames(moduleName_);
    auto it = std::find(books.begin(), books.end(), currentBook_);
    if (it == books.end()) return;

    if (direction < 0) {
        if (it == books.begin()) return;
        --it;
    } else {
        if (++it == books.end()) return;
    }

    navigateTo(*it, 1);
}

void BiblePane::moveVerse(int direction) {
    if (!app_ || moduleName_.empty() || currentBook_.empty()) return;

    const int maxVerse = app_->swordManager().getVerseCount(
        moduleName_, currentBook_, currentChapter_);
    if (maxVerse <= 0) return;

    const int verse = currentVerse_ + direction;
    if (verse >= 1 && verse <= maxVerse) {
        selectVerse(verse);
    } else {
        navigateChapter(direction, direction < 0);
    }
}

void BiblePane::navigateChapter(int direction, bool selectLastVerse) {
    if (!app_ || moduleName_.empty() || currentBook_.empty()) return;

    auto& sword = app_->swordManager();
    std::string book = currentBook_;
    int chapter = currentChapter_ + direction;
    const int maxChapter = sword.getChapterCount(moduleName_, book);
    if (maxChapter <= 0) return;

    if (chapter < 1 || chapter > maxChapter) {
        const auto books = sword.getBookNames(moduleName_);
        auto it = std::find(books.begin(), books.end(), book);
        if (it == books.end()) return;

        if (direction < 0) {
            if (it == books.begin()) return;
            book = *--it;
            chapter = sword.getChapterCount(moduleName_, book);
        } else {
            if (++it == books.end()) return;
            book = *it;
            chapter = 1;
        }
    }

    if (chapter <= 0) return;
    const int verse = selectLastVerse
        ? sword.getVerseCount(moduleName_, book, chapter) : 1;
    if (verse <= 0) return;
    navigateTo(book, chapter, verse);
}

void BiblePane::refresh() {
    perf::ScopeTimer timer("BiblePane::refresh");
    syncOptionButtons();
    updateDisplay();
    refreshDailyReadingPlanBar();
}

void BiblePane::refreshModules() {
    // Every list uses the same names, so all of them are filled again.
    closeFloatingChoice();
    clearParallelHeader();
    const std::string first = loadBibles();
    moduleChoice_->setList(bibles_);
    moduleChoice_->setChosen(moduleName_);
    if (parallelMode_) syncParallelHeader();
    moduleChoice_->redraw();
    // The first Bible was just installed.
    if (moduleName_.empty() && !first.empty()) setModule(first);
}

bool BiblePane::shows(const std::string& moduleName) const {
    return moduleName == moduleName_ ||
           ((parallelMode_ || interlinearMode_) &&
            std::find(parallelModules_.begin(), parallelModules_.end(), moduleName) !=
                parallelModules_.end());
}

void BiblePane::setHtmlStyleOverride(const std::string& css) {
    if (htmlWidget_) {
        htmlWidget_->setStyleOverrideCss(css);
        if (currentVerse_ != htmlStoredSelectedVerse_ &&
            canUpdateVerseSelectionInPlace()) {
            syncVerseSelectionInPlace(htmlStoredSelectedVerse_, currentVerse_);
        }
        ensureCurrentVerseSelectionStyle();
    }
}

void BiblePane::setBrowserLineSpacing(int pixels) {
    if (bookChoice_) {
        bookChoice_->setBrowserLineSpacing(pixels);
    }
}

void BiblePane::layoutDailyReadingBar() {
    if (!dailyReadingBar_ || !dailyReadingBarWidget_ ||
        !dailyReadingCompleteButton_ || !dailyReadingPlanButton_) {
        return;
    }

    dailyReadingBar_->resize(x(), y() + h() - kDailyReadingBarH, w(), kDailyReadingBarH);

    const int buttonH = std::max(20, dailyReadingBar_->h() - 6);
    const int checkboxH = std::max(20, dailyReadingBar_->h() - 10);
    const int buttonY = dailyReadingBar_->y() + std::max(2, (dailyReadingBar_->h() - buttonH) / 2);
    const int checkboxY = dailyReadingBar_->y() + std::max(2, (dailyReadingBar_->h() - checkboxH) / 2);
    const int buttonX = dailyReadingBar_->x() + dailyReadingBar_->w() - kDailyReadingPlanButtonW - 4;
    // The box beside the text is about as wide as the text is high.
    const int checkboxW =
        fittingWidth(*dailyReadingCompleteButton_, kDailyReadingCompleteW - 14) + 14;
    const int checkboxX = buttonX - checkboxW - 8;

    dailyReadingPlanButton_->resize(buttonX,
                                    buttonY,
                                    kDailyReadingPlanButtonW,
                                    buttonH);
    dailyReadingCompleteButton_->resize(checkboxX,
                                        checkboxY,
                                        checkboxW,
                                        checkboxH);
    dailyReadingBarWidget_->resize(dailyReadingBar_->x() + 6,
                                   dailyReadingBar_->y() + 2,
                                   std::max(20, checkboxX - dailyReadingBar_->x() - 12),
                                   std::max(20, dailyReadingBar_->h() - 4));
}

void BiblePane::syncOptionButtons() {
    if (!app_) return;
    const auto& options = app_->optionDisplaySettings();
    if (paragraphButton_) {
        paragraphButton_->value(paragraphMode_ ? 1 : 0);
    }
    if (strongsToggleButton_) {
        strongsToggleButton_->value(options.showStrongsMarkers ? 1 : 0);
    }
    if (redWordsToggleButton_) {
        redWordsToggleButton_->value(options.showWordsOfChristRed ? 1 : 0);
        redWordsToggleButton_->labelcolor(app_->themePalette().wordsOfJesus);
    }
    if (morphToggleButton_) {
        morphToggleButton_->value(options.showMorphMarkers ? 1 : 0);
    }
    if (glossToggleButton_) {
        glossToggleButton_->value(options.showGlosses ? 1 : 0);
    }
    if (transliterationToggleButton_) {
        transliterationToggleButton_->value(options.showTransliterations ? 1 : 0);
    }
    if (footnotesToggleButton_) {
        footnotesToggleButton_->value(options.showFootnoteMarkers ? 1 : 0);
    }
    if (crossRefsToggleButton_) {
        crossRefsToggleButton_->value(options.showCrossReferenceMarkers ? 1 : 0);
    }
    if (highlightToggleButton_) {
        highlightToggleButton_->value(options.highlightTaggedVerses ? 1 : 0);
    }
    setToggleMenuItemValue(displayOptionsMenuButton_, kDisplayOptionParagraph, paragraphMode_);
    setToggleMenuItemValue(displayOptionsMenuButton_, kDisplayOptionRedWords,
                           options.showWordsOfChristRed);
    setToggleMenuItemValue(displayOptionsMenuButton_, kDisplayOptionStrongs,
                           options.showStrongsMarkers);
    setToggleMenuItemValue(displayOptionsMenuButton_, kDisplayOptionMorph,
                           options.showMorphMarkers);
    setToggleMenuItemValue(displayOptionsMenuButton_, kDisplayOptionGlosses,
                           options.showGlosses);
    setToggleMenuItemValue(displayOptionsMenuButton_, kDisplayOptionTransliterations,
                           options.showTransliterations);
    setToggleMenuItemValue(displayOptionsMenuButton_, kDisplayOptionFootnotes,
                           options.showFootnoteMarkers);
    setToggleMenuItemValue(displayOptionsMenuButton_, kDisplayOptionCrossRefs,
                           options.showCrossReferenceMarkers);
    setToggleMenuItemValue(displayOptionsMenuButton_, kDisplayOptionHighlightTags,
                           options.highlightTaggedVerses);
    syncWordMarkerButtons();
}

std::vector<std::string> BiblePane::shownBibles() const {
    if (interlinearMode_) return effectiveInterlinearModules();
    if (parallelMode_) return parallelModules_;
    return {moduleName_};
}

void BiblePane::syncWordMarkerButtons() {
    if (!app_ || !glossToggleButton_ || !transliterationToggleButton_ ||
        !displayOptionsMenuButton_) {
        return;
    }

    const SwordManager& sword = app_->swordManager();
    const auto shown = shownBibles();
    const auto sync = [&](Fl_Button* button, int menuIndex,
                          bool (SwordManager::*moduleHasThem)(const std::string&) const,
                          const char* tooltip, const char* unavailableTooltip) {
        const int mode = displayOptionsMenuButton_->mode(menuIndex);
        const bool available =
            std::any_of(shown.begin(), shown.end(), [&](const std::string& name) {
                return (sword.*moduleHasThem)(name);
            });
        if (available) {
            button->activate();
            button->tooltip(tooltip);
            displayOptionsMenuButton_->mode(menuIndex, mode & ~FL_MENU_INACTIVE);
        } else {
            button->deactivate();
            button->tooltip(unavailableTooltip);
            displayOptionsMenuButton_->mode(menuIndex, mode | FL_MENU_INACTIVE);
        }
    };
    sync(glossToggleButton_, kDisplayOptionGlosses, &SwordManager::moduleHasGlosses,
         tr("Show or hide the short meaning below each word"),
         tr("None of the Bibles shown has glosses"));
    sync(transliterationToggleButton_, kDisplayOptionTransliterations,
         &SwordManager::moduleHasTransliterations,
         tr("Show or hide the transliteration below each word"),
         tr("None of the Bibles shown has transliterations"));
}

void BiblePane::setNavigationHistory(const std::vector<std::string>& labels,
                                     int currentIndex,
                                     bool canGoBack,
                                     bool canGoForward) {
    if (!historyChoice_ || !historyBackButton_ || !historyForwardButton_) return;

    historyChoice_->clear();
    for (const auto& label : labels) {
        historyChoice_->add(label.c_str());
    }

    if (currentIndex >= 0 && currentIndex < static_cast<int>(labels.size())) {
        historyChoice_->menubutton()->value(currentIndex);
        historyInputChoice(historyChoice_)->setPopupInitialIndex(currentIndex);
    } else {
        historyChoice_->menubutton()->value(-1);
        historyInputChoice(historyChoice_)->setPopupInitialIndex(-1);
    }

    historyBackButton_->activate();
    if (!canGoBack) historyBackButton_->deactivate();

    historyForwardButton_->activate();
    if (!canGoForward) historyForwardButton_->deactivate();

    syncReferenceInput();
    historyChoice_->clear_changed();
    historyChoice_->input()->clear_changed();
    historyChoice_->menubutton()->clear_changed();
}

void BiblePane::redrawChrome() {
    syncToolbarIcons();
    damage(FL_DAMAGE_ALL);
    if (navBar_) {
        navBar_->damage(FL_DAMAGE_ALL);
        navBar_->redraw();
    }
    if (parallelAddButton_) parallelAddButton_->redraw();
    if (parallelButton_) parallelButton_->redraw();
    if (interlinearButton_) interlinearButton_->redraw();
    if (paragraphButton_) paragraphButton_->redraw();
    if (redWordsToggleButton_) redWordsToggleButton_->redraw();
    if (strongsToggleButton_) strongsToggleButton_->redraw();
    if (morphToggleButton_) morphToggleButton_->redraw();
    if (glossToggleButton_) glossToggleButton_->redraw();
    if (transliterationToggleButton_) transliterationToggleButton_->redraw();
    if (footnotesToggleButton_) footnotesToggleButton_->redraw();
    if (crossRefsToggleButton_) crossRefsToggleButton_->redraw();
    if (highlightToggleButton_) highlightToggleButton_->redraw();
    if (displayOptionsMenuButton_) displayOptionsMenuButton_->redraw();
    if (parallelHeader_) {
        parallelHeader_->damage(FL_DAMAGE_ALL);
        parallelHeader_->redraw();
    }
    if (dailyReadingBar_) {
        dailyReadingBar_->damage(FL_DAMAGE_ALL);
        dailyReadingBar_->redraw();
    }
    if (dailyReadingBarWidget_) dailyReadingBarWidget_->redraw();
    if (dailyReadingCompleteButton_) dailyReadingCompleteButton_->redraw();
    if (dailyReadingPlanButton_) dailyReadingPlanButton_->redraw();
    for (auto& col : parallelHeaderColumns_) {
        if (col.moduleChoice) col.moduleChoice->redraw();
        if (col.removeButton) col.removeButton->redraw();
    }
    redraw();
}

void BiblePane::refreshDailyReadingPlanBar() {
    if (!dailyReadingBarWidget_ || !dailyReadingCompleteButton_ || !dailyReadingPlanButton_) {
        return;
    }

    layoutDailyReadingBar();

    RightPane* rightPane =
        (app_ && app_->mainWindow()) ? app_->mainWindow()->rightPane() : nullptr;
    DailyWorkspaceState state;
    if (rightPane) {
        state = rightPane->currentDailyWorkspaceState();
    }
    if (!reading::isIsoDateInRange(state.readingPlanSelectedDateIso)) {
        state.readingPlanSelectedDateIso = reading::formatIsoDate(reading::today());
    }

    const std::string planLabel =
        rightPane ? rightPane->selectedDailyReadingPlanLabel() : std::string();
    std::string summaryHtml =
        rightPane ? rightPane->selectedDailyReadingPlanSummaryHtml(
                        state.readingPlanSelectedDateIso, false)
                  : std::string();
    std::vector<DailyReadingBarWidget::Chunk> chunks;
    chunks.push_back({monthDayLabel(state.readingPlanSelectedDateIso), ""});
    chunks.push_back({": ", ""});
    if (!summaryHtml.empty()) {
        auto summaryChunks = chunksFromSummaryHtml(summaryHtml);
        chunks.insert(chunks.end(), summaryChunks.begin(), summaryChunks.end());
    } else if (!planLabel.empty()) {
        chunks.push_back({tr("No readings scheduled."), ""});
    } else {
        chunks.push_back({tr("No reading plan selected."), ""});
    }

    dailyReadingPlanButton_->tooltip(tr("Reading Plan"));

    bool canComplete = false;
    bool completed = false;
    if (app_ &&
        state.readingPlanSource == DailyReadingPlanSource::Editable &&
        state.readingPlanId > 0) {
        ReadingPlan plan;
        if (app_->readingPlanManager().getPlan(state.readingPlanId, plan)) {
            const ReadingPlanDay* day = nullptr;
            for (const auto& candidate : plan.days) {
                if (candidate.dateIso == state.readingPlanSelectedDateIso) {
                    day = &candidate;
                    break;
                }
            }
            if (day) {
                canComplete = true;
                completed = day->completed;
            }
        }
    } else if (app_ &&
               state.readingPlanSource == DailyReadingPlanSource::SwordModule &&
               !state.swordReadingPlanModule.empty() &&
               summaryHtmlHasReadingLinks(summaryHtml)) {
        canComplete = true;
        completed = app_->readingPlanManager().swordDayCompleted(
            state.swordReadingPlanModule, state.readingPlanSelectedDateIso);
    }

    dailyReadingCompleteButton_->value(completed ? 1 : 0);
    if (canComplete) dailyReadingCompleteButton_->activate();
    else dailyReadingCompleteButton_->deactivate();

    static_cast<DailyReadingBarWidget*>(dailyReadingBarWidget_)->setChunks(std::move(chunks));
}

void BiblePane::selectVerse(int verse) {
    if (moduleName_.empty() || currentBook_.empty()) return;

    int maxVerse = app_->swordManager().getVerseCount(moduleName_, currentBook_, currentChapter_);
    if (maxVerse <= 0) maxVerse = 1;
    int clampedVerse = std::max(1, std::min(verse, maxVerse));
    int oldVerse = currentVerse_;
    bool changed = (clampedVerse != currentVerse_);

    currentVerse_ = clampedVerse;
    if (changed) {
        if (canUpdateVerseSelectionInPlace()) {
            syncVerseSelectionInPlace(oldVerse, currentVerse_);
        } else {
            updateDisplay();
        }
    }
    syncReferenceInput();
    if (htmlWidget_) {
        htmlWidget_->scrollToAnchor("v" + std::to_string(currentVerse_));
    }
    notifyContextChanged();

    if (app_->mainWindow()) {
        std::string ref = currentBook_ + " " + std::to_string(currentChapter_) +
                          ":" + std::to_string(currentVerse_);
        app_->mainWindow()->showCommentary(ref);
    }
}

void BiblePane::syncToolbarIcons() {
    const bool darkTheme = app_ && app_->isDarkTheme();
    if (toolbarIconsInitialized_ && toolbarIconsForDarkTheme_ == darkTheme) {
        return;
    }

    if (displayOptionsMenuButton_) {
        configureBibleToolbarIcon(displayOptionsMenuButton_, BibleToolbarIcon::DisplayOptions);
    }
    if (strongsToggleButton_) {
        configureBibleToolbarIcon(strongsToggleButton_, BibleToolbarIcon::Strongs);
    }
    if (interlinearButton_) {
        configureBibleToolbarIcon(interlinearButton_, BibleToolbarIcon::Interlinear);
    }
    if (dailyReadingPlanButton_) {
        configureBibleToolbarIcon(dailyReadingPlanButton_, BibleToolbarIcon::DailyReadingPlan);
    }

    toolbarIconsInitialized_ = true;
    toolbarIconsForDarkTheme_ = darkTheme;
}

void BiblePane::setStudyState(const std::string& module,
                              const std::string& book,
                              int chapter,
                              int verse,
                              bool paragraphMode,
                              bool parallelMode,
                              bool interlinearMode,
                              const std::vector<std::string>& parallelModules) {
    perf::ScopeTimer timer("BiblePane::setStudyState");
    closeFloatingChoice();
    if (!module.empty()) {
        moduleName_ = module;
    } else if (moduleName_.empty()) {
        auto bibles = app_->swordManager().getBibleModules();
        if (!bibles.empty()) moduleName_ = bibles.front().name;
    }

    if (!book.empty()) {
        currentBook_ =
            scripture::canonicalBookLabelForModule(app_->swordManager(), moduleName_, book);
        // A saved tab may have a book that doesn't exist.
        if (currentBook_.empty()) chapter = verse = 1;
    }
    if (currentBook_.empty()) currentBook_ = "Genesis";

    currentChapter_ = std::max(1, chapter);
    currentVerse_ = std::max(1, verse);
    paragraphMode_ = paragraphMode;
    interlinearMode_ = interlinearMode;
    parallelMode_ = parallelMode && !interlinearMode_;
    parallelModules_ = parallelModules;
    normalizeParallelModules();

    if (parallelMode_ || interlinearMode_) {
        if (parallelModules_.empty() && !moduleName_.empty()) {
            parallelModules_.push_back(moduleName_);
        }
        if (!parallelModules_.empty()) {
            moduleName_ = parallelModules_.front();
        }
        if (interlinearMode_) seedParallelCompanions();
    }

    moduleChoice_->setChosen(moduleName_);

    if (parallelButton_) {
        parallelButton_->value(parallelMode_ ? 1 : 0);
    }
    if (interlinearButton_) {
        interlinearButton_->value(interlinearMode_ ? 1 : 0);
    }
    if (paragraphButton_) {
        paragraphButton_->value(paragraphMode_ ? 1 : 0);
    }
    syncOptionButtons();
    layoutNavBarControls();
    syncParallelAddButton();

    populateBooks();

    int maxVerse = app_->swordManager().getVerseCount(moduleName_, currentBook_, currentChapter_);
    if (maxVerse <= 0) maxVerse = 1;
    currentVerse_ = std::max(1, std::min(currentVerse_, maxVerse));

    syncReferenceInput();

    // Ensure parallel header visibility/layout matches restored state even when
    // caller restores a pre-rendered HTML snapshot instead of calling updateDisplay().
    int contentY = y() + kNavH + kContentPadding;
    int headerH = (parallelMode_ ? kParallelHeaderH : 0);
    if (parallelHeader_) {
        if (parallelMode_) {
            syncParallelHeader();
            parallelHeader_->show();
        } else {
            parallelHeader_->hide();
        }
        parallelHeader_->resize(x(), contentY, w(), headerH);
        parallelHeader_->damage(FL_DAMAGE_ALL);
        layoutParallelHeader();
    }
    if (htmlWidget_) {
        int textY = contentY + headerH;
        int textH = std::max(20, h() - kNavH - kContentPadding - headerH - kDailyReadingBarH);
        htmlWidget_->resize(x(), textY, w(), textH);
    }
    layoutDailyReadingBar();
    refreshDailyReadingPlanBar();
}

BiblePane::DisplayBuffer BiblePane::captureDisplayBuffer() const {
    DisplayBuffer buf;
    if (!htmlWidget_) return buf;

    HtmlWidget::Snapshot snap = htmlWidget_->captureSnapshot();
    buf.doc = snap.doc;
    buf.html = std::move(snap.html);
    buf.baseUrl = std::move(snap.baseUrl);
    buf.scrollY = snap.scrollY;
    buf.contentHeight = snap.contentHeight;
    buf.renderWidth = snap.renderWidth;
    buf.storedSelectedVerse = htmlStoredSelectedVerse_;
    buf.scrollbarVisible = snap.scrollbarVisible;
    buf.valid = snap.valid;
    return buf;
}

BiblePane::DisplayBuffer BiblePane::takeDisplayBuffer() {
    DisplayBuffer buf;
    if (!htmlWidget_) return buf;

    HtmlWidget::Snapshot snap = htmlWidget_->takeSnapshot();
    buf.doc = std::move(snap.doc);
    buf.html = std::move(snap.html);
    buf.baseUrl = std::move(snap.baseUrl);
    buf.scrollY = snap.scrollY;
    buf.contentHeight = snap.contentHeight;
    buf.renderWidth = snap.renderWidth;
    buf.storedSelectedVerse = htmlStoredSelectedVerse_;
    buf.scrollbarVisible = snap.scrollbarVisible;
    buf.valid = snap.valid;
    return buf;
}

void BiblePane::restoreDisplayBuffer(const DisplayBuffer& buffer) {
    perf::ScopeTimer timer("BiblePane::restoreDisplayBuffer(copy)");
    if (!htmlWidget_ || !buffer.valid) return;
    HtmlWidget::Snapshot snap;
    snap.doc = buffer.doc;
    snap.html = buffer.html;
    snap.baseUrl = buffer.baseUrl;
    snap.scrollY = buffer.scrollY;
    snap.contentHeight = buffer.contentHeight;
    snap.renderWidth = buffer.renderWidth;
    snap.scrollbarVisible = buffer.scrollbarVisible;
    snap.valid = buffer.valid;
    htmlStoredSelectedVerse_ = buffer.storedSelectedVerse;
    htmlWidget_->restoreSnapshot(snap);
    if (currentVerse_ != htmlStoredSelectedVerse_ &&
        canUpdateVerseSelectionInPlace()) {
        syncVerseSelectionInPlace(htmlStoredSelectedVerse_, currentVerse_);
    }
    ensureCurrentVerseSelectionStyle();
}

void BiblePane::restoreDisplayBuffer(DisplayBuffer&& buffer) {
    perf::ScopeTimer timer("BiblePane::restoreDisplayBuffer(move)");
    if (!htmlWidget_ || !buffer.valid) return;
    HtmlWidget::Snapshot snap;
    snap.doc = std::move(buffer.doc);
    snap.html = std::move(buffer.html);
    snap.baseUrl = std::move(buffer.baseUrl);
    snap.scrollY = buffer.scrollY;
    snap.contentHeight = buffer.contentHeight;
    snap.renderWidth = buffer.renderWidth;
    snap.scrollbarVisible = buffer.scrollbarVisible;
    snap.valid = buffer.valid;
    htmlStoredSelectedVerse_ = buffer.storedSelectedVerse;
    buffer.valid = false;
    htmlWidget_->restoreSnapshot(std::move(snap));
    if (currentVerse_ != htmlStoredSelectedVerse_ &&
        canUpdateVerseSelectionInPlace()) {
        syncVerseSelectionInPlace(htmlStoredSelectedVerse_, currentVerse_);
    }
    ensureCurrentVerseSelectionStyle();
}

void BiblePane::buildNavBar() {
    int cx = navBar_->x() + 2;
    int cy = navBar_->y() + 2;
    int nh = navBar_->h() - 4;

    prevButton_ = new Fl_Button(cx, cy, 30, nh, "@<");
    prevButton_->callback(onPrev, this);
    prevButton_->tooltip(tr("Previous chapter"));
    cx += 32;

    bookChoice_ = new BibleBookChoice(cx, cy, 120, nh);
    bookChoice_->callback(onBookChange, this);
    bookChoice_->tooltip(tr("Select book"));
    bookChoice_->setBrowserLineSpacing(app_ ? app_->appearanceSettings().browserLineSpacing : 0);
    cx += 122;

    chapterChoice_ = new WrappingChoice(cx, cy, 50, nh);
    chapterChoice_->callback(onChapterChange, this);
    chapterChoice_->tooltip(tr("Select chapter"));
    cx += 52;

    nextButton_ = new Fl_Button(cx, cy, 30, nh, "@>");
    nextButton_->callback(onNext, this);
    nextButton_->tooltip(tr("Next chapter"));
    cx += 32;

    historyLeftSeparator_ = new Fl_Box(cx, cy + 4, 4, std::max(10, nh - 8));
    historyLeftSeparator_->box(FL_THIN_DOWN_BOX);
    cx += historyLeftSeparator_->w() + 2;

    historyBackButton_ = new Fl_Button(cx, cy, 24, nh, "@undo");
    historyBackButton_->callback(onHistoryBack, this);
    historyBackButton_->tooltip(tr("Back in this study tab's history"));
    historyBackButton_->box(FL_THIN_UP_BOX);
    historyBackButton_->deactivate();
    cx += historyBackButton_->w() + 2;

    historyChoice_ = new WrappingInputChoice(cx, cy, kHistoryChoiceWidth, nh);
    historyChoice_->callback(onHistoryChoice, this);
    historyChoice_->when(FL_WHEN_CHANGED | FL_WHEN_RELEASE);
    historyChoice_->input()->when(FL_WHEN_ENTER_KEY_ALWAYS);
    historyChoice_->input()->callback(onHistoryInput, this);
    const char* const historyTip =
        tr("Type a reference and press Enter, or pick from this tab's history");
    historyChoice_->tooltip(historyTip);
    historyChoice_->input()->tooltip(historyTip);
    cx += kHistoryChoiceWidth + 2;

    historyForwardButton_ = new Fl_Button(cx, cy, 24, nh, "@redo");
    historyForwardButton_->callback(onHistoryForward, this);
    historyForwardButton_->tooltip(tr("Forward in this study tab's history"));
    historyForwardButton_->box(FL_THIN_UP_BOX);
    historyForwardButton_->deactivate();
    cx += historyForwardButton_->w() + 2;

    historyRightSeparator_ = new Fl_Box(cx, cy + 4, 4, std::max(10, nh - 8));
    historyRightSeparator_->box(FL_THIN_DOWN_BOX);
    cx += historyRightSeparator_->w() + 2;

    moduleName_ = loadBibles();
    moduleChoice_ = newBibleChoice(cx, cy, 100, nh);
    moduleChoice_->callback(onModuleChange, this);
    moduleChoice_->setChosen(moduleName_);
    cx += 102;

    moduleRightSeparator_ = new Fl_Box(cx, cy + 4, 4, std::max(10, nh - 8));
    moduleRightSeparator_->box(FL_THIN_DOWN_BOX);
    cx += moduleRightSeparator_->w() + 2;

    displayOptionsMenuButton_ = new CenteredIconMenuButton(cx, cy, kDisplayOptionsMenuButtonW, nh, nullptr);
    configureBibleToolbarIcon(displayOptionsMenuButton_, BibleToolbarIcon::DisplayOptions);
    displayOptionsMenuButton_->tooltip(tr("Display options"));
    const auto addOption = [this](const char* text, Fl_Callback* call) {
        displayOptionsMenuButton_->add(text, 0, call, this, FL_MENU_TOGGLE);
    };
    addOption(tr("Paragraph mode"), onParagraphToggle);
    addOption(tr("Words of Jesus in red"), onRedWordsToggle);
    addOption(tr("Strong's markers"), onStrongsToggle);
    addOption(tr("Morphology markers"), onMorphToggle);
    addOption(tr("Glosses"), onGlossToggle);
    addOption(tr("Transliterations"), onTransliterationToggle);
    addOption(tr("Footnotes"), onFootnotesToggle);
    addOption(tr("Cross references"), onCrossRefsToggle);
    addOption(tr("Highlight tagged verses"), onHighlightTagsToggle);
    displayOptionsMenuButton_->hide();

    paragraphButton_ = new Fl_Button(cx, cy, kParagraphButtonW, nh, "\xC2\xB6");
    paragraphButton_->callback(onParagraphToggle, this);
    paragraphButton_->tooltip(tr("Toggle paragraph / verse-per-line display"));
    paragraphButton_->type(FL_TOGGLE_BUTTON);
    cx += paragraphButton_->w() + 2;

    redWordsToggleButton_ = new Fl_Button(cx, cy, kRedWordsButtonW, nh, tr("Red"));
    redWordsToggleButton_->callback(onRedWordsToggle, this);
    redWordsToggleButton_->tooltip(tr("Highlight or unhighlight words of Jesus in red"));
    redWordsToggleButton_->type(FL_TOGGLE_BUTTON);
    redWordsToggleButton_->labelcolor(fl_rgb_color(170, 0, 0));
    cx += redWordsToggleButton_->w() + 2;

    strongsToggleButton_ = new Fl_Button(cx, cy, kStrongsButtonW, nh, nullptr);
    configureBibleToolbarIcon(strongsToggleButton_, BibleToolbarIcon::Strongs);
    strongsToggleButton_->callback(onStrongsToggle, this);
    strongsToggleButton_->tooltip(tr("Show or hide inline Strong's markers"));
    strongsToggleButton_->type(FL_TOGGLE_BUTTON);
    cx += strongsToggleButton_->w() + 2;

    morphToggleButton_ = new Fl_Button(cx, cy, kMorphButtonW, nh, tr("Morph"));
    morphToggleButton_->callback(onMorphToggle, this);
    morphToggleButton_->tooltip(tr("Show or hide inline morphology markers"));
    morphToggleButton_->type(FL_TOGGLE_BUTTON);
    cx += morphToggleButton_->w() + 2;

    glossToggleButton_ = new Fl_Button(cx, cy, kGlossButtonW, nh, tr("Gloss"));
    glossToggleButton_->callback(onGlossToggle, this);
    glossToggleButton_->type(FL_TOGGLE_BUTTON);
    cx += glossToggleButton_->w() + 2;

    transliterationToggleButton_ =
        new Fl_Button(cx, cy, kTransliterationButtonW, nh, tr("Translit"));
    transliterationToggleButton_->callback(onTransliterationToggle, this);
    transliterationToggleButton_->type(FL_TOGGLE_BUTTON);
    cx += transliterationToggleButton_->w() + 2;

    footnotesToggleButton_ = new Fl_Button(cx, cy, kFootnotesButtonW, nh, tr("Notes"));
    footnotesToggleButton_->callback(onFootnotesToggle, this);
    footnotesToggleButton_->tooltip(tr("Show or hide inline footnote markers"));
    footnotesToggleButton_->type(FL_TOGGLE_BUTTON);
    cx += footnotesToggleButton_->w() + 2;

    crossRefsToggleButton_ = new Fl_Button(cx, cy, kCrossRefsButtonW, nh, tr("Xref"));
    crossRefsToggleButton_->callback(onCrossRefsToggle, this);
    crossRefsToggleButton_->tooltip(tr("Show or hide inline cross-reference markers"));
    crossRefsToggleButton_->type(FL_TOGGLE_BUTTON);
    cx += crossRefsToggleButton_->w() + 2;

    highlightToggleButton_ = new Fl_Button(cx, cy, kHighlightButtonW, nh, tr("Hilite"));
    highlightToggleButton_->callback(onHighlightTagsToggle, this);
    highlightToggleButton_->tooltip(tr("Highlight tagged verses with their tag colors"));
    highlightToggleButton_->type(FL_TOGGLE_BUTTON);
    cx += highlightToggleButton_->w() + 2;

    crossRefsRightSeparator_ = new Fl_Box(cx, cy + 4, 4, std::max(10, nh - 8));
    crossRefsRightSeparator_->box(FL_THIN_DOWN_BOX);
    cx += crossRefsRightSeparator_->w() + 2;

    parallelButton_ = new Fl_Button(cx, cy, kParallelButtonW, nh, "||");
    parallelButton_->callback(onParallel, this);
    parallelButton_->tooltip(tr("Toggle parallel Bible view"));
    parallelButton_->type(FL_TOGGLE_BUTTON);
    cx += parallelButton_->w() + 2;

    interlinearButton_ = new Fl_Button(cx, cy, kInterlinearButtonW, nh, nullptr);
    configureBibleToolbarIcon(interlinearButton_, BibleToolbarIcon::Interlinear);
    interlinearButton_->callback(onInterlinear, this);
    interlinearButton_->tooltip(tr("Toggle verse-aligned interlinear Bible view"));
    interlinearButton_->type(FL_TOGGLE_BUTTON);
    cx += interlinearButton_->w() + 2;

    parallelAddButton_ = new Fl_Button(cx, cy, kParallelButtonW, nh, "+");
    parallelAddButton_->callback(onParallelAdd, this);
    parallelAddButton_->tooltip(tr("Add a parallel or interlinear Bible"));
    parallelAddButton_->hide();
    cx += parallelAddButton_->w() + 2;

    navSpacer_ = new Fl_Box(cx, cy, 0, nh);
}

void BiblePane::updateDisplay() {
    perf::ScopeTimer timer("BiblePane::updateDisplay");
    if (!htmlWidget_ || !parallelHeader_) return;
    closeFloatingChoice();
    htmlWidget_->show();

    if (moduleName_.empty()) {
        auto bibles = app_->swordManager().getBibleModules();
        if (!bibles.empty()) {
            moduleName_ = bibles.front().name;
            moduleChoice_->setChosen(moduleName_);
        }
    }
    if (moduleName_.empty()) {
        htmlWidget_->setHtml(chapterNotice(tr("No Bible module selected.")));
        htmlStoredSelectedVerse_ = 0;
        htmlWidget_->scrollToTop();
        return;
    }

    // The list of books must be that of the Bible that is shown.
    if (currentBook_.empty() || populatedBookModule_ != moduleName_) {
        populateBooks();
    }
    if (currentBook_.empty()) {
        htmlWidget_->setHtml(chapterNotice(tr("No books available in selected module.")));
        htmlStoredSelectedVerse_ = 0;
        htmlWidget_->scrollToTop();
        return;
    }

    std::string html;
    bool hasVerseMarkup = true;
    perf::StepTimer step;
    const TagColorContext tagColors = tagColorContext(app_);
    std::vector<std::pair<int, std::string>> verseHighlights;
    auto verseDecorator = [this, &tagColors, &verseHighlights](const std::string& verseRef) {
        std::string highlight;
        std::string markers = buildVerseTagMarkersHtml(
            app_, tagColors, verseRef, tagColors.highlight ? &highlight : nullptr);
        if (!highlight.empty()) {
            verseHighlights.emplace_back(verseNumberFromRef(verseRef), std::move(highlight));
        }
        return markers;
    };

    if (parallelMode_) {
        syncMainModuleFromParallel();

        syncParallelHeader();
        parallelHeader_->show();
        html = app_->swordManager().getParallelText(
            parallelModules_, currentBook_, currentChapter_, paragraphMode_,
            currentVerse_, verseDecorator);
        perf::logf("BiblePane::updateDisplay getParallelText (%zu cols): %.3f ms",
                   parallelModules_.size(), step.elapsedMs());
        step.reset();
    } else if (interlinearMode_) {
        parallelHeader_->hide();

        syncMainModuleFromParallel();
        const auto modules = effectiveInterlinearModules();
        if (modules.size() <= 1) {
            html = chapterNotice(tr("Interlinear view needs at least two Bible modules."));
            hasVerseMarkup = false;
        } else {
            html = app_->swordManager().getInterlinearText(
                modules, currentBook_, currentChapter_, currentVerse_,
                verseDecorator);
            perf::logf(
                "BiblePane::updateDisplay getInterlinearText (%zu modules): %.3f ms",
                modules.size(), step.elapsedMs());
            step.reset();
        }
    } else {
        parallelHeader_->hide();
        html = app_->swordManager().getChapterText(
            moduleName_, currentBook_, currentChapter_, paragraphMode_,
            currentVerse_, verseDecorator);
        perf::logf("BiblePane::updateDisplay getChapterText %s %s %d: %.3f ms",
                   moduleName_.c_str(), currentBook_.c_str(), currentChapter_,
                   step.elapsedMs());
        step.reset();
    }

    if (html.empty()) {
        hasVerseMarkup = false;
        html = chapterNotice(tr("No text available for current reference."));
    } else if (!verseHighlights.empty()) {
        applyVerseHighlights(html, verseHighlights);
    }

    syncParallelAddButton();
    syncWordMarkerButtons();
    syncReferenceInput();

    int contentY = y() + kNavH + kContentPadding;
    int headerH = parallelMode_ ? kParallelHeaderH : 0;
    parallelHeader_->resize(x(), contentY, w(), headerH);
    parallelHeader_->damage(FL_DAMAGE_ALL);
    layoutParallelHeader();
    int textY = contentY + headerH;
    int textH = std::max(20, h() - kNavH - kContentPadding - headerH - kDailyReadingBarH);
    htmlWidget_->resize(x(), textY, w(), textH);

    htmlWidget_->setHtml(html);
    htmlStoredSelectedVerse_ = hasVerseMarkup ? currentVerse_ : 0;
    ensureCurrentVerseSelectionStyle();
    perf::logf("BiblePane::updateDisplay htmlWidget_->setHtml: %.3f ms", step.elapsedMs());
    step.reset();
    if (currentVerse_ > 0) {
        htmlWidget_->scrollToAnchor("v" + std::to_string(currentVerse_));
    } else {
        htmlWidget_->scrollToTop();
    }
    htmlWidget_->redraw();
    refreshDailyReadingPlanBar();
    redrawChrome();
    perf::logf("BiblePane::updateDisplay scroll+redraw: %.3f ms", step.elapsedMs());
}

bool BiblePane::canUpdateVerseSelectionInPlace() const {
    return htmlWidget_ &&
           !moduleName_.empty() &&
           !currentBook_.empty() &&
           htmlStoredSelectedVerse_ > 0 &&
           !htmlWidget_->currentHtml().empty();
}

void BiblePane::syncVerseSelectionInPlace(int oldVerse, int newVerse) {
    perf::ScopeTimer timer("BiblePane::syncVerseSelectionInPlace");
    if (!htmlWidget_) return;
    htmlWidget_->updateElementClassAndStyleSnippetById(
        verseElementId(oldVerse),
        verseElementId(newVerse),
        "verse-selected",
        selectedVerseInlineStyleSnippet(),
        false);
}

void BiblePane::ensureCurrentVerseSelectionStyle() {
    if (!htmlWidget_ || currentVerse_ <= 0) return;
    htmlWidget_->updateElementTreeStyleSnippetById(
        "",
        verseElementId(currentVerse_),
        selectedVerseInlineStyleSnippet(),
        false);
}

void BiblePane::normalizeParallelModules() {
    std::vector<std::string> normalized;
    normalized.reserve(parallelModules_.size());
    for (const auto& module : parallelModules_) {
        if (module.empty() ||
            std::find(normalized.begin(), normalized.end(), module) !=
                normalized.end()) {
            continue;
        }
        normalized.push_back(module);
        if (normalized.size() >= static_cast<size_t>(kMaxParallelColumns)) break;
    }
    parallelModules_.swap(normalized);
}

void BiblePane::placeParallelModuleAt(int index, const std::string& module) {
    if (module.empty() || index < 0) return;
    normalizeParallelModules();
    if (parallelModules_.empty()) {
        if (index == 0) parallelModules_.push_back(module);
        return;
    }
    if (index >= static_cast<int>(parallelModules_.size())) return;

    std::string previous = parallelModules_[index];
    if (previous == module) return;

    // Choosing a module already shown elsewhere swaps the two positions so
    // the set keeps the same number of distinct Bibles.
    auto existing = std::find(parallelModules_.begin(), parallelModules_.end(), module);
    if (existing != parallelModules_.end()) {
        *existing = previous;
    }
    parallelModules_[index] = module;
}

void BiblePane::seedParallelCompanions() {
    const std::string mainModule = currentModule();
    if (mainModule.empty()) return;

    normalizeParallelModules();
    if (parallelModules_.empty()) {
        parallelModules_.push_back(mainModule);
    } else {
        placeParallelModuleAt(0, mainModule);
    }
    if (parallelModules_.size() > 1) return;

    auto bibles = app_->swordManager().getBibleModules();
    const auto& defaults = app_->bibleSettings().defaultParallelModules;
    for (const auto& defaultModule : defaults) {
        auto installed = std::find_if(
            bibles.begin(), bibles.end(),
            [&](const ModuleInfo& mod) { return mod.name == defaultModule; });
        if (installed == bibles.end() ||
            std::find(parallelModules_.begin(), parallelModules_.end(),
                      defaultModule) != parallelModules_.end()) {
            continue;
        }
        parallelModules_.push_back(defaultModule);
        if (parallelModules_.size() >= static_cast<size_t>(kMaxParallelColumns)) {
            break;
        }
    }
    if (parallelModules_.size() == 1) {
        for (const auto& mod : bibles) {
            if (mod.name != mainModule) {
                parallelModules_.push_back(mod.name);
                break;
            }
        }
    }
}

void BiblePane::syncMainModuleFromParallel() {
    normalizeParallelModules();
    if (parallelModules_.empty()) {
        parallelModules_.push_back(moduleName_);
    }
    if (moduleName_ == parallelModules_.front()) return;

    moduleName_ = parallelModules_.front();
    moduleChoice_->setChosen(moduleName_);
    populateBooks();
    int maxVerse = app_->swordManager().getVerseCount(moduleName_, currentBook_, currentChapter_);
    if (maxVerse <= 0) maxVerse = 1;
    currentVerse_ = std::max(1, std::min(currentVerse_, maxVerse));
}

std::vector<std::string> BiblePane::effectiveInterlinearModules() const {
    std::vector<std::string> modules;
    if (!app_ || moduleName_.empty()) return modules;

    const auto bibles = app_->swordManager().getBibleModules();
    auto installed = [&](const std::string& name) {
        return std::find_if(
                   bibles.begin(), bibles.end(),
                   [&](const ModuleInfo& mod) { return mod.name == name; }) !=
               bibles.end();
    };

    // Interlinear shows the leading modules of the tab's parallel set. Keep
    // indexes aligned with parallelModules_ so the module-name chooser can
    // replace the matching entry.
    const size_t maximum = 1 + VerdadApp::BibleSettings::kMaxInterlinearCompanions;
    for (const auto& module : parallelModules_) {
        if (modules.size() >= maximum) break;
        if (!installed(module)) break;
        modules.push_back(module);
    }
    if (modules.empty()) modules.push_back(moduleName_);
    return modules;
}

void BiblePane::showInterlinearModuleChooser(int index) {
    if (!interlinearMode_) return;
    const auto modules = effectiveInterlinearModules();
    if (index < 0 || index >= static_cast<int>(modules.size())) return;

    // The box covers the name that was clicked.
    openFloatingChoice(Fl::event_x() - 8, Fl::event_y() - kFloatingChoiceH / 2, bibles_,
                       modules[static_cast<size_t>(index)],
                       [this, index](const std::string& bible) {
                           setParallelModuleAt(index, bible);
                       });
}

void BiblePane::openFloatingChoice(int X, int Y, std::shared_ptr<const ItemList> bibles,
                                   const std::string& current,
                                   std::function<void(const std::string& bible)> chosen) {
    closeFloatingChoice();
    const int width = std::min(kFloatingChoiceW, w());
    floatingChoice_->resize(std::clamp(X, x(), x() + w() - width),
                            std::clamp(Y, y(), y() + std::max(0, h() - kFloatingChoiceH)),
                            width, kFloatingChoiceH);
    floatingChoice_->setList(std::move(bibles));
    floatingChoice_->setChosen(current);
    floatingChosen_ = std::move(chosen);
    floatingChoice_->show();
    floatingChoice_->openList();
}

void BiblePane::closeFloatingChoice() {
    if (!floatingChoice_ || !floatingChoice_->visible()) return;
    floatingChosen_ = nullptr;
    if (floatingChoice_->ownsFocus()) focusText();
    floatingChoice_->setChosen("");  // closes the list too
    floatingChoice_->hide();
    redraw();
}

void BiblePane::syncReferenceInput() {
    if (!historyChoice_) return;
    if (currentBook_.empty() || currentChapter_ <= 0) {
        historyChoice_->value("");
        return;
    }

    std::string ref = currentBook_ + " " + std::to_string(currentChapter_) +
                      ":" + std::to_string(std::max(1, currentVerse_));
    historyChoice_->value(referenceText(ref).c_str());
}

void BiblePane::clearParallelHeader() {
    if (!parallelHeader_) {
        parallelHeaderColumns_.clear();
        return;
    }

    for (auto& col : parallelHeaderColumns_) {
        if (col.group) {
            parallelHeader_->remove(col.group);
            delete col.group;
        }
    }
    parallelHeaderColumns_.clear();
}

std::string BiblePane::loadBibles() {
    const auto bibles = app_->swordManager().getBibleModules();
    auto list = std::make_shared<ItemList>();
    list->addModules(bibles);
    bibles_ = std::move(list);
    return bibles.empty() ? std::string() : bibles.front().name;
}

ItemChoice* BiblePane::newBibleChoice(int X, int Y, int W, int H) {
    auto* choice = new ItemChoice(X, Y, W, H);
    choice->setList(bibles_);
    choice->setRecent(&app_->recentModules(RecentModules::Bibles));
    choice->setCancelCallback([this, choice] {
        if (choice->ownsFocus()) focusText();
    });
    return choice;
}

int BiblePane::parallelColumnIndexForWidget(Fl_Widget* w) const {
    if (!w) return -1;
    for (size_t i = 0; i < parallelHeaderColumns_.size(); ++i) {
        const auto& col = parallelHeaderColumns_[i];
        if (w == col.moduleChoice || w == col.removeButton || w == col.group) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void BiblePane::syncParallelHeader() {
    if (!parallelHeader_) return;

    normalizeParallelModules();
    if (parallelModules_.empty()) {
        clearParallelHeader();
        return;
    }

    while (parallelHeaderColumns_.size() < parallelModules_.size()) {
        parallelHeader_->begin();

        ParallelHeaderColumn col;
        col.group = new Fl_Group(parallelHeader_->x(), parallelHeader_->y(),
                                 parallelHeader_->w(), parallelHeader_->h());
        col.group->box(FL_FLAT_BOX);
        //col.group->color(FL_BACKGROUND2_COLOR);
        col.group->begin();

        col.moduleChoice = newBibleChoice(col.group->x() + 2, col.group->y() + 2,
                                          std::max(40, col.group->w() - 28), 24);
        col.moduleChoice->callback(onParallelModuleChange, this);

        col.removeButton = new Fl_Button(col.group->x() + col.group->w() - 24,
                                         col.group->y() + 2, 22, 24, "-");
        col.removeButton->callback(onParallelRemove, this);
        col.removeButton->tooltip(tr("Remove this parallel Bible"));

        col.group->end();
        ui_focus::clearChromeFocus(col.group);
        parallelHeader_->end();
        parallelHeaderColumns_.push_back(col);
    }

    while (parallelHeaderColumns_.size() > parallelModules_.size()) {
        ParallelHeaderColumn col = parallelHeaderColumns_.back();
        parallelHeaderColumns_.pop_back();
        if (col.group) {
            parallelHeader_->remove(col.group);
            delete col.group;
        }
    }

    layoutParallelHeader();

    for (size_t i = 0; i < parallelHeaderColumns_.size() && i < parallelModules_.size(); ++i) {
        auto& col = parallelHeaderColumns_[i];
        if (col.moduleChoice) {
            col.moduleChoice->setChosen(parallelModules_[i]);
        }
        if (col.removeButton) {
            if (parallelModules_.size() > 1) col.removeButton->activate();
            else col.removeButton->deactivate();
        }
    }
}

void BiblePane::layoutParallelHeader() {
    if (!parallelHeader_ || parallelHeaderColumns_.empty()) return;

    const int count = static_cast<int>(parallelHeaderColumns_.size());
    const int spacing = kParallelHeaderSpacing;
    const int contentX = parallelHeader_->x();
    const int contentY = parallelHeader_->y();
    const int contentW = std::max(20, parallelHeader_->w());
    const int contentH = std::max(20, parallelHeader_->h());

    int availableW = std::max(20, contentW - (spacing * (count - 1)));
    int baseW = availableW / count;
    int remainder = availableW % count;

    int x = contentX;
    for (int i = 0; i < count; ++i) {
        int colW = baseW + (i < remainder ? 1 : 0);
        auto& col = parallelHeaderColumns_[i];
        if (!col.group) continue;

        col.group->resize(x, contentY, colW, contentH);
        if (col.moduleChoice) {
            int choiceW = std::max(40, colW - 30);
            col.moduleChoice->resize(x + 2, contentY + 2, choiceW, std::max(20, contentH - 4));
        }
        if (col.removeButton) {
            col.removeButton->resize(x + colW - 24, contentY + 2, 22, std::max(20, contentH - 4));
        }

        x += colW + spacing;
    }
    parallelHeader_->damage(FL_DAMAGE_ALL);
}

void BiblePane::syncParallelAddButton() {
    if (!parallelAddButton_) return;
    if (canAddParallelModule()) {
        parallelAddButton_->activate();
    } else {
        parallelAddButton_->deactivate();
    }
}

bool BiblePane::canAddParallelModule() const {
    if (interlinearMode_) {
        return effectiveInterlinearModules().size() <
               1 + VerdadApp::BibleSettings::kMaxInterlinearCompanions;
    }
    return parallelModules_.size() < static_cast<size_t>(kMaxParallelColumns);
}

void BiblePane::chooseParallelModuleToAdd() {
    normalizeParallelModules();
    if (!canAddParallelModule()) return;

    const auto shown = interlinearMode_ ? effectiveInterlinearModules() : parallelModules_;
    auto others = std::make_shared<const ItemList>(bibles_->without(shown));
    if (others->empty()) {
        if (app_->mainWindow()) {
            app_->mainWindow()->showTransientStatus(
                tr("All installed Bibles are already shown."), 4.0);
        }
        return;
    }
    openFloatingChoice(parallelAddButton_->x(),
                       parallelAddButton_->y() + parallelAddButton_->h(), std::move(others), "",
                       [this](const std::string& bible) { addParallelModule(bible); });
}

void BiblePane::addParallelModule(const std::string& module) {
    if (!parallelMode_ && !interlinearMode_) {
        parallelMode_ = true;
    }
    normalizeParallelModules();
    if (!canAddParallelModule()) return;

    app_->addRecentModule(RecentModules::Bibles, module);
    if (interlinearMode_) {
        // Insert right after the visible interlinear lines so the new Bible
        // shows up even when the parallel set holds more than four.
        const size_t insertAt = std::min(effectiveInterlinearModules().size(),
                                         parallelModules_.size());
        parallelModules_.insert(parallelModules_.begin() + insertAt, module);
    } else {
        parallelModules_.push_back(module);
    }
    normalizeParallelModules();
    if (parallelButton_) parallelButton_->value(parallelMode_ ? 1 : 0);
    updateDisplay();
    notifyContextChanged();
}

void BiblePane::removeParallelModuleAt(int index) {
    if (index < 0 || index >= static_cast<int>(parallelModules_.size())) return;

    parallelModules_.erase(parallelModules_.begin() + index);
    normalizeParallelModules();

    if (parallelModules_.size() <= 1) {
        if (!parallelModules_.empty() && moduleName_ != parallelModules_.front()) {
            moduleName_ = parallelModules_.front();
            moduleChoice_->setChosen(moduleName_);
            populateBooks();
            int maxVerse = app_->swordManager().getVerseCount(moduleName_, currentBook_, currentChapter_);
            if (maxVerse <= 0) maxVerse = 1;
            currentVerse_ = std::max(1, std::min(currentVerse_, maxVerse));
        }
        parallelMode_ = false;
        if (parallelButton_) parallelButton_->value(0);
    } else if (moduleName_ != parallelModules_.front()) {
        moduleName_ = parallelModules_.front();
        moduleChoice_->setChosen(moduleName_);
        populateBooks();
        int maxVerse = app_->swordManager().getVerseCount(moduleName_, currentBook_, currentChapter_);
        if (maxVerse <= 0) maxVerse = 1;
        currentVerse_ = std::max(1, std::min(currentVerse_, maxVerse));
    }

    updateDisplay();
    notifyContextChanged();
}

void BiblePane::setParallelModuleAt(int index, const std::string& module) {
    if (module.empty()) return;
    if (index < 0 || index >= static_cast<int>(parallelModules_.size())) return;
    if (parallelModules_[index] == module) return;
    app_->addRecentModule(RecentModules::Bibles, module, parallelModules_[index]);
    placeParallelModuleAt(index, module);
    syncMainModuleFromParallel();

    updateDisplay();
    notifyContextChanged();
}

bool BiblePane::selectCurrentBook() {
    const auto book = std::find(books_.begin(), books_.end(), currentBook_);
    if (!bookChoice_ || book == books_.end()) return false;
    bookChoice_->value(static_cast<int>(book - books_.begin()));
    return true;
}

void BiblePane::populateBooks(bool force) {
    if (!bookChoice_ || moduleName_.empty()) return;

    bool needRebuild = force || populatedBookModule_ != moduleName_ || bookChoice_->size() <= 0;
    if (!needRebuild) {
        if (selectCurrentBook()) {
            populateChapters(false);
            return;
        }
        needRebuild = true;
    }

    if (needRebuild) {
        bookChoice_->clear();
        books_.clear();
        std::vector<std::string> shownBooks[2];
        for (int testament : {1, 2}) {
            for (const auto& book :
                 app_->swordManager().getBookNamesForTestament(moduleName_, testament)) {
                const std::string shown = referenceText(book);
                bookChoice_->add(shown.c_str());
                shownBooks[testament - 1].push_back(shown);
                books_.push_back(book);
            }
        }
        bookChoice_->setBookColumns(shownBooks[0], shownBooks[1]);
        populatedBookModule_ = moduleName_;

        if (books_.empty()) {
            currentBook_.clear();
            populatedChapterCount_ = 0;
            if (chapterChoice_) chapterChoice_->clear();
            return;
        }

        if (!selectCurrentBook()) {
            currentBook_ = books_.front();
            bookChoice_->value(0);
        }

        populateChapters(true);
    }
}

void BiblePane::populateChapters(bool force) {
    if (!chapterChoice_ || moduleName_.empty() || currentBook_.empty()) return;

    int count = app_->swordManager().getChapterCount(moduleName_, currentBook_);
    if (count <= 0) {
        currentChapter_ = 1;
        populatedChapterCount_ = 0;
        if (chapterChoice_->size() > 0) {
            chapterChoice_->clear();
        }
        return;
    }

    bool needRebuild = force || populatedChapterCount_ != count || chapterChoice_->size() != count;
    if (needRebuild) {
        chapterChoice_->clear();
        for (int i = 1; i <= count; i++) {
            chapterChoice_->add(std::to_string(i).c_str());
        }
        populatedChapterCount_ = count;
    }

    if (currentChapter_ < 1) currentChapter_ = 1;
    if (currentChapter_ > count) currentChapter_ = count;
    chapterChoice_->value(currentChapter_ - 1);
}

void BiblePane::openDailyReadingPlanWorkspace() {
    if (!app_ || !app_->mainWindow() || !app_->mainWindow()->rightPane()) return;

    RightPane* rightPane = app_->mainWindow()->rightPane();
    DailyWorkspaceState state = rightPane->currentDailyWorkspaceState();
    state.mode = DailyWorkspaceMode::ReadingPlans;
    if (!reading::isIsoDateInRange(state.readingPlanSelectedDateIso)) {
        state.readingPlanSelectedDateIso.clear();
    }
    rightPane->setDailyWorkspaceState(state);
    rightPane->setDevotionsPlansTabActive(true);
}

void BiblePane::onDailyReadingBarLink(const std::string& url) {
    if (scripture::isReadingPlanOpenUrl(url)) {
        const std::string ref =
            scripture::firstReadingListItem(scripture::readingPlanOpenReference(url));
        if (!ref.empty()) {
            if (app_ && app_->mainWindow()) {
                app_->mainWindow()->navigateTo(ref);
            } else {
                navigateToReference(ref);
            }
        }
        return;
    }

    onLinkClicked(url);
}

void BiblePane::updateDailyReadingPlanCompleted(bool completed) {
    if (!app_ || !app_->mainWindow() || !app_->mainWindow()->rightPane()) {
        refreshDailyReadingPlanBar();
        return;
    }

    RightPane* rightPane = app_->mainWindow()->rightPane();
    DailyWorkspaceState state = rightPane->currentDailyWorkspaceState();
    if (!reading::isIsoDateInRange(state.readingPlanSelectedDateIso)) {
        refreshDailyReadingPlanBar();
        return;
    }

    bool ok = false;
    if (state.readingPlanSource == DailyReadingPlanSource::Editable &&
        state.readingPlanId > 0) {
        ok = app_->readingPlanManager().setDayCompleted(
            state.readingPlanId, state.readingPlanSelectedDateIso, completed);
    } else if (state.readingPlanSource == DailyReadingPlanSource::SwordModule &&
               !state.swordReadingPlanModule.empty()) {
        const std::string summaryHtml =
            rightPane->selectedDailyReadingPlanSummaryHtml(state.readingPlanSelectedDateIso,
                                                           false);
        if (!summaryHtmlHasReadingLinks(summaryHtml)) {
            refreshDailyReadingPlanBar();
            return;
        }
        ok = app_->readingPlanManager().setSwordDayCompleted(
            state.swordReadingPlanModule, state.readingPlanSelectedDateIso, completed);
    }

    if (!ok) {
        app_->mainWindow()->showTransientStatus(tr("Failed to update reading plan completion."));
        refreshDailyReadingPlanBar();
        return;
    }

    rightPane->setDailyWorkspaceState(state);
}

void BiblePane::notifyContextChanged() {
    if (app_->mainWindow()) {
        app_->mainWindow()->onBibleStudyContextChanged();
    }
}

void BiblePane::onPrev(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<BiblePane*>(data);
    self->prevChapter();
    self->focusText();
}

void BiblePane::onNext(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<BiblePane*>(data);
    self->nextChapter();
    self->focusText();
}

void BiblePane::onHistoryBack(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<BiblePane*>(data);
    if (!self || !self->app_ || !self->app_->mainWindow()) return;
    self->app_->mainWindow()->navigateHistoryBack();
    self->focusText();
}

void BiblePane::onHistoryChoice(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<BiblePane*>(data);
    if (!self || !self->historyChoice_) return;

    // Picking the entry that is already shown changes nothing.
    if (Fl::callback_reason() == FL_REASON_RESELECTED) {
        historyInputChoice(self->historyChoice_)->consumeMenuSelectionCallback();
        self->focusText();
        return;
    }

    if (historyInputChoice(self->historyChoice_)->consumeMenuSelectionCallback() ||
        self->historyChoice_->menubutton()->changed()) {
        if (self->app_ && self->app_->mainWindow()) {
            self->app_->mainWindow()->navigateToHistoryMenuIndex(
                self->historyChoice_->menubutton()->value());
        }
    } else {
        const char* ref = self->historyChoice_->value();
        if (ref && ref[0]) {
            self->navigateToReference(englishReference(ref));
        }
    }

    self->historyChoice_->clear_changed();
    self->historyChoice_->input()->clear_changed();
    self->historyChoice_->menubutton()->clear_changed();
    self->focusText();
}

void BiblePane::onHistoryInput(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<BiblePane*>(data);
    if (!self || !self->historyChoice_) return;

    Fl_Input* input = self->historyChoice_->input();
    const std::string ref = module_choice::trimCopy(
        self->historyChoice_->value() ? self->historyChoice_->value() : "");
    input->clear_changed();

    if (ref.empty()) {
        self->syncReferenceInput();
        self->focusText();
        return;
    }

    if (self->navigateToReference(englishReference(ref))) {
        self->focusText();
        return;
    }

    // Keep the entry focused with the text selected so it can be corrected.
    input->insert_position(input->size(), 0);
    if (self->app_ && self->app_->mainWindow()) {
        self->app_->mainWindow()->showReferenceNotFound(ref);
    }
}

void BiblePane::onHistoryForward(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<BiblePane*>(data);
    if (!self || !self->app_ || !self->app_->mainWindow()) return;
    self->app_->mainWindow()->navigateHistoryForward();
    self->focusText();
}

void BiblePane::onBookChange(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<BiblePane*>(data);
    const int index = self->bookChoice_->value();
    if (index >= 0 && index < static_cast<int>(self->books_.size())) {
        self->navigateTo(self->books_[index], 1);
    }
    self->focusText();
}

void BiblePane::onChapterChange(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<BiblePane*>(data);
    int idx = self->chapterChoice_->value();
    if (idx >= 0) {
        self->navigateTo(self->currentBook_, idx + 1);
    }
    self->focusText();
}

void BiblePane::onModuleChange(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<BiblePane*>(data);
    const std::string module = self->moduleChoice_->chosen();
    if (!module.empty() && module != self->moduleName_) {
        self->app_->addRecentModule(RecentModules::Bibles, module, self->moduleName_);
        self->setModule(module);
    }
    self->focusText();
}

void BiblePane::onParallel(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<BiblePane*>(data);
    self->toggleParallel();
    self->focusText();
}

void BiblePane::onInterlinear(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<BiblePane*>(data);
    self->toggleInterlinear();
    self->focusText();
}

void BiblePane::onParagraphToggle(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<BiblePane*>(data);
    self->toggleParagraphMode();
    self->focusText();
}

void BiblePane::onRedWordsToggle(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<BiblePane*>(data);
    if (!self || !self->app_) return;

    auto options = self->app_->optionDisplaySettings();
    options.showWordsOfChristRed = !options.showWordsOfChristRed;
    self->app_->setOptionDisplaySettings(options);
    self->syncOptionButtons();
    self->focusText();
}

void BiblePane::onStrongsToggle(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<BiblePane*>(data);
    if (!self || !self->app_) return;

    auto options = self->app_->optionDisplaySettings();
    options.showStrongsMarkers = !options.showStrongsMarkers;
    self->app_->setOptionDisplaySettings(options);
    self->syncOptionButtons();
    self->focusText();
}

void BiblePane::onMorphToggle(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<BiblePane*>(data);
    if (!self || !self->app_) return;

    auto options = self->app_->optionDisplaySettings();
    options.showMorphMarkers = !options.showMorphMarkers;
    self->app_->setOptionDisplaySettings(options);
    self->syncOptionButtons();
    self->focusText();
}

void BiblePane::onGlossToggle(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<BiblePane*>(data);
    if (!self || !self->app_) return;

    auto options = self->app_->optionDisplaySettings();
    options.showGlosses = !options.showGlosses;
    self->app_->setOptionDisplaySettings(options);
    self->syncOptionButtons();
    self->focusText();
}

void BiblePane::onTransliterationToggle(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<BiblePane*>(data);
    if (!self || !self->app_) return;

    auto options = self->app_->optionDisplaySettings();
    options.showTransliterations = !options.showTransliterations;
    self->app_->setOptionDisplaySettings(options);
    self->syncOptionButtons();
    self->focusText();
}

void BiblePane::onFootnotesToggle(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<BiblePane*>(data);
    if (!self || !self->app_) return;

    auto options = self->app_->optionDisplaySettings();
    options.showFootnoteMarkers = !options.showFootnoteMarkers;
    self->app_->setOptionDisplaySettings(options);
    self->syncOptionButtons();
    self->focusText();
}

void BiblePane::onCrossRefsToggle(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<BiblePane*>(data);
    if (!self || !self->app_) return;

    auto options = self->app_->optionDisplaySettings();
    options.showCrossReferenceMarkers = !options.showCrossReferenceMarkers;
    self->app_->setOptionDisplaySettings(options);
    self->syncOptionButtons();
    self->focusText();
}

void BiblePane::onHighlightTagsToggle(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<BiblePane*>(data);
    if (!self || !self->app_) return;

    auto options = self->app_->optionDisplaySettings();
    options.highlightTaggedVerses = !options.highlightTaggedVerses;
    self->app_->setOptionDisplaySettings(options);
    self->syncOptionButtons();
    if (self->app_->mainWindow()) {
        self->app_->mainWindow()->refreshTagDecorations();
    }
    self->focusText();
}

void BiblePane::onParallelAdd(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<BiblePane*>(data);
    if (!self) return;
    self->chooseParallelModuleToAdd();
    if (!self->floatingChoice_->visible()) self->focusText();
}

void BiblePane::onParallelRemove(Fl_Widget* w, void* data) {
    auto* self = static_cast<BiblePane*>(data);
    if (!self) return;
    const int index = self->parallelColumnIndexForWidget(w);
    if (index >= 0) self->removeParallelModuleAt(index);
    self->focusText();
}

void BiblePane::onParallelModuleChange(Fl_Widget* w, void* data) {
    auto* self = static_cast<BiblePane*>(data);
    if (!self) return;
    const int index = self->parallelColumnIndexForWidget(w);
    if (index < 0 || index >= static_cast<int>(self->parallelHeaderColumns_.size())) return;

    const ItemChoice* choice = self->parallelHeaderColumns_[index].moduleChoice;
    if (!choice) return;
    const std::string module = choice->chosen();
    if (!module.empty()) self->setParallelModuleAt(index, module);
    self->focusText();
}

void BiblePane::onFloatingChoice(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<BiblePane*>(data);
    const std::string bible = self->floatingChoice_->chosen();
    const auto chosen = self->floatingChosen_;
    self->closeFloatingChoice();
    if (chosen && !bible.empty()) chosen(bible);
    self->focusText();
}

void BiblePane::onDailyReadingComplete(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<BiblePane*>(data);
    if (!self || !self->dailyReadingCompleteButton_) return;
    self->updateDailyReadingPlanCompleted(self->dailyReadingCompleteButton_->value() != 0);
    self->focusText();
}

void BiblePane::onDailyReadingPlanButton(Fl_Widget* /*w*/, void* data) {
    auto* self = static_cast<BiblePane*>(data);
    if (!self) return;
    self->openDailyReadingPlanWorkspace();
    self->focusText();
}

void BiblePane::onLinkClicked(const std::string& url) {
    if (!app_ || !app_->mainWindow()) return;

    if (url.find("verse:") == 0) {
        try {
            int verse = std::stoi(url.substr(6));
            selectVerse(verse);
        } catch (...) {
            // Ignore malformed verse links.
        }
    } else if (url.rfind("interlinear-module:", 0) == 0) {
        try {
            showInterlinearModuleChooser(std::stoi(url.substr(19)));
        } catch (...) {
            // Ignore malformed module links.
        }
    } else if (url.find("tags:") == 0) {
        std::string verseRef = url.substr(5);
        if (app_->mainWindow() && app_->mainWindow()->leftPane() &&
            app_->mainWindow()->leftPane()->tagPanel()) {
            app_->mainWindow()->leftPane()->showTagTab();
            app_->mainWindow()->leftPane()->tagPanel()->showTagsForVerse(verseRef);
        }
    } else if (url.find("strongs:") == 0 || url.find("strong:") == 0) {
        app_->mainWindow()->showWordInfoNow("", url, "", "");
    } else if (url.find("morph:") == 0) {
        app_->mainWindow()->showWordInfoNow("", url, "", "");
    } else {
        std::string contextKey = currentBook_ + " " + std::to_string(currentChapter_);
        std::string verseModule = currentModule();
        auto refs = app_->swordManager().verseReferencesFromLink(
            url, contextKey, verseModule);

        if (refs.size() > 1) {
            if (app_->mainWindow()->leftPane()) {
                app_->mainWindow()->leftPane()->showReferenceResults(
                    verseModule, refs, tr("(linked verses)"));
            }
            return;
        }
        if (refs.size() == 1) {
            if (app_->mainWindow()->leftPane()) {
                app_->mainWindow()->leftPane()->setVersePreviewText(
                    app_->swordManager().getVerseText(verseModule, refs.front()),
                    verseModule,
                    refs.front());
            }
            return;
        }

        std::string previewHtml = app_->swordManager().buildLinkPreviewHtml(
            verseModule, contextKey, url, verseModule);
        if (!previewHtml.empty()) {
            if (app_->mainWindow()->leftPane()) {
                app_->mainWindow()->leftPane()->setPreviewText(
                    previewHtml, verseModule, contextKey);
            }
            return;
        }

        if (url.find("sword://") == 0) {
            std::string ref = url.substr(8);
            navigateToReference(ref);
        }
    }
}

void BiblePane::onWordHover(const std::string& word, const std::string& href,
                             const std::string& strong, const std::string& morph,
                             const std::string& module,
                             int x, int y) {
    if (app_->mainWindow()) {
        std::string sourceModule = module.empty() ? currentModule() : module;
        bool translationEligible =
            app_->offlineTranslationSettings().enabled && !word.empty();
        if (href.rfind("tags:", 0) == 0 ||
            href.rfind("interlinear-module:", 0) == 0) {
            app_->mainWindow()->hideWordInfo();
        } else if (!strong.empty() || !morph.empty() || !href.empty() ||
                   translationEligible) {
            app_->mainWindow()->showWordInfo(
                word, href, strong, morph, x, y, sourceModule);
        } else {
            app_->mainWindow()->hideWordInfo();
        }
    }
}

void BiblePane::onContextMenu(const std::string& word, const std::string& href,
                               const std::string& strong, const std::string& morph,
                               const std::string& module,
                               int x, int y) {
    VerseContext::SelectionContext selection;
    if (htmlWidget_) {
        HtmlWidget::SelectionInfo info = htmlWidget_->selectionInfo();
        selection.hasSelection = info.hasSelection;
        selection.text = info.text;
        selection.wholeWordText = info.wholeWordText;
        selection.startsInsideWord = info.startsInsideWord;
        selection.endsInsideWord = info.endsInsideWord;
        selection.startVerse = info.startVerse;
        selection.endVerse = info.endVerse;
    }

    int clickedVerse = htmlWidget_ ? htmlWidget_->verseAtScreenPoint(x, y) : 0;
    if (clickedVerse <= 0 && href.rfind("verse:", 0) == 0) {
        try {
            clickedVerse = std::stoi(href.substr(6));
        } catch (...) {
            clickedVerse = 0;
        }
    }
    if (clickedVerse <= 0) {
        clickedVerse = currentVerse_;
    }

    VerseContext ctx(app_);
    ctx.show(word, href, strong, morph, module,
             currentBook_, currentChapter_, clickedVerse, paragraphMode_,
             selection, x, y);
}

} // namespace verdad
