#include "project/AiServices.h"

#include "project/ProjectRecord.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <locale>
#include <map>
#include <sstream>

namespace verdad {
namespace {

namespace fs = std::filesystem;

struct ListedPrice {
    const char* service;
    const char* model;
    double input;
    double output;
};

// Paid prices from https://ai.google.dev/gemini-api/docs/pricing, read on
// 26 December 2026. Gemini 3.8 Flash has its price from 1 January 2027.
constexpr ListedPrice kListedPrices[] = {
    {"gemini", "gemini-4-carbon", 4.00, 20.00},
    {"gemini", "gemini-4-neon", 3.00, 15.00},
    {"gemini", "gemini-4-hydrogen", 1.50, 7.50},
    {"gemini", "gemini-helium", 1.50, 7.50},
    {"gemini", "gemini-3.8-flash", 1.50, 7.50},
};

std::string trimmed(const std::string& text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return "";
    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

std::string oneLine(std::string text) {
    std::replace_if(text.begin(), text.end(),
                    [](unsigned char c) { return c < 0x20 || c == 0x7F; }, ' ');
    return trimmed(text);
}

// Prices are read and written the same way whatever the system's language.
std::string priceText(double price) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << price;
    return out.str();
}

double priceFromText(const std::string& text) {
    std::istringstream in(text);
    in.imbue(std::locale::classic());
    double price = -1.0;
    return in >> price && price >= 0.0 && price < 1e6 ? price : -1.0;
}

std::string lowerCase(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

/// Where a model is in the settings file.
std::string modelPrefix(std::size_t index) {
    return "model" + std::to_string(index + 1) + ".";
}

} // namespace

std::string AiService::activeKey() const {
    if (!key.empty() || keyVariable.empty()) return key;
    const char* value = std::getenv(keyVariable.c_str());
    return value ? cleanKey(value) : std::string();
}

AiService* AiSettings::find(const std::string& id) {
    for (auto& service : services) {
        if (service.id == id) return &service;
    }
    return nullptr;
}

const AiService& AiSettings::serviceOf(const DraftingModel& model) const {
    const AiService* service = const_cast<AiSettings*>(this)->find(model.service);
    return service ? *service : services.front();
}

std::string AiSettings::problemWith(std::size_t index) const {
    const DraftingModel& model = models[index];
    const AiService& service = serviceOf(model);
    if (service.url.empty()) return "no address yet";
    if (service.activeKey().empty() && !service.keyPage.empty()) return "no API key yet";
    if (model.model.empty()) return "no model chosen yet";
    if (!model.pricesKnown()) return "no price yet";
    // Their drafts couldn't be told apart.
    for (std::size_t i = 0; i < index; ++i) {
        if (models[i].on && draftingModelName(models[i].model, models[i].effort) ==
                                draftingModelName(model.model, model.effort)) {
            return "the same as model " + std::to_string(i + 1);
        }
    }
    return "";
}

DraftingModel usualModelOf(const AiService& service) {
    DraftingModel out;
    out.service = service.id;
    out.model = service.usualModel;
    // Using one's own computer is free.
    if (service.id == "ollama") out.inputPrice = out.outputPrice = 0.0;
    listPrice(service.id, out.model, out.inputPrice, out.outputPrice);
    return out;
}

AiSettings defaultAiSettings() {
    AiService gemini;
    gemini.id = "gemini";
    gemini.name = "Gemini (Google)";
    gemini.url = "https://generativelanguage.googleapis.com/v1beta/openai";
    gemini.keyVariable = "GEMINI_API_KEY";
    gemini.keyPage = "https://aistudio.google.com/apikey";
    gemini.usualModel = "gemini-4-carbon";

    AiService openRouter;
    openRouter.id = "openrouter";
    openRouter.name = "OpenRouter";
    openRouter.url = "https://openrouter.ai/api/v1";
    openRouter.keyVariable = "OPENROUTER_API_KEY";
    openRouter.keyPage = "https://openrouter.ai/settings/keys";

    AiService ollama;
    ollama.id = "ollama";
    ollama.name = "Ollama (your own computer)";
    ollama.url = "http://localhost:11434/v1";
    ollama.ownUrl = true;

    AiService other;
    other.id = "other";
    other.name = "Other (OpenAI-compatible)";
    other.ownUrl = true;

    AiSettings out;
    out.services = {gemini, openRouter, ollama, other};
    out.models[0] = usualModelOf(gemini);
    out.models[0].on = true;
    for (std::size_t i = 1; i < out.models.size(); ++i) out.models[i].service = gemini.id;
    return out;
}

bool loadAiSettings(const fs::path& path, AiSettings& out, std::string& error) {
    out = defaultAiSettings();
    std::error_code problem;
    if (!fs::exists(path, problem)) return true;
    std::ifstream file(path);
    if (!file.is_open()) {
        error = "The AI settings could not be read.";
        return false;
    }

    std::map<std::string, std::string> values;
    std::string line;
    while (std::getline(file, line)) {
        const auto equals = line.find('=');
        if (line.empty() || line[0] == '#' || equals == std::string::npos) continue;
        values[trimmed(line.substr(0, equals))] = trimmed(line.substr(equals + 1));
    }

    auto read = [&](const std::string& name, std::string& target) {
        const auto found = values.find(name);
        if (found != values.end()) target = found->second;
    };
    auto readModel = [&](const std::string& prefix, DraftingModel& model) {
        read(prefix + "model", model.model);
        read(prefix + "effort", model.effort);
        if (values.count(prefix + "input_price")) {
            model.inputPrice = priceFromText(values[prefix + "input_price"]);
            model.outputPrice = priceFromText(values[prefix + "output_price"]);
        }
    };
    for (auto& service : out.services) {
        read(service.id + ".key", service.key);
        // The other addresses are fixed, so a key can't be sent elsewhere.
        if (service.ownUrl) read(service.id + ".url", service.url);
    }

    if (values.count(modelPrefix(0) + "service")) {
        for (std::size_t i = 0; i < out.models.size(); ++i) {
            const std::string prefix = modelPrefix(i);
            DraftingModel model;
            model.service = values[prefix + "service"];
            if (!out.find(model.service)) model.service = out.services.front().id;
            model.on = values[prefix + "on"] == "yes";
            readModel(prefix, model);
            out.models[i] = model;
        }
        return true;
    }

    // Before 28 December 2026 there was one model for each service, and only
    // one of them was used. Keep the others where there is a model.
    const std::string current = out.find(values["service"]) ? values["service"]
                                                            : out.services.front().id;
    std::size_t next = 1;
    for (const auto& service : out.services) {
        DraftingModel model = usualModelOf(service);
        readModel(service.id + ".", model);
        if (service.id == current) {
            model.on = true;
            out.models[0] = model;
        } else if (!model.model.empty() && (!service.key.empty() || service.keyPage.empty()) &&
                   next < out.models.size()) {
            out.models[next++] = model;
        }
    }
    for (; next < out.models.size(); ++next) out.models[next].service = current;
    return true;
}

bool saveAiSettings(const fs::path& path, const AiSettings& settings, std::string& error) {
    auto fail = [&] {
        error = "The AI settings could not be saved in " + path.u8string() + ".";
        return false;
    };
    std::error_code problem;
    fs::create_directories(path.parent_path(), problem);

    // Write a new file and swap it in, so that a failure can't lose a key.
    // It is made private before the keys go in.
    fs::path fresh = path;
    fresh += ".new";
    fs::remove(fresh, problem);
    std::ofstream file(fresh);
    if (!file.is_open()) return fail();
#ifndef _WIN32
    fs::permissions(fresh, fs::perms::owner_read | fs::perms::owner_write, problem);
    if (problem) {
        file.close();
        std::error_code ignored;
        fs::remove(fresh, ignored);
        return fail();
    }
#endif
    file << "# AI services for drafting translations. Keep this file private: anyone with\n"
            "# a key can spend the credit of its account.\n";
    for (const auto& service : settings.services) {
        const std::string prefix = service.id + ".";
        if (!service.key.empty()) file << prefix << "key=" << cleanKey(service.key) << '\n';
        if (service.ownUrl) file << prefix << "url=" << oneLine(service.url) << '\n';
    }
    for (std::size_t i = 0; i < settings.models.size(); ++i) {
        const DraftingModel& model = settings.models[i];
        const std::string prefix = modelPrefix(i);
        file << prefix << "on=" << (model.on ? "yes" : "no") << '\n'
             << prefix << "service=" << oneLine(model.service) << '\n'
             << prefix << "model=" << oneLine(model.model) << '\n'
             << prefix << "effort=" << oneLine(model.effort) << '\n';
        if (model.pricesKnown()) {
            file << prefix << "input_price=" << priceText(model.inputPrice) << '\n'
                 << prefix << "output_price=" << priceText(model.outputPrice) << '\n';
        }
    }
    file.close();
    if (!file.fail()) fs::rename(fresh, path, problem);
    if (file.fail() || problem) {
        std::error_code ignored;
        fs::remove(fresh, ignored);
        return fail();
    }
    return true;
}

std::string keyHint(const std::string& key) {
    // A short key would give away too much of itself.
    return key.size() < 12 ? "..." : "..." + key.substr(key.size() - 4);
}

std::string cleanKey(const std::string& text) {
    std::string out;
    std::copy_if(text.begin(), text.end(), std::back_inserter(out),
                 [](unsigned char c) { return c > 0x20 && c < 0x7F; });
    return out;
}

bool checkServiceUrl(const std::string& url, bool hasKey, std::string& error) {
    auto fail = [&](const std::string& message) {
        error = message;
        return false;
    };
    const std::string lower = lowerCase(url);
    const bool secure = lower.compare(0, 8, "https://") == 0;
    if (!secure && lower.compare(0, 7, "http://") != 0) {
        return fail("The address must start with https:// or http://.");
    }
    const std::size_t start = secure ? 8 : 7;
    const std::string host = lower.substr(start, lower.find_first_of("/?#", start) - start);
    if (host.empty() || host.find('@') != std::string::npos ||
        std::any_of(url.begin(), url.end(),
                    [](unsigned char c) { return c <= 0x20 || c == 0x7F; })) {
        return fail("The address isn't valid.");
    }
    const std::string name =
        host[0] == '[' ? host.substr(0, host.find(']') + 1) : host.substr(0, host.find(':'));
    const bool thisComputer = name == "localhost" || name == "127.0.0.1" || name == "[::1]";
    if (hasKey && !secure && !thisComputer) {
        return fail("This address isn't secure, so the API key would be readable on the way. "
                    "Use an https:// address, or remove the key.");
    }
    return true;
}

bool listPrice(const std::string& serviceId,
               const std::string& model,
               double& inputPrice,
               double& outputPrice) {
    for (const auto& listed : kListedPrices) {
        if (serviceId == listed.service && model == listed.model) {
            inputPrice = listed.input;
            outputPrice = listed.output;
            return true;
        }
    }
    return false;
}

} // namespace verdad
