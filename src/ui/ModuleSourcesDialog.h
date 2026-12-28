#ifndef VERDAD_MODULE_SOURCES_DIALOG_H
#define VERDAD_MODULE_SOURCES_DIALOG_H

#include <FL/Fl_Double_Window.H>

#include <string>

class Fl_Box;
class Fl_Button;

namespace verdad {

class ListTable;
class ModuleManagerDialog;
struct ModuleSource;

/// The places that modules come from: which are shown in the module manager,
/// how current their lists are, and adding or removing them.
class ModuleSourcesDialog : public Fl_Double_Window {
public:
    explicit ModuleSourcesDialog(ModuleManagerDialog& manager);
    ~ModuleSourcesDialog() override;

    /// Shows the window until it is closed.
    void openModal();

    void resize(int X, int Y, int W, int H) override;

private:
    void layout();
    void update();
    void select(const std::string& name);
    const ModuleSource* rowSource(int row) const;
    std::string cellText(int row, int column) const;
    std::string stateText(const ModuleSource& source) const;

    void addRemote();
    void addLocal();
    void edit();
    void remove();
    void refreshAll();
    void chooseTimeout();

    ModuleManagerDialog& manager_;
    std::string selected_;

    Fl_Button* addRemoteButton_ = nullptr;
    Fl_Button* addLocalButton_ = nullptr;
    Fl_Button* editButton_ = nullptr;
    Fl_Button* removeButton_ = nullptr;
    Fl_Button* refreshButton_ = nullptr;
    Fl_Button* timeoutButton_ = nullptr;
    ListTable* list_ = nullptr;
    Fl_Box* hint_ = nullptr;
    Fl_Button* closeButton_ = nullptr;
};

} // namespace verdad

#endif // VERDAD_MODULE_SOURCES_DIALOG_H
