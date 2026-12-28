#ifndef VERDAD_PROJECT_DRAFT_LOG_H
#define VERDAD_PROJECT_DRAFT_LOG_H

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace verdad {

/// One request to a language model while drafting, and what came of it.
struct DraftLogEntry {
    std::string time;     // UTC, when it was sent
    std::string run;      // name of the drafting run
    std::string service;
    std::string model;
    std::string effort;   // "" if it was up to the model
    std::string passage;  // such as "Mark 1:1-12"
    int verses = 0;
    double seconds = 0.0;  // until the answer was there
    std::int64_t inputTokens = 0;
    std::int64_t outputTokens = 0;     // thinking included
    std::int64_t thinkingTokens = -1;  // negative = the service didn't say
    double cost = 0.0;                 // dollars
    bool costGuessed = false;          // no answer came, but it may be charged
    std::string result;                // such as "saved" or "cut off"
    std::string message;               // what went wrong, in words for the user
    std::string answer;                // the start of an answer that wasn't usable
};

/// The list of all requests made on this computer, one per line in a file. It
/// has no keys, and it isn't part of the project.
class DraftLog {
public:
    explicit DraftLog(std::filesystem::path file) : file_(std::move(file)) {}

    /// Old entries are dropped when the file gets too large.
    bool add(const DraftLogEntry& entry, std::string& error) const;

    /// The oldest first. Lines that can't be read are left out.
    std::vector<DraftLogEntry> entries() const;

private:
    std::filesystem::path file_;
};

/// How many tokens this model wrote for thinking in a normal request lately,
/// or a negative number if it hasn't been used with this effort.
double usualThinking(const std::vector<DraftLogEntry>& entries,
                     const std::string& service,
                     const std::string& model,
                     const std::string& effort);

/// Tokens in the answer for so many verses, without the thinking.
double answerTokens(std::size_t verses);

} // namespace verdad

#endif // VERDAD_PROJECT_DRAFT_LOG_H
