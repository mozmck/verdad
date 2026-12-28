#ifndef VERDAD_DRAFT_LOG_WINDOW_H
#define VERDAD_DRAFT_LOG_WINDOW_H

#include "project/DraftLog.h"

#include <FL/Fl_Double_Window.H>

#include <filesystem>
#include <string>

namespace verdad {

class HtmlWidget;
class VerdadApp;

/// Window with every request that was made to an AI model for drafting, the
/// last run first.
class DraftLogWindow : public Fl_Double_Window {
public:
    DraftLogWindow(VerdadApp* app, std::filesystem::path file);

    void open();

    /// Read the log again if the window is visible.
    void refresh();

    /// Take over fonts and colors after the appearance settings changed.
    void applyAppearance();

private:
    std::string page() const;

    VerdadApp* app_;
    DraftLog log_;
    HtmlWidget* page_ = nullptr;
};

} // namespace verdad

#endif // VERDAD_DRAFT_LOG_WINDOW_H
