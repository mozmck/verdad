#ifndef VERDAD_PROJECT_HTTP_REQUEST_H
#define VERDAD_PROJECT_HTTP_REQUEST_H

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace verdad {

/// A request to a web service. Certificates are always checked, and redirects
/// aren't followed: a key is meant for this address only.
struct HttpRequest {
    std::string url;
    std::vector<std::string> headers;  // such as "Content-Type: application/json"
    bool post = false;                 // or else GET, without contents
    std::string content;
    long mostSeconds = 60;             // to wait for the whole answer
    std::function<bool()> cancelled;   // asked regularly whether to give up
    /// Told regularly how many bytes went over the line, there and back.
    std::function<void(std::size_t)> progress;
};

struct HttpAnswer {
    enum class Problem {
        None,
        Cancelled,
        TooLong,   // the answer
        TooSlow,   // no answer in time, though the service got the request
        TimedOut,  // the service couldn't be reached in time
        Offline,
    };
    Problem problem = Problem::None;
    std::string detail;  // what the connection library says about it
    long status = 0;
    std::string body;
    std::string movedTo;       // where a redirect points
    double waitSeconds = 0.0;  // how long the service asked us to wait
};

/// Call this once before starting threads that send requests.
void prepareHttp();

/// Send a request and wait for the answer.
HttpAnswer sendHttp(const HttpRequest& request);

} // namespace verdad

#endif // VERDAD_PROJECT_HTTP_REQUEST_H
