#ifndef VERDAD_APPROVED_BIBLE_H
#define VERDAD_APPROVED_BIBLE_H

#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace verdad {

/// The Bible module with the approved verses of a translation project. It is an
/// ordinary module in the user's SWORD folder, so other programs can read it
/// too. Each computer makes it from the project, and can always make it again.
class ApprovedBible {
public:
    struct Project {
        std::string id;
        std::string title;
        std::string language;  // short code, such as "gn"
        std::string name;      // short name of the module, such as "GuaraniNT"
    };

    struct Changes {
        bool modules = false;  // a module was added, renamed or removed
        std::vector<std::string> removed;  // names that aren't in use any more
        std::set<int> verses;  // BBCCCVVV
    };

    /// The program must load its modules again when reload is called.
    ApprovedBible(std::filesystem::path swordFolder, std::function<void()> reload);

    /// A short name for a project that nobody has chosen one for. It is the
    /// same on every computer.
    static std::string nameFor(const std::string& title);
    static bool isUsableName(const std::string& name);

    /// Make the module have these verses (BBCCCVVV) and no others. There is no
    /// module until there is a verse for it.
    bool update(const Project& project,
                const std::map<int, std::string>& verses,
                Changes& changes);

    /// Remove the module of a project.
    bool remove(const std::string& projectId, Changes& changes);

    /// Whether this is the name of a module that was made from the project.
    bool belongsTo(const std::string& name, const std::string& projectId) const;

    /// When the text of the module last changed, in seconds since 1970, or 0.
    static long changedAt(const std::filesystem::path& swordFolder, const std::string& name);

    /// Why the last call failed, in words for the user.
    const std::string& lastError() const { return error_; }

private:
    struct Module {
        std::string name;
        std::string projectId;  // empty if it isn't made from a project
    };

    std::vector<Module> installed() const;
    bool fail(const std::string& message);
    void reload();
    bool writeConfiguration(const Project& project);
    bool makeFiles(const std::string& name);
    void removeFiles(const std::string& name);
    void read(const std::string& name);
    bool write(const std::string& name,
               const std::map<int, std::string>& verses,
               Changes& changes);

    std::filesystem::path folder_;
    std::function<void()> reload_;
    std::string known_;                     // the module that contents_ is about
    std::map<int, std::string> contents_;   // what it has now, as markup
    std::string error_;
};

} // namespace verdad

#endif // VERDAD_APPROVED_BIBLE_H
