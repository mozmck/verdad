#include "sword/ModuleInstallManager.h"
#include "sword/ModuleSourceConfig.h"

#include <swbuf.h>
#include <swconfig.h>
#include <swmgr.h>

#include <zlib.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <string>
#include <vector>

namespace {

int failures = 0;

void require(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        ++failures;
    }
}

bool contains(const std::string& text, const std::string& needle) {
    return text.find(needle) != std::string::npos;
}

bool containsExactLine(const std::string& text, const std::string& line) {
    size_t start = 0;
    while (start <= text.size()) {
        const size_t newline = text.find('\n', start);
        std::string current = newline == std::string::npos
            ? text.substr(start)
            : text.substr(start, newline - start);
        if (!current.empty() && current.back() == '\r') current.pop_back();
        if (current == line) return true;
        if (newline == std::string::npos) break;
        start = newline + 1;
    }
    return false;
}

bool containsCaseInsensitive(const std::string& text, const std::string& needle) {
    std::string lowerText = text;
    std::string lowerNeedle = needle;
    std::transform(lowerText.begin(), lowerText.end(), lowerText.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    std::transform(lowerNeedle.begin(), lowerNeedle.end(), lowerNeedle.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return lowerText.find(lowerNeedle) != std::string::npos;
}

struct TempDir {
    std::filesystem::path path;

    explicit TempDir(const std::string& label) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        static int sequence = 0;
        path = std::filesystem::temp_directory_path() /
               ("verdad-mm-" + label + "-" + std::to_string(stamp) + "-" +
                std::to_string(++sequence));
        std::error_code ec;
        std::filesystem::create_directories(path, ec);
    }

    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

void writeFile(const std::filesystem::path& path, const std::string& content) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
}

std::string readBinary(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)),
                       std::istreambuf_iterator<char>());
}

const char* kMasterRepoFixture =
    "[Repos]\n"
    "# Live-style CrossWire master repository list fixture\r\n"
    "\n"
    "garbage line without equals\n"
    "20220529224400=HTTPSPackagePreference=CrossWire|crosswire.org|/ftpmirror/pub/sword/raw|||20220529224400\n"
    "20081216195754=FTPSource=CrossWire|ftp.crosswire.org|/pub/sword/raw|||20081216195754\n"
    "20260902022400=HTTPSPackagePreference=CrossWire Beta|betamirror.crosswire.org|/pub/sword/beta/raw|||20260902022400\n"
    "20081216195757=FTPSource=CrossWire Beta|ftp.crosswire.org|/pub/sword/beta/raw|||20081216195757\n"
    "20260902022410=HTTPSPackagePreference=Bible.org|bible.org|/sword|||20260902022410\n"
    "20081216195760=FTPSource=Bible.org|ftp.bible.org|/sword|||20081216195760\n"
    "20260902022420=HTTPSPackagePreference=Attic|attic.example.org|/pub/sword/raw|||20260902022420\n"
    "20081216195763=FTPSource=Attic|ftp.example.org|/pub/sword/raw|||20081216195763\n"
    "20260902022430=HTTPSPackagePreference=Wycliffe|wycliffe.example.org|/pub/sword/raw|||20260902022430\n"
    "20081216195766=FTPSource=Wycliffe|ftp.wycliffe.example.org|/pub/sword/raw|||20081216195766\n"
    "20260902022440=HTTPSPackagePreference=eBible.org|ebible.org|/sword|||20260902022440\n"
    "20081216195769=FTPSource=eBible.org|ftp.ebible.org|/sword|||20081216195769\n"
    "20260902022450=HTTPSPackagePreference=DBG|dbg.example.org|/pub/sword/raw|||20260902022450\n"
    "20081216195772=FTPSource=DBG|ftp.dbg.example.org|/pub/sword/raw|||20081216195772\n"
    "20260902022460=HTTPSPackagePreference=Lockman|lockman.example.org|/pub/sword/raw|||20260902022460\n"
    "20081216195775=FTPSource=Lockman|ftp.lockman.example.org|/pub/sword/raw|||20081216195775\n"
    "20260902040300=HTTPPackagePreference=Xiphos|ftp.xiphos.org|/pub/xiphos|||20260902040300\r\n"
    "20100101000000=FTPSource=Xiphos|ftp.xiphos.org|/pub/xiphos|||20100101000000\n"
    "20090101000000=FTPSource=IBT|ftp.ibt.org.ru|/pub/modsword/raw|||20090101000000\n"
    "20200101000000=FTPSource=STEP Bible|ftp.stepbible.org|/pub/sword|||20200101000000\n"
    "20240101000000=HTTPSSource=HTTPS Test|https.example.org|/pub/sword|||20240101000000\n"
    "20240102000000=HTTPSource=HTTP Test|http.example.org|/pub/sword|||20240102000000\n"
    "20240103000000=UnknownSource=Mystery|mystery.example.org|/pub/sword\n"
    "20240104000000=FTPSource=Broken||/pub/sword\n"
    "20240105000000=FTPSource=MissingFields\n"
    "20150101000000=REMOVE\n"
    "20150101000001=REMOVE\n";

const verdad::MasterRepoEntry* findByUid(
    const std::vector<verdad::MasterRepoEntry>& entries,
    const std::string& uid) {
    for (const auto& entry : entries) {
        if (entry.uid == uid) return &entry;
    }
    return nullptr;
}

size_t countUniqueNonRemoveCaptions(
    const std::vector<verdad::MasterRepoEntry>& entries) {
    std::set<std::string> captions;
    for (const auto& entry : entries) {
        if (!entry.remove) captions.insert(entry.caption);
    }
    return captions.size();
}

void testParseMasterRepoList() {
    const auto entries = verdad::parseMasterRepoList(kMasterRepoFixture);

    const auto allowedTypes =
        std::set<std::string>{"FTP", "HTTP", "HTTPS", "SFTP"};
    for (const auto& entry : entries) {
        if (entry.remove) continue;
        require(!entry.type.empty(), "parsed entry has a type");
        require(allowedTypes.count(entry.type) == 1,
                "parsed entry type is known: " + entry.type);
        require(!entry.caption.empty(), "non-remove entry has a caption");
        require(!entry.source.empty(), "non-remove entry has a source");
    }

    const auto* crosswire = findByUid(entries, "20220529224400");
    require(crosswire != nullptr, "CrossWire HTTPS preference parsed");
    if (crosswire) {
        require(crosswire->type == "HTTPS", "CrossWire preference type is HTTPS");
        require(crosswire->explicitPreference,
                "HTTPSPackagePreference sets explicitPreference");
        require(crosswire->caption == "CrossWire", "CrossWire caption parsed");
        require(crosswire->source == "crosswire.org", "CrossWire source parsed");
        require(crosswire->directory == "/ftpmirror/pub/sword/raw",
                "CrossWire directory parsed");
        require(crosswire->uid == "20220529224400", "CrossWire uid from key");
    }

    const auto* xiphos = findByUid(entries, "20260902040300");
    require(xiphos != nullptr, "Xiphos HTTP preference parsed");
    if (xiphos) {
        require(xiphos->type == "HTTP", "HTTPPackagePreference maps to HTTP");
        require(xiphos->explicitPreference,
                "HTTPPackagePreference sets explicitPreference");
        require(xiphos->caption == "Xiphos", "Xiphos caption parsed");
        require(xiphos->source == "ftp.xiphos.org", "Xiphos source parsed");
        require(xiphos->directory == "/pub/xiphos", "Xiphos directory parsed");
    }

    const auto* ftpPref = findByUid(entries, "20081216195754");
    require(ftpPref != nullptr, "CrossWire FTPSource parsed");
    if (ftpPref) {
        require(ftpPref->type == "FTP", "FTPSource maps to FTP");
        require(!ftpPref->explicitPreference,
                "FTPSource is not an explicit preference");
    }

    const auto* httpsSource = findByUid(entries, "20240101000000");
    require(httpsSource != nullptr, "HTTPSSource parsed");
    if (httpsSource) {
        require(httpsSource->type == "HTTPS", "HTTPSSource maps to HTTPS");
        require(!httpsSource->explicitPreference,
                "HTTPSSource is not an explicit preference");
    }

    const auto* httpSource = findByUid(entries, "20240102000000");
    require(httpSource != nullptr, "HTTPSource parsed");
    if (httpSource) {
        require(httpSource->type == "HTTP", "HTTPSource maps to HTTP");
        require(!httpSource->explicitPreference,
                "HTTPSource is not an explicit preference");
    }

    int removeCount = 0;
    for (const auto& entry : entries) {
        if (entry.remove) ++removeCount;
    }
    require(removeCount == 2, "both REMOVE rows parsed as remove");
    const auto* removeOne = findByUid(entries, "20150101000000");
    require(removeOne != nullptr && removeOne->remove,
            "REMOVE row sets remove flag");

    require(findByUid(entries, "20240103000000") == nullptr,
            "unknown token skipped");
    require(findByUid(entries, "20240104000000") == nullptr,
            "entry with empty source skipped");
    require(findByUid(entries, "20240105000000") == nullptr,
            "entry without fields skipped");
    bool mysteryPresent = false;
    for (const auto& entry : entries) {
        if (contains(entry.source, "mystery.example.org")) mysteryPresent = true;
    }
    require(!mysteryPresent, "unknown token never produces an entry");
}

void testSelectPreferredMasterEntries() {
    const auto parsed = verdad::parseMasterRepoList(kMasterRepoFixture);
    const auto selected = verdad::selectPreferredMasterEntries(parsed);

    std::set<std::string> seenCaptions;
    size_t nonRemoveCount = 0;
    size_t removeCount = 0;
    for (const auto& entry : selected) {
        if (entry.remove) {
            ++removeCount;
            continue;
        }
        ++nonRemoveCount;
        require(seenCaptions.insert(entry.caption).second,
                "one selected entry per caption: " + entry.caption);
    }
    require(nonRemoveCount == countUniqueNonRemoveCaptions(parsed),
            "selected non-remove entries match unique captions");
    require(removeCount == 2, "selected keeps both REMOVE rows");
    require(findByUid(selected, "20150101000000") != nullptr,
            "selected keeps first REMOVE uid");
    require(findByUid(selected, "20150101000001") != nullptr,
            "selected keeps second REMOVE uid");

    const auto* crosswire = findByUid(selected, "20220529224400");
    require(crosswire != nullptr,
            "CrossWire preference wins over paired FTPSource");
    require(findByUid(selected, "20081216195754") == nullptr,
            "CrossWire old FTPSource entry dropped");

    const auto* beta = findByUid(selected, "20260902022400");
    require(beta != nullptr, "CrossWire Beta preference wins");
    require(findByUid(selected, "20081216195757") == nullptr,
            "CrossWire Beta old FTPSource entry dropped");

    const auto* xiphos = findByUid(selected, "20260902040300");
    require(xiphos != nullptr, "Xiphos preference wins");
    if (xiphos) {
        require(xiphos->type == "HTTP", "Xiphos selected type is HTTP");
    }
    require(findByUid(selected, "20100101000000") == nullptr,
            "Xiphos old FTPSource entry dropped");

    const auto* ebible = findByUid(selected, "20260902022440");
    require(ebible != nullptr && ebible->type == "HTTPS",
            "eBible.org selects HTTPS preference");
    require(findByUid(selected, "20081216195769") == nullptr,
            "eBible.org old FTPSource entry dropped");
}

void testPreferSecureTransport() {
    {
        verdad::MasterRepoEntry entry;
        entry.type = "FTP";
        entry.source = "ftp.crosswire.org";
        entry.directory = "/pub/sword/raw";
        verdad::preferSecureTransport(entry);
        require(entry.type == "HTTPS", "CrossWire rewritten to HTTPS");
        require(entry.source == "crosswire.org",
                "CrossWire host rewritten to crosswire.org");
        require(entry.directory == "/ftpmirror/pub/sword/raw",
                "CrossWire directory rewritten to ftpmirror path");
    }
    {
        verdad::MasterRepoEntry entry;
        entry.type = "FTP";
        entry.source = "ftp.ebible.org";
        entry.directory = "/sword";
        verdad::preferSecureTransport(entry);
        require(entry.type == "HTTPS", "eBible rewritten to HTTPS");
        require(entry.source == "ebible.org", "eBible host rewritten");
        require(entry.directory == "/sword", "eBible directory preserved");
    }
    {
        verdad::MasterRepoEntry entry;
        entry.type = "FTP";
        entry.source = "ftp.xiphos.org";
        entry.directory = "/pub/xiphos";
        verdad::preferSecureTransport(entry);
        require(entry.type == "HTTP", "Xiphos rewritten to HTTP");
        require(entry.source == "ftp.xiphos.org", "Xiphos host preserved");
        require(entry.directory == "/pub/xiphos", "Xiphos directory preserved");
    }
    {
        verdad::MasterRepoEntry entry;
        entry.type = "FTP";
        entry.source = "ftp.ibt.org.ru";
        entry.directory = "/pub/modsword/raw";
        verdad::preferSecureTransport(entry);
        require(entry.type == "FTP" && entry.source == "ftp.ibt.org.ru" &&
                    entry.directory == "/pub/modsword/raw",
                "IBT stays FTP");
    }
    {
        verdad::MasterRepoEntry entry;
        entry.type = "FTP";
        entry.source = "ftp.stepbible.org";
        entry.directory = "/pub/sword";
        verdad::preferSecureTransport(entry);
        require(entry.type == "FTP" && entry.source == "ftp.stepbible.org" &&
                    entry.directory == "/pub/sword",
                "STEP Bible stays FTP");
    }
    {
        verdad::MasterRepoEntry entry;
        entry.type = "HTTPS";
        entry.source = "crosswire.org";
        entry.directory = "/ftpmirror/pub/sword/raw";
        verdad::preferSecureTransport(entry);
        require(entry.type == "HTTPS" && entry.source == "crosswire.org" &&
                    entry.directory == "/ftpmirror/pub/sword/raw",
                "existing HTTPS entry unchanged");
    }
}

void testSourceMetadataLooksUsable() {
    {
        TempDir temp("usable-globals-only");
        writeFile(temp.path / "mods.d" / "globals.conf", "[Globals]\n");
        std::string reason;
        require(!verdad::sourceMetadataLooksUsable(temp.path.string(), nullptr,
                                                   &reason),
                "only globals.conf is not usable");
        require(!reason.empty(), "failure reason populated for globals only");
    }
    {
        TempDir temp("usable-kjv");
        writeFile(temp.path / "mods.d" / "kjv.conf", "[KJV]\nDataPath=./\n");
        size_t count = 0;
        std::string reason;
        require(verdad::sourceMetadataLooksUsable(temp.path.string(), &count,
                                                  &reason),
                "non-empty module conf is usable");
        require(count == 1, "usable metadata reports one conf");
    }
    {
        TempDir temp("usable-empty-kjv");
        writeFile(temp.path / "mods.d" / "kjv.conf", "");
        require(!verdad::sourceMetadataLooksUsable(temp.path.string()),
                "zero-byte conf only is not usable");
    }
    {
        TempDir temp("usable-missing");
        require(!verdad::sourceMetadataLooksUsable(
                    (temp.path / "missing-dir").string()),
                "missing source directory is not usable");
    }
}

struct TarSpec {
    std::string name;
    std::string content;
    char type = '0';
};

void setOctalField(unsigned char* field, size_t length, unsigned long long value) {
    std::string digits(length - 1, '0');
    for (int i = static_cast<int>(length) - 2; i >= 0 && value > 0; --i) {
        digits[static_cast<size_t>(i)] =
            static_cast<char>('0' + static_cast<int>(value & 7u));
        value >>= 3;
    }
    std::memcpy(field, digits.data(), digits.size());
    field[length - 1] = 0;
}

void writeTarEntry(gzFile gz, const TarSpec& spec) {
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
    header[156] = static_cast<unsigned char>(spec.type);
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
        gzwrite(gz, spec.content.data(),
                static_cast<unsigned int>(spec.content.size()));
        const size_t remainder = spec.content.size() % 512;
        if (remainder != 0) {
            std::vector<unsigned char> padding(512 - remainder, 0);
            gzwrite(gz, padding.data(),
                    static_cast<unsigned int>(padding.size()));
        }
    }
}

void writeTarGz(const std::filesystem::path& path,
                const std::vector<TarSpec>& entries) {
    gzFile gz = gzopen(path.string().c_str(), "wb");
    require(gz != nullptr, "gzopen for fixture: " + path.string());
    if (!gz) return;
    for (const auto& entry : entries) {
        writeTarEntry(gz, entry);
    }
    std::vector<unsigned char> endBlocks(1024, 0);
    gzwrite(gz, endBlocks.data(), static_cast<unsigned int>(endBlocks.size()));
    gzclose(gz);
}

void testValidateMetadataArchive() {
    {
        TempDir temp("archive-valid");
        const auto archive = temp.path / "mods.d.tar.gz";
        writeTarGz(archive,
                   {{"mods.d/globals.conf", "[Globals]\n"},
                    {"mods.d/kjv.conf", "[KJV]\nDataPath=./\n"}});
        size_t expectedConfCount = 0;
        std::string reason;
        require(verdad::validateMetadataArchive(archive.string(),
                                                &expectedConfCount, &reason),
                "valid archive accepted: " + reason);
        require(expectedConfCount == 1,
                "valid archive reports expected non-global conf count");
    }
    {
        TempDir temp("archive-empty");
        const auto archive = temp.path / "empty.tar.gz";
        writeFile(archive, "");
        std::string reason;
        require(!verdad::validateMetadataArchive(archive.string(), nullptr,
                                                 &reason),
                "empty archive rejected");
        require(!reason.empty(), "empty archive reason populated");
    }
    {
        TempDir temp("archive-plain");
        const auto archive = temp.path / "plain.tar.gz";
        writeFile(archive, "this is not gzip data");
        std::string reason;
        require(!verdad::validateMetadataArchive(archive.string(), nullptr,
                                                 &reason),
                "plain text archive rejected");
    }
    {
        TempDir temp("archive-truncated");
        const auto full = temp.path / "full.tar.gz";
        writeTarGz(full,
                   {{"mods.d/globals.conf", "[Globals]\n"},
                    {"mods.d/kjv.conf", "[KJV]\nDataPath=./\n"}});
        const std::string bytes = readBinary(full);
        require(bytes.size() > 4, "valid fixture has bytes to truncate");
        const auto truncated = temp.path / "truncated.tar.gz";
        writeFile(truncated, bytes.substr(0, bytes.size() / 2));
        std::string reason;
        require(!verdad::validateMetadataArchive(truncated.string(), nullptr,
                                                 &reason),
                "truncated gzip archive rejected");
    }
    {
        TempDir temp("archive-dotdot");
        const auto archive = temp.path / "dotdot.tar.gz";
        writeTarGz(archive, {{"../escape.conf", "[Bad]\n"}});
        std::string reason;
        require(!verdad::validateMetadataArchive(archive.string(), nullptr,
                                                 &reason),
                "tar entry with .. rejected");
    }
    {
        TempDir temp("archive-absolute");
        const auto archive = temp.path / "absolute.tar.gz";
        writeTarGz(archive, {{"/tmp/escape.conf", "[Bad]\n"}});
        std::string reason;
        require(!verdad::validateMetadataArchive(archive.string(), nullptr,
                                                 &reason),
                "tar entry with absolute path rejected");
    }
    {
        TempDir temp("archive-nested-dotdot");
        const auto archive = temp.path / "nested-dotdot.tar.gz";
        writeTarGz(archive, {{"mods.d/../escape.conf", "[Bad]\n"}});
        std::string reason;
        require(!verdad::validateMetadataArchive(archive.string(), nullptr,
                                                 &reason),
                "nested tar entry traversal rejected");
    }
    {
        TempDir temp("archive-nested-conf");
        const auto archive = temp.path / "nested-conf.tar.gz";
        writeTarGz(archive, {{"mods.d/sub/kjv.conf", "[KJV]\n"}});
        size_t expectedConfCount = 99;
        std::string reason;
        require(!verdad::validateMetadataArchive(archive.string(),
                                                 &expectedConfCount, &reason),
                "archive with only a nested mods.d/sub/*.conf rejected");
        require(expectedConfCount == 0,
                "nested-conf archive reports zero expected confs");
        require(!reason.empty(), "nested-conf rejection reason populated");
    }
    {
        TempDir temp("archive-globals-only");
        const auto archive = temp.path / "globals-only.tar.gz";
        writeTarGz(archive, {{"mods.d/globals.conf", "[Globals]\n"}});
        size_t expectedConfCount = 99;
        std::string reason;
        require(!verdad::validateMetadataArchive(archive.string(),
                                                 &expectedConfCount, &reason),
                "archive with only globals.conf rejected");
        require(expectedConfCount == 0,
                "globals-only archive reports zero expected confs");
    }
}

void testTransferErrorHelpers() {
    const std::string failed = verdad::transferErrorSummary(-1);
    require(contains(failed, "download failed"),
            "transferErrorSummary(-1) mentions download failed");

    const std::string failedFtp = verdad::transferErrorSummary(-1, "FTP");
    require(containsCaseInsensitive(failedFtp, "ftp") &&
                failedFtp != failed,
            "transferErrorSummary(-1, FTP) adds FTP hint");

    const std::string failedHttps = verdad::transferErrorSummary(-1, "HTTPS");
    require(!containsCaseInsensitive(failedHttps, "ftp"),
            "transferErrorSummary(-1, HTTPS) has no FTP hint");

    require(containsCaseInsensitive(verdad::transferErrorSummary(-2), "timeout"),
            "transferErrorSummary(-2) mentions timeout");
    require(contains(verdad::transferErrorSummary(-3), "cancelled"),
            "transferErrorSummary(-3) says cancelled");

    const std::string invalid =
        verdad::transferErrorSummary(verdad::kTransferErrorInvalidMetadata,
                                     "FTP");
    require(containsCaseInsensitive(invalid, "invalid") &&
                containsCaseInsensitive(invalid, "metadata"),
            "invalid metadata summary mentions invalid metadata");
    require(!containsCaseInsensitive(invalid, "ftp"),
            "invalid metadata summary has no FTP hint");

    require(verdad::kTransferErrorInvalidMetadata == -6,
            "kTransferErrorInvalidMetadata is -6");
    require(verdad::transferErrorBrief(verdad::kTransferErrorInvalidMetadata) ==
                "invalid source metadata",
            "transferErrorBrief for invalid metadata");
    require(verdad::transferErrorBrief(-1) == "download failed",
            "transferErrorBrief(-1)");
    require(verdad::transferErrorBrief(-2) == "timeout",
            "transferErrorBrief(-2)");
    require(verdad::transferErrorBrief(-3) == "cancelled",
            "transferErrorBrief(-3)");
    require(verdad::transferErrorBrief(-7) == "error -7",
            "transferErrorBrief default");
}

class TestInstallMgr : public verdad::VerdadInstallMgr {
public:
    using verdad::VerdadInstallMgr::VerdadInstallMgr;

    int remoteCopy(sword::InstallSource* is,
                   const char* src,
                   const char* dest,
                   bool dirTransfer = false,
                   const char* suffix = "") override {
        (void)is;
        (void)suffix;
        lastSrc = src ? std::string(src) : std::string();
        lastDest = dest ? std::string(dest) : std::string();
        lastDirTransfer = dirTransfer;
        ++copyCalls;
        int rc = nextRc;
        if (dirTransfer && useDirectoryFallbackRc) {
            rc = directoryFallbackRc;
        }
        if (dirTransfer && writeDirectoryPayload && dest) {
            writeFile(std::filesystem::path(dest) / directoryFileName,
                      directoryFileContent);
        } else if (writePayload && dest) {
            writeFile(std::filesystem::path(dest), payload);
        }
        return rc;
    }

    std::string privateUidDir(const char* uid) const {
        return (privatePath ? std::string(privatePath) : std::string()) +
               "/" + uid;
    }

    int nextRc = 0;
    bool useDirectoryFallbackRc = false;
    int directoryFallbackRc = 0;
    bool writePayload = false;
    bool writeDirectoryPayload = false;
    std::string directoryFileName;
    std::string directoryFileContent;
    std::string payload;
    std::string lastSrc;
    std::string lastDest;
    bool lastDirTransfer = false;
    int copyCalls = 0;
};

void testRefreshRestoresCacheOnFailure() {
    TempDir temp("refresh-restore");
    const std::string installPath = (temp.path / "InstallMgr").string();
    const std::string uidDir = (temp.path / "InstallMgr" / "uid").string();
    writeFile(std::filesystem::path(uidDir) / "mods.d" / "old.conf",
              "[OLD]\nDataPath=./\n");
    writeFile(std::filesystem::path(uidDir) / "mods.d.tar.gz", "old-archive");

    TestInstallMgr mgr(installPath.c_str());
    mgr.setUserDisclaimerConfirmed(true);
    require(mgr.privateUidDir("uid") == uidDir,
            "privatePath/uid matches localShadow directory");

    sword::InstallSource source("HTTP");
    source.caption = "Test";
    source.source = "example.org";
    source.directory = "/pub";
    source.uid = "uid";
    source.localShadow = uidDir.c_str();

    mgr.nextRc = -1;
    mgr.writePayload = false;
    const int rc = mgr.refreshRemoteSource(&source);
    require(rc == -1, "failed refresh returns -1");
    require(mgr.lastTransferResult() == -1,
            "failed refresh preserves transfer result");
    require(mgr.lastTransferPath() == "mods.d.tar.gz",
            "failed refresh keeps archive transfer path");
    require(!mgr.lastTransferWasDirectory(),
            "failed refresh keeps archive transfer kind");
    require(mgr.lastTransferSourceCaption() == "Test",
            "failed refresh preserves transfer source caption");
    const auto oldConf = std::filesystem::path(uidDir) / "mods.d" / "old.conf";
    require(std::filesystem::exists(oldConf),
            "old mods.d/old.conf survives failed refresh");
    if (std::filesystem::exists(oldConf)) {
        require(!readBinary(oldConf).empty(),
                "old mods.d/old.conf remains non-empty after failed refresh");
    }
    require(readBinary(std::filesystem::path(uidDir) / "mods.d.tar.gz") ==
                "old-archive",
            "old archive survives failed refresh");
    require(!std::filesystem::exists(
                std::filesystem::path(uidDir) / "mods.d.backup"),
            "mods.d.backup removed after failed refresh");
    require(!std::filesystem::exists(
                std::filesystem::path(uidDir) / "mods.d.tar.gz.backup"),
            "mods.d.tar.gz.backup removed after failed refresh");
}

void testRefreshRejectsCorruptArchiveAndRestoresCache() {
    TempDir temp("refresh-corrupt");
    const std::string installPath = (temp.path / "InstallMgr").string();
    const std::string uidDir = (temp.path / "InstallMgr" / "uid").string();
    writeFile(std::filesystem::path(uidDir) / "mods.d" / "old.conf",
              "[OLD]\nDataPath=./\n");
    writeFile(std::filesystem::path(uidDir) / "mods.d.tar.gz", "old-archive");

    TestInstallMgr mgr(installPath.c_str());
    mgr.setUserDisclaimerConfirmed(true);
    require(mgr.privateUidDir("uid") == uidDir,
            "privatePath/uid matches localShadow directory");

    sword::InstallSource source("HTTP");
    source.caption = "Test";
    source.source = "example.org";
    source.directory = "/pub";
    source.uid = "uid";
    source.localShadow = uidDir.c_str();

    mgr.nextRc = 0;
    mgr.writePayload = true;
    mgr.payload = "not a tar.gz";
    const int rc = mgr.refreshRemoteSource(&source);
    require(rc == verdad::kTransferErrorInvalidMetadata,
            "corrupt archive returns kTransferErrorInvalidMetadata");
    require(mgr.lastTransferResult() == verdad::kTransferErrorInvalidMetadata,
            "corrupt archive records invalid metadata transfer result");
    require(mgr.lastTransferPath() == "mods.d.tar.gz",
            "corrupt archive keeps archive transfer path");
    const auto oldConf = std::filesystem::path(uidDir) / "mods.d" / "old.conf";
    require(std::filesystem::exists(oldConf),
            "old metadata restored after corrupt archive");
    if (std::filesystem::exists(oldConf)) {
        require(!readBinary(oldConf).empty(),
                "old metadata remains non-empty after corrupt archive");
    }
    require(readBinary(std::filesystem::path(uidDir) / "mods.d.tar.gz") ==
                "old-archive",
            "old archive restored after corrupt archive");
    require(!std::filesystem::exists(
                std::filesystem::path(uidDir) / "mods.d.new"),
            "no mods.d.new remnants after corrupt archive");
    require(!std::filesystem::exists(
                std::filesystem::path(uidDir) / "mods.d.tar.gz.new"),
            "no staging archive remnants after corrupt archive");
    require(!std::filesystem::exists(
                std::filesystem::path(uidDir) / "mods.d.backup"),
            "no mods.d.backup remnants after corrupt archive");
    require(!std::filesystem::exists(
                std::filesystem::path(uidDir) / "mods.d.tar.gz.backup"),
            "no archive backup remnants after corrupt archive");
}

void testRefreshExtractsValidArchive() {
    TempDir temp("refresh-valid");
    const std::string installPath = (temp.path / "InstallMgr").string();
    const std::string uidDir = (temp.path / "InstallMgr" / "uid").string();
    writeFile(std::filesystem::path(uidDir) / "mods.d" / "old.conf",
              "[OLD]\nDataPath=./\n");
    writeFile(std::filesystem::path(uidDir) / "mods.d.tar.gz", "old-archive");

    const auto fixture = temp.path / "fixture.tar.gz";
    writeTarGz(fixture, {{"mods.d/new.conf", "[NEW]\nDataPath=./\n"}});

    TestInstallMgr mgr(installPath.c_str());
    mgr.setUserDisclaimerConfirmed(true);
    require(mgr.privateUidDir("uid") == uidDir,
            "privatePath/uid matches localShadow directory");

    sword::InstallSource source("HTTP");
    source.caption = "Test";
    source.source = "example.org";
    source.directory = "/pub";
    source.uid = "uid";
    source.localShadow = uidDir.c_str();

    mgr.nextRc = 0;
    mgr.writePayload = true;
    mgr.payload = readBinary(fixture);

    const int rc = mgr.refreshRemoteSource(&source);
    require(rc == 0, "valid archive refresh returns 0");
    require(std::filesystem::exists(
                std::filesystem::path(uidDir) / "mods.d" / "new.conf"),
            "new metadata extracted from valid archive");
    require(!std::filesystem::exists(
                std::filesystem::path(uidDir) / "mods.d" / "old.conf"),
            "old metadata replaced after valid refresh");
    require(readBinary(std::filesystem::path(uidDir) / "mods.d.tar.gz") ==
                mgr.payload,
            "valid archive stored as mods.d.tar.gz");
    require(!std::filesystem::exists(
                std::filesystem::path(uidDir) / "mods.d.backup"),
            "mods.d.backup cleaned after valid refresh");
    require(!std::filesystem::exists(
                std::filesystem::path(uidDir) / "mods.d.tar.gz.backup"),
            "archive backup cleaned after valid refresh");
    require(source.getMgr() != nullptr,
            "source manager is available after valid refresh");
    source.flush();
}

void testRefreshFallsBackToDirectoryTransfer() {
    TempDir temp("refresh-dir-fallback");
    const std::string installPath = (temp.path / "InstallMgr").string();
    const std::string uidDir = (temp.path / "InstallMgr" / "uid").string();
    writeFile(std::filesystem::path(uidDir) / "mods.d" / "old.conf",
              "[OLD]\nDataPath=./\n");
    writeFile(std::filesystem::path(uidDir) / "mods.d.tar.gz", "old-archive");

    TestInstallMgr mgr(installPath.c_str());
    mgr.setUserDisclaimerConfirmed(true);

    sword::InstallSource source("HTTP");
    source.caption = "Test";
    source.source = "example.org";
    source.directory = "/pub";
    source.uid = "uid";
    source.localShadow = uidDir.c_str();

    mgr.nextRc = -1;
    mgr.useDirectoryFallbackRc = true;
    mgr.directoryFallbackRc = 0;
    mgr.writeDirectoryPayload = true;
    mgr.directoryFileName = "new.conf";
    mgr.directoryFileContent = "[NEW]\nDataPath=./\n";

    const int rc = mgr.refreshRemoteSource(&source);
    require(rc == 0, "directory fallback refresh returns 0");
    require(std::filesystem::exists(
                std::filesystem::path(uidDir) / "mods.d" / "new.conf"),
            "directory fallback metadata installed");
    require(!std::filesystem::exists(
                std::filesystem::path(uidDir) / "mods.d" / "old.conf"),
            "old metadata replaced after directory fallback");
    require(!std::filesystem::exists(
                std::filesystem::path(uidDir) / "mods.d.new"),
            "mods.d.new cleared after directory fallback");
    require(!std::filesystem::exists(
                std::filesystem::path(uidDir) / "mods.d.backup"),
            "mods.d.backup cleaned after directory fallback");
}

void testRefreshHandlesMissingCache() {
    TempDir temp("refresh-fresh");
    const std::string installPath = (temp.path / "InstallMgr").string();
    const std::string uidDir = (temp.path / "InstallMgr" / "fresh").string();

    const auto fixture = temp.path / "fixture.tar.gz";
    writeTarGz(fixture, {{"mods.d/fresh.conf", "[FRESH]\nDataPath=./\n"}});

    TestInstallMgr mgr(installPath.c_str());
    mgr.setUserDisclaimerConfirmed(true);

    sword::InstallSource source("HTTP");
    source.caption = "Fresh";
    source.source = "example.org";
    source.directory = "/pub";
    source.uid = "fresh";
    source.localShadow = uidDir.c_str();

    mgr.nextRc = 0;
    mgr.writePayload = true;
    mgr.payload = readBinary(fixture);

    const int rc = mgr.refreshRemoteSource(&source);
    require(rc == 0, "fresh refresh without prior cache returns 0");
    require(std::filesystem::exists(
                std::filesystem::path(uidDir) / "mods.d" / "fresh.conf"),
            "fresh refresh extracts metadata");
    require(std::filesystem::exists(
                std::filesystem::path(uidDir) / "mods.d.tar.gz"),
            "fresh refresh stores metadata archive");
    require(!std::filesystem::exists(
                std::filesystem::path(uidDir) / "mods.d.backup"),
            "fresh refresh leaves no mods.d.backup");
}

void testSaveInstallConfPreservingLocalSources() {
    TempDir temp("preserve-local");
    const std::string installPath = (temp.path / "InstallMgr").string();
    const std::string confFile = installPath + "/InstallMgr.conf";
    {
        std::error_code ec;
        std::filesystem::create_directories(installPath, ec);
        sword::SWConfig conf(confFile.c_str());
        auto& section = conf.getSection("Sources");
        section.insert(std::make_pair(
            sword::SWBuf("DIRSource"),
            sword::SWBuf("Local One|/tmp/one|/tmp/one|||111")));
        section.insert(std::make_pair(
            sword::SWBuf("DIRSource"),
            sword::SWBuf("Local Two|/tmp/two|/tmp/two|||222")));
        section.insert(std::make_pair(
            sword::SWBuf("HTTPSource"),
            sword::SWBuf("Remote|example.org|/pub|||999")));
        conf.save();
    }

    verdad::VerdadInstallMgr mgr(installPath.c_str());
    mgr.readInstallConf();
    verdad::saveInstallConfPreservingLocalSources(mgr);

    const std::string text = readBinary(confFile);
    require(containsExactLine(
                text, "DIRSource=Local One|/tmp/one|/tmp/one|||111"),
            "first exact DIRSource line preserved");
    require(containsExactLine(
                text, "DIRSource=Local Two|/tmp/two|/tmp/two|||222"),
            "second exact DIRSource line preserved");
    require(containsExactLine(
                text, "HTTPSource=Remote|example.org|/pub|||999"),
            "remote source line preserved");
}

}  // namespace

int main() {
    testParseMasterRepoList();
    testSelectPreferredMasterEntries();
    testPreferSecureTransport();
    testSourceMetadataLooksUsable();
    testValidateMetadataArchive();
    testTransferErrorHelpers();
    testRefreshRestoresCacheOnFailure();
    testRefreshRejectsCorruptArchiveAndRestoresCache();
    testRefreshExtractsValidArchive();
    testRefreshFallsBackToDirectoryTransfer();
    testRefreshHandlesMissingCache();
    testSaveInstallConfPreservingLocalSources();

    if (failures != 0) {
        std::cerr << failures << " module manager test(s) failed.\n";
        return 1;
    }
    std::cout << "All module manager tests passed.\n";
    return 0;
}
