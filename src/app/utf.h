#pragma once
#include <windows.h>
#include <string>
#include <string_view>
#include <algorithm>
#include <cctype>

namespace zephyr {

inline std::wstring utf8_to_wide(std::string_view s) {
    if (s.empty()) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

inline std::string wide_to_utf8(std::wstring_view w) {
    if (w.empty()) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

inline std::string trim_copy(std::string_view s) {
    size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n'))
        ++start;
    size_t end = s.size();
    while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r' || s[end - 1] == '\n'))
        --end;
    return std::string(s.substr(start, end - start));
}

inline std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) out.push_back(static_cast<char>(std::tolower(c)));
    return out;
}

// Approximate token count (~4 chars/token) for fast context budgeting without a heavy tokenizer
inline int estimate_tokens(std::string_view text) {
    if (text.empty()) return 0;
    return static_cast<int>((text.size() + 3) / 4);
}

// Safe title generation from first user message
inline std::string derive_title(std::string_view text, size_t max_chars = 48) {
    std::string clean;
    clean.reserve(std::min<size_t>(text.size(), max_chars + 8));
    bool prev_space = true;
    for (char c : text) {
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
            if (!prev_space) {
                clean.push_back(' ');
                prev_space = true;
            }
        } else {
            clean.push_back(c);
            prev_space = false;
        }
        if (clean.size() >= max_chars) break;
    }
    clean = trim_copy(clean);
    if (clean.empty()) return "New Chat";
    if (text.size() > max_chars && clean.size() >= max_chars - 1) {
        // Avoid splitting a multi-byte UTF-8 sequence
        while (!clean.empty() && (static_cast<unsigned char>(clean.back()) & 0xC0) == 0x80)
            clean.pop_back();
        if (!clean.empty() && (static_cast<unsigned char>(clean.back()) & 0x80) != 0)
            clean.pop_back();
        clean += "...";
    }
    return clean;
}

// Ensure we don't slice mid UTF-8 char when appending streaming chunks
inline bool is_utf8_lead_byte(unsigned char b) {
    return (b & 0xC0) != 0x80;
}

} // namespace zephyr
