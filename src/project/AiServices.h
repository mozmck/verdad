#ifndef VERDAD_PROJECT_AI_SERVICES_H
#define VERDAD_PROJECT_AI_SERVICES_H

#include <array>
#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace verdad {

/// A service with models that can draft translations, and how this computer
/// reaches it.
struct AiService {
    std::string id;           // used in the settings file and in run records
    std::string name;         // shown to the user
    std::string url;          // the part before "/chat/completions"
    bool ownUrl = false;      // the user can change the address
    std::string keyVariable;  // environment variable that can hold the key
    std::string keyPage;      // web page where a key is made
    std::string usualModel;   // the one to begin with, if there is one

    std::string key;  // the stored key

    /// The stored key, or else the one in the environment variable.
    std::string activeKey() const;
};

/// A model that drafts translations. Prices are in dollars per million tokens;
/// a negative price isn't known.
struct DraftingModel {
    bool on = false;
    std::string service;  // its ID
    std::string model;
    std::string effort;  // how long the model may think: "", low, medium, high
    double inputPrice = -1.0;
    double outputPrice = -1.0;

    bool pricesKnown() const { return inputPrice >= 0.0 && outputPrice >= 0.0; }
};

struct AiSettings {
    std::vector<AiService> services;
    /// Every one that is on drafts each passage. The first one is the main one.
    std::array<DraftingModel, 4> models;

    AiService* find(const std::string& id);
    const AiService& serviceOf(const DraftingModel& model) const;

    /// Why a model can't draft, such as "no API key yet", or "".
    std::string problemWith(std::size_t index) const;
};

/// The services Verdad knows, without any keys, and one model to begin with.
AiSettings defaultAiSettings();

/// The model that a service begins with, with its price. It may have no name.
DraftingModel usualModelOf(const AiService& service);

/// Read the settings file. A missing file gives the defaults.
bool loadAiSettings(const std::filesystem::path& path, AiSettings& out, std::string& error);

/// Write the settings file so that only this user can read it.
bool saveAiSettings(const std::filesystem::path& path,
                    const AiSettings& settings,
                    std::string& error);

/// Enough of a key to recognize it by, such as "...x7Qa".
std::string keyHint(const std::string& key);

/// Remove spaces and line breaks picked up when copying a key.
std::string cleanKey(const std::string& text);

/// Check an address. A key is only sent over a secure connection, or to this
/// computer.
bool checkServiceUrl(const std::string& url, bool hasKey, std::string& error);

/// List price of a model, for services that don't report prices themselves.
bool listPrice(const std::string& serviceId,
               const std::string& model,
               double& inputPrice,
               double& outputPrice);

} // namespace verdad

#endif // VERDAD_PROJECT_AI_SERVICES_H
