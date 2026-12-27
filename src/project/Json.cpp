#include "project/Json.h"

#include "project/UnicodeText.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <locale>
#include <sstream>

namespace verdad {
namespace {

constexpr int kMaxDepth = 64;

void writeString(const std::string& text, std::string& out) {
    out.push_back('"');
    for (char c : text) {
        const unsigned char byte = static_cast<unsigned char>(c);
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (byte < 0x20) {
                char escaped[8];
                std::snprintf(escaped, sizeof(escaped), "\\u%04x", byte);
                out += escaped;
            } else {
                out.push_back(c);
            }
        }
    }
    out.push_back('"');
}

class Parser {
public:
    explicit Parser(const std::string& text) : text_(text) {}

    bool parseDocument(Json& out, std::string& error) {
        skipSpace();
        if (!parseValue(out, 0)) {
            error = error_ + " at position " + std::to_string(pos_ + 1);
            return false;
        }
        skipSpace();
        if (pos_ != text_.size()) {
            error = "unexpected text after the JSON value at position " +
                    std::to_string(pos_ + 1);
            return false;
        }
        return true;
    }

private:
    bool fail(const char* message) {
        if (error_.empty()) error_ = message;
        return false;
    }

    void skipSpace() {
        while (pos_ < text_.size() &&
               (text_[pos_] == ' ' || text_[pos_] == '\t' ||
                text_[pos_] == '\n' || text_[pos_] == '\r')) {
            ++pos_;
        }
    }

    bool take(char expected) {
        if (pos_ >= text_.size() || text_[pos_] != expected) return false;
        ++pos_;
        return true;
    }

    bool takeWord(const char* word) {
        const std::string expected = word;
        if (text_.compare(pos_, expected.size(), expected) != 0) {
            return fail("unknown value");
        }
        pos_ += expected.size();
        return true;
    }

    bool parseValue(Json& out, int depth) {
        if (depth > kMaxDepth) return fail("too many nested values");
        if (pos_ >= text_.size()) return fail("unexpected end");
        switch (text_[pos_]) {
        case '{': return parseObject(out, depth);
        case '[': return parseArray(out, depth);
        case '"': {
            std::string value;
            if (!parseString(value)) return false;
            out = Json(std::move(value));
            return true;
        }
        case 't': out = Json(true); return takeWord("true");
        case 'f': out = Json(false); return takeWord("false");
        case 'n': out = Json(); return takeWord("null");
        default: return parseNumber(out);
        }
    }

    bool parseObject(Json& out, int depth) {
        ++pos_;
        out = Json::object();
        skipSpace();
        if (take('}')) return true;
        while (true) {
            skipSpace();
            std::string key;
            if (pos_ >= text_.size() || text_[pos_] != '"') {
                return fail("expected a member name");
            }
            if (!parseString(key)) return false;
            if (out.has(key)) return fail("repeated member name");
            skipSpace();
            if (!take(':')) return fail("expected ':'");
            skipSpace();
            Json value;
            if (!parseValue(value, depth + 1)) return false;
            out.set(key, std::move(value));
            skipSpace();
            if (take('}')) return true;
            if (!take(',')) return fail("expected ',' or '}'");
        }
    }

    bool parseArray(Json& out, int depth) {
        ++pos_;
        out = Json::array();
        skipSpace();
        if (take(']')) return true;
        while (true) {
            skipSpace();
            Json value;
            if (!parseValue(value, depth + 1)) return false;
            out.push(std::move(value));
            skipSpace();
            if (take(']')) return true;
            if (!take(',')) return fail("expected ',' or ']'");
        }
    }

    bool parseHex(unsigned& out) {
        out = 0;
        for (int i = 0; i < 4; ++i, ++pos_) {
            const char c = pos_ < text_.size() ? text_[pos_] : '\0';
            unsigned digit = 0;
            if (c >= '0' && c <= '9') digit = static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') digit = static_cast<unsigned>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') digit = static_cast<unsigned>(c - 'A' + 10);
            else return fail("bad \\u escape");
            out = out * 16 + digit;
        }
        return true;
    }

    bool parseString(std::string& out) {
        ++pos_;
        while (pos_ < text_.size()) {
            const char c = text_[pos_++];
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20) {
                return fail("control character in text");
            }
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (pos_ >= text_.size()) break;
            switch (text_[pos_++]) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                unsigned code = 0;
                if (!parseHex(code)) return false;
                if (code >= 0xDC00 && code <= 0xDFFF) return fail("bad \\u escape");
                if (code >= 0xD800 && code <= 0xDBFF) {
                    unsigned low = 0;
                    if (!take('\\') || !take('u') || !parseHex(low) ||
                        low < 0xDC00 || low > 0xDFFF) {
                        return fail("bad \\u escape");
                    }
                    code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                }
                appendUtf8(code, out);
                break;
            }
            default: return fail("unknown escape");
            }
        }
        return fail("unfinished text");
    }

    bool digits() {
        const std::size_t start = pos_;
        while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
        return pos_ > start;
    }

    bool parseNumber(Json& out) {
        const std::size_t start = pos_;
        take('-');
        if (!take('0') && !digits()) return fail("unknown value");
        bool whole = true;
        if (take('.')) {
            whole = false;
            if (!digits()) return fail("bad number");
        }
        if (take('e') || take('E')) {
            whole = false;
            if (!take('+')) take('-');
            if (!digits()) return fail("bad number");
        }
        // Streams with the classic locale read "1.5" the same way everywhere.
        std::istringstream stream(text_.substr(start, pos_ - start));
        stream.imbue(std::locale::classic());
        if (whole) {
            std::int64_t value = 0;
            if (!(stream >> value)) return fail("number is too large");
            out = Json(value);
            return true;
        }
        double value = 0.0;
        if (!(stream >> value) || !std::isfinite(value)) return fail("number is too large");
        out = Json(value);
        return true;
    }

    const std::string& text_;
    std::size_t pos_ = 0;
    std::string error_;
};

} // namespace

Json Json::array(std::vector<Json> items) {
    Json out;
    out.type_ = Type::Array;
    out.items_ = std::move(items);
    return out;
}

Json Json::object() {
    Json out;
    out.type_ = Type::Object;
    return out;
}

double Json::number() const {
    return isInteger() ? static_cast<double>(integer_) : real_;
}

void Json::push(Json value) {
    if (isNull()) type_ = Type::Array;
    if (isArray()) items_.push_back(std::move(value));
}

void Json::set(const std::string& key, Json value) {
    if (isNull()) type_ = Type::Object;
    if (!isObject()) return;
    const auto place = std::lower_bound(keys_.begin(), keys_.end(), key);
    const auto index = place - keys_.begin();
    if (place != keys_.end() && *place == key) {
        items_[static_cast<std::size_t>(index)] = std::move(value);
        return;
    }
    keys_.insert(place, key);
    items_.insert(items_.begin() + index, std::move(value));
}

const Json* Json::find(const std::string& key) const {
    const auto place = std::lower_bound(keys_.begin(), keys_.end(), key);
    if (place == keys_.end() || *place != key) return nullptr;
    return &items_[static_cast<std::size_t>(place - keys_.begin())];
}

std::string Json::text(const std::string& key) const {
    const Json* value = find(key);
    return value ? value->string_ : std::string();
}

std::string Json::dump() const {
    std::string out;
    write(out);
    return out;
}

void Json::write(std::string& out) const {
    switch (type_) {
    case Type::Null: out += "null"; break;
    case Type::Bool: out += bool_ ? "true" : "false"; break;
    case Type::Integer: out += std::to_string(integer_); break;
    case Type::Real: {
        if (!std::isfinite(real_)) {
            out += "null";
            break;
        }
        std::ostringstream stream;
        stream.imbue(std::locale::classic());
        stream.precision(std::numeric_limits<double>::max_digits10);
        stream << real_;
        std::string number = stream.str();
        // Keep 2.0 a real number when it is read back.
        if (number.find_first_of(".e") == std::string::npos) number += ".0";
        out += number;
        break;
    }
    case Type::String: writeString(string_, out); break;
    case Type::Array:
    case Type::Object:
        out.push_back(isArray() ? '[' : '{');
        for (std::size_t i = 0; i < items_.size(); ++i) {
            if (i > 0) out.push_back(',');
            if (isObject()) {
                writeString(keys_[i], out);
                out.push_back(':');
            }
            items_[i].write(out);
        }
        out.push_back(isArray() ? ']' : '}');
        break;
    }
}

bool Json::parse(const std::string& text, Json& out, std::string& error) {
    error.clear();
    if (!isValidUtf8(text)) {
        error = "the text is not valid UTF-8";
        return false;
    }
    return Parser(text).parseDocument(out, error);
}

bool Json::operator==(const Json& other) const {
    return type_ == other.type_ && bool_ == other.bool_ &&
           integer_ == other.integer_ && real_ == other.real_ &&
           string_ == other.string_ && keys_ == other.keys_ &&
           items_ == other.items_;
}

} // namespace verdad
