#ifndef VERDAD_SWORD_HTTPTRANSPORT_H
#define VERDAD_SWORD_HTTPTRANSPORT_H

#include <remotetrans.h>

#include <string>

namespace verdad {

enum class FailureKind {
    None,
    NotFound,
    NetworkTimeout,
    Tls,
    Redirect,
    HttpStatus,
    Cancelled,
    Other
};

class VerdadHTTPTransport : public sword::RemoteTransport {
public:
    VerdadHTTPTransport(const char* host,
                        sword::StatusReporter* statusReporter = nullptr,
                        FailureKind* outFailure = nullptr,
                        int* outHttpStatus = nullptr,
                        std::string* outDetail = nullptr);

    ~VerdadHTTPTransport() override;

    char getURL(const char* destPath,
                const char* sourceURL,
                sword::SWBuf* destBuf = nullptr) override;

    std::vector<struct sword::DirEntry> getDirList(
        const char* dirURL) override;

private:
    void setDiagnostics(FailureKind kind, int httpStatus, std::string detail);

    FailureKind* outFailure_;
    int* outHttpStatus_;
    std::string* outDetail_;
    void* curl_ = nullptr;
    // Maximum response body size for the current transfer; 0 = unlimited.
    long maxBodyBytes_ = 0;
};

}  // namespace verdad

#endif  // VERDAD_SWORD_HTTPTRANSPORT_H
