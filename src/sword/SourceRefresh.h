#ifndef VERDAD_SOURCE_REFRESH_H
#define VERDAD_SOURCE_REFRESH_H

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace verdad {

/// Fetches the module lists of several sources at the same time, in threads of
/// its own. Everything here is called from the thread that made the object;
/// ask for status() now and then to show how far it is.
class SourceRefresh {
public:
    enum class State { Waiting, Working, Done, Failed, Cancelled };

    struct Status {
        std::string source;
        State state = State::Waiting;
        int percent = -1;      ///< -1 while the size isn't known.
        std::string problem;   ///< One short line, if it failed.
        std::string details;   ///< The whole story, if it failed.
    };

    /// `installMgrFolder` is the folder of InstallMgr.conf.
    SourceRefresh(std::string installMgrFolder, long timeoutMillis);

    /// Cancels what is still going on, and waits for it.
    ~SourceRefresh();

    SourceRefresh(const SourceRefresh&) = delete;
    SourceRefresh& operator=(const SourceRefresh&) = delete;

    /// `source` is the name of a remote source in InstallMgr.conf.
    void add(const std::string& source);
    void start();

    void cancel();
    bool cancelled() const { return cancelled_; }
    bool finished() const { return running_ == 0; }
    std::vector<Status> status() const;

private:
    struct Job;

    void work();
    void run(Job& job);

    std::string folder_;
    long timeoutMillis_;
    std::vector<std::unique_ptr<Job>> jobs_;
    std::vector<std::thread> threads_;
    std::atomic<size_t> next_{0};
    std::atomic<int> running_{0};
    std::atomic<bool> cancelled_{false};
    mutable std::mutex mutex_;  ///< Guards the status of the jobs.
};

} // namespace verdad

#endif // VERDAD_SOURCE_REFRESH_H
