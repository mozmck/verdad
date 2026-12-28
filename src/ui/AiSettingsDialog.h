#ifndef VERDAD_AI_SETTINGS_DIALOG_H
#define VERDAD_AI_SETTINGS_DIALOG_H

#include <filesystem>

namespace verdad {

/// Lets the user choose the AI models that draft, and enter API keys.
class AiSettingsDialog {
public:
    /// Returns true when the settings were saved to the file.
    static bool open(const std::filesystem::path& file);
};

} // namespace verdad

#endif // VERDAD_AI_SETTINGS_DIALOG_H
