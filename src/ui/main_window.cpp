#include "ui/main_window.h"
#include "ui/settings_dlg.h"
#include "ui/icons.h"
#include "ai/providers.h"
#include "app/utf.h"
#include <commctrl.h>
#include <dwmapi.h>
#include <windowsx.h>
#include <algorithm>
#include <chrono>
#include <ctime>
#include <cstdio>

namespace zephyr::ui {

namespace {

constexpr int ID_COMPOSER_EDIT = 1001;
constexpr int ID_SEARCH_EDIT   = 1002;

bool pt_in(float x, float y, const D2D1_RECT_F& r) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

std::string get_edit_utf8(HWND h) {
    if (!h) return {};
    int len = GetWindowTextLengthW(h);
    if (len <= 0) return {};
    std::wstring buf(static_cast<size_t>(len) + 1, L'\0');
    GetWindowTextW(h, buf.data(), len + 1);
    buf.resize(static_cast<size_t>(len));
    return wide_to_utf8(buf);
}

const char* group_label_for_timestamp(int64_t ts, int64_t now_ts) {
    int64_t diff = now_ts - ts;
    if (diff < 86400) return "Today";
    if (diff < 172800) return "Yesterday";
    if (diff < 604800) return "Previous 7 Days";
    return "Older";
}

} // namespace

MainWindow::MainWindow() : theme_(make_dark_theme()) {}

MainWindow::~MainWindow() {
    discard_device_resources();
    if (fmt_ui_) { fmt_ui_->Release(); fmt_ui_ = nullptr; }
    if (fmt_ui_bold_) { fmt_ui_bold_->Release(); fmt_ui_bold_ = nullptr; }
    if (fmt_small_) { fmt_small_->Release(); fmt_small_ = nullptr; }
    if (dwrite_factory_) { dwrite_factory_->Release(); dwrite_factory_ = nullptr; }
    if (d2d_factory_) { d2d_factory_->Release(); d2d_factory_ = nullptr; }
    if (font_composer_) { DeleteObject(font_composer_); font_composer_ = nullptr; }
    if (font_search_) { DeleteObject(font_search_); font_search_ = nullptr; }
    if (brush_composer_) { DeleteObject(brush_composer_); brush_composer_ = nullptr; }
    if (brush_search_) { DeleteObject(brush_search_); brush_search_ = nullptr; }
}

bool MainWindow::init_d2d() {
    HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d_factory_);
    if (FAILED(hr)) return false;

    hr = DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED,
        __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(&dwrite_factory_)
    );
    if (FAILED(hr)) return false;

    dwrite_factory_->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                      DWRITE_FONT_STRETCH_NORMAL, 13.5f, L"en-us", &fmt_ui_);
    dwrite_factory_->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                      DWRITE_FONT_STRETCH_NORMAL, 13.5f, L"en-us", &fmt_ui_bold_);
    dwrite_factory_->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                      DWRITE_FONT_STRETCH_NORMAL, 11.5f, L"en-us", &fmt_small_);

    if (fmt_ui_) {
        fmt_ui_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        DWRITE_TRIMMING trim{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
        fmt_ui_->SetTrimming(&trim, nullptr);
        fmt_ui_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
    if (fmt_ui_bold_) {
        fmt_ui_bold_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmt_ui_bold_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
    if (fmt_small_) {
        fmt_small_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }

    chat_view_.init(dwrite_factory_);
    return true;
}

void MainWindow::create_device_resources() {
    if (rt_ || !hwnd_ || !d2d_factory_) return;
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    D2D1_SIZE_U size = D2D1::SizeU(
        std::max<UINT>(1, rc.right - rc.left),
        std::max<UINT>(1, rc.bottom - rc.top)
    );
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE, // Avoids loading 50+ MB GPU driver DLLs (dxgi/d3d11/vendor) & slashes cold-start time
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        static_cast<float>(dpi_), static_cast<float>(dpi_)
    );
    HRESULT hr = d2d_factory_->CreateHwndRenderTarget(props, D2D1::HwndRenderTargetProperties(hwnd_, size), &rt_);
    if (SUCCEEDED(hr) && rt_) {
        rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
        rt_->CreateSolidColorBrush(theme_.text_primary, &brush_);
    }
}

void MainWindow::discard_device_resources() {
    chat_view_.invalidate_all();
    if (brush_) { brush_->Release(); brush_ = nullptr; }
    if (rt_) { rt_->Release(); rt_ = nullptr; }
}

bool MainWindow::create(HINSTANCE hInst, int nCmdShow, bool bench_exit_after_paint) {
    bench_mode_ = bench_exit_after_paint;
    if (!init_d2d()) return false;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wnd_proc_static;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"ZephyrAIMainWnd";
    wc.hIcon = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON,
                                             GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    wc.hIconSm = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(101), IMAGE_ICON,
                                               GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        0,
        L"ZephyrAIMainWnd",
        L"Siku — Pink & Winter AI",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 1120, 760,
        nullptr, nullptr, hInst, this
    );
    if (!hwnd_) return false;

    dpi_ = GetDpiForWindow(hwnd_);
    if (dpi_ == 0) dpi_ = 96;

    app_.init(hwnd_);
    theme_ = app_.settings().dark_theme ? make_dark_theme() : make_light_theme();
    chat_view_.set_fonts(app_.settings().font_scale);

    // Restore saved window size
    int ww = dip_to_px(static_cast<float>(app_.settings().window_width));
    int wh = dip_to_px(static_cast<float>(app_.settings().window_height));
    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    SetWindowPos(hwnd_, nullptr, (sw - ww) / 2, (sh - wh) / 2, ww, wh, SWP_NOZORDER);

    create_child_controls();
    apply_theme_to_chrome();
    handle_resize();

    ShowWindow(hwnd_, nCmdShow);
    UpdateWindow(hwnd_);

    if (bench_mode_) {
        // Trigger one clean paint then post quit so startup benchmark measures real first-paint time
        InvalidateRect(hwnd_, nullptr, FALSE);
        UpdateWindow(hwnd_);
        PostQuitMessage(0);
    } else {
        // Lightweight 10s timer for scheduled tasks/reminders & proactive care greetings (~0.00% CPU!)
        SetTimer(hwnd_, TIMER_SCHEDULER, 10000, nullptr);
        // Compact transient startup heaps for low-RAM (2 GB) PCs
        app_.trim_memory();
    }
    return true;
}

void MainWindow::create_child_controls() {
    font_composer_ = CreateFontW(-dip_to_px(14.5f), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    font_search_ = CreateFontW(-dip_to_px(13.0f), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");

    edit_composer_ = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
        0, 0, 100, 30,
        hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_COMPOSER_EDIT)), GetModuleHandleW(nullptr), nullptr
    );
    SendMessageW(edit_composer_, WM_SETFONT, reinterpret_cast<WPARAM>(font_composer_), TRUE);
    SendMessageW(edit_composer_, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(L"Ask Siku in Hindi or English..."));
    SetWindowSubclass(edit_composer_, composer_proc_static, 1, reinterpret_cast<DWORD_PTR>(this));

    edit_search_ = CreateWindowExW(
        0, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        0, 0, 100, 24,
        hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_SEARCH_EDIT)), GetModuleHandleW(nullptr), nullptr
    );
    SendMessageW(edit_search_, WM_SETFONT, reinterpret_cast<WPARAM>(font_search_), TRUE);
    SendMessageW(edit_search_, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(L"Search chats..."));
    SetWindowSubclass(edit_search_, search_proc_static, 2, reinterpret_cast<DWORD_PTR>(this));
}

void MainWindow::apply_theme_to_chrome() {
    if (brush_composer_) DeleteObject(brush_composer_);
    if (brush_search_) DeleteObject(brush_search_);
    brush_composer_ = CreateSolidBrush(theme_.gdi_composer_bg);
    brush_search_ = CreateSolidBrush(theme_.gdi_search_bg);

    BOOL use_dark = theme_.is_dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd_, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &use_dark, sizeof(use_dark));
    COLORREF cap = theme_.gdi_caption_bg;
    DwmSetWindowAttribute(hwnd_, 35 /* DWMWA_CAPTION_COLOR */, &cap, sizeof(cap));

    if (edit_composer_) InvalidateRect(edit_composer_, nullptr, TRUE);
    if (edit_search_) InvalidateRect(edit_search_, nullptr, TRUE);
}

void MainWindow::update_layout(float w, float h) {
    client_w_ = std::max(320.0f, w);
    client_h_ = std::max(280.0f, h);

    bool show_sidebar = app_.settings().sidebar_open && client_w_ >= 640.0f;
    float sb_w = show_sidebar ? sidebar_w_ : 0.0f;
    float main_x = sb_w;
    float main_w = client_w_ - sb_w;

    // Sidebar controls (brand header row -> New Chat button -> Search -> List)
    if (show_sidebar) {
        btn_sidebar_toggle_ = { sb_w - 44.0f, 10.0f, sb_w - 10.0f, 42.0f };
        btn_new_chat_ = { 12.0f, 50.0f, sb_w - 12.0f, 84.0f };
        btn_theme_ = { 12.0f, client_h_ - 46.0f, 46.0f, client_h_ - 12.0f };
        btn_settings_ = { 52.0f, client_h_ - 46.0f, sb_w - 12.0f, client_h_ - 12.0f };
        sidebar_list_rect_ = { 0.0f, 134.0f, sb_w, client_h_ - 54.0f };

        if (edit_search_) {
            ShowWindow(edit_search_, SW_SHOW);
            SetWindowPos(edit_search_, nullptr,
                         dip_to_px(38.0f), dip_to_px(99.0f),
                         dip_to_px(sb_w - 56.0f), dip_to_px(22.0f),
                         SWP_NOZORDER);
        }
    } else {
        btn_sidebar_toggle_ = { 12.0f, 10.0f, 44.0f, 42.0f };
        btn_new_chat_ = { 50.0f, 10.0f, 84.0f, 42.0f };
        btn_theme_ = { client_w_ - 84.0f, 10.0f, client_w_ - 50.0f, 42.0f };
        btn_settings_ = { client_w_ - 44.0f, 10.0f, client_w_ - 10.0f, 42.0f };
        if (edit_search_) ShowWindow(edit_search_, SW_HIDE);
    }

    // Header model pill & TTS speaker toggle
    float pill_x = show_sidebar ? (main_x + 16.0f) : (main_x + 96.0f);
    btn_model_pill_ = { pill_x, 11.0f, std::min(main_x + main_w - 130.0f, pill_x + 260.0f), 41.0f };
    float tts_right = show_sidebar ? (client_w_ - 14.0f) : (client_w_ - 92.0f);
    btn_tts_toggle_ = { tts_right - 34.0f, 10.0f, tts_right, 42.0f };

    // Composer box
    float comp_max_w = std::min(760.0f, std::max(240.0f, main_w - 48.0f));
    float comp_x = main_x + (main_w - comp_max_w) * 0.5f;
    composer_box_h_ = std::clamp(composer_box_h_, 48.0f, 148.0f);
    composer_area_h_ = composer_box_h_ + 36.0f;

    composer_rect_ = {
        comp_x,
        client_h_ - 22.0f - composer_box_h_,
        comp_x + comp_max_w,
        client_h_ - 22.0f
    };
    send_btn_rect_ = {
        composer_rect_.right - 42.0f,
        composer_rect_.bottom - 40.0f,
        composer_rect_.right - 10.0f,
        composer_rect_.bottom - 8.0f
    };
    mic_btn_rect_ = {
        send_btn_rect_.left - 38.0f,
        composer_rect_.bottom - 40.0f,
        send_btn_rect_.left - 6.0f,
        composer_rect_.bottom - 8.0f
    };
    live_btn_rect_ = {
        mic_btn_rect_.left - 60.0f,
        composer_rect_.bottom - 38.0f,
        mic_btn_rect_.left - 6.0f,
        composer_rect_.bottom - 10.0f
    };

    if (edit_composer_) {
        SetWindowPos(
            edit_composer_, nullptr,
            dip_to_px(composer_rect_.left + 18.0f),
            dip_to_px(composer_rect_.top + 12.0f),
            dip_to_px(std::max(80.0f, comp_max_w - 170.0f)),
            dip_to_px(composer_box_h_ - 22.0f),
            SWP_NOZORDER
        );
    }

    // Chat viewport
    chat_viewport_ = {
        main_x,
        header_h_,
        client_w_,
        composer_rect_.top - 6.0f
    };
}

void MainWindow::update_composer_height() {
    if (!edit_composer_) return;
    int lines = static_cast<int>(SendMessageW(edit_composer_, EM_GETLINECOUNT, 0, 0));
    lines = std::clamp(lines, 1, 5);
    float desired = 28.0f + lines * 20.0f;
    if (std::abs(desired - composer_box_h_) > 2.0f) {
        composer_box_h_ = desired;
        update_layout(client_w_, client_h_);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void MainWindow::handle_resize() {
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    float w = px_to_dip(rc.right - rc.left);
    float h = px_to_dip(rc.bottom - rc.top);
    update_layout(w, h);
    if (rt_) {
        rt_->Resize(D2D1::SizeU(std::max<UINT>(1, rc.right - rc.left), std::max<UINT>(1, rc.bottom - rc.top)));
    }
}

void MainWindow::paint() {
    create_device_resources();
    if (!rt_ || !brush_) return;

    rt_->BeginDraw();
    rt_->Clear(theme_.bg_main);

    bool show_sidebar = app_.settings().sidebar_open && client_w_ >= 640.0f;
    float sb_w = show_sidebar ? sidebar_w_ : 0.0f;

    if (show_sidebar) {
        draw_sidebar(theme_, client_h_);
    }

    draw_header(theme_, sb_w, client_w_ - sb_w);

    const auto& pcfg = app_.active_provider_config();
    const auto& pmeta = ai::get_provider_meta(app_.settings().active_provider);
    bool ready = !pmeta.requires_key || !trim_copy(pcfg.api_key).empty();
    std::string model_label = app_.active_provider_name() + " · " + app_.active_model_name();

    chat_view_.draw(
        rt_, brush_, theme_,
        chat_viewport_,
        app_.messages(),
        app_.has_older_messages(),
        model_label,
        ready,
        app_.settings().font_scale,
        app_.memory_count(),
        chat_scroll_y_,
        chat_max_scroll_
    );

    if (stick_to_bottom_) {
        chat_scroll_y_ = chat_max_scroll_;
        target_scroll_y_ = chat_max_scroll_;
    }

    draw_composer(theme_, sb_w, client_w_ - sb_w, client_h_);

    HRESULT hr = rt_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        discard_device_resources();
    }
}

void MainWindow::draw_sidebar(const Theme& t, float h) {
    // Sidebar background
    brush_->SetColor(t.bg_sidebar);
    rt_->FillRectangle({ 0, 0, sidebar_w_, h }, brush_);
    brush_->SetColor(t.border);
    rt_->DrawLine({ sidebar_w_, 0 }, { sidebar_w_, h }, brush_, 1.0f);

    // Siku Snowflake Brand Header Row
    icons::draw_zephyr_logo(rt_, brush_, t.accent, t.accent_alt, 27.0f, 26.0f, 10.5f);
    brush_->SetColor(t.text_primary);
    if (fmt_ui_bold_) {
        rt_->DrawText(L"Siku", 4, fmt_ui_bold_, { 46.0f, 10.0f, 140.0f, 42.0f }, brush_);
    }

    // Collapse sidebar icon button
    if (hover_sidebar_toggle_) {
        brush_->SetColor(t.bg_hover);
        rt_->FillRoundedRectangle(D2D1::RoundedRect(btn_sidebar_toggle_, 8.0f, 8.0f), brush_);
    }
    brush_->SetColor(t.text_secondary);
    icons::draw_sidebar_toggle(rt_, brush_, (btn_sidebar_toggle_.left + btn_sidebar_toggle_.right) * 0.5f,
                               (btn_sidebar_toggle_.top + btn_sidebar_toggle_.bottom) * 0.5f, 7.5f);

    // Primary frost-pink tinted New Chat button
    brush_->SetColor(hover_new_chat_
        ? D2D1::ColorF(t.accent.r, t.accent.g, t.accent.b, t.is_dark ? 0.28f : 0.20f)
        : D2D1::ColorF(t.accent.r, t.accent.g, t.accent.b, t.is_dark ? 0.16f : 0.11f));
    rt_->FillRoundedRectangle(D2D1::RoundedRect(btn_new_chat_, 10.0f, 10.0f), brush_);
    brush_->SetColor(hover_new_chat_ ? t.accent : D2D1::ColorF(t.accent.r, t.accent.g, t.accent.b, 0.45f));
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(btn_new_chat_, 10.0f, 10.0f), brush_, 1.0f);
    brush_->SetColor(t.accent);
    icons::draw_plus(rt_, brush_, btn_new_chat_.left + 18.0f, (btn_new_chat_.top + btn_new_chat_.bottom) * 0.5f, 5.5f, 1.8f);
    brush_->SetColor(t.text_primary);
    if (fmt_ui_bold_) {
        rt_->DrawText(L"New Chat", 8, fmt_ui_bold_, { btn_new_chat_.left + 34.0f, btn_new_chat_.top, btn_new_chat_.right - 8.0f, btn_new_chat_.bottom }, brush_);
    }

    // Search box pill with focus ring
    D2D1_RECT_F sbox = { 12.0f, 94.0f, sidebar_w_ - 12.0f, 126.0f };
    brush_->SetColor(hex_color(t.is_dark ? 0x1B1426 : 0xFFFFFF));
    rt_->FillRoundedRectangle(D2D1::RoundedRect(sbox, 9.0f, 9.0f), brush_);
    brush_->SetColor(search_focused_ ? t.border_focus : t.border);
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(sbox, 9.0f, 9.0f), brush_, search_focused_ ? 1.4f : 1.0f);
    brush_->SetColor(search_focused_ ? t.accent : t.text_muted);
    icons::draw_search(rt_, brush_, 26.0f, 110.0f, 5.5f);

    // Conversation list (grouped by date)
    sidebar_hits_.clear();
    rt_->PushAxisAlignedClip(sidebar_list_rect_, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    const auto& convs = app_.conversations();
    int64_t now_ts = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    std::string last_group;
    float y = sidebar_list_rect_.top - sidebar_scroll_y_ + 4.0f;

    for (const auto& cs : convs) {
        std::string grp = group_label_for_timestamp(cs.updated_at, now_ts);
        if (grp != last_group) {
            last_group = grp;
            if (y + 24.0f >= sidebar_list_rect_.top && y <= sidebar_list_rect_.bottom) {
                std::wstring wg = utf8_to_wide(grp);
                brush_->SetColor(t.text_muted);
                if (fmt_small_) {
                    rt_->DrawText(wg.c_str(), static_cast<UINT32>(wg.size()), fmt_small_,
                                 { 16.0f, y + 4.0f, sidebar_w_ - 16.0f, y + 22.0f }, brush_);
                }
            }
            y += 24.0f;
        }

        D2D1_RECT_F row = { 8.0f, y, sidebar_w_ - 8.0f, y + 34.0f };
        D2D1_RECT_F del = { row.right - 28.0f, row.top + 5.0f, row.right - 4.0f, row.bottom - 5.0f };
        sidebar_hits_.push_back({ cs.id, row, del });

        if (row.bottom >= sidebar_list_rect_.top && row.top <= sidebar_list_rect_.bottom) {
            bool active = (cs.id == app_.active_conversation_id());
            bool hovered = (cs.id == hover_conv_id_);
            if (active || hovered) {
                brush_->SetColor(active ? t.bg_active_item : t.bg_hover);
                rt_->FillRoundedRectangle(D2D1::RoundedRect(row, 8.0f, 8.0f), brush_);
                if (active) {
                    // Crisp left frost-pink accent indicator bar
                    brush_->SetColor(t.accent);
                    rt_->FillRoundedRectangle(D2D1::RoundedRect({ row.left + 2.0f, row.top + 7.0f, row.left + 5.0f, row.bottom - 7.0f }, 1.5f, 1.5f), brush_);
                }
            }
            std::wstring wtitle = utf8_to_wide(cs.title);
            brush_->SetColor(active ? t.text_primary : t.text_secondary);
            if (fmt_ui_) {
                float text_right = hovered ? del.left - 4.0f : row.right - 10.0f;
                rt_->DrawText(wtitle.c_str(), static_cast<UINT32>(wtitle.size()), fmt_ui_,
                             { row.left + 10.0f, row.top, text_right, row.bottom }, brush_);
            }
            if (hovered) {
                brush_->SetColor(hover_conv_del_ ? t.text_error : t.text_muted);
                icons::draw_close_x(rt_, brush_, (del.left + del.right) * 0.5f, (del.top + del.bottom) * 0.5f, 4.0f);
            }
        }
        y += 36.0f;
    }

    if (convs.empty() && fmt_small_) {
        std::wstring empty_txt = app_.last_search().empty() ? L"No conversations yet" : L"No matching chats";
        brush_->SetColor(t.text_muted);
        fmt_small_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        rt_->DrawText(empty_txt.c_str(), static_cast<UINT32>(empty_txt.size()), fmt_small_,
                     { 12.0f, sidebar_list_rect_.top + 28.0f, sidebar_w_ - 12.0f, sidebar_list_rect_.top + 52.0f }, brush_);
        fmt_small_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    }

    float list_content_h = (y + sidebar_scroll_y_) - sidebar_list_rect_.top + 12.0f;
    sidebar_max_scroll_ = std::max(0.0f, list_content_h - (sidebar_list_rect_.bottom - sidebar_list_rect_.top));
    sidebar_scroll_y_ = std::clamp(sidebar_scroll_y_, 0.0f, sidebar_max_scroll_);
    rt_->PopAxisAlignedClip();

    // Footer divider & buttons (Theme toggle + Settings)
    brush_->SetColor(t.border);
    rt_->DrawLine({ 10.0f, h - 52.0f }, { sidebar_w_ - 10.0f, h - 52.0f }, brush_, 1.0f);

    if (hover_theme_) {
        brush_->SetColor(t.bg_hover);
        rt_->FillRoundedRectangle(D2D1::RoundedRect(btn_theme_, 8.0f, 8.0f), brush_);
    }
    brush_->SetColor(t.text_secondary);
    float tcx = (btn_theme_.left + btn_theme_.right) * 0.5f;
    float tcy = (btn_theme_.top + btn_theme_.bottom) * 0.5f;
    if (t.is_dark) icons::draw_sun(rt_, brush_, tcx, tcy, 6.5f);
    else icons::draw_moon(rt_, brush_, tcx, tcy, 6.5f);

    if (hover_settings_) {
        brush_->SetColor(t.bg_hover);
        rt_->FillRoundedRectangle(D2D1::RoundedRect(btn_settings_, 8.0f, 8.0f), brush_);
    }
    brush_->SetColor(t.text_secondary);
    icons::draw_gear(rt_, brush_, btn_settings_.left + 16.0f, (btn_settings_.top + btn_settings_.bottom) * 0.5f, 6.5f);
    if (fmt_ui_) {
        rt_->DrawText(L"Settings", 8, fmt_ui_, { btn_settings_.left + 32.0f, btn_settings_.top, btn_settings_.right - 8.0f, btn_settings_.bottom }, brush_);
    }
    // Local llama active indicator dot
    if (app_.local_llama().is_running()) {
        brush_->SetColor(t.accent);
        rt_->FillEllipse(D2D1::Ellipse({ btn_settings_.right - 14.0f, (btn_settings_.top + btn_settings_.bottom) * 0.5f }, 4.0f, 4.0f), brush_);
    }
}

void MainWindow::draw_header(const Theme& t, float main_x, float main_w) {
    // Crisp subtle top bar divider
    brush_->SetColor(D2D1::ColorF(t.bg_sidebar.r, t.bg_sidebar.g, t.bg_sidebar.b, 0.35f));
    rt_->FillRectangle({ main_x, 0.0f, main_x + main_w, header_h_ }, brush_);
    brush_->SetColor(D2D1::ColorF(t.border.r, t.border.g, t.border.b, t.is_dark ? 0.55f : 0.70f));
    rt_->DrawLine({ main_x, header_h_ - 0.5f }, { main_x + main_w, header_h_ - 0.5f }, brush_, 1.0f);

    bool show_sidebar = app_.settings().sidebar_open && client_w_ >= 640.0f;
    if (!show_sidebar) {
        if (hover_sidebar_toggle_) {
            brush_->SetColor(t.bg_hover);
            rt_->FillRoundedRectangle(D2D1::RoundedRect(btn_sidebar_toggle_, 8.0f, 8.0f), brush_);
        }
        brush_->SetColor(t.text_secondary);
        icons::draw_sidebar_toggle(rt_, brush_, (btn_sidebar_toggle_.left + btn_sidebar_toggle_.right) * 0.5f,
                                   (btn_sidebar_toggle_.top + btn_sidebar_toggle_.bottom) * 0.5f, 7.5f);

        if (hover_new_chat_) {
            brush_->SetColor(t.bg_hover);
            rt_->FillRoundedRectangle(D2D1::RoundedRect(btn_new_chat_, 8.0f, 8.0f), brush_);
        }
        brush_->SetColor(t.text_secondary);
        icons::draw_plus(rt_, brush_, (btn_new_chat_.left + btn_new_chat_.right) * 0.5f,
                         (btn_new_chat_.top + btn_new_chat_.bottom) * 0.5f, 6.0f);

        if (hover_theme_) {
            brush_->SetColor(t.bg_hover);
            rt_->FillRoundedRectangle(D2D1::RoundedRect(btn_theme_, 8.0f, 8.0f), brush_);
        }
        brush_->SetColor(t.text_secondary);
        if (t.is_dark) icons::draw_sun(rt_, brush_, (btn_theme_.left + btn_theme_.right) * 0.5f, (btn_theme_.top + btn_theme_.bottom) * 0.5f, 6.5f);
        else icons::draw_moon(rt_, brush_, (btn_theme_.left + btn_theme_.right) * 0.5f, (btn_theme_.top + btn_theme_.bottom) * 0.5f, 6.5f);

        if (hover_settings_) {
            brush_->SetColor(t.bg_hover);
            rt_->FillRoundedRectangle(D2D1::RoundedRect(btn_settings_, 8.0f, 8.0f), brush_);
        }
        brush_->SetColor(t.text_secondary);
        icons::draw_gear(rt_, brush_, (btn_settings_.left + btn_settings_.right) * 0.5f, (btn_settings_.top + btn_settings_.bottom) * 0.5f, 6.5f);
    }

    // Elevated active model selector pill with live status dot & chevron
    brush_->SetColor(hover_model_pill_ ? t.bg_hover : t.bg_elevated);
    rt_->FillRoundedRectangle(D2D1::RoundedRect(btn_model_pill_, 15.0f, 15.0f), brush_);
    brush_->SetColor(hover_model_pill_ ? t.accent : t.border);
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(btn_model_pill_, 15.0f, 15.0f), brush_, 1.0f);
    // Tiny live status dot (green if local llama active, pink otherwise)
    brush_->SetColor(app_.local_llama().is_running() ? hex_color(0x22C55E) : t.accent);
    rt_->FillEllipse(D2D1::Ellipse({ btn_model_pill_.left + 14.0f, (btn_model_pill_.top + btn_model_pill_.bottom) * 0.5f }, 3.4f, 3.4f), brush_);
    std::wstring label = utf8_to_wide(app_.active_model_name());
    brush_->SetColor(t.text_primary);
    if (fmt_ui_bold_) {
        rt_->DrawText(label.c_str(), static_cast<UINT32>(label.size()), fmt_ui_bold_,
                     { btn_model_pill_.left + 25.0f, btn_model_pill_.top, btn_model_pill_.right - 26.0f, btn_model_pill_.bottom }, brush_);
    }
    brush_->SetColor(t.text_muted);
    icons::draw_chevron_down(rt_, brush_, btn_model_pill_.right - 14.0f, (btn_model_pill_.top + btn_model_pill_.bottom) * 0.5f, 4.0f, 1.4f);

    // Header right: Speaker TTS toggle button
    if (hover_tts_) {
        brush_->SetColor(t.bg_hover);
        rt_->FillRoundedRectangle(D2D1::RoundedRect(btn_tts_toggle_, 8.0f, 8.0f), brush_);
    }
    brush_->SetColor(app_.settings().voice_tts_enabled ? t.accent : t.text_muted);
    icons::draw_speaker(rt_, brush_,
                        (btn_tts_toggle_.left + btn_tts_toggle_.right) * 0.5f,
                        (btn_tts_toggle_.top + btn_tts_toggle_.bottom) * 0.5f,
                        6.8f, !app_.settings().voice_tts_enabled);

    // Subtle live voice / streaming status badge on right of header
    if (fmt_small_) {
        if (app_.is_live_voice()) {
            const wchar_t* lbl = app_.voice().is_transcribing() ? L"● LIVE: Transcribing..."
                               : (app_.voice().is_hearing_speech() ? L"● LIVE: Hearing you..."
                               : (app_.voice().is_listening() ? L"● LIVE: Listening..."
                               : (app_.is_streaming() ? L"● LIVE: Thinking..."
                               : (app_.voice().is_speaking() ? L"● LIVE: Speaking..." : L"● LIVE: Ready"))));
            brush_->SetColor(app_.voice().is_hearing_speech() ? hex_color(0x22C55E)
                            : (app_.voice().is_transcribing() ? t.accent_alt
                            : (app_.voice().is_listening() ? t.collar_red
                            : (app_.voice().is_speaking() ? t.accent_alt : t.accent))));
            rt_->DrawText(lbl, static_cast<UINT32>(wcslen(lbl)), fmt_small_,
                         { btn_tts_toggle_.left - 175.0f, 12.0f, btn_tts_toggle_.left - 10.0f, 40.0f }, brush_);
        } else if (app_.voice().is_transcribing()) {
            brush_->SetColor(t.accent_alt);
            rt_->DrawText(L"Transcribing...", 15, fmt_small_,
                         { btn_tts_toggle_.left - 110.0f, 12.0f, btn_tts_toggle_.left - 10.0f, 40.0f }, brush_);
        } else if (app_.voice().is_listening()) {
            brush_->SetColor(t.collar_red);
            rt_->DrawText(L"Listening...", 12, fmt_small_,
                         { btn_tts_toggle_.left - 96.0f, 12.0f, btn_tts_toggle_.left - 10.0f, 40.0f }, brush_);
        } else if (app_.is_streaming()) {
            brush_->SetColor(t.accent);
            rt_->DrawText(L"Streaming...", 12, fmt_small_,
                         { btn_tts_toggle_.left - 96.0f, 12.0f, btn_tts_toggle_.left - 10.0f, 40.0f }, brush_);
        } else if (!voice_status_msg_.empty()) {
            std::wstring ws = utf8_to_wide(voice_status_msg_);
            brush_->SetColor(t.text_muted);
            rt_->DrawText(ws.c_str(), static_cast<UINT32>(ws.size()), fmt_small_,
                         { btn_model_pill_.right + 12.0f, 12.0f, btn_tts_toggle_.left - 10.0f, 40.0f }, brush_);
        }
    }
}

void MainWindow::draw_composer(const Theme& t, float /*main_x*/, float /*main_w*/, float h) {
    // Soft layered elevation shadow under composer pill (0 KB extra RAM)
    brush_->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, t.is_dark ? 0.28f : 0.06f));
    rt_->FillRoundedRectangle(D2D1::RoundedRect({ composer_rect_.left, composer_rect_.top + 3.0f, composer_rect_.right, composer_rect_.bottom + 3.0f }, 22.0f, 22.0f), brush_);
    brush_->SetColor(D2D1::ColorF(t.accent.r, t.accent.g, t.accent.b, composer_focused_ ? (t.is_dark ? 0.14f : 0.10f) : 0.0f));
    if (composer_focused_) {
        rt_->FillRoundedRectangle(D2D1::RoundedRect({ composer_rect_.left - 2.0f, composer_rect_.top - 2.0f, composer_rect_.right + 2.0f, composer_rect_.bottom + 2.0f }, 24.0f, 24.0f), brush_);
    }

    // Rounded pill container around native EDIT control
    bool live_on = app_.is_live_voice();
    bool listening = app_.voice().is_listening();
    brush_->SetColor(t.bg_composer);
    rt_->FillRoundedRectangle(D2D1::RoundedRect(composer_rect_, 22.0f, 22.0f), brush_);
    brush_->SetColor(listening ? t.collar_red : (live_on ? t.accent_alt : (composer_focused_ ? t.border_focus : t.border)));
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(composer_rect_, 22.0f, 22.0f), brush_, (listening || live_on || composer_focused_) ? 1.6f : 1.0f);

    // Continuous LIVE Voice pill button (GPT Voice / hands-free loop!)
    brush_->SetColor(live_on ? t.collar_red : (hover_live_ ? t.bg_hover : t.bg_elevated));
    rt_->FillRoundedRectangle(D2D1::RoundedRect(live_btn_rect_, 14.0f, 14.0f), brush_);
    brush_->SetColor(live_on ? t.collar_red : t.border);
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(live_btn_rect_, 14.0f, 14.0f), brush_, 1.0f);
    brush_->SetColor(live_on ? D2D1::ColorF(D2D1::ColorF::White) : t.text_primary);
    if (fmt_small_) {
        fmt_small_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        fmt_small_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        rt_->DrawText(live_on ? L"● LIVE" : L"LIVE", live_on ? 6 : 4, fmt_small_, live_btn_rect_, brush_);
        fmt_small_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        fmt_small_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    }

    // Microphone single-shot button
    float mcx = (mic_btn_rect_.left + mic_btn_rect_.right) * 0.5f;
    float mcy = (mic_btn_rect_.top + mic_btn_rect_.bottom) * 0.5f;
    if (listening) {
        brush_->SetColor(t.collar_red);
        rt_->FillEllipse(D2D1::Ellipse({ mcx, mcy }, 15.0f, 15.0f), brush_);
        brush_->SetColor(D2D1::ColorF(D2D1::ColorF::White));
    } else {
        if (hover_mic_) {
            brush_->SetColor(t.bg_hover);
            rt_->FillEllipse(D2D1::Ellipse({ mcx, mcy }, 15.0f, 15.0f), brush_);
        }
        brush_->SetColor(hover_mic_ ? t.text_primary : t.text_secondary);
    }
    icons::draw_mic(rt_, brush_, mcx, mcy, 6.8f);

    // Send or Stop circular button
    bool streaming = app_.is_streaming();
    D2D1_COLOR_F btn_col = streaming ? t.accent : (hover_send_ ? t.accent_hover : t.send_btn_bg);
    brush_->SetColor(btn_col);
    rt_->FillEllipse(D2D1::Ellipse(
        { (send_btn_rect_.left + send_btn_rect_.right) * 0.5f, (send_btn_rect_.top + send_btn_rect_.bottom) * 0.5f },
        16.0f, 16.0f
    ), brush_);

    brush_->SetColor(streaming ? D2D1::ColorF(D2D1::ColorF::White) : t.send_btn_fg);
    float scx = (send_btn_rect_.left + send_btn_rect_.right) * 0.5f;
    float scy = (send_btn_rect_.top + send_btn_rect_.bottom) * 0.5f;
    if (streaming) icons::draw_stop_square(rt_, brush_, scx, scy, 5.2f);
    else icons::draw_send_arrow(rt_, brush_, scx, scy, 6.5f);

    // Tiny subtle footer hint
    if (fmt_small_) {
        std::wstring hint = L"Enter send  ·  Shift+Enter newline  ·  Ctrl+M mic  ·  Ctrl+Shift+M LIVE";
        brush_->SetColor(t.text_muted);
        fmt_small_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        rt_->DrawText(hint.c_str(), static_cast<UINT32>(hint.size()), fmt_small_,
                     { composer_rect_.left, h - 20.0f, composer_rect_.right, h - 2.0f }, brush_);
        fmt_small_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    }
}

void MainWindow::on_send_or_stop() {
    if (app_.is_streaming()) {
        app_.stop_streaming();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    std::string text = get_edit_utf8(edit_composer_);
    if (trim_copy(text).empty()) return;
    SetWindowTextW(edit_composer_, L"");
    composer_box_h_ = 48.0f;
    update_layout(client_w_, client_h_);
    stick_to_bottom_ = true;
    app_.send_message(text);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::on_open_settings() {
    if (show_settings_dialog(hwnd_, app_)) {
        theme_ = app_.settings().dark_theme ? make_dark_theme() : make_light_theme();
        chat_view_.set_fonts(app_.settings().font_scale);
        chat_view_.invalidate_all();
        apply_theme_to_chrome();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void MainWindow::on_toggle_theme() {
    app_.settings().dark_theme = !app_.settings().dark_theme;
    theme_ = app_.settings().dark_theme ? make_dark_theme() : make_light_theme();
    app_.save_settings();
    chat_view_.invalidate_all();
    apply_theme_to_chrome();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::on_toggle_sidebar() {
    app_.settings().sidebar_open = !app_.settings().sidebar_open;
    app_.save_settings();
    update_layout(client_w_, client_h_);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::on_new_chat() {
    app_.new_conversation();
    chat_view_.clear_selection();
    chat_scroll_y_ = 0.0f;
    target_scroll_y_ = 0.0f;
    stick_to_bottom_ = true;
    if (edit_composer_) SetFocus(edit_composer_);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::on_toggle_voice() {
    voice_status_msg_.clear();
    app_.toggle_voice_listening();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::on_toggle_live() {
    voice_status_msg_.clear();
    live_empty_timeouts_ = 0;
    app_.toggle_live_voice();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::on_toggle_tts() {
    app_.settings().voice_tts_enabled = !app_.settings().voice_tts_enabled;
    if (!app_.settings().voice_tts_enabled) app_.stop_speaking();
    app_.save_settings();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::copy_to_clipboard(const std::string& utf8) {
    std::wstring w = utf8_to_wide(utf8);
    if (!OpenClipboard(hwnd_)) return;
    EmptyClipboard();
    size_t bytes = (w.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem) {
        void* p = GlobalLock(mem);
        if (p) {
            memcpy(p, w.c_str(), bytes);
            GlobalUnlock(mem);
            SetClipboardData(CF_UNICODETEXT, mem);
        } else {
            GlobalFree(mem);
        }
    }
    CloseClipboard();
}

void MainWindow::scroll_to_bottom() {
    stick_to_bottom_ = true;
    chat_scroll_y_ = chat_max_scroll_;
    target_scroll_y_ = chat_max_scroll_;
}

void MainWindow::handle_mouse_move(float x, float y) {
    bool dirty = false;
    auto check_hover = [&](bool& field, bool now) {
        if (field != now) { field = now; dirty = true; }
    };

    bool show_sidebar = app_.settings().sidebar_open && client_w_ >= 640.0f;
    check_hover(hover_sidebar_toggle_, pt_in(x, y, btn_sidebar_toggle_));
    check_hover(hover_new_chat_, pt_in(x, y, btn_new_chat_));
    check_hover(hover_theme_, pt_in(x, y, btn_theme_));
    check_hover(hover_settings_, pt_in(x, y, btn_settings_));
    check_hover(hover_model_pill_, pt_in(x, y, btn_model_pill_));
    check_hover(hover_tts_, pt_in(x, y, btn_tts_toggle_));
    check_hover(hover_live_, pt_in(x, y, live_btn_rect_));
    check_hover(hover_mic_, pt_in(x, y, mic_btn_rect_));
    check_hover(hover_send_, pt_in(x, y, send_btn_rect_));

    int64_t prev_cid = hover_conv_id_;
    bool prev_del = hover_conv_del_;
    hover_conv_id_ = -1;
    hover_conv_del_ = false;
    if (show_sidebar && pt_in(x, y, sidebar_list_rect_)) {
        for (const auto& h : sidebar_hits_) {
            if (pt_in(x, y, h.row)) {
                hover_conv_id_ = h.conv_id;
                hover_conv_del_ = pt_in(x, y, h.del_btn);
                break;
            }
        }
    }
    if (hover_conv_id_ != prev_cid || hover_conv_del_ != prev_del) dirty = true;

    if (chat_view_.on_mouse_move(x, y, chat_viewport_, chat_scroll_y_, app_.messages())) {
        dirty = true;
    }

    bool any_hand = hover_sidebar_toggle_ || hover_new_chat_ || hover_theme_ || hover_settings_ ||
                    hover_model_pill_ || hover_tts_ || hover_live_ || hover_mic_ || hover_send_ ||
                    hover_conv_id_ != -1 || chat_view_.is_cursor_hand();
    SetCursor(LoadCursorW(nullptr, any_hand ? IDC_HAND : (chat_view_.is_cursor_ibeam() ? IDC_IBEAM : IDC_ARROW)));

    if (dirty) InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::handle_mouse_down(float x, float y) {
    SetFocus(hwnd_);
    if (pt_in(x, y, send_btn_rect_)) { on_send_or_stop(); return; }
    if (pt_in(x, y, live_btn_rect_)) { on_toggle_live(); return; }
    if (pt_in(x, y, mic_btn_rect_)) { on_toggle_voice(); return; }
    if (pt_in(x, y, btn_tts_toggle_)) { on_toggle_tts(); return; }
    if (pt_in(x, y, btn_sidebar_toggle_)) { on_toggle_sidebar(); return; }
    if (pt_in(x, y, btn_new_chat_)) { on_new_chat(); return; }
    if (pt_in(x, y, btn_theme_)) { on_toggle_theme(); return; }
    if (pt_in(x, y, btn_settings_) || pt_in(x, y, btn_model_pill_)) { on_open_settings(); return; }

    bool show_sidebar = app_.settings().sidebar_open && client_w_ >= 640.0f;
    if (show_sidebar && pt_in(x, y, sidebar_list_rect_)) {
        for (const auto& h : sidebar_hits_) {
            if (pt_in(x, y, h.del_btn)) {
                app_.delete_conversation(h.conv_id);
                InvalidateRect(hwnd_, nullptr, FALSE);
                return;
            }
            if (pt_in(x, y, h.row)) {
                app_.select_conversation(h.conv_id);
                chat_view_.clear_selection();
                stick_to_bottom_ = true;
                InvalidateRect(hwnd_, nullptr, FALSE);
                return;
            }
        }
    }

    // Check chat action buttons first
    auto act = chat_view_.on_click(x, y, chat_viewport_, chat_scroll_y_, app_.messages());
    switch (act.type) {
        case ChatActionType::CopyMessage:
            copy_to_clipboard(act.text);
            chat_view_.mark_copied(act.msg_index, -1);
            if (!feedback_timer_active_) { SetTimer(hwnd_, TIMER_FEEDBACK, 200, nullptr); feedback_timer_active_ = true; }
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        case ChatActionType::CopyCode:
            copy_to_clipboard(act.text);
            chat_view_.mark_copied(act.msg_index, static_cast<int>(act.block_index));
            if (!feedback_timer_active_) { SetTimer(hwnd_, TIMER_FEEDBACK, 200, nullptr); feedback_timer_active_ = true; }
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        case ChatActionType::Regenerate:
            stick_to_bottom_ = true;
            app_.regenerate_from(act.msg_index);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        case ChatActionType::LoadOlder:
            app_.load_older_messages();
            stick_to_bottom_ = false;
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        case ChatActionType::StarterPrompt:
            stick_to_bottom_ = true;
            app_.send_message(act.text);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        case ChatActionType::OpenSettings:
            on_open_settings();
            return;
        case ChatActionType::None:
            break;
    }

    chat_view_.on_mouse_down(x, y, chat_viewport_, chat_scroll_y_, app_.messages());
    SetCapture(hwnd_);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::handle_mouse_up(float /*x*/, float /*y*/) {
    chat_view_.on_mouse_up();
    if (GetCapture() == hwnd_) ReleaseCapture();
}

void MainWindow::handle_wheel(short delta) {
    POINT pt{};
    GetCursorPos(&pt);
    ScreenToClient(hwnd_, &pt);
    float x = px_to_dip(pt.x);
    float y = px_to_dip(pt.y);

    float step = -static_cast<float>(delta) * 0.55f;
    bool show_sidebar = app_.settings().sidebar_open && client_w_ >= 640.0f;
    if (show_sidebar && pt_in(x, y, sidebar_list_rect_)) {
        sidebar_scroll_y_ = std::clamp(sidebar_scroll_y_ + step, 0.0f, sidebar_max_scroll_);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }

    target_scroll_y_ = std::clamp(target_scroll_y_ + step, 0.0f, chat_max_scroll_);
    stick_to_bottom_ = (target_scroll_y_ >= chat_max_scroll_ - 12.0f);
    if (!scroll_timer_active_) {
        SetTimer(hwnd_, TIMER_SCROLL, 16, nullptr);
        scroll_timer_active_ = true;
    }
}

void MainWindow::handle_key_shortcut(WPARAM vk) {
    bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    if (ctrl && vk == 'N') { on_new_chat(); return; }
    if (ctrl && shift && vk == 'M') { on_toggle_live(); return; }
    if (ctrl && vk == 'M') { on_toggle_voice(); return; }
    if (ctrl && vk == 'B') { on_toggle_sidebar(); return; }
    if (ctrl && vk == 'K' && edit_search_) { SetFocus(edit_search_); return; }
    if (ctrl && vk == VK_OEM_COMMA) { on_open_settings(); return; }
    if (ctrl && vk == 'C' && chat_view_.has_selection()) {
        copy_to_clipboard(chat_view_.get_selected_text());
        return;
    }
    if (vk == VK_ESCAPE && app_.is_streaming()) {
        app_.stop_streaming();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

LRESULT CALLBACK MainWindow::composer_proc_static(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR data) {
    auto* self = reinterpret_cast<MainWindow*>(data);
    if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) {
        self->composer_focused_ = (msg == WM_SETFOCUS);
        InvalidateRect(self->hwnd_, nullptr, FALSE);
    }
    if (msg == WM_PAINT) {
        LRESULT r = DefSubclassProc(hwnd, msg, wp, lp);
        if (GetWindowTextLengthW(hwnd) == 0) {
            HDC hdc = GetDC(hwnd);
            if (hdc) {
                HFONT old_font = static_cast<HFONT>(SelectObject(hdc, self->font_composer_));
                SetBkMode(hdc, TRANSPARENT);
                SetTextColor(hdc, self->theme_.is_dark ? RGB(0xA4, 0x8C, 0xB2) : RGB(0x98, 0x6F, 0x8D));
                RECT rc{};
                GetClientRect(hwnd, &rc);
                rc.left += 2;
                DrawTextW(hdc, L"Ask Siku in Hindi or English... (Ctrl+M)", -1, &rc, DT_LEFT | DT_TOP | DT_NOPREFIX);
                SelectObject(hdc, old_font);
                ReleaseDC(hwnd, hdc);
            }
        }
        return r;
    }
    if (msg == WM_KEYDOWN) {
        bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        if (wp == VK_RETURN && !shift) {
            self->on_send_or_stop();
            return 0;
        }
        if (ctrl && (wp == 'N' || wp == 'M' || wp == 'B' || wp == 'K' || wp == VK_OEM_COMMA)) {
            self->handle_key_shortcut(wp);
            return 0;
        }
        if (wp == VK_ESCAPE && (self->app_.is_streaming() || self->app_.voice().is_listening() || self->app_.is_live_voice())) {
            self->app_.stop_streaming();
            if (self->app_.is_live_voice()) self->app_.toggle_live_voice();
            else self->app_.voice().stop_listening();
            InvalidateRect(self->hwnd_, nullptr, FALSE);
            return 0;
        }
    } else if (msg == WM_KEYUP || msg == WM_PASTE || msg == WM_CHAR) {
        LRESULT r = DefSubclassProc(hwnd, msg, wp, lp);
        self->update_composer_height();
        return r;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

LRESULT CALLBACK MainWindow::search_proc_static(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR data) {
    auto* self = reinterpret_cast<MainWindow*>(data);
    if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) {
        self->search_focused_ = (msg == WM_SETFOCUS);
        InvalidateRect(self->hwnd_, nullptr, FALSE);
    }
    if (msg == WM_KEYUP || msg == WM_CHAR || msg == WM_PASTE) {
        LRESULT r = DefSubclassProc(hwnd, msg, wp, lp);
        std::string q = get_edit_utf8(hwnd);
        self->app_.refresh_conversations(q);
        self->sidebar_scroll_y_ = 0.0f;
        InvalidateRect(self->hwnd_, nullptr, FALSE);
        return r;
    }
    if (msg == WM_KEYDOWN && wp == VK_ESCAPE) {
        SetWindowTextW(hwnd, L"");
        self->app_.refresh_conversations("");
        InvalidateRect(self->hwnd_, nullptr, FALSE);
        if (self->edit_composer_) SetFocus(self->edit_composer_);
        return 0;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

LRESULT CALLBACK MainWindow::wnd_proc_static(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    MainWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<MainWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->wnd_proc(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT MainWindow::wnd_proc(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1; // Eliminate flicker completely

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd_, &ps);
            paint();
            EndPaint(hwnd_, &ps);
            return 0;
        }

        case WM_SIZE:
            if (wp != SIZE_MINIMIZED) {
                handle_resize();
                InvalidateRect(hwnd_, nullptr, FALSE);
            } else {
                // Trim memory proactively when minimized on low-RAM PCs
                app_.trim_memory();
            }
            return 0;

        case WM_DPICHANGED: {
            dpi_ = HIWORD(wp);
            RECT* nr = reinterpret_cast<RECT*>(lp);
            if (nr) SetWindowPos(hwnd_, nullptr, nr->left, nr->top, nr->right - nr->left, nr->bottom - nr->top, SWP_NOZORDER);
            discard_device_resources();
            handle_resize();
            return 0;
        }

        case WM_CTLCOLOREDIT: {
            HWND ctrl = reinterpret_cast<HWND>(lp);
            HDC hdc = reinterpret_cast<HDC>(wp);
            if (ctrl == edit_composer_) {
                SetBkColor(hdc, theme_.gdi_composer_bg);
                SetTextColor(hdc, theme_.gdi_composer_fg);
                return reinterpret_cast<LRESULT>(brush_composer_);
            }
            if (ctrl == edit_search_) {
                SetBkColor(hdc, theme_.gdi_search_bg);
                SetTextColor(hdc, theme_.gdi_search_fg);
                return reinterpret_cast<LRESULT>(brush_search_);
            }
            break;
        }

        case WM_MOUSEMOVE:
            handle_mouse_move(px_to_dip(GET_X_LPARAM(lp)), px_to_dip(GET_Y_LPARAM(lp)));
            return 0;

        case WM_LBUTTONDOWN:
            handle_mouse_down(px_to_dip(GET_X_LPARAM(lp)), px_to_dip(GET_Y_LPARAM(lp)));
            return 0;

        case WM_LBUTTONUP:
            handle_mouse_up(px_to_dip(GET_X_LPARAM(lp)), px_to_dip(GET_Y_LPARAM(lp)));
            return 0;

        case WM_MOUSEWHEEL:
            handle_wheel(GET_WHEEL_DELTA_WPARAM(wp));
            return 0;

        case WM_KEYDOWN:
            handle_key_shortcut(wp);
            return 0;

        case WM_TIMER:
            if (wp == TIMER_FEEDBACK) {
                if (chat_view_.tick_feedback()) {
                    KillTimer(hwnd_, TIMER_FEEDBACK);
                    feedback_timer_active_ = false;
                    InvalidateRect(hwnd_, nullptr, FALSE);
                }
            } else if (wp == TIMER_SCROLL) {
                float diff = target_scroll_y_ - chat_scroll_y_;
                if (std::abs(diff) < 0.75f) {
                    chat_scroll_y_ = target_scroll_y_;
                    KillTimer(hwnd_, TIMER_SCROLL);
                    scroll_timer_active_ = false;
                } else {
                    chat_scroll_y_ += diff * 0.35f;
                }
                InvalidateRect(hwnd_, nullptr, FALSE);
            } else if (wp == TIMER_SCHEDULER) {
                if (app_.tick_scheduler_and_care()) {
                    stick_to_bottom_ = true;
                    InvalidateRect(hwnd_, nullptr, FALSE);
                }
            }
            return 0;

        case WM_APP_STREAM_DELTA: {
            app_.drain_stream_deltas();
            // Throttle repaints to ~30 Hz during fast token streams to save CPU on dual-cores
            uint64_t now = GetTickCount64();
            if (now - last_stream_paint_ms_ >= 30) {
                last_stream_paint_ms_ = now;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        }

        case WM_APP_STREAM_DONE: {
            auto* res = reinterpret_cast<StreamDelta*>(lp);
            app_.finish_stream(res);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }

        case WM_APP_TEST_RESULT: {
            HWND dlg = FindWindowW(L"ZephyrSettingsWnd", nullptr);
            if (dlg) {
                PostMessageW(dlg, WM_APP_TEST_RESULT, wp, lp);
            } else {
                delete reinterpret_cast<std::string*>(lp);
            }
            return 0;
        }

        case voice::WM_APP_VOICE_HYPOTHESIS: {
            auto* s = reinterpret_cast<std::string*>(lp);
            if (s) {
                std::string partial = trim_copy(*s);
                delete s;
                if (!partial.empty()) {
                    SetWindowTextW(edit_composer_, utf8_to_wide(partial).c_str());
                    update_composer_height();
                }
            }
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }

        case voice::WM_APP_VOICE_TEXT: {
            auto* s = reinterpret_cast<std::string*>(lp);
            if (s) {
                std::string text = trim_copy(*s);
                delete s;
                if (!text.empty()) {
                    live_empty_timeouts_ = 0;
                    voice_status_msg_.clear();
                    SetWindowTextW(edit_composer_, utf8_to_wide(text).c_str());
                    update_composer_height();
                    if (app_.settings().voice_auto_send || app_.is_live_voice()) {
                        on_send_or_stop();
                    }
                }
            }
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }

        case voice::WM_APP_VOICE_STATUS: {
            if (lp) {
                auto* err = reinterpret_cast<std::string*>(lp);
                voice_status_msg_ = *err;
                delete err;
                // Stop live loop immediately on real error (e.g. muted mic, no mic device)
                if (app_.is_live_voice()) app_.toggle_live_voice();
            } else if (wp == 1 || wp == 2 || wp == 4) {
                if (wp == 1) voice_status_msg_.clear();
            } else if ((wp == 0 || wp == 3) && app_.is_live_voice() && !app_.is_streaming() && !app_.voice().is_speaking()) {
                // wp==3 means sound was heard (false recognition); wp==0 means silence timeout
                if (wp == 0) ++live_empty_timeouts_;
                else voice_status_msg_ = "Didn't catch that — try again";
                if (live_empty_timeouts_ >= 3) {
                    app_.toggle_live_voice();
                    voice_status_msg_ = "Paused LIVE: no speech detected. Click LIVE to retry.";
                    live_empty_timeouts_ = 0;
                } else {
                    app_.on_tts_finished();
                }
            }
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;
        }

        case voice::WM_APP_VOICE_TTS_DONE:
            app_.on_tts_finished();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return 0;

        case WM_DESTROY: {
            if (!bench_mode_) {
                RECT wr{};
                if (GetWindowRect(hwnd_, &wr) && !IsIconic(hwnd_)) {
                    app_.settings().window_width = std::clamp(static_cast<int>(px_to_dip(wr.right - wr.left)), 640, 3840);
                    app_.settings().window_height = std::clamp(static_cast<int>(px_to_dip(wr.bottom - wr.top)), 480, 2160);
                    app_.save_settings();
                }
            }
            app_.shutdown();
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

int MainWindow::run_message_loop() {
    MSG msg{};
    // True event-driven GetMessageW loop -> 0.0% idle CPU!
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

} // namespace zephyr::ui
