#ifndef VERDAD_PROJECT_CHAT_CLIENT_H
#define VERDAD_PROJECT_CHAT_CLIENT_H

#include "project/Json.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace verdad {

/// One question to a language model.
struct ChatRequest {
    std::string model;
    std::string instructions;
    std::string text;
    std::string effort;  // "" leaves it to the model
    Json schema;         // the form of the answer, or null
    int maxTokens = 0;   // most tokens to pay for, thinking included; 0 = no limit
};

enum class ChatOutcome {
    Answered,
    CutOff,      // the answer reached the token limit
    TooSlow,     // no answer in time, though the service got the request
    Refused,     // the service or model wouldn't answer this text
    BadRequest,  // the service didn't accept the request
    BadKey,
    NoCredit,
    NoModel,
    Busy,     // too many requests, or the service has trouble; try later
    Offline,  // the service couldn't be reached
    BadReply,
    Cancelled,
};

struct ChatReply {
    ChatOutcome outcome = ChatOutcome::BadReply;
    std::string text;
    std::string message;    // what went wrong, in words for the user
    std::int64_t inputTokens = 0;
    std::int64_t outputTokens = 0;     // thinking included
    std::int64_t thinkingTokens = -1;  // negative = the service didn't say
    double cost = -1.0;                // in dollars, when the service reports it
    double waitSeconds = 0.0;          // how long the service asked us to wait
};

struct AiModel {
    std::string id;
    double inputPrice = -1.0;  // dollars per million tokens; negative = not known
    double outputPrice = -1.0;
};

/// The request as OpenAI-compatible services expect it.
Json chatRequestJson(const ChatRequest& request);

/// Read an answer to a chat request.
ChatReply readChatReply(long status, const std::string& body);

/// Read a list of models. Models that can't write text are left out when the
/// service says so.
bool readModelList(const std::string& body, std::vector<AiModel>& out, std::string& error);

/// Talks to an OpenAI-compatible service such as Gemini, OpenRouter or Ollama.
/// Calls wait for the answer, so make them outside the user interface thread.
/// Create the first one before starting any threads.
class ChatClient {
public:
    /// The last argument is asked regularly whether to give up.
    ChatClient(std::string url, std::string key, std::function<bool()> cancelled = nullptr);

    ChatReply send(const ChatRequest& request) const;
    bool listModels(std::vector<AiModel>& out, std::string& error) const;

private:
    struct HttpAnswer;

    /// Send a GET request, or a POST request when there is content. The reply
    /// gets the outcome when no answer came back.
    bool exchange(const std::string& path,
                  const std::string* content,
                  HttpAnswer& answer,
                  ChatReply& reply) const;
    std::string withoutKey(std::string text) const;

    std::string url_;
    std::string key_;
    std::function<bool()> cancelled_;
};

} // namespace verdad

#endif // VERDAD_PROJECT_CHAT_CLIENT_H
