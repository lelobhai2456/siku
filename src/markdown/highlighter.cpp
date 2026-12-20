#include "markdown/highlighter.h"
#include "app/utf.h"
#include <algorithm>
#include <cstring>

namespace zephyr::md {

namespace {

enum class LangFamily {
    Generic,
    CLike,
    Python,
    Shell,
    Sql,
    Json,
    Html,
    Css
};

LangFamily detect_family(std::string_view lang) {
    std::string l = to_lower_ascii(lang);
    if (l == "py" || l == "python") return LangFamily::Python;
    if (l == "sh" || l == "bash" || l == "zsh" || l == "shell" || l == "ps1" || l == "powershell") return LangFamily::Shell;
    if (l == "sql" || l == "sqlite" || l == "postgres" || l == "mysql") return LangFamily::Sql;
    if (l == "json" || l == "jsonc") return LangFamily::Json;
    if (l == "html" || l == "xml" || l == "svg") return LangFamily::Html;
    if (l == "css" || l == "scss") return LangFamily::Css;
    if (l == "c" || l == "cpp" || l == "c++" || l == "cc" || l == "h" || l == "hpp" ||
        l == "rs" || l == "rust" || l == "js" || l == "javascript" || l == "ts" || l == "typescript" ||
        l == "java" || l == "cs" || l == "csharp" || l == "go" || l == "golang" || l == "swift" || l == "kotlin") {
        return LangFamily::CLike;
    }
    return LangFamily::Generic;
}

bool in_list(std::wstring_view word, const wchar_t* const* list, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        if (word == list[i]) return true;
    }
    return false;
}

bool is_keyword(std::wstring_view w, LangFamily fam) {
    static const wchar_t* const kCLike[] = {
        L"auto", L"break", L"case", L"catch", L"class", L"const", L"constexpr", L"continue",
        L"default", L"delete", L"do", L"else", L"enum", L"export", L"extern", L"false", L"final",
        L"fn", L"for", L"func", L"function", L"if", L"impl", L"import", L"in", L"inline",
        L"let", L"match", L"mod", L"mut", L"namespace", L"new", L"noexcept", L"null", L"nullptr",
        L"override", L"package", L"private", L"protected", L"pub", L"public", L"return",
        L"static", L"struct", L"switch", L"template", L"this", L"throw", L"trait", L"true",
        L"try", L"typedef", L"typename", L"unsafe", L"use", L"using", L"var", L"virtual",
        L"while", L"async", L"await", L"yield", L"where", L"typeof", L"sizeof", L"include"
    };
    static const wchar_t* const kPython[] = {
        L"and", L"as", L"assert", L"async", L"await", L"break", L"class", L"continue", L"def",
        L"del", L"elif", L"else", L"except", L"False", L"finally", L"for", L"from", L"global",
        L"if", L"import", L"in", L"is", L"lambda", L"None", L"nonlocal", L"not", L"or",
        L"pass", L"raise", L"return", L"self", L"True", L"try", L"while", L"with", L"yield"
    };
    static const wchar_t* const kShell[] = {
        L"if", L"then", L"else", L"elif", L"fi", L"for", L"in", L"do", L"done", L"while",
        L"case", L"esac", L"function", L"return", L"export", L"local", L"echo", L"cd",
        L"foreach", L"param", L"Write-Output", L"Get-Item", L"Set-Location", L"true", L"false"
    };
    static const wchar_t* const kSql[] = {
        L"SELECT", L"FROM", L"WHERE", L"INSERT", L"INTO", L"VALUES", L"UPDATE", L"SET",
        L"DELETE", L"CREATE", L"TABLE", L"INDEX", L"IF", L"NOT", L"EXISTS", L"DROP",
        L"JOIN", L"LEFT", L"RIGHT", L"INNER", L"ON", L"ORDER", L"BY", L"GROUP", L"LIMIT",
        L"AS", L"AND", L"OR", L"NULL", L"PRIMARY", L"KEY", L"FOREIGN", L"REFERENCES",
        L"select", L"from", L"where", L"insert", L"into", L"values", L"update", L"set",
        L"delete", L"create", L"table", L"index", L"if", L"not", L"exists", L"drop",
        L"join", L"left", L"right", L"inner", L"on", L"order", L"by", L"group", L"limit",
        L"as", L"and", L"or", L"null", L"primary", L"key", L"foreign", L"references",
        L"DISTINCT", L"distinct", L"DESC", L"ASC", L"desc", L"asc", L"COUNT", L"count"
    };
    static const wchar_t* const kJson[] = { L"true", L"false", L"null" };

    switch (fam) {
        case LangFamily::Python: return in_list(w, kPython, std::size(kPython));
        case LangFamily::Shell:  return in_list(w, kShell, std::size(kShell));
        case LangFamily::Sql:    return in_list(w, kSql, std::size(kSql));
        case LangFamily::Json:   return in_list(w, kJson, std::size(kJson));
        default:                 return in_list(w, kCLike, std::size(kCLike));
    }
}

bool is_type(std::wstring_view w) {
    static const wchar_t* const kTypes[] = {
        L"void", L"int", L"long", L"short", L"char", L"bool", L"float", L"double",
        L"size_t", L"int8_t", L"int16_t", L"int32_t", L"int64_t",
        L"uint8_t", L"uint16_t", L"uint32_t", L"uint64_t",
        L"i8", L"i16", L"i32", L"i64", L"u8", L"u16", L"u32", L"u64", L"f32", L"f64", L"usize",
        L"string", L"str", L"String", L"Vec", L"Option", L"Result", L"std",
        L"dict", L"list", L"tuple", L"set", L"bytes", L"object", L"any", L"number", L"boolean",
        L"INTEGER", L"TEXT", L"REAL", L"BLOB"
    };
    return in_list(w, kTypes, std::size(kTypes));
}

inline bool is_ident_start(wchar_t c) {
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || c == L'_';
}

inline bool is_ident_char(wchar_t c) {
    return is_ident_start(c) || (c >= L'0' && c <= L'9') || c == L'-';
}

inline bool is_digit(wchar_t c) {
    return c >= L'0' && c <= L'9';
}

} // namespace

std::vector<HighlightSpan> highlight_code(std::wstring_view code, std::string_view language) {
    std::vector<HighlightSpan> spans;
    if (code.empty() || code.size() > 65536) return spans; // bound work on huge code blocks

    LangFamily fam = detect_family(language);
    const size_t n = code.size();
    size_t i = 0;

    auto emit = [&](size_t start, size_t len, TokenKind k) {
        if (len > 0 && k != TokenKind::Plain) {
            spans.push_back({ static_cast<uint32_t>(start), static_cast<uint32_t>(len), k });
        }
    };

    while (i < n) {
        wchar_t c = code[i];

        // Line comment: //
        if (fam != LangFamily::Python && fam != LangFamily::Sql && c == L'/' && i + 1 < n && code[i + 1] == L'/') {
            size_t s = i;
            while (i < n && code[i] != L'\n') ++i;
            emit(s, i - s, TokenKind::Comment);
            continue;
        }
        // Block comment: /* ... */
        if (c == L'/' && i + 1 < n && code[i + 1] == L'*') {
            size_t s = i;
            i += 2;
            while (i + 1 < n && !(code[i] == L'*' && code[i + 1] == L'/')) ++i;
            i = (i + 1 < n) ? i + 2 : n;
            emit(s, i - s, TokenKind::Comment);
            continue;
        }
        // Hash comment (#) for Python / Shell, or preprocessor for C/C++
        if (c == L'#') {
            size_t s = i;
            if (fam == LangFamily::Python || fam == LangFamily::Shell) {
                while (i < n && code[i] != L'\n') ++i;
                emit(s, i - s, TokenKind::Comment);
                continue;
            } else if (fam == LangFamily::CLike && (i == 0 || code[i - 1] == L'\n' || code[i - 1] == L' ')) {
                while (i < n && code[i] != L'\n') ++i;
                emit(s, i - s, TokenKind::Preprocessor);
                continue;
            }
        }
        // SQL line comment: --
        if (fam == LangFamily::Sql && c == L'-' && i + 1 < n && code[i + 1] == L'-') {
            size_t s = i;
            while (i < n && code[i] != L'\n') ++i;
            emit(s, i - s, TokenKind::Comment);
            continue;
        }
        // HTML comment: <!-- ... -->
        if (fam == LangFamily::Html && c == L'<' && i + 3 < n && code.substr(i, 4) == L"<!--") {
            size_t s = i;
            size_t end = code.find(L"-->", i + 4);
            i = (end == std::wstring_view::npos) ? n : end + 3;
            emit(s, i - s, TokenKind::Comment);
            continue;
        }
        // Strings: "...", '...', `...`
        if (c == L'"' || c == L'\'' || (fam == LangFamily::CLike && c == L'`')) {
            wchar_t q = c;
            size_t s = i++;
            while (i < n) {
                if (code[i] == L'\\' && i + 1 < n) { i += 2; continue; }
                if (code[i] == q) { ++i; break; }
                if (code[i] == L'\n' && q != L'`') break;
                ++i;
            }
            emit(s, i - s, TokenKind::String);
            continue;
        }
        // Python/Java decorators (@...)
        if ((fam == LangFamily::Python || fam == LangFamily::CLike) && c == L'@' && i + 1 < n && is_ident_start(code[i + 1])) {
            size_t s = i++;
            while (i < n && (is_ident_start(code[i]) || is_digit(code[i]) || code[i] == L'.')) ++i;
            emit(s, i - s, TokenKind::Preprocessor);
            continue;
        }
        // Numbers
        if (is_digit(c)) {
            size_t s = i++;
            while (i < n && (is_digit(code[i]) || code[i] == L'.' || code[i] == L'x' || code[i] == L'X' ||
                             (code[i] >= L'a' && code[i] <= L'f') || (code[i] >= L'A' && code[i] <= L'F') || code[i] == L'_')) {
                ++i;
            }
            emit(s, i - s, TokenKind::Number);
            continue;
        }
        // HTML tag names
        if (fam == LangFamily::Html && c == L'<' && i + 1 < n && (is_ident_start(code[i + 1]) || code[i + 1] == L'/')) {
            size_t s = i + (code[i + 1] == L'/' ? 2 : 1);
            size_t p = s;
            while (p < n && is_ident_char(code[p])) ++p;
            emit(s, p - s, TokenKind::Keyword);
            i = p;
            continue;
        }
        // Identifiers / keywords / types / function calls
        if (is_ident_start(c)) {
            size_t s = i++;
            while (i < n && (is_ident_start(code[i]) || is_digit(code[i]))) ++i;
            std::wstring_view word = code.substr(s, i - s);
            if (is_keyword(word, fam)) {
                emit(s, i - s, TokenKind::Keyword);
            } else if (fam != LangFamily::Json && is_type(word)) {
                emit(s, i - s, TokenKind::Type);
            } else if (fam != LangFamily::Json && i < n && code[i] == L'(') {
                emit(s, i - s, TokenKind::Function);
            }
            continue;
        }
        ++i;
    }

    return spans;
}

} // namespace zephyr::md
