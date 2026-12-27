#ifndef VERDAD_PROJECT_JSON_H
#define VERDAD_PROJECT_JSON_H

#include <cstdint>
#include <string>
#include <vector>

namespace verdad {

/// A JSON value. Object members are kept sorted by name, so two values with
/// the same contents always produce the same text.
class Json {
public:
    enum class Type { Null, Bool, Integer, Real, String, Array, Object };

    Json() = default;
    Json(bool value) : type_(Type::Bool), bool_(value) {}
    Json(int value) : type_(Type::Integer), integer_(value) {}
    Json(std::int64_t value) : type_(Type::Integer), integer_(value) {}
    Json(double value) : type_(Type::Real), real_(value) {}
    Json(const char* value) : type_(Type::String), string_(value) {}
    Json(std::string value) : type_(Type::String), string_(std::move(value)) {}

    static Json array(std::vector<Json> items = {});
    static Json object();

    Type type() const { return type_; }
    bool isNull() const { return type_ == Type::Null; }
    bool isBool() const { return type_ == Type::Bool; }
    bool isInteger() const { return type_ == Type::Integer; }
    bool isNumber() const { return isInteger() || type_ == Type::Real; }
    bool isString() const { return type_ == Type::String; }
    bool isArray() const { return type_ == Type::Array; }
    bool isObject() const { return type_ == Type::Object; }

    /// Values of the matching type. Other types give false, 0, or "".
    bool boolean() const { return isBool() && bool_; }
    std::int64_t integer() const { return isInteger() ? integer_ : 0; }
    double number() const;
    const std::string& string() const { return string_; }

    /// Array items, or object values in the order of keys().
    const std::vector<Json>& items() const { return items_; }
    const std::vector<std::string>& keys() const { return keys_; }
    std::size_t size() const { return items_.size(); }

    /// Append to an array. A null value becomes an array first.
    void push(Json value);

    /// Set an object member. A null value becomes an object first.
    void set(const std::string& key, Json value);

    /// Object member, or nullptr when there is none.
    const Json* find(const std::string& key) const;
    bool has(const std::string& key) const { return find(key) != nullptr; }

    /// Object member as text, or "" when it is missing or not a string.
    std::string text(const std::string& key) const;

    /// Compact JSON text on one line.
    std::string dump() const;

    /// Parse strict JSON. The text must be valid UTF-8 and contain one value.
    static bool parse(const std::string& text, Json& out, std::string& error);

    bool operator==(const Json& other) const;
    bool operator!=(const Json& other) const { return !(*this == other); }

private:
    void write(std::string& out) const;

    Type type_ = Type::Null;
    bool bool_ = false;
    std::int64_t integer_ = 0;
    double real_ = 0.0;
    std::string string_;
    std::vector<std::string> keys_;  // objects only; sorted
    std::vector<Json> items_;
};

} // namespace verdad

#endif // VERDAD_PROJECT_JSON_H
