#include "ui/settings_dlg.h"
#include "ai/providers.h"
#include "app/utf.h"
#include <commdlg.h>
#include <dwmapi.h>
#include <string>
#include <algorithm>

namespace zephyr::ui {

namespace {

enum ControlId {
    ID_PROVIDER = 2001,
    ID_BASE_URL,
    ID_MODEL,
    ID_API_KEY,
    ID_SHOW_KEY,
    ID_SYSTEM_PROMPT,
    ID_TEMPERATURE,
    ID_MAX_TOKENS,
    ID_CTX_MSGS,
    ID_THEME_DARK,
    ID_LLAMA_EXE,
    ID_LLAMA_EXE_BROWSE,
    ID_LLAMA_MODEL,
    ID_LLAMA_MODEL_BROWSE,
    ID_LLAMA_PORT,
    ID_LLAMA_CTX,
    ID_LLAMA_THREADS,
    ID_LLAMA_TOGGLE,
    ID_TEST_BTN,
    ID_STATUS_LABEL,
    ID_SAVE_BTN,
    ID_CANCEL_BTN,
    ID_FONT_SCALE,
    ID_VOICE_TTS,
    ID_VOICE_AUTO_SEND,
    ID_PC_ACTIONS,
    ID_PROACTIVE_CARE
};

struct DialogState {
    HWND hwnd = nullptr;
    HWND parent = nullptr;
    AppState* app = nullptr;
    AppSettings draft;
    int current_prov_idx = 0;
    bool saved = false;
    bool done = false;
    bool show_key = false;
    HFONT font = nullptr;
    HFONT font_bold = nullptr;
    HFONT font_small = nullptr;
    HBRUSH bg_brush = nullptr;
    HBRUSH edit_brush = nullptr;
    bool dark = true;

    HWND h_provider = nullptr;
    HWND h_url = nullptr;
    HWND h_model = nullptr;
    HWND h_key = nullptr;
    HWND h_show_key = nullptr;
    HWND h_sys = nullptr;
    HWND h_temp = nullptr;
    HWND h_max_tok = nullptr;
    HWND h_ctx_msgs = nullptr;
    HWND h_font_scale = nullptr;
    HWND h_theme = nullptr;
    HWND h_voice_tts = nullptr;
    HWND h_voice_auto_send = nullptr;
    HWND h_pc_actions = nullptr;
    HWND h_proactive_care = nullptr;
    HWND h_llama_exe = nullptr;
    HWND h_llama_model = nullptr;
    HWND h_llama_port = nullptr;
    HWND h_llama_ctx = nullptr;
    HWND h_llama_threads = nullptr;
    HWND h_llama_toggle = nullptr;
    HWND h_status = nullptr;
};

DialogState* g_dlg = nullptr;

std::string get_ctrl_text(HWND h) {
    if (!h) return {};
    int len = GetWindowTextLengthW(h);
    if (len <= 0) return {};
    std::wstring buf(static_cast<size_t>(len) + 1, L'\0');
    GetWindowTextW(h, buf.data(), len + 1);
    buf.resize(static_cast<size_t>(len));
    return wide_to_utf8(buf);
}

void set_ctrl_text(HWND h, const std::string& s) {
    if (h) SetWindowTextW(h, utf8_to_wide(s).c_str());
}

void save_current_provider_fields(DialogState& d) {
    if (d.current_prov_idx < 0 || d.current_prov_idx >= 9) return;
    auto& p = d.draft.providers[d.current_prov_idx];
    p.base_url = trim_copy(get_ctrl_text(d.h_url));
    p.model    = trim_copy(get_ctrl_text(d.h_model));
    p.api_key  = trim_copy(get_ctrl_text(d.h_key));
}

void load_provider_fields(DialogState& d, int idx) {
    idx = std::clamp(idx, 0, 8);
    d.current_prov_idx = idx;
    const auto& p = d.draft.providers[idx];
    const auto& meta = ai::get_provider_meta(static_cast<ProviderType>(idx));
    set_ctrl_text(d.h_url, p.base_url.empty() ? meta.default_url : p.base_url);
    set_ctrl_text(d.h_model, p.model.empty() ? meta.default_model : p.model);
    set_ctrl_text(d.h_key, p.api_key);
    SendMessageW(d.h_provider, CB_SETCURSEL, idx, 0);
}

void update_llama_button(DialogState& d) {
    if (!d.h_llama_toggle || !d.app) return;
    bool running = d.app->local_llama().is_running();
    SetWindowTextW(d.h_llama_toggle, running ? L"Stop Server" : L"Start Server");
}

void browse_file(HWND owner, HWND target_edit, const wchar_t* filter) {
    wchar_t file[MAX_PATH]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&ofn)) {
        SetWindowTextW(target_edit, file);
    }
}

HWND make_label(HWND parent, const wchar_t* text, int x, int y, int w, int h, HFONT font) {
    HWND c = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE, x, y, w, h, parent, nullptr, nullptr, nullptr);
    SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    return c;
}

HWND make_edit(HWND parent, int id, int x, int y, int w, int h, HFONT font, DWORD extra = 0) {
    HWND c = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | extra,
                             x, y, w, h, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    return c;
}

HWND make_btn(HWND parent, int id, const wchar_t* text, int x, int y, int w, int h, HFONT font, DWORD extra = 0) {
    HWND c = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | extra,
                             x, y, w, h, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    return c;
}

void build_controls(DialogState& d) {
    HWND h = d.hwnd;
    int x = 20, lw = 115, ex = 140, ew = 400, y = 16;

    make_label(h, L"AI Provider Settings", x, y, 400, 22, d.font_bold);
    y += 28;

    make_label(h, L"Provider:", x, y + 4, lw, 20, d.font);
    d.h_provider = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                                   ex, y, ew, 260, h, reinterpret_cast<HMENU>(ID_PROVIDER), nullptr, nullptr);
    SendMessageW(d.h_provider, WM_SETFONT, reinterpret_cast<WPARAM>(d.font), TRUE);
    for (const auto& m : ai::all_providers()) {
        std::wstring nm = utf8_to_wide(m.display_name);
        SendMessageW(d.h_provider, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(nm.c_str()));
    }
    y += 32;

    make_label(h, L"API Endpoint:", x, y + 4, lw, 20, d.font);
    d.h_url = make_edit(h, ID_BASE_URL, ex, y, ew, 24, d.font);
    y += 32;

    make_label(h, L"Model:", x, y + 4, lw, 20, d.font);
    d.h_model = make_edit(h, ID_MODEL, ex, y, ew, 24, d.font);
    y += 32;

    make_label(h, L"API Key (DPAPI):", x, y + 4, lw, 20, d.font);
    d.h_key = make_edit(h, ID_API_KEY, ex, y, ew - 68, 24, d.font, ES_PASSWORD);
    d.h_show_key = make_btn(h, ID_SHOW_KEY, L"Show", ex + ew - 62, y, 62, 24, d.font);
    y += 34;

    make_label(h, L"System Prompt:", x, y + 4, lw, 20, d.font);
    d.h_sys = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL,
                              ex, y, ew, 54, h, reinterpret_cast<HMENU>(ID_SYSTEM_PROMPT), nullptr, nullptr);
    SendMessageW(d.h_sys, WM_SETFONT, reinterpret_cast<WPARAM>(d.font), TRUE);
    set_ctrl_text(d.h_sys, d.draft.system_prompt);
    y += 64;

    make_label(h, L"Temperature:", x, y + 4, 86, 20, d.font);
    d.h_temp = make_edit(h, ID_TEMPERATURE, x + 88, y, 54, 24, d.font);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2f", d.draft.temperature);
    set_ctrl_text(d.h_temp, buf);

    make_label(h, L"Max Tokens:", x + 158, y + 4, 78, 20, d.font);
    d.h_max_tok = make_edit(h, ID_MAX_TOKENS, x + 236, y, 68, 24, d.font);
    set_ctrl_text(d.h_max_tok, std::to_string(d.draft.max_tokens));

    make_label(h, L"Ctx Msgs:", x + 318, y + 4, 62, 20, d.font);
    d.h_ctx_msgs = make_edit(h, ID_CTX_MSGS, x + 380, y, 50, 24, d.font);
    set_ctrl_text(d.h_ctx_msgs, std::to_string(d.draft.max_context_messages));

    make_label(h, L"Scale:", x + 440, y + 4, 38, 20, d.font);
    d.h_font_scale = make_edit(h, ID_FONT_SCALE, x + 478, y, 42, 24, d.font);
    std::snprintf(buf, sizeof(buf), "%.2f", d.draft.font_scale);
    set_ctrl_text(d.h_font_scale, buf);
    y += 34;

    d.h_theme = make_btn(h, ID_THEME_DARK, L"Use Dark Theme", x, y, 160, 22, d.font, BS_AUTOCHECKBOX);
    SendMessageW(d.h_theme, BM_SETCHECK, d.draft.dark_theme ? BST_CHECKED : BST_UNCHECKED, 0);
    make_btn(h, ID_TEST_BTN, L"Test Connection", ex + ew - 130, y - 2, 130, 26, d.font);
    y += 28;

    d.h_pc_actions = make_btn(h, ID_PC_ACTIONS, L"PC Actions", x, y, 100, 22, d.font, BS_AUTOCHECKBOX);
    SendMessageW(d.h_pc_actions, BM_SETCHECK, d.draft.pc_actions_enabled ? BST_CHECKED : BST_UNCHECKED, 0);
    d.h_voice_tts = make_btn(h, ID_VOICE_TTS, L"Speak (TTS)", x + 106, y, 106, 22, d.font, BS_AUTOCHECKBOX);
    SendMessageW(d.h_voice_tts, BM_SETCHECK, d.draft.voice_tts_enabled ? BST_CHECKED : BST_UNCHECKED, 0);
    d.h_voice_auto_send = make_btn(h, ID_VOICE_AUTO_SEND, L"Auto-send Voice", x + 216, y, 128, 22, d.font, BS_AUTOCHECKBOX);
    SendMessageW(d.h_voice_auto_send, BM_SETCHECK, d.draft.voice_auto_send ? BST_CHECKED : BST_UNCHECKED, 0);
    d.h_proactive_care = make_btn(h, ID_PROACTIVE_CARE, L"Care & Greetings", x + 350, y, 150, 22, d.font, BS_AUTOCHECKBOX);
    SendMessageW(d.h_proactive_care, BM_SETCHECK, d.draft.proactive_care_enabled ? BST_CHECKED : BST_UNCHECKED, 0);
    y += 30;

    // Local llama.cpp section
    make_label(h, L"Optional Local AI (llama.cpp server)", x, y, 360, 20, d.font_bold);
    y += 22;
    make_label(h, L"Tip: On 2 GB RAM PCs, use cloud APIs. On 4 GB+, use tiny Q4_K_M models (0.5B–1.5B).", x, y, 520, 18, d.font_small);
    y += 22;

    make_label(h, L"llama-server.exe:", x, y + 4, lw, 20, d.font);
    d.h_llama_exe = make_edit(h, ID_LLAMA_EXE, ex, y, ew - 68, 24, d.font);
    set_ctrl_text(d.h_llama_exe, d.draft.local_llama.server_exe_path);
    make_btn(h, ID_LLAMA_EXE_BROWSE, L"Browse", ex + ew - 62, y, 62, 24, d.font);
    y += 30;

    make_label(h, L"Model (.gguf):", x, y + 4, lw, 20, d.font);
    d.h_llama_model = make_edit(h, ID_LLAMA_MODEL, ex, y, ew - 68, 24, d.font);
    set_ctrl_text(d.h_llama_model, d.draft.local_llama.model_gguf_path);
    make_btn(h, ID_LLAMA_MODEL_BROWSE, L"Browse", ex + ew - 62, y, 62, 24, d.font);
    y += 30;

    make_label(h, L"Port:", x, y + 4, 40, 20, d.font);
    d.h_llama_port = make_edit(h, ID_LLAMA_PORT, x + 42, y, 64, 24, d.font);
    set_ctrl_text(d.h_llama_port, std::to_string(d.draft.local_llama.port));

    make_label(h, L"Context:", x + 120, y + 4, 56, 20, d.font);
    d.h_llama_ctx = make_edit(h, ID_LLAMA_CTX, x + 178, y, 64, 24, d.font);
    set_ctrl_text(d.h_llama_ctx, std::to_string(d.draft.local_llama.ctx_size));

    make_label(h, L"Threads:", x + 256, y + 4, 56, 20, d.font);
    d.h_llama_threads = make_edit(h, ID_LLAMA_THREADS, x + 314, y, 50, 24, d.font);
    set_ctrl_text(d.h_llama_threads, std::to_string(d.draft.local_llama.threads));

    d.h_llama_toggle = make_btn(h, ID_LLAMA_TOGGLE, L"Start Server", ex + ew - 120, y - 1, 120, 26, d.font);
    update_llama_button(d);
    y += 38;

    d.h_status = make_label(h, L"API keys are encrypted locally using Windows DPAPI. Zero telemetry.", x, y, 520, 22, d.font_small);
    y += 28;

    make_btn(h, ID_SAVE_BTN, L"Save", ex + ew - 180, y, 86, 30, d.font, BS_DEFPUSHBUTTON);
    make_btn(h, ID_CANCEL_BTN, L"Cancel", ex + ew - 86, y, 86, 30, d.font);

    load_provider_fields(d, static_cast<int>(d.draft.active_provider));
}

void read_all_fields(DialogState& d) {
    save_current_provider_fields(d);
    d.draft.active_provider = static_cast<ProviderType>(std::clamp(d.current_prov_idx, 0, 8));
    d.draft.system_prompt = get_ctrl_text(d.h_sys);
    d.draft.dark_theme = (SendMessageW(d.h_theme, BM_GETCHECK, 0, 0) == BST_CHECKED);
    d.draft.pc_actions_enabled = (SendMessageW(d.h_pc_actions, BM_GETCHECK, 0, 0) == BST_CHECKED);
    d.draft.voice_tts_enabled = (SendMessageW(d.h_voice_tts, BM_GETCHECK, 0, 0) == BST_CHECKED);
    d.draft.voice_auto_send = (SendMessageW(d.h_voice_auto_send, BM_GETCHECK, 0, 0) == BST_CHECKED);
    d.draft.proactive_care_enabled = (SendMessageW(d.h_proactive_care, BM_GETCHECK, 0, 0) == BST_CHECKED);
    try { d.draft.temperature = std::clamp(std::stof(get_ctrl_text(d.h_temp)), 0.0f, 2.0f); } catch (...) {}
    try { d.draft.max_tokens = std::clamp(std::stoi(get_ctrl_text(d.h_max_tok)), 64, 32768); } catch (...) {}
    try { d.draft.max_context_messages = std::clamp(std::stoi(get_ctrl_text(d.h_ctx_msgs)), 2, 200); } catch (...) {}
    try { d.draft.font_scale = std::clamp(std::stof(get_ctrl_text(d.h_font_scale)), 0.8f, 1.5f); } catch (...) {}

    d.draft.local_llama.server_exe_path = trim_copy(get_ctrl_text(d.h_llama_exe));
    d.draft.local_llama.model_gguf_path = trim_copy(get_ctrl_text(d.h_llama_model));
    try { d.draft.local_llama.port = std::clamp(std::stoi(get_ctrl_text(d.h_llama_port)), 1024, 65535); } catch (...) {}
    try { d.draft.local_llama.ctx_size = std::clamp(std::stoi(get_ctrl_text(d.h_llama_ctx)), 512, 32768); } catch (...) {}
    try { d.draft.local_llama.threads = std::clamp(std::stoi(get_ctrl_text(d.h_llama_threads)), 1, 64); } catch (...) {}
}

LRESULT CALLBACK settings_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    DialogState* d = g_dlg;
    if (!d) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
        case WM_CREATE:
            d->hwnd = hwnd;
            build_controls(*d);
            return 0;

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetBkColor(hdc, d->dark ? RGB(0x21, 0x21, 0x21) : RGB(0xF8, 0xF8, 0xFA));
            SetTextColor(hdc, d->dark ? RGB(0xEC, 0xEC, 0xEC) : RGB(0x11, 0x11, 0x14));
            return reinterpret_cast<LRESULT>(d->bg_brush);
        }

        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX: {
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetBkColor(hdc, d->dark ? RGB(0x2D, 0x2D, 0x30) : RGB(0xFF, 0xFF, 0xFF));
            SetTextColor(hdc, d->dark ? RGB(0xEC, 0xEC, 0xEC) : RGB(0x11, 0x11, 0x14));
            return reinterpret_cast<LRESULT>(d->edit_brush);
        }

        case WM_COMMAND: {
            int id = LOWORD(wp);
            int code = HIWORD(wp);

            if (id == ID_PROVIDER && code == CBN_SELCHANGE) {
                save_current_provider_fields(*d);
                int sel = static_cast<int>(SendMessageW(d->h_provider, CB_GETCURSEL, 0, 0));
                load_provider_fields(*d, sel);
                return 0;
            }
            if (id == ID_SHOW_KEY) {
                d->show_key = !d->show_key;
                SendMessageW(d->h_key, EM_SETPASSWORDCHAR, d->show_key ? 0 : L'•', 0);
                InvalidateRect(d->h_key, nullptr, TRUE);
                SetWindowTextW(d->h_show_key, d->show_key ? L"Hide" : L"Show");
                return 0;
            }
            if (id == ID_LLAMA_EXE_BROWSE) {
                browse_file(hwnd, d->h_llama_exe, L"Executables (*.exe)\0*.exe\0All Files (*.*)\0*.*\0");
                return 0;
            }
            if (id == ID_LLAMA_MODEL_BROWSE) {
                browse_file(hwnd, d->h_llama_model, L"GGUF Models (*.gguf)\0*.gguf\0All Files (*.*)\0*.*\0");
                return 0;
            }
            if (id == ID_LLAMA_TOGGLE) {
                if (d->app->local_llama().is_running()) {
                    d->app->local_llama().stop();
                    SetWindowTextW(d->h_status, L"Local llama.cpp server stopped.");
                } else {
                    read_all_fields(*d);
                    std::string err;
                    if (d->app->local_llama().start(d->draft.local_llama, err)) {
                        std::string msg_ok = "Started llama-server on http://127.0.0.1:" + std::to_string(d->draft.local_llama.port);
                        SetWindowTextW(d->h_status, utf8_to_wide(msg_ok).c_str());
                    } else {
                        SetWindowTextW(d->h_status, utf8_to_wide(err).c_str());
                    }
                }
                update_llama_button(*d);
                return 0;
            }
            if (id == ID_TEST_BTN) {
                save_current_provider_fields(*d);
                SetWindowTextW(d->h_status, L"Testing connection...");
                d->app->test_connection(
                    static_cast<ProviderType>(d->current_prov_idx),
                    d->draft.providers[d->current_prov_idx]
                );
                return 0;
            }
            if (id == ID_SAVE_BTN) {
                read_all_fields(*d);
                d->app->settings() = d->draft;
                d->app->save_settings();
                d->saved = true;
                d->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            if (id == ID_CANCEL_BTN) {
                d->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        }

        case WM_APP_TEST_RESULT: {
            auto* s = reinterpret_cast<std::string*>(lp);
            if (s) {
                SetWindowTextW(d->h_status, utf8_to_wide(*s).c_str());
                delete s;
            }
            return 0;
        }

        case WM_CLOSE:
            d->done = true;
            DestroyWindow(hwnd);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

bool show_settings_dialog(HWND parent, AppState& state) {
    static bool registered = false;
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = settings_wnd_proc;
        wc.hInstance = hInst;
        wc.lpszClassName = L"ZephyrSettingsWnd";
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = nullptr;
        RegisterClassExW(&wc);
        registered = true;
    }

    DialogState d;
    d.parent = parent;
    d.app = &state;
    d.draft = state.settings();
    d.dark = state.settings().dark_theme;
    d.bg_brush = CreateSolidBrush(d.dark ? RGB(0x21, 0x21, 0x21) : RGB(0xF8, 0xF8, 0xFA));
    d.edit_brush = CreateSolidBrush(d.dark ? RGB(0x2D, 0x2D, 0x30) : RGB(0xFF, 0xFF, 0xFF));
    d.font = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    d.font_bold = CreateFontW(-14, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    d.font_small = CreateFontW(-11, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");

    g_dlg = &d;

    int win_w = 576, win_h = 596;
    RECT pr{};
    GetWindowRect(parent, &pr);
    int px = pr.left + ((pr.right - pr.left) - win_w) / 2;
    int py = pr.top + ((pr.bottom - pr.top) - win_h) / 2;

    HWND hwnd = CreateWindowExW(
        WS_EX_DLGMODALFRAME,
        L"ZephyrSettingsWnd",
        L"Zephyr AI — Settings",
        WS_POPUP | WS_CAPTION | WS_SYSMENU,
        px, py, win_w, win_h,
        parent, nullptr, hInst, nullptr
    );

    BOOL use_dark = d.dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &use_dark, sizeof(use_dark));

    // Also route test connection callback to dialog if main window receives it (not needed since main window handles it, so let's forward from main_window!)
    EnableWindow(parent, FALSE);
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    MSG m{};
    while (!d.done && GetMessageW(&m, nullptr, 0, 0)) {
        if (m.message == WM_KEYDOWN && m.wParam == VK_ESCAPE) {
            d.done = true;
            DestroyWindow(hwnd);
            continue;
        }
        if (!IsDialogMessageW(hwnd, &m)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }

    EnableWindow(parent, TRUE);
    SetForegroundWindow(parent);

    DeleteObject(d.bg_brush);
    DeleteObject(d.edit_brush);
    DeleteObject(d.font);
    DeleteObject(d.font_bold);
    DeleteObject(d.font_small);
    g_dlg = nullptr;
    return d.saved;
}

} // namespace zephyr::ui
