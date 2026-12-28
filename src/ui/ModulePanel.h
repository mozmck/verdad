#ifndef VERDAD_MODULE_PANEL_H
#define VERDAD_MODULE_PANEL_H

#include <FL/Fl_Group.H>
#include <FL/Fl_Tree.H>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace verdad {

class FilterInput;
class VerdadApp;
struct ModuleInfo;

/// Panel showing available SWORD modules organized by type
class ModulePanel : public Fl_Group {
public:
    ModulePanel(VerdadApp* app, int X, int Y, int W, int H);
    ~ModulePanel() override;

    /// Refresh the module tree
    void refresh();

private:
    VerdadApp* app_;
    FilterInput* filter_;
    Fl_Tree* tree_;
    /// The installed modules by group, in the order of the tree.
    std::vector<std::pair<std::string, std::vector<ModuleInfo>>> groups_;
    std::unordered_map<const Fl_Tree_Item*, std::string> itemModuleNames_;

    void readModules();
    /// Fills the tree with the modules that have all words of the filter.
    void populateTree();
    Fl_Tree_Item* firstModule() const;

    // Callbacks
    static void onTreeSelect(Fl_Widget* w, void* data);
    static void onTreeDoubleClick(Fl_Widget* w, void* data);
};

} // namespace verdad

#endif // VERDAD_MODULE_PANEL_H
