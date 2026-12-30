#include "HttpTransport.h"

#include "app/Translations.h"

#include <curl/curl.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string_view>
#include <vector>

#include <filemgr.h>
#include <swbuf.h>
#include <swlog.h>

namespace {

void ensureCurlGlobalInit() {
    static const bool initialized = [] {
        if (::curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
            return false;
        }
        std::atexit(::curl_global_cleanup);
        return true;
    }();
    (void)initialized;
}

// ---------------------------------------------------------------------------
// Write callback: writes to file (destPath) or SWBuf (destBuf)
// ---------------------------------------------------------------------------
struct WriteContext {
    const char* destPath;
    int fd;
    sword::SWBuf* destBuf;
    bool writeError;
    // Maximum bytes to accept for this transfer; 0 = unlimited.
    long maxBytes;
};

size_t writeCallback(void* buffer, size_t size, size_t nmemb, void* userp) {
    auto* ctx = static_cast<WriteContext*>(userp);
    size_t total = size * nmemb;

    if (ctx->writeError) {
        return 0;  // abort transfer
    }

    if (ctx->destBuf) {
        auto* buf = ctx->destBuf;
        // Enforce the per-transfer bound while receiving: a server that
        // sends no Content-Length would otherwise bypass
        // CURLOPT_MAXFILESIZE_LARGE and grow the buffer without limit.
        if (ctx->maxBytes > 0) {
            const long long next =
                static_cast<long long>(buf->size()) +
                static_cast<long long>(total);
            if (next > ctx->maxBytes) {
                ctx->writeError = true;
                return 0;  // abort transfer
            }
        }
        int oldSize = static_cast<int>(buf->size());
        buf->size(oldSize + static_cast<int>(total));
        std::memcpy(buf->getRawData() + oldSize, buffer, total);
        return total;
    }

    if (ctx->fd < 0) {
        ctx->fd = sword::FileMgr::createPathAndFile(ctx->destPath);
        if (ctx->fd < 0) {
            ctx->writeError = true;
            return 0;
        }
    }

    long written = sword::FileMgr::write(ctx->fd, buffer,
                                          static_cast<long>(total));
    if (written < 0 || static_cast<size_t>(written) != total) {
        ctx->writeError = true;
        return 0;
    }
    return total;
}

// ---------------------------------------------------------------------------
// Progress callback: checks term flag, reports to statusReporter
// ---------------------------------------------------------------------------
struct ProgressContext {
    const volatile bool* termFlag;
    sword::StatusReporter* reporter;
};

int progressCallback(void* clientp,
                     double dltotal,
                     double dlnow,
                     double ultotal,
                     double ulnow) {
    (void)ultotal;
    (void)ulnow;
    auto* ctx = static_cast<ProgressContext*>(clientp);

    if (ctx->termFlag && *ctx->termFlag) {
        return 1;  // abort
    }

    if (ctx->reporter) {
        if (dltotal < 0) dltotal = 0;
        if (dlnow < 0) dlnow = 0;
        if (dlnow > dltotal) dlnow = dltotal;
        ctx->reporter->update(static_cast<unsigned long>(dltotal),
                              static_cast<unsigned long>(dlnow));
    }
    return 0;
}

// ---------------------------------------------------------------------------
// Extract link href value from an anchor tag
// ---------------------------------------------------------------------------
std::string extractHref(std::string_view html, size_t& pos) {
    // Find <a ... href="..." or <a ... href='...'
    static constexpr std::string_view markers[] = {"href=\"", "href='", "href = \"", "href = '"};
    size_t best = std::string_view::npos;
    std::string_view bestDelim;
    for (const auto& m : markers) {
        size_t found = html.find(m, pos);
        if (found != std::string_view::npos && found < best) {
            best = found;
            bestDelim = m;
        }
    }
    if (best == std::string_view::npos) {
        return {};
    }

    pos = best + bestDelim.size();
    char delim = bestDelim.back();
    size_t end = html.find(delim, pos);
    if (end == std::string_view::npos) {
        return {};
    }

    std::string result(html.substr(pos, end - pos));
    pos = end + 1;
    return result;
}

// ---------------------------------------------------------------------------
// Percent-decode a URL-encoded string (in-place)
// ---------------------------------------------------------------------------
std::string percentDecode(const std::string& input) {
    std::string result;
    result.reserve(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        if (input[i] == '%' && i + 2 < input.size()) {
            char hex[3] = {input[i + 1], input[i + 2], '\0'};
            char* end = nullptr;
            long val = std::strtol(hex, &end, 16);
            if (end == hex + 2) {
                result += static_cast<char>(val);
                i += 2;
                continue;
            }
        }
        result += input[i];
    }
    return result;
}

// ---------------------------------------------------------------------------
// Check if a link name is "safe" (relative, no scheme, no host, no ..)
// ---------------------------------------------------------------------------
bool isSafeLinkName(const std::string& name) {
    // Reject empty
    if (name.empty()) return false;

    // Reject absolute paths
    if (name[0] == '/') return false;

    // Reject URLs with scheme (e.g., http://, ftp://, file://)
    size_t colon = name.find(':');
    if (colon != std::string::npos) {
        // Check if there's a scheme before the colon (alpha characters)
        bool hasScheme = false;
        for (size_t i = 0; i < colon; ++i) {
            if (std::isalpha(static_cast<unsigned char>(name[i]))) {
                hasScheme = true;
            } else {
                hasScheme = false;
                break;
            }
        }
        if (hasScheme) return false;
    }

    // Reject parent directory references
    if (name == "..") return false;

    // Reject links with path separators escaping the directory (e.g., "../")
    if (name.find("..") != std::string_view::npos) return false;

    return true;
}

// Validate the percent-decoded name. The raw href check above cannot see
// traversal sequences such as %2E%2E%2F, so this must run after decoding.
bool isSafeDecodedName(const std::string& name) {
    if (name.empty()) return false;

    std::string check = name;
    if (check.back() == '/') {
        check.pop_back();  // directory entry
    }
    if (check.empty()) return false;

    for (unsigned char c : check) {
        if (c == '\0' || c < 0x20) return false;
        // No path separators, drive letters, or Windows alternate streams.
        if (c == ':' || c == '\\' || c == '/') return false;
    }

    if (check == "." || check == "..") return false;
    return true;
}

// ---------------------------------------------------------------------------
// Normalize directory name: remove trailing slash
// ---------------------------------------------------------------------------
std::string normalizeDirName(const std::string& name) {
    if (!name.empty() && name.back() == '/') {
        return name.substr(0, name.size() - 1);
    }
    return name;
}

// ---------------------------------------------------------------------------
// Determine the response body size limit for directory listings
// ---------------------------------------------------------------------------
constexpr long kMaxDirListBodyBytes = 10 * 1024 * 1024;  // 10 MiB

}  // anonymous namespace

// =========================================================================
// VerdadHTTPTransport implementation
// =========================================================================

namespace verdad {

VerdadHTTPTransport::VerdadHTTPTransport(
    const char* host,
    sword::StatusReporter* statusReporter,
    FailureKind* outFailure,
    int* outHttpStatus,
    std::string* outDetail)
    : sword::RemoteTransport(host, statusReporter),
      outFailure_(outFailure),
      outHttpStatus_(outHttpStatus),
      outDetail_(outDetail) {
    ensureCurlGlobalInit();
    curl_ = ::curl_easy_init();
    setDiagnostics(FailureKind::None, 0, {});
}

VerdadHTTPTransport::~VerdadHTTPTransport() {
    if (curl_) {
        ::curl_easy_cleanup(static_cast<CURL*>(curl_));
    }
}

void VerdadHTTPTransport::setDiagnostics(FailureKind kind,
                                          int httpStatus,
                                          std::string detail) {
    if (outFailure_) *outFailure_ = kind;
    if (outHttpStatus_) *outHttpStatus_ = httpStatus;
    if (outDetail_) *outDetail_ = std::move(detail);
}

char VerdadHTTPTransport::getURL(const char* destPath,
                                  const char* sourceURL,
                                  sword::SWBuf* destBuf) {
    setDiagnostics(FailureKind::None, 0, {});

    if (!curl_) {
        setDiagnostics(FailureKind::Other, 0, tr("curl init failed"));
        return -1;
    }

    CURL* curl = static_cast<CURL*>(curl_);

    // --- Write context ---
    WriteContext wctx{};
    wctx.destPath = destPath;
    wctx.fd = -1;
    wctx.destBuf = destBuf;
    wctx.writeError = false;
    wctx.maxBytes = maxBodyBytes_;

    // --- Progress context ---
    ProgressContext pctx{};
    pctx.termFlag = &term;
    pctx.reporter = statusReporter;

    // Basic URL
    ::curl_easy_setopt(curl, CURLOPT_URL, sourceURL);

    // Credentials
    sword::SWBuf credentials = u + ":" + p;
    if (credentials.size() > 0) {
        ::curl_easy_setopt(curl, CURLOPT_USERPWD, credentials.c_str());
    }

    // Write callback
    ::curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeCallback);
    ::curl_easy_setopt(curl, CURLOPT_WRITEDATA, &wctx);

    // Follow redirects
    ::curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    ::curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);

    // Protocol restrictions: only HTTP and HTTPS
    ::curl_easy_setopt(curl, CURLOPT_PROTOCOLS,
                       CURLPROTO_HTTP | CURLPROTO_HTTPS);
    ::curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS,
                       CURLPROTO_HTTP | CURLPROTO_HTTPS);

    // Reject HTTPS-to-HTTP downgrade: we need to check the final URL after
    // redirects. We'll use CURLINFO_EFFECTIVE_URL and compare schemes.

    // SSL verification -- ALWAYS verify
    ::curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    ::curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);

    // Timeouts
    if (timeoutMillis > 0) {
        ::curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, timeoutMillis);
        ::curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, timeoutMillis);
    }
    // Timeouts must not rely on signals in a multithreaded application.
    ::curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

    // Progress reporting
    ::curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    ::curl_easy_setopt(curl, CURLOPT_PROGRESSDATA, &pctx);
    ::curl_easy_setopt(curl, CURLOPT_PROGRESSFUNCTION, progressCallback);

    // Fail on HTTP error codes (so 4xx/5xx are caught as CURLE_HTTP_RETURNED_ERROR)
    ::curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);

    // Byte limit for this transfer (0 = unlimited). The size known up front
    // is rejected by curl; the streamed size is enforced in writeCallback.
    if (maxBodyBytes_ > 0) {
        ::curl_easy_setopt(curl, CURLOPT_MAXFILESIZE_LARGE,
                           static_cast<curl_off_t>(maxBodyBytes_));
    }

    // User agent
    ::curl_easy_setopt(curl, CURLOPT_USERAGENT,
                       "VerdadHTTPTransport/1.0");

    // Perform
    CURLcode res = ::curl_easy_perform(curl);

    // Close file if we opened one
    const bool openedFile = (wctx.fd >= 0);
    if (openedFile) {
        sword::FileMgr::closeFile(wctx.fd);
    }

    // Don't leave a partially downloaded file behind on any failure.
    auto removePartialFile = [&]() {
        if (openedFile && destPath && *destPath) {
            std::remove(destPath);
        }
    };

    // Check effective URL for HTTPS-to-HTTP downgrade
    if (res == CURLE_OK) {
        char* effectiveUrl = nullptr;
        ::curl_easy_getinfo(curl, CURLINFO_EFFECTIVE_URL, &effectiveUrl);
        if (effectiveUrl) {
            std::string_view url(effectiveUrl);
            // Check if originalURL was https:// but effective is http://
            std::string_view sourceURLStr(sourceURL);
            if (sourceURLStr.substr(0, 8) == "https://" &&
                url.substr(0, 7) == "http://") {
                removePartialFile();
                setDiagnostics(FailureKind::Redirect, 0,
                               "HTTPS-to-HTTP redirect downgrade rejected");
                return -1;
            }
        }
        // Success
        return 0;
    }

    removePartialFile();

    // Map errors
    int httpStatus = 0;
    ::curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpStatus);

    // Check for specific CURL errors
    switch (res) {
        case CURLE_OPERATION_TIMEDOUT: {
            setDiagnostics(FailureKind::NetworkTimeout, httpStatus,
                           tr("connection timed out"));
            return -2;
        }
        case CURLE_COULDNT_RESOLVE_HOST:
        case CURLE_COULDNT_RESOLVE_PROXY:
        case CURLE_COULDNT_CONNECT:
        case CURLE_RECV_ERROR:
        case CURLE_SEND_ERROR: {
            setDiagnostics(FailureKind::NetworkTimeout, httpStatus,
                           tr("connection failed"));
            return -2;
        }
        case CURLE_HTTP_RETURNED_ERROR: {
            if (httpStatus == 404 || httpStatus == 410) {
                setDiagnostics(FailureKind::NotFound, httpStatus,
                               tr("resource not found"));
            } else {
                setDiagnostics(FailureKind::HttpStatus, httpStatus,
                               tr("HTTP error"));
            }
            return -1;
        }
        case CURLE_SSL_CONNECT_ERROR:
        case CURLE_PEER_FAILED_VERIFICATION: {
            setDiagnostics(FailureKind::Tls, httpStatus,
                           "TLS/SSL error");
            return -1;
        }
        case CURLE_ABORTED_BY_CALLBACK: {
            setDiagnostics(FailureKind::Cancelled, httpStatus,
                           tr("transfer cancelled"));
            return -3;
        }
        case CURLE_FILESIZE_EXCEEDED: {
            setDiagnostics(FailureKind::Other, httpStatus,
                           tr("response body exceeds maximum size"));
            return -1;
        }
        case CURLE_TOO_MANY_REDIRECTS: {
            setDiagnostics(FailureKind::Redirect, httpStatus,
                           tr("too many redirects"));
            return -1;
        }
        case CURLE_UNSUPPORTED_PROTOCOL: {
            setDiagnostics(FailureKind::Redirect, httpStatus,
                           tr("redirect to unsupported protocol"));
            return -1;
        }
        case CURLE_WRITE_ERROR: {
            if (wctx.writeError && maxBodyBytes_ > 0) {
                setDiagnostics(FailureKind::Other, httpStatus,
                               tr("response body exceeds maximum size"));
            } else if (wctx.writeError) {
                setDiagnostics(FailureKind::Other, httpStatus,
                               tr("file write error"));
            } else {
                setDiagnostics(FailureKind::Other, httpStatus,
                               tr("write error"));
            }
            return -1;
        }
        default: {
            setDiagnostics(FailureKind::Other, httpStatus,
                           ::curl_easy_strerror(res));
            return -1;
        }
    }
}

std::vector<struct sword::DirEntry> VerdadHTTPTransport::getDirList(
    const char* dirURL) {
    std::vector<struct sword::DirEntry> dirList;

    // Bound the download for this transfer only. CURLOPT_MAXFILESIZE_LARGE
    // alone is advisory (curl only enforces it when the server sends a
    // Content-Length), so writeCallback also enforces maxBodyBytes_ while
    // receiving; CURLOPT_MAXFILESIZE_LARGE stops curl early when the size is
    // known up front.
    maxBodyBytes_ = kMaxDirListBodyBytes;

    sword::SWBuf dirBuf;
    char ret = getURL("", dirURL, &dirBuf);

    maxBodyBytes_ = 0;  // unlimited again for subsequent transfers

    if (ret != 0) {
        return dirList;  // empty on failure
    }

    std::string_view html(dirBuf.c_str(), static_cast<size_t>(dirBuf.size()));

    // --- Apache table-style and nginx/pre-style HTML parsing ---
    // Both formats use <a href="...">link text</a> anchors.
    // Apache table-style: <a href="filename">filename</a>
    // nginx/pre-style:    <a href="filename">filename</a>
    // We search for <a href=...> and extract link text.

    size_t pos = 0;
    while (true) {
        // Find next <a ...> tag
        size_t anchorStart = html.find("<a ", pos);
        if (anchorStart == std::string_view::npos) break;

        // Extract href value
        std::string linkHref = extractHref(html, anchorStart);
        if (linkHref.empty()) {
            pos = anchorStart + 3;
            continue;
        }

        // Find closing >
        size_t tagEnd = html.find('>', anchorStart);
        if (tagEnd == std::string_view::npos) break;

        // Find closing </a>
        size_t textStart = tagEnd + 1;
        size_t closeAnchor = html.find("</a>", textStart);
        if (closeAnchor == std::string_view::npos) break;

        pos = closeAnchor + 4;

        // Strip query fragments from href
        size_t queryPos = linkHref.find('?');
        if (queryPos != std::string_view::npos) {
            linkHref = linkHref.substr(0, queryPos);
        }

        // Strip hash fragments
        size_t hashPos = linkHref.find('#');
        if (hashPos != std::string_view::npos) {
            linkHref = linkHref.substr(0, hashPos);
        }

        if (linkHref.empty()) continue;

        // Skip sort links (href="?C=N;O=D" style from Apache)
        if (linkHref[0] == '?') continue;

        // Skip parent directory link
        if (linkHref == "../" || linkHref == "..") continue;

        // Skip self-link
        if (linkHref == "./" || linkHref == ".") continue;

        // Skip unsafe names
        if (!isSafeLinkName(linkHref)) continue;

        // Percent-decode the name
        std::string decodedName = percentDecode(linkHref);

        if (decodedName.empty()) continue;

        // Validate again after decoding: %2E%2E%2F bypasses the raw check.
        if (!isSafeDecodedName(decodedName)) continue;

        // Determine if directory (trailing slash)
        bool isDir = (decodedName.back() == '/');

        // Normalize directory names (remove trailing slash)
        std::string entryName = isDir ? normalizeDirName(decodedName)
                                      : decodedName;

        // Skip hidden files that start with dot after normalizing
        if (!entryName.empty() && entryName[0] == '.') continue;

        // Skip if the entry name is empty after normalization
        if (entryName.empty()) continue;

        struct sword::DirEntry entry{};
        entry.name = entryName.c_str();
        entry.size = 0;  // size parsing omitted for simplicity; Apache
                         // table-style would need <td> parsing
        entry.isDirectory = isDir;
        dirList.push_back(entry);
    }

    return dirList;
}

}  // namespace verdad