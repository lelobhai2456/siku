#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace zephyr::json {

struct Value {
    enum class Type : uint8_t { Null, Bool, Number, String, Array, Object };

    Type type = Type::Null;
    bool bool_val = false;
    double num_val = 0.0;
    std::string str_val;
    std::vector<Value> arr_val;
    // Flat vector of key-value pairs: dramatically lower RAM & faster than std::map for small JSON objects
    std::vector<std::pair<std::string, Value>> obj_val;

    static Value null() { return {}; }
    static Value boolean(bool b) { Value v; v.type = Type::Bool; v.bool_val = b; return v; }
    static Value number(double n) { Value v; v.type = Type::Number; v.num_val = n; return v; }
    static Value string(std::string s) { Value v; v.type = Type::String; v.str_val = std::move(s); return v; }
    static Value array() { Value v; v.type = Type::Array; return v; }
    static Value object() { Value v; v.type = Type::Object; return v; }

    bool is_null() const { return type == Type::Null; }
    bool is_bool() const { return type == Type::Bool; }
    bool is_number() const { return type == Type::Number; }
    bool is_string() const { return type == Type::String; }
    bool is_array() const { return type == Type::Array; }
    bool is_object() const { return type == Type::Object; }

    const Value* get(std::string_view key) const {
        if (type != Type::Object) return nullptr;
        for (const auto& [k, v] : obj_val) {
            if (k == key) return &v;
        }
        return nullptr;
    }

    Value& operator[](const std::string& key) {
        if (type != Type::Object) {
            type = Type::Object;
            obj_val.clear();
        }
        for (auto& [k, v] : obj_val) {
            if (k == key) return v;
        }
        obj_val.emplace_back(key, Value{});
        return obj_val.back().second;
    }

    void push_back(Value v) {
        if (type != Type::Array) {
            type = Type::Array;
            arr_val.clear();
        }
        arr_val.push_back(std::move(v));
    }

    std::string as_string(std::string_view fallback = "") const {
        return type == Type::String ? str_val : std::string(fallback);
    }

    double as_number(double fallback = 0.0) const {
        return type == Type::Number ? num_val : fallback;
    }

    int as_int(int fallback = 0) const {
        return type == Type::Number ? static_cast<int>(num_val) : fallback;
    }

    bool as_bool(bool fallback = false) const {
        return type == Type::Bool ? bool_val : fallback;
    }

    const Value& at_path(std::initializer_list<std::string_view> path) const;
};

bool parse(std::string_view input, Value& out, std::string* error = nullptr);
std::string stringify(const Value& v, bool pretty = false);
void append_escaped_string(std::string& out, std::string_view s);

} // namespace zephyr::json
