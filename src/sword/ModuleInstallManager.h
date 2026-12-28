#ifndef VERDAD_SWORD_MODULEINSTALLMANAGER_H
#define VERDAD_SWORD_MODULEINSTALLMANAGER_H

#include <installmgr.h>

#include <string>

#include "sword/HttpTransport.h"

namespace verdad {

class VerdadInstallMgr : public sword::InstallMgr {
public:
    using sword::InstallMgr::InstallMgr;

    void resetLastTransferState();
    int lastTransferResult() const;
    const std::string& lastTransferSourceCaption() const;
    const std::string& lastTransferSourceHost() const;
    const std::string& lastTransferSourceType() const;
    const std::string& lastTransferPath() const;
    bool lastTransferWasDirectory() const;

    FailureKind lastFailureKind() const { return lastFailureKind_; }
    int lastHttpStatus() const { return lastHttpStatus_; }
    const std::string& lastFailureDetail() const { return lastFailureDetail_; }

    void enforceSecureInstallConfig();
    void setMasterRepoListPath(const std::string& path);
    const std::string& masterRepoListPath() const {
        return masterRepoListPath_;
    }

    void setStatusReporter(sword::StatusReporter* reporter) {
        statusReporter = reporter;
    }

    int remoteCopy(sword::InstallSource* is,
                   const char* src,
                   const char* dest,
                   bool dirTransfer = false,
                   const char* suffix = "") override;
    int refreshRemoteSource(sword::InstallSource* is) override;
    int refreshRemoteSourceConfiguration() override;

protected:
    sword::RemoteTransport* createFTPTransport(
        const char* host,
        sword::StatusReporter* statusReporter) override;
    sword::RemoteTransport* createHTTPTransport(
        const char* host,
        sword::StatusReporter* statusReporter) override;
    virtual int downloadSourceFile(const char* type,
                                   const char* host,
                                   const char* directory,
                                   const char* remoteFile,
                                   const char* destinationPath);

private:
    struct TransferSnapshot {
        int result = 0;
        std::string sourceCaption;
        std::string sourceHost;
        std::string sourceType;
        std::string path;
        bool wasDirectory = false;
    };

    TransferSnapshot captureLastTransfer() const;
    void restoreLastTransfer(const TransferSnapshot& snapshot);
    void recordTransferAttempt(const sword::InstallSource* source,
                               const char* path,
                               bool dirTransfer,
                               int result);
    void setLastTransferResult(int result);
    bool tryDownloadMasterList(const std::string& type,
                               const std::string& host,
                               const std::string& directory,
                               const std::string& destinationPath,
                               std::string& text);

    int lastTransferResult_ = 0;
    std::string lastTransferSourceCaption_;
    std::string lastTransferSourceHost_;
    std::string lastTransferSourceType_;
    std::string lastTransferPath_;
    bool lastTransferWasDirectory_ = false;

    FailureKind lastFailureKind_ = FailureKind::None;
    int lastHttpStatus_ = 0;
    std::string lastFailureDetail_;
    std::string masterRepoListPath_;
};

void saveInstallConfPreservingLocalSources(sword::InstallMgr& manager);

}  // namespace verdad

#endif  // VERDAD_SWORD_MODULEINSTALLMANAGER_H
