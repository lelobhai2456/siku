#include "markdown/md_parser.h"
#include "app/utf.h"
#include <algorithm>
#include <cctype>

namespace zephyr::md {

namespace {

inline bool is_ws(char c) { return c == ' ' || c == '\t'; }

void parse_inline_utf16(std::string_view utf8, std::wstring& out_text, std::vector<InlineSpan>& out_spans) {
    out_text.clear();
    out_spans.clear();

    // Parse inline markdown directly in UTF-8 into a plain UTF-8 buffer + byte spans,
    // then map cleanly to UTF-16 for DirectWrite.
    // Even simpler & zero-mismatch: convert the line to UTF-16 first and scan directly!
    std::wstring w = utf8_to_wide(utf8);
    out_text.reserve(w.size());

    size_t i = 0;
    const size_t n = w.size();
    auto push_span = [&](size_t start, size_t len, uint8_t style, std::string url = {}) {
        if (len == 0) return;
        InlineSpan sp;
        sp.start = start;
        sp.length = len;
        sp.style = style;
        sp.url = std::move(url);
        out_spans.push_back(std::move(sp));
    };

    while (i < n) {
        wchar_t c = w[i];

        // Escape sequence
        if (c == L'\\' && i + 1 < n) {
            wchar_t next = w[i + 1];
            if (next == L'*' || next == L'_' || next == L'`' || next == L'[' || next == L']' || next == L'\\' || next == L'~') {
                out_text.push_back(next);
                i += 2;
                continue;
            }
        }

        // Inline code: `...`
        if (c == L'`') {
            size_t end = w.find(L'`', i + 1);
            if (end != std::wstring::npos && end > i + 1) {
                size_t s = out_text.size();
                out_text.append(w, i + 1, end - (i + 1));
                push_span(s, out_text.size() - s, static_cast<uint8_t>(InlineStyle::Code));
                i = end + 1;
                continue;
            }
        }

        // Link: [text](url)
        if (c == L'[') {
            size_t close_br = w.find(L']', i + 1);
            if (close_br != std::wstring::npos && close_br + 1 < n && w[close_br + 1] == L'(') {
                size_t close_par = w.find(L')', close_br + 2);
                if (close_par != std::wstring::npos) {
                    size_t s = out_text.size();
                    out_text.append(w, i + 1, close_br - (i + 1));
                    std::string url = wide_to_utf8(std::wstring_view(w).substr(close_br + 2, close_par - (close_br + 2)));
                    push_span(s, out_text.size() - s, static_cast<uint8_t>(InlineStyle::Link), std::move(url));
                    i = close_par + 1;
                    continue;
                }
            }
        }

        // Bold + Italic: ***...***
        if (c == L'*' && i + 2 < n && w[i + 1] == L'*' && w[i + 2] == L'*') {
            size_t end = w.find(L"***", i + 3);
            if (end != std::wstring::npos && end > i + 3) {
                size_t s = out_text.size();
                out_text.append(w, i + 3, end - (i + 3));
                push_span(s, out_text.size() - s, InlineStyle::Bold | InlineStyle::Italic);
                i = end + 3;
                continue;
            }
        }

        // Bold: **...** or __...__
        if ((c == L'*' || c == L'_') && i + 1 < n && w[i + 1] == c) {
            std::wstring delim(2, c);
            size_t end = w.find(delim, i + 2);
            if (end != std::wstring::npos && end > i + 2) {
                size_t s = out_text.size();
                out_text.append(w, i + 2, end - (i + 2));
                push_span(s, out_text.size() - s, static_cast<uint8_t>(InlineStyle::Bold));
                i = end + 2;
                continue;
            }
        }

        // Strikethrough: ~~...~~
        if (c == L'~' && i + 1 < n && w[i + 1] == L'~') {
            size_t end = w.find(L"~~", i + 2);
            if (end != std::wstring::npos && end > i + 2) {
                size_t s = out_text.size();
                out_text.append(w, i + 2, end - (i + 2));
                push_span(s, out_text.size() - s, static_cast<uint8_t>(InlineStyle::Strikethrough));
                i = end + 2;
                continue;
            }
        }

        // Italic: *...* (avoid matching lone bullet/math asterisk followed by space)
        if (c == L'*' && i + 1 < n && w[i + 1] != L' ' && w[i + 1] != L'*') {
            size_t end = w.find(L'*', i + 1);
            if (end != std::wstring::npos && end > i + 1 && w[end - 1] != L' ') {
                size_t s = out_text.size();
                out_text.append(w, i + 1, end - (i + 1));
                push_span(s, out_text.size() - s, static_cast<uint8_t>(InlineStyle::Italic));
                i = end + 1;
                continue;
            }
        }

        out_text.push_back(c);
        ++i;
    }
}

bool is_hr_line(std::string_view line) {
    std::string t = trim_copy(line);
    if (t.size() < 3) return false;
    char ch = t[0];
    if (ch != '-' && ch != '*' && ch != '_') return false;
    int count = 0;
    for (char c : t) {
        if (c == ch) ++count;
        else if (c != ' ') return false;
    }
    return count >= 3;
}

bool is_table_separator(std::string_view line) {
    if (line.find('|') == std::string_view::npos) return false;
    bool has_dash = false;
    for (char c : line) {
        if (c == '-') has_dash = true;
        else if (c != '|' && c != ':' && c != ' ' && c != '\t') return false;
    }
    return has_dash;
}

std::vector<std::wstring> split_table_row(std::string_view line) {
    std::vector<std::wstring> cells;
    std::string t = trim_copy(line);
    if (!t.empty() && t.front() == '|') t.erase(t.begin());
    if (!t.empty() && t.back() == '|') t.pop_back();
    size_t start = 0;
    while (start <= t.size()) {
        size_t pipe = t.find('|', start);
        if (pipe == std::string::npos) {
            cells.push_back(utf8_to_wide(trim_copy(std::string_view(t).substr(start))));
            break;
        }
        cells.push_back(utf8_to_wide(trim_copy(std::string_view(t).substr(start, pipe - start))));
        start = pipe + 1;
    }
    return cells;
}

} // namespace

std::vector<Block> parse_markdown(std::string_view input) {
    std::vector<Block> blocks;
    if (input.empty()) return blocks;

    // Split lines cleanly (handling \r\n and \n)
    std::vector<std::string_view> lines;
    size_t pos = 0;
    while (pos <= input.size()) {
        size_t nl = input.find('\n', pos);
        if (nl == std::string_view::npos) {
            lines.push_back(input.substr(pos));
            break;
        }
        std::string_view ln = input.substr(pos, nl - pos);
        if (!ln.empty() && ln.back() == '\r') ln.remove_suffix(1);
        lines.push_back(ln);
        pos = nl + 1;
    }

    size_t i = 0;
    while (i < lines.size()) {
        std::string_view ln = lines[i];

        // Skip blank lines
        if (trim_copy(ln).empty()) {
            ++i;
            continue;
        }

        // Fenced code block (``` or ~~~)
        size_t lead = 0;
        while (lead < ln.size() && is_ws(ln[lead])) ++lead;
        if (ln.size() - lead >= 3 &&
            ((ln[lead] == '`' && ln[lead + 1] == '`' && ln[lead + 2] == '`') ||
             (ln[lead] == '~' && ln[lead + 1] == '~' && ln[lead + 2] == '~'))) {
            char fence = ln[lead];
            std::string lang = trim_copy(ln.substr(lead + 3));
            // Strip optional metadata after space
            size_t sp = lang.find(' ');
            if (sp != std::string::npos) lang.resize(sp);

            Block b;
            b.type = BlockType::CodeBlock;
            b.language = to_lower_ascii(lang);
            ++i;
            std::string code;
            while (i < lines.size()) {
                std::string_view cl = lines[i];
                size_t cl_lead = 0;
                while (cl_lead < cl.size() && is_ws(cl[cl_lead])) ++cl_lead;
                if (cl.size() - cl_lead >= 3 &&
                    cl[cl_lead] == fence && cl[cl_lead + 1] == fence && cl[cl_lead + 2] == fence) {
                    ++i;
                    break;
                }
                if (!code.empty()) code.push_back('\n');
                code.append(cl.data(), cl.size());
                ++i;
            }
            b.raw_code = code;
            b.text = utf8_to_wide(code);
            blocks.push_back(std::move(b));
            continue;
        }

        // Heading (# .. ######)
        if (ln[lead] == '#') {
            int lvl = 0;
            size_t p = lead;
            while (p < ln.size() && ln[p] == '#' && lvl < 6) { ++p; ++lvl; }
            if (p < ln.size() && ln[p] == ' ') {
                Block b;
                b.type = BlockType::Heading;
                b.level = lvl;
                parse_inline_utf16(trim_copy(ln.substr(p + 1)), b.text, b.spans);
                blocks.push_back(std::move(b));
                ++i;
                continue;
            }
        }

        // Horizontal rule
        if (is_hr_line(ln)) {
            Block b;
            b.type = BlockType::HorizontalRule;
            blocks.push_back(std::move(b));
            ++i;
            continue;
        }

        // Blockquote (> ...)
        if (ln[lead] == '>') {
            std::string quote_text;
            while (i < lines.size()) {
                std::string_view ql = lines[i];
                size_t ql_lead = 0;
                while (ql_lead < ql.size() && is_ws(ql[ql_lead])) ++ql_lead;
                if (ql_lead < ql.size() && ql[ql_lead] == '>') {
                    std::string_view rest = ql.substr(ql_lead + 1);
                    if (!rest.empty() && rest.front() == ' ') rest.remove_prefix(1);
                    if (!quote_text.empty()) quote_text.push_back('\n');
                    quote_text.append(rest.data(), rest.size());
                    ++i;
                } else {
                    break;
                }
            }
            Block b;
            b.type = BlockType::Quote;
            parse_inline_utf16(quote_text, b.text, b.spans);
            blocks.push_back(std::move(b));
            continue;
        }

        // GFM Table (header | next line separator)
        if (ln.find('|') != std::string_view::npos && i + 1 < lines.size() && is_table_separator(lines[i + 1])) {
            Block b;
            b.type = BlockType::Table;
            b.table_rows.push_back(split_table_row(ln));
            i += 2; // skip separator
            while (i < lines.size() && !trim_copy(lines[i]).empty() && lines[i].find('|') != std::string_view::npos) {
                b.table_rows.push_back(split_table_row(lines[i]));
                ++i;
            }
            blocks.push_back(std::move(b));
            continue;
        }

        // Unordered list item (- / * / +)
        if (lead + 1 < ln.size() && (ln[lead] == '-' || ln[lead] == '*' || ln[lead] == '+') && ln[lead + 1] == ' ') {
            Block b;
            b.type = BlockType::ListItem;
            b.ordered = false;
            b.level = static_cast<int>(lead / 2);
            b.list_marker = "\xE2\x80\xA2"; // •
            parse_inline_utf16(ln.substr(lead + 2), b.text, b.spans);
            blocks.push_back(std::move(b));
            ++i;
            continue;
        }

        // Ordered list item (1. / 2) ...)
        {
            size_t p = lead;
            while (p < ln.size() && std::isdigit(static_cast<unsigned char>(ln[p]))) ++p;
            if (p > lead && p + 1 < ln.size() && (ln[p] == '.' || ln[p] == ')') && ln[p + 1] == ' ') {
                Block b;
                b.type = BlockType::ListItem;
                b.ordered = true;
                b.level = static_cast<int>(lead / 2);
                b.list_marker = std::string(ln.substr(lead, p - lead + 1));
                parse_inline_utf16(ln.substr(p + 2), b.text, b.spans);
                blocks.push_back(std::move(b));
                ++i;
                continue;
            }
        }

        // Paragraph: collect contiguous normal lines
        std::string para;
        para.append(ln.data(), ln.size());
        ++i;
        while (i < lines.size()) {
            std::string_view nx = lines[i];
            if (trim_copy(nx).empty()) break;
            size_t nl = 0;
            while (nl < nx.size() && is_ws(nx[nl])) ++nl;
            if (nx.size() - nl >= 3 && ((nx[nl] == '`' && nx[nl + 1] == '`' && nx[nl + 2] == '`') ||
                                         (nx[nl] == '~' && nx[nl + 1] == '~' && nx[nl + 2] == '~'))) break;
            if (nx[nl] == '#' || nx[nl] == '>') break;
            if (is_hr_line(nx)) break;
            if (nl + 1 < nx.size() && (nx[nl] == '-' || nx[nl] == '*' || nx[nl] == '+') && nx[nl + 1] == ' ') break;
            size_t np = nl;
            while (np < nx.size() && std::isdigit(static_cast<unsigned char>(nx[np]))) ++np;
            if (np > nl && np + 1 < nx.size() && (nx[np] == '.' || nx[np] == ')') && nx[np + 1] == ' ') break;
            if (nx.find('|') != std::string_view::npos && i + 1 < lines.size() && is_table_separator(lines[i + 1])) break;
            para.push_back('\n');
            para.append(nx.data(), nx.size());
            ++i;
        }

        Block b;
        b.type = BlockType::Paragraph;
        parse_inline_utf16(para, b.text, b.spans);
        blocks.push_back(std::move(b));
    }

    return blocks;
}

} // namespace zephyr::md
