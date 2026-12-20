#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace zephyr::md {

enum class InlineStyle : uint8_t {
    None          = 0,
    Bold          = 1 << 0,
    Italic        = 1 << 1,
    Code          = 1 << 2,
    Strikethrough = 1 << 3,
    Link          = 1 << 4
};

inline uint8_t operator|(InlineStyle a, InlineStyle b) {
    return static_cast<uint8_t>(static_cast<uint8_t>(a) | static_cast<uint8_t>(b));
}

struct InlineSpan {
    size_t start = 0;   // UTF-16 offset into block.plain_text
    size_t length = 0;  // UTF-16 length
    uint8_t style = 0;  // bitmask of InlineStyle
    std::string url;    // populated only if Link bit set
};

enum class BlockType : uint8_t {
    Paragraph,
    Heading,
    CodeBlock,
    Quote,
    ListItem,
    Table,
    HorizontalRule
};

struct Block {
    BlockType type = BlockType::Paragraph;
    int level = 0;                   // Heading level (1..6) or list indent level
    bool ordered = false;            // For ListItem
    std::string list_marker;         // e.g. "1." or "•"
    std::string language;            // For CodeBlock
    std::string raw_code;            // Exact UTF-8 code content for CodeBlock (copy button)
    std::wstring text;               // Rendered UTF-16 text (used directly by DirectWrite!)
    std::vector<InlineSpan> spans;   // UTF-16 inline formatting ranges
    std::vector<std::vector<std::wstring>> table_rows; // For simple GFM tables
};

std::vector<Block> parse_markdown(std::string_view input);

} // namespace zephyr::md
