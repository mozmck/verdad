#include "project/ReviewServer.h"

#include "app/Translations.h"
#include "project/AiServices.h"
#include "project/Digest.h"
#include "project/FileUtils.h"
#include "project/GreekSource.h"
#include "project/HttpRequest.h"
#include "project/ZipFile.h"

#include <algorithm>
#include <chrono>
#include <set>
#include <sstream>
#include <thread>
#include <utility>

namespace verdad {
namespace {

namespace fs = std::filesystem;

constexpr int kFirstVerse = 1001001;  // Genesis 1:1
constexpr int kLastVerse = 66999999;
constexpr std::int64_t kRecordsAtOnce = 500;
constexpr std::size_t kBytesAtOnce = 1000 * 1000;
constexpr std::size_t kMostProblems = 20;
constexpr long kAnswerSeconds = 180;
constexpr const char* kContentsVersion = "2";  // raise it when a chapter's contents change
// Big things go in pieces, so that a slow connection or one that breaks now and
// then doesn't have to begin again.
constexpr std::size_t kPieceBytes = 200 * 1000;
constexpr long kPieceSeconds = 45;
constexpr int kMostTries = 5;
constexpr const char* kNoPage = trLater("There is no review page at this address.");
constexpr const char* kNotThere = trLater("This project isn't on the server.");
constexpr const char* kStopped = trLater("Stopped. The next sync goes on from here.");

// What api.php may answer to Verdad. It always answers in English.
constexpr const char* kServerTexts[] = {
    trLater("Something went wrong on the server. Try again later."),
    trLater("The request can't be read."),
    trLater("This text is too long or can't be read."),
    trLater("The server has no key yet. Run \"php api.php\" on it."),
    trLater("The server didn't accept the key."),
    trLater("The Greek or Hebrew text didn't arrive as it was sent."),
    trLater("The chapter can't be read."),
    trLater("This name can't be used."),
    trLater("Please sign in."),
    trLater("There were too many wrong passwords. Try again in 15 minutes."),
    trLater("This name and password don't belong together."),
    trLater("Only an administrator can do this."),
};

std::string serverText(const std::string& answer) {
    for (const char* text : kServerTexts) {
        if (answer == text) return tr(text);
    }
    return answer;
}

std::string trimmed(const std::string& text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return "";
    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

/// Such as "1.2 of 6.1 MB".
std::string megabytes(std::size_t part, std::size_t all) {
    auto text = [](std::size_t bytes) {
        const std::size_t tenths = (bytes + 50 * 1000) / (100 * 1000);
        return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10);
    };
    return tr("{part} of {all} MB", {{"part", text(part)}, {"all", text(all)}});
}

double partOf(double done, double all) {
    return all > 0 ? std::min(1.0, std::max(0.0, done / all)) : -1;
}

void addProblem(std::vector<std::string>& problems, const std::string& problem) {
    if (problems.size() < kMostProblems &&
        std::find(problems.begin(), problems.end(), problem) == problems.end()) {
        problems.push_back(problem);
    }
}

std::int64_t numberIn(const Json& json, const char* name) {
    const Json* value = json.find(name);
    return value ? value->integer() : 0;
}

/// What the page shows beside the drafts of one chapter.
Json chapterContents(int chapter, const std::vector<int>& verses,
                     const std::vector<std::string>& bibles,
                     const ReviewServer::Reference& reference) {
    Json out = Json::object();
    for (const int verse : verses) {
        Json words = Json::array();
        for (const auto& word : reference.source->words(verse)) {
            // The page takes the gloss in its own language from the last item.
            Json more = Json::object();
            for (const auto& [language, gloss] : word.shortGlosses) {
                if (language != "en") more.set(language, gloss);
            }
            if (!word.shortGlosses.empty()) more.set("definition", word.gloss);
            words.push(Json::array(
                {word.text, word.shortGloss("en"), word.strong, std::move(more)}));
        }
        Json texts = Json::object();
        for (const auto& bible : bibles) {
            const std::string text = reference.text(bible, verse);
            if (!text.empty()) texts.set(bible, text);
        }
        Json item = Json::object();
        item.set("source", reference.source->fingerprint(verse));
        item.set("words", std::move(words));
        item.set("bibles", std::move(texts));
        out.set(std::to_string(verse), std::move(item));
    }
    Json request = Json::object();
    request.set("chapter", chapter);
    request.set("verses", std::move(out));
    return request;
}

} // namespace

// --- Settings ----------------------------------------------------------------

std::string cleanPageUrl(const std::string& text) {
    std::string out = trimmed(text);
    if (out.empty()) return "";
    if (out.find("://") == std::string::npos) out = "https://" + out;
    out = out.substr(0, out.find_first_of("?#"));
    const std::string page = "index.html";
    if (out.size() > page.size() &&
        out.compare(out.size() - page.size(), page.size(), page) == 0) {
        out.erase(out.size() - page.size());
    }
    if (out.back() != '/') out += '/';
    return out;
}

bool loadReviewServerSettings(const fs::path& path, ReviewServerSettings& out,
                              std::string& error) {
    out = {};
    std::error_code problem;
    if (!fs::exists(path, problem)) return true;
    std::string data;
    if (!readWholeFile(path, data, error)) return false;
    std::istringstream lines(data);
    for (std::string line; std::getline(lines, line);) {
        const auto equals = line.find('=');
        if (line.empty() || line[0] == '#' || equals == std::string::npos) continue;
        const std::string name = trimmed(line.substr(0, equals));
        const std::string value = trimmed(line.substr(equals + 1));
        if (name == "url") out.url = cleanPageUrl(value);
        if (name == "key") out.key = cleanKey(value);
        if (name == "person") out.person = value;
        if (name == "session") out.session = cleanKey(value);
    }
    return true;
}

bool saveReviewServerSettings(const fs::path& path, const ReviewServerSettings& settings,
                              std::string& error) {
    return writePrivateFile(path,
                            "# The page where translations are reviewed. Keep this file private: "
                            "anyone with\n# the key or the session can change what is on the "
                            "page.\n"
                            "url=" + cleanPageUrl(settings.url) + "\n"
                            "key=" + cleanKey(settings.key) + "\n"
                            "person=" + trimmed(settings.person) + "\n"
                            "session=" + cleanKey(settings.session) + "\n",
                            error);
}

// --- Requests ------------------------------------------------------------------

ReviewServer::ReviewServer(ReviewServerSettings settings, ProjectInfo project,
                           std::function<bool()> cancelled)
    : settings_(std::move(settings))
    , project_(std::move(project))
    , cancelled_(std::move(cancelled)) {
    settings_.url = cleanPageUrl(settings_.url);
    prepareHttp();
}

bool ReviewServer::fail(const std::string& message) {
    error_ = message;
    return false;
}

bool ReviewServer::ask(const std::string& what, const std::string* contents,
                       std::string& answer, const std::function<void(std::size_t)>& moved) {
    std::string problem;
    missing_ = false;
    signedOut_ = false;
    broken_ = false;
    if (!checkServiceUrl(settings_.url, true, problem)) return fail(problem);

    HttpRequest request;
    request.url = settings_.url + "api.php?project=" + project_.id + "&do=" + what;
    request.post = contents != nullptr;
    if (contents && moved) {
        // As a browser sends a file. The firewalls of web hosts look for attacks
        // in anything else, and find them in bytes like these.
        const std::string border = "verdad-" + randomUuid();
        request.headers = {"Content-Type: multipart/form-data; boundary=" + border};
        request.content = "--" + border +
                          "\r\nContent-Disposition: form-data; name=\"piece\"; "
                          "filename=\"piece\"\r\nContent-Type: application/octet-stream\r\n\r\n" +
                          *contents + "\r\n--" + border + "--\r\n";
    } else if (contents) {
        request.headers = {"Content-Type: application/json"};
        request.content = *contents;
    }
    // Some web servers don't pass the usual header for keys on to programs.
    if (!settings_.key.empty()) request.headers.push_back("X-Verdad-Key: " + settings_.key);
    else request.headers.push_back("X-Verdad-Session: " + settings_.session);
    request.mostSeconds = moved ? kPieceSeconds : kAnswerSeconds;
    request.cancelled = cancelled_;
    request.progress = moved;
    HttpAnswer reply = sendHttp(request);
    // Also when the web server gave up waiting for us, or for its own program.
    broken_ = (reply.problem != HttpAnswer::Problem::None &&
               reply.problem != HttpAnswer::Problem::TooLong) ||
              reply.status == 408 || (reply.status >= 502 && reply.status <= 504);
    switch (reply.problem) {
    case HttpAnswer::Problem::None: break;
    case HttpAnswer::Problem::Cancelled: return fail(tr(kStopped));
    case HttpAnswer::Problem::TooLong: return fail(tr("The server's answer was far too long."));
    case HttpAnswer::Problem::TooSlow:
    case HttpAnswer::Problem::TimedOut: return fail(tr("The server took too long to answer."));
    case HttpAnswer::Problem::Offline:
        return fail(
            tr("The server could not be reached: {problem}.", {{"problem", reply.detail}}));
    }
    if (reply.status >= 300 && reply.status < 400) {
        const std::string to = reply.movedTo.substr(0, reply.movedTo.find("api.php"));
        return fail(to.empty() ? tr("The page has another address now.")
                               : tr("The page has another address now:\n{address}",
                                    {{"address", to}}));
    }
    if (reply.status == 200) {
        answer = std::move(reply.body);
        return true;
    }
    if (reply.status == 401 && !settings_.session.empty()) {
        signedOut_ = true;
        return fail(tr("You aren't signed in to the review page any more. Sign in again with "
                       "\"Review Page\" in the Project menu."));
    }
    Json details;
    if (Json::parse(reply.body, details, problem) && !details.text("error").empty()) {
        const Json* missing = details.find("missing");
        missing_ = missing && missing->boolean();
        return fail(serverText(details.text("error")));
    }
    if (reply.status == 418 || reply.status == 403) {
        return fail(tr("The firewall of the web server refused the request (error {number}). Its "
                       "error log says why.",
                       {{"number", std::to_string(reply.status)}}));
    }
    return fail(reply.status == 404 ? tr(kNoPage)
                                    : tr("The server didn't answer properly (error {number}).",
                                         {{"number", std::to_string(reply.status)}}));
}

bool ReviewServer::askPiece(const std::string& what, const std::string* contents,
                            std::string& answer, const std::function<void(std::size_t)>& moved) {
    auto isStopped = [this] { return cancelled_ && cancelled_(); };
    for (int tries = 1;; ++tries) {
        if (ask(what, contents, answer, moved)) return true;
        if (!broken_ || tries == kMostTries) return false;
        // A little longer each time.
        for (int i = 0; i < 5 * tries && !isStopped(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if (isStopped()) return fail(tr(kStopped));
    }
}

bool ReviewServer::ask(const std::string& what, const std::string* contents, Json& answer) {
    std::string text;
    std::string problem;
    answer = Json();
    if (!ask(what, contents, text)) return false;
    return (Json::parse(text, answer, problem) && answer.isObject()) || fail(tr(kNoPage));
}

bool ReviewServer::signIn(const std::string& name, const std::string& password,
                          ReviewServerSettings& out) {
    settings_.key.clear();
    settings_.session.clear();
    Json request = Json::object();
    request.set("name", name);
    request.set("password", password);
    const std::string contents = request.dump();
    Json answer;
    if (!ask("login", &contents, answer)) return false;
    settings_.person = answer.text("name");
    settings_.session = answer.text("session");
    out = settings_;
    return out.isComplete() || fail(tr(kNoPage));
}

bool ReviewServer::projects(std::map<std::string, std::string>& out) {
    out.clear();
    Json answer;
    if (!ask("projects", nullptr, answer)) return false;
    if (const Json* projects = answer.find("projects")) {
        for (std::size_t i = 0; i < projects->keys().size(); ++i) {
            if (isUuid(projects->keys()[i])) {
                out[projects->keys()[i]] = projects->items()[i].string();
            }
        }
    }
    return true;
}

bool ReviewServer::download(ProjectCopy& out, const SyncProgress& say) {
    out = {};
    say(tr("Asking the server what it has..."), -1);
    Status status;
    if (!look(status)) return false;
    if (!status.isThere) return fail(tr(kNotThere));
    out.info = {project_.id, status.name, status.language};
    return fetchSource(status, out.greek, say);
}

bool ReviewServer::fetchSource(const Status& status, std::string& out, const SyncProgress& say) {
    const auto size = static_cast<std::size_t>(std::max<std::int64_t>(0, status.sourceSize));
    std::string packed;
    auto tell = [&](std::size_t more) {
        const std::size_t now = std::min(size, packed.size() + more);
        say(tr("Getting the Greek text: {amount}", {{"amount", megabytes(now, size)}}),
            partOf(now, size));
    };
    do {
        tell(0);
        std::string piece;
        if (!askPiece("source&from=" + std::to_string(packed.size()), nullptr, piece, tell)) {
            return false;
        }
        if (piece.empty()) break;
        packed += piece;
    } while (packed.size() < size);
    return (gunzipped(packed, out) && sha1Hex(out) == status.source) ||
           fail(tr("The Greek text didn't arrive as it was sent. Try again."));
}

bool ReviewServer::askStatus(const Json& request, Status& out) {
    out = {};
    const std::string contents = request.dump();
    Json answer;
    if (!ask("status", &contents, answer)) return missing_;
    out.isThere = true;
    const Json* manages = answer.find("manages");
    out.manages = !settings_.key.empty() || (manages && manages->boolean());
    out.name = answer.text("name");
    out.language = answer.text("language");
    out.takesSource = answer.has("sourceSize");
    out.sourceSize = numberIn(answer, "sourceSize");
    out.keepsEditions = answer.has("sourceEdition");
    out.sourceEdition = static_cast<int>(numberIn(answer, "sourceEdition"));
    out.source = answer.text("source");
    out.copy = answer.text("copy");
    out.last = numberIn(answer, "last");
    if (const Json* bibles = answer.find("bibles"); bibles && bibles->isArray()) {
        out.biblesChosen = true;
        for (const Json& item : bibles->items()) {
            out.bibles.push_back({item.text("name"), item.text("title"), item.text("notice")});
        }
    }
    if (const Json* chapters = answer.find("chapters")) {
        for (std::size_t i = 0; i < chapters->keys().size(); ++i) {
            out.chapters[std::atoi(chapters->keys()[i].c_str())] = chapters->items()[i].string();
        }
    }
    return isUuid(out.copy) || fail(tr(kNoPage));
}

bool ReviewServer::look(Status& out) {
    return askStatus(Json::object(), out);
}

bool ReviewServer::publish(const GreekSource& source, const std::vector<PageBible>& bibles,
                           Status& out) {
    Json books = Json::array();
    for (const auto& book : source.books()) {
        Json item = Json::object();
        item.set("number", book.number);
        item.set("name", book.name);
        books.push(std::move(item));
    }
    Json shown = Json::array();
    for (const auto& bible : bibles) {
        Json item = Json::object();
        item.set("name", bible.name);
        item.set("title", bible.title);
        item.set("notice", bible.notice);
        shown.push(std::move(item));
    }
    Json info = Json::object();
    info.set("name", project_.name);
    info.set("language", project_.language);
    info.set("books", std::move(books));
    info.set("bibles", std::move(shown));
    Json request = Json::object();
    request.set("create", true);
    request.set("info", std::move(info));
    return askStatus(request, out);
}

bool ReviewServer::makeAdministrator(const std::string& name, std::string& link) {
    Json request = Json::object();
    request.set("name", name);
    const std::string contents = request.dump();
    Json answer;
    if (!ask("administrator", &contents, answer)) return false;
    link = settings_.url + "#" + answer.text("link");
    return true;
}

// --- Exchanging work -------------------------------------------------------------

bool ReviewServer::exchange(ProjectDatabase& project, const Reference& reference,
                            const SyncProgress& say, Exchange& out) {
    Status status;
    say(tr("Asking the server what it has..."), -1);
    if (!look(status)) return false;
    if (!status.isThere) return fail(tr(kNotThere));
    if (!project.setSetting(kOthersManage, status.manages ? "" : "yes")) {
        return fail(project.lastError());
    }

    // A copy that was made anew has another ID, so everything goes there again.
    const std::string peer = "web:" + status.copy;
    ProjectDatabase::PeerPosition at = project.peerPosition(peer);
    // An old copy of the server's file was put back. Sending or getting a
    // record twice does no harm.
    const bool again = status.last < at.received;
    if (again) at = {};

    std::int64_t received = at.received;
    if (!receive(project, peer, at.received, status.last, say, out, received)) return false;
    // Only administrators choose what is shown beside the drafts, and they
    // don't put an older source text in place of a newer one.
    const bool isNewer = !status.source.empty() &&
                         status.sourceEdition > reference.source->edition();
    if (status.manages && !isNewer && !sendChapters(project, reference, status, say, out)) {
        return false;
    }
    const std::string sentPeer = sentTo(peer, status);
    const std::int64_t sent = again ? 0 : project.peerPosition(sentPeer).sent;
    // The source text is big, so it doesn't keep the work waiting.
    if (!send(project, peer, sentPeer, sent, received, say, out)) return false;
    if (!isNewer) return !status.manages || sendSource(reference, status, say, out);
    if (!fetchSource(status, out.newSource, say)) {
        out.newSource.clear();
        out.newSourceTrouble = error_;
    }
    return true;
}

/// How far our work was sent depends on who sent it, because the server
/// doesn't take everything from everybody.
std::string ReviewServer::sentTo(const std::string& peer, const Status& status) const {
    if (!settings_.key.empty()) return peer;
    return peer + ":" + settings_.person + (status.manages ? ":administrator" : "");
}

/// Others get the project from the server, so it needs the whole source text.
bool ReviewServer::sendSource(const Reference& reference, const Status& status,
                              const SyncProgress& say, Exchange& out) {
    if (!status.takesSource || reference.sourceFile.empty()) return true;
    std::string data;
    std::string problem;
    if (!readWholeFile(reference.sourceFile, data, problem)) return fail(problem);
    const std::string mark = sha1Hex(data);
    const int edition = reference.source->edition();
    // A server that was updated after it got the text doesn't know its edition.
    if (mark == status.source && (!status.keepsEditions || status.sourceEdition >= edition)) {
        return true;
    }
    // The same text can be in files that differ, so two administrators would
    // go on replacing each other's.
    if (!status.source.empty() && status.sourceEdition == edition && edition > 0) return true;

    const std::string packed = gzipped(data);
    const std::string what = "putsource&edition=" + std::to_string(edition) +
                             "&mark=" + mark + "&packed=" + sha1Hex(packed) +
                             "&size=" + std::to_string(packed.size()) + "&from=";
    std::size_t there = 0;
    // At first an empty piece, to ask how much is there from an earlier time.
    std::string piece;
    auto tell = [&](std::size_t moved) {
        const std::size_t now = there + std::min(piece.size(), moved);  // without the answer
        say(tr("Sending the whole Greek text, for others who get the project from the page: "
               "{amount}.\nThis is needed only once. If you cancel, the next sync goes on from "
               "there.",
               {{"amount", megabytes(now, packed.size())}}),
            partOf(now, packed.size()));
    };
    for (;; piece = packed.substr(there, kPieceBytes)) {
        tell(0);
        std::string text;
        if (!askPiece(what + std::to_string(there), &piece, text, tell)) {
            if (!broken_) return false;
            // The work itself is on the server by now.
            out.sourceLeft = megabytes(there, packed.size());
            return true;
        }
        Json answer;
        if (!Json::parse(text, answer, problem) || !answer.has("have")) return fail(tr(kNoPage));
        if (answer.has("done")) break;
        const auto now = numberIn(answer, "have");
        if (now >= static_cast<std::int64_t>(packed.size()) || now < 0 ||
            (!piece.empty() && now <= static_cast<std::int64_t>(there))) {
            return fail(tr("The server could not keep the Greek text."));
        }
        there = static_cast<std::size_t>(now);
    }
    out.source = true;
    return true;
}

bool ReviewServer::receive(ProjectDatabase& project, const std::string& peer,
                           std::int64_t after, std::int64_t end, const SyncProgress& say,
                           Exchange& out, std::int64_t& upTo) {
    const std::int64_t start = after;
    bool allUsed = true;
    for (bool more = true; more;) {
        say(tr("Getting new work..."), partOf(after - start, end - start));
        Json answer;
        if (!ask("records&after=" + std::to_string(after), nullptr, answer)) return false;
        std::vector<ProjectRecord> records;
        if (const Json* list = answer.find("records")) {
            for (const Json& item : list->items()) {
                ProjectRecord record;
                std::string problem;
                if (recordFromJson(item, record, problem)) {
                    records.push_back(std::move(record));
                } else {
                    addProblem(out.problems,
                               tr("From the server: {problem}", {{"problem", problem}}));
                    allUsed = false;
                }
            }
        }
        const auto result = project.addPossible(records, peer);
        if (!result.ok) return fail(result.error);
        out.received += result.added;
        for (const auto& [author, number] : result.addedByAuthor) {
            out.receivedByAuthor[author] += number;
        }
        for (const auto& problem : result.problems) addProblem(out.problems, problem);
        for (const auto one : result.results) {
            if (one == ProjectDatabase::AddResult::MissingReference) {
                addProblem(out.problems,
                           tr("Some of the server's work refers to something that isn't there."));
            }
            allUsed = allUsed && (one == ProjectDatabase::AddResult::Added ||
                                  one == ProjectDatabase::AddResult::AlreadyHere);
        }
        const std::int64_t last = numberIn(answer, "last");
        const Json* rest = answer.find("more");
        more = rest && rest->boolean() && last > after;
        after = std::max(after, last);
        // What couldn't be used is asked for again the next time.
        if (!allUsed) continue;
        upTo = after;
        if (!project.setPeerPosition(peer, {after, 0})) return fail(project.lastError());
    }
    return true;
}

/// The Greek and the Bibles are sent for the chapters in which there is work.
bool ReviewServer::sendChapters(const ProjectDatabase& project, const Reference& reference,
                                const Status& status,
                                const SyncProgress& say,
                                Exchange& out) {
    std::vector<std::string> bibles;
    for (const auto& bible : status.bibles) {
        if (std::find(reference.installed.begin(), reference.installed.end(), bible.name) !=
            reference.installed.end()) {
            bibles.push_back(bible.name);
        }
    }
    // Another computer that has all of the Bibles may have sent more than this
    // one can, so that is left alone.
    const bool hasAll = bibles.size() == status.bibles.size();
    std::string contents = kContentsVersion + ("\n" + reference.source->version());
    if (status.keepsEditions) contents += "\nwith terms";  // again after its update
    for (const auto& bible : bibles) contents += "\n" + bible;
    const std::string mark = sha1Hex(contents);

    Json glossTerms = Json::object();
    for (const auto& [language, terms] : reference.source->glossTerms()) {
        glossTerms.set(language, terms);
    }

    std::set<int> chapters;
    for (const auto& item : project.verseResults(kFirstVerse, kLastVerse)) {
        chapters.insert(item.first / 1000);
    }
    std::vector<int> wanted;
    for (const int chapter : chapters) {
        const auto there = status.chapters.find(chapter);
        if (there == status.chapters.end() || (hasAll && there->second != mark)) {
            wanted.push_back(chapter);
        }
    }
    for (std::size_t i = 0; i < wanted.size(); ++i) {
        const int chapter = wanted[i];
        if (cancelled_ && cancelled_()) return fail(tr(kStopped));
        const auto verses = reference.source->verses(chapter * 1000, chapter * 1000 + 999);
        if (verses.empty()) continue;  // this source text doesn't have the book
        say(tr("Sending the Greek and the Bibles for chapter {number} of {all}...",
               {{"number", std::to_string(i + 1)}, {"all", std::to_string(wanted.size())}}),
            partOf(static_cast<double>(i), static_cast<double>(wanted.size())));
        Json request = chapterContents(chapter, verses, bibles, reference);
        request.set("mark", mark);
        request.set("glossTerms", glossTerms);
        const std::string text = request.dump();
        Json answer;
        if (!ask("chapter", &text, answer)) return false;
        ++out.chapters;
    }
    return true;
}

bool ReviewServer::send(ProjectDatabase& project, const std::string& peer,
                        const std::string& sentPeer, std::int64_t after, std::int64_t received,
                        const SyncProgress& say, Exchange& out) {
    // Without the key, the server only takes this person's own work, and the
    // drafts that they had made.
    const bool all = !settings_.key.empty();
    std::set<std::string> ours{settings_.person};
    if (!all) {
        for (const auto& run : project.liveRecords(RecordKind::Run)) {
            if (run.author != settings_.person) continue;
            ours.insert(kRunAuthorPrefix + run.body.text("run"));
        }
    }
    const std::int64_t end = project.lastPosition();
    bool allTaken = true;
    std::string lines;
    std::int64_t position = after;
    auto flush = [&]() -> bool {
        if (lines.empty()) return true;
        say(trn("Sending work... {n} sent so far", "Sending work... {n} sent so far", out.sent),
            partOf(static_cast<double>(position - after), static_cast<double>(end - after)));
        Json answer;
        if (!ask("add", &lines, answer)) return false;
        lines.clear();
        const auto added = numberIn(answer, "added");
        out.sent += static_cast<int>(added);
        out.refused += static_cast<int>(numberIn(answer, "refused"));
        if (const Json* problems = answer.find("problems")) {
            for (const Json& problem : problems->items()) {
                addProblem(out.problems, problem.string());
                allTaken = false;
            }
        }
        // Nobody else added anything in between, so there is no need to get
        // our own records back.
        const auto last = numberIn(answer, "last");
        if (last == received + added) received = last;
        else received = -1;
        return (project.setPeerPosition(peer, {std::max<std::int64_t>(0, received), 0}) &&
                project.setPeerPosition(sentPeer, {0, allTaken ? position : 0})) ||
               fail(project.lastError());
    };
    for (;;) {
        std::vector<ProjectDatabase::StoredRecord> records;
        if (!project.recordsAfter(position, peer, records, kRecordsAtOnce)) {
            return fail(project.lastError());
        }
        for (const auto& item : records) {
            position = item.position;
            if (!all && !ours.count(item.record.author)) continue;
            lines += recordToJson(item.record).dump() + "\n";
            if (lines.size() >= kBytesAtOnce && !flush()) return false;
        }
        if (static_cast<std::int64_t>(records.size()) < kRecordsAtOnce) break;
    }
    if (!flush()) return false;
    // Skip what came from the server or from others the next time.
    position = std::max(position, end);
    return !allTaken || project.setPeerPosition(sentPeer, {0, position}) ||
           fail(project.lastError());
}

} // namespace verdad
