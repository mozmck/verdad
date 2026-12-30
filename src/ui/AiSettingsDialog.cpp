#include "ui/AiSettingsDialog.h"
#include "ui/LabelFit.h"

#include "app/Translations.h"

#include "project/AiServices.h"
#include "project/ChatClient.h"
#include "project/ProjectRecord.h"
#include "ui/UiFontUtils.h"

#include <FL/Fl.H>
#include <FL/Fl_Box.H>
#include <FL/Fl_Button.H>
#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Double_Window.H>
#include <FL/Fl_Hold_Browser.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Return_Button.H>
#include <FL/Fl_Secret_Input.H>
#include <FL/filename.H>
#include <FL/fl_ask.H>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <functional>
#include <locale>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace verdad {
namespace {

constexpr int kWidth = 700;
constexpr int kHeight = 700;
constexpr int kRowH = 26;
constexpr int kTop = 48 + 4 * kRowH;  // where the fields for one model begin
constexpr const char* kEfforts[] = {"", trLater("low"), trLater("medium"), trLater("high")};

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
        , dialog_(kWidth, kHeight, tr("AI Settings")) {
        std::string error;
        if (!loadAiSettings(file_, settings_, error)) fl_alert("%s", error.c_str());
        dialog_.set_modal();
        build();
        ui_font::applyCurrentAppUiFont(&dialog_);
        fitButtons(dialog_);
        showModel(0);
    }

    bool open() {
        dialog_.show();
        while (dialog_.shown()) Fl::wait();
        return saved_;
    }

private:
    Fl_Box* label(int y, const char* text) {
        auto* box = new Fl_Box(16, kTop + y, 110, 26, text);
        box->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        return box;
    }

    Fl_Box* note(int y, int h, const char* text = "") {
        auto* box = new Fl_Box(130, kTop + y, kWidth - 146, h, text);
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

        auto* about = new Fl_Box(16, 8, right - 16, 26,
                                 tr("Every model that is checked makes a draft of each verse. "
                                    "Click a model to change it."));
        about->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        for (std::size_t i = 0; i < rows_.size(); ++i) {
            const int y = 36 + static_cast<int>(i) * kRowH;
            Row& row = rows_[i];
            row.on = new Fl_Check_Button(16, y, 24, kRowH - 2);
            row.on->tooltip(tr("Draft with this model"));
            on<&Controller::changeOn>(row.on);
            row.name = new Fl_Button(42, y, right - 42, kRowH - 2);
            row.name->type(FL_TOGGLE_BUTTON);
            row.name->selection_color(fl_darker(row.name->color()));
            row.name->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_CLIP);
            on<&Controller::chooseRow>(row.name);
        }

        label(0, tr("Service"));
        service_ = new Fl_Choice(130, kTop, 300, 26);
        for (const auto& service : settings_.services) service_->add(service.name.c_str());
        on<&Controller::changeService>(service_);

        label(34, tr("Address"));
        url_ = new Fl_Input(130, kTop + 34, right - 130, 26);
        url_->when(FL_WHEN_CHANGED);
        on<&Controller::showRows>(url_);

        label(68, tr("API key"));
        key_ = new Fl_Secret_Input(130, kTop + 68, 300, 26);
        key_->tooltip(tr("Paste the key here. It is saved on this computer only, and used for "
                         "every model of this service."));
        key_->when(FL_WHEN_CHANGED);
        on<&Controller::showRows>(key_);
        keyPage_ = new Fl_Button(440, kTop + 68, 116, 26, tr("Get a Key..."));
        on<&Controller::openKeyPage>(keyPage_);
        removeKey_ = new Fl_Button(564, kTop + 68, right - 564, 26, tr("Remove Key"));
        on<&Controller::removeKey>(removeKey_);
        keyNote_ = note(98, 24);

        label(130, tr("Model"));
        model_ = new Fl_Input(130, kTop + 130, 426, 26);
        model_->when(FL_WHEN_CHANGED);
        on<&Controller::typeModel>(model_);
        auto* list = new Fl_Button(564, kTop + 130, right - 564, 26, tr("Get Models"));
        list->tooltip(tr("Ask the service which models it has. This is free."));
        on<&Controller::getModels>(list);
        models_ = new Fl_Hold_Browser(130, kTop + 162, right - 130, 124);
        on<&Controller::pickModel>(models_);

        label(296, tr("Price"));
        inputPrice_ = new Fl_Input(130, kTop + 296, 80, 26);
        auto* perInput = new Fl_Box(216, kTop + 296, 90, 26, tr("in and"));
        perInput->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        outputPrice_ = new Fl_Input(276, kTop + 296, 80, 26);
        auto* perOutput = new Fl_Box(362, kTop + 296, right - 362, 26,
                                     tr("out, in dollars per million tokens"));
        perOutput->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE);
        for (Fl_Input* price : {inputPrice_, outputPrice_}) {
            price->when(FL_WHEN_CHANGED);
            on<&Controller::typePrice>(price);
        }
        note(324, 40, tr("Used for the estimate and the spending limit. Check it against the "
                         "service's own price list now and then."));

        label(368, tr("Thinking"));
        effort_ = new Fl_Choice(130, kTop + 368, 200, 26);
        effort_->add(tr("Up to the model"));
        effort_->add(tr("Low"));
        effort_->add(tr("Medium"));
        effort_->add(tr("High"));
        on<&Controller::showRows>(effort_);
        note(396, 24, tr("High can cost several times as much, and may leave no room for the "
                         "drafts."));
        form_->end();

        message_ = new Fl_Box(16, kTop + 428, kWidth - 32, 60);
        message_->box(FL_DOWN_FRAME);
        message_->align(FL_ALIGN_LEFT | FL_ALIGN_INSIDE | FL_ALIGN_WRAP);

        const int y = kHeight - 42;
        test_ = new Fl_Button(16, y, 130, 28, tr("Test"));
        test_->tooltip(tr("Send a very short question, to see whether the key and model work."));
        on<&Controller::test>(test_);
        auto* cancel = new Fl_Button(kWidth - 200, y, 86, 28, tr("Cancel"));
        on<&Controller::cancel>(cancel);
        save_ = new Fl_Return_Button(kWidth - 106, y, 90, 28, tr("Save"));
        on<&Controller::save>(save_);
        dialog_.end();
        dialog_.callback(
            [](Fl_Widget*, void* data) { static_cast<Controller*>(data)->cancel(); }, this);
    }

    DraftingModel& choice() { return settings_.models[shown_]; }
    AiService& service() { return *settings_.find(choice().service); }

    void say(const std::string& text) {
        std::string escaped;
        for (const char c : text) escaped += c == '@' ? "@@" : std::string(1, c);
        message_->copy_label(escaped.c_str());
        message_->redraw();
    }

    /// Put one of the models in the fields.
    void showModel(std::size_t index) {
        shown_ = index;
        const DraftingModel& shown = choice();
        const AiService& at = service();
        for (std::size_t i = 0; i < settings_.services.size(); ++i) {
            if (settings_.services[i].id == at.id) service_->value(static_cast<int>(i));
        }
        url_->value(at.url.c_str());
        at.ownUrl ? url_->activate() : url_->deactivate();
        key_->value("");
        at.keyPage.empty() ? keyPage_->deactivate() : keyPage_->activate();
        model_->value(shown.model.c_str());
        inputPrice_->value(priceText(shown.inputPrice).c_str());
        outputPrice_->value(priceText(shown.outputPrice).c_str());
        effort_->value(0);
        for (int i = 0; i < 4; ++i) {
            if (shown.effort == kEfforts[i]) effort_->value(i);
        }
        showKeyNote();
        listModels("");
        showRows();
        say("");
    }

    /// What is in the fields, as far as it makes sense already.
    void takeFields(AiSettings& to) const {
        DraftingModel& model = to.models[shown_];
        AiService& at = *to.find(model.service);
        if (at.ownUrl) at.url = trimmed(url_->value());
        const std::string key = cleanKey(key_->value());
        if (!key.empty()) at.key = key;
        model.model = trimmed(model_->value());
        model.effort = kEfforts[std::max(0, effort_->value())];
        double input = -1.0;
        double output = -1.0;
        const bool good =
            readPrice(inputPrice_->value(), input) && readPrice(outputPrice_->value(), output);
        model.inputPrice = good ? input : -1.0;
        model.outputPrice = good ? output : -1.0;
    }

    /// One line for each model, and what is still missing.
    void showRows() {
        AiSettings now = settings_;
        takeFields(now);
        for (std::size_t i = 0; i < rows_.size(); ++i) {
            const DraftingModel& model = now.models[i];
            std::string text = std::to_string(i + 1) + ".  ";
            if (model.model.empty() && !model.on) {
                text += tr("Not used");
            } else {
                text += now.serviceOf(model).name + ":  " +
                        (model.model.empty() ? tr("no model chosen yet")
                                             : draftingModelName(model.model, model.effort));
                const std::string problem = now.problemWith(i);
                if (!problem.empty() && !model.model.empty()) text += "  (" + problem + ")";
            }
            std::string escaped;
            for (const char c : text) escaped += c == '@' ? "@@" : std::string(1, c);
            rows_[i].name->copy_label(escaped.c_str());
            rows_[i].name->value(i == shown_);
            rows_[i].on->value(model.on);
        }
    }

    void typePrice() {
        showRows();
        say("");
    }

    void chooseRow() {
        std::size_t wanted = shown_;
        for (std::size_t i = 0; i < rows_.size(); ++i) {
            if (i != shown_ && rows_[i].name->value()) wanted = i;
        }
        if (readFields()) showModel(wanted);
        else showRows();
    }

    void changeOn() {
        for (std::size_t i = 0; i < rows_.size(); ++i) {
            settings_.models[i].on = rows_[i].on->value() != 0;
        }
        showRows();
    }

    void showKeyNote() {
        const AiService& shown = service();
        std::string text;
        if (!shown.key.empty()) {
            text = tr("The key is {key}  To replace it, paste another one.",
                      {{"key", keyHint(shown.key)}});
        } else if (!shown.activeKey().empty()) {
            text = tr("Using the key in {place}: {key}",
                      {{"place", shown.keyVariable}, {"key", keyHint(shown.activeKey())}});
        } else if (shown.keyPage.empty()) {
            text = tr("Leave this empty if the service doesn't need a key.");
        } else {
            text = tr("No key yet. What you send is charged to the account that the key is from.");
        }
        shown.key.empty() ? removeKey_->deactivate() : removeKey_->activate();
        keyNote_->copy_label(text.c_str());
        keyNote_->redraw();
    }

    /// Take over what is in the fields. False when something isn't right.
    bool readFields() {
        double price = -1.0;
        if (!readPrice(inputPrice_->value(), price) || !readPrice(outputPrice_->value(), price)) {
            say(tr("The price must be a number, such as 1.50."));
            return false;
        }
        takeFields(settings_);
        if (key_->size() > 0) {
            key_->value("");
            showKeyNote();
        }
        return true;
    }

    void changeService() {
        const auto chosen = static_cast<std::size_t>(std::max(0, service_->value()));
        if (!readFields()) {
            showModel(shown_);
            say(tr("The price must be a number, such as 1.50."));
            return;
        }
        // Models have other names at other services. Keep this one in case the
        // user comes back.
        const bool on = choice().on;
        left_[{shown_, choice().service}] = choice();
        const AiService& next = settings_.services[chosen];
        const auto before = left_.find({shown_, next.id});
        choice() = before == left_.end() ? usualModelOf(next) : before->second;
        choice().on = on;
        showModel(shown_);
    }

    void openKeyPage() {
        const std::string page = service().keyPage;
        if (!page.empty() && !fl_open_uri(page.c_str())) {
            say(tr("The page for keys is {address}", {{"address", page}}));
        }
    }

    void removeKey() {
        service().key.clear();
        key_->value("");
        showKeyNote();
        showRows();
        say(tr("The key is removed when you choose Save."));
    }

    void listModels(const std::string& filter) {
        models_->clear();
        found_.clear();
        std::vector<std::string> words;
        std::istringstream in(lowerCase(filter));
        for (std::string word; in >> word;) words.push_back(word);
        static const int widths[] = {400, 0};
        models_->column_widths(widths);
        for (const auto& model : known_[service().id]) {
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
        for (const auto& model : known_[service().id]) {
            if (model.id == id && model.inputPrice >= 0.0 && model.outputPrice >= 0.0) {
                input = model.inputPrice;
                output = model.outputPrice;
                return;
            }
        }
        // Using one's own computer is free.
        if (!listPrice(service().id, id, input, output) && service().id == "ollama") {
            input = output = 0.0;
        }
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
        showRows();
    }

    void pickModel() {
        const int line = models_->value();
        if (line < 1 || line > static_cast<int>(found_.size())) return;
        const std::string& id = found_[static_cast<std::size_t>(line - 1)];
        if (id == model_->value()) return;
        model_->value(id.c_str());
        // Whoever fills in an empty row wants to use it.
        if (choice().model.empty()) choice().on = true;
        showPrice();
        showRows();
        say(inputPrice_->size() > 0
                ? ""
                : tr("The price of this model isn't known. Look it up and enter it."));
    }

    bool readyToConnect(bool needsKey) {
        if (!readFields()) return false;
        std::string error;
        if (!checkServiceUrl(service().url, !service().activeKey().empty(), error)) {
            say(error);
            return false;
        }
        if (needsKey && service().activeKey().empty() && !service().keyPage.empty()) {
            say(tr("Paste your API key first."));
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
        if (!readyToConnect(service().id != "openrouter")) return;
        const AiService shown = service();
        std::vector<AiModel> list;
        std::string error;
        bool ok = false;
        ChatClient first(shown.url, shown.activeKey());  // prepares the connection library
        inBackground(tr("Asking for the list of models..."), [&](const auto& stopped) {
            ok = ChatClient(shown.url, shown.activeKey(), stopped).listModels(list, error);
        });
        if (!ok) {
            say(error);
            return;
        }
        known_[service().id] = std::move(list);
        listModels("");
        say(trn("{n} model. Click it to use it.",
                "{n} models. Click one, or type part of a name to find it.",
                static_cast<long long>(found_.size())));
    }

    void test() {
        if (!readyToConnect(true)) return;
        const AiService shown = service();
        const DraftingModel model = choice();
        if (model.model.empty()) {
            say(tr("Choose a model first."));
            return;
        }
        ChatRequest request;
        request.model = model.model;
        request.effort = model.effort;
        request.text = "Reply with the word: ready";
        request.maxTokens = 1000;
        ChatReply reply;
        ChatClient first(shown.url, shown.activeKey());
        inBackground(tr("Waiting for the model..."), [&](const auto& stopped) {
            reply = ChatClient(shown.url, shown.activeKey(), stopped).send(request);
        });
        // An answer that only ran out of room shows that everything works.
        const bool works =
            reply.outcome == ChatOutcome::Answered || reply.outcome == ChatOutcome::CutOff;
        say(works ? tr("It works: {model} answered.", {{"model", model.model}}) : reply.message);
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
        for (std::size_t i = 0; i < rows_.size(); ++i) {
            const AiService& at = settings_.serviceOf(settings_.models[i]);
            const bool inUse = i == shown_ || settings_.models[i].on;
            if (inUse && !at.url.empty() &&
                !checkServiceUrl(at.url, !at.activeKey().empty(), error)) {
                showModel(i);
                say(error);
                return;
            }
        }
        if (!saveAiSettings(file_, settings_, error)) {
            say(error);
            return;
        }
        saved_ = true;
        dialog_.hide();
    }

    std::filesystem::path file_;
    AiSettings settings_;
    std::size_t shown_ = 0;  // the model in the fields
    std::map<std::string, std::vector<AiModel>> known_;  // by service
    /// What was chosen before the service was changed, by row and service.
    std::map<std::pair<std::size_t, std::string>, DraftingModel> left_;
    std::vector<std::string> found_;  // models in the list, line by line
    std::atomic<bool> stop_{false};
    bool busy_ = false;
    bool saved_ = false;

    struct Row {
        Fl_Check_Button* on = nullptr;
        Fl_Button* name = nullptr;
    };

    Fl_Double_Window dialog_;
    std::array<Row, 4> rows_;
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
