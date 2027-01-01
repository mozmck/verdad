#include "ui/ModuleSourcesDialog.h"

#include "app/VerdadApp.h"
#include "app/Translations.h"
#include "ui/FileDialogs.h"
#include "ui/LabelFit.h"
#include "ui/ListTable.h"
#include "ui/ModuleManagerDialog.h"
#include "ui/TextInput.h"
#include "ui/UiFontUtils.h"
#include "ui/WindowSizeKeeper.h"

#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Return_Button.H>
#include <FL/fl_ask.H>
#include <FL/fl_draw.H>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <functional>
#include <system_error>
#include <utility>

namespace verdad {
namespace {

namespace fs = std::filesystem;

constexpr int kMargin = 10;
constexpr int kRowH = 28;
constexpr int kGap = 8;
constexpr long kLeastSeconds = 10;
constexpr long kMostSeconds = 900;
constexpr long kDefaultSeconds = 180;

enum Column { Show, Name, Address, Modules, State, Refresh };

/// The day a folder was changed, or empty if there is none.
std::string dayOf(const fs::path& folder) {
    std::error_code problem;
    const auto changed = fs::last_write_time(folder, problem);
    if (problem) return "";
    const auto age = fs::file_time_type::clock::now() - changed;
    const std::time_t time = std::chrono::system_clock::to_time_t(
        std::chrono::system_clock::now() -
        std::chrono::duration_cast<std::chrono::system_clock::duration>(age));
    const std::tm* local = std::localtime(&time);
    if (!local) return "";
    static constexpr const char* kMonths[] = {
        trLater("Jan"), trLater("Feb"), trLater("Mar"), trLater("Apr"),
        trLater("May"), trLater("Jun"), trLater("Jul"), trLater("Aug"),
        trLater("Sep"), trLater("Oct"), trLater("Nov"), trLater("Dec")};
    return std::to_string(local->tm_mday) + " " + tr(kMonths[local->tm_mon]) + " " +
           std::to_string(local->tm_year + 1900);
}

/// Asks for the name and address of a source. `accept` gets them, and returns
/// what is wrong with them; the window stays open until that is empty.
void askForSource(const char* title, const std::string& name, const std::string& address,
                  bool local,
                  const std::function<std::string(const std::string& name,
                                                  const std::string& address)>& accept) {
    constexpr int kW = 620;
    constexpr int kLabelW = 80;
    struct State {
        Fl_Input* name;
        Fl_Input* address;
        Fl_Box* problem;
        const std::function<std::string(const std::string&, const std::string&)>& accept;
    };
    Fl_Double_Window dialog(kW, 200, title);
    int Y = 16;
    const int fieldX = 16 + kLabelW;
    const auto label = [&](const char* text) {
        auto* box = new Fl_Box(16, Y, kLabelW, kRowH, text);
        box->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
    };
    label(tr("Name:"));
    auto* nameInput = new TextInput(fieldX, Y, kW - 16 - fieldX, kRowH);
    nameInput->value(name.c_str());
    Y += kRowH + kGap;
    label(local ? tr("Folder:") : tr("Address:"));
    const int chooseW = local ? 90 : 0;
    auto* addressInput =
        new Fl_Input(fieldX, Y, kW - 16 - fieldX - (local ? chooseW + kGap : 0), kRowH);
    addressInput->value(address.c_str());
    if (local) {
        auto* choose = new Fl_Button(kW - 16 - chooseW, Y, chooseW, kRowH, tr("Choose..."));
        choose->callback(
            [](Fl_Widget*, void* data) {
                auto* input = static_cast<Fl_Input*>(data);
                const std::string folder =
                    file_dialogs::chooseFolder(tr("Choose a Folder with Modules"), input->value());
                if (!folder.empty()) input->value(folder.c_str());
            },
            addressInput);
    }
    Y += kRowH + kGap;
    auto* hint = new Fl_Box(fieldX, Y, kW - 16 - fieldX, 44,
                            local ? tr("The folder that has the folders mods.d and modules in it.")
                                  : tr("The folder on the server that has mods.d.tar.gz or "
                                       "mods.d in it, such as "
                                       "https://crosswire.org/ftpmirror/pub/sword/raw"));
    hint->align(FL_ALIGN_LEFT | FL_ALIGN_TOP | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);

    State state{nameInput, addressInput, hint, accept};
    auto* cancel =
        new Fl_Button(kW - 16 - 2 * 100 - kGap, 200 - 16 - kRowH, 100, kRowH, tr("Cancel"));
    cancel->callback([](Fl_Widget* widget, void*) { widget->window()->hide(); });
    auto* ok = new Fl_Return_Button(kW - 16 - 100, 200 - 16 - kRowH, 100, kRowH, tr("OK"));
    ok->callback(
        [](Fl_Widget* widget, void* data) {
            const State& state = *static_cast<State*>(data);
            const std::string problem = state.accept(state.name->value(), state.address->value());
            if (problem.empty()) {
                widget->window()->hide();
            } else {
                fl_alert("%s", problem.c_str());
            }
        },
        &state);
    dialog.end();
    ui_font::applyCurrentAppUiFont(&dialog);
    fitButtons(dialog);
    dialog.set_modal();
    dialog.show();
    nameInput->take_focus();
    while (dialog.shown()) Fl::wait();
}

} // namespace

ModuleSourcesDialog::ModuleSourcesDialog(ModuleManagerDialog& manager)
    : Fl_Double_Window(960, 480, tr("Module Sources"))
    , manager_(manager) {
    const auto button = [this](const char* text, const char* tip, Fl_Callback* callback) {
        auto* made = new Fl_Button(0, 0, 10, kRowH, text);
        made->tooltip(tip);
        made->callback(callback, this);
        return made;
    };
    addRemoteButton_ = button(tr("Add Online..."), tr("Add a server that has modules."),
                              [](Fl_Widget*, void* data) {
                                  static_cast<ModuleSourcesDialog*>(data)->addRemote();
                              });
    addLocalButton_ = button(tr("Add Folder..."), tr("Add a folder with modules on this computer."),
                             [](Fl_Widget*, void* data) {
                                 static_cast<ModuleSourcesDialog*>(data)->addLocal();
                             });
    editButton_ = button(tr("Edit..."), tr("Change the name or address of the selected source."),
                         [](Fl_Widget*, void* data) {
                             static_cast<ModuleSourcesDialog*>(data)->edit();
                         });
    removeButton_ = button(tr("Remove"), tr("Remove the selected source. Installed modules stay."),
                           [](Fl_Widget*, void* data) {
                               static_cast<ModuleSourcesDialog*>(data)->remove();
                           });
    timeoutButton_ = button(tr("Timeout..."), tr("How long to wait for a server that doesn't "
                                                 "answer."),
                            [](Fl_Widget*, void* data) {
                                static_cast<ModuleSourcesDialog*>(data)->chooseTimeout();
                            });
    refreshButton_ = button(tr("Refresh All"),
                            tr("Add the standard sources that are missing, and get the newest "
                               "lists of modules from all servers."),
                            [](Fl_Widget*, void* data) {
                                static_cast<ModuleSourcesDialog*>(data)->refreshAll();
                            });

    list_ = new ListTable(0, 0, 900, 300);
    std::vector<ListTable::Column> columns(6);
    columns[Show].title = tr("Show");
    columns[Show].kind = ListTable::Column::Kind::Check;
    columns[Show].width = 54;
    columns[Name].title = tr("Name");
    columns[Name].width = 205;
    columns[Address].title = tr("Address");
    columns[Address].width = 180;
    columns[Address].stretch = true;
    columns[Modules].title = tr("Modules");
    columns[Modules].width = 76;
    columns[Modules].align = FL_ALIGN_RIGHT;
    columns[State].title = tr("List Updated");
    columns[State].width = 160;
    columns[Refresh].kind = ListTable::Column::Kind::Button;
    columns[Refresh].width = 88;
    list_->setColumns(columns);
    list_->cellText = [this](int row, int column) { return cellText(row, column); };
    list_->isChecked = [this](int row) {
        const ModuleSource* source = rowSource(row);
        return source && manager_.isShown(source->name);
    };
    list_->onCheck = [this](int row) {
        const ModuleSource* source = rowSource(row);
        if (source) manager_.setShown(source->name, !manager_.isShown(source->name));
    };
    list_->isButtonActive = [this](int, int) { return !manager_.refreshing(); };
    list_->onButton = [this](int row, int) {
        const ModuleSource* source = rowSource(row);
        if (source) manager_.refreshSources({source->name});
    };
    list_->cellColor = [this](int row, int column) -> Fl_Color {
        const ModuleSource* source = rowSource(row);
        const bool failed = source && column == State &&
                            manager_.refreshStatus(source->name).state ==
                                SourceRefresh::State::Failed;
        return failed ? FL_RED : FL_FOREGROUND_COLOR;
    };
    list_->cellTip = [this](int row, int column) {
        const ModuleSource* source = rowSource(row);
        if (!source || column != State) return std::string();
        const SourceRefresh::Status status = manager_.refreshStatus(source->name);
        return status.state == SourceRefresh::State::Failed ? status.details : std::string();
    };
    list_->onSelect = [this](int row) {
        const ModuleSource* source = rowSource(row);
        selected_ = source ? source->name : "";
        update();
    };
    list_->onOpen = [this](int) { edit(); };
    list_->setEmptyText(tr("There are no sources yet.\n\"Refresh All\" adds the standard ones."));

    hint_ = new Fl_Box(0, 0, 10, kRowH, tr("Only the modules of checked sources are shown."));
    hint_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_CLIP);
    closeButton_ = button(tr("Close"), nullptr,
                          [](Fl_Widget* widget, void*) { widget->window()->hide(); });
    end();

    size_range(760, 300);
    ui_font::applyCurrentAppUiFont(this);
    layout();
    new WindowSizeKeeper(*this, *manager_.app(), "module_sources");
    manager_.onSourcesUpdate = [this] { update(); };
}

ModuleSourcesDialog::~ModuleSourcesDialog() {
    manager_.onSourcesUpdate = nullptr;
}

void ModuleSourcesDialog::openModal() {
    update();
    set_modal();
    show();
    list_->take_focus();
    while (shown()) Fl::wait();
}

void ModuleSourcesDialog::resize(int X, int Y, int W, int H) {
    Fl_Double_Window::resize(X, Y, W, H);
    if (closeButton_) layout();
}

void ModuleSourcesDialog::layout() {
    const auto widthOf = [](const Fl_Widget* widget) {
        int width = 0;
        int height = 0;
        fl_font(widget->labelfont(), widget->labelsize());
        fl_measure(widget->label(), width, height);
        return width + 24;
    };
    int X = kMargin;
    for (Fl_Button* each : {addRemoteButton_, addLocalButton_, editButton_, removeButton_}) {
        each->resize(X, kMargin, widthOf(each), kRowH);
        X += each->w() + kGap;
    }
    const int refreshW = fittingWidth(*refreshButton_, 110);
    refreshButton_->resize(w() - kMargin - refreshW, kMargin, refreshW, kRowH);
    const int timeoutW = widthOf(timeoutButton_);
    timeoutButton_->resize(refreshButton_->x() - kGap - timeoutW, kMargin, timeoutW, kRowH);

    const int bottom = h() - kMargin - kRowH;
    list_->resize(kMargin, kMargin + kRowH + kGap, w() - 2 * kMargin,
                  bottom - 2 * kGap - kMargin - kRowH);
    const int closeW = fittingWidth(*closeButton_, 80);
    hint_->resize(kMargin, bottom, w() - 2 * kMargin - closeW - kGap, kRowH);
    closeButton_->resize(w() - kMargin - closeW, bottom, closeW, kRowH);
    redraw();
}

const ModuleSource* ModuleSourcesDialog::rowSource(int row) const {
    const auto& all = manager_.sources().sources();
    return row >= 0 && row < static_cast<int>(all.size()) ? &all[static_cast<size_t>(row)]
                                                          : nullptr;
}

std::string ModuleSourcesDialog::stateText(const ModuleSource& source) const {
    const SourceRefresh::Status status = manager_.refreshStatus(source.name);
    if (manager_.refreshing()) {
        if (status.state == SourceRefresh::State::Working) {
            return status.percent < 0
                       ? tr("Connecting...")
                       : tr("Getting it ({percent}%)",
                            {{"percent", std::to_string(status.percent)}});
        }
        if (status.state == SourceRefresh::State::Waiting && !status.source.empty()) {
            return tr("Waiting");
        }
    }
    if (status.state == SourceRefresh::State::Failed) {
        return tr("Failed: {problem}", {{"problem", status.problem}});
    }
    std::error_code problem;
    if (source.local) {
        return fs::is_directory(source.folder, problem) ? tr("Folder") : tr("Folder not found");
    }
    const std::string day = dayOf(source.folder / "mods.d");
    return day.empty() ? tr("Never") : day;
}

std::string ModuleSourcesDialog::cellText(int row, int column) const {
    const ModuleSource* source = rowSource(row);
    if (!source) return "";
    switch (column) {
    case Name: return source->name;
    case Address: return source->address();
    case Modules: {
        const int count = manager_.moduleCount(source->name);
        return count < 0 ? "..." : std::to_string(count);
    }
    case State: return stateText(*source);
    case Refresh: return tr("Refresh");
    default: return "";
    }
}

void ModuleSourcesDialog::update() {
    const auto& all = manager_.sources().sources();
    list_->setRowCount(static_cast<int>(all.size()));
    int row = -1;
    for (size_t i = 0; i < all.size(); ++i) {
        if (all[i].name == selected_) row = static_cast<int>(i);
    }
    if (row != list_->selected()) list_->select(row);

    const bool busy = manager_.refreshing();
    for (Fl_Widget* each : {addRemoteButton_, addLocalButton_, timeoutButton_}) {
        if (busy) each->deactivate();
        else each->activate();
    }
    for (Fl_Widget* each : {editButton_, removeButton_}) {
        if (busy || row < 0) each->deactivate();
        else each->activate();
    }
    const char* label = busy ? tr("Stop") : tr("Refresh All");
    if (std::string(refreshButton_->label()) != label) refreshButton_->label(label);
}

void ModuleSourcesDialog::select(const std::string& name) {
    selected_ = name;
    update();
}

void ModuleSourcesDialog::addRemote() {
    std::string added;
    askForSource(tr("Add Online Source"), "", "", false,
                 [&](const std::string& name, const std::string& address) {
                     const std::string problem = manager_.sources().addRemote(name, address);
                     if (problem.empty()) {
                         // The name as it was stored, without blanks around it.
                         const size_t start = name.find_first_not_of(" \t");
                         added = name.substr(start, name.find_last_not_of(" \t") - start + 1);
                     }
                     return problem;
                 });
    if (added.empty()) return;
    manager_.setShown(added, true);
    manager_.sourcesChanged();
    select(added);
    manager_.refreshSources({added});
}

void ModuleSourcesDialog::addLocal() {
    const std::string chosen = file_dialogs::chooseFolder(tr("Choose a Folder with Modules"));
    if (chosen.empty()) return;
    const fs::path folder = findModuleFolder(fs::u8path(chosen));
    if (folder.empty() &&
        fl_choice(tr("There are no modules in this folder:\n%s\n\nA folder with modules has the "
                     "folders mods.d and modules in it. Add it anyway?"),
                  tr("Cancel"), tr("Add Anyway"), nullptr, chosen.c_str()) != 1) {
        return;
    }
    std::string added;
    const std::string problem =
        manager_.sources().addLocal(folder.empty() ? chosen : folder.u8string(), added);
    if (!problem.empty()) {
        fl_alert("%s", problem.c_str());
        return;
    }
    manager_.setShown(added, true);
    manager_.sourcesChanged();
    select(added);
}

void ModuleSourcesDialog::edit() {
    const ModuleSource* source = rowSource(list_->selected());
    if (!source || manager_.refreshing()) return;
    const std::string before = source->name;
    std::string after = before;
    bool changed = false;
    askForSource(tr("Edit Source"), source->name, source->address(), source->local,
                 [&](const std::string& name, const std::string& address) {
                     const std::string problem = manager_.sources().change(before, name, address);
                     if (problem.empty()) {
                         const size_t start = name.find_first_not_of(" \t");
                         after = name.substr(start, name.find_last_not_of(" \t") - start + 1);
                         changed = true;
                     }
                     return problem;
                 });
    if (!changed) return;
    if (after != before) manager_.sourceRenamed(before, after);
    manager_.sourcesChanged();
    select(after);
}

void ModuleSourcesDialog::remove() {
    const ModuleSource* source = rowSource(list_->selected());
    if (!source || manager_.refreshing()) return;
    if (fl_choice(tr("Remove the source \"%s\"?\n\nModules that were installed from it stay."),
                  tr("Cancel"), tr("Remove"), nullptr, source->name.c_str()) != 1) {
        return;
    }
    manager_.sources().remove(source->name);
    manager_.sourcesChanged();
    select("");
}

void ModuleSourcesDialog::refreshAll() {
    if (manager_.refreshing()) manager_.stopRefresh();
    else manager_.refreshEverything();
}

void ModuleSourcesDialog::chooseTimeout() {
    const std::string now = std::to_string(manager_.sources().timeoutMillis() / 1000);
    const char* typed = fl_input(tr("How many seconds to wait for a server, from %ld to %ld.\n"
                                    "Leave it empty for the usual %ld seconds."),
                                 now.c_str(), kLeastSeconds, kMostSeconds, kDefaultSeconds);
    if (!typed) return;
    std::string text = typed;
    text.erase(std::remove(text.begin(), text.end(), ' '), text.end());
    char* end = nullptr;
    const long seconds = text.empty() ? kDefaultSeconds : std::strtol(text.c_str(), &end, 10);
    if (seconds < kLeastSeconds || seconds > kMostSeconds || (end && *end)) {
        fl_alert(tr("Enter a number from %ld to %ld."), kLeastSeconds, kMostSeconds);
        return;
    }
    VerdadApp& app = *manager_.app();
    VerdadApp::ModuleManagerSettings settings = app.moduleManagerSettings();
    settings.installTimeoutMillis = text.empty() ? 0 : static_cast<int>(seconds * 1000);
    app.setModuleManagerSettings(settings);
    app.savePreferences();
    manager_.sources().setTimeoutMillis(seconds * 1000);
}

} // namespace verdad
