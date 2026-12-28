#include "ui/AiSettingsDialog.h"

#include "project/AiServices.h"
#include "project/ChatClient.h"
#include "ui/UiFontUtils.h"

#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Hold_Browser.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Return_Button.H>
#include <FL/Fl_Secret_Input.H>
#include <FL/filename.H>
#include <FL/fl_ask.H>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <functional>
#include <locale>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace verdad {
namespace {

constexpr int kWidth = 700;
constexpr int kHeight = 590;
constexpr const char* kEfforts[] = {"", "low", "medium", "high"};

std::string lowerCase(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

std::string trimmed(const std::string& text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return "";
    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

std::string priceText(double price) {
    if (price < 0.0) return "";
    std::ostringstream text;
    text.imbue(std::locale::classic());
    text.setf(std::ios::fixed);
    text.precision(4);
    text << price;
    std::string out = text.str();
    // Keep more than two decimals only where they say something.
    while (out.back() == '0' && out[out.size() - 3] != '.') out.pop_back();
    return out;
}

/// False when the text isn't a price. Empty text means the price isn't known.
bool readPrice(std::string text, double& price) {
    text = trimmed(text);
    if (!text.empty() && text[0] == '$') text.erase(0, 1);
    std::replace(text.begin(), text.end(), ',', '.');
    price = -1.0;
    if (text.empty()) return true;
    std::istringstream in(text);
    in.imbue(std::locale::classic());
    return in >> price && in.eof() && price >= 0.0 && price < 100000.0;
}

class Controller {
public:
    explicit Controller(const std::filesystem::path& file)
        : file_(file)
        , dialog_(kWidth, kHeight, "AI Settings") {
        std::string error;
        if (!loadAiSettings(file_, settings_, error)) fl_alert("%s", error.c_str());
        shown_ = settings_.currentService().id;
        dialog_.set_modal();
        build();
        ui_font::applyCurrentAppUiFont(&dialog_);
        showService();
    }

    bool open() {
        dialog_.show();
        while (dialog_.shown()) Fl::wait();
        return saved_;
    }

private:
    Fl_Box* label(int y, const char* text) {
        auto* box = new Fl_Box(16, y, 110, 26, text);
        box->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        return box;
    }

    Fl_Box* note(int y, int h, const char* text = "") {
        auto* box = new Fl_Box(130, y, kWidth - 146, h, text);
        box->align(FL_ALIGN_LEFT | FL_ALIGN_TOP | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);
        return box;
    }

    template <void (Controller::*Method)()>
    void on(Fl_Widget* widget) {
        widget->callback(
            [](Fl_Widget*, void* data) { (static_cast<Controller*>(data)->*Method)(); }, this);
    }

    void build() {
        const int right = kWidth - 16;
        form_ = new Fl_Group(0, 0, kWidth, kHeight - 50);

        label(16, "Service");
        service_ = new Fl_Choice(130, 16, 300, 26);
        for (const auto& service : settings_.services) service_->add(service.name.c_str());
        on<&Controller::changeService>(service_);

        label(50, "Address");
        url_ = new Fl_Input(130, 50, right - 130, 26);

        label(84, "API key");
        key_ = new Fl_Secret_Input(130, 84, 300, 26);
        key_->tooltip("Paste the key here. It is saved on this computer only.");
        keyPage_ = new Fl_Button(440, 84, 116, 26, "Get a Key...");
        on<&Controller::openKeyPage>(keyPage_);
        removeKey_ = new Fl_Button(564, 84, right - 564, 26, "Remove Key");
        on<&Controller::removeKey>(removeKey_);
        keyNote_ = note(114, 24);

        label(146, "Model");
        model_ = new Fl_Input(130, 146, 426, 26);
        model_->when(FL_WHEN_CHANGED);
        on<&Controller::typeModel>(model_);
        auto* list = new Fl_Button(564, 146, right - 564, 26, "Get Models");
        list->tooltip("Ask the service which models it has. This is free.");
        on<&Controller::getModels>(list);
        models_ = new Fl_Hold_Browser(130, 178, right - 130, 150);
        on<&Controller::pickModel>(models_);

        label(340, "Price");
        inputPrice_ = new Fl_Input(130, 340, 80, 26);
        auto* perInput = new Fl_Box(216, 340, 90, 26, "in and");
        perInput->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        outputPrice_ = new Fl_Input(276, 340, 80, 26);
        auto* perOutput = new Fl_Box(362, 340, right - 362, 26,
                                     "out, in dollars per million tokens");
        perOutput->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        note(368, 40, "Used for the estimate and the spending limit. Check it against the "
                      "service's own price list now and then.");

        label(414, "Thinking");
        effort_ = new Fl_Choice(130, 414, 200, 26);
        effort_->add("Up to the model");
        effort_->add("Low");
        effort_->add("Medium");
        effort_->add("High");
        note(442, 24, "High can cost several times as much, and may leave no room for the drafts.");
        form_->end();

        message_ = new Fl_Box(16, 474, kWidth - 32, 60);
        message_->box(FL_DOWN_FRAME);
        message_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);

        const int y = kHeight - 42;
        test_ = new Fl_Button(16, y, 130, 28, "Test");
        test_->tooltip("Send a very short question, to see whether the key and model work.");
        on<&Controller::test>(test_);
        auto* cancel = new Fl_Button(kWidth - 200, y, 86, 28, "Cancel");
        on<&Controller::cancel>(cancel);
        save_ = new Fl_Return_Button(kWidth - 106, y, 90, 28, "Save");
        on<&Controller::save>(save_);
        dialog_.end();
        dialog_.callback(
            [](Fl_Widget*, void* data) { static_cast<Controller*>(data)->cancel(); }, this);
    }

    AiService& service() { return *settings_.find(shown_); }

    void say(const std::string& text) {
        std::string escaped;
        for (const char c : text) escaped += c == '@' ? "@@" : std::string(1, c);
        message_->copy_label(escaped.c_str());
        message_->redraw();
    }

    void showService() {
        const AiService& shown = service();
        for (std::size_t i = 0; i < settings_.services.size(); ++i) {
            if (settings_.services[i].id == shown.id) service_->value(static_cast<int>(i));
        }
        url_->value(shown.url.c_str());
        shown.ownUrl ? url_->activate() : url_->deactivate();
        key_->value("");
        shown.keyPage.empty() ? keyPage_->deactivate() : keyPage_->activate();
        model_->value(shown.model.c_str());
        inputPrice_->value(priceText(shown.inputPrice).c_str());
        outputPrice_->value(priceText(shown.outputPrice).c_str());
        effort_->value(0);
        for (int i = 0; i < 4; ++i) {
            if (shown.effort == kEfforts[i]) effort_->value(i);
        }
        showKeyNote();
        listModels("");
        say("");
    }

    void showKeyNote() {
        const AiService& shown = service();
        std::string text;
        if (!shown.key.empty()) {
            text = "The key is " + keyHint(shown.key) + "  To replace it, paste another one.";
        } else if (!shown.activeKey().empty()) {
            text = "Using the key in " + shown.keyVariable + ": " + keyHint(shown.activeKey());
        } else if (shown.keyPage.empty()) {
            text = "Leave this empty if the service doesn't need a key.";
        } else {
            text = "No key yet. What you send is charged to the account that the key is from.";
        }
        shown.key.empty() ? removeKey_->deactivate() : removeKey_->activate();
        keyNote_->copy_label(text.c_str());
        keyNote_->redraw();
    }

    /// Take over what is in the fields. False when something isn't right.
    bool readFields() {
        AiService& shown = service();
        if (shown.ownUrl) shown.url = trimmed(url_->value());
        const std::string key = cleanKey(key_->value());
        if (!key.empty()) {
            shown.key = key;
            key_->value("");
            showKeyNote();
        }
        shown.model = trimmed(model_->value());
        shown.effort = kEfforts[std::max(0, effort_->value())];
        double input = -1.0;
        double output = -1.0;
        if (!readPrice(inputPrice_->value(), input) || !readPrice(outputPrice_->value(), output)) {
            say("The price must be a number, such as 1.50.");
            return false;
        }
        shown.inputPrice = input;
        shown.outputPrice = output;
        return true;
    }

    void changeService() {
        const auto chosen = static_cast<std::size_t>(std::max(0, service_->value()));
        if (!readFields()) {
            showService();
            say("The price must be a number, such as 1.50.");
            return;
        }
        shown_ = settings_.services[chosen].id;
        showService();
    }

    void openKeyPage() {
        const std::string page = service().keyPage;
        if (!page.empty() && !fl_open_uri(page.c_str())) say("The page for keys is " + page);
    }

    void removeKey() {
        service().key.clear();
        key_->value("");
        showKeyNote();
        say("The key is removed when you choose Save.");
    }

    void listModels(const std::string& filter) {
        models_->clear();
        found_.clear();
        std::vector<std::string> words;
        std::istringstream in(lowerCase(filter));
        for (std::string word; in >> word;) words.push_back(word);
        static const int widths[] = {400, 0};
        models_->column_widths(widths);
        for (const auto& model : known_[shown_]) {
            const std::string name = lowerCase(model.id);
            if (!std::all_of(words.begin(), words.end(), [&](const std::string& word) {
                    return name.find(word) != std::string::npos;
                })) {
                continue;
            }
            double input = -1.0;
            double output = -1.0;
            findPrice(model.id, input, output);
            std::string line = "@." + model.id;
            if (input >= 0.0 && output >= 0.0) {
                line += "\t@.$" + priceText(input) + " / $" + priceText(output);
            }
            models_->add(line.c_str());
            found_.push_back(model.id);
            if (model.id == model_->value()) models_->value(models_->size());
        }
        if (models_->value() > 0) models_->middleline(models_->value());
    }

    /// Price of a model, as far as the service or our own list tells.
    void findPrice(const std::string& id, double& input, double& output) {
        input = output = -1.0;
        for (const auto& model : known_[shown_]) {
            if (model.id == id && model.inputPrice >= 0.0 && model.outputPrice >= 0.0) {
                input = model.inputPrice;
                output = model.outputPrice;
                return;
            }
        }
        // Using one's own computer is free.
        if (!listPrice(shown_, id, input, output) && shown_ == "ollama") input = output = 0.0;
    }

    /// The price of another model must not stay behind.
    void showPrice() {
        double input = -1.0;
        double output = -1.0;
        findPrice(model_->value(), input, output);
        inputPrice_->value(priceText(input).c_str());
        outputPrice_->value(priceText(output).c_str());
    }

    void typeModel() {
        listModels(model_->value());
        showPrice();
    }

    void pickModel() {
        const int line = models_->value();
        if (line < 1 || line > static_cast<int>(found_.size())) return;
        const std::string& id = found_[static_cast<std::size_t>(line - 1)];
        if (id == model_->value()) return;
        model_->value(id.c_str());
        showPrice();
        say(inputPrice_->size() > 0
                ? ""
                : "The price of this model isn't known. Look it up and enter it.");
    }

    bool readyToConnect(bool needsKey) {
        if (!readFields()) return false;
        std::string error;
        if (!checkServiceUrl(service().url, !service().activeKey().empty(), error)) {
            say(error);
            return false;
        }
        if (needsKey && service().activeKey().empty() && !service().keyPage.empty()) {
            say("Paste your API key first.");
            return false;
        }
        return true;
    }

    /// Do something slow without freezing the window. Cancel stops it.
    void inBackground(const std::string& message,
                      const std::function<void(const std::function<bool()>&)>& work) {
        std::atomic<bool> done{false};
        stop_ = false;
        busy_ = true;
        form_->deactivate();
        test_->deactivate();
        save_->deactivate();
        say(message);
        std::thread thread([&] {
            work([this] { return stop_.load(); });
            done = true;
        });
        while (!done) Fl::wait(0.05);
        thread.join();
        busy_ = false;
        form_->activate();
        test_->activate();
        save_->activate();
    }

    void getModels() {
        // OpenRouter shows its list to anybody.
        if (!readyToConnect(shown_ != "openrouter")) return;
        const AiService shown = service();
        std::vector<AiModel> list;
        std::string error;
        bool ok = false;
        ChatClient first(shown.url, shown.activeKey());  // prepares the connection library
        inBackground("Asking for the list of models...", [&](const auto& stopped) {
            ok = ChatClient(shown.url, shown.activeKey(), stopped).listModels(list, error);
        });
        if (!ok) {
            say(error);
            return;
        }
        known_[shown_] = std::move(list);
        listModels("");
        say(std::to_string(found_.size()) +
            " models. Click one, or type part of a name to find it.");
    }

    void test() {
        if (!readyToConnect(true)) return;
        const AiService shown = service();
        if (shown.model.empty()) {
            say("Choose a model first.");
            return;
        }
        ChatRequest request;
        request.model = shown.model;
        request.effort = shown.effort;
        request.text = "Reply with the word: ready";
        request.maxTokens = 1000;
        ChatReply reply;
        ChatClient first(shown.url, shown.activeKey());
        inBackground("Waiting for the model...", [&](const auto& stopped) {
            reply = ChatClient(shown.url, shown.activeKey(), stopped).send(request);
        });
        // An answer that only ran out of room shows that everything works.
        const bool works =
            reply.outcome == ChatOutcome::Answered || reply.outcome == ChatOutcome::CutOff;
        say(works ? "It works: " + shown.model + " answered." : reply.message);
    }

    void cancel() {
        if (busy_) {
            stop_ = true;
        } else {
            dialog_.hide();
        }
    }

    void save() {
        if (busy_ || !readFields()) return;
        std::string error;
        if (!service().url.empty() &&
            !checkServiceUrl(service().url, !service().activeKey().empty(), error)) {
            say(error);
            return;
        }
        settings_.current = shown_;
        if (!saveAiSettings(file_, settings_, error)) {
            say(error);
            return;
        }
        saved_ = true;
        dialog_.hide();
    }

    std::filesystem::path file_;
    AiSettings settings_;
    std::string shown_;  // ID of the service in the fields
    std::map<std::string, std::vector<AiModel>> known_;
    std::vector<std::string> found_;  // models in the list, line by line
    std::atomic<bool> stop_{false};
    bool busy_ = false;
    bool saved_ = false;

    Fl_Double_Window dialog_;
    Fl_Group* form_ = nullptr;
    Fl_Choice* service_ = nullptr;
    Fl_Input* url_ = nullptr;
    Fl_Secret_Input* key_ = nullptr;
    Fl_Button* keyPage_ = nullptr;
    Fl_Button* removeKey_ = nullptr;
    Fl_Box* keyNote_ = nullptr;
    Fl_Input* model_ = nullptr;
    Fl_Hold_Browser* models_ = nullptr;
    Fl_Input* inputPrice_ = nullptr;
    Fl_Input* outputPrice_ = nullptr;
    Fl_Choice* effort_ = nullptr;
    Fl_Box* message_ = nullptr;
    Fl_Button* test_ = nullptr;
    Fl_Button* save_ = nullptr;
};

} // namespace

bool AiSettingsDialog::open(const std::filesystem::path& file) {
    return Controller(file).open();
}

} // namespace verdad
