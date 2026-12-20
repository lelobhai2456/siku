#pragma once
#include "app/types.h"
#include "ui/theme.h"
#include "markdown/md_parser.h"
#include <d2d1.h>
#include <dwrite.h>
#include <cstdint>
#include <string>
#include <vector>

namespace zephyr::ui {

enum class ChatActionType {
    None,
    CopyMessage,
    CopyCode,
    Regenerate,
    LoadOlder,
    StarterPrompt,
    OpenSettings
};

struct ChatAction {
    ChatActionType type = ChatActionType::None;
    size_t msg_index = 0;
    size_t block_index = 0;
    int char_idx = -1;
    std::string text;
};

struct RenderedBlock {
    md::Block block;
    IDWriteTextLayout* layout = nullptr;
    D2D1_RECT_F bounds{};      // Relative to message top
    D2D1_RECT_F copy_btn{};    // For CodeBlock header copy button
    float content_top = 0.0f;  // Text start Y relative to message top
    float content_left = 0.0f; // Text start X relative to message left
    float height = 0.0f;
};

struct MessageCache {
    int64_t id = 0;
    size_t content_len = 0;
    uint64_t content_hash = 0;
    float layout_width = 0.0f;
    bool is_dark = true;
    bool is_streaming = false;
    float font_scale = 1.0f;
    std::vector<RenderedBlock> blocks;
    float y_top = 0.0f;
    float height = 0.0f;
    D2D1_RECT_F copy_msg_btn{};
    D2D1_RECT_F regen_btn{};
    uint64_t last_used_frame = 0;

    void release_layouts();
};

class ChatView {
public:
    ChatView() = default;
    ~ChatView();

    void init(IDWriteFactory* dwrite);
    void release_resources();
    void invalidate_all();

    void set_fonts(float font_scale);

    // Draws messages within viewport_rect; updates scroll bounds
    void draw(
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
    );

    // Interaction helpers (coordinates in client DIPs)
    ChatAction on_click(float x, float y, const D2D1_RECT_F& viewport, float scroll_y, const std::vector<ChatMessage>& messages);
    bool on_mouse_move(float x, float y, const D2D1_RECT_F& viewport, float scroll_y, const std::vector<ChatMessage>& messages);
    void on_mouse_down(float x, float y, const D2D1_RECT_F& viewport, float scroll_y, const std::vector<ChatMessage>& messages);
    void on_mouse_up();
    std::string get_selected_text() const;
    bool has_selection() const { return has_selection_; }
    void clear_selection() { has_selection_ = false; }

    // Visual copy confirmation feedback ("Copied!")
    void mark_copied(size_t msg_index, int block_index); // block_index == -1 for whole message

    // Returns true if temporary copy badge expired and needs repaint
    bool tick_feedback();

    bool is_cursor_hand() const { return hover_hand_; }
    bool is_cursor_ibeam() const { return hover_ibeam_; }

    // Measure/render latency benchmark getter (last paint time in ms)
    double last_paint_ms() const { return last_paint_ms_; }

private:
    void ensure_text_formats(float font_scale);
    void layout_message(
        size_t idx,
        const ChatMessage& msg,
        const Theme& theme,
        float content_w,
        float font_scale
    );
    void evict_lru_layouts();

    IDWriteFactory* dwrite_ = nullptr;
    IDWriteTextFormat* fmt_body_ = nullptr;
    IDWriteTextFormat* fmt_code_ = nullptr;
    IDWriteTextFormat* fmt_small_ = nullptr;
    IDWriteTextFormat* fmt_heading_[3] = { nullptr, nullptr, nullptr };
    IDWriteTextFormat* fmt_welcome_ = nullptr;
    IDWriteTextFormat* fmt_chip_ = nullptr;
    float current_font_scale_ = 0.0f;

    std::vector<MessageCache> cache_;
    uint64_t frame_counter_ = 0;

    // Welcome screen hitboxes
    struct ChipHit { D2D1_RECT_F rect; std::string prompt; int char_idx = 0; };
    std::vector<ChipHit> starter_chips_;
    D2D1_RECT_F setup_pill_rect_{};
    D2D1_RECT_F load_older_rect_{};
    bool has_older_visible_ = false;

    // Hover state
    int hover_msg_ = -1;
    int hover_code_block_ = -1;
    bool hover_copy_msg_ = false;
    bool hover_regen_ = false;
    int hover_chip_ = -1;
    bool hover_setup_pill_ = false;
    bool hover_load_older_ = false;
    bool hover_hand_ = false;
    bool hover_ibeam_ = false;

    // Copy confirmation state
    int copied_msg_ = -1;
    int copied_block_ = -1;
    uint64_t copied_until_ms_ = 0;

    // Text selection state (within a single block)
    bool selecting_ = false;
    bool has_selection_ = false;
    size_t sel_msg_ = 0;
    size_t sel_block_ = 0;
    UINT32 sel_anchor_ = 0;
    UINT32 sel_caret_ = 0;

    // Track last laid-out geometry for fast hit-testing
    float last_content_x_ = 0.0f;
    float last_content_w_ = 0.0f;
    double last_paint_ms_ = 0.0;
};

} // namespace zephyr::ui
