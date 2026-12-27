#ifndef VERDAD_TEST_HTTPSERVER_H
#define VERDAD_TEST_HTTPSERVER_H

// Header-only loopback HTTP/HTTPS test server for Verdad transport tests.
// Binds to 127.0.0.1 on an ephemeral port, serves configurable responses.

#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <csignal>
#include <cstring>
#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <string>
#include <thread>
#include <vector>
#include <sstream>

// --- OpenSSL for HTTPS self-signed server ---
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/rsa.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>
#include <openssl/evp.h>

// ---------------------------------------------------------------------------
// SelfSignedCert: create a temporary self-signed certificate in memory
// ---------------------------------------------------------------------------
struct SelfSignedCert {
    X509* cert = nullptr;
    EVP_PKEY* pkey = nullptr;

    bool create() {
        // Generate RSA key
        pkey = EVP_PKEY_new();
        if (!pkey) return false;
        RSA* rsa = RSA_new();
        BIGNUM* bn = BN_new();
        BN_set_word(bn, RSA_F4);
        RSA_generate_key_ex(rsa, 2048, bn, nullptr);
        EVP_PKEY_assign_RSA(pkey, rsa);
        BN_free(bn);

        // Create X509 cert
        cert = X509_new();
        if (!cert) { EVP_PKEY_free(pkey); pkey = nullptr; return false; }

        X509_set_version(cert, 2);  // v3
        ASN1_INTEGER_set(X509_get_serialNumber(cert), 0);

        // Validity
        X509_gmtime_adj(X509_get_notBefore(cert), 0);
        X509_gmtime_adj(X509_get_notAfter(cert), 60 * 60 * 24);  // 1 day

        // Subject/Issuer (self-signed)
        X509_NAME* name = X509_get_subject_name(cert);
        X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC,
                                   (unsigned char*)"localhost", -1, -1, 0);
        X509_NAME_add_entry_by_txt(name, "O", MBSTRING_ASC,
                                   (unsigned char*)"Verdad Test", -1, -1, 0);
        X509_set_issuer_name(cert, name);
        X509_set_pubkey(cert, pkey);

        // SAN: 127.0.0.1, localhost
        // For libcurl SSL verification, we need SAN or CN match.
        // Since CN matching is deprecated, add SAN.
        // Actually for testing rejection we don't need SAN to match,
        // we just need a valid cert. However curl might connect to IP
        // and the cert is for "localhost" which won't match, so
        // verification will fail as intended.

        X509_sign(cert, pkey, EVP_sha256());
        return true;
    }

    ~SelfSignedCert() {
        if (cert) X509_free(cert);
        if (pkey) EVP_PKEY_free(pkey);
    }

    // No copy
    SelfSignedCert(const SelfSignedCert&) = delete;
    SelfSignedCert& operator=(const SelfSignedCert&) = delete;
    SelfSignedCert() = default;
};

// ---------------------------------------------------------------------------
// Response definition for the test server
// ---------------------------------------------------------------------------
struct HttpResponse {
    int statusCode = 200;
    std::string contentType = "text/plain";
    std::string body;
    std::map<std::string, std::string> extraHeaders;  // e.g. Location for redirect
    bool hangForever = false;   // simulate timeout by never responding
    unsigned delayMs = 0;       // delay before sending response
    // Omit Content-Length so the body is streamed until the connection closes
    // (chunked-style clients and servers that don't know the size up front).
    bool omitContentLength = false;
};

// ---------------------------------------------------------------------------
// HttpTestServer — ephemeral loopback HTTP(S) test server
// ---------------------------------------------------------------------------
class HttpTestServer {
public:
    HttpTestServer() = default;
    ~HttpTestServer() { stop(); }

    bool start(bool useSsl = false) {
        if (running_) return false;

        useSsl_ = useSsl;

        // Clients may abort mid-response; don't let that kill the test process.
        ::signal(SIGPIPE, SIG_IGN);

        // Create listening socket
        serverFd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        if (serverFd_ < 0) return false;

        int opt = 1;
        ::setsockopt(serverFd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

        struct sockaddr_in addr{};
        addr.sin_family = AF_INET;
        // htonl/ntohs are macros on macOS, so they cannot be qualified with ::
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;  // ephemeral

        if (::bind(serverFd_, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
            ::close(serverFd_);
            serverFd_ = -1;
            return false;
        }

        // Get assigned port
        socklen_t len = sizeof(addr);
        if (::getsockname(serverFd_, (struct sockaddr*)&addr, &len) < 0) {
            ::close(serverFd_);
            serverFd_ = -1;
            return false;
        }
        port_ = ntohs(addr.sin_port);

        if (::listen(serverFd_, 5) < 0) {
            ::close(serverFd_);
            serverFd_ = -1;
            return false;
        }

        // Initialize SSL if needed
        if (useSsl_) {
            ::SSL_load_error_strings();
            ::OpenSSL_add_ssl_algorithms();
            sslCtx_ = ::SSL_CTX_new(SSLv23_server_method());
            if (!sslCtx_) {
                ::close(serverFd_);
                serverFd_ = -1;
                return false;
            }

            // Create self-signed cert
            if (!selfSignedCert_.create()) {
                ::SSL_CTX_free(sslCtx_);
                sslCtx_ = nullptr;
                ::close(serverFd_);
                serverFd_ = -1;
                return false;
            }

            ::SSL_CTX_use_certificate(sslCtx_, selfSignedCert_.cert);
            ::SSL_CTX_use_PrivateKey(sslCtx_, selfSignedCert_.pkey);
        }

        running_ = true;
        thread_ = std::thread(&HttpTestServer::acceptLoop, this);
        return true;
    }

    void stop() {
        running_ = false;
        if (serverFd_ >= 0) {
            ::shutdown(serverFd_, SHUT_RDWR);
            ::close(serverFd_);
            serverFd_ = -1;
        }
        if (thread_.joinable()) {
            thread_.join();
        }
        if (sslCtx_) {
            ::SSL_CTX_free(sslCtx_);
            sslCtx_ = nullptr;
        }
    }

    int port() const { return port_; }
    std::string baseUrl() const {
        std::string scheme = useSsl_ ? "https" : "http";
        return scheme + "://127.0.0.1:" + std::to_string(port_);
    }

    // Set response for a specific path (exact match)
    void setResponse(const std::string& path, HttpResponse resp) {
        responses_[path] = std::move(resp);
    }

    // Answer every plain HTTP request from a function that gets the whole
    // request, body included. Set it before starting the server.
    void setHandler(std::function<HttpResponse(const std::string&)> handler) {
        handler_ = std::move(handler);
    }

    // Clear all responses
    void clearResponses() { responses_.clear(); }

    // Helper: set a redirect response
    void setRedirect(const std::string& path,
                     const std::string& location,
                     int statusCode = 302) {
        HttpResponse resp;
        resp.statusCode = statusCode;
        resp.body = "Moved\r\n";
        resp.extraHeaders["Location"] = location;
        setResponse(path, std::move(resp));
    }

    // Helper: set an error response
    void setError(const std::string& path, int statusCode,
                  const std::string& body = "") {
        HttpResponse resp;
        resp.statusCode = statusCode;
        resp.body = body.empty()
            ? ("Error " + std::to_string(statusCode) + "\r\n")
            : body;
        setResponse(path, std::move(resp));
    }

    // Helper: set a text content response
    void setContent(const std::string& path, const std::string& body,
                    const std::string& contentType = "text/plain") {
        HttpResponse resp;
        resp.statusCode = 200;
        resp.contentType = contentType;
        resp.body = body;
        setResponse(path, std::move(resp));
    }

    // Helper: set a response that hangs forever
    void setHang(const std::string& path) {
        HttpResponse resp;
        resp.hangForever = true;
        setResponse(path, std::move(resp));
    }

    // Helper: set a delayed response
    void setDelayed(const std::string& path, unsigned delayMs,
                    const std::string& body = "Delayed\r\n") {
        HttpResponse resp;
        resp.delayMs = delayMs;
        resp.body = body;
        setResponse(path, std::move(resp));
    }

private:
    void acceptLoop() {
        while (running_) {
            struct sockaddr_in clientAddr{};
            socklen_t clientLen = sizeof(clientAddr);
            int clientFd = ::accept(serverFd_,
                                    (struct sockaddr*)&clientAddr,
                                    &clientLen);
            if (clientFd < 0) {
                if (!running_) break;
                continue;
            }
            handleClient(clientFd);
        }
    }

    void handleClient(int clientFd) {
        if (useSsl_) {
            SSL* ssl = ::SSL_new(sslCtx_);
            if (!ssl) { ::close(clientFd); return; }
            ::SSL_set_fd(ssl, clientFd);

            int ret = ::SSL_accept(ssl);
            if (ret <= 0) {
                ::SSL_free(ssl);
                ::close(clientFd);
                return;
            }

            // Read request via SSL
            char buf[4096];
            int n = ::SSL_read(ssl, buf, sizeof(buf) - 1);
            if (n > 0) {
                buf[n] = '\0';
                std::string raw(buf);
                std::string path = extractPath(raw);
                auto resp = findResponse(path);
                sendSslResponse(ssl, resp);
            }
            ::SSL_shutdown(ssl);
            ::SSL_free(ssl);
            ::close(clientFd);
        } else if (handler_) {
            sendPlainResponse(clientFd, handler_(readWholeRequest(clientFd)));
            ::close(clientFd);
        } else {
            // Read request
            char buf[4096];
            int n = (int)::read(clientFd, buf, sizeof(buf) - 1);
            if (n > 0) {
                buf[n] = '\0';
                std::string raw(buf);
                std::string path = extractPath(raw);
                auto resp = findResponse(path);
                sendPlainResponse(clientFd, resp);
            }
            ::close(clientFd);
        }
    }

    static std::string readWholeRequest(int fd) {
        std::string request;
        char buf[4096];
        size_t expected = std::string::npos;
        while (request.size() < expected) {
            const ssize_t n = ::read(fd, buf, sizeof(buf));
            if (n <= 0) break;
            request.append(buf, static_cast<size_t>(n));
            const size_t headers = request.find("\r\n\r\n");
            if (headers == std::string::npos || expected != std::string::npos) continue;
            const size_t length = request.find("Content-Length: ");
            expected = headers + 4;
            if (length < headers) expected += std::stoul(request.substr(length + 16));
            if (request.find("Expect: 100-continue") < headers) {
                const std::string go = "HTTP/1.1 100 Continue\r\n\r\n";
                if (::write(fd, go.data(), go.size()) < 0) break;
            }
        }
        return request;
    }

    static std::string extractPath(const std::string& request) {
        // GET /path HTTP/1.1
        size_t start = request.find(' ');
        if (start == std::string::npos) return "/";
        size_t end = request.find(' ', start + 1);
        if (end == std::string::npos) return "/";
        std::string path = request.substr(start + 1, end - start - 1);

        // URL-decode basic
        std::string result;
        for (size_t i = 0; i < path.size(); ++i) {
            if (path[i] == '%' && i + 2 < path.size()) {
                char hex[3] = {path[i+1], path[i+2], '\0'};
                char* endp = nullptr;
                long val = std::strtol(hex, &endp, 16);
                if (endp == hex + 2) {
                    result += static_cast<char>(val);
                    i += 2;
                    continue;
                }
            }
            result += path[i];
        }
        return result;
    }

    HttpResponse findResponse(const std::string& path) {
        auto it = responses_.find(path);
        if (it != responses_.end()) return it->second;

        // Default response
        HttpResponse def;
        def.statusCode = 200;
        def.body = "OK\r\n";
        return def;
    }

    void sendPlainResponse(int fd, const HttpResponse& resp) {
        if (resp.hangForever) {
            // Just wait until the connection is closed from the other side
            char junk[64];
            while (::read(fd, junk, sizeof(junk)) > 0) {}
            return;
        }

        if (resp.delayMs > 0) {
            std::this_thread::sleep_for(
                std::chrono::milliseconds(resp.delayMs));
        }

        std::ostringstream oss;
        oss << "HTTP/1.1 " << resp.statusCode << " "
            << statusText(resp.statusCode) << "\r\n";
        oss << "Content-Type: " << resp.contentType << "\r\n";
        if (!resp.omitContentLength) {
            oss << "Content-Length: " << resp.body.size() << "\r\n";
        }
        oss << "Connection: close\r\n";
        for (const auto& [k, v] : resp.extraHeaders) {
            oss << k << ": " << v << "\r\n";
        }
        oss << "\r\n";
        oss << resp.body;

        std::string raw = oss.str();
        ::write(fd, raw.data(), raw.size());
    }

    void sendSslResponse(SSL* ssl, const HttpResponse& resp) {
        if (resp.hangForever) {
            char junk[64];
            while (::SSL_read(ssl, junk, sizeof(junk)) > 0) {}
            return;
        }

        if (resp.delayMs > 0) {
            std::this_thread::sleep_for(
                std::chrono::milliseconds(resp.delayMs));
        }

        std::ostringstream oss;
        oss << "HTTP/1.1 " << resp.statusCode << " "
            << statusText(resp.statusCode) << "\r\n";
        oss << "Content-Type: " << resp.contentType << "\r\n";
        if (!resp.omitContentLength) {
            oss << "Content-Length: " << resp.body.size() << "\r\n";
        }
        oss << "Connection: close\r\n";
        for (const auto& [k, v] : resp.extraHeaders) {
            oss << k << ": " << v << "\r\n";
        }
        oss << "\r\n";
        oss << resp.body;

        std::string raw = oss.str();
        ::SSL_write(ssl, raw.data(), (int)raw.size());
    }

    static const char* statusText(int code) {
        switch (code) {
            case 200: return "OK";
            case 301: return "Moved Permanently";
            case 302: return "Found";
            case 307: return "Temporary Redirect";
            case 404: return "Not Found";
            case 410: return "Gone";
            case 500: return "Internal Server Error";
            default: return "Unknown";
        }
    }

    std::atomic<bool> running_{false};
    int serverFd_{-1};
    int port_{0};
    bool useSsl_{false};
    std::thread thread_;

    SSL_CTX* sslCtx_{nullptr};
    SelfSignedCert selfSignedCert_;

    std::map<std::string, HttpResponse> responses_;
    std::function<HttpResponse(const std::string&)> handler_;
};

#endif  // VERDAD_TEST_HTTPSERVER_H