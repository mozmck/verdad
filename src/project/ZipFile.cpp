#include "project/ZipFile.h"

#include "app/Translations.h"
#include "project/FileUtils.h"

#include <zlib.h>

#include <algorithm>
#include <cstdint>
#include <ctime>
#include <limits>

namespace verdad {
namespace {

constexpr std::uint32_t kLocalMark = 0x04034b50;
constexpr std::uint32_t kCentralMark = 0x02014b50;
constexpr std::uint32_t kEndMark = 0x06054b50;
constexpr std::size_t kLocalSize = 30;
constexpr std::size_t kCentralSize = 46;
constexpr std::size_t kEndSize = 22;

constexpr unsigned kStored = 0;
constexpr unsigned kDeflated = 8;
constexpr unsigned kUtf8Names = 1u << 11;
constexpr unsigned kEncrypted = 1u;

// More than any project needs, but a damaged file can't use up the memory.
constexpr std::uint64_t kMostData = 1024u * 1024u * 1024u;

void put16(std::string& out, unsigned value) {
    out += static_cast<char>(value & 0xFF);
    out += static_cast<char>(value >> 8 & 0xFF);
}

void put32(std::string& out, std::uint32_t value) {
    put16(out, value & 0xFFFF);
    put16(out, value >> 16);
}

unsigned get16(const std::string& data, std::size_t at) {
    return static_cast<unsigned char>(data[at]) |
           static_cast<unsigned>(static_cast<unsigned char>(data[at + 1])) << 8;
}

std::uint32_t get32(const std::string& data, std::size_t at) {
    return get16(data, at) | static_cast<std::uint32_t>(get16(data, at + 2)) << 16;
}

std::uint32_t checksum(const std::string& data) {
    return static_cast<std::uint32_t>(
        crc32(0, reinterpret_cast<const Bytef*>(data.data()), static_cast<uInt>(data.size())));
}

/// Time in the form a zip file has: local, and exact to two seconds.
std::uint32_t zipTime() {
    const std::time_t now = std::time(nullptr);
    std::tm t{};
#ifdef _WIN32
    localtime_s(&t, &now);
#else
    localtime_r(&now, &t);
#endif
    const int year = std::max(80, t.tm_year);
    return static_cast<std::uint32_t>((year - 80) << 25 | (t.tm_mon + 1) << 21 |
                                      t.tm_mday << 16 | t.tm_hour << 11 | t.tm_min << 5 |
                                      t.tm_sec / 2);
}

/// The data compressed, or "" if that doesn't make it smaller.
std::string deflated(const std::string& data) {
    // Only functions that the zlib header of the SWORD library has, too.
    std::string out(data.size(), '\0');
    if (data.empty()) return out;
    z_stream stream{};
    // Negative: without the header that zlib adds outside of zip files.
    if (deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8,
                     Z_DEFAULT_STRATEGY) != Z_OK) {
        return "";
    }
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.data()));
    stream.avail_in = static_cast<uInt>(data.size());
    stream.next_out = reinterpret_cast<Bytef*>(&out[0]);
    stream.avail_out = static_cast<uInt>(out.size());
    const bool fits = deflate(&stream, Z_FINISH) == Z_STREAM_END;
    out.resize(fits ? stream.total_out : 0);
    deflateEnd(&stream);
    return out;
}

bool inflated(const std::string& data, std::size_t size, std::string& out) {
    z_stream stream{};
    if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) return false;
    out.resize(size + 1);  // room to notice that there is more than expected
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.data()));
    stream.avail_in = static_cast<uInt>(data.size());
    stream.next_out = reinterpret_cast<Bytef*>(&out[0]);
    stream.avail_out = static_cast<uInt>(out.size());
    const bool ok = inflate(&stream, Z_FINISH) == Z_STREAM_END && stream.total_out == size;
    inflateEnd(&stream);
    out.resize(size);
    return ok;
}

/// What a gzip file begins with, here with neither a name nor a time.
std::string gzipBeginning() {
    return std::string("\x1f\x8b\x08\0\0\0\0\0\0\xff", 10);
}

} // namespace

bool writeZip(const std::filesystem::path& path,
              const std::vector<ZipEntry>& entries,
              std::string& error) {
    std::string out;
    std::string central;
    const std::uint32_t time = zipTime();
    for (const auto& entry : entries) {
        if (entry.data.size() > kMostData) {
            error = tr("The file {file} is too big to send.", {{"file", entry.name}});
            return false;
        }
        const std::string packed = deflated(entry.data);
        const bool smaller = !packed.empty() && packed.size() < entry.data.size();
        const std::string& body = smaller ? packed : entry.data;
        if (out.size() + body.size() > kMostData) {
            error = tr("The project is too big to send in one file.");
            return false;
        }

        std::string common;
        put16(common, 20);  // the version needed to read it
        put16(common, kUtf8Names);
        put16(common, smaller ? kDeflated : kStored);
        put32(common, time);
        put32(common, checksum(entry.data));
        put32(common, static_cast<std::uint32_t>(body.size()));
        put32(common, static_cast<std::uint32_t>(entry.data.size()));
        put16(common, static_cast<unsigned>(entry.name.size()));
        put16(common, 0);  // no extra fields

        put32(central, kCentralMark);
        put16(central, 20);
        central += common;
        central.append(10, '\0');  // comment, disk and attributes
        put32(central, static_cast<std::uint32_t>(out.size()));
        central += entry.name;

        put32(out, kLocalMark);
        out += common + entry.name + body;
    }
    const auto start = static_cast<std::uint32_t>(out.size());
    out += central;
    put32(out, kEndMark);
    put32(out, 0);
    put16(out, static_cast<unsigned>(entries.size()));
    put16(out, static_cast<unsigned>(entries.size()));
    put32(out, static_cast<std::uint32_t>(central.size()));
    put32(out, start);
    put16(out, 0);
    return writeWholeFile(path, out, error);
}

bool readZip(const std::filesystem::path& path,
             const std::function<bool(const std::string& name)>& wanted,
             std::vector<ZipEntry>& out,
             std::string& error) {
    out.clear();
    std::string data;
    if (!readWholeFile(path, data, error)) return false;
    auto damaged = [&] {
        out.clear();
        error = tr("This zip file is damaged or isn't a zip file.");
        return false;
    };

    // The list of files is at the end, after which there may be a comment.
    if (data.size() < kEndSize) return damaged();
    std::size_t end = data.size() - kEndSize;
    const std::size_t earliest = end > 0xFFFF ? end - 0xFFFF : 0;
    while (get32(data, end) != kEndMark) {
        if (end == earliest) return damaged();
        --end;
    }
    const unsigned count = get16(data, end + 10);
    std::size_t at = get32(data, end + 16);
    if (count == 0xFFFF || at == 0xFFFFFFFF) {
        error = tr("This zip file is in a form that Verdad can't read.");
        return false;
    }

    std::uint64_t total = 0;
    for (unsigned i = 0; i < count; ++i) {
        if (at + kCentralSize > end || get32(data, at) != kCentralMark) return damaged();
        const unsigned flags = get16(data, at + 8);
        const unsigned method = get16(data, at + 10);
        const std::uint32_t crc = get32(data, at + 16);
        const std::size_t packedSize = get32(data, at + 20);
        const std::size_t size = get32(data, at + 24);
        const std::size_t nameSize = get16(data, at + 28);
        const std::size_t local = get32(data, at + 42);
        const std::size_t next =
            at + kCentralSize + nameSize + get16(data, at + 30) + get16(data, at + 32);
        if (next > end) return damaged();
        ZipEntry entry;
        entry.name = data.substr(at + kCentralSize, nameSize);
        at = next;
        // Some old programs on Windows write "\".
        std::replace(entry.name.begin(), entry.name.end(), '\\', '/');
        if (entry.name.empty() || entry.name.back() == '/' || !wanted(entry.name)) continue;

        if ((flags & kEncrypted) || (method != kStored && method != kDeflated)) {
            out.clear();
            error = tr("This zip file has a password or is in a form that Verdad can't read.");
            return false;
        }
        total += size;
        if (total > kMostData || local + kLocalSize > data.size() ||
            get32(data, local) != kLocalMark) {
            return damaged();
        }
        const std::size_t body =
            local + kLocalSize + get16(data, local + 26) + get16(data, local + 28);
        if (body > data.size() || packedSize > data.size() - body) return damaged();
        const std::string packed = data.substr(body, packedSize);
        if (method == kStored) {
            entry.data = packed;
        } else if (!inflated(packed, size, entry.data)) {
            return damaged();
        }
        if (entry.data.size() != size || checksum(entry.data) != crc) return damaged();
        out.push_back(std::move(entry));
    }
    return true;
}

std::string gzipped(const std::string& data) {
    std::string out = gzipBeginning();
    const std::string packed = deflated(data);
    if (!packed.empty() || data.empty()) {
        out += packed.empty() ? std::string("\x03\0", 2) : packed;
    } else {
        // It doesn't get smaller, so it is stored in blocks as it is.
        constexpr std::size_t kMostInBlock = 65535;
        for (std::size_t at = 0; at < data.size(); at += kMostInBlock) {
            const std::string block = data.substr(at, kMostInBlock);
            out += at + block.size() == data.size() ? '\x01' : '\0';
            put16(out, static_cast<unsigned>(block.size()));
            put16(out, ~static_cast<unsigned>(block.size()));
            out += block;
        }
    }
    put32(out, checksum(data));
    put32(out, static_cast<std::uint32_t>(data.size()));
    return out;
}

bool gunzipped(const std::string& packed, std::string& out) {
    const std::string beginning = gzipBeginning();
    constexpr std::size_t kEnd = 8;  // the checksum and the size
    out.clear();
    if (packed.size() < beginning.size() + kEnd ||
        packed.compare(0, beginning.size(), beginning) != 0) {
        return false;
    }
    const std::size_t end = packed.size() - kEnd;
    const std::size_t size = get32(packed, end + 4);
    return size <= kMostData &&
           inflated(packed.substr(beginning.size(), end - beginning.size()), size, out) &&
           checksum(out) == get32(packed, end);
}

} // namespace verdad
