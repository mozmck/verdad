#ifndef VERDAD_MODULE_MANAGER_DIALOG_H
#define VERDAD_MODULE_MANAGER_DIALOG_H

#include "sword/ModuleListing.h"
#include "sword/ModuleSourceList.h"
#include "sword/SourceRefresh.h"

#include <FL/Fl_Double_Window.H>

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

class Fl_Box;
class Fl_Button;
class Fl_Tile;

namespace verdad {

class FilterInput;
class FilterableChoiceWidget;
class ListTable;
class VerdadApp;
class WrappingChoice;

/// Finds, installs and removes SWORD modules.
///
/// The module lists of all sources are read by threads when the window opens,
/// so it can be used at once. Lists are fetched from the sources by threads as
/// well (SourceRefresh). Only installing works in the user interface thread:
/// SWORD has to be left alone by all others then.
class ModuleManagerDialog : public Fl_Double_Window {
public:
    explicit ModuleManagerDialog(VerdadApp* app);
    ~ModuleManagerDialog() override;

    /// Shows the window until it is closed.
    void openModal();

    // For the window with the sources.

    ModuleSourceList& sources() { return *sources_; }
    VerdadApp* app() const { return app_; }
    bool isShown(const std::string& source) const;
    void setShown(const std::string& source, bool shown);
    /// Call when sources were added, changed or removed.
    void sourcesChanged();
    void sourceRenamed(const std::string& from, const std::string& to);

    /// The number of modules, or -1 while the list isn't read yet.
    int moduleCount(const std::string& source) const;

    bool refreshing() const { return refresh_ != nullptr; }
    /// Fetches the lists of these sources, after asking what must be asked.
    void refreshSources(std::vector<std::string> names);
    /// Brings the sources themselves up to date first, because their addresses
    /// can change, then fetches the lists of those that are shown.
    void refreshShown();
    /// The same for all sources.
    void refreshEverything();
    void stopRefresh();
    /// How it went, or goes, for a source since the window was opened.
    SourceRefresh::Status refreshStatus(const std::string& source) const;

    /// Called when something about the sources has changed.
    std::function<void()> onSourcesUpdate;

    int handle(int event) override;
    void resize(int X, int Y, int W, int H) override;

private:
    class Details;
    class InstallReporter;
    struct Loader;

    void buildUi();
    void layout();
    void applyFonts();

    void readInstalled();
    void startLoading();
    void checkLoading();
    void rebuildListing();
    void updateLanguages();
    void updateList();
    /// The same after another search, filter or order was chosen.
    void showFromTop();
    void updateKinds();
    void updateDetails();
    void updateButtons();
    void updateStatus();
    void setMessage(const std::string& text);
    void setColumns();
    void changeSort(int column);
    void chooseOffer(size_t offer);
    void saveSettings();
    void setupFirstSources();
    void showDefaultSources();

    std::string cellText(int row, int column) const;
    const ListedModule* rowModule(int row) const;
    const ListedModule* selectedModule() const;
    /// The checked modules, or the selected one if none is checked.
    std::vector<const ListedModule*> targets() const;
    std::vector<std::string> shownRemoteSources() const;
    std::string emptyText() const;

    bool confirmNetwork();
    /// False when that failed, after telling why.
    bool updateStandardSources();
    void startRefresh(std::vector<std::string> names);
    void checkRefresh();
    void finishRefresh();
    void installTargets();
    void uninstallTargets();
    void modulesChanged();
    void requestClose();

    static void onTimer(void* data);

    VerdadApp* app_;
    std::unique_ptr<ModuleSourceList> sources_;
    std::unique_ptr<Loader> loader_;
    std::unique_ptr<SourceRefresh> refresh_;
    std::map<std::string, SourceRefresh::Status> refreshed_;

    InstalledModules installed_;
    ModuleListing listing_;
    FilteredModules filtered_;
    ModuleFilter filter_;
    ModuleSort sort_ = ModuleSort::Best;
    bool sortDescending_ = false;
    std::vector<ModuleSort> columnSorts_;  ///< What each column sorts by.

    // Kept by name, as the lists are made anew when a source is read.
    std::set<std::string> checked_;
    std::map<std::string, std::string> chosenSource_;
    std::string selected_;
    std::string message_;  ///< What was done last; shown until something changes.

    std::vector<std::string> languageLabels_;
    std::map<std::string, std::string> languageCodes_;  ///< By label.

    bool installing_ = false;
    bool stopInstalling_ = false;

    Fl_Box* searchLabel_ = nullptr;
    FilterInput* search_ = nullptr;
    Fl_Box* languageLabel_ = nullptr;
    FilterableChoiceWidget* language_ = nullptr;
    Fl_Box* showLabel_ = nullptr;
    WrappingChoice* show_ = nullptr;
    Fl_Button* sourcesButton_ = nullptr;
    Fl_Button* refreshButton_ = nullptr;
    Fl_Box* notice_ = nullptr;
    Fl_Tile* tile_ = nullptr;
    ListTable* kinds_ = nullptr;
    ListTable* list_ = nullptr;
    Details* details_ = nullptr;
    Fl_Box* status_ = nullptr;
    Fl_Button* installButton_ = nullptr;
    Fl_Button* uninstallButton_ = nullptr;
    Fl_Button* closeButton_ = nullptr;
};

} // namespace verdad

#endif // VERDAD_MODULE_MANAGER_DIALOG_H
