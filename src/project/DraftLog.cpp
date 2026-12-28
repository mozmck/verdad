#include "project/DraftLog.h"

#include "project/FileUtils.h"
#include "project/Json.h"

#include <algorithm>
#include <mutex>
#include <system_error>

namespace verdad {
namespace {

namespace fs = std::filesystem;

constexpr std::uintmax_t kMaxBytes = 2 * 1024 * 1024;
constexpr std::size_t kRecentRequests = 20;

/// Several models may be drafting while the log is being shown.
std::mutex fileMutex;

Json toJson(const DraftLogEntry& entry) {
    Json out = Json::object();
    out.set("time", entry.time);
    out.set("run", entry.run);
    out.set("service", entry.service);
    out.set("model", entry.model);
    if (!entry.effort.empty()) out.set("effort", entry.effort);
    out.set("passage", entry.passage);
    out.set("verses", entry.verses);
    out.set("seconds", entry.seconds);
    out.set("input_tokens", entry.inputTokens);
    out.set("output_tokens", entry.outputTokens);
    if (entry.thinkingTokens >= 0) out.set("thinking_tokens", entry.thinkingTokens);
    out.set("cost_usd", entry.cost);
    if (entry.costGuessed) out.set("cost_guessed", true);
    out.set("result", entry.result);
    if (!entry.message.empty()) out.set("message", entry.message);
    if (!entry.answer.empty()) out.set("answer", entry.answer);
    return out;
}

DraftLogEntry fromJson(const Json& json) {
    auto integer = [&](const char* name, std::int64_t missing) {
        const Json* value = json.find(name);
        return value && value->isInteger() ? value->integer() : missing;
    };
    auto number = [&](const char* name) {
        const Json* value = json.find(name);
        return value && value->isNumber() ? value->number() : 0.0;
    };
    DraftLogEntry out;
    out.time = json.text("time");
    out.run = json.text("run");
    out.service = json.text("service");
    out.model = json.text("model");
    out.effort = json.text("effort");
    out.passage = json.text("passage");
    out.verses = static_cast<int>(integer("verses", 0));
    out.seconds = number("seconds");
    out.inputTokens = integer("input_tokens", 0);
    out.outputTokens = integer("output_tokens", 0);
    out.thinkingTokens = integer("thinking_tokens", -1);
    out.cost = number("cost_usd");
    const Json* guessed = json.find("cost_guessed");
    out.costGuessed = guessed && guessed->boolean();
    out.result = json.text("result");
    out.message = json.text("message");
    out.answer = json.text("answer");
    return out;
}

} // namespace

bool DraftLog::add(const DraftLogEntry& entry, std::string& error) const {
    const std::lock_guard<std::mutex> lock(fileMutex);
    std::error_code problem;
    const std::uintmax_t size = fs::file_size(file_, problem);
    if (!problem && size > kMaxBytes) {
        std::string newest;
        if (!readFileFrom(file_, static_cast<std::int64_t>(size - kMaxBytes / 2), newest, error)) {
            return false;
        }
        const std::size_t end = newest.find('\n');  // of a line that isn't whole any more
        newest.erase(0, end == std::string::npos ? newest.size() : end + 1);
        if (!writeWholeFile(file_, newest, error)) return false;
    }
    return appendLines(file_, toJson(entry).dump() + "\n", error);
}

std::vector<DraftLogEntry> DraftLog::entries() const {
    const std::lock_guard<std::mutex> lock(fileMutex);
    std::vector<DraftLogEntry> out;
    std::error_code problem;
    std::string text;
    std::string error;
    if (!fs::exists(file_, problem) || !readWholeFile(file_, text, error)) return out;
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t end = std::min(text.find('\n', at), text.size());
        Json json;
        if (Json::parse(text.substr(at, end - at), json, error) && json.isObject()) {
            out.push_back(fromJson(json));
        }
        at = end + 1;
    }
    return out;
}

double usualThinking(const std::vector<DraftLogEntry>& entries,
                     const std::string& service,
                     const std::string& model,
                     const std::string& effort) {
    double sum = 0.0;
    std::size_t count = 0;
    for (auto entry = entries.rbegin(); entry != entries.rend() && count < kRecentRequests;
         ++entry) {
        if (entry->service != service || entry->model != model || entry->effort != effort ||
            entry->outputTokens <= 0) {
            continue;
        }
        const double answer = answerTokens(static_cast<std::size_t>(std::max(0, entry->verses)));
        sum += entry->thinkingTokens >= 0
                   ? static_cast<double>(entry->thinkingTokens)
                   : std::max(0.0, static_cast<double>(entry->outputTokens) - answer);
        ++count;
    }
    return count == 0 ? -1.0 : sum / static_cast<double>(count);
}

double answerTokens(std::size_t verses) {
    return 100.0 * static_cast<double>(verses);
}

} // namespace verdad
