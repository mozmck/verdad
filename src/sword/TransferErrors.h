#ifndef VERDAD_TRANSFER_ERRORS_H
#define VERDAD_TRANSFER_ERRORS_H

#include <string>

namespace verdad {

class VerdadInstallMgr;

/// What went wrong when `manager` refreshed a source, in a few words.
std::string refreshFailureBrief(int result, const VerdadInstallMgr& manager);

/// The same as a text for a message box.
std::string describeRefreshFailure(const std::string& source, int result,
                                   const VerdadInstallMgr& manager);

/// What went wrong when a module was installed, in a few words.
std::string installFailureBrief(int result, const VerdadInstallMgr& manager);

std::string describeInstallFailure(const std::string& moduleName, const std::string& source,
                                   int result, const VerdadInstallMgr& manager);

} // namespace verdad

#endif // VERDAD_TRANSFER_ERRORS_H
