#ifndef VERDAD_PROJECT_DRAFTER_H
#define VERDAD_PROJECT_DRAFTER_H

#include "project/ChatClient.h"
#include "project/DraftLog.h"
#include "project/ProjectRecord.h"
#include "project/VerseState.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace verdad {

class GreekSource;
class ProjectDatabase;
struct DraftedVerse;

/// What to draft, and with which model.
struct DraftOptions {
    int firstVerse = 0;  // BBCCCVVV
    int lastVerse = 0;
    bool redraft = false;  // also verses that have a draft but aren't approved
    std::string author;    // the person who starts the run
    std::string service;
    std::string model;
    std::string effort;
    double inputPrice = -1.0;  // dollars per million tokens
    double outputPrice = -1.0;
    double spendingLimit = 0.0;  // dollars
    int maxExamples = 80;        // approved verses shown to the model
    /// Tokens the model needs for thinking in one request, as far as earlier
    /// requests have shown; negative = not known.
    double usualThinking = -1.0;
};

/// Verses that are translated in one request.
struct DraftPassage {
    std::vector<int> verses;
    bool retried = false;
};

struct DraftEstimate {
    int verses = 0;
    int requests = 0;
    double cost = 0.0;  // dollars; thinking makes this very approximate
    double most = 0.0;  // if every answer gets as long as is allowed
};

/// Reported while drafting.
struct DraftProgress {
    enum class Kind { Asking, Waiting, Saved, Failed };
    Kind kind = Kind::Asking;
    std::string passage;  // such as "Mark 4:1-12"
    std::string message;
    int versesDone = 0;  // saved or failed
    int versesTotal = 0;
    double spent = 0.0;
};

struct DraftSummary {
    enum class End { Finished, Stopped, SpendingLimit, Error };
    End end = End::Finished;
    std::string message;  // why it ended early
    std::string advice;   // what to do better next time
    int saved = 0;
    int withProblems = 0;  // saved verses that a check found something in
    std::map<int, std::string> failed;  // reason for each verse without a draft
    std::int64_t inputTokens = 0;
    std::int64_t outputTokens = 0;
    std::int64_t thinkingTokens = 0;  // as far as the service said
    int requests = 0;
    double spent = 0.0;
};

/// Drafts verses of a project with a language model and saves them as records.
/// It doesn't know where answers come from, so it can be tested without a
/// service. Use an object, and the database it works on, from one thread.
class Drafter {
public:
    enum Stop { Continue, AfterPassage, Now };
    using Text = std::function<std::string(int verse)>;
    using Send = std::function<ChatReply(const ChatRequest&)>;
    /// Wait for some seconds. False means to stop drafting.
    using Wait = std::function<bool(double seconds)>;
    using Report = std::function<void(const DraftProgress&)>;
    /// Told about every request when it is known what came of it.
    using Log = std::function<void(const DraftLogEntry&)>;

    /// The English text may be missing, or give "" for any verse.
    Drafter(ProjectDatabase& project, const GreekSource& greek, Text english);

    /// The verses that need a draft, divided into passages at sentence ends.
    std::vector<DraftPassage> plan(const DraftOptions& options) const;

    /// Exactly what will be sent for a passage.
    ChatRequest request(const DraftPassage& passage, const DraftOptions& options) const;

    DraftEstimate estimate(const std::vector<DraftPassage>& passages,
                           const DraftOptions& options) const;

    /// Draft every passage. Each one is saved as soon as it is ready.
    DraftSummary run(const DraftOptions& options,
                     const Send& send,
                     const Wait& wait,
                     const std::atomic<int>& stop,
                     const Report& report,
                     const Log& log = nullptr);

    std::string reference(int verse) const;
    std::string reference(const DraftPassage& passage) const;

private:
    struct Run;
    using Lemmas = std::map<std::string, std::string>;  // by Strong's number
    struct Example {
        int verse = 0;
        std::string text;
        std::set<std::string> strongs;
    };

    std::string instructions() const;
    std::string glossary(const Lemmas& lemmas) const;
    std::string examples(const DraftPassage& passage,
                         const Lemmas& lemmas,
                         int most) const;
    std::string neighbours(const DraftPassage& passage, bool before) const;
    std::string rejections(int verse) const;
    void loadExamples() const;

    ChatReply ask(const DraftPassage& passage, ChatRequest request, double expected, Run& run);
    bool save(const DraftPassage& passage,
              const std::vector<DraftedVerse>& verses,
              Run& run);
    void finish(Run& run);

    ProjectDatabase& project_;
    const GreekSource& greek_;
    Text english_;
    std::map<int, std::string> bookNames_;
    std::map<std::string, int> verseCounts_;
    mutable bool examplesLoaded_ = false;
    mutable std::vector<Example> examples_;
};

} // namespace verdad

#endif // VERDAD_PROJECT_DRAFTER_H
