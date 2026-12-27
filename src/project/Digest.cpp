#include "project/Digest.h"

#include <array>
#include <cstdint>
#include <random>

namespace verdad {
namespace {

using Digest = std::array<unsigned char, 20>;

// Verdad's own namespace for nameUuid(). Changing it would give existing
// drafts new IDs.
constexpr const char* kNamespaceUuid = "31a4ed71-9783-4711-a640-ebdce49c8224";

std::uint32_t rotateLeft(std::uint32_t value, int bits) {
    return (value << bits) | (value >> (32 - bits));
}

Digest sha1(const std::string& data) {
    std::uint32_t state[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};

    std::string message = data;
    message.push_back(static_cast<char>(0x80));
    while (message.size() % 64 != 56) message.push_back('\0');
    const std::uint64_t bits = static_cast<std::uint64_t>(data.size()) * 8;
    for (int shift = 56; shift >= 0; shift -= 8) {
        message.push_back(static_cast<char>((bits >> shift) & 0xFF));
    }

    for (std::size_t block = 0; block < message.size(); block += 64) {
        std::uint32_t words[80];
        for (std::size_t i = 0; i < 16; ++i) {
            words[i] = 0;
            for (std::size_t j = 0; j < 4; ++j) {
                words[i] = (words[i] << 8) |
                           static_cast<unsigned char>(message[block + i * 4 + j]);
            }
        }
        for (int i = 16; i < 80; ++i) {
            words[i] = rotateLeft(
                words[i - 3] ^ words[i - 8] ^ words[i - 14] ^ words[i - 16], 1);
        }

        std::uint32_t a = state[0], b = state[1], c = state[2], d = state[3], e = state[4];
        for (int i = 0; i < 80; ++i) {
            std::uint32_t f = 0;
            std::uint32_t k = 0;
            if (i < 20) {
                f = (b & c) | (~b & d); k = 0x5A827999;
            } else if (i < 40) {
                f = b ^ c ^ d; k = 0x6ED9EBA1;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC;
            } else {
                f = b ^ c ^ d; k = 0xCA62C1D6;
            }
            const std::uint32_t next = rotateLeft(a, 5) + f + e + k + words[i];
            e = d;
            d = c;
            c = rotateLeft(b, 30);
            b = a;
            a = next;
        }
        state[0] += a; state[1] += b; state[2] += c; state[3] += d; state[4] += e;
    }

    Digest out{};
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = static_cast<unsigned char>(state[i / 4] >> (24 - 8 * (i % 4)));
    }
    return out;
}

template <typename Bytes>
std::string toHex(const Bytes& bytes) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    for (unsigned char byte : bytes) {
        out.push_back(digits[byte >> 4]);
        out.push_back(digits[byte & 0x0F]);
    }
    return out;
}

std::string formatUuid(std::array<unsigned char, 16> bytes, int version) {
    bytes[6] = static_cast<unsigned char>((bytes[6] & 0x0F) | (version << 4));
    bytes[8] = static_cast<unsigned char>((bytes[8] & 0x3F) | 0x80);
    std::string out = toHex(bytes);
    for (std::size_t place : {20, 16, 12, 8}) out.insert(place, "-");
    return out;
}

std::string namespaceBytes() {
    std::string out;
    int high = -1;
    for (const char* c = kNamespaceUuid; *c; ++c) {
        if (*c == '-') continue;
        const int digit = *c <= '9' ? *c - '0' : *c - 'a' + 10;
        if (high < 0) {
            high = digit;
        } else {
            out.push_back(static_cast<char>(high * 16 + digit));
            high = -1;
        }
    }
    return out;
}

} // namespace

std::string sha1Hex(const std::string& data) {
    return toHex(sha1(data));
}

std::string randomUuid() {
    std::random_device device;
    std::array<unsigned char, 16> bytes{};
    for (std::size_t i = 0; i < bytes.size(); i += 4) {
        const std::uint32_t value = device();
        for (std::size_t j = 0; j < 4; ++j) {
            bytes[i + j] = static_cast<unsigned char>(value >> (8 * j));
        }
    }
    return formatUuid(bytes, 4);
}

std::string nameUuid(const std::string& name) {
    const Digest digest = sha1(namespaceBytes() + name);
    std::array<unsigned char, 16> bytes{};
    for (std::size_t i = 0; i < bytes.size(); ++i) bytes[i] = digest[i];
    return formatUuid(bytes, 5);
}

bool isUuid(const std::string& text) {
    if (text.size() != 36) return false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-') return false;
        } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return false;
        }
    }
    return true;
}

} // namespace verdad
