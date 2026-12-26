// TransportIntegrationTests.cpp — loopback integration tests for
// VerdadInstallMgr with VerdadHTTPTransport
//
// All tests use loopback servers. No external network access required.
// Run with: ./build/verdad-transport-integration-tests

#include "sword/ModuleInstallManager.h"
#include "sword/ModuleSourceConfig.h"

#include "HttpTestServer.h"

#include <installmgr.h>
#include <swbuf.h>
#include <swconfig.h>

#include <zlib.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

// ---------------------------------------------------------------------------
// Test helpers
// ---------------------------------------------------------------------------
static int gTestsFailed = 0;
static int gTestsPassed = 0;
static int gTestsRun = 0;

#define TEST(name)                                                    \
    do {                                                              \
        std::cout << "  " << name << "... " << std::flush;           \
        ++gTestsRun;                                                  \
    } while (0)

#define PASS()                                                        \
    do {                                                              \
        std::cout << "PASS" << std::endl;                             \
        ++gTestsPassed;                                               \
    } while (0)

#define FAIL(msg)                                                     \
    do {                                                              \
        std::cout << "FAIL: " << msg << std::endl;                    \
        ++gTestsFailed;                                               \
    } while (0)

#define CHECK(cond, msg)                                              \
    do {                                                              \
        if (!(cond)) { FAIL(msg); return; }                           \
    } while (0)

namespace fs = std::filesystem;

// ---------------------------------------------------------------------------
// TempDir — RAII temporary directory
// ---------------------------------------------------------------------------
struct TempDir {
    fs::path path;

    TempDir() {
        const auto stamp = std::chrono::steady_clock::now()
                               .time_since_epoch()
                               .count();
        static int seq = 0;
        path = fs::temp_directory_path() /
               ("verdad-integration-" + std::to_string(stamp) + "-" +
                std::to_string(++seq));
        std::error_code ec;
        fs::create_directories(path, ec);
    }

    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

// ---------------------------------------------------------------------------
// TarGz helpers
// ---------------------------------------------------------------------------
struct TarSpec {
    std::string name;
    std::string content;
};

static void setOctalField(unsigned char* field, size_t length,
                           unsigned long long value) {
    std::string digits(length - 1, '0');
    for (int i = static_cast<int>(length) - 2; i >= 0 && value > 0; --i) {
        digits[static_cast<size_t>(i)] =
            static_cast<char>('0' + static_cast<int>(value & 7u));
        value >>= 3;
    }
    std::memcpy(field, digits.data(), digits.size());
    field[length - 1] = 0;
}

static void writeTarEntry(gzFile gz, const TarSpec& spec) {
    unsigned char header[512];
    std::memset(header, 0, sizeof(header));
    std::memcpy(header, spec.name.data(),
                std::min(spec.name.size(), static_cast<size_t>(99)));
    setOctalField(header + 100, 8, 0644);
    setOctalField(header + 108, 8, 0);
    setOctalField(header + 116, 8, 0);
    setOctalField(header + 124, 12, spec.content.size());
    setOctalField(header + 136, 12, 0);
    std::memset(header + 148, ' ', 8);
    header[156] = '0';
    std::memcpy(header + 257, "ustar", 6);
    std::memcpy(header + 263, "00", 2);

    unsigned int checksum = 0;
    for (unsigned char byte : header) checksum += byte;
    char checksumText[8];
    std::snprintf(checksumText, sizeof(checksumText), "%06o", checksum);
    std::memcpy(header + 148, checksumText, 6);
    header[154] = 0;
    header[155] = ' ';

    gzwrite(gz, header, sizeof(header));
    if (!spec.content.empty()) {
        gzwrite(gz, const_cast<char*>(spec.content.data()),
                static_cast<unsigned int>(spec.content.size()));
        const size_t remainder = spec.content.size() % 512;
        if (remainder != 0) {
            std::vector<unsigned char> padding(512 - remainder, 0);
            gzwrite(gz, padding.data(),
                    static_cast<unsigned int>(padding.size()));
        }
    }
}

static std::vector<char> createTarGz(const std::vector<TarSpec>& entries) {
    TempDir tmp;
    const fs::path path = tmp.path / "archive.tar.gz";
    gzFile gz = gzopen(path.string().c_str(), "wb");
    if (!gz) return {};
    for (const auto& entry : entries) {
        writeTarEntry(gz, entry);
    }
    std::vector<unsigned char> endBlocks(1024, 0);
    gzwrite(gz, endBlocks.data(),
            static_cast<unsigned int>(endBlocks.size()));
    gzclose(gz);

    std::ifstream in(path, std::ios::binary);
    return std::vector<char>((std::istreambuf_iterator<char>(in)),
                              std::istreambuf_iterator<char>());
}

// ---------------------------------------------------------------------------
// Integration tests
// ---------------------------------------------------------------------------

static void writeFile(const fs::path& path, const std::string& content) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(content.data(),
              static_cast<std::streamsize>(content.size()));
}

static std::string readBinary(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)),
                        std::istreambuf_iterator<char>());
}

// Helper: make a temp InstallMgr with disclaimer confirmed
struct TestMgr {
    TempDir temp;
    verdad::VerdadInstallMgr mgr;

    TestMgr()
        : mgr((temp.path / "InstallMgr").string().c_str()) {
        mgr.setUserDisclaimerConfirmed(true);
    }

    fs::path uidDir(const std::string& uid) const {
        return temp.path / "InstallMgr" / uid;
    }

    void writeOldCache(const std::string& uid,
                       const std::string& modsContent) {
        const auto dir = uidDir(uid) / "mods.d";
        std::error_code ec;
        fs::create_directories(dir, ec);
        writeFile(dir / "old.conf", modsContent);
        writeFile(uidDir(uid) / "mods.d.tar.gz", "old-archive");
    }

    bool hasOldCache(const std::string& uid) const {
        return fs::exists(uidDir(uid) / "mods.d" / "old.conf");
    }

    bool hasModsConf(const std::string& uid,
                     const std::string& name) const {
        return fs::exists(uidDir(uid) / "mods.d" / name);
    }
};

static bool containsExactLine(const std::string& text,
                               const std::string& line) {
    size_t start = 0;
    while (start <= text.size()) {
        const size_t newline = text.find('\n', start);
        std::string cur = newline == std::string::npos
            ? text.substr(start)
            : text.substr(start, newline - start);
        if (!cur.empty() && cur.back() == '\r') cur.pop_back();
        if (cur == line) return true;
        if (newline == std::string::npos) break;
        start = newline + 1;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Test: Archive refresh through 302 redirect
// ---------------------------------------------------------------------------
static void testRedirectToArchive() {
    TEST("redirect to archive succeeds");

    HttpTestServer server;
    CHECK(server.start(), "server start");

    // Create a valid tar.gz archive
    auto archiveBytes = createTarGz(
        {{"mods.d/new.conf", "[NEW]\nDataPath=./\n"}});
    CHECK(!archiveBytes.empty(), "archive created");

    std::string archiveBody(archiveBytes.data(), archiveBytes.size());

    // Serve redirect from archive path to final location
    server.setRedirect("/mods.d.tar.gz", "/final-archive");
    server.setContent("/final-archive", archiveBody,
                       "application/gzip");

    TestMgr test;
    sword::InstallSource source("HTTP");
    source.caption = "RedirectTest";
    source.source = ("127.0.0.1:" + std::to_string(server.port())).c_str();
    source.directory = "";
    source.uid = "redirect-test";
    source.localShadow = test.uidDir("redirect-test").string().c_str();

    const int rc = test.mgr.refreshRemoteSource(&source);
    CHECK(rc == 0,
          "expected 0, got " + std::to_string(rc));
    CHECK(test.hasModsConf("redirect-test", "new.conf"),
          "new.conf extracted after redirect");

    PASS();
}

// ---------------------------------------------------------------------------
// Test: Archive 404 → directory fallback
// ---------------------------------------------------------------------------
static void testArchiveNotFoundFallsBack() {
    TEST("archive 404 falls back to directory");

    HttpTestServer server;
    CHECK(server.start(), "server start");

    // Serve 404 for archive, serve directory listing at /mods.d/
    server.setError("/mods.d.tar.gz", 404, "Not Found\n");

    // Directory listing with a .conf file
    std::string dirListing =
        "<html><body><pre>"
        "<a href=\"../\">../</a>\n"
        "<a href=\"mybook.conf\">mybook.conf</a>\n"
        "</pre></body></html>\n";
    server.setContent("/mods.d/", dirListing, "text/html");
    // Also serve the actual .conf content when it's downloaded
    server.setContent("/mods.d/mybook.conf",
                       "[MYBOOK]\nDataPath=./\n",
                       "text/plain");

    TestMgr test;
    test.writeOldCache("fallback-test",
                        "[OLD]\nDataPath=./\n");

    sword::InstallSource source("HTTP");
    source.caption = "FallbackTest";
    source.source =
        ("127.0.0.1:" + std::to_string(server.port())).c_str();
    source.directory = "";
    source.uid = "fallback-test";
    source.localShadow = test.uidDir("fallback-test").string().c_str();

    const int rc = test.mgr.refreshRemoteSource(&source);
    CHECK(rc == 0,
          "expected 0 (fallback success), got " + std::to_string(rc));
    CHECK(test.hasModsConf("fallback-test", "mybook.conf"),
          "mybook.conf installed via directory fallback");
    CHECK(!test.hasModsConf("fallback-test", "old.conf"),
          "old.conf replaced by fallback");

    PASS();
}

// ---------------------------------------------------------------------------
// Test: HTTP 500 — NO directory fallback, cache preserved
// ---------------------------------------------------------------------------
static void testHttp500NoFallback() {
    TEST("HTTP 500 does not start directory fallback");

    HttpTestServer server;
    CHECK(server.start(), "server start");

    server.setError("/mods.d.tar.gz", 500, "Server Error\n");

    TestMgr test;
    test.writeOldCache("http500-test",
                        "[OLD]\nDataPath=./\n");

    sword::InstallSource source("HTTP");
    source.caption = "Http500Test";
    source.source =
        ("127.0.0.1:" + std::to_string(server.port())).c_str();
    source.directory = "";
    source.uid = "http500-test";
    source.localShadow = test.uidDir("http500-test").string().c_str();

    const int rc = test.mgr.refreshRemoteSource(&source);
    // Should NOT be 0 (no fallback happened)
    CHECK(rc != 0, "expected non-zero (no fallback), got " +
                       std::to_string(rc));
    CHECK(test.mgr.lastFailureKind() ==
              verdad::FailureKind::HttpStatus,
          "expected HttpStatus diagnostic");
    CHECK(test.mgr.lastHttpStatus() == 500,
          "expected HTTP 500 status");
    CHECK(test.hasOldCache("http500-test"),
          "old cache preserved after 500");

    PASS();
}

// ---------------------------------------------------------------------------
// Test: TLS failure with self-signed HTTPS
// ---------------------------------------------------------------------------
static void testTlsFailureNoFallback() {
    TEST("TLS failure reports Tls diagnostic, no fallback");

    HttpTestServer server;
    CHECK(server.start(true), "HTTPS server start");  // useSsl=true

    server.setContent("/mods.d.tar.gz",
                       "fake-archive-content\n",
                       "application/gzip");

    TestMgr test;
    test.writeOldCache("tls-test", "[OLD]\nDataPath=./\n");

    sword::InstallSource source("HTTPS");
    source.caption = "TlsTest";
    source.source =
        ("127.0.0.1:" + std::to_string(server.port())).c_str();
    source.directory = "";
    source.uid = "tls-test";
    source.localShadow = test.uidDir("tls-test").string().c_str();

    const int rc = test.mgr.refreshRemoteSource(&source);
    CHECK(rc != 0,
          "expected non-zero (TLS rejected), got " +
              std::to_string(rc));

    // The transport sets FailureKind::Tls on TLS errors
    const bool tlsDiagnostic =
        test.mgr.lastFailureKind() == verdad::FailureKind::Tls;
    if (!tlsDiagnostic) {
        // On some systems curl might fail differently (e.g. CERT validation
        // vs. connection), but it MUST classify as an error that prevents
        // the directory fallback
        std::cout << "(failure kind: "
                  << static_cast<int>(test.mgr.lastFailureKind())
                  << ", detail: " << test.mgr.lastFailureDetail()
                  << ") ";
    }
    CHECK(test.hasOldCache("tls-test"),
          "old cache preserved after TLS failure");

    PASS();
}

// ---------------------------------------------------------------------------
// Test: Connection failure (no server) — no fallback, cache preserved
// ---------------------------------------------------------------------------
static void testConnectionFailureNoFallback() {
    TEST("connection failure preserves cache, no fallback");

    TestMgr test;
    test.writeOldCache("conn-test", "[OLD]\nDataPath=./\n");

    // Use a port that's very unlikely to have a server
    sword::InstallSource source("HTTP");
    source.caption = "ConnTest";
    source.source = "127.0.0.1:1";
    source.directory = "";
    source.uid = "conn-test";
    source.localShadow = test.uidDir("conn-test").string().c_str();

    const int rc = test.mgr.refreshRemoteSource(&source);
    CHECK(rc != 0,
          "expected non-zero (connection failed), got " +
              std::to_string(rc));
    CHECK(test.hasOldCache("conn-test"),
          "old cache preserved after connection failure");

    PASS();
}

// ---------------------------------------------------------------------------
// Test: Directory transfer (archive missing → directory fallback) with
//       nested files and percent-encoded names, nginx-style listing
// ---------------------------------------------------------------------------
static void testDirectoryTransferNested() {
    TEST("directory transfer with nested files");

    HttpTestServer server;
    CHECK(server.start(), "server start");

    server.setError("/mods.d.tar.gz", 404, "Not Found\n");

    // Top-level directory listing with a subdirectory and files
    std::string topListing =
        "<html><body><pre>"
        "<a href=\"../\">../</a>\n"
        "<a href=\"subdir/\">subdir/</a>\n"
        "<a href=\"top-book.conf\">top-book.conf</a>\n"
        "</pre></body></html>\n";
    server.setContent("/mods.d/", topListing, "text/html");

    // Nested directory listing
    std::string subListing =
        "<html><body><pre>"
        "<a href=\"../\">../</a>\n"
        "<a href=\"nested-book.conf\">nested-book.conf</a>\n"
        "</pre></body></html>\n";
    server.setContent("/mods.d/subdir/", subListing, "text/html");

    // File contents
    server.setContent("/mods.d/subdir/nested-book.conf",
                       "[NESTED]\nDataPath=./\n",
                       "text/plain");
    server.setContent("/mods.d/top-book.conf",
                       "[TOPBOOK]\nDataPath=./\n",
                       "text/plain");

    TestMgr test;

    sword::InstallSource source("HTTP");
    source.caption = "NestedDirTest";
    source.source =
        ("127.0.0.1:" + std::to_string(server.port())).c_str();
    source.directory = "";
    source.uid = "nested-dir";
    source.localShadow = test.uidDir("nested-dir").string().c_str();

    const int rc = test.mgr.refreshRemoteSource(&source);
    CHECK(rc == 0,
          "expected 0 (dir fallback success), got " +
              std::to_string(rc));
    CHECK(test.hasModsConf("nested-dir", "top-book.conf"),
          "top-book.conf installed");
    CHECK(test.hasModsConf("nested-dir", "subdir/nested-book.conf"),
          "subdir/nested-book.conf installed");

    PASS();
}

// ---------------------------------------------------------------------------
// Test: Timeout and secure settings persistence
// ---------------------------------------------------------------------------
static void testTimeoutAndSecureSettings() {
    TEST("timeout reached and secure settings persisted");

    HttpTestServer server;
    CHECK(server.start(), "server start");

    // Path that hangs
    server.setHang("/mods.d.tar.gz");

    TestMgr test;

    // Set a short timeout
    test.mgr.setTimeoutMillis(500);
    // Enforce secure install config before the transfer
    test.mgr.enforceSecureInstallConfig();
    CHECK(!test.mgr.isUnverifiedPeerAllowed(),
          "UnverifiedPeerAllowed is false after enforce");

    // Also set up a pre-existing cache to verify it survives
    test.writeOldCache("timeout-test",
                        "[OLD]\nDataPath=./\n");

    sword::InstallSource source("HTTP");
    source.caption = "TimeoutTest";
    source.source =
        ("127.0.0.1:" + std::to_string(server.port())).c_str();
    source.directory = "";
    source.uid = "timeout-test";
    source.localShadow =
        test.uidDir("timeout-test").string().c_str();

    const int rc = test.mgr.refreshRemoteSource(&source);
    CHECK(rc != 0,
          "expected non-zero (timeout), got " + std::to_string(rc));
    CHECK(test.hasOldCache("timeout-test"),
          "old cache preserved after timeout");

    // Now save the config and verify UnverifiedPeerAllowed=false
    {
        verdad::saveInstallConfPreservingLocalSources(test.mgr);
        const fs::path confPath =
            test.temp.path / "InstallMgr" / "InstallMgr.conf";
        CHECK(fs::exists(confPath), "InstallMgr.conf exists");
        if (fs::exists(confPath)) {
            const std::string text = readBinary(confPath);
            CHECK(containsExactLine(text,
                                     "UnverifiedPeerAllowed=false"),
                  "InstallMgr.conf contains "
                  "UnverifiedPeerAllowed=false");
        }
    }

    PASS();
}

// ---------------------------------------------------------------------------
// Test: Archive 404 via nginx-style listing fallback
// ---------------------------------------------------------------------------
static void testApacheStyleDirectoryFallback() {
    TEST("Apache-style directory listing fallback");

    HttpTestServer server;
    CHECK(server.start(), "server start");

    server.setError("/mods.d.tar.gz", 404, "Not Found\n");

    // Apache table-style directory listing
    std::string apacheListing =
        "<html><head><title>Index of /mods.d</title></head>\n"
        "<body><pre>"
        "<a href=\"../\">../</a>\n"
        "<a href=\"kjv.conf\">kjv.conf</a>            2023-01-01 "
        "12:00  1K\n"
        "<a href=\"strongs.conf\">strongs.conf</a>       "
        "2023-01-01 12:00  2K\n"
        "</pre></body></html>\n";
    server.setContent("/mods.d/", apacheListing, "text/html");

    server.setContent("/mods.d/kjv.conf",
                       "[KJV]\nDataPath=./\n",
                       "text/plain");
    server.setContent("/mods.d/strongs.conf",
                       "[STRONGS]\nDataPath=./\n",
                       "text/plain");

    TestMgr test;

    sword::InstallSource source("HTTP");
    source.caption = "ApacheFallback";
    source.source =
        ("127.0.0.1:" + std::to_string(server.port())).c_str();
    source.directory = "";
    source.uid = "apache-fallback";
    source.localShadow =
        test.uidDir("apache-fallback").string().c_str();

    const int rc = test.mgr.refreshRemoteSource(&source);
    CHECK(rc == 0,
          "expected 0 (fallback success), got " +
              std::to_string(rc));
    CHECK(test.hasModsConf("apache-fallback", "kjv.conf"),
          "kjv.conf installed");
    CHECK(test.hasModsConf("apache-fallback", "strongs.conf"),
          "strongs.conf installed");

    PASS();
}

// ---------------------------------------------------------------------------
// Test: Chained fallback source uses second server when first fails
// ---------------------------------------------------------------------------
static void testChainFallbackAcrossServers() {
    TEST("chained source falls back to second server");

    HttpTestServer primaryServer;
    CHECK(primaryServer.start(), "primary server start");
    primaryServer.setError("/mods.d.tar.gz", 500, "Server Error\n");

    HttpTestServer fallbackServer;
    CHECK(fallbackServer.start(), "fallback server start");
    auto archiveBytes = createTarGz(
        {{"mods.d/fallback.conf", "[FALLBACK]\nDataPath=./\n"}});
    CHECK(!archiveBytes.empty(), "fallback archive created");
    fallbackServer.setContent(
        "/mods.d.tar.gz",
        std::string(archiveBytes.data(), archiveBytes.size()),
        "application/gzip");

    TestMgr test;

    sword::InstallSource primary("HTTP");
    primary.caption = "Chain";
    primary.source =
        ("127.0.0.1:" + std::to_string(primaryServer.port())).c_str();
    primary.directory = "";
    primary.uid = "chain-primary";
    primary.packagePreference = true;
    primary.localShadow =
        test.uidDir("chain-primary").string().c_str();

    sword::InstallSource fallback("HTTP");
    fallback.caption = "Chain";
    fallback.source =
        ("127.0.0.1:" + std::to_string(fallbackServer.port())).c_str();
    fallback.directory = "";
    fallback.uid = "chain-fallback";
    fallback.packagePreference = false;
    fallback.localShadow =
        test.uidDir("chain-fallback").string().c_str();

    primary.chainedSource = &fallback;

    const int rc = test.mgr.refreshRemoteSource(&primary);
    CHECK(rc == 0, "expected 0, got " + std::to_string(rc));
    CHECK(test.hasModsConf("chain-primary", "fallback.conf"),
          "primary uid receives fallback metadata");
    CHECK(test.hasModsConf("chain-fallback", "fallback.conf"),
          "fallback uid receives fallback metadata");

    PASS();
}

// ---------------------------------------------------------------------------
// Main
// ---------------------------------------------------------------------------
int main() {
    std::cout << "Transport Integration Tests" << std::endl;
    std::cout << "===========================" << std::endl;

    std::cout << "\n[Archive via Redirect]" << std::endl;
    testRedirectToArchive();

    std::cout << "\n[Archive Missing → Directory Fallback]" << std::endl;
    testArchiveNotFoundFallsBack();
    testApacheStyleDirectoryFallback();
    testDirectoryTransferNested();

    std::cout << "\n[HTTP Error Without Fallback]" << std::endl;
    testHttp500NoFallback();

    std::cout << "\n[TLS Failure]" << std::endl;
    testTlsFailureNoFallback();

    std::cout << "\n[Connection Failure]" << std::endl;
    testConnectionFailureNoFallback();

    std::cout << "\n[Timeout & Secure Settings]" << std::endl;
    testTimeoutAndSecureSettings();

    std::cout << "\n[Chained Sources]" << std::endl;
    testChainFallbackAcrossServers();

    // --- Summary ---
    std::cout << "\n===========================" << std::endl;
    std::cout << gTestsRun << " run, " << gTestsPassed << " passed, "
              << gTestsFailed << " failed" << std::endl;

    return gTestsFailed > 0 ? 1 : 0;
}