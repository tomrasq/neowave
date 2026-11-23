#ifndef NW_JSON_H
#define NW_JSON_H

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace nw {

enum class JsonType {
    Null,
    Bool,
    Number,
    String,
    Array,
    Object,
};

class JsonValue {
public:
    using Array = std::vector<JsonValue>;
    using Object = std::vector<std::pair<std::string, JsonValue>>;

    JsonValue() = default;

    static JsonValue null();
    static JsonValue boolean(bool value);
    static JsonValue number(double value);
    static JsonValue string(std::string value);
    static JsonValue array();
    static JsonValue object();

    JsonType type() const { return type_; }
    bool is_null() const { return type_ == JsonType::Null; }
    bool is_bool() const { return type_ == JsonType::Bool; }
    bool is_number() const { return type_ == JsonType::Number; }
    bool is_string() const { return type_ == JsonType::String; }
    bool is_array() const { return type_ == JsonType::Array; }
    bool is_object() const { return type_ == JsonType::Object; }

    bool bool_value(bool fallback = false) const;
    double number_value(double fallback = 0.0) const;
    int int_value(int fallback = 0) const;
    std::string string_value(std::string fallback = {}) const;

    const JsonValue *find(const std::string &key) const;
    JsonValue *find(const std::string &key);

    bool get_bool(const std::string &key, bool fallback = false) const;
    double get_number(const std::string &key, double fallback = 0.0) const;
    int get_int(const std::string &key, int fallback = 0) const;
    std::string get_string(const std::string &key,
                           std::string fallback = {}) const;

    void set(std::string key, JsonValue value);
    void push_back(JsonValue value);

    const Array &items() const { return array_; }
    const Object &fields() const { return object_; }

    std::string dump() const;

    static bool parse(const std::string &text, JsonValue *out,
                      std::string *error = nullptr);
    static bool parse_file(const std::string &path, JsonValue *out,
                           std::string *error = nullptr);

private:
    JsonType type_ = JsonType::Null;
    bool bool_ = false;
    double number_ = 0.0;
    std::string string_;
    Array array_;
    Object object_;
};

std::string json_escape(const std::string &value);

} // namespace nw

#endif
