#pragma once
#include "app/app_state.h"
#include "ui/theme.h"
#include "ui/chat_view.h"
#include <d2d1.h>
#include <dwrite.h>
#include <windows.h>
#include <string>
#include <vector>

namespace zephyr::ui {

class MainWindow {
public:
    MainWindow();
    ~MainWindow();

    bool create(HINSTANCE hInst, int nCmdShow, bool bench_exit_after_paint = false);
    int run_message_loop();

    HWND hwnd() const { return hwnd_; }

private:
    enum TimerId {
        TIMER_FEEDBACK = 1,
        TIMER_SCROLL = 2,
        TIMER_SCHEDULER = 3
    };

    struct SidebarItemHit {
        int64_t conv_id = 0;
        D2D1_RECT_F row{};
        D2D1_RECT_F del_btn{};
    };

    bool init_d2d();
    void create_device_resources();
    void discard_device_resources();
    void create_child_controls();
    void apply_theme_to_chrome();
    void update_layout(float client_w, float client_h);
    void paint();
    void draw_sidebar(const Theme& t, float h);
    void draw_header(const Theme& t, float main_x, float main_w);
    void draw_composer(const Theme& t, float main_x, float main_w, float client_h);

    void on_send_or_stop();
    void on_open_settings();
    void on_toggle_theme();
    void on_toggle_sidebar();
    void on_new_chat();
    void on_toggle_voice();
    void on_toggle_live();
    void on_toggle_tts();
    void copy_to_clipboard(const std::string& utf8);
    void update_composer_height();
    void scroll_to_bottom();
    void handle_resize();
    void handle_mouse_move(float x, float y);
    void handle_mouse_down(float x, float y);
    void handle_mouse_up(float x, float y);
    void handle_wheel(short delta);
    void handle_key_shortcut(WPARAM vk);

    float px_to_dip(int px) const { return static_cast<float>(px) * 96.0f / static_cast<float>(dpi_); }
    int dip_to_px(float dip) const { return static_cast<int>(dip * static_cast<float>(dpi_) / 96.0f + 0.5f); }

    static LRESULT CALLBACK wnd_proc_static(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK composer_proc_static(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    static LRESULT CALLBACK search_proc_static(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    LRESULT wnd_proc(UINT msg, WPARAM wp, LPARAM lp);

    HWND hwnd_ = nullptr;
    HWND edit_composer_ = nullptr;
    HWND edit_search_ = nullptr;
    HFONT font_composer_ = nullptr;
    HFONT font_search_ = nullptr;
    HBRUSH brush_composer_ = nullptr;
    HBRUSH brush_search_ = nullptr;
    UINT dpi_ = 96;

    ID2D1Factory* d2d_factory_ = nullptr;
    IDWriteFactory* dwrite_factory_ = nullptr;
    ID2D1HwndRenderTarget* rt_ = nullptr;
    ID2D1SolidColorBrush* brush_ = nullptr;
    IDWriteTextFormat* fmt_ui_ = nullptr;
    IDWriteTextFormat* fmt_ui_bold_ = nullptr;
    IDWriteTextFormat* fmt_small_ = nullptr;

    AppState app_;
    Theme theme_;
    ChatView chat_view_;

    // Layout metrics (DIPs)
    float client_w_ = 1120.0f;
    float client_h_ = 760.0f;
    float sidebar_w_ = 260.0f;
    float header_h_ = 52.0f;
    float composer_area_h_ = 92.0f;
    float composer_box_h_ = 48.0f;
    D2D1_RECT_F chat_viewport_{};
    D2D1_RECT_F composer_rect_{};
    D2D1_RECT_F live_btn_rect_{};
    D2D1_RECT_F mic_btn_rect_{};
    D2D1_RECT_F send_btn_rect_{};
    D2D1_RECT_F btn_new_chat_{};
    D2D1_RECT_F btn_sidebar_toggle_{};
    D2D1_RECT_F btn_theme_{};
    D2D1_RECT_F btn_settings_{};
    D2D1_RECT_F btn_model_pill_{};
    D2D1_RECT_F btn_tts_toggle_{};
    D2D1_RECT_F sidebar_list_rect_{};

    // Hit test cache & hover states
    std::vector<SidebarItemHit> sidebar_hits_;
    int64_t hover_conv_id_ = -1;
    bool hover_conv_del_ = false;
    bool hover_new_chat_ = false;
    bool hover_sidebar_toggle_ = false;
    bool hover_theme_ = false;
    bool hover_settings_ = false;
    bool hover_model_pill_ = false;
    bool hover_tts_ = false;
    bool hover_live_ = false;
    bool hover_mic_ = false;
    bool hover_send_ = false;
    bool composer_focused_ = false;
    bool search_focused_ = false;
    std::string voice_status_msg_;
    int live_empty_timeouts_ = 0;

    // Scroll state
    float chat_scroll_y_ = 0.0f;
    float chat_max_scroll_ = 0.0f;
    float target_scroll_y_ = 0.0f;
    float sidebar_scroll_y_ = 0.0f;
    float sidebar_max_scroll_ = 0.0f;
    bool stick_to_bottom_ = true;

    bool bench_mode_ = false;
    bool feedback_timer_active_ = false;
    bool scroll_timer_active_ = false;
    uint64_t last_stream_paint_ms_ = 0;
};

} // namespace zephyr::ui
