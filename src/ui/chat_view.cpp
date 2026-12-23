#include "ui/chat_view.h"
#include "ui/icons.h"
#include "markdown/highlighter.h"
#include "app/utf.h"
#include <algorithm>
#include <chrono>
#include <cstdio>

namespace zephyr::ui {

namespace {

// Fast FNV-1a hash to detect content changes without comparing full strings
uint64_t hash_bytes(std::string_view s) {
    uint64_t h = 14695981039346656037ULL;
    // Sample head, tail, and stride for huge messages so hashing stays O(1)
    const size_t step = s.size() > 4096 ? s.size() / 1024 : 1;
    for (size_t i = 0; i < s.size(); i += step) {
        h ^= static_cast<unsigned char>(s[i]);
        h *= 1099511628211ULL;
    }
    h ^= s.size();
    h *= 1099511628211ULL;
    return h;
}

bool pt_in_rect(float x, float y, const D2D1_RECT_F& r) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

const wchar_t* choose_ui_font() {
    // Prefer Segoe UI Variable Text on Win11, fallback gracefully to Segoe UI on Win10
    static const wchar_t* kFont = L"Segoe UI";
    return kFont;
}

const wchar_t* choose_mono_font() {
    return L"Consolas";
}

// Helper: solid color drawing effect for DirectWrite inline spans
class ColorEffect : public IDWriteTextRenderer {
public:
    explicit ColorEffect(D2D1_COLOR_F c) : color(c) {}
    D2D1_COLOR_F color;
    // Not used directly; we use a lightweight IUnknown COM object for SetDrawingEffect
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void*, BOOL*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetCurrentTransform(void*, DWRITE_MATRIX*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void*, FLOAT*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE DrawGlyphRun(void*, FLOAT, FLOAT, DWRITE_MEASURING_MODE, const DWRITE_GLYPH_RUN*, const DWRITE_GLYPH_RUN_DESCRIPTION*, IUnknown*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE DrawUnderline(void*, FLOAT, FLOAT, const DWRITE_UNDERLINE*, IUnknown*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE DrawStrikethrough(void*, FLOAT, FLOAT, const DWRITE_STRIKETHROUGH*, IUnknown*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE DrawInlineObject(void*, FLOAT, FLOAT, IDWriteInlineObject*, BOOL, BOOL, IUnknown*) override { return E_NOTIMPL; }
};

// Lightweight custom DirectWrite text renderer that paints per-range brushes via IUnknown effect tag
struct BrushTag : public IUnknown {
    ULONG ref = 1;
    D2D1_COLOR_F color;
    explicit BrushTag(D2D1_COLOR_F c) : color(c) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == __uuidof(IUnknown)) { *ppv = this; AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --ref;
        if (r == 0) delete this;
        return r;
    }
};

class StyledTextRenderer : public IDWriteTextRenderer {
public:
    StyledTextRenderer(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, D2D1_COLOR_F default_color)
        : rt_(rt), brush_(brush), default_color_(default_color) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IDWritePixelSnapping) || riid == __uuidof(IDWriteTextRenderer)) {
            *ppv = this; return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }

    HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void*, BOOL* isDisabled) override {
        *isDisabled = FALSE; return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetCurrentTransform(void*, DWRITE_MATRIX* transform) override {
        rt_->GetTransform(reinterpret_cast<D2D1_MATRIX_3X2_F*>(transform));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void*, FLOAT* pixelsPerDip) override {
        float x = 96.0f, y = 96.0f;
        rt_->GetDpi(&x, &y);
        *pixelsPerDip = x / 96.0f;
        return S_OK;
    }

    D2D1_COLOR_F resolve_color(IUnknown* effect) {
        if (effect) {
            return static_cast<BrushTag*>(effect)->color;
        }
        return default_color_;
    }

    HRESULT STDMETHODCALLTYPE DrawGlyphRun(
        void*, FLOAT originX, FLOAT originY, DWRITE_MEASURING_MODE mode,
        const DWRITE_GLYPH_RUN* glyphRun, const DWRITE_GLYPH_RUN_DESCRIPTION*, IUnknown* effect
    ) override {
        brush_->SetColor(resolve_color(effect));
        rt_->DrawGlyphRun({originX, originY}, glyphRun, brush_, mode);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawUnderline(
        void*, FLOAT originX, FLOAT originY, const DWRITE_UNDERLINE* u, IUnknown* effect
    ) override {
        brush_->SetColor(resolve_color(effect));
        D2D1_RECT_F r = { originX, originY + u->offset, originX + u->width, originY + u->offset + std::max(1.0f, u->thickness) };
        rt_->FillRectangle(r, brush_);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawStrikethrough(
        void*, FLOAT originX, FLOAT originY, const DWRITE_STRIKETHROUGH* s, IUnknown* effect
    ) override {
        brush_->SetColor(resolve_color(effect));
        D2D1_RECT_F r = { originX, originY + s->offset, originX + s->width, originY + s->offset + std::max(1.0f, s->thickness) };
        rt_->FillRectangle(r, brush_);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DrawInlineObject(
        void*, FLOAT, FLOAT, IDWriteInlineObject*, BOOL, BOOL, IUnknown*
    ) override {
        return S_OK;
    }

private:
    ID2D1RenderTarget* rt_;
    ID2D1SolidColorBrush* brush_;
    D2D1_COLOR_F default_color_;
};

} // namespace

void MessageCache::release_layouts() {
    for (auto& b : blocks) {
        if (b.layout) {
            b.layout->Release();
            b.layout = nullptr;
        }
    }
    blocks.clear();
}

ChatView::~ChatView() {
    release_resources();
}

void ChatView::init(IDWriteFactory* dwrite) {
    dwrite_ = dwrite;
    set_fonts(1.0f);
}

void ChatView::release_resources() {
    for (auto& c : cache_) c.release_layouts();
    cache_.clear();
    auto rel = [](IDWriteTextFormat*& p) { if (p) { p->Release(); p = nullptr; } };
    rel(fmt_body_);
    rel(fmt_code_);
    rel(fmt_small_);
    for (auto& h : fmt_heading_) rel(h);
    rel(fmt_welcome_);
    rel(fmt_chip_);
    current_font_scale_ = 0.0f;
}

void ChatView::invalidate_all() {
    for (auto& c : cache_) c.release_layouts();
    cache_.clear();
}

void ChatView::set_fonts(float font_scale) {
    ensure_text_formats(font_scale);
}

void ChatView::ensure_text_formats(float scale) {
    if (!dwrite_ || (std::abs(scale - current_font_scale_) < 0.01f && fmt_body_)) return;

    auto rel = [](IDWriteTextFormat*& p) { if (p) { p->Release(); p = nullptr; } };
    rel(fmt_body_);
    rel(fmt_code_);
    rel(fmt_small_);
    for (auto& h : fmt_heading_) rel(h);
    rel(fmt_welcome_);
    rel(fmt_chip_);

    const wchar_t* ui = choose_ui_font();
    const wchar_t* mono = choose_mono_font();

    dwrite_->CreateTextFormat(ui, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                              DWRITE_FONT_STRETCH_NORMAL, 15.0f * scale, L"en-us", &fmt_body_);
    if (fmt_body_) {
        fmt_body_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        // Slightly taller line height so Hindi Devanagari matras never clip
        fmt_body_->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, 23.5f * scale, 18.0f * scale);
    }

    dwrite_->CreateTextFormat(mono, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                              DWRITE_FONT_STRETCH_NORMAL, 13.0f * scale, L"en-us", &fmt_code_);
    if (fmt_code_) {
        fmt_code_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        fmt_code_->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, 19.5f * scale, 15.0f * scale);
    }

    dwrite_->CreateTextFormat(ui, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                              DWRITE_FONT_STRETCH_NORMAL, 12.0f * scale, L"en-us", &fmt_small_);

    float h_sizes[3] = { 22.0f, 18.5f, 16.0f };
    for (int i = 0; i < 3; ++i) {
        dwrite_->CreateTextFormat(ui, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                  DWRITE_FONT_STRETCH_NORMAL, h_sizes[i] * scale, L"en-us", &fmt_heading_[i]);
        if (fmt_heading_[i]) fmt_heading_[i]->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    }

    dwrite_->CreateTextFormat(ui, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                              DWRITE_FONT_STRETCH_NORMAL, 26.0f * scale, L"en-us", &fmt_welcome_);
    if (fmt_welcome_) fmt_welcome_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);

    dwrite_->CreateTextFormat(ui, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                              DWRITE_FONT_STRETCH_NORMAL, 13.0f * scale, L"en-us", &fmt_chip_);
    if (fmt_chip_) fmt_chip_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);

    current_font_scale_ = scale;
}

void ChatView::evict_lru_layouts() {
    // Hard cap on cached DirectWrite layouts to keep RAM tiny on 2 GB PCs!
    constexpr size_t kMaxCachedMessages = 24;
    size_t loaded = 0;
    for (const auto& c : cache_) {
        if (!c.blocks.empty()) ++loaded;
    }
    while (loaded > kMaxCachedMessages) {
        size_t victim = cache_.size();
        uint64_t oldest = UINT64_MAX;
        for (size_t i = 0; i < cache_.size(); ++i) {
            if (!cache_[i].blocks.empty() && cache_[i].last_used_frame < oldest) {
                oldest = cache_[i].last_used_frame;
                victim = i;
            }
        }
        if (victim == cache_.size()) break;
        cache_[victim].release_layouts();
        --loaded;
    }
}

void ChatView::layout_message(
    size_t idx,
    const ChatMessage& msg,
    const Theme& theme,
    float content_w,
    float font_scale
) {
    ensure_text_formats(font_scale);
    auto& c = cache_[idx];
    uint64_t h = hash_bytes(msg.content);
    bool is_user = (msg.role == Role::User);
    float max_w = is_user ? std::min(content_w * 0.78f, 580.0f) : content_w;

    if (!c.blocks.empty() &&
        c.id == msg.id &&
        c.content_len == msg.content.size() &&
        c.content_hash == h &&
        std::abs(c.layout_width - max_w) < 1.0f &&
        c.is_dark == theme.is_dark &&
        c.is_streaming == msg.is_streaming &&
        std::abs(c.font_scale - font_scale) < 0.01f) {
        c.last_used_frame = frame_counter_;
        return;
    }

    c.release_layouts();
    c.id = msg.id;
    c.content_len = msg.content.size();
    c.content_hash = h;
    c.layout_width = max_w;
    c.is_dark = theme.is_dark;
    c.is_streaming = msg.is_streaming;
    c.font_scale = font_scale;
    c.last_used_frame = frame_counter_;

    std::string display_text = msg.content;
    if (msg.is_streaming && display_text.empty()) {
        display_text = "Thinking...";
    }

    std::vector<md::Block> parsed;
    if (is_user) {
        md::Block b;
        b.type = md::BlockType::Paragraph;
        b.text = utf8_to_wide(display_text);
        parsed.push_back(std::move(b));
    } else {
        parsed = md::parse_markdown(display_text);
    }

    float y = 0.0f;
    const float code_hdr_h = 32.0f;
    const float code_pad = 14.0f;
    if (!is_user) {
        y = 26.0f; // space for crisp Siku avatar + label header
    }

    for (auto& blk : parsed) {
        RenderedBlock rb;
        rb.block = std::move(blk);
        float block_gap = 10.0f;

        if (rb.block.type == md::BlockType::HorizontalRule) {
            rb.bounds = { 0, y + 6.0f, max_w, y + 7.0f };
            rb.height = 14.0f;
            y += rb.height;
            c.blocks.push_back(std::move(rb));
            continue;
        }

        if (rb.block.type == md::BlockType::CodeBlock) {
            float inner_w = std::max(80.0f, max_w - code_pad * 2.0f);
            IDWriteTextLayout* layout = nullptr;
            if (dwrite_ && fmt_code_) {
                dwrite_->CreateTextLayout(
                    rb.block.text.c_str(),
                    static_cast<UINT32>(rb.block.text.size()),
                    fmt_code_, inner_w, 100000.0f, &layout
                );
                if (layout) {
                    // Apply fast syntax highlighting using BrushTag drawing effects
                    auto hl = md::highlight_code(rb.block.text, rb.block.language);
                    for (const auto& sp : hl) {
                        D2D1_COLOR_F col = theme.text_code;
                        switch (sp.kind) {
                            case md::TokenKind::Keyword:      col = theme.syn_keyword; break;
                            case md::TokenKind::Type:         col = theme.syn_type; break;
                            case md::TokenKind::String:       col = theme.syn_string; break;
                            case md::TokenKind::Comment:      col = theme.syn_comment; break;
                            case md::TokenKind::Number:       col = theme.syn_number; break;
                            case md::TokenKind::Function:     col = theme.syn_function; break;
                            case md::TokenKind::Preprocessor: col = theme.syn_preproc; break;
                            default: break;
                        }
                        auto* tag = new BrushTag(col);
                        DWRITE_TEXT_RANGE rng{ sp.start, sp.length };
                        layout->SetDrawingEffect(tag, rng);
                        tag->Release();
                    }
                    DWRITE_TEXT_METRICS tm{};
                    layout->GetMetrics(&tm);
                    float text_h = std::max(20.0f, tm.height);
                    rb.layout = layout;
                    rb.height = code_hdr_h + code_pad * 2.0f + text_h;
                    rb.bounds = { 0, y, max_w, y + rb.height };
                    rb.content_left = code_pad;
                    rb.content_top = y + code_hdr_h + code_pad;
                    rb.copy_btn = { max_w - 84.0f, y + 4.0f, max_w - 8.0f, y + code_hdr_h - 4.0f };
                    y += rb.height + block_gap;
                    c.blocks.push_back(std::move(rb));
                    continue;
                }
            }
        }

        if (rb.block.type == md::BlockType::Table && !rb.block.table_rows.empty()) {
            // Render table as clean formatted tab-aligned text for speed & low memory
            std::wstring flat;
            for (size_t r = 0; r < rb.block.table_rows.size(); ++r) {
                for (size_t col = 0; col < rb.block.table_rows[r].size(); ++col) {
                    if (col > 0) flat += L"   |   ";
                    flat += rb.block.table_rows[r][col];
                }
                if (r == 0) {
                    flat += L"\n";
                    for (size_t k = 0; k < 48; ++k) flat += L"─";
                }
                if (r + 1 < rb.block.table_rows.size()) flat += L"\n";
            }
            rb.block.text = std::move(flat);
            IDWriteTextLayout* layout = nullptr;
            if (dwrite_ && fmt_code_) {
                dwrite_->CreateTextLayout(rb.block.text.c_str(), static_cast<UINT32>(rb.block.text.size()),
                                          fmt_code_, std::max(80.0f, max_w - 20.0f), 100000.0f, &layout);
                if (layout) {
                    DWRITE_TEXT_METRICS tm{};
                    layout->GetMetrics(&tm);
                    rb.layout = layout;
                    rb.height = tm.height + 16.0f;
                    rb.bounds = { 0, y, max_w, y + rb.height };
                    rb.content_left = 10.0f;
                    rb.content_top = y + 8.0f;
                    y += rb.height + block_gap;
                    c.blocks.push_back(std::move(rb));
                    continue;
                }
            }
        }

        // Heading / Paragraph / Quote / ListItem
        IDWriteTextFormat* fmt = fmt_body_;
        float indent = 0.0f;
        float top_pad = 0.0f;
        if (rb.block.type == md::BlockType::Heading) {
            int hi = std::clamp(rb.block.level - 1, 0, 2);
            fmt = fmt_heading_[hi];
            top_pad = (hi == 0 ? 8.0f : 4.0f);
            block_gap = 6.0f;
        } else if (rb.block.type == md::BlockType::Quote) {
            indent = 16.0f;
        } else if (rb.block.type == md::BlockType::ListItem) {
            indent = 22.0f + rb.block.level * 18.0f;
            block_gap = 5.0f;
        }

        float avail_w = std::max(40.0f, max_w - indent);
        IDWriteTextLayout* layout = nullptr;
        if (dwrite_ && fmt) {
            dwrite_->CreateTextLayout(
                rb.block.text.c_str(),
                static_cast<UINT32>(rb.block.text.size()),
                fmt, avail_w, 100000.0f, &layout
            );
            if (layout) {
                for (const auto& sp : rb.block.spans) {
                    DWRITE_TEXT_RANGE rng{ static_cast<UINT32>(sp.start), static_cast<UINT32>(sp.length) };
                    if (sp.style & static_cast<uint8_t>(md::InlineStyle::Bold))
                        layout->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, rng);
                    if (sp.style & static_cast<uint8_t>(md::InlineStyle::Italic))
                        layout->SetFontStyle(DWRITE_FONT_STYLE_ITALIC, rng);
                    if (sp.style & static_cast<uint8_t>(md::InlineStyle::Strikethrough))
                        layout->SetStrikethrough(TRUE, rng);
                    if (sp.style & static_cast<uint8_t>(md::InlineStyle::Code)) {
                        layout->SetFontFamilyName(choose_mono_font(), rng);
                        layout->SetFontSize(13.2f * font_scale, rng);
                        auto* tag = new BrushTag(theme.accent);
                        layout->SetDrawingEffect(tag, rng);
                        tag->Release();
                    }
                    if (sp.style & static_cast<uint8_t>(md::InlineStyle::Link)) {
                        layout->SetUnderline(TRUE, rng);
                        auto* tag = new BrushTag(theme.link);
                        layout->SetDrawingEffect(tag, rng);
                        tag->Release();
                    }
                }
                DWRITE_TEXT_METRICS tm{};
                layout->GetMetrics(&tm);
                rb.layout = layout;
                rb.content_left = indent;
                rb.content_top = y + top_pad;
                rb.height = top_pad + std::max(18.0f, tm.height);
                rb.bounds = { 0, y, is_user ? std::min(max_w, tm.widthIncludingTrailingWhitespace + 2.0f) : max_w, y + rb.height };
                y += rb.height + (is_user ? 0.0f : block_gap);
            }
        }
        c.blocks.push_back(std::move(rb));
    }

    if (is_user) {
        c.height = std::max(24.0f, y) + 22.0f; // bubble padding
    } else {
        c.height = std::max(24.0f, y) + 28.0f; // bottom action bar space
    }
}

void ChatView::draw(
    ID2D1RenderTarget* rt,
    ID2D1SolidColorBrush* brush,
    const Theme& theme,
    const D2D1_RECT_F& viewport,
    const std::vector<ChatMessage>& messages,
    bool has_older,
    const std::string& active_model_label,
    bool has_api_key_or_local,
    float font_scale,
    int memory_count,
    float& scroll_y,
    float& max_scroll_y
) {
    auto t0 = std::chrono::steady_clock::now();
    ++frame_counter_;
    ensure_text_formats(font_scale);

    float vw = viewport.right - viewport.left;
    float vh = viewport.bottom - viewport.top;
    float content_w = std::min(760.0f, std::max(260.0f, vw - 56.0f));
    float content_x = viewport.left + (vw - content_w) * 0.5f;
    last_content_x_ = content_x;
    last_content_w_ = content_w;
    has_older_visible_ = has_older;

    rt->PushAxisAlignedClip(viewport, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    // Empty welcome state (Siku — Pink & Winter Frost theme!)
    if (messages.empty()) {
        max_scroll_y = 0.0f;
        scroll_y = 0.0f;
        starter_chips_.clear();
        float cx = viewport.left + vw * 0.5f;
        // Dynamically center entire welcome block so all 4 starter cards fit cleanly even on compact windows
        const bool compact = (vh < 460.0f);
        const float logo_r = compact ? 22.0f : 26.0f;
        const float chip_h = compact ? 58.0f : 64.0f;
        const float chip_gap = compact ? 10.0f : 12.0f;
        const float total_block_h = (logo_r * 2.0f + 16.0f) + 56.0f + 36.0f + 18.0f + (chip_h * 2.0f + chip_gap);
        float top_y = viewport.top + std::max(14.0f, (vh - total_block_h) * 0.46f);
        float logo_cy = top_y + logo_r * 1.1f;

        // Delicate static winter snowflakes & frosty pink sparkles (0 timers, 0% idle CPU!)
        brush->SetColor(D2D1::ColorF(theme.accent_alt.r, theme.accent_alt.g, theme.accent_alt.b, theme.is_dark ? 0.20f : 0.30f));
        icons::draw_snowflake(rt, brush, viewport.left + vw * 0.13f, viewport.top + vh * 0.20f, 15.0f, 1.3f);
        icons::draw_snowflake(rt, brush, viewport.left + vw * 0.87f, viewport.top + vh * 0.22f, 18.0f, 1.3f);
        icons::draw_snowflake(rt, brush, viewport.left + vw * 0.11f, viewport.top + vh * 0.72f, 12.0f, 1.2f);
        icons::draw_snowflake(rt, brush, viewport.left + vw * 0.90f, viewport.top + vh * 0.68f, 14.0f, 1.2f);
        brush->SetColor(D2D1::ColorF(theme.accent.r, theme.accent.g, theme.accent.b, theme.is_dark ? 0.32f : 0.26f));
        icons::draw_snowflake(rt, brush, viewport.left + vw * 0.15f, viewport.top + vh * 0.36f, 8.0f, 1.0f);
        icons::draw_snowflake(rt, brush, viewport.left + vw * 0.85f, viewport.top + vh * 0.38f, 9.0f, 1.0f);
        icons::draw_sparkle(rt, brush, viewport.left + vw * 0.10f, viewport.top + vh * 0.50f, 5.0f, 1.1f);
        icons::draw_sparkle(rt, brush, viewport.left + vw * 0.91f, viewport.top + vh * 0.48f, 6.0f, 1.2f);

        // Soft ambient snow dots
        brush->SetColor(D2D1::ColorF(theme.accent_alt.r, theme.accent_alt.g, theme.accent_alt.b, theme.is_dark ? 0.26f : 0.40f));
        rt->FillEllipse(D2D1::Ellipse({ viewport.left + vw * 0.30f, viewport.top + vh * 0.14f }, 2.5f, 2.5f), brush);
        rt->FillEllipse(D2D1::Ellipse({ viewport.left + vw * 0.66f, viewport.top + vh * 0.12f }, 3.0f, 3.0f), brush);
        rt->FillEllipse(D2D1::Ellipse({ viewport.left + vw * 0.92f, viewport.top + vh * 0.56f }, 2.2f, 2.2f), brush);
        rt->FillEllipse(D2D1::Ellipse({ viewport.left + vw * 0.08f, viewport.top + vh * 0.62f }, 2.8f, 2.8f), brush);

        // Siku Winter Snowflake emblem
        icons::draw_zephyr_logo(rt, brush, theme.accent, theme.accent_alt, cx, logo_cy, logo_r);

        // Greeting + concise bilingual subtitle
        float cy = logo_cy + logo_r * 1.48f;
        std::wstring title = L"Hi! I'm Siku";
        brush->SetColor(theme.text_primary);
        if (fmt_welcome_) {
            rt->DrawText(title.c_str(), static_cast<UINT32>(title.size()), fmt_welcome_,
                         { viewport.left + 20.0f, cy, viewport.right - 20.0f, cy + 34.0f }, brush);
        }
        std::wstring subtitle = L"Talk in Hindi or English  ·  Control your PC hands-free";
        brush->SetColor(theme.text_muted);
        if (fmt_small_) {
            fmt_small_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            rt->DrawText(subtitle.c_str(), static_cast<UINT32>(subtitle.size()), fmt_small_,
                         { viewport.left + 20.0f, cy + 34.0f, viewport.right - 20.0f, cy + 52.0f }, brush);
            fmt_small_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }

        // Active status + Memory count pill (tightly fitted to text width!)
        std::string mem_part = memory_count > 0 ? ("  ·  " + std::to_string(memory_count) + " memories") : "";
        std::wstring badge = has_api_key_or_local
            ? utf8_to_wide("Hindi + Sonia  ·  " + active_model_label + mem_part)
            : L"Configure API Key or Local Model in Settings";
        float est_w = static_cast<float>(badge.size()) * 6.3f + 46.0f;
        float pill_w = std::min(content_w, std::max(240.0f, est_w));
        float pill_y = cy + 60.0f;
        setup_pill_rect_ = { cx - pill_w * 0.5f, pill_y, cx + pill_w * 0.5f, pill_y + 28.0f };
        brush->SetColor(hover_setup_pill_ ? theme.bg_hover : theme.bg_elevated);
        rt->FillRoundedRectangle(D2D1::RoundedRect(setup_pill_rect_, 14.0f, 14.0f), brush);
        brush->SetColor(has_api_key_or_local ? theme.border : theme.accent);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(setup_pill_rect_, 14.0f, 14.0f), brush, 1.1f);
        // Live tiny status dot inside pill
        brush->SetColor(has_api_key_or_local ? hex_color(0x22C55E) : theme.accent);
        rt->FillEllipse(D2D1::Ellipse({ setup_pill_rect_.left + 15.0f, (setup_pill_rect_.top + setup_pill_rect_.bottom) * 0.5f }, 3.4f, 3.4f), brush);
        brush->SetColor(has_api_key_or_local ? theme.text_secondary : theme.accent);
        if (fmt_small_) {
            fmt_small_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            fmt_small_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            rt->DrawText(badge.c_str(), static_cast<UINT32>(badge.size()), fmt_small_,
                         { setup_pill_rect_.left + 22.0f, setup_pill_rect_.top, setup_pill_rect_.right - 10.0f, setup_pill_rect_.bottom }, brush);
            fmt_small_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            fmt_small_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        }

        // Sleek 2x2 quick action starter chips with distinct tinted icon badges
        struct Starter { const char* label; const char* sub; const char* prompt; };
        static const Starter kStarters[] = {
            { "Close Tab",            "Browser control",   "close tab" },
            { "Play Lo-Fi Music",     "Video / YouTube",   "play lo-fi chill beats in chrome" },
            { "Code in Notepad",      "AI writes & opens", "open notepad and write code for fibonacci in python" },
            { "My Memories & PC",     "Show saved facts",  "show memories" },
        };
        float grid_w = std::min(content_w, 576.0f);
        float chip_w = (grid_w - chip_gap) * 0.5f;
        float grid_x = cx - grid_w * 0.5f;
        float grid_y = pill_y + 48.0f;

        for (int i = 0; i < 4; ++i) {
            int r = i / 2, col = i % 2;
            D2D1_RECT_F rc = {
                grid_x + col * (chip_w + chip_gap),
                grid_y + r * (chip_h + chip_gap),
                grid_x + col * (chip_w + chip_gap) + chip_w,
                grid_y + r * (chip_h + chip_gap) + chip_h
            };
            starter_chips_.push_back({ rc, kStarters[i].prompt, i });

            bool is_hov = (hover_chip_ == i);
            // Soft zero-cost drop shadow
            brush->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, theme.is_dark ? 0.22f : 0.05f));
            rt->FillRoundedRectangle(D2D1::RoundedRect({ rc.left, rc.top + 2.0f, rc.right, rc.bottom + 2.0f }, 14.0f, 14.0f), brush);
            brush->SetColor(is_hov ? theme.bg_hover : theme.bg_elevated);
            rt->FillRoundedRectangle(D2D1::RoundedRect(rc, 14.0f, 14.0f), brush);
            brush->SetColor(is_hov ? theme.accent : theme.border);
            rt->DrawRoundedRectangle(D2D1::RoundedRect(rc, 14.0f, 14.0f), brush, is_hov ? 1.5f : 1.0f);

            // Soft tinted square icon badge
            D2D1_COLOR_F ic_col = (i % 2 == 0) ? theme.accent : theme.accent_alt;
            D2D1_RECT_F badge_rc = { rc.left + 13.0f, (rc.top + rc.bottom) * 0.5f - 17.0f, rc.left + 47.0f, (rc.top + rc.bottom) * 0.5f + 17.0f };
            brush->SetColor(D2D1::ColorF(ic_col.r, ic_col.g, ic_col.b, theme.is_dark ? 0.16f : 0.13f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(badge_rc, 9.0f, 9.0f), brush);
            brush->SetColor(ic_col);
            float icx = (badge_rc.left + badge_rc.right) * 0.5f;
            float icy = (badge_rc.top + badge_rc.bottom) * 0.5f;
            if (i == 0) icons::draw_tab_icon(rt, brush, icx, icy, 8.2f, 1.3f);
            else if (i == 1) icons::draw_music_note(rt, brush, icx, icy, 8.0f, 1.4f);
            else if (i == 2) icons::draw_code_brackets(rt, brush, icx, icy, 8.0f, 1.4f);
            else icons::draw_bookmark_heart(rt, brush, icx, icy, 8.0f, 1.3f);

            std::wstring lbl = utf8_to_wide(kStarters[i].label);
            std::wstring sub = utf8_to_wide(kStarters[i].sub);
            brush->SetColor(theme.text_primary);
            if (fmt_chip_) {
                rt->DrawText(lbl.c_str(), static_cast<UINT32>(lbl.size()), fmt_chip_,
                             { rc.left + 58.0f, rc.top + 14.0f, rc.right - 12.0f, rc.top + 36.0f }, brush);
            }
            brush->SetColor(theme.text_muted);
            if (fmt_small_) {
                rt->DrawText(sub.c_str(), static_cast<UINT32>(sub.size()), fmt_small_,
                             { rc.left + 58.0f, rc.top + 35.0f, rc.right - 12.0f, rc.bottom - 10.0f }, brush);
            }
        }

        rt->PopAxisAlignedClip();
        last_paint_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        return;
    }

    // Resize cache to match message count
    if (cache_.size() != messages.size()) {
        for (auto& c : cache_) c.release_layouts();
        cache_.resize(messages.size());
    }

    // Compute vertical positions lazily
    float total_y = 20.0f;
    if (has_older) {
        load_older_rect_ = { content_x + content_w * 0.5f - 95.0f, total_y, content_x + content_w * 0.5f + 95.0f, total_y + 30.0f };
        total_y += 42.0f;
    }

    for (size_t i = 0; i < messages.size(); ++i) {
        layout_message(i, messages[i], theme, content_w, font_scale);
        cache_[i].y_top = total_y;
        total_y += cache_[i].height + 18.0f;
    }
    total_y += 18.0f; // bottom breathing room

    max_scroll_y = std::max(0.0f, total_y - vh);
    scroll_y = std::clamp(scroll_y, 0.0f, max_scroll_y);

    // Draw "Load older messages" pill if visible
    if (has_older) {
        D2D1_RECT_F rc = {
            load_older_rect_.left,
            viewport.top + load_older_rect_.top - scroll_y,
            load_older_rect_.right,
            viewport.top + load_older_rect_.bottom - scroll_y
        };
        if (rc.bottom >= viewport.top && rc.top <= viewport.bottom) {
            brush->SetColor(hover_load_older_ ? theme.bg_hover : theme.bg_elevated);
            rt->FillRoundedRectangle(D2D1::RoundedRect(rc, 14.0f, 14.0f), brush);
            brush->SetColor(theme.border);
            rt->DrawRoundedRectangle(D2D1::RoundedRect(rc, 14.0f, 14.0f), brush, 1.0f);
            brush->SetColor(theme.text_secondary);
            std::wstring txt = L"Load older messages";
            if (fmt_small_) {
                fmt_small_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                fmt_small_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                rt->DrawText(txt.c_str(), static_cast<UINT32>(txt.size()), fmt_small_, rc, brush);
                fmt_small_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                fmt_small_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            }
        }
    }

    StyledTextRenderer text_renderer(rt, brush, theme.text_primary);
    uint64_t now_ms = GetTickCount64();

    // Virtualized draw loop: render ONLY visible messages!
    for (size_t i = 0; i < messages.size(); ++i) {
        auto& c = cache_[i];
        float msg_top = viewport.top + c.y_top - scroll_y;
        float msg_bot = msg_top + c.height;
        if (msg_bot < viewport.top - 40.0f || msg_top > viewport.bottom + 40.0f) continue;

        const auto& msg = messages[i];
        bool is_user = (msg.role == Role::User);

        if (is_user) {
            float bubble_w = 0.0f;
            for (const auto& rb : c.blocks) bubble_w = std::max(bubble_w, rb.bounds.right - rb.bounds.left);
            bubble_w = std::min(c.layout_width + 32.0f, std::max(52.0f, bubble_w + 32.0f));
            float bx = content_x + content_w - bubble_w;
            D2D1_RECT_F bubble = { bx, msg_top, bx + bubble_w, msg_top + c.height };

            // Soft drop shadow + bordered pink winter bubble
            brush->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, theme.is_dark ? 0.24f : 0.05f));
            rt->FillRoundedRectangle(D2D1::RoundedRect({ bubble.left, bubble.top + 2.0f, bubble.right, bubble.bottom + 2.0f }, 18.0f, 18.0f), brush);
            brush->SetColor(theme.bg_user_bubble);
            rt->FillRoundedRectangle(D2D1::RoundedRect(bubble, 18.0f, 18.0f), brush);
            brush->SetColor(D2D1::ColorF(theme.accent.r, theme.accent.g, theme.accent.b, theme.is_dark ? 0.28f : 0.24f));
            rt->DrawRoundedRectangle(D2D1::RoundedRect(bubble, 18.0f, 18.0f), brush, 1.0f);

            for (size_t bi = 0; bi < c.blocks.size(); ++bi) {
                const auto& rb = c.blocks[bi];
                if (!rb.layout) continue;
                float tx = bx + 16.0f;
                float ty = msg_top + 11.0f + rb.content_top;

                // Selection highlight
                if (has_selection_ && sel_msg_ == i && sel_block_ == bi && sel_anchor_ != sel_caret_) {
                    UINT32 st = std::min(sel_anchor_, sel_caret_);
                    UINT32 ln = std::max(sel_anchor_, sel_caret_) - st;
                    DWRITE_HIT_TEST_METRICS htm[16];
                    UINT32 count = 0;
                    rb.layout->HitTestTextRange(st, ln, tx, ty, htm, 16, &count);
                    brush->SetColor(theme.selection_bg);
                    for (UINT32 k = 0; k < count; ++k) {
                        rt->FillRectangle({ htm[k].left, htm[k].top, htm[k].left + htm[k].width, htm[k].top + htm[k].height }, brush);
                    }
                }

                brush->SetColor(theme.text_primary);
                rt->DrawTextLayout({ tx, ty }, rb.layout, brush);
            }

            // Copy button to left of bubble on hover
            c.copy_msg_btn = { bx - 34.0f, msg_top + c.height * 0.5f - 13.0f, bx - 8.0f, msg_top + c.height * 0.5f + 13.0f };
            c.regen_btn = {};
            if (hover_msg_ == static_cast<int>(i) || (copied_msg_ == static_cast<int>(i) && copied_block_ == -1 && now_ms < copied_until_ms_)) {
                bool is_copied = (copied_msg_ == static_cast<int>(i) && copied_block_ == -1 && now_ms < copied_until_ms_);
                brush->SetColor(is_copied ? theme.accent : (hover_copy_msg_ && hover_msg_ == static_cast<int>(i) ? theme.text_primary : theme.text_muted));
                float icx = (c.copy_msg_btn.left + c.copy_msg_btn.right) * 0.5f;
                float icy = (c.copy_msg_btn.top + c.copy_msg_btn.bottom) * 0.5f;
                if (is_copied) icons::draw_check(rt, brush, icx, icy, 5.5f);
                else icons::draw_copy(rt, brush, icx, icy, 5.5f);
            }
        } else {
            // Assistant message (clean full-width layout with Siku vector avatar + label)
            float ax = content_x;
            icons::draw_zephyr_logo(rt, brush, theme.accent, theme.accent_alt, ax + 10.0f, msg_top + 10.0f, 9.0f);
            brush->SetColor(theme.text_secondary);
            if (fmt_small_) {
                fmt_small_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                rt->DrawText(L"Siku", 4, fmt_small_, { ax + 26.0f, msg_top, ax + 140.0f, msg_top + 20.0f }, brush);
                fmt_small_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            }
            if (msg.is_error) {
                D2D1_RECT_F err_rc = { ax - 10.0f, msg_top + 22.0f, ax + content_w + 10.0f, msg_top + c.height - 20.0f };
                brush->SetColor(theme.bg_error);
                rt->FillRoundedRectangle(D2D1::RoundedRect(err_rc, 10.0f, 10.0f), brush);
            }

            for (size_t bi = 0; bi < c.blocks.size(); ++bi) {
                const auto& rb = c.blocks[bi];
                float by = msg_top + rb.bounds.top;

                if (rb.block.type == md::BlockType::HorizontalRule) {
                    brush->SetColor(theme.border);
                    rt->DrawLine({ ax, by }, { ax + content_w, by }, brush, 1.0f);
                    continue;
                }

                if (rb.block.type == md::BlockType::CodeBlock) {
                    D2D1_RECT_F card = { ax, by, ax + content_w, by + rb.height };
                    D2D1_RECT_F hdr  = { ax, by, ax + content_w, by + 32.0f };

                    brush->SetColor(theme.bg_code);
                    rt->FillRoundedRectangle(D2D1::RoundedRect(card, 10.0f, 10.0f), brush);
                    brush->SetColor(theme.bg_code_header);
                    rt->FillRoundedRectangle(D2D1::RoundedRect(hdr, 10.0f, 10.0f), brush);
                    rt->FillRectangle({ ax, by + 18.0f, ax + content_w, by + 32.0f }, brush);
                    brush->SetColor(theme.border);
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(card, 10.0f, 10.0f), brush, 1.0f);

                    // Pink accent dot + Language label
                    brush->SetColor(theme.accent);
                    rt->FillEllipse(D2D1::Ellipse({ ax + 14.0f, by + 16.0f }, 3.2f, 3.2f), brush);
                    std::wstring lang = utf8_to_wide(rb.block.language.empty() ? "code" : rb.block.language);
                    brush->SetColor(theme.text_muted);
                    if (fmt_small_) {
                        fmt_small_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        rt->DrawText(lang.c_str(), static_cast<UINT32>(lang.size()), fmt_small_,
                                     { ax + 24.0f, by, ax + 180.0f, by + 32.0f }, brush);
                        fmt_small_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                    }

                    // Copy code button
                    bool code_copied = (copied_msg_ == static_cast<int>(i) && copied_block_ == static_cast<int>(bi) && now_ms < copied_until_ms_);
                    D2D1_RECT_F cbtn = { ax + rb.copy_btn.left, msg_top + rb.copy_btn.top, ax + rb.copy_btn.right, msg_top + rb.copy_btn.bottom };
                    if (hover_msg_ == static_cast<int>(i) && hover_code_block_ == static_cast<int>(bi)) {
                        brush->SetColor(theme.bg_hover);
                        rt->FillRoundedRectangle(D2D1::RoundedRect(cbtn, 5.0f, 5.0f), brush);
                    }
                    brush->SetColor(code_copied ? theme.accent : theme.text_secondary);
                    if (code_copied) icons::draw_check(rt, brush, cbtn.left + 12.0f, (cbtn.top + cbtn.bottom) * 0.5f, 4.5f, 1.5f);
                    else icons::draw_copy(rt, brush, cbtn.left + 12.0f, (cbtn.top + cbtn.bottom) * 0.5f, 4.5f, 1.2f);
                    std::wstring clbl = code_copied ? L"Copied" : L"Copy";
                    if (fmt_small_) {
                        fmt_small_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                        rt->DrawText(clbl.c_str(), static_cast<UINT32>(clbl.size()), fmt_small_,
                                     { cbtn.left + 22.0f, cbtn.top, cbtn.right - 2.0f, cbtn.bottom }, brush);
                        fmt_small_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                    }

                    // Code text with selection + syntax colors
                    if (rb.layout) {
                        float tx = ax + rb.content_left;
                        float ty = msg_top + rb.content_top;
                        if (has_selection_ && sel_msg_ == i && sel_block_ == bi && sel_anchor_ != sel_caret_) {
                            UINT32 st = std::min(sel_anchor_, sel_caret_);
                            UINT32 ln = std::max(sel_anchor_, sel_caret_) - st;
                            DWRITE_HIT_TEST_METRICS htm[32];
                            UINT32 count = 0;
                            rb.layout->HitTestTextRange(st, ln, tx, ty, htm, 32, &count);
                            brush->SetColor(theme.selection_bg);
                            for (UINT32 k = 0; k < count; ++k) {
                                rt->FillRectangle({ htm[k].left, htm[k].top, htm[k].left + htm[k].width, htm[k].top + htm[k].height }, brush);
                            }
                        }
                        StyledTextRenderer code_renderer(rt, brush, theme.text_code);
                        rb.layout->Draw(nullptr, &code_renderer, tx, ty);
                    }
                    continue;
                }

                if (rb.block.type == md::BlockType::Table && rb.layout) {
                    D2D1_RECT_F tr = { ax, by, ax + content_w, by + rb.height };
                    brush->SetColor(theme.bg_elevated);
                    rt->FillRoundedRectangle(D2D1::RoundedRect(tr, 8.0f, 8.0f), brush);
                    brush->SetColor(theme.border);
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(tr, 8.0f, 8.0f), brush, 1.0f);
                    brush->SetColor(theme.text_primary);
                    rt->DrawTextLayout({ ax + rb.content_left, msg_top + rb.content_top }, rb.layout, brush);
                    continue;
                }

                if (rb.block.type == md::BlockType::Quote) {
                    brush->SetColor(theme.accent);
                    rt->FillRoundedRectangle(D2D1::RoundedRect({ ax, by + 2.0f, ax + 3.5f, by + rb.height - 2.0f }, 2.0f, 2.0f), brush);
                }

                if (rb.block.type == md::BlockType::ListItem) {
                    std::wstring mk = utf8_to_wide(rb.block.list_marker);
                    brush->SetColor(theme.text_secondary);
                    if (fmt_body_) {
                        float mx = ax + rb.block.level * 18.0f + (rb.block.ordered ? 0.0f : 6.0f);
                        rt->DrawText(mk.c_str(), static_cast<UINT32>(mk.size()), fmt_body_,
                                     { mx, msg_top + rb.content_top, ax + rb.content_left, msg_top + rb.content_top + 24.0f }, brush);
                    }
                }

                if (rb.layout) {
                    float tx = ax + rb.content_left;
                    float ty = msg_top + rb.content_top;

                    if (has_selection_ && sel_msg_ == i && sel_block_ == bi && sel_anchor_ != sel_caret_) {
                        UINT32 st = std::min(sel_anchor_, sel_caret_);
                        UINT32 ln = std::max(sel_anchor_, sel_caret_) - st;
                        DWRITE_HIT_TEST_METRICS htm[32];
                        UINT32 count = 0;
                        rb.layout->HitTestTextRange(st, ln, tx, ty, htm, 32, &count);
                        brush->SetColor(theme.selection_bg);
                        for (UINT32 k = 0; k < count; ++k) {
                            rt->FillRectangle({ htm[k].left, htm[k].top, htm[k].left + htm[k].width, htm[k].top + htm[k].height }, brush);
                        }
                    }

                    D2D1_COLOR_F base_col = msg.is_error ? theme.text_error
                                          : (rb.block.type == md::BlockType::Quote ? theme.text_secondary : theme.text_primary);
                    StyledTextRenderer rdr(rt, brush, base_col);
                    rb.layout->Draw(nullptr, &rdr, tx, ty);
                }
            }

            // Streaming indicator dot
            if (msg.is_streaming) {
                float dy = msg_top + c.height - 20.0f;
                brush->SetColor(theme.accent);
                rt->FillEllipse(D2D1::Ellipse({ ax + 5.0f, dy }, 4.0f, 4.0f), brush);
            } else {
                // Action bar: Copy | Regenerate | Latency badge
                float ay = msg_top + c.height - 22.0f;
                c.copy_msg_btn = { ax, ay - 2.0f, ax + 24.0f, ay + 20.0f };
                c.regen_btn    = { ax + 28.0f, ay - 2.0f, ax + 52.0f, ay + 20.0f };

                bool is_copied = (copied_msg_ == static_cast<int>(i) && copied_block_ == -1 && now_ms < copied_until_ms_);
                brush->SetColor(is_copied ? theme.accent : (hover_msg_ == static_cast<int>(i) && hover_copy_msg_ ? theme.text_primary : theme.text_muted));
                if (is_copied) icons::draw_check(rt, brush, c.copy_msg_btn.left + 10.0f, ay + 9.0f, 5.0f);
                else icons::draw_copy(rt, brush, c.copy_msg_btn.left + 10.0f, ay + 9.0f, 5.0f);

                brush->SetColor(hover_msg_ == static_cast<int>(i) && hover_regen_ ? theme.text_primary : theme.text_muted);
                icons::draw_regenerate(rt, brush, c.regen_btn.left + 10.0f, ay + 9.0f, 5.2f);

                if (msg.latency_ms > 0.0 && fmt_small_) {
                    char stats[64];
                    if (msg.ttft_ms > 0.0) {
                        std::snprintf(stats, sizeof(stats), "%.0fms TTFT  ·  %.2fs", msg.ttft_ms, msg.latency_ms / 1000.0);
                    } else {
                        std::snprintf(stats, sizeof(stats), "%.2fs", msg.latency_ms / 1000.0);
                    }
                    std::wstring ws = utf8_to_wide(stats);
                    brush->SetColor(theme.text_muted);
                    rt->DrawText(ws.c_str(), static_cast<UINT32>(ws.size()), fmt_small_,
                                 { ax + 62.0f, ay + 1.0f, ax + 300.0f, ay + 20.0f }, brush);
                }
            }
        }
    }

    // Minimalist scrollbar thumb
    if (max_scroll_y > 1.0f) {
        float track_h = vh - 12.0f;
        float thumb_h = std::max(32.0f, track_h * (vh / (vh + max_scroll_y)));
        float thumb_y = viewport.top + 6.0f + (track_h - thumb_h) * (scroll_y / max_scroll_y);
        brush->SetColor(theme.scrollbar);
        rt->FillRoundedRectangle(D2D1::RoundedRect({ viewport.right - 9.0f, thumb_y, viewport.right - 3.0f, thumb_y + thumb_h }, 3.0f, 3.0f), brush);
    }

    evict_lru_layouts();
    rt->PopAxisAlignedClip();
    last_paint_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

ChatAction ChatView::on_click(float x, float y, const D2D1_RECT_F& viewport, float scroll_y, const std::vector<ChatMessage>& messages) {
    ChatAction act;
    if (!pt_in_rect(x, y, viewport)) return act;

    if (messages.empty()) {
        if (pt_in_rect(x, y, setup_pill_rect_)) {
            act.type = ChatActionType::OpenSettings;
            return act;
        }
        for (const auto& ch : starter_chips_) {
            if (pt_in_rect(x, y, ch.rect)) {
                act.type = ChatActionType::StarterPrompt;
                act.text = ch.prompt;
                act.char_idx = ch.char_idx;
                return act;
            }
        }
        return act;
    }

    if (has_older_visible_) {
        D2D1_RECT_F rc = {
            load_older_rect_.left,
            viewport.top + load_older_rect_.top - scroll_y,
            load_older_rect_.right,
            viewport.top + load_older_rect_.bottom - scroll_y
        };
        if (pt_in_rect(x, y, rc)) {
            act.type = ChatActionType::LoadOlder;
            return act;
        }
    }

    for (size_t i = 0; i < cache_.size() && i < messages.size(); ++i) {
        const auto& c = cache_[i];
        float msg_top = viewport.top + c.y_top - scroll_y;
        float msg_bot = msg_top + c.height;
        if (y < msg_top - 4.0f || y > msg_bot + 4.0f) continue;

        if (pt_in_rect(x, y, c.copy_msg_btn)) {
            act.type = ChatActionType::CopyMessage;
            act.msg_index = i;
            act.text = messages[i].content;
            return act;
        }
        if (messages[i].role == Role::Assistant && !messages[i].is_streaming && pt_in_rect(x, y, c.regen_btn)) {
            act.type = ChatActionType::Regenerate;
            act.msg_index = i;
            return act;
        }
        if (messages[i].role == Role::Assistant) {
            for (size_t bi = 0; bi < c.blocks.size(); ++bi) {
                const auto& rb = c.blocks[bi];
                if (rb.block.type == md::BlockType::CodeBlock) {
                    D2D1_RECT_F cbtn = {
                        last_content_x_ + rb.copy_btn.left,
                        msg_top + rb.copy_btn.top,
                        last_content_x_ + rb.copy_btn.right,
                        msg_top + rb.copy_btn.bottom
                    };
                    if (pt_in_rect(x, y, cbtn)) {
                        act.type = ChatActionType::CopyCode;
                        act.msg_index = i;
                        act.block_index = bi;
                        act.text = rb.block.raw_code;
                        return act;
                    }
                }
            }
        }
    }
    return act;
}

bool ChatView::on_mouse_move(float x, float y, const D2D1_RECT_F& viewport, float scroll_y, const std::vector<ChatMessage>& messages) {
    int prev_msg = hover_msg_, prev_blk = hover_code_block_, prev_chip = hover_chip_;
    bool prev_cm = hover_copy_msg_, prev_rg = hover_regen_, prev_sp = hover_setup_pill_, prev_lo = hover_load_older_;

    hover_msg_ = -1;
    hover_code_block_ = -1;
    hover_copy_msg_ = false;
    hover_regen_ = false;
    hover_chip_ = -1;
    hover_setup_pill_ = false;
    hover_load_older_ = false;
    hover_hand_ = false;
    hover_ibeam_ = false;

    if (!pt_in_rect(x, y, viewport)) {
        return prev_msg != -1 || prev_chip != -1 || prev_sp || prev_lo;
    }

    if (selecting_ && sel_msg_ < cache_.size() && sel_block_ < cache_[sel_msg_].blocks.size()) {
        const auto& c = cache_[sel_msg_];
        const auto& rb = c.blocks[sel_block_];
        if (rb.layout) {
            float msg_top = viewport.top + c.y_top - scroll_y;
            float tx = messages[sel_msg_].role == Role::User
                ? (last_content_x_ + last_content_w_ - std::min(c.layout_width + 32.0f, std::max(52.0f, (rb.bounds.right - rb.bounds.left) + 32.0f)) + 16.0f)
                : (last_content_x_ + rb.content_left);
            float ty = messages[sel_msg_].role == Role::User
                ? (msg_top + 11.0f + rb.content_top)
                : (msg_top + rb.content_top);
            BOOL trailing = FALSE, inside = FALSE;
            DWRITE_HIT_TEST_METRICS htm{};
            rb.layout->HitTestPoint(x - tx, y - ty, &trailing, &inside, &htm);
            sel_caret_ = htm.textPosition + (trailing ? htm.length : 0);
            has_selection_ = (sel_anchor_ != sel_caret_);
            hover_ibeam_ = true;
            return true;
        }
    }

    if (messages.empty()) {
        if (pt_in_rect(x, y, setup_pill_rect_)) { hover_setup_pill_ = true; hover_hand_ = true; }
        for (size_t i = 0; i < starter_chips_.size(); ++i) {
            if (pt_in_rect(x, y, starter_chips_[i].rect)) {
                hover_chip_ = static_cast<int>(i);
                hover_hand_ = true;
                break;
            }
        }
        return hover_chip_ != prev_chip || hover_setup_pill_ != prev_sp;
    }

    if (has_older_visible_) {
        D2D1_RECT_F rc = {
            load_older_rect_.left,
            viewport.top + load_older_rect_.top - scroll_y,
            load_older_rect_.right,
            viewport.top + load_older_rect_.bottom - scroll_y
        };
        if (pt_in_rect(x, y, rc)) { hover_load_older_ = true; hover_hand_ = true; }
    }

    for (size_t i = 0; i < cache_.size() && i < messages.size(); ++i) {
        const auto& c = cache_[i];
        float msg_top = viewport.top + c.y_top - scroll_y;
        float msg_bot = msg_top + c.height;
        if (y < msg_top - 4.0f || y > msg_bot + 4.0f) continue;

        hover_msg_ = static_cast<int>(i);
        if (pt_in_rect(x, y, c.copy_msg_btn)) { hover_copy_msg_ = true; hover_hand_ = true; }
        else if (messages[i].role == Role::Assistant && !messages[i].is_streaming && pt_in_rect(x, y, c.regen_btn)) { hover_regen_ = true; hover_hand_ = true; }
        else if (messages[i].role == Role::Assistant) {
            for (size_t bi = 0; bi < c.blocks.size(); ++bi) {
                const auto& rb = c.blocks[bi];
                if (rb.block.type == md::BlockType::CodeBlock) {
                    D2D1_RECT_F cbtn = {
                        last_content_x_ + rb.copy_btn.left,
                        msg_top + rb.copy_btn.top,
                        last_content_x_ + rb.copy_btn.right,
                        msg_top + rb.copy_btn.bottom
                    };
                    if (pt_in_rect(x, y, cbtn)) {
                        hover_code_block_ = static_cast<int>(bi);
                        hover_hand_ = true;
                        break;
                    }
                }
                if (rb.layout) {
                    float ty = msg_top + rb.content_top;
                    if (y >= ty && y <= msg_top + rb.bounds.bottom) hover_ibeam_ = true;
                }
            }
        } else {
            hover_ibeam_ = true;
        }
        break;
    }

    return hover_msg_ != prev_msg || hover_code_block_ != prev_blk || hover_copy_msg_ != prev_cm ||
           hover_regen_ != prev_rg || hover_load_older_ != prev_lo;
}

void ChatView::on_mouse_down(float x, float y, const D2D1_RECT_F& viewport, float scroll_y, const std::vector<ChatMessage>& messages) {
    selecting_ = false;
    has_selection_ = false;
    if (!pt_in_rect(x, y, viewport) || messages.empty()) return;

    for (size_t i = 0; i < cache_.size() && i < messages.size(); ++i) {
        const auto& c = cache_[i];
        float msg_top = viewport.top + c.y_top - scroll_y;
        float msg_bot = msg_top + c.height;
        if (y < msg_top || y > msg_bot) continue;
        if (pt_in_rect(x, y, c.copy_msg_btn) || pt_in_rect(x, y, c.regen_btn)) return;

        bool is_user = (messages[i].role == Role::User);
        for (size_t bi = 0; bi < c.blocks.size(); ++bi) {
            const auto& rb = c.blocks[bi];
            if (!rb.layout) continue;
            if (!is_user && rb.block.type == md::BlockType::CodeBlock) {
                D2D1_RECT_F cbtn = {
                    last_content_x_ + rb.copy_btn.left, msg_top + rb.copy_btn.top,
                    last_content_x_ + rb.copy_btn.right, msg_top + rb.copy_btn.bottom
                };
                if (pt_in_rect(x, y, cbtn)) return;
            }
            float tx = is_user
                ? (last_content_x_ + last_content_w_ - std::min(c.layout_width + 32.0f, std::max(52.0f, (rb.bounds.right - rb.bounds.left) + 32.0f)) + 16.0f)
                : (last_content_x_ + rb.content_left);
            float ty = is_user ? (msg_top + 11.0f + rb.content_top) : (msg_top + rb.content_top);
            if (y >= ty && y <= msg_top + rb.bounds.bottom + (is_user ? 22.0f : 4.0f)) {
                BOOL trailing = FALSE, inside = FALSE;
                DWRITE_HIT_TEST_METRICS htm{};
                rb.layout->HitTestPoint(x - tx, y - ty, &trailing, &inside, &htm);
                sel_msg_ = i;
                sel_block_ = bi;
                sel_anchor_ = htm.textPosition + (trailing ? htm.length : 0);
                sel_caret_ = sel_anchor_;
                selecting_ = true;
                return;
            }
        }
    }
}

void ChatView::on_mouse_up() {
    selecting_ = false;
}

std::string ChatView::get_selected_text() const {
    if (!has_selection_ || sel_msg_ >= cache_.size()) return {};
    const auto& c = cache_[sel_msg_];
    if (sel_block_ >= c.blocks.size()) return {};
    const std::wstring& txt = c.blocks[sel_block_].block.text;
    size_t a = std::min<size_t>(std::min(sel_anchor_, sel_caret_), txt.size());
    size_t b = std::min<size_t>(std::max(sel_anchor_, sel_caret_), txt.size());
    if (b <= a) return {};
    return wide_to_utf8(std::wstring_view(txt).substr(a, b - a));
}

void ChatView::mark_copied(size_t msg_index, int block_index) {
    copied_msg_ = static_cast<int>(msg_index);
    copied_block_ = block_index;
    copied_until_ms_ = GetTickCount64() + 1400;
}

bool ChatView::tick_feedback() {
    if (copied_msg_ >= 0 && GetTickCount64() >= copied_until_ms_) {
        copied_msg_ = -1;
        copied_block_ = -1;
        return true;
    }
    return false;
}

} // namespace zephyr::ui
