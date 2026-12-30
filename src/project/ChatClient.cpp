#include "project/ChatClient.h"

#include "app/Translations.h"

#include "project/AiServices.h"
#include "project/HttpRequest.h"

#include <algorithm>
#include <cctype>
#include <initializer_list>
#include <locale>
#include <sstream>

namespace verdad {
namespace {

// Models may think for minutes before the first byte of an answer arrives.
constexpr long kAnswerSeconds = 900;

std::string lowerCase(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

bool containsAny(const std::string& text, std::initializer_list<const char*> parts) {
    return std::any_of(parts.begin(), parts.end(), [&](const char* part) {
        return text.find(part) != std::string::npos;
    });
}

/// Service messages can be long or hold line breaks.
std::string shortened(const std::string& text) {
    std::string out;
    for (const char c : text) {
        const bool space = static_cast<unsigned char>(c) <= 0x20;
        if (!space) out += c;
        else if (!out.empty() && out.back() != ' ') out += ' ';
    }
    if (out.size() > 300) {
        std::size_t end = 300;
        while (end > 0 && (static_cast<unsigned char>(out[end]) & 0xC0) == 0x80) --end;
        out = out.substr(0, end) + "...";
    }
    return out;
}

const Json* firstItem(const Json* list) {
    return list && list->isArray() && list->size() > 0 ? &list->items().front() : nullptr;
}

/// The error object of an answer. Gemini puts the whole answer in a list.
const Json* findError(const Json& answer) {
    const Json* object = answer.isArray() ? firstItem(&answer) : &answer;
    const Json* error = object ? object->find("error") : nullptr;
    if (!error && object) {
        if (const Json* choice = firstItem(object->find("choices"))) error = choice->find("error");
    }
    return error && !error->isNull() ? error : nullptr;
}

void readUsage(const Json& answer, ChatReply& reply) {
    const Json* usage = answer.find("usage");
    if (!usage) return;
    auto number = [&](const char* name) -> std::int64_t {
        const Json* value = usage->find(name);
        return value ? std::max<std::int64_t>(0, value->integer()) : 0;
    };
    reply.inputTokens = number("prompt_tokens");
    // Gemini counts thinking in the total but not always in the completion.
    reply.outputTokens = std::max(number("completion_tokens"),
                                  number("total_tokens") - reply.inputTokens);
    const Json* details = usage->find("completion_tokens_details");
    const Json* thinking = details ? details->find("reasoning_tokens") : nullptr;
    if (thinking && thinking->isInteger()) {
        reply.thinkingTokens = std::max<std::int64_t>(0, thinking->integer());
    } else if (reply.outputTokens > number("completion_tokens")) {
        reply.thinkingTokens = reply.outputTokens - number("completion_tokens");
    }
    if (const Json* cost = usage->find("cost")) {
        if (cost->isNumber() && cost->number() >= 0.0) reply.cost = cost->number();
    }
}

ChatOutcome outcomeOfError(long status, const std::string& message, const Json* error) {
    const Json* metadata = error ? error->find("metadata") : nullptr;
    if (metadata && metadata->has("flagged_input")) return ChatOutcome::Refused;
    if (status == 401 || containsAny(message, {"api key not", "invalid api key"})) {
        return ChatOutcome::BadKey;
    }
    if (status == 402) return ChatOutcome::NoCredit;
    if (status == 403) return ChatOutcome::BadKey;
    if (status == 404) return ChatOutcome::NoModel;
    if (status == 408 || status == 409 || status == 429 || status >= 500) {
        return ChatOutcome::Busy;
    }
    return ChatOutcome::BadRequest;
}

std::string outcomeText(ChatOutcome outcome, long status) {
    switch (outcome) {
    case ChatOutcome::BadKey:
        return tr("The service didn't accept the API key, or the key doesn't allow this.");
    case ChatOutcome::NoCredit:
        return tr("The account at the service has too little credit.");
    case ChatOutcome::NoModel:
        return tr("The service doesn't have this model, or the address is wrong.");
    case ChatOutcome::Busy:
        return status == 429
                   ? tr("The service is getting too many requests, or a quota is used up.")
                   : tr("The service has a problem or is too busy.");
    case ChatOutcome::Refused:
        return tr("The service refused this text.");
    default:
        return tr("The service didn't accept the request.");
    }
}

ChatReply errorReply(long status, const Json* error) {
    ChatReply reply;
    std::string detail;
    if (error) {
        detail = error->isString() ? error->string() : error->text("message");
        const Json* code = error->find("code");
        // OpenRouter reports later errors with status 200 and a code inside.
        if (status < 400) status = code && code->isInteger() ? code->integer() : 500;
    }
    reply.outcome = outcomeOfError(status, lowerCase(detail), error);
    reply.message = outcomeText(reply.outcome, status);
    if (detail.empty()) {
        if (status) {
            reply.message +=
                " (" + tr("Error {number}", {{"number", std::to_string(status)}}) + ")";
        }
    } else {
        reply.message += " " + tr("It said: {text}", {{"text", shortened(detail)}});
        if (!std::ispunct(static_cast<unsigned char>(reply.message.back()))) reply.message += '.';
    }
    return reply;
}

double perMillion(const Json* pricing, const char* name) {
    const Json* value = pricing ? pricing->find(name) : nullptr;
    if (!value) return -1.0;
    double price = value->number();
    if (value->isString()) {
        std::istringstream in(value->string());
        in.imbue(std::locale::classic());
        if (!(in >> price)) return -1.0;
    }
    // Rounded, because 0.000004 a token isn't exactly 4 a million.
    return price < 0.0 ? -1.0 : static_cast<double>(static_cast<std::int64_t>(
                                    price * 1e10 + 0.5)) / 1e4;
}

bool writesText(const Json& model) {
    const Json* architecture = model.find("architecture");
    const Json* outputs = architecture ? architecture->find("output_modalities") : nullptr;
    if (outputs && outputs->isArray()) {
        return outputs->size() == 1 && outputs->items().front().string() == "text";
    }
    // Gemini's list doesn't say what a model is for, but its name does.
    return !containsAny(lowerCase(model.text("id")),
                        {"embedding", "image", "tts", "audio", "live", "veo", "imagen", "lyria",
                         "robotics", "transcribe", "banana", "omni", "computer-use", "aqa"});
}

} // namespace

Json chatRequestJson(const ChatRequest& request) {
    auto message = [](const char* role, const std::string& text) {
        Json out = Json::object();
        out.set("role", role);
        out.set("content", text);
        return out;
    };
    Json messages = Json::array();
    if (!request.instructions.empty()) messages.push(message("system", request.instructions));
    messages.push(message("user", request.text));

    Json out = Json::object();
    out.set("model", request.model);
    out.set("messages", std::move(messages));
    if (!request.effort.empty()) out.set("reasoning_effort", request.effort);
    if (request.maxTokens > 0) out.set("max_tokens", request.maxTokens);
    if (!request.schema.isNull()) {
        Json named = Json::object();
        named.set("name", "answer");
        named.set("strict", true);
        named.set("schema", request.schema);
        Json format = Json::object();
        format.set("type", "json_schema");
        format.set("json_schema", std::move(named));
        out.set("response_format", std::move(format));
    }
    return out;
}

ChatReply readChatReply(long status, const std::string& body) {
    Json answer;
    std::string problem;
    const bool parsed = Json::parse(body, answer, problem);
    const Json* error = parsed ? findError(answer) : nullptr;
    if (status < 200 || status >= 300 || error) {
        ChatReply reply = errorReply(status, error);
        if (parsed) readUsage(answer, reply);
        return reply;
    }

    ChatReply reply;
    if (!parsed || !answer.isObject()) {
        reply.message = tr("The answer isn't in the expected form. Check the address.");
        return reply;
    }
    readUsage(answer, reply);
    const Json* choice = firstItem(answer.find("choices"));
    const Json* message = choice ? choice->find("message") : nullptr;
    const std::string reason = choice ? lowerCase(choice->text("finish_reason")) : "";
    const std::string refusal = message ? message->text("refusal") : "";
    if (message) reply.text = message->text("content");

    if (!refusal.empty() ||
        containsAny(reason, {"content_filter", "safety", "recitation", "prohibited",
                             "blocklist", "refus"})) {
        reply.outcome = ChatOutcome::Refused;
        reply.message = !refusal.empty()
                            ? tr("The model refused: {text}", {{"text", shortened(refusal)}})
                        : containsAny(reason, {"recitation"})
                            ? tr("The service held the answer back as too close to existing text.")
                            : tr("A safety filter of the service stopped the answer.");
    } else if (reason == "length" || reason == "max_tokens") {
        reply.outcome = ChatOutcome::CutOff;
        reply.message = tr("The answer was cut off because it became too long.");
    } else if (reply.text.empty()) {
        reply.message = tr("The answer was empty.");
    } else {
        reply.outcome = ChatOutcome::Answered;
    }
    return reply;
}

bool readModelList(const std::string& body, std::vector<AiModel>& out, std::string& error) {
    out.clear();
    Json answer;
    std::string problem;
    const Json* list = Json::parse(body, answer, problem) ? answer.find("data") : nullptr;
    if (!list || !list->isArray()) {
        error = tr("The list of models isn't in the expected form. Check the address.");
        return false;
    }
    for (const Json& item : list->items()) {
        AiModel model;
        model.id = item.text("id");
        // Gemini lists "models/gemini-..." but takes the short name as well.
        if (model.id.compare(0, 7, "models/") == 0) model.id.erase(0, 7);
        // OpenRouter lists cheaper models whose answers come much later.
        const bool batch = model.id.size() > 6 &&
                           model.id.compare(model.id.size() - 6, 6, ":batch") == 0;
        if (model.id.empty() || batch || !writesText(item)) continue;
        const Json* pricing = item.find("pricing");
        model.inputPrice = perMillion(pricing, "prompt");
        model.outputPrice = perMillion(pricing, "completion");
        out.push_back(std::move(model));
    }
    std::sort(out.begin(), out.end(),
              [](const AiModel& a, const AiModel& b) { return a.id < b.id; });
    if (out.empty()) error = tr("The service has no models that can be used.");
    return !out.empty();
}

ChatClient::ChatClient(std::string url, std::string key, std::function<bool()> cancelled)
    : url_(std::move(url))
    , key_(cleanKey(key))
    , cancelled_(std::move(cancelled)) {
    while (!url_.empty() && url_.back() == '/') url_.pop_back();
    prepareHttp();
}

std::string ChatClient::withoutKey(std::string text) const {
    if (key_.empty()) return text;
    for (std::size_t at = text.find(key_); at != std::string::npos; at = text.find(key_, at)) {
        text.replace(at, key_.size(), "[key]");
    }
    return text;
}

bool ChatClient::exchange(const std::string& path,
                          const std::string* content,
                          HttpAnswer& answer,
                          ChatReply& reply) const {
    auto fail = [&](ChatOutcome outcome, const std::string& message) {
        reply.outcome = outcome;
        reply.message = message;
        return false;
    };
    std::string problem;
    if (!checkServiceUrl(url_, !key_.empty(), problem)) {
        return fail(ChatOutcome::BadRequest, problem);
    }

    HttpRequest request;
    request.url = url_ + path;
    request.headers = {"Content-Type: application/json"};
    if (!key_.empty()) request.headers.push_back("Authorization: Bearer " + key_);
    request.post = content != nullptr;
    if (content) request.content = *content;
    request.mostSeconds = kAnswerSeconds;
    request.cancelled = cancelled_;
    answer = sendHttp(request);
    switch (answer.problem) {
    case HttpAnswer::Problem::None: break;
    case HttpAnswer::Problem::Cancelled: return fail(ChatOutcome::Cancelled, tr("Stopped."));
    case HttpAnswer::Problem::TooLong:
        return fail(ChatOutcome::BadReply, tr("The answer was far too long."));
    case HttpAnswer::Problem::TooSlow:
        return fail(ChatOutcome::TooSlow, tr("The service took too long to answer."));
    case HttpAnswer::Problem::TimedOut:
        return fail(ChatOutcome::Offline, tr("The service took too long to answer."));
    case HttpAnswer::Problem::Offline:
        return fail(ChatOutcome::Offline,
                    tr("The service could not be reached: {problem}.",
                       {{"problem", answer.detail}}));
    }
    if (answer.status >= 300 && answer.status < 400) {
        return fail(ChatOutcome::BadRequest, tr("The service has moved. Check the address."));
    }
    return true;
}

ChatReply ChatClient::send(const ChatRequest& request) const {
    const std::string content = chatRequestJson(request).dump();
    HttpAnswer answer;
    ChatReply reply;
    if (exchange("/chat/completions", &content, answer, reply)) {
        reply = readChatReply(answer.status, answer.body);
        reply.waitSeconds = answer.waitSeconds;
    }
    reply.message = withoutKey(reply.message);
    return reply;
}

bool ChatClient::listModels(std::vector<AiModel>& out, std::string& error) const {
    HttpAnswer answer;
    ChatReply reply;
    if (exchange("/models", nullptr, answer, reply)) {
        if (answer.status >= 200 && answer.status < 300) {
            return readModelList(answer.body, out, error);
        }
        reply = readChatReply(answer.status, answer.body);
    }
    error = withoutKey(reply.message);
    return false;
}

} // namespace verdad
