#include "ui/WebReviewDialog.h"
#include "ui/LabelFit.h"

#include "app/VerdadApp.h"
#include "app/Translations.h"
#include "project/AiServices.h"
#include "project/HttpRequest.h"
#include "project/ReviewServer.h"
#include "sword/SwordManager.h"
#include "ui/MainWindow.h"
#include "ui/ModuleChoiceUtils.h"
#include "ui/TextInput.h"
#include "ui/TranslationWorkspace.h"
#include "ui/UiFontUtils.h"

#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Menu_Button.H>
#include <FL/Fl_Progress.H>
#include <FL/Fl_Return_Button.H>
#include <FL/Fl_Round_Button.H>
#include <FL/Fl_Secret_Input.H>
#include <FL/filename.H>
#include <FL/fl_ask.H>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace verdad {
namespace {

namespace fs = std::filesystem;

constexpr int kWidth = 640;
constexpr int kHeight = 376;
constexpr int kLeft = 16;
constexpr int kFields = 120;

using Stopped = std::function<bool()>;
using Say = SyncProgress;

fs::path settingsFile(const VerdadApp& app) {
    return fs::path(app.getConfigDir()) / "review-server.conf";
}

/// Do something slow without freezing the program. A small window says how far
/// it is and lets the user stop it.
void runSlowly(const VerdadApp& app, const std::string& title,
               const std::function<void(const Stopped&, const Say&)>& work) {
    struct Shared {
        std::atomic<bool> stop{false};
        std::atomic<bool> done{false};
        std::mutex mutex;
        std::string text;  // guarded by the mutex, as well as the next one
        double part = -1;
    } shared;

    Fl_Group::current(nullptr);
    Fl_Double_Window window(440, 172);
    window.copy_label(title.c_str());
    Fl_Box text(kLeft, 10, window.w() - 2 * kLeft, 80, tr("Connecting..."));
    text.align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
    Fl_Progress bar(kLeft, 96, window.w() - 2 * kLeft, 18);
    bar.minimum(0);
    bar.maximum(1);
    bar.color(app.themePalette().panelBackground, app.themePalette().selectionBackground);
    bar.hide();
    Fl_Button cancel(window.w() - kLeft - 90, 128, 90, 28, tr("Cancel"));
    auto stop = [](Fl_Widget*, void* data) { static_cast<Shared*>(data)->stop = true; };
    cancel.callback(stop, &shared);
    window.callback(stop, &shared);
    window.end();
    window.set_modal();
    ui_font::applyCurrentAppUiFont(&window);
    fitButtons(window);
    window.show();

    prepareHttp();
    std::thread thread([&] {
        work([&shared] { return shared.stop.load(); },
             [&shared](const std::string& now, double part) {
                 const std::lock_guard<std::mutex> lock(shared.mutex);
                 shared.text = now;
                 shared.part = part;
             });
        shared.done = true;
    });
    std::string shown;
    while (!shared.done) {
        Fl::wait(0.05);
        std::string now;
        double part = -1;
        {
            const std::lock_guard<std::mutex> lock(shared.mutex);
            now = shared.text;
            part = shared.part;
        }
        if (shared.stop) now = tr("Stopping...");
        if (part >= 0) {
            bar.value(static_cast<float>(part));
            if (!bar.visible()) bar.show();
        } else if (bar.visible()) {
            bar.hide();
        }
        if (now.empty() || now == shown) continue;
        shown = now;
        setPlainLabel(&text, now);
    }
    thread.join();
    window.hide();
}

/// The Bibles that the page shows at first: the KJV and a Reina-Valera. Other
/// ones may not be free to pass on, so the user has to choose them.
std::vector<PageBible> usualBibles(const std::vector<PageBible>& installed) {
    std::vector<PageBible> out;
    for (const auto& names : {std::vector<const char*>{"KJV"},
                              std::vector<const char*>{"SpaRVG", "RVG", "SpaRV"}}) {
        for (const char* name : names) {
            const auto found =
                std::find_if(installed.begin(), installed.end(),
                             [&](const PageBible& bible) { return bible.name == name; });
            if (found == installed.end()) continue;
            out.push_back(*found);
            break;
        }
    }
    return out;
}

std::vector<PageBible> installedBibles(VerdadApp& app) {
    std::vector<PageBible> out;
    for (const auto& module : app.swordManager().getBibleModules()) {
        std::string notice = module.distributionLicense;
        if (!module.textSource.empty()) {
            notice += (notice.empty() ? "" : ". ") + module.textSource;
        }
        out.push_back({module.name, module.description, notice});
    }
    return out;
}

/// Exchange work in the background, with a connection of its own.
bool exchangeOnce(VerdadApp& app, TranslationWorkspace& workspace,
                  const ReviewServerSettings& settings, ReviewServer::Exchange& out,
                  std::string& error) {
    if (settings.key.empty() && settings.person != workspace.person()) {
        error = tr("You are signed in to the review page as {there}, but your name in Verdad is "
                   "{here}.\nOnly work under the same name can be sent. Sign in again with "
                   "\"Review Page\" in the Project menu.",
                   {{"there", settings.person}, {"here", workspace.person()}});
        return false;
    }
    bool ok = false;
    std::vector<std::string> installed;
    for (const auto& bible : installedBibles(app)) installed.push_back(bible.name);
    runSlowly(app, tr("Sync with the Review Page"), [&, info = workspace.folder().info(),
                                            place = workspace.folder().path(),
                                            index = workspace.indexFolder(),
                                            books = workspace.books()](const Stopped& stopped,
                                                                       const Say& say) {
        ProjectFolder folder;
        GreekSource source;
        if (!folder.open(place, index)) {
            error = folder.lastError();
            return;
        }
        if (!source.open(folder.greekPath(), error)) return;
        if (!folder.database().setSource(source.version(), [&source](int verse) {
                return source.fingerprint(verse);
            })) {
            error = folder.database().lastError();
            return;
        }
        ReviewServer::Reference reference;
        reference.source = &source;
        reference.sourceFile = folder.greekPath();
        reference.installed = installed;
        reference.text = [&](const std::string& bible, int verse) {
            return readBibleText(app, bible, books, verse);
        };
        ReviewServer server(settings, info, stopped);
        ok = server.exchange(folder.database(), reference, say, out);
        error = server.lastError();
    });
    // Also what came before something went wrong.
    if (out.received > 0) workspace.workDone();
    return ok;
}

bool exchangeWork(VerdadApp& app, TranslationWorkspace& workspace,
                  const ReviewServerSettings& settings, ReviewServer::Exchange& out,
                  std::string& error) {
    if (!exchangeOnce(app, workspace, settings, out, error)) return false;
    const std::string greek = std::move(out.newSource);
    out.newSource.clear();
    if (greek.empty()) return true;
    std::string trouble;
    if (!workspace.takeGreek(greek, trouble)) {
        out.newSourceTrouble = trouble.empty() ? tr("Something else has to be finished first.")
                                               : trouble;
        return true;
    }
    out.tookSource = true;
    // An administrator's Verdad may have to send the Greek of some chapters.
    return exchangeOnce(app, workspace, settings, out, error);
}

std::string resultText(const ReviewServer::Exchange& done) {
    std::string out;
    const auto add = [&out](const std::string& text) { out += (out.empty() ? "" : " ") + text; };
    if (done.received > 0) {
        int byAi = 0;
        std::string people;
        for (const auto& [author, number] : done.receivedByAuthor) {
            if (author.compare(0, 4, "run:") == 0) byAi += number;
            else people += (people.empty() ? "" : ", ") + author + " " + std::to_string(number);
        }
        if (byAi > 0) {
            people += (people.empty() ? "" : ", ") + std::string(tr("AI")) + " " +
                      std::to_string(byAi);
        }
        add(trn("{n} new record from the page ({people}).",
                "{n} new records from the page ({people}).", done.received, {{"people", people}}));
    }
    if (done.sent > 0) add(trn("{n} record sent.", "{n} records sent.", done.sent));
    if (done.chapters > 0) {
        add(trn("Greek and Bibles sent for {n} chapter.", "Greek and Bibles sent for {n} chapters.",
                done.chapters));
    }
    if (done.tookSource) add(tr("The project's Greek text was replaced with a newer one."));
    if (!done.newSourceTrouble.empty()) {
        add(tr("The page has a newer Greek text, but it isn't in use here yet: {problem} The next "
               "sync tries again.",
               {{"problem", done.newSourceTrouble}}));
    }
    if (done.source) add(tr("The Greek text was sent for people who get the project there."));
    if (!done.sourceLeft.empty()) {
        add(tr("The whole Greek text for others isn't complete on the server yet: {problem}. The "
               "next sync goes on from there.",
               {{"problem", done.sourceLeft}}));
    }
    if (done.refused > 0) {
        add(trn("The page didn't take {n} record: only administrators can make final decisions and "
                "change the project's settings.",
                "The page didn't take {n} records: only administrators can make final decisions "
                "and change the project's settings.",
                done.refused));
    }
    if (out.empty()) add(tr("Nothing new on either side."));
    if (!done.problems.empty()) {
        out += "\n" + tr("Some of the work can't be used: {problem}",
                         {{"problem", done.problems.front()}});
    }
    return out;
}

class Controller {
public:
    Controller(VerdadApp& app, TranslationWorkspace& workspace)
        : app_(app)
        , workspace_(workspace)
        , installed_(installedBibles(app))
        , dialog_(kWidth, kHeight, tr("Review Page")) {
        std::string error;
        if (!loadReviewServerSettings(settingsFile(app_), settings_, error)) {
            fl_alert("%s", error.c_str());
        }
        dialog_.set_modal();
        build();
        ui_font::applyCurrentAppUiFont(&dialog_);
        const int missing = fittingWidth(*passwordLabel_) - 8 - passwordLabel_->w();
        if (missing > 0) {
            name_->size(name_->w() - missing, name_->h());
            passwordLabel_->resize(passwordLabel_->x() - missing, passwordLabel_->y(),
                                   passwordLabel_->w() + missing, passwordLabel_->h());
        }
        fitButtons(dialog_);
        showState();
    }

    void open() {
        dialog_.show();
        if (settings_.isComplete()) connect();
        while (dialog_.shown()) Fl::wait();
    }

private:
    template <void (Controller::*Method)()>
    void on(Fl_Widget* widget) {
        widget->callback(
            [](Fl_Widget*, void* data) { (static_cast<Controller*>(data)->*Method)(); }, this);
    }

    static Fl_Box* label(int x, int y, int width, int height, const char* text = "") {
        auto* box = new Fl_Box(x, y, width, height, text);
        box->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
        return box;
    }

    Fl_Button* button(int x, int y, int width, const char* text, const char* tip) {
        auto* out = new Fl_Button(x, y, width, 26, text);
        out->tooltip(tip);
        return out;
    }

    void build() {
        const int right = kWidth - kLeft;
        label(kLeft, 12, kFields - kLeft, 26, tr("Page address"));
        url_ = new Fl_Input(kFields, 12, right - kFields, 26);
        url_->value(settings_.url.c_str());
        url_->tooltip(tr("The address of the review page on your web server, such as "
                         "https://www.example.org/review/"));
        label(kLeft, 44, kFields - kLeft, 26, tr("Sign in with"));
        withPassword_ = new Fl_Round_Button(kFields, 44, 170, 26, tr("Name and password"));
        withKey_ = new Fl_Round_Button(kFields + 180, 44, 200, 26, tr("Key of the server"));
        withPassword_->tooltip(tr("The ones you have on the page"));
        withKey_->tooltip(tr("For whoever runs the server. The key allows everything."));
        for (auto* choice : {withPassword_, withKey_}) {
            choice->type(FL_RADIO_BUTTON);
            on<&Controller::changeWay>(choice);
        }
        (settings_.key.empty() ? withPassword_ : withKey_)->setonly();

        const int fields = right - kFields - 108;
        way_ = label(kLeft, 76, kFields - kLeft, 26);
        name_ = new TextInput(kFields, 76, fields / 2 - 40, 26);
        name_->value((settings_.person.empty() ? workspace_.person() : settings_.person).c_str());
        passwordLabel_ = label(kFields + fields / 2 - 32, 76, 72, 26, tr("Password"));
        password_ = new Fl_Secret_Input(kFields + fields / 2 + 40, 76,
                                        fields - fields / 2 - 40, 26);
        key_ = new Fl_Secret_Input(kFields, 76, fields, 26);
        key_->tooltip(tr("The key that the server made when the page was installed. It is saved on "
                         "this computer only."));
        for (auto* input : {password_, key_}) {
            // The Enter key isn't for closing the window here.
            input->when(FL_WHEN_ENTER_KEY_ALWAYS);
            on<&Controller::connect>(input);
        }
        connect_ =
            button(right - 100, 76, 100, "", tr("Save this, and ask the server what it has"));
        on<&Controller::connect>(connect_);
        note_ = label(kFields, 104, right - kFields, 22);

        label(kLeft, 134, kFields - kLeft, 26, tr("Bibles to show"));
        bibles_ = new Fl_Menu_Button(kFields, 134, right - kFields, 26);
        bibles_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_CLIP);
        bibles_->tooltip(tr("These Bibles are copied to your web server for the reviewers. Choose "
                            "only Bibles that may be passed on."));
        bibles_->callback([](Fl_Widget*, void* data) {
            static_cast<Controller*>(data)->changeBible();
        }, this);

        help_ = label(kLeft, 172, right - kLeft, 40);
        page_ = button(kLeft, 218, 130, tr("Open the Page"),
                       tr("Open the review page in your browser"));
        on<&Controller::openPage>(page_);
        get_ = button(kLeft + 138, 218, 130, tr("Get a Project..."),
                      tr("Get a project from the server that this computer doesn't have"));
        on<&Controller::getProject>(get_);
        admin_ = button(kLeft + 276, 218, 190, tr("Administrator Login..."),
                        tr("Become an administrator of the page, or choose a new password if you "
                           "have forgotten yours"));
        on<&Controller::makeAdministrator>(admin_);

        message_ = new Fl_Box(kLeft, 258, right - kLeft, 62);
        message_->box(FL_DOWN_BOX);
        message_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP | FL_ALIGN_CLIP);
        sync_ = new Fl_Button(kLeft, kHeight - 42, 200, 28);
        on<&Controller::sync>(sync_);
        auto* close = new Fl_Return_Button(right - 90, kHeight - 42, 90, 28, tr("Close"));
        on<&Controller::close>(close);
        dialog_.end();
        on<&Controller::close>(&dialog_);
    }

    void close() { dialog_.hide(); }

    void say(const std::string& text) { setPlainLabel(message_, text); }

    static void setActive(Fl_Widget* widget, bool active) {
        active ? widget->activate() : widget->deactivate();
    }

    bool usesKey() const { return withKey_->value() != 0; }

    static void setShown(Fl_Widget* widget, bool shown) { shown ? widget->show() : widget->hide(); }

    void showState() {
        const bool withKey = usesKey();
        setShown(key_, withKey);
        setShown(admin_, withKey);
        setShown(name_, !withKey);
        setShown(passwordLabel_, !withKey);
        setShown(password_, !withKey);
        way_->label(withKey ? tr("Key") : tr("Name"));
        connect_->label(withKey ? tr("Connect") : tr("Sign In"));
        if (withKey) {
            setPlainLabel(note_, settings_.key.empty()
                                     ? tr("The server shows its key when you install the page.")
                                     : tr("The key is {key}  To replace it, paste another one.",
                                          {{"key", keyHint(settings_.key)}}));
            help_->label(tr("People sign in with a name and a password. As an administrator you "
                            "add them on the page, under your name and \"Users\"."));
        } else {
            setPlainLabel(note_, settings_.session.empty()
                                     ? tr("You aren't signed in on this computer.")
                                     : tr("You are signed in as {name}.",
                                          {{"name", settings_.person}}));
            help_->label(tr("Use the name and the password that you have on the page. An "
                            "administrator of the page adds you there. Your work is sent under "
                            "this name."));
        }
        const bool canSync = workspace_.folder().isOpen() && (status_.isThere || withKey);
        setActive(page_, connected_);
        setActive(get_, connected_);
        setActive(admin_, connected_);
        setActive(sync_, connected_ && canSync);
        setActive(bibles_, connected_ && (status_.isThere ? status_.manages : withKey));
        sync_->label(connected_ && canSync && !status_.isThere ? tr("Put the Project There...")
                                                               : tr("Sync Now"));
        showBibles();
        dialog_.redraw();
    }

    /// The name and password, or the key. What is saved stays until the user
    /// signs in in the other way.
    void changeWay() {
        connected_ = false;
        status_ = {};
        say("");
        if (usesKey() ? !settings_.key.empty() : !settings_.session.empty()) connect();
        else showState();
    }

    void showBibles() {
        std::string names;
        for (const auto& bible : chosen_) names += (names.empty() ? "" : ", ") + bible.name;
        setPlainLabel(bibles_, names.empty() ? trc("Bibles", "None") : names);
        bibles_->clear();
        listed_ = installed_;
        for (const auto& bible : chosen_) {
            // One that only another computer has.
            if (!has(listed_, bible.name)) listed_.push_back(bible);
        }
        for (const auto& bible : listed_) {
            bibles_->add(module_choice::previewMenuLabel(
                             "", bible.name + ": " + bible.title, 80).c_str(),
                         0, nullptr, nullptr,
                         FL_MENU_TOGGLE | (has(chosen_, bible.name) ? FL_MENU_VALUE : 0));
        }
    }

    static bool has(const std::vector<PageBible>& bibles, const std::string& name) {
        return std::any_of(bibles.begin(), bibles.end(),
                           [&](const PageBible& bible) { return bible.name == name; });
    }

    void changeBible() {
        const int index = bibles_->value();
        if (index < 0 || index >= static_cast<int>(listed_.size())) return;
        const PageBible bible = listed_[static_cast<std::size_t>(index)];
        if (has(chosen_, bible.name)) {
            chosen_.erase(std::remove_if(chosen_.begin(), chosen_.end(),
                                         [&](const PageBible& one) {
                                             return one.name == bible.name;
                                         }),
                          chosen_.end());
        } else {
            const std::string notice =
                bible.notice.empty() ? tr("It doesn't say what its license is.") : bible.notice;
            if (fl_choice(tr("Every reviewer will be able to read \"%s\" on your web server. Its "
                             "license:\n\n%s\n\nMay it be passed on like that?"),
                          tr("Cancel"), tr("Show It"), nullptr, bible.title.c_str(),
                          notice.c_str()) != 1) {
                return showBibles();
            }
            chosen_.push_back(bible);
        }
        biblesChanged_ = true;
        showBibles();
        say(tr("The page shows this after the next sync."));
    }

    /// Ask the server something in the background.
    bool ask(const ReviewServerSettings& settings, const std::string& project,
             const std::function<bool(ReviewServer&, const Say&)>& question) {
        bool ok = false;
        bool signedOut = false;
        std::string error;
        ProjectInfo info = workspace_.folder().info();
        if (!project.empty()) info.id = project;
        runSlowly(app_, tr("Review Page"), [&](const Stopped& stopped, const Say& tell) {
            ReviewServer server(settings, info, stopped);
            ok = question(server, tell);
            error = server.lastError();
            signedOut = server.isSignedOut();
        });
        if (signedOut) {
            settings_.session.clear();
            connected_ = false;
            error = tr("You aren't signed in any more. Enter your password again.");
            showState();
        }
        if (!ok) say(error);
        return ok;
    }

    bool ask(const std::function<bool(ReviewServer&)>& question) {
        return ask(settings_, "",
                   [&](ReviewServer& server, const Say&) { return question(server); });
    }

    void connect() {
        connected_ = false;
        status_ = {};
        url_->value(cleanPageUrl(url_->value()).c_str());
        if (!(usesKey() ? useKey() : signIn())) return showState();
        look();
    }

    bool useKey() {
        const std::string key = cleanKey(key_->value());
        key_->value("");
        ReviewServerSettings next;
        next.url = url_->value();
        // The key isn't for any other address.
        next.key = key.empty() && next.url == settings_.url ? settings_.key : key;
        if (!next.isComplete()) {
            say(tr("Enter the address of the page and its key."));
            return false;
        }
        settings_ = next;
        return true;
    }

    bool signIn() {
        const std::string name = trimmedText(name_->value());
        const std::string password = password_->value();
        const std::string url = url_->value();
        password_->value("");
        // Nothing new was entered.
        if (password.empty() && !settings_.session.empty() && url == settings_.url &&
            name == settings_.person) {
            return true;
        }
        if (url.empty() || name.empty() || password.empty()) {
            say(tr("Enter the address of the page, and your name and password there."));
            return false;
        }
        if (!settings_.key.empty() &&
            fl_choice("%s", tr("Cancel"), tr("Sign In"), nullptr,
                      tr("This computer has the key of the server.\nIf you sign in with a name and "
                         "a password, the key is removed from this computer.")) != 1) {
            return false;
        }
        ReviewServerSettings next;
        next.url = url;
        if (!ask(next, "", [&](ReviewServer& server, const Say&) {
                return server.signIn(name, password, next);
            })) {
            return false;
        }
        const std::string before = workspace_.person();
        if (before != next.person) {
            if (!before.empty() &&
                fl_choice(tr("Your name in Verdad is \"%s\", but on the page it is \"%s\".\nBoth "
                             "have to be the same. What you do in Verdad from now on will be under "
                             "\"%s\"."),
                          tr("Cancel"), tr("Change My Name"), nullptr, before.c_str(),
                          next.person.c_str(), next.person.c_str()) != 1) {
                say(tr("You aren't signed in, because the names are different."));
                return false;
            }
            if (!workspace_.setPerson(next.person)) return false;
            workspace_.personChanged();
        }
        name_->value(next.person.c_str());
        settings_ = next;
        return true;
    }

    /// Ask what the server has, and save the settings if it answers.
    void look() {
        ReviewServer::Status status;
        if (ask([&](ReviewServer& server) { return server.look(status); })) {
            connected_ = true;
            status_ = status;
            chosen_ = status_.biblesChosen ? status_.bibles : usualBibles(installed_);
            if (!status_.isThere && !usesKey()) chosen_.clear();
            biblesChanged_ = !status_.biblesChosen;
            std::string error;
            if (!saveReviewServerSettings(settingsFile(app_), settings_, error)) say(error);
            else say(whatIsThere());
        }
        showState();
    }

    std::string whatIsThere() const {
        const std::string start =
            std::string(usesKey() ? "Connected." : tr("You are signed in.")) + " ";
        if (status_.isThere) return start + tr("The project is on the page.");
        if (!workspace_.folder().isOpen()) {
            return start + tr("To get a project from the page, click \"Get a Project\".");
        }
        return start + (usesKey() ? tr("This project isn't on the page yet.")
                                  : tr("The project that is open here isn't on the page. Somebody "
                                       "with the key has to put it there."));
    }

    void getProject() {
        std::map<std::string, std::string> there;
        if (!ask([&](ReviewServer& server) { return server.projects(there); })) return;
        std::vector<std::pair<std::string, std::string>> missing;
        for (const auto& [id, name] : there) {
            if (!workspace_.hasProject(id)) missing.emplace_back(id, name);
        }
        if (missing.empty()) {
            return say(there.empty() ? tr("There is no project on the page yet.")
                                     : tr("This computer has every project of the page already. "
                                          "You find them in the Project menu."));
        }
        std::size_t picked = 0;
        if (missing.size() > 1) {
            Fl_Group::current(nullptr);
            Fl_Menu_Button menu(get_->x(), get_->y(), get_->w(), get_->h());
            for (const auto& [id, name] : missing) {
                menu.add(module_choice::previewMenuLabel("", name, 80).c_str());
            }
            const Fl_Menu_Item* item = menu.popup();
            if (!item) return;
            picked = static_cast<std::size_t>(menu.value());
        }
        const auto [id, name] = missing[picked];
        if (missing.size() == 1 &&
            fl_choice(tr("Get the project \"%s\" from the page?\nIt comes with the Greek text and "
                         "all drafts, reviews and notes."),
                      tr("Cancel"), tr("Get It"), nullptr, name.c_str()) != 1) {
            return;
        }
        ProjectCopy copy;
        if (!ask(settings_, id, [&](ReviewServer& server, const Say& tell) {
                return server.download(copy, tell);
            }) || !workspace_.openProject(copy)) {
            return;
        }
        look();
        if (!connected_ || !status_.isThere) return;
        exchange();
        if (!workspace_.person().empty()) workspace_.setPerson(workspace_.person());
    }

    void sync() {
        if (!workspace_.isReady()) {
            say(workspace_.whatIsMissing());
            return;
        }
        if (!status_.isThere &&
            fl_choice(tr("Put the project \"%s\" on this web server?\n\n%s\n\nIt gets all drafts, "
                         "reviews and notes, and the Bibles you chose. Only people who sign "
                         "in can see them on the page."),
                      tr("Cancel"), tr("Put It There"), nullptr,
                      workspace_.folder().info().name.c_str(), settings_.url.c_str()) != 1) {
            return;
        }
        if (!status_.isThere || biblesChanged_) {
            ReviewServer::Status status;
            if (!ask([&](ReviewServer& server) {
                    return server.publish(workspace_.greek(), chosen_, status);
                })) {
                return;
            }
            status_ = status;
            biblesChanged_ = false;
        }
        exchange();
    }

    void exchange() {
        ReviewServer::Exchange done;
        std::string error;
        const bool ok = exchangeWork(app_, workspace_, settings_, done, error);
        say(ok ? resultText(done) : error);
        showState();
    }

    void openPage() { openInBrowser(settings_.url); }

    bool openInBrowser(const std::string& address) {
        if (fl_open_uri(address.c_str())) return true;
        Fl::copy(address.c_str(), static_cast<int>(address.size()), 1);
        say(tr("Your browser could not be started. The address is copied, so you can paste it "
               "there."));
        return false;
    }

    /// The key is enough for this, so nobody can lock themselves out.
    void makeAdministrator() {
        if (!workspace_.askPerson()) return;
        const std::string& name = workspace_.person();
        if (fl_choice(tr("Open the page in your browser, where you choose a password for "
                         "\"%s\"?\n\nYou are an administrator of the page then. You can add other "
                         "people, and make final decisions."),
                      tr("Cancel"), tr("Choose a Password"), nullptr, name.c_str()) != 1) {
            return;
        }
        std::string link;
        if (ask([&](ReviewServer& server) { return server.makeAdministrator(name, link); }) &&
            openInBrowser(link)) {
            say(tr("Choose your password in the browser. After that, add the others there under "
                   "your name and \"Users\"."));
        }
    }

    VerdadApp& app_;
    TranslationWorkspace& workspace_;
    ReviewServerSettings settings_;
    ReviewServer::Status status_;
    std::vector<PageBible> installed_;
    std::vector<PageBible> chosen_;
    std::vector<PageBible> listed_;  // in the menu
    bool connected_ = false;
    bool biblesChanged_ = false;

    Fl_Double_Window dialog_;
    Fl_Input* url_ = nullptr;
    Fl_Round_Button* withPassword_ = nullptr;
    Fl_Round_Button* withKey_ = nullptr;
    Fl_Box* way_ = nullptr;
    Fl_Input* name_ = nullptr;
    Fl_Box* passwordLabel_ = nullptr;
    Fl_Secret_Input* password_ = nullptr;
    Fl_Secret_Input* key_ = nullptr;
    Fl_Button* connect_ = nullptr;
    Fl_Box* note_ = nullptr;
    Fl_Menu_Button* bibles_ = nullptr;
    Fl_Box* help_ = nullptr;
    Fl_Button* page_ = nullptr;
    Fl_Button* get_ = nullptr;
    Fl_Button* admin_ = nullptr;
    Fl_Box* message_ = nullptr;
    Fl_Button* sync_ = nullptr;
};

} // namespace

bool web_review::isSetUp(VerdadApp& app) {
    ReviewServerSettings settings;
    std::string error;
    return loadReviewServerSettings(settingsFile(app), settings, error) && settings.isComplete();
}

void web_review::openDialog(VerdadApp& app, TranslationWorkspace& workspace) {
    Fl_Group::current(nullptr);
    Controller(app, workspace).open();
    app.savePreferences();  // perhaps with another name or project
}

void web_review::sync(VerdadApp& app, TranslationWorkspace& workspace) {
    if (!isSetUp(app)) return openDialog(app, workspace);
    ReviewServerSettings settings;
    std::string error;
    if (!loadReviewServerSettings(settingsFile(app), settings, error)) {
        fl_alert("%s", error.c_str());
        return;
    }
    ReviewServer::Exchange done;
    if (!exchangeWork(app, workspace, settings, done, error)) {
        fl_alert("%s", error.c_str());
    } else if (!done.problems.empty()) {
        fl_alert("%s", resultText(done).c_str());
    } else if (app.mainWindow()) {
        app.mainWindow()->showTransientStatus(resultText(done), 10);
    }
}

} // namespace verdad
