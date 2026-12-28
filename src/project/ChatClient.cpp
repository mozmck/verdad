#include "project/ChatClient.h"

#include "project/AiServices.h"

#include <curl/curl.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <initializer_list>
#include <locale>
#include <memory>
#include <sstream>

namespace verdad {
namespace {

constexpr std::size_t kMaxAnswerBytes = 32 * 1024 * 1024;
constexpr long kConnectSeconds = 30;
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
        return "The service didn't accept the API key, or the key doesn't allow this.";
    case ChatOutcome::NoCredit:
        return "The account at the service has too little credit.";
    case ChatOutcome::NoModel:
        return "The service doesn't have this model, or the address is wrong.";
    case ChatOutcome::Busy:
        return status == 429 ? "The service is getting too many requests, or a quota is used up."
                             : "The service has a problem or is too busy.";
    case ChatOutcome::Refused:
        return "The service refused this text.";
    default:
        return "The service didn't accept the request.";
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
        if (status) reply.message += " (Error " + std::to_string(status) + ")";
    } else {
        reply.message += " It said: " + shortened(detail);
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

struct Receiver {
    std::string body;
    bool tooLong = false;
};

std::size_t receive(char* data, std::size_t size, std::size_t count, void* target) {
    auto* receiver = static_cast<Receiver*>(target);
    const std::size_t bytes = size * count;
    if (receiver->body.size() + bytes > kMaxAnswerBytes) {
        receiver->tooLong = true;
        return 0;
    }
    receiver->body.append(data, bytes);
    return bytes;
}

int checkCancelled(void* data, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    const auto* cancelled = static_cast<const std::function<bool()>*>(data);
    return *cancelled && (*cancelled)() ? 1 : 0;
}

void startCurl() {
    static const bool started = [] {
        const bool ok = ::curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;
        if (ok) std::atexit(::curl_global_cleanup);
        return ok;
    }();
    (void)started;
}

} // namespace

struct ChatClient::HttpAnswer {
    long status = 0;
    std::string body;
    double waitSeconds = 0.0;
};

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
        reply.message = "The answer isn't in the expected form. Check the address.";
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
                            ? "The model refused: " + shortened(refusal)
                        : containsAny(reason, {"recitation"})
                            ? "The service held the answer back as too close to existing text."
                            : "A safety filter of the service stopped the answer.";
    } else if (reason == "length" || reason == "max_tokens") {
        reply.outcome = ChatOutcome::CutOff;
        reply.message = "The answer was cut off because it became too long.";
    } else if (reply.text.empty()) {
        reply.message = "The answer was empty.";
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
        error = "The list of models isn't in the expected form. Check the address.";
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
    if (out.empty()) error = "The service has no models that can be used.";
    return !out.empty();
}

ChatClient::ChatClient(std::string url, std::string key, std::function<bool()> cancelled)
    : url_(std::move(url))
    , key_(cleanKey(key))
    , cancelled_(std::move(cancelled)) {
    while (!url_.empty() && url_.back() == '/') url_.pop_back();
    startCurl();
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

    const std::unique_ptr<CURL, decltype(&::curl_easy_cleanup)> curl(::curl_easy_init(),
                                                                     ::curl_easy_cleanup);
    if (!curl) return fail(ChatOutcome::Offline, "The connection could not be prepared.");

    curl_slist* list = ::curl_slist_append(nullptr, "Content-Type: application/json");
    if (!key_.empty()) {
        list = ::curl_slist_append(list, ("Authorization: Bearer " + key_).c_str());
    }
    const std::unique_ptr<curl_slist, decltype(&::curl_slist_free_all)> headers(
        list, ::curl_slist_free_all);

    Receiver receiver;
    const std::string url = url_ + path;
    ::curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
    ::curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, headers.get());
    // Redirects aren't followed: the key is meant for this address only.
    ::curl_easy_setopt(curl.get(), CURLOPT_FOLLOWLOCATION, 0L);
    ::curl_easy_setopt(curl.get(), CURLOPT_PROTOCOLS, CURLPROTO_HTTP | CURLPROTO_HTTPS);
    ::curl_easy_setopt(curl.get(), CURLOPT_SSL_VERIFYPEER, 1L);
    ::curl_easy_setopt(curl.get(), CURLOPT_SSL_VERIFYHOST, 2L);
    ::curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
    ::curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT, kConnectSeconds);
    ::curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, kAnswerSeconds);
    ::curl_easy_setopt(curl.get(), CURLOPT_TCP_KEEPALIVE, 1L);
    ::curl_easy_setopt(curl.get(), CURLOPT_USERAGENT, "Verdad");
    ::curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, receive);
    ::curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &receiver);
    ::curl_easy_setopt(curl.get(), CURLOPT_NOPROGRESS, 0L);
    ::curl_easy_setopt(curl.get(), CURLOPT_XFERINFOFUNCTION, checkCancelled);
    ::curl_easy_setopt(curl.get(), CURLOPT_XFERINFODATA, &cancelled_);
    if (content) {
        ::curl_easy_setopt(curl.get(), CURLOPT_POST, 1L);
        ::curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDS, content->c_str());
        ::curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDSIZE_LARGE,
                           static_cast<curl_off_t>(content->size()));
    }

    const CURLcode result = ::curl_easy_perform(curl.get());
    if (result == CURLE_ABORTED_BY_CALLBACK) return fail(ChatOutcome::Cancelled, "Stopped.");
    if (receiver.tooLong) return fail(ChatOutcome::BadReply, "The answer was far too long.");
    if (result != CURLE_OK) {
        const bool timedOut = result == CURLE_OPERATION_TIMEDOUT;
        curl_off_t ready = 0;  // when the request could be sent, or 0
        ::curl_easy_getinfo(curl.get(), CURLINFO_PRETRANSFER_TIME_T, &ready);
        return fail(timedOut && ready > 0 ? ChatOutcome::TooSlow : ChatOutcome::Offline,
                    timedOut ? "The service took too long to answer."
                             : std::string("The service could not be reached: ") +
                                   ::curl_easy_strerror(result) + ".");
    }

    ::curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &answer.status);
    curl_off_t wait = 0;
    if (::curl_easy_getinfo(curl.get(), CURLINFO_RETRY_AFTER, &wait) == CURLE_OK) {
        answer.waitSeconds = static_cast<double>(wait);
    }
    answer.body = std::move(receiver.body);
    if (answer.status >= 300 && answer.status < 400) {
        return fail(ChatOutcome::BadRequest, "The service has moved. Check the address.");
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
