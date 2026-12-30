#ifndef VERDAD_SWORD_MODULESOURCECONFIG_H
#define VERDAD_SWORD_MODULESOURCECONFIG_H

#include <cstddef>
#include <string>
#include <vector>

namespace verdad {

struct MasterRepoEntry {
    std::string uid;
    std::string type;
    std::string caption;
    std::string source;
    std::string directory;
    std::string username;
    std::string pass;
    bool remove = false;
    bool explicitPreference = false;
    // Alternate transports for the same caption, in fallback order.
    std::vector<MasterRepoEntry> fallbacks;
};

std::vector<MasterRepoEntry> parseMasterRepoList(const std::string& text);
bool isSafeSourceUid(const std::string& uid);
bool isSupportedRemoteSourceType(const std::string& type);
bool isInsecureRemoteSourceType(const std::string& type);
std::vector<MasterRepoEntry> selectPreferredMasterEntries(
    std::vector<MasterRepoEntry> entries);
void preferSecureTransport(MasterRepoEntry& entry);
const std::vector<std::string>& defaultEnabledMasterRepoCaptions();

/// Adds the default sources that aren't known yet to both lists. So a source that a
/// newer Verdad brings is shown once, and stays hidden if the user hides it then.
bool showNewDefaultSources(std::vector<std::string>& shown, std::vector<std::string>& known);

bool sourceMetadataLooksUsable(const std::string& uidDir,
                               size_t* confCount = nullptr,
                               std::string* reason = nullptr);
bool validateMetadataArchive(const std::string& archivePath,
                             size_t* expectedConfCount = nullptr,
                             std::string* reason = nullptr);

constexpr int kTransferErrorInvalidMetadata = -6;

std::string transferErrorSummary(int rc, const std::string& protocol = {});
std::string transferErrorBrief(int rc);

}  // namespace verdad

#endif  // VERDAD_SWORD_MODULESOURCECONFIG_H
