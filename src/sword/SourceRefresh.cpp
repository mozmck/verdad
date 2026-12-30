#include "sword/SourceRefresh.h"

#include "app/Translations.h"
#include "sword/ModuleInstallManager.h"
#include "sword/TransferErrors.h"

#include <remotetrans.h>
#include <swlog.h>

#include <algorithm>
#include <exception>
#include <utility>

namespace verdad {
namespace {

/// More at once would hardly be faster, and be unkind to the servers.
constexpr size_t kMostAtOnce = 4;

} // namespace

/// SWORD's InstallMgr does one transfer at a time, so each source has its own.
struct SourceRefresh::Job : public sword::StatusReporter {
    Job(SourceRefresh& owner, const std::string& name)
        : owner(owner)
        , manager(owner.folder_.c_str(), this) {
        status.source = name;
        manager.setFTPPassive(true);
        manager.setUserDisclaimerConfirmed(true);
        manager.setTimeoutMillis(owner.timeoutMillis_);
        manager.enforceSecureInstallConfig();
        const auto found = manager.sources.find(name.c_str());
        if (found != manager.sources.end()) source = found->second;
    }

    // Called by the transfer, in the thread of this job.
    void preStatus(long, long, const char*) override { stopIfCancelled(); }

    void update(unsigned long totalBytes, unsigned long completedBytes) override {
        stopIfCancelled();
        const int percent =
            totalBytes == 0 ? -1
                            : static_cast<int>(std::min(100.0, 100.0 * completedBytes / totalBytes));
        std::lock_guard<std::mutex> lock(owner.mutex_);
        status.percent = percent;
    }

    void stopIfCancelled() {
        if (owner.cancelled_) manager.terminate();
    }

    SourceRefresh& owner;
    VerdadInstallMgr manager;
    sword::InstallSource* source = nullptr;
    Status status;
};

SourceRefresh::SourceRefresh(std::string installMgrFolder, long timeoutMillis)
    : folder_(std::move(installMgrFolder))
    , timeoutMillis_(timeoutMillis) {}

SourceRefresh::~SourceRefresh() {
    cancel();
    for (std::thread& thread : threads_) thread.join();
}

void SourceRefresh::add(const std::string& source) {
    // The managers are made here and not in the threads, as they read the
    // configuration through parts of SWORD that threads can't share.
    jobs_.push_back(std::make_unique<Job>(*this, source));
}

void SourceRefresh::start() {
    if (!threads_.empty() || jobs_.empty()) return;
    sword::SWLog::getSystemLog();  // Made at first use, which isn't thread-safe.
    const size_t count = std::min(kMostAtOnce, jobs_.size());
    running_ = static_cast<int>(count);
    for (size_t i = 0; i < count; ++i) threads_.emplace_back([this] { work(); });
}

void SourceRefresh::cancel() {
    cancelled_ = true;
}

std::vector<SourceRefresh::Status> SourceRefresh::status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Status> all;
    all.reserve(jobs_.size());
    for (const auto& job : jobs_) all.push_back(job->status);
    return all;
}

void SourceRefresh::work() {
    for (size_t i = next_++; i < jobs_.size(); i = next_++) run(*jobs_[i]);
    --running_;
}

void SourceRefresh::run(Job& job) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        job.status.state = cancelled_ ? State::Cancelled : State::Working;
        if (cancelled_) return;
    }

    int result = -1;
    std::string crash;
    try {
        job.manager.resetLastTransferState();
        if (job.source) result = job.manager.refreshRemoteSource(job.source);
    } catch (const std::exception& problem) {
        crash = problem.what();
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (result == 0) {
        job.status.state = State::Done;
    } else if (cancelled_) {
        job.status.state = State::Cancelled;
    } else {
        job.status.state = State::Failed;
        job.status.problem = !job.source      ? tr("it has no address")
                             : !crash.empty() ? crash
                                              : refreshFailureBrief(result, job.manager);
        job.status.details = describeRefreshFailure(job.status.source, result, job.manager);
    }
}

} // namespace verdad
