#ifndef VERDAD_PROJECT_REVIEW_SERVER_H
#define VERDAD_PROJECT_REVIEW_SERVER_H

#include "project/ProjectFolder.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace verdad {

class GreekSource;

/// How this computer reaches the review page (web/review) and its server.
struct ReviewServerSettings {
    std::string url;  // of the page, ending with "/"
    std::string key;

    bool isComplete() const { return !url.empty() && !key.empty(); }
};

/// A missing file gives empty settings.
bool loadReviewServerSettings(const std::filesystem::path& path,
                              ReviewServerSettings& out,
                              std::string& error);

/// Write the settings so that only this user can read them.
bool saveReviewServerSettings(const std::filesystem::path& path,
                              const ReviewServerSettings& settings,
                              std::string& error);

/// An address the way somebody typed it, in the form that is stored.
std::string cleanPageUrl(const std::string& text);

/// A Bible that the page shows beside the drafts.
struct PageBible {
    std::string name;    // of the module
    std::string title;
    std::string notice;  // copyright or license
};

/// Puts a translation project on a web server, where people review it in a
/// browser, and exchanges work with it. Calls wait for the server, so make
/// them outside the user interface thread.
class ReviewServer {
public:
    struct Status {
        bool isThere = false;  // the server has this project
        std::string copy;      // identifies the server's copy
        std::int64_t last = 0;  // the position of its last record
        bool biblesChosen = false;
        std::vector<PageBible> bibles;
        std::map<int, std::string> chapters;  // BBCCC, and what tells its contents
    };

    struct Exchange {
        int received = 0;
        std::map<std::string, int> receivedByAuthor;
        int sent = 0;
        int chapters = 0;  // whose Greek and Bibles were sent
        std::vector<std::string> problems;  // records that can't be used
    };

    /// What the page shows beside the drafts.
    struct Reference {
        const GreekSource* source = nullptr;
        std::vector<std::string> installed;  // Bibles on this computer
        std::function<std::string(const std::string& bible, int verse)> text;
    };

    /// The last argument is asked regularly whether to give up.
    ReviewServer(ReviewServerSettings settings,
                 ProjectInfo project,
                 std::function<bool()> cancelled = nullptr);

    /// Ask what the server has. It isn't an error if the project isn't there.
    bool look(Status& out);

    /// Put the project's details on the server, and the project itself if it
    /// isn't there.
    bool publish(const GreekSource& source, const std::vector<PageBible>& bibles, Status& out);

    /// Fetch the work that this computer doesn't have, and send what the
    /// server doesn't have. If it stops on the way, the next exchange goes on.
    bool exchange(ProjectDatabase& project,
                  const Reference& reference,
                  const std::function<void(const std::string&)>& say,
                  Exchange& out);

    /// Make somebody an administrator of the page, who can add its other users.
    /// The link opens the page where they choose a password. It works once.
    bool makeAdministrator(const std::string& name, std::string& link);

    /// Why the last call failed, in words for the user.
    const std::string& lastError() const { return error_; }

private:
    bool fail(const std::string& message);
    /// Send a request, and read the answer. Contents make it a POST request.
    bool ask(const std::string& what, const std::string* contents, Json& answer);
    bool askStatus(const Json& request, Status& out);
    bool receive(ProjectDatabase& project, const std::string& peer, std::int64_t after,
                 Exchange& out, std::int64_t& upTo);
    bool sendChapters(const ProjectDatabase& project, const Reference& reference,
                      const Status& status,
                      const std::function<void(const std::string&)>& say, Exchange& out);
    bool send(ProjectDatabase& project, const std::string& peer, std::int64_t after,
              std::int64_t received, const std::function<void(const std::string&)>& say,
              Exchange& out);

    ReviewServerSettings settings_;
    ProjectInfo project_;
    std::function<bool()> cancelled_;
    bool missing_ = false;  // the server said that it doesn't have the project
    std::string error_;
};

} // namespace verdad

#endif // VERDAD_PROJECT_REVIEW_SERVER_H
