// Runs the server of the review page (web/review) with PHP on this computer,
// and checks that it and Verdad agree about everything.

#include "GreekTestText.h"

#include "project/Digest.h"
#include "project/FileUtils.h"
#include "project/GreekSource.h"
#include "project/HttpRequest.h"
#include "project/ProjectDatabase.h"
#include "project/ReviewServer.h"
#include "project/Reviewer.h"
#include "project/ZipFile.h"

#include <curl/curl.h>
#include <fcntl.h>
#include <signal.h>
#include <sqlite3.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace verdad;
namespace fs = std::filesystem;
using AddResult = ProjectDatabase::AddResult;

constexpr int kVerse = 41004003;  // Mark 4:3
const std::vector<int> kVerses = {41004001, 41004002, 41004003, 41004004};

int failures = 0;

void expect(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

/// PHP's own web server, with the page and an empty folder for its projects.
class Server {
public:
    /// Another script than the page's own may get the requests first.
    explicit Server(const fs::path& data, const std::string& script = "") : data_(data) {
        ::setenv("VERDAD_REVIEW_DATA", data.c_str(), 1);
        port_ = (script.empty() ? 20000 : 40000) + static_cast<int>(::getpid() % 20000);
        const std::string address = "127.0.0.1:" + std::to_string(port_);
        settings.url = "http://" + address + "/";
        process_ = ::fork();
        if (process_ == 0) {
            const int log = ::open((data.string() + ".log").c_str(),
                                   O_CREAT | O_WRONLY | O_APPEND, 0600);
            ::dup2(log, 1);
            ::dup2(log, 2);
            ::execl(VERDAD_PHP, "php", "-S", address.c_str(), "-t", VERDAD_REVIEW_PAGE,
                    script.empty() ? nullptr : script.c_str(), static_cast<char*>(nullptr));
            ::_exit(127);
        }
        for (int i = 0; i < 100; ++i) {
            HttpRequest request;
            request.url = settings.url;
            if (sendHttp(request).status == 200) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        expect(false, "the server should start");
    }
    ~Server() {
        ::kill(process_, SIGTERM);
        ::waitpid(process_, nullptr, 0);
    }

    /// Make the key as it is done when the page is installed.
    void makeKey() {
        const std::string command =
            std::string(VERDAD_PHP) + " " + VERDAD_REVIEW_PAGE + "/api.php > /dev/null";
        std::string error;
        expect(std::system(command.c_str()) == 0, "make the key");
        expect(readWholeFile(data_ / "key", settings.key, error), error);
        settings.key.pop_back();
    }

    ReviewServerSettings settings;

private:
    fs::path data_;
    int port_ = 0;
    pid_t process_ = -1;
};

/// Somebody's browser, which keeps its cookies.
class Browser {
public:
    explicit Browser(const std::string& url = "")
        : url_(url)
        , curl_(curl_easy_init(), curl_easy_cleanup) {
        curl_easy_setopt(curl_.get(), CURLOPT_COOKIEFILE, "");
        curl_easy_setopt(curl_.get(), CURLOPT_WRITEFUNCTION, +[](char* data, std::size_t size,
                                                                std::size_t count, void* out) {
            static_cast<std::string*>(out)->append(data, size * count);
            return size * count;
        });
    }

    std::string project;

    /// The status, and the answer in out.
    long ask(const std::string& what, const Json* contents, Json& out,
             const char* header = nullptr) {
        const std::string address = url_ + "api.php?do=" + what +
            (what.find("project=") == std::string::npos ? "&project=" + project : "");
        const std::string sent = contents ? contents->dump() : "";
        std::string body;
        curl_slist* headers = header ? curl_slist_append(nullptr, header) : nullptr;
        curl_easy_setopt(curl_.get(), CURLOPT_URL, address.c_str());
        curl_easy_setopt(curl_.get(), CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl_.get(), CURLOPT_WRITEDATA, &body);
        if (contents) {
            curl_easy_setopt(curl_.get(), CURLOPT_POSTFIELDSIZE, static_cast<long>(sent.size()));
            curl_easy_setopt(curl_.get(), CURLOPT_POSTFIELDS, sent.c_str());
        } else {
            curl_easy_setopt(curl_.get(), CURLOPT_HTTPGET, 1L);
        }
        const CURLcode result = curl_easy_perform(curl_.get());
        curl_slist_free_all(headers);
        expect(result == CURLE_OK, what + ": " + curl_easy_strerror(result));
        long status = 0;
        curl_easy_getinfo(curl_.get(), CURLINFO_RESPONSE_CODE, &status);
        std::string problem;
        out = Json();
        expect(Json::parse(body, out, problem), what + ": " + problem + body);
        return status;
    }

    Json get(const std::string& what) {
        Json out;
        const long status = ask(what, nullptr, out);
        expect(status == 200, what + ": " + out.text("error"));
        return out;
    }

    /// Send some texts.
    long post(const std::string& what, const std::map<std::string, std::string>& fields,
              Json& out) {
        Json request = Json::object();
        for (const auto& [name, value] : fields) request.set(name, value);
        return ask(what, &request, out);
    }

    long decide(int verse, const std::string& action, const std::string& about,
                const std::string& text, const std::string& note, Json& out,
                std::vector<Json> reasons = {}) {
        Json request = Json::object();
        request.set("verse", verse);
        request.set("action", action);
        request.set("about", about);
        request.set("text", text);
        request.set("note", note);
        request.set("reasons", Json::array(std::move(reasons)));
        return ask("decide", &request, out);
    }

    /// The cookies as a browser would store them.
    std::string cookies() const {
        curl_slist* list = nullptr;
        curl_easy_getinfo(curl_.get(), CURLINFO_COOKIELIST, &list);
        std::string out;
        for (const curl_slist* item = list; item; item = item->next) {
            out += item->data + std::string("\n");
        }
        curl_slist_free_all(list);
        return out;
    }

private:
    std::string url_;
    std::unique_ptr<CURL, void (*)(CURL*)> curl_;
};

using Browsers = std::map<std::string, Browser>;

/// One computer with Verdad.
struct Computer {
    const GreekSource& greek;
    ProjectInfo info;
    ReviewServerSettings settings;
    ProjectDatabase project;
    fs::path greekFile;  // for the server to pass on
    std::function<bool()> cancelled;
    SyncProgress progress = [](const std::string&, double) {};
    int runs = 0;

    Computer(const GreekSource& source, ProjectInfo which, ReviewServerSettings server)
        : greek(source), info(std::move(which)), settings(std::move(server)) {
        expect(project.create(":memory:", info.name, info.language), "make a project");
        expect(project.setSource(greek.version(),
                                 [this](int verse) { return greek.fingerprint(verse); }),
               "use the Greek text");
    }

    ReviewServer server() const { return ReviewServer(settings, info, cancelled); }

    ReviewServer::Exchange sync(std::vector<std::string> bibles = {"KJV"}) {
        ReviewServer::Exchange out;
        ReviewServer::Reference reference;
        reference.source = &greek;
        reference.sourceFile = greekFile;
        reference.installed = std::move(bibles);
        reference.text = [](const std::string& bible, int verse) {
            return bible + " <text> of " + std::to_string(verse);
        };
        ReviewServer at = server();
        expect(at.exchange(project, reference, progress, out),
               "sync: " + at.lastError());
        for (const auto& problem : out.problems) expect(false, "sync: " + problem);
        return out;
    }

    std::string draft(const std::string& text, int verse, int place = 1,
                      const std::vector<std::string>& answers = {}) {
        const std::string run = "r" + std::to_string(++runs) + "-" + randomUuid().substr(0, 8);
        Json body = Json::object();
        body.set("model", "writer-" + std::to_string(place));
        body.set("effort", place > 1 ? "low" : "");
        const auto record = makeDraft(run, verse, text, greek.fingerprint(verse), answers, place);
        expect(project.addAll({makeRun(run, "Lead", body), record}, "").ok,
               "add a draft: " + project.lastError());
        return record.id;
    }

    void check(const std::string& about, int verse, const std::string& author,
               const std::string& result, bool important) {
        Json body = Json::object();
        body.set("about", about);
        body.set("check", "test");
        body.set("version", "1");
        body.set("result", result);
        body.set("important", important);
        body.set("message", "Look at this");
        expect(project.add(makeRecord(RecordKind::Check, verse, author, body)) ==
                   AddResult::Added, "add a check");
    }
};

const Json& verseIn(const Json& chapter, int verse) {
    static const Json none;
    if (const Json* verses = chapter.find("verses")) {
        for (const Json& item : verses->items()) {
            if (item.find("verse")->integer() == verse) return item;
        }
    }
    expect(false, "the page has verse " + std::to_string(verse));
    return none;
}

// --- What both sides show to a person, in one form to compare -----------------------

std::string joined(const std::vector<std::string>& items) {
    std::string out;
    for (const auto& item : items) out += item + ",";
    return out;
}

std::string joined(const Json* items) {
    std::vector<std::string> out;
    if (items) for (const Json& item : items->items()) out.push_back(item.string());
    return joined(out);
}

std::string inVerdad(const Computer& computer, const std::string& person, int verse) {
    const Reviewer reviewer(const_cast<Computer&>(computer).project, computer.greek, person);
    const VerseReview look = reviewer.look(verse);
    std::string out = verseStateName(look.result.state) + (look.decided ? " decided" : "") +
                      (reviewer.items(verse, verse).at(0).waitsForMe ? " waits" : "") +
                      " approvals " + std::to_string(look.approvals.given) + "/" +
                      std::to_string(look.approvals.needed) + " hidden " +
                      std::to_string(look.hiddenDecisions) + " start " + look.startId + "\n";
    for (const auto& item : look.wordings) {
        out += item.id + "|" + item.text + "|" + item.author + "|" + item.madeAt +
               (item.isDraft ? "|draft" : "") + (item.rejected ? "|rejected" : "") + "|" +
               joined(item.acceptedBy);
        for (const auto& problem : item.problems) {
            out += (problem.serious ? "!" : "?") + problem.message;
        }
        out += "\n";
    }
    static const std::map<VerseRemark::Kind, std::string> kinds = {
        {VerseRemark::Kind::Flag, "flag"},           {VerseRemark::Kind::Rejection, "reject"},
        {VerseRemark::Kind::Comment, "comment"},     {VerseRemark::Kind::FinalDecision, "final"},
        {VerseRemark::Kind::WithDecision, "decision"},
    };
    for (const auto& item : look.remarks) {
        out += kinds.at(item.kind) + "|" + item.author + "|" + item.text + "|" +
               joined(item.reasons) + "\n";
    }
    return out;
}

std::string onPage(const Json& item) {
    auto is = [](const Json& json, const char* name) {
        const Json* value = json.find(name);
        return value && value->boolean();
    };
    std::string out = item.text("state") + (is(item, "decided") ? " decided" : "") +
                      (is(item, "waits") ? " waits" : "") + " approvals " +
                      std::to_string(item.find("approvals")->items().at(0).integer()) + "/" +
                      std::to_string(item.find("approvals")->items().at(1).integer()) + " hidden " +
                      std::to_string(item.find("hidden")->integer()) + " start " +
                      item.text("start") + "\n";
    for (const Json& wording : item.find("wordings")->items()) {
        out += wording.text("id") + "|" + wording.text("text") + "|" + wording.text("author") +
               "|" + wording.text("made_at") + (is(wording, "draft") ? "|draft" : "") +
               (is(wording, "rejected") ? "|rejected" : "") + "|" +
               joined(wording.find("accepted_by"));
        for (const Json& problem : wording.find("problems")->items()) {
            out += (is(problem, "serious") ? "!" : "?") + problem.text("message");
        }
        out += "\n";
    }
    for (const Json& remark : item.find("remarks")->items()) {
        out += remark.text("kind") + "|" + remark.text("author") + "|" + remark.text("text") +
               "|" + joined(remark.find("reasons")) + "\n";
    }
    return out;
}

// --- Tests ------------------------------------------------------------------------

void testAccess(Server& server, const GreekSource& greek, Browsers& people) {
    Computer a(greek, {randomUuid(), "Test", "gn"}, server.settings);
    ReviewServer::Status status;
    ReviewServer noKey = a.server();
    expect(!noKey.look(status), "nobody gets in without a key: " + noKey.lastError());
    a.settings.key = "x";
    expect(!a.server().look(status), "a server without a key accepts none");
    server.makeKey();
    ReviewServer wrong = a.server();
    expect(!wrong.look(status) && wrong.lastError().find("key") != std::string::npos,
           "a wrong key: " + wrong.lastError());

    a.settings.key = server.settings.key;
    ReviewServer good = a.server();
    expect(good.look(status) && !status.isThere, "the project isn't there yet");
    expect(good.publish(greek, {{"KJV", "King James Version", "Public domain"}}, status) &&
               status.isThere && status.bibles.size() == 1 &&
               status.bibles[0].title == "King James Version",
           "put it there: " + good.lastError());

    // Whoever has the key becomes an administrator.
    std::string link;
    expect(!wrong.makeAdministrator("Lead", link), "not without the key");
    expect(!good.makeAdministrator("run:x", link), "a name that can't be used");
    expect(good.makeAdministrator("Lead", link), "an administrator: " + good.lastError());
    const std::string start = a.settings.url + "#";
    expect(link.compare(0, start.size(), start) == 0, "the link has the address");
    link = link.substr(start.size());
    for (const char* name : {"Lead", "Ana", "Beto"}) {
        people.emplace(name, Browser(a.settings.url));
    }
    Browser& lead = people.at("Lead");
    Json answer;
    expect(lead.ask("start", nullptr, answer) == 401 &&
               lead.ask("show&chapter=41004", nullptr, answer) == 401 &&
               lead.ask("users", nullptr, answer) == 401,
           "nobody sees anything without signing in");
    expect(lead.post("welcome", {{"link", "welcome.abc"}}, answer) == 401 &&
               lead.post("welcome", {{"link", ""}}, answer) == 401 &&
               lead.post("password", {{"link", "welcome.abc"}, {"password", "long enough"}},
                         answer) == 401,
           "a link that nobody made");
    expect(lead.post("welcome", {{"link", link}}, answer) == 200 &&
               answer.text("name") == "Lead", "the link belongs to a name");
    expect(lead.post("enter", {{"name", "Lead"}, {"password", ""}}, answer) == 401,
           "no password yet");
    expect(lead.post("password", {{"link", link}, {"password", "short"}}, answer) == 400,
           "a password that is too short");
    expect(lead.post("password", {{"link", link}, {"password", "of the lead"}}, answer) == 200 &&
               answer.text("person") == "Lead" && answer.find("admin")->boolean() &&
               answer.text("project") == a.info.id,
           "choosing a password signs in: " + answer.dump());
    expect(lead.cookies().find("#HttpOnly_127.0.0.1") == 0, "scripts can't read the cookie");
    expect(lead.post("password", {{"link", link}, {"password", "another one"}}, answer) == 401,
           "the link works once");

    // An administrator adds the others.
    for (const char* name : {"Ana", "Beto"}) {
        expect(lead.post("user", {{"action", "add"}, {"name", name}}, answer) == 200,
               "add a user: " + answer.dump());
        Json value;
        expect(people.at(name).post("password", {{"link", answer.text("link")},
                                                 {"password", std::string("I am ") + name}},
                                    value) == 200 && !value.find("admin")->boolean(),
               "a new user signs in: " + value.dump());
    }
    expect(lead.post("user", {{"action", "add"}, {"name", "ana"}}, answer) == 409,
           "nobody is added twice");
    expect(lead.post("user", {{"action", "add"}, {"name", " "}}, answer) == 400 &&
               lead.post("user", {{"action", "link"}, {"name", "Nobody"}}, answer) == 404 &&
               lead.post("user", {{"action", "x"}, {"name", "Ana"}}, answer) == 400 &&
               lead.post("user", {{"action", "remove"}, {"name", "lead"}}, answer) == 400 &&
               lead.post("user", {{"action", "reviewer"}, {"name", "Lead"}}, answer) == 400,
           "what an administrator can't do");
    Browser& ana = people.at("Ana");
    expect(ana.ask("users", nullptr, answer) == 403 &&
               ana.post("user", {{"action", "admin"}, {"name", "Ana"}}, answer) == 403,
           "a reviewer can't manage users");
    expect(ana.ask("records", nullptr, answer) == 403 &&
               ana.post("administrator", {{"name", "Ana"}}, answer) == 403,
           "a reviewer can't do what Verdad does");

    // Passwords.
    Browser other(a.settings.url);
    expect(other.post("enter", {{"name", "Ana"}, {"password", "I am Beto"}}, answer) == 401 &&
               other.ask("start", nullptr, answer) == 401, "a wrong password");
    expect(other.post("enter", {{"name", " ana "}, {"password", "I am Ana"}}, answer) == 200 &&
               answer.text("person") == "Ana", "the right one: " + answer.dump());
    expect(ana.post("password", {{"old", "I am"}, {"password", "long enough"}}, answer) == 403,
           "the old password has to be right");
    expect(ana.post("password", {{"old", "I am Ana"}, {"password", "long enough"}}, answer) == 200,
           "change a password");
    expect(ana.get("start").text("person") == "Ana" &&
               other.ask("start", nullptr, answer) == 401,
           "a new password ends what else was signed in");
    expect(other.post("enter", {{"name", "Ana"}, {"password", "I am Ana"}}, answer) == 401,
           "the old password doesn't work any more");
    const Json empty = Json::object();
    expect(ana.ask("leave", &empty, answer, "Sec-Fetch-Site: cross-site") == 403 &&
               ana.ask("start", nullptr, answer) == 200, "requests from other sites");
    expect(ana.ask("leave", &empty, answer) == 200 && ana.ask("start", nullptr, answer) == 401,
           "sign out");
    expect(ana.post("enter", {{"name", "Ana"}, {"password", "long enough"}}, answer) == 200,
           "and in again");

    // Somebody who comes and goes.
    expect(lead.post("user", {{"action", "add"}, {"name", "Eva"}}, answer) == 200, "add Eva");
    const std::string first = answer.text("link");
    expect(lead.post("user", {{"action", "link"}, {"name", "Eva"}}, answer) == 200, "a new link");
    const std::string second = answer.text("link");
    expect(other.post("welcome", {{"link", first}}, answer) == 401,
           "a new link takes the place of the old one");
    expect(other.post("password", {{"link", second}, {"password", "I am Eva"}}, answer) == 200,
           "Eva signs in");
    expect(lead.post("user", {{"action", "admin"}, {"name", "Eva"}}, answer) == 200 &&
               other.ask("users", nullptr, answer) == 200 && answer.find("users")->size() == 4,
           "Eva is an administrator");
    expect(lead.post("user", {{"action", "reviewer"}, {"name", "Eva"}}, answer) == 200 &&
               other.ask("users", nullptr, answer) == 403, "Eva is a reviewer again");
    expect(lead.post("user", {{"action", "remove"}, {"name", "Eva"}}, answer) == 200 &&
               answer.find("users")->size() == 3 &&
               other.ask("start", nullptr, answer) == 401 &&
               other.post("enter", {{"name", "Eva"}, {"password", "I am Eva"}}, answer) == 401,
           "Eva is gone");
}

/// Somebody uses Verdad without the key, with their name and password.
void testSigningIn(Server& server, const GreekSource& greek, const fs::path& greekFile,
                   Browser& lead) {
    Computer a(greek, {randomUuid(), "Shared", "gn"}, server.settings);
    ReviewServer::Status status;
    expect(a.server().publish(greek, {{"KJV", "King James Version", ""}}, status) &&
               status.manages && status.source.empty(), "put it there");
    const auto d1 = a.draft("one", 41004001);
    a.draft("two", 41004002);
    a.sync();

    ReviewServerSettings anas{server.settings.url, "", "", ""};
    ReviewServer visitor(anas, a.info);
    expect(!visitor.look(status) && !visitor.signIn("Ana", "I am Beto", anas) &&
               !anas.isComplete(), "a wrong password: " + visitor.lastError());
    expect(visitor.signIn(" ana ", "long enough", anas) && anas.isComplete() &&
               anas.person == "Ana" && anas.key.empty(),
           "sign in: " + visitor.lastError());

    // Get the project from the server.
    ReviewServer hers(anas, a.info);
    std::map<std::string, std::string> projects;
    expect(hers.projects(projects) && projects[a.info.id] == "Shared", "the list of projects");
    ProjectCopy copy;
    const SyncProgress quiet = [](const std::string&, double) {};
    expect(!hers.download(copy, quiet) && hers.lastError().find("key") != std::string::npos,
           "the server doesn't have the source text yet: " + hers.lastError());
    a.greekFile = greekFile;
    expect(a.sync().source && !a.sync().source, "it is sent once");
    std::string data;
    std::string error;
    expect(readWholeFile(greekFile, data, error) && hers.download(copy, quiet) &&
               copy.greek == data && copy.info.id == a.info.id && copy.info.name == "Shared" &&
               copy.info.language == "gn" && copy.records.empty(),
           "get the project: " + hers.lastError());

    // She gets everything, and sends her own work only.
    Computer b(greek, a.info, anas);
    b.greekFile = greekFile;
    auto done = b.sync();
    expect(done.received == 4 && done.sent == 0 && done.chapters == 0 && !done.source,
           "she gets all the work");
    expect(b.project.setting(kOthersManage) == "yes" && a.project.setting(kOthersManage).empty(),
           "who may decide for everybody");
    Reviewer ana(b.project, greek, "Ana");
    expect(ana.approve(41004001, d1, "one", {}), ana.lastError());
    expect(Reviewer(b.project, greek, "Beto").approve(41004001, d1, "one!", {}), "somebody else");
    b.draft("three", 41004003);  // by "Lead", as if it came in a synced folder
    done = b.sync();
    expect(done.sent == 1 && done.refused == 0, "only her own work is sent");
    done = b.sync();
    expect(done.sent == 0 && done.received == 0, "and only once");
    done = a.sync();
    expect(done.received == 1 && done.receivedByAuthor["Ana"] == 1 &&
               a.project.verseResult(41004001).state == VerseState::Approved,
           "her decision arrives");

    // A final decision waits until she is an administrator.
    expect(ana.decideFinally(41004002, "", "two!", "So be it"), ana.lastError());
    done = b.sync();
    expect(done.sent == 0 && done.refused == 1 && done.problems.empty(), "no final decisions");
    done = b.sync();
    expect(done.refused == 0, "it isn't sent again and again");

    // What another program than Verdad could try.
    auto post = [&](const std::string& what, const std::string& contents) {
        HttpRequest request;
        request.url = server.settings.url + "api.php?do=" + what +
                      (what.find("project=") == std::string::npos ? "&project=" + a.info.id : "");
        request.headers = {"X-Verdad-Session: " + anas.session};
        request.post = true;
        request.content = contents;
        return sendHttp(request);
    };
    auto sends = [&](const ProjectRecord& record) {
        Json answer;
        expect(Json::parse(post("add", recordToJson(record).dump()).body, answer, error), error);
        return answer.find("added") && answer.find("added")->integer() == 1;
    };
    Json body = Json::object();
    body.set("text", "Hello");
    expect(sends(makeRecord(RecordKind::Comment, kVerse, "Ana", body)), "her own comment");
    expect(!sends(makeRecord(RecordKind::Comment, kVerse, "Beto", body)), "in another name");
    Json accept = Json::object();
    accept.set("action", "accept");
    accept.set("about", d1);
    accept.set("source", greek.fingerprint(41004001));
    Reviewer leads(a.project, greek, "Lead");
    expect(leads.approve(41004001, d1, "one", {}), leads.lastError());
    a.sync();
    const std::string hisDecision = a.project.recordsForVerse(41004001).back().id;
    expect(!sends(makeRecord(RecordKind::Review, 41004001, "Ana", accept, {hisDecision})),
           "in place of somebody else's decision");
    const auto run = a.project.liveRecords(RecordKind::Run).front().body.text("run");
    expect(!sends(makeDraft(run, 41004004, "four", greek.fingerprint(41004004))),
           "a draft in somebody else's run");
    Json model = Json::object();
    model.set("model", "hers");
    expect(sends(makeRun("hers-1", "Ana", model)) &&
               sends(makeDraft("hers-1", 41004004, "four", greek.fingerprint(41004004))),
           "a draft of her own");
    Json policy = Json::object();
    policy.set("reviewers", 1);
    expect(!sends(makeRecord(RecordKind::Policy, 0, "Ana", policy)), "the number of reviewers");
    expect(post("chapter", "{\"chapter\":41004,\"mark\":\"x\",\"verses\":{}}").status == 403 &&
               post("putsource&mark=x", "x").status == 403 &&
               post("administrator", "{\"name\":\"Ana\"}").status == 403 &&
               post("status", "{\"info\":{\"name\":\"Hers\"}}").status == 403 &&
               post("status&project=" + randomUuid(), "{\"create\":true}").status == 404,
           "what only administrators can do");

    // An administrator without the key.
    Json answer;
    expect(lead.post("user", {{"action", "admin"}, {"name", "Ana"}}, answer) == 200, "promote");
    done = b.sync();
    expect(done.sent == 1 && done.refused == 0 && b.project.setting(kOthersManage).empty(),
           "her final decision is sent now");
    a.sync();
    expect(a.project.verseResult(41004002).text == "two!", "and it arrives");
    expect(hers.publish(greek, {{"KJV", "KJV", ""}, {"RVG", "RVG", ""}}, status) &&
               status.bibles.size() == 2 && b.sync({"KJV", "RVG"}).chapters > 0,
           "she chooses the Bibles: " + hers.lastError());
    ReviewServer another(anas, {randomUuid(), "Another", "gn"});
    expect(!(another.publish(greek, {}, status) && status.isThere),
           "a new project needs the key");
    HttpRequest damaged;
    damaged.url = server.settings.url + "api.php?do=putsource&edition=1&mark=x&size=1&packed=" +
                  sha1Hex("x") + "&project=" + a.info.id;
    damaged.headers = {"X-Verdad-Key: " + server.settings.key};
    damaged.headers.push_back("Content-Type: multipart/form-data; boundary=b");
    damaged.post = true;
    damaged.content = "--b\r\nContent-Disposition: form-data; name=\"piece\"; filename=\"p\"\r\n"
                      "\r\nx\r\n--b--\r\n";
    expect(sendHttp(damaged).status == 400 && hers.download(copy, quiet) && copy.greek == data,
           "a damaged file doesn't take the place of a good one");

    // A session ends with a new password.
    expect(lead.post("user", {{"action", "reviewer"}, {"name", "Ana"}}, answer) == 200, "demote");
    expect(lead.post("user", {{"action", "link"}, {"name", "Ana"}}, answer) == 200, "a new link");
    const std::string link = answer.text("link");
    expect(hers.look(status) && !status.manages, "still signed in");
    Browser fresh(server.settings.url);
    expect(fresh.post("password", {{"link", link}, {"password", "long enough"}}, answer) == 200,
           "the same password again");
    expect(!hers.look(status) && hers.lastError().find("Sign in again") != std::string::npos,
           "she has to sign in again: " + hers.lastError());
}

/// A newer source text reaches everybody, and an older one doesn't take its
/// place. The newer one has glosses in two languages.
void testNewerGreek(Server& server, const GreekSource& old, const fs::path& oldFile,
                    const GreekSource& greek, const fs::path& greekFile, Browser& lead) {
    const auto word = greek.words(kVerse).at(0);
    expect(old.edition() == 1 && greek.edition() == 2, "the editions");
    expect(word.shortGloss("es") == "o\xC3\xADr" && word.shortGloss("en") == "to hear" &&
               word.shortGloss("gn") == "to hear" && word.gloss == "I hear, listen",
           "a gloss in the language, or else in English");
    expect(old.words(kVerse).at(0).shortGloss("es") == "to hear", "an older file has only one");
    const auto lexeme = greek.lexemes().at(0);
    expect(lexeme.meaning("es") == "o\xC3\xADr" && lexeme.meaning("en") == "I hear, listen" &&
               lexeme.meaning("gn") == "I hear, listen" &&
               old.lexemes().at(0).meaning("es") == "to hear",
           "the word list has the meaning in the language, or else the definition");
    std::string data;
    std::string oldData;
    std::string error;
    expect(readWholeFile(greekFile, data, error) && readWholeFile(oldFile, oldData, error), error);

    // The server gets the newer one from the first who has it.
    const ProjectInfo info{randomUuid(), "Newer", "gn"};
    Computer a(old, info, server.settings);
    a.greekFile = oldFile;
    ReviewServer::Status status;
    expect(a.server().publish(old, {{"KJV", "King James Version", ""}}, status), "put it there");
    a.draft("one", kVerse);
    auto done = a.sync();
    expect(done.source && done.chapters == 1 && done.newSource.empty(), "the older one");
    Computer b(greek, info, server.settings);
    b.greekFile = greekFile;
    done = b.sync();
    expect(done.source && done.chapters == 1 && done.newSource.empty(), "the newer one");
    expect(b.server().look(status) && status.sourceEdition == 2 &&
               status.source == sha1Hex(data), "the server has it");

    // The page gets the glosses in both languages and the definition.
    lead.project = info.id;
    auto shown = [&] {
        return verseIn(lead.get("show&chapter=41004"), kVerse).find("words")->items().at(0);
    };
    expect(shown().items().at(1).string() == "to hear" && shown().items().at(3).text("es") ==
               "o\xC3\xADr" && shown().items().at(3).text("definition") == "I hear, listen",
           "both glosses: " + shown().dump());
    expect(lead.get("start").find("glossTerms")->text("es") == "CC BY-SA", "their license");

    // Whoever has the older one gets the newer one, and changes nothing there.
    a.draft("two", 41004001);
    done = a.sync();
    expect(done.newSource == data && done.newSourceTrouble.empty() && done.sent == 2 &&
               !done.source && done.chapters == 0, "it arrives with the work");
    ReviewServerSettings anas{server.settings.url, "", "", ""};
    expect(ReviewServer(anas, info).signIn("Ana", "long enough", anas), "Ana signs in");
    Computer c(old, info, anas);
    c.greekFile = oldFile;
    expect(c.sync().newSource == data, "also for a reviewer");
    a.draft("three", 41004002);
    ReviewServer::Exchange stopped;
    ReviewServer::Reference reference;
    reference.source = &old;
    reference.sourceFile = oldFile;
    bool stop = false;
    ReviewServer stopping(server.settings, info, [&] { return stop; });
    expect(stopping.exchange(a.project, reference, [&](const std::string& text, double) {
               stop = stop || text.find("Getting the Greek") != std::string::npos;
           }, stopped) && stopped.sent == 2 && stopped.newSource.empty() &&
               !stopped.newSourceTrouble.empty(),
           "if it can't be fetched, the work is there all the same");

    // Another file of the same edition doesn't take its place either.
    const fs::path other = greekFile.parent_path() / "other.sqlite3";
    expect(writeWholeFile(other, data + std::string(100, '\0'), error), error);
    Computer d(greek, info, server.settings);
    d.greekFile = other;
    done = d.sync();
    expect(!done.source && done.newSource.empty() && done.chapters == 0, "the same edition");

    // The page was updated after it got the text.
    sqlite3* file = nullptr;
    const fs::path stored = greekFile.parent_path() / "projects" / (info.id + ".sqlite3");
    expect(sqlite3_open(stored.c_str(), &file) == SQLITE_OK &&
               sqlite3_exec(file, "DELETE FROM settings WHERE key = 'source_edition'", nullptr,
                            nullptr, nullptr) == SQLITE_OK, "forget the edition");
    sqlite3_close(file);
    expect(b.server().look(status) && status.sourceEdition == 0 && b.sync().source &&
               b.server().look(status) && status.sourceEdition == 2 && !b.sync().source,
           "it learns the edition once");

    // A version of Verdad that doesn't know about editions or other languages.
    auto post = [&](const std::string& what, const std::string& contents) {
        HttpRequest request;
        request.url = server.settings.url + "api.php?do=" + what + "&project=" + info.id;
        request.headers = {"X-Verdad-Key: " + server.settings.key};
        request.post = true;
        request.content = contents;
        return sendHttp(request);
    };
    const std::string packed = gzipped(oldData);
    expect(post("putsource&mark=" + sha1Hex(oldData) + "&packed=" + sha1Hex(packed) + "&size=" +
                std::to_string(packed.size()) + "&from=0", "").body.find("\"done\":true") !=
               std::string::npos && b.server().look(status) && status.source == sha1Hex(data),
           "it can't bring back the older text");
    auto chapter = [&](const std::string& source) {
        return "{\"chapter\":41004,\"mark\":\"old\",\"verses\":{\"41004003\":{\"source\":\"" +
               source + "\",\"words\":[[\"x\",\"to listen\",\"G191\"]],\"bibles\":{\"RVG\":\"Oid\"}}}}";
    };
    expect(post("chapter", chapter(greek.fingerprint(kVerse))).status == 200 &&
               shown().items().at(3).text("es") == "o\xC3\xADr" &&
               verseIn(lead.get("show&chapter=41004"), kVerse).find("bibles")->text("RVG") ==
                   "Oid",
           "its chapters keep the glosses");
    expect(post("chapter", chapter("tr1894:00000000")).status == 200 &&
               shown().items().at(1).string() == "to listen",
           "but not if the text is another one");
    expect(b.sync().chapters == 1 && shown().items().at(3).text("es") == "o\xC3\xADr",
           "and the newer Verdad sends them again");
}

/// The source text is big, and connections break. The page is asked through a
/// script here that loses every other request or answer.
void testBreaking(Server& server, const GreekSource& greek, const fs::path& directory) {
    std::string error;
    const std::string script = (directory / "breaking.php").string();
    const fs::path count = directory / "count";
    expect(writeWholeFile(script, R"(<?php
$do = $_GET['do'] ?? '';
if ($do === 'source' || $do === 'putsource') {
    $n = (int)@file_get_contents(')" + count.string() + R"(') + 1;
    file_put_contents(')" + count.string() + R"(', $n);
    if ($n % 4 === 1) {
        http_response_code(503);
        return true;
    }
    if ($n % 4 === 3) {
        ob_start(function () { http_response_code(503); return ''; });
    }
}
if ($do === '') return false;
require ')" VERDAD_REVIEW_PAGE R"(/api.php';
)", error), error);
    Server breaking(directory / "projects", script);
    breaking.settings.key = server.settings.key;

    // Something that can't be packed any smaller, for five pieces.
    std::mt19937 random(7);
    std::string big(900 * 1000, '\0');
    for (char& letter : big) letter = static_cast<char>(random());
    const fs::path file = directory / "big";
    expect(writeWholeFile(file, big, error), error);

    Computer a(greek, {randomUuid(), "Broken", "gn"}, breaking.settings);
    ReviewServer::Status status;
    expect(a.server().publish(greek, {}, status), "put it there");
    a.draft("one", 41004001);
    a.greekFile = file;

    // The user stops it on the way. The work is there already.
    double last = 0;
    bool forward = true;
    a.progress = [&](const std::string& text, double part) {
        if (text.find("whole Greek") == std::string::npos) return;
        forward = forward && part >= 0 && part <= 1;
        last = part;
    };
    a.cancelled = [&] { return last > 0.5; };
    auto done = a.sync();
    expect(done.sent == 2 && !done.source && !done.sourceLeft.empty() && forward,
           "stop on the way: " + done.sourceLeft);
    a.cancelled = {};
    expect(a.server().look(status) && status.source.empty(), "it isn't complete");

    // The next sync goes on from there.
    double first = -1;
    a.progress = [&](const std::string& text, double part) {
        if (text.find("whole Greek") != std::string::npos && part > 0 && first < 0) first = part;
    };
    done = a.sync();
    expect(done.source && done.sourceLeft.empty() && first > 0.3, "go on from there");
    expect(!a.sync().source, "and then it is complete");
    for (const auto& item : fs::directory_iterator(directory / "projects")) {
        expect(item.path().extension() != ".part", "nothing is left over");
    }

    ProjectCopy copy;
    ReviewServer other(breaking.settings, a.info);
    last = -1;
    expect(other.download(copy, [&](const std::string&, double part) {
               forward = forward && part >= last;
               last = part;
           }) && copy.greek == big && forward && last > 0.9,
           "get it in pieces: " + other.lastError());
}

/// The last test, because it locks this computer out.
void testGuessing(const std::string& url) {
    Browser browser(url);
    Json answer;
    int guesses = 0;
    while (guesses < 30 &&
           browser.post("enter", {{"name", "Nobody"}, {"password", "x"}}, answer) == 401) {
        ++guesses;
    }
    expect(guesses > 5 && guesses <= 20, "guesses: " + std::to_string(guesses));
    expect(browser.post("enter", {{"name", "Ana"}, {"password", "long enough"}}, answer) == 429,
           "guessing is slowed down");
}

void testRoundTrip(Server& server, const GreekSource& greek, Browser& ana) {
    Computer a(greek, {randomUuid(), "Guaran\xC3\xAD Bible", "gn"}, server.settings);
    ReviewServer::Status status;
    ReviewServer at = a.server();
    expect(at.publish(greek, {{"KJV", "King James Version", ""}, {"RVG", "Reina", "(c)"}},
                      status), at.lastError());
    const auto d1 = a.draft("Pehendu, og\xCC\x83" "e ha'e.", kVerse);
    a.check(d1, kVerse, "run:r1-x", "warn", false);
    Json term = Json::object();
    term.set("strong", "G191");
    term.set("wording", "hendu");
    term.set("status", "approved");
    expect(a.project.add(makeRecord(RecordKind::Term, 0, "Lead", term)) == AddResult::Added,
           "add a term");
    auto done = a.sync();
    expect(done.sent == 4 && done.chapters == 1 && done.received == 0, "the first sync");
    done = a.sync();
    expect(done.sent == 0 && done.chapters == 0 && done.received == 0, "nothing new");

    ana.project = a.info.id;
    const Json start = ana.get("start");
    expect(start.text("name") == a.info.name && start.find("chapters")->size() == 1 &&
               start.find("chapters")->items()[0].find("waiting")->integer() == 1,
           "one verse waits: " + start.dump());
    const Json chapter = ana.get("show&chapter=41004");
    const Json& verse = verseIn(chapter, kVerse);
    expect(chapter.find("verses")->size() == kVerses.size(), "the whole chapter is there");
    expect(verse.find("words")->items().at(0).items().at(1).string() == "to hear",
           "the Greek has its glosses");
    expect(verse.find("bibles")->text("KJV") == "KJV <text> of 41004003" &&
               !verse.find("bibles")->has("RVG"),
           "the Bibles that are on this computer");
    expect(chapter.find("terms")->find("G191")->items()[0].text("wording") == "hendu",
           "the agreed words");

    // The page cleans text the way Verdad does, so this is the same wording.
    Json now;
    expect(ana.decide(kVerse, "approve", d1, "  Pehendu,  og\xCC\x83" "e ha\xE2\x80\x99" "e.\n",
                      "", now) == 200 && now.text("state") == "approved",
           "approve on the page: " + now.dump());
    done = a.sync();
    expect(done.received == 1 && done.receivedByAuthor["Ana"] == 1 && done.sent == 0,
           "her decision arrives");
    const auto review = a.project.recordsForVerse(kVerse).back();
    expect(review.body.text("action") == "accept" && review.author == "Ana" &&
               a.project.verseResult(kVerse).state == VerseState::Approved,
           "as if it was made in Verdad");

    expect(ana.decide(kVerse, "approve", "", " ", "", now) == 400, "an empty wording");
    expect(ana.decide(kVerse, "flag", d1, "", "", now) == 400, "a question needs a note");
    expect(ana.decide(kVerse, "settle", d1, "x", "x", now) == 403,
           "a reviewer makes no final decisions");
    expect(ana.decide(kVerse, "approve", randomUuid(), "x", "", now) == 400, "unknown wording");
    expect(ana.decide(41009001, "approve", "", "x", "", now) == 404, "a verse that isn't there");
    expect(ana.decide(kVerse, "flag", d1, "", "\xFF", now) == 400, "damaged text");

    // Another computer gets everything, also Bibles that the first one lacks.
    Computer b(greek, a.info, server.settings);
    done = b.sync({"KJV", "RVG"});
    expect(done.received == 5 && done.sent == 0 && done.chapters == 1,
           "the second computer gets all of it and adds a Bible");
    done = a.sync();
    expect(done.chapters == 0, "a computer without that Bible leaves it alone");
    expect(verseIn(ana.get("show&chapter=41004"), kVerse).find("bibles")->has("RVG"),
           "both Bibles are shown");

    // Work from both computers and the page at once.
    const auto d2 = a.draft("one", 41004001);
    const auto d3 = b.draft("two", 41004002);
    b.sync();
    a.sync();
    b.sync();
    expect(ana.decide(41004001, "approve", d1, "one", "", now) == 400, "wording of another verse");
    expect(ana.decide(41004001, "approve", d2, "one!", "Louder", now, {"style"}) == 200, "edit");
    a.sync();
    b.sync();
    for (const int v : kVerses) {
        expect(a.project.verseResult(v) == b.project.verseResult(v), "both have the same");
    }
    expect(a.project.verseResult(41004001).text == "one!" && a.project.recordsForVerse(41004002)
                   .size() == 1 && !d3.empty(), "nothing is missing");

    // The server's file is lost. Nothing else is.
    fs::remove(fs::path(::getenv("VERDAD_REVIEW_DATA")) / (a.info.id + ".sqlite3"));
    expect(at.look(status) && !status.isThere, "it is gone");
    expect(at.publish(greek, {{"KJV", "King James Version", ""}}, status), at.lastError());
    std::vector<ProjectDatabase::StoredRecord> all;
    a.project.recordsAfter(0, "", all);
    done = a.sync();
    expect(done.sent == static_cast<int>(all.size()) && done.received == 0 && done.chapters == 1,
           "everything goes there again");
}

bool act(Reviewer& reviewer, const std::string& action, int verse, const std::string& base,
         const std::string& text, const ReviewNote& note) {
    if (action == "approve") return reviewer.approve(verse, base, text, note);
    if (action == "flag") return reviewer.flag(verse, base, note);
    if (action == "reject") return reviewer.reject(verse, base, note);
    if (action == "settle") return reviewer.decideFinally(verse, base, text, note.text);
    return reviewer.comment(verse, base, note.text);
}

/// The record that Verdad itself would make, in a copy of the project.
ProjectRecord madeInVerdad(Computer& computer, const std::string& person,
                           const std::string& action, int verse, const std::string& base,
                           const std::string& text, const ReviewNote& note) {
    std::vector<ProjectDatabase::StoredRecord> stored;
    computer.project.recordsAfter(0, "", stored);
    std::vector<ProjectRecord> records;
    for (auto& item : stored) records.push_back(std::move(item.record));
    ProjectDatabase copy;
    expect(copy.create(":memory:", "Copy", computer.info.language) &&
               copy.addAll(records, "").ok, "copy the project");
    Reviewer reviewer(copy, computer.greek, person);
    expect(act(reviewer, action, verse, base, text, note), reviewer.lastError());
    return copy.recordsForVerse(verse).back();
}

void testRules(Server& server, const GreekSource& greek, Browsers& browsers, unsigned seed) {
    std::mt19937 random(seed);
    auto pick = [&](std::size_t count) { return random() % count; };
    auto chance = [&](int percent) { return static_cast<int>(random() % 100) < percent; };
    const std::vector<std::string> texts = {"one two three", "one two four", "one", "1", "0",
                                            "og\xCC\x83" "a ha\xE2\x80\x99" "e"};
    const std::vector<std::string> people = {"Ana", "Beto", "Lead"};

    Computer a(greek, {randomUuid(), "Rules", "gn"}, server.settings);
    ReviewServer::Status status;
    expect(a.server().publish(greek, {}, status), "put it there");
    for (auto& [name, browser] : browsers) browser.project = a.info.id;
    if (chance(50)) {
        Json policy = Json::object();
        policy.set("reviewers", static_cast<int>(1 + pick(3)));
        policy.set("reviewers_flagged", static_cast<int>(1 + pick(3)));
        a.project.changePolicy("Lead", policy);
    }
    // The page only has chapters in which there is work.
    a.draft("four", kVerses[3]);
    a.sync();
    for (int step = 0; step < 60 && failures == 0; ++step) {
        const int verse = kVerses[pick(3)];
        const std::string person = people[pick(people.size())];
        const VerseReview look = Reviewer(a.project, greek, person).look(verse);
        const std::string base =
            look.wordings.empty() ? "" : look.wordings[pick(look.wordings.size())].id;
        const std::string text =
            chance(50) && look.wording(base) ? look.wording(base)->text : texts[pick(texts.size())];
        const int what = static_cast<int>(pick(100));
        const std::string action = what < 65 ? "approve" : what < 73 ? "flag"
                                 : what < 90 ? "reject" : what < 94 ? "comment" : "settle";
        if (what < 20) {
            std::vector<std::string> answers;
            for (const auto& decision : liveDecisions(a.project.recordsForVerse(verse))) {
                if (decision.body.text("action") == "reject") answers.push_back(decision.id);
            }
            const int place = static_cast<int>(1 + pick(3));
            const auto id = a.draft(texts[pick(texts.size())], verse, place, answers);
            if (chance(30)) {
                a.check(id, verse, "run:check", chance(60) ? "fail" : "warn", chance(70));
            }
        } else if (chance(50)) {
            Reviewer reviewer(a.project, greek, person);
            act(reviewer, action, verse, base, text, {"A note", {}});
        } else {
            // On the page, which has to know this wording first.
            a.sync();
            Json now;
            const ProjectRecord same = madeInVerdad(a, person, action, verse, base, text,
                                                    {"Hm", {"meaning"}});
            const long result =
                browsers.at(person).decide(verse, action, base, text, "Hm", now, {"meaning"});
            if (action == "settle" && person != "Lead") {
                expect(result == 403, "only an administrator makes final decisions");
                continue;
            }
            expect(result == 200, action + ": " + now.text("error"));
            if (result != 200) return;
            a.sync();
            const ProjectRecord made = a.project.recordsForVerse(verse).back();
            expect(made.kind == same.kind && made.body == same.body &&
                       made.replaces == same.replaces && made.author == same.author,
                   "the same record as in Verdad:\n" + recordToJson(made).dump() + "\n" +
                       recordToJson(same).dump());
            expect(onPage(now) == inVerdad(a, person, verse),
                   "the answer to " + action + "\npage: " + onPage(now) + "Verdad: " +
                       inVerdad(a, person, verse));
        }
        if (step % 5 != 4) continue;
        a.sync();
        for (const auto& name : people) {
            const Json chapter = browsers.at(name).get("show&chapter=41004");
            int waiting = 0;
            for (const int v : kVerses) {
                const std::string page = onPage(verseIn(chapter, v));
                const std::string verdad = inVerdad(a, name, v);
                waiting += verdad.find(" waits") != std::string::npos ? 1 : 0;
                expect(page == verdad, name + ", verse " + std::to_string(v) + " with seed " +
                                           std::to_string(seed) + "\npage: " + page +
                                           "Verdad: " + verdad);
            }
            const Json start = browsers.at(name).get("start");
            expect(start.find("chapters")->items().at(0).find("waiting")->integer() == waiting,
                   "the number of verses that wait");
        }
    }
}

void testSettings(const fs::path& directory) {
    expect(cleanPageUrl(" www.example.org/review ") == "https://www.example.org/review/" &&
               cleanPageUrl("https://example.org/r/index.html#abc") == "https://example.org/r/" &&
               cleanPageUrl(" ").empty(),
           "addresses are completed");
    const fs::path file = directory / "new" / "review-server.conf";
    ReviewServerSettings settings;
    std::string error;
    expect(loadReviewServerSettings(file, settings, error) && !settings.isComplete(),
           "no settings yet");
    settings = {"example.org/review", " abc def\n", "", ""};
    expect(saveReviewServerSettings(file, settings, error) &&
               loadReviewServerSettings(file, settings, error) && settings.key == "abcdef" &&
               settings.url == "https://example.org/review/",
           "settings are kept: " + error);
    settings = {"https://example.org/", "", "Ana Mar\xC3\xAD" "a", "s-1_x"};
    expect(saveReviewServerSettings(file, settings, error) &&
               loadReviewServerSettings(file, settings, error) && settings.isComplete() &&
               settings.key.empty() && settings.person == "Ana Mar\xC3\xAD" "a" &&
               settings.session == "s-1_x",
           "so is who is signed in: " + error);
    expect((fs::status(file).permissions() & (fs::perms::group_all | fs::perms::others_all)) ==
               fs::perms::none,
           "only this user can read them");
    ReviewServer plain({"http://example.org/", "abc", "", ""}, {randomUuid(), "x", "gn"});
    ReviewServer::Status status;
    expect(!plain.look(status), "a key isn't sent over an open connection");
}

} // namespace

// The first of the random rounds and their number can be given, to run many of
// them at the same time.
int main(int argc, char** argv) {
    const unsigned first = argc > 1 ? static_cast<unsigned>(std::atoi(argv[1])) : 1;
    const unsigned rounds = argc > 2 ? static_cast<unsigned>(std::atoi(argv[2])) : 15;
    const fs::path directory =
        fs::temp_directory_path() / ("verdad-review-server-test-" + randomUuid());
    fs::create_directories(directory);
    const fs::path file = directory / "greek.sqlite3";
    const std::string problem = writeSmallGreek(
        file, kVerses, "a",
        "INSERT INTO lexemes VALUES('G191','\xE1\xBC\x80\xCE\xBA\xCE\xBF\xCF\x8D\xCF\x89',"
        "'to hear');INSERT INTO morphology VALUES('V','Verb');"
        "INSERT INTO words VALUES(1,41004003,1,'\xE1\xBC\x88\xCE\xBA\xCE\xBF\xCF\x8D\xCE\xB5"
        "\xCF\x84\xCE\xB5','G191','V');");
    expect(problem.empty(), problem);
    const fs::path newerFile = directory / "newer.sqlite3";
    expect(writeSmallGreek(
               newerFile, kVerses, "a",
               "UPDATE metadata SET value = '2' WHERE key = 'generator_version';"
               "INSERT INTO metadata VALUES('gloss_terms_es','CC BY-SA');"
               "INSERT INTO lexemes VALUES('G191','\xE1\xBC\x80\xCE\xBA\xCE\xBF\xCF\x8D\xCF\x89',"
               "'I hear, listen');INSERT INTO morphology VALUES('V','Verb');"
               "INSERT INTO words VALUES(1,41004003,1,'x','G191','V');"
               "CREATE TABLE glosses(strong TEXT, language TEXT, gloss TEXT);"
               "INSERT INTO glosses VALUES('G191','en','to hear'),('G191','es','o\xC3\xADr');")
               .empty(), "write a newer Greek text");
    GreekSource greek;
    GreekSource newer;
    std::string error;
    expect(greek.open(file, error) && newer.open(newerFile, error), error);
    testSettings(directory);
    if (failures == 0) {
        Server server(directory / "projects");
        Browsers people;
        testAccess(server, greek, people);
        if (failures == 0) testRoundTrip(server, greek, people.at("Ana"));
        for (unsigned i = 0; i < rounds && failures == 0; ++i) {
            testRules(server, greek, people, first + i);
        }
        if (failures == 0) testSigningIn(server, greek, file, people.at("Lead"));
        if (failures == 0) {
            testNewerGreek(server, greek, file, newer, newerFile, people.at("Lead"));
        }
        if (failures == 0) testBreaking(server, greek, directory);
        if (failures == 0) testGuessing(server.settings.url);
    }
    greek.close();
    newer.close();
    if (failures) {
        std::string log;
        if (readWholeFile(directory / "projects.log", log, error)) {
            std::cerr << log.substr(log.size() - std::min<std::size_t>(log.size(), 3000));
        }
    }
    std::error_code ignored;
    fs::remove_all(directory, ignored);
    if (failures == 0) std::cout << "All review server tests passed\n";
    return failures == 0 ? 0 : 1;
}
