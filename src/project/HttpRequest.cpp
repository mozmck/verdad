#include "project/HttpRequest.h"

#include "app/Translations.h"

#include <curl/curl.h>

#include <cstddef>
#include <cstdlib>
#include <memory>

namespace verdad {
namespace {

constexpr long kConnectSeconds = 30;
constexpr std::size_t kMaxAnswerBytes = 32 * 1024 * 1024;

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

/// Returns 1 to give up.
int checkProgress(void* data, curl_off_t, curl_off_t received, curl_off_t, curl_off_t sent) {
    const auto* request = static_cast<const HttpRequest*>(data);
    if (request->progress) request->progress(static_cast<std::size_t>(received + sent));
    return request->cancelled && request->cancelled() ? 1 : 0;
}

} // namespace

void prepareHttp() {
    static const bool started = [] {
        const bool ok = ::curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;
        if (ok) std::atexit(::curl_global_cleanup);
        return ok;
    }();
    (void)started;
}

HttpAnswer sendHttp(const HttpRequest& request) {
    HttpAnswer answer;
    prepareHttp();
    const std::unique_ptr<CURL, decltype(&::curl_easy_cleanup)> curl(::curl_easy_init(),
                                                                     ::curl_easy_cleanup);
    if (!curl) {
        answer.problem = HttpAnswer::Problem::Offline;
        answer.detail = tr("The connection could not be prepared");
        return answer;
    }
    curl_slist* list = nullptr;
    for (const auto& header : request.headers) list = ::curl_slist_append(list, header.c_str());
    const std::unique_ptr<curl_slist, decltype(&::curl_slist_free_all)> headers(
        list, ::curl_slist_free_all);

    Receiver receiver;
    ::curl_easy_setopt(curl.get(), CURLOPT_URL, request.url.c_str());
    ::curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, headers.get());
    ::curl_easy_setopt(curl.get(), CURLOPT_FOLLOWLOCATION, 0L);
    ::curl_easy_setopt(curl.get(), CURLOPT_PROTOCOLS, CURLPROTO_HTTP | CURLPROTO_HTTPS);
    ::curl_easy_setopt(curl.get(), CURLOPT_SSL_VERIFYPEER, 1L);
    ::curl_easy_setopt(curl.get(), CURLOPT_SSL_VERIFYHOST, 2L);
    ::curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
    ::curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT, kConnectSeconds);
    ::curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, request.mostSeconds);
    ::curl_easy_setopt(curl.get(), CURLOPT_TCP_KEEPALIVE, 1L);
    ::curl_easy_setopt(curl.get(), CURLOPT_ACCEPT_ENCODING, "");  // whatever curl can unpack
    ::curl_easy_setopt(curl.get(), CURLOPT_USERAGENT, "Verdad");
    ::curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, receive);
    ::curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &receiver);
    ::curl_easy_setopt(curl.get(), CURLOPT_NOPROGRESS, 0L);
    ::curl_easy_setopt(curl.get(), CURLOPT_XFERINFOFUNCTION, checkProgress);
    ::curl_easy_setopt(curl.get(), CURLOPT_XFERINFODATA, &request);
    if (request.post) {
        ::curl_easy_setopt(curl.get(), CURLOPT_POST, 1L);
        ::curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDS, request.content.c_str());
        ::curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDSIZE_LARGE,
                           static_cast<curl_off_t>(request.content.size()));
    }

    const CURLcode result = ::curl_easy_perform(curl.get());
    if (result != CURLE_OK) {
        curl_off_t ready = 0;  // when the request could be sent, or 0
        ::curl_easy_getinfo(curl.get(), CURLINFO_PRETRANSFER_TIME_T, &ready);
        answer.problem = result == CURLE_ABORTED_BY_CALLBACK ? HttpAnswer::Problem::Cancelled
                         : receiver.tooLong                  ? HttpAnswer::Problem::TooLong
                         : result != CURLE_OPERATION_TIMEDOUT ? HttpAnswer::Problem::Offline
                         : ready > 0                          ? HttpAnswer::Problem::TooSlow
                                                              : HttpAnswer::Problem::TimedOut;
        answer.detail = ::curl_easy_strerror(result);
        return answer;
    }
    ::curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &answer.status);
    curl_off_t wait = 0;
    if (::curl_easy_getinfo(curl.get(), CURLINFO_RETRY_AFTER, &wait) == CURLE_OK) {
        answer.waitSeconds = static_cast<double>(wait);
    }
    const char* moved = nullptr;
    if (::curl_easy_getinfo(curl.get(), CURLINFO_REDIRECT_URL, &moved) == CURLE_OK && moved) {
        answer.movedTo = moved;
    }
    answer.body = std::move(receiver.body);
    return answer;
}

} // namespace verdad
