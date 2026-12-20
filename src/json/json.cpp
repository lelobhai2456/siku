#include "json/json.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace zephyr::json {

namespace {

inline void append_utf8_codepoint(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

class Parser {
public:
    explicit Parser(std::string_view in) : data_(in.data()), size_(in.size()) {}

    bool parse_root(Value& out, std::string* err) {
        skip_ws();
        if (!parse_value(out, 0)) {
            if (err) *err = err_;
            return false;
        }
        skip_ws();
        if (pos_ != size_) {
            fail("Unexpected trailing characters");
            if (err) *err = err_;
            return false;
        }
        return true;
    }

private:
    static constexpr int kMaxDepth = 128;

    const char* data_;
    size_t size_;
    size_t pos_ = 0;
    std::string err_;

    void fail(const char* msg) {
        if (err_.empty()) {
            err_ = msg;
            err_ += " at offset ";
            err_ += std::to_string(pos_);
        }
    }

    void skip_ws() {
        while (pos_ < size_) {
            char c = data_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++pos_;
            else break;
        }
    }

    bool parse_hex4(uint32_t& out) {
        if (pos_ + 4 > size_) { fail("Truncated \\u escape"); return false; }
        uint32_t val = 0;
        for (int i = 0; i < 4; ++i) {
            char c = data_[pos_++];
            val <<= 4;
            if (c >= '0' && c <= '9') val |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') val |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') val |= static_cast<uint32_t>(c - 'A' + 10);
            else { fail("Invalid hex digit"); return false; }
        }
        out = val;
        return true;
    }

    bool parse_string(std::string& out) {
        if (pos_ >= size_ || data_[pos_] != '"') { fail("Expected '\"'"); return false; }
        ++pos_;
        out.clear();
        while (pos_ < size_) {
            char c = data_[pos_++];
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20) {
                fail("Unescaped control character in string");
                return false;
            }
            if (c == '\\') {
                if (pos_ >= size_) { fail("Truncated escape"); return false; }
                char e = data_[pos_++];
                switch (e) {
                    case '"':  out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/':  out.push_back('/'); break;
                    case 'b':  out.push_back('\b'); break;
                    case 'f':  out.push_back('\f'); break;
                    case 'n':  out.push_back('\n'); break;
                    case 'r':  out.push_back('\r'); break;
                    case 't':  out.push_back('\t'); break;
                    case 'u': {
                        uint32_t cp = 0;
                        if (!parse_hex4(cp)) return false;
                        if (cp >= 0xD800 && cp <= 0xDBFF) {
                            if (pos_ + 2 <= size_ && data_[pos_] == '\\' && data_[pos_ + 1] == 'u') {
                                pos_ += 2;
                                uint32_t low = 0;
                                if (!parse_hex4(low)) return false;
                                if (low >= 0xDC00 && low <= 0xDFFF) {
                                    cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                                } else {
                                    fail("Invalid low surrogate");
                                    return false;
                                }
                            } else {
                                cp = 0xFFFD;
                            }
                        }
                        append_utf8_codepoint(out, cp);
                        break;
                    }
                    default:
                        fail("Invalid escape sequence");
                        return false;
                }
            } else {
                out.push_back(c);
            }
        }
        fail("Unterminated string");
        return false;
    }

    bool parse_number(double& out) {
        size_t start = pos_;
        if (pos_ < size_ && data_[pos_] == '-') ++pos_;
        if (pos_ >= size_) { fail("Expected digit"); return false; }
        if (data_[pos_] == '0') {
            ++pos_;
        } else if (data_[pos_] >= '1' && data_[pos_] <= '9') {
            while (pos_ < size_ && data_[pos_] >= '0' && data_[pos_] <= '9') ++pos_;
        } else {
            fail("Invalid number");
            return false;
        }
        if (pos_ < size_ && data_[pos_] == '.') {
            ++pos_;
            if (pos_ >= size_ || data_[pos_] < '0' || data_[pos_] > '9') {
                fail("Invalid fractional part");
                return false;
            }
            while (pos_ < size_ && data_[pos_] >= '0' && data_[pos_] <= '9') ++pos_;
        }
        if (pos_ < size_ && (data_[pos_] == 'e' || data_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < size_ && (data_[pos_] == '+' || data_[pos_] == '-')) ++pos_;
            if (pos_ >= size_ || data_[pos_] < '0' || data_[pos_] > '9') {
                fail("Invalid exponent");
                return false;
            }
            while (pos_ < size_ && data_[pos_] >= '0' && data_[pos_] <= '9') ++pos_;
        }
        std::string tmp(data_ + start, pos_ - start);
        char* end = nullptr;
        out = std::strtod(tmp.c_str(), &end);
        if (end == tmp.c_str()) { fail("Number conversion failed"); return false; }
        return true;
    }

    bool match_literal(const char* lit, size_t len) {
        if (pos_ + len <= size_ && std::memcmp(data_ + pos_, lit, len) == 0) {
            pos_ += len;
            return true;
        }
        return false;
    }

    bool parse_value(Value& out, int depth) {
        if (depth > kMaxDepth) { fail("Maximum nesting depth exceeded"); return false; }
        skip_ws();
        if (pos_ >= size_) { fail("Unexpected end of input"); return false; }
        char c = data_[pos_];
        switch (c) {
            case 'n':
                if (match_literal("null", 4)) { out = Value::null(); return true; }
                fail("Invalid literal"); return false;
            case 't':
                if (match_literal("true", 4)) { out = Value::boolean(true); return true; }
                fail("Invalid literal"); return false;
            case 'f':
                if (match_literal("false", 5)) { out = Value::boolean(false); return true; }
                fail("Invalid literal"); return false;
            case '"':
                out.type = Value::Type::String;
                return parse_string(out.str_val);
            case '[': {
                ++pos_;
                out = Value::array();
                skip_ws();
                if (pos_ < size_ && data_[pos_] == ']') { ++pos_; return true; }
                while (true) {
                    Value elem;
                    if (!parse_value(elem, depth + 1)) return false;
                    out.arr_val.push_back(std::move(elem));
                    skip_ws();
                    if (pos_ >= size_) { fail("Unterminated array"); return false; }
                    if (data_[pos_] == ']') { ++pos_; return true; }
                    if (data_[pos_] != ',') { fail("Expected ',' or ']'"); return false; }
                    ++pos_;
                }
            }
            case '{': {
                ++pos_;
                out = Value::object();
                skip_ws();
                if (pos_ < size_ && data_[pos_] == '}') { ++pos_; return true; }
                while (true) {
                    skip_ws();
                    std::string key;
                    if (!parse_string(key)) return false;
                    skip_ws();
                    if (pos_ >= size_ || data_[pos_] != ':') { fail("Expected ':'"); return false; }
                    ++pos_;
                    Value val;
                    if (!parse_value(val, depth + 1)) return false;
                    out.obj_val.emplace_back(std::move(key), std::move(val));
                    skip_ws();
                    if (pos_ >= size_) { fail("Unterminated object"); return false; }
                    if (data_[pos_] == '}') { ++pos_; return true; }
                    if (data_[pos_] != ',') { fail("Expected ',' or '}'"); return false; }
                    ++pos_;
                }
            }
            default:
                if (c == '-' || (c >= '0' && c <= '9')) {
                    out.type = Value::Type::Number;
                    return parse_number(out.num_val);
                }
                fail("Unexpected character");
                return false;
        }
    }
};

void write_indent(std::string& out, int depth) {
    out.append(static_cast<size_t>(depth) * 2, ' ');
}

void write_value(std::string& out, const Value& v, bool pretty, int depth) {
    switch (v.type) {
        case Value::Type::Null:
            out += "null";
            break;
        case Value::Type::Bool:
            out += v.bool_val ? "true" : "false";
            break;
        case Value::Type::Number: {
            if (!std::isfinite(v.num_val)) {
                out += "null";
                break;
            }
            char buf[64];
            double intpart = 0.0;
            if (std::modf(v.num_val, &intpart) == 0.0 && v.num_val >= -9007199254740992.0 && v.num_val <= 9007199254740992.0) {
                std::snprintf(buf, sizeof(buf), "%.0f", v.num_val);
            } else {
                std::snprintf(buf, sizeof(buf), "%.10g", v.num_val);
            }
            out += buf;
            break;
        }
        case Value::Type::String:
            append_escaped_string(out, v.str_val);
            break;
        case Value::Type::Array:
            if (v.arr_val.empty()) { out += "[]"; break; }
            out.push_back('[');
            if (pretty) out.push_back('\n');
            for (size_t i = 0; i < v.arr_val.size(); ++i) {
                if (pretty) write_indent(out, depth + 1);
                write_value(out, v.arr_val[i], pretty, depth + 1);
                if (i + 1 < v.arr_val.size()) out.push_back(',');
                if (pretty) out.push_back('\n');
            }
            if (pretty) write_indent(out, depth);
            out.push_back(']');
            break;
        case Value::Type::Object:
            if (v.obj_val.empty()) { out += "{}"; break; }
            out.push_back('{');
            if (pretty) out.push_back('\n');
            for (size_t i = 0; i < v.obj_val.size(); ++i) {
                if (pretty) write_indent(out, depth + 1);
                append_escaped_string(out, v.obj_val[i].first);
                out += pretty ? ": " : ":";
                write_value(out, v.obj_val[i].second, pretty, depth + 1);
                if (i + 1 < v.obj_val.size()) out.push_back(',');
                if (pretty) out.push_back('\n');
            }
            if (pretty) write_indent(out, depth);
            out.push_back('}');
            break;
    }
}

} // namespace

const Value& Value::at_path(std::initializer_list<std::string_view> path) const {
    static const Value kNull{};
    const Value* cur = this;
    for (auto key : path) {
        if (!cur) return kNull;
        cur = cur->get(key);
    }
    return cur ? *cur : kNull;
}

bool parse(std::string_view input, Value& out, std::string* error) {
    Parser p(input);
    return p.parse_root(out, error);
}

void append_escaped_string(std::string& out, std::string_view s) {
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
}

std::string stringify(const Value& v, bool pretty) {
    std::string out;
    out.reserve(256);
    write_value(out, v, pretty, 0);
    return out;
}

} // namespace zephyr::json
