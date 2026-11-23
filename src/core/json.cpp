#include "core/json.h"

#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace nw {

namespace {

class Parser {
public:
    Parser(const std::string &text, std::string *error)
        : text_(text), error_(error) {}

    bool parse(JsonValue *out) {
        skip_ws();
        if (!parse_value(out)) return false;
        skip_ws();
        if (pos_ != text_.size()) return fail("unexpected trailing text");
        return true;
    }

private:
    const std::string &text_;
    std::string *error_;
    std::size_t pos_ = 0;

    bool fail(const std::string &message) {
        if (error_) {
            std::ostringstream oss;
            oss << message << " at byte " << pos_;
            *error_ = oss.str();
        }
        return false;
    }

    void skip_ws() {
        while (pos_ < text_.size()) {
            const char c = text_[pos_];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') ++pos_;
            else break;
        }
    }

    bool consume(char expected) {
        if (pos_ < text_.size() && text_[pos_] == expected) {
            ++pos_;
            return true;
        }
        return false;
    }

    bool parse_value(JsonValue *out) {
        if (!out || pos_ >= text_.size()) return fail("unexpected end of input");

        const char c = text_[pos_];
        switch (c) {
        case '{': return parse_object(out);
        case '[': return parse_array(out);
        case '"': {
            std::string value;
            if (!parse_string(&value)) return false;
            *out = JsonValue::string(std::move(value));
            return true;
        }
        case 't': return parse_literal("true", JsonValue::boolean(true), out);
        case 'f': return parse_literal("false", JsonValue::boolean(false), out);
        case 'n': return parse_literal("null", JsonValue::null(), out);
        default:
            if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
                return parse_number(out);
            }
            return fail("unexpected character");
        }
    }

    bool parse_literal(const char *literal, const JsonValue &value, JsonValue *out) {
        const std::size_t len = std::strlen(literal);
        if (text_.compare(pos_, len, literal) != 0) {
            return fail("invalid literal");
        }
        pos_ += len;
        *out = value;
        return true;
    }

    bool parse_number(JsonValue *out) {
        const std::size_t start = pos_;
        if (pos_ < text_.size() && text_[pos_] == '-') ++pos_;

        if (pos_ >= text_.size()) return fail("incomplete number");
        if (text_[pos_] == '0') {
            ++pos_;
        } else if (std::isdigit(static_cast<unsigned char>(text_[pos_]))) {
            while (pos_ < text_.size() &&
                   std::isdigit(static_cast<unsigned char>(text_[pos_]))) {
                ++pos_;
            }
        } else {
            return fail("invalid number");
        }

        if (pos_ < text_.size() && text_[pos_] == '.') {
            ++pos_;
            if (pos_ >= text_.size() ||
                !std::isdigit(static_cast<unsigned char>(text_[pos_]))) {
                return fail("invalid fraction");
            }
            while (pos_ < text_.size() &&
                   std::isdigit(static_cast<unsigned char>(text_[pos_]))) {
                ++pos_;
            }
        }

        if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < text_.size() && (text_[pos_] == '+' || text_[pos_] == '-')) {
                ++pos_;
            }
            if (pos_ >= text_.size() ||
                !std::isdigit(static_cast<unsigned char>(text_[pos_]))) {
                return fail("invalid exponent");
            }
            while (pos_ < text_.size() &&
                   std::isdigit(static_cast<unsigned char>(text_[pos_]))) {
                ++pos_;
            }
        }

        const std::string token = text_.substr(start, pos_ - start);
        char *end = nullptr;
        const double value = std::strtod(token.c_str(), &end);
        if (!end || *end != '\0') return fail("invalid number");
        *out = JsonValue::number(value);
        return true;
    }

    bool parse_hex4(std::uint32_t *out) {
        if (pos_ + 4 > text_.size()) return fail("incomplete unicode escape");
        std::uint32_t value = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = text_[pos_++];
            value <<= 4;
            if (c >= '0' && c <= '9') value |= static_cast<std::uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') value |= static_cast<std::uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') value |= static_cast<std::uint32_t>(c - 'A' + 10);
            else return fail("invalid unicode escape");
        }
        *out = value;
        return true;
    }

    static void append_utf8(std::string *out, std::uint32_t cp) {
        if (cp <= 0x7f) {
            out->push_back(static_cast<char>(cp));
        } else if (cp <= 0x7ff) {
            out->push_back(static_cast<char>(0xc0 | (cp >> 6)));
            out->push_back(static_cast<char>(0x80 | (cp & 0x3f)));
        } else if (cp <= 0xffff) {
            out->push_back(static_cast<char>(0xe0 | (cp >> 12)));
            out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
            out->push_back(static_cast<char>(0x80 | (cp & 0x3f)));
        } else {
            out->push_back(static_cast<char>(0xf0 | (cp >> 18)));
            out->push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3f)));
            out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
            out->push_back(static_cast<char>(0x80 | (cp & 0x3f)));
        }
    }

    bool parse_string(std::string *out) {
        if (!consume('"')) return fail("expected string");

        while (pos_ < text_.size()) {
            const unsigned char c = static_cast<unsigned char>(text_[pos_++]);
            if (c == '"') return true;
            if (c < 0x20) return fail("control character in string");
            if (c != '\\') {
                out->push_back(static_cast<char>(c));
                continue;
            }

            if (pos_ >= text_.size()) return fail("incomplete escape");
            const char esc = text_[pos_++];
            switch (esc) {
            case '"': out->push_back('"'); break;
            case '\\': out->push_back('\\'); break;
            case '/': out->push_back('/'); break;
            case 'b': out->push_back('\b'); break;
            case 'f': out->push_back('\f'); break;
            case 'n': out->push_back('\n'); break;
            case 'r': out->push_back('\r'); break;
            case 't': out->push_back('\t'); break;
            case 'u': {
                std::uint32_t cp = 0;
                if (!parse_hex4(&cp)) return false;
                if (cp >= 0xd800 && cp <= 0xdbff && pos_ + 1 < text_.size() &&
                    text_[pos_] == '\\' && text_[pos_ + 1] == 'u') {
                    pos_ += 2;
                    std::uint32_t low = 0;
                    if (!parse_hex4(&low)) return false;
                    if (low >= 0xdc00 && low <= 0xdfff) {
                        cp = 0x10000 + ((cp - 0xd800) << 10) + (low - 0xdc00);
                    } else {
                        return fail("invalid low surrogate");
                    }
                }
                append_utf8(out, cp);
                break;
            }
            default:
                return fail("invalid escape");
            }
        }

        return fail("unterminated string");
    }

    bool parse_array(JsonValue *out) {
        if (!consume('[')) return fail("expected array");
        JsonValue result = JsonValue::array();
        skip_ws();
        if (consume(']')) {
            *out = std::move(result);
            return true;
        }

        for (;;) {
            skip_ws();
            JsonValue item;
            if (!parse_value(&item)) return false;
            result.push_back(std::move(item));
            skip_ws();
            if (consume(']')) break;
            if (!consume(',')) return fail("expected comma in array");
        }

        *out = std::move(result);
        return true;
    }

    bool parse_object(JsonValue *out) {
        if (!consume('{')) return fail("expected object");
        JsonValue result = JsonValue::object();
        skip_ws();
        if (consume('}')) {
            *out = std::move(result);
            return true;
        }

        for (;;) {
            skip_ws();
            std::string key;
            if (!parse_string(&key)) return false;
            skip_ws();
            if (!consume(':')) return fail("expected colon");
            skip_ws();
            JsonValue value;
            if (!parse_value(&value)) return false;
            result.set(std::move(key), std::move(value));
            skip_ws();
            if (consume('}')) break;
            if (!consume(',')) return fail("expected comma in object");
        }

        *out = std::move(result);
        return true;
    }
};

std::string format_number(double value) {
    std::ostringstream oss;
    if (std::isfinite(value) && value == std::floor(value)) {
        oss << std::fixed << std::setprecision(0) << value;
    } else {
        oss << std::defaultfloat << std::setprecision(10) << value;
    }
    return oss.str();
}

} // namespace

JsonValue JsonValue::null() { return JsonValue(); }

JsonValue JsonValue::boolean(bool value) {
    JsonValue result;
    result.type_ = JsonType::Bool;
    result.bool_ = value;
    return result;
}

JsonValue JsonValue::number(double value) {
    JsonValue result;
    result.type_ = JsonType::Number;
    result.number_ = value;
    return result;
}

JsonValue JsonValue::string(std::string value) {
    JsonValue result;
    result.type_ = JsonType::String;
    result.string_ = std::move(value);
    return result;
}

JsonValue JsonValue::array() {
    JsonValue result;
    result.type_ = JsonType::Array;
    return result;
}

JsonValue JsonValue::object() {
    JsonValue result;
    result.type_ = JsonType::Object;
    return result;
}

bool JsonValue::bool_value(bool fallback) const {
    return type_ == JsonType::Bool ? bool_ : fallback;
}

double JsonValue::number_value(double fallback) const {
    return type_ == JsonType::Number ? number_ : fallback;
}

int JsonValue::int_value(int fallback) const {
    return type_ == JsonType::Number ? static_cast<int>(number_) : fallback;
}

std::string JsonValue::string_value(std::string fallback) const {
    return type_ == JsonType::String ? string_ : std::move(fallback);
}

const JsonValue *JsonValue::find(const std::string &key) const {
    if (type_ != JsonType::Object) return nullptr;
    for (const auto &field : object_) {
        if (field.first == key) return &field.second;
    }
    return nullptr;
}

JsonValue *JsonValue::find(const std::string &key) {
    if (type_ != JsonType::Object) return nullptr;
    for (auto &field : object_) {
        if (field.first == key) return &field.second;
    }
    return nullptr;
}

bool JsonValue::get_bool(const std::string &key, bool fallback) const {
    const JsonValue *value = find(key);
    return value ? value->bool_value(fallback) : fallback;
}

double JsonValue::get_number(const std::string &key, double fallback) const {
    const JsonValue *value = find(key);
    return value ? value->number_value(fallback) : fallback;
}

int JsonValue::get_int(const std::string &key, int fallback) const {
    const JsonValue *value = find(key);
    return value ? value->int_value(fallback) : fallback;
}

std::string JsonValue::get_string(const std::string &key,
                                  std::string fallback) const {
    const JsonValue *value = find(key);
    return value ? value->string_value(std::move(fallback)) : std::move(fallback);
}

void JsonValue::set(std::string key, JsonValue value) {
    if (type_ != JsonType::Object) {
        *this = object();
    }
    for (auto &field : object_) {
        if (field.first == key) {
            field.second = std::move(value);
            return;
        }
    }
    object_.emplace_back(std::move(key), std::move(value));
}

void JsonValue::push_back(JsonValue value) {
    if (type_ != JsonType::Array) {
        *this = array();
    }
    array_.push_back(std::move(value));
}

std::string json_escape(const std::string &value) {
    std::ostringstream oss;
    for (const unsigned char c : value) {
        switch (c) {
        case '"': oss << "\\\""; break;
        case '\\': oss << "\\\\"; break;
        case '\b': oss << "\\b"; break;
        case '\f': oss << "\\f"; break;
        case '\n': oss << "\\n"; break;
        case '\r': oss << "\\r"; break;
        case '\t': oss << "\\t"; break;
        default:
            if (c < 0x20) {
                oss << "\\u" << std::hex << std::setw(4) << std::setfill('0')
                    << static_cast<int>(c) << std::dec;
            } else {
                oss << static_cast<char>(c);
            }
        }
    }
    return oss.str();
}

std::string JsonValue::dump() const {
    switch (type_) {
    case JsonType::Null:
        return "null";
    case JsonType::Bool:
        return bool_ ? "true" : "false";
    case JsonType::Number:
        return format_number(number_);
    case JsonType::String:
        return "\"" + json_escape(string_) + "\"";
    case JsonType::Array: {
        std::string result = "[";
        for (std::size_t i = 0; i < array_.size(); ++i) {
            if (i) result += ',';
            result += array_[i].dump();
        }
        result += ']';
        return result;
    }
    case JsonType::Object: {
        std::string result = "{";
        for (std::size_t i = 0; i < object_.size(); ++i) {
            if (i) result += ',';
            result += "\"" + json_escape(object_[i].first) + "\":";
            result += object_[i].second.dump();
        }
        result += '}';
        return result;
    }
    }
    return "null";
}

bool JsonValue::parse(const std::string &text, JsonValue *out, std::string *error) {
    Parser parser(text, error);
    return parser.parse(out);
}

bool JsonValue::parse_file(const std::string &path, JsonValue *out,
                           std::string *error) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        if (error) *error = "could not open " + path;
        return false;
    }

    const std::string text((std::istreambuf_iterator<char>(file)),
                           std::istreambuf_iterator<char>());
    return parse(text, out, error);
}

} // namespace nw
