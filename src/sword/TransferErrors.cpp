#include "sword/TransferErrors.h"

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
    case FailureKind::NotFound: return "not found";
    case FailureKind::NetworkTimeout: return "connection timed out";
    case FailureKind::Tls: return "TLS/SSL verification failed";
    case FailureKind::Redirect: return "redirect error";
    case FailureKind::HttpStatus: return "HTTP " + std::to_string(manager.lastHttpStatus());
    case FailureKind::Cancelled: return "cancelled";
    default: return manager.lastFailureDetail();
    }
}

void addTransfer(std::ostringstream& message, const VerdadInstallMgr& manager) {
    const std::string source = manager.lastTransferSourceCaption().empty()
                                   ? manager.lastTransferSourceHost()
                                   : manager.lastTransferSourceCaption();
    message << transferErrorSummary(manager.lastTransferResult(),
                                    manager.lastTransferSourceType());
    if (!source.empty()) message << "\nSource: " << source;
    if (!manager.lastTransferSourceType().empty()) {
        message << "\nProtocol: " << manager.lastTransferSourceType();
    }
    if (!manager.lastTransferPath().empty()) {
        message << "\nRemote path: " << manager.lastTransferPath();
    }
}

void addTransport(std::ostringstream& message, const VerdadInstallMgr& manager) {
    const std::string problem = transportProblem(manager);
    if (!problem.empty()) message << "\n\nTransport diagnostic: " << problem;
}

} // namespace

std::string refreshFailureBrief(int result, const VerdadInstallMgr& manager) {
    const std::string problem = transportProblem(manager);
    if (!problem.empty()) return problem;
    if (manager.lastTransferResult() != 0) {
        return transferErrorBrief(manager.lastTransferResult());
    }
    if (result == -1) return "the list could not be updated";
    return transferErrorBrief(result);
}

std::string describeRefreshFailure(const std::string& source, int result,
                                   const VerdadInstallMgr& manager) {
    std::ostringstream message;
    message << "Refreshing " << source << " failed.\n\n";
    if (manager.lastTransferResult() != 0) {
        addTransfer(message, manager);
        message << "\nRefresh error code: " << result;
    } else if (result == kTransferErrorInvalidMetadata) {
        message << "The downloaded source metadata was invalid or empty.";
    } else if (result == -1) {
        message << "The source metadata could not be updated.";
    } else {
        message << "The source refresh failed with error code " << result << ".";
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
    return result == 1 ? "not in the source's list" : "its files could not be used";
}

std::string describeInstallFailure(const std::string& moduleName, const std::string& source,
                                   int result, const VerdadInstallMgr& manager) {
    std::ostringstream message;
    message << "Installing " << moduleName;
    if (!source.empty()) message << " from " << source;
    message << " failed.\n\n";
    if (manager.lastTransferResult() != 0) {
        addTransfer(message, manager);
        message << "\nTransfer error code: " << manager.lastTransferResult();
    } else if (result == kTransferErrorInvalidMetadata) {
        message << "The downloaded source metadata was invalid or empty.";
    } else if (result == 1) {
        message << "The module was not found in the source's list. Refresh the source.";
    } else if (result == -1) {
        message << "The download completed, but copying the module into "
                << defaultUserSwordDataPath() << " failed.";
    } else if (result == -9) {
        message << "The install was aborted before completion.";
    } else if (result < 0) {
        message << "The installer failed after the download step.";
    } else {
        message << "A local file operation failed while installing the module.";
    }
    message << "\nInstall error code: " << result;
    addTransport(message, manager);
    return message.str();
}

} // namespace verdad
