#pragma once
#include <cstdint>
#include <string_view>
#include <vector>

namespace zephyr::md {

enum class TokenKind : uint8_t {
    Plain,
    Keyword,
    Type,
    String,
    Comment,
    Number,
    Function,
    Preprocessor
};

struct HighlightSpan {
    uint32_t start = 0;   // UTF-16 offset
    uint32_t length = 0;  // UTF-16 length
    TokenKind kind = TokenKind::Plain;
};

// Fast single-pass zero-regex syntax highlighter operating directly on UTF-16 code text
std::vector<HighlightSpan> highlight_code(std::wstring_view code, std::string_view language);

} // namespace zephyr::md
