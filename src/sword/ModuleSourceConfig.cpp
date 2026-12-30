#include "sword/ModuleSourceConfig.h"

#include "app/Translations.h"

#include <zlib.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace verdad {

namespace {

std::string trim(const std::string& text) {
    size_t begin = 0;
    size_t end = text.size();
    while (begin < end &&
           std::isspace(static_cast<unsigned char>(text[begin]))) {
        ++begin;
    }
    while (end > begin &&
           std::isspace(static_cast<unsigned char>(text[end - 1]))) {
        --end;
    }
    return text.substr(begin, end - begin);
}

bool splitFirst(const std::string& text, char delimiter, std::string& left,
                std::string& right) {
    const size_t pos = text.find(delimiter);
    if (pos == std::string::npos) return false;
    left = text.substr(0, pos);
    right = text.substr(pos + 1);
    return true;
}

std::vector<std::string> splitPreservingEmpty(const std::string& text,
                                              char delimiter) {
    std::vector<std::string> fields;
    size_t start = 0;
    while (true) {
        const size_t pos = text.find(delimiter, start);
        if (pos == std::string::npos) {
            fields.push_back(text.substr(start));
            break;
        }
        fields.push_back(text.substr(start, pos - start));
        start = pos + 1;
    }
    return fields;
}

bool isFtpType(const std::string& type) {
    return type == "FTP";
}

bool betterMasterEntry(const MasterRepoEntry& candidate,
                       const MasterRepoEntry& current) {
    if (candidate.explicitPreference != current.explicitPreference) {
        return candidate.explicitPreference;
    }
    if (isFtpType(candidate.type) != isFtpType(current.type)) {
        return !isFtpType(candidate.type);
    }
    if (candidate.uid != current.uid) {
        return candidate.uid > current.uid;
    }
    return false;
}

bool sameMasterTransport(const MasterRepoEntry& left,
                           const MasterRepoEntry& right) {
    return left.type == right.type &&
           left.source == right.source &&
           left.directory == right.directory &&
           left.explicitPreference == right.explicitPreference;
}

int fallbackPriority(const MasterRepoEntry& entry) {
    if (entry.type == "FTP") return 0;
    if (entry.type == "HTTP") return 1;
    if (entry.type == "HTTPS") return 2;
    return 3;
}

void normalizeMasterRepoFallbacks(MasterRepoEntry& entry) {
    std::vector<MasterRepoEntry> cleaned;
    for (MasterRepoEntry fallback : entry.fallbacks) {
        if (fallback.remove || fallback.type.empty() ||
            fallback.source.empty()) {
            continue;
        }
        if (fallback.caption.empty()) fallback.caption = entry.caption;
        if (sameMasterTransport(entry, fallback)) continue;
        bool duplicate = false;
        for (const MasterRepoEntry& existing : cleaned) {
            if (sameMasterTransport(existing, fallback)) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate) cleaned.push_back(std::move(fallback));
    }

    std::sort(cleaned.begin(), cleaned.end(),
              [](const MasterRepoEntry& left,
                 const MasterRepoEntry& right) {
                  const int leftPriority = fallbackPriority(left);
                  const int rightPriority = fallbackPriority(right);
                  if (leftPriority != rightPriority) {
                      return leftPriority < rightPriority;
                  }
                  return left.uid > right.uid;
              });
    entry.fallbacks = std::move(cleaned);
}

bool readExact(gzFile gz, unsigned char* buffer, size_t length) {
    size_t total = 0;
    while (total < length) {
        const int got = gzread(
            gz, buffer + total,
            static_cast<unsigned int>(
                std::min<size_t>(length - total, 1u << 20)));
        if (got <= 0) return false;
        total += static_cast<size_t>(got);
    }
    return true;
}

bool isZeroBlock(const unsigned char* block) {
    for (size_t i = 0; i < 512; ++i) {
        if (block[i] != 0) return false;
    }
    return true;
}

std::string headerString(const unsigned char* header, size_t offset,
                         size_t length) {
    size_t end = 0;
    while (end < length && header[offset + end] != 0) ++end;
    return std::string(reinterpret_cast<const char*>(header + offset), end);
}

bool parseOctalField(const unsigned char* field, size_t length,
                     uint64_t& value) {
    size_t i = 0;
    while (i < length && (field[i] == ' ' || field[i] == 0)) ++i;
    if (i >= length) return false;

    if ((field[i] & 0x80u) != 0) {
        uint64_t result = static_cast<uint64_t>(field[i] & 0x7fu);
        for (++i; i < length; ++i) {
            result = (result << 8) | static_cast<uint64_t>(field[i]);
        }
        value = result;
        return true;
    }

    uint64_t result = 0;
    bool any = false;
    while (i < length && field[i] >= '0' && field[i] <= '7') {
        any = true;
        result = (result << 3) | static_cast<uint64_t>(field[i] - '0');
        ++i;
    }
    if (!any) return false;
    while (i < length && (field[i] == ' ' || field[i] == 0)) ++i;
    if (i != length) return false;
    value = result;
    return true;
}

bool validateArchivePath(const std::string& path, std::string& reason) {
    if (path.empty()) {
        reason = "archive entry has an empty path";
        return false;
    }
    if (path[0] == '/' || path[0] == '\\') {
        reason = "archive entry uses an absolute path";
        return false;
    }
    if (path.size() >= 2 && std::isalpha(static_cast<unsigned char>(path[0])) &&
        path[1] == ':') {
        reason = "archive entry uses an absolute path";
        return false;
    }

    size_t start = 0;
    while (start <= path.size()) {
        const size_t slash = path.find_first_of("/\\", start);
        const std::string component =
            slash == std::string::npos
                ? path.substr(start)
                : path.substr(start, slash - start);
        if (component == "..") {
            reason = "archive entry contains a parent traversal component";
            return false;
        }
        if (slash == std::string::npos) break;
        start = slash + 1;
    }

    if (path.compare(0, 7, "mods.d/") != 0) {
        reason = "archive entry is outside mods.d";
        return false;
    }
    return true;
}

bool hasConfExtension(const std::string& name) {
    return name.size() > 5 &&
           name.compare(name.size() - 5, 5, ".conf") == 0;
}

std::string normalizeType(const std::string& type) {
    std::string result = trim(type);
    std::transform(result.begin(), result.end(), result.begin(),
                   [](unsigned char c) {
                       return static_cast<char>(std::toupper(c));
                   });
    return result;
}

bool isFtpProtocol(const std::string& protocol) {
    std::string lowered = trim(protocol);
    std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                   [](unsigned char c) {
                       return static_cast<char>(std::tolower(c));
                   });
    return lowered == "ftp";
}

}  // namespace

bool isSafeSourceUid(const std::string& uid) {
    if (uid.empty() || uid == "." || uid == "..") return false;
    if (uid.find('/') != std::string::npos) return false;
    if (uid.find('\\') != std::string::npos) return false;
    return true;
}

bool isSupportedRemoteSourceType(const std::string& type) {
    const std::string normalized = normalizeType(type);
    return normalized == "FTP" || normalized == "HTTP" || normalized == "HTTPS";
}

bool isInsecureRemoteSourceType(const std::string& type) {
    const std::string normalized = normalizeType(type);
    return normalized == "HTTP" || normalized == "FTP";
}

std::vector<MasterRepoEntry> parseMasterRepoList(const std::string& text) {
    std::vector<MasterRepoEntry> entries;
    std::string line;
    std::vector<std::string> lines;
    {
        size_t start = 0;
        while (start <= text.size()) {
            const size_t newline = text.find('\n', start);
            if (newline == std::string::npos) {
                lines.push_back(text.substr(start));
                break;
            }
            lines.push_back(text.substr(start, newline - start));
            start = newline + 1;
        }
    }

    for (const std::string& rawLine : lines) {
        line = trim(rawLine);
        if (line.empty()) continue;
        if (line[0] == '#') continue;
        if (line.front() == '[' && line.back() == ']') continue;

        std::string uidKey;
        std::string rest;
        if (!splitFirst(line, '=', uidKey, rest)) continue;
        uidKey = trim(uidKey);
        rest = trim(rest);
        if (uidKey.empty() || rest.empty()) continue;
        if (!isSafeSourceUid(uidKey)) continue;

        if (rest == "REMOVE") {
            MasterRepoEntry entry;
            entry.uid = uidKey;
            entry.remove = true;
            entries.push_back(std::move(entry));
            continue;
        }

        std::string token;
        std::string confEnt;
        if (!splitFirst(rest, '=', token, confEnt)) continue;
        token = trim(token);
        confEnt = trim(confEnt);

        std::string type;
        bool explicitPreference = false;
        if (token == "FTPSource") {
            type = "FTP";
        } else if (token == "HTTPSource") {
            type = "HTTP";
        } else if (token == "HTTPSSource") {
            type = "HTTPS";
        } else if (token == "HTTPSPackagePreference") {
            type = "HTTPS";
            explicitPreference = true;
        } else if (token == "HTTPPackagePreference") {
            type = "HTTP";
            explicitPreference = true;
        } else {
            continue;
        }

        const std::vector<std::string> fields =
            splitPreservingEmpty(confEnt, '|');
        MasterRepoEntry entry;
        entry.uid = uidKey;
        entry.type = type;
        entry.explicitPreference = explicitPreference;
        if (!fields.empty()) entry.caption = trim(fields[0]);
        if (fields.size() > 1) entry.source = trim(fields[1]);
        if (fields.size() > 2) entry.directory = trim(fields[2]);
        if (fields.size() > 3) entry.username = trim(fields[3]);
        if (fields.size() > 4) entry.pass = trim(fields[4]);
        if (entry.caption.empty() || entry.source.empty()) continue;
        entries.push_back(std::move(entry));
    }
    return entries;
}

std::vector<MasterRepoEntry> selectPreferredMasterEntries(
    std::vector<MasterRepoEntry> entries) {
    std::vector<MasterRepoEntry> selected;
    for (const MasterRepoEntry& rawEntry : entries) {
        MasterRepoEntry entry = rawEntry;
        entry.fallbacks.clear();
        if (entry.remove) {
            selected.push_back(entry);
            continue;
        }

        size_t existing = selected.size();
        for (size_t i = 0; i < selected.size(); ++i) {
            if (!selected[i].remove && selected[i].caption == entry.caption) {
                existing = i;
                break;
            }
        }
        if (existing == selected.size()) {
            selected.push_back(entry);
            continue;
        }

        if (betterMasterEntry(entry, selected[existing])) {
            MasterRepoEntry previousPrimary = selected[existing];
            previousPrimary.fallbacks.clear();
            entry.fallbacks = selected[existing].fallbacks;
            entry.fallbacks.push_back(std::move(previousPrimary));
            normalizeMasterRepoFallbacks(entry);
            selected[existing] = std::move(entry);
        } else {
            selected[existing].fallbacks.push_back(std::move(entry));
            normalizeMasterRepoFallbacks(selected[existing]);
        }
    }
    return selected;
}

void preferSecureTransport(MasterRepoEntry& entry) {
    if (entry.type != "FTP") return;

    const MasterRepoEntry original = entry;
    bool changed = false;

    if (entry.source == "ftp.crosswire.org" &&
        entry.directory.compare(0, 5, "/pub/") == 0) {
        entry.type = "HTTPS";
        entry.source = "crosswire.org";
        entry.directory = "/ftpmirror" + entry.directory;
        changed = true;
    } else if (entry.source == "ftp.ebible.org" &&
               (entry.directory == "/sword" ||
                entry.directory == "/pub/sword")) {
        entry.type = "HTTPS";
        entry.source = "ebible.org";
        entry.directory = "/sword";
        changed = true;
    } else if (entry.source == "ftp.xiphos.org" &&
               entry.directory == "/pub/xiphos") {
        entry.type = "HTTP";
        changed = true;
    } else if (entry.source == "ftp.ibt.org.ru" &&
               entry.directory == "/pub/modsword/raw") {
        entry.type = "HTTPS";
        entry.source = "ibt.org.ru";
        entry.directory = "/ftpmirror/pub/modsword/raw";
        changed = true;
    } else if (entry.source == "ftp.stepbible.org" &&
               entry.directory == "/pub/sword") {
        entry.type = "HTTPS";
        entry.source = "public.modules.stepbible.org";
        entry.directory = "/catalog";
        changed = true;
    }

    if (changed) {
        // Keep the original FTP endpoint as a fallback for networks where
        // the secure/primary transport is unavailable.
        MasterRepoEntry fallback = original;
        fallback.fallbacks.clear();
        entry.fallbacks.push_back(std::move(fallback));
        normalizeMasterRepoFallbacks(entry);
    }
}

const std::vector<std::string>& defaultEnabledMasterRepoCaptions() {
    static const std::vector<std::string> captions = {"CrossWire", "Verdad", "Xiphos"};
    return captions;
}

bool showNewDefaultSources(std::vector<std::string>& shown, std::vector<std::string>& known) {
    bool changed = false;
    for (const std::string& caption : defaultEnabledMasterRepoCaptions()) {
        if (std::find(known.begin(), known.end(), caption) != known.end()) continue;
        known.push_back(caption);
        shown.push_back(caption);
        changed = true;
    }
    return changed;
}

bool sourceMetadataLooksUsable(const std::string& uidDir, size_t* confCount,
                               std::string* reason) {
    auto fail = [&](const std::string& message) {
        if (confCount) *confCount = 0;
        if (reason) *reason = message;
        return false;
    };
    if (confCount) *confCount = 0;
    if (uidDir.empty()) return fail("source directory path is empty");

    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path modsDir = fs::path(uidDir) / "mods.d";
    if (!fs::is_directory(modsDir, ec) || ec) {
        return fail("mods.d directory is missing");
    }

    size_t count = 0;
    fs::directory_iterator iterator(modsDir, ec);
    if (ec) return fail("unable to read mods.d directory");
    const fs::directory_iterator end;
    for (; iterator != end; iterator.increment(ec)) {
        if (ec) return fail("unable to iterate mods.d directory");
        const fs::directory_entry& entry = *iterator;
        std::error_code entryEc;
        if (!entry.is_regular_file(entryEc) || entryEc) continue;
        const std::string name = entry.path().filename().string();
        if (name == "globals.conf") continue;
        if (!hasConfExtension(name)) continue;
        const uintmax_t size = fs::file_size(entry.path(), entryEc);
        if (entryEc) continue;
        if (size > 0) ++count;
    }

    if (confCount) *confCount = count;
    if (count == 0) {
        if (reason) {
            *reason = "mods.d contains no non-empty module configuration files";
        }
        return false;
    }
    if (reason) reason->clear();
    return true;
}

bool validateMetadataArchive(const std::string& archivePath,
                             size_t* expectedConfCount, std::string* reason) {
    auto fail = [&](const std::string& message) {
        if (expectedConfCount) *expectedConfCount = 0;
        if (reason) *reason = message;
        return false;
    };
    if (expectedConfCount) *expectedConfCount = 0;

    gzFile gz = gzopen(archivePath.c_str(), "rb");
    if (!gz) return fail("unable to open metadata archive");

    size_t validConfCount = 0;
    bool ok = true;
    bool foundEnd = false;
    std::string failReason;
    unsigned char header[512];

    while (ok && !foundEnd) {
        if (!readExact(gz, header, sizeof(header))) {
            int errnum = 0;
            const char* err = gzerror(gz, &errnum);
            if (errnum != Z_OK && err && *err) {
                failReason = std::string("gzip stream error: ") + err;
            } else {
                failReason =
                    "archive is truncated or missing end-of-archive blocks";
            }
            ok = false;
            break;
        }

        if (isZeroBlock(header)) {
            unsigned char second[512];
            if (!readExact(gz, second, sizeof(second)) ||
                !isZeroBlock(second)) {
                failReason =
                    "archive is missing a complete end-of-archive marker";
                ok = false;
                break;
            }

            unsigned char extra[512];
            while (true) {
                const int got = gzread(gz, extra, sizeof(extra));
                if (got < 0) {
                    failReason = "gzip read failed after archive trailer";
                    ok = false;
                    break;
                }
                if (got == 0) break;
                for (int i = 0; i < got; ++i) {
                    if (extra[i] != 0) {
                        failReason =
                            "unexpected data after end-of-archive trailer";
                        ok = false;
                        break;
                    }
                }
                if (!ok) break;
            }
            if (!ok) break;

            int errnum = 0;
            const char* err = gzerror(gz, &errnum);
            if (errnum != Z_OK) {
                failReason = std::string("gzip stream error: ") +
                             (err ? err : "unknown error");
                ok = false;
                break;
            }
            if (!gzeof(gz)) {
                failReason = "gzip stream did not reach a clean EOF";
                ok = false;
                break;
            }
            foundEnd = true;
            break;
        }

        uint64_t storedChecksum = 0;
        if (!parseOctalField(header + 148, 8, storedChecksum)) {
            failReason = "invalid tar header checksum field";
            ok = false;
            break;
        }
        unsigned int unsignedSum = 0;
        long long signedSum = 0;
        for (size_t i = 0; i < 512; ++i) {
            const unsigned char raw =
                (i >= 148 && i < 156)
                    ? static_cast<unsigned char>(' ')
                    : header[i];
            unsignedSum += raw;
            signedSum += static_cast<signed char>(raw);
        }
        if (storedChecksum != static_cast<uint64_t>(unsignedSum) &&
            !(signedSum >= 0 &&
              storedChecksum == static_cast<uint64_t>(signedSum))) {
            failReason = "invalid tar header checksum";
            ok = false;
            break;
        }

        std::string name = headerString(header, 0, 100);
        const std::string prefix = headerString(header, 345, 155);
        if (!prefix.empty()) name = prefix + "/" + name;

        const char typeflag = static_cast<char>(header[156]);
        if (typeflag != '0' && typeflag != '\0' && typeflag != '5') {
            failReason = "unsupported tar entry type";
            ok = false;
            break;
        }

        uint64_t entrySize = 0;
        if (!parseOctalField(header + 124, 12, entrySize)) {
            failReason = "invalid tar entry size";
            ok = false;
            break;
        }
        if (typeflag == '5' && entrySize != 0) {
            failReason = "invalid tar directory entry size";
            ok = false;
            break;
        }

        std::string pathReason;
        if (!validateArchivePath(name, pathReason)) {
            failReason = pathReason;
            ok = false;
            break;
        }

        const uint64_t dataBlocks = (entrySize + 511) / 512;
        for (uint64_t block = 0; block < dataBlocks; ++block) {
            unsigned char data[512];
            if (!readExact(gz, data, sizeof(data))) {
                failReason = "tar entry data is truncated";
                ok = false;
                break;
            }
        }
        if (!ok) break;

        if ((typeflag == '0' || typeflag == '\0') && entrySize > 0) {
            const size_t slash = name.find_last_of('/');
            if (slash == 6) {
                const std::string basename =
                    name.substr(slash + 1);
                if (basename != "globals.conf" &&
                    hasConfExtension(basename)) {
                    ++validConfCount;
                }
            }
        }
    }

    gzclose(gz);

    if (!ok) return fail(failReason);
    if (!foundEnd) return fail("archive is missing end-of-archive blocks");
    if (validConfCount == 0) {
        return fail("archive contains no module configuration files");
    }
    if (expectedConfCount) *expectedConfCount = validConfCount;
    if (reason) reason->clear();
    return true;
}

std::string transferErrorSummary(int rc, const std::string& protocol) {
    std::string message;
    switch (rc) {
    case -1:
        message = tr("The download failed. The server could not be reached, the requested file "
                     "was missing, or the server returned an error.");
        break;
    case -2:
        message = tr("A timeout occurred while contacting the remote source.");
        break;
    case -3:
        message = tr("The download was cancelled.");
        break;
    case kTransferErrorInvalidMetadata:
        message = tr("The downloaded source metadata was invalid or empty.");
        break;
    default:
        message = tr("The remote transfer failed with error code {number}.",
                     {{"number", std::to_string(rc)}});
        break;
    }
    if ((rc == -1 || rc == -2) && isFtpProtocol(protocol)) {
        message += " ";
        message += tr("FTP data connections may be blocked on this network; try an HTTPS source "
                      "instead.");
    }
    return message;
}

std::string transferErrorBrief(int rc) {
    switch (rc) {
    case kTransferErrorInvalidMetadata:
        return tr("invalid source metadata");
    case -3:
        return tr("cancelled");
    case -2:
        return tr("timeout");
    case -1:
        return tr("download failed");
    default:
        return tr("error {number}", {{"number", std::to_string(rc)}});
    }
}

}  // namespace verdad
