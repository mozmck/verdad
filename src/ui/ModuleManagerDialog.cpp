#include "ui/ModuleManagerDialog.h"

#include "app/PerfTrace.h"
#include "app/VerdadApp.h"
#include "app/Translations.h"
#include "search/SearchIndexer.h"
#include "sword/LanguageNames.h"
#include "sword/ModuleInstaller.h"
#include "sword/ModuleSourceConfig.h"
#include "sword/SwordManager.h"
#include "sword/SwordPaths.h"
#include "sword/TransferErrors.h"
#include "ui/FilterInput.h"
#include "ui/FilterableChoiceWidget.h"
#include "ui/LabelFit.h"
#include "ui/ListTable.h"
#include "ui/MainWindow.h"
#include "ui/ModuleSourcesDialog.h"
#include "ui/UiFontUtils.h"
#include "ui/WindowSizeKeeper.h"
#include "ui/WrappingChoice.h"

#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Text_Buffer.H>
#include <FL/Fl_Text_Display.H>
#include <FL/Fl_Tile.H>
#include <FL/fl_ask.H>

#include <markupfiltmgr.h>
#include <remotetrans.h>
#include <swmgr.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <sstream>
#include <thread>
#include <utility>

namespace verdad {
namespace {

namespace fs = std::filesystem;

constexpr int kMargin = 10;
constexpr int kRowH = 28;
constexpr int kGap = 8;
constexpr int kKindsW = 204;
constexpr int kDetailsH = 190;
constexpr double kTimerSeconds = 0.05;

constexpr long kDefaultTimeoutMillis = 180000;

constexpr const char* kAllLanguages = trLater("All Languages");

constexpr struct {
    const char* label;
    ModuleShow show;
} kShowChoices[] = {{trLater("All modules"), ModuleShow::All},
                    {trLater("New (not installed)"), ModuleShow::NotInstalled},
                    {trLater("Installed"), ModuleShow::Installed},
                    {trLater("Updates and repairs"), ModuleShow::Updates}};

std::string sizeText(long long bytes) {
    if (bytes <= 0) return "";
    char text[32];
    if (bytes < 1024 * 1024) {
        std::snprintf(text, sizeof(text), "%lld KB", std::max(1LL, bytes / 1024));
    } else {
        std::snprintf(text, sizeof(text), "%.1f MB", static_cast<double>(bytes) / (1024 * 1024));
    }
    return text;
}

std::string moduleCountText(size_t count) {
    return trn("{n} module", "{n} modules", static_cast<long long>(count));
}

std::string failedText(size_t count) {
    return trn("{n} failed.", "{n} failed.", static_cast<long long>(count));
}

/// The labels of menus and widgets give some characters a meaning.
std::string menuLabel(const std::string& text) {
    std::string label;
    for (const char c : text) {
        if (c == '&') label.push_back('&');
        if (c == '/' || c == '\\' || c == '_') label.push_back('\\');
        label.push_back(c);
    }
    return label;
}

std::string boxLabel(const std::string& text) {
    std::string label;
    for (const char c : text) {
        label.push_back(c);
        if (c == '@') label.push_back(c);
    }
    return label;
}

std::string shortened(const std::string& text, size_t most) {
    size_t end = 0;
    for (size_t letters = 0; end < text.size(); ++end) {
        // Bytes that go on with a letter aren't counted.
        if ((static_cast<unsigned char>(text[end]) & 0xC0) != 0x80 && ++letters > most) break;
    }
    return end == text.size() ? text : text.substr(0, end) + "...";
}

/// The names, one on each line, but not more than fit on a screen.
std::string nameList(const std::vector<std::string>& lines) {
    constexpr size_t kMost = 14;
    std::string text;
    for (size_t i = 0; i < std::min(lines.size(), kMost); ++i) {
        text += shortened(lines[i], 90) + "\n";
    }
    if (lines.size() > kMost) {
        text += trn("... and {n} more.", "... and {n} more.",
                    static_cast<long long>(lines.size() - kMost)) + "\n";
    }
    return text;
}

/// A question with two answers and room for a longer text. `again` gets the
/// state of a "don't show this again" box, if it isn't null.
bool askWithText(const char* title, const char* text, const char* no, const char* yes,
                 bool* again) {
    constexpr int kW = 520;
    constexpr int kH = 260;
    constexpr int kPad = 16;
    constexpr int kButtonW = 130;
    bool accepted = false;
    Fl_Double_Window dialog(kW, kH, title);
    auto* box = new Fl_Box(kPad, kPad, kW - 2 * kPad, kH - 2 * kPad - 28 - (again ? 40 : 10),
                           text);
    box->align(FL_ALIGN_LEFT | FL_ALIGN_TOP | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
    Fl_Check_Button* check = nullptr;
    if (again) {
        check = new Fl_Check_Button(kPad, kH - kPad - 28 - 34, kW - 2 * kPad, 24,
                                    tr("Don't show this again"));
    }
    auto* noButton =
        new Fl_Button(kW - kPad - 2 * kButtonW - kGap, kH - kPad - 28, kButtonW, 28, no);
    noButton->callback([](Fl_Widget* widget, void*) { widget->window()->hide(); });
    auto* yesButton = new Fl_Button(kW - kPad - kButtonW, kH - kPad - 28, kButtonW, 28, yes);
    yesButton->callback(
        [](Fl_Widget* widget, void* data) {
            *static_cast<bool*>(data) = true;
            widget->window()->hide();
        },
        &accepted);
    dialog.end();
    ui_font::applyCurrentAppUiFont(&dialog);
    fitButtons(dialog);
    dialog.set_modal();
    dialog.show();
    noButton->take_focus();
    while (dialog.shown()) Fl::wait();
    if (again) *again = accepted && check->value() != 0;
    return accepted;
}

/// Calls a method of the window when the widget is used.
template <void (ModuleManagerDialog::*Method)()>
void onUse(Fl_Widget* widget, ModuleManagerDialog* self) {
    widget->callback(
        [](Fl_Widget*, void* data) { (static_cast<ModuleManagerDialog*>(data)->*Method)(); },
        self);
}

} // namespace

/// Reads the lists of the sources in threads. The order is that of `add`.
struct ModuleManagerDialog::Loader {
    struct Item {
        std::string source;
        fs::path folder;
        bool local = false;
        std::shared_ptr<const ModuleList> modules;
    };

    explicit Loader(ModuleCatalog& catalog)
        : catalog(catalog) {}

    ~Loader() {
        stop = true;
        for (std::thread& thread : threads) thread.join();
    }

    void start() {
        const size_t count =
            std::min<size_t>({4, items.size(), std::max(1u, std::thread::hardware_concurrency())});
        running = static_cast<int>(count);
        for (size_t i = 0; i < count; ++i) {
            threads.emplace_back([this] {
                for (size_t at = next++; at < items.size() && !stop; at = next++) {
                    auto modules = catalog.load(items[at].folder, !items[at].local);
                    std::lock_guard<std::mutex> lock(mutex);
                    items[at].modules = std::move(modules);
                    ++done;
                }
                --running;
            });
        }
    }

    ModuleCatalog& catalog;
    std::vector<Item> items;
    std::mutex mutex;
    std::vector<std::thread> threads;
    std::atomic<size_t> next{0};
    std::atomic<size_t> done{0};
    std::atomic<int> running{0};
    std::atomic<bool> stop{false};
    size_t shown = 0;  ///< How many of them the window has shown.
    std::chrono::steady_clock::time_point lastShown;
};

/// All about the selected module, at the bottom of the window.
class ModuleManagerDialog::Details : public Fl_Group {
public:
    Details(int X, int Y, int W, int H)
        : Fl_Group(X, Y, W, H) {
        box(FL_DOWN_BOX);
        color(FL_BACKGROUND2_COLOR);
        title_ = new Fl_Box(X, Y, W, kRowH);
        title_->labelfont(FL_HELVETICA_BOLD);
        title_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_CLIP);
        facts_ = new Fl_Box(X, Y, W, kRowH);
        facts_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_CLIP);
        sourceLabel_ = new Fl_Box(X, Y, 60, kRowH);
        sourceLabel_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_CLIP);
        source_ = new WrappingChoice(X, Y, 200, kRowH);
        source_->tooltip(tr("Several sources have this module. The newest version is taken unless "
                            "you choose another one here."));
        source_->callback(
            [](Fl_Widget* widget, void* data) {
                auto* self = static_cast<Details*>(data);
                const int place = static_cast<WrappingChoice*>(widget)->value();
                if (self->onChoose && place >= 0) self->onChoose(static_cast<size_t>(place));
            },
            this);
        about_ = new Fl_Text_Display(X, Y, W, H);
        about_->box(FL_FLAT_BOX);
        about_->color(FL_BACKGROUND2_COLOR);
        about_->textcolor(FL_FOREGROUND_COLOR);
        about_->wrap_mode(Fl_Text_Display::WRAP_AT_BOUNDS, 0);
        about_->hide_cursor();
        about_->buffer(text_);
        end();
        resizable(nullptr);
        layout();
    }

    ~Details() override { about_->buffer(nullptr); }

    std::function<void(size_t offer)> onChoose;

    void applyFonts() {
        about_->textfont(source_->textfont());
        about_->textsize(source_->textsize());
        layout();
    }

    void show(const ListedModule* row) {
        if (!row) {
            title_->copy_label("");
            facts_->copy_label("");
            sourceLabel_->copy_label("");
            source_->hide();
            text_.text(tr("Choose a module to read about it here."));
            return;
        }
        const CatalogModule& module = row->shown();
        std::string title = module.name;
        if (!module.description.empty()) title += " – " + module.description;
        title_->copy_label(boxLabel(title).c_str());
        title_->copy_tooltip(title.c_str());

        std::vector<std::string> facts;
        if (row->installed) {
            const ModuleStatus status = row->status();
            std::string installed = tr("Installed");
            if (status == ModuleStatus::Damaged) {
                installed = tr("Damaged");
            } else if (status == ModuleStatus::Update) {
                installed = row->installed->version.empty()
                                ? tr("Update")
                                : tr("Update from {version}",
                                     {{"version", row->installed->version}});
            } else if (status == ModuleStatus::InstalledIsNewer) {
                installed = tr("Installed, a newer version: {version}",
                               {{"version", row->installed->version}});
            }
            facts.push_back(installed);
        }
        if (!module.version.empty()) {
            facts.push_back(tr("version {number}", {{"number", module.version}}));
        }
        if (!sizeText(module.installSize).empty()) facts.push_back(sizeText(module.installSize));
        facts.push_back(row->languageLabel);
        if (!module.category.empty()) facts.push_back(moduleCategoryLabel(module.category));
        if (!module.license.empty()) facts.push_back(module.license);
        std::string line;
        for (const std::string& fact : facts) line += (line.empty() ? "" : "  ·  ") + fact;
        facts_->copy_label(boxLabel(line).c_str());
        facts_->copy_tooltip(line.c_str());

        if (row->offers.size() > 1) {
            sourceLabel_->copy_label(tr("Source:"));
            source_->clear();
            for (const ModuleOffer& offer : row->offers) {
                std::string label = offer.source;
                if (!offer.module->version.empty()) {
                    label += " – " + tr("version {number}", {{"number", offer.module->version}});
                }
                source_->add(menuLabel(label).c_str());
            }
            source_->value(static_cast<int>(row->chosen));
            source_->show();
        } else {
            source_->hide();
            sourceLabel_->copy_label(
                row->offers.empty()
                    ? tr("Source: none of the sources that are shown has this module.")
                    : boxLabel(tr("Source:") + (" " + row->offers[0].source)).c_str());
        }

        std::string about = module.about;
        if (row->damaged) {
            about = std::string(row->offers.empty()
                                    ? tr("The files of this module are missing or empty. None of "
                                         "the sources that are shown has it.")
                                    : tr("The files of this module are missing or empty. Install "
                                         "it again to repair it.")) +
                    "\n\n" + about;
        }
        if (module.locked) {
            about = std::string(tr("This module is locked: a key from its publisher is needed to "
                                   "read it.")) +
                    "\n\n" + about;
        }
        if (about != std::unique_ptr<char, decltype(&std::free)>(text_.text(), std::free).get()) {
            text_.text(about.c_str());
            about_->scroll(0, 0);
        }
        layout();
        redraw();
    }

    void resize(int X, int Y, int W, int H) override {
        Fl_Widget::resize(X, Y, W, H);
        layout();
    }

private:
    void layout() {
        const int rowH = title_->labelsize() + 10;
        const int X = x() + kGap;
        const int W = std::max(10, w() - 2 * kGap);
        int Y = y() + 4;
        title_->resize(X, Y, W, rowH);
        Y += rowH;
        facts_->resize(X, Y, W, rowH);
        Y += rowH;
        const int labelW = source_->visible() ? 4 * title_->labelsize() + 8 : W;
        sourceLabel_->resize(X, Y, labelW, rowH + 2);
        source_->resize(X + labelW, Y, std::min(360, std::max(10, W - labelW)), rowH + 2);
        Y += rowH + 6;
        about_->resize(X, Y, W, std::max(0, y() + h() - Y - 4));
        init_sizes();
    }

    Fl_Box* title_;
    Fl_Box* facts_;
    Fl_Box* sourceLabel_;
    WrappingChoice* source_;
    Fl_Text_Display* about_;
    Fl_Text_Buffer text_;
};

/// Shows how far an installation is, and lets the window go on meanwhile.
class ModuleManagerDialog::InstallReporter : public sword::StatusReporter {
public:
    explicit InstallReporter(ModuleManagerDialog& window)
        : window_(window) {}

    std::string what;

    void preStatus(long, long, const char*) override { show(-1); }

    void update(unsigned long total, unsigned long done) override {
        show(total == 0 ? -1 : static_cast<int>(std::min(100.0, 100.0 * done / total)));
    }

    void show(int percent) {
        const auto now = std::chrono::steady_clock::now();
        if (percent >= 0 && now - last_ < std::chrono::milliseconds(40)) return;
        last_ = now;
        window_.setMessage(what +
                           (percent >= 0 ? " (" + std::to_string(percent) + "%)" : std::string()));
        Fl::check();
        if (window_.stopInstalling_) window_.sources_->manager().terminate();
    }

private:
    ModuleManagerDialog& window_;
    std::chrono::steady_clock::time_point last_;
};

ModuleManagerDialog::ModuleManagerDialog(VerdadApp* app)
    : Fl_Double_Window(1000, 700, tr("Module Manager"))
    , app_(app) {
    perf::ScopeTimer timer("ModuleManager::construct");
    const std::string root = defaultUserSwordDataPath();
    std::error_code ignored;
    fs::create_directories(fs::path(root) / "mods.d", ignored);
    fs::create_directories(fs::path(root) / "modules", ignored);
    sources_ = std::make_unique<ModuleSourceList>(root.empty() ? "InstallMgr"
                                                               : root + "/InstallMgr",
                                                  app_->getDataDir() + "/masterRepoList.conf");
    const long timeout = app_->moduleManagerSettings().installTimeoutMillis;
    sources_->manager().setTimeoutMillis(
        timeout > 0 ? timeout : std::max(sources_->timeoutMillis(), kDefaultTimeoutMillis));

    filter_.language = app_->moduleManagerSettings().languageFilter;
    buildUi();
    readInstalled();
    startLoading();
}

ModuleManagerDialog::~ModuleManagerDialog() {
    Fl::remove_timeout(onTimer, this);
}

void ModuleManagerDialog::openModal() {
    set_modal();
    show();
    search_->take_focus();
    if (sources_->sources().empty()) setupFirstSources();
    while (shown()) Fl::wait();
}

void ModuleManagerDialog::buildUi() {
    callback([](Fl_Widget* widget, void*) {
        static_cast<ModuleManagerDialog*>(widget)->requestClose();
    });

    const auto label = [](const char* text) {
        auto* box = new Fl_Box(0, 0, 10, kRowH, text);
        box->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        return box;
    };
    searchLabel_ = label(tr("Search:"));
    search_ = new FilterInput(0, 0, 10, kRowH, tr("Name, title, author or subject"));
    search_->onChange = [this] {
        filter_.words = search_->value();
        // New words are about the best matches again.
        sort_ = ModuleSort::Best;
        list_->setSort(-1, false);
        showFromTop();
    };
    search_->onDown = [this] {
        if (list_->rows() == 0) return;
        list_->take_focus();
        if (list_->selected() >= 0) return;
        list_->select(0);
        list_->onSelect(0);
    };

    languageLabel_ = label(tr("Language:"));
    language_ = new FilterableChoiceWidget(0, 0, 10, kRowH);
    language_->setNoMatchesLabel(tr("No language matches"));
    language_->callback(
        [](Fl_Widget*, void* data) {
            auto* self = static_cast<ModuleManagerDialog*>(data);
            const auto code = self->languageCodes_.find(self->language_->selectedValue());
            if (code == self->languageCodes_.end()) return;
            const bool columnsChange = code->second.empty() != self->filter_.language.empty();
            self->filter_.language = code->second;
            if (columnsChange) self->setColumns();
            self->saveSettings();
            self->showFromTop();
        },
        this);

    showLabel_ = label(tr("Show:"));
    show_ = new WrappingChoice(0, 0, 10, kRowH);
    for (const auto& choice : kShowChoices) show_->add(tr(choice.label));
    show_->value(0);
    show_->callback(
        [](Fl_Widget*, void* data) {
            auto* self = static_cast<ModuleManagerDialog*>(data);
            self->filter_.show = kShowChoices[std::max(0, self->show_->value())].show;
            self->showFromTop();
        },
        this);

    sourcesButton_ = new Fl_Button(0, 0, 10, kRowH, tr("Sources..."));
    sourcesButton_->tooltip(tr("Choose where modules come from."));
    sourcesButton_->callback(
        [](Fl_Widget*, void* data) {
            ModuleSourcesDialog dialog(*static_cast<ModuleManagerDialog*>(data));
            dialog.openModal();
        },
        this);
    refreshButton_ = new Fl_Button(0, 0, 10, kRowH, tr("Refresh"));
    refreshButton_->tooltip(tr("Get the newest lists of modules from the sources that are shown."));
    refreshButton_->callback(
        [](Fl_Widget*, void* data) {
            auto* self = static_cast<ModuleManagerDialog*>(data);
            if (self->refresh_) self->stopRefresh();
            else self->refreshShown();
        },
        this);
    notice_ = label(tr("Others on the network can see what you download."));
    notice_->align(FL_ALIGN_RIGHT | FL_ALIGN_INSIDE | FL_ALIGN_CLIP);
    notice_->tooltip(
        tr("The network can be watched: others may see which servers are used and which modules "
           "are downloaded.\n\nIf you live where Christians are persecuted and don't want to risk "
           "being found, don't use remote sources. Add a folder with modules as a source "
           "instead."));
    notice_->labelcolor(app_->themePalette().mutedForeground);

    tile_ = new Fl_Tile(0, 0, 900, 500);
    kinds_ = new ListTable(0, 0, kKindsW, 500);
    kinds_->setHeadings(false);
    ListTable::Column kind;
    kind.width = 110;
    kind.stretch = true;
    ListTable::Column count;
    count.width = 54;
    count.align = FL_ALIGN_RIGHT;
    kinds_->setColumns({kind, count});
    kinds_->setRowCount(static_cast<int>(kModuleKindCount));
    kinds_->select(0);
    kinds_->cellText = [this](int row, int column) {
        return column == 0 ? std::string(moduleKindLabel(static_cast<ModuleKind>(row)))
                           : std::to_string(filtered_.counts[static_cast<size_t>(row)]);
    };
    kinds_->onSelect = [this](int row) {
        filter_.kind = static_cast<ModuleKind>(row);
        showFromTop();
    };

    list_ = new ListTable(kKindsW, 0, 900 - kKindsW, 500 - kDetailsH);
    setColumns();
    list_->cellText = [this](int row, int column) { return cellText(row, column); };
    list_->cellColor = [this](int row, int column) -> Fl_Color {
        const ListedModule* module = rowModule(row);
        const auto& palette = app_->themePalette();
        if (!module || columnSorts_[static_cast<size_t>(column)] != ModuleSort::Status) {
            return FL_FOREGROUND_COLOR;
        }
        const ModuleStatus status = module->status();
        return status == ModuleStatus::Damaged        ? static_cast<Fl_Color>(FL_RED)
               : status == ModuleStatus::Update       ? palette.accent
               : status == ModuleStatus::NotInstalled ? palette.mutedForeground
                                                      : static_cast<Fl_Color>(FL_FOREGROUND_COLOR);
    };
    list_->cellTip = [this](int row, int column) -> std::string {
        const ListedModule* module = rowModule(row);
        const bool unknown = module && module->shown().installSize <= 0 &&
                             columnSorts_[static_cast<size_t>(column)] == ModuleSort::Size;
        return unknown ? tr("The source doesn't tell the size of this module.") : "";
    };
    list_->isChecked = [this](int row) {
        const ListedModule* module = rowModule(row);
        return module && checked_.count(module->name) != 0;
    };
    list_->onCheck = [this](int row) {
        const ListedModule* module = rowModule(row);
        if (!module) return;
        if (checked_.erase(module->name) == 0) checked_.insert(module->name);
        message_.clear();
        updateButtons();
        updateStatus();
    };
    list_->areAllChecked = [this] {
        return std::all_of(filtered_.rows.begin(), filtered_.rows.end(), [this](size_t row) {
            return checked_.count(listing_.modules[row].name) != 0;
        });
    };
    list_->onCheckAll = [this] {
        const bool all = list_->areAllChecked();
        for (const size_t row : filtered_.rows) {
            if (all) checked_.erase(listing_.modules[row].name);
            else checked_.insert(listing_.modules[row].name);
        }
        message_.clear();
        list_->redraw();
        updateButtons();
        updateStatus();
    };
    list_->onSelect = [this](int row) {
        const ListedModule* module = rowModule(row);
        selected_ = module ? module->name : "";
        updateDetails();
        updateButtons();
    };
    list_->onHeading = [this](int column) { changeSort(column); };

    details_ = new Details(kKindsW, 500 - kDetailsH, 900 - kKindsW, kDetailsH);
    details_->onChoose = [this](size_t offer) { chooseOffer(offer); };
    tile_->size_range(kinds_, 120, 100);
    tile_->size_range(list_, 300, 100);
    tile_->size_range(details_, 300, 90);
    tile_->end();

    status_ = label("");
    status_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_CLIP);
    installButton_ = new Fl_Button(0, 0, 10, kRowH, tr("Install"));
    installButton_->callback(
        [](Fl_Widget*, void* data) {
            auto* self = static_cast<ModuleManagerDialog*>(data);
            if (self->installing_) self->stopInstalling_ = true;
            else self->installTargets();
        },
        this);
    uninstallButton_ = new Fl_Button(0, 0, 10, kRowH, tr("Uninstall"));
    onUse<&ModuleManagerDialog::uninstallTargets>(uninstallButton_, this);
    closeButton_ = new Fl_Button(0, 0, 10, kRowH, tr("Close"));
    onUse<&ModuleManagerDialog::requestClose>(closeButton_, this);
    end();

    size_range(720, 480);
    applyFonts();
    layout();
    new WindowSizeKeeper(*this, *app_, "module_manager");
}

void ModuleManagerDialog::applyFonts() {
    ui_font::applyCurrentAppUiFont(this);
    details_->applyFonts();
}

void ModuleManagerDialog::resize(int X, int Y, int W, int H) {
    const bool sizeChanges = W != w() || H != h();
    Fl_Double_Window::resize(X, Y, W, H);
    if (sizeChanges && tile_) layout();
}

void ModuleManagerDialog::layout() {
    const auto textW = [this](const Fl_Widget* widget, int extra) {
        int width = 0;
        int height = 0;
        fl_font(widget->labelfont(), widget->labelsize());
        fl_measure(widget->label(), width, height);
        return width + extra;
    };
    const int right = w() - kMargin;
    const int labelW = std::max(textW(searchLabel_, 8), textW(showLabel_, 8));
    const int fieldX = kMargin + labelW;

    int Y = kMargin;
    const int languageW = std::clamp(w() / 4, 180, 300);
    const int languageLabelW = textW(languageLabel_, 8);
    language_->resize(right - languageW, Y, languageW, kRowH);
    languageLabel_->resize(right - languageW - languageLabelW, Y, languageLabelW, kRowH);
    searchLabel_->resize(kMargin, Y, labelW, kRowH);
    search_->resize(fieldX, Y, languageLabel_->x() - 2 * kGap - fieldX, kRowH);

    Y += kRowH + kGap;
    showLabel_->resize(kMargin, Y, labelW, kRowH);
    show_->resize(fieldX, Y, 190, kRowH);
    const int sourcesW = textW(sourcesButton_, 24);
    sourcesButton_->resize(fieldX + 190 + kGap, Y, sourcesW, kRowH);
    const int refreshW = fittingWidth(*refreshButton_, 90);
    refreshButton_->resize(sourcesButton_->x() + sourcesW + kGap, Y, refreshW, kRowH);
    const int noticeX = refreshButton_->x() + refreshW + 2 * kGap;
    notice_->resize(noticeX, Y, std::max(0, right - noticeX), kRowH);

    const int buttonsY = h() - kMargin - kRowH;
    int left = right;
    const auto place = [&](Fl_Button* button, int least) {
        const int width = fittingWidth(*button, least);
        left -= width;
        button->resize(left, buttonsY, width, kRowH);
        left -= kGap;
    };
    place(closeButton_, 80);
    place(uninstallButton_, 110);
    place(installButton_, 120);
    status_->resize(kMargin, buttonsY, installButton_->x() - kGap - kMargin, kRowH);

    // The list gets or gives all the room; the others keep their size.
    Y += kRowH + kGap;
    const int tileW = w() - 2 * kMargin;
    const int tileH = buttonsY - kGap - Y;
    const int kindsW = std::clamp(kinds_->w(), 120, std::max(120, tileW - 300));
    const int detailsH = std::clamp(details_->h(), 90, std::max(90, tileH - 120));
    tile_->resize(kMargin, Y, tileW, tileH);
    kinds_->resize(kMargin, Y, kindsW, tileH);
    list_->resize(kMargin + kindsW, Y, tileW - kindsW, tileH - detailsH);
    details_->resize(kMargin + kindsW, Y + tileH - detailsH, tileW - kindsW, detailsH);
    tile_->init_sizes();
    init_sizes();
    redraw();
}

int ModuleManagerDialog::handle(int event) {
    if (event == FL_SHORTCUT && Fl::test_shortcut(FL_COMMAND | 'f')) {
        search_->take_focus();
        search_->insert_position(search_->size(), 0);
        return 1;
    }
    return Fl_Double_Window::handle(event);
}

void ModuleManagerDialog::requestClose() {
    if (installing_) {
        stopInstalling_ = true;
        return;
    }
    if (refresh_) {
        refresh_->cancel();
        setMessage(tr("Stopping..."));
        Fl::flush();
        refresh_.reset();
    }
    hide();
}

// The lists

void ModuleManagerDialog::readInstalled() {
    auto installed = std::make_shared<ModuleList>();
    installed_ = {};
    const fs::path own = fs::path(defaultUserSwordDataPath()).lexically_normal() / "";
    app_->swordManager().visitSwordModules([&](const std::string& name, const auto& value) {
        CatalogModule module;
        if (!makeCatalogModule(name, value, module)) return;
        const auto entry = [&](const char* key) {
            const char* text = value(key);
            return std::string(text ? text : "");
        };
        const std::string data = entry("AbsoluteDataPath");
        if (fs::path(entry("PrefixPath")).lexically_normal() / "" == own &&
            moduleHasOwnFolder(data, own)) {
            installed_.removable.push_back(name);
        }
        if (!moduleHasFiles(data, entry("ModDrv"))) installed_.damaged.push_back(name);
        installed->push_back(std::move(module));
    });
    installed_.modules = std::move(installed);
}

void ModuleManagerDialog::startLoading() {
    // The lists that were read before stay until they are read again.
    std::map<std::string, std::shared_ptr<const ModuleList>> before;
    if (loader_) {
        std::lock_guard<std::mutex> lock(loader_->mutex);
        for (const Loader::Item& item : loader_->items) before[item.source] = item.modules;
    }
    loader_ = std::make_unique<Loader>(app_->moduleCatalog());
    // Those that are shown first, as somebody is waiting for them.
    for (const bool shown : {true, false}) {
        for (const ModuleSource& source : sources_->sources()) {
            if (isShown(source.name) != shown) continue;
            Loader::Item item;
            item.source = source.name;
            item.folder = source.folder;
            item.local = source.local;
            item.modules = before[source.name];
            loader_->items.push_back(std::move(item));
        }
    }
    loader_->start();
    Fl::remove_timeout(onTimer, this);
    Fl::add_timeout(0.0, onTimer, this);
}

void ModuleManagerDialog::onTimer(void* data) {
    auto* self = static_cast<ModuleManagerDialog*>(data);
    self->checkLoading();
    self->checkRefresh();
    if (self->loader_ && self->loader_->running == 0 && !self->refresh_ &&
        self->loader_->shown == self->loader_->items.size()) {
        return;
    }
    Fl::repeat_timeout(kTimerSeconds, onTimer, data);
}

void ModuleManagerDialog::checkLoading() {
    if (!loader_ || installing_) return;
    const size_t done = loader_->done;
    if (done == loader_->shown && !(loader_->items.empty() && listing_.modules.empty())) return;
    const auto now = std::chrono::steady_clock::now();
    // Not at every source: a list that keeps changing is hard to read.
    if (done < loader_->items.size() && now - loader_->lastShown < std::chrono::milliseconds(300)) {
        return;
    }
    loader_->shown = done;
    loader_->lastShown = now;
    rebuildListing();
    if (onSourcesUpdate) onSourcesUpdate();
}

void ModuleManagerDialog::rebuildListing() {
    perf::ScopeTimer timer("ModuleManager::rebuildListing");
    std::vector<SourceModules> lists;
    {
        std::lock_guard<std::mutex> lock(loader_->mutex);
        for (const ModuleSource& source : sources_->sources()) {
            if (!isShown(source.name)) continue;
            for (const Loader::Item& item : loader_->items) {
                if (item.source == source.name && item.modules) {
                    lists.push_back({item.source, item.local, item.modules});
                }
            }
        }
    }
    listing_ = listModules(std::move(lists), installed_);
    for (ListedModule& row : listing_.modules) {
        const auto wanted = chosenSource_.find(row.name);
        if (wanted == chosenSource_.end()) continue;
        for (size_t i = 0; i < row.offers.size(); ++i) {
            if (row.offers[i].source == wanted->second) row.chosen = i;
        }
    }
    updateLanguages();
    updateList();
}

void ModuleManagerDialog::updateLanguages() {
    std::map<std::string, std::string> codes;
    std::set<std::string> seen;
    for (const ListedModule& row : listing_.modules) {
        if (seen.insert(row.languageCode).second) {
            codes[languageNameWithOwn(row.languageCode)] = row.languageCode;
        }
    }
    // The chosen language stays in the list even if nothing is in it now.
    if (!filter_.language.empty()) {
        codes[languageNameWithOwn(filter_.language)] = filter_.language;
    }
    std::vector<std::string> labels;
    for (const auto& entry : codes) labels.push_back(entry.first);
    std::sort(labels.begin(), labels.end(), [](const std::string& a, const std::string& b) {
        return foldForSearch(a) < foldForSearch(b);
    });
    labels.insert(labels.begin(), tr(kAllLanguages));
    codes[tr(kAllLanguages)] = "";
    languageCodes_ = std::move(codes);
    if (labels != languageLabels_) {
        languageLabels_ = std::move(labels);
        language_->setItems(languageLabels_);
    }
    const std::string chosen =
        filter_.language.empty() ? tr(kAllLanguages) : languageNameWithOwn(filter_.language);
    // Not while somebody is typing in it.
    if (Fl::focus() != language_->input()) language_->setSelectedValue(chosen);
}

void ModuleManagerDialog::updateList() {
    perf::ScopeTimer timer("ModuleManager::updateList");
    filtered_ = filterModules(listing_, filter_, sort_, sortDescending_);
    list_->setRowCount(static_cast<int>(filtered_.rows.size()));
    list_->setEmptyText(filtered_.rows.empty() ? emptyText() : "");

    int row = -1;
    for (size_t i = 0; i < filtered_.rows.size() && row < 0; ++i) {
        if (listing_.modules[filtered_.rows[i]].name == selected_) row = static_cast<int>(i);
    }
    if (row != list_->selected()) list_->select(row);
    kinds_->redraw();
    updateDetails();
    updateButtons();
    updateStatus();
}

void ModuleManagerDialog::showFromTop() {
    updateList();
    // Not where the selected module went: what was asked for starts at the top.
    list_->row_position(0);
}

std::string ModuleManagerDialog::emptyText() const {
    if (sources_->sources().empty()) {
        return tr("There are no sources yet.\nChoose \"Sources...\" to add one.");
    }
    if (loader_ && loader_->shown < loader_->items.size() && listing_.modules.empty()) {
        return tr("Reading the lists...");
    }
    if (listing_.modules.empty()) {
        return tr("The sources that are shown have no modules.\nChoose \"Refresh\" to get their "
                  "lists, or \"Sources...\" to show others.");
    }
    if (filter_.show == ModuleShow::Updates && filter_.words.empty() &&
        filter_.language.empty() && filter_.kind == ModuleKind::All) {
        return tr("All installed modules are up to date.");
    }
    std::string text = tr("No modules match.");
    // Tell which filter to blame, the likeliest first.
    const auto wouldFind = [&](const ModuleFilter& filter) {
        return static_cast<long long>(
            filterModules(listing_, filter, ModuleSort::Name, false).rows.size());
    };
    ModuleFilter wider = filter_;
    if (wider.kind != ModuleKind::All) {
        wider.kind = ModuleKind::All;
        if (const long long count = wouldFind(wider)) {
            return text + "\n" + trn("{n} module matches with \"All types\" at the left.",
                                     "{n} modules match with \"All types\" at the left.", count);
        }
    }
    if (!wider.language.empty()) {
        wider.language.clear();
        if (const long long count = wouldFind(wider)) {
            return text + "\n" + trn("{n} module matches in \"All Languages\".",
                                     "{n} modules match in \"All Languages\".", count);
        }
    }
    if (wider.show != ModuleShow::All) {
        wider.show = ModuleShow::All;
        if (const long long count = wouldFind(wider)) {
            return text + "\n" +
                   trn("{n} module matches with \"Show: All modules\" and \"All Languages\".",
                       "{n} modules match with \"Show: All modules\" and \"All Languages\".",
                       count);
        }
    }
    return text;
}

void ModuleManagerDialog::setColumns() {
    ListTable::Column check;
    check.kind = ListTable::Column::Kind::Check;
    check.width = 30;
    ListTable::Column name;
    name.title = tr("Name");
    name.width = 130;
    ListTable::Column description;
    description.title = tr("Description");
    description.width = 200;
    description.stretch = true;
    ListTable::Column language;
    language.title = tr("Language");
    language.width = 120;
    ListTable::Column size;
    size.title = tr("Size");
    size.width = 80;
    size.align = FL_ALIGN_RIGHT;
    size.tip = tr("What the module takes on this computer. The download is usually smaller.");
    ListTable::Column status;
    status.title = tr("Status");
    status.width = 90;

    // The language is the same in all rows when one is chosen.
    if (filter_.language.empty()) {
        list_->setColumns({check, name, description, language, size, status});
        columnSorts_ = {ModuleSort::Best,     ModuleSort::Name, ModuleSort::Description,
                        ModuleSort::Language, ModuleSort::Size, ModuleSort::Status};
    } else {
        list_->setColumns({check, name, description, size, status});
        columnSorts_ = {ModuleSort::Best, ModuleSort::Name, ModuleSort::Description,
                        ModuleSort::Size, ModuleSort::Status};
        if (sort_ == ModuleSort::Language) sort_ = ModuleSort::Best;
    }
    const auto sorted = std::find(columnSorts_.begin() + 1, columnSorts_.end(), sort_);
    list_->setSort(sorted == columnSorts_.end() ? -1
                                                : static_cast<int>(sorted - columnSorts_.begin()),
                   sortDescending_);
}

void ModuleManagerDialog::changeSort(int column) {
    const ModuleSort wanted = columnSorts_[static_cast<size_t>(column)];
    sortDescending_ = wanted == sort_ && !sortDescending_;
    sort_ = wanted;
    list_->setSort(column, sortDescending_);
    showFromTop();
}

const ListedModule* ModuleManagerDialog::rowModule(int row) const {
    if (row < 0 || row >= static_cast<int>(filtered_.rows.size())) return nullptr;
    return &listing_.modules[filtered_.rows[static_cast<size_t>(row)]];
}

const ListedModule* ModuleManagerDialog::selectedModule() const {
    return list_ ? rowModule(list_->selected()) : nullptr;
}

std::string ModuleManagerDialog::cellText(int row, int column) const {
    const ListedModule* module = rowModule(row);
    if (!module) return "";
    switch (columnSorts_[static_cast<size_t>(column)]) {
    case ModuleSort::Name: return module->name;
    case ModuleSort::Description: return module->shown().description;
    case ModuleSort::Language: return module->languageLabel;
    case ModuleSort::Size: return sizeText(module->shown().installSize);
    case ModuleSort::Status:
        switch (module->status()) {
        case ModuleStatus::NotInstalled: return tr("New");
        case ModuleStatus::Damaged: return tr("Damaged");
        case ModuleStatus::Update: return tr("Update");
        case ModuleStatus::Installed:
        case ModuleStatus::InstalledIsNewer: return tr("Installed");
        }
        return "";
    default: return "";
    }
}

std::vector<const ListedModule*> ModuleManagerDialog::targets() const {
    std::vector<const ListedModule*> found;
    for (const ListedModule& row : listing_.modules) {
        if (checked_.count(row.name)) found.push_back(&row);
    }
    std::sort(found.begin(), found.end(), [](const ListedModule* a, const ListedModule* b) {
        return a->shown().foldedName < b->shown().foldedName;
    });
    if (checked_.empty() && selectedModule()) found.push_back(selectedModule());
    return found;
}

void ModuleManagerDialog::updateDetails() {
    details_->show(selectedModule());
}

void ModuleManagerDialog::chooseOffer(size_t offer) {
    const ListedModule* module = selectedModule();
    if (!module || offer >= module->offers.size()) return;
    chosenSource_[module->name] = module->offers[offer].source;
    listing_.modules[filtered_.rows[static_cast<size_t>(list_->selected())]].chosen = offer;
    list_->redraw();
    updateDetails();
    updateButtons();
}

void ModuleManagerDialog::updateButtons() {
    const auto setActive = [](Fl_Widget* widget, bool active) {
        if (active) widget->activate();
        else widget->deactivate();
    };
    size_t installable = 0;
    size_t fresh = 0;
    size_t updates = 0;
    size_t damaged = 0;
    size_t removable = 0;
    for (const ListedModule* module : targets()) {
        if (!module->offers.empty()) {
            ++installable;
            if (module->status() == ModuleStatus::NotInstalled) ++fresh;
            if (module->status() == ModuleStatus::Update) ++updates;
            if (module->status() == ModuleStatus::Damaged) ++damaged;
        }
        if (module->removable) ++removable;
    }
    const auto withCount = [&](const char* text, size_t count) {
        return checked_.empty() || count == 0 ? std::string(text)
                                              : std::string(text) + " " + std::to_string(count);
    };
    if (installing_) {
        installButton_->copy_label(stopInstalling_ ? tr("Stopping...") : tr("Stop"));
        setActive(installButton_, !stopInstalling_);
    } else {
        const char* action = installable == 0 || fresh > 0 ? tr("Install")
                             : damaged == installable       ? tr("Repair")
                             : updates > 0                  ? tr("Update")
                                                            : tr("Install Again");
        installButton_->copy_label(withCount(action, installable).c_str());
        setActive(installButton_, installable > 0 && !refresh_);
    }
    uninstallButton_->copy_label(withCount(tr("Uninstall"), removable).c_str());
    setActive(uninstallButton_, removable > 0 && !refresh_ && !installing_);

    refreshButton_->copy_label(refresh_ ? (refresh_->cancelled() ? tr("Stopping...") : tr("Stop"))
                                        : tr("Refresh"));
    setActive(refreshButton_, refresh_ ? !refresh_->cancelled() : !installing_);
    setActive(sourcesButton_, !installing_);
    for (Fl_Widget* widget : {static_cast<Fl_Widget*>(search_), static_cast<Fl_Widget*>(language_),
                              static_cast<Fl_Widget*>(show_), static_cast<Fl_Widget*>(tile_),
                              static_cast<Fl_Widget*>(closeButton_)}) {
        if (installing_ == (widget->active() != 0)) setActive(widget, !installing_);
    }
}

void ModuleManagerDialog::setMessage(const std::string& text) {
    message_ = text;
    updateStatus();
}

void ModuleManagerDialog::updateStatus() {
    std::string text;
    if (refresh_) {
        size_t done = 0;
        const auto all = refresh_->status();
        for (const auto& status : all) {
            if (status.state != SourceRefresh::State::Waiting &&
                status.state != SourceRefresh::State::Working) {
                ++done;
            }
        }
        text = trn("Getting lists: {done} of {n} source done...",
                   "Getting lists: {done} of {n} sources done...",
                   static_cast<long long>(all.size()), {{"done", std::to_string(done)}});
    } else if (!message_.empty()) {
        text = message_;
    } else if (loader_ && loader_->shown < loader_->items.size()) {
        text = trn("Reading the lists of {n} source...", "Reading the lists of {n} sources...",
                   static_cast<long long>(loader_->items.size()));
    } else {
        size_t hidden = checked_.size();
        for (const size_t row : filtered_.rows) hidden -= checked_.count(listing_.modules[row].name);
        text = moduleCountText(filtered_.rows.size());
        if (!checked_.empty()) {
            text += ", " + trn("{n} checked", "{n} checked",
                               static_cast<long long>(checked_.size()));
        }
        if (hidden > 0) {
            text += " " + trn("({n} not in this list)", "({n} not in this list)",
                              static_cast<long long>(hidden));
        }
        if (checked_.empty() && filter_.show != ModuleShow::Updates) {
            const auto count = [this](ModuleStatus status) {
                return static_cast<long long>(std::count_if(
                    listing_.modules.begin(), listing_.modules.end(),
                    [status](const ListedModule& row) { return row.status() == status; }));
            };
            const long long updates = count(ModuleStatus::Update);
            const long long damaged = count(ModuleStatus::Damaged);
            if (updates > 0) {
                text += ". " + trn("{n} update available", "{n} updates available", updates);
            }
            if (damaged > 0) {
                text += ". " + trn("{n} installed module is damaged",
                                   "{n} installed modules are damaged", damaged);
            }
        }
    }
    if (!status_->label() || boxLabel(text) != status_->label()) {
        status_->copy_label(boxLabel(text).c_str());
        status_->copy_tooltip(text.c_str());
    }
}

void ModuleManagerDialog::saveSettings() {
    VerdadApp::ModuleManagerSettings settings = app_->moduleManagerSettings();
    if (settings.languageFilter == filter_.language) return;
    settings.languageFilter = filter_.language;
    app_->setModuleManagerSettings(settings);
    app_->savePreferences();
}

// The sources

bool ModuleManagerDialog::isShown(const std::string& source) const {
    const auto& settings = app_->moduleManagerSettings();
    return !settings.hasSelectedSources ||
           std::find(settings.selectedSources.begin(), settings.selectedSources.end(), source) !=
               settings.selectedSources.end();
}

void ModuleManagerDialog::setShown(const std::string& source, bool shown) {
    VerdadApp::ModuleManagerSettings settings = app_->moduleManagerSettings();
    settings.selectedSources.clear();
    for (const ModuleSource& each : sources_->sources()) {
        if (each.name == source ? shown : isShown(each.name)) {
            settings.selectedSources.push_back(each.name);
        }
    }
    settings.hasSelectedSources = settings.selectedSources.size() != sources_->sources().size();
    if (!settings.hasSelectedSources) settings.selectedSources.clear();
    app_->setModuleManagerSettings(settings);
    app_->savePreferences();
    if (loader_) rebuildListing();
}

void ModuleManagerDialog::sourceRenamed(const std::string& from, const std::string& to) {
    VerdadApp::ModuleManagerSettings settings = app_->moduleManagerSettings();
    std::replace(settings.selectedSources.begin(), settings.selectedSources.end(), from, to);
    app_->setModuleManagerSettings(settings);
    for (auto& entry : chosenSource_) {
        if (entry.second == from) entry.second = to;
    }
    app_->savePreferences();
}

void ModuleManagerDialog::sourcesChanged() {
    message_.clear();
    startLoading();
}

int ModuleManagerDialog::moduleCount(const std::string& source) const {
    if (!loader_) return -1;
    std::lock_guard<std::mutex> lock(loader_->mutex);
    for (const Loader::Item& item : loader_->items) {
        if (item.source == source) {
            return item.modules ? static_cast<int>(item.modules->size()) : -1;
        }
    }
    return -1;
}

std::vector<std::string> ModuleManagerDialog::shownRemoteSources() const {
    std::vector<std::string> names;
    for (const ModuleSource& source : sources_->sources()) {
        if (!source.local && isShown(source.name)) names.push_back(source.name);
    }
    return names;
}

bool ModuleManagerDialog::confirmNetwork() {
    if (!app_->moduleManagerSettings().showRemoteNetworkWarning) return true;
    bool dontShowAgain = false;
    const bool accepted = askWithText(
        tr("Using the Network"),
        tr("Remote module sources can be watched on the network.\n\nIf you live in a persecuted "
           "country and do not want to risk detection, do not use remote sources.\n\nContinue "
           "and use the network?"),
        tr("Cancel"), tr("Continue"), &dontShowAgain);
    if (dontShowAgain) {
        VerdadApp::ModuleManagerSettings settings = app_->moduleManagerSettings();
        settings.showRemoteNetworkWarning = false;
        app_->setModuleManagerSettings(settings);
        app_->savePreferences();
    }
    return accepted;
}

void ModuleManagerDialog::setupFirstSources() {
    const bool load = askWithText(
        tr("Module Sources"),
        tr("There are no module sources yet.\n\nVerdad can add the standard sources and get their "
           "lists of modules now, so you can choose modules right away.\n\nRemote sources can be "
           "watched on the network. If you live in a persecuted country and do not want to risk "
           "detection, use a folder with modules on this computer only."),
        tr("Not Now"), tr("Add Sources"), nullptr);
    if (!load) {
        setMessage(tr("There are no sources. Choose \"Sources...\" to add some."));
        return;
    }
    if (!updateStandardSources()) return;
    showDefaultSources();
    startRefresh(shownRemoteSources());
}

void ModuleManagerDialog::showDefaultSources() {
    VerdadApp::ModuleManagerSettings settings = app_->moduleManagerSettings();
    if (settings.hasSelectedSources) return;
    settings.hasSelectedSources = true;
    settings.selectedSources = defaultEnabledMasterRepoCaptions();
    for (const ModuleSource& source : sources_->sources()) {
        if (source.local) settings.selectedSources.push_back(source.name);
    }
    app_->setModuleManagerSettings(settings);
    app_->savePreferences();
}

bool ModuleManagerDialog::updateStandardSources() {
    const std::string problem = sources_->addStandardSources();
    if (!problem.empty()) {
        fl_alert("%s", problem.c_str());
        return false;
    }
    VerdadApp::ModuleManagerSettings settings = app_->moduleManagerSettings();
    if (showNewDefaultSources(settings.selectedSources, settings.knownDefaultSources)) {
        // Without a choice of the user all sources are shown anyway.
        if (!settings.hasSelectedSources) settings.selectedSources.clear();
        app_->setModuleManagerSettings(settings);
        app_->savePreferences();
    }
    return true;
}

void ModuleManagerDialog::refreshShown() {
    if (refresh_ || installing_) return;
    if (shownRemoteSources().empty()) {
        // Folders are read again at once, without a network.
        sourcesChanged();
        return;
    }
    if (confirmNetwork() && updateStandardSources()) startRefresh(shownRemoteSources());
}

void ModuleManagerDialog::refreshEverything() {
    if (refresh_ || installing_ || !confirmNetwork() || !updateStandardSources()) return;
    std::vector<std::string> names;
    for (const ModuleSource& source : sources_->sources()) {
        if (!source.local) names.push_back(source.name);
    }
    startRefresh(std::move(names));
}

void ModuleManagerDialog::refreshSources(std::vector<std::string> names) {
    if (refresh_ || installing_) return;
    names.erase(std::remove_if(names.begin(), names.end(),
                               [this](const std::string& name) {
                                   const ModuleSource* source = sources_->find(name);
                                   return !source || source->local || source->host.empty();
                               }),
                names.end());
    if (names.empty()) {
        // Folders are read again at once, without a network.
        sourcesChanged();
        return;
    }
    if (confirmNetwork()) startRefresh(std::move(names));
}

void ModuleManagerDialog::startRefresh(std::vector<std::string> names) {
    std::vector<std::string> insecure;
    for (const std::string& name : names) {
        if (sources_->find(name)->insecure()) insecure.push_back(name);
    }
    if (!insecure.empty()) {
        const bool others = insecure.size() < names.size();
        const int answer = fl_choice(
            tr("There is no encryption for the sources below, so others on the network can see and "
               "change what is sent:\n\n%s\nUse them anyway?"),
            tr("Cancel"), tr("Use"), others ? tr("Skip") : nullptr, nameList(insecure).c_str());
        if (answer == 0) return;
        if (answer == 2) {
            names.erase(std::remove_if(names.begin(), names.end(),
                                       [&](const std::string& name) {
                                           return std::find(insecure.begin(), insecure.end(),
                                                            name) != insecure.end();
                                       }),
                        names.end());
        }
    }
    if (names.empty()) return;
    // The longest lists first, so none of them is left for the end.
    std::stable_sort(names.begin(), names.end(), [this](const auto& a, const auto& b) {
        return moduleCount(a) > moduleCount(b);
    });

    message_.clear();
    refresh_ = std::make_unique<SourceRefresh>(sources_->folder(), sources_->timeoutMillis());
    for (const std::string& name : names) refresh_->add(name);
    refresh_->start();
    updateButtons();
    updateStatus();
    Fl::remove_timeout(onTimer, this);
    Fl::add_timeout(0.0, onTimer, this);
    if (onSourcesUpdate) onSourcesUpdate();
}

void ModuleManagerDialog::stopRefresh() {
    if (!refresh_) return;
    refresh_->cancel();
    updateButtons();
    if (onSourcesUpdate) onSourcesUpdate();
}

SourceRefresh::Status ModuleManagerDialog::refreshStatus(const std::string& source) const {
    const auto found = refreshed_.find(source);
    return found == refreshed_.end() ? SourceRefresh::Status{} : found->second;
}

void ModuleManagerDialog::checkRefresh() {
    if (!refresh_) return;
    const bool finished = refresh_->finished();
    for (const SourceRefresh::Status& status : refresh_->status()) {
        refreshed_[status.source] = status;
    }
    if (finished) finishRefresh();
    else updateStatus();
    if (onSourcesUpdate) onSourcesUpdate();
}

void ModuleManagerDialog::finishRefresh() {
    std::vector<SourceRefresh::Status> failed;
    size_t done = 0;
    for (const SourceRefresh::Status& status : refresh_->status()) {
        if (status.state == SourceRefresh::State::Done) ++done;
        if (status.state == SourceRefresh::State::Failed) failed.push_back(status);
    }
    const bool cancelled = refresh_->cancelled();
    refresh_.reset();

    std::string text;
    if (done > 0) {
        text = trn("The lists of {n} source are up to date.",
                   "The lists of {n} sources are up to date.", static_cast<long long>(done));
    }
    if (cancelled) {
        text += text.empty() ? tr("Stopped.")
                             : std::string(" ") + tr("The others were stopped.");
    }
    if (!failed.empty()) text += (text.empty() ? "" : " ") + failedText(failed.size());
    message_ = text;
    startLoading();
    updateButtons();
    updateStatus();
    if (failed.empty()) return;

    if (onSourcesUpdate) onSourcesUpdate();
    if (failed.size() == 1) {
        fl_alert("%s", failed.front().details.c_str());
        return;
    }
    std::vector<std::string> lines;
    for (const auto& status : failed) lines.push_back(status.source + ": " + status.problem);
    fl_alert(tr("The lists of these sources could not be updated:\n\n%s\nTheir old lists are "
                "kept."),
             nameList(lines).c_str());
}

// Installing and removing

void ModuleManagerDialog::modulesChanged() {
    app_->swordManager().initialize();
    if (app_->mainWindow()) app_->mainWindow()->refresh();
    app_->refreshSearchIndexCatalog(false);
    readInstalled();
    rebuildListing();
}

void ModuleManagerDialog::installTargets() {
    if (installing_ || refresh_) return;
    // Copies, as the list is made anew afterwards.
    struct Wanted {
        std::string name;
        std::string type;
        ModuleSource source;
    };
    std::vector<Wanted> wanted;
    std::vector<std::string> lines;
    size_t older = 0;
    size_t locked = 0;
    bool insecure = false;
    bool remote = false;
    long long bytes = 0;
    for (const ListedModule* module : targets()) {
        if (module->offers.empty()) continue;
        const ModuleOffer& offer = module->offers[module->chosen];
        const ModuleSource* source = sources_->find(offer.source);
        if (!source || (!source->local && !sources_->remote(source->name))) continue;
        wanted.push_back({module->name, offer.module->type, *source});
        lines.push_back(module->name + " – " + offer.module->description + " [" + offer.source +
                        "]");
        if (module->status() == ModuleStatus::InstalledIsNewer) ++older;
        if (offer.module->locked) ++locked;
        insecure = insecure || source->insecure();
        remote = remote || !source->local;
        bytes += offer.module->installSize;
    }
    if (wanted.empty()) return;

    const long long count = static_cast<long long>(wanted.size());
    std::string question =
        (bytes > 0 ? trn("Install {n} module ({size})?", "Install {n} modules ({size})?", count,
                         {{"size", sizeText(bytes)}})
                   : trn("Install {n} module?", "Install {n} modules?", count)) +
        "\n\n" + nameList(lines);
    if (older > 0) {
        question += "\n" +
                    trn("{n} module will be replaced by an older version than the one that is "
                        "installed.",
                        "{n} modules will be replaced by an older version than the one that is "
                        "installed.",
                        static_cast<long long>(older)) +
                    "\n";
    }
    if (locked > 0) {
        question += "\n" +
                    trn("{n} module needs a key from the publisher to be read.",
                        "{n} modules need a key from the publisher to be read.",
                        static_cast<long long>(locked)) +
                    "\n";
    }
    if (insecure) {
        question += std::string("\n") +
                    tr("Some of them come from a source without encryption (HTTP or FTP).") + "\n";
    }
    // The middle button is the one for Enter. It may be easy to check all
    // modules of all sources, but to install them has to be meant.
    constexpr size_t kMany = 30;
    const bool many = wanted.size() > kMany;
    const int answer = fl_choice_n("%s", many ? tr("Install All") : tr("Cancel"),
                                   many ? tr("Cancel") : tr("Install"), nullptr, question.c_str());
    if (answer != (many ? 0 : 1)) return;
    if (remote && !confirmNetwork()) return;

    // The modules are replaced while the indexer would read them.
    const SearchIndexer::ScopedSuspend indexing =
        app_->searchIndexer() ? app_->searchIndexer()->suspendBackgroundIndexing()
                              : SearchIndexer::ScopedSuspend();
    const std::string root = defaultUserSwordDataPath();
    sword::SWMgr destination(root.c_str(), true, new sword::MarkupFilterMgr(sword::FMT_XHTML),
                             false, false);
    InstallReporter reporter(*this);
    VerdadInstallMgr& manager = sources_->manager();
    ModuleInstaller installer(manager, destination,
                              fs::path(sources_->folder()) / "verdad-install");
    installer.stopped = [this] { return stopInstalling_; };
    sources_->setStatusReporter(&reporter);
    installing_ = true;
    stopInstalling_ = false;
    updateButtons();

    std::vector<const Wanted*> done;
    std::vector<std::string> problems;
    std::vector<std::string> briefProblems;
    for (size_t i = 0; i < wanted.size() && !stopInstalling_; ++i) {
        const Wanted& module = wanted[i];
        reporter.what =
            wanted.size() > 1
                ? tr("Installing {module} ({number} of {all})...",
                     {{"module", module.name},
                      {"number", std::to_string(i + 1)},
                      {"all", std::to_string(wanted.size())}})
                : tr("Installing {module}...", {{"module", module.name}});
        reporter.show(-1);
        manager.resetLastTransferState();
        const int result =
            module.source.local
                ? installer.installFromFolder(module.source.folder, module.name)
                : installer.installFromSource(*sources_->remote(module.source.name),
                                              module.source.folder, module.name);
        if (result == 0) {
            done.push_back(&module);
            checked_.erase(module.name);
        } else if (!stopInstalling_) {
            problems.push_back(
                describeInstallFailure(module.name, module.source.name, result, manager));
            briefProblems.push_back(tr("{module} from {source}: {problem}",
                                       {{"module", module.name},
                                        {"source", module.source.name},
                                        {"problem", installFailureBrief(result, manager)}}));
        }
    }
    sources_->setStatusReporter(nullptr);
    installing_ = false;
    updateButtons();
    list_->take_focus();

    std::string text = trn("Installed {n} module.", "Installed {n} modules.",
                           static_cast<long long>(done.size()));
    if (stopInstalling_) text += std::string(" ") + tr("The rest was stopped.");
    if (!problems.empty()) text += " " + failedText(problems.size());
    setMessage(text);
    if (!done.empty()) {
        modulesChanged();
        if (app_->searchIndexer()) {
            for (const Wanted* module : done) {
                if (isSearchableResourceTypeToken(
                        searchResourceTypeTokenForModuleType(module->type))) {
                    app_->searchIndexer()->queueModuleIndex(module->name, true);
                }
            }
        }
    }
    updateButtons();
    if (problems.size() == 1) {
        fl_alert("%s", problems.front().c_str());
    } else if (!problems.empty()) {
        fl_alert(tr("%s could not be installed:\n\n%s\nInstalled modules are as they were before."),
                 moduleCountText(problems.size()).c_str(), nameList(briefProblems).c_str());
    }
}

void ModuleManagerDialog::uninstallTargets() {
    if (installing_ || refresh_) return;
    std::vector<std::string> names;
    std::vector<std::string> lines;
    for (const ListedModule* module : targets()) {
        if (!module->removable) continue;
        names.push_back(module->name);
        lines.push_back(module->name + " – " + module->installed->description);
    }
    if (names.empty()) return;
    const std::string question =
        trn("Uninstall {n} module?\n\n{list}\nIts files are deleted from this computer.",
            "Uninstall {n} modules?\n\n{list}\nTheir files are deleted from this computer.",
            static_cast<long long>(names.size()), {{"list", nameList(lines)}});
    if (fl_choice("%s", tr("Cancel"), tr("Uninstall"), nullptr, question.c_str()) != 1) return;

    const SearchIndexer::ScopedSuspend indexing =
        app_->searchIndexer() ? app_->searchIndexer()->suspendBackgroundIndexing()
                              : SearchIndexer::ScopedSuspend();
    const std::string root = defaultUserSwordDataPath();
    sword::SWMgr destination(root.c_str(), true, new sword::MarkupFilterMgr(sword::FMT_XHTML),
                             false, false);
    std::vector<std::string> failed;
    for (const std::string& name : names) {
        setMessage(tr("Uninstalling {module}...", {{"module", name}}));
        Fl::flush();
        if (sources_->manager().removeModule(&destination, name.c_str()) == 0) {
            checked_.erase(name);
        } else {
            failed.push_back(name);
        }
    }
    setMessage(trn("Uninstalled {n} module.", "Uninstalled {n} modules.",
                   static_cast<long long>(names.size() - failed.size())) +
               (failed.empty() ? "" : " " + failedText(failed.size())));
    if (failed.size() < names.size()) modulesChanged();
    updateButtons();
    if (!failed.empty()) {
        fl_alert(tr("These modules could not be removed:\n\n%s"), nameList(failed).c_str());
    }
}

} // namespace verdad
