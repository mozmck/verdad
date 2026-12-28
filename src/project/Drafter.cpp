#include "project/Drafter.h"

#include "project/AgreedWords.h"
#include "project/Digest.h"
#include "project/DraftText.h"
#include "project/GreekSource.h"
#include "project/ProjectDatabase.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <deque>
#include <locale>
#include <sstream>
#include <utility>

namespace verdad {
namespace {

// Raise this when the instructions or the layout of a request change.
constexpr const char* kPromptVersion = "2";

constexpr std::size_t kMostVerses = 12;  // in one request
constexpr std::size_t kLeastVerses = 6;  // when looking for the end of a sentence
constexpr std::size_t kLeastRest = 3;    // left over for the last request
constexpr std::size_t kNeighbours = 3;   // verses shown on each side
constexpr int kMaxTokens = 32000;
constexpr int kMaxAttempts = 6;          // when a service is busy
constexpr double kLongestWait = 300.0;   // seconds
constexpr int kMaxUselessAnswers = 8;    // in a row

std::string shortModelName(const std::string& model) {
    const auto slash = model.rfind('/');
    std::string out;
    for (const char c : slash == std::string::npos ? model : model.substr(slash + 1)) {
        const auto byte = static_cast<unsigned char>(c);
        out += byte < 0x80 && std::isalnum(byte) ? static_cast<char>(std::tolower(byte)) : '-';
    }
    return out.substr(0, 40);
}

/// Rough number of tokens. Greek with accents takes far more than English.
double tokensOf(const std::string& text) {
    std::size_t plain = 0;
    std::size_t others = 0;
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte < 0x80) ++plain;
        else if (byte >= 0xC0) ++others;
    }
    return static_cast<double>(plain) / 4.0 + static_cast<double>(others) / 1.5;
}

double thinkingTokens(const std::string& effort) {
    return effort == "low" ? 1500.0 : effort == "high" ? 10000.0 : 4000.0;
}

bool endsSentence(std::string text) {
    while (!text.empty() && (text.back() == ')' || text.back() == ' ')) text.pop_back();
    return !text.empty() && (text.back() == '.' || text.back() == ';');  // ; asks in Greek
}

std::string joined(const std::vector<std::string>& parts, const char* separator) {
    std::string out;
    for (const auto& part : parts) out += (out.empty() ? "" : separator) + part;
    return out;
}

std::string moneyText(double dollars) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out.setf(std::ios::fixed);
    out.precision(4);
    out << dollars;
    return out.str();
}

/// Whether there is no point in asking about the next passage.
bool endsRun(ChatOutcome outcome) {
    switch (outcome) {
    case ChatOutcome::Answered:
    case ChatOutcome::CutOff:
    case ChatOutcome::Refused:
    case ChatOutcome::BadReply:
        return false;
    default:
        return true;
    }
}

} // namespace

struct Drafter::Run {
    const DraftOptions& options;
    const Send& send;
    const Wait& wait;
    const Report& report;
    int total = 0;
    std::string name;
    ProjectRecord record;
    bool recordSaved = false;
    bool useSchema = true;
    DraftSummary summary;

    Run(const DraftOptions& o, const Send& s, const Wait& w, const Report& r)
        : options(o), send(s), wait(w), report(r) {}

    void tell(DraftProgress::Kind kind, const std::string& passage, const std::string& message) {
        if (!report) return;
        DraftProgress progress;
        progress.kind = kind;
        progress.passage = passage;
        progress.message = message;
        progress.versesDone = summary.saved + static_cast<int>(summary.failed.size());
        progress.versesTotal = total;
        progress.spent = summary.spent;
        report(progress);
    }
};

Drafter::Drafter(ProjectDatabase& project, const GreekSource& greek, Text english)
    : project_(project)
    , greek_(greek)
    , english_(std::move(english))
    , verseCounts_(greek.verseCounts()) {
    for (const auto& book : greek.books()) bookNames_[book.number] = book.name;
    if (!english_) english_ = [](int) { return std::string(); };
}

std::string Drafter::reference(int verse) const {
    const auto book = bookNames_.find(verse / 1000000);
    return (book == bookNames_.end() ? std::string("?") : book->second) + " " +
           std::to_string(verse / 1000 % 1000) + ":" + std::to_string(verse % 1000);
}

std::string Drafter::reference(const DraftPassage& passage) const {
    std::string out = reference(passage.verses.front());
    if (passage.verses.size() > 1) {
        out += "-" + std::to_string(passage.verses.back() % 1000);
    }
    return out;
}

std::vector<DraftPassage> Drafter::plan(const DraftOptions& options) const {
    const auto results = project_.verseResults(options.firstVerse, options.lastVerse);
    auto wanted = [&](int verse) {
        const auto found = results.find(verse);
        const VerseState state =
            found == results.end() ? VerseState::NoDraft : found->second.state;
        return state == VerseState::NoDraft || state == VerseState::Redraft ||
               (options.redraft && state != VerseState::Approved);
    };

    // Stretches of verses that follow each other in the same chapter.
    std::vector<std::vector<int>> stretches;
    bool open = false;
    for (const int verse : greek_.verses(options.firstVerse, options.lastVerse)) {
        if (!wanted(verse)) {
            open = false;
            continue;
        }
        if (!open || stretches.back().back() / 1000 != verse / 1000) stretches.emplace_back();
        stretches.back().push_back(verse);
        open = true;
    }

    std::vector<DraftPassage> out;
    for (const auto& stretch : stretches) {
        std::size_t at = 0;
        while (at < stretch.size()) {
            const std::size_t left = stretch.size() - at;
            std::size_t count = left;
            if (left > kMostVerses) {
                count = std::min(kMostVerses, left - kLeastRest);
                for (std::size_t n = count; n >= kLeastVerses; --n) {
                    if (endsSentence(greek_.verseText(stretch[at + n - 1]))) {
                        count = n;
                        break;
                    }
                }
            }
            DraftPassage passage;
            passage.verses.assign(stretch.begin() + static_cast<std::ptrdiff_t>(at),
                                  stretch.begin() + static_cast<std::ptrdiff_t>(at + count));
            out.push_back(std::move(passage));
            at += count;
        }
    }
    return out;
}

std::string Drafter::instructions() const {
    std::string language;
    std::string style;
    // If two copies changed the settings separately, the last to arrive counts.
    for (const auto& policy : project_.liveRecords(RecordKind::Policy)) {
        if (!policy.body.text("language_name").empty()) {
            language = policy.body.text("language_name");
        }
        if (!policy.body.text("style").empty()) style = policy.body.text("style");
    }
    if (language.empty()) language = "the language with the code \"" + project_.language() + "\"";

    std::string out =
        "You are drafting a translation of the New Testament into " + language + ". "
        "Native speakers will review and correct every verse. The result will be given to "
        "the public domain.\n\n"
        "- Translate the Greek text you are given. It is the Textus Receptus (Scrivener "
        "1894). Where the English and the Greek differ, the Greek decides.\n"
        "- This Greek has words and verses that modern editions leave out. Translate them "
        "all, just as they stand.\n"
        "- Add nothing and leave nothing out, except what the grammar of the language "
        "needs.\n"
        "- Make your own translation from the Greek. Don't repeat the wording of a "
        "published Bible.\n"
        "- Write naturally, as a native speaker would say it. Don't follow the Greek or "
        "English word order.\n"
        "- Translate the same Greek word the same way where the meaning is the same, and "
        "keep names consistent.\n"
        "- When agreed wording is given for a Greek word, use it, in the form that the "
        "sentence needs. Use something else only where the word has a different meaning, or "
        "where the note with it says so.\n"
        "- Use only words that exist. If you aren't sure that a word is right or is in use, "
        "still give your best choice, and list that word under \"unsure\".\n"
        "- Keep the text of each verse in that verse.\n"
        "- Write the text only: no verse numbers, notes, headings, brackets or other "
        "marks.\n\n"
        "The meanings given with the Greek words are short dictionary entries. They don't "
        "always fit the passage.\n";
    if (!style.empty()) out += "\nStyle for this project:\n" + style + "\n";
    out += "\nAnswer only with JSON in this form, with one entry for each verse asked for:\n"
           "{\"verses\": [{\"number\": 1, \"text\": \"...\", \"unsure\": [\"...\"]}]}\n";
    return out;
}

/// The agreed wordings for these words.
std::string Drafter::glossary(const Lemmas& lemmas) const {
    std::string out;
    for (const auto& [strong, entries] : wordingsOf(project_)) {
        const auto lemma = lemmas.find(strong);
        if (lemma == lemmas.end()) continue;
        for (const auto& entry : entries) {
            if (!entry.agreed) continue;
            out += "- " + lemma->second + " (" + strong + "): " + entry.wording;
            if (!entry.note.empty()) out += ". Note: " + entry.note;
            out += '\n';
        }
    }
    return out;
}

void Drafter::loadExamples() const {
    if (examplesLoaded_) return;
    examplesLoaded_ = true;
    for (const auto& [verse, result] : project_.verseResults(1, 99999999)) {
        if (result.state != VerseState::Approved || result.text.empty()) continue;
        Example example;
        example.verse = verse;
        example.text = result.text;
        for (const auto& word : greek_.words(verse)) example.strongs.insert(word.strong);
        examples_.push_back(std::move(example));
    }
}

std::string Drafter::examples(const DraftPassage& passage,
                              const Lemmas& lemmas,
                              int most) const {
    loadExamples();
    // Prefer verses that share uncommon words with the passage.
    std::vector<std::pair<double, const Example*>> ranked;
    for (const auto& example : examples_) {
        if (example.strongs.empty() ||
            std::binary_search(passage.verses.begin(), passage.verses.end(), example.verse)) {
            continue;
        }
        double score = 0.0;
        for (const auto& strong : example.strongs) {
            const auto count = verseCounts_.find(strong);
            if (count != verseCounts_.end() && lemmas.count(strong)) {
                score += std::log(8000.0 / count->second);
            }
        }
        ranked.emplace_back(score / std::sqrt(static_cast<double>(example.strongs.size())),
                            &example);
    }
    std::sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) {
        return a.first != b.first ? a.first > b.first : a.second->verse < b.second->verse;
    });
    const auto limit = static_cast<std::size_t>(std::max(0, most));
    if (ranked.size() > limit) ranked.resize(limit);

    std::string out;
    for (const auto& item : ranked) {
        const Example& example = *item.second;
        out += reference(example.verse) + "\nGreek: " + greek_.verseText(example.verse) +
               "\nTranslation: " + example.text + "\n";
    }
    return out;
}

std::string Drafter::neighbours(const DraftPassage& passage, bool before) const {
    const int edge = before ? passage.verses.front() : passage.verses.back();
    const int book = edge / 1000000 * 1000000;
    std::vector<int> verses =
        before ? greek_.verses(book, edge - 1) : greek_.verses(edge + 1, book + 999999);
    if (verses.size() > kNeighbours) {
        if (before) verses.erase(verses.begin(), verses.end() - kNeighbours);
        else verses.resize(kNeighbours);
    }
    std::string out;
    for (const int verse : verses) {
        out += reference(verse) + "\nGreek: " + greek_.verseText(verse) + "\n";
        const std::string english = english_(verse);
        if (!english.empty()) out += "KJV: " + english + "\n";
        if (before) {
            const std::string wording =
                currentWording(project_.verseResult(verse), project_.recordsForVerse(verse));
            if (!wording.empty()) out += "Translation: " + wording + "\n";
        }
    }
    return out;
}

std::string Drafter::rejections(int verse) const {
    std::string out;
    for (const auto& decision : liveDecisions(project_.recordsForVerse(verse))) {
        if (decision.body.text("action") != "reject") continue;
        ProjectRecord subject;
        const bool known =
            !decision.about().empty() && project_.find(decision.about(), subject);
        out += "A reviewer rejected " +
               (known ? "this draft: " + subject.body.text("text") : std::string("the drafts")) +
               "\n";
        std::vector<std::string> reasons;
        if (const Json* list = decision.body.find("reasons")) {
            for (const Json& reason : list->items()) {
                reasons.push_back(reason.string() == "tr_reading" ? "doesn't follow the Greek"
                                                                  : reason.string());
            }
        }
        if (!decision.body.text("comment").empty()) {
            reasons.push_back(decision.body.text("comment"));
        }
        if (!reasons.empty()) out += "Reason: " + joined(reasons, "; ") + "\n";
    }
    return out;
}

ChatRequest Drafter::request(const DraftPassage& passage, const DraftOptions& options) const {
    ChatRequest out;
    out.model = options.model;
    out.effort = options.effort;
    out.maxTokens = kMaxTokens;
    out.schema = draftAnswerSchema();
    out.instructions = instructions();

    std::string verses;
    Lemmas lemmas;
    std::vector<std::string> numbers;
    for (const int verse : passage.verses) {
        numbers.push_back(std::to_string(verse % 1000));
        verses += "\n" + reference(verse) + "\nGreek: " + greek_.verseText(verse) + "\nWords:\n";
        for (const auto& word : greek_.words(verse)) {
            lemmas[word.strong] = word.lemma;
            verses += "- " + word.text + " (" + word.lemma + ", " + word.strong + "), " +
                      word.parsing + ": " + word.gloss + "\n";
        }
        const std::string english = english_(verse);
        if (!english.empty()) verses += "KJV: " + english + "\n";
        verses += rejections(verse);
    }

    auto section = [&](const char* title, const std::string& text) {
        if (!text.empty()) out.text += std::string("## ") + title + "\n\n" + text + "\n";
    };
    section("Agreed wording for words in this passage", glossary(lemmas));
    section("Approved verses, as examples of the style",
            examples(passage, lemmas, options.maxExamples));
    section("Verses just before the passage (don't translate)", neighbours(passage, true));
    section("Verses just after the passage (don't translate)", neighbours(passage, false));
    out.text += "## Translate " + reference(passage) + "\n" + verses + "\nAnswer with " +
                (numbers.size() == 1 ? "verse " : "these verses: ") + joined(numbers, ", ") +
                ".\n";
    return out;
}

double Drafter::expectedCost(const ChatRequest& request,
                             std::size_t verses,
                             const DraftOptions& options) const {
    const double input = tokensOf(request.instructions) + tokensOf(request.text);
    const double output = 100.0 * static_cast<double>(verses) + thinkingTokens(request.effort);
    return (input * std::max(0.0, options.inputPrice) +
            output * std::max(0.0, options.outputPrice)) / 1e6;
}

DraftEstimate Drafter::estimate(const std::vector<DraftPassage>& passages,
                                const DraftOptions& options) const {
    DraftEstimate out;
    for (const auto& passage : passages) {
        ++out.requests;
        out.verses += static_cast<int>(passage.verses.size());
        out.cost += expectedCost(request(passage, options), passage.verses.size(), options);
    }
    return out;
}

ChatReply Drafter::ask(ChatRequest request, double expected, Run& run) {
    for (int attempt = 1;; ++attempt) {
        if (!run.useSchema) request.schema = Json();
        const ChatReply reply = run.send(request);
        run.summary.inputTokens += reply.inputTokens;
        run.summary.outputTokens += reply.outputTokens;
        if (reply.cost >= 0.0) {
            run.summary.spent += reply.cost;
        } else if (reply.inputTokens + reply.outputTokens > 0) {
            run.summary.spent +=
                (static_cast<double>(reply.inputTokens) * run.options.inputPrice +
                 static_cast<double>(reply.outputTokens) * run.options.outputPrice) / 1e6;
        } else if (reply.outcome == ChatOutcome::Answered) {
            run.summary.spent += expected;  // the service didn't say
        }

        // Not every model can be held to a form. The instructions ask for it too.
        if (reply.outcome == ChatOutcome::BadRequest && run.useSchema) {
            run.useSchema = false;
            continue;
        }
        const bool later =
            reply.outcome == ChatOutcome::Busy || reply.outcome == ChatOutcome::Offline;
        if (!later || attempt >= kMaxAttempts || reply.waitSeconds > kLongestWait) return reply;

        const double seconds = std::max(reply.waitSeconds, std::pow(2.0, attempt));
        run.tell(DraftProgress::Kind::Waiting, "",
                 reply.message + " Trying again in " +
                     std::to_string(static_cast<int>(std::ceil(seconds))) + " seconds.");
        if (!run.wait(seconds)) {
            ChatReply stopped;
            stopped.outcome = ChatOutcome::Cancelled;
            return stopped;
        }
    }
}

bool Drafter::save(const DraftPassage& passage,
                   const std::vector<DraftedVerse>& verses,
                   Run& run) {
    std::vector<ProjectRecord> records;
    if (!run.recordSaved) records.push_back(run.record);
    int withProblems = 0;
    for (std::size_t i = 0; i < verses.size(); ++i) {
        const int verse = passage.verses[i];
        std::vector<std::string> answers;
        for (const auto& decision : liveDecisions(project_.recordsForVerse(verse))) {
            if (decision.body.text("action") == "reject") answers.push_back(decision.id);
        }
        const ProjectRecord draft =
            makeDraft(run.name, verse, verses[i].text, greek_.fingerprint(verse), answers);
        records.push_back(draft);

        const auto problems = checkDraft(verses[i], project_.language(),
                                         greek_.verseText(verse), english_(verse));
        if (!problems.empty()) ++withProblems;
        for (const auto& problem : problems) {
            Json body = Json::object();
            body.set("about", draft.id);
            body.set("check", problem.check);
            body.set("version", draftCheckVersion(problem.check));
            body.set("result", problem.serious ? "fail" : "warn");
            if (problem.serious) body.set("important", true);
            body.set("message", problem.message);
            records.push_back(makeRecord(RecordKind::Check, verse, draft.author, body));
        }
    }
    if (!project_.addAll(records, "").ok) return false;
    run.recordSaved = true;
    run.summary.saved += static_cast<int>(verses.size());
    run.summary.withProblems += withProblems;
    return true;
}

void Drafter::finish(Run& run) {
    if (!run.recordSaved) return;
    Json body = run.record.body;
    body.set("saved", run.summary.saved);
    body.set("failed", static_cast<int>(run.summary.failed.size()));
    body.set("input_tokens", run.summary.inputTokens);
    body.set("output_tokens", run.summary.outputTokens);
    body.set("cost_usd", moneyText(run.summary.spent));
    const auto added = project_.add(
        makeRecord(RecordKind::Run, 0, run.record.author, body, {run.record.id}));
    if (added != ProjectDatabase::AddResult::Added && run.summary.message.empty()) {
        run.summary.message = "The drafts are saved, but not the number of tokens used. " +
                              project_.lastError();
    }
}

DraftSummary Drafter::run(const DraftOptions& options,
                          const Send& send,
                          const Wait& wait,
                          const std::atomic<int>& stop,
                          const Report& report) {
    const auto passages = plan(options);
    std::deque<DraftPassage> queue(passages.begin(), passages.end());

    Run run(options, send, wait, report);
    for (const auto& passage : passages) run.total += static_cast<int>(passage.verses.size());
    DraftSummary& summary = run.summary;
    auto end = [&](DraftSummary::End how, const std::string& message) {
        summary.end = how;
        summary.message = message;
        finish(run);
        return summary;
    };
    if (options.model.empty()) return end(DraftSummary::End::Error, "Choose a model first.");
    if (options.inputPrice < 0.0 || options.outputPrice < 0.0) {
        return end(DraftSummary::End::Error,
                   "The price of the model isn't known, so the spending limit can't work. "
                   "Enter it in the AI settings.");
    }
    if (queue.empty()) return end(DraftSummary::End::Finished, "");

    // The random part keeps names from two computers apart.
    run.name = shortModelName(options.model) + "-" + randomUuid().substr(0, 8);
    Json body = Json::object();
    body.set("model", options.model);
    body.set("service", options.service);
    if (!options.effort.empty()) body.set("effort", options.effort);
    body.set("prompt_version", kPromptVersion);
    body.set("instructions", instructions());
    Lemmas lemmas;
    for (const auto& passage : passages) {
        for (const int verse : passage.verses) {
            for (const auto& word : greek_.words(verse)) lemmas[word.strong] = word.lemma;
        }
    }
    const std::string agreed = glossary(lemmas);
    if (!agreed.empty()) body.set("agreed_words", agreed);
    body.set("checks", draftCheckVersions());
    Json sources = Json::array();
    sources.push(greek_.textId());
    if (!english_(queue.front().verses.front()).empty()) sources.push("KJV");
    body.set("sources", std::move(sources));
    run.record = makeRun(run.name, options.author, std::move(body));

    const bool free = options.inputPrice + options.outputPrice <= 0.0;
    int uselessAnswers = 0;
    while (!queue.empty()) {
        if (stop != Continue) return end(DraftSummary::End::Stopped, "");
        DraftPassage passage = std::move(queue.front());
        queue.pop_front();
        const std::string name = reference(passage);
        const ChatRequest question = request(passage, options);
        const double expected = expectedCost(question, passage.verses.size(), options);
        if (!free && summary.spent + expected > options.spendingLimit) {
            return end(DraftSummary::End::SpendingLimit,
                       "The next passage would probably go over the spending limit.");
        }

        run.tell(DraftProgress::Kind::Asking, name, "Waiting for the answer.");
        const ChatReply reply = ask(question, expected, run);
        if (reply.outcome == ChatOutcome::Cancelled) return end(DraftSummary::End::Stopped, "");
        if (endsRun(reply.outcome)) return end(DraftSummary::End::Error, reply.message);

        std::string problem = reply.message;
        if (reply.outcome == ChatOutcome::Answered) {
            std::vector<int> numbers;
            for (const int verse : passage.verses) numbers.push_back(verse % 1000);
            std::vector<DraftedVerse> verses;
            std::string detail;
            if (readDraftAnswer(reply.text, numbers, project_.language(), verses, detail)) {
                if (!save(passage, verses, run)) {
                    return end(DraftSummary::End::Error, project_.lastError());
                }
                uselessAnswers = 0;
                run.tell(DraftProgress::Kind::Saved, name, "");
                continue;
            }
            problem = "The answer can't be used: " + detail + ".";
        }

        if (++uselessAnswers >= kMaxUselessAnswers) {
            return end(DraftSummary::End::Error,
                       "Stopped after " + std::to_string(uselessAnswers) +
                           " answers in a row that can't be used. Another model may do "
                           "better. The last problem: " + problem);
        }
        // A muddled answer may come out right the second time. Otherwise halve
        // the passage, so that one difficult verse doesn't hold up the rest.
        const bool worthRepeating =
            reply.outcome == ChatOutcome::Answered || reply.outcome == ChatOutcome::BadReply;
        if (worthRepeating && !passage.retried) {
            passage.retried = true;
            queue.push_front(std::move(passage));
        } else if (passage.verses.size() > 1) {
            const auto middle = passage.verses.begin() +
                                static_cast<std::ptrdiff_t>((passage.verses.size() + 1) / 2);
            DraftPassage second;
            second.verses.assign(middle, passage.verses.end());
            passage.verses.erase(middle, passage.verses.end());
            passage.retried = false;
            queue.push_front(std::move(second));
            queue.push_front(std::move(passage));
        } else {
            summary.failed[passage.verses.front()] = problem;
            run.tell(DraftProgress::Kind::Failed, name, problem);
        }
    }
    return end(DraftSummary::End::Finished, "");
}

} // namespace verdad
