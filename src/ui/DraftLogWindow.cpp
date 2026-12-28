#include "ui/DraftLogWindow.h"

#include "app/VerdadApp.h"
#include "ui/HtmlWidget.h"
#include "ui/TranslationWorkspace.h"
#include "ui/UiFontUtils.h"
#include "ui/WindowSizeKeeper.h"

#include <FL/Fl_Box.H>
#include <FL/Fl_Return_Button.H>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <utility>

namespace verdad {
namespace {

constexpr std::size_t kMostRuns = 40;
constexpr std::size_t kShownAnswer = 300;  // bytes

/// UTC time of a record in the time of this computer, such as "2027-01-11 12:02".
std::string localTime(const std::string& utc) {
    std::tm parts{};
    if (std::sscanf(utc.c_str(), "%d-%d-%dT%d:%d:%d", &parts.tm_year, &parts.tm_mon,
                    &parts.tm_mday, &parts.tm_hour, &parts.tm_min, &parts.tm_sec) != 6) {
        return utc;
    }
    parts.tm_year -= 1900;
    --parts.tm_mon;
#ifdef _WIN32
    const std::time_t time = _mkgmtime(&parts);
    std::tm local{};
    localtime_s(&local, &time);
#else
    const std::time_t time = timegm(&parts);
    std::tm local{};
    localtime_r(&time, &local);
#endif
    char text[32];
    std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &local);
    return text;
}

std::string duration(double seconds) {
    const int whole = static_cast<int>(std::lround(seconds));
    if (whole < 60) return std::to_string(whole) + " s";
    return std::to_string(whole / 60) + " min " + std::to_string(whole % 60) + " s";
}

/// A number of tokens, with spaces between thousands.
std::string tokens(std::int64_t number) {
    std::string out = std::to_string(number);
    for (int at = static_cast<int>(out.size()) - 3; at > 0; at -= 3) {
        out.insert(static_cast<std::size_t>(at), "\xE2\x80\xAF");
    }
    return out;
}

std::string shortText(const std::string& text) {
    if (text.size() <= kShownAnswer) return text;
    std::size_t end = kShownAnswer;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end;
    return text.substr(0, end) + "...";
}

std::string runHtml(const std::vector<const DraftLogEntry*>& entries) {
    double cost = 0.0;
    double seconds = 0.0;
    std::ostringstream rows;
    for (const DraftLogEntry* item : entries) {
        const DraftLogEntry& entry = *item;
        cost += entry.cost;
        seconds += entry.seconds;
        rows << "<tr><td>" << htmlText(entry.passage) << "</td><td>"
             << (entry.effort.empty() ? "up to the model" : htmlText(entry.effort)) << "</td><td>"
             << duration(entry.seconds) << "</td><td>" << tokens(entry.inputTokens)
             << "</td><td>"
             << (entry.thinkingTokens < 0 ? "?" : tokens(entry.thinkingTokens)) << "</td><td>"
             << (entry.thinkingTokens < 0
                     ? tokens(entry.outputTokens)
                     : tokens(std::max<std::int64_t>(0, entry.outputTokens -
                                                            entry.thinkingTokens)))
             << "</td><td>" << (entry.costGuessed ? "about " : "") << dollars(entry.cost)
             << "</td><td>"
             << (entry.result == "saved"
                     ? "saved"
                     : "<b>" + htmlText(entry.result) + "</b> <span class=\"draft-state\">" +
                           htmlText(entry.message) + "</span>");
        if (!entry.answer.empty()) {
            rows << "<div class=\"draft-note\">It answered: " << htmlText(shortText(entry.answer))
                 << "</div>";
        }
        rows << "</td></tr>";
    }
    const DraftLogEntry& entry = *entries.front();
    std::ostringstream html;
    html << "<h3 class=\"draft-chapter\">" << htmlText(localTime(entry.time)) << ", "
         << htmlText(entry.model) << "</h3><p class=\"review-hint\">"
         << countedText(static_cast<int>(entries.size()), "request", "requests") << ", "
         << duration(seconds) << ", " << dollars(cost)
         << "</p><table class=\"draft-log\"><tr><th>Verses</th><th>Thinking level</th>"
            "<th>Took</th><th>Tokens sent</th><th>Thinking</th><th>Answer</th><th>Cost</th>"
            "<th>Result</th></tr>"
         << rows.str() << "</table>";
    return html.str();
}

} // namespace

DraftLogWindow::DraftLogWindow(VerdadApp* app, std::filesystem::path file)
    : Fl_Double_Window(940, 560, "Drafting Log")
    , app_(app)
    , log_(std::move(file)) {
    page_ = new HtmlWidget(14, 14, w() - 28, h() - 70);
    auto* note = new Fl_Box(14, h() - 44, w() - 130, 30,
                            "Kept only on this computer. A token is a piece of a word; the "
                            "service charges for thinking too.");
    note->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_CLIP);
    auto* close = new Fl_Return_Button(w() - 104, h() - 43, 90, 28, "Close");
    close->callback([](Fl_Widget* widget, void*) { widget->window()->hide(); });
    end();
    resizable(page_);
    size_range(640, 300);
    std::ifstream css(app_->getDataDir() + "/master.css");
    if (css.is_open()) {
        page_->setMasterCSS(std::string(std::istreambuf_iterator<char>(css),
                                        std::istreambuf_iterator<char>()));
    }
    applyAppearance();
    new WindowSizeKeeper(*this, *app_, "draft_log");
}

void DraftLogWindow::open() {
    show();
    page_->setHtml(page());
    page_->setScrollY(0);
}

void DraftLogWindow::refresh() {
    if (!shown()) return;
    const int position = page_->scrollY();
    page_->setHtml(page());
    page_->setScrollY(position);
}

void DraftLogWindow::applyAppearance() {
    ui_font::applyCurrentAppUiFont(this);
    page_->setStyleOverrideCss(app_->textStyleOverrideCss());
    redraw();
}

std::string DraftLogWindow::page() const {
    const auto entries = log_.entries();
    std::string html = "<html><body><div class=\"drafts\">";
    if (entries.empty()) {
        html += "<p>Nothing has been sent yet. Every request to an AI model will be listed "
                "here.</p>";
    }
    // Models that draft at the same time take turns in the log.
    std::map<std::string, std::vector<const DraftLogEntry*>> runs;
    for (const auto& entry : entries) runs[entry.run].push_back(&entry);
    std::size_t shown = 0;
    for (auto entry = entries.rbegin(); entry != entries.rend() && shown < kMostRuns; ++entry) {
        const auto run = runs.find(entry->run);
        if (run == runs.end()) continue;
        html += runHtml(run->second);
        runs.erase(run);
        ++shown;
    }
    return html + "</div></body></html>";
}

} // namespace verdad
