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

/// Is told what is going on, and how much of it is done: from 0 to 1, or less
/// than 0 if that isn't known.
using SyncProgress = std::function<void(const std::string& text, double part)>;

/// How this computer reaches the review page (web/review) and its server.
/// Whoever runs the server uses its key. Others sign in with the name and the
/// password that they have on the page.
struct ReviewServerSettings {
    std::string url;  // of the page, ending with "/"
    std::string key;
    std::string person;   // who is signed in, if there is no key
    std::string session;  // what the server gave in place of the password

    bool isComplete() const { return !url.empty() && (!key.empty() || !session.empty()); }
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
        bool manages = false;  // whether this user may change what is shown there
        std::string name;      // of the project
        std::string language;
        bool takesSource = false;  // an older server can't keep the source text
        std::string source;        // identifies the source text on the server, or ""
        std::int64_t sourceSize = 0;  // in bytes, as it is sent
        bool keepsEditions = false;  // an older server doesn't, nor the terms of the glosses
        int sourceEdition = 0;  // of the source text, or 0 if the server doesn't know it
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
        int refused = 0;   // the server doesn't take them from this user
        int chapters = 0;  // whose Greek and Bibles were sent
        bool source = false;  // the whole source text was sent
        std::string sourceLeft;  // how far it is, if the connection broke or was stopped
        std::string newSource;   // the server's source text, if it is newer than ours
        std::string newSourceTrouble;  // why that one couldn't be fetched
        bool tookSource = false;  // whoever called has put the new one in place
        std::vector<std::string> problems;  // records that can't be used
    };

    /// What the page shows beside the drafts.
    struct Reference {
        const GreekSource* source = nullptr;
        std::filesystem::path sourceFile;  // sent for others who get the project
        std::vector<std::string> installed;  // Bibles on this computer
        std::function<std::string(const std::string& bible, int verse)> text;
    };

    /// The last argument is asked regularly whether to give up.
    ReviewServer(ReviewServerSettings settings,
                 ProjectInfo project,
                 std::function<bool()> cancelled = nullptr);

    /// Sign in with a name and a password. The settings get a session in place
    /// of the password, and the name as it is written on the server.
    bool signIn(const std::string& name, const std::string& password,
                ReviewServerSettings& out);

    /// Whether the last request failed because the user has to sign in again.
    bool isSignedOut() const { return signedOut_; }

    /// The names of the projects on the server by their IDs.
    bool projects(std::map<std::string, std::string>& out);

    /// Get the project without its work, for a computer that doesn't have it.
    /// An exchange brings the work.
    bool download(ProjectCopy& out, const SyncProgress& say);

    /// Ask what the server has. It isn't an error if the project isn't there.
    bool look(Status& out);

    /// Put the project's details on the server, and the project itself if it
    /// isn't there.
    bool publish(const GreekSource& source, const std::vector<PageBible>& bibles, Status& out);

    /// Fetch the work that this computer doesn't have, and send what the
    /// server doesn't have. If it stops on the way, the next exchange goes on.
    /// What was done is added to what is in "out" already.
    /// Somebody without the key only sends work of their own. If it brings a
    /// newer source text, put that in place and exchange again: what is shown
    /// beside the drafts is only sent with the newest text.
    bool exchange(ProjectDatabase& project,
                  const Reference& reference,
                  const SyncProgress& say,
                  Exchange& out);

    /// Make somebody an administrator of the page, who can add its other users.
    /// The link opens the page where they choose a password. It works once.
    bool makeAdministrator(const std::string& name, std::string& link);

    /// Why the last call failed, in words for the user.
    const std::string& lastError() const { return error_; }

private:
    bool fail(const std::string& message);
    /// Send a request, and get the contents of the answer. Contents of the
    /// request make it a POST request.
    bool ask(const std::string& what, const std::string* contents, std::string& answer,
             const std::function<void(std::size_t)>& moved = {});
    bool ask(const std::string& what, const std::string* contents, Json& answer);
    /// Send or get a piece of something big. If the connection breaks, it is
    /// tried a few times. "moved" is told how many bytes went over the line.
    bool askPiece(const std::string& what, const std::string* contents, std::string& answer,
                  const std::function<void(std::size_t)>& moved);
    bool askStatus(const Json& request, Status& out);
    bool fetchSource(const Status& status, std::string& out, const SyncProgress& say);
    bool receive(ProjectDatabase& project, const std::string& peer, std::int64_t after,
                 std::int64_t end, const SyncProgress& say, Exchange& out, std::int64_t& upTo);
    bool sendChapters(const ProjectDatabase& project, const Reference& reference,
                      const Status& status,
                      const SyncProgress& say, Exchange& out);
    bool sendSource(const Reference& reference, const Status& status,
                    const SyncProgress& say, Exchange& out);
    /// Where in the database it is kept how much of our work the server has.
    std::string sentTo(const std::string& peer, const Status& status) const;
    bool send(ProjectDatabase& project, const std::string& peer, const std::string& sentPeer,
              std::int64_t after, std::int64_t received,
              const SyncProgress& say, Exchange& out);

    ReviewServerSettings settings_;
    ProjectInfo project_;
    std::function<bool()> cancelled_;
    bool signedOut_ = false;
    bool broken_ = false;  // the connection, or the user stopped it
    bool missing_ = false;  // the server said that it doesn't have the project
    std::string error_;
};

/// A fact about the project on this computer (ProjectDatabase::setting): "yes"
/// if final decisions and settings of the project are up to others, because
/// this user isn't an administrator of the review page.
constexpr const char* kOthersManage = "review_page_others_manage";

} // namespace verdad

#endif // VERDAD_PROJECT_REVIEW_SERVER_H
