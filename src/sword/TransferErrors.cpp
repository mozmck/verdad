#include "sword/TransferErrors.h"

#include "app/Translations.h"
#include "sword/ModuleInstallManager.h"
#include "sword/ModuleSourceConfig.h"
#include "sword/SwordPaths.h"

#include <sstream>

namespace verdad {
namespace {

/// What the transport itself says, or empty.
std::string transportProblem(const VerdadInstallMgr& manager) {
    switch (manager.lastFailureKind()) {
    case FailureKind::None: return "";
    case FailureKind::NotFound: return tr("not found");
    case FailureKind::NetworkTimeout: return tr("connection timed out");
    case FailureKind::Tls: return tr("TLS/SSL verification failed");
    case FailureKind::Redirect: return tr("redirect error");
    case FailureKind::HttpStatus: return "HTTP " + std::to_string(manager.lastHttpStatus());
    case FailureKind::Cancelled: return tr("cancelled");
    default: return manager.lastFailureDetail();
    }
}

void addTransfer(std::ostringstream& message, const VerdadInstallMgr& manager) {
    const std::string source = manager.lastTransferSourceCaption().empty()
                                   ? manager.lastTransferSourceHost()
                                   : manager.lastTransferSourceCaption();
    message << transferErrorSummary(manager.lastTransferResult(),
                                    manager.lastTransferSourceType());
    if (!source.empty()) message << "\n" << tr("Source: {name}", {{"name", source}});
    if (!manager.lastTransferSourceType().empty()) {
        message << "\n" << tr("Protocol: {name}", {{"name", manager.lastTransferSourceType()}});
    }
    if (!manager.lastTransferPath().empty()) {
        message << "\n" << tr("Remote path: {path}", {{"path", manager.lastTransferPath()}});
    }
}

void addTransport(std::ostringstream& message, const VerdadInstallMgr& manager) {
    const std::string problem = transportProblem(manager);
    if (problem.empty()) return;
    message << "\n\n" << tr("Transport diagnostic: {problem}", {{"problem", problem}});
}

} // namespace

std::string refreshFailureBrief(int result, const VerdadInstallMgr& manager) {
    const std::string problem = transportProblem(manager);
    if (!problem.empty()) return problem;
    if (manager.lastTransferResult() != 0) {
        return transferErrorBrief(manager.lastTransferResult());
    }
    if (result == -1) return tr("the list could not be updated");
    return transferErrorBrief(result);
}

std::string describeRefreshFailure(const std::string& source, int result,
                                   const VerdadInstallMgr& manager) {
    std::ostringstream message;
    message << (source.empty() ? std::string(tr("The list of sources could not be refreshed."))
                               : tr("Refreshing {source} failed.", {{"source", source}}))
            << "\n\n";
    if (manager.lastTransferResult() != 0) {
        addTransfer(message, manager);
        message << "\n" << tr("Refresh error code: {number}", {{"number", std::to_string(result)}});
    } else if (result == kTransferErrorInvalidMetadata) {
        message << tr("The downloaded source metadata was invalid or empty.");
    } else if (result == -1) {
        message << tr("The source metadata could not be updated.");
    } else {
        message << tr("The source refresh failed with error code {number}.",
                      {{"number", std::to_string(result)}});
    }
    addTransport(message, manager);
    return message.str();
}

std::string installFailureBrief(int result, const VerdadInstallMgr& manager) {
    const std::string problem = transportProblem(manager);
    if (!problem.empty()) return problem;
    if (manager.lastTransferResult() != 0) {
        return transferErrorBrief(manager.lastTransferResult());
    }
    return result == 1 ? tr("not in the source's list") : tr("its files could not be used");
}

std::string describeInstallFailure(const std::string& moduleName, const std::string& source,
                                   int result, const VerdadInstallMgr& manager) {
    std::ostringstream message;
    const TextValues names{{"module", moduleName}, {"source", source}};
    message << (source.empty() ? tr("Installing {module} failed.", names)
                               : tr("Installing {module} from {source} failed.", names))
            << "\n\n";
    if (manager.lastTransferResult() != 0) {
        addTransfer(message, manager);
        message << "\n"
                << tr("Transfer error code: {number}",
                      {{"number", std::to_string(manager.lastTransferResult())}});
    } else if (result == kTransferErrorInvalidMetadata) {
        message << tr("The downloaded source metadata was invalid or empty.");
    } else if (result == 1) {
        message << tr("The module was not found in the source's list. Refresh the source.");
    } else if (result == -1) {
        message << tr("The download completed, but copying the module into {folder} failed.",
                      {{"folder", defaultUserSwordDataPath()}});
    } else if (result == -9) {
        message << tr("The install was aborted before completion.");
    } else if (result < 0) {
        message << tr("The installer failed after the download step.");
    } else {
        message << tr("A local file operation failed while installing the module.");
    }
    message << "\n" << tr("Install error code: {number}", {{"number", std::to_string(result)}});
    addTransport(message, manager);
    return message.str();
}

} // namespace verdad
