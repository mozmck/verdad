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
#include <utility>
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
    "20260101000000=SFTPSource=SFTP Test|sftp.example.org|/sword|||20260101000000\n"
    "20260102000000=SFTPSource=SFTP Second|sftp2.example.org|/sword2|||20260102000000\n"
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

const verdad::MasterRepoEntry* findFallbackByUid(
    const verdad::MasterRepoEntry& entry,
    const std::string& uid) {
    for (const auto& fallback : entry.fallbacks) {
        if (fallback.uid == uid) return &fallback;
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
        std::set<std::string>{"FTP", "HTTP", "HTTPS"};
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
    require(findByUid(entries, "20260101000000") == nullptr,
            "SFTPSource entry skipped");
    require(findByUid(entries, "20260102000000") == nullptr,
            "second SFTPSource entry skipped");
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

    require(crosswire != nullptr && crosswire->fallbacks.size() == 1,
            "CrossWire keeps one fallback transport");
    if (crosswire && !crosswire->fallbacks.empty()) {
        require(crosswire->fallbacks[0].uid == "20081216195754",
                "CrossWire fallback is the FTP entry");
        require(crosswire->fallbacks[0].type == "FTP",
                "CrossWire fallback type is FTP");
    }
    require(xiphos != nullptr &&
                findFallbackByUid(*xiphos, "20100101000000") != nullptr,
            "Xiphos keeps FTP fallback");
    require(ebible != nullptr &&
                findFallbackByUid(*ebible, "20081216195769") != nullptr,
            "eBible.org keeps FTP fallback");
}

void testParseRejectsUnsafeUid() {
    const std::string hostile =
        "[Repos]\n"
        "20220529224400=HTTPSPackagePreference=Good|good.example.org|/pub|||20220529224400\n"
        "../../.sword=HTTPSPackagePreference=Escape|evil.example.org|/pub|||../../.sword\n"
        "..=HTTPSPackagePreference=DotDot|evil.example.org|/pub|||..\n"
        ".=HTTPSPackagePreference=Dot|evil.example.org|/pub|||.\n"
        "a/b=HTTPSPackagePreference=Slash|evil.example.org|/pub|||a/b\n"
        "a\\b=HTTPSPackagePreference=Backslash|evil.example.org|/pub|||a\\b\n"
        "20240101000000=REMOVE\n"
        "../../remove=REMOVE\n";
    const auto entries = verdad::parseMasterRepoList(hostile);
    require(findByUid(entries, "20220529224400") != nullptr,
            "valid timestamp uid kept");
    require(findByUid(entries, "20240101000000") != nullptr,
            "valid REMOVE uid kept");
    require(findByUid(entries, "../../.sword") == nullptr,
            "traversal uid skipped");
    require(findByUid(entries, "..") == nullptr, "dot-dot uid skipped");
    require(findByUid(entries, ".") == nullptr, "dot uid skipped");
    require(findByUid(entries, "a/b") == nullptr, "slash uid skipped");
    require(findByUid(entries, "a\\b") == nullptr, "backslash uid skipped");
    require(findByUid(entries, "../../remove") == nullptr,
            "traversal REMOVE uid skipped");
    for (const auto& entry : entries) {
        require(!entry.uid.empty() && entry.uid != "." && entry.uid != ".." &&
                    entry.uid.find('/') == std::string::npos &&
                    entry.uid.find('\\') == std::string::npos,
                "parsed uid is path-safe: " + entry.uid);
    }
}

void testIsSupportedRemoteSourceType() {
    require(verdad::isSupportedRemoteSourceType("FTP"),
            "FTP is a supported remote source type");
    require(verdad::isSupportedRemoteSourceType("HTTP"),
            "HTTP is a supported remote source type");
    require(verdad::isSupportedRemoteSourceType("HTTPS"),
            "HTTPS is a supported remote source type");
    require(!verdad::isSupportedRemoteSourceType("SFTP"),
            "SFTP is not a supported remote source type");
    require(!verdad::isSupportedRemoteSourceType("DIR"),
            "DIR is not a supported remote source type");
    require(!verdad::isSupportedRemoteSourceType(""),
            "empty string is not a supported remote source type");
    require(!verdad::isSupportedRemoteSourceType("FOO"),
            "unknown type is not a supported remote source type");

    require(verdad::isSupportedRemoteSourceType("ftp"),
            "lowercase ftp is supported");
    require(verdad::isSupportedRemoteSourceType("http"),
            "lowercase http is supported");
    require(verdad::isSupportedRemoteSourceType("https"),
            "lowercase https is supported");

    require(verdad::isSupportedRemoteSourceType(" FTP "),
            "whitespace-padded FTP is supported");
    require(verdad::isSupportedRemoteSourceType("  http  "),
            "whitespace-padded http is supported");
}

void testIsInsecureRemoteSourceType() {
    require(verdad::isInsecureRemoteSourceType("HTTP"),
            "HTTP is insecure");
    require(verdad::isInsecureRemoteSourceType("FTP"),
            "FTP is insecure");
    require(!verdad::isInsecureRemoteSourceType("HTTPS"),
            "HTTPS is not insecure");
    require(!verdad::isInsecureRemoteSourceType("SFTP"),
            "SFTP is not insecure");
    require(!verdad::isInsecureRemoteSourceType("DIR"),
            "DIR is not insecure");
    require(!verdad::isInsecureRemoteSourceType(""),
            "empty string is not insecure");
    require(!verdad::isInsecureRemoteSourceType("FOO"),
            "unknown type is not insecure");

    require(verdad::isInsecureRemoteSourceType("http"),
            "lowercase http is insecure");
    require(verdad::isInsecureRemoteSourceType("ftp"),
            "lowercase ftp is insecure");

    require(verdad::isInsecureRemoteSourceType(" HTTP "),
            "whitespace-padded HTTP is insecure");
    require(!verdad::isInsecureRemoteSourceType(" HTTPS "),
            "whitespace-padded HTTPS is not insecure");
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
        require(entry.fallbacks.size() == 1 &&
                    entry.fallbacks[0].type == "FTP" &&
                    entry.fallbacks[0].source == "ftp.crosswire.org",
                "CrossWire rewrite keeps original FTP fallback");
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
        require(entry.fallbacks.size() == 1 &&
                    entry.fallbacks[0].type == "FTP" &&
                    entry.fallbacks[0].source == "ftp.ebible.org",
                "eBible rewrite keeps original FTP fallback");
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
        require(entry.fallbacks.size() == 1 &&
                    entry.fallbacks[0].type == "FTP",
                "Xiphos rewrite keeps original FTP fallback");
    }
    {
        verdad::MasterRepoEntry entry;
        entry.type = "FTP";
        entry.source = "ftp.ibt.org.ru";
        entry.directory = "/pub/modsword/raw";
        verdad::preferSecureTransport(entry);
        require(entry.type == "HTTPS", "IBT rewritten to HTTPS");
        require(entry.source == "ibt.org.ru", "IBT host rewritten");
        require(entry.directory == "/ftpmirror/pub/modsword/raw",
                "IBT directory rewritten to ftpmirror path");
        require(entry.fallbacks.size() == 1 &&
                    entry.fallbacks[0].type == "FTP" &&
                    entry.fallbacks[0].source == "ftp.ibt.org.ru",
                "IBT rewrite keeps original FTP fallback");
    }
    {
        verdad::MasterRepoEntry entry;
        entry.type = "FTP";
        entry.source = "ftp.stepbible.org";
        entry.directory = "/pub/sword";
        verdad::preferSecureTransport(entry);
        require(entry.type == "HTTPS", "STEP Bible rewritten to HTTPS");
        require(entry.source == "public.modules.stepbible.org",
                "STEP Bible host rewritten");
        require(entry.directory == "/catalog",
                "STEP Bible directory rewritten to catalog path");
        require(entry.fallbacks.size() == 1 &&
                    entry.fallbacks[0].type == "FTP" &&
                    entry.fallbacks[0].source == "ftp.stepbible.org",
                "STEP Bible rewrite keeps original FTP fallback");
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
        require(entry.fallbacks.empty(),
                "existing HTTPS entry gains no fallback");
    }
}

void testDefaultEnabledMasterRepoCaptions() {
    const auto& captions = verdad::defaultEnabledMasterRepoCaptions();
    require(captions.size() == 3,
            "exactly three default enabled master repo captions");
    require(std::find(captions.begin(), captions.end(), "Verdad") !=
                captions.end(),
            "Verdad is enabled by default");
    require(std::find(captions.begin(), captions.end(), "CrossWire") !=
                captions.end(),
            "CrossWire is enabled by default");
    require(std::find(captions.begin(), captions.end(), "Xiphos") !=
                captions.end(),
            "Xiphos is enabled by default");

    // Somebody who chose sources before Verdad had its own gets it once.
    std::vector<std::string> shown = {"IBT"};
    std::vector<std::string> known = {"CrossWire", "Xiphos"};
    require(verdad::showNewDefaultSources(shown, known) &&
                shown == std::vector<std::string>{"IBT", "Verdad"} &&
                known.size() == 3,
            "a new default source is shown");
    shown = {"IBT"};
    require(!verdad::showNewDefaultSources(shown, known) && shown.size() == 1,
            "a default source that was hidden stays hidden");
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
    require(containsCaseInsensitive(failedFtp, "data") &&
                containsCaseInsensitive(failedFtp, "blocked") &&
                containsCaseInsensitive(failedFtp, "https"),
            "transferErrorSummary(-1, FTP) says data connections may be "
            "blocked and suggests HTTPS");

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

struct ChainCopyAttempt {
    std::string type;
    std::string source;
    std::string remotePath;
    std::string destination;
    bool dirTransfer = false;
};

class TestChainInstallMgr : public verdad::VerdadInstallMgr {
public:
    using verdad::VerdadInstallMgr::VerdadInstallMgr;

    int remoteCopy(sword::InstallSource* is,
                   const char* src,
                   const char* dest,
                   bool dirTransfer = false,
                   const char* suffix = "") override {
        (void)suffix;
        ChainCopyAttempt attempt;
        attempt.type = is && is->type.c_str() ? std::string(is->type.c_str())
                                                : std::string();
        attempt.source = is && is->source.c_str()
            ? std::string(is->source.c_str())
            : std::string();
        attempt.remotePath = src ? std::string(src) : std::string();
        attempt.destination = dest ? std::string(dest) : std::string();
        attempt.dirTransfer = dirTransfer;
        attempts.push_back(attempt);

        const bool isFtp = attempt.type == "FTP";
        if (dirTransfer) {
            if (!ftpDirectoryWorks) return -1;
            if (dest) {
                writeFile(std::filesystem::path(dest) / directoryFile,
                          directoryContent);
            }
            return 0;
        }
        if (attempt.remotePath == "mods.d.tar.gz") {
            if (isFtp) {
                if (!ftpArchiveWorks) return -1;
            } else if (!primaryArchiveWorks) {
                return -1;
            }
            if (dest) writeFile(dest, archivePayload);
            return 0;
        }
        return -1;
    }

    bool primaryArchiveWorks = true;
    bool ftpArchiveWorks = true;
    bool ftpDirectoryWorks = true;
    std::string archivePayload;
    std::string directoryFile = "fallback.conf";
    std::string directoryContent = "[FALLBACK]\nDataPath=./\n";
    std::vector<ChainCopyAttempt> attempts;
};

void testRefreshRemoteSourceChainFallback() {
    auto makeArchivePayload = [](const TempDir& temp) {
        const auto fixture = temp.path / "fixture.tar.gz";
        writeTarGz(fixture,
                   {{"mods.d/kjv.conf", "[KJV]\nDataPath=./\n"}});
        return readBinary(fixture);
    };

    auto configureChain = [](sword::InstallSource& primary,
                              sword::InstallSource& fallback,
                              const TempDir& temp) {
        primary.type = "HTTPS";
        primary.caption = "Chain";
        primary.source = "primary.example.org";
        primary.directory = "/raw";
        primary.uid = "chain-https";
        primary.packagePreference = true;

        fallback.type = "FTP";
        fallback.caption = "Chain";
        fallback.source = "ftp.example.org";
        fallback.directory = "/raw";
        fallback.uid = "chain-ftp";
        fallback.packagePreference = false;

        primary.chainedSource = &fallback;
        primary.localShadow =
            (temp.path / "InstallMgr" / "chain-https").string().c_str();
        fallback.localShadow =
            (temp.path / "InstallMgr" / "chain-ftp").string().c_str();
    };

    {
        TempDir temp("chain-ftp-fallback");
        const std::string installPath = (temp.path / "InstallMgr").string();
        TestChainInstallMgr mgr(installPath.c_str());
        mgr.setUserDisclaimerConfirmed(true);
        mgr.primaryArchiveWorks = false;
        mgr.ftpArchiveWorks = true;
        mgr.archivePayload = makeArchivePayload(temp);

        sword::InstallSource primary("HTTPS");
        sword::InstallSource fallback("FTP");
        configureChain(primary, fallback, temp);

        const int rc = mgr.refreshRemoteSource(&primary);
        require(rc == 0, "chained HTTPS-to-FTP refresh returns 0");
        require(mgr.attempts.size() == 2,
                "chained refresh tries HTTPS then FTP archive");
        if (mgr.attempts.size() == 2) {
            require(mgr.attempts[0].type == "HTTPS" &&
                        mgr.attempts[0].remotePath == "mods.d.tar.gz",
                    "first chain attempt is HTTPS archive");
            require(mgr.attempts[1].type == "FTP" &&
                        mgr.attempts[1].remotePath == "mods.d.tar.gz",
                    "second chain attempt is FTP archive");
        }
        require(std::filesystem::exists(
                    temp.path / "InstallMgr" / "chain-https" / "mods.d" /
                    "kjv.conf"),
                "head uid receives metadata after FTP fallback");
        require(std::filesystem::exists(
                    temp.path / "InstallMgr" / "chain-ftp" / "mods.d" /
                    "kjv.conf"),
                "fallback uid receives metadata after FTP fallback");
        require(readBinary(temp.path / "InstallMgr" / "chain-ftp" /
                            "mods.d.tar.gz") == mgr.archivePayload,
                "fallback uid receives archive after FTP fallback");
        require(mgr.lastTransferResult() == 0,
                "successful chain fallback leaves transfer result 0");
        require(mgr.lastTransferSourceType() == "FTP",
                "last transfer source type is FTP after fallback");
    }

    {
        TempDir temp("chain-primary-success");
        const std::string installPath = (temp.path / "InstallMgr").string();
        TestChainInstallMgr mgr(installPath.c_str());
        mgr.setUserDisclaimerConfirmed(true);
        mgr.primaryArchiveWorks = true;
        mgr.ftpArchiveWorks = true;
        mgr.archivePayload = makeArchivePayload(temp);

        sword::InstallSource primary("HTTPS");
        sword::InstallSource fallback("FTP");
        configureChain(primary, fallback, temp);

        const int rc = mgr.refreshRemoteSource(&primary);
        require(rc == 0, "chained refresh with working HTTPS returns 0");
        require(mgr.attempts.size() == 1,
                "working HTTPS does not try FTP fallback");
        require(std::filesystem::exists(
                    temp.path / "InstallMgr" / "chain-https" / "mods.d" /
                    "kjv.conf"),
                "head uid receives metadata on HTTPS success");
        require(std::filesystem::exists(
                    temp.path / "InstallMgr" / "chain-ftp" / "mods.d" /
                    "kjv.conf"),
                "fallback uid receives replicated metadata on HTTPS success");
    }

    {
        TempDir temp("chain-dir-fallback");
        const std::string installPath = (temp.path / "InstallMgr").string();
        TestChainInstallMgr mgr(installPath.c_str());
        mgr.setUserDisclaimerConfirmed(true);
        mgr.primaryArchiveWorks = false;
        mgr.ftpArchiveWorks = false;
        mgr.ftpDirectoryWorks = true;

        sword::InstallSource primary("HTTPS");
        sword::InstallSource fallback("FTP");
        configureChain(primary, fallback, temp);

        const int rc = mgr.refreshRemoteSource(&primary);
        require(rc == 0,
                "chained refresh falls back to FTP directory transfer");
        require(mgr.attempts.size() == 3,
                "chain tries HTTPS archive, FTP archive, then FTP directory");
        if (mgr.attempts.size() == 3) {
            require(mgr.attempts[2].type == "FTP" &&
                        mgr.attempts[2].remotePath == "mods.d" &&
                        mgr.attempts[2].dirTransfer,
                    "third chain attempt is FTP mods.d directory");
        }
        require(std::filesystem::exists(
                    temp.path / "InstallMgr" / "chain-https" / "mods.d" /
                    "fallback.conf"),
                "head uid receives directory-fallback metadata");
        require(std::filesystem::exists(
                    temp.path / "InstallMgr" / "chain-ftp" / "mods.d" /
                    "fallback.conf"),
                "fallback uid receives directory-fallback metadata");
    }
}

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

    sword::InstallSource source("FTP");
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

void testRefreshRecoversInterruptedBackup() {
    {
        TempDir temp("refresh-recover-mods");
        const std::string installPath = (temp.path / "InstallMgr").string();
        const std::string uidDir = (temp.path / "InstallMgr" / "uid").string();
        // Simulate a refresh killed after renaming mods.d -> mods.d.backup.
        writeFile(std::filesystem::path(uidDir) / "mods.d.backup" / "old.conf",
                  "[OLD]\nDataPath=./\n");
        require(!std::filesystem::exists(
                    std::filesystem::path(uidDir) / "mods.d"),
                "precondition: mods.d absent in crash state");

        TestInstallMgr mgr(installPath.c_str());
        mgr.setUserDisclaimerConfirmed(true);

        sword::InstallSource source("HTTP");
        source.caption = "Test";
        source.source = "example.org";
        source.directory = "/pub";
        source.uid = "uid";
        source.localShadow = uidDir.c_str();

        mgr.nextRc = -1;
        mgr.writePayload = false;
        const int rc = mgr.refreshRemoteSource(&source);
        require(rc == -1, "failed refresh after mods crash returns -1");
        const auto oldConf =
            std::filesystem::path(uidDir) / "mods.d" / "old.conf";
        require(std::filesystem::exists(oldConf),
                "crash-leftover mods.d.backup restored before failed refresh");
        require(readBinary(oldConf) == "[OLD]\nDataPath=./\n",
                "restored mods.d content survives failed refresh");
        require(!std::filesystem::exists(
                    std::filesystem::path(uidDir) / "mods.d.backup"),
                "no mods.d.backup left after failed refresh following crash "
                "recovery");
    }
    {
        TempDir temp("refresh-recover-archive");
        const std::string installPath = (temp.path / "InstallMgr").string();
        const std::string uidDir = (temp.path / "InstallMgr" / "uid").string();
        // Simulate a refresh killed after renaming mods.d.tar.gz -> backup.
        writeFile(std::filesystem::path(uidDir) / "mods.d" / "old.conf",
                  "[OLD]\nDataPath=./\n");
        writeFile(std::filesystem::path(uidDir) / "mods.d.tar.gz.backup",
                  "old-archive");
        require(!std::filesystem::exists(
                    std::filesystem::path(uidDir) / "mods.d.tar.gz"),
                "precondition: mods.d.tar.gz absent in archive crash state");

        TestInstallMgr mgr(installPath.c_str());
        mgr.setUserDisclaimerConfirmed(true);

        sword::InstallSource source("HTTP");
        source.caption = "Test";
        source.source = "example.org";
        source.directory = "/pub";
        source.uid = "uid";
        source.localShadow = uidDir.c_str();

        mgr.nextRc = -1;
        mgr.writePayload = false;
        const int rc = mgr.refreshRemoteSource(&source);
        require(rc == -1, "failed refresh after archive crash returns -1");
        const auto archive =
            std::filesystem::path(uidDir) / "mods.d.tar.gz";
        require(std::filesystem::exists(archive),
                "crash-leftover archive backup restored before failed refresh");
        require(readBinary(archive) == "old-archive",
                "restored archive content survives failed refresh");
        require(std::filesystem::exists(std::filesystem::path(uidDir) /
                                        "mods.d" / "old.conf"),
                "mods.d survives failed refresh after archive recovery");
        require(!std::filesystem::exists(
                    std::filesystem::path(uidDir) /
                    "mods.d.tar.gz.backup"),
                "no archive backup left after failed refresh following crash "
                "recovery");
    }
}

void testRefreshRejectsUnsafeUid() {
    TempDir temp("refresh-unsafe-uid");
    const std::string installPath = (temp.path / "InstallMgr").string();

    TestInstallMgr mgr(installPath.c_str());
    mgr.setUserDisclaimerConfirmed(true);
    mgr.nextRc = -1;
    mgr.writePayload = false;

    const std::vector<std::string> badUids = {
        "../escape", "..", ".", "", "a/b", "a\\b"};
    for (const std::string& badUid : badUids) {
        sword::InstallSource source("HTTP");
        source.caption = "Evil";
        source.source = "example.org";
        source.directory = "/pub";
        source.uid = badUid.c_str();
        const int copiesBefore = mgr.copyCalls;
        const int rc = mgr.refreshRemoteSource(&source);
        require(rc == -1, "unsafe uid rejected: '" + badUid + "'");
        require(mgr.copyCalls == copiesBefore,
                "unsafe uid rejected before any download: '" + badUid + "'");
    }
    require(!std::filesystem::exists(temp.path / "escape"),
            "traversal uid creates no directory outside InstallMgr");
    require(!std::filesystem::exists(temp.path / "uid"),
            "unsafe refresh creates no stray cache directory");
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

struct MasterListAttempt {
    std::string type;
    std::string host;
    std::string directory;
    std::string remoteFile;
    std::string destination;
};

class TestMasterListInstallMgr : public verdad::VerdadInstallMgr {
public:
    using verdad::VerdadInstallMgr::VerdadInstallMgr;

    struct Response {
        int rc = -1;
        bool write = false;
        std::string content;
    };

    int downloadSourceFile(const char* type,
                           const char* host,
                           const char* directory,
                           const char* remoteFile,
                           const char* destinationPath) override {
        MasterListAttempt attempt;
        attempt.type = type ? type : "";
        attempt.host = host ? host : "";
        attempt.directory = directory ? directory : "";
        attempt.remoteFile = remoteFile ? remoteFile : "";
        attempt.destination = destinationPath ? destinationPath : "";
        attempts.push_back(attempt);

        const Response& response =
            (attempt.type == "HTTPS") ? httpsResponse : ftpResponse;
        if (response.write && destinationPath) {
            writeFile(destinationPath, response.content);
        }
        return response.rc;
    }

    int remoteCopy(sword::InstallSource* is,
                   const char* src,
                   const char* dest,
                   bool dirTransfer = false,
                   const char* suffix = "") override {
        (void)is;
        (void)src;
        (void)dest;
        (void)dirTransfer;
        (void)suffix;
        ++remoteCopyCalls;
        return -1;
    }

    Response httpsResponse;
    Response ftpResponse;
    std::vector<MasterListAttempt> attempts;
    int remoteCopyCalls = 0;
};

std::string bufText(const sword::SWBuf& value) {
    return std::string(value.c_str());
}

const sword::InstallSource* findSource(const sword::InstallSourceMap& sources,
                                       const std::string& caption) {
    auto it = sources.find(sword::SWBuf(caption.c_str()));
    if (it == sources.end()) return nullptr;
    return it->second;
}

bool allSourcesValid(const sword::InstallSourceMap& sources) {
    for (const auto& entry : sources) {
        if (!entry.second) return false;
        if (bufText(entry.first).empty()) return false;
        if (bufText(entry.second->caption) != bufText(entry.first)) return false;
    }
    return true;
}

std::vector<std::string> sourceConfCaptions(const std::string& text) {
    std::vector<std::string> captions;
    bool inSources = false;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t newline = text.find('\n', start);
        std::string line = newline == std::string::npos
            ? text.substr(start)
            : text.substr(start, newline - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty() && line.front() == '[' && line.back() == ']') {
            inSources = (line == "[Sources]");
        } else if (inSources) {
            const size_t equals = line.find('=');
            if (equals != std::string::npos) {
                const std::string value = line.substr(equals + 1);
                const size_t bar = value.find('|');
                captions.push_back(bar == std::string::npos
                                       ? value
                                       : value.substr(0, bar));
            }
        }
        if (newline == std::string::npos) break;
        start = newline + 1;
    }
    return captions;
}

size_t countSourceConfCaption(const std::string& text,
                              const std::string& caption) {
    size_t count = 0;
    const std::vector<std::string> captions = sourceConfCaptions(text);
    for (const std::string& current : captions) {
        if (current == caption) ++count;
    }
    return count;
}

size_t maxSourceConfCaptionCount(const std::string& text) {
    const std::vector<std::string> captions = sourceConfCaptions(text);
    size_t maxCount = 0;
    for (size_t i = 0; i < captions.size(); ++i) {
        size_t count = 0;
        for (const std::string& caption : captions) {
            if (caption == captions[i]) ++count;
        }
        if (count > maxCount) maxCount = count;
    }
    return maxCount;
}

void writeInstallConfSources(
    const std::string& installPath,
    const std::vector<std::pair<std::string, std::string>>& entries) {
    std::error_code ec;
    std::filesystem::create_directories(installPath, ec);
    const std::string confFile = installPath + "/InstallMgr.conf";
    sword::SWConfig conf(confFile.c_str());
    conf["General"]["PassiveFTP"] = "true";
    auto& section = conf.getSection("Sources");
    for (const auto& entry : entries) {
        section.insert(std::make_pair(sword::SWBuf(entry.first.c_str()),
                                      sword::SWBuf(entry.second.c_str())));
    }
    conf.save();
}

struct MasterListFixturePaths {
    std::string installPath;
    std::string confFile;
    std::string dirLineOne;
    std::string dirLineTwo;
};

MasterListFixturePaths makeMasterListFixture(const TempDir& temp) {
    MasterListFixturePaths fixture;
    fixture.installPath = (temp.path / "InstallMgr").string();
    fixture.confFile = fixture.installPath + "/InstallMgr.conf";
    const std::string localOne = (temp.path / "local-one").string();
    const std::string localTwo = (temp.path / "local-two").string();
    fixture.dirLineOne =
        "Local Source One|" + localOne + "|" + localOne + "|||111";
    fixture.dirLineTwo =
        "Local Source Two|" + localTwo + "|" + localTwo + "|||222";
    return fixture;
}

void writeDefaultMasterListConf(const MasterListFixturePaths& fixture) {
    writeInstallConfSources(
        fixture.installPath,
        {{"FTPSource",
          "CrossWire|ftp.crosswire.org|/pub/sword/raw|||20081216195754"},
         {"DIRSource", fixture.dirLineOne},
         {"DIRSource", fixture.dirLineTwo}});
}

void requireSuccessResponse(TestMasterListInstallMgr::Response& response,
                            const std::string& content) {
    response.rc = 0;
    response.write = true;
    response.content = content;
}

void testRefreshSourceListOverHttps() {
    TempDir temp("source-list-https");
    const MasterListFixturePaths fixture = makeMasterListFixture(temp);
    writeDefaultMasterListConf(fixture);

    TestMasterListInstallMgr mgr(fixture.installPath.c_str());
    mgr.setUserDisclaimerConfirmed(true);
    requireSuccessResponse(mgr.httpsResponse, kMasterRepoFixture);
    mgr.ftpResponse.rc = -1;

    const int rc = mgr.refreshRemoteSourceConfiguration();
    require(rc == 0, "HTTPS master list refresh returns 0");
    require(mgr.remoteCopyCalls == 0,
            "refresh source list uses downloadSourceFile seam");
    require(mgr.attempts.size() == 1,
            "successful HTTPS list does not fall back to FTP");
    if (!mgr.attempts.empty()) {
        const MasterListAttempt& first = mgr.attempts[0];
        require(first.type == "HTTPS", "HTTPS master list attempted first");
        require(first.host == "crosswire.org",
                "HTTPS master list uses crosswire.org");
        require(first.directory == "/ftpmirror/pub/sword",
                "HTTPS master list uses ftpmirror directory");
        require(first.remoteFile == "masterRepoList.conf",
                "HTTPS master list requests masterRepoList.conf");
        require(first.destination == fixture.installPath + "/masterRepoList.conf",
                "master list written to privatePath/masterRepoList.conf");
    }

    require(allSourcesValid(mgr.sources),
            "all source pointers are valid after master list refresh");

    const sword::InstallSource* crosswire =
        findSource(mgr.sources, "CrossWire");
    require(crosswire != nullptr, "CrossWire source present after refresh");
    if (crosswire) {
        require(bufText(crosswire->caption) == "CrossWire",
                "CrossWire caption");
        require(bufText(crosswire->type) == "HTTPS", "CrossWire type is HTTPS");
        require(bufText(crosswire->source) == "crosswire.org",
                "CrossWire source host is crosswire.org");
        require(bufText(crosswire->directory) == "/ftpmirror/pub/sword/raw",
                "CrossWire directory is raw mirror path");
        require(bufText(crosswire->uid) == "20220529224400",
                "CrossWire uid is HTTPS preference uid");
        require(crosswire->packagePreference,
                "CrossWire head is a package preference");
        require(crosswire->chainedSource != nullptr,
                "CrossWire has chained fallback source");
        if (crosswire->chainedSource) {
            require(bufText(crosswire->chainedSource->type) == "FTP",
                    "CrossWire chained fallback is FTP");
            require(bufText(crosswire->chainedSource->source) ==
                        "ftp.crosswire.org",
                    "CrossWire chained fallback host");
            require(bufText(crosswire->chainedSource->directory) ==
                        "/pub/sword/raw",
                    "CrossWire chained fallback directory");
            require(bufText(crosswire->chainedSource->uid) ==
                        "20081216195754",
                    "CrossWire chained fallback uid");
        }
    }

    const sword::InstallSource* xiphos = findSource(mgr.sources, "Xiphos");
    require(xiphos != nullptr, "Xiphos source present after refresh");
    if (xiphos) {
        require(bufText(xiphos->type) == "HTTP", "Xiphos type is HTTP");
        require(bufText(xiphos->source) == "ftp.xiphos.org",
                "Xiphos host is ftp.xiphos.org");
        require(bufText(xiphos->directory) == "/pub/xiphos",
                "Xiphos directory is /pub/xiphos");
        require(bufText(xiphos->uid) == "20260902040300",
                "Xiphos uid is HTTP preference uid");
    }

    const sword::InstallSource* ebible =
        findSource(mgr.sources, "eBible.org");
    require(ebible != nullptr, "eBible.org source present after refresh");
    if (ebible) {
        require(bufText(ebible->type) == "HTTPS", "eBible.org type is HTTPS");
        require(bufText(ebible->source) == "ebible.org",
                "eBible.org host is ebible.org");
        require(bufText(ebible->directory) == "/sword",
                "eBible.org directory is /sword");
        require(bufText(ebible->uid) == "20260902022440",
                "eBible.org uid is HTTPS preference uid");
    }

    const sword::InstallSource* ibt = findSource(mgr.sources, "IBT");
    require(ibt != nullptr, "IBT source present after refresh");
    if (ibt) {
        require(bufText(ibt->type) == "HTTPS", "IBT upgraded to HTTPS");
        require(bufText(ibt->source) == "ibt.org.ru",
                "IBT host upgraded to ibt.org.ru");
        require(bufText(ibt->directory) == "/ftpmirror/pub/modsword/raw",
                "IBT directory upgraded to ftpmirror path");
        require(bufText(ibt->uid) == "20090101000000", "IBT uid");
        require(ibt->chainedSource != nullptr &&
                    bufText(ibt->chainedSource->type) == "FTP",
                "IBT keeps FTP fallback");
    }

    require(mgr.sources.count(sword::SWBuf("CrossWire")) == 1,
            "CrossWire source appears once in memory");

    const std::string text = readBinary(fixture.confFile);
    require(containsExactLine(
                text,
                "HTTPSPackagePreference=CrossWire|crosswire.org|/ftpmirror/pub/sword/raw|||20220529224400"),
            "CrossWire HTTPS package preference written to InstallMgr.conf");
    require(containsExactLine(
                text,
                "FTPSource=CrossWire|ftp.crosswire.org|/pub/sword/raw|||20081216195754"),
            "CrossWire FTP fallback written to InstallMgr.conf");
    require(containsExactLine(
                text,
                "HTTPPackagePreference=Xiphos|ftp.xiphos.org|/pub/xiphos|||20260902040300"),
            "Xiphos HTTP package preference written to InstallMgr.conf");
    require(containsExactLine(
                text,
                "FTPSource=Xiphos|ftp.xiphos.org|/pub/xiphos|||20100101000000"),
            "Xiphos FTP fallback written to InstallMgr.conf");
    require(containsExactLine(
                text,
                "HTTPSPackagePreference=eBible.org|ebible.org|/sword|||20260902022440"),
            "eBible.org HTTPS preference written to InstallMgr.conf");
    require(containsExactLine(
                text,
                "FTPSource=eBible.org|ftp.ebible.org|/sword|||20081216195769"),
            "eBible.org FTP fallback written to InstallMgr.conf");
    require(containsExactLine(
                text,
                "HTTPSPackagePreference=IBT|ibt.org.ru|/ftpmirror/pub/modsword/raw|||20090101000000"),
            "IBT HTTPS source written to InstallMgr.conf");
    require(containsExactLine(
                text,
                "FTPSource=IBT|ftp.ibt.org.ru|/pub/modsword/raw|||20090101000000"),
            "IBT FTP fallback written to InstallMgr.conf");
    require(containsExactLine(text, "DIRSource=" + fixture.dirLineOne),
            "first DIRSource line preserved exactly");
    require(containsExactLine(text, "DIRSource=" + fixture.dirLineTwo),
            "second DIRSource line preserved exactly");
    require(countSourceConfCaption(text, "CrossWire") == 2,
            "CrossWire caption written for HTTPS head and FTP fallback");
    require(maxSourceConfCaptionCount(text) <= 2,
            "each caption written at most twice (head plus one fallback)");
}

void testRefreshSourceListFallsBackToFtp() {
    TempDir temp("source-list-ftp-fallback");
    const MasterListFixturePaths fixture = makeMasterListFixture(temp);
    writeDefaultMasterListConf(fixture);

    TestMasterListInstallMgr mgr(fixture.installPath.c_str());
    mgr.setUserDisclaimerConfirmed(true);
    mgr.httpsResponse.rc = -1;
    requireSuccessResponse(mgr.ftpResponse, kMasterRepoFixture);

    const int rc = mgr.refreshRemoteSourceConfiguration();
    require(rc == 0, "FTP fallback master list refresh returns 0");
    require(mgr.attempts.size() == 2,
            "HTTPS failure falls back to FTP once");
    if (mgr.attempts.size() == 2) {
        require(mgr.attempts[0].type == "HTTPS",
                "HTTPS attempted before FTP fallback");
        require(mgr.attempts[0].host == "crosswire.org",
                "HTTPS fallback attempt uses crosswire.org");
        require(mgr.attempts[0].directory == "/ftpmirror/pub/sword",
                "HTTPS fallback attempt uses ftpmirror directory");
        require(mgr.attempts[1].type == "FTP",
                "FTP attempted after HTTPS failure");
        require(mgr.attempts[1].host == "ftp.crosswire.org",
                "FTP fallback uses ftp.crosswire.org");
        require(mgr.attempts[1].directory == "/pub/sword",
                "FTP fallback uses /pub/sword");
        require(mgr.attempts[1].remoteFile == "masterRepoList.conf",
                "FTP fallback requests masterRepoList.conf");
        require(mgr.attempts[1].destination ==
                    fixture.installPath + "/masterRepoList.conf",
                "FTP fallback writes to privatePath/masterRepoList.conf");
    }
    require(mgr.lastTransferResult() == 0,
            "successful FTP fallback leaves transfer result at 0");

    const sword::InstallSource* crosswire =
        findSource(mgr.sources, "CrossWire");
    require(crosswire != nullptr, "CrossWire loaded after FTP fallback");
    if (crosswire) {
        require(bufText(crosswire->type) == "HTTPS",
                "CrossWire still uses HTTPS entry from list");
        require(bufText(crosswire->source) == "crosswire.org",
                "CrossWire host after FTP fallback");
        require(bufText(crosswire->directory) == "/ftpmirror/pub/sword/raw",
                "CrossWire directory after FTP fallback");
        require(bufText(crosswire->uid) == "20220529224400",
                "CrossWire uid after FTP fallback");
    }

    const std::string text = readBinary(fixture.confFile);
    require(containsExactLine(text, "DIRSource=" + fixture.dirLineOne),
            "first DIRSource survives FTP fallback");
    require(containsExactLine(text, "DIRSource=" + fixture.dirLineTwo),
            "second DIRSource survives FTP fallback");
}

void testRefreshSourceListBothTransportsFail() {
    TempDir temp("source-list-both-fail");
    const MasterListFixturePaths fixture = makeMasterListFixture(temp);
    writeDefaultMasterListConf(fixture);
    const std::string originalText = readBinary(fixture.confFile);

    TestMasterListInstallMgr mgr(fixture.installPath.c_str());
    mgr.setUserDisclaimerConfirmed(true);
    const size_t originalSourceCount = mgr.sources.size();
    mgr.httpsResponse.rc = -1;
    mgr.ftpResponse.rc = -1;

    const int rc = mgr.refreshRemoteSourceConfiguration();
    require(rc != 0, "both transports failing returns nonzero");
    require(mgr.attempts.size() == 2,
            "both HTTPS and FTP attempted when both fail");
    if (mgr.attempts.size() == 2) {
        require(mgr.attempts[0].type == "HTTPS",
                "HTTPS attempted first when both fail");
        require(mgr.attempts[1].type == "FTP",
                "FTP attempted second when both fail");
    }
    require(mgr.lastTransferResult() == rc,
            "last transfer result reflects failure code");
    require(mgr.lastTransferSourceType() == "FTP",
            "last transfer state keeps FTP attempt for failure hint");
    require(mgr.lastTransferSourceHost() == "ftp.crosswire.org",
            "last transfer host is FTP fallback host");
    require(mgr.lastTransferPath() == "masterRepoList.conf",
            "last transfer path is masterRepoList.conf");
    require(!mgr.lastTransferWasDirectory(),
            "master list transfer is not a directory transfer");
    const std::string summary =
        verdad::transferErrorSummary(rc, mgr.lastTransferSourceType());
    require(containsCaseInsensitive(summary, "ftp"),
            "failure summary includes FTP hint");
    require(mgr.sources.size() == originalSourceCount,
            "existing source count unchanged after total failure");
    const sword::InstallSource* crosswire =
        findSource(mgr.sources, "CrossWire");
    require(crosswire != nullptr,
            "existing CrossWire source survives total failure");
    if (crosswire) {
        require(bufText(crosswire->type) == "FTP",
                "existing CrossWire remains FTP after total failure");
        require(bufText(crosswire->uid) == "20081216195754",
                "existing CrossWire keeps old uid after total failure");
    }
    require(readBinary(fixture.confFile) == originalText,
            "InstallMgr.conf unchanged after total failure");
}

void testRefreshSourceListRejectsInvalidList() {
    {
        TempDir temp("source-list-invalid-fallback");
        const MasterListFixturePaths fixture = makeMasterListFixture(temp);
        writeDefaultMasterListConf(fixture);

        TestMasterListInstallMgr mgr(fixture.installPath.c_str());
        mgr.setUserDisclaimerConfirmed(true);
        requireSuccessResponse(mgr.httpsResponse, "not a master repo list\n");
        requireSuccessResponse(mgr.ftpResponse, kMasterRepoFixture);

        const int rc = mgr.refreshRemoteSourceConfiguration();
        require(rc == 0,
                "invalid HTTPS list falls back to valid FTP list");
        require(mgr.attempts.size() == 2,
                "invalid HTTPS list triggers FTP attempt");
        if (mgr.attempts.size() == 2) {
            require(mgr.attempts[0].type == "HTTPS",
                    "HTTPS invalid list attempted first");
            require(mgr.attempts[1].type == "FTP",
                    "FTP attempted after invalid HTTPS content");
        }
        const sword::InstallSource* crosswire =
            findSource(mgr.sources, "CrossWire");
        require(crosswire != nullptr,
                "CrossWire loaded after invalid HTTPS fallback");
        if (crosswire) {
            require(bufText(crosswire->type) == "HTTPS",
                    "CrossWire type after invalid HTTPS fallback");
            require(bufText(crosswire->uid) == "20220529224400",
                    "CrossWire uid after invalid HTTPS fallback");
        }
    }
    {
        TempDir temp("source-list-both-invalid");
        const MasterListFixturePaths fixture = makeMasterListFixture(temp);
        writeDefaultMasterListConf(fixture);
        const std::string originalText = readBinary(fixture.confFile);

        TestMasterListInstallMgr mgr(fixture.installPath.c_str());
        mgr.setUserDisclaimerConfirmed(true);
        requireSuccessResponse(mgr.httpsResponse, "garbage list\n");
        requireSuccessResponse(mgr.ftpResponse, "");

        const int rc = mgr.refreshRemoteSourceConfiguration();
        require(rc == verdad::kTransferErrorInvalidMetadata,
                "both invalid master lists return invalid metadata");
        require(mgr.attempts.size() == 2,
                "both invalid master lists try HTTPS then FTP");
        require(mgr.lastTransferResult() ==
                    verdad::kTransferErrorInvalidMetadata,
                "last transfer result invalid metadata after both invalid");
        require(mgr.lastTransferSourceType() == "FTP",
                "last transfer type is FTP after both invalid");
        const sword::InstallSource* crosswire =
            findSource(mgr.sources, "CrossWire");
        require(crosswire != nullptr,
                "existing CrossWire source survives invalid lists");
        if (crosswire) {
            require(bufText(crosswire->type) == "FTP",
                    "existing CrossWire stays FTP after invalid lists");
            require(bufText(crosswire->uid) == "20081216195754",
                    "existing CrossWire keeps old uid after invalid lists");
        }
        require(readBinary(fixture.confFile) == originalText,
                "InstallMgr.conf unchanged after both invalid lists");
    }
}

void testRefreshSourceListUpdatesCaptionByUid() {
    TempDir temp("source-list-caption-update");
    const MasterListFixturePaths fixture = makeMasterListFixture(temp);
    writeInstallConfSources(
        fixture.installPath,
        {{"FTPSource",
          "Old CrossWire|ftp.crosswire.org|/pub/sword/raw|||20220529224400"},
         {"DIRSource", fixture.dirLineOne},
         {"DIRSource", fixture.dirLineTwo}});

    TestMasterListInstallMgr mgr(fixture.installPath.c_str());
    mgr.setUserDisclaimerConfirmed(true);
    requireSuccessResponse(mgr.httpsResponse, kMasterRepoFixture);

    const int rc = mgr.refreshRemoteSourceConfiguration();
    require(rc == 0, "caption update refresh returns 0");
    require(mgr.sources.count(sword::SWBuf("Old CrossWire")) == 0,
            "old caption key removed after uid match");
    require(mgr.sources.count(sword::SWBuf("CrossWire")) == 1,
            "new caption inserted once after uid match");
    require(allSourcesValid(mgr.sources),
            "no dangling or null source pointers after caption update");

    const sword::InstallSource* crosswire =
        findSource(mgr.sources, "CrossWire");
    require(crosswire != nullptr, "renamed CrossWire source is present");
    if (crosswire) {
        require(bufText(crosswire->caption) == "CrossWire",
                "renamed source caption updated");
        require(bufText(crosswire->type) == "HTTPS",
                "renamed source type updated to HTTPS");
        require(bufText(crosswire->source) == "crosswire.org",
                "renamed source host updated");
        require(bufText(crosswire->directory) == "/ftpmirror/pub/sword/raw",
                "renamed source directory updated");
        require(bufText(crosswire->uid) == "20220529224400",
                "renamed source uid preserved");
    }

    const std::string text = readBinary(fixture.confFile);
    require(!contains(text, "Old CrossWire"),
            "old caption removed from InstallMgr.conf");
    require(countSourceConfCaption(text, "Old CrossWire") == 0,
            "old caption appears zero times in InstallMgr.conf");
    require(countSourceConfCaption(text, "CrossWire") == 2,
            "new caption appears for HTTPS head and FTP fallback");
    require(containsExactLine(
                text,
                "HTTPSPackagePreference=CrossWire|crosswire.org|/ftpmirror/pub/sword/raw|||20220529224400"),
            "updated HTTPS CrossWire line written once");
    require(containsExactLine(
                text,
                "FTPSource=CrossWire|ftp.crosswire.org|/pub/sword/raw|||20081216195754"),
            "CrossWire FTP fallback line written once");
    require(containsExactLine(text, "DIRSource=" + fixture.dirLineOne),
            "first DIRSource preserved after caption update");
    require(containsExactLine(text, "DIRSource=" + fixture.dirLineTwo),
            "second DIRSource preserved after caption update");
}

void testRefreshSourceListFromBundledFile() {
    TempDir temp("source-list-bundled");
    const MasterListFixturePaths fixture = makeMasterListFixture(temp);
    writeDefaultMasterListConf(fixture);
    const std::filesystem::path bundledPath =
        temp.path / "bundled-masterRepoList.conf";
    writeFile(bundledPath, kMasterRepoFixture);

    TestMasterListInstallMgr mgr(fixture.installPath.c_str());
    mgr.setUserDisclaimerConfirmed(true);
    mgr.setMasterRepoListPath(bundledPath.string());
    requireSuccessResponse(mgr.httpsResponse, "network must not be used");
    requireSuccessResponse(mgr.ftpResponse, "network must not be used");
    const int rc = mgr.refreshRemoteSourceConfiguration();
    require(rc == 0, "bundled master list refresh returns 0");
    require(mgr.attempts.empty(),
            "bundled master list does not use the network");
    require(readBinary(fixture.installPath + "/masterRepoList.conf") ==
                kMasterRepoFixture,
            "bundled master list copied to private path");
    const sword::InstallSource* crosswire =
        findSource(mgr.sources, "CrossWire");
    require(crosswire != nullptr && crosswire->chainedSource != nullptr,
            "bundled master list creates fallback chain");
    if (crosswire && crosswire->chainedSource) {
        require(bufText(crosswire->chainedSource->type) == "FTP",
                "bundled CrossWire chain includes FTP fallback");
    }

    TempDir missingTemp("source-list-missing-bundled");
    const MasterListFixturePaths missingFixture =
        makeMasterListFixture(missingTemp);
    writeDefaultMasterListConf(missingFixture);
    TestMasterListInstallMgr missingMgr(missingFixture.installPath.c_str());
    missingMgr.setUserDisclaimerConfirmed(true);
    missingMgr.setMasterRepoListPath(
        (missingTemp.path / "missing-masterRepoList.conf").string());
    requireSuccessResponse(missingMgr.httpsResponse, kMasterRepoFixture);
    const int missingRc = missingMgr.refreshRemoteSourceConfiguration();
    require(missingRc == 0,
            "missing bundled list falls back to remote list");
    require(missingMgr.attempts.size() == 1 &&
                missingMgr.attempts[0].type == "HTTPS",
            "remote fallback uses HTTPS first");
}

void testShippedMasterRepoList() {
#ifndef VERDAD_SHIPPED_MASTER_REPO_LIST_PATH
    require(false, "VERDAD_SHIPPED_MASTER_REPO_LIST_PATH is defined");
#else
    const std::string text = readBinary(VERDAD_SHIPPED_MASTER_REPO_LIST_PATH);
    require(!text.empty(), "shipped master list is readable");
    const auto parsed = verdad::parseMasterRepoList(text);
    require(!parsed.empty(), "shipped master list parses");

    auto selected = verdad::selectPreferredMasterEntries(parsed);
    for (auto& entry : selected) {
        if (!entry.remove) verdad::preferSecureTransport(entry);
    }

    auto findCaption = [&](const std::string& caption)
        -> const verdad::MasterRepoEntry* {
        for (const auto& entry : selected) {
            if (!entry.remove && entry.caption == caption) return &entry;
        }
        return nullptr;
    };

    for (const std::string& caption :
         verdad::defaultEnabledMasterRepoCaptions()) {
        require(findCaption(caption) != nullptr,
                "shipped master list contains default caption: " + caption);
    }

    for (const auto& entry : selected) {
        if (entry.remove) continue;
        require(entry.type == "HTTPS" || entry.type == "HTTP",
                "shipped primary entry uses HTTP(S): " + entry.caption);
    }

    const auto* crosswire = findCaption("CrossWire");
    require(crosswire != nullptr && crosswire->type == "HTTPS" &&
                crosswire->source == "crosswire.org" &&
                crosswire->directory == "/ftpmirror/pub/sword/raw",
            "shipped CrossWire uses HTTPS ftpmirror");
    require(crosswire != nullptr &&
                findFallbackByUid(*crosswire, "20081216195754") != nullptr,
            "shipped CrossWire has FTP fallback");

    const auto* own = findCaption("Verdad");
    require(own != nullptr && own->type == "HTTPS" &&
                own->source == "www.mcknight-instruments.com" &&
                own->directory == "/sword",
            "shipped Verdad source uses HTTPS");

    const auto* xiphos = findCaption("Xiphos");
    require(xiphos != nullptr && xiphos->type == "HTTP" &&
                xiphos->source == "ftp.xiphos.org" &&
                xiphos->directory == "/pub/xiphos",
            "shipped Xiphos uses HTTP endpoint");
    require(xiphos != nullptr &&
                findFallbackByUid(*xiphos, "20090514005900") != nullptr,
            "shipped Xiphos has FTP fallback");

    const auto* ebible = findCaption("eBible.org");
    require(ebible != nullptr && ebible->type == "HTTPS" &&
                ebible->source == "ebible.org" &&
                ebible->directory == "/sword",
            "shipped eBible.org uses HTTPS");
    require(ebible != nullptr && !ebible->fallbacks.empty() &&
                ebible->fallbacks[0].type == "FTP",
            "shipped eBible.org has FTP fallback");

    const auto* ibt = findCaption("IBT");
    require(ibt != nullptr && ibt->type == "HTTPS" &&
                ibt->source == "ibt.org.ru" &&
                ibt->directory == "/ftpmirror/pub/modsword/raw",
            "shipped IBT uses HTTPS");
    if (ibt) {
        bool hasFtpFallback = false;
        bool hasHttpsDirectoryFallback = false;
        for (const auto& fallback : ibt->fallbacks) {
            if (fallback.type == "FTP") hasFtpFallback = true;
            if (fallback.type == "HTTPS" &&
                !fallback.explicitPreference) {
                hasHttpsDirectoryFallback = true;
            }
        }
        require(hasFtpFallback, "shipped IBT keeps FTP fallback");
        require(hasHttpsDirectoryFallback,
                "shipped IBT keeps HTTPS directory fallback");
    }

    const auto* step = findCaption("STEP Bible");
    require(step != nullptr && step->type == "HTTPS" &&
                step->source == "public.modules.stepbible.org" &&
                step->directory == "/catalog",
            "shipped STEP Bible uses HTTPS catalog");
    if (step) {
        // The packages are at https://public.modules.stepbible.org/packages/.
        bool hasPackages = false;
        for (const auto& fallback : step->fallbacks) {
            if (fallback.type == "HTTPS" && !fallback.explicitPreference &&
                fallback.source == "public.modules.stepbible.org" &&
                (fallback.directory.empty() || fallback.directory == "/")) {
                hasPackages = true;
            }
        }
        require(hasPackages, "shipped STEP Bible finds packages beside the catalog");
    }
    require(findCaption("CrossWire Experimental") != nullptr,
            "shipped list includes CrossWire Experimental");

    // Verify the full list round-trips through InstallMgr.conf with chains.
    TempDir temp("source-list-shipped");
    const std::string installPath = (temp.path / "InstallMgr").string();
    TestMasterListInstallMgr mgr(installPath.c_str());
    mgr.setUserDisclaimerConfirmed(true);
    mgr.setMasterRepoListPath(VERDAD_SHIPPED_MASTER_REPO_LIST_PATH);
    require(mgr.refreshRemoteSourceConfiguration() == 0,
            "shipped master list populates InstallMgr");
    require(mgr.attempts.empty(),
            "shipped master list population needs no network");

    const sword::InstallSource* liveCrosswire =
        findSource(mgr.sources, "CrossWire");
    require(liveCrosswire != nullptr && liveCrosswire->packagePreference &&
                liveCrosswire->chainedSource != nullptr &&
                bufText(liveCrosswire->chainedSource->type) == "FTP",
            "shipped CrossWire chain round-trips as HTTPS->FTP");

    const sword::InstallSource* liveXiphos =
        findSource(mgr.sources, "Xiphos");
    require(liveXiphos != nullptr && liveXiphos->packagePreference &&
                liveXiphos->chainedSource != nullptr &&
                bufText(liveXiphos->chainedSource->type) == "FTP",
            "shipped Xiphos chain round-trips as HTTP->FTP");

    const sword::InstallSource* liveIbt = findSource(mgr.sources, "IBT");
    require(liveIbt != nullptr && liveIbt->packagePreference &&
                liveIbt->chainedSource != nullptr,
            "shipped IBT chain round-trips");
    if (liveIbt && liveIbt->chainedSource) {
        const sword::InstallSource* second = liveIbt->chainedSource;
        require(bufText(second->type) == "FTP" &&
                    second->chainedSource != nullptr &&
                    bufText(second->chainedSource->type) == "HTTPS" &&
                    !second->chainedSource->packagePreference,
                "shipped IBT chain round-trips as HTTPS package->FTP->HTTPS directory");
    }
#endif
}

}  // namespace

int main() {
    testParseMasterRepoList();
    testSelectPreferredMasterEntries();
    testParseRejectsUnsafeUid();
    testIsSupportedRemoteSourceType();
    testIsInsecureRemoteSourceType();
    testPreferSecureTransport();
    testDefaultEnabledMasterRepoCaptions();
    testSourceMetadataLooksUsable();
    testValidateMetadataArchive();
    testTransferErrorHelpers();
    testRefreshRemoteSourceChainFallback();
    testRefreshRestoresCacheOnFailure();
    testRefreshRejectsCorruptArchiveAndRestoresCache();
    testRefreshExtractsValidArchive();
    testRefreshFallsBackToDirectoryTransfer();
    testRefreshHandlesMissingCache();
    testRefreshRecoversInterruptedBackup();
    testRefreshRejectsUnsafeUid();
    testSaveInstallConfPreservingLocalSources();
    testRefreshSourceListOverHttps();
    testRefreshSourceListFallsBackToFtp();
    testRefreshSourceListBothTransportsFail();
    testRefreshSourceListRejectsInvalidList();
    testRefreshSourceListUpdatesCaptionByUid();
    testRefreshSourceListFromBundledFile();
    testShippedMasterRepoList();

    if (failures != 0) {
        std::cerr << failures << " module manager test(s) failed.\n";
        return 1;
    }
    std::cout << "All module manager tests passed.\n";
    return 0;
}
