#include "ui/HtmlStylesheet.h"

#include <litehtml.h>
#include <litehtml/master_css.h>

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace {
struct TextRun {
    std::string text;
    litehtml::position pos;
    litehtml::web_color color;
};

// Deterministic font metrics let line wrapping run without a display server.
class LayoutContainer : public litehtml::document_container {
public:
    std::vector<TextRun> runs;
    litehtml::uint_ptr create_font(const litehtml::font_description& descr,
            const litehtml::document*, litehtml::font_metrics* fm) override {
        const auto size = descr.size;
        fm->font_size = size;
        fm->height = size;
        fm->ascent = size * 0.8f;
        fm->descent = size * 0.2f;
        fm->x_height = size * 0.5f;
        fm->super_shift = size / 4;
        fm->sub_shift = size / 5;
        fm->draw_spaces = true;
        return 1;
    }
    void delete_font(litehtml::uint_ptr) override {}
    litehtml::pixel_t text_width(const char* text, litehtml::uint_ptr) override {
        int count = 0;
        for (const unsigned char* p = reinterpret_cast<const unsigned char*>(text); *p; ++p) {
            if ((*p & 0xc0) != 0x80) ++count;
        }
        return count * 10;
    }
    void draw_text(litehtml::uint_ptr, const char* text,
            const litehtml::draw_text_opt& opt) override {
        runs.push_back({text, opt.pos, opt.color});
    }
    litehtml::pixel_t pt_to_px(float pt) const override { return pt; }
    litehtml::pixel_t get_default_font_size() const override { return 20; }
    const char* get_default_font_name() const override { return "test"; }
    void draw_list_marker(litehtml::uint_ptr, const litehtml::list_marker&, const litehtml::clipping*) override {}
    litehtml::uint_ptr load_image(const std::string&, const std::string&, bool) override { return 0; }
    void get_image_size(litehtml::uint_ptr, litehtml::size& size) override { size = {0, 0}; }
    void draw_image(litehtml::uint_ptr, const litehtml::background_layer&, litehtml::uint_ptr, const litehtml::clipping*) override {}
    void draw_solid_fill(litehtml::uint_ptr, const litehtml::background_layer&, const litehtml::web_color&, const litehtml::clipping*) override {}
    void draw_linear_gradient(litehtml::uint_ptr, const litehtml::background_layer&, const litehtml::background_layer::linear_gradient&, const litehtml::clipping*) override {}
    void draw_radial_gradient(litehtml::uint_ptr, const litehtml::background_layer&, const litehtml::background_layer::radial_gradient&, const litehtml::clipping*) override {}
    void draw_conic_gradient(litehtml::uint_ptr, const litehtml::background_layer&, const litehtml::background_layer::conic_gradient&, const litehtml::clipping*) override {}
    void draw_borders(litehtml::uint_ptr, const litehtml::borders&, const litehtml::position&, bool, const litehtml::clipping*) override {}
    void draw_combobox_marker(litehtml::uint_ptr, const litehtml::position&, const litehtml::web_color&, const litehtml::clipping*) override {}
    void draw_checkbox(litehtml::uint_ptr, const litehtml::position&, bool, bool, const litehtml::clipping*) override {}
    void draw_radio(litehtml::uint_ptr, const litehtml::position&, bool, bool, const litehtml::clipping*) override {}
    void set_caption(const char*) override {}
    void set_base_url(const char*) override {}
    void link(const std::shared_ptr<litehtml::document>&, const litehtml::element::ptr&) override {}
    void on_anchor_click(const char*, const litehtml::element::ptr&) override {}
    void on_mouse_event(const litehtml::element::ptr&, litehtml::mouse_event) override {}
    void set_cursor(const char*) override {}
    void transform_text(std::string& text, litehtml::text_transform tt) override {
        switch (tt) {
        case litehtml::text_transform_uppercase:
            for (char& ch : text) {
                ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
            }
            break;
        case litehtml::text_transform_lowercase:
            for (char& ch : text) {
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            }
            break;
        case litehtml::text_transform_capitalize: {
            bool newWord = true;
            for (char& ch : text) {
                const unsigned char uc = static_cast<unsigned char>(ch);
                if (newWord && std::isalpha(uc)) {
                    ch = static_cast<char>(std::toupper(uc));
                    newWord = false;
                } else if (std::isspace(uc)) {
                    newWord = true;
                }
            }
            break;
        }
        default:
            break;
        }
    }
    void import_css(std::string&, const std::string&, std::string&) override {}
    void get_viewport(litehtml::position& viewport) const override { viewport = {0, 0, 800, 600}; }
    litehtml::element::ptr create_element(const char*, const litehtml::string_map&, const std::shared_ptr<litehtml::document>&) override { return nullptr; }
    void get_media_features(litehtml::media_features& media) const override { media.type = litehtml::media_type_screen; media.width = 800; media.height = 600; }
    void get_language(std::string& language, std::string& culture) const override { language = "en"; culture = ""; }

    void layout(const std::string& html, int width) {
        const std::string css = std::string(litehtml::master_css) +
            "body { margin: 0; font-size: 20px; line-height: 1.5; } "
            "a.noteMarker { font-size: 0.7em; vertical-align: super; }";
        auto doc = litehtml::document::createFromString(html.c_str(), this, css.c_str());
        doc->render(width);
        runs.clear();
        doc->draw(0, 0, 0, nullptr);
    }

    std::string innerText(const std::string& html, const std::string& selector) {
        const std::string css = std::string(litehtml::master_css) +
            "body { margin: 0; font-size: 20px; line-height: 1.5; }";
        auto doc = litehtml::document::createFromString(html.c_str(), this, css.c_str());
        auto el = doc->root()->select_one(selector);
        return el ? el->get_inner_text() : "<missing>";
    }

    std::string selectionText(const std::string& html) {
        const std::string css = std::string(litehtml::master_css) +
            "body { margin: 0; font-size: 20px; line-height: 1.5; }";
        auto doc = litehtml::document::createFromString(html.c_str(), this, css.c_str());
        doc->render(800);
        doc->select_all_text();
        return doc->get_selection();
    }
};

int failures = 0;

void attached(const std::string& html, const std::string& word,
              const std::string& suffix, int width) {
    LayoutContainer container;
    container.layout(html, width);
    const TextRun* a = nullptr;
    const TextRun* b = nullptr;
    for (const auto& run : container.runs) {
        auto text = run.text;
        while (!text.empty() && text.back() == ' ') text.pop_back();
        if (text == word) a = &run;
        if (text == suffix) b = &run;
    }
    if (!a || !b || b->pos.x < a->pos.x + a->pos.width - 0.1f ||
        b->pos.y >= a->pos.y + a->pos.height ||
        (width >= 70 && static_cast<float>(b->pos.x + b->pos.width) > width + 0.1f)) {
        std::cerr << "Split attached text at width " << width << ": " << html << '\n';
        for (const auto& run : container.runs) {
            std::cerr << "  [" << run.text << "] " << static_cast<float>(run.pos.x)
                      << ',' << static_cast<float>(run.pos.y)
                      << " " << static_cast<float>(run.pos.width)
                      << 'x' << static_cast<float>(run.pos.height) << '\n';
        }
        ++failures;
    }
}

void breaksBetween(const std::string& html, const std::string& first,
                   const std::string& second, int width) {
    LayoutContainer container;
    container.layout(html, width);
    const TextRun* a = nullptr;
    const TextRun* b = nullptr;
    for (const auto& run : container.runs) {
        auto text = run.text;
        while (!text.empty() && text.back() == ' ') text.pop_back();
        if (text == first) a = &run;
        if (text == second) b = &run;
    }
    if (!a || !b || b->pos.y <= a->pos.y) {
        std::cerr << "Lost line break at width " << width << ": " << html << '\n';
        ++failures;
    }
}

/// Text runs of `html` must start at these x and y positions, in order.
void startsAt(const std::string& html, const std::vector<std::pair<float, float>>& places) {
    LayoutContainer container;
    container.layout(html, 400);
    std::vector<std::pair<float, float>> found;
    for (const auto& run : container.runs) {
        found.emplace_back(static_cast<float>(run.pos.x), static_cast<float>(run.pos.y));
    }
    bool same = found.size() == places.size();
    for (size_t i = 0; same && i < found.size(); ++i) {
        same = std::fabs(found[i].first - places[i].first) < 0.1f &&
               std::fabs(found[i].second - places[i].second) < 0.1f;
    }
    if (!same) {
        std::cerr << "Text is in the wrong place: " << html << '\n';
        for (const auto& place : found) {
            std::cerr << "  " << place.first << ',' << place.second << '\n';
        }
        ++failures;
    }
}

/// `words` must run from right to left on one line that ends at `width`.
void runsRightToLeft(const std::string& html, const std::vector<std::string>& words,
                     int width) {
    LayoutContainer container;
    container.layout(html, width);
    float edge = static_cast<float>(width);
    size_t found = 0;
    for (const auto& run : container.runs) {
        auto text = run.text;
        while (!text.empty() && text.back() == ' ') text.pop_back();
        if (found == words.size() || text != words[found]) continue;
        const float right = static_cast<float>(run.pos.x + run.pos.width);
        if (right > edge + 0.1f || (found == 0 && right < edge - 0.1f)) break;
        edge = static_cast<float>(run.pos.x);
        ++found;
    }
    if (found != words.size()) {
        std::cerr << "Not in right-to-left order: " << html << '\n';
        ++failures;
    }
}

}

int main() {
    // A verse number, then Hebrew words, the last ending with a sof pasuq.
    runsRightToLeft("<div style='direction: rtl'><a href='#'><sup>1</sup></a> "
                    "\xD7\x90\xD7\x91 \xD7\x92\xD7\x93 \xD7\x94\xD7\x95\xD7\x83</div>",
                    {"1", "\xD7\x90\xD7\x91", "\xD7\x92\xD7\x93",
                     "\xD7\x94\xD7\x95\xD7\x83"}, 400);

    for (int width = 70; width <= 140; ++width) {
        attached("Before <b>word</b>.", "word", ".", width);
        attached("Before <span>word</span><a class='noteMarker' href='#note'>a</a>", "word", "a", width);
        attached("Before <b>word</b><span>,</span>", "word", ",", width);
        attached("Before <b>word</b><span>;</span>", "word", ";", width);
        attached("Before <b>word</b><span>:</span>", "word", ":", width);
        attached("Before <b>(</b><span>word</span><i>)</i>", "word", ")", width);
        attached("Before <b>(</b><span>word</span><i>)</i>", "(", "word", width);
        attached("Before <b>word</b><span>!</span>", "word", "!", width);
        attached("Before <b>word</b><span>?</span>", "word", "?", width);
        attached("Before <b>word</b><span>”</span>", "word", "”", width);
        attached("Before <b>word</b><span>…</span>", "word", "…", width);
        attached("Before <b>word</b><a class='noteMarker' href='#note'><small><sup>*n1</sup></small></a>", "word", "*n1", width);
        attached("Before <b>word</b><a class='noteMarker' href='#note'>a</a><span>.</span>", "a", ".", width);
        attached("Before <b>word</b><span>.</span><a class='noteMarker' href='#note'>a</a>", ".", "a", width);
        attached("Before <span>word</span><a class='noteMarker' href='#n1'>a</a><a class='noteMarker' href='#n2'>b</a>.", "word", "a", width);
        attached("Before <span>word</span><a class='noteMarker' href='#n1'>a</a><a class='noteMarker' href='#n2'>b</a>.", "a", "b", width);
        attached("Before <span>word</span><a class='noteMarker' href='#n1'>a</a><a class='noteMarker' href='#n2'>b</a>.", "b", ".", width);
        attached("Before <b>wo<i>rd</i></b>.", "rd", ".", width);
        attached("Before <span style='display: inline-table'><span style='display: table-row'>word</span></span>.", "word", ".", width);
        attached("Before <b>word</b><span></span>.", "word", ".", width);
        attached("<b>Before word</b><span>.</span>", "word", ".", width);
        attached("Before <span style='display: inline-block'>word</span>.", "word", ".", width);
    }
    attached("Before <span>word</span><a class='noteMarker' href='#note'>a</a>", "word", "a", 110);
    attached("<span>word</span>.", "word", ".", 45);
    // A very narrow pane may overflow an unbroken word, but cannot detach its suffix.
    attached("<span>word</span><a class='noteMarker'>a</a>.", "word", "a", 35);
    attached("<span>word</span><a class='noteMarker'>a</a>.", "a", ".", 35);
    attached("Before <b>left</b><span>—</span><i>right</i>", "left", "—", 140);
    attached("Before <b>left</b><span>—</span><i>right</i>", "—", "right", 140);
    attached("Before <b>left</b><span>-</span><i>right</i>", "left", "-", 140);
    attached("Before <b>left</b><span>-</span><i>right</i>", "-", "right", 140);
    attached("Before <b>création</b>.", "création", ".", 150);
    for (const std::string dash : {"-", "–", "—"}) {
        breaksBetween("Before <span>" + dash + "</span> after", "Before", dash, 70);
    }
    breaksBetween("<span>word</span> after", "word", "after", 80);
    breaksBetween("<span>word</span><br>after", "word", "after", 100);
    breaksBetween("<div style='white-space: pre-wrap'>word after</div>", "word", "after", 80);
    breaksBetween("中文", "中", "文", 10);
    breaksBetween("中word", "中", "word", 40);
    attached("中。", "中", "。", 10);

    // Collapsible space runs keep the width of a single space, including folded trailing spaces.
    attached("a   b", "a", "b", 30);
    breaksBetween("a   b", "a", "b", 25);
    attached("<b>a</b>   <i>b</i>", "a", "b", 30);
    breaksBetween("<b>a</b>   <i>b</i>", "a", "b", 25);

    // Glossed words, styled as VerdadApp does it: the words stay on one line
    // and a long gloss wraps below its word instead of pushing them apart.
    {
        LayoutContainer container;
        container.layout(
            "<style>.w { display: inline-table; vertical-align: top; text-align: center;"
            " white-space: nowrap } .wt { display: table-row }"
            " .g { display: block; max-width: 100px; white-space: normal }</style>"
            "<span class='w'><span class='wt'>one</span><span class='g'>first second third</span>"
            "</span> <span class='w'><span class='wt'>two</span><span class='g'>last</span></span>",
            400);
        const auto at = [&](const std::string& word) {
            for (const auto& run : container.runs) {
                if (run.text.rfind(word, 0) == 0) return run.pos;
            }
            std::cerr << "Missing glossed text: " << word << '\n';
            ++failures;
            return litehtml::position();
        };
        if (at("one").y != at("two").y || at("first").y <= at("one").y ||
            at("second").y <= at("first").y || at("last").y != at("first").y ||
            static_cast<float>(at("two").x) < 100.0f ||
            static_cast<float>(at("two").x) > 150.0f) {
            std::cerr << "Glosses are not laid out below their words\n";
            ++failures;
        }
    }

    // Transliterations, in text from right to left: a row between the word and
    // its gloss, and the first word stays on the right.
    {
        LayoutContainer container;
        container.layout(
            "<style>.w { display: inline-table; vertical-align: top; text-align: center;"
            " white-space: nowrap } .wt { display: table-row }"
            " .x { display: block; margin: 0 3px; direction: ltr }"
            " .g { display: block; max-width: 100px; white-space: normal }</style>"
            "<div style='direction: rtl'><span class='w'><span class='wt'>one</span>"
            "<span class='x'>first</span><span class='g'>gloss</span></span> "
            "<span class='w'><span class='wt'>two</span><span class='x'>second</span></span></div>",
            400);
        const auto at = [&](const std::string& word) {
            for (const auto& run : container.runs) {
                if (run.text.rfind(word, 0) == 0) return run.pos;
            }
            std::cerr << "Missing transliterated text: " << word << '\n';
            ++failures;
            return litehtml::position();
        };
        if (at("one").y != at("two").y || at("first").y <= at("one").y ||
            at("second").y != at("first").y || at("gloss").y <= at("first").y ||
            at("two").x >= at("one").x) {
            std::cerr << "Transliterations are not laid out below their words\n";
            ++failures;
        }
    }

    // Lengths in em follow the font size of the element, 20 px here and then 10 px.
    startsAt("<div>a</div><div style='margin: 1em 0 0 2em'>b</div>", {{0, 5}, {40, 55}});
    startsAt("<div>a</div><div style='font-size: 10px; padding: 1em 0 0 2em'>b</div>",
             {{0, 5}, {20, 43}});

    // Raised and lowered text moves by 5 px and 4 px here, and the lines stay in place.
    startsAt("<div>a<sup style='font-size: 20px; line-height: 0'>b</sup>"
             "<sub style='font-size: 20px; line-height: 0'>c</sub></div><div>d</div>",
             {{0, 5}, {10, 0}, {20, 9}, {0, 35}});

    // A shared stylesheet matches class names with capitals.
    {
        LayoutContainer container;
        const auto sheet = verdad::parseHtmlStylesheet(
            std::string(litehtml::master_css) + "a.noteMarker { display: none; }",
            litehtml::cascade_scope_user_agent);
        auto doc = litehtml::document::createFromString(
            "<div>a<a class='noteMarker'>b</a></div>", &container, sheet, nullptr);
        doc->render(400);
        doc->draw(0, 0, 0, nullptr);
        if (container.runs.size() != 1) {
            std::cerr << "The shared stylesheet did not match a class name with capitals\n";
            ++failures;
        }
    }

    // The current verse gets its color from an inline style, which has to win over
    // the colors in the stylesheet with the settings, also outside of word elements.
    {
        LayoutContainer container;
        const auto master = verdad::parseHtmlStylesheet(
            litehtml::master_css, litehtml::cascade_scope_user_agent);
        const auto settings = verdad::parseHtmlStylesheet(
            "div.verse { color: #000000; } .wordsOfJesus, .wordsOfJesus a { color: #cc0000; }",
            litehtml::cascade_scope_user);
        const std::string words =
            "<span class='w'>that</span> should "
            "<span class='wordsOfJesus'><span class='w'>and</span> thou shalt <a>n</a></span>";
        auto doc = litehtml::document::createFromString(
            "<div class='verse' id='v1'>" + words + "</div><div class='verse'>" + words + "</div>",
            &container, master, settings);
        const auto select = [](const auto& self, const litehtml::element::ptr& element) -> void {
            element->set_attr("style", "color: #1f7f1f !important;");
            for (const auto& child : element->children()) self(self, child);
        };
        select(select, doc->root()->select_one("#v1"));
        doc->root()->refresh_styles();
        doc->root()->compute_styles();
        doc->render(1000);
        doc->draw(0, 0, 0, nullptr);
        const litehtml::web_color green(0x1f, 0x7f, 0x1f);
        // Both verses have the same text, and the current one is drawn first.
        const size_t count = container.runs.size();
        for (size_t i = 0; i < count; ++i) {
            const auto& run = container.runs[i];
            const bool selected = i < count / 2;
            if ((run.color == green) != selected) {
                std::cerr << "Wrong color for \"" << run.text << "\" in the "
                          << (selected ? "current" : "other") << " verse\n";
                ++failures;
            }
        }
        if (count == 0 || count % 2 != 0) {
            std::cerr << "The two verses were not drawn alike\n";
            ++failures;
        }
    }

    {
        LayoutContainer container;
        const auto checkInner = [&](const std::string& html, const std::string& expected) {
            const std::string actual = container.innerText(html, "#t");
            if (actual != expected) {
                std::cerr << "innerText mismatch: expected [" << expected
                          << "] got [" << actual << "]\n";
                ++failures;
            }
        };
        checkInner("<div id='t'>hello   world</div>", "hello world");
        checkInner("<div id='t' style='text-transform:uppercase'>hello world</div>", "HELLO WORLD");
        checkInner("<div id='t' style='text-transform:capitalize'>hello world</div>", "Hello World");
        if (container.selectionText("<p>hello   world</p>") != "hello world") {
            std::cerr << "selection does not include collapsed spaces\n";
            ++failures;
        }
    }

    if (failures) return EXIT_FAILURE;
    std::cout << "HTML wrapping regressions passed.\n";
    return EXIT_SUCCESS;
}
