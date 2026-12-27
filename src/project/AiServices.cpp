#include "project/AiServices.h"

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

AiService& AiSettings::currentService() {
    AiService* service = find(current);
    return service ? *service : services.front();
}

const AiService& AiSettings::currentService() const {
    return const_cast<AiSettings*>(this)->currentService();
}

AiSettings defaultAiSettings() {
    AiService gemini;
    gemini.id = "gemini";
    gemini.name = "Gemini (Google)";
    gemini.url = "https://generativelanguage.googleapis.com/v1beta/openai";
    gemini.keyVariable = "GEMINI_API_KEY";
    gemini.keyPage = "https://aistudio.google.com/apikey";
    gemini.model = "gemini-4-carbon";
    listPrice(gemini.id, gemini.model, gemini.inputPrice, gemini.outputPrice);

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
    ollama.inputPrice = 0.0;
    ollama.outputPrice = 0.0;

    AiService other;
    other.id = "other";
    other.name = "Other (OpenAI-compatible)";
    other.ownUrl = true;

    AiSettings out;
    out.services = {gemini, openRouter, ollama, other};
    out.current = gemini.id;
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

    if (out.find(values["service"])) out.current = values["service"];
    for (auto& service : out.services) {
        const std::string prefix = service.id + ".";
        auto read = [&](const char* name, std::string& target) {
            const auto found = values.find(prefix + name);
            if (found != values.end()) target = found->second;
        };
        read("key", service.key);
        read("model", service.model);
        read("effort", service.effort);
        // The other addresses are fixed, so a key can't be sent elsewhere.
        if (service.ownUrl) read("url", service.url);
        std::string price;
        if (values.count(prefix + "input_price")) {
            read("input_price", price);
            service.inputPrice = priceFromText(price);
            read("output_price", price);
            service.outputPrice = priceFromText(price);
        }
    }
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
            "# a key can spend the credit of its account.\n"
         << "service=" << oneLine(settings.current) << '\n';
    for (const auto& service : settings.services) {
        const std::string prefix = service.id + ".";
        if (!service.key.empty()) file << prefix << "key=" << cleanKey(service.key) << '\n';
        if (service.ownUrl) file << prefix << "url=" << oneLine(service.url) << '\n';
        file << prefix << "model=" << oneLine(service.model) << '\n'
             << prefix << "effort=" << oneLine(service.effort) << '\n';
        if (service.pricesKnown()) {
            file << prefix << "input_price=" << priceText(service.inputPrice) << '\n'
                 << prefix << "output_price=" << priceText(service.outputPrice) << '\n';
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
