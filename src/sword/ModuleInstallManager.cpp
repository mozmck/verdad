#include "sword/ModuleInstallManager.h"

#include "sword/HttpTransport.h"
#include "sword/ModuleSourceConfig.h"

#include <filemgr.h>
#include <remotetrans.h>
#include <swbuf.h>
#include <swconfig.h>
#include <zipcomprs.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace verdad {

namespace {

namespace fs = std::filesystem;

std::string safeText(const char* text) {
    return text ? std::string(text) : std::string();
}

std::string readTextFile(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return std::string();
    return std::string((std::istreambuf_iterator<char>(input)),
                       std::istreambuf_iterator<char>());
}

bool hasConfExtension(const std::string& name) {
    return name.size() > 5 &&
           name.compare(name.size() - 5, 5, ".conf") == 0;
}

bool directoryHasModuleConfs(const fs::path& directory, size_t* confCount) {
    if (confCount) *confCount = 0;
    std::error_code ec;
    if (!fs::is_directory(directory, ec) || ec) return false;

    size_t count = 0;
    fs::directory_iterator iterator(directory, ec);
    if (ec) return false;
    const fs::directory_iterator end;
    for (; iterator != end; iterator.increment(ec)) {
        if (ec) return false;
        const fs::directory_entry& entry = *iterator;
        std::error_code entryEc;
        if (!entry.is_regular_file(entryEc) || entryEc) continue;
        const std::string name = entry.path().filename().string();
        if (name == "globals.conf") continue;
        if (!hasConfExtension(name)) continue;
        const std::uintmax_t size = fs::file_size(entry.path(), entryEc);
        if (entryEc) continue;
        if (size > 0) ++count;
    }

    if (confCount) *confCount = count;
    return count > 0;
}

struct RefreshCacheGuard {
    RefreshCacheGuard(const fs::path& mods,
                      const fs::path& modsBackup,
                      const fs::path& archive,
                      const fs::path& archiveBackup,
                      const fs::path& staging,
                      const fs::path& newDirectory)
        : modsPath(mods),
          modsBackupPath(modsBackup),
          archivePath(archive),
          archiveBackupPath(archiveBackup),
          stagingPath(staging),
          newDirPath(newDirectory) {}

    ~RefreshCacheGuard() {
        std::error_code ec;
        if (committed) {
            ec.clear();
            fs::remove_all(modsBackupPath, ec);
            ec.clear();
            fs::remove_all(archiveBackupPath, ec);
            ec.clear();
            fs::remove(stagingPath, ec);
            ec.clear();
            fs::remove_all(newDirPath, ec);
            return;
        }

        // Roll back any partial staging and restore the original cache.
        // Work artifacts are always safe to remove.
        ec.clear();
        fs::remove_all(newDirPath, ec);
        ec.clear();
        fs::remove(stagingPath, ec);

        if (hadArchive) {
            ec.clear();
            fs::remove(archivePath, ec);
        }
        if (hadMods) {
            ec.clear();
            fs::remove_all(modsPath, ec);
            ec.clear();
            fs::rename(modsBackupPath, modsPath, ec);
        } else if (modsModified) {
            // Fresh refresh (no previous cache): drop the partial new target.
            ec.clear();
            fs::remove_all(modsPath, ec);
        }
        if (hadArchive) {
            ec.clear();
            fs::rename(archiveBackupPath, archivePath, ec);
        }
    }

    fs::path modsPath;
    fs::path modsBackupPath;
    fs::path archivePath;
    fs::path archiveBackupPath;
    fs::path stagingPath;
    fs::path newDirPath;
    bool hadMods = false;
    bool hadArchive = false;
    bool modsModified = false;
    bool committed = false;
};

}  // namespace

void VerdadInstallMgr::resetLastTransferState() {
    lastTransferResult_ = 0;
    lastTransferSourceCaption_.clear();
    lastTransferSourceHost_.clear();
    lastTransferSourceType_.clear();
    lastTransferPath_.clear();
    lastTransferWasDirectory_ = false;
}

int VerdadInstallMgr::lastTransferResult() const {
    return lastTransferResult_;
}

const std::string& VerdadInstallMgr::lastTransferSourceCaption() const {
    return lastTransferSourceCaption_;
}

const std::string& VerdadInstallMgr::lastTransferSourceHost() const {
    return lastTransferSourceHost_;
}

const std::string& VerdadInstallMgr::lastTransferSourceType() const {
    return lastTransferSourceType_;
}

const std::string& VerdadInstallMgr::lastTransferPath() const {
    return lastTransferPath_;
}

bool VerdadInstallMgr::lastTransferWasDirectory() const {
    return lastTransferWasDirectory_;
}

VerdadInstallMgr::TransferSnapshot
VerdadInstallMgr::captureLastTransfer() const {
    TransferSnapshot snapshot;
    snapshot.result = lastTransferResult_;
    snapshot.sourceCaption = lastTransferSourceCaption_;
    snapshot.sourceHost = lastTransferSourceHost_;
    snapshot.sourceType = lastTransferSourceType_;
    snapshot.path = lastTransferPath_;
    snapshot.wasDirectory = lastTransferWasDirectory_;
    return snapshot;
}

void VerdadInstallMgr::restoreLastTransfer(const TransferSnapshot& snapshot) {
    lastTransferResult_ = snapshot.result;
    lastTransferSourceCaption_ = snapshot.sourceCaption;
    lastTransferSourceHost_ = snapshot.sourceHost;
    lastTransferSourceType_ = snapshot.sourceType;
    lastTransferPath_ = snapshot.path;
    lastTransferWasDirectory_ = snapshot.wasDirectory;
}

void VerdadInstallMgr::recordTransferAttempt(
    const sword::InstallSource* source,
    const char* path,
    bool dirTransfer,
    int result) {
    lastTransferResult_ = result;
    if (source) {
        lastTransferSourceCaption_ = safeText(source->caption.c_str());
        lastTransferSourceHost_ = safeText(source->source.c_str());
        lastTransferSourceType_ = safeText(source->type.c_str());
    } else {
        lastTransferSourceCaption_.clear();
        lastTransferSourceHost_.clear();
        lastTransferSourceType_.clear();
    }
    lastTransferPath_ = safeText(path);
    lastTransferWasDirectory_ = dirTransfer;
}

void VerdadInstallMgr::setLastTransferResult(int result) {
    lastTransferResult_ = result;
}

int VerdadInstallMgr::remoteCopy(sword::InstallSource* is,
                                 const char* src,
                                 const char* dest,
                                 bool dirTransfer,
                                 const char* suffix) {
    resetLastTransferState();
    lastFailureKind_ = FailureKind::None;
    lastHttpStatus_ = 0;
    lastFailureDetail_.clear();
    if (is) {
        lastTransferSourceCaption_ = safeText(is->caption.c_str());
        lastTransferSourceHost_ = safeText(is->source.c_str());
        lastTransferSourceType_ = safeText(is->type.c_str());
    }
    lastTransferPath_ = safeText(src);
    lastTransferWasDirectory_ = dirTransfer;
    setUnverifiedPeerAllowed(false);
    lastTransferResult_ =
        sword::InstallMgr::remoteCopy(is, src, dest, dirTransfer, suffix);
    return lastTransferResult_;
}

int VerdadInstallMgr::refreshRemoteSource(sword::InstallSource* is) {
    if (!is || !isUserDisclaimerConfirmed()) return -1;

    const std::string uid = safeText(is->uid.c_str());
    const std::string base = privatePath ? safeText(privatePath) : std::string();
    if (base.empty() || !isSafeSourceUid(uid)) return -1;

    const fs::path basePath = fs::path(base).lexically_normal();
    const fs::path uidPath = (basePath / uid).lexically_normal();
    const std::string uidDir = uidPath.string();
    if (uidDir.empty() || uidPath.parent_path().lexically_normal() != basePath) {
        return -1;
    }

    is->flush();

    const fs::path modsPath = uidPath / "mods.d";
    const fs::path archivePath = uidPath / "mods.d.tar.gz";
    const fs::path modsBackupPath = uidPath / "mods.d.backup";
    const fs::path archiveBackupPath = uidPath / "mods.d.tar.gz.backup";
    const fs::path stagingPath = uidPath / "mods.d.tar.gz.new";
    const fs::path newDirPath = uidPath / "mods.d.new";

    std::error_code ec;
    if (!fs::is_directory(uidPath, ec) || ec) {
        ec.clear();
        fs::create_directories(uidPath, ec);
        if (ec || !fs::is_directory(uidPath, ec)) {
            is->flush();
            return -1;
        }
    }

    // Recover metadata left behind by an interrupted refresh. If the live
    // cache entry is missing but its backup survived, restore it before
    // clearing leftovers so the only usable cache is not deleted if the
    // upcoming download fails.
    auto restoreIfMissing = [&](const fs::path& live, const fs::path& backup) {
        std::error_code localEc;
        const bool liveExists = fs::exists(live, localEc);
        if (localEc) return false;
        if (liveExists) return true;
        localEc.clear();
        const bool backupExists = fs::exists(backup, localEc);
        if (localEc) return false;
        if (!backupExists) return true;
        localEc.clear();
        fs::rename(backup, live, localEc);
        return !localEc;
    };
    if (!restoreIfMissing(modsPath, modsBackupPath) ||
        !restoreIfMissing(archivePath, archiveBackupPath)) {
        is->flush();
        return -1;
    }

    // Clear stale artifacts from an interrupted refresh before touching the
    // currently cached metadata.
    const fs::path stalePaths[] = {modsBackupPath, archiveBackupPath,
                                   stagingPath, newDirPath};
    for (const fs::path& stale : stalePaths) {
        ec.clear();
        fs::remove_all(stale, ec);
        if (ec) {
            is->flush();
            return -1;
        }
    }

    int result = 0;
    {
        RefreshCacheGuard guard(modsPath, modsBackupPath, archivePath,
                                archiveBackupPath, stagingPath, newDirPath);
        result = [&]() -> int {
            ec.clear();
            if (fs::exists(modsPath, ec)) {
                if (ec) return -1;
                ec.clear();
                fs::rename(modsPath, modsBackupPath, ec);
                if (ec) return -1;
                guard.hadMods = true;
            } else if (ec) {
                return -1;
            }

            ec.clear();
            if (fs::exists(archivePath, ec)) {
                if (ec) return -1;
                ec.clear();
                fs::rename(archivePath, archiveBackupPath, ec);
                if (ec) return -1;
                guard.hadArchive = true;
            } else if (ec) {
                return -1;
            }

            const std::string stagingString = stagingPath.string();
            const int archiveRc =
                remoteCopy(is, "mods.d.tar.gz", stagingString.c_str(), false);
            recordTransferAttempt(is, "mods.d.tar.gz", false, archiveRc);
            const TransferSnapshot archiveState = captureLastTransfer();

            const std::string sourceType = safeText(is->type.c_str());
            const bool archiveDefinitelyMissing =
                lastFailureKind_ == FailureKind::NotFound ||
                lastFailureKind_ == FailureKind::None ||
                lastFailureKind_ == FailureKind::Other ||
                (sourceType != "HTTP" && sourceType != "HTTPS");

            if (archiveRc == -1 && archiveDefinitelyMissing) {
                ec.clear();
                fs::remove(stagingPath, ec);
                ec.clear();

                const std::string newDirString = newDirPath.string();
                const int fallbackRc = remoteCopy(
                    is, "mods.d", newDirString.c_str(), true, ".conf");
                recordTransferAttempt(is, "mods.d", true, fallbackRc);
                if (fallbackRc != 0) {
                    restoreLastTransfer(archiveState);
                    return fallbackRc;
                }

                size_t directoryConfCount = 0;
                if (!directoryHasModuleConfs(newDirPath,
                                             &directoryConfCount)) {
                    restoreLastTransfer(archiveState);
                    setLastTransferResult(kTransferErrorInvalidMetadata);
                    return kTransferErrorInvalidMetadata;
                }

                guard.modsModified = true;
                ec.clear();
                fs::rename(newDirPath, modsPath, ec);
                if (ec) {
                    restoreLastTransfer(archiveState);
                    return -1;
                }

                guard.committed = true;
                return 0;
            }

            if (archiveRc != 0) {
                restoreLastTransfer(archiveState);
                return archiveRc;
            }

            size_t expectedConfCount = 0;
            std::string reason;
            if (!validateMetadataArchive(stagingString, &expectedConfCount,
                                         &reason)) {
                setLastTransferResult(kTransferErrorInvalidMetadata);
                return kTransferErrorInvalidMetadata;
            }

            guard.modsModified = true;
            ec.clear();
            fs::remove_all(modsPath, ec);
            ec.clear();
            fs::create_directories(modsPath, ec);
            if (ec) {
                setLastTransferResult(kTransferErrorInvalidMetadata);
                return kTransferErrorInvalidMetadata;
            }

            const int fd =
                sword::FileMgr::openFileReadOnly(stagingString.c_str());
            if (fd < 0) {
                setLastTransferResult(kTransferErrorInvalidMetadata);
                return kTransferErrorInvalidMetadata;
            }
            const char untarRc =
                sword::ZipCompress::unTarGZ(fd, uidDir.c_str());
            sword::FileMgr::closeFile(fd);

            size_t actualConfCount = 0;
            std::string actualReason;
            const bool usable = sourceMetadataLooksUsable(
                uidDir, &actualConfCount, &actualReason);
            if (untarRc != 0 || !usable ||
                actualConfCount < expectedConfCount) {
                ec.clear();
                fs::remove_all(modsPath, ec);
                setLastTransferResult(kTransferErrorInvalidMetadata);
                return kTransferErrorInvalidMetadata;
            }

            ec.clear();
            fs::remove(archivePath, ec);
            ec.clear();
            fs::rename(stagingPath, archivePath, ec);
            if (ec) {
                return -1;
            }

            guard.committed = true;
            return 0;
        }();
    }

    is->flush();
    return result;
}

bool VerdadInstallMgr::tryDownloadMasterList(const std::string& type,
                                             const std::string& host,
                                             const std::string& directory,
                                             const std::string& destinationPath,
                                             std::string& text) {
    sword::InstallSource attempt(type.c_str());
    attempt.source = host.c_str();
    attempt.directory = directory.c_str();

    if (!destinationPath.empty()) {
        const fs::path destination(destinationPath);
        std::error_code ec;
        if (!destination.parent_path().empty()) {
            ec.clear();
            fs::create_directories(destination.parent_path(), ec);
        }
        ec.clear();
        fs::remove(destination, ec);
    }

    const int rc = downloadSourceFile(type.c_str(), host.c_str(),
                                      directory.c_str(),
                                      "masterRepoList.conf",
                                      destinationPath.c_str());
    if (rc != 0) {
        recordTransferAttempt(&attempt, "masterRepoList.conf", false, rc);
        text.clear();
        return false;
    }

    const std::string content = readTextFile(destinationPath);
    if (parseMasterRepoList(content).empty()) {
        recordTransferAttempt(&attempt, "masterRepoList.conf", false,
                              kTransferErrorInvalidMetadata);
        text.clear();
        return false;
    }

    recordTransferAttempt(&attempt, "masterRepoList.conf", false, 0);
    text = content;
    return true;
}

int VerdadInstallMgr::refreshRemoteSourceConfiguration() {
    if (!isUserDisclaimerConfirmed()) return -1;

    const std::string base = privatePath ? safeText(privatePath) : std::string();
    const std::string destination = base + "/masterRepoList.conf";

    std::string text;
    if (!tryDownloadMasterList("HTTPS", "crosswire.org",
                               "/ftpmirror/pub/sword", destination, text)) {
        if (!tryDownloadMasterList("FTP", "ftp.crosswire.org", "/pub/sword",
                                   destination, text)) {
            return lastTransferResult_ != 0 ? lastTransferResult_
                                            : kTransferErrorInvalidMetadata;
        }
    }

    const std::vector<MasterRepoEntry> parsed = parseMasterRepoList(text);
    std::vector<MasterRepoEntry> selected = selectPreferredMasterEntries(parsed);
    for (MasterRepoEntry& entry : selected) {
        preferSecureTransport(entry);
    }

    std::vector<sword::SWBuf> localSources;
    if (installConf) {
        auto& section = installConf->getSection("Sources");
        const sword::SWBuf localKey("DIRSource");
        const auto range = section.equal_range(localKey);
        for (auto it = range.first; it != range.second; ++it) {
            localSources.push_back(it->second);
        }
    }

    struct ExistingSourceKey {
        std::string caption;
        std::string uid;
    };
    std::vector<ExistingSourceKey> existing;
    existing.reserve(sources.size());
    for (const auto& item : sources) {
        ExistingSourceKey key;
        key.caption = safeText(item.first.c_str());
        if (item.second) key.uid = safeText(item.second->uid.c_str());
        existing.push_back(key);
    }

    auto eraseSource = [this](sword::InstallSourceMap::iterator it) {
        if (it == sources.end()) return;
        sword::InstallSource* pointer = it->second;
        sources.erase(it);
        delete pointer;
    };

    auto findByUid = [&](const std::string& uid)
        -> sword::InstallSourceMap::iterator {
        if (uid.empty()) return sources.end();
        for (const ExistingSourceKey& key : existing) {
            if (key.uid != uid) continue;
            auto it = sources.find(sword::SWBuf(key.caption.c_str()));
            if (it == sources.end()) continue;
            if (!it->second) return it;
            if (safeText(it->second->uid.c_str()) == uid) return it;
        }
        return sources.end();
    };

    auto findByCaption = [&](const std::string& caption)
        -> sword::InstallSourceMap::iterator {
        if (caption.empty()) return sources.end();
        for (const ExistingSourceKey& key : existing) {
            if (key.caption != caption) continue;
            auto it = sources.find(sword::SWBuf(key.caption.c_str()));
            if (it != sources.end()) return it;
        }
        return sources.end();
    };

    for (const MasterRepoEntry& entry : selected) {
        if (entry.remove) {
            if (entry.uid.empty()) continue;
            for (auto it = sources.begin(); it != sources.end();) {
                if (it->second &&
                    safeText(it->second->uid.c_str()) == entry.uid) {
                    sword::InstallSource* pointer = it->second;
                    it = sources.erase(it);
                    delete pointer;
                } else {
                    ++it;
                }
            }
            continue;
        }

        if (entry.type.empty() || entry.caption.empty() ||
            entry.source.empty()) {
            continue;
        }

        auto matched = findByUid(entry.uid);
        if (matched == sources.end()) matched = findByCaption(entry.caption);
        if (matched != sources.end()) eraseSource(matched);

        auto collision = sources.find(sword::SWBuf(entry.caption.c_str()));
        if (collision != sources.end()) eraseSource(collision);

        const std::string confEnt =
            entry.caption + "|" + entry.source + "|" + entry.directory + "|" +
            entry.username + "|" + entry.pass + "|" + entry.uid;
        sword::InstallSource* source = new sword::InstallSource(
            entry.type.c_str(), confEnt.c_str());
        source->caption = entry.caption.c_str();
        source->source = entry.source.c_str();
        source->directory = entry.directory.c_str();
        source->u = entry.username.c_str();
        source->p = entry.pass.c_str();
        source->uid = entry.uid.c_str();
        sources[source->caption] = source;
    }

    if (installConf) {
        auto& section = installConf->getSection("Sources");
        const sword::SWBuf localKey("DIRSource");
        section.erase(localKey);
        for (const sword::SWBuf& local : localSources) {
            section.insert(std::make_pair(localKey, local));
        }
    }

    saveInstallConfPreservingLocalSources(*this);
    readInstallConf();
    return 0;
}

sword::RemoteTransport* VerdadInstallMgr::createFTPTransport(
    const char* host,
    sword::StatusReporter* statusReporter) {
    sword::RemoteTransport* transport =
        sword::InstallMgr::createFTPTransport(host, statusReporter);
    if (transport) {
        transport->setTimeoutMillis(getTimeoutMillis());
    }
    return transport;
}

sword::RemoteTransport* VerdadInstallMgr::createHTTPTransport(
    const char* host,
    sword::StatusReporter* statusReporter) {
    auto* transport = new VerdadHTTPTransport(
        host, statusReporter,
        &lastFailureKind_, &lastHttpStatus_, &lastFailureDetail_);
    transport->setTimeoutMillis(getTimeoutMillis());
    return transport;
}

int VerdadInstallMgr::downloadSourceFile(const char* type,
                                         const char* host,
                                         const char* directory,
                                         const char* remoteFile,
                                         const char* destinationPath) {
    sword::InstallSource temporary(type ? type : "");
    temporary.source = host ? host : "";
    temporary.directory = directory ? directory : "";
    return remoteCopy(&temporary,
                      remoteFile ? remoteFile : "",
                      destinationPath ? destinationPath : "",
                      false);
}

void VerdadInstallMgr::enforceSecureInstallConfig() {
    setUnverifiedPeerAllowed(false);
    if (installConf) {
        auto& section = installConf->getSection("General");
        section.insert(std::make_pair(
            sword::SWBuf("UnverifiedPeerAllowed"),
            sword::SWBuf("false")));
    }
}

void saveInstallConfPreservingLocalSources(sword::InstallMgr& manager) {
    std::vector<sword::SWBuf> localSources;
    if (manager.installConf) {
        auto& section = manager.installConf->getSection("Sources");
        const sword::SWBuf key("DIRSource");
        const auto range = section.equal_range(key);
        for (auto it = range.first; it != range.second; ++it) {
            localSources.push_back(it->second);
        }
    }

    manager.saveInstallConf();

    if (!manager.installConf) return;

    if (!manager.isUnverifiedPeerAllowed()) {
        auto& general = manager.installConf->getSection("General");
        general.insert(std::make_pair(
            sword::SWBuf("UnverifiedPeerAllowed"),
            sword::SWBuf("false")));
    }

    auto& section = manager.installConf->getSection("Sources");
    const sword::SWBuf key("DIRSource");
    for (const sword::SWBuf& entry : localSources) {
        section.insert(std::make_pair(key, entry));
    }
    manager.installConf->save();
}

}  // namespace verdad
