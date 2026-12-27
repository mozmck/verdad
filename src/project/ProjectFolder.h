#ifndef VERDAD_PROJECT_FOLDER_H
#define VERDAD_PROJECT_FOLDER_H

#include "project/ProjectDatabase.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace verdad {

struct ProjectInfo {
    std::string id;
    std::string name;
    std::string language;  // short code, such as "gn"
};

/// A project somebody sent, as a zip file or a folder.
struct ProjectCopy {
    ProjectInfo info;
    std::vector<ProjectRecord> records;
    std::string greek;  // contents of the Greek database, if it is included
    std::vector<std::string> problems;  // lines that can't be read
};

/// A translation project in a folder that can be synced between computers, put
/// in a zip file, or copied. The work is in text files with one record on each
/// line. Every computer adds only to a file of its own, so a sync program never
/// finds one file changed in two places. An index outside of the folder makes
/// the records quick to find; it is made again whenever it is missing.
class ProjectFolder {
public:
    /// What the files had that is new to this computer.
    struct News {
        int added = 0;
        int waiting = 0;  // records that refer to a file that isn't here yet
        std::vector<std::string> problems;  // lines that can't be used
    };

    static constexpr const char* kInfoFile = "project.json";
    static constexpr const char* kGreekFile = "tr1894.sqlite3";

    ProjectFolder() = default;
    ProjectFolder(const ProjectFolder&) = delete;
    ProjectFolder& operator=(const ProjectFolder&) = delete;

    /// Make a project in a folder that doesn't exist yet.
    static bool create(const std::filesystem::path& folder,
                       const std::string& name,
                       const std::string& language,
                       std::string& error);

    static bool readInfo(const std::filesystem::path& folder,
                         ProjectInfo& out,
                         std::string& error);

    /// Projects in the folders inside this one, by name.
    static std::map<std::string, std::filesystem::path> projectsIn(
        const std::filesystem::path& parent);

    /// Copy the projects and files in one folder to another folder. Projects
    /// that are there already get the work they don't have, and nothing that is
    /// there is changed.
    static bool copyAll(const std::filesystem::path& from,
                        const std::filesystem::path& to,
                        std::string& error);

    /// Open a project without reading what is new. Call setSource() on the
    /// database first, and then refresh(). The index folder must not be synced.
    bool open(const std::filesystem::path& folder, const std::filesystem::path& indexFolder);
    void close();
    bool isOpen() const { return database_.isOpen(); }

    ProjectDatabase& database() { return database_; }
    const ProjectDatabase& database() const { return database_; }
    const ProjectInfo& info() const { return info_; }
    const std::filesystem::path& path() const { return folder_; }
    std::filesystem::path greekPath() const { return folder_ / kGreekFile; }

    /// Read what other computers have added. This is quick if nothing changed.
    bool refresh(News& news);

    /// Write everything into one zip file, with or without the Greek text.
    bool sendCopy(const std::filesystem::path& zip, bool withGreek);

    /// Read a zip file, a project folder, or a single file of records.
    static bool readCopy(const std::filesystem::path& path,
                         ProjectCopy& out,
                         std::string& error);

    /// Make a project from a copy, in a folder that doesn't exist yet.
    static bool createFrom(const ProjectCopy& copy,
                           const std::filesystem::path& folder,
                           std::string& error);

    /// Add the work in a copy of this project. A trial run changes nothing.
    ProjectDatabase::PartialResult addCopy(const ProjectCopy& copy, bool trialRun);

    /// Why the last call failed, in words for the user.
    const std::string& lastError() const { return error_; }

private:
    struct FileState {
        std::uintmax_t size = 0;
        std::filesystem::file_time_type time;
        bool unfinished = false;  // has records that couldn't be added
    };
    struct FileNews;

    bool fail(const std::string& message);
    bool openIndex(const std::filesystem::path& path);
    std::filesystem::path recordsFolder() const { return folder_ / "records"; }
    bool append(const std::vector<ProjectRecord>& records, std::string& error);
    bool readNews(FileNews& file) const;
    bool restoreLost();
    bool writeLost(std::string& error);

    std::filesystem::path folder_;
    ProjectInfo info_;
    ProjectDatabase database_;
    std::string ownFile_;
    std::map<std::string, FileState> seen_;
    std::string error_;
};

} // namespace verdad

#endif // VERDAD_PROJECT_FOLDER_H
